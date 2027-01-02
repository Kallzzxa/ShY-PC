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
#include "samp_archive.h"
#include "samp_dl.h"

#include "Animation/AnimBlendAssociation.h"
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
#include "Collision/ColPoint.h"
#include "Core/zones.h"
#include "Core/player.h"
#include "Event/Events.h"
#include "Task/TaskJumpFall.h"
#include "Vehicles/Automobile.h"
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
#include "Vehicles/Vehicle.h"
#include "Weapons/Weapon.h"
#include "Weapons/explosion.h"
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
static int s_appliedSpawnSeq = -1;
static int s_localDeadSent = 0;
static int s_lastLocalVehId = -1;
static int s_lastLocalSeat = -1;
static float s_lastLocalHealth = 100.0f;
static int s_lastLocalAmmo = -1;
static int s_lastLocalWeapon = 0;
static int s_classId = 0;
static int s_localSpecialAction = 0;
static int s_drunkLevel = 0;
static int s_damageReportVehId = -1;
static uint32_t s_damageReportPanels = 0;
static uint32_t s_damageReportDoors = 0;
static int s_damageReportLights = 0;
static int s_damageReportTires = 0;
static unsigned int s_damageReportMs = 0;
static int s_clearedInitFade = 0;
static int s_pendingLocalSkin = -1;
static int s_isDownloading = 0;
static int s_showNameTags = 1;
static int s_nameTagLOS = 0;
static int s_lastCustomModelsVer = -1;
static int s_scriptCamActive = 0;
static int s_scriptCamStyle = 2;
static int s_scriptCamDirty = 0;
static int s_wasPreSpawnFrozen = 0;
static CVector s_scriptCamPos(1093.0f, -2036.0f, 90.0f);
static CVector s_scriptCamLook(384.0f, -1557.0f, 20.0f);
static CVector s_scriptCamLoadedPos(0.0f, 0.0f, -9999.0f);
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
static char s_scoreboardText[65536];
static char s_gameText[320];
static char s_overlayText[8192];
static char s_dlStatusText[256];
static char s_dlTaskText[1200];
static char s_killfeedText[1024];
static char s_textDrawText[262144];
static char s_extraText[1024];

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
    uint32_t lastSyncMs;
    CVector curPos;
    CVector targetPos;
    CVector vel;
    float curHeading;
    float targetHeading;
    float animSpeed;
    int specialAction;
    int prevSpecialAction;
    int fightingStyle;
    CObject *jetpackObj;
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
    float curHeading;
    float targetHeading;
    // Visual state already pushed into the GTA entity (-2/-1 = not applied
    // yet), so colour/mod/paintjob/damage only re-apply when the server
    // value actually changes and never fight local driving damage.
    int appliedColor1;
    int appliedColor2;
    int appliedPaintjob;
    int appliedMods[14];
    uint32_t appliedPanelDamage;
    uint32_t appliedDoorDamage;
    int appliedLightDamage;
    int appliedTireDamage;
    int damageApplied;
    float appliedHealth;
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
    CVector pos;
};
static ServerPickupSlot s_pickups[SAMP_DL_MAX_PICKUPS];

struct ActorSlot {
    int used;
    int actorId;
    int skin;
    int requestedSkin;
    int appliedAnimSeq;
    unsigned int animEndMs;   // 0 = no timed end
    int animFreeze;
    int animFrozen;
    CPed *ped;
};
static ActorSlot s_actors[256];

struct AttachedSlot {
    int used;
    int playerId;
    int slot;
    int model;
    CObject *obj;
};
static AttachedSlot s_attached[128];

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

// Play an animation by SA-MP animlib/animname pair. Returns 1 when playing,
// 0 when the anim block is still streaming in (call again next tick), -1
// when the library or animation does not exist.
static int PlayNamedAnimation(CPed *ped, const char *lib, const char *name,
                              float delta, int loop, int lockX, int lockY,
                              int partial, int restart)
{
    if (!ped || !ped->m_pRwObject || !lib || !name)
        return -1;
    CAnimBlock *block = CAnimManager::GetAnimationBlock(lib);
    if (!block)
        return -1;
    if (!block->m_loaded) {
        int32 blockIndex = CAnimManager::GetAnimationBlockIndex(lib);
        if (blockIndex >= 0)
            CStreaming::RequestAnimations(blockIndex, STRFLAG_FORCE_LOAD);
        return 0;
    }
    CAnimBlendHierarchy *hier = CAnimManager::GetAnimation(name, block);
    if (!hier)
        return -1;
    RpClump *clump = (RpClump *)ped->m_pRwObject;
    int32 flags = ABA_FLAG_ISPLAYING;
    if (loop) flags |= ABA_FLAG_ISLOOPED;
    if (partial) flags |= ABA_FLAG_ISPARTIAL;
    if (!lockX && !lockY) flags |= ABA_FLAG_CANEXTRACTVELOCITY;
    else if (!lockX) flags |= ABA_FLAG_CANEXTRACTXVELOCITY;

    CAnimBlendAssociation *existing = NULL;
    CAnimBlendAssociation *other = RpAnimBlendClumpGetFirstAssociation(clump);
    while (other) {
        if (other->GetAnimHierarchy() == hier)
            existing = other;
        other = RpAnimBlendGetNextAssociation(other);
    }
    if (existing && !restart) {
        existing->SetFlags((uint32)flags);
        existing->SetBlend(1.0f, 0.0f);
        if (existing->GetSpeed() == 0.0f)
            existing->SetSpeed(1.0f);
        return 1;
    }
    CAnimBlendAssociation *anim =
        CAnimManager::BlendAnimation(clump, hier, flags, delta > 0.0f ? delta : 4.1f);
    if (!anim)
        return -1;
    anim->SetFlags((uint32)flags);
    anim->SetBlend(1.0f, 0.0f);
    anim->SetSpeed(1.0f);
    if (restart)
        anim->SetCurrentTime(0.0f);
    if (!partial) {
        other = RpAnimBlendClumpGetFirstAssociation(clump);
        while (other) {
            if (other != anim && !other->IsFlagSet(ABA_FLAG_ISPARTIAL))
                other->SetBlend(0.0f, 0.0f);
            other = RpAnimBlendGetNextAssociation(other);
        }
    }
    RpAnimBlendClumpUpdateAnimations(clump, 0.0f, true);
    return 1;
}

// Partial (upper-body) variant of ForceAnimation for handsup/phone style
// actions that must not kill the locomotion animation underneath.
static void PlayPartialAnimation(CPed *ped, AssocGroupId group, AnimationId animId, int loop)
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
        anim = CAnimManager::BlendAnimation(clump, group, animId, 4.1f);
    if (!anim)
        return;
    anim->SetFlag(ABA_FLAG_ISPLAYING | ABA_FLAG_ISPARTIAL);
    if (loop)
        anim->SetFlag(ABA_FLAG_ISLOOPED);
    anim->SetBlend(1.0f, 0.0f);
    anim->SetSpeed(1.0f);
}

// Blend out partial (upper-body) animations, e.g. when a special action
// like hands-up or carry ends.
static void ClearPartialAnimations(CPed *ped)
{
    if (!ped || !ped->m_pRwObject)
        return;
    RpClump *clump = (RpClump *)ped->m_pRwObject;
    CAnimBlendAssociation *other = RpAnimBlendClumpGetFirstAssociation(clump);
    while (other) {
        if (other->IsFlagSet(ABA_FLAG_ISPARTIAL)) {
            other->ClearFlag(ABA_FLAG_ISLOOPED);
            other->SetBlend(0.0f, 0.0f);
        }
        other = RpAnimBlendGetNextAssociation(other);
    }
}

// Blend every non-partial animation out and fall back to idle
// (ClearActorAnimations / special action end).
static void ClearPedAnimations(CPed *ped)
{
    if (!ped || !ped->m_pRwObject)
        return;
    RpClump *clump = (RpClump *)ped->m_pRwObject;
    CAnimBlendAssociation *other = RpAnimBlendClumpGetFirstAssociation(clump);
    while (other) {
        other->ClearFlag(ABA_FLAG_ISLOOPED);
        other->SetBlend(0.0f, 0.0f);
        other = RpAnimBlendGetNextAssociation(other);
    }
    ForceAnimation(ped, ped->m_motionAnimGroup, ANIM_STD_IDLE, 1.0f);
}

static int IsValidFightingStyle(int style)
{
    return style == 4 || style == 5 || style == 6 || style == 7 ||
           style == 15 || style == 16;
}

// SA-MP fighting styles are GTA melee combo sets: 4 normal, 5 boxing,
// 6 kung-fu, 7 knee-head, 15 grab-kick, 16 elbow.
static void ApplyFightingStyle(CPed *ped, int style)
{
    if (!ped || !IsValidFightingStyle(style))
        return;
    if (ped->m_nExtraMeleeCombo != (uint8)style) {
        ped->m_nExtraMeleeCombo = (uint8)style;
        ped->m_nExtraMeleeComboFlags = 0xf;
    }
}

// True when the special action owns the whole body, so locomotion must not
// overwrite it (dance, pissing, jetpack hover).
static int SpecialActionOwnsBody(int action)
{
    return (action >= 5 && action <= 8) || action == 2 || action == 68;
}

// Visual side of SetPlayerSpecialAction for local and remote peds. Called
// every tick while the action is active; every branch is idempotent.
static void ApplySpecialActionVisual(CPed *ped, int action, int isLocal)
{
    if (!ped)
        return;
    ped->m_nPedFlags.bIsDucking = (action == 1);
    ped->m_nPedFlags.bUsingMobilePhone = (action == 11);
    switch (action) {
    case 2: // jetpack: real flight task locally, hover anim remotely
        if (isLocal) {
            if (!ped->GetPedIntelligence()->GetTaskJetPack()) {
                CTask *task = new CTaskSimpleJetPack(NULL, 10.0f, 0, NULL);
                CEventScriptCommand event(TASK_PRIORITY_PRIMARY, task, false);
                ped->GetPedIntelligence()->AddEvent(event, false);
            }
        } else {
            ForceAnimation(ped, ANIM_PLAYER_JETPACK_PED, ANIM_STD_IDLE, 1.0f);
        }
        break;
    case 5: case 6: case 7: case 8: { // dance styles 1..4
        static const char *const danceLibs[4] = {"WOP", "GFUNK", "RUNNINGMAN", "STRIP"};
        static const char *const danceAnims[4] = {"DANCE_LOOP", "DANCE_LOOP", "DANCE_LOOP", "STR_Loop_B"};
        PlayNamedAnimation(ped, danceLibs[action - 5], danceAnims[action - 5],
                           4.1f, 1, 1, 1, 0, 0);
        break;
    }
    case 10: // hands up (upper body, can still walk)
        PlayPartialAnimation(ped, ANIM_STD_PED, ANIM_STD_HANDSUP, 1);
        break;
    case 11: // cellphone
        PlayPartialAnimation(ped, ANIM_STD_PED, ANIM_STD_PHONE_TALK, 1);
        break;
    case 20: case 22: case 23: // drink beer / wine / sprunk
        PlayNamedAnimation(ped, "BAR", "dnk_stndM_loop", 4.1f, 1, 1, 1, 1, 0);
        break;
    case 21: // smoke cigarette
        PlayNamedAnimation(ped, "SMOKING", "M_smkstnd_loop", 4.1f, 1, 1, 1, 1, 0);
        break;
    case 24: // cuffed: PC bends the arm bones; closest stock partial is handsup
        PlayPartialAnimation(ped, ANIM_STD_PED, ANIM_STD_HANDSUP, 1);
        break;
    case 25: // carry
        PlayNamedAnimation(ped, "CARRY", "crry_prtial", 4.1f, 1, 1, 1, 1, 0);
        break;
    case 68: // pissing
        PlayNamedAnimation(ped, "PAULNMAC", "PISS_LOOP", 4.1f, 1, 1, 1, 0, 0);
        break;
    default:
        break;
    }
    if (isLocal && action != 2 && ped->GetPedIntelligence()->GetTaskJetPack())
        ped->GetPedIntelligence()->GetTaskJetPack()->DropJetPack(ped);
}

static void RemoveRemotePed(RemotePedSlot &slot)
{
    if (slot.jetpackObj && CPools::GetObjectPool().IsValidPtr(slot.jetpackObj)) {
        CWorld::Remove(slot.jetpackObj);
        delete slot.jetpackObj;
    }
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

static void ResetVehVisual(RemoteVehSlot &slot)
{
    slot.appliedColor1 = -2;
    slot.appliedColor2 = -2;
    slot.appliedPaintjob = -2;
    memset(slot.appliedMods, 0, sizeof(slot.appliedMods));
    slot.appliedPanelDamage = 0;
    slot.appliedDoorDamage = 0;
    slot.appliedLightDamage = 0;
    slot.appliedTireDamage = 0;
    slot.damageApplied = 0;
    slot.appliedHealth = -1.0f;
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
            ResetVehVisual(s_remoteVehs[i]);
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

static int ComponentUpgradeId(int component)
{
    CBaseModelInfo *mi = CModelInfo::GetModelInfo(component);
    if (!mi)
        return -1;
    return ((CAtomicModelInfo *)mi)->GetUpgradeId();
}

// Push server colour / paintjob / components / damage / health into the GTA
// vehicle, only where the server value changed since the last apply.
static void ApplyVehicleVisual(RemoteVehSlot *slot, const SampDlRemoteVehicle &rv)
{
    CVehicle *veh = slot->veh;
    if (!veh || !veh->m_pRwObject)
        return;

    if (rv.color1 >= 0 && rv.color1 <= 255 && rv.color1 != slot->appliedColor1) {
        veh->m_colour1 = (uint8)rv.color1;
        slot->appliedColor1 = rv.color1;
    }
    if (rv.color2 >= 0 && rv.color2 <= 255 && rv.color2 != slot->appliedColor2) {
        veh->m_colour2 = (uint8)rv.color2;
        slot->appliedColor2 = rv.color2;
    }

    if (rv.paintjob != slot->appliedPaintjob) {
        if (rv.paintjob < 0) {
            veh->SetRemap(-1);
            slot->appliedPaintjob = rv.paintjob;
        } else {
            CVehicleModelInfo *mi =
                (CVehicleModelInfo *)CModelInfo::GetModelInfo(veh->GetModelIndex());
            if (mi && rv.paintjob < mi->GetNumRemaps()) {
                veh->SetRemap(rv.paintjob);
                slot->appliedPaintjob = rv.paintjob;
            } else {
                // Model has no such paintjob: remember it so we do not retry
                // (and never index past the remap table).
                slot->appliedPaintjob = rv.paintjob;
            }
        }
    }

    // Components: remove applied parts the server no longer lists, add the
    // rest once their models have streamed in.
    for (int i = 0; i < 14; i++) {
        int applied = slot->appliedMods[i];
        if (!applied)
            continue;
        int wanted = 0;
        for (int j = 0; j < 14; j++)
            if (rv.mods[j] == applied) wanted = 1;
        if (wanted)
            continue;
        // Removing by slot would also strip a newer part in the same slot,
        // so only remove when no wanted component shares the upgrade slot.
        int upgradeId = ComponentUpgradeId(applied);
        int slotTaken = 0;
        for (int j = 0; j < 14; j++) {
            if (rv.mods[j] && rv.mods[j] != applied &&
                ComponentUpgradeId(rv.mods[j]) == upgradeId)
                slotTaken = 1;
        }
        if (!slotTaken && upgradeId >= 0)
            veh->RemoveVehicleUpgrade(applied);
        slot->appliedMods[i] = 0;
    }
    for (int j = 0; j < 14; j++) {
        int component = rv.mods[j];
        if (component < 1000 || component > 1193)
            continue;
        int already = 0;
        for (int i = 0; i < 14; i++)
            if (slot->appliedMods[i] == component) already = 1;
        if (already)
            continue;
        CBaseModelInfo *mi = CModelInfo::GetModelInfo(component);
        if (!mi)
            continue;
        if (!CStreaming::HasModelLoaded(component)) {
            CStreaming::RequestModel(component, STRFLAG_FORCE_LOAD);
            continue;
        }
        veh->AddVehicleUpgrade(component);
        for (int i = 0; i < 14; i++) {
            if (!slot->appliedMods[i]) {
                slot->appliedMods[i] = component;
                break;
            }
        }
    }

    int damageChanged = !slot->damageApplied ||
                        slot->appliedPanelDamage != rv.panelDamage ||
                        slot->appliedDoorDamage != rv.doorDamage ||
                        slot->appliedLightDamage != rv.lightDamage ||
                        slot->appliedTireDamage != rv.tireDamage;
    if (damageChanged) {
        int baseType = veh->GetBaseVehicleType();
        if (baseType == VEHICLE_TYPE_CAR || baseType == VEHICLE_TYPE_MONSTERTRUCK ||
            baseType == VEHICLE_TYPE_QUADBIKE || baseType == VEHICLE_TYPE_HELI ||
            baseType == VEHICLE_TYPE_PLANE) {
            CAutomobile *car = (CAutomobile *)veh;
            if (!rv.panelDamage && !rv.doorDamage && !rv.lightDamage && !rv.tireDamage &&
                slot->damageApplied) {
                car->Fix();
            } else {
                // Panels: 4 bits each in ePanels order. Doors: one byte each
                // for bonnet, boot, front-left, front-right. Lights: status
                // bits at 0/2/4/6. Tires: bit0 rear-right, bit1 front-right,
                // bit2 rear-left, bit3 front-left.
                for (int i = 0; i < MAX_PANELS; i++) {
                    uint32_t status = (rv.panelDamage >> (i * 4)) & 0xF;
                    if (status > 3) status = 3;
                    car->Damage.SetPanelStatus(i, status);
                }
                static const int doorOrder[4] = {BONNET, BOOT, FRONT_LEFT_DOOR, FRONT_RIGHT_DOOR};
                for (int i = 0; i < 4; i++) {
                    uint32_t status = (rv.doorDamage >> (i * 8)) & 0x7;
                    if (status > 4) status = 4;
                    car->Damage.SetDoorStatus((eDoors)doorOrder[i], status);
                }
                for (int i = 0; i < MAX_LIGHTS; i++)
                    car->Damage.SetLightStatus((eLights)i, (rv.lightDamage >> (i * 2)) & 1);
                static const int wheelOrder[4] = {REAR_RIGHT_WHEEL, FRONT_RIGHT_WHEEL,
                                                  REAR_LEFT_WHEEL, FRONT_LEFT_WHEEL};
                for (int i = 0; i < 4; i++) {
                    int burst = (rv.tireDamage >> i) & 1;
                    car->Damage.SetWheelStatus(wheelOrder[i],
                                               burst ? DT_WHEEL_BURST : DT_WHEEL_INTACT);
                }
                car->SetupDamageAfterLoad();
                car->SetPanelDamage(WINDSCREEN_PANEL, true);
                veh->m_nVehicleFlags.bIsDamaged =
                    (rv.panelDamage || rv.doorDamage || rv.lightDamage || rv.tireDamage) != 0;
            }
        }
        slot->appliedPanelDamage = rv.panelDamage;
        slot->appliedDoorDamage = rv.doorDamage;
        slot->appliedLightDamage = rv.lightDamage;
        slot->appliedTireDamage = rv.tireDamage;
        slot->damageApplied = 1;
    }

    if (rv.health > 0.0f && rv.health != slot->appliedHealth) {
        veh->m_nHealth = rv.health;
        slot->appliedHealth = rv.health;
    }
}

static void SyncRemoteVehicles(float dt)
{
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

    // Frame-rate independent exponential smoothing (exact smooth feel at 20..120 FPS)
    float posAlpha = 1.0f - expf(-12.0f * dt);
    if (posAlpha > 1.0f) posAlpha = 1.0f;
    float rotAlpha = 1.0f - expf(-14.0f * dt);
    if (rotAlpha > 1.0f) rotAlpha = 1.0f;

    CPed *local = CWorld::Players[0].pPed;
    for (int j = 0; j < count; j++) {
        const SampDlRemoteVehicle &rv = list[j];
        if (rv.model < 400 || rv.model > 611) continue;
        RemoteVehSlot *slot = FindOrAllocVehSlot(rv.vehicleId);
        if (!slot) continue;

        if (slot->veh && !CPools::GetVehiclePool().IsValidPtr(slot->veh)) {
            slot->veh = NULL;
            slot->model = 0;
            ResetVehVisual(*slot);
        }
        // Linked to another interior: not visible here (PC behaviour), unless
        // the local player is sitting in it.
        if (rv.interior != CGame::currArea &&
            (!local || !slot->veh || local->m_pMyVehicle != slot->veh)) {
            if (slot->veh) {
                CWorld::Remove(slot->veh);
                delete slot->veh;
                slot->veh = NULL;
                slot->model = 0;
                slot->requested = 0;
                ResetVehVisual(*slot);
            }
            continue;
        }
        slot->driverId = rv.driverId;
        slot->targetPos = CVector(rv.pos[0], rv.pos[1], rv.pos[2]);
        slot->vel = CVector(rv.vel[0], rv.vel[1], rv.vel[2]);
        slot->targetHeading = rv.headingRad;

        float vehDistSq = 0.0f;
        if (local) {
            CVector lp = local->GetPosition();
            float dx = rv.pos[0] - lp.x, dy = rv.pos[1] - lp.y;
            vehDistSq = dx * dx + dy * dy;
        }
        if (slot->veh && vehDistSq > 450.0f * 450.0f &&
            (!local || local->m_pMyVehicle != slot->veh)) {
            // Beyond stream range: drop the GTA entity, keep the network slot
            CWorld::Remove(slot->veh);
            delete slot->veh;
            slot->veh = NULL;
            slot->model = 0;
            slot->requested = 0;
            ResetVehVisual(*slot);
        }
        if (!slot->veh) {
            if (vehDistSq > 400.0f * 400.0f) continue;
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
            veh->SetPosition(slot->targetPos);
            veh->SetHeading(slot->targetHeading);
            veh->SetAreaCode((uint8)rv.interior);
            CWorld::Add(veh);
            slot->veh = veh;
            slot->model = rv.model;
            slot->curPos = slot->targetPos;
            slot->curHeading = slot->targetHeading;
            ResetVehVisual(*slot);
        } else if (!local || local->m_pMyVehicle != slot->veh) {
            // Velocity dead-reckoning between network packets so vehicles glide smoothly
            float velMagSq = slot->vel.x * slot->vel.x + slot->vel.y * slot->vel.y + slot->vel.z * slot->vel.z;
            if (velMagSq > 0.000001f && velMagSq < 4.0f)
                slot->targetPos = slot->targetPos + slot->vel * (dt * 50.0f);
            CVector prevVehPos = slot->curPos;
            CVector diff = slot->targetPos - slot->curPos;
            float distSq = diff.x * diff.x + diff.y * diff.y + diff.z * diff.z;
            if (distSq > 225.0f) {
                slot->curPos = slot->targetPos;
                slot->curHeading = slot->targetHeading;
            } else {
                slot->curPos = slot->curPos + diff * posAlpha;
                float dAng = NormaliseAngle(slot->targetHeading - slot->curHeading);
                slot->curHeading = NormaliseAngle(slot->curHeading + dAng * rotAlpha);
            }
            CVector md = slot->curPos - prevVehPos;
            if (md.x * md.x + md.y * md.y + md.z * md.z > 0.000004f) {
                CWorld::Remove(slot->veh);
                slot->veh->SetPosition(slot->curPos);
                slot->veh->SetHeading(slot->curHeading);
                CWorld::Add(slot->veh);
            } else {
                slot->veh->SetHeading(slot->curHeading);
            }
            if (rv.params[0] <= 1) slot->veh->SetEngineOn(rv.params[0] != 0);
            if (rv.params[1] <= 1) slot->veh->m_nVehicleFlags.bLightsOn = rv.params[1] != 0;
            if (rv.params[3] <= 1) slot->veh->SetCarDoorLocks(rv.params[3] ? CARLOCK_LOCKED : CARLOCK_UNLOCKED);
            slot->veh->SetMoveSpeed(slot->vel.x, slot->vel.y, slot->vel.z);
            slot->veh->UpdateRwMatrix();
            slot->veh->UpdateRwFrame();
        }
        // Colour/mod/paintjob/damage/health, also for the vehicle the local
        // player drives (diff-based, so local crash damage is not undone).
        if (slot->veh)
            ApplyVehicleVisual(slot, rv);
    }
}

// Jetpack model (370) strapped to a remote ped's back while their special
// action is USE_JETPACK; removed as soon as the action ends.
static void SyncRemoteJetpack(RemotePedSlot *slot)
{
    int want = slot->ped && slot->specialAction == 2 && slot->inVehicleId < 0;
    if (!want) {
        if (slot->jetpackObj && CPools::GetObjectPool().IsValidPtr(slot->jetpackObj)) {
            CWorld::Remove(slot->jetpackObj);
            delete slot->jetpackObj;
        }
        slot->jetpackObj = NULL;
        return;
    }
    if (!slot->jetpackObj) {
        if (!CStreaming::HasModelLoaded(370)) {
            CStreaming::RequestModel(370, STRFLAG_FORCE_LOAD);
            return;
        }
        CObject *obj = CObject::Create(370, true);
        if (!obj)
            return;
        obj->ObjectCreatedBy = GAME_OBJECT;
        obj->SetIsStatic(true);
        obj->m_nPhysicalFlags.bDoGravity = false;
        obj->SetUsesCollision(false);
        CWorld::Add(obj);
        slot->jetpackObj = obj;
    }
    float heading = slot->curHeading;
    float backX = sinf(heading) * 0.28f;
    float backY = -cosf(heading) * 0.28f;
    CVector pos(slot->curPos.x + backX, slot->curPos.y + backY, slot->curPos.z + 0.15f);
    CWorld::Remove(slot->jetpackObj);
    slot->jetpackObj->SetPosition(pos);
    slot->jetpackObj->SetOrientation(0.0f, 0.0f, heading);
    CWorld::Add(slot->jetpackObj);
    slot->jetpackObj->UpdateRwMatrix();
    slot->jetpackObj->UpdateRwFrame();
}

static void SyncRemotePlayers(float dt)
{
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

    // Frame-rate independent exponential smoothing for butter-smooth remote players
    float posAlpha = 1.0f - expf(-14.0f * dt);
    if (posAlpha > 1.0f) posAlpha = 1.0f;
    float rotAlpha = 1.0f - expf(-16.0f * dt);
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
        slot->specialAction = rp.specialAction;
        slot->fightingStyle = rp.fightingStyle;
        slot->color = rp.color;
        slot->inVehicleId = rp.inVehicleId;
        slot->seatId = rp.seatId;
        slot->targetPos = CVector(rp.pos[0], rp.pos[1], rp.pos[2]);
        slot->vel = CVector(rp.vel[0], rp.vel[1], rp.vel[2]);
        slot->targetHeading = rp.headingRad;
        slot->bubbleActive = rp.bubbleActive;
        slot->lastSyncMs = rp.lastSyncMs;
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
            ped->GetPedIntelligence()->SetPedDecisionMakerType(CDecisionMakerTypes::PLAYER_DECISION_MAKER);
            ped->m_nPhysicalFlags.bNotDamagedByCollisions = true;
            ped->m_nPhysicalFlags.bDoGravity = false;
            ped->GetPedIntelligence()->FlushIntelligence();
            slot->ped = ped;
            slot->skin = spawnModel;
            slot->curPos = slot->targetPos;
            slot->curHeading = slot->targetHeading;
        } else if (desiredModel != slot->skin) {
            if (CStreaming::HasModelLoaded(desiredModel) && CModelInfo::GetModelInfo(desiredModel) &&
                CModelInfo::GetModelInfo(desiredModel)->GetRwObject()) {
                slot->ped->SetModelIndex((uint32)desiredModel);
                slot->skin = desiredModel;
            } else if (desiredModel < NUM_STOCK_MODEL_INFOS && slot->requestedSkin != desiredModel) {
                CStreaming::RequestModel(desiredModel, STRFLAG_FORCE_LOAD);
                slot->requestedSkin = desiredModel;
            }
        }

        if (!slot->ped) continue;

        CVehicle *veh = (rp.inVehicleId >= 0) ? FindVehicleByServerId(rp.inVehicleId) : NULL;
        if (veh) {
            slot->curPos = veh->GetPosition();
            slot->curHeading = veh->GetHeading();
            CWorld::Remove(slot->ped);
            slot->ped->SetPosition(veh->GetPosition());
            slot->ped->SetHeading(veh->GetHeading());
            CWorld::Add(slot->ped);
            slot->ped->m_nPedFlags.bInVehicle = true;
            slot->ped->m_pMyVehicle = veh;
            slot->ped->m_nPedFlags.bIsDucking = false;
            slot->ped->m_nPedFlags.bUsingMobilePhone = false;
            ApplyFightingStyle(slot->ped, slot->fightingStyle);
            slot->ped->m_nHealth = (float)slot->health;
            slot->ped->m_nArmour = (float)slot->armour;
            AssocGroupId grp; AnimationId aid;
            DriverAnimation(veh, grp, aid);
            ForceAnimation(slot->ped, grp, aid, 1.0f);
            slot->ped->UpdateRwMatrix();
            slot->ped->UpdateRwFrame();
            continue;
        } else if (slot->ped->m_nPedFlags.bInVehicle) {
            slot->ped->m_nPedFlags.bInVehicle = false;
            slot->ped->m_pMyVehicle = NULL;
        }

        // Smooth on-foot position interpolation with velocity dead-reckoning (snap if > 15m)
        float velMagSq = slot->vel.x * slot->vel.x + slot->vel.y * slot->vel.y + slot->vel.z * slot->vel.z;
        if (velMagSq > 0.000001f && velMagSq < 1.5f) {
            slot->targetPos.x += slot->vel.x * (dt * 50.0f);
            slot->targetPos.y += slot->vel.y * (dt * 50.0f);
            // Z: trust the packet, extrapolating vertical velocity makes peds fly
        }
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

        float moveX = (slot->curPos.x - prevPos.x) / (dt > 0.001f ? dt : 0.016f);
        float moveY = (slot->curPos.y - prevPos.y) / (dt > 0.001f ? dt : 0.016f);
        float netSpd = sqrtf(slot->vel.x * slot->vel.x + slot->vel.y * slot->vel.y) * 50.0f;
        float visSpd = sqrtf(moveX * moveX + moveY * moveY);
        float targetSpd = netSpd > visSpd ? netSpd : visSpd;
        slot->animSpeed = slot->animSpeed * 0.7f + targetSpd * 0.3f;

        CVector pedDelta = slot->curPos - prevPos;
        if (pedDelta.x * pedDelta.x + pedDelta.y * pedDelta.y + pedDelta.z * pedDelta.z > 0.000004f) {
            CWorld::Remove(slot->ped);
            slot->ped->SetPosition(slot->curPos);
            slot->ped->SetHeading(slot->curHeading);
            CWorld::Add(slot->ped);
        } else {
            slot->ped->SetHeading(slot->curHeading);
        }
        slot->ped->m_fCurrentHeading = slot->curHeading;
        slot->ped->m_fDesiredHeading = slot->curHeading;
        slot->ped->m_vecMoveSpeed = CVector(0.0f, 0.0f, 0.0f);
        slot->ped->m_nHealth = (float)slot->health;
        slot->ped->m_nArmour = (float)slot->armour;

        if (rp.weapon != slot->weapon && rp.weapon >= 0 && rp.weapon < 47) {
            slot->weapon = rp.weapon;
            slot->ped->ClearWeapons();
            if (rp.weapon > 0) {
                slot->ped->GiveWeapon((eWeaponType)rp.weapon, 9999, true);
                slot->ped->SetCurrentWeapon((eWeaponType)rp.weapon);
            }
        }
        // Weapon model may not be streamed in yet when GiveWeapon ran, leaving
        // the ped holding nothing. Request it and re-attach once loaded.
        if (slot->weapon > 0 && !slot->ped->m_pWeaponClump) {
            int wmodel = CWeaponInfo::GetWeaponInfo((eWeaponType)slot->weapon, WEAPONSKILL_STD)->GetModelId();
            if (wmodel > 0) {
                if (CStreaming::HasModelLoaded(wmodel))
                    slot->ped->SetCurrentWeapon((eWeaponType)slot->weapon);
                else
                    CStreaming::RequestModel(wmodel, STRFLAG_FORCE_LOAD);
            }
        }

        eMoveState animState;
        AnimationId animId;
        float rate = 1.0f;
        if ((rp.keys & 2) && slot->animSpeed <= 2.2f) {
            animState = PEDMOVE_WALK; animId = ANIM_STD_WALK;
        } else if ((rp.keys & 2048) && slot->animSpeed > 0.35f) {
            animState = PEDMOVE_WALK; animId = ANIM_STD_WALK;
        } else if ((rp.keys & 8) && slot->animSpeed > 3.5f) {
            animState = PEDMOVE_SPRINT; animId = ANIM_STD_RUNFAST;
        } else if (slot->animSpeed > 5.5f) {
            animState = PEDMOVE_SPRINT; animId = ANIM_STD_RUNFAST;
        } else if (slot->animSpeed > 2.2f) {
            animState = PEDMOVE_RUN; animId = ANIM_STD_RUN;
        } else if (slot->animSpeed > 0.35f) {
            animState = PEDMOVE_WALK; animId = ANIM_STD_WALK;
        } else {
            animState = PEDMOVE_STILL; animId = ANIM_STD_IDLE;
        }
        if (animState != PEDMOVE_STILL) {
            float nom = (animState == PEDMOVE_WALK) ? 1.2f : (animState == PEDMOVE_RUN ? 4.5f : 7.0f);
            rate = slot->animSpeed / nom;
            if (rate < 0.6f) rate = 0.6f;
            if (rate > 1.6f) rate = 1.6f;
        }
        slot->ped->SetMoveState(animState);
        slot->ped->m_eMoveStateAnim = animState;
        ApplyFightingStyle(slot->ped, slot->fightingStyle);
        if (slot->specialAction != slot->prevSpecialAction) {
            ClearPartialAnimations(slot->ped);
            slot->prevSpecialAction = slot->specialAction;
        }
        if (SpecialActionOwnsBody(slot->specialAction)) {
            // Dance / pissing / jetpack hover own the whole body.
            ApplySpecialActionVisual(slot->ped, slot->specialAction, 0);
        } else if (slot->specialAction == 1 && animState == PEDMOVE_STILL) {
            ForceAnimation(slot->ped, ANIM_STD_PED, ANIM_STD_WEAPON_CROUCH, 1.0f);
            ApplySpecialActionVisual(slot->ped, slot->specialAction, 0);
        } else {
            ForceAnimation(slot->ped, slot->ped->m_motionAnimGroup, animId, rate);
            // Partial actions (hands up, phone, carry, drink, smoke, cuffed)
            // layer over locomotion; duck/phone flags are set here too.
            ApplySpecialActionVisual(slot->ped, slot->specialAction, 0);
        }
        SyncRemoteJetpack(slot);
        slot->ped->UpdateRwMatrix();
        slot->ped->UpdateRwFrame();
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
    CPlayerPed *localPed = FindPlayerPed(0);
    CVector localPos = localPed ? localPed->GetPosition() : CVector(0.0f, 0.0f, 0.0f);
    for (int j = 0; j < count; j++) {
        const SampDlObject &so = list[j];
        int gtaModel = ResolveObjectModel(so.model);
        if (gtaModel < 0) continue;
        ServerObjSlot *slot = FindOrAllocObjSlot(so.objectId);
        if (!slot) continue;

        // Distance streaming like PC: only materialise objects inside their
        // draw distance, so far mapping cannot exhaust the object pool and
        // starve nearby mapping. Hysteresis avoids pop-in thrash at the edge.
        float dd = so.drawDist > 0.0f ? so.drawDist : 300.0f;
        if (dd > 1000.0f) dd = 1000.0f;
        float odx = so.pos[0] - localPos.x, ody = so.pos[1] - localPos.y;
        float odistSq = odx * odx + ody * ody;
        if (slot->obj && odistSq > (dd * 1.25f) * (dd * 1.25f)) {
            CWorld::Remove(slot->obj);
            delete slot->obj;
            slot->obj = NULL;
            slot->model = 0;
            slot->requested = 0;
            continue;
        }
        if (!slot->obj && odistSq > dd * dd) continue;

        if (slot->obj && !CPools::GetObjectPool().IsValidPtr(slot->obj)) {
            slot->obj = NULL;
            slot->model = 0;
        }
        if (slot->obj && slot->model != gtaModel) {
            CWorld::Remove(slot->obj);
            delete slot->obj;
            slot->obj = NULL;
            slot->model = 0;
            slot->requested = 0;
        }
        if (!slot->obj) {
            if (!CStreaming::HasModelLoaded(gtaModel)) {
                if (gtaModel < NUM_STOCK_MODEL_INFOS) {
                    CStreaming::RequestModel(gtaModel, STRFLAG_PRIORITY_LOAD | STRFLAG_FORCE_LOAD);
                    slot->requested = 1;
                    queuedNewModel = 1;
                }
                continue;
            }
            CObject *obj = CObject::Create(gtaModel, true);
            if (!obj) continue;
            obj->ObjectCreatedBy = GAME_OBJECT;
            obj->SetIsStatic(true);
            obj->m_nPhysicalFlags.bInfiniteMass = true;
            obj->m_nPhysicalFlags.bInfiniteMassFixed = true;
            obj->m_nPhysicalFlags.bDoGravity = false;
            obj->SetUsesCollision(true);
            {
                CBaseModelInfo *mi = CModelInfo::GetModelInfo(gtaModel);
                if (mi) {
                    mi->SetAlpha(255);
                    if (mi->GetLodDistanceUnscaled() < dd) mi->SetLodDistance(dd);
                }
            }
            slot->curPos = CVector(so.pos[0], so.pos[1], so.pos[2]);
            slot->curRotDeg = CVector(so.rotDeg[0], so.rotDeg[1], so.rotDeg[2]);
            obj->SetPosition(slot->curPos);
            obj->SetOrientation(slot->curRotDeg.x * (SAMP_PI / 180.0f),
                                slot->curRotDeg.y * (SAMP_PI / 180.0f),
                                slot->curRotDeg.z * (SAMP_PI / 180.0f));
            CWorld::Add(obj);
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


static void SyncActors()
{
    static SampDlActor list[256];
    int count = 0;
    SampDlPollActors(list, 256, &count);
    for (int i = 0; i < 256; i++) {
        if (!s_actors[i].used) continue;
        int found = 0;
        for (int j = 0; j < count; j++)
            if (list[j].actorId == s_actors[i].actorId) { found = 1; break; }
        if (!found) {
            if (s_actors[i].ped && CPools::GetPedPool().IsValidPtr(s_actors[i].ped)) {
                CWorld::Remove(s_actors[i].ped);
                delete s_actors[i].ped;
            }
            memset(&s_actors[i], 0, sizeof(s_actors[i]));
        }
    }
    for (int j = 0; j < count; j++) {
        const SampDlActor &ac = list[j];
        ActorSlot *slot = NULL;
        for (int i = 0; i < 256; i++)
            if (s_actors[i].used && s_actors[i].actorId == ac.actorId) { slot = &s_actors[i]; break; }
        if (!slot) {
            for (int i = 0; i < 256; i++)
                if (!s_actors[i].used) {
                    memset(&s_actors[i], 0, sizeof(s_actors[i]));
                    s_actors[i].used = 1;
                    s_actors[i].actorId = ac.actorId;
                    s_actors[i].skin = -1;
                    s_actors[i].requestedSkin = -1;
                    slot = &s_actors[i];
                    break;
                }
        }
        if (!slot) continue;
        int desired = ResolvePedModel(ac.skin, ac.customSkin);
        CVector pos(ac.pos[0], ac.pos[1], ac.pos[2]);
        if (!slot->ped) {
            if (desired <= 0 || !CStreaming::HasModelLoaded(desired) ||
                !CModelInfo::GetModelInfo(desired) || !CModelInfo::GetModelInfo(desired)->GetRwObject()) {
                if (desired > 0 && desired < NUM_STOCK_MODEL_INFOS && slot->requestedSkin != desired) {
                    CStreaming::RequestModel(desired, STRFLAG_FORCE_LOAD);
                    slot->requestedSkin = desired;
                }
                continue;
            }
            CPed *ped = CPopulation::AddPed(PEDTYPE_CIVMALE, (uint32)desired, pos, false);
            if (!ped) continue;
            ped->SetCharCreatedBy(MISSION_CHAR);
            ped->m_nPhysicalFlags.bDoGravity = false;
            ped->GetPedIntelligence()->FlushIntelligence();
            slot->ped = ped;
            slot->skin = desired;
        }
        if (ac.dirty || slot->skin != desired) {
            if (slot->skin != desired && CStreaming::HasModelLoaded(desired) &&
                CModelInfo::GetModelInfo(desired) && CModelInfo::GetModelInfo(desired)->GetRwObject()) {
                slot->ped->SetModelIndex((uint32)desired);
                slot->skin = desired;
            }
            CWorld::Remove(slot->ped);
            slot->ped->SetPosition(pos);
            float rad = ac.headingDeg * (SAMP_PI / 180.0f);
            slot->ped->SetHeading(rad);
            slot->ped->m_fCurrentHeading = rad;
            slot->ped->m_fDesiredHeading = rad;
            CWorld::Add(slot->ped);
        }
        // ApplyActorAnimation / ClearActorAnimations, keyed by sequence so a
        // looping animation survives position updates but restarts on re-apply.
        if (ac.animSeq != slot->appliedAnimSeq) {
            if (!ac.animActive) {
                ClearPedAnimations(slot->ped);
                slot->appliedAnimSeq = ac.animSeq;
                slot->animEndMs = 0;
                slot->animFrozen = 0;
            } else {
                int result = PlayNamedAnimation(slot->ped, ac.animLib, ac.animName,
                                                ac.animDelta, ac.animLoop, ac.animLockX,
                                                ac.animLockY, 0, 1);
                if (result != 0) { // applied, or invalid name: do not retry
                    slot->appliedAnimSeq = ac.animSeq;
                    slot->animFreeze = ac.animFreeze;
                    slot->animFrozen = 0;
                    slot->animEndMs = (result > 0 && ac.animTimeMs > 0)
                        ? CTimer::GetTimeInMilliseconds() + (unsigned int)ac.animTimeMs : 0;
                }
            }
        }
        if (slot->animEndMs &&
            (int)(CTimer::GetTimeInMilliseconds() - slot->animEndMs) >= 0) {
            slot->animEndMs = 0;
            if (slot->animFreeze && slot->ped->m_pRwObject) {
                CAnimBlendAssociation *anim =
                    RpAnimBlendClumpGetFirstAssociation((RpClump *)slot->ped->m_pRwObject);
                while (anim) {
                    if (!anim->IsFlagSet(ABA_FLAG_ISPARTIAL)) {
                        anim->ClearFlag(ABA_FLAG_ISLOOPED);
                        anim->SetSpeed(0.0f);
                    }
                    anim = RpAnimBlendGetNextAssociation(anim);
                }
                slot->animFrozen = 1;
            } else {
                ClearPedAnimations(slot->ped);
            }
        } else if (ac.animActive && ac.animFreeze && !ac.animLoop && !slot->animFrozen &&
                   slot->ped->m_pRwObject) {
            // Freeze on the final frame of a one-shot animation.
            CAnimBlendAssociation *anim =
                RpAnimBlendClumpGetFirstAssociation((RpClump *)slot->ped->m_pRwObject);
            while (anim) {
                if (!anim->IsFlagSet(ABA_FLAG_ISPARTIAL) && anim->GetBlendAmount() > 0.5f &&
                    anim->GetAnimHierarchy() &&
                    anim->GetCurrentTime() >= anim->GetAnimHierarchy()->GetTotalTime() - 0.01f) {
                    anim->SetCurrentTime(anim->GetAnimHierarchy()->GetTotalTime());
                    anim->SetSpeed(0.0f);
                    slot->animFrozen = 1;
                }
                anim = RpAnimBlendGetNextAssociation(anim);
            }
        }
        slot->ped->m_nHealth = ac.health > 0.0f ? ac.health : 100.0f;
        slot->ped->m_vecMoveSpeed = CVector(0.0f, 0.0f, 0.0f);
        slot->ped->UpdateRwMatrix();
        slot->ped->UpdateRwFrame();
    }
}


static void SyncAttachedObjects(CPlayerPed *localPed, int localId)
{
    static SampDlAttachedObject list[128];
    int count = 0;
    SampDlPollAttachedObjects(list, 128, &count);
    for (int i = 0; i < 128; i++) {
        if (!s_attached[i].used) continue;
        int found = 0;
        for (int j = 0; j < count; j++)
            if (list[j].playerId == s_attached[i].playerId && list[j].slot == s_attached[i].slot) { found = 1; break; }
        if (!found) {
            if (s_attached[i].obj && CPools::GetObjectPool().IsValidPtr(s_attached[i].obj)) {
                CWorld::Remove(s_attached[i].obj);
                delete s_attached[i].obj;
            }
            memset(&s_attached[i], 0, sizeof(s_attached[i]));
        }
    }
    for (int j = 0; j < count; j++) {
        const SampDlAttachedObject &ao = list[j];
        CPed *owner = NULL;
        float heading = 0.0f;
        if (ao.playerId == localId) {
            owner = localPed;
            heading = localPed->GetHeading();
        } else {
            for (int i = 0; i < SAMP_DL_MAX_REMOTE_PLAYERS; i++)
                if (s_remotePeds[i].used && s_remotePeds[i].playerId == ao.playerId && s_remotePeds[i].ped) {
                    owner = s_remotePeds[i].ped;
                    heading = s_remotePeds[i].curHeading;
                    break;
                }
        }
        if (!owner) continue;
        AttachedSlot *slot = NULL;
        for (int i = 0; i < 128; i++)
            if (s_attached[i].used && s_attached[i].playerId == ao.playerId && s_attached[i].slot == ao.slot) { slot = &s_attached[i]; break; }
        if (!slot) {
            for (int i = 0; i < 128; i++)
                if (!s_attached[i].used) {
                    memset(&s_attached[i], 0, sizeof(s_attached[i]));
                    s_attached[i].used = 1;
                    s_attached[i].playerId = ao.playerId;
                    s_attached[i].slot = ao.slot;
                    slot = &s_attached[i];
                    break;
                }
        }
        if (!slot) continue;
        int gtaModel = ResolveObjectModel(ao.model);
        if (gtaModel <= 0) continue;
        if (slot->obj && slot->model != gtaModel) {
            CWorld::Remove(slot->obj);
            delete slot->obj;
            slot->obj = NULL;
        }
        if (!slot->obj) {
            if (!CStreaming::HasModelLoaded(gtaModel)) {
                if (gtaModel < NUM_STOCK_MODEL_INFOS)
                    CStreaming::RequestModel(gtaModel, STRFLAG_FORCE_LOAD);
                continue;
            }
            CObject *obj = CObject::Create(gtaModel, true);
            if (!obj) continue;
            obj->ObjectCreatedBy = GAME_OBJECT;
            obj->SetIsStatic(true);
            obj->m_nPhysicalFlags.bDoGravity = false;
            obj->SetUsesCollision(false);
            CWorld::Add(obj);
            slot->obj = obj;
            slot->model = gtaModel;
        }
        // Bone approximation: offset rotated by owner heading (exact bone matrices later)
        float c = cosf(heading), sn = sinf(heading);
        CVector op = owner->GetPosition();
        CVector wp(op.x + ao.offset[0] * c - ao.offset[1] * sn,
                   op.y + ao.offset[0] * sn + ao.offset[1] * c,
                   op.z + ao.offset[2]);
        CWorld::Remove(slot->obj);
        slot->obj->SetPosition(wp);
        slot->obj->SetOrientation(ao.rot[0] * (SAMP_PI / 180.0f),
                                  ao.rot[1] * (SAMP_PI / 180.0f),
                                  heading + ao.rot[2] * (SAMP_PI / 180.0f));
        CWorld::Add(slot->obj);
        slot->obj->UpdateRwMatrix();
        slot->obj->UpdateRwFrame();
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

    CPed *localPed = CWorld::Players[0].pPed;
    CVector localPos = localPed ? localPed->GetPosition() : CVector(0.0f, 0.0f, 0.0f);
    for (int j = 0; j < count; j++) {
        const SampDlPickup &pk = list[j];
        float pdx = pk.pos[0] - localPos.x, pdy = pk.pos[1] - localPos.y;
        float pdistSq = pdx * pdx + pdy * pdy;
        int slotIdx = -1;
        for (int i = 0; i < SAMP_DL_MAX_PICKUPS; i++) {
            if (s_pickups[i].used && s_pickups[i].pickupId == pk.pickupId) { slotIdx = i; break; }
        }
        if (slotIdx >= 0) {
            if (pdistSq < 2.25f && s_pickups[slotIdx].gtaIndex > 0) {
                // Walked into the pickup: tell the server (OnPlayerPickUpPickup)
                SampDlSendPickupPickup(pk.pickupId);
                CPickups::RemovePickUp(s_pickups[slotIdx].gtaIndex);
                s_pickups[slotIdx].gtaIndex = 0;
            }
            if (pdistSq > 250.0f * 250.0f && s_pickups[slotIdx].gtaIndex > 0) {
                CPickups::RemovePickUp(s_pickups[slotIdx].gtaIndex);
                s_pickups[slotIdx].gtaIndex = 0;
            } else if (pdistSq <= 200.0f * 200.0f && s_pickups[slotIdx].gtaIndex <= 0 &&
                       CStreaming::HasModelLoaded(s_pickups[slotIdx].model)) {
                s_pickups[slotIdx].gtaIndex = CPickups::GenerateNewOne(
                    CVector(pk.pos[0], pk.pos[1], pk.pos[2]),
                    (uint32)s_pickups[slotIdx].model, PICKUP_ON_STREET, 0, 0, false, NULL);
            }
            continue;
        }
        if (pdistSq > 200.0f * 200.0f) continue;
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
                s_pickups[i].pos = CVector(pk.pos[0], pk.pos[1], pk.pos[2]);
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

// As driver, report visual damage changes so the server can broadcast them
// (OnVehicleDamageStatusUpdate). The first read after entering is only a
// baseline: that damage came from the server in the first place.
static void ReportLocalVehicleDamage(CPlayerPed *ped)
{
    CVehicle *veh = ped ? ped->m_pMyVehicle : NULL;
    int vehId = (veh && veh->pDriver == ped) ? FindServerVehicleId(veh) : -1;
    if (vehId < 0) {
        s_damageReportVehId = -1;
        return;
    }
    int baseType = veh->GetBaseVehicleType();
    if (baseType != VEHICLE_TYPE_CAR && baseType != VEHICLE_TYPE_MONSTERTRUCK &&
        baseType != VEHICLE_TYPE_QUADBIKE && baseType != VEHICLE_TYPE_HELI &&
        baseType != VEHICLE_TYPE_PLANE) {
        s_damageReportVehId = -1;
        return;
    }
    CAutomobile *car = (CAutomobile *)veh;
    uint32_t panels = car->Damage.m_Panels & 0x0FFFFFFF;
    uint32_t doors = (uint32_t)car->Damage.GetDoorStatus(BONNET) |
                     ((uint32_t)car->Damage.GetDoorStatus(BOOT) << 8) |
                     ((uint32_t)car->Damage.GetDoorStatus(FRONT_LEFT_DOOR) << 16) |
                     ((uint32_t)car->Damage.GetDoorStatus(FRONT_RIGHT_DOOR) << 24);
    int lights = car->Damage.m_Lights & 0xFF;
    int tires = 0;
    if (car->Damage.GetWheelStatus(REAR_RIGHT_WHEEL) == DT_WHEEL_BURST) tires |= 1;
    if (car->Damage.GetWheelStatus(FRONT_RIGHT_WHEEL) == DT_WHEEL_BURST) tires |= 2;
    if (car->Damage.GetWheelStatus(REAR_LEFT_WHEEL) == DT_WHEEL_BURST) tires |= 4;
    if (car->Damage.GetWheelStatus(FRONT_LEFT_WHEEL) == DT_WHEEL_BURST) tires |= 8;

    unsigned int now = CTimer::GetTimeInMilliseconds();
    if (vehId != s_damageReportVehId) {
        s_damageReportVehId = vehId;
        s_damageReportPanels = panels;
        s_damageReportDoors = doors;
        s_damageReportLights = lights;
        s_damageReportTires = tires;
        s_damageReportMs = now;
        return;
    }
    if (panels == s_damageReportPanels && doors == s_damageReportDoors &&
        lights == s_damageReportLights && tires == s_damageReportTires)
        return;
    if (now - s_damageReportMs < 500)
        return;
    s_damageReportPanels = panels;
    s_damageReportDoors = doors;
    s_damageReportLights = lights;
    s_damageReportTires = tires;
    s_damageReportMs = now;
    SampDlSendVehicleDamage(vehId, panels, doors, (uint8_t)lights, (uint8_t)tires);
}

static void UpdateProjectedOverlays(CPlayerPed *localPed)
{
    char buf[8192];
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
            if (s_nameTagLOS && dist > 3.0f) {
                CColPoint colPoint;
                CEntity *hitEnt = NULL;
                CVector from(localPos.x, localPos.y, localPos.z + 0.5f);
                CVector to(slot.curPos.x, slot.curPos.y, slot.curPos.z + 0.5f);
                if (CWorld::ProcessLineOfSight(from, to, colPoint, hitEnt,
                                               true, false, false, true, false, false, false, false))
                    continue;
            }
            RwV3d worldPos = {slot.curPos.x, slot.curPos.y, slot.curPos.z + 1.05f};
            RwV3d scr = {0, 0, 0};
            float sx = 0, sy = 0;
            if (CSprite::CalcScreenCoors(worldPos, &scr, &sx, &sy, true, true) && scr.z > 0.1f) {
                float nx = scr.x / sw;
                float ny = scr.y / sh;
                if (nx >= -0.05f && nx <= 1.05f && ny >= -0.05f && ny <= 1.05f) {
                    unsigned int rgb = (slot.color >> 8) & 0xFFFFFFu;
                    n += snprintf(buf + n, sizeof(buf) - n, "N\t%.4f\t%.4f\t%06X\t%d\t%d\t%s\t%d\t%s\n",
                                  nx, ny, rgb, slot.health, slot.armour, slot.name, slot.playerId,
                                  slot.bubbleActive ? slot.bubble :
                                  (slot.lastSyncMs && CTimer::GetTimeInMilliseconds() - slot.lastSyncMs > 3000
                                       ? "(paused)" : ""));
                }
            }
        }
    }

    static SampDlLabel labels[SAMP_DL_MAX_LABELS];
    int lcount = 0;
    SampDlPollLabels(labels, SAMP_DL_MAX_LABELS, &lcount);
    for (int i = 0; i < lcount && n < (int)sizeof(buf) - 256; i++) {
        SampDlLabel lb = labels[i];
        if (lb.attachedPlayerId >= 0) {
            for (int k = 0; k < SAMP_DL_MAX_REMOTE_PLAYERS; k++)
                if (s_remotePeds[k].used && s_remotePeds[k].playerId == lb.attachedPlayerId) {
                    lb.pos[0] += s_remotePeds[k].curPos.x;
                    lb.pos[1] += s_remotePeds[k].curPos.y;
                    lb.pos[2] += s_remotePeds[k].curPos.z;
                    break;
                }
        } else if (lb.attachedVehicleId >= 0) {
            for (int k = 0; k < SAMP_DL_MAX_REMOTE_VEHICLES; k++)
                if (s_remoteVehs[k].used && s_remoteVehs[k].vehicleId == lb.attachedVehicleId) {
                    lb.pos[0] += s_remoteVehs[k].curPos.x;
                    lb.pos[1] += s_remoteVehs[k].curPos.y;
                    lb.pos[2] += s_remoteVehs[k].curPos.z;
                    break;
                }
        }
        float dx = lb.pos[0] - localPos.x;
        float dy = lb.pos[1] - localPos.y;
        float dz = lb.pos[2] - localPos.z;
        float labelDistSq = dx * dx + dy * dy + dz * dz;
        if (labelDistSq > lb.drawDist * lb.drawDist) continue;
        if (lb.testLOS && labelDistSq > 9.0f) {
            CColPoint colPoint;
            CEntity *hitEnt = NULL;
            CVector from(localPos.x, localPos.y, localPos.z + 0.5f);
            CVector to(lb.pos[0], lb.pos[1], lb.pos[2]);
            if (CWorld::ProcessLineOfSight(from, to, colPoint, hitEnt,
                                           true, false, false, true, false, false, false, false))
                continue;
        }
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

    {
        static SampDlGangZone zones[256];
        int zcount = 0;
        SampDlPollGangZones(zones, 256, &zcount);
        for (int i = 0; i < zcount && n < (int)sizeof(buf) - 128; i++) {
            unsigned int col = zones[i].flashing ? zones[i].flashColor : zones[i].color;
            n += snprintf(buf + n, sizeof(buf) - n, "G\t%.1f\t%.1f\t%.1f\t%.1f\t%08X\t%d\n",
                          zones[i].minX, zones[i].minY, zones[i].maxX, zones[i].maxY, col,
                          zones[i].flashing);
        }
        static SampDlMapIcon icons[SAMP_DL_MAX_MAP_ICONS];
        int icount = 0;
        SampDlPollMapIcons(icons, SAMP_DL_MAX_MAP_ICONS, &icount);
        for (int i = 0; i < icount && n < (int)sizeof(buf) - 128; i++) {
            n += snprintf(buf + n, sizeof(buf) - n, "M\t%.1f\t%.1f\t%d\t%08X\t%d\n",
                          icons[i].pos[0], icons[i].pos[1], icons[i].markerType,
                          icons[i].color, icons[i].style);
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
    static char scoreBuf[65536];
    int sn = 0; scoreBuf[0] = '\0';
    for (int i = 0; i < scoreCount && sn < (int)sizeof(scoreBuf) - 64; i++) {
        unsigned int rgb = (scores[i].color >> 8) & 0xFFFFFFu;
        sn += snprintf(scoreBuf + sn, sizeof(scoreBuf) - sn, "%d\t%06X\t%s\t%d\t%d\n",
                       scores[i].playerId, rgb, scores[i].name, scores[i].score, scores[i].ping);
    }

    static SampDlTextDraw tds[SAMP_DL_MAX_TEXTDRAWS];
    int tdCount = 0;
    SampDlPollTextDraws(tds, SAMP_DL_MAX_TEXTDRAWS, &tdCount);
    static char tdBuf[262144];
    int tn = 0; tdBuf[0] = '\0';
    for (int i = 0; i < tdCount && tn < (int)sizeof(tdBuf) - 256; i++) {
        unsigned int rgb = (tds[i].letterColor >> 8) & 0xFFFFFFu;
        char single[256];
        snprintf(single, sizeof(single), "%s", tds[i].text);
        for (int c = 0; single[c]; c++) if (single[c] == '\n' || single[c] == '\t') single[c] = ' ';
        unsigned int boxRgb = (tds[i].boxColor >> 8) & 0xFFFFFFu;
        unsigned int boxAlpha = tds[i].boxColor & 0xFFu;
        if (tds[i].style == 4 && boxAlpha == 0) {
            boxRgb = rgb;
            boxAlpha = tds[i].letterColor & 0xFFu;
            if (boxAlpha == 0) boxAlpha = 255;
        }
        tn += snprintf(tdBuf + tn, sizeof(tdBuf) - tn,
                       "%.2f\t%.2f\t%06X\t%.2f\t%s\t%d\t%d\t%.2f\t%.2f\t%06X\t%u\t%d\t%d\t%d\n",
                       tds[i].x / 640.0f, tds[i].y / 480.0f, rgb, tds[i].letterH, single,
                       (int)tds[i].style, (int)tds[i].flags,
                       tds[i].lineWidth / 640.0f, tds[i].lineHeight / 480.0f,
                       boxRgb, boxAlpha, tds[i].id, (int)tds[i].selectable, tds[i].modelId);
    }

    char gtBuf[320];
    if (st.gameTextSeq > 0 && st.gameText[0])
        snprintf(gtBuf, sizeof(gtBuf), "%d\n%d\n%d\n%s",
                 st.gameTextSeq, st.gameTextTimeMs, st.gameTextStyle, st.gameText);
    else
        gtBuf[0] = '\0';

    s_isDownloading = st.isDownloading;
    s_showNameTags = st.showNameTags;
    s_nameTagLOS = st.nameTagLOS;
    s_nameTagDist = st.nameTagDrawDist;

    char extraBuf[1024];
    snprintf(extraBuf, sizeof(extraBuf), "%d\n%s\n%d\n%08X\n%d",
             st.audioSeq, st.audioUrl, st.selectTextDraw,
             st.selectTextDrawColor, st.wantedLevel);

    pthread_mutex_lock(&s_uiLock);
    snprintf(s_extraText, sizeof(s_extraText), "%s", extraBuf);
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
    memset(s_actors, 0, sizeof(s_actors));
    memset(s_attached, 0, sizeof(s_attached));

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

    // SA-MP PC: whole map explored from the start (no blue fog on minimap)
    for (int i = 0; i < ZONES_VISITED_GRID_SIZE; i++)
        for (int j = 0; j < ZONES_VISITED_GRID_SIZE; j++)
            CTheZones::ZonesVisited[i][j] = true;
    CTheZones::ZonesRevealed = 100;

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
        s_scriptCamActive = 0;
        s_scriptCamDirty = 0;
        TheCamera.RestoreWithJumpCut();
        TheCamera.SetCameraDirectlyBehindForFollowPed_CamOnAString();
    }

    // Apply server spawn info (position, facing, skin) exactly when we (re)spawn
    if (st.connState == SAMP_STATE_SPAWNED && !st.spectating && st.hasSpawnInfo &&
        st.spawnSeq != s_appliedSpawnSeq) {
        s_appliedSpawnSeq = st.spawnSeq;
        s_localDeadSent = 0;
        CVector sp(st.spawnPos[0], st.spawnPos[1], st.spawnPos[2]);
        CStreaming::LoadScene(sp);
        CStreaming::LoadSceneCollision(sp);
        if (ped->m_pMyVehicle && CPools::GetVehiclePool().IsValidPtr(ped->m_pMyVehicle)) {
            if (ped->m_pMyVehicle->pDriver == ped) ped->m_pMyVehicle->RemoveDriver(true);
            else ped->m_pMyVehicle->RemovePassenger(ped);
            ped->m_pMyVehicle = NULL;
            ped->m_nPedFlags.bInVehicle = false;
        }
        CWorld::Remove(ped);
        ped->SetPosition(sp);
        CWorld::Add(ped);
        float rad = st.spawnRot * (SAMP_PI / 180.0f);
        ped->SetHeading(rad);
        ped->m_fCurrentHeading = rad;
        ped->m_fDesiredHeading = rad;
        ped->m_vecMoveSpeed = CVector(0.0f, 0.0f, 0.0f);
        ped->m_nHealth = 100.0f;
        ped->m_nArmour = 0.0f;
        int resolved = ResolvePedModel(st.spawnSkin, st.spawnCustomSkin);
        s_pendingLocalSkin = resolved;
        if (resolved < NUM_STOCK_MODEL_INFOS)
            CStreaming::RequestModel(resolved, STRFLAG_FORCE_LOAD);
        s_scriptCamActive = 0;
        s_scriptCamDirty = 0;
        TheCamera.RestoreWithJumpCut();
        TheCamera.SetCameraDirectlyBehindForFollowPed_CamOnAString();
    }

    // Freeze & hide local ped while pre-spawn / spectating so CJ never falls through unloaded collision into gray void
    int preSpawnOrSpec = (st.connState != SAMP_STATE_SPAWNED || st.spectating) ? 1 : 0;
    if (preSpawnOrSpec) {
        ped->m_nPhysicalFlags.bDoGravity = false;
        ped->SetUsesCollision(false);
        ped->m_vecMoveSpeed = CVector(0.0f, 0.0f, 0.0f);
        // Class selection preview: ped stands visible at spawn point, camera in front
        int classPreview = (!st.spectating && st.hasSpawnInfo &&
                            st.connState >= SAMP_STATE_CONNECTED) ? 1 : 0;
        CVector holdPos(s_scriptCamPos.x, s_scriptCamPos.y, s_scriptCamPos.z + 5.0f);
        if (classPreview) {
            holdPos = CVector(st.spawnPos[0], st.spawnPos[1], st.spawnPos[2]);
            ped->SetIsVisible(true);
            float rad = st.spawnRot * (SAMP_PI / 180.0f);
            ped->SetHeading(rad);
            ped->m_fCurrentHeading = rad;
            ped->m_fDesiredHeading = rad;
            int resolved = ResolvePedModel(st.spawnSkin, st.spawnCustomSkin);
            if (resolved != s_pendingLocalSkin && (int)ped->GetModelIndex() != resolved) {
                s_pendingLocalSkin = resolved;
                if (resolved < NUM_STOCK_MODEL_INFOS)
                    CStreaming::RequestModel(resolved, STRFLAG_FORCE_LOAD);
            }
            if (!s_scriptCamActive || s_appliedSpawnSeq != st.spawnSeq) {
                s_appliedSpawnSeq = st.spawnSeq;
                float fx = -sinf(rad), fy = cosf(rad);
                s_scriptCamPos = CVector(holdPos.x + fx * 4.0f, holdPos.y + fy * 4.0f, holdPos.z + 1.0f);
                s_scriptCamLook = CVector(holdPos.x, holdPos.y, holdPos.z + 0.5f);
                s_scriptCamActive = 1;
                s_scriptCamDirty = 1;
                CStreaming::LoadScene(holdPos);
                CStreaming::LoadSceneCollision(holdPos);
            }
        } else {
            ped->SetIsVisible(false);
        }
        CVector drift = ped->GetPosition() - holdPos;
        if (drift.x * drift.x + drift.y * drift.y + drift.z * drift.z > 9.0f) {
            CWorld::Remove(ped);
            ped->SetPosition(holdPos);
            CWorld::Add(ped);
        }
        s_wasPreSpawnFrozen = 1;
        if (!s_scriptCamActive) {
            s_scriptCamActive = 1;
            s_scriptCamDirty = 1;
        }
    } else if (s_wasPreSpawnFrozen) {
        s_wasPreSpawnFrozen = 0;
        ped->m_nPhysicalFlags.bDoGravity = true;
        ped->SetUsesCollision(true);
        ped->SetIsVisible(true);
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
    if (ped->GetWantedLevel() != st.wantedLevel)
        ped->SetWantedLevelNoDrop(st.wantedLevel);
    if (st.applyVelocity && !preSpawnOrSpec)
        ped->m_vecMoveSpeed = CVector(st.setVelocity[0], st.setVelocity[1], st.setVelocity[2]);
    if (st.applySpecialAction && st.specialAction != s_localSpecialAction) {
        ClearPartialAnimations(ped);
        s_localSpecialAction = st.specialAction;
        if (s_localSpecialAction == 0) {
            ped->m_nPedFlags.bIsDucking = false;
            ped->m_nPedFlags.bUsingMobilePhone = false;
        }
    }
    if (st.applyDrunkLevel)
        s_drunkLevel = st.drunkLevel;
    if (!preSpawnOrSpec) {
        ApplyFightingStyle(ped, st.fightingStyle);
        if (s_localSpecialAction != 0 || ped->GetPedIntelligence()->GetTaskJetPack())
            ApplySpecialActionVisual(ped, s_localSpecialAction, 1);
        // Drunk level drives the game's own drunkenness (blur + camera sway);
        // re-assert it so the game does not fade it out under the server.
        int drunk = s_drunkLevel <= 0 ? 0 : s_drunkLevel / 40;
        if (drunk > 255) drunk = 255;
        ped->GetPlayerData()->m_nDrunkenness = (uint8)drunk;
        ped->GetPlayerData()->m_bFadeDrunkenness = false;
    }
    if (st.applyExplosion) {
        CVector ep(st.explosionPos[0], st.explosionPos[1], st.explosionPos[2]);
        CExplosion::AddExplosion(NULL, NULL, (eExplosionType)st.explosionType, ep, 0, true, -1.0f, false);
    }
    if (st.spectating && st.spectateTargetId > 0) {
        CVector tp(0.0f, 0.0f, 0.0f);
        int haveTarget = 0;
        if (st.spectateIsVehicle) {
            for (int i = 0; i < SAMP_DL_MAX_REMOTE_VEHICLES; i++)
                if (s_remoteVehs[i].used && s_remoteVehs[i].vehicleId == st.spectateTargetId) {
                    tp = s_remoteVehs[i].curPos; haveTarget = 1; break;
                }
        } else {
            for (int i = 0; i < SAMP_DL_MAX_REMOTE_PLAYERS; i++)
                if (s_remotePeds[i].used && s_remotePeds[i].playerId == st.spectateTargetId) {
                    tp = s_remotePeds[i].curPos; haveTarget = 1; break;
                }
        }
        if (haveTarget) {
            s_scriptCamPos = CVector(tp.x - 6.0f, tp.y - 6.0f, tp.z + 3.0f);
            s_scriptCamLook = tp;
            s_scriptCamActive = 1;
            s_scriptCamDirty = 1;
        }
    }
    if (st.applyHealth) ped->m_nHealth = st.setHealth;
    if (st.applyArmour) ped->m_nArmour = st.setArmour;
    if (st.applyMoneySet) {
        CWorld::Players[0].Score = 0;
        CWorld::Players[0].DisplayScore = 0;
    }
    if (st.applyMoneyDelta) {
        // DisplayScore catches up gradually in CPlayerInfo::Process (PC money roll)
        CWorld::Players[0].Score += st.moneyDelta;
    }
    if (st.applyResetWeapons) ped->ClearWeapons();
    for (int i = 0; i < st.giveWeaponCount; i++) {
        if (st.giveWeaponId[i] > 0 && st.giveWeaponId[i] < 47)
            ped->GiveWeapon((eWeaponType)st.giveWeaponId[i],
                            (UInt32)(st.giveWeaponAmmo[i] > 0 ? st.giveWeaponAmmo[i] : 0), true);
    }
    if (st.applyArmedWeapon && st.armedWeapon >= 0 && st.armedWeapon < 47)
        ped->SetCurrentWeapon((eWeaponType)st.armedWeapon);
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
        ped->SetHeading(rad);
        ped->m_fCurrentHeading = rad;
        ped->m_fDesiredHeading = rad;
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
        ReportLocalVehicleDamage(ped);
        SyncRemotePlayers(dt);
        SyncObjects(dt);
        SyncActors();
        SyncAttachedObjects(ped, st.playerId);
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

        // Local enter/exit vehicle events (OnPlayerEnterVehicle/ExitVehicle)
        int curSeat = -1;
        if (myVeh && srvVehId >= 0) {
            if (myVeh->pDriver == ped) curSeat = 0;
            else {
                for (int si = 0; si < 8; si++)
                    if (myVeh->pPassengers[si] == ped) { curSeat = si + 1; break; }
                if (curSeat < 0) curSeat = 1;
            }
        }
        if (srvVehId >= 0 && srvVehId != s_lastLocalVehId)
            SampDlSendEnterVehicle(srvVehId, curSeat > 0 ? 1 : 0);
        if (srvVehId < 0 && s_lastLocalVehId >= 0)
            SampDlSendExitVehicle(s_lastLocalVehId);
        s_lastLocalVehId = srvVehId;
        s_lastLocalSeat = curSeat;

        // Death notification (OnPlayerDeath) once per life
        float localHp = ped->GetHealth();
        if (!s_localDeadSent && (localHp <= 0.0f || ped->GetPedState() == PED_DEAD ||
                                 ped->GetPedState() == PED_DIE)) {
            s_localDeadSent = 1;
            SampDlSendDeath(255, -1);
        }
        // Take-damage report when local health drops (issuer = nearest armed remote)
        if (!s_localDeadSent && localHp > 0.0f && localHp < s_lastLocalHealth - 0.5f) {
            int issuer = -1, issuerWep = 0;
            float bestSq = 120.0f * 120.0f;
            CVector lp = ped->GetPosition();
            for (int i = 0; i < SAMP_DL_MAX_REMOTE_PLAYERS; i++) {
                if (!s_remotePeds[i].used || !s_remotePeds[i].ped) continue;
                float dx = s_remotePeds[i].curPos.x - lp.x;
                float dy = s_remotePeds[i].curPos.y - lp.y;
                float dsq = dx * dx + dy * dy;
                if (dsq < bestSq) { bestSq = dsq; issuer = s_remotePeds[i].playerId; issuerWep = s_remotePeds[i].weapon; }
            }
            SampDlSendGiveTakeDamage(1, issuer < 0 ? 0xFFFF : issuer,
                                     s_lastLocalHealth - localHp, issuerWep, 3);
        }
        if (localHp > 0.0f) s_lastLocalHealth = localHp;

        // Aim + bullet sync while armed on foot
        if (!myVeh && wep > 0) {
            CVector camFront = TheCamera.GetMatrix().GetForward();
            CVector camPos = TheCamera.GetPosition();
            float front[3] = {camFront.x, camFront.y, camFront.z};
            float cpos[3] = {camPos.x, camPos.y, camPos.z};
            int ammo = ped->GetWeapon() ? ped->GetWeapon()->GetWeaponAmmoTotal() : 0;
            int wepState = ammo > 1 ? 2 : (ammo == 1 ? 1 : 0);
            SampDlSendAimSync(4, front, cpos, camFront.z, wepState << 6, 0);
            if (s_lastLocalWeapon == wep && s_lastLocalAmmo > ammo && ammo >= 0) {
                CVector org = ped->GetPosition();
                org.z += 0.7f;
                CVector hit = org + camFront * 120.0f;
                float o[3] = {org.x, org.y, org.z};
                float h[3] = {hit.x, hit.y, hit.z};
                float off[3] = {0.0f, 0.0f, 0.0f};
                SampDlSendBulletSync(0, -1, o, h, off, wep);
            }
            s_lastLocalAmmo = ammo;
            s_lastLocalWeapon = wep;
        } else {
            s_lastLocalAmmo = -1;
            s_lastLocalWeapon = wep;
        }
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
                if (pad->NewState.ButtonSquare) keys |= 32;
                if (pad->NewState.ButtonTriangle) keys |= 16;
                if (pad->NewState.ButtonCross) keys |= 8;
                if (pad->NewState.ButtonCircle) keys |= 4;
                if (pad->NewState.RightShoulder1) keys |= 128;
                if (pad->NewState.ShockButtonL) keys |= 2;
            }
            int spAction = s_localSpecialAction;
            if (ped->GetPedIntelligence()->GetTaskJetPack())
                spAction = 2;
            else if (!spAction && ped->m_nPedFlags.bIsDucking)
                spAction = 1;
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

extern "C" void PortSampExtra(char *out, int size) { CopyUiBuffer(s_extraText, out, size); }
extern "C" void PortSampClickTextDraw(int textDrawId)
{
    if (!s_sampEnabled) return;
    SampDlSendClickTextDraw(textDrawId);
}
extern "C" void PortSampClickPlayer(int playerId)
{
    if (!s_sampEnabled) return;
    SampDlSendClickPlayer(playerId, 0);
}

extern "C" void PortSampClass(int dir)
{
    if (!s_sampEnabled) return;
    s_classId += dir;
    if (s_classId < 0) s_classId = 0;
    SampDlRequestClass(s_classId);
}
