#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SAMP_DL_MAX_CHAT_LINES 6
#define SAMP_DL_CHAT_LINE_LEN 192
#define SAMP_DL_HOST_LEN 128
#define SAMP_DL_STATUS_LEN 160

enum SampDlConnState {
    SAMP_STATE_OFF = 0,
    SAMP_STATE_CONNECTING = 1,
    SAMP_STATE_AWAIT_JOIN = 2,
    SAMP_STATE_CONNECTED = 3,
    SAMP_STATE_SPAWNED = 4,
    SAMP_STATE_FAILED = 5,
    SAMP_STATE_DISCONNECTED = 6,
};

typedef struct SampDlState {
    int connState;
    int playerId;
    int playerCount;
    int ping;
    char hostName[SAMP_DL_HOST_LEN];
    char statusText[SAMP_DL_STATUS_LEN];

    int hasSpawnInfo;
    float spawnPos[3];
    float spawnRot;
    int spawnSkin;
    int spawnCustomSkin;

    int applyPos;
    float setPos[3];
    int applyRot;
    float setRot;
    int applyHealth;
    float setHealth;
    int applyArmour;
    float setArmour;
    int applySkin;
    int setSkin;
    int setCustomSkin;
    int applyWeather;
    int setWeather;
    int applyTime;
    int setHour;
    int setMinute;
    int applyGravity;
    float setGravity;

    int modelsQueued;
    int modelsReady;

    int chatCount;
    char chatLines[SAMP_DL_MAX_CHAT_LINES][SAMP_DL_CHAT_LINE_LEN];
} SampDlState;

void SampDlStart(const char *host, int port, const char *nick, const char *pass);
void SampDlStop(void);
void SampDlPoll(SampDlState *out);
void SampDlSendLocalOnFoot(const float pos[3], float headingRad, float health, float armour,
                           const float vel[3], int weaponId, int specialAction);
void SampDlSendChat(const char *text);
void SampDlSendSpawn(void);
void SampDlRequestClass(int classId);

#ifdef __cplusplus
}
#endif
