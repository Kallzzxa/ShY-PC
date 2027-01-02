// Bridges the standalone SA-MP 0.3.DL-R1 network module (samp_dl.cpp) into ShY-PC's
// C++98 game objects with:
//  - Native 0.3.DL custom model loading (skins 20001..30000 & objects -1000..-30000
//    loaded from .samp_cache/models/ into dynamic CModelInfo slots 20000..20511)
//  - Smooth position/heading interpolation for remote players & remote vehicles
//  - Locomotion animations + driver/passenger vehicle seating animations + weapons
//  - Projected 3D nametags/HP/armour/chatbubbles, 3D text labels, 2D textdraws, killfeed
//  - Server objects (+ MoveObject/StopObject), pickups, checkpoints, RemoveBuildingForPlayer
//  - PutPlayerInVehicle / RemovePlayerFromVehicle
#include "samp_bridge.h"
#include "samp_anims.h"
#include "samp_archive.h"
#include "samp_dl.h"

#include "Animation/AnimBlendAssociation.h"
#include "Animation/AnimBlendHierarchy.h"
#include "Animation/AnimManager.h"
#include "Animation/RpAnimBlend.h"
#include "Buildings/Building.h"
#include "Control/carctrl.h"
#include "Control/pickups.h"
#include "Core/Camera.h"
#include "Core/Clock.h"
#include "Core/FileLoader.h"
#include "Core/Game.h"
#include "Core/Pad.h"
#include "Core/Pools.h"
#include "Core/Timer.h"
#include "Core/World.h"
#include "Core/player.h"
#include "Core/zones.h"
#include "FrontEnd/hud.h"
#include "ModelInfo/AtomicModelInfo.h"
#include "ModelInfo/ModelInfo.h"
#include "ModelInfo/PedModelInfo.h"
#include "ModelInfo/VehicleModelInfo.h"
#include "Objects/CutsceneObject.h"
#include "Objects/DummyObject.h"
#include "Objects/Object.h"
#include "Peds/Ped.h"
#include "Peds/PedIntelligence.h"
#include "Peds/PedType.h"
#include "Peds/PlayerPed.h"
#include "Peds/copped.h"
#include "Peds/population.h"
#include "Renderer/Draw.h"
#include "Renderer/Sprite.h"
#include "Renderer/Streaming.h"
#include "Renderer/specialfx.h"
#include "Renderer/weather.h"
#include "RwStuff/TxdStore.h"
#include "Task/TaskAnims.h"
#include "Vehicles/Vehicle.h"
#include "Weapons/Weapon.h"
#include "Weapons/WeaponInfo.h"
#include "skeleton/skeleton.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const float SAMP_PI = 3.14159265f;
static const float SAMP_TWO_PI = 6.28318530f;

static int s_sampEnabled = 0;
static int s_sampStarted = 0;
static int s_sentAutoSpawn = 0;
static int s_clearedInitFade = 0;
static int s_pendingLocalSkin = -1;
static int s_isDownloading = 0;
static int s_showNameTags = 1;
static int s_useCJWalk = 0;
static int s_mapRevealed = 0;
static int s_lastCustomModelsVer = -1;
static int s_scriptCamActive = 0;
static int s_scriptCamStyle = 2;
static int s_scriptCamDirty = 0;
static int s_wasPreSpawnFrozen = 0;
static int s_pendingCamBehind = 0;
static CVector s_scriptCamPos(1093.0f, -2036.0f, 90.0f);
static CVector s_scriptCamLook(384.0f, -1557.0f, 20.0f);
static CVector s_scriptCamLoadedPos(0.0f, 0.0f, -9999.0f);
static float s_nameTagDist = 70.0f;
static unsigned int s_lastSyncMs = 0;
static unsigned int s_lastAimSyncMs = 0;
static char s_host[128];
static int s_port = 7777;
static char s_nick[32];
static char s_pass[64];

static pthread_mutex_t s_uiLock = PTHREAD_MUTEX_INITIALIZER;
static char s_hudText[512];
static char s_chatText[4096];
static char s_dialogText[5120];
static char s_scoreboardText[49152];
static char s_gameText[320];
static char s_overlayText[16384];
static char s_dlStatusText[256];
static char s_dlTaskText[1200];
static char s_killfeedText[1024];
static char s_textDrawText[24576];

struct CustomModelSlot {
    int used;
    int serverId;
    int baseModel;
    int gtaModel;
    int txdSlot;
    int isPed;
    int failed;
};
static CustomModelSlot s_customSlots[NUM_CUSTOM_MODEL_INFOS];
static int s_nextCustomSlot = 0;

struct RemotePedSlot {
    int used;
    int playerId;
    int skin;
    int requestedSkin;
    int weapon;
    int health;
    int armour;
    int inVehicleId;
    int seatId;
    uint32_t color;
    char name[SAMP_DL_NAME_LEN];
    char bubble[148];
    uint32_t bubbleColor;
    int bubbleActive;
    int paused;
    CVector curPos;
    CVector targetPos;
    CVector vel;
    CVector speedFromError;
    float curHeading;
    float targetHeading;
    float targetQuat[4]; // w, x, y, z (SA-MP wire conjugate quaternion)
    float animSpeed;
    uint32_t lastSyncSeq;
    uint32_t appliedPackedAnim;
    int lastBlendGrp;
    int lastBlendAnim;
    uint32_t lastAnimSeq;
    uint32_t lastClearAnimSeq;
    int customAnimActive;
    int customAnimLoop;
    float customAnimDelta;
    char customAnimLib[24];
    char customAnimName[32];
    CAnimBlendHierarchy *namedHier;
    int namedLoop;
    uint32_t namedStartMs;
    uint32_t namedDurationMs;
    CPed *ped;
};
static RemotePedSlot s_remotePeds[SAMP_DL_MAX_REMOTE_PLAYERS];

struct RemoteVehSlot {
    int used;
    int vehicleId;
    int model;
    int requested;
    int driverId;
    CVector curPos;
    CVector targetPos;
    CVector vel;
    float targetQuat[4]; // w, x, y, z (SA-MP wire conjugate quaternion)
    float curHeading;
    float targetHeading;
    uint32_t lastSyncSeq;
    uint32_t lastTouchTickMs;
    CVehicle *veh;
};
static RemoteVehSlot s_remoteVehs[SAMP_DL_MAX_REMOTE_VEHICLES];

struct ServerObjSlot {
    int used;
    int objectId;
    int model;
    int requested;
    int moving;
    CVector curPos;
    CVector curRotDeg;
    CVector moveTarget;
    CVector moveRotDeg;
    float moveSpeed;
    CObject *obj;
};
static ServerObjSlot s_objects[SAMP_DL_MAX_OBJECTS];

struct ServerPickupSlot {
    int used;
    int pickupId;
    int model;
    int gtaIndex;
};
static ServerPickupSlot s_pickups[SAMP_DL_MAX_PICKUPS];

static int s_normalCpActive = 0;
static int s_raceCpActive = 0;
static unsigned int s_lastForceLoadMs = 0;

static float NormaliseAngle(float a)
{
    while (a > SAMP_PI) a -= SAMP_TWO_PI;
    while (a < -SAMP_PI) a += SAMP_TWO_PI;
    return a;
}

static int FindCustomGtaModel(int serverId)
{
    for (int i = 0; i < NUM_CUSTOM_MODEL_INFOS; i++) {
        if (s_customSlots[i].used && !s_customSlots[i].failed && s_customSlots[i].serverId == serverId)
            return s_customSlots[i].gtaModel;
    }
    return -1;
}

static int ResolvePedModel(int stockSkin, int customSkin)
{
    if (customSkin > 20000) {
        int gta = FindCustomGtaModel(customSkin);
        if (gta >= NUM_STOCK_MODEL_INFOS)
            return gta;
    }
    if (stockSkin > 20000) {
        int gta = FindCustomGtaModel(stockSkin);
        if (gta >= NUM_STOCK_MODEL_INFOS)
            return gta;
    }
    return (stockSkin >= 0 && stockSkin <= 311) ? stockSkin : 0;
}

static int ResolveObjectModel(int serverModel)
{
    if (serverModel <= -1000) {
        int gta = FindCustomGtaModel(serverModel);
        if (gta >= NUM_STOCK_MODEL_INFOS)
            return gta;
        return -1;
    }
    return (serverModel > 0 && serverModel < NUM_STOCK_MODEL_INFOS) ? serverModel : -1;
}

static void SyncCustomModels(int version)
{
    if (version == s_lastCustomModelsVer)
        return;
    s_lastCustomModelsVer = version;

    static SampDlCustomModel list[SAMP_DL_MAX_CUSTOM_MODELS];
    int count = 0;
    SampDlPollCustomModels(list, SAMP_DL_MAX_CUSTOM_MODELS, &count);

    int loadedThisTick = 0;
    for (int i = 0; i < count && loadedThisTick < 2; i++) {
        const SampDlCustomModel &cm = list[i];
        if (!cm.ready) continue;
        int exists = 0;
        for (int s = 0; s < NUM_CUSTOM_MODEL_INFOS; s++) {
            if (s_customSlots[s].used && s_customSlots[s].serverId == cm.serverId) {
                exists = 1;
                break;
            }
        }
        if (exists) continue;
        if (s_nextCustomSlot >= NUM_CUSTOM_MODEL_INFOS) break;

        int isPed = (cm.type == 1) ? 1 : 0;
        if (cm.baseModel < 0 || cm.baseModel >= NUM_STOCK_MODEL_INFOS) continue;
        CBaseModelInfo *baseMi = CModelInfo::GetModelInfo(cm.baseModel);
        if (!baseMi) continue;

        int slotIdx = s_nextCustomSlot++;
        int gtaModel = NUM_STOCK_MODEL_INFOS + slotIdx;
        CustomModelSlot &slot = s_customSlots[slotIdx];
        memset(&slot, 0, sizeof(slot));
        slot.used = 1;
        slot.serverId = cm.serverId;
        slot.baseModel = cm.baseModel;
        slot.gtaModel = gtaModel;
        slot.isPed = isPed;
        slot.txdSlot = -1;

        char txdName[24];
        snprintf(txdName, sizeof(txdName), "cm_%08X", cm.txdCrc);
        int32 txdSlot = CTxdStore::FindTxdSlot(txdName);
        if (txdSlot == -1) {
            txdSlot = CTxdStore::AddTxdSlot(txdName);
            if (txdSlot == -1 || !CTxdStore::LoadTxd(txdSlot, cm.txdPath)) {
                fprintf(stderr, "samp-dl: failed loading custom TXD %s for model %d\n", cm.txdPath, cm.serverId);
                slot.failed = 1;
                continue;
            }
        }
        CTxdStore::AddRef(txdSlot);
        slot.txdSlot = txdSlot;

        CBaseModelInfo *newMi = NULL;
        if (isPed) {
            CPedModelInfo *pmi = CModelInfo::AddPedModel(gtaModel);
            if (!pmi) { slot.failed = 1; continue; }
            if (baseMi->GetModelType() == MI_TYPE_PED) {
                CPedModelInfo *bp = (CPedModelInfo *)baseMi;
                pmi->SetMotionAnimGroup(bp->GetMotionAnimGroup());
                pmi->SetDefaultPedType(bp->GetDefaultPedType());
                pmi->SetDefaultPedStats(bp->GetDefaultPedStats());
                pmi->SetRace(bp->GetRace());
                pmi->SetRadioStations(bp->GetFirstRadioStation(), bp->GetSecondRadioStation());
                pmi->SetAudioPedType(bp->GetAudioPedType());
                pmi->SetFirstVoice(bp->GetFirstVoice());
                pmi->SetLastVoice(bp->GetLastVoice());
            }
            newMi = pmi;
        } else {
            CAtomicModelInfo *ami = CModelInfo::AddAtomicModel(gtaModel);
            if (!ami) { slot.failed = 1; continue; }
            float lod = baseMi->GetLodDistanceUnscaled();
            ami->SetLodDistance(lod > 1.0f ? lod : 200.0f);
            newMi = ami;
        }

        char mdlName[24];
        snprintf(mdlName, sizeof(mdlName), "mdl_%d", cm.serverId);
        newMi->SetModelName(mdlName);
        newMi->SetTexDictionary(txdName);
        if (baseMi->HasColModel())
            newMi->SetColModel(&baseMi->GetColModel(), false);

        RwStream *stream = RwStreamOpen(rwSTREAMFILENAME, rwSTREAMREAD, cm.dffPath);
        if (!stream) {
            fprintf(stderr, "samp-dl: failed opening custom DFF %s for model %d\n", cm.dffPath, cm.serverId);
            slot.failed = 1;
            continue;
        }
        CTxdStore::PushCurrentTxd();
        CTxdStore::SetCurrentTxd(txdSlot);
        bool ok = isPed ? CFileLoader::LoadClumpFile(stream, (uint32)gtaModel)
                        : CFileLoader::LoadAtomicFile(stream, (uint32)gtaModel);
        CTxdStore::PopCurrentTxd();
        RwStreamClose(stream, NULL);

        if (!ok || !newMi->GetRwObject()) {
            fprintf(stderr, "samp-dl: failed parsing custom DFF %s for model %d\n", cm.dffPath, cm.serverId);
            slot.failed = 1;
            continue;
        }

        CStreaming::ms_aInfoForModel[gtaModel].SetStatus(STRINFO_LOADED);
        CStreaming::ms_aInfoForModel[gtaModel].SetFlag(STRFLAG_DONTDELETE);
        loadedThisTick++;
        fprintf(stderr, "samp-dl: loaded custom %s %d (base %d) -> slot %d\n",
                isPed ? "skin" : "object", cm.serverId, cm.baseModel, gtaModel);
    }
    if (loadedThisTick == 2)
        s_lastCustomModelsVer = -1; // keep draining next tick without hitching frame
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

static void DriverAnimation(CVehicle *veh, AssocGroupId &group, AnimationId &animId)
{
    group = ANIM_STD_PED;
    animId = ANIM_STD_CAR_SIT;
    if (veh && veh->GetRideAnimData()) {
        group = veh->GetRideAnimData()->m_animGroup;
        animId = ANIM_BIKE_RIDE;
    } else if (veh && veh->GetBaseVehicleType() == VEHICLE_TYPE_BOAT) {
        animId = ANIM_STD_BOAT_DRIVE;
    } else if (veh && veh->m_nVehicleFlags.bLowVehicle) {
        animId = ANIM_STD_CAR_SIT_LO;
    }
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
    slot.inVehicleId = -1;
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
    slot.driverId = -1;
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
            s_remotePeds[i].inVehicleId = -1;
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
            s_remoteVehs[i].driverId = -1;
            return &s_remoteVehs[i];
        }
    }
    return NULL;
}

static CVehicle *FindVehicleByServerId(int vehicleId)
{
    if (vehicleId < 0) return NULL;
    for (int i = 0; i < SAMP_DL_MAX_REMOTE_VEHICLES; i++) {
        if (s_remoteVehs[i].used && s_remoteVehs[i].vehicleId == vehicleId &&
            s_remoteVehs[i].veh && CPools::GetVehiclePool().IsValidPtr(s_remoteVehs[i].veh))
            return s_remoteVehs[i].veh;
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

// Exact ReSAMP GameQuaternion.cpp (SA-MP wire quaternion is conjugate of standard, w >= 0)
static float SampQuatTerm(float fTerm, float fSign)
{
    float f = sqrtf(fTerm < 0.0f ? 0.0f : fTerm) * 0.5f;
    return fSign < 0.0f ? -f : f;
}

static void SampQuatNorm(float q[4])
{
    float len = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (len < 0.000001f) { q[0] = 1.0f; q[1] = q[2] = q[3] = 0.0f; return; }
    q[0] /= len; q[1] /= len; q[2] /= len; q[3] /= len;
}

static void SampQuatFromMatrix(const CMatrix &mat, float q[4])
{
    const CVector &r = mat.GetRight();
    const CVector &u = mat.GetForward();
    const CVector &a = mat.GetUp();
    q[0] = SampQuatTerm(r.x + u.y + a.z + 1.0f, 1.0f);
    q[1] = SampQuatTerm(r.x + 1.0f - u.y - a.z, a.y - u.z);
    q[2] = SampQuatTerm(1.0f - r.x + u.y - a.z, r.z - a.x);
    q[3] = SampQuatTerm(1.0f - r.x - u.y + a.z, u.x - r.y);
    SampQuatNorm(q);
}

static void SampQuatToMatrix(const float q[4], CMatrix &mat)
{
    float w = q[0], x = q[1], y = q[2], z = q[3];
    float ww = w * w, xx = x * x, yy = y * y, zz = z * z;
    mat.GetRight() = CVector(xx - yy - zz + ww, 2.0f * (x * y - w * z), 2.0f * (w * y + x * z));
    mat.GetForward() = CVector(2.0f * (w * z + x * y), yy - xx - zz + ww, 2.0f * (y * z - w * x));
    mat.GetUp() = CVector(2.0f * (x * z - w * y), 2.0f * (w * x + y * z), zz - (xx + yy) + ww);
}

static void SampQuatSlerp(const float a[4], const float bIn[4], float t, float out[4])
{
    float b[4] = {bIn[0], bIn[1], bIn[2], bIn[3]};
    float fCos = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    if (fCos < 0.0f) { fCos = -fCos; b[0] = -b[0]; b[1] = -b[1]; b[2] = -b[2]; b[3] = -b[3]; }
    float fA, fB;
    if (fCos > 0.9999f) {
        fA = 1.0f - t;
        fB = t;
    } else {
        if (fCos > 1.0f) fCos = 1.0f;
        float fTheta = acosf(fCos);
        float fSin = sinf(fTheta);
        if (fSin < 0.00001f) { fA = 1.0f - t; fB = t; }
        else { float fInv = 1.0f / fSin; fA = sinf((1.0f - t) * fTheta) * fInv; fB = sinf(t * fTheta) * fInv; }
    }
    out[0] = a[0] * fA + b[0] * fB;
    out[1] = a[1] * fA + b[1] * fB;
    out[2] = a[2] * fA + b[2] * fB;
    out[3] = a[3] * fA + b[3] * fB;
    SampQuatNorm(out);
}

static CVector SampRotatedZ(const CVector &vec, float fAngle)
{
    float s = sinf(fAngle), c = cosf(fAngle);
    return CVector(vec.x * c - vec.y * s, vec.x * s + vec.y * c, vec.z);
}

static float SampGetRotationLag()
{
    // Exact ReSAMP: powf(0.75f, CTimer::GetTimeStep() / 0.5f)
    float ts = CTimer::GetTimeStep();
    if (ts < 0.01f) ts = 0.01f;
    if (ts > 5.0f) ts = 5.0f;
    return powf(0.75f, ts / 0.5f);
}

static CVector SampGetStandingSpeed(CPed *ped, float fHeight)
{
    const float FALL_HEIGHT = 0.05f;
    bool bFalls = !ped->GetIsStanding() && ped->GetPosition().z > fHeight + FALL_HEIGHT;
    return CVector(0.0f, 0.0f, (bFalls && ped->GetMoveSpeed().z < 0.0f) ? ped->GetMoveSpeed().z : 0.0f);
}

static void SyncRemoteVehicles(float dt)
{
    (void)dt;
    static SampDlRemoteVehicle list[SAMP_DL_MAX_REMOTE_VEHICLES];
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

    const float SYNC_MOST_AHEAD_MS = 300.0f;
    const float SYNC_LEAST_ERROR = 0.05f;
    const float SPEED_FROM_ERROR = 0.1f, MOST_SPEED_FROM_ERROR = 0.4f, SPEED_LEFT = 0.5f;
    const float TELEPORT_DISTANCE = 15.0f, SPEED_FROM_ERROR_UPDATE = 0.06f;
    const float MOST_SLOPE = 0.35f, FREE_HEIGHT = 0.2f;
    const uint32_t PAUSED_MS = 1000, TOUCHES_FOR_MS = 300;
    uint32_t nowMs = SampDlNowMs();
    float rotLag = SampGetRotationLag();
    float ts = CTimer::GetTimeStep();
    if (ts < 0.01f) ts = 0.01f;
    if (ts > 5.0f) ts = 5.0f;

    CPed *local = CWorld::Players[0].pPed;
    for (int j = 0; j < count; j++) {
        const SampDlRemoteVehicle &rv = list[j];
        if (rv.model < 400 || rv.model > 611) continue;
        RemoteVehSlot *slot = FindOrAllocVehSlot(rv.vehicleId);
        if (!slot) continue;

        if (slot->veh && !CPools::GetVehiclePool().IsValidPtr(slot->veh)) {
            slot->veh = NULL;
            slot->model = 0;
        }
        slot->driverId = rv.driverId;
        slot->targetPos = CVector(rv.pos[0], rv.pos[1], rv.pos[2]);
        slot->vel = CVector(rv.vel[0], rv.vel[1], rv.vel[2]);
        slot->targetQuat[0] = rv.quat[0]; slot->targetQuat[1] = rv.quat[1];
        slot->targetQuat[2] = rv.quat[2]; slot->targetQuat[3] = rv.quat[3];
        SampQuatNorm(slot->targetQuat);
        slot->targetHeading = rv.headingRad;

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
            if (rv.color1 >= 0) veh->m_colour1 = (uint8)rv.color1;
            if (rv.color2 >= 0) veh->m_colour2 = (uint8)rv.color2;
            veh->AllocateMatrix();
            veh->SetPosition(slot->targetPos);
            if (veh->m_pMat) SampQuatToMatrix(slot->targetQuat, *veh->m_pMat);
            CWorld::Add(veh);
            slot->veh = veh;
            slot->model = rv.model;
            slot->curPos = slot->targetPos;
            slot->curHeading = slot->targetHeading;
            slot->lastSyncSeq = rv.syncSeq;
        } else if (!local || local->m_pMyVehicle != slot->veh) {
            CVehicle *veh = slot->veh;
            bool bUpdate = (rv.syncSeq != slot->lastSyncSeq);
            if (bUpdate) slot->lastSyncSeq = rv.syncSeq;

            veh->m_nHealth = rv.health > 0.0f ? rv.health : 1000.0f;
            veh->m_nVehicleFlags.bSirenOrAlarm = (rv.sirenOn != 0);

            // Only actively drive-sync vehicles that have a driver packet
            if (rv.driverId >= 0) {
                // Exact ReSAMP GetDrivenPlace
                CVector placePos = slot->targetPos;
                CVector placeSpeed(0.0f, 0.0f, 0.0f);
                CMatrix placeMat;
                SampQuatToMatrix(slot->targetQuat, placeMat);
                if (slot->vel.x != 0.0f || slot->vel.y != 0.0f || slot->vel.z != 0.0f) {
                    float fAhead = float(int32_t(nowMs - rv.lastRecvTickMs)) + rv.lateMs;
                    if (fAhead < 0.0f) fAhead = 0.0f;
                    float clampedAhead = (fAhead < SYNC_MOST_AHEAD_MS) ? fAhead : SYNC_MOST_AHEAD_MS;
                    float fSteps = clampedAhead * (50.0f / 1000.0f);
                    float fAngle = rv.turnSpeed * fSteps;
                    CVector vecAhead = SampRotatedZ(slot->vel, fAngle * 0.5f) * fSteps;
                    int32 vtype = veh->GetBaseVehicleType();
                    if (vtype != VEHICLE_TYPE_PLANE && vtype != VEHICLE_TYPE_HELI) {
                        float fMostH = vecAhead.Magnitude2D() * MOST_SLOPE + FREE_HEIGHT;
                        if (vecAhead.z < -fMostH) vecAhead.z = -fMostH;
                        if (vecAhead.z > fMostH) vecAhead.z = fMostH;
                    }
                    placePos = placePos + vecAhead;
                    placeMat.GetRight() = SampRotatedZ(placeMat.GetRight(), fAngle);
                    placeMat.GetForward() = SampRotatedZ(placeMat.GetForward(), fAngle);
                    placeMat.GetUp() = SampRotatedZ(placeMat.GetUp(), fAngle);
                    if (fAhead <= SYNC_MOST_AHEAD_MS)
                        placeSpeed = SampRotatedZ(slot->vel, fAngle);
                }

                // Exact ReSAMP UpdateInCarPosition
                if (bUpdate || (nowMs - rv.lastRecvTickMs) <= PAUSED_MS) {
                    CVector vecDelta = placePos - veh->GetPosition();
                    float dzAbs = fabsf(vecDelta.z);
                    int32 vtype = veh->GetBaseVehicleType();
                    float fMaxZ = ((vtype == VEHICLE_TYPE_PLANE || vtype == VEHICLE_TYPE_HELI || vtype == VEHICLE_TYPE_BOAT) ? 2.0f : 0.5f)
                                  + fabsf(placePos.z - slot->targetPos.z);
                    bool bHeld = veh->GetHasHitWall() || veh->GetIsStuck();
                    bool bFar = vecDelta.Magnitude2D() > TELEPORT_DISTANCE;
                    if (bUpdate && (bFar || dzAbs > fMaxZ)) {
                        CVector vecTo = placePos;
                        if (!bFar && !bHeld)
                            vecTo = vecTo - CVector(vecDelta.x, vecDelta.y, 0.0f);
                        veh->SetPosition(vecTo);
                        veh->SetMoveSpeed(placeSpeed);
                    } else {
                        if (local && (veh->GetHasCollidedWith(local) || (local->m_pMyVehicle && veh->GetHasCollidedWith(local->m_pMyVehicle))))
                            slot->lastTouchTickMs = nowMs;
                        bool touchingOurs = slot->lastTouchTickMs && (nowMs - slot->lastTouchTickMs) < TOUCHES_FOR_MS;
                        CVector vecSpeed = veh->GetMoveSpeed();
                        if (!touchingOurs) {
                            float fErr = vecDelta.Magnitude2D();
                            CVector vecWanted = placeSpeed;
                            if (fErr > SYNC_LEAST_ERROR) {
                                float k = MOST_SPEED_FROM_ERROR / fErr;
                                if (SPEED_FROM_ERROR < k) k = SPEED_FROM_ERROR;
                                vecWanted = vecWanted + vecDelta * k;
                            }
                            float fLeft = (bUpdate && bHeld) ? 0.0f : powf(SPEED_LEFT, ts);
                            vecSpeed.x = vecWanted.x + (vecSpeed.x - vecWanted.x) * fLeft;
                            vecSpeed.y = vecWanted.y + (vecSpeed.y - vecWanted.y) * fLeft;
                        } else if (bUpdate) {
                            vecSpeed.x = placeSpeed.x + vecDelta.x * SPEED_FROM_ERROR_UPDATE;
                            vecSpeed.y = placeSpeed.y + vecDelta.y * SPEED_FROM_ERROR_UPDATE;
                        }
                        if (bUpdate)
                            vecSpeed.z = placeSpeed.z + (dzAbs > SYNC_LEAST_ERROR ? vecDelta.z * SPEED_FROM_ERROR_UPDATE : 0.0f);
                        veh->SetMoveSpeed(vecSpeed);
                    }
                }

                // Exact ReSAMP UpdateVehicleRotation (clamp turn speed + full 3D quaternion SLERP)
                CVector vt = veh->GetTurnSpeed();
                if (vt.x < -0.02f) vt.x = -0.02f; else if (vt.x > 0.02f) vt.x = 0.02f;
                if (vt.y < -0.02f) vt.y = -0.02f; else if (vt.y > 0.02f) vt.y = 0.02f;
                if (vt.z < -0.02f) vt.z = -0.02f; else if (vt.z > 0.02f) vt.z = 0.02f;
                veh->SetTurnSpeed(vt);

                veh->AllocateMatrix();
                if (veh->m_pMat) {
                    float qCur[4], qTo[4], qOut[4];
                    SampQuatFromMatrix(*veh->m_pMat, qCur);
                    SampQuatFromMatrix(placeMat, qTo);
                    SampQuatSlerp(qTo, qCur, rotLag, qOut);
                    SampQuatToMatrix(qOut, *veh->m_pMat);
                    veh->UpdateRwMatrix();
                    veh->UpdateRwFrame();
                }
            }
            slot->curPos = veh->GetPosition();
            slot->curHeading = veh->GetHeading();
        }
    }
}

static void SyncRemotePlayers(float dt)
{
    (void)dt;
    static SampDlRemotePlayer list[SAMP_DL_MAX_REMOTE_PLAYERS];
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

    const uint32_t SYNC_GOES_ON_MS = 500;
    const uint32_t SYNC_OVER_MS = 3000;
    const float SYNC_LEAST_ERROR = 0.05f;
    const float SPEED_FROM_ERROR = 0.15f;
    uint32_t nowMs = SampDlNowMs();
    float rotLag = SampGetRotationLag();
    CPed *localPed = CWorld::Players[0].pPed;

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
        slot->inVehicleId = rp.inVehicleId;
        slot->seatId = rp.seatId;
        slot->targetPos = CVector(rp.pos[0], rp.pos[1], rp.pos[2]);
        slot->vel = CVector(rp.vel[0], rp.vel[1], rp.vel[2]);
        slot->targetQuat[0] = rp.quat[0]; slot->targetQuat[1] = rp.quat[1];
        slot->targetQuat[2] = rp.quat[2]; slot->targetQuat[3] = rp.quat[3];
        SampQuatNorm(slot->targetQuat);
        slot->targetHeading = rp.headingRad;
        slot->bubbleActive = rp.bubbleActive;
        slot->bubbleColor = rp.bubbleColor;
        snprintf(slot->name, sizeof(slot->name), "%s", rp.name);
        snprintf(slot->bubble, sizeof(slot->bubble), "%s", rp.bubble);

        int desiredModel = ResolvePedModel(rp.skin, rp.customSkin);
        if (!slot->ped) {
            int spawnModel = 0;
            if (desiredModel > 0 && CStreaming::HasModelLoaded(desiredModel) &&
                CModelInfo::GetModelInfo(desiredModel) && CModelInfo::GetModelInfo(desiredModel)->GetRwObject()) {
                spawnModel = desiredModel;
            } else if (desiredModel > 0 && desiredModel < NUM_STOCK_MODEL_INFOS && slot->requestedSkin != desiredModel) {
                CStreaming::RequestModel(desiredModel, STRFLAG_FORCE_LOAD);
                slot->requestedSkin = desiredModel;
            }
            CBaseModelInfo *mi = CModelInfo::GetModelInfo(spawnModel);
            if (!mi || !mi->GetRwObject()) continue;

            CPed *ped = CPopulation::AddPed(PEDTYPE_CIVMALE, (uint32)spawnModel, slot->targetPos, false);
            if (!ped) continue;
            ped->SetCharCreatedBy(MISSION_CHAR);
            // Strip civilian wander/flee AI so GTA SA never hijacks remote player movement or anims
            ped->SetStayInSamePlaceFlag(true);
            ped->GetPedIntelligence()->SetPedDecisionMakerType(CDecisionMakerTypes::PLAYER_DECISION_MAKER);
            ped->GetPedIntelligence()->GetTaskManager().FlushImmediately();
            ped->GetPedIntelligence()->GetTaskManager().ClearTaskEventResponse();
            // 1:1 SA-MP PC PlayerSlots.cpp flags (keeps gravity/collision ON, no critical hits, explosion proof)
            ped->m_nPedFlags.bNoCriticalHits = true;
            ped->m_nPhysicalFlags.bIgnoresExplosions = true;
            ped->m_nPhysicalFlags.bDoGravity = true;
            ped->m_nPhysicalFlags.bNotDamagedByCollisions = true;
            ped->AllocateMatrix();
            if (ped->m_pMat) SampQuatToMatrix(slot->targetQuat, *ped->m_pMat);
            slot->ped = ped;
            slot->skin = spawnModel;
            slot->curPos = slot->targetPos;
            slot->curHeading = slot->targetHeading;
            slot->speedFromError = CVector(0.0f, 0.0f, 0.0f);
            slot->lastSyncSeq = rp.syncSeq;
            slot->lastBlendGrp = -1;
            slot->lastBlendAnim = -1;
            slot->appliedPackedAnim = 0;
        } else if (desiredModel != slot->skin) {
            if (CStreaming::HasModelLoaded(desiredModel) && CModelInfo::GetModelInfo(desiredModel) &&
                CModelInfo::GetModelInfo(desiredModel)->GetRwObject()) {
                slot->ped->SetModelIndex((uint32)desiredModel);
                slot->skin = desiredModel;
                slot->lastBlendGrp = -1;
                slot->lastBlendAnim = -1;
            } else if (desiredModel < NUM_STOCK_MODEL_INFOS && slot->requestedSkin != desiredModel) {
                CStreaming::RequestModel(desiredModel, STRFLAG_FORCE_LOAD);
                slot->requestedSkin = desiredModel;
            }
        }

        CPed *ped = slot->ped;
        if (!ped) continue;
        bool bUpdate = (rp.syncSeq != slot->lastSyncSeq);
        if (bUpdate) slot->lastSyncSeq = rp.syncSeq;

        // Inside vehicle (driver or passenger)
        CVehicle *veh = (rp.inVehicleId >= 0) ? FindVehicleByServerId(rp.inVehicleId) : NULL;
        if (veh) {
            slot->curPos = veh->GetPosition();
            slot->curHeading = veh->GetHeading();
            ped->SetUsesCollision(false);
            ped->SetPosition(veh->GetPosition());
            ped->SetHeading(veh->GetHeading());
            ped->m_nPedFlags.bInVehicle = true;
            ped->m_pMyVehicle = veh;
            ped->m_nHealth = (float)(slot->health > 1 ? slot->health : 1);
            ped->m_nArmour = (float)slot->armour;
            AssocGroupId grp; AnimationId aid;
            DriverAnimation(veh, grp, aid);
            if (slot->lastBlendGrp != (int)grp || slot->lastBlendAnim != (int)aid) {
                slot->lastBlendGrp = (int)grp; slot->lastBlendAnim = (int)aid;
                if (ped->m_pRwObject)
                    CAnimManager::BlendAnimation((RpClump *)ped->m_pRwObject, grp, aid, 8.0f);
            }
            continue;
        } else if (ped->m_nPedFlags.bInVehicle) {
            ped->m_nPedFlags.bInVehicle = false;
            ped->m_pMyVehicle = NULL;
            ped->SetUsesCollision(true);
            slot->lastBlendGrp = -1;
            slot->lastBlendAnim = -1;
        }

        // Surfing check (exact ReSAMP ApplySurfingMatrix)
        bool bSurfing = false;
        if (rp.surfInfo && rp.surfInfo != 0xFFFF && rp.surfInfo < 2000 + SAMP_DL_MAX_OBJECTS) {
            CEntity *surfEnt = NULL;
            if (rp.surfInfo < 2000) surfEnt = FindVehicleByServerId((int)rp.surfInfo);
            if (surfEnt && surfEnt->m_pMat &&
                fabsf(rp.surfOffset[0]) <= 100.0f && fabsf(rp.surfOffset[1]) <= 100.0f && fabsf(rp.surfOffset[2]) <= 100.0f) {
                CVector off(rp.surfOffset[0], rp.surfOffset[1], rp.surfOffset[2]);
                ped->SetUsesCollision(false);
                ped->SetPosition((*surfEnt->m_pMat) * off);
                bSurfing = true;
            }
        }
        if (!bSurfing) {
            // Exact Synchronization.h: SPECIAL_ACTION_ENTER_VEHICLE = 3 (not 6!)
            ped->SetUsesCollision(rp.specialAction != 3);
            ped->m_nPhysicalFlags.bDoGravity = true;
        }
        slot->paused = (rp.lastRecvTickMs != 0 && (nowMs - rp.lastRecvTickMs) >= 3000u) ? 1 : 0;

        // Clamp short packet prediction to 120ms (prevents 278ms ping rubber-band teleport!)
        int32_t elapsedSigned = (int32_t)(nowMs - rp.lastRecvTickMs);
        if (elapsedSigned < 0) elapsedSigned = 0;
        uint32_t nElapsed = (uint32_t)elapsedSigned;
        CVector vecTarget = slot->targetPos;
        if (nElapsed <= SYNC_OVER_MS) {
            uint32_t goMs = (nElapsed < 120u) ? nElapsed : 120u;
            float steps = float(goMs) * (50.0f / 1000.0f);
            vecTarget.x += slot->vel.x * steps;
            vecTarget.y += slot->vel.y * steps;
            vecTarget.z = slot->targetPos.z;
        }

        // On new packet: arm weapons + handle real action/emote packed animations
        if (bUpdate) {
            // Weapon arming (wait for model to load in CStreaming, exact ReSAMP)
            if (rp.weapon != slot->weapon && rp.weapon >= 0 && rp.weapon < 47) {
                if (rp.weapon == 0) {
                    ped->ClearWeapons();
                    slot->weapon = 0;
                } else {
                    CWeaponInfo *wi = CWeaponInfo::GetWeaponInfo((eWeaponType)rp.weapon, 1);
                    int wModel = wi ? wi->GetModelId() : -1;
                    int wModel2 = wi ? wi->GetModelId2() : -1;
                    int ready1 = (wModel <= 0) || CStreaming::HasModelLoaded(wModel);
                    int ready2 = (wModel2 <= 0) || CStreaming::HasModelLoaded(wModel2);
                    if (!ready1) CStreaming::RequestModel(wModel, STRFLAG_PRIORITY_LOAD | STRFLAG_FORCE_LOAD);
                    if (!ready2) CStreaming::RequestModel(wModel2, STRFLAG_PRIORITY_LOAD | STRFLAG_FORCE_LOAD);
                    if (ready1 && ready2) {
                        ped->ClearWeapons();
                        ped->GiveWeapon((eWeaponType)rp.weapon, 9999, false);
                        ped->SetCurrentWeapon((eWeaponType)rp.weapon);
                        slot->weapon = rp.weapon;
                    }
                }
            }

            // Packed iCurrentAnimationID: play directly via CAnimManager::BlendAnimation(clump, hier, ...)
            // Zero CTask allocation, zero FlushImmediately() crash when punching/clearing!
            if (rp.currentAnimId != slot->appliedPackedAnim) {
                uint32_t dwAnim = rp.currentAnimId;
                slot->appliedPackedAnim = dwAnim;
                slot->namedHier = NULL;
                slot->namedLoop = 0;
                slot->namedDurationMs = 0;
                if (dwAnim != 0 && ped->m_pRwObject) {
                    const char *combined = SampGetAnimationName((short)(dwAnim & 0xFFFF));
                    if (combined) {
                        const char *sep = strchr(combined, ':');
                        if (sep) {
                            char lib[24] = {0}, name[32] = {0};
                            size_t lLen = (size_t)(sep - combined);
                            if (lLen > 0 && lLen < sizeof(lib) && strlen(sep + 1) < sizeof(name)) {
                                memcpy(lib, combined, lLen);
                                snprintf(name, sizeof(name), "%s", sep + 1);
                                bool isStdLoco = (strcmp(lib, "PED") == 0) &&
                                    (strncmp(name, "IDLE_", 5) == 0 || strncmp(name, "WALK_", 5) == 0 ||
                                     strncmp(name, "RUN_", 4) == 0 || strncmp(name, "SPRINT_", 7) == 0 ||
                                     strncmp(name, "WOMAN_", 6) == 0 || strncmp(name, "FAT", 3) == 0 ||
                                     strncmp(name, "TURN_", 5) == 0 || strcmp(name, "GUN_STAND") == 0 ||
                                     strcmp(name, "JOG_FEMALEA") == 0 || strcmp(name, "JOG_MALEA") == 0);
                                if (!isStdLoco) {
                                    int32 blkIdx = CAnimManager::GetAnimationBlockIndex(lib);
                                    if (blkIdx >= 0) {
                                        CAnimBlock *blk = CAnimManager::GetAnimationBlock(blkIdx);
                                        if (blk && !blk->m_loaded) {
                                            CStreaming::RequestAnimations(blkIdx, STRFLAG_FORCE_LOAD);
                                            // Retry next packet once loaded
                                            slot->appliedPackedAnim = 0xFFFFFFFFu;
                                        } else if (blk && blk->m_loaded) {
                                            CAnimBlendHierarchy *hier = CAnimManager::GetAnimation(name, blk);
                                            if (hier) {
                                                uint32_t dwFlags = dwAnim >> 24;
                                                slot->namedHier = hier;
                                                slot->namedLoop = (dwFlags & 1) ? 1 : 0;
                                                slot->namedStartMs = nowMs;
                                                float tot = hier->GetTotalTime();
                                                slot->namedDurationMs = (tot > 0.05f && tot < 15.0f) ? (uint32_t)(tot * 1000.0f) : 900u;
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // Exact ReSAMP UpdateOnFootRotation (full 3D quaternion SLERP!)
        ped->AllocateMatrix();
        if (ped->m_pMat) {
            float qCur[4], qOut[4];
            SampQuatFromMatrix(*ped->m_pMat, qCur);
            SampQuatSlerp(slot->targetQuat, qCur, rotLag, qOut);
            SampQuatToMatrix(qOut, *ped->m_pMat);
            const CVector &fwd = ped->m_pMat->GetForward();
            float fHeading = atan2f(-fwd.x, fwd.y);
            if (fHeading < 0.0f) fHeading += 2.0f * SAMP_PI;
            ped->m_fCurrentHeading = fHeading;
            ped->m_fDesiredHeading = fHeading;
            slot->curHeading = fHeading;
        }

        // Exact ReSAMP ProcessSpecialActions (crouch via SetTaskDuckSecondary!)
        if (rp.specialAction == 1 || (rp.keys & 2)) {
            if (!ped->m_nPedFlags.bIsDucking)
                ped->GetPedIntelligence()->SetTaskDuckSecondary(0);
        } else if (ped->m_nPedFlags.bIsDucking) {
            ped->m_nPedFlags.bIsDucking = false;
        }

        // Smooth damped velocity steering (zero overshoot, zero rubber-band teleport!)
        if (!bSurfing) {
            CVector curPos = ped->GetPosition();
            CVector err = vecTarget - curPos;
            float err2d = err.Magnitude2D();
            if (err2d > 6.0f || nElapsed > SYNC_OVER_MS) {
                ped->SetPosition(vecTarget);
                ped->SetMoveSpeed(CVector(0.0f, 0.0f, 0.0f));
            } else {
                CVector desiredVel(slot->vel.x, slot->vel.y, 0.0f);
                bool bTouchesOurs = localPed && ped->GetHasCollidedWith(localPed);
                if (!bTouchesOurs && err2d > SYNC_LEAST_ERROR) {
                    desiredVel.x += err.x * 0.12f;
                    desiredVel.y += err.y * 0.12f;
                }
                if (fabsf(err.z) > 1.5f) {
                    CVector p = curPos; p.z = vecTarget.z;
                    ped->SetPosition(p);
                    desiredVel.z = 0.0f;
                } else if (fabsf(err.z) > SYNC_LEAST_ERROR) {
                    desiredVel.z = err.z * 0.10f;
                } else {
                    desiredVel.z = SampGetStandingSpeed(ped, vecTarget.z).z;
                }
                ped->SetMoveSpeed(desiredVel);
            }
        }

        CVector prevPos = slot->curPos;
        slot->curPos = ped->GetPosition();
        ped->m_nHealth = (float)(slot->health > 1 ? slot->health : 1);
        ped->m_nArmour = (float)slot->armour;

        // Scripted RPC_ScrApplyAnimation / RPC_ScrClearAnimations (safe direct clump blend, zero task crash)
        if (rp.clearAnimSeq != slot->lastClearAnimSeq) {
            slot->lastClearAnimSeq = rp.clearAnimSeq;
            slot->customAnimActive = 0;
            slot->customAnimLib[0] = '\0';
            slot->customAnimName[0] = '\0';
            slot->namedHier = NULL;
        }
        if (rp.animSeq != slot->lastAnimSeq) {
            slot->lastAnimSeq = rp.animSeq;
            if (rp.animLib[0] && rp.animName[0]) {
                snprintf(slot->customAnimLib, sizeof(slot->customAnimLib), "%s", rp.animLib);
                snprintf(slot->customAnimName, sizeof(slot->customAnimName), "%s", rp.animName);
                slot->customAnimDelta = rp.animDelta > 0.1f ? rp.animDelta : 4.1f;
                slot->customAnimLoop = rp.animLoop;
                slot->customAnimActive = 1;
                int32 blkIdx = CAnimManager::GetAnimationBlockIndex(slot->customAnimLib);
                if (blkIdx >= 0) {
                    CAnimBlock *blk = CAnimManager::GetAnimationBlock(blkIdx);
                    if (blk && !blk->m_loaded) {
                        CStreaming::RequestAnimations(blkIdx, STRFLAG_FORCE_LOAD);
                    } else if (blk && blk->m_loaded) {
                        CAnimBlendHierarchy *hier = CAnimManager::GetAnimation(slot->customAnimName, blk);
                        if (hier) {
                            slot->namedHier = hier;
                            slot->namedLoop = slot->customAnimLoop;
                            slot->namedStartMs = nowMs;
                            float tot = hier->GetTotalTime();
                            slot->namedDurationMs = (tot > 0.05f && tot < 15.0f) ? (uint32_t)(tot * 1000.0f) : 1200u;
                        }
                    }
                }
            }
        }

        // Expire non-looped named animations cleanly once finished
        if (slot->namedHier && !slot->namedLoop && slot->namedDurationMs > 0 &&
            (nowMs - slot->namedStartMs) >= slot->namedDurationMs) {
            slot->namedHier = NULL;
            slot->customAnimActive = 0;
        }

        // Drive locomotion, packed action/punch anims, & weapon aiming every frame (100% crash-safe!)
        if (ped->m_pRwObject) {
            RpClump *clump = (RpClump *)ped->m_pRwObject;
            (void)prevPos;
            // Play active packed/scripted hierarchy directly (punch, kick, dance, wave, swim, fall, etc.)
            if (slot->namedHier) {
                CAnimBlendAssociation *found = NULL;
                CAnimBlendAssociation *it = RpAnimBlendClumpGetFirstAssociation(clump);
                while (it) {
                    if (it->GetAnimHierarchy() == slot->namedHier) { found = it; break; }
                    it = RpAnimBlendGetNextAssociation(it);
                }
                if (!found) {
                    int32 aFlags = ABA_FLAG_ISPLAYING | (slot->namedLoop ? ABA_FLAG_ISLOOPED : ABA_FLAG_ISFINISHAUTOREMOVE);
                    found = CAnimManager::BlendAnimation(clump, slot->namedHier, aFlags, 16.0f);
                }
                if (found) {
                    found->SetFlag(ABA_FLAG_ISPLAYING);
                    if (slot->namedLoop) found->SetFlag(ABA_FLAG_ISLOOPED);
                    found->SetBlend(1.0f, 0.0f);
                    found->SetSpeed(1.0f);
                    CAnimBlendAssociation *other = RpAnimBlendClumpGetFirstAssociation(clump);
                    while (other) {
                        if (other != found && !other->IsFlagSet(ABA_FLAG_ISPARTIAL))
                            other->SetBlend(0.0f, 0.0f);
                        other = RpAnimBlendGetNextAssociation(other);
                    }
                }
            } else {
                // Strictly follow PC's actual synced velocity + KEY_WALK (0x400 / ALT)!
                // Fixes the fake ALT+W slow-walk tail when releasing W!
                float netSpd = sqrtf(slot->vel.x * slot->vel.x + slot->vel.y * slot->vel.y) * 50.0f;
                bool walkKeyHeld = (rp.keys & 0x400) != 0;
                bool sprintKeyHeld = (rp.keys & 0x8) != 0;
                int16_t lr = (int16_t)rp.lrAnalog;
                int16_t ud = (int16_t)rp.udAnalog;
                bool stickActive = (abs((int)lr) > 16 || abs((int)ud) > 16);

                if (walkKeyHeld && (netSpd > 0.20f || stickActive)) {
                    slot->animSpeed = (netSpd > 0.20f) ? netSpd : 1.2f;
                } else if (netSpd >= 1.2f) {
                    slot->animSpeed = slot->animSpeed * 0.25f + netSpd * 0.75f;
                } else {
                    // Deceleration tail without ALT held -> snap straight to IDLE (no slow-walk tail!)
                    slot->animSpeed = 0.0f;
                }

                AssocGroupId walkGrp = s_useCJWalk ? ANIM_STD_PED : ped->m_motionAnimGroup;
                if (walkGrp < 0 || walkGrp >= NUM_ANIM_ASSOC_DEFINITIONS) walkGrp = ANIM_STD_PED;
                eMoveState animState;
                AnimationId animId;
                float rate = 1.0f;
                if (rp.weapon == 0 && (rp.keys & 0x4)) {
                    // Safe unarmed punch fallback (never crashes!)
                    walkGrp = ANIM_MELEE_UNARMED_1;
                    animState = PEDMOVE_STILL;
                    animId = ANIM_MELEE_ATTACK_1;
                } else if (rp.keys & 0x20) {
                    animState = PEDMOVE_RUN; animId = ANIM_STD_JUMP_LAUNCH;
                } else if (ped->m_nPedFlags.bIsDucking) {
                    animState = (slot->animSpeed > 0.25f) ? PEDMOVE_WALK : PEDMOVE_STILL;
                    animId = (slot->animSpeed > 0.25f) ? ANIM_STD_WEAPON_CROUCH_FWD : ANIM_STD_WEAPON_CROUCH;
                } else if (walkKeyHeld && slot->animSpeed > 0.20f) {
                    animState = PEDMOVE_WALK; animId = ANIM_STD_WALK;
                } else if (slot->animSpeed > 5.0f || (sprintKeyHeld && slot->animSpeed > 3.2f)) {
                    animState = PEDMOVE_SPRINT; animId = ANIM_STD_RUNFAST;
                } else if (slot->animSpeed >= 1.2f) {
                    animState = PEDMOVE_RUN; animId = ANIM_STD_RUN;
                } else {
                    animState = PEDMOVE_STILL; animId = ANIM_STD_IDLE;
                }
                if (animState != PEDMOVE_STILL && animId != ANIM_STD_JUMP_LAUNCH) {
                    float nom = (animState == PEDMOVE_WALK) ? 1.2f : (animState == PEDMOVE_RUN ? 4.5f : 7.0f);
                    rate = slot->animSpeed / nom;
                    if (rate < 0.7f) rate = 0.7f;
                    if (rate > 1.5f) rate = 1.5f;
                }
                ped->SetMoveState(animState);
                ped->m_eMoveStateAnim = animState;
                ForceAnimation(ped, walkGrp, animId, rate);
            }

            // Safe bounds-checked partial upper-body weapon aim/fire overlay (keys OR GTA SA aim cam modes)
            bool aimCam = rp.aimActive && (rp.aimCamMode == 53 || rp.aimCamMode == 7 || rp.aimCamMode == 8 ||
                                           rp.aimCamMode == 51 || rp.aimCamMode == 55 || rp.aimCamMode == 46);
            bool isAiming = (rp.weapon > 0 && ((rp.keys & 0x80) || (rp.keys & 0x4) || aimCam));
            if (isAiming) {
                CWeaponInfo *wi = CWeaponInfo::GetWeaponInfo((eWeaponType)rp.weapon, 1);
                AssocGroupId atkGrp = wi ? wi->GetAnimGroup() : ANIM_STD_PED;
                if (atkGrp > 0 && atkGrp < NUM_ANIM_ASSOC_DEFINITIONS) {
                    AnimationId atkId = ped->m_nPedFlags.bIsDucking ? ANIM_WEAPON_ATTACK_CROUCH : ANIM_WEAPON_ATTACK;
                    CAnimBlendStaticAssociation *stAssoc = CAnimManager::GetAnimAssociation(atkGrp, atkId);
                    if (stAssoc && stAssoc->GetAnimHierarchy()) {
                        CAnimBlendAssociation *aimAssoc = NULL;
                        CAnimBlendAssociation *it = RpAnimBlendClumpGetFirstAssociation(clump);
                        while (it) {
                            if (it->GetAnimId() == (int)atkId && it->GetAnimGrp() == (int)atkGrp) {
                                aimAssoc = it;
                                break;
                            }
                            it = RpAnimBlendGetNextAssociation(it);
                        }
                        if (!aimAssoc)
                            aimAssoc = CAnimManager::BlendAnimation(clump, atkGrp, atkId, 16.0f);
                        if (aimAssoc) {
                            aimAssoc->SetFlag(ABA_FLAG_ISPLAYING | ABA_FLAG_ISPARTIAL);
                            aimAssoc->SetBlend(1.0f, 0.0f);
                            aimAssoc->SetSpeed((rp.keys & 0x4) ? 1.0f : 0.0f);
                        }
                    }
                }
            } else {
                CAnimBlendAssociation *it = RpAnimBlendClumpGetFirstAssociation(clump, ABA_FLAG_ISPARTIAL);
                while (it) {
                    if (it->GetAnimId() == (int)ANIM_WEAPON_ATTACK || it->GetAnimId() == (int)ANIM_WEAPON_ATTACK_CROUCH)
                        it->SetBlend(0.0f, 0.0f);
                    it = RpAnimBlendGetNextAssociation(it, ABA_FLAG_ISPARTIAL);
                }
            }
            RpAnimBlendClumpUpdateAnimations(clump, 0.0f, true);
            ped->UpdateRwMatrix();
            ped->UpdateRwFrame();
        }
    }
}

static void SyncObjects(float dt)
{
    static SampDlObject list[SAMP_DL_MAX_OBJECTS];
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

    int queuedNewModel = 0;
    for (int j = 0; j < count; j++) {
        const SampDlObject &so = list[j];
        int gtaModel = ResolveObjectModel(so.model);
        if (gtaModel < 0) continue;
        ServerObjSlot *slot = FindOrAllocObjSlot(so.objectId);
        if (!slot) continue;

        if (slot->obj && !CPools::GetObjectPool().IsValidPtr(slot->obj)) {
            slot->obj = NULL;
            slot->model = 0;
        }
        if (!slot->obj) {
            if (!CStreaming::HasModelLoaded(gtaModel)) {
                if (gtaModel < NUM_STOCK_MODEL_INFOS && !slot->requested) {
                    CStreaming::RequestModel(gtaModel, STRFLAG_PRIORITY_LOAD | STRFLAG_FORCE_LOAD);
                    slot->requested = 1;
                    queuedNewModel = 1;
                }
                continue;
            }
            CObject *obj = CObject::Create(gtaModel, true);
            if (!obj) continue;
            if (so.drawDist > 0.0f && CModelInfo::GetModelInfo(gtaModel))
                CModelInfo::GetModelInfo(gtaModel)->SetLodDistance(so.drawDist);
            slot->curPos = CVector(so.pos[0], so.pos[1], so.pos[2]);
            slot->curRotDeg = CVector(so.rotDeg[0], so.rotDeg[1], so.rotDeg[2]);
            obj->AllocateMatrix();
            obj->SetPosition(slot->curPos);
            obj->SetOrientation(slot->curRotDeg.x * (SAMP_PI / 180.0f),
                                slot->curRotDeg.y * (SAMP_PI / 180.0f),
                                slot->curRotDeg.z * (SAMP_PI / 180.0f));
            obj->SetUsesCollision(CModelInfo::GetModelInfo(gtaModel) && CModelInfo::GetModelInfo(gtaModel)->HasColModel());
            CWorld::Add(obj);
            obj->UpdateRwMatrix();
            obj->UpdateRwFrame();
            slot->obj = obj;
            slot->model = gtaModel;
        } else {
            int moved = 0;
            if (so.dirty) {
                slot->curPos = CVector(so.pos[0], so.pos[1], so.pos[2]);
                slot->curRotDeg = CVector(so.rotDeg[0], so.rotDeg[1], so.rotDeg[2]);
                moved = 1;
            }
            slot->moving = so.moving;
            if (so.moving) {
                slot->moveTarget = CVector(so.moveTarget[0], so.moveTarget[1], so.moveTarget[2]);
                slot->moveRotDeg = CVector(so.moveRotDeg[0], so.moveRotDeg[1], so.moveRotDeg[2]);
                slot->moveSpeed = so.moveSpeed > 0.01f ? so.moveSpeed : 0.01f;
                CVector delta = slot->moveTarget - slot->curPos;
                float dist = delta.Magnitude();
                float step = slot->moveSpeed * dt;
                if (dist <= step || dist < 0.001f) {
                    slot->curPos = slot->moveTarget;
                    slot->moving = 0;
                } else {
                    float t = step / dist;
                    slot->curPos = slot->curPos + delta * t;
                }
                moved = 1;
            }
            if (moved) {
                CWorld::Remove(slot->obj);
                slot->obj->SetPosition(slot->curPos);
                slot->obj->SetOrientation(slot->curRotDeg.x * (SAMP_PI / 180.0f),
                                          slot->curRotDeg.y * (SAMP_PI / 180.0f),
                                          slot->curRotDeg.z * (SAMP_PI / 180.0f));
                CWorld::Add(slot->obj);
                slot->obj->UpdateRwMatrix();
                slot->obj->UpdateRwFrame();
            }
        }
    }
    if (queuedNewModel) {
        unsigned int now = CTimer::GetTimeInMilliseconds();
        if (now - s_lastForceLoadMs >= 250) {
            s_lastForceLoadMs = now;
            CStreaming::LoadAllRequestedModels(true);
        }
    }
}

static void SyncPickups()
{
    static SampDlPickup list[SAMP_DL_MAX_PICKUPS];
    int count = 0;
    SampDlPollPickups(list, SAMP_DL_MAX_PICKUPS, &count);

    for (int i = 0; i < SAMP_DL_MAX_PICKUPS; i++) {
        if (!s_pickups[i].used) continue;
        int found = 0;
        for (int j = 0; j < count; j++) {
            if (list[j].pickupId == s_pickups[i].pickupId) { found = 1; break; }
        }
        if (!found) {
            if (s_pickups[i].gtaIndex > 0)
                CPickups::RemovePickUp(s_pickups[i].gtaIndex);
            memset(&s_pickups[i], 0, sizeof(s_pickups[i]));
        }
    }

    for (int j = 0; j < count; j++) {
        const SampDlPickup &pk = list[j];
        int exists = 0;
        for (int i = 0; i < SAMP_DL_MAX_PICKUPS; i++) {
            if (s_pickups[i].used && s_pickups[i].pickupId == pk.pickupId) { exists = 1; break; }
        }
        if (exists) continue;
        int gtaModel = ResolveObjectModel(pk.model);
        if (gtaModel <= 0 || !CStreaming::HasModelLoaded(gtaModel)) {
            if (gtaModel > 0 && gtaModel < NUM_STOCK_MODEL_INFOS)
                CStreaming::RequestModel(gtaModel, STRFLAG_FORCE_LOAD);
            continue;
        }
        for (int i = 0; i < SAMP_DL_MAX_PICKUPS; i++) {
            if (!s_pickups[i].used) {
                int32 idx = CPickups::GenerateNewOne(CVector(pk.pos[0], pk.pos[1], pk.pos[2]),
                                                     (uint32)gtaModel, PICKUP_ON_STREET, 0, 0, false, NULL);
                s_pickups[i].used = 1;
                s_pickups[i].pickupId = pk.pickupId;
                s_pickups[i].model = gtaModel;
                s_pickups[i].gtaIndex = idx;
                break;
            }
        }
    }
}

static void SyncCheckpoints()
{
    SampDlCheckpoint cp, rcp;
    SampDlPollCheckpoints(&cp, &rcp);
    if (cp.active) {
        CVector p(cp.pos[0], cp.pos[1], cp.pos[2]);
        CVector d(0.0f, 0.0f, 1.0f);
        CCheckpoints::PlaceMarker(0x5A300001u, CHECKPOINT_TUBE, p, d, cp.radius, 255, 0, 0, 200, 0, 0.0f, 0);
        s_normalCpActive = 1;
    } else if (s_normalCpActive) {
        CCheckpoints::DeleteCP(0x5A300001u, CHECKPOINT_TUBE);
        s_normalCpActive = 0;
    }
    if (rcp.active) {
        CVector p(rcp.pos[0], rcp.pos[1], rcp.pos[2]);
        CVector d(rcp.nextPos[0] - rcp.pos[0], rcp.nextPos[1] - rcp.pos[1], rcp.nextPos[2] - rcp.pos[2]);
        uint16 tp = (rcp.raceType == 1 || rcp.raceType == 4) ? CHECKPOINT_ENDTUBE : CHECKPOINT_TORUS;
        CCheckpoints::PlaceMarker(0x5A300002u, tp, p, d, rcp.radius, 255, 32, 32, 220, 0, 0.0f, 0);
        s_raceCpActive = 1;
    } else if (s_raceCpActive) {
        CCheckpoints::DeleteCP(0x5A300002u, CHECKPOINT_TORUS);
        CCheckpoints::DeleteCP(0x5A300002u, CHECKPOINT_ENDTUBE);
        s_raceCpActive = 0;
    }
}

static void ProcessRemoveBuildings()
{
    SampDlRemoveBuilding reqs[16];
    int n = SampDlPollRemoveBuildings(reqs, 16);
    if (n <= 0) return;

    CBuildingPool &bpool = CPools::GetBuildingPool();
    int32 sz = bpool.GetSize();
    for (int i = 0; i < sz; i++) {
        CBuilding *b = bpool.GetSlot(i);
        if (!b) continue;
        int32 mdl = (int32)b->GetModelIndex();
        const CVector &bp = b->GetPosition();
        for (int r = 0; r < n; r++) {
            if (reqs[r].modelId != -1 && reqs[r].modelId != mdl) continue;
            float dx = bp.x - reqs[r].pos[0];
            float dy = bp.y - reqs[r].pos[1];
            float dz = bp.z - reqs[r].pos[2];
            if (dx * dx + dy * dy + dz * dz <= reqs[r].radius * reqs[r].radius) {
                CWorld::Remove(b);
                b->SetUsesCollision(false);
                break;
            }
        }
    }
    // Also remove matching props/trees/signs from CDummyPool (exact SA-MP PC behavior)
    CDummyPool &dpool = CPools::GetDummyPool();
    int32 dsz = dpool.GetSize();
    for (int i = 0; i < dsz; i++) {
        CDummy *dm = dpool.GetSlot(i);
        if (!dm) continue;
        int32 mdl = (int32)dm->GetModelIndex();
        const CVector &dp = dm->GetPosition();
        for (int r = 0; r < n; r++) {
            if (reqs[r].modelId != -1 && reqs[r].modelId != mdl) continue;
            float dx = dp.x - reqs[r].pos[0];
            float dy = dp.y - reqs[r].pos[1];
            float dz = dp.z - reqs[r].pos[2];
            if (dx * dx + dy * dy + dz * dz <= reqs[r].radius * reqs[r].radius) {
                CWorld::Remove(dm);
                dm->SetUsesCollision(false);
                break;
            }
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
    static char buf[16384];
    int n = 0;
    buf[0] = '\0';
    float sw = (float)(RsGlobal.screenWidth > 0 ? RsGlobal.screenWidth : 1280);
    float sh = (float)(RsGlobal.screenHeight > 0 ? RsGlobal.screenHeight : 720);
    CVector localPos = localPed->GetPosition();

    if (s_showNameTags) {
        for (int i = 0; i < SAMP_DL_MAX_REMOTE_PLAYERS && n < (int)sizeof(buf) - 256; i++) {
            const RemotePedSlot &slot = s_remotePeds[i];
            if (!slot.used || !slot.ped) continue;
            float dx = slot.curPos.x - localPos.x;
            float dy = slot.curPos.y - localPos.y;
            float dz = slot.curPos.z - localPos.z;
            float dist = sqrtf(dx * dx + dy * dy + dz * dz);
            if (dist > s_nameTagDist) continue;
            // Exact ReSAMP PlayerTags.cpp anchor: BONETAG_JAW + distance * 0.0475f + 0.2f
            RwV3d worldPos = {slot.curPos.x, slot.curPos.y, slot.curPos.z + 0.85f};
            if (slot.ped->m_pRwObject) {
                RwV3d bone = {0, 0, 0};
                slot.ped->GetBonePosition(bone, BONETAG_JAW, false);
                if (fabsf(bone.x - slot.curPos.x) < 3.0f && fabsf(bone.y - slot.curPos.y) < 3.0f &&
                    fabsf(bone.z - slot.curPos.z) < 3.0f) {
                    worldPos = bone;
                }
            }
            worldPos.z += dist * 0.0475f + 0.20f;
            RwV3d scr = {0, 0, 0};
            float sx = 0, sy = 0;
            if (CSprite::CalcScreenCoors(worldPos, &scr, &sx, &sy, true, true) && scr.z > 0.1f) {
                float nx = scr.x / sw;
                float ny = scr.y / sh;
                if (nx >= -0.05f && nx <= 1.05f && ny >= -0.05f && ny <= 1.05f) {
                    unsigned int rgb = (slot.color >> 8) & 0xFFFFFFu;
                    n += snprintf(buf + n, sizeof(buf) - n, "N\t%.4f\t%.4f\t%06X\t%d\t%d\t%s\t%d\t%d\t%s\n",
                                  nx, ny, rgb, slot.health, slot.armour, slot.name, slot.playerId,
                                  slot.paused, slot.bubbleActive ? slot.bubble : "");
                }
            }
        }
    }

    static SampDlLabel labels[SAMP_DL_MAX_LABELS];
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

    static int s_lastLoggedDlgSeq = -1;
    SampDlDialog dlg;
    int dlgActive = (!st.isDownloading) && SampDlPollDialog(&dlg);
    char dlgBuf[5120];
    if (dlgActive) {
        if (dlg.seq != s_lastLoggedDlgSeq) {
            s_lastLoggedDlgSeq = dlg.seq;
            fprintf(stderr, "samp-bridge: exposing dialog seq=%d id=%d style=%d caption=%s\n",
                    dlg.seq, dlg.dialogId, dlg.style, dlg.caption);
        }
        snprintf(dlgBuf, sizeof(dlgBuf), "%d\n%d\n%d\n%s\n%s\n%s\n%s",
                 dlg.seq, dlg.dialogId, dlg.style, dlg.caption, dlg.button1, dlg.button2, dlg.info);
    } else {
        dlgBuf[0] = '\0';
    }

    SampDlDownloadTask task;
    int hasTask = SampDlPollDownloadTask(&task);
    char taskBuf[1200];
    if (hasTask)
        snprintf(taskBuf, sizeof(taskBuf), "%d\n%s\n%s", task.seq, task.url, task.destPath);
    else
        taskBuf[0] = '\0';

    static SampDlScoreEntry scores[SAMP_DL_MAX_SCOREBOARD_PLAYERS];
    int scoreCount = 0;
    SampDlPollScoreboard(scores, SAMP_DL_MAX_SCOREBOARD_PLAYERS, &scoreCount);
    static char scoreBuf[49152];
    int sn = 0; scoreBuf[0] = '\0';
    for (int i = 0; i < scoreCount && sn < (int)sizeof(scoreBuf) - 80; i++) {
        unsigned int rgb = (scores[i].color >> 8) & 0xFFFFFFu;
        sn += snprintf(scoreBuf + sn, sizeof(scoreBuf) - sn, "%d\t%06X\t%s\t%d\t%d\n",
                       scores[i].playerId, rgb, scores[i].name, scores[i].score, scores[i].ping);
    }

    static SampDlTextDraw tds[SAMP_DL_MAX_TEXTDRAWS];
    int tdCount = 0;
    SampDlPollTextDraws(tds, SAMP_DL_MAX_TEXTDRAWS, &tdCount);
    static char tdBuf[24576];
    int tn = 0; tdBuf[0] = '\0';
    for (int i = 0; i < tdCount && tn < (int)sizeof(tdBuf) - 320; i++) {
        // Convert SA-MP wire ABGR colors to Android ARGB
        unsigned int lc = tds[i].letterColor;
        unsigned int lArgb = ((lc >> 24) << 24) | ((lc & 0xFFu) << 16) | (((lc >> 8) & 0xFFu) << 8) | ((lc >> 16) & 0xFFu);
        unsigned int bc = tds[i].boxColor;
        unsigned int bArgb = ((bc >> 24) << 24) | ((bc & 0xFFu) << 16) | (((bc >> 8) & 0xFFu) << 8) | ((bc >> 16) & 0xFFu);
        char single[256];
        snprintf(single, sizeof(single), "%s", tds[i].text);
        for (int c = 0; single[c]; c++) if (single[c] == '\n' || single[c] == '\t') single[c] = ' ';
        tn += snprintf(tdBuf + tn, sizeof(tdBuf) - tn,
                       "%.4f\t%.4f\t%08X\t%.4f\t%.4f\t%08X\t%u\t%u\t%.2f\t%u\t%s\n",
                       tds[i].x / 640.0f, tds[i].y / 480.0f,
                       lArgb, tds[i].lineW / 640.0f, tds[i].lineH / 480.0f,
                       bArgb, tds[i].flags, tds[i].style,
                       tds[i].letterH, tds[i].outline, single);
    }

    char gtBuf[320];
    if (st.gameTextSeq > 0 && st.gameText[0])
        snprintf(gtBuf, sizeof(gtBuf), "%d\n%d\n%d\n%s",
                 st.gameTextSeq, st.gameTextTimeMs, st.gameTextStyle, st.gameText);
    else
        gtBuf[0] = '\0';

    s_isDownloading = st.isDownloading;
    s_showNameTags = st.showNameTags;
    s_useCJWalk = st.useCJWalk;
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
    memset(s_customSlots, 0, sizeof(s_customSlots));
    memset(s_remotePeds, 0, sizeof(s_remotePeds));
    memset(s_remoteVehs, 0, sizeof(s_remoteVehs));
    memset(s_objects, 0, sizeof(s_objects));
    memset(s_pickups, 0, sizeof(s_pickups));

    char cacheRoot[512];
    char modelsDir[540];
    char cwdBuf[460];
    if (getcwd(cwdBuf, sizeof(cwdBuf))) {
        snprintf(cacheRoot, sizeof(cacheRoot), "%s/.samp_cache", cwdBuf);
        snprintf(modelsDir, sizeof(modelsDir), "%s/.samp_cache/models", cwdBuf);
    } else {
        snprintf(cacheRoot, sizeof(cacheRoot), ".samp_cache");
        snprintf(modelsDir, sizeof(modelsDir), ".samp_cache/models");
    }
    mkdir(cacheRoot, 0770);
    mkdir(modelsDir, 0770);
    SampDlSetCacheDir(modelsDir);
    fprintf(stderr, "samp-bridge: model cache dir = %s\n", modelsDir);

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
        // Iconic SA-MP sky/beach camera immediately before server sends SetPlayerCameraPos
        s_scriptCamActive = 1;
        s_scriptCamStyle = 2;
        s_scriptCamPos = CVector(1093.0f, -2036.0f, 90.0f);
        s_scriptCamLook = CVector(384.0f, -1557.0f, 20.0f);
        s_scriptCamDirty = 1;
        // Reveal entire San Andreas map immediately (1:1 SA-MP PC: no blue/fogged zones)
        memset(CTheZones::ZonesVisited, 1, sizeof(CTheZones::ZonesVisited));
        CTheZones::ZonesRevealed = 100;
        s_mapRevealed = 1;
        // Expand streaming budget in SA-MP mode so high-speed driving (e.g. Spinybed) keeps ground loaded
        if (CStreaming::ms_memoryAvailable < 256 * 1024 * 1024)
            CStreaming::ms_memoryAvailable = 256 * 1024 * 1024;
        // Clear any single-player init help popup (e.g. "Respect - Upgraded")
        CHud::SetHelpMessage(NULL, true, false, false);
        CHud::m_HelpMessage[0] = '\0';
        CHud::m_HelpMessageToPrint[0] = '\0';
    }
    if (CHud::m_HelpMessage[0] != '\0' || CHud::m_HelpMessageToPrint[0] != '\0') {
        CHud::SetHelpMessage(NULL, true, false, false);
        CHud::m_HelpMessage[0] = '\0';
        CHud::m_HelpMessageToPrint[0] = '\0';
    }

    float dt = CTimer::GetTimeStep() / 50.0f;
    if (dt < 0.001f) dt = 0.016f;
    if (dt > 0.2f) dt = 0.2f;

    SampDlState st;
    SampDlPoll(&st);
    UpdateUiBuffers(st);
    SyncCustomModels(st.customModelsVersion);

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
    if (st.applyCamPos) {
        s_scriptCamPos = CVector(st.camPos[0], st.camPos[1], st.camPos[2]);
        s_scriptCamActive = 1;
        s_scriptCamDirty = 1;
    }
    if (st.applyCamLook) {
        s_scriptCamLook = CVector(st.camLook[0], st.camLook[1], st.camLook[2]);
        s_scriptCamStyle = (st.camLookStyle == 1) ? CCamera::TRANS_INTERPOLATION : CCamera::TRANS_JUMP_CUT;
        s_scriptCamActive = 1;
        s_scriptCamDirty = 1;
    }
    if (st.applyInterpMove) {
        CVector from(st.interpMoveFrom[0], st.interpMoveFrom[1], st.interpMoveFrom[2]);
        CVector to(st.interpMoveTo[0], st.interpMoveTo[1], st.interpMoveTo[2]);
        TheCamera.VectorMoveLinear(&to, &from, (float)st.interpMoveTime, st.interpMoveMode == 1);
        TheCamera.WhoIsInControlOfTheCamera = SCRIPT_CAM_CONTROL;
        s_scriptCamPos = from;
        s_scriptCamActive = 1;
    }
    if (st.applyInterpTrack) {
        CVector from(st.interpTrackFrom[0], st.interpTrackFrom[1], st.interpTrackFrom[2]);
        CVector to(st.interpTrackTo[0], st.interpTrackTo[1], st.interpTrackTo[2]);
        TheCamera.VectorTrackLinear(&to, &from, (float)st.interpTrackTime, st.interpTrackMode == 1);
        TheCamera.WhoIsInControlOfTheCamera = SCRIPT_CAM_CONTROL;
        s_scriptCamLook = from;
        s_scriptCamActive = 1;
    }
    if (st.applyCamBehind) {
        s_pendingCamBehind = 1;
        s_scriptCamActive = 0;
        s_scriptCamDirty = 0;
    }

    // Freeze & hide local ped while pre-spawn / spectating so CJ never falls through unloaded collision into gray void
    int preSpawnOrSpec = (st.connState != SAMP_STATE_SPAWNED || st.spectating) ? 1 : 0;
    if (preSpawnOrSpec) {
        ped->m_nPhysicalFlags.bDoGravity = false;
        ped->SetUsesCollision(false);
        ped->SetIsVisible(false);
        ped->m_vecMoveSpeed = CVector(0.0f, 0.0f, 0.0f);
        CVector holdPos(s_scriptCamPos.x, s_scriptCamPos.y, s_scriptCamPos.z + 5.0f);
        CVector drift = ped->GetPosition() - holdPos;
        if (drift.x * drift.x + drift.y * drift.y + drift.z * drift.z > 9.0f) {
            CWorld::Remove(ped);
            ped->SetPosition(holdPos);
            CWorld::Add(ped);
        }
        s_wasPreSpawnFrozen = 1;
        if (!s_scriptCamActive && !s_pendingCamBehind) {
            s_scriptCamActive = 1;
            s_scriptCamDirty = 1;
        }
    } else if (s_wasPreSpawnFrozen) {
        s_wasPreSpawnFrozen = 0;
        ped->m_nPhysicalFlags.bDoGravity = true;
        ped->SetUsesCollision(true);
        ped->SetIsVisible(true);
        // Always restore camera behind local player right when spawning unless a script cam was explicitly set
        if (!st.applyCamPos && !st.applyCamLook && !st.applyInterpMove && !st.applyInterpTrack)
            s_pendingCamBehind = 1;
    }

    if (s_scriptCamActive) {
        if (s_scriptCamDirty) {
            s_scriptCamDirty = 0;
            CVector ld = s_scriptCamPos - s_scriptCamLoadedPos;
            if (ld.x * ld.x + ld.y * ld.y + ld.z * ld.z > 225.0f) {
                s_scriptCamLoadedPos = s_scriptCamPos;
                CStreaming::LoadScene(s_scriptCamPos);
                CStreaming::LoadSceneCollision(s_scriptCamPos);
            }
            TheCamera.SetCamPositionForFixedMode(s_scriptCamPos, CVector(0.0f, 0.0f, 0.0f));
            TheCamera.TakeControlNoEntity(s_scriptCamLook, (int16)s_scriptCamStyle, SCRIPT_CAM_CONTROL);
        } else if (TheCamera.WhoIsInControlOfTheCamera != SCRIPT_CAM_CONTROL) {
            TheCamera.SetCamPositionForFixedMode(s_scriptCamPos, CVector(0.0f, 0.0f, 0.0f));
            TheCamera.TakeControlNoEntity(s_scriptCamLook, CCamera::TRANS_JUMP_CUT, SCRIPT_CAM_CONTROL);
        }
    }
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
    if (st.applyVel)
        ped->m_vecMoveSpeed = CVector(st.setVel[0], st.setVel[1], st.setVel[2]);
    if (st.applySpecialAction)
        ped->m_nPedFlags.bIsDucking = (st.setSpecialAction == 1);
    if (st.applyWanted)
        ped->SetWantedLevel((int32)st.setWanted);
    if (st.applySkin) {
        int resolved = ResolvePedModel(st.setSkin, st.setCustomSkin);
        s_pendingLocalSkin = resolved;
        if (resolved < NUM_STOCK_MODEL_INFOS)
            CStreaming::RequestModel(resolved, STRFLAG_FORCE_LOAD);
    }
    if (s_pendingLocalSkin >= 0 && CStreaming::HasModelLoaded(s_pendingLocalSkin) &&
        CModelInfo::GetModelInfo(s_pendingLocalSkin) && CModelInfo::GetModelInfo(s_pendingLocalSkin)->GetRwObject()) {
        ped->SetModelIndex((uint32)s_pendingLocalSkin);
        s_pendingLocalSkin = -1;
    }
    if (st.applyPos) {
        float z = st.setPos[2];
        CVector targetPos(st.setPos[0], st.setPos[1], z);
        if (!preSpawnOrSpec) {
            CStreaming::LoadScene(targetPos);
            CStreaming::LoadSceneCollision(targetPos);
            if (st.applyPosFindZ) {
                bool found = false;
                float gz = CWorld::FindGroundZFor3DCoord(st.setPos[0], st.setPos[1], z + 50.0f, &found, NULL);
                if (found) z = gz + 1.2f;
            }
            targetPos.z = z;
            CWorld::Remove(ped);
            ped->SetPosition(targetPos);
            CWorld::Add(ped);
            ped->m_vecMoveSpeed = CVector(0.0f, 0.0f, 0.0f);
        }
    }
    if (st.applyRot) {
        float rad = st.setRot * (SAMP_PI / 180.0f);
        ped->AllocateMatrix();
        ped->SetHeading(rad);
        ped->m_fCurrentHeading = rad;
        ped->m_fDesiredHeading = rad;
        ped->UpdateRwMatrix();
    }
    if (s_pendingCamBehind && !preSpawnOrSpec) {
        s_pendingCamBehind = 0;
        s_scriptCamActive = 0;
        s_scriptCamDirty = 0;
        TheCamera.WhoIsInControlOfTheCamera = NO_ONE;
        TheCamera.RestoreWithJumpCut();
        ped->UpdateRwMatrix();
        TheCamera.SetCameraDirectlyBehindForFollowPed_CamOnAString();
    }
    if (st.applyPutVehicle) {
        CVehicle *veh = FindVehicleByServerId(st.putVehicleId);
        if (veh) {
            if (ped->m_pMyVehicle && CPools::GetVehiclePool().IsValidPtr(ped->m_pMyVehicle)) {
                if (ped->m_pMyVehicle->pDriver == ped) ped->m_pMyVehicle->RemoveDriver(true);
                else ped->m_pMyVehicle->RemovePassenger(ped);
            }
            if (st.putVehicleSeat == 0) veh->SetDriver(ped);
            else veh->AddPassenger(ped, (uint8)(st.putVehicleSeat - 1));
            ped->m_pMyVehicle = veh;
            ped->m_nPedFlags.bInVehicle = true;
            ped->SetPedPositionInCar();
        }
    }
    if (st.applyRemoveVehicle && ped->m_pMyVehicle) {
        CVehicle *veh = ped->m_pMyVehicle;
        if (CPools::GetVehiclePool().IsValidPtr(veh)) {
            if (veh->pDriver == ped) veh->RemoveDriver(true);
            else veh->RemovePassenger(ped);
            CVector exitPos = veh->GetPosition();
            exitPos.x += 2.0f;
            CWorld::Remove(ped);
            ped->SetPosition(exitPos);
            CWorld::Add(ped);
        }
        ped->m_pMyVehicle = NULL;
        ped->m_nPedFlags.bInVehicle = false;
    }

    if (st.connState >= SAMP_STATE_CONNECTED) {
        ProcessRemoveBuildings();
        SyncRemoteVehicles(dt);
        SyncRemotePlayers(dt);
        SyncObjects(dt);
        SyncPickups();
        SyncCheckpoints();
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
            float q[4] = {1.0f, 0.0f, 0.0f, 0.0f};
            if (myVeh->m_pMat) SampQuatFromMatrix(*myVeh->m_pMat, q);
            SampDlSendLocalInCar(srvVehId, p, myVeh->m_pMat ? q : NULL, myVeh->GetHeading(), myVeh->m_nHealth,
                                 ped->GetHealth(), ped->m_nArmour, vel, wep);
        } else {
            CPad *pad = CPad::GetPad(0);
            uint16_t lr = (uint16_t)(pad ? pad->NewState.LeftStickX : 0);
            uint16_t ud = (uint16_t)(pad ? pad->NewState.LeftStickY : 0);
            // Exact ReSAMP LocalPlayer.cpp GetKeys() mapping!
            uint16_t keys = 0;
            if (pad) {
                const CControllerState &s = pad->NewState;
                if (s.LeftShoulder1) keys |= 0x1;
                if (s.ShockButtonL) keys |= 0x2;
                if (s.ButtonCircle) keys |= 0x4;
                if (s.ButtonCross) keys |= 0x8;
                if (s.ButtonTriangle) keys |= 0x10;
                if (s.ButtonSquare) keys |= 0x20;
                if (s.RightShoulder2) keys |= 0x40;
                if (s.RightShoulder1) keys |= 0x80;
                if (s.LeftShoulder2) keys |= 0x100;
                if (s.ShockButtonR) keys |= 0x200;
                if (s.m_bPedWalk) keys |= 0x400;
                if (s.RightStickY < 0) keys |= 0x800;
                else if (s.RightStickY > 0) keys |= 0x1000;
                if (s.RightStickX < 0) keys |= 0x2000;
                else if (s.RightStickX > 0) keys |= 0x4000;
            }
            int spAction = ped->m_nPedFlags.bIsDucking ? 1 : 0;
            const CVector &pos = ped->GetPosition();
            float p[3] = {pos.x, pos.y, pos.z};
            float vel[3] = {ped->m_vecMoveSpeed.x, ped->m_vecMoveSpeed.y, ped->m_vecMoveSpeed.z};
            float q[4] = {1.0f, 0.0f, 0.0f, 0.0f};
            if (ped->m_pMat) SampQuatFromMatrix(*ped->m_pMat, q);
            SampDlSendLocalOnFoot(p, ped->m_pMat ? q : NULL, ped->GetHeading(), ped->GetHealth(), ped->m_nArmour, vel, wep,
                                  spAction, lr, ud, keys);
        }
        // Send local AimSync (ID 203) every ~120ms so PC players see where we aim
        if (now - s_lastAimSyncMs >= 120) {
            s_lastAimSyncMs = now;
            CCam &cam = TheCamera.Cams[TheCamera.ActiveCam];
            float fr[3] = {cam.Front.x, cam.Front.y, cam.Front.z};
            float cp[3] = {cam.Source.x, cam.Source.y, cam.Source.z};
            uint8_t ws = 2;
            if (ped->GetWeapon() && ped->GetWeapon()->m_nAmmoInClip <= 1) ws = (uint8_t)ped->GetWeapon()->m_nAmmoInClip;
            SampDlSendLocalAim((uint8_t)cam.Mode, fr, cp, 0.0f, 63, ws, 0x55);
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
