// Bridges the standalone SA-MP 0.3.DL-R1 network module (samp_dl.cpp) into ShY-PC's
// C++98 game objects (CPlayerPed, CCamera, CClock, CWeather, CStreaming, CPopulation, CCarCtrl).
#include "samp_bridge.h"
#include "samp_archive.h"
#include "samp_dl.h"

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
#include "Peds/Ped.h"
#include "Peds/PedIntelligence.h"
#include "Peds/PedType.h"
#include "Peds/PlayerPed.h"
#include "Peds/copped.h"
#include "Peds/population.h"
#include "Renderer/Streaming.h"
#include "Renderer/draw.h"
#include "Renderer/weather.h"
#include "Vehicles/Vehicle.h"
#include "Weapons/Weapon.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int s_sampEnabled = 0;
static int s_sampStarted = 0;
static int s_sentAutoSpawn = 0;
static int s_clearedInitFade = 0;
static int s_pendingLocalSkin = -1;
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

// Streamed remote player entities (indexed by slot)
struct RemotePedSlot {
    int used;
    int playerId;
    int skin;
    int requestedSkin;
    CPed *ped;
};
static RemotePedSlot s_remotePeds[SAMP_DL_MAX_REMOTE_PLAYERS];

// Streamed remote vehicle entities
struct RemoteVehSlot {
    int used;
    int vehicleId;
    int model;
    int requested;
    CVehicle *veh;
};
static RemoteVehSlot s_remoteVehs[SAMP_DL_MAX_REMOTE_VEHICLES];

static void RemoveRemotePed(RemotePedSlot &slot)
{
    if (slot.ped && CPools::GetPedPool().IsValidPtr(slot.ped)) {
        CWorld::Remove(slot.ped);
        delete slot.ped;
    }
    slot.ped = NULL;
    slot.used = 0;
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
    slot.veh = NULL;
    slot.used = 0;
    slot.vehicleId = -1;
    slot.model = 0;
    slot.requested = 0;
}

static RemotePedSlot *FindOrAllocPedSlot(int playerId)
{
    for (int i = 0; i < SAMP_DL_MAX_REMOTE_PLAYERS; i++) {
        if (s_remotePeds[i].used && s_remotePeds[i].playerId == playerId)
            return &s_remotePeds[i];
    }
    for (int i = 0; i < SAMP_DL_MAX_REMOTE_PLAYERS; i++) {
        if (!s_remotePeds[i].used) {
            s_remotePeds[i].used = 1;
            s_remotePeds[i].playerId = playerId;
            s_remotePeds[i].skin = -1;
            s_remotePeds[i].requestedSkin = -1;
            s_remotePeds[i].ped = NULL;
            return &s_remotePeds[i];
        }
    }
    return NULL;
}

static RemoteVehSlot *FindOrAllocVehSlot(int vehicleId)
{
    for (int i = 0; i < SAMP_DL_MAX_REMOTE_VEHICLES; i++) {
        if (s_remoteVehs[i].used && s_remoteVehs[i].vehicleId == vehicleId)
            return &s_remoteVehs[i];
    }
    for (int i = 0; i < SAMP_DL_MAX_REMOTE_VEHICLES; i++) {
        if (!s_remoteVehs[i].used) {
            s_remoteVehs[i].used = 1;
            s_remoteVehs[i].vehicleId = vehicleId;
            s_remoteVehs[i].model = 0;
            s_remoteVehs[i].requested = 0;
            s_remoteVehs[i].veh = NULL;
            return &s_remoteVehs[i];
        }
    }
    return NULL;
}

static void SyncRemotePlayers()
{
    SampDlRemotePlayer list[SAMP_DL_MAX_REMOTE_PLAYERS];
    int count = 0;
    SampDlPollRemotePlayers(list, SAMP_DL_MAX_REMOTE_PLAYERS, &count);

    // Mark stale slots not present in list
    for (int i = 0; i < SAMP_DL_MAX_REMOTE_PLAYERS; i++) {
        if (!s_remotePeds[i].used)
            continue;
        int stillHere = 0;
        for (int j = 0; j < count; j++) {
            if (list[j].playerId == s_remotePeds[i].playerId) {
                stillHere = 1;
                break;
            }
        }
        if (!stillHere)
            RemoveRemotePed(s_remotePeds[i]);
    }

    for (int j = 0; j < count; j++) {
        const SampDlRemotePlayer &rp = list[j];
        RemotePedSlot *slot = FindOrAllocPedSlot(rp.playerId);
        if (!slot)
            continue;

        if (slot->ped && !CPools::GetPedPool().IsValidPtr(slot->ped)) {
            slot->ped = NULL;
            slot->skin = -1;
        }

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
            if (!mi || !mi->GetRwObject())
                continue;

            CPed *ped = CPopulation::AddPed(PEDTYPE_CIVMALE, (uint32)spawnModel,
                                            CVector(rp.pos[0], rp.pos[1], rp.pos[2]), false);
            if (!ped)
                continue;
            ped->SetCharCreatedBy(MISSION_CHAR);
            ped->GetPedIntelligence()->SetPedDecisionMakerType(CDecisionMakerTypes::PLAYER_DECISION_MAKER);
            ped->m_nPhysicalFlags.bNotDamagedByCollisions = true;
            slot->ped = ped;
            slot->skin = spawnModel;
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

        if (slot->ped && rp.dirtyPos) {
            CWorld::Remove(slot->ped);
            slot->ped->SetPosition(CVector(rp.pos[0], rp.pos[1], rp.pos[2]));
            slot->ped->SetHeading(rp.headingRad);
            CWorld::Add(slot->ped);
            slot->ped->m_fCurrentHeading = rp.headingRad;
            slot->ped->m_fDesiredHeading = rp.headingRad;
            slot->ped->m_vecMoveSpeed = CVector(rp.vel[0], rp.vel[1], rp.vel[2]);
            slot->ped->m_nHealth = (float)rp.health;
            slot->ped->m_nArmour = (float)rp.armour;
        }
    }
}

static void SyncRemoteVehicles()
{
    SampDlRemoteVehicle list[SAMP_DL_MAX_REMOTE_VEHICLES];
    int count = 0;
    SampDlPollRemoteVehicles(list, SAMP_DL_MAX_REMOTE_VEHICLES, &count);

    for (int i = 0; i < SAMP_DL_MAX_REMOTE_VEHICLES; i++) {
        if (!s_remoteVehs[i].used)
            continue;
        int stillHere = 0;
        for (int j = 0; j < count; j++) {
            if (list[j].vehicleId == s_remoteVehs[i].vehicleId) {
                stillHere = 1;
                break;
            }
        }
        if (!stillHere)
            RemoveRemoteVeh(s_remoteVehs[i]);
    }

    for (int j = 0; j < count; j++) {
        const SampDlRemoteVehicle &rv = list[j];
        if (rv.model < 400 || rv.model > 611)
            continue;
        RemoteVehSlot *slot = FindOrAllocVehSlot(rv.vehicleId);
        if (!slot)
            continue;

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
            if (CModelInfo::IsVehicleModelType(rv.model) < 0)
                continue;
            CVehicle *veh = CCarCtrl::GetNewVehicleDependingOnCarModel((int32)rv.model, MISSION_VEHICLE);
            if (!veh)
                continue;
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

static int FindServerVehicleId(CVehicle *veh)
{
    if (!veh)
        return -1;
    for (int i = 0; i < SAMP_DL_MAX_REMOTE_VEHICLES; i++) {
        if (s_remoteVehs[i].used && s_remoteVehs[i].veh == veh)
            return s_remoteVehs[i].vehicleId;
    }
    return -1;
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
    int cn = 0;
    chat[0] = '\0';
    for (int i = 0; i < st.chatCount && cn < (int)sizeof(chat) - 16; i++) {
        unsigned int rgb = (st.chatColors[i] >> 8) & 0xFFFFFFu;
        cn += snprintf(chat + cn, sizeof(chat) - cn, "%06X\t%s\n", rgb, st.chatLines[i]);
    }

    SampDlDialog dlg;
    int dlgActive = SampDlPollDialog(&dlg);
    char dlgBuf[5120];
    if (dlgActive) {
        snprintf(dlgBuf, sizeof(dlgBuf), "%d\n%d\n%d\n%s\n%s\n%s\n%s",
                 dlg.seq, dlg.dialogId, dlg.style, dlg.caption, dlg.button1, dlg.button2, dlg.info);
    } else {
        dlgBuf[0] = '\0';
    }

    SampDlScoreEntry scores[SAMP_DL_MAX_SCOREBOARD_PLAYERS];
    int scoreCount = 0;
    SampDlPollScoreboard(scores, SAMP_DL_MAX_SCOREBOARD_PLAYERS, &scoreCount);
    char scoreBuf[4096];
    int sn = 0;
    scoreBuf[0] = '\0';
    for (int i = 0; i < scoreCount && sn < (int)sizeof(scoreBuf) - 48; i++) {
        unsigned int rgb = (scores[i].color >> 8) & 0xFFFFFFu;
        sn += snprintf(scoreBuf + sn, sizeof(scoreBuf) - sn, "%d\t%06X\t%s\n",
                       scores[i].playerId, rgb, scores[i].name);
    }

    char gtBuf[320];
    if (st.gameTextSeq > 0 && st.gameText[0]) {
        snprintf(gtBuf, sizeof(gtBuf), "%d\n%d\n%d\n%s",
                 st.gameTextSeq, st.gameTextTimeMs, st.gameTextStyle, st.gameText);
    } else {
        gtBuf[0] = '\0';
    }

    pthread_mutex_lock(&s_uiLock);
    snprintf(s_hudText, sizeof(s_hudText), "%s", hud);
    snprintf(s_chatText, sizeof(s_chatText), "%s", chat);
    snprintf(s_dialogText, sizeof(s_dialogText), "%s", dlgBuf);
    snprintf(s_scoreboardText, sizeof(s_scoreboardText), "%s", scoreBuf);
    snprintf(s_gameText, sizeof(s_gameText), "%s", gtBuf);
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

    // Load official SA-MP 0.3.DL-R1 samp.saa archive if the user placed it in the game folder.
    if (SampArchiveLoad("samp.saa")) {
        mkdir(".samp_cache", 0770);
        SampArchiveExtractFile("script.img", ".samp_cache/script.img");
    }

    fprintf(stderr, "samp-bridge: enabled for %s:%d as %s (0.3.DL-R1)\n", s_host, s_port, s_nick);
}

extern "C" void PortSampStartConnect(void)
{
    if (!s_sampEnabled || s_sampStarted)
        return;
    s_sampStarted = 1;
    SampDlStart(s_host, s_port, s_nick, s_pass);
}

extern "C" int PortSampIsActive(void)
{
    return s_sampEnabled;
}

extern "C" void PortSampTick(void)
{
    if (!s_sampEnabled)
        return;

    // Suppress ambient singleplayer traffic/peds in multiplayer
    CPopulation::PedDensityMultiplier = 0.0f;
    CCarCtrl::CarDensityMultiplier = 0.0f;

    CPlayerPed *ped = FindPlayerPed(0);
    if (!ped)
        return;

    if (!s_sampStarted)
        PortSampStartConnect();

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

    SampDlState st;
    SampDlPoll(&st);
    UpdateUiBuffers(st);

    if (st.applyWeather) {
        CWeather::OldWeatherType = (int16)st.setWeather;
        CWeather::NewWeatherType = (int16)st.setWeather;
    }
    if (st.applyTime) {
        CClock::SetGameClock((uint8)st.setHour, (uint8)st.setMinute, 1);
    }
    if (st.applyInterior) {
        CGame::currArea = st.setInterior;
        ped->SetAreaCode((uint8)st.setInterior);
    }
    if (st.applyControllable) {
        if (st.controllable)
            CPad::GetPad(0)->EnableControlsScript();
        else
            CPad::GetPad(0)->DisableControlsScript();
    }
    if (st.applyCamPos) {
        TheCamera.SetCamPositionForFixedMode(CVector(st.camPos[0], st.camPos[1], st.camPos[2]),
                                             CVector(0.0f, 0.0f, 0.0f));
    }
    if (st.applyCamLook) {
        int16 style = (st.camLookStyle == 1) ? CCamera::TRANS_INTERPOLATION : CCamera::TRANS_JUMP_CUT;
        TheCamera.TakeControlNoEntity(CVector(st.camLook[0], st.camLook[1], st.camLook[2]),
                                      style, SCRIPT_CAM_CONTROL);
    }
    if (st.applyCamBehind) {
        TheCamera.RestoreWithJumpCut();
    }
    if (st.applyHealth) {
        ped->m_nHealth = st.setHealth;
    }
    if (st.applyArmour) {
        ped->m_nArmour = st.setArmour;
    }
    if (st.applyMoneySet) {
        CWorld::Players[0].Score = 0;
        CWorld::Players[0].DisplayScore = 0;
    }
    if (st.applyMoneyDelta) {
        CWorld::Players[0].Score += st.moneyDelta;
        CWorld::Players[0].DisplayScore = CWorld::Players[0].Score;
    }
    if (st.applyResetWeapons) {
        ped->ClearWeapons();
    }
    for (int i = 0; i < st.giveWeaponCount; i++) {
        if (st.giveWeaponId[i] > 0 && st.giveWeaponId[i] < 47) {
            ped->GiveWeapon((eWeaponType)st.giveWeaponId[i], (UInt32)(st.giveWeaponAmmo[i] > 0 ? st.giveWeaponAmmo[i] : 0), true);
        }
    }
    if (st.applyArmedWeapon && st.armedWeapon >= 0 && st.armedWeapon < 47) {
        ped->SetCurrentWeapon((eWeaponType)st.armedWeapon);
    }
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
            if (found)
                z = gz + 1.2f;
        }
        CWorld::Remove(ped);
        ped->SetPosition(CVector(st.setPos[0], st.setPos[1], z));
        CWorld::Add(ped);
    }
    if (st.applyRot) {
        float rad = st.setRot * (3.14159265f / 180.0f);
        ped->SetHeading(rad);
        ped->m_fCurrentHeading = rad;
        ped->m_fDesiredHeading = rad;
    }

    // Auto-spawn once initial class/spawn info arrives from server
    if (st.hasSpawnInfo && !s_sentAutoSpawn && st.connState >= SAMP_STATE_CONNECTED) {
        s_sentAutoSpawn = 1;
        float rad = st.spawnRot * (3.14159265f / 180.0f);
        CWorld::Remove(ped);
        ped->SetPosition(CVector(st.spawnPos[0], st.spawnPos[1], st.spawnPos[2]));
        ped->SetHeading(rad);
        CWorld::Add(ped);
        ped->m_fCurrentHeading = rad;
        ped->m_fDesiredHeading = rad;
        if (st.spawnSkin >= 0 && st.spawnSkin <= 311) {
            s_pendingLocalSkin = st.spawnSkin;
            CStreaming::RequestModel(st.spawnSkin, STRFLAG_FORCE_LOAD);
        }
        SampDlSendSpawn();
    }

    // Stream remote players & vehicles
    if (st.connState >= SAMP_STATE_CONNECTED) {
        SyncRemotePlayers();
        SyncRemoteVehicles();
    }

    // Send local sync ~25 Hz ONLY once actually spawned (prevents open.mp/JGRP unspawned-sync kick)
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
            const CVector &pos = ped->GetPosition();
            float p[3] = {pos.x, pos.y, pos.z};
            float vel[3] = {ped->m_vecMoveSpeed.x, ped->m_vecMoveSpeed.y, ped->m_vecMoveSpeed.z};
            SampDlSendLocalOnFoot(p, ped->GetHeading(), ped->GetHealth(), ped->m_nArmour, vel, wep, 0);
        }
    }
}

extern "C" void PortSampChat(const char *text)
{
    if (!s_sampEnabled || !text || !text[0])
        return;
    SampDlSendChat(text);
}

extern "C" void PortSampSpawnNow(void)
{
    if (!s_sampEnabled)
        return;
    s_sentAutoSpawn = 1;
    SampDlSendSpawn();
}

static void CopyUiBuffer(const char *src, char *out, int size)
{
    if (!out || size <= 0)
        return;
    if (!s_sampEnabled) {
        out[0] = '\0';
        return;
    }
    pthread_mutex_lock(&s_uiLock);
    snprintf(out, size, "%s", src);
    pthread_mutex_unlock(&s_uiLock);
}

extern "C" void PortSampHud(char *out, int size) { CopyUiBuffer(s_hudText, out, size); }
extern "C" void PortSampChatLines(char *out, int size) { CopyUiBuffer(s_chatText, out, size); }
extern "C" void PortSampDialog(char *out, int size) { CopyUiBuffer(s_dialogText, out, size); }
extern "C" void PortSampScoreboard(char *out, int size) { CopyUiBuffer(s_scoreboardText, out, size); }
extern "C" void PortSampGameText(char *out, int size) { CopyUiBuffer(s_gameText, out, size); }

extern "C" void PortSampDialogRespond(int dialogId, int button, int listItem, const char *input)
{
    if (!s_sampEnabled)
        return;
    SampDlSendDialogResponse(dialogId, button, listItem, input);
    pthread_mutex_lock(&s_uiLock);
    s_dialogText[0] = '\0';
    pthread_mutex_unlock(&s_uiLock);
}
