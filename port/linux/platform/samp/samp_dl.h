#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SAMP_DL_MAX_CHAT_LINES 20 // PC /pagesize max; Java shows the last N
#define SAMP_DL_CHAT_LINE_LEN 256
#define SAMP_DL_HOST_LEN 128
#define SAMP_DL_STATUS_LEN 160
#define SAMP_DL_MAX_REMOTE_PLAYERS 128
#define SAMP_DL_MAX_REMOTE_VEHICLES 2000
#define SAMP_DL_MAX_SCOREBOARD_PLAYERS 1000
#define SAMP_DL_MAX_OBJECTS 1000
#define SAMP_DL_MAX_LABELS 1024
#define SAMP_DL_MAX_TEXTDRAWS 2304
#define SAMP_DL_MAX_PICKUPS 4096
#define SAMP_DL_MAX_KILLFEED 5
#define SAMP_DL_MAX_CUSTOM_MODELS 512
#define SAMP_DL_MAX_REMOVE_BUILDINGS 512
#define SAMP_DL_MAX_GANGZONES 1024
#define SAMP_DL_MAX_MAP_ICONS 100
#define SAMP_DL_MAX_ACTORS 1000
#define SAMP_DL_MAX_ATTACHED_OBJECTS 10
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
    float headingRad;
    int health;
    int armour;
    int weapon;
    int specialAction;
    int fightingStyle;
    int keys;
    int animId;
    int inVehicleId;   // -1 = on foot
    int seatId;        // 0 = driver, 1+ = passenger
    int dirtyPos;
    char name[SAMP_DL_NAME_LEN];
    char bubble[148];
    uint32_t bubbleColor;
    int bubbleActive;
    uint32_t lastSyncMs;
} SampDlRemotePlayer;

typedef struct SampDlRemoteVehicle {
    int active;
    int vehicleId;
    int model;
    int driverId;      // -1 = empty
    float pos[3];
    float vel[3];
    float headingRad;
    float health;
    int color1;
    int color2;
    int dirtyPos;
    uint8_t params[16];
    uint32_t doorDamage;
    uint32_t panelDamage;
    uint8_t lightDamage;
    uint8_t tireDamage;
    int mods[14];      // component model ids (1000..1193), 0 = empty slot
    int paintjob;      // -1 = none, 0..2 = paintjob index
    int interior;
} SampDlRemoteVehicle;

typedef struct SampDlObject {
    int active;
    int objectId;
    int model;
    float pos[3];
    float rotDeg[3];
    int moving;
    float moveTarget[3];
    float moveRotDeg[3];
    float moveSpeed;
    float drawDist;
    int dirty;
    int materialType;
    int materialIndex;
    int materialModel;
    uint32_t materialColor;
    char materialTxd[64];
    char materialTexture[64];
    char materialText[128];
    int materialSeq;        // bumped on every material change
    uint32_t materialBgColor;
    int materialSize;       // material-text size enum
    int materialFontSize;
    int materialBold;
    int materialAlign;
    int interior;           // -1 = all interiors (created pre-spawn/global)
    int virtualWorld;       // -1 = all virtual worlds
} SampDlObject;

typedef struct SampDlPickup {
    int active;
    int pickupId;
    int model;
    int type;
    float pos[3];
    int interior;
    int virtualWorld;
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
    int testLOS;
    int attachedPlayerId;
    int attachedVehicleId;
    int interior;
    int virtualWorld;
    char text[256];
} SampDlLabel;

typedef struct SampDlGangZone {
    int active;
    int zoneId;
    float minX, minY, maxX, maxY;
    uint32_t color;
    int flashing;
    uint32_t flashColor;
} SampDlGangZone;

typedef struct SampDlMapIcon {
    int active;
    int slot;
    float pos[3];
    int markerType;
    uint32_t color;
    int style;
} SampDlMapIcon;

typedef struct SampDlActor {
    int active;
    int actorId;
    int skin;
    int customSkin;
    float pos[3];
    float headingDeg;
    float health;
    int invulnerable;
    int dirty;
    // ApplyActorAnimation (RPC 173) / ClearActorAnimations (RPC 174) state.
    // animSeq bumps on every apply/clear so the bridge can spot changes.
    int animSeq;
    int animActive;
    float animDelta;
    int animLoop;
    int animLockX;
    int animLockY;
    int animFreeze;
    int animTimeMs;
    char animLib[32];
    char animName[32];
    int interior;
    int virtualWorld;
} SampDlActor;

typedef struct SampDlAttachedObject {
    int active;
    int playerId;
    int slot;
    int model;
    int bone;
    float offset[3];
    float rot[3];
    float scale[3];
    uint32_t color1;
    uint32_t color2;
} SampDlAttachedObject;

typedef struct SampDlTextDraw {
    int active;
    int id;
    float x, y;
    float letterW, letterH;
    uint32_t letterColor;
    uint32_t boxColor;
    float lineWidth, lineHeight;
    uint32_t bgColor;
    uint8_t flags;
    uint8_t style;
    uint8_t selectable;
    uint8_t shadow;
    uint8_t outline;
    int modelId;
    float modelRot[3];
    float modelZoom;
    int modelColor1;
    int modelColor2;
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
    int nameTagLOS;
    float nameTagDrawDist;
    char hostName[SAMP_DL_HOST_LEN];
    char statusText[SAMP_DL_STATUS_LEN];

    int hasSpawnInfo;
    int spawnSeq;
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
    int applyCamAttach;
    int camAttachObjectId;  // -1 = detach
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
    int wantedLevel;
    int fightingStyle;
    int applyDrunkLevel;
    int drunkLevel;
    int virtualWorld;
    int interior;           // current local interior (server-set or reported)
    int lastBulletKillerId; // -1 = none; from inbound bullet sync hitting us
    int lastBulletWeapon;
    int lastBulletBodyPart;
    uint32_t lastBulletMs;  // age of that hit in ms (0 = none/just now)
    int applyVelocity;
    float setVelocity[3];
    int applySpecialAction;
    int specialAction;
    int spectateTargetId;
    int spectateIsVehicle;
    int spectateMode;
    int applyExplosion;
    float explosionPos[3];
    int explosionType;
    float explosionRadius;
    int audioSeq;
    char audioUrl[256];
    float audioPos[3];
    float audioRadius;
    int audioUsePos;
    int selectTextDraw;
    uint32_t selectTextDrawColor;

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
void SampDlPollGangZones(SampDlGangZone *out, int maxCount, int *outCount);
void SampDlPollMapIcons(SampDlMapIcon *out, int maxCount, int *outCount);
void SampDlPollActors(SampDlActor *out, int maxCount, int *outCount);
void SampDlPollAttachedObjects(SampDlAttachedObject *out, int maxCount, int *outCount);
int SampDlPollDialog(SampDlDialog *out);
int SampDlPollDownloadTask(SampDlDownloadTask *out);
void SampDlCompleteDownloadTask(int seq, int success);
void SampDlSendDialogResponse(int dialogId, int button, int listItem, const char *input);
void SampDlSendLocalOnFoot(const float pos[3], float headingRad, float health, float armour,
                           const float vel[3], int weaponId, int specialAction,
                           uint16_t lrAnalog, uint16_t udAnalog, uint16_t wKeys);
void SampDlSendLocalInCar(int vehicleId, const float pos[3], float headingRad, float carHealth,
                          float playerHealth, float playerArmour, const float vel[3], int weaponId);
void SampDlSendChat(const char *text);
void SampDlSendDeath(int reason, int killerId);
void SampDlSendEnterVehicle(int vehicleId, int passenger);
void SampDlSendExitVehicle(int vehicleId);
void SampDlSendClickTextDraw(int textDrawId);
void SampDlSendClickPlayer(int playerId, int source);
void SampDlSendGiveTakeDamage(int taking, int playerId, float damage, int weapon, int bodypart);
void SampDlSendAimSync(int camMode, const float camFront[3], const float camPos[3], float aimZ, int zoomWeapon, int aspect);
void SampDlSendBulletSync(int hitType, int hitId, const float origin[3], const float hitPos[3], const float offset[3], int weapon);
void SampDlSendInteriorChange(int interior);
void SampDlSendSpectatingSync(const float camPos[3], uint16_t lrAnalog, uint16_t udAnalog, uint16_t wKeys);
void SampDlSendPickupPickup(int pickupId);
void SampDlSendVehicleDamage(int vehicleId, uint32_t panels, uint32_t doors,
                             uint8_t lights, uint8_t tires);
void SampDlSendSpawn(void);
void SampDlRequestClass(int classId);

#ifdef __cplusplus
}
#endif
