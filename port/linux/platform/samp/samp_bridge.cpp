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
