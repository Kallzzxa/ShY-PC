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

static void RemoveRemotePed(RemotePedSlot &slot)
{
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
            CWorld::Add(veh);
            slot->veh = veh;
            slot->model = rv.model;
            slot->curPos = slot->targetPos;
            slot->curHeading = slot->targetHeading;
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
            slot->veh->m_nHealth = rv.health > 0.0f ? rv.health : 1000.0f;
            slot->veh->UpdateRwMatrix();
            slot->veh->UpdateRwFrame();
        }
    }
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
        ForceAnimation(slot->ped, slot->ped->m_motionAnimGroup, animId, rate);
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
    if (st.applySpecialAction) {
        ped->m_nPedFlags.bIsDucking = (st.specialAction == 1);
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
            int spAction = ped->m_nPedFlags.bIsDucking ? 1 : 0;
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
