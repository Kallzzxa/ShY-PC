#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SAMP_DL_MAX_CHAT_LINES 10
#define SAMP_DL_CHAT_LINE_LEN 256
#define SAMP_DL_HOST_LEN 128
#define SAMP_DL_STATUS_LEN 160
#define SAMP_DL_MAX_REMOTE_PLAYERS 64
#define SAMP_DL_MAX_REMOTE_VEHICLES 128
#define SAMP_DL_MAX_SCOREBOARD_PLAYERS 64
#define SAMP_DL_NAME_LEN 28
#define SAMP_DL_MAX_EVENTS 64

enum SampDlConnState {
    SAMP_STATE_OFF = 0,
    SAMP_STATE_CONNECTING = 1,
    SAMP_STATE_AWAIT_JOIN = 2,
    SAMP_STATE_CONNECTED = 3,
    SAMP_STATE_SPAWNED = 4,
    SAMP_STATE_FAILED = 5,
    SAMP_STATE_DISCONNECTED = 6,
};

typedef struct SampDlRemotePlayer {
    int active;
    int streamed;
    int playerId;
    int skin;
    int customSkin;
    uint32_t color;
    float pos[3];
    float vel[3];
    float headingRad;
    int health;
    int armour;
    int weapon;
    int dirtyPos;
    char name[SAMP_DL_NAME_LEN];
} SampDlRemotePlayer;

typedef struct SampDlRemoteVehicle {
    int active;
    int vehicleId;
    int model;
    float pos[3];
    float vel[3];
    float headingRad;
    float health;
    int color1;
    int color2;
    int dirtyPos;
} SampDlRemoteVehicle;

typedef struct SampDlDialog {
    int active;
    int seq;
    int dialogId;
    int style; // 0=MSGBOX, 1=INPUT, 2=LIST, 3=PASSWORD, 4=TABLIST, 5=TABLIST_HEADERS
    char caption[160];
    char button1[64];
    char button2[64];
    char info[4096];
} SampDlDialog;

typedef struct SampDlScoreEntry {
    int playerId;
    uint32_t color;
    char name[SAMP_DL_NAME_LEN];
} SampDlScoreEntry;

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
    int applyPosFindZ;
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
    int applyInterior;
    int setInterior;
    int applyControllable;
    int controllable;
    int applyCamPos;
    float camPos[3];
    int applyCamLook;
    float camLook[3];
    int camLookStyle;
    int applyCamBehind;
    int applyMoneySet;
    int applyMoneyDelta;
    int moneyDelta;
    int applyResetWeapons;
    int giveWeaponCount;
    int giveWeaponId[16];
    int giveWeaponAmmo[16];
    int applyArmedWeapon;
    int armedWeapon;
    int applyPutVehicle;
    int putVehicleId;
    int putVehicleSeat;
    int applyRemoveVehicle;

    int modelsQueued;
    int modelsReady;

    int chatCount;
    uint32_t chatColors[SAMP_DL_MAX_CHAT_LINES];
    char chatLines[SAMP_DL_MAX_CHAT_LINES][SAMP_DL_CHAT_LINE_LEN];

    char gameText[208];
    int gameTextStyle;
    int gameTextTimeMs;
    int gameTextSeq;
} SampDlState;

void SampDlStart(const char *host, int port, const char *nick, const char *pass);
void SampDlStop(void);
void SampDlPoll(SampDlState *out);
void SampDlPollRemotePlayers(SampDlRemotePlayer *out, int maxCount, int *outCount);
void SampDlPollRemoteVehicles(SampDlRemoteVehicle *out, int maxCount, int *outCount);
void SampDlPollScoreboard(SampDlScoreEntry *out, int maxCount, int *outCount);
int SampDlPollDialog(SampDlDialog *out);
void SampDlSendDialogResponse(int dialogId, int button, int listItem, const char *input);
void SampDlSendLocalOnFoot(const float pos[3], float headingRad, float health, float armour,
                           const float vel[3], int weaponId, int specialAction);
void SampDlSendLocalInCar(int vehicleId, const float pos[3], float headingRad, float carHealth,
                          float playerHealth, float playerArmour, const float vel[3], int weaponId);
void SampDlSendChat(const char *text);
void SampDlSendSpawn(void);
void SampDlRequestClass(int classId);

#ifdef __cplusplus
}
#endif
