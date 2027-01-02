#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SAMP_DL_MAX_CHAT_LINES 10
#define SAMP_DL_CHAT_LINE_LEN 256
#define SAMP_DL_HOST_LEN 128
#define SAMP_DL_STATUS_LEN 160
#define SAMP_DL_MAX_REMOTE_PLAYERS 128
#define SAMP_DL_MAX_REMOTE_VEHICLES 256
#define SAMP_DL_MAX_SCOREBOARD_PLAYERS 1004
#define SAMP_DL_MAX_OBJECTS 1000
#define SAMP_DL_MAX_LABELS 256
#define SAMP_DL_MAX_TEXTDRAWS 256
#define SAMP_DL_MAX_PICKUPS 512
#define SAMP_DL_MAX_KILLFEED 5
#define SAMP_DL_MAX_CUSTOM_MODELS 512
#define SAMP_DL_MAX_REMOVE_BUILDINGS 512
#define SAMP_DL_NAME_LEN 28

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
    float quat[4];     // w, x, y, z (SA-MP wire conjugate quaternion)
    float headingRad;
    int health;
    int armour;
    int weapon;
    int specialAction;
    int inVehicleId;   // -1 = on foot
    int seatId;        // 0 = driver, 1+ = passenger
    int dirtyPos;
    uint16_t lrAnalog;
    uint16_t udAnalog;
    uint16_t keys;
    uint16_t surfInfo;
    float surfOffset[3];
    uint32_t currentAnimId;
    uint32_t syncSeq;
    uint32_t lastRecvTickMs;
    float lateMs;
    float usualLateMs;
    int aimActive;
    uint8_t aimCamMode;
    float aimFront[3];
    float aimPos[3];
    float aimZ;
    uint8_t aimWeaponState;
    int animSeq;
    char animLib[20];
    char animName[28];
    float animDelta;
    int animLoop;
    int clearAnimSeq;
    char name[SAMP_DL_NAME_LEN];
    char bubble[148];
    uint32_t bubbleColor;
    int bubbleActive;
} SampDlRemotePlayer;

typedef struct SampDlRemoteVehicle {
    int active;
    int vehicleId;
    int model;
    int driverId;      // -1 = empty
    float pos[3];
    float vel[3];
    float quat[4];     // w, x, y, z (SA-MP wire conjugate quaternion)
    float headingRad;
    float health;
    int color1;
    int color2;
    int sirenOn;
    int landingGear;
    int dirtyPos;
    uint32_t syncSeq;
    uint32_t lastRecvTickMs;
    float lateMs;
    float usualLateMs;
    float turnSpeed;
    float turnFrom[3];
    uint32_t turnTickMs;
} SampDlRemoteVehicle;

typedef struct SampDlObject {
    int active;
    int objectId;
    int model;
    float pos[3];
    float rotDeg[3];
    float drawDist;
    int noCameraCol;
    int moving;
    float moveTarget[3];
    float moveRotDeg[3];
    float moveSpeed;
    int dirty;
} SampDlObject;

typedef struct SampDlPickup {
    int active;
    int pickupId;
    int model;
    int type;
    float pos[3];
} SampDlPickup;

typedef struct SampDlCheckpoint {
    int active;
    float pos[3];
    float radius;
    int isRace;
    int raceType;
    float nextPos[3];
} SampDlCheckpoint;

typedef struct SampDlRemoveBuilding {
    int modelId;
    float pos[3];
    float radius;
} SampDlRemoveBuilding;

typedef struct SampDlCustomModel {
    int type;          // 1 = skin (ped), 2 = object (atomic)
    int virtualWorld;
    int baseModel;
    int serverId;
    uint32_t dffCrc;
    uint32_t txdCrc;
    uint32_t dffSize;
    uint32_t txdSize;
    int ready;         // 1 when both .dff & .txd exist in cache
    char dffPath[256];
    char txdPath[256];
} SampDlCustomModel;

typedef struct SampDlLabel {
    int active;
    int labelId;
    uint32_t color;
    float pos[3];
    float drawDist;
    char text[256];
} SampDlLabel;

typedef struct SampDlTextDraw {
    int active;
    int id;
    float x, y;
    float letterW, letterH;
    float lineW, lineH;
    uint32_t letterColor;
    uint32_t boxColor;
    uint32_t bgColor;
    uint8_t shadow;
    uint8_t outline;
    uint8_t flags;
    uint8_t style;
    int16_t modelId;
    char text[256];
} SampDlTextDraw;

typedef struct SampDlKillEntry {
    char killer[SAMP_DL_NAME_LEN];
    char victim[SAMP_DL_NAME_LEN];
    int weapon;
    uint32_t killerColor;
    uint32_t victimColor;
} SampDlKillEntry;

typedef struct SampDlDialog {
    int active;
    int seq;
    int dialogId;
    int style;
    char caption[160];
    char button1[64];
    char button2[64];
    char info[4096];
} SampDlDialog;

typedef struct SampDlScoreEntry {
    int playerId;
    int score;
    int ping;
    uint32_t color;
    char name[SAMP_DL_NAME_LEN];
} SampDlScoreEntry;

typedef struct SampDlDownloadTask {
    int active;
    int seq;
    int fileType; // 1=DFF, 2=TXD
    uint32_t crc;
    char url[512];
    char destPath[512];
} SampDlDownloadTask;

typedef struct SampDlState {
    int connState;
    int playerId;
    int playerCount;
    int ping;
    int showNameTags;
    int useCJWalk;
    float nameTagDrawDist;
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
    int spectating;
    int applyInterpMove;
    float interpMoveFrom[3];
    float interpMoveTo[3];
    int interpMoveTime;
    int interpMoveMode;
    int applyInterpTrack;
    float interpTrackFrom[3];
    float interpTrackTo[3];
    int interpTrackTime;
    int interpTrackMode;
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
    int applyVel;
    float setVel[3];
    int applySpecialAction;
    int setSpecialAction;
    int applyWanted;
    int setWanted;

    int modelsTotal;
    int modelsDone;
    int isDownloading;
    int customModelsVersion;
    char dlStatus[160];

    int chatCount;
    uint32_t chatColors[SAMP_DL_MAX_CHAT_LINES];
    char chatLines[SAMP_DL_MAX_CHAT_LINES][SAMP_DL_CHAT_LINE_LEN];

    int killCount;
    SampDlKillEntry kills[SAMP_DL_MAX_KILLFEED];

    char gameText[208];
    int gameTextStyle;
    int gameTextTimeMs;
    int gameTextSeq;
} SampDlState;

void SampDlSetCacheDir(const char *dirPath);
void SampDlStart(const char *host, int port, const char *nick, const char *pass);
void SampDlStop(void);
void SampDlPoll(SampDlState *out);
void SampDlPollRemotePlayers(SampDlRemotePlayer *out, int maxCount, int *outCount);
void SampDlPollRemoteVehicles(SampDlRemoteVehicle *out, int maxCount, int *outCount);
void SampDlPollObjects(SampDlObject *out, int maxCount, int *outCount);
void SampDlPollPickups(SampDlPickup *out, int maxCount, int *outCount);
void SampDlPollCheckpoints(SampDlCheckpoint *outNormal, SampDlCheckpoint *outRace);
int SampDlPollRemoveBuildings(SampDlRemoveBuilding *out, int maxCount);
void SampDlPollCustomModels(SampDlCustomModel *out, int maxCount, int *outCount);
void SampDlPollLabels(SampDlLabel *out, int maxCount, int *outCount);
void SampDlPollTextDraws(SampDlTextDraw *out, int maxCount, int *outCount);
void SampDlPollScoreboard(SampDlScoreEntry *out, int maxCount, int *outCount);
int SampDlPollDialog(SampDlDialog *out);
int SampDlPollDownloadTask(SampDlDownloadTask *out);
void SampDlCompleteDownloadTask(int seq, int success);
void SampDlSendDialogResponse(int dialogId, int button, int listItem, const char *input);
uint32_t SampDlNowMs(void);
void SampDlSendLocalOnFoot(const float pos[3], const float quat[4], float headingRad, float health, float armour,
                           const float vel[3], int weaponId, int specialAction,
                           uint16_t lrAnalog, uint16_t udAnalog, uint16_t wKeys);
void SampDlSendLocalInCar(int vehicleId, const float pos[3], const float quat[4], float headingRad, float carHealth,
                          float playerHealth, float playerArmour, const float vel[3], int weaponId);
void SampDlSendLocalAim(uint8_t camMode, const float front[3], const float pos[3], float aimZ,
                        uint8_t zoom, uint8_t weaponState, uint8_t aspect);
void SampDlSendChat(const char *text);
void SampDlSendSpawn(void);
void SampDlRequestClass(int classId);

#ifdef __cplusplus
}
#endif
