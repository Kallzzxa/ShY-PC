// Bridges the standalone SA-MP 0.3.DL-R1 network module (samp_dl.cpp) into ShY-PC's
// C++98 game objects with smooth interpolation, locomotion animations, weapons,
// projected 3D nametags/labels/chatbubbles, server objects, vehicles, killfeed,
// 2D textdraws, and 0.3.DL custom model download hooks.
#include "samp_bridge.h"
#include "samp_archive.h"
#include "samp_dl.h"

#include "Animation/AnimBlendAssociation.h"
#include "Animation/AnimManager.h"
#include "Animation/RpAnimBlend.h"
#include "Control/carctrl.h"
#include "Core/Camera.h"
#include "Core/Clock.h"
#include "Core/Game.h"
#include "Core/Pad.h"
#include "Core/Pools.h"
#include "Core/Timer.h"
#include "Core/World.h"
#include "Core/player.h"
#include "ModelInfo/ModelInfo.h"
#include "Objects/Object.h"
#include "Peds/Ped.h"
#include "Peds/PedIntelligence.h"
#include "Peds/PedType.h"
#include "Peds/PlayerPed.h"
#include "Peds/copped.h"
#include "Peds/population.h"
#include "Renderer/Draw.h"
#include "Renderer/Streaming.h"
#include "Renderer/sprite.h"
#include "Renderer/weather.h"
#include "Vehicles/Vehicle.h"
#include "Weapons/Weapon.h"
#include "skeleton/skeleton.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static const float SAMP_PI = 3.14159265f;
static const float SAMP_TWO_PI = 6.28318530f;

static int s_sampEnabled = 0;
static int s_sampStarted = 0;
static int s_sentAutoSpawn = 0;
static int s_clearedInitFade = 0;
static int s_pendingLocalSkin = -1;
static int s_isDownloading = 0;
static int s_showNameTags = 1;
static float s_nameTagDist = 70.0f;
static unsigned int s_lastSyncMs = 0;
static char s_host[128];
static int s_port = 7777;
static char s_nick[32];
static char s_pass[64];

static pthread_mutex_t s_uiLock = PTHREAD_MUTEX_INITIALIZER;
static char s_hudText[512];
static char s_chatText[4096];
static char s_dialogText[5120];
static char s_scoreboardText[4096];
static char s_gameText[320];
static char s_overlayText[8192];
static char s_dlStatusText[256];
static char s_dlTaskText[1200];
static char s_killfeedText[1024];
static char s_textDrawText[8192];

struct RemotePedSlot {
    int used;
    int playerId;
    int skin;
    int requestedSkin;
    int weapon;
    int health;
    int armour;
    uint32_t color;
    char name[SAMP_DL_NAME_LEN];
    char bubble[148];
    uint32_t bubbleColor;
    int bubbleActive;
    CVector curPos;
    CVector targetPos;
    CVector vel;
    float curHeading;
    float targetHeading;
    float animSpeed;
    CPed *ped;
};
static RemotePedSlot s_remotePeds[SAMP_DL_MAX_REMOTE_PLAYERS];

struct RemoteVehSlot {
    int used;
    int vehicleId;
    int model;
    int requested;
    CVector targetPos;
    CVector vel;
    float targetHeading;
    CVehicle *veh;
};
static RemoteVehSlot s_remoteVehs[SAMP_DL_MAX_REMOTE_VEHICLES];

struct ServerObjSlot {
    int used;
    int objectId;
    int model;
    int requested;
    CObject *obj;
};
static ServerObjSlot s_objects[SAMP_DL_MAX_OBJECTS];

static float NormaliseAngle(float a)
{
    while (a > SAMP_PI) a -= SAMP_TWO_PI;
    while (a < -SAMP_PI) a += SAMP_TWO_PI;
    return a;
}

static void ForceAnimation(CPed *ped, AssocGroupId group, AnimationId animId, float speed)
{
    if (!ped || !ped->m_pRwObject)
        return;
    RpClump *clump = (RpClump *)ped->m_pRwObject;
    CAnimBlendAssociation *anim = NULL;
    CAnimBlendAssociation *other = RpAnimBlendClumpGetFirstAssociation(clump);
    while (other) {
        if (other->GetAnimId() == (int)animId && other->GetAnimGrp() == (int)group)
            anim = other;
        other = RpAnimBlendGetNextAssociation(other);
    }
    if (!anim)
        anim = CAnimManager::BlendAnimation(clump, group, animId, 1000.0f);
    if (!anim)
        return;
    anim->SetFlag(ABA_FLAG_ISPLAYING);
    anim->SetBlend(1.0f, 0.0f);
    anim->SetSpeed(speed);
    other = RpAnimBlendClumpGetFirstAssociation(clump);
    while (other) {
        if (other != anim && !other->IsFlagSet(ABA_FLAG_ISPARTIAL))
            other->SetBlend(0.0f, 0.0f);
        other = RpAnimBlendGetNextAssociation(other);
    }
    RpAnimBlendClumpUpdateAnimations(clump, 0.0f, true);
}

static void RemoveRemotePed(RemotePedSlot &slot)
{
    if (slot.ped && CPools::GetPedPool().IsValidPtr(slot.ped)) {
        CWorld::Remove(slot.ped);
        delete slot.ped;
    }
    memset(&slot, 0, sizeof(slot));
    slot.playerId = -1;
    slot.skin = -1;
    slot.requestedSkin = -1;
}

static void RemoveRemoteVeh(RemoteVehSlot &slot)
{
    CPed *local = CWorld::Players[0].pPed;
    if (slot.veh && CPools::GetVehiclePool().IsValidPtr(slot.veh)) {
        if (!local || local->m_pMyVehicle != slot.veh) {
            CWorld::Remove(slot.veh);
            delete slot.veh;
        }
    }
    memset(&slot, 0, sizeof(slot));
    slot.vehicleId = -1;
}

static void RemoveServerObj(ServerObjSlot &slot)
{
    if (slot.obj && CPools::GetObjectPool().IsValidPtr(slot.obj)) {
        CWorld::Remove(slot.obj);
        delete slot.obj;
    }
    memset(&slot, 0, sizeof(slot));
    slot.objectId = -1;
}

static RemotePedSlot *FindOrAllocPedSlot(int playerId)
{
    for (int i = 0; i < SAMP_DL_MAX_REMOTE_PLAYERS; i++)
        if (s_remotePeds[i].used && s_remotePeds[i].playerId == playerId)
            return &s_remotePeds[i];
    for (int i = 0; i < SAMP_DL_MAX_REMOTE_PLAYERS; i++) {
        if (!s_remotePeds[i].used) {
            memset(&s_remotePeds[i], 0, sizeof(s_remotePeds[i]));
            s_remotePeds[i].used = 1;
            s_remotePeds[i].playerId = playerId;
            s_remotePeds[i].skin = -1;
            s_remotePeds[i].requestedSkin = -1;
            return &s_remotePeds[i];
        }
    }
    return NULL;
}

static RemoteVehSlot *FindOrAllocVehSlot(int vehicleId)
{
    for (int i = 0; i < SAMP_DL_MAX_REMOTE_VEHICLES; i++)
        if (s_remoteVehs[i].used && s_remoteVehs[i].vehicleId == vehicleId)
            return &s_remoteVehs[i];
    for (int i = 0; i < SAMP_DL_MAX_REMOTE_VEHICLES; i++) {
        if (!s_remoteVehs[i].used) {
            memset(&s_remoteVehs[i], 0, sizeof(s_remoteVehs[i]));
            s_remoteVehs[i].used = 1;
            s_remoteVehs[i].vehicleId = vehicleId;
            return &s_remoteVehs[i];
        }
    }
    return NULL;
}

static ServerObjSlot *FindOrAllocObjSlot(int objectId)
{
    for (int i = 0; i < SAMP_DL_MAX_OBJECTS; i++)
        if (s_objects[i].used && s_objects[i].objectId == objectId)
            return &s_objects[i];
    for (int i = 0; i < SAMP_DL_MAX_OBJECTS; i++) {
        if (!s_objects[i].used) {
            memset(&s_objects[i], 0, sizeof(s_objects[i]));
            s_objects[i].used = 1;
            s_objects[i].objectId = objectId;
            return &s_objects[i];
        }
    }
    return NULL;
}

static void SyncRemotePlayers(float dt)
{
    SampDlRemotePlayer list[SAMP_DL_MAX_REMOTE_PLAYERS];
    int count = 0;
    SampDlPollRemotePlayers(list, SAMP_DL_MAX_REMOTE_PLAYERS, &count);

    for (int i = 0; i < SAMP_DL_MAX_REMOTE_PLAYERS; i++) {
        if (!s_remotePeds[i].used) continue;
        int found = 0;
        for (int j = 0; j < count; j++) {
            if (list[j].playerId == s_remotePeds[i].playerId) { found = 1; break; }
        }
        if (!found) RemoveRemotePed(s_remotePeds[i]);
    }

    float posAlpha = dt * 12.0f;
    if (posAlpha > 1.0f) posAlpha = 1.0f;
    if (posAlpha < 0.08f) posAlpha = 0.08f;
    float rotAlpha = dt * 14.0f;
    if (rotAlpha > 1.0f) rotAlpha = 1.0f;

    for (int j = 0; j < count; j++) {
        const SampDlRemotePlayer &rp = list[j];
        RemotePedSlot *slot = FindOrAllocPedSlot(rp.playerId);
        if (!slot) continue;

        if (slot->ped && !CPools::GetPedPool().IsValidPtr(slot->ped)) {
            slot->ped = NULL;
            slot->skin = -1;
        }

        slot->health = rp.health;
        slot->armour = rp.armour;
        slot->color = rp.color;
        slot->targetPos = CVector(rp.pos[0], rp.pos[1], rp.pos[2]);
        slot->vel = CVector(rp.vel[0], rp.vel[1], rp.vel[2]);
        slot->targetHeading = rp.headingRad;
        slot->bubbleActive = rp.bubbleActive;
        slot->bubbleColor = rp.bubbleColor;
        snprintf(slot->name, sizeof(slot->name), "%s", rp.name);
        snprintf(slot->bubble, sizeof(slot->bubble), "%s", rp.bubble);

        int desiredModel = (rp.skin >= 0 && rp.skin <= 311) ? rp.skin : 0;
        if (!slot->ped) {
            int spawnModel = 0;
            if (desiredModel > 0 && CStreaming::HasModelLoaded(desiredModel) &&
                CModelInfo::GetModelInfo(desiredModel) && CModelInfo::GetModelInfo(desiredModel)->GetRwObject()) {
                spawnModel = desiredModel;
            } else if (desiredModel > 0 && slot->requestedSkin != desiredModel) {
                CStreaming::RequestModel(desiredModel, STRFLAG_FORCE_LOAD);
                slot->requestedSkin = desiredModel;
            }
            CBaseModelInfo *mi = CModelInfo::GetModelInfo(spawnModel);
            if (!mi || !mi->GetRwObject()) continue;

            CPed *ped = CPopulation::AddPed(PEDTYPE_CIVMALE, (uint32)spawnModel, slot->targetPos, false);
            if (!ped) continue;
            ped->SetCharCreatedBy(MISSION_CHAR);
            ped->GetPedIntelligence()->SetPedDecisionMakerType(CDecisionMakerTypes::PLAYER_DECISION_MAKER);
            ped->m_nPhysicalFlags.bNotDamagedByCollisions = true;
            slot->ped = ped;
            slot->skin = spawnModel;
            slot->curPos = slot->targetPos;
            slot->curHeading = slot->targetHeading;
        } else if (desiredModel != slot->skin) {
            if (CStreaming::HasModelLoaded(desiredModel) && CModelInfo::GetModelInfo(desiredModel) &&
                CModelInfo::GetModelInfo(desiredModel)->GetRwObject()) {
                slot->ped->SetModelIndex((uint32)desiredModel);
                slot->skin = desiredModel;
            } else if (slot->requestedSkin != desiredModel) {
                CStreaming::RequestModel(desiredModel, STRFLAG_FORCE_LOAD);
                slot->requestedSkin = desiredModel;
            }
        }

        if (!slot->ped) continue;

        // Smooth position interpolation (snap if distance > 15m)
        CVector diff = slot->targetPos - slot->curPos;
        float distSq = diff.x * diff.x + diff.y * diff.y + diff.z * diff.z;
        CVector prevPos = slot->curPos;
        if (distSq > 225.0f) {
            slot->curPos = slot->targetPos;
            slot->curHeading = slot->targetHeading;
        } else {
            slot->curPos = slot->curPos + diff * posAlpha;
            float dAng = NormaliseAngle(slot->targetHeading - slot->curHeading);
            slot->curHeading = NormaliseAngle(slot->curHeading + dAng * rotAlpha);
        }

        // Compute horizontal speed from interpolated motion + network velocity
        float moveX = (slot->curPos.x - prevPos.x) / (dt > 0.001f ? dt : 0.016f);
        float moveY = (slot->curPos.y - prevPos.y) / (dt > 0.001f ? dt : 0.016f);
        float netSpd = sqrtf(slot->vel.x * slot->vel.x + slot->vel.y * slot->vel.y) * 50.0f;
        float visSpd = sqrtf(moveX * moveX + moveY * moveY);
        float targetSpd = netSpd > visSpd ? netSpd : visSpd;
        slot->animSpeed = slot->animSpeed * 0.7f + targetSpd * 0.3f;

        CWorld::Remove(slot->ped);
        slot->ped->SetPosition(slot->curPos);
        slot->ped->SetHeading(slot->curHeading);
        CWorld::Add(slot->ped);
        slot->ped->m_fCurrentHeading = slot->curHeading;
        slot->ped->m_fDesiredHeading = slot->curHeading;
        slot->ped->m_vecMoveSpeed = slot->vel;
        slot->ped->m_nHealth = (float)slot->health;
        slot->ped->m_nArmour = (float)slot->armour;

        // Visual weapon in hand
        if (rp.weapon != slot->weapon && rp.weapon >= 0 && rp.weapon < 47) {
            slot->weapon = rp.weapon;
            slot->ped->ClearWeapons();
            if (rp.weapon > 0) {
                slot->ped->GiveWeapon((eWeaponType)rp.weapon, 9999, true);
                slot->ped->SetCurrentWeapon((eWeaponType)rp.weapon);
            }
        }

        // Smooth locomotion animation (exact proven pattern from coop.cpp)
        eMoveState animState;
        AnimationId animId;
        float rate = 1.0f;
        if (slot->animSpeed > 5.5f) {
            animState = PEDMOVE_SPRINT;
            animId = ANIM_STD_RUNFAST;
        } else if (slot->animSpeed > 2.2f) {
            animState = PEDMOVE_RUN;
            animId = ANIM_STD_RUN;
        } else if (slot->animSpeed > 0.35f) {
            animState = PEDMOVE_WALK;
            animId = ANIM_STD_WALK;
        } else {
            animState = PEDMOVE_STILL;
            animId = ANIM_STD_IDLE;
        }
        if (animState != PEDMOVE_STILL) {
            float nom = (animState == PEDMOVE_WALK) ? 1.2f : (animState == PEDMOVE_RUN ? 4.5f : 7.0f);
            rate = slot->animSpeed / nom;
            if (rate < 0.6f) rate = 0.6f;
            if (rate > 1.6f) rate = 1.6f;
        }
        slot->ped->SetMoveState(animState);
        slot->ped->m_eMoveStateAnim = animState;
        ForceAnimation(slot->ped, slot->ped->m_motionAnimGroup, animId, rate);
        slot->ped->UpdateRwMatrix();
        slot->ped->UpdateRwFrame();
    }
}

static void SyncRemoteVehicles()
{
    SampDlRemoteVehicle list[SAMP_DL_MAX_REMOTE_VEHICLES];
    int count = 0;
    SampDlPollRemoteVehicles(list, SAMP_DL_MAX_REMOTE_VEHICLES, &count);

    for (int i = 0; i < SAMP_DL_MAX_REMOTE_VEHICLES; i++) {
        if (!s_remoteVehs[i].used) continue;
        int found = 0;
        for (int j = 0; j < count; j++) {
            if (list[j].vehicleId == s_remoteVehs[i].vehicleId) { found = 1; break; }
        }
        if (!found) RemoveRemoteVeh(s_remoteVehs[i]);
    }

    for (int j = 0; j < count; j++) {
        const SampDlRemoteVehicle &rv = list[j];
        if (rv.model < 400 || rv.model > 611) continue;
        RemoteVehSlot *slot = FindOrAllocVehSlot(rv.vehicleId);
        if (!slot) continue;

        if (slot->veh && !CPools::GetVehiclePool().IsValidPtr(slot->veh)) {
            slot->veh = NULL;
            slot->model = 0;
        }
        if (!slot->veh) {
            if (!CStreaming::HasModelLoaded(rv.model)) {
                if (!slot->requested) {
                    CStreaming::RequestModel(rv.model, STRFLAG_FORCE_LOAD);
                    slot->requested = 1;
                }
                continue;
            }
            if (CModelInfo::IsVehicleModelType(rv.model) < 0) continue;
            CVehicle *veh = CCarCtrl::GetNewVehicleDependingOnCarModel((int32)rv.model, MISSION_VEHICLE);
            if (!veh) continue;
            veh->SetStatus(STATUS_ABANDONED);
            veh->SetPosition(CVector(rv.pos[0], rv.pos[1], rv.pos[2]));
            veh->SetHeading(rv.headingRad);
            CWorld::Add(veh);
            slot->veh = veh;
            slot->model = rv.model;
        } else if (rv.dirtyPos) {
            CPed *local = CWorld::Players[0].pPed;
            if (!local || local->m_pMyVehicle != slot->veh) {
                CWorld::Remove(slot->veh);
                slot->veh->SetPosition(CVector(rv.pos[0], rv.pos[1], rv.pos[2]));
                slot->veh->SetHeading(rv.headingRad);
                CWorld::Add(slot->veh);
                slot->veh->SetMoveSpeed(rv.vel[0], rv.vel[1], rv.vel[2]);
            }
        }
    }
}

static void SyncObjects()
{
    SampDlObject list[SAMP_DL_MAX_OBJECTS];
    int count = 0;
    SampDlPollObjects(list, SAMP_DL_MAX_OBJECTS, &count);

    for (int i = 0; i < SAMP_DL_MAX_OBJECTS; i++) {
        if (!s_objects[i].used) continue;
        int found = 0;
        for (int j = 0; j < count; j++) {
            if (list[j].objectId == s_objects[i].objectId) { found = 1; break; }
        }
        if (!found) RemoveServerObj(s_objects[i]);
    }

    for (int j = 0; j < count; j++) {
        const SampDlObject &so = list[j];
        if (so.model <= 0 || so.model >= 20000) continue;
        ServerObjSlot *slot = FindOrAllocObjSlot(so.objectId);
        if (!slot) continue;

        if (slot->obj && !CPools::GetObjectPool().IsValidPtr(slot->obj)) {
            slot->obj = NULL;
            slot->model = 0;
        }
        if (!slot->obj) {
            if (!CStreaming::HasModelLoaded(so.model)) {
                if (!slot->requested) {
                    CStreaming::RequestModel(so.model, STRFLAG_FORCE_LOAD);
                    slot->requested = 1;
                }
                continue;
            }
            CObject *obj = CObject::Create(so.model, true);
            if (!obj) continue;
            obj->SetPosition(CVector(so.pos[0], so.pos[1], so.pos[2]));
            obj->SetOrientation(so.rotDeg[0] * (SAMP_PI / 180.0f),
                                so.rotDeg[1] * (SAMP_PI / 180.0f),
                                so.rotDeg[2] * (SAMP_PI / 180.0f));
            CWorld::Add(obj);
            slot->obj = obj;
            slot->model = so.model;
        } else if (so.dirty) {
            CWorld::Remove(slot->obj);
            slot->obj->SetPosition(CVector(so.pos[0], so.pos[1], so.pos[2]));
            slot->obj->SetOrientation(so.rotDeg[0] * (SAMP_PI / 180.0f),
                                      so.rotDeg[1] * (SAMP_PI / 180.0f),
                                      so.rotDeg[2] * (SAMP_PI / 180.0f));
            CWorld::Add(slot->obj);
        }
    }
}

static int FindServerVehicleId(CVehicle *veh)
{
    if (!veh) return -1;
    for (int i = 0; i < SAMP_DL_MAX_REMOTE_VEHICLES; i++)
        if (s_remoteVehs[i].used && s_remoteVehs[i].veh == veh)
            return s_remoteVehs[i].vehicleId;
    return -1;
}

static void UpdateProjectedOverlays(CPlayerPed *localPed)
{
    char buf[8192];
    int n = 0;
    buf[0] = '\0';
    float sw = (float)(RsGlobal.screenWidth > 0 ? RsGlobal.screenWidth : 1280);
    float sh = (float)(RsGlobal.screenHeight > 0 ? RsGlobal.screenHeight : 720);
    CVector localPos = localPed->GetPosition();

    // Remote player nametags (N\tnx\tny\tRGB\thp\tar\tname\tid\tbubble)
    if (s_showNameTags) {
        for (int i = 0; i < SAMP_DL_MAX_REMOTE_PLAYERS && n < (int)sizeof(buf) - 256; i++) {
            const RemotePedSlot &slot = s_remotePeds[i];
            if (!slot.used || !slot.ped) continue;
            float dx = slot.curPos.x - localPos.x;
            float dy = slot.curPos.y - localPos.y;
            float dz = slot.curPos.z - localPos.z;
            float dist = sqrtf(dx * dx + dy * dy + dz * dz);
            if (dist > s_nameTagDist) continue;
            RwV3d worldPos = {slot.curPos.x, slot.curPos.y, slot.curPos.z + 1.15f};
            RwV3d scr = {0, 0, 0};
            float sx = 0, sy = 0;
            if (CSprite::CalcScreenCoors(worldPos, &scr, &sx, &sy, true, true) && scr.z > 0.1f) {
                float nx = scr.x / sw;
                float ny = scr.y / sh;
                if (nx >= -0.05f && nx <= 1.05f && ny >= -0.05f && ny <= 1.05f) {
                    unsigned int rgb = (slot.color >> 8) & 0xFFFFFFu;
                    n += snprintf(buf + n, sizeof(buf) - n, "N\t%.4f\t%.4f\t%06X\t%d\t%d\t%s\t%d\t%s\n",
                                  nx, ny, rgb, slot.health, slot.armour, slot.name, slot.playerId,
                                  slot.bubbleActive ? slot.bubble : "");
                }
            }
        }
    }

    // 3D Text Labels (L\tnx\tny\tRGB\ttext)
    SampDlLabel labels[SAMP_DL_MAX_LABELS];
    int lcount = 0;
    SampDlPollLabels(labels, SAMP_DL_MAX_LABELS, &lcount);
    for (int i = 0; i < lcount && n < (int)sizeof(buf) - 256; i++) {
        const SampDlLabel &lb = labels[i];
        float dx = lb.pos[0] - localPos.x;
        float dy = lb.pos[1] - localPos.y;
        float dz = lb.pos[2] - localPos.z;
        if (dx * dx + dy * dy + dz * dz > lb.drawDist * lb.drawDist) continue;
        RwV3d worldPos = {lb.pos[0], lb.pos[1], lb.pos[2]};
        RwV3d scr = {0, 0, 0};
        float sx = 0, sy = 0;
        if (CSprite::CalcScreenCoors(worldPos, &scr, &sx, &sy, true, true) && scr.z > 0.1f) {
            float nx = scr.x / sw;
            float ny = scr.y / sh;
            if (nx >= -0.05f && nx <= 1.05f && ny >= -0.05f && ny <= 1.05f) {
                unsigned int rgb = (lb.color >> 8) & 0xFFFFFFu;
                // Escape newlines in 3D labels with '|'
                char single[256];
                snprintf(single, sizeof(single), "%s", lb.text);
                for (int c = 0; single[c]; c++) if (single[c] == '\n') single[c] = '|';
                n += snprintf(buf + n, sizeof(buf) - n, "L\t%.4f\t%.4f\t%06X\t%s\n",
                              nx, ny, rgb, single);
            }
        }
    }

    pthread_mutex_lock(&s_uiLock);
    snprintf(s_overlayText, sizeof(s_overlayText), "%s", buf);
    pthread_mutex_unlock(&s_uiLock);
}

static void UpdateUiBuffers(const SampDlState &st)
{
    char hud[512];
    if (st.ping > 0)
        snprintf(hud, sizeof(hud), "SA-MP 0.3.DL | %s | %dms | %d online",
                 st.statusText, st.ping, st.playerCount > 0 ? st.playerCount : 1);
    else
        snprintf(hud, sizeof(hud), "SA-MP 0.3.DL | %s", st.statusText);

    char chat[4096];
    int cn = 0; chat[0] = '\0';
    for (int i = 0; i < st.chatCount && cn < (int)sizeof(chat) - 16; i++) {
        unsigned int rgb = (st.chatColors[i] >> 8) & 0xFFFFFFu;
        cn += snprintf(chat + cn, sizeof(chat) - cn, "%06X\t%s\n", rgb, st.chatLines[i]);
    }

    char killBuf[1024];
    int kn = 0; killBuf[0] = '\0';
    for (int i = 0; i < st.killCount && kn < (int)sizeof(killBuf) - 64; i++) {
        unsigned int kc = (st.kills[i].killerColor >> 8) & 0xFFFFFFu;
        unsigned int vc = (st.kills[i].victimColor >> 8) & 0xFFFFFFu;
        kn += snprintf(killBuf + kn, sizeof(killBuf) - kn, "%06X\t%s\t%d\t%06X\t%s\n",
                       kc, st.kills[i].killer, st.kills[i].weapon, vc, st.kills[i].victim);
    }

    SampDlDialog dlg;
    int dlgActive = (!st.isDownloading) && SampDlPollDialog(&dlg);
    char dlgBuf[5120];
    if (dlgActive)
        snprintf(dlgBuf, sizeof(dlgBuf), "%d\n%d\n%d\n%s\n%s\n%s\n%s",
                 dlg.seq, dlg.dialogId, dlg.style, dlg.caption, dlg.button1, dlg.button2, dlg.info);
    else
        dlgBuf[0] = '\0';

    SampDlDownloadTask task;
    int hasTask = SampDlPollDownloadTask(&task);
    char taskBuf[1200];
    if (hasTask)
        snprintf(taskBuf, sizeof(taskBuf), "%d\n%s\n%s", task.seq, task.url, task.destPath);
    else
        taskBuf[0] = '\0';

    SampDlScoreEntry scores[SAMP_DL_MAX_SCOREBOARD_PLAYERS];
    int scoreCount = 0;
    SampDlPollScoreboard(scores, SAMP_DL_MAX_SCOREBOARD_PLAYERS, &scoreCount);
    char scoreBuf[4096];
    int sn = 0; scoreBuf[0] = '\0';
    for (int i = 0; i < scoreCount && sn < (int)sizeof(scoreBuf) - 64; i++) {
        unsigned int rgb = (scores[i].color >> 8) & 0xFFFFFFu;
        sn += snprintf(scoreBuf + sn, sizeof(scoreBuf) - sn, "%d\t%06X\t%s\t%d\t%d\n",
                       scores[i].playerId, rgb, scores[i].name, scores[i].score, scores[i].ping);
    }

    SampDlTextDraw tds[SAMP_DL_MAX_TEXTDRAWS];
    int tdCount = 0;
    SampDlPollTextDraws(tds, SAMP_DL_MAX_TEXTDRAWS, &tdCount);
    char tdBuf[8192];
    int tn = 0; tdBuf[0] = '\0';
    for (int i = 0; i < tdCount && tn < (int)sizeof(tdBuf) - 256; i++) {
        unsigned int rgb = (tds[i].letterColor >> 8) & 0xFFFFFFu;
        char single[256];
        snprintf(single, sizeof(single), "%s", tds[i].text);
        for (int c = 0; single[c]; c++) if (single[c] == '\n' || single[c] == '\t') single[c] = ' ';
        tn += snprintf(tdBuf + tn, sizeof(tdBuf) - tn, "%.2f\t%.2f\t%06X\t%.2f\t%s\n",
                       tds[i].x / 640.0f, tds[i].y / 480.0f, rgb, tds[i].letterH, single);
    }

    char gtBuf[320];
    if (st.gameTextSeq > 0 && st.gameText[0])
        snprintf(gtBuf, sizeof(gtBuf), "%d\n%d\n%d\n%s",
                 st.gameTextSeq, st.gameTextTimeMs, st.gameTextStyle, st.gameText);
    else
        gtBuf[0] = '\0';

    s_isDownloading = st.isDownloading;
    s_showNameTags = st.showNameTags;
    s_nameTagDist = st.nameTagDrawDist;

    pthread_mutex_lock(&s_uiLock);
    snprintf(s_hudText, sizeof(s_hudText), "%s", hud);
    snprintf(s_chatText, sizeof(s_chatText), "%s", chat);
    snprintf(s_dialogText, sizeof(s_dialogText), "%s", dlgBuf);
    snprintf(s_scoreboardText, sizeof(s_scoreboardText), "%s", scoreBuf);
    snprintf(s_gameText, sizeof(s_gameText), "%s", gtBuf);
    snprintf(s_dlStatusText, sizeof(s_dlStatusText), "%s", st.isDownloading ? st.dlStatus : "");
    snprintf(s_dlTaskText, sizeof(s_dlTaskText), "%s", taskBuf);
    snprintf(s_killfeedText, sizeof(s_killfeedText), "%s", killBuf);
    snprintf(s_textDrawText, sizeof(s_textDrawText), "%s", tdBuf);
    pthread_mutex_unlock(&s_uiLock);
}

extern "C" void PortSampInitialise(void)
{
    const char *en = getenv("GTASA_PORT_SAMP");
    if (!en || (strcmp(en, "1") != 0 && strcmp(en, "true") != 0))
        return;
    const char *host = getenv("GTASA_PORT_SAMP_HOST");
    const char *port = getenv("GTASA_PORT_SAMP_PORT");
    const char *nick = getenv("GTASA_PORT_SAMP_NICK");
    const char *pass = getenv("GTASA_PORT_SAMP_PASS");
    if (!host || !host[0])
        return;

    snprintf(s_host, sizeof(s_host), "%s", host);
    s_port = (port && atoi(port) > 0) ? atoi(port) : 7777;
    snprintf(s_nick, sizeof(s_nick), "%s", (nick && nick[0]) ? nick : "ShYPlayer");
    snprintf(s_pass, sizeof(s_pass), "%s", pass ? pass : "");

    s_sampEnabled = 1;
    memset(s_remotePeds, 0, sizeof(s_remotePeds));
    memset(s_remoteVehs, 0, sizeof(s_remoteVehs));
    memset(s_objects, 0, sizeof(s_objects));

    mkdir(".samp_cache", 0770);
    mkdir(".samp_cache/models", 0770);
    SampDlSetCacheDir(".samp_cache/models");

    if (SampArchiveLoad("samp.saa"))
        SampArchiveExtractFile("script.img", ".samp_cache/script.img");

    fprintf(stderr, "samp-bridge: enabled for %s:%d as %s (0.3.DL-R1)\n", s_host, s_port, s_nick);
}

extern "C" void PortSampStartConnect(void)
{
    if (!s_sampEnabled || s_sampStarted) return;
    s_sampStarted = 1;
    SampDlStart(s_host, s_port, s_nick, s_pass);
}

extern "C" int PortSampIsActive(void) { return s_sampEnabled; }

extern "C" void PortSampTick(void)
{
    if (!s_sampEnabled) return;

    CPopulation::PedDensityMultiplier = 0.0f;
    CCarCtrl::CarDensityMultiplier = 0.0f;

    CPlayerPed *ped = FindPlayerPed(0);
    if (!ped) return;

    if (!s_sampStarted) PortSampStartConnect();

    if (!s_clearedInitFade) {
        s_clearedInitFade = 1;
        CTimer::EndUserPause();
        CTimer::m_UserPause = false;
        CTimer::m_CodePause = false;
        CDraw::FadeValue = 0;
        TheCamera.SetFadeColour(0, 0, 0);
        TheCamera.Fade(0.0f, CCamera::FADE_IN);
        TheCamera.ProcessFade();
    }

    float dt = CTimer::GetTimeStep() / 50.0f;
    if (dt < 0.001f) dt = 0.016f;
    if (dt > 0.2f) dt = 0.2f;

    SampDlState st;
    SampDlPoll(&st);
    UpdateUiBuffers(st);

    if (st.applyWeather) {
        CWeather::OldWeatherType = (int16)st.setWeather;
        CWeather::NewWeatherType = (int16)st.setWeather;
    }
    if (st.applyTime) CClock::SetGameClock((uint8)st.setHour, (uint8)st.setMinute, 1);
    if (st.applyInterior) {
        CGame::currArea = st.setInterior;
        ped->SetAreaCode((uint8)st.setInterior);
    }
    if (st.applyControllable) {
        if (st.controllable) CPad::GetPad(0)->EnableControlsScript();
        else CPad::GetPad(0)->DisableControlsScript();
    }
    if (st.applyCamPos)
        TheCamera.SetCamPositionForFixedMode(CVector(st.camPos[0], st.camPos[1], st.camPos[2]),
                                             CVector(0.0f, 0.0f, 0.0f));
    if (st.applyCamLook) {
        int16 style = (st.camLookStyle == 1) ? CCamera::TRANS_INTERPOLATION : CCamera::TRANS_JUMP_CUT;
        TheCamera.TakeControlNoEntity(CVector(st.camLook[0], st.camLook[1], st.camLook[2]),
                                      style, SCRIPT_CAM_CONTROL);
    }
    if (st.applyCamBehind) TheCamera.RestoreWithJumpCut();
    if (st.applyHealth) ped->m_nHealth = st.setHealth;
    if (st.applyArmour) ped->m_nArmour = st.setArmour;
    if (st.applyMoneySet) {
        CWorld::Players[0].Score = 0;
        CWorld::Players[0].DisplayScore = 0;
    }
    if (st.applyMoneyDelta) {
        CWorld::Players[0].Score += st.moneyDelta;
        CWorld::Players[0].DisplayScore = CWorld::Players[0].Score;
    }
    if (st.applyResetWeapons) ped->ClearWeapons();
    for (int i = 0; i < st.giveWeaponCount; i++) {
        if (st.giveWeaponId[i] > 0 && st.giveWeaponId[i] < 47)
            ped->GiveWeapon((eWeaponType)st.giveWeaponId[i],
                            (UInt32)(st.giveWeaponAmmo[i] > 0 ? st.giveWeaponAmmo[i] : 0), true);
    }
    if (st.applyArmedWeapon && st.armedWeapon >= 0 && st.armedWeapon < 47)
        ped->SetCurrentWeapon((eWeaponType)st.armedWeapon);
    if (st.applySkin && st.setSkin >= 0 && st.setSkin <= 311) {
        s_pendingLocalSkin = st.setSkin;
        CStreaming::RequestModel(st.setSkin, STRFLAG_FORCE_LOAD);
    }
    if (s_pendingLocalSkin >= 0 && CStreaming::HasModelLoaded(s_pendingLocalSkin) &&
        CModelInfo::GetModelInfo(s_pendingLocalSkin) && CModelInfo::GetModelInfo(s_pendingLocalSkin)->GetRwObject()) {
        ped->SetModelIndex((uint32)s_pendingLocalSkin);
        s_pendingLocalSkin = -1;
    }
    if (st.applyPos) {
        float z = st.setPos[2];
        if (st.applyPosFindZ) {
            bool found = false;
            float gz = CWorld::FindGroundZFor3DCoord(st.setPos[0], st.setPos[1], z + 50.0f, &found, NULL);
            if (found) z = gz + 1.2f;
        }
        CWorld::Remove(ped);
        ped->SetPosition(CVector(st.setPos[0], st.setPos[1], z));
        CWorld::Add(ped);
    }
    if (st.applyRot) {
        float rad = st.setRot * (SAMP_PI / 180.0f);
        ped->SetHeading(rad);
        ped->m_fCurrentHeading = rad;
        ped->m_fDesiredHeading = rad;
    }

    if (st.connState >= SAMP_STATE_CONNECTED) {
        SyncRemotePlayers(dt);
        SyncRemoteVehicles();
        SyncObjects();
        UpdateProjectedOverlays(ped);
    }

    unsigned int now = CTimer::GetTimeInMilliseconds();
    if (st.connState == SAMP_STATE_SPAWNED && now - s_lastSyncMs >= 40) {
        s_lastSyncMs = now;
        int wep = ped->GetWeapon() ? (int)ped->GetWeapon()->GetWeaponType() : 0;
        CVehicle *myVeh = ped->m_pMyVehicle;
        int srvVehId = myVeh ? FindServerVehicleId(myVeh) : -1;
        if (myVeh && myVeh->pDriver == ped && srvVehId >= 0) {
            const CVector &vp = myVeh->GetPosition();
            float p[3] = {vp.x, vp.y, vp.z};
            float vel[3] = {myVeh->m_vecMoveSpeed.x, myVeh->m_vecMoveSpeed.y, myVeh->m_vecMoveSpeed.z};
            SampDlSendLocalInCar(srvVehId, p, myVeh->GetHeading(), myVeh->m_nHealth,
                                 ped->GetHealth(), ped->m_nArmour, vel, wep);
        } else {
            CPad *pad = CPad::GetPad(0);
            uint16_t lr = (uint16_t)(pad ? pad->NewState.LeftStickX : 0);
            uint16_t ud = (uint16_t)(pad ? pad->NewState.LeftStickY : 0);
            uint16_t keys = 0;
            if (pad) {
                if (pad->NewState.ButtonSquare) keys |= 8;   // KEY_SPRINT
                if (pad->NewState.ButtonTriangle) keys |= 32; // KEY_JUMP
                if (pad->NewState.ButtonCross) keys |= 4;     // KEY_FIRE
                if (pad->NewState.RightShoulder1) keys |= 128; // KEY_HANDBRAKE / AIM
                if (pad->NewState.ShockButtonL) keys |= 2;    // KEY_CROUCH
            }
            int spAction = ped->m_nPedFlags.bIsDucking ? 1 : 0;
            const CVector &pos = ped->GetPosition();
            float p[3] = {pos.x, pos.y, pos.z};
            float vel[3] = {ped->m_vecMoveSpeed.x, ped->m_vecMoveSpeed.y, ped->m_vecMoveSpeed.z};
            SampDlSendLocalOnFoot(p, ped->GetHeading(), ped->GetHealth(), ped->m_nArmour, vel, wep,
                                  spAction, lr, ud, keys);
        }
    }
}

extern "C" void PortSampChat(const char *text)
{
    if (!s_sampEnabled || !text || !text[0]) return;
    SampDlSendChat(text);
}

extern "C" void PortSampSpawnNow(void)
{
    if (!s_sampEnabled) return;
    s_sentAutoSpawn = 1;
    SampDlSendSpawn();
}

static void CopyUiBuffer(const char *src, char *out, int size)
{
    if (!out || size <= 0) return;
    if (!s_sampEnabled) { out[0] = '\0'; return; }
    pthread_mutex_lock(&s_uiLock);
    snprintf(out, size, "%s", src);
    pthread_mutex_unlock(&s_uiLock);
}

extern "C" void PortSampHud(char *out, int size) { CopyUiBuffer(s_hudText, out, size); }
extern "C" void PortSampChatLines(char *out, int size) { CopyUiBuffer(s_chatText, out, size); }
extern "C" void PortSampDialog(char *out, int size) { CopyUiBuffer(s_dialogText, out, size); }
extern "C" void PortSampScoreboard(char *out, int size) { CopyUiBuffer(s_scoreboardText, out, size); }
extern "C" void PortSampGameText(char *out, int size) { CopyUiBuffer(s_gameText, out, size); }
extern "C" void PortSampOverlays(char *out, int size) { CopyUiBuffer(s_overlayText, out, size); }
extern "C" void PortSampDownloadStatus(char *out, int size) { CopyUiBuffer(s_dlStatusText, out, size); }
extern "C" void PortSampDownloadTask(char *out, int size) { CopyUiBuffer(s_dlTaskText, out, size); }
extern "C" void PortSampKillfeed(char *out, int size) { CopyUiBuffer(s_killfeedText, out, size); }
extern "C" void PortSampTextDraws(char *out, int size) { CopyUiBuffer(s_textDrawText, out, size); }

extern "C" void PortSampDownloadDone(int seq, int success)
{
    if (!s_sampEnabled) return;
    SampDlCompleteDownloadTask(seq, success);
}

extern "C" void PortSampDialogRespond(int dialogId, int button, int listItem, const char *input)
{
    if (!s_sampEnabled) return;
    SampDlSendDialogResponse(dialogId, button, listItem, input);
    pthread_mutex_lock(&s_uiLock);
    s_dialogText[0] = '\0';
    pthread_mutex_unlock(&s_uiLock);
}
