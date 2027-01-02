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
#include "FrontEnd/Radar.h"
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
#include "Renderer/color.h"
#include "Renderer/sprite2d.h"
#include "Renderer/Sprite.h"
#include "Renderer/sprite2d.h"
#include "Renderer/Streaming.h"
#include "Renderer/specialfx.h"
#include "Renderer/weather.h"
#include "RwStuff/NodeNamePlugin.h"
#include "RwStuff/TxdStore.h"
#include "RwStuff/handy.h"
#include "../dialog_font.h"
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
static int s_localInterior = 0;
static int s_localVirtualWorld = 0;
static int s_lastReportedInterior = 0;
static float s_serverGravity = 0.008f;
static int s_camAttachObjectId = -1;
static int s_lastSpectateKey = -1;
static unsigned int s_lastSyncMs = 0;
static char s_host[128];
static int s_port = 7777;
static char s_nick[32];
static char s_pass[64];

static pthread_mutex_t s_uiLock = PTHREAD_MUTEX_INITIALIZER;
static char s_hudText[512];
static char s_chatText[8192]; // 20 chat lines (/pagesize max)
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
    int interior;
    int virtualWorld;
    int materialSeq;
    int materialCloned;
    CVector serverPos;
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
    int interior;
    int virtualWorld;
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
    int interior;
    int virtualWorld;
    CPed *ped;
};
static ActorSlot s_actors[256];

struct AttachedSlot {
    int used;
    int playerId;
    int slot;
    int model;
    int materialCloned;
    uint32_t color1;
    uint32_t color2;
    CObject *obj;
};
static AttachedSlot s_attached[128];

// Direct id -> slot indexes so per-frame sync is O(n) instead of the old
// O(slots x list) presence scans (2000 vehicles x 2000 list entries etc).
// Ids outside the indexed range fall back to a linear scan.
#define SAMP_PED_INDEX_SIZE 1024
#define SAMP_VEH_INDEX_SIZE 2048
#define SAMP_OBJ_INDEX_SIZE 65536
#define SAMP_PICKUP_INDEX_SIZE 8192
#define SAMP_ACTOR_INDEX_SIZE 1024
#define SAMP_ATTACHED_INDEX_SIZE 10240
#define SAMP_CUSTOM_INDEX_SIZE 60001
static short s_pedIndex[SAMP_PED_INDEX_SIZE];
static short s_vehIndex[SAMP_VEH_INDEX_SIZE];
static short s_objIndex[SAMP_OBJ_INDEX_SIZE];
static short s_pickupIndex[SAMP_PICKUP_INDEX_SIZE];
static short s_actorIndex[SAMP_ACTOR_INDEX_SIZE];
static short s_attachedIndex[SAMP_ATTACHED_INDEX_SIZE];
static short s_customIndex[SAMP_CUSTOM_INDEX_SIZE];
static int s_nextPedSlot = 0, s_nextVehSlot = 0, s_nextObjSlot = 0;
static int s_nextPickupSlot = 0, s_nextActorSlot = 0, s_nextAttachedSlot = 0;

static void InitSlotIndexes()
{
    memset(s_pedIndex, 0xFF, sizeof(s_pedIndex));
    memset(s_vehIndex, 0xFF, sizeof(s_vehIndex));
    memset(s_objIndex, 0xFF, sizeof(s_objIndex));
    memset(s_pickupIndex, 0xFF, sizeof(s_pickupIndex));
    memset(s_actorIndex, 0xFF, sizeof(s_actorIndex));
    memset(s_attachedIndex, 0xFF, sizeof(s_attachedIndex));
    memset(s_customIndex, 0xFF, sizeof(s_customIndex));
    s_nextPedSlot = s_nextVehSlot = s_nextObjSlot = 0;
    s_nextPickupSlot = s_nextActorSlot = s_nextAttachedSlot = 0;
}

static int WorldMatches(int interior, int virtualWorld)
{
    return (interior < 0 || interior == s_localInterior) &&
           (virtualWorld < 0 || virtualWorld == s_localVirtualWorld);
}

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
    int key = serverId + 30000;
    if (key >= 0 && key < SAMP_CUSTOM_INDEX_SIZE) {
        int i = s_customIndex[key];
        if (i >= 0 && s_customSlots[i].used && !s_customSlots[i].failed &&
            s_customSlots[i].serverId == serverId)
            return s_customSlots[i].gtaModel;
        return -1;
    }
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
        int ckey = cm.serverId + 30000;
        if (ckey >= 0 && ckey < SAMP_CUSTOM_INDEX_SIZE && s_customIndex[ckey] >= 0)
            continue;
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
        if (ckey >= 0 && ckey < SAMP_CUSTOM_INDEX_SIZE)
            s_customIndex[ckey] = (short)slotIdx;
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
    if (slot.playerId >= 0 && slot.playerId < SAMP_PED_INDEX_SIZE &&
        s_pedIndex[slot.playerId] == (short)(&slot - s_remotePeds))
        s_pedIndex[slot.playerId] = -1;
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
    if (slot.vehicleId >= 0 && slot.vehicleId < SAMP_VEH_INDEX_SIZE &&
        s_vehIndex[slot.vehicleId] == (short)(&slot - s_remoteVehs))
        s_vehIndex[slot.vehicleId] = -1;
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
    if (slot.objectId >= 0 && slot.objectId < SAMP_OBJ_INDEX_SIZE &&
        s_objIndex[slot.objectId] == (short)(&slot - s_objects))
        s_objIndex[slot.objectId] = -1;
    if (slot.obj && CPools::GetObjectPool().IsValidPtr(slot.obj)) {
        CWorld::Remove(slot.obj);
        delete slot.obj;
    }
    memset(&slot, 0, sizeof(slot));
    slot.objectId = -1;
}

static RemotePedSlot *FindPedSlot(int playerId)
{
    if (playerId >= 0 && playerId < SAMP_PED_INDEX_SIZE) {
        int i = s_pedIndex[playerId];
        return (i >= 0 && s_remotePeds[i].used && s_remotePeds[i].playerId == playerId)
                   ? &s_remotePeds[i] : NULL;
    }
    for (int i = 0; i < SAMP_DL_MAX_REMOTE_PLAYERS; i++)
        if (s_remotePeds[i].used && s_remotePeds[i].playerId == playerId)
            return &s_remotePeds[i];
    return NULL;
}

static RemotePedSlot *FindOrAllocPedSlot(int playerId)
{
    RemotePedSlot *found = FindPedSlot(playerId);
    if (found) return found;
    for (int n = 0; n < SAMP_DL_MAX_REMOTE_PLAYERS; n++) {
        int i = (s_nextPedSlot + n) % SAMP_DL_MAX_REMOTE_PLAYERS;
        if (!s_remotePeds[i].used) {
            s_nextPedSlot = i + 1;
            memset(&s_remotePeds[i], 0, sizeof(s_remotePeds[i]));
            s_remotePeds[i].used = 1;
            s_remotePeds[i].playerId = playerId;
            s_remotePeds[i].skin = -1;
            s_remotePeds[i].requestedSkin = -1;
            s_remotePeds[i].inVehicleId = -1;
            if (playerId >= 0 && playerId < SAMP_PED_INDEX_SIZE)
                s_pedIndex[playerId] = (short)i;
            return &s_remotePeds[i];
        }
    }
    return NULL;
}

static RemoteVehSlot *FindVehSlot(int vehicleId)
{
    if (vehicleId >= 0 && vehicleId < SAMP_VEH_INDEX_SIZE) {
        int i = s_vehIndex[vehicleId];
        return (i >= 0 && s_remoteVehs[i].used && s_remoteVehs[i].vehicleId == vehicleId)
                   ? &s_remoteVehs[i] : NULL;
    }
    for (int i = 0; i < SAMP_DL_MAX_REMOTE_VEHICLES; i++)
        if (s_remoteVehs[i].used && s_remoteVehs[i].vehicleId == vehicleId)
            return &s_remoteVehs[i];
    return NULL;
}

static RemoteVehSlot *FindOrAllocVehSlot(int vehicleId)
{
    RemoteVehSlot *found = FindVehSlot(vehicleId);
    if (found) return found;
    for (int n = 0; n < SAMP_DL_MAX_REMOTE_VEHICLES; n++) {
        int i = (s_nextVehSlot + n) % SAMP_DL_MAX_REMOTE_VEHICLES;
        if (!s_remoteVehs[i].used) {
            s_nextVehSlot = i + 1;
            memset(&s_remoteVehs[i], 0, sizeof(s_remoteVehs[i]));
            s_remoteVehs[i].used = 1;
            s_remoteVehs[i].vehicleId = vehicleId;
            s_remoteVehs[i].driverId = -1;
            ResetVehVisual(s_remoteVehs[i]);
            if (vehicleId >= 0 && vehicleId < SAMP_VEH_INDEX_SIZE)
                s_vehIndex[vehicleId] = (short)i;
            return &s_remoteVehs[i];
        }
    }
    return NULL;
}

static CVehicle *FindVehicleByServerId(int vehicleId)
{
    RemoteVehSlot *slot = FindVehSlot(vehicleId);
    if (slot && slot->veh && CPools::GetVehiclePool().IsValidPtr(slot->veh))
        return slot->veh;
    return NULL;
}

static ServerObjSlot *FindObjSlot(int objectId)
{
    if (objectId >= 0 && objectId < SAMP_OBJ_INDEX_SIZE) {
        int i = s_objIndex[objectId];
        return (i >= 0 && s_objects[i].used && s_objects[i].objectId == objectId)
                   ? &s_objects[i] : NULL;
    }
    for (int i = 0; i < SAMP_DL_MAX_OBJECTS; i++)
        if (s_objects[i].used && s_objects[i].objectId == objectId)
            return &s_objects[i];
    return NULL;
}

static ServerObjSlot *FindOrAllocObjSlot(int objectId)
{
    ServerObjSlot *found = FindObjSlot(objectId);
    if (found) return found;
    for (int n = 0; n < SAMP_DL_MAX_OBJECTS; n++) {
        int i = (s_nextObjSlot + n) % SAMP_DL_MAX_OBJECTS;
        if (!s_objects[i].used) {
            s_nextObjSlot = i + 1;
            memset(&s_objects[i], 0, sizeof(s_objects[i]));
            s_objects[i].used = 1;
            s_objects[i].objectId = objectId;
            s_objects[i].interior = -1;
            s_objects[i].virtualWorld = -1;
            s_objects[i].materialSeq = -1;
            if (objectId >= 0 && objectId < SAMP_OBJ_INDEX_SIZE)
                s_objIndex[objectId] = (short)i;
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

    {
        static unsigned char seen[SAMP_DL_MAX_REMOTE_VEHICLES];
        memset(seen, 0, sizeof(seen));
        for (int j = 0; j < count; j++) {
            RemoteVehSlot *slot = FindVehSlot(list[j].vehicleId);
            if (slot) seen[slot - s_remoteVehs] = 1;
        }
        for (int i = 0; i < SAMP_DL_MAX_REMOTE_VEHICLES; i++)
            if (s_remoteVehs[i].used && !seen[i]) RemoveRemoteVeh(s_remoteVehs[i]);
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

    {
        static unsigned char seen[SAMP_DL_MAX_REMOTE_PLAYERS];
        memset(seen, 0, sizeof(seen));
        for (int j = 0; j < count; j++) {
            RemotePedSlot *slot = FindPedSlot(list[j].playerId);
            if (slot) seen[slot - s_remotePeds] = 1;
        }
        for (int i = 0; i < SAMP_DL_MAX_REMOTE_PLAYERS; i++)
            if (s_remotePeds[i].used && !seen[i]) RemoveRemotePed(s_remotePeds[i]);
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

// ---- Object material / material-text rendering ----
// GTA instances share geometry between every object of a model, so a server
// material must never be written into the shared geometry. The first time a
// material (or attached-object colour) is applied to an entity its geometry
// is deep-copied per atomic and only that private copy is mutated afterwards.
static RwRGBA SampArgbToRw(uint32_t c)
{
    RwRGBA out;
    out.alpha = (uint8_t)(c >> 24);
    out.red = (uint8_t)(c >> 16);
    out.green = (uint8_t)(c >> 8);
    out.blue = (uint8_t)c;
    if (c == 0) {
        out.red = out.green = out.blue = out.alpha = 255;
    } else if (out.alpha == 0) {
        out.alpha = 255;
    }
    return out;
}

static RpGeometry *CloneGeometryForMaterial(RpGeometry *src)
{
    if (!src || src->numVertices <= 0 || src->numTriangles <= 0)
        return NULL;
    RpMorphTarget *srcMt = RpGeometryGetMorphTarget(src, 0);
    if (!srcMt || !srcMt->verts || !src->triangles)
        return NULL; // native/instanced geometry without CPU data
    uint32_t format = RpGeometryGetFlags(src) & rpGEOMETRYFLAGSMASK;
    int texSets = RpGeometryGetNumTexCoordSets(src);
    if (texSets < 0) texSets = 0;
    if (texSets > rwMAXTEXTURECOORDS) texSets = rwMAXTEXTURECOORDS;
    if (texSets == 1)
        format |= rpGEOMETRYTEXTURED;
    else if (texSets >= 2)
        format |= rpGEOMETRYTEXTURED2 | rpGEOMETRYTEXCOORDSETS(texSets);
    RpGeometry *dst = RpGeometryCreate(src->numVertices, src->numTriangles, format);
    if (!dst)
        return NULL;
    RpMorphTarget *dstMt = RpGeometryGetMorphTarget(dst, 0);
    if (!dstMt || !dstMt->verts || !dst->triangles) {
        RpGeometryDestroy(dst);
        return NULL;
    }
    memcpy(dstMt->verts, srcMt->verts, src->numVertices * sizeof(RwV3d));
    if (srcMt->normals && dstMt->normals)
        memcpy(dstMt->normals, srcMt->normals, src->numVertices * sizeof(RwV3d));
    if (src->preLitLum && dst->preLitLum)
        memcpy(dst->preLitLum, src->preLitLum, src->numVertices * sizeof(RwRGBA));
    for (int i = 0; i < texSets; i++) {
        RwTexCoords *srcUv = RpGeometryGetVertexTexCoords(src, i + 1);
        RwTexCoords *dstUv = RpGeometryGetVertexTexCoords(dst, i + 1);
        if (srcUv && dstUv)
            memcpy(dstUv, srcUv, src->numVertices * sizeof(RwTexCoords));
    }
    int numMats = RpGeometryGetNumMaterials(src);
    for (int i = 0; i < numMats; i++) {
        RpMaterial *srcMat = RpGeometryGetMaterial(src, i);
        RpMaterial *mat = srcMat ? RpMaterialClone(srcMat) : RpMaterialCreate();
        if (!mat) {
            RpGeometryDestroy(dst);
            return NULL;
        }
        _rpMaterialListAppendMaterial(&dst->matList, mat);
        RpMaterialDestroy(mat); // the list holds its own reference
    }
    memcpy(dst->triangles, src->triangles, src->numTriangles * sizeof(RpTriangle));
    for (int i = 0; i < src->numTriangles; i++) {
        int matIndex = dst->triangles[i].matIndex;
        if (matIndex < 0 || matIndex >= RpGeometryGetNumMaterials(dst))
            matIndex = 0;
        if (RpGeometryGetNumMaterials(dst) > 0)
            RpGeometryTriangleSetMaterial(dst, &dst->triangles[i],
                                          RpGeometryGetMaterial(dst, matIndex));
    }
    dstMt->boundingSphere = srcMt->boundingSphere;
    RpGeometryUnlock(dst);
    dst->flags |= rpGEOMETRYPOSITIONS;
    return dst;
}

struct CloneAtomicsCtx {
    int cloned;
    int failed;
};
static RpAtomic *CloneAtomicGeometryCB(RpAtomic *atomic, void *data)
{
    CloneAtomicsCtx *ctx = (CloneAtomicsCtx *)data;
    RpGeometry *src = atomic ? RpAtomicGetGeometry(atomic) : NULL;
    if (!src)
        return atomic;
    RpGeometry *dst = CloneGeometryForMaterial(src);
    if (!dst) {
        ctx->failed++;
        return atomic;
    }
    if (!RpAtomicSetGeometry(atomic, dst, rpATOMICSAMEBOUNDINGSPHERE)) {
        RpGeometryDestroy(dst);
        ctx->failed++;
        return atomic;
    }
    RpGeometryDestroy(dst); // atomic holds its own reference
    ctx->cloned++;
    return atomic;
}

// Deep-copy every atomic geometry of an entity once. Returns 1 when the
// entity is safe to mutate (already cloned, or cloned now).
static int EnsurePrivateGeometry(CEntity *ent, int *clonedFlag)
{
    if (*clonedFlag)
        return 1;
    if (!ent || !ent->GetRwObject())
        return 0;
    CloneAtomicsCtx ctx;
    ctx.cloned = 0;
    ctx.failed = 0;
    if (RwObjectGetType(ent->GetRwObject()) == rpATOMIC) {
        CloneAtomicGeometryCB((RpAtomic *)ent->GetRwObject(), &ctx);
    } else if (RwObjectGetType(ent->GetRwObject()) == rpCLUMP) {
        RpClumpForAllAtomics((RpClump *)ent->GetRwObject(), CloneAtomicGeometryCB, &ctx);
    } else {
        return 0;
    }
    if (ctx.cloned <= 0 || ctx.failed > 0)
        return 0;
    *clonedFlag = 1;
    return 1;
}

static RwTexture *FindMaterialTexture(const SampDlObject &so)
{
    if (!so.materialTexture[0])
        return NULL;
    // 1) TXD named by the server, if that slot exists and is loaded.
    if (so.materialTxd[0]) {
        int32_t txdSlot = CTxdStore::FindTxdSlot(so.materialTxd);
        if (txdSlot >= 0 && CTxdStore::IsValidSlot(txdSlot)) {
            RwTexDictionary *txd = CTxdStore::GetTxd(txdSlot);
            if (txd) {
                RwTexture *tex = RwTexDictionaryFindNamedTexture(txd, so.materialTexture);
                if (tex)
                    return tex;
            }
            CStreaming::RequestTxd(txdSlot, STRFLAG_PRIORITY_LOAD | STRFLAG_FORCE_LOAD);
        }
    }
    // 2) TXD of the source model the server named.
    int srcModel = ResolveObjectModel(so.materialModel);
    if (srcModel > 0 && srcModel < NUM_MODEL_INFOS) {
        CBaseModelInfo *mi = CModelInfo::GetModelInfo(srcModel);
        if (mi) {
            int32_t txdSlot = mi->GetTexDictionary();
            if (txdSlot >= 0 && CTxdStore::IsValidSlot(txdSlot)) {
                RwTexDictionary *txd = CTxdStore::GetTxd(txdSlot);
                if (txd) {
                    RwTexture *tex = RwTexDictionaryFindNamedTexture(txd, so.materialTexture);
                    if (tex)
                        return tex;
                }
                CStreaming::RequestTxd(txdSlot, STRFLAG_PRIORITY_LOAD | STRFLAG_FORCE_LOAD);
            }
            if (srcModel < NUM_STOCK_MODEL_INFOS)
                CStreaming::RequestModel(srcModel, STRFLAG_PRIORITY_LOAD | STRFLAG_FORCE_LOAD);
        }
    }
    // 3) Whatever dictionary is current (covers already-loaded TXDs).
    RwTexDictionary *cur = RwTexDictionaryGetCurrent();
    if (cur)
        return RwTexDictionaryFindNamedTexture(cur, so.materialTexture);
    return NULL;
}

static void MaterialTextSize(int sizeEnum, int *w, int *h)
{
    // SA-MP OBJECT_MATERIAL_SIZE_* values.
    switch (sizeEnum) {
    case 10: *w = 32; *h = 32; break;
    case 20: *w = 64; *h = 32; break;
    case 30: *w = 64; *h = 64; break;
    case 40: *w = 128; *h = 32; break;
    case 50: *w = 128; *h = 64; break;
    case 60: *w = 128; *h = 128; break;
    case 70: *w = 256; *h = 32; break;
    case 80: *w = 256; *h = 64; break;
    case 100: *w = 256; *h = 256; break;
    case 110: *w = 512; *h = 64; break;
    case 120: *w = 512; *h = 128; break;
    case 130: *w = 512; *h = 256; break;
    case 140: *w = 512; *h = 512; break;
    case 90:
    default: *w = 256; *h = 128; break;
    }
}

// Render material text into a fresh texture with the bundled 8x16 bitmap
// font. The server font name cannot be honoured without that font file, so
// glyphs differ from PC; size, colours, bold and alignment are honoured.
static RwTexture *CreateMaterialTextTexture(const SampDlObject &so)
{
    int w = 256, h = 128;
    MaterialTextSize(so.materialSize, &w, &h);
    RwRaster *raster = RwRasterCreate(w, h, 32, rwRASTERTYPETEXTURE | rwRASTERFORMAT8888);
    if (!raster)
        return NULL;
    uint8_t *pixels = RwRasterLock(raster, 0, rwRASTERLOCKWRITE | rwRASTERLOCKNOFETCH);
    if (!pixels) {
        RwRasterDestroy(raster);
        return NULL;
    }
    int stride = RwRasterGetStride(raster);
    RwRGBA bg = SampArgbToRw(so.materialBgColor);
    RwRGBA fg = SampArgbToRw(so.materialColor);
    for (int y = 0; y < h; y++) {
        uint8_t *row = pixels + y * stride;
        for (int x = 0; x < w; x++) {
            row[x * 4 + 0] = bg.red;
            row[x * 4 + 1] = bg.green;
            row[x * 4 + 2] = bg.blue;
            row[x * 4 + 3] = bg.alpha;
        }
    }
    // Split into lines, then draw each line scaled from the 8x16 glyphs.
    const char *text = so.materialText;
    int lineCount = 1;
    for (const char *p = text; *p; p++)
        if (*p == '\n') lineCount++;
    int fontSize = so.materialFontSize > 0 ? so.materialFontSize : 24;
    float scale = fontSize / 16.0f;
    if (scale < 0.5f) scale = 0.5f;
    if (scale > 8.0f) scale = 8.0f;
    int glyphW = (int)(8.0f * scale + 0.5f);
    int glyphH = (int)(16.0f * scale + 0.5f);
    if (glyphW < 1) glyphW = 1;
    if (glyphH < 1) glyphH = 1;
    int totalTextH = glyphH * lineCount;
    int startY = (h - totalTextH) / 2;
    if (startY < 0) startY = 0;
    const char *lineStart = text;
    for (int line = 0; line < lineCount; line++) {
        const char *lineEnd = lineStart;
        while (*lineEnd && *lineEnd != '\n') lineEnd++;
        int len = (int)(lineEnd - lineStart);
        int textW = len * glyphW;
        int startX = 0;
        if (so.materialAlign == 1) // center
            startX = (w - textW) / 2;
        else if (so.materialAlign == 2) // right
            startX = w - textW;
        if (startX < 0) startX = 0;
        for (int i = 0; i < len; i++) {
            unsigned char ch = (unsigned char)lineStart[i];
            if (ch < 32 || ch > 126)
                ch = '?';
            const unsigned char *glyph = dialogFont[ch - 32];
            int passes = so.materialBold ? 2 : 1;
            for (int pass = 0; pass < passes; pass++) {
                int baseX = startX + i * glyphW + pass;
                int baseY = startY + line * glyphH;
                for (int gy = 0; gy < glyphH; gy++) {
                    int y = baseY + gy;
                    if (y < 0 || y >= h) continue;
                    int srcRow = (int)(gy / scale);
                    if (srcRow > 15) srcRow = 15;
                    unsigned char bits = glyph[srcRow];
                    if (!bits) continue;
                    uint8_t *row = pixels + y * stride;
                    for (int gx = 0; gx < glyphW; gx++) {
                        int x = baseX + gx;
                        if (x < 0 || x >= w) continue;
                        int srcCol = (int)(gx / scale);
                        if (srcCol > 7) srcCol = 7;
                        if (bits & (0x80 >> srcCol)) {
                            row[x * 4 + 0] = fg.red;
                            row[x * 4 + 1] = fg.green;
                            row[x * 4 + 2] = fg.blue;
                            row[x * 4 + 3] = fg.alpha;
                        }
                    }
                }
            }
        }
        lineStart = (*lineEnd == '\n') ? lineEnd + 1 : lineEnd;
    }
    RwRasterUnlock(raster);
    RwTexture *tex = RwTextureCreate(raster);
    if (!tex) {
        RwRasterDestroy(raster);
        return NULL;
    }
    RwTextureSetName(tex, "samp_mattext");
    RwTextureSetFilterMode(tex, rwFILTERLINEAR);
    RwTextureSetAddressing(tex, rwTEXTUREADDRESSCLAMP);
    return tex;
}

struct ApplyMaterialCtx {
    const SampDlObject *so;
    RwTexture *texture; // owned by caller until applied
    int applied;
};
static RpAtomic *ApplyMaterialCB(RpAtomic *atomic, void *data)
{
    ApplyMaterialCtx *ctx = (ApplyMaterialCtx *)data;
    RpGeometry *geom = atomic ? RpAtomicGetGeometry(atomic) : NULL;
    if (!geom)
        return atomic;
    int idx = ctx->so->materialIndex;
    if (idx < 0 || idx >= RpGeometryGetNumMaterials(geom))
        return atomic;
    RpMaterial *oldMat = RpGeometryGetMaterial(geom, idx);
    if (!oldMat)
        return atomic;
    RpMaterial *mat = RpMaterialClone(oldMat);
    if (!mat)
        return atomic;
    if (ctx->texture)
        RpMaterialSetTexture(mat, ctx->texture);
    RwRGBA col = SampArgbToRw(ctx->so->materialColor);
    if (ctx->so->materialType == 2)
        col.red = col.green = col.blue = col.alpha = 255; // text texture carries the colours
    RpMaterialSetColor(mat, &col);
    if (RpGeometryReplaceOldMaterialWithNewMaterial(geom, oldMat, mat))
        ctx->applied++;
    RpMaterialDestroy(mat); // geometry list/mesh hold their own references
    return atomic;
}

static int ApplyObjectMaterial(ServerObjSlot *slot, const SampDlObject &so)
{
    if (!slot->obj || so.materialType == 0)
        return 1;
    if (!EnsurePrivateGeometry(slot->obj, &slot->materialCloned))
        return 0;
    RwTexture *tex = NULL;
    int ownedTex = 0;
    if (so.materialType == 1) {
        tex = FindMaterialTexture(so);
        if (!tex)
            return 0; // TXD not loaded yet; retry next tick
    } else if (so.materialType == 2) {
        tex = CreateMaterialTextTexture(so);
        if (!tex)
            return 0;
        ownedTex = 1;
    } else {
        return 1;
    }
    ApplyMaterialCtx ctx;
    ctx.so = &so;
    ctx.texture = tex;
    ctx.applied = 0;
    if (RwObjectGetType(slot->obj->GetRwObject()) == rpATOMIC) {
        ApplyMaterialCB((RpAtomic *)slot->obj->GetRwObject(), &ctx);
    } else if (RwObjectGetType(slot->obj->GetRwObject()) == rpCLUMP) {
        RpClumpForAllAtomics((RpClump *)slot->obj->GetRwObject(), ApplyMaterialCB, &ctx);
    }
    if (ownedTex)
        RwTextureDestroy(tex); // material holds its own reference
    return ctx.applied > 0;
}

struct ApplyAttachedColorCtx {
    uint32_t color1;
    uint32_t color2;
    int applied;
};
static RpAtomic *ApplyAttachedColorCB(RpAtomic *atomic, void *data)
{
    ApplyAttachedColorCtx *ctx = (ApplyAttachedColorCtx *)data;
    RpGeometry *geom = atomic ? RpAtomicGetGeometry(atomic) : NULL;
    if (!geom)
        return atomic;
    int numMats = RpGeometryGetNumMaterials(geom);
    for (int i = 0; i < numMats && i < 2; i++) {
        uint32_t c = (i == 0) ? ctx->color1 : ctx->color2;
        if (c == 0)
            continue;
        RpMaterial *oldMat = RpGeometryGetMaterial(geom, i);
        if (!oldMat)
            continue;
        RpMaterial *mat = RpMaterialClone(oldMat);
        if (!mat)
            continue;
        RwRGBA col = SampArgbToRw(c);
        RpMaterialSetColor(mat, &col);
        if (RpGeometryReplaceOldMaterialWithNewMaterial(geom, oldMat, mat))
            ctx->applied++;
        RpMaterialDestroy(mat);
    }
    return atomic;
}

static void ApplyAttachedColors(AttachedSlot *slot, const SampDlAttachedObject &ao)
{
    if (!slot->obj)
        return;
    if (slot->color1 == ao.color1 && slot->color2 == ao.color2)
        return;
    if (ao.color1 == 0 && ao.color2 == 0) {
        slot->color1 = ao.color1;
        slot->color2 = ao.color2;
        return;
    }
    if (!EnsurePrivateGeometry(slot->obj, &slot->materialCloned))
        return;
    ApplyAttachedColorCtx ctx;
    ctx.color1 = ao.color1;
    ctx.color2 = ao.color2;
    ctx.applied = 0;
    if (RwObjectGetType(slot->obj->GetRwObject()) == rpATOMIC) {
        ApplyAttachedColorCB((RpAtomic *)slot->obj->GetRwObject(), &ctx);
    } else if (RwObjectGetType(slot->obj->GetRwObject()) == rpCLUMP) {
        RpClumpForAllAtomics((RpClump *)slot->obj->GetRwObject(), ApplyAttachedColorCB, &ctx);
    }
    if (ctx.applied > 0) {
        slot->color1 = ao.color1;
        slot->color2 = ao.color2;
    }
}

static void SyncObjects(float dt)
{
    static SampDlObject list[SAMP_DL_MAX_OBJECTS];
    int count = 0;
    SampDlPollObjects(list, SAMP_DL_MAX_OBJECTS, &count);

    {
        static unsigned char seen[SAMP_DL_MAX_OBJECTS];
        memset(seen, 0, sizeof(seen));
        for (int j = 0; j < count; j++) {
            ServerObjSlot *slot = FindObjSlot(list[j].objectId);
            if (slot) seen[slot - s_objects] = 1;
        }
        for (int i = 0; i < SAMP_DL_MAX_OBJECTS; i++)
            if (s_objects[i].used && !seen[i]) RemoveServerObj(s_objects[i]);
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
        slot->interior = so.interior;
        slot->virtualWorld = so.virtualWorld;
        slot->serverPos = CVector(so.pos[0], so.pos[1], so.pos[2]);
        if (!WorldMatches(so.interior, so.virtualWorld)) {
            if (slot->obj && CPools::GetObjectPool().IsValidPtr(slot->obj)) {
                CWorld::Remove(slot->obj);
                delete slot->obj;
            }
            slot->obj = NULL;
            slot->model = 0;
            slot->requested = 0;
            slot->materialSeq = -1;
            slot->materialCloned = 0;
            continue;
        }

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
            slot->materialSeq = -1;
            slot->materialCloned = 0;
            continue;
        }
        if (!slot->obj && odistSq > dd * dd) continue;

        if (slot->obj && !CPools::GetObjectPool().IsValidPtr(slot->obj)) {
            slot->obj = NULL;
            slot->model = 0;
            slot->materialSeq = -1;
            slot->materialCloned = 0;
        }
        if (slot->obj && slot->model != gtaModel) {
            CWorld::Remove(slot->obj);
            delete slot->obj;
            slot->obj = NULL;
            slot->model = 0;
            slot->requested = 0;
            slot->materialSeq = -1;
            slot->materialCloned = 0;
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
            obj->SetAreaCode((uint8)(so.interior >= 0 ? so.interior : AREA_CODE_ALL));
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
            slot->materialSeq = -1;
            slot->materialCloned = 0;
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
        if (slot->obj && so.materialSeq != slot->materialSeq) {
            if (ApplyObjectMaterial(slot, so))
                slot->materialSeq = so.materialSeq;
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
    {
        static unsigned char seen[256];
        memset(seen, 0, sizeof(seen));
        for (int j = 0; j < count; j++) {
            int id = list[j].actorId;
            if (id >= 0 && id < SAMP_ACTOR_INDEX_SIZE && s_actorIndex[id] >= 0)
                seen[s_actorIndex[id]] = 1;
        }
        for (int i = 0; i < 256; i++) {
            if (!s_actors[i].used || seen[i]) continue;
            if (s_actors[i].ped && CPools::GetPedPool().IsValidPtr(s_actors[i].ped)) {
                CWorld::Remove(s_actors[i].ped);
                delete s_actors[i].ped;
            }
            if (s_actors[i].actorId >= 0 && s_actors[i].actorId < SAMP_ACTOR_INDEX_SIZE &&
                s_actorIndex[s_actors[i].actorId] == i)
                s_actorIndex[s_actors[i].actorId] = -1;
            memset(&s_actors[i], 0, sizeof(s_actors[i]));
        }
    }
    for (int j = 0; j < count; j++) {
        const SampDlActor &ac = list[j];
        ActorSlot *slot = NULL;
        if (ac.actorId >= 0 && ac.actorId < SAMP_ACTOR_INDEX_SIZE && s_actorIndex[ac.actorId] >= 0)
            slot = &s_actors[s_actorIndex[ac.actorId]];
        if (!slot) {
            for (int n = 0; n < 256; n++) {
                int i = (s_nextActorSlot + n) % 256;
                if (!s_actors[i].used) {
                    s_nextActorSlot = i + 1;
                    memset(&s_actors[i], 0, sizeof(s_actors[i]));
                    s_actors[i].used = 1;
                    s_actors[i].actorId = ac.actorId;
                    s_actors[i].skin = -1;
                    s_actors[i].requestedSkin = -1;
                    if (ac.actorId >= 0 && ac.actorId < SAMP_ACTOR_INDEX_SIZE)
                        s_actorIndex[ac.actorId] = (short)i;
                    slot = &s_actors[i];
                    break;
                }
            }
        }
        if (!slot) continue;
        slot->interior = ac.interior;
        slot->virtualWorld = ac.virtualWorld;
        if (!WorldMatches(ac.interior, ac.virtualWorld)) {
            if (slot->ped && CPools::GetPedPool().IsValidPtr(slot->ped)) {
                CWorld::Remove(slot->ped);
                delete slot->ped;
            }
            slot->ped = NULL;
            slot->skin = -1;
            continue;
        }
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
            ped->SetAreaCode((uint8)(ac.interior >= 0 ? ac.interior : AREA_CODE_ALL));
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
    {
        static unsigned char seen[128];
        memset(seen, 0, sizeof(seen));
        for (int j = 0; j < count; j++) {
            int key = list[j].playerId * 10 + list[j].slot;
            if (key >= 0 && key < SAMP_ATTACHED_INDEX_SIZE && s_attachedIndex[key] >= 0)
                seen[s_attachedIndex[key]] = 1;
        }
        for (int i = 0; i < 128; i++) {
            if (!s_attached[i].used || seen[i]) continue;
            if (s_attached[i].obj && CPools::GetObjectPool().IsValidPtr(s_attached[i].obj)) {
                CWorld::Remove(s_attached[i].obj);
                delete s_attached[i].obj;
            }
            int key = s_attached[i].playerId * 10 + s_attached[i].slot;
            if (key >= 0 && key < SAMP_ATTACHED_INDEX_SIZE && s_attachedIndex[key] == i)
                s_attachedIndex[key] = -1;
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
            RemotePedSlot *ownerSlot = FindPedSlot(ao.playerId);
            if (ownerSlot && ownerSlot->ped) {
                owner = ownerSlot->ped;
                heading = ownerSlot->curHeading;
            }
        }
        if (!owner) continue;
        AttachedSlot *slot = NULL;
        int akey = ao.playerId * 10 + ao.slot;
        if (akey >= 0 && akey < SAMP_ATTACHED_INDEX_SIZE && s_attachedIndex[akey] >= 0)
            slot = &s_attached[s_attachedIndex[akey]];
        if (!slot) {
            for (int n = 0; n < 128; n++) {
                int i = (s_nextAttachedSlot + n) % 128;
                if (!s_attached[i].used) {
                    s_nextAttachedSlot = i + 1;
                    memset(&s_attached[i], 0, sizeof(s_attached[i]));
                    s_attached[i].used = 1;
                    s_attached[i].playerId = ao.playerId;
                    s_attached[i].slot = ao.slot;
                    if (akey >= 0 && akey < SAMP_ATTACHED_INDEX_SIZE)
                        s_attachedIndex[akey] = (short)i;
                    slot = &s_attached[i];
                    break;
                }
            }
        }
        if (!slot) continue;
        int gtaModel = ResolveObjectModel(ao.model);
        if (gtaModel <= 0) continue;
        if (slot->obj && slot->model != gtaModel) {
            CWorld::Remove(slot->obj);
            delete slot->obj;
            slot->obj = NULL;
            slot->materialCloned = 0;
            slot->color1 = 0;
            slot->color2 = 0;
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
            slot->materialCloned = 0;
            slot->color1 = 0;
            slot->color2 = 0;
        }
        ApplyAttachedColors(slot, ao);
        // Real bone matrix: SA-MP bone id -> GTA bonetag (same mapping the
        // engine uses for ped nodes), composed with the server offset,
        // Euler rotation and scale. Heading approximation only as fallback
        // when the owner has no skinned hierarchy yet.
        static const int kSampBoneTags[19] = {
            -1, BONETAG_SPINE1, BONETAG_HEAD, BONETAG_L_UPPERARM, BONETAG_R_UPPERARM,
            BONETAG_L_HAND, BONETAG_R_HAND, BONETAG_L_THIGH, BONETAG_R_THIGH,
            BONETAG_L_FOOT, BONETAG_R_FOOT, BONETAG_R_CALF, BONETAG_L_CALF,
            BONETAG_L_FOREARM, BONETAG_R_FOREARM, BONETAG_L_CLAVICLE, BONETAG_R_CLAVICLE,
            BONETAG_NECK, BONETAG_JAW
        };
        int placedByBone = 0;
        if (ao.bone >= 1 && ao.bone <= 18 && owner->GetRwObject() &&
            RwObjectGetType(owner->GetRwObject()) == rpCLUMP) {
            owner->UpdateRpHAnim();
            RpHAnimHierarchy *hier =
                GetAnimHierarchyFromSkinClump((RpClump *)owner->GetRwObject());
            if (hier) {
                int32_t boneIndex = RpHAnimIDGetIndex(hier, kSampBoneTags[ao.bone]);
                RwMatrix *boneMats = RpHAnimHierarchyGetMatrixArray(hier);
                if (boneIndex >= 0 && boneMats) {
                    RwMatrix offset;
                    RwMatrixSetIdentity(&offset);
                    RwV3d scale = {ao.scale[0] != 0.0f ? ao.scale[0] : 1.0f,
                                   ao.scale[1] != 0.0f ? ao.scale[1] : 1.0f,
                                   ao.scale[2] != 0.0f ? ao.scale[2] : 1.0f};
                    RwMatrixScale(&offset, &scale, rwCOMBINEREPLACE);
                    RwV3d axisX = {1.0f, 0.0f, 0.0f};
                    RwV3d axisY = {0.0f, 1.0f, 0.0f};
                    RwV3d axisZ = {0.0f, 0.0f, 1.0f};
                    RwMatrixRotate(&offset, &axisX, ao.rot[0], rwCOMBINEPOSTCONCAT);
                    RwMatrixRotate(&offset, &axisY, ao.rot[1], rwCOMBINEPOSTCONCAT);
                    RwMatrixRotate(&offset, &axisZ, ao.rot[2], rwCOMBINEPOSTCONCAT);
                    RwV3d trans = {ao.offset[0], ao.offset[1], ao.offset[2]};
                    RwMatrixTranslate(&offset, &trans, rwCOMBINEPOSTCONCAT);
                    RwMatrix world;
                    RwMatrixMultiply(&world, &offset, &boneMats[boneIndex]);
                    CWorld::Remove(slot->obj);
                    slot->obj->SetMatrix(CMatrix(&world, false));
                    CWorld::Add(slot->obj);
                    slot->obj->UpdateRwMatrix();
                    slot->obj->UpdateRwFrame();
                    placedByBone = 1;
                }
            }
        }
        if (!placedByBone) {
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
}

static void SyncPickups()
{
    static SampDlPickup list[SAMP_DL_MAX_PICKUPS];
    int count = 0;
    SampDlPollPickups(list, SAMP_DL_MAX_PICKUPS, &count);

    {
        static unsigned char seen[SAMP_DL_MAX_PICKUPS];
        memset(seen, 0, sizeof(seen));
        for (int j = 0; j < count; j++) {
            int id = list[j].pickupId;
            if (id >= 0 && id < SAMP_PICKUP_INDEX_SIZE && s_pickupIndex[id] >= 0)
                seen[s_pickupIndex[id]] = 1;
        }
        for (int i = 0; i < SAMP_DL_MAX_PICKUPS; i++) {
            if (!s_pickups[i].used || seen[i]) continue;
            if (s_pickups[i].gtaIndex > 0)
                CPickups::RemovePickUp(s_pickups[i].gtaIndex);
            if (s_pickups[i].pickupId >= 0 && s_pickups[i].pickupId < SAMP_PICKUP_INDEX_SIZE &&
                s_pickupIndex[s_pickups[i].pickupId] == i)
                s_pickupIndex[s_pickups[i].pickupId] = -1;
            memset(&s_pickups[i], 0, sizeof(s_pickups[i]));
        }
    }

    CPed *localPed = CWorld::Players[0].pPed;
    CVector localPos = localPed ? localPed->GetPosition() : CVector(0.0f, 0.0f, 0.0f);
    for (int j = 0; j < count; j++) {
        const SampDlPickup &pk = list[j];
        float pdx = pk.pos[0] - localPos.x, pdy = pk.pos[1] - localPos.y;
        float pdistSq = pdx * pdx + pdy * pdy;
        int slotIdx = (pk.pickupId >= 0 && pk.pickupId < SAMP_PICKUP_INDEX_SIZE)
                          ? s_pickupIndex[pk.pickupId] : -1;
        if (slotIdx >= 0 && (!s_pickups[slotIdx].used || s_pickups[slotIdx].pickupId != pk.pickupId))
            slotIdx = -1;
        if (slotIdx >= 0) {
            s_pickups[slotIdx].interior = pk.interior;
            s_pickups[slotIdx].virtualWorld = pk.virtualWorld;
            if (!WorldMatches(pk.interior, pk.virtualWorld)) {
                if (s_pickups[slotIdx].gtaIndex > 0) {
                    CPickups::RemovePickUp(s_pickups[slotIdx].gtaIndex);
                    s_pickups[slotIdx].gtaIndex = 0;
                }
                continue;
            }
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
        if (!WorldMatches(pk.interior, pk.virtualWorld)) continue;
        int gtaModel = ResolveObjectModel(pk.model);
        if (gtaModel <= 0 || !CStreaming::HasModelLoaded(gtaModel)) {
            if (gtaModel > 0 && gtaModel < NUM_STOCK_MODEL_INFOS)
                CStreaming::RequestModel(gtaModel, STRFLAG_FORCE_LOAD);
            continue;
        }
        for (int n = 0; n < SAMP_DL_MAX_PICKUPS; n++) {
            int i = (s_nextPickupSlot + n) % SAMP_DL_MAX_PICKUPS;
            if (!s_pickups[i].used) {
                s_nextPickupSlot = i + 1;
                int32 idx = CPickups::GenerateNewOne(CVector(pk.pos[0], pk.pos[1], pk.pos[2]),
                                                     (uint32)gtaModel, PICKUP_ON_STREET, 0, 0, false, NULL);
                s_pickups[i].used = 1;
                s_pickups[i].pickupId = pk.pickupId;
                s_pickups[i].model = gtaModel;
                s_pickups[i].gtaIndex = idx;
                s_pickups[i].interior = pk.interior;
                s_pickups[i].virtualWorld = pk.virtualWorld;
                s_pickups[i].pos = CVector(pk.pos[0], pk.pos[1], pk.pos[2]);
                if (pk.pickupId >= 0 && pk.pickupId < SAMP_PICKUP_INDEX_SIZE)
                    s_pickupIndex[pk.pickupId] = (short)i;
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
    // MAPICON_LOCAL_CHECKPOINT / MAPICON_GLOBAL_CHECKPOINT also carry a
    // world marker (the GTA blip cone) over the icon position.
    static SampDlMapIcon icons[SAMP_DL_MAX_MAP_ICONS];
    int icount = 0;
    SampDlPollMapIcons(icons, SAMP_DL_MAX_MAP_ICONS, &icount);
    for (int i = 0; i < icount; i++) {
        if (icons[i].style != 2 && icons[i].style != 3) continue;
        CVector p(icons[i].pos[0], icons[i].pos[1], icons[i].pos[2] + 2.7f);
        uint8 r = 255, g = 0, b = 0;
        if (icons[i].markerType <= 1) {
            r = (uint8)(icons[i].color >> 24);
            g = (uint8)(icons[i].color >> 16);
            b = (uint8)(icons[i].color >> 8);
        }
        C3dMarkers::PlaceMarkerCone(0x5A310000u + (unsigned int)icons[i].slot, p, 1.2f,
                                    r, g, b, 255, 1024, 0.2f, 5, true);
    }
}

// ---- radar: gang zones, map icons, checkpoint blips -----------------------
// The minimap is the native CRadar (Java only owns its tap hitbox), so these
// draw inside CRadar::DrawRadarMap / DrawBlips via the PortSampDrawRadar*
// hooks, reusing the game's own world->radar transform, area clipping and
// hud.txd blip sprites. SA-MP colours are RRGGBBAA.
static CRGBA SampRgba(uint32_t col)
{
    return CRGBA((uint8)(col >> 24), (uint8)(col >> 16), (uint8)(col >> 8), (uint8)col);
}

extern "C" void PortSampDrawRadarAreas(int fullMap)
{
    if (!s_sampEnabled) return;
    static SampDlGangZone zones[SAMP_DL_MAX_GANGZONES];
    int zcount = 0;
    SampDlPollGangZones(zones, SAMP_DL_MAX_GANGZONES, &zcount);
    // Flashing zones alternate zone/flash colour every half second (PC).
    int flashPhase = (int)((CTimer::GetTimeInMilliseconds() / 500) & 1);
    for (int i = 0; i < zcount; i++) {
        float minX = zones[i].minX, maxX = zones[i].maxX;
        float minY = zones[i].minY, maxY = zones[i].maxY;
        if (minX > maxX) { float t = minX; minX = maxX; maxX = t; }
        if (minY > maxY) { float t = minY; minY = maxY; maxY = t; }
        uint32_t col = (zones[i].flashing && flashPhase) ? zones[i].flashColor : zones[i].color;
        if ((col & 0xFF) == 0) continue; // alpha 0: invisible on PC too
        CRadar::DrawAreaOnRadar(CRect(minX, minY, maxX, maxY), SampRgba(col), fullMap != 0);
    }
}

// World point -> radar screen point. Returns 0 when a local marker is
// outside the radar range (global markers clamp to the radar edge instead).
static int SampRadarPoint(float wx, float wy, int global, int fullMap, CVector2D &screenPt)
{
    CVector2D radarPt;
    CRadar::TransformRealWorldPointToRadarSpace(radarPt, CVector2D(wx, wy));
    if (!fullMap) {
        float dist = radarPt.Magnitude();
        if (dist > 1.0f) {
            if (!global) return 0;
            radarPt /= dist;
        }
    }
    CRadar::TransformRadarPointToScreenSpace(screenPt, radarPt);
    return 1;
}

static void SampDrawCheckpointBlip(const SampDlCheckpoint &cp, int fullMap, float playerZ)
{
    if (!cp.active) return;
    CVector2D screenPt;
    // Checkpoints are global on PC: the red square sticks to the radar edge.
    if (!SampRadarPoint(cp.pos[0], cp.pos[1], 1, fullMap, screenPt)) return;
    uint8 h = BLIP_LEVEL_TO_PLAYER;
    if (playerZ < cp.pos[2] - 2.0f) h = BLIP_HEIGHER_THAN_PLAYER;
    else if (playerZ > cp.pos[2] + 4.0f) h = BLIP_LOWER_THAN_PLAYER;
    CRadar::ShowRadarTraceWithHeight(screenPt.x, screenPt.y, 4, 255, 0, 0, 255, h);
}

extern "C" void PortSampDrawRadarBlips(int fullMap)
{
    if (!s_sampEnabled) return;
    static SampDlMapIcon icons[SAMP_DL_MAX_MAP_ICONS];
    int icount = 0;
    SampDlPollMapIcons(icons, SAMP_DL_MAX_MAP_ICONS, &icount);
    for (int i = 0; i < icount; i++) {
        // Styles: 0 local, 1 global, 2 local+checkpoint, 3 global+checkpoint.
        // Local icons only show inside the radar range; the pause map (where
        // PC shows every icon) always shows them.
        int global = (icons[i].style == 1 || icons[i].style == 3);
        CVector2D screenPt;
        if (!SampRadarPoint(icons[i].pos[0], icons[i].pos[1], global, fullMap, screenPt))
            continue;
        int type = icons[i].markerType;
        if (type <= 1) {
            // Type 1 is the coloured square; the colour param applies to it
            // alone. Type 0 is not a PC sprite either, draw it the same way.
            CRGBA c = SampRgba(icons[i].color);
            if (c.alpha == 0) c.alpha = 255;
            // WithHeight at level: same square, but HUD-scaled (ShowRadarTrace
            // takes raw pixels and would shrink away on a phone screen).
            CRadar::ShowRadarTraceWithHeight(screenPt.x, screenPt.y, 4, c.red, c.green, c.blue,
                                             c.alpha, BLIP_LEVEL_TO_PLAYER);
        } else if (type < MAX_RADAR_SPRITE_BLIPS) {
            // Marker types 2..63 are the GTA radar sprite ids themselves.
            // Draw the sprite directly: CRadar::DrawRadarSprite would gate
            // it behind the pause-map legend groups, which server icons
            // must ignore.
            float x = screenPt.x, y = screenPt.y;
            if (fullMap) {
                x *= HUD_MULT_X;
                y *= HUD_MULT_Y;
                CRadar::LimitToMap(&x, &y);
            }
            float halfX = SCALE_HUD_X(RADAR_BLIP_HALF_SIZE);
            float halfY = SCALE_HUD_Y(RADAR_BLIP_HALF_SIZE);
            CRadar::RadarBlipSprites[type].Draw(CRect(x - halfX, y - halfY, x + halfX, y + halfY),
                                                CRGBA(255, 255, 255, 255));
        }
    }
    SampDlCheckpoint cp, rcp;
    SampDlPollCheckpoints(&cp, &rcp);
    float playerZ = FindPlayerCentreOfWorldForMap(0).z;
    SampDrawCheckpointBlip(cp, fullMap, playerZ);
    SampDrawCheckpointBlip(rcp, fullMap, playerZ);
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
        if (lb.attachedPlayerId < 0 && lb.attachedVehicleId < 0 &&
            !WorldMatches(lb.interior, lb.virtualWorld))
            continue;
        if (lb.attachedPlayerId >= 0) {
            RemotePedSlot *att = FindPedSlot(lb.attachedPlayerId);
            if (att) {
                lb.pos[0] += att->curPos.x;
                lb.pos[1] += att->curPos.y;
                lb.pos[2] += att->curPos.z;
            }
        } else if (lb.attachedVehicleId >= 0) {
            RemoteVehSlot *att = FindVehSlot(lb.attachedVehicleId);
            if (att) {
                lb.pos[0] += att->curPos.x;
                lb.pos[1] += att->curPos.y;
                lb.pos[2] += att->curPos.z;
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

    // Gang zones / map icons / checkpoint blips are drawn natively in the
    // radar (PortSampDrawRadarAreas/Blips), not via this overlay text: the
    // old G/M lines were never parsed by SampOverlayView and only crowded
    // the nametag buffer.

    pthread_mutex_lock(&s_uiLock);
    snprintf(s_overlayText, sizeof(s_overlayText), "%s", buf);
    pthread_mutex_unlock(&s_uiLock);
}

// ---- Textdraw sprites (font 4) and model previews (font 5) ----
// SA-MP PC draws a font 4 textdraw as the texture named "txd:texture" from the
// game data (models/txd/<txd>.txd, plus the loose dictionaries in models/),
// tinted by the letter colour, sized by TextDrawTextSize; a font 5 textdraw
// is a render of its preview model over the background colour. We do the same
// natively: sprite textures load through CTxdStore and are cached, previews
// render once into a camera texture (again when model/rotation/zoom/colours
// change), and both draw in Render2dStuff through PortSampDraw2D(). The Java
// overlay only draws its tinted-box fallback while the nativeReady field of a
// textdraw line is 0.
static SampDlTextDraw s_tdSnapshot[SAMP_DL_MAX_TEXTDRAWS];
static int s_tdSnapshotCount = 0;
static unsigned s_tdFrame = 0;

static int TdNameValid(const char *s, int len)
{
    if (len <= 0 || len > 48)
        return 0;
    for (int i = 0; i < len; i++) {
        char c = s[i];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        if (!ok)
            return 0;
        if (c == '.' && i + 1 < len && s[i + 1] == '.')
            return 0; // never let a server string walk the file system
    }
    return s[0] != '.';
}

// "txd:texture" (any case, stray spaces) -> lower-case txd / texture names.
static int ParseTdSpriteName(const char *text, char *txd, char *tex)
{
    const char *colon = strchr(text, ':');
    if (!colon)
        return 0;
    const char *b = text;
    while (*b == ' ')
        b++;
    const char *e = colon;
    while (e > b && e[-1] == ' ')
        e--;
    int txdLen = (int)(e - b);
    const char *tb = colon + 1;
    while (*tb == ' ')
        tb++;
    const char *te = tb + strlen(tb);
    while (te > tb && te[-1] == ' ')
        te--;
    int texLen = (int)(te - tb);
    if (!TdNameValid(b, txdLen) || !TdNameValid(tb, texLen))
        return 0;
    for (int i = 0; i < txdLen; i++) {
        char c = b[i];
        txd[i] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
    }
    txd[txdLen] = '\0';
    for (int i = 0; i < texLen; i++) {
        char c = tb[i];
        tex[i] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
    }
    tex[texLen] = '\0';
    return 1;
}

#define SAMP_TD_SPRITE_CACHE 128
enum { TD_SPRITE_EMPTY = 0, TD_SPRITE_READY = 1, TD_SPRITE_FAILED = 2, TD_SPRITE_WAITING = 3 };
struct TdSpriteEntry {
    char key[104]; // "txd:texture", lower case
    char txd[52];
    char tex[52];
    int state;
    int streamSlot; // CTxdStore slot being streamed in, while WAITING
    unsigned lastUse;
    unsigned waitSince;
    CSprite2d sprite;
};
static TdSpriteEntry s_tdSprites[SAMP_TD_SPRITE_CACHE];

// Dictionaries we loaded ourselves, kept for the session (bounded, AddRef'd so
// streaming never frees them under a cached sprite).
#define SAMP_TD_TXD_CACHE 64
struct TdTxdEntry {
    char name[52];
    int slot;
};
static TdTxdEntry s_tdTxds[SAMP_TD_TXD_CACHE];
static int s_tdTxdCount = 0;

static int TdTxdSlotCached(const char *txd)
{
    for (int i = 0; i < s_tdTxdCount; i++)
        if (strcmp(s_tdTxds[i].name, txd) == 0)
            return s_tdTxds[i].slot;
    return -1;
}

static void TdTxdSlotRemember(const char *txd, int slot)
{
    if (s_tdTxdCount >= SAMP_TD_TXD_CACHE || TdTxdSlotCached(txd) >= 0)
        return;
    snprintf(s_tdTxds[s_tdTxdCount].name, sizeof(s_tdTxds[0].name), "%s", txd);
    s_tdTxds[s_tdTxdCount].slot = slot;
    s_tdTxdCount++;
}

// A loose .txd from the game folder, the way SA-MP PC finds sprite
// dictionaries. CTxdStore::LoadTxd(index, path) retries the open forever, so
// the file must be proven to exist first (fopen here resolves the game's
// Windows paths, backslashes and case included).
static int LoadTdTxdFile(const char *txd, char *usedPath, int usedPathSize)
{
    static const char *dirs[] = { "MODELS\\TXD\\", "MODELS\\", "MODELS\\GENERIC\\", "SAMP\\", "" };
    for (int d = 0; d < 5; d++) {
        char path[160];
        snprintf(path, sizeof(path), "%s%s.TXD", dirs[d], txd);
        FILE *f = fopen(path, "rb");
        if (!f)
            continue;
        fclose(f);
        char slotName[64];
        snprintf(slotName, sizeof(slotName), "samp_td_%s", txd);
        int32 slot = CTxdStore::FindTxdSlot(slotName);
        if (slot == -1)
            slot = CTxdStore::AddTxdSlot(slotName);
        if (slot == -1)
            return -1;
        if (!CTxdStore::GetTxd(slot) && !CTxdStore::LoadTxd(slot, path))
            return -1;
        if (!CTxdStore::GetTxd(slot))
            return -1;
        CTxdStore::AddRef(slot);
        snprintf(usedPath, usedPathSize, "%s", path);
        return slot;
    }
    return -1;
}

static int TdSpriteFinish(TdSpriteEntry *e, int slot, const char *how)
{
    CTxdStore::PushCurrentTxd();
    CTxdStore::SetCurrentTxd(slot);
    e->sprite.SetTexture(e->tex);
    CTxdStore::PopCurrentTxd();
    if (!e->sprite.mpTexture) {
        e->state = TD_SPRITE_FAILED;
        fprintf(stderr, "samp-td: sprite %s: texture not in dictionary (%s)\n", e->key, how);
        return 0;
    }
    e->sprite.SetAddressing(rwTEXTUREADDRESSCLAMP);
    e->state = TD_SPRITE_READY;
    fprintf(stderr, "samp-td: sprite %s ready (%s)\n", e->key, how);
    return 1;
}

// Resolve (loading if needed) the sprite for a font 4 textdraw. Returns the
// cache entry, or NULL when the string is not a sprite name at all. didWork
// is set when a dictionary was loaded or a stream was started, so the caller
// can budget first-frame hitches.
static TdSpriteEntry *ResolveTdSprite(const char *text, int *didWork)
{
    char txd[52], tex[52];
    if (!ParseTdSpriteName(text, txd, tex))
        return NULL;
    char key[104];
    snprintf(key, sizeof(key), "%s:%s", txd, tex);

    TdSpriteEntry *entry = NULL;
    TdSpriteEntry *lru = NULL;
    for (int i = 0; i < SAMP_TD_SPRITE_CACHE; i++) {
        TdSpriteEntry *e = &s_tdSprites[i];
        if (e->state != TD_SPRITE_EMPTY && strcmp(e->key, key) == 0) {
            entry = e;
            break;
        }
        if (!lru || e->lastUse < lru->lastUse)
            lru = e;
    }
    if (!entry) {
        entry = lru;
        entry->sprite.Delete();
        memset(entry->key, 0, sizeof(entry->key));
        snprintf(entry->key, sizeof(entry->key), "%s", key);
        snprintf(entry->txd, sizeof(entry->txd), "%s", txd);
        snprintf(entry->tex, sizeof(entry->tex), "%s", tex);
        entry->state = TD_SPRITE_WAITING;
        entry->streamSlot = -1;
        entry->waitSince = s_tdFrame;

        int slot = TdTxdSlotCached(txd);
        if (slot >= 0 && CTxdStore::GetTxd(slot)) {
            TdSpriteFinish(entry, slot, "cached dictionary");
        } else {
            char usedPath[160];
            slot = LoadTdTxdFile(txd, usedPath, sizeof(usedPath));
            if (didWork)
                *didWork = 1;
            if (slot >= 0) {
                TdTxdSlotRemember(txd, slot);
                TdSpriteFinish(entry, slot, usedPath);
            } else {
                // Not a loose file: it may live in an .img (a model dictionary
                // of the same name). Stream that slot in and finish later.
                int32 streamSlot = CTxdStore::FindTxdSlot(txd);
                if (streamSlot >= 0 && CTxdStore::GetTxd(streamSlot)) {
                    CTxdStore::AddRef(streamSlot);
                    TdTxdSlotRemember(txd, streamSlot);
                    TdSpriteFinish(entry, streamSlot, "streamed dictionary");
                } else if (streamSlot >= 0) {
                    entry->streamSlot = streamSlot;
                    CStreaming::RequestModel(streamSlot + RESOURCE_ID_TXD, STRFLAG_FORCE_LOAD);
                    fprintf(stderr, "samp-td: sprite %s: streaming dictionary slot %d\n",
                            entry->key, streamSlot);
                } else {
                    entry->state = TD_SPRITE_FAILED;
                    fprintf(stderr, "samp-td: sprite %s: no %s.txd in game data\n",
                            entry->key, txd);
                }
            }
        }
    } else if (entry->state == TD_SPRITE_WAITING && entry->streamSlot >= 0) {
        if (CTxdStore::GetTxd(entry->streamSlot)) {
            CTxdStore::AddRef(entry->streamSlot);
            TdTxdSlotRemember(entry->txd, entry->streamSlot);
            TdSpriteFinish(entry, entry->streamSlot, "streamed dictionary");
            entry->streamSlot = -1;
            if (didWork)
                *didWork = 1;
        } else if (s_tdFrame - entry->waitSince > 900) {
            entry->state = TD_SPRITE_FAILED;
            fprintf(stderr, "samp-td: sprite %s: dictionary never streamed in\n", entry->key);
        } else if ((s_tdFrame & 63) == 0) {
            CStreaming::RequestModel(entry->streamSlot + RESOURCE_ID_TXD, STRFLAG_FORCE_LOAD);
        }
    }
    entry->lastUse = s_tdFrame;
    return entry;
}

static TdSpriteEntry *FindTdSpriteAny(const char *text)
{
    char txd[52], tex[52];
    if (!ParseTdSpriteName(text, txd, tex))
        return NULL;
    char key[104];
    snprintf(key, sizeof(key), "%s:%s", txd, tex);
    for (int i = 0; i < SAMP_TD_SPRITE_CACHE; i++) {
        TdSpriteEntry *e = &s_tdSprites[i];
        if (e->state != TD_SPRITE_EMPTY && strcmp(e->key, key) == 0)
            return e;
    }
    return NULL;
}

static TdSpriteEntry *FindTdSprite(const char *text)
{
    char txd[52], tex[52];
    if (!ParseTdSpriteName(text, txd, tex))
        return NULL;
    char key[104];
    snprintf(key, sizeof(key), "%s:%s", txd, tex);
    for (int i = 0; i < SAMP_TD_SPRITE_CACHE; i++) {
        TdSpriteEntry *e = &s_tdSprites[i];
        if (e->state == TD_SPRITE_READY && strcmp(e->key, key) == 0)
            return e;
    }
    return NULL;
}

// Textdraw rect in screen pixels: position on the 640x480 canvas, size from
// TextDrawTextSize (lineWidth x lineHeight), alignment flags like the Java
// overlay (4 = centre, 8 = right).
static int TdRectPx(const SampDlTextDraw &td, float sw, float sh,
                    float *outX, float *outY, float *outW, float *outH)
{
    float w = td.lineWidth / 640.0f * sw;
    float h = td.lineHeight / 480.0f * sh;
    if (w <= 1.0f || h <= 1.0f)
        return 0;
    float x = td.x / 640.0f * sw;
    float y = td.y / 480.0f * sh;
    if (td.flags & 4)
        x -= w * 0.5f;
    else if (td.flags & 8)
        x -= w;
    *outX = x;
    *outY = y;
    *outW = w;
    *outH = h;
    return 1;
}

static CRGBA TdColour(uint32_t rgba)
{
    unsigned int a = rgba & 0xFFu;
    if (a == 0)
        a = 255; // servers that never set alpha mean opaque, as in the overlay
    return CRGBA((UInt8)(rgba >> 24), (UInt8)(rgba >> 16), (UInt8)(rgba >> 8), (UInt8)a);
}

// Font 5 model previews: one entry per textdraw id, rendered into a camera
// texture in the tick (outside the main camera update, like the real-time
// shadow camera) and drawn as a sprite in PortSampDraw2D. Re-rendered only
// when model, rotation, zoom, vehicle colours, background or size change.
#define SAMP_TD_PREVIEW_CACHE 64
enum { TD_PREVIEW_EMPTY = 0, TD_PREVIEW_READY = 1, TD_PREVIEW_FAILED = 2, TD_PREVIEW_WAITING = 3 };
struct TdPreviewEntry {
    int state;
    int tdId;
    int serverModel;
    int gtaModel;
    float rot[3];
    float zoom;
    int color1, color2;
    uint32_t bgColor;
    int texW, texH;
    RwCamera *camera;
    RwRaster *raster;
    RwRaster *zRaster;
    RwTexture *texture;
    RwObject *instance;
    int isClump;
    int instanceModel;
    unsigned lastUse;
    unsigned lastRequest;
    CSprite2d sprite; // wraps texture; ownership stays with the entry
};
static TdPreviewEntry s_tdPreviews[SAMP_TD_PREVIEW_CACHE];
static RpWorld *s_tdPreviewWorld = NULL;

static void TdPreviewTexSize(const SampDlTextDraw &td, int *outW, int *outH)
{
    float sw = (float)(RsGlobal.screenWidth > 0 ? RsGlobal.screenWidth : 1280);
    float sh = (float)(RsGlobal.screenHeight > 0 ? RsGlobal.screenHeight : 720);
    float x, y, w, h;
    if (!TdRectPx(td, sw, sh, &x, &y, &w, &h)) {
        w = 128.0f;
        h = 128.0f;
    }
    int tw = (int)(w + 0.5f);
    int th = (int)(h + 0.5f);
    if (tw < 32) tw = 32;
    if (tw > 384) tw = 384;
    if (th < 32) th = 32;
    if (th > 384) th = 384;
    *outW = tw;
    *outH = th;
}

static int TdPreviewParamsMatch(const TdPreviewEntry *e, const SampDlTextDraw &td)
{
    int tw, th;
    TdPreviewTexSize(td, &tw, &th);
    float zoom = td.modelZoom > 0.0f ? td.modelZoom : 1.0f;
    return e->serverModel == td.modelId &&
           fabsf(e->rot[0] - td.modelRot[0]) < 0.01f &&
           fabsf(e->rot[1] - td.modelRot[1]) < 0.01f &&
           fabsf(e->rot[2] - td.modelRot[2]) < 0.01f &&
           fabsf(e->zoom - zoom) < 0.001f &&
           e->color1 == td.modelColor1 && e->color2 == td.modelColor2 &&
           e->bgColor == td.bgColor && e->texW == tw && e->texH == th;
}

static void TdPreviewFreeTexture(TdPreviewEntry *e)
{
    e->sprite.mpTexture = NULL;
    if (e->camera) {
        RwFrame *frame = RwCameraGetFrame(e->camera);
        if (frame) {
            RwCameraSetFrame(e->camera, NULL);
            RwFrameDestroy(frame);
        }
        RwCameraSetRaster(e->camera, NULL);
        RwCameraSetZRaster(e->camera, NULL);
        RwCameraDestroy(e->camera);
        e->camera = NULL;
    }
    if (e->texture) {
        RwTextureSetRaster(e->texture, NULL);
        RwTextureDestroy(e->texture);
        e->texture = NULL;
    }
    if (e->raster) {
        RwRasterDestroy(e->raster);
        e->raster = NULL;
    }
    if (e->zRaster) {
        RwRasterDestroy(e->zRaster);
        e->zRaster = NULL;
    }
}

static void TdPreviewFreeInstance(TdPreviewEntry *e)
{
    if (e->instance) {
        if (e->isClump)
            RpClumpDestroy((RpClump *)e->instance);
        else
            DESTROYATOMIC((RpAtomic *)e->instance);
        e->instance = NULL;
    }
    e->instanceModel = -1;
}

static int EnsureTdPreviewWorld(void)
{
    if (s_tdPreviewWorld)
        return 1;
    RwBBox bbox;
    bbox.inf.x = -200.0f; bbox.inf.y = -200.0f; bbox.inf.z = -200.0f;
    bbox.sup.x = 200.0f; bbox.sup.y = 200.0f; bbox.sup.z = 200.0f;
    RpWorld *world = RpWorldCreate(&bbox);
    if (!world)
        return 0;
    // Fixed neutral lighting, like the PC preview, not the time of day.
    RpLight *ambient = RpLightCreate(rpLIGHTAMBIENT);
    if (ambient) {
        RwRGBAReal c;
        c.red = 0.72f; c.green = 0.72f; c.blue = 0.72f; c.alpha = 1.0f;
        RpLightSetFlags(ambient, rpLIGHTLIGHTATOMICS);
        RpLightSetColor(ambient, &c);
        RpWorldAddLight(world, ambient);
    }
    RpLight *direct = RpLightCreate(rpLIGHTDIRECTIONAL);
    if (direct) {
        RwRGBAReal c;
        c.red = 0.85f; c.green = 0.85f; c.blue = 0.85f; c.alpha = 1.0f;
        RpLightSetFlags(direct, rpLIGHTLIGHTATOMICS);
        RpLightSetColor(direct, &c);
        RwFrame *frame = RwFrameCreate();
        if (frame) {
            // Light travels from the camera's upper left towards the model:
            // the preview camera sits at +Y looking along -Y, screen left is
            // +X, so the light direction is (-x, -y, -z)-ish.
            RwMatrix *m = RwFrameGetMatrix(frame);
            RwV3d at = { -0.30f, -0.85f, -0.43f };
            float len = sqrtf(at.x * at.x + at.y * at.y + at.z * at.z);
            at.x /= len; at.y /= len; at.z /= len;
            RwV3d up0 = { 0.0f, 0.0f, 1.0f };
            RwV3d right;
            right.x = up0.y * at.z - up0.z * at.y;
            right.y = up0.z * at.x - up0.x * at.z;
            right.z = up0.x * at.y - up0.y * at.x;
            len = sqrtf(right.x * right.x + right.y * right.y + right.z * right.z);
            right.x /= len; right.y /= len; right.z /= len;
            RwV3d up;
            up.x = at.y * right.z - at.z * right.y;
            up.y = at.z * right.x - at.x * right.z;
            up.z = at.x * right.y - at.y * right.x;
            m->right = right;
            m->up = up;
            m->at = at;
            m->pos.x = 0.0f; m->pos.y = 0.0f; m->pos.z = 0.0f;
            RwMatrixUpdate(m);
            RwFrameUpdateObjects(frame);
            RpLightSetFrame(direct, frame);
        }
        RpWorldAddLight(world, direct);
    }
    s_tdPreviewWorld = world;
    return 1;
}

struct TdAtomicList {
    RpAtomic *atomics[256];
    RpAtomicCallBackRender callbacks[256];
    int count;
    int hideVehicleParts;
};

static RpAtomic *TdCollectAtomicCB(RpAtomic *atomic, void *data)
{
    TdAtomicList *list = (TdAtomicList *)data;
    if (list->hideVehicleParts) {
        const char *name = GetFrameNodeName(RpAtomicGetFrame(atomic));
        if (name && (strstr(name, "_dam") || strstr(name, "_vlo") ||
                     strncmp(name, "extra", 5) == 0))
            RpAtomicSetFlags(atomic, RpAtomicGetFlags(atomic) & ~rpATOMICRENDER);
    }
    if (list->count < 256) {
        list->atomics[list->count] = atomic;
        list->callbacks[list->count] = RpAtomicGetRenderCallBack(atomic);
        list->count++;
    }
    return atomic;
}

// Render the entry's model into its camera texture. The model must already
// be loaded; returns 0 when the render target could not be created.
static int RenderTdPreview(TdPreviewEntry *e, CBaseModelInfo *mi)
{
    if (!EnsureTdPreviewWorld())
        return 0;
    if (!e->camera || !e->raster ||
        RwRasterGetWidth(e->raster) != e->texW || RwRasterGetHeight(e->raster) != e->texH) {
        TdPreviewFreeTexture(e);
        e->camera = RwCameraCreate();
        if (!e->camera)
            return 0;
        RwCameraSetFrame(e->camera, RwFrameCreate());
        e->raster = RwRasterCreate(e->texW, e->texH, 32, rwRASTERTYPECAMERATEXTURE);
        e->zRaster = RwRasterCreate(e->texW, e->texH, 0, rwRASTERTYPEZBUFFER);
        if (!RwCameraGetFrame(e->camera) || !e->raster || !e->zRaster) {
            TdPreviewFreeTexture(e);
            return 0;
        }
        RwCameraSetRaster(e->camera, e->raster);
        RwCameraSetZRaster(e->camera, e->zRaster);
        e->texture = RwTextureCreate(e->raster);
        if (!e->texture) {
            TdPreviewFreeTexture(e);
            return 0;
        }
        RwTextureSetAddressing(e->texture, rwTEXTUREADDRESSCLAMP);
        RwTextureSetFilterMode(e->texture, rwFILTERLINEAR);
        e->sprite.mpTexture = e->texture;
    }

    if (!e->instance || e->instanceModel != e->gtaModel) {
        TdPreviewFreeInstance(e);
        e->instance = mi->CreateInstance();
        if (!e->instance)
            return 0;
        e->isClump = RwObjectGetType(e->instance) == rpCLUMP;
        e->instanceModel = e->gtaModel;
        if (e->isClump && mi->GetModelType() == MI_TYPE_PED) {
            // Standing idle instead of the bind pose, as in the PC preview.
            RpClump *clump = (RpClump *)e->instance;
            if (CAnimManager::BlendAnimation(clump, ANIM_STD_PED, ANIM_STD_IDLE, 1000.0f))
                RpAnimBlendClumpUpdateAnimations(clump, 0.0f, true);
        }
        if (e->isClump && mi->GetModelType() == MI_TYPE_VEHICLE) {
            TdAtomicList list;
            list.count = 0;
            list.hideVehicleParts = 1;
            RpClumpForAllAtomics((RpClump *)e->instance, TdCollectAtomicCB, &list);
        }
    }

    // Fit the collision box (bounding sphere as a floor) in the rect.
    CVector centre(0.0f, 0.0f, 0.0f);
    float radius = 1.0f;
    if (mi->HasColModel()) {
        CBoundingBox &bb = mi->GetColModel();
        CVector mn = bb.GetBoundBoxMin();
        CVector mx = bb.GetBoundBoxMax();
        centre = CVector((mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f, (mn.z + mx.z) * 0.5f);
        float hx = (mx.x - mn.x) * 0.5f;
        float hy = (mx.y - mn.y) * 0.5f;
        float hz = (mx.z - mn.z) * 0.5f;
        radius = hx;
        if (hy * 0.75f > radius) radius = hy * 0.75f;
        if (hz > radius) radius = hz;
        if (bb.GetBoundRadius() * 0.72f > radius) radius = bb.GetBoundRadius() * 0.72f;
        radius *= 1.05f;
        if (radius < 0.05f)
            radius = 0.05f;
    }
    float zoom = e->zoom;
    if (zoom < 0.1f) zoom = 0.1f;
    if (zoom > 10.0f) zoom = 10.0f;
    const float tanHalfFov = 0.32f; // ~35 degree vertical FOV
    float aspect = (float)e->texW / (float)e->texH;
    float dist = radius / (tanHalfFov * zoom);
    float distX = radius / (tanHalfFov * aspect * zoom);
    if (distX > dist)
        dist = distX;

    RwFrame *modelFrame = e->isClump ? RpClumpGetFrame((RpClump *)e->instance)
                                     : RpAtomicGetFrame((RpAtomic *)e->instance);
    RwMatrix *mm = RwFrameGetMatrix(modelFrame);
    mm->right.x = 1.0f; mm->right.y = 0.0f; mm->right.z = 0.0f;
    mm->up.x = 0.0f; mm->up.y = 1.0f; mm->up.z = 0.0f;
    mm->at.x = 0.0f; mm->at.y = 0.0f; mm->at.z = 1.0f;
    mm->pos.x = 0.0f; mm->pos.y = 0.0f; mm->pos.z = 0.0f;
    RwMatrixUpdate(mm);
    // SA-MP rotation order is undocumented; Z then Y then X around the model
    // centre, camera in front (+Y, the model's facing) looking along -Y, so
    // rotation 0 shows the front like the PC client.
    RwV3d axisZ = { 0.0f, 0.0f, 1.0f };
    RwV3d axisY = { 0.0f, 1.0f, 0.0f };
    RwV3d axisX = { 1.0f, 0.0f, 0.0f };
    if (e->rot[2] != 0.0f) RwFrameRotate(modelFrame, &axisZ, e->rot[2], rwCOMBINEPRECONCAT);
    if (e->rot[1] != 0.0f) RwFrameRotate(modelFrame, &axisY, e->rot[1], rwCOMBINEPRECONCAT);
    if (e->rot[0] != 0.0f) RwFrameRotate(modelFrame, &axisX, e->rot[0], rwCOMBINEPRECONCAT);
    RwV3d negCentre = { -centre.x, -centre.y, -centre.z };
    RwFrameTranslate(modelFrame, &negCentre, rwCOMBINEPRECONCAT);
    RwFrameUpdateObjects(modelFrame);

    RwFrame *camFrame = RwCameraGetFrame(e->camera);
    RwMatrix *cm = RwFrameGetMatrix(camFrame);
    cm->right.x = -1.0f; cm->right.y = 0.0f; cm->right.z = 0.0f;
    cm->up.x = 0.0f; cm->up.y = 0.0f; cm->up.z = 1.0f;
    cm->at.x = 0.0f; cm->at.y = -1.0f; cm->at.z = 0.0f;
    cm->pos.x = 0.0f; cm->pos.y = dist; cm->pos.z = 0.0f;
    RwMatrixUpdate(cm);
    RwFrameUpdateObjects(camFrame);
    RwV2d viewWindow;
    viewWindow.x = tanHalfFov * aspect;
    viewWindow.y = tanHalfFov;
    RwCameraSetViewWindow(e->camera, &viewWindow);
    RwCameraSetNearClipPlane(e->camera, dist * 0.01f + 0.01f);
    RwCameraSetFarClipPlane(e->camera, dist + radius * 4.0f + 10.0f);
    RwCameraSetProjection(e->camera, rwPERSPECTIVE);

    // The clone's atomics carry the game's visibility callbacks, which expect
    // a live entity; render with the default callback like the shadow pass.
    TdAtomicList list;
    list.count = 0;
    list.hideVehicleParts = 0;
    if (e->isClump)
        RpClumpForAllAtomics((RpClump *)e->instance, TdCollectAtomicCB, &list);
    else
        TdCollectAtomicCB((RpAtomic *)e->instance, &list);
    for (int i = 0; i < list.count; i++)
        RpAtomicSetRenderCallBack(list.atomics[i], AtomicDefaultRenderCallBack);

    int vehicleColours = e->isClump && mi->GetModelType() == MI_TYPE_VEHICLE;
    if (vehicleColours) {
        CVehicleModelInfo *vmi = (CVehicleModelInfo *)mi;
        uint8 col1, col2, col3, col4;
        if (e->color1 < 0 || e->color2 < 0) {
            // -1: the model's own colour choice, as the PC preview does.
            vmi->ChooseVehicleColour(col1, col2, col3, col4, 0);
            if (e->color1 >= 0) col1 = (uint8)e->color1;
            if (e->color2 >= 0) col2 = (uint8)e->color2;
        } else {
            col1 = col3 = (uint8)e->color1;
            col2 = col4 = (uint8)e->color2;
        }
        vmi->SetVehicleColour(col1, col2, col3, col4);
        CVehicleModelInfo::SetEditableMaterials((RpClump *)e->instance);
    }

    if (e->isClump)
        RpWorldAddClump(s_tdPreviewWorld, (RpClump *)e->instance);
    else
        RpWorldAddAtomic(s_tdPreviewWorld, (RpAtomic *)e->instance);

    RwRGBA bg;
    bg.red = (RwUInt8)(e->bgColor >> 24);
    bg.green = (RwUInt8)(e->bgColor >> 16);
    bg.blue = (RwUInt8)(e->bgColor >> 8);
    bg.alpha = (RwUInt8)(e->bgColor & 0xFFu);
    RwCameraClear(e->camera, &bg, rwCAMERACLEARIMAGE | rwCAMERACLEARZ);
    if (RwCameraBeginUpdate(e->camera)) {
        DefinedState();
        RwRenderStateSet(rwRENDERSTATEFOGENABLE, (void *)FALSE);
        RwRenderStateSet(rwRENDERSTATEZTESTENABLE, (void *)TRUE);
        RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, (void *)TRUE);
        RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, (void *)TRUE);
        RwRenderStateSet(rwRENDERSTATESRCBLEND, (void *)rwBLENDSRCALPHA);
        RwRenderStateSet(rwRENDERSTATEDESTBLEND, (void *)rwBLENDINVSRCALPHA);
        RwRenderStateSet(rwRENDERSTATECULLMODE, (void *)rwCULLMODECULLBACK);
        if (e->isClump)
            RpClumpRender((RpClump *)e->instance);
        else
            RpAtomicRender((RpAtomic *)e->instance);
        RwCameraEndUpdate(e->camera);
    }

    if (e->isClump)
        RpWorldRemoveClump(s_tdPreviewWorld, (RpClump *)e->instance);
    else
        RpWorldRemoveAtomic(s_tdPreviewWorld, (RpAtomic *)e->instance);
    if (vehicleColours)
        CVehicleModelInfo::ResetEditableMaterials((RpClump *)e->instance);
    for (int i = 0; i < list.count; i++)
        RpAtomicSetRenderCallBack(list.atomics[i], list.callbacks[i]);
    DefinedState();
    return 1;
}

// Resolve one font 5 textdraw: request/stream the model, render when ready.
// didWork is set when a preview was actually rendered.
static void SyncTdPreview(const SampDlTextDraw &td, int *didWork)
{
    TdPreviewEntry *entry = NULL;
    TdPreviewEntry *lru = NULL;
    for (int i = 0; i < SAMP_TD_PREVIEW_CACHE; i++) {
        TdPreviewEntry *e = &s_tdPreviews[i];
        if (e->state != TD_PREVIEW_EMPTY && e->tdId == td.id) {
            entry = e;
            break;
        }
        if (!lru || e->lastUse < lru->lastUse)
            lru = e;
    }
    if (!entry) {
        entry = lru;
        TdPreviewFreeTexture(entry);
        TdPreviewFreeInstance(entry);
        entry->state = TD_PREVIEW_WAITING;
        entry->tdId = td.id;
        entry->serverModel = td.modelId - 1; // force the params update below
        entry->lastRequest = 0;
    }
    entry->lastUse = s_tdFrame;

    if (entry->state == TD_PREVIEW_READY && TdPreviewParamsMatch(entry, td))
        return;
    if (entry->state == TD_PREVIEW_FAILED && TdPreviewParamsMatch(entry, td))
        return;

    int tw, th;
    TdPreviewTexSize(td, &tw, &th);
    entry->serverModel = td.modelId;
    entry->rot[0] = td.modelRot[0];
    entry->rot[1] = td.modelRot[1];
    entry->rot[2] = td.modelRot[2];
    entry->zoom = td.modelZoom > 0.0f ? td.modelZoom : 1.0f;
    entry->color1 = td.modelColor1;
    entry->color2 = td.modelColor2;
    entry->bgColor = td.bgColor;
    entry->texW = tw;
    entry->texH = th;

    // Custom 0.3.DL models resolve through their dynamic slot; stock models
    // stream in on request. A custom model that has not downloaded yet keeps
    // the entry waiting instead of failing it.
    int gtaModel;
    if (td.modelId <= -1000 || td.modelId > 20000) {
        gtaModel = FindCustomGtaModel(td.modelId);
        if (gtaModel < 0) {
            entry->state = TD_PREVIEW_WAITING;
            return;
        }
    } else if (td.modelId >= 0 && td.modelId < NUM_STOCK_MODEL_INFOS) {
        gtaModel = td.modelId;
    } else {
        entry->state = TD_PREVIEW_FAILED;
        fprintf(stderr, "samp-td: preview td %d: bad model %d\n", td.id, td.modelId);
        return;
    }
    entry->gtaModel = gtaModel;
    CBaseModelInfo *mi = CModelInfo::GetModelInfo(gtaModel);
    if (!mi) {
        entry->state = TD_PREVIEW_FAILED;
        fprintf(stderr, "samp-td: preview td %d: no model info for %d\n", td.id, td.modelId);
        return;
    }
    if (!mi->GetRwObject()) {
        entry->state = TD_PREVIEW_WAITING;
        if (gtaModel < NUM_STOCK_MODEL_INFOS &&
            (entry->lastRequest == 0 || s_tdFrame - entry->lastRequest > 60)) {
            entry->lastRequest = s_tdFrame;
            CStreaming::RequestModel(gtaModel, STRFLAG_FORCE_LOAD);
        }
        return;
    }
    if (RenderTdPreview(entry, mi)) {
        entry->state = TD_PREVIEW_READY;
        if (didWork)
            *didWork = 1;
        fprintf(stderr, "samp-td: preview td %d model %d ready (%dx%d)\n",
                td.id, td.modelId, entry->texW, entry->texH);
    } else {
        entry->state = TD_PREVIEW_FAILED;
        fprintf(stderr, "samp-td: preview td %d model %d: render failed\n", td.id, td.modelId);
    }
}

static TdPreviewEntry *FindTdPreview(const SampDlTextDraw &td)
{
    for (int i = 0; i < SAMP_TD_PREVIEW_CACHE; i++) {
        TdPreviewEntry *e = &s_tdPreviews[i];
        if (e->state == TD_PREVIEW_READY && e->tdId == td.id &&
            TdPreviewParamsMatch(e, td))
            return e;
    }
    return NULL;
}

// Load/render whatever font 4/5 textdraws need, a few per tick so a screen
// full of new sprites or previews does not hitch one frame.
static void SyncTextDrawNative(SampDlTextDraw *tds, int count)
{
    s_tdFrame++;
    int budget = 8;
    for (int i = 0; i < count; i++) {
        if (tds[i].style == 4) {
            if (!FindTdSpriteAny(tds[i].text) && budget <= 0)
                continue; // first loads are budgeted; cached sprites are free
            int didWork = 0;
            ResolveTdSprite(tds[i].text, &didWork);
            if (didWork)
                budget--;
        } else if (tds[i].style == 5) {
            if (!FindTdPreview(tds[i]) && budget <= 0)
                continue; // renders are budgeted; ready previews are free
            int didWork = 0;
            SyncTdPreview(tds[i], &didWork);
            if (didWork)
                budget--;
        }
    }
}

static int TdNativeReady(const SampDlTextDraw &td)
{
    if (td.style == 4)
        return FindTdSprite(td.text) != NULL;
    if (td.style == 5)
        return FindTdPreview(td) != NULL;
    return 0;
}

// Drawn from Render2dStuff (Main.cpp), above the HUD, under the fade/menu.
extern "C" void PortSampDraw2D(void)
{
    if (!s_sampEnabled || s_tdSnapshotCount <= 0)
        return;
    float sw = (float)RsGlobal.screenWidth;
    float sh = (float)RsGlobal.screenHeight;
    if (sw <= 0.0f || sh <= 0.0f)
        return;
    RwRenderStateSet(rwRENDERSTATEZTESTENABLE, (void *)FALSE);
    RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, (void *)FALSE);
    RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, (void *)TRUE);
    RwRenderStateSet(rwRENDERSTATESRCBLEND, (void *)rwBLENDSRCALPHA);
    RwRenderStateSet(rwRENDERSTATEDESTBLEND, (void *)rwBLENDINVSRCALPHA);
    RwRenderStateSet(rwRENDERSTATEFOGENABLE, (void *)FALSE);
    RwRenderStateSet(rwRENDERSTATECULLMODE, (void *)rwCULLMODECULLNONE);
    for (int i = 0; i < s_tdSnapshotCount; i++) {
        const SampDlTextDraw &td = s_tdSnapshot[i];
        float x, y, w, h;
        if (td.style == 4) {
            TdSpriteEntry *e = FindTdSprite(td.text);
            if (!e || !TdRectPx(td, sw, sh, &x, &y, &w, &h))
                continue;
            e->sprite.Draw(CRect(x, y, x + w, y + h), TdColour(td.letterColor));
        } else if (td.style == 5) {
            TdPreviewEntry *e = FindTdPreview(td);
            if (!e || !TdRectPx(td, sw, sh, &x, &y, &w, &h))
                continue;
            // The render target already carries the background colour.
            e->sprite.Draw(CRect(x, y, x + w, y + h), CRGBA(255, 255, 255, 255));
        }
    }
    RwRenderStateSet(rwRENDERSTATETEXTURERASTER, (void *)NULL);
}

static void UpdateUiBuffers(const SampDlState &st)
{
    char hud[512];
    if (st.ping > 0)
        snprintf(hud, sizeof(hud), "SA-MP 0.3.DL | %s | %dms | %d online",
                 st.statusText, st.ping, st.playerCount > 0 ? st.playerCount : 1);
    else
        snprintf(hud, sizeof(hud), "SA-MP 0.3.DL | %s", st.statusText);

    char chat[8192];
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

    SampDlTextDraw *tds = s_tdSnapshot;
    int tdCount = 0;
    SampDlPollTextDraws(tds, SAMP_DL_MAX_TEXTDRAWS, &tdCount);
    s_tdSnapshotCount = tdCount;
    SyncTextDrawNative(tds, tdCount);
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
        // Trailing fields: nativeReady (font 4/5 drawn natively, Java skips
        // its fallback), background colour (font 5 backdrop), letter alpha.
        unsigned int bgRgb = (tds[i].bgColor >> 8) & 0xFFFFFFu;
        unsigned int bgAlpha = tds[i].bgColor & 0xFFu;
        unsigned int letterAlpha = tds[i].letterColor & 0xFFu;
        tn += snprintf(tdBuf + tn, sizeof(tdBuf) - tn,
                       "%.2f\t%.2f\t%06X\t%.2f\t%s\t%d\t%d\t%.2f\t%.2f\t%06X\t%u\t%d\t%d\t%d\t%d\t%06X\t%u\t%u\n",
                       tds[i].x / 640.0f, tds[i].y / 480.0f, rgb, tds[i].letterH, single,
                       (int)tds[i].style, (int)tds[i].flags,
                       tds[i].lineWidth / 640.0f, tds[i].lineHeight / 480.0f,
                       boxRgb, boxAlpha, tds[i].id, (int)tds[i].selectable, tds[i].modelId,
                       TdNativeReady(tds[i]), bgRgb, bgAlpha, letterAlpha);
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
    InitSlotIndexes();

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

static uint16_t ReadPadKeys(uint16_t *lr, uint16_t *ud)
{
    CPad *pad = CPad::GetPad(0);
    *lr = (uint16_t)(pad ? pad->NewState.LeftStickX : 0);
    *ud = (uint16_t)(pad ? pad->NewState.LeftStickY : 0);
    uint16_t keys = 0;
    if (pad) {
        if (pad->NewState.ButtonSquare) keys |= 32;
        if (pad->NewState.ButtonTriangle) keys |= 16;
        if (pad->NewState.ButtonCross) keys |= 8;
        if (pad->NewState.ButtonCircle) keys |= 4;
        if (pad->NewState.RightShoulder1) keys |= 128;
        if (pad->NewState.ShockButtonL) keys |= 2;
    }
    return keys;
}

static int MapPedToPlayerId(CPed *ped)
{
    if (!ped) return -1;
    for (int i = 0; i < SAMP_DL_MAX_REMOTE_PLAYERS; i++)
        if (s_remotePeds[i].used && s_remotePeds[i].ped == ped)
            return s_remotePeds[i].playerId;
    return -1;
}

static int MapEntityToPlayerId(CEntity *ent)
{
    if (!ent) return -1;
    if (ent->GetIsTypePed())
        return MapPedToPlayerId((CPed *)ent);
    if (ent->GetIsTypeVehicle()) {
        int vid = FindServerVehicleId((CVehicle *)ent);
        RemoteVehSlot *slot = FindVehSlot(vid);
        return slot ? slot->driverId : -1;
    }
    return -1;
}

static int BodyPartFromPiece(int piece, float offsetX)
{
    // ePedPieceTypes -> SA-MP body part ids
    switch (piece) {
    case PED_SPHERE_HEAD:
    case PED_COL_SPHERE_HEAD: return 9;
    case PED_SPHERE_UPPERARM_L: return 5;
    case PED_SPHERE_UPPERARM_R: return 6;
    case PED_SPHERE_LEG_L: return 7;
    case PED_SPHERE_LEG_R: return 8;
    case PED_COL_SPHERE_LEG: return offsetX < 0.0f ? 7 : 8;
    case PED_COL_SPHERE_MID: return 4;
    case PED_SPHERE_MIDSECTION: return 4;
    case PED_SPHERE_CHEST:
    default: return 3;
    }
}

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
    s_localInterior = st.interior;
    s_localVirtualWorld = st.virtualWorld;
    if (st.applyGravity) {
        float g = st.setGravity;
        if (g < -0.1f) g = -0.1f;
        if (g > 1.0f) g = 1.0f;
        s_serverGravity = g;
    }
    if (st.applyCamAttach)
        s_camAttachObjectId = st.camAttachObjectId;
    // Interior-change wire: report server-set interiors and local entry/exit
    // transitions alike, once per change, like the PC client.
    if (st.connState == SAMP_STATE_SPAWNED && !st.spectating &&
        CGame::currArea != s_lastReportedInterior) {
        s_lastReportedInterior = CGame::currArea;
        s_localInterior = CGame::currArea;
        ped->SetAreaCode((uint8)CGame::currArea);
        SampDlSendInteriorChange(CGame::currArea);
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
        s_camAttachObjectId = -1;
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
    if (st.spectating && st.spectateTargetId >= 0) {
        CVector tp(0.0f, 0.0f, 0.0f);
        float theading = 0.0f;
        int haveTarget = 0;
        if (st.spectateIsVehicle) {
            RemoteVehSlot *slot = FindVehSlot(st.spectateTargetId);
            if (slot) { tp = slot->curPos; theading = slot->curHeading; haveTarget = 1; }
        } else {
            RemotePedSlot *slot = FindPedSlot(st.spectateTargetId);
            if (slot) { tp = slot->curPos; theading = slot->curHeading; haveTarget = 1; }
        }
        if (haveTarget) {
            // SPECTATE_MODE_NORMAL=1 follows behind, FIXED=2 keeps the
            // camera where it was and only tracks, SIDE=3 offsets sideways.
            int key = st.spectateTargetId * 8 + st.spectateMode * 2 + st.spectateIsVehicle;
            float fx = -sinf(theading), fy = cosf(theading);
            if (st.spectateMode == 2) {
                if (key != s_lastSpectateKey)
                    s_scriptCamPos = CVector(tp.x - fx * 8.0f, tp.y - fy * 8.0f, tp.z + 3.0f);
            } else if (st.spectateMode == 3) {
                s_scriptCamPos = CVector(tp.x + fy * 7.0f, tp.y - fx * 7.0f, tp.z + 2.0f);
            } else {
                s_scriptCamPos = CVector(tp.x - fx * 6.0f, tp.y - fy * 6.0f, tp.z + 3.0f);
            }
            s_lastSpectateKey = key;
            s_scriptCamLook = CVector(tp.x, tp.y, tp.z + 0.5f);
            s_scriptCamActive = 1;
            s_scriptCamDirty = 1;
        }
    } else {
        s_lastSpectateKey = -1;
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

    // Server gravity: the engine hardcodes 0.008 in ApplyGravity, so cancel
    // the difference each frame on the local ped / driven vehicle. Net
    // acceleration becomes the server value (0 = weightless jumps, moon
    // gravity = slow falls). Suspension/buoyancy keep stock constants.
    if (st.connState == SAMP_STATE_SPAWNED && !st.spectating &&
        s_serverGravity != 0.008f) {
        float delta = (0.008f - s_serverGravity) * CTimer::GetTimeStep();
        if (ped->m_pMyVehicle && ped->m_pMyVehicle->pDriver == ped)
            ped->m_pMyVehicle->m_vecMoveSpeed.z += delta;
        else if (!ped->m_pMyVehicle)
            ped->m_vecMoveSpeed.z += delta;
    }

    // AttachCameraToObject: camera sits on the object and keeps its current
    // look direction as the object moves (PC behaviour).
    if (s_camAttachObjectId >= 0) {
        ServerObjSlot *slot = FindObjSlot(s_camAttachObjectId);
        if (slot) {
            CVector op = (slot->obj && CPools::GetObjectPool().IsValidPtr(slot->obj))
                             ? slot->obj->GetPosition() : slot->serverPos;
            CVector lookDir = s_scriptCamLook - s_scriptCamPos;
            float len = lookDir.Magnitude();
            if (len < 0.01f) {
                float rz = slot->curRotDeg.z * (SAMP_PI / 180.0f);
                lookDir = CVector(-sinf(rz), cosf(rz), 0.0f);
                len = 1.0f;
            }
            s_scriptCamPos = op;
            s_scriptCamLook = op + lookDir * (10.0f / len);
            s_scriptCamActive = 1;
            s_scriptCamDirty = 0;
            CVector ld = s_scriptCamPos - s_scriptCamLoadedPos;
            if (ld.x * ld.x + ld.y * ld.y + ld.z * ld.z > 225.0f) {
                s_scriptCamLoadedPos = s_scriptCamPos;
                CStreaming::LoadScene(s_scriptCamPos);
                CStreaming::LoadSceneCollision(s_scriptCamPos);
            }
            TheCamera.SetCamPositionForFixedMode(s_scriptCamPos, CVector(0.0f, 0.0f, 0.0f));
            TheCamera.TakeControlNoEntity(s_scriptCamLook, CCamera::TRANS_JUMP_CUT, SCRIPT_CAM_CONTROL);
        }
    }

    unsigned int now = CTimer::GetTimeInMilliseconds();
    if ((st.connState == SAMP_STATE_SPAWNED || st.spectating) && now - s_lastSyncMs >= 40) {
        s_lastSyncMs = now;
        if (st.spectating) {
            // Spectating sync replaces on-foot/in-car sync entirely.
            uint16_t lr = 0, ud = 0;
            uint16_t keys = ReadPadKeys(&lr, &ud);
            CVector cp = TheCamera.GetPosition();
            float cpos[3] = {cp.x, cp.y, cp.z};
            SampDlSendSpectatingSync(cpos, lr, ud, keys);
        } else {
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

        // Death notification (OnPlayerDeath) once per life, with the real
        // killer/reason: a recent inbound bullet hit on us wins, then the
        // engine's last-damage inflictor/weapon (fall, drowning, explosion,
        // vehicle), then unknown suicide.
        float localHp = ped->GetHealth();
        int bulletRecent = (st.lastBulletKillerId >= 0 && st.lastBulletMs < 3000) ? 1 : 0;
        int engineRecent = (ped->LastDamagedWeaponType >= 0 &&
                            now - ped->LastDamagedTime < 5000) ? 1 : 0;
        if (!s_localDeadSent && (localHp <= 0.0f || ped->GetPedState() == PED_DEAD ||
                                 ped->GetPedState() == PED_DIE)) {
            s_localDeadSent = 1;
            int reason = 255, killer = -1;
            if (bulletRecent) {
                reason = st.lastBulletWeapon;
                killer = st.lastBulletKillerId;
            } else if (engineRecent) {
                int wt = ped->LastDamagedWeaponType;
                killer = MapEntityToPlayerId(ped->pLastDamageEntity);
                if (wt == WEAPONTYPE_RAMMEDBYCAR || wt == WEAPONTYPE_RUNOVERBYCAR)
                    reason = 49; // SA-MP vehicle death
                else if (wt == WEAPONTYPE_EXPLOSION)
                    reason = 51;
                else if (wt == WEAPONTYPE_DROWNING)
                    reason = 53;
                else if (wt == WEAPONTYPE_FALL)
                    reason = 54;
                else if (wt >= 0 && wt < 47)
                    reason = wt;
                else
                    killer = -1;
            }
            SampDlSendDeath(reason, killer);
        }
        // Take-damage report when local health drops, issuer from the same
        // sources; nearest armed remote only as a last resort.
        if (!s_localDeadSent && localHp > 0.0f && localHp < s_lastLocalHealth - 0.5f) {
            int issuer = -1, issuerWep = 0, bodyPart = 3;
            if (bulletRecent) {
                issuer = st.lastBulletKillerId;
                issuerWep = st.lastBulletWeapon;
                bodyPart = st.lastBulletBodyPart;
            } else if (engineRecent) {
                issuer = MapEntityToPlayerId(ped->pLastDamageEntity);
                int wt = ped->LastDamagedWeaponType;
                issuerWep = (wt >= 0 && wt < 47) ? wt :
                            (wt == WEAPONTYPE_EXPLOSION ? 51 :
                             wt == WEAPONTYPE_FALL ? 54 :
                             wt == WEAPONTYPE_DROWNING ? 53 : 49);
            } else {
                float bestSq = 120.0f * 120.0f;
                CVector lp = ped->GetPosition();
                for (int i = 0; i < SAMP_DL_MAX_REMOTE_PLAYERS; i++) {
                    if (!s_remotePeds[i].used || !s_remotePeds[i].ped || s_remotePeds[i].weapon <= 0)
                        continue;
                    float dx = s_remotePeds[i].curPos.x - lp.x;
                    float dy = s_remotePeds[i].curPos.y - lp.y;
                    float dsq = dx * dx + dy * dy;
                    if (dsq < bestSq) { bestSq = dsq; issuer = s_remotePeds[i].playerId; issuerWep = s_remotePeds[i].weapon; }
                }
            }
            SampDlSendGiveTakeDamage(1, issuer < 0 ? 0xFFFF : issuer,
                                     s_lastLocalHealth - localHp, issuerWep, bodyPart);
        }
        if (localHp > 0.0f) s_lastLocalHealth = localHp;

        // Aim + bullet sync while armed on foot, from the real camera:
        // SA-MP camMode mapped from the engine cam, zoom from FOV, weapon
        // state from the weapon, aspect from the screen size.
        if (!myVeh && wep > 0) {
            CVector camFront = TheCamera.GetMatrix().GetForward();
            CVector camPos = TheCamera.GetPosition();
            float front[3] = {camFront.x, camFront.y, camFront.z};
            float cpos[3] = {camPos.x, camPos.y, camPos.z};
            int ammo = ped->GetWeapon() ? ped->GetWeapon()->GetWeaponAmmoTotal() : 0;
            int wepState = ammo > 1 ? 2 : (ammo == 1 ? 1 : 0);
            if (ped->GetWeapon() && ped->GetWeapon()->GetWeaponState() == WEAPONSTATE_RELOADING)
                wepState = 3;
            int camMode = 4;
            switch (TheCamera.Cams[TheCamera.ActiveCam].Mode) {
            case CCam::MODE_SNIPER:
            case CCam::MODE_SNIPER_RUNABOUT: camMode = 7; break;
            case CCam::MODE_ROCKETLAUNCHER:
            case CCam::MODE_ROCKETLAUNCHER_RUNABOUT:
            case CCam::MODE_ROCKETLAUNCHER_HS:
            case CCam::MODE_ROCKETLAUNCHER_RUNABOUT_HS: camMode = 8; break;
            case CCam::MODE_FIXED:
            case CCam::MODE_SPECIAL_FIXED_FOR_SYPHON: camMode = 15; break;
            case CCam::MODE_BEHINDCAR:
            case CCam::MODE_AIMWEAPON_FROMCAR: camMode = 18; break;
            case CCam::MODE_BEHINDBOAT: camMode = 22; break;
            default: camMode = 4; break;
            }
            float fov = TheCamera.FindCamFOV();
            int zoom6 = (int)((70.0f - fov) * 63.0f / 65.0f);
            if (zoom6 < 0) zoom6 = 0;
            if (zoom6 > 63) zoom6 = 63;
            float aspect = (RsGlobal.screenHeight > 0)
                               ? (float)RsGlobal.screenWidth / (float)RsGlobal.screenHeight
                               : 1.777f;
            int aspectByte = (int)(aspect * 127.5f);
            if (aspectByte < 0) aspectByte = 0;
            if (aspectByte > 255) aspectByte = 255;
            SampDlSendAimSync(camMode, front, cpos, camFront.z,
                              (wepState << 6) | zoom6, aspectByte);
            if (s_lastLocalWeapon == wep && s_lastLocalAmmo > ammo && ammo >= 0) {
                // Real hit test along the camera ray: player / vehicle /
                // object / world, with the collision piece as body part.
                CVector org = ped->GetPosition();
                org.z += 0.7f;
                float range = 120.0f;
                CWeaponInfo *winfo = CWeaponInfo::GetWeaponInfo((eWeaponType)wep, WEAPONSKILL_STD);
                if (winfo && winfo->GetWeaponRange() > 1.0f)
                    range = winfo->GetWeaponRange();
                if (range < 30.0f) range = 30.0f;
                if (range > 300.0f) range = 300.0f;
                CVector rayStart = org + camFront * 1.0f;
                CVector rayEnd = camPos + camFront * range;
                CColPoint colPoint;
                CEntity *hitEnt = NULL;
                int hitType = 0, hitId = -1, bodyPart = 3;
                CVector hit = rayEnd;
                CVector offset(0.0f, 0.0f, 0.0f);
                if (CWorld::ProcessLineOfSight(rayStart, rayEnd, colPoint, hitEnt,
                                               true, true, true, true, true,
                                               false, false, false) && hitEnt) {
                    hit = colPoint.GetPosition();
                    if (hitEnt->GetIsTypePed() && hitEnt != (CEntity *)ped) {
                        int pid = MapPedToPlayerId((CPed *)hitEnt);
                        if (pid >= 0) {
                            hitType = 1;
                            hitId = pid;
                            offset = hit - hitEnt->GetPosition();
                            bodyPart = BodyPartFromPiece(colPoint.GetPieceTypeB(), offset.x);
                        }
                    } else if (hitEnt->GetIsTypeVehicle()) {
                        int vid = FindServerVehicleId((CVehicle *)hitEnt);
                        if (vid >= 0) {
                            hitType = 2;
                            hitId = vid;
                            offset = hit - hitEnt->GetPosition();
                        }
                    } else if (hitEnt->GetIsTypeObject()) {
                        for (int i = 0; i < SAMP_DL_MAX_OBJECTS; i++) {
                            if (s_objects[i].used && s_objects[i].obj == (CObject *)hitEnt) {
                                hitType = 3;
                                hitId = s_objects[i].objectId;
                                offset = hit - hitEnt->GetPosition();
                                break;
                            }
                        }
                    }
                }
                float o[3] = {org.x, org.y, org.z};
                float h[3] = {hit.x, hit.y, hit.z};
                float off[3] = {offset.x, offset.y, offset.z};
                SampDlSendBulletSync(hitType, hitId, o, h, off, wep);
                if (hitType == 1) {
                    float dmg = winfo ? (float)winfo->GetWeaponDamage() : 10.0f;
                    if (dmg <= 0.0f) dmg = 10.0f;
                    SampDlSendGiveTakeDamage(0, hitId, dmg, wep, bodyPart);
                }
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
            uint16_t lr = 0, ud = 0;
            uint16_t keys = ReadPadKeys(&lr, &ud);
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
