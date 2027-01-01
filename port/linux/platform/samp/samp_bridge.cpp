// Bridges the standalone SA-MP 0.3.DL-R1 network module (samp_dl.cpp) into ShY-PC's
// C++98 game objects (CPlayerPed, CClock, CWeather, CWanted, CStreaming).
#include "samp_bridge.h"
#include "samp_dl.h"

#include "Core/Clock.h"
#include "Core/Timer.h"
#include "Renderer/weather.h"
#include "Core/player.h"
#include "Peds/PlayerPed.h"
#include "Weapons/Weapon.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int s_sampEnabled = 0;
static int s_sampStarted = 0;
static int s_sentAutoSpawn = 0;
static unsigned int s_lastSyncMs = 0;
static char s_host[128];
static int s_port = 7777;
static char s_nick[32];
static char s_pass[64];

static pthread_mutex_t s_hudLock = PTHREAD_MUTEX_INITIALIZER;
static char s_hudText[1400];

static void UpdateHudBuffer(const SampDlState &st)
{
    char buf[1400];
    int n = snprintf(buf, sizeof(buf), "SA-MP 0.3.DL | %s", st.statusText);
    if (n < 0)
        n = 0;
    if (st.ping > 0 && n < (int)sizeof(buf) - 32)
        n += snprintf(buf + n, sizeof(buf) - n, " | %dms", st.ping);
    for (int i = 0; i < st.chatCount && n < (int)sizeof(buf) - 8; i++)
        n += snprintf(buf + n, sizeof(buf) - n, "\n%s", st.chatLines[i]);

    pthread_mutex_lock(&s_hudLock);
    snprintf(s_hudText, sizeof(s_hudText), "%s", buf);
    pthread_mutex_unlock(&s_hudLock);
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
    fprintf(stderr, "samp-bridge: enabled for %s:%d as %s (0.3.DL-R1)\n", s_host, s_port, s_nick);
}

extern "C" int PortSampIsActive(void)
{
    return s_sampEnabled;
}

extern "C" void PortSampTick(void)
{
    if (!s_sampEnabled)
        return;

    CPlayerPed *ped = FindPlayerPed(0);
    if (!ped)
        return;

    if (!s_sampStarted) {
        s_sampStarted = 1;
        SampDlStart(s_host, s_port, s_nick, s_pass);
    }

    SampDlState st;
    SampDlPoll(&st);
    UpdateHudBuffer(st);

    if (st.applyWeather) {
        CWeather::OldWeatherType = (int16)st.setWeather;
        CWeather::NewWeatherType = (int16)st.setWeather;
    }
    if (st.applyTime) {
        CClock::SetGameClock((uint8)st.setHour, (uint8)st.setMinute, 1);
    }
    if (st.applyHealth) {
        ped->m_nHealth = st.setHealth;
    }
    if (st.applyArmour) {
        ped->m_nArmour = st.setArmour;
    }
    if (st.applyPos) {
        ped->SetPosition(CVector(st.setPos[0], st.setPos[1], st.setPos[2]));
    }
    if (st.applyRot) {
        ped->SetHeading(st.setRot * (3.14159265f / 180.0f));
    }

    // Auto-spawn once initial class/spawn info arrives from server (Stage 1)
    if (st.hasSpawnInfo && !s_sentAutoSpawn && st.connState >= SAMP_STATE_CONNECTED) {
        s_sentAutoSpawn = 1;
        ped->SetPosition(CVector(st.spawnPos[0], st.spawnPos[1], st.spawnPos[2]));
        ped->SetHeading(st.spawnRot * (3.14159265f / 180.0f));
        SampDlSendSpawn();
    }

    // Send local on-foot sync packet ~25 Hz while connected
    unsigned int now = CTimer::GetTimeInMilliseconds();
    if (st.connState >= SAMP_STATE_CONNECTED && now - s_lastSyncMs >= 40) {
        s_lastSyncMs = now;
        const CVector &pos = ped->GetPosition();
        float p[3] = {pos.x, pos.y, pos.z};
        float vel[3] = {ped->m_vecMoveSpeed.x, ped->m_vecMoveSpeed.y, ped->m_vecMoveSpeed.z};
        int wep = ped->GetWeapon() ? (int)ped->GetWeapon()->GetWeaponType() : 0;
        SampDlSendLocalOnFoot(p, ped->GetHeading(), ped->GetHealth(), ped->m_nArmour, vel, wep, 0);
    }
}

extern "C" void PortSampChat(const char *text)
{
    if (!s_sampEnabled || !text || !text[0])
        return;
    SampDlSendChat(text);
}

extern "C" void PortSampHud(char *out, int size)
{
    if (!out || size <= 0)
        return;
    if (!s_sampEnabled) {
        out[0] = '\0';
        return;
    }
    pthread_mutex_lock(&s_hudLock);
    snprintf(out, size, "%s", s_hudText);
    pthread_mutex_unlock(&s_hudLock);
}
