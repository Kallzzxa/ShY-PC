// Standalone SA-MP 0.3.DL-R1 network core (1:1 protocol parity with ReSAMP & K1X78/SampSourceClone).
// Compiled in its own C++14 static library (gtasa_samp) linked to 1therealcloud/raknet.
#include "samp_dl.h"
#include "SHA1.h"
#include "lzma/LzmaDec.h"

#include <BitStream.h>
#include <NetworkTypes.h>
#include <PacketEnumerations.h>
#include <RakClientInterface.h>
#include <RakNetworkFactory.h>
#include <StringCompressor.h>

#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {

static const uint32_t NETGAME_VERSION_DL = 4062; // 0xFDE
static const char *const NETGAME_CLIENT_VERSION_DL = "0.3.DL-R1";
static const uint16_t INVALID_VEH_ID = 0xFFFF;

enum {
    ID_NET_AUTH_KEY = 12,
    ID_NET_VEHICLE_SYNC = 200,
    ID_NET_PLAYER_SYNC = 207,
    ID_NET_PASSENGER_SYNC = 211,
    ID_NET_AIM_SYNC = 203,
    ID_NET_BULLET_SYNC = 206,
    ID_NET_SPECTATING_SYNC = 212,
};

enum {
    RPC_ScrSetPlayerName = 11,
    RPC_ScrSetPlayerPosition = 12,
    RPC_ScrSetPlayerPositionFindZ = 13,
    RPC_ScrSetPlayerHealth = 14,
    RPC_ScrTogglePlayerControllable = 15,
    RPC_ScrGivePlayerMoney = 18,
    RPC_ScrSetPlayerFacingAngle = 19,
    RPC_ScrResetPlayerMoney = 20,
    RPC_ScrResetPlayerWeapons = 21,
    RPC_ScrGivePlayerWeapon = 22,
    RPC_ClientJoin = 25,
    RPC_EnterVehicle = 26,
    RPC_ScrSetPlayerTime = 29,
    RPC_ScrWorldPlayerAdd = 32,
    RPC_ScrCreate3DTextLabel = 36,
    RPC_ScrDisableCheckpoint = 37,
    RPC_ScrSetRaceCheckpoint = 38,
    RPC_ScrDisableRaceCheckpoint = 39,
    RPC_ScrRemoveBuildingForPlayer = 43,
    RPC_ScrCreateObject = 44,
    RPC_ScrSetObjectPosition = 45,
    RPC_ScrSetObjectRotation = 46,
    RPC_ScrDestroyObject = 47,
    RPC_ServerCommand = 50,
    RPC_Spawn = 52,
    RPC_ScrDeathMessage = 55,
    RPC_ScrDestroy3DTextLabel = 58,
    RPC_ScrChatBubble = 59,
    RPC_ScrShowDialog = 61,
    RPC_DialogResponse = 62,
    RPC_ScrDestroyPickup = 63,
    RPC_ScrSetPlayerArmor = 66,
    RPC_ScrSetPlayerArmedWeapon = 67,
    RPC_ScrSetSpawnInfo = 68,
    RPC_ScrPutPlayerInVehicle = 70,
    RPC_ScrRemovePlayerFromVehicle = 71,
    RPC_ScrSetPlayerColor = 72,
    RPC_ScrDisplayGametext = 73,
    RPC_ScrAttachCameraToObject = 81,
    RPC_ScrInterpolateCamera = 82,
    RPC_ScrClientMessage = 93,
    RPC_ScrSetWorldTime = 94,
    RPC_ScrCreatePickup = 95,
    RPC_ScrMoveObject = 99,
    RPC_Chat = 101,
    RPC_ClientCheck = 103,
    RPC_ScrTextDrawSetString = 105,
    RPC_ScrSetCheckpoint = 107,
    RPC_ScrStopObject = 122,
    RPC_ScrTogglePlayerSpectating = 124,
    RPC_RequestClass = 128,
    RPC_RequestSpawn = 129,
    RPC_ConnectionRejected = 130,
    RPC_ScrShowTextDraw = 134,
    RPC_ScrHideTextDrawForPlayer = 135,
    RPC_ScrServerJoin = 137,
    RPC_ScrServerQuit = 138,
    RPC_ScrInitGame = 139,
    RPC_ScrSetGravity = 146,
    RPC_ScrSetWeather = 152,
    RPC_ScrSetPlayerSkin = 153,
    RPC_ExitVehicle = 154,
    RPC_UpdateScoresPingsIPs = 155,
    RPC_ScrSetPlayerInterior = 156,
    RPC_ScrSetPlayerCameraPosition = 157,
    RPC_ScrSetPlayerCameraLookAt = 158,
    RPC_ScrSetCameraBehindPlayer = 162,
    RPC_ScrWorldPlayerRemove = 163,
    RPC_ScrWorldVehicleAdd = 164,
    RPC_ScrWorldVehicleRemove = 165,
    RPC_ScrModelInfo = 179,
    RPC_ScrCustomModelsReset = 180,
    RPC_RequestDFF = 181,
    RPC_RequestTXD = 182,
    RPC_ScrModelFile = 183,
    RPC_RequestsComplete = 184,
    RPC_ScrModelsFinished = 185,
    RPC_OnPlayerDeath = 53,
    RPC_OnPlayerClickPlayer = 23,
    RPC_OnPlayerSelectTextDraw = 83,
    RPC_OnPlayerGiveTakeDamage = 115,
    RPC_OnPlayerInteriorChange = 118,
    RPC_OnPlayerPickUpPickup = 131,
    RPC_ScrSetVehicleParams = 24,
    RPC_ScrPlayAudioStream = 41,
    RPC_ScrStopAudioStream = 42,
    RPC_ScrSetPlayerVirtualWorld = 48,
    RPC_ScrSetPlayerMapIcon = 56,
    RPC_ScrCreateExplosion = 79,
    RPC_ScrSetObjectMaterial = 84,
    RPC_ScrStopFlashGangZone = 85,
    RPC_ScrSetPlayerSpecialAction = 88,
    RPC_ScrSetPlayerFightingStyle = 89,
    RPC_ScrSetPlayerVelocity = 90,
    RPC_ScrShowGangZone = 108,
    RPC_ScrSetPlayerAttachedObject = 113,
    RPC_ScrHideGangZone = 120,
    RPC_ScrFlashGangZone = 121,
    RPC_ScrPlayerSpectatePlayer = 126,
    RPC_ScrPlayerSpectateVehicle = 127,
    RPC_ScrSetPlayerWantedLevel = 133,
    RPC_ScrRemovePlayerMapIcon = 144,
    RPC_ScrShowActor = 171,
    RPC_ScrHideActor = 172,
    RPC_ScrApplyActorAnimation = 173,
    RPC_ScrClearActorAnimations = 174,
    RPC_ScrSetActorFacingAngle = 175,
    RPC_ScrSetActorPos = 176,
    RPC_ScrSetActorHealth = 178,
    RPC_ScrSetPlayerDrunkLevel = 35,
    RPC_ScrRemoveVehicleComponent = 57,
    RPC_ScrLinkVehicleToInterior = 65,
    RPC_ScmEvent = 96,
    RPC_DamageVehicle = 106,
    RPC_ScrSetVehicleHealth = 147,
};

enum {
    TRANSFER_ERROR = 0,
    TRANSFER_CHUNK = 1,
    TRANSFER_END = 2,
    TRANSFER_BEGIN = 5,
    TRANSFER_URL = 6,
};

#pragma pack(push, 1)
struct Vec3Packed {
    float x, y, z;
};
struct QuatPacked {
    float w, x, y, z;
};
struct OnFootSyncWire {
    uint16_t lrAnalog;
    uint16_t udAnalog;
    uint16_t wKeys;
    Vec3Packed vecPos;
    QuatPacked quat;
    uint8_t byteHealth;
    uint8_t byteArmour;
    uint8_t byteCurrentWeapon;
    uint8_t byteSpecialAction;
    Vec3Packed vecMoveSpeed;
    Vec3Packed vecSurfOffsets;
    uint16_t wSurfInfo;
    uint32_t iCurrentAnimationID;
};
struct InCarSyncWire {
    uint16_t vehicleId;
    uint16_t lrAnalog;
    uint16_t udAnalog;
    uint16_t wKeys;
    QuatPacked quat;
    Vec3Packed vecPos;
    Vec3Packed vecMoveSpeed;
    float fCarHealth;
    uint8_t bytePlayerHealth;
    uint8_t bytePlayerArmour;
    uint8_t byteCurrentWeapon;
    uint8_t byteSirenOn;
    uint8_t byteLandingGearState;
    uint16_t trailerId;
    uint32_t fTrainSpeed;
};
struct NewVehicleWire {
    uint16_t vehicleId;
    int32_t iVehicleType;
    Vec3Packed vecPos;
    float fRotation;
    int8_t aColor1;
    int8_t aColor2;
    float fHealth;
    uint8_t byteInterior;
    uint32_t dwDoorDamageStatus;
    uint32_t dwPanelDamageStatus;
    uint8_t byteLightDamageStatus;
    uint8_t byteTireDamageStatus;
    uint8_t byteAddSiren;
    uint8_t byteModSlots[14];
    uint8_t bytePaintjob;
    int32_t cColor1;
    int32_t cColor2;
};
struct TextDrawWire {
    uint8_t byteFlags;
    float fLetterWidth;
    float fLetterHeight;
    uint32_t dwLetterColor;
    float fLineWidth;
    float fLineHeight;
    uint32_t dwBoxColor;
    uint8_t byteShadow;
    uint8_t byteOutline;
    uint32_t dwBackgroundColor;
    uint8_t byteStyle;
    uint8_t byteSelectable;
    float fX;
    float fY;
    int16_t wModelID;
    Vec3Packed vecRot;
    float fZoom;
    int16_t wColor1;
    int16_t wColor2;
};
#pragma pack(pop)

// Auth key table (first 100 bytes of samp.saa entry 0xbaddea6b) and 20 code bytes
static const uint8_t kAuthTable[100] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x01, 0x00,
    0x00, 0x00, 0x00, 0x80, 0x08, 0x06, 0x00, 0x00, 0x00, 0xe4, 0xb5, 0xb7, 0x0a, 0x00, 0x00, 0x00, 0x09, 0x70, 0x48, 0x59,
    0x73, 0x00, 0x00, 0x0b, 0x13, 0x00, 0x00, 0x0b, 0x13, 0x01, 0x00, 0x9a, 0x9c, 0x18, 0x00, 0x00, 0x00, 0x04, 0x67, 0x41,
    0x4d, 0x41, 0x00, 0x00, 0xb1, 0x8e, 0x7c, 0xfb, 0x51, 0x93, 0x00, 0x00, 0x00, 0x20, 0x63, 0x48, 0x52, 0x4d, 0x00, 0x00,
    0x7a, 0x25, 0x00, 0x00, 0x80, 0x83, 0x00, 0x00, 0xf9, 0xff, 0x00, 0x00, 0x80, 0xe9, 0x00, 0x00, 0x75, 0x30, 0x00, 0x00,
};
static const uint8_t kAuthCode[20] = {
    0xff, 0x25, 0x34, 0x39, 0x4d, 0x00, 0x90, 0x90, 0x90, 0x90,
    0x56, 0x57, 0x50, 0x8b, 0x44, 0x24, 0x14, 0x8d, 0x0c, 0x80,
};

static uint32_t NowMs()
{
    return static_cast<uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

static void Sha1WordSwapped(const char *text, uint8_t out[20])
{
    CSHA1 sha1;
    sha1.Update(reinterpret_cast<const unsigned char *>(text), static_cast<unsigned int>(strlen(text)));
    sha1.Final();
    uint8_t hash[20];
    sha1.GetHash(hash);
    for (int i = 0; i < 20; i++)
        out[i] = hash[(i & ~3) + 3 - (i & 3)];
}

static void GenerateAuthKey(char out[41], const char *challenge)
{
    static const uint8_t kGroupKeys[4] = {0x2f, 0x45, 0x6f, 0xdb};
    uint8_t result[20];
    Sha1WordSwapped(challenge, result);
    for (int i = 0; i < 20; i++) {
        uint8_t v = result[i];
        for (int round = 0; round < 100; round++)
            v = static_cast<uint8_t>(kAuthTable[round] ^ v ^ kGroupKeys[i / 5]);
        result[i] = v ^ kAuthCode[i];
    }
    static const char kHex[] = "0123456789ABCDEF";
    for (int i = 0; i < 20; i++) {
        out[i * 2] = kHex[result[i] >> 4];
        out[i * 2 + 1] = kHex[result[i] & 15];
    }
    out[40] = '\0';
}

static void GenerateGpci(char out[101], const char *seed, uint32_t factor)
{
    uint8_t t[20];
    Sha1WordSwapped(seed, t);
    for (int i = 0; i < 20; i++) {
        uint8_t v = t[i];
        uint8_t a = v & 3, b = (v >> 2) & 3, c = (v >> 4) & 3, d = v >> 6;
        uint8_t lo = a > b ? static_cast<uint8_t>((a << 2) | b) : static_cast<uint8_t>((b << 2) | a);
        uint8_t hi = c > d ? static_cast<uint8_t>((c << 2) | d) : static_cast<uint8_t>((d << 2) | c);
        t[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    uint8_t product[24] = {0};
    uint64_t carry = 0;
    for (int i = 19; i >= 0; i--) {
        uint64_t cur = static_cast<uint64_t>(t[i]) * factor + carry;
        product[i + 4] = static_cast<uint8_t>(cur);
        carry = cur >> 8;
    }
    for (int i = 3; i >= 0; i--) {
        product[i] = static_cast<uint8_t>(carry);
        carry >>= 8;
    }
    static const char kHex[] = "0123456789ABCDEF";
    char *p = out;
    bool started = false;
    for (int i = 0; i < 24; i++) {
        uint8_t nib[2] = {static_cast<uint8_t>(product[i] >> 4), static_cast<uint8_t>(product[i] & 15)};
        for (int n = 0; n < 2; n++) {
            if (started || nib[n]) {
                *p++ = kHex[nib[n]];
                started = true;
            }
        }
    }
    if (!started)
        *p++ = '0';
    *p = '\0';
}

static bool ReadText8(RakNet::BitStream &bs, std::string &out, int maxLen = 255)
{
    uint8_t len = 0;
    if (!bs.Read(len) || len > maxLen)
        return false;
    std::vector<char> buf(len + 1, 0);
    if (len > 0 && !bs.Read(buf.data(), len))
        return false;
    buf[len] = '\0';
    out.assign(buf.data());
    return true;
}

static std::string ReadPackedText(RakNet::BitStream &bs, int maxLen)
{
    std::vector<char> buf(maxLen + 1, 0);
    StringCompressor::Instance()->DecodeString(buf.data(), maxLen, &bs);
    buf[maxLen] = '\0';
    return std::string(buf.data());
}

static void WriteText8(RakNet::BitStream &bs, const char *text)
{
    uint8_t len = static_cast<uint8_t>(std::min<size_t>(strlen(text), 255));
    bs.Write(len);
    if (len > 0)
        bs.Write(text, len);
}

static void WriteLongText(RakNet::BitStream &bs, const char *text)
{
    uint32_t len = static_cast<uint32_t>(strlen(text));
    bs.Write(len);
    if (len > 0)
        bs.Write(text, len);
}

static void ReadNormQuat(RakNet::BitStream &bs, QuatPacked &q)
{
    bool bW = false, bX = false, bY = false, bZ = false;
    uint16_t x = 0, y = 0, z = 0;
    bs.Read(bW); bs.Read(bX); bs.Read(bY); bs.Read(bZ);
    bs.Read(x); bs.Read(y); bs.Read(z);
    q.x = static_cast<float>(x * (1.0 / 65535.0));
    q.y = static_cast<float>(y * (1.0 / 65535.0));
    q.z = static_cast<float>(z * (1.0 / 65535.0));
    if (bX) q.x = -q.x;
    if (bY) q.y = -q.y;
    if (bZ) q.z = -q.z;
    double rest = 1.0 - double(q.x) * q.x - double(q.y) * q.y - double(q.z) * q.z;
    q.w = static_cast<float>(std::sqrt(rest > 0.0 ? rest : 0.0));
    if (bW) q.w = -q.w;
}

static float QuatToHeadingRad(const QuatPacked &q)
{
    float siny = 2.0f * (q.w * q.z + q.x * q.y);
    float cosy = 1.0f - 2.0f * (q.y * q.y + q.z * q.z);
    return std::atan2(siny, cosy);
}

static void ReadPackedVector(RakNet::BitStream &bs, Vec3Packed &v)
{
    float mag = 0.0f;
    bs.Read(mag);
    if (!(mag > 0.00001f)) {
        v.x = v.y = v.z = 0.0f;
        return;
    }
    uint16_t x = 0, y = 0, z = 0;
    bs.Read(x); bs.Read(y); bs.Read(z);
    v.x = (static_cast<float>(x) * (1.0f / 32767.5f) - 1.0f) * mag;
    v.y = (static_cast<float>(y) * (1.0f / 32767.5f) - 1.0f) * mag;
    v.z = (static_cast<float>(z) * (1.0f / 32767.5f) - 1.0f) * mag;
}

static void ReadHealthArmour(RakNet::BitStream &bs, uint8_t &h, uint8_t &a)
{
    uint8_t both = 0;
    bs.Read(both);
    uint8_t lo = both & 15, hi = both >> 4;
    a = (lo == 15) ? 100 : static_cast<uint8_t>(lo * 7);
    h = (hi == 15) ? 100 : static_cast<uint8_t>(hi * 7);
}

static bool ReadSpawnInfoDL(RakNet::BitStream &bs, float pos[3], float &rot, int &skin, int &customSkin)
{
    uint8_t byteTeam = 0, unk = 0;
    int32_t iSkin = 0, iCustom = 0;
    if (!bs.Read(byteTeam) || !bs.Read(iSkin) || !bs.Read(iCustom) || !bs.Read(unk))
        return false;
    if (!bs.Read(pos[0]) || !bs.Read(pos[1]) || !bs.Read(pos[2]) || !bs.Read(rot))
        return false;
    skin = iSkin;
    customSkin = iCustom;
    return std::isfinite(pos[0]) && std::isfinite(pos[1]) && std::isfinite(pos[2]) && std::isfinite(rot);
}

static std::string ResolveHostIPv4(const std::string &host)
{
    struct in_addr addr;
    if (inet_pton(AF_INET, host.c_str(), &addr) == 1)
        return host;
    struct addrinfo hints;
    std::memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    struct addrinfo *res = nullptr;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || !res)
        return "";
    char ipBuf[INET_ADDRSTRLEN] = {0};
    struct sockaddr_in *sin = reinterpret_cast<struct sockaddr_in *>(res->ai_addr);
    const char *ok = inet_ntop(AF_INET, &sin->sin_addr, ipBuf, sizeof(ipBuf));
    freeaddrinfo(res);
    return ok ? std::string(ipBuf) : std::string();
}

static std::string CleanText(const std::string &in)
{
    std::string out;
    out.reserve(in.size());
    for (char c : in) {
        if (c != '\r')
            out.push_back(c);
    }
    return out;
}

static std::string ModelFilePath(const std::string &dir, int fileType, uint32_t crc)
{
    char name[64];
    std::snprintf(name, sizeof(name), "/0x%08X.%s", crc, fileType == 2 ? "txd" : "dff");
    return dir + name;
}

static bool FileExistsNonEmpty(const std::string &path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0 && st.st_size > 0;
}

struct ChatEntry {
    uint32_t color;
    std::string text;
};

struct DlModelReq {
    int fileType; // 1=DFF, 2=TXD
    uint32_t crc;
    uint32_t size;
};

struct OutMsg {
    enum Kind {
        CHAT, COMMAND, SPAWN, REQUEST_CLASS, DIALOG_RESPONSE,
        CLIENT_CHECK, REQUEST_MODEL_FILE, MODELS_COMPLETE, REQUEST_SCORES,
        ONFOOT, INCAR, DEATH, ENTER_VEHICLE, EXIT_VEHICLE, CLICK_TEXTDRAW,
        CLICK_PLAYER, DAMAGE, AIM_SYNC, BULLET_SYNC, INTERIOR_CHANGE, PICKUP_PICKUP,
        VEHICLE_DAMAGE, SPECTATING_SYNC
    } kind;
    std::string text;
    int classId = 0;
    int dialogId = 0;
    int button = 0;
    int listItem = 0;
    uint8_t checkType = 0;
    uint32_t checkArg = 0;
    uint8_t checkResult = 0;
    int reqFileType = 0;
    uint32_t reqCrc = 0;
    OnFootSyncWire onfoot;
    InCarSyncWire incar;
    int a = 0, b = 0, c = 0, d = 0;
    uint32_t u1 = 0, u2 = 0;
    float f = 0.0f;
    float vec1[3] = {0, 0, 0};
    float vec2[3] = {0, 0, 0};
    float vec3[3] = {0, 0, 0};
};

struct PlayerMeta {
    SampDlRemotePlayer net;
    int score = 0;
    int ping = 0;
    uint32_t bubbleExpireMs = 0;
};

static std::mutex g_lock;
static std::atomic<bool> g_running(false);
static std::atomic<bool> g_stop(false);
static std::thread g_thread;
static RakClientInterface *g_client = nullptr;
static std::string g_host, g_nick, g_pass, g_cacheDir = ".samp_cache/models";
static int g_port = 7777;
static SampDlState g_state;
static SampDlDialog g_dialog;
static SampDlDownloadTask g_dlTask;
static std::deque<ChatEntry> g_chat;
static std::deque<SampDlKillEntry> g_kills;
static std::deque<OutMsg> g_outQueue;
static std::map<int, PlayerMeta> g_players;
static std::map<int, SampDlRemoteVehicle> g_vehicles;
static std::map<int, SampDlObject> g_objects;
static std::map<int, SampDlPickup> g_pickups;
static std::map<int, SampDlLabel> g_labels;
static std::map<int, SampDlTextDraw> g_textDraws;
static std::map<int, SampDlGangZone> g_gangZones;
static std::map<int, SampDlMapIcon> g_mapIcons;
static std::map<int, SampDlActor> g_actors;
static std::map<int, SampDlAttachedObject> g_attached; // key playerId*10+slot
static std::deque<uint32_t> g_killExpireMs;
static std::map<int, SampDlCustomModel> g_customModels;
static std::deque<SampDlRemoveBuilding> g_removeBuildings;
static SampDlCheckpoint g_checkpoint;
static SampDlCheckpoint g_raceCheckpoint;

struct DirectDlState {
    bool active = false;
    int fileType = 0;
    uint32_t crc = 0;
    uint32_t downloaded = 0;
    FILE *fp = nullptr;
    std::string tempPath;
    std::string finalPath;
    std::vector<uint8_t> compressed;
};
static DirectDlState g_directDl;

static std::set<uint64_t> g_seenModelKeys;
static std::deque<DlModelReq> g_dlQueue;
static bool g_dlInFlight = false;
static bool g_sentModelsComplete = false;
static bool g_sentInitialClassReq = false;
static bool g_sawModelsInfo = false;
static uint32_t g_initGameMs = 0;
static uint32_t g_lastScoreReqMs = 0;
static uint32_t g_dlAnswerMs = 0;
static int g_dlSilences = 0;

// Per-file 0.3.DL download progress for the UI banner. dlStatus carries it
// tab-separated so the overlay can draw name / percent / bytes / speed:
//   DL1 \t done \t total \t fileName \t bytesDone \t bytesTotal \t bytesPerSec
// The URL path is downloaded in Java, which substitutes its own live
// bytes/speed into the same shape; the direct RakNet path fills them here.
struct DlCurrent {
    bool active = false;
    int fileType = 0;
    uint32_t crc = 0;
    uint32_t size = 0;
    uint32_t bytesDone = 0;
    uint32_t startMs = 0;
};
static DlCurrent g_dlCurrent;

static void UpdateDlStatusLocked()
{
    if (!g_dlCurrent.active) {
        g_state.dlStatus[0] = '\0';
        return;
    }
    uint32_t elapsed = NowMs() - g_dlCurrent.startMs;
    uint32_t perSec = 0;
    if (elapsed >= 300 && g_dlCurrent.bytesDone > 0)
        perSec = static_cast<uint32_t>(
            (static_cast<uint64_t>(g_dlCurrent.bytesDone) * 1000u) / elapsed);
    std::snprintf(g_state.dlStatus, sizeof(g_state.dlStatus),
                  "DL1\t%d\t%d\t0x%08X.%s\t%u\t%u\t%u",
                  g_state.modelsDone, g_state.modelsTotal, g_dlCurrent.crc,
                  g_dlCurrent.fileType == 2 ? "txd" : "dff",
                  g_dlCurrent.bytesDone, g_dlCurrent.size, perSec);
}

static void SetStatusLocked(int connState, const std::string &text)
{
    g_state.connState = connState;
    std::snprintf(g_state.statusText, sizeof(g_state.statusText), "%s", text.c_str());
    fprintf(stderr, "samp-dl: %s\n", g_state.statusText);
}

// Entities carry no interior/virtual-world on the wire: the server streams
// player entities in only for the matching world, so stamp each creation
// with the local world at that moment. Creations before spawn are global
// (all worlds), matching PC where global objects show in every interior/VW.
static void StampWorldLocked(int &interior, int &virtualWorld)
{
    if (g_state.connState >= SAMP_STATE_SPAWNED) {
        interior = g_state.interior;
        virtualWorld = g_state.virtualWorld;
    } else {
        interior = -1;
        virtualWorld = -1;
    }
}

static void PushChatLocked(const std::string &line, uint32_t rgbaColor = 0xFFFFFFFFu)
{
    std::string clean = CleanText(line);
    if (clean.empty())
        return;
    if (clean.size() >= SAMP_DL_CHAT_LINE_LEN)
        clean.resize(SAMP_DL_CHAT_LINE_LEN - 1);
    ChatEntry e;
    e.color = rgbaColor;
    e.text = std::move(clean);
    g_chat.push_back(std::move(e));
    while (g_chat.size() > SAMP_DL_MAX_CHAT_LINES)
        g_chat.pop_front();
    fprintf(stderr, "samp-dl chat: %s\n", g_chat.back().text.c_str());
}

static void FinishAllDownloadsLocked()
{
    g_state.isDownloading = 0;
    g_dlCurrent.active = false;
    g_state.dlStatus[0] = '\0';
    g_dlInFlight = false;
    g_dlTask.active = 0;
    if (!g_sentModelsComplete) {
        g_sentModelsComplete = true;
        fprintf(stderr, "samp-dl: All 0.3.DL models finished (%d/%d), sending RPC_RequestsComplete\n",
                g_state.modelsDone, g_state.modelsTotal);
        OutMsg m;
        m.kind = OutMsg::MODELS_COMPLETE;
        g_outQueue.push_back(std::move(m));
    }
}

static void PumpDownloadQueueLocked()
{
    if (g_dlInFlight)
        return;
    // Wait for InitGame (CONNECTED) before finishing/requesting models (exact PC order)
    if (g_state.connState < SAMP_STATE_CONNECTED)
        return;
    if (g_dlQueue.empty()) {
        if (g_sawModelsInfo || g_state.modelsTotal > 0)
            FinishAllDownloadsLocked();
        return;
    }
    DlModelReq req = g_dlQueue.front();
    g_dlQueue.pop_front();
    std::string path = ModelFilePath(g_cacheDir, req.fileType, req.crc);
    if (FileExistsNonEmpty(path)) {
        g_state.modelsDone++;
        g_dlCurrent = {true, req.fileType, req.crc, req.size, req.size, NowMs()};
        UpdateDlStatusLocked();
        PumpDownloadQueueLocked();
        return;
    }
    g_dlInFlight = true;
    g_dlAnswerMs = NowMs();
    g_state.isDownloading = 1;
    g_dlCurrent = {true, req.fileType, req.crc, req.size, 0, NowMs()};
    UpdateDlStatusLocked();
    OutMsg m;
    m.kind = OutMsg::REQUEST_MODEL_FILE;
    m.reqFileType = req.fileType;
    m.reqCrc = req.crc;
    g_outQueue.push_back(std::move(m));
}

static void SendClientJoin(uint32_t serverChallenge)
{
    if (!g_client)
        return;
    char gpci[101] = {0};
    GenerateGpci(gpci, "ShY-PC-0.3.DL-R1-Android", 1001);
    uint32_t challenge = serverChallenge ^ NETGAME_VERSION_DL;

    RakNet::BitStream bs;
    bs.Write(NETGAME_VERSION_DL);
    bs.Write(static_cast<uint8_t>(1));
    WriteText8(bs, g_nick.c_str());
    bs.Write(challenge);
    WriteText8(bs, gpci);
    WriteText8(bs, NETGAME_CLIENT_VERSION_DL);
    bs.Write(challenge);

    char rpcId = static_cast<char>(RPC_ClientJoin);
    g_client->RPC(&rpcId, &bs, HIGH_PRIORITY, RELIABLE_ORDERED, 0, false);

    std::lock_guard<std::mutex> lock(g_lock);
    SetStatusLocked(SAMP_STATE_AWAIT_JOIN, "Connected. Joining the game...");
}

// ---- Incoming RPC handlers ----

static void OnRpcInitGame(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    bool bZoneNames, bUseCJWalk, bAllowWeapons, bLimitChat, bStuntBonus, bDisableEnter, bNameTagLOS = false, bManualVeh;
    float fChatRadius = 0, fNameTagDist = 70.0f, fGravity = 0.008f;
    int32_t nSpawns = 0, nMarkers = 0, nDeathMoney = 0, nOnfootRate = 40, nIncarRate = 40, nFiringRate = 40, nMult = 10, nLagComp = 0;
    uint16_t myId = 0;
    bool bShowTags = true, bLan = false, bInstagib = false;
    uint8_t nHour = 12, nWeather = 1;
    std::string hostName;

    bs.Read(bZoneNames); bs.Read(bUseCJWalk); bs.Read(bAllowWeapons); bs.Read(bLimitChat);
    bs.Read(fChatRadius); bs.Read(bStuntBonus); bs.Read(fNameTagDist); bs.Read(bDisableEnter);
    bs.Read(bNameTagLOS); bs.Read(bManualVeh); bs.Read(nSpawns); bs.Read(myId);
    bs.Read(bShowTags); bs.Read(nMarkers); bs.Read(nHour); bs.Read(nWeather);
    bs.Read(fGravity); bs.Read(bLan); bs.Read(nDeathMoney); bs.Read(bInstagib);
    bs.Read(nOnfootRate); bs.Read(nIncarRate); bs.Read(nFiringRate); bs.Read(nMult); bs.Read(nLagComp);
    ReadText8(bs, hostName, 127);

    std::lock_guard<std::mutex> lock(g_lock);
    g_initGameMs = NowMs();
    g_state.playerId = myId;
    g_state.showNameTags = bShowTags ? 1 : 0;
    g_state.nameTagLOS = bNameTagLOS ? 1 : 0;
    g_state.nameTagDrawDist = (std::isfinite(fNameTagDist) && fNameTagDist > 5.0f) ? fNameTagDist : 70.0f;
    g_state.applyWeather = 1;
    g_state.setWeather = nWeather;
    g_state.applyTime = 1;
    g_state.setHour = nHour;
    g_state.setMinute = 0;
    if (std::isfinite(fGravity) && fGravity > 0.0f && fGravity < 1.0f) {
        g_state.applyGravity = 1;
        g_state.setGravity = fGravity;
    }
    std::snprintf(g_state.hostName, sizeof(g_state.hostName), "%s", hostName.c_str());
    SetStatusLocked(SAMP_STATE_CONNECTED, hostName + " (ID " + std::to_string(myId) + ")");
    PushChatLocked("Connected to " + hostName, 0xA9C4E4FFu);

    PlayerMeta &self = g_players[myId];
    self.net.active = 1;
    self.net.streamed = 0;
    self.net.playerId = myId;
    self.net.inVehicleId = -1;
    self.net.color = 0xFFFFFFFFu;
    std::snprintf(self.net.name, sizeof(self.net.name), "%s", g_nick.c_str());

    // Now that InitGame completed, pump any ModelInfo that arrived early (exact PC order)
    if (g_sawModelsInfo)
        PumpDownloadQueueLocked();
}

static void OnRpcClientMessage(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint32_t color = 0xFFFFFFFFu, len = 0;
    if (!bs.Read(color) || !bs.Read(len) || len >= 256) return;
    std::vector<char> buf(len + 1, 0);
    if (len > 0 && !bs.Read(buf.data(), len)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    PushChatLocked(buf.data(), color);
}

static void OnRpcChat(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t pid = 0;
    std::string text;
    if (!bs.Read(pid) || !ReadText8(bs, text, 200)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    std::string who = std::to_string(pid);
    uint32_t col = 0xFFFFFFFFu;
    auto it = g_players.find(pid);
    if (it != g_players.end()) {
        if (it->second.net.name[0]) who = it->second.net.name;
        col = it->second.net.color;
    }
    PushChatLocked(who + " (" + std::to_string(pid) + "): " + text, col);
}

static void OnRpcChatBubble(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t pid = 0;
    uint32_t col = 0xFFFFFFFFu, durMs = 5000;
    float dist = 30.0f;
    std::string text;
    if (!bs.Read(pid) || !bs.Read(col) || !bs.Read(dist) || !bs.Read(durMs) || !ReadText8(bs, text, 144))
        return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_players.find(pid);
    if (it != g_players.end()) {
        it->second.net.bubbleColor = col;
        it->second.bubbleExpireMs = NowMs() + std::min<uint32_t>(durMs, 30000);
        std::snprintf(it->second.net.bubble, sizeof(it->second.net.bubble), "%s", text.c_str());
    }
}

static void OnRpcDeathMessage(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t killer = 0xFFFF, victim = 0xFFFF;
    uint8_t weapon = 0;
    if (!bs.Read(killer) || !bs.Read(victim) || !bs.Read(weapon)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    SampDlKillEntry ke;
    std::memset(&ke, 0, sizeof(ke));
    ke.weapon = weapon;
    ke.killerColor = 0xFFFFFFFFu;
    ke.victimColor = 0xFFFFFFFFu;
    if (killer != 0xFFFF) {
        auto it = g_players.find(killer);
        if (it != g_players.end()) {
            std::snprintf(ke.killer, sizeof(ke.killer), "%s", it->second.net.name);
            ke.killerColor = it->second.net.color;
        }
    }
    if (victim != 0xFFFF) {
        auto it = g_players.find(victim);
        if (it != g_players.end()) {
            std::snprintf(ke.victim, sizeof(ke.victim), "%s", it->second.net.name);
            ke.victimColor = it->second.net.color;
        }
    }
    g_kills.push_front(ke);
    g_killExpireMs.push_front(NowMs() + 6000);
    while (g_kills.size() > SAMP_DL_MAX_KILLFEED) {
        g_kills.pop_back();
        g_killExpireMs.pop_back();
    }
}

static void OnRpcRequestClass(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint8_t outcome = 0;
    float pos[3] = {0}, rot = 0.0f;
    int skin = 0, customSkin = 0;
    if (!bs.Read(outcome) || !ReadSpawnInfoDL(bs, pos, rot, skin, customSkin)) {
        fprintf(stderr, "samp-dl: RequestClass reply parse failed (bits=%d)\n", p->numberOfBitsOfData);
        return;
    }
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.hasSpawnInfo = 1;
    g_state.spawnSeq++;
    g_state.spawnPos[0] = pos[0]; g_state.spawnPos[1] = pos[1]; g_state.spawnPos[2] = pos[2];
    g_state.spawnRot = rot; g_state.spawnSkin = skin; g_state.spawnCustomSkin = customSkin;
    fprintf(stderr, "samp-dl: RequestClass reply outcome=%u skin=%d custom=%d pos=(%.1f,%.1f,%.1f)\n",
            outcome, skin, customSkin, pos[0], pos[1], pos[2]);
}

static void OnRpcSetSpawnInfo(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    float pos[3] = {0}, rot = 0.0f;
    int skin = 0, customSkin = 0;
    if (!ReadSpawnInfoDL(bs, pos, rot, skin, customSkin)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.hasSpawnInfo = 1;
    g_state.spawnSeq++;
    g_state.spawnPos[0] = pos[0]; g_state.spawnPos[1] = pos[1]; g_state.spawnPos[2] = pos[2];
    g_state.spawnRot = rot; g_state.spawnSkin = skin; g_state.spawnCustomSkin = customSkin;
}

static void OnRpcSetPlayerName(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t pid = 0; uint8_t status = 0; std::string name;
    if (!bs.Read(pid) || !ReadText8(bs, name, 24) || !bs.Read(status)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    if (status == 1 || pid == g_state.playerId) {
        PlayerMeta &pm = g_players[pid];
        pm.net.active = 1; pm.net.playerId = pid;
        std::snprintf(pm.net.name, sizeof(pm.net.name), "%s", name.c_str());
    }
}

static void OnRpcSetPlayerColor(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t pid = 0; uint32_t col = 0;
    if (!bs.Read(pid) || !bs.Read(col)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_players.find(pid);
    if (it != g_players.end()) it->second.net.color = col;
}

static void OnRpcUpdateScoresPings(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    std::lock_guard<std::mutex> lock(g_lock);
    while (bs.GetNumberOfUnreadBits() >= 80) {
        uint16_t pid = 0;
        int32_t score = 0;
        int32_t ping = 0;
        if (!bs.Read(pid) || !bs.Read(score) || !bs.Read(ping)) break;
        auto it = g_players.find(pid);
        if (it != g_players.end()) {
            it->second.score = score;
            it->second.ping = ping;
        }
    }
}

static void OnRpcSetPlayerPos(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    float x = 0, y = 0, z = 0;
    if (!bs.Read(x) || !bs.Read(y) || !bs.Read(z) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyPos = 1; g_state.applyPosFindZ = 0;
    g_state.setPos[0] = x; g_state.setPos[1] = y; g_state.setPos[2] = z;
}

static void OnRpcSetPlayerPosFindZ(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    float x = 0, y = 0, z = 0;
    if (!bs.Read(x) || !bs.Read(y) || !bs.Read(z) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyPos = 1; g_state.applyPosFindZ = 1;
    g_state.setPos[0] = x; g_state.setPos[1] = y; g_state.setPos[2] = z;
}

static void OnRpcSetPlayerFacingAngle(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    float a = 0; if (!bs.Read(a) || !std::isfinite(a)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyRot = 1; g_state.setRot = a;
}

static void OnRpcSetPlayerHealth(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    float hp = 0; if (!bs.Read(hp) || !std::isfinite(hp)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyHealth = 1; g_state.setHealth = hp;
}

static void OnRpcSetPlayerArmour(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    float ar = 0; if (!bs.Read(ar) || !std::isfinite(ar)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyArmour = 1; g_state.setArmour = ar;
}

static void OnRpcTogglePlayerControllable(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint8_t ctrl = 1; if (!bs.Read(ctrl)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyControllable = 1; g_state.controllable = ctrl ? 1 : 0;
}

static void OnRpcSetPlayerInterior(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint8_t i = 0; if (!bs.Read(i)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyInterior = 1; g_state.setInterior = i;
    g_state.interior = i;
}

static void OnRpcSetPlayerCameraPos(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    float x = 0, y = 0, z = 0;
    if (!bs.Read(x) || !bs.Read(y) || !bs.Read(z) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyCamPos = 1; g_state.camPos[0] = x; g_state.camPos[1] = y; g_state.camPos[2] = z;
}

static void OnRpcSetPlayerCameraLookAt(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    float x = 0, y = 0, z = 0; uint8_t style = 2;
    if (!bs.Read(x) || !bs.Read(y) || !bs.Read(z) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return;
    bs.Read(style);
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyCamLook = 1; g_state.camLook[0] = x; g_state.camLook[1] = y; g_state.camLook[2] = z; g_state.camLookStyle = style;
}

static void OnRpcSetCameraBehindPlayer(RPCParameters *)
{
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyCamBehind = 1;
    g_state.applyCamAttach = 1;
    g_state.camAttachObjectId = -1;
}

static void OnRpcAttachCameraToObject(RPCParameters *p)
{
    // AttachCameraToObject / AttachCameraToPlayerObject share RPC 81 with a
    // single object id; the camera then follows that object every frame.
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t oid = 0xFFFF;
    if (!bs.Read(oid)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyCamAttach = 1;
    g_state.camAttachObjectId = (oid == 0xFFFF) ? -1 : (int)oid;
}

static void OnRpcInterpolateCamera(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    bool bMove = false;
    Vec3Packed from = {0}, to = {0};
    int32_t timeMs = 0;
    uint8_t mode = 2;
    if (!bs.Read(bMove) ||
        !bs.Read(from.x) || !bs.Read(from.y) || !bs.Read(from.z) ||
        !bs.Read(to.x) || !bs.Read(to.y) || !bs.Read(to.z) ||
        !bs.Read(timeMs) || !bs.Read(mode)) return;
    if (!std::isfinite(from.x) || !std::isfinite(from.y) || !std::isfinite(from.z) ||
        !std::isfinite(to.x) || !std::isfinite(to.y) || !std::isfinite(to.z)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    if (bMove) {
        g_state.applyInterpMove = 1;
        g_state.interpMoveFrom[0] = from.x; g_state.interpMoveFrom[1] = from.y; g_state.interpMoveFrom[2] = from.z;
        g_state.interpMoveTo[0] = to.x; g_state.interpMoveTo[1] = to.y; g_state.interpMoveTo[2] = to.z;
        g_state.interpMoveTime = timeMs > 0 ? timeMs : 1000;
        g_state.interpMoveMode = mode;
    } else {
        g_state.applyInterpTrack = 1;
        g_state.interpTrackFrom[0] = from.x; g_state.interpTrackFrom[1] = from.y; g_state.interpTrackFrom[2] = from.z;
        g_state.interpTrackTo[0] = to.x; g_state.interpTrackTo[1] = to.y; g_state.interpTrackTo[2] = to.z;
        g_state.interpTrackTime = timeMs > 0 ? timeMs : 1000;
        g_state.interpTrackMode = mode;
    }
}

static void OnRpcTogglePlayerSpectating(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint32_t toggle = 0;
    if (!bs.Read(toggle)) {
        uint8_t t8 = 0;
        if (!bs.Read(t8)) return;
        toggle = t8;
    }
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.spectating = toggle ? 1 : 0;
    fprintf(stderr, "samp-dl: TogglePlayerSpectating(%d)\n", g_state.spectating);
}

static void OnRpcGivePlayerMoney(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    int32_t amt = 0; if (!bs.Read(amt)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyMoneyDelta = 1; g_state.moneyDelta += amt;
}

static void OnRpcResetPlayerMoney(RPCParameters *)
{
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyMoneySet = 1; g_state.applyMoneyDelta = 0; g_state.moneyDelta = 0;
}

static void OnRpcResetPlayerWeapons(RPCParameters *)
{
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyResetWeapons = 1; g_state.giveWeaponCount = 0;
}

static void OnRpcGivePlayerWeapon(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    int32_t wep = 0, ammo = 0;
    if (!bs.Read(wep) || !bs.Read(ammo)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_state.giveWeaponCount < 16) {
        g_state.giveWeaponId[g_state.giveWeaponCount] = wep;
        g_state.giveWeaponAmmo[g_state.giveWeaponCount] = ammo;
        g_state.giveWeaponCount++;
    }
}

static void OnRpcSetPlayerArmedWeapon(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    int32_t wep = 0; if (!bs.Read(wep)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyArmedWeapon = 1; g_state.armedWeapon = wep;
}

static void OnRpcPutPlayerInVehicle(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t vid = 0; uint8_t seat = 0;
    if (!bs.Read(vid) || !bs.Read(seat)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyPutVehicle = 1; g_state.putVehicleId = vid; g_state.putVehicleSeat = seat;
}

static void OnRpcRemovePlayerFromVehicle(RPCParameters *)
{
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyRemoveVehicle = 1;
}

static void OnRpcDisplayGametext(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    int32_t style = 0, timeMs = 0, len = 0;
    if (!bs.Read(style) || !bs.Read(timeMs) || !bs.Read(len) || len <= 0 || len > 200) return;
    std::vector<char> buf(len + 1, 0);
    if (!bs.Read(buf.data(), len)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.gameTextStyle = style; g_state.gameTextTimeMs = timeMs; g_state.gameTextSeq++;
    std::snprintf(g_state.gameText, sizeof(g_state.gameText), "%s", buf.data());
}

static void OnRpcSetPlayerSkin(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t id = 0; int32_t model = 0, custom = 0;
    if (!bs.Read(id) || !bs.Read(model) || !bs.Read(custom)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    if (id == g_state.playerId) {
        g_state.applySkin = 1; g_state.setSkin = model; g_state.setCustomSkin = custom;
    } else {
        auto it = g_players.find(id);
        if (it != g_players.end()) {
            it->second.net.skin = model;
            it->second.net.customSkin = custom;
        }
    }
}

static void OnRpcSetWorldTime(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint8_t h = 0; if (!bs.Read(h)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyTime = 1; g_state.setHour = h; g_state.setMinute = 0;
}

static void OnRpcSetPlayerTime(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint8_t h = 0, m = 0; if (!bs.Read(h) || !bs.Read(m)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyTime = 1; g_state.setHour = h; g_state.setMinute = m;
}

static void OnRpcSetWeather(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint8_t w = 0; if (!bs.Read(w)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyWeather = 1; g_state.setWeather = w;
}

static void OnRpcSetGravity(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    float g = 0; if (!bs.Read(g) || !std::isfinite(g)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyGravity = 1; g_state.setGravity = g;
}

static void OnRpcShowDialog(RPCParameters *p)
{
    fprintf(stderr, "samp-dl: ShowDialog RAW bits=%d\n", p->numberOfBitsOfData);
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    int16_t id = 0; uint8_t style = 0;
    std::string caption, btn1, btn2, info;
    if (!bs.Read(id) || !bs.Read(style)) {
        fprintf(stderr, "samp-dl: ShowDialog header read failed\n");
        return;
    }
    ReadText8(bs, caption); ReadText8(bs, btn1); ReadText8(bs, btn2);
    info = ReadPackedText(bs, 4096);

    std::lock_guard<std::mutex> lock(g_lock);
    if (id < 0) {
        g_dialog.active = 0; g_dialog.seq++;
        return;
    }
    g_dialog.active = 1; g_dialog.seq++; g_dialog.dialogId = id; g_dialog.style = style;
    std::snprintf(g_dialog.caption, sizeof(g_dialog.caption), "%s", caption.c_str());
    std::snprintf(g_dialog.button1, sizeof(g_dialog.button1), "%s", btn1.c_str());
    std::snprintf(g_dialog.button2, sizeof(g_dialog.button2), "%s", btn2.c_str());
    std::snprintf(g_dialog.info, sizeof(g_dialog.info), "%s", CleanText(info).c_str());
    fprintf(stderr, "samp-dl: ShowDialog id=%d style=%d caption=%s infoLen=%zu isDl=%d\n",
            id, style, caption.c_str(), info.size(), g_state.isDownloading);
}

static void OnRpcServerJoin(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t pid = 0; uint32_t col = 0xFFFFFFFFu; uint8_t npc = 0; std::string name;
    if (!bs.Read(pid) || !bs.Read(col) || !bs.Read(npc) || !ReadText8(bs, name, 24)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    PlayerMeta &pm = g_players[pid];
    pm.net.active = 1; pm.net.playerId = pid; pm.net.color = col;
    std::snprintf(pm.net.name, sizeof(pm.net.name), "%s", name.c_str());
    g_state.playerCount = static_cast<int>(g_players.size());
}

static void OnRpcServerQuit(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t pid = 0; uint8_t reason = 0;
    if (!bs.Read(pid)) return;
    bs.Read(reason);
    std::lock_guard<std::mutex> lock(g_lock);
    g_players.erase(pid);
    g_state.playerCount = static_cast<int>(g_players.size());
}

static void OnRpcWorldPlayerAdd(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t pid = 0; uint8_t team = 0, fight = 0; int32_t skin = 0, customSkin = 0;
    float pos[3] = {0}, rot = 0.0f; uint32_t col = 0xFFFFFFFFu;
    if (!bs.Read(pid) || !bs.Read(team) || !bs.Read(skin) || !bs.Read(customSkin)) return;
    if (!bs.Read(pos[0]) || !bs.Read(pos[1]) || !bs.Read(pos[2]) || !bs.Read(rot)) return;
    bs.Read(col); bs.Read(fight);
    if (!std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2]) || !std::isfinite(rot)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    PlayerMeta &pm = g_players[pid];
    pm.net.active = 1; pm.net.streamed = 1; pm.net.playerId = pid;
    pm.net.skin = skin; pm.net.customSkin = customSkin; pm.net.color = col;
    pm.net.pos[0] = pos[0]; pm.net.pos[1] = pos[1]; pm.net.pos[2] = pos[2];
    pm.net.fightingStyle = fight ? fight : 4;
    pm.net.headingRad = rot * (3.14159265f / 180.0f);
    pm.net.inVehicleId = -1;
    pm.net.seatId = 0;
    pm.net.health = 100; pm.net.dirtyPos = 1; pm.net.lastSyncMs = NowMs();
}

static void OnRpcWorldPlayerRemove(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t pid = 0; if (!bs.Read(pid)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_players.find(pid);
    if (it != g_players.end()) it->second.net.streamed = 0;
}

static void OnRpcWorldVehicleAdd(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    NewVehicleWire v; std::memset(&v, 0, sizeof(v));
    if (!bs.Read(reinterpret_cast<char *>(&v), sizeof(v))) return;
    if (v.iVehicleType < 400 || v.iVehicleType > 611) return;
    if (!std::isfinite(v.vecPos.x) || !std::isfinite(v.vecPos.y) || !std::isfinite(v.vecPos.z) || !std::isfinite(v.fRotation)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    SampDlRemoteVehicle &rv = g_vehicles[v.vehicleId];
    rv.active = 1; rv.vehicleId = v.vehicleId; rv.model = v.iVehicleType;
    rv.pos[0] = v.vecPos.x; rv.pos[1] = v.vecPos.y; rv.pos[2] = v.vecPos.z;
    rv.headingRad = v.fRotation * (3.14159265f / 180.0f);
    rv.health = std::isfinite(v.fHealth) ? v.fHealth : 1000.0f;
    rv.driverId = -1;
    rv.color1 = v.cColor1 >= 0 ? v.cColor1 : v.aColor1;
    rv.color2 = v.cColor2 >= 0 ? v.cColor2 : v.aColor2;
    rv.dirtyPos = 1;
    rv.doorDamage = v.dwDoorDamageStatus;
    rv.panelDamage = v.dwPanelDamageStatus;
    rv.lightDamage = v.byteLightDamageStatus;
    rv.tireDamage = v.byteTireDamageStatus;
    // Wire encoding: mod slot byte 0 = empty, else component id = byte + 999
    // (so component 1000 survives); paintjob byte 0 = none, else index + 1.
    for (int i = 0; i < 14; i++)
        rv.mods[i] = v.byteModSlots[i] ? (int)v.byteModSlots[i] + 999 : 0;
    rv.paintjob = (v.bytePaintjob >= 1 && v.bytePaintjob <= 3) ? (int)v.bytePaintjob - 1 : -1;
    rv.interior = v.byteInterior;
    std::memset(rv.params, 0xFF, sizeof(rv.params));
}

static void OnRpcWorldVehicleRemove(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t vid = 0; if (!bs.Read(vid)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_vehicles.erase(vid);
}

static void OnRpcCreateObject(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t oid = 0; int32_t model = 0; Vec3Packed pos = {0}, rot = {0}; float drawDist = 0;
    if (!bs.Read(oid) || !bs.Read(model) ||
        !bs.Read(pos.x) || !bs.Read(pos.y) || !bs.Read(pos.z) ||
        !bs.Read(rot.x) || !bs.Read(rot.y) || !bs.Read(rot.z) ||
        !bs.Read(drawDist)) return;
    // Accept both stock objects (1..19999) AND 0.3.DL custom objects (-1000..-30000)!
    bool validModel = (model > 0 && model < 20000) || (model <= -1000 && model >= -30000);
    if (!validModel || !std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_objects.size() >= SAMP_DL_MAX_OBJECTS && g_objects.find(oid) == g_objects.end()) return;
    SampDlObject &o = g_objects[oid];
    o = SampDlObject{};
    o.active = 1; o.objectId = oid; o.model = model;
    o.pos[0] = pos.x; o.pos[1] = pos.y; o.pos[2] = pos.z;
    o.rotDeg[0] = rot.x; o.rotDeg[1] = rot.y; o.rotDeg[2] = rot.z;
    o.drawDist = (std::isfinite(drawDist) && drawDist > 0.0f) ? drawDist : 300.0f;
    o.dirty = 1;
    StampWorldLocked(o.interior, o.virtualWorld);
}

static void OnRpcSetObjectPos(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t oid = 0; Vec3Packed pos = {0};
    if (!bs.Read(oid) || !bs.Read(pos.x) || !bs.Read(pos.y) || !bs.Read(pos.z)) return;
    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_objects.find(oid);
    if (it != g_objects.end()) {
        it->second.pos[0] = pos.x; it->second.pos[1] = pos.y; it->second.pos[2] = pos.z;
        it->second.dirty = 1;
    }
}

static void OnRpcSetObjectRot(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t oid = 0; Vec3Packed rot = {0};
    if (!bs.Read(oid) || !bs.Read(rot.x) || !bs.Read(rot.y) || !bs.Read(rot.z)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_objects.find(oid);
    if (it != g_objects.end()) {
        it->second.rotDeg[0] = rot.x; it->second.rotDeg[1] = rot.y; it->second.rotDeg[2] = rot.z;
        it->second.dirty = 1;
    }
}

static void OnRpcDestroyObject(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t oid = 0; if (!bs.Read(oid)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_objects.erase(oid);
}

static void OnRpcMoveObject(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t oid = 0; Vec3Packed origin = {0}, target = {0}, rot = {0}; float speed = 0;
    if (!bs.Read(oid) ||
        !bs.Read(origin.x) || !bs.Read(origin.y) || !bs.Read(origin.z) ||
        !bs.Read(target.x) || !bs.Read(target.y) || !bs.Read(target.z) ||
        !bs.Read(speed)) return;
    bool hasRot = bs.Read(rot.x) && bs.Read(rot.y) && bs.Read(rot.z);
    if (!std::isfinite(target.x) || !std::isfinite(target.y) || !std::isfinite(target.z) || !std::isfinite(speed)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_objects.find(oid);
    if (it != g_objects.end()) {
        it->second.pos[0] = origin.x; it->second.pos[1] = origin.y; it->second.pos[2] = origin.z;
        it->second.moveTarget[0] = target.x; it->second.moveTarget[1] = target.y; it->second.moveTarget[2] = target.z;
        if (hasRot) {
            it->second.moveRotDeg[0] = rot.x; it->second.moveRotDeg[1] = rot.y; it->second.moveRotDeg[2] = rot.z;
        }
        it->second.moveSpeed = speed > 0.01f ? speed : 0.01f;
        it->second.moving = 1;
        it->second.dirty = 1;
    }
}

static void OnRpcStopObject(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t oid = 0; if (!bs.Read(oid)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_objects.find(oid);
    if (it != g_objects.end()) it->second.moving = 0;
}

static void OnRpcCreatePickup(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    int32_t pid = 0, model = 0, type = 0; Vec3Packed pos = {0};
    if (!bs.Read(pid) || !bs.Read(model) || !bs.Read(type) ||
        !bs.Read(pos.x) || !bs.Read(pos.y) || !bs.Read(pos.z)) return;
    if (pid < 0 || !std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_pickups.size() >= SAMP_DL_MAX_PICKUPS && g_pickups.find(pid) == g_pickups.end()) return;
    SampDlPickup &pk = g_pickups[pid];
    pk.active = 1; pk.pickupId = pid; pk.model = model; pk.type = type;
    pk.pos[0] = pos.x; pk.pos[1] = pos.y; pk.pos[2] = pos.z;
    StampWorldLocked(pk.interior, pk.virtualWorld);
}

static void OnRpcDestroyPickup(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    int32_t pid = 0; if (!bs.Read(pid)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_pickups.erase(pid);
}

static void OnRpcSetCheckpoint(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    float x = 0, y = 0, z = 0, radius = 3.0f;
    if (!bs.Read(x) || !bs.Read(y) || !bs.Read(z) || !bs.Read(radius)) return;
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(radius)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_checkpoint.active = 1; g_checkpoint.isRace = 0;
    g_checkpoint.pos[0] = x; g_checkpoint.pos[1] = y; g_checkpoint.pos[2] = z;
    g_checkpoint.radius = radius > 0.2f ? radius : 3.0f;
}

static void OnRpcDisableCheckpoint(RPCParameters *)
{
    std::lock_guard<std::mutex> lock(g_lock);
    g_checkpoint.active = 0;
}

static void OnRpcSetRaceCheckpoint(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint8_t type = 0; float x = 0, y = 0, z = 0, nx = 0, ny = 0, nz = 0, r = 4.0f;
    if (!bs.Read(type) || !bs.Read(x) || !bs.Read(y) || !bs.Read(z) ||
        !bs.Read(nx) || !bs.Read(ny) || !bs.Read(nz) || !bs.Read(r)) return;
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(r)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_raceCheckpoint.active = 1; g_raceCheckpoint.isRace = 1; g_raceCheckpoint.raceType = type;
    g_raceCheckpoint.pos[0] = x; g_raceCheckpoint.pos[1] = y; g_raceCheckpoint.pos[2] = z;
    g_raceCheckpoint.nextPos[0] = nx; g_raceCheckpoint.nextPos[1] = ny; g_raceCheckpoint.nextPos[2] = nz;
    g_raceCheckpoint.radius = r > 0.2f ? r : 4.0f;
}

static void OnRpcDisableRaceCheckpoint(RPCParameters *)
{
    std::lock_guard<std::mutex> lock(g_lock);
    g_raceCheckpoint.active = 0;
}

static void OnRpcRemoveBuilding(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    int32_t modelId = 0; Vec3Packed pos = {0}; float radius = 0;
    if (!bs.Read(modelId) || !bs.Read(pos.x) || !bs.Read(pos.y) || !bs.Read(pos.z) || !bs.Read(radius)) return;
    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z) || !std::isfinite(radius)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_removeBuildings.size() < SAMP_DL_MAX_REMOVE_BUILDINGS) {
        SampDlRemoveBuilding rb;
        rb.modelId = modelId; rb.pos[0] = pos.x; rb.pos[1] = pos.y; rb.pos[2] = pos.z; rb.radius = radius;
        g_removeBuildings.push_back(rb);
    }
}

static void OnRpcEnterVehicle(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t pid = 0, vid = 0; uint8_t pass = 0;
    if (!bs.Read(pid) || !bs.Read(vid) || !bs.Read(pass)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_players.find(pid);
    if (it != g_players.end()) {
        it->second.net.inVehicleId = vid;
        it->second.net.seatId = pass ? 1 : 0;
    }
}

static void OnRpcExitVehicle(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t pid = 0, vid = 0;
    if (!bs.Read(pid) || !bs.Read(vid)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_players.find(pid);
    if (it != g_players.end()) {
        it->second.net.inVehicleId = -1;
        it->second.net.seatId = 0;
    }
}

static void OnRpcCreate3DTextLabel(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t lid = 0, attachedPid = 0xFFFF, attachedVid = 0xFFFF;
    uint32_t col = 0xFFFFFFFFu;
    Vec3Packed pos = {0};
    float dist = 50.0f;
    uint8_t los = 0;
    if (!bs.Read(lid) || !bs.Read(col) ||
        !bs.Read(pos.x) || !bs.Read(pos.y) || !bs.Read(pos.z) ||
        !bs.Read(dist) || !bs.Read(los) || !bs.Read(attachedPid) || !bs.Read(attachedVid)) return;
    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z)) return;
    std::string text = ReadPackedText(bs, 255);
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_labels.size() >= SAMP_DL_MAX_LABELS && g_labels.find(lid) == g_labels.end()) return;
    SampDlLabel &lb = g_labels[lid];
    lb.active = 1; lb.labelId = lid; lb.color = col;
    lb.pos[0] = pos.x; lb.pos[1] = pos.y; lb.pos[2] = pos.z;
    lb.drawDist = dist > 1.0f ? dist : 50.0f;
    lb.testLOS = los;
    lb.attachedPlayerId = attachedPid == 0xFFFF ? -1 : attachedPid;
    lb.attachedVehicleId = attachedVid == 0xFFFF ? -1 : attachedVid;
    StampWorldLocked(lb.interior, lb.virtualWorld);
    std::snprintf(lb.text, sizeof(lb.text), "%s", CleanText(text).c_str());
}

static void OnRpcDestroy3DTextLabel(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t lid = 0; if (!bs.Read(lid)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_labels.erase(lid);
}

static void OnRpcShowTextDraw(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t tid = 0, len = 0;
    TextDrawWire fmt; std::memset(&fmt, 0, sizeof(fmt));
    if (!bs.Read(tid) || !bs.Read(reinterpret_cast<char *>(&fmt), sizeof(fmt)) || !bs.Read(len)) return;
    if (!std::isfinite(fmt.fX) || !std::isfinite(fmt.fY) || len > 512) return;
    std::vector<char> buf(len + 1, 0);
    if (len > 0 && !bs.Read(buf.data(), len)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_textDraws.size() >= SAMP_DL_MAX_TEXTDRAWS && g_textDraws.find(tid) == g_textDraws.end()) return;
    SampDlTextDraw &td = g_textDraws[tid];
    td.active = 1; td.id = tid;
    td.x = fmt.fX; td.y = fmt.fY;
    td.letterW = fmt.fLetterWidth; td.letterH = fmt.fLetterHeight;
    td.letterColor = fmt.dwLetterColor; td.boxColor = fmt.dwBoxColor;
    td.lineWidth = fmt.fLineWidth; td.lineHeight = fmt.fLineHeight;
    td.bgColor = fmt.dwBackgroundColor;
    td.flags = fmt.byteFlags; td.style = fmt.byteStyle;
    td.selectable = fmt.byteSelectable;
    td.shadow = fmt.byteShadow; td.outline = fmt.byteOutline;
    td.modelId = fmt.wModelID;
    td.modelRot[0] = fmt.vecRot.x; td.modelRot[1] = fmt.vecRot.y; td.modelRot[2] = fmt.vecRot.z;
    td.modelZoom = fmt.fZoom;
    td.modelColor1 = fmt.wColor1; td.modelColor2 = fmt.wColor2;
    std::snprintf(td.text, sizeof(td.text), "%s", CleanText(buf.data()).c_str());
}

static void OnRpcTextDrawSetString(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t tid = 0, len = 0;
    if (!bs.Read(tid) || !bs.Read(len) || len > 512) return;
    std::vector<char> buf(len + 1, 0);
    if (len > 0 && !bs.Read(buf.data(), len)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_textDraws.find(tid);
    if (it != g_textDraws.end())
        std::snprintf(it->second.text, sizeof(it->second.text), "%s", CleanText(buf.data()).c_str());
}

static void OnRpcHideTextDraw(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t tid = 0; if (!bs.Read(tid)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_textDraws.erase(tid);
}


static void OnRpcShowGangZone(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    int16_t zid = 0; float minX = 0, minY = 0, maxX = 0, maxY = 0; uint32_t col = 0;
    if (!bs.Read(zid) || !bs.Read(minX) || !bs.Read(minY) || !bs.Read(maxX) || !bs.Read(maxY) || !bs.Read(col)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_gangZones.size() >= SAMP_DL_MAX_GANGZONES && g_gangZones.find(zid) == g_gangZones.end()) return;
    SampDlGangZone &gz = g_gangZones[zid];
    gz.active = 1; gz.zoneId = zid;
    gz.minX = minX; gz.minY = minY; gz.maxX = maxX; gz.maxY = maxY;
    gz.color = col;
}
static void OnRpcHideGangZone(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    int16_t zid = 0; if (!bs.Read(zid)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_gangZones.erase(zid);
}
static void OnRpcFlashGangZone(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    int16_t zid = 0; uint32_t col = 0;
    if (!bs.Read(zid) || !bs.Read(col)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_gangZones.find(zid);
    if (it != g_gangZones.end()) { it->second.flashing = 1; it->second.flashColor = col; }
}
static void OnRpcStopFlashGangZone(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    int16_t zid = 0; if (!bs.Read(zid)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_gangZones.find(zid);
    if (it != g_gangZones.end()) it->second.flashing = 0;
}
static void OnRpcSetPlayerMapIcon(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint8_t slot = 0, marker = 0, style = 0; Vec3Packed pos = {0}; uint32_t col = 0;
    if (!bs.Read(slot) || !bs.Read(pos.x) || !bs.Read(pos.y) || !bs.Read(pos.z) ||
        !bs.Read(marker) || !bs.Read(col) || !bs.Read(style)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    SampDlMapIcon &mi = g_mapIcons[slot];
    mi.active = 1; mi.slot = slot;
    mi.pos[0] = pos.x; mi.pos[1] = pos.y; mi.pos[2] = pos.z;
    mi.markerType = marker; mi.color = col; mi.style = style;
}
static void OnRpcRemovePlayerMapIcon(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint8_t slot = 0; if (!bs.Read(slot)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_mapIcons.erase(slot);
}
static void OnRpcSetPlayerWantedLevel(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint8_t lvl = 0; if (!bs.Read(lvl)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.wantedLevel = lvl > 6 ? 6 : lvl;
}
static void OnRpcSetPlayerFightingStyle(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t pid = 0; uint8_t style = 0;
    if (!bs.Read(pid) || !bs.Read(style)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    if (pid == g_state.playerId) {
        g_state.fightingStyle = style;
    } else {
        auto it = g_players.find(pid);
        if (it != g_players.end()) it->second.net.fightingStyle = style;
    }
}
static void OnRpcPlayAudioStream(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    std::string url; Vec3Packed pos = {0}; float radius = 0; uint8_t usePos = 0;
    if (!ReadText8(bs, url, 255)) return;
    bs.Read(pos.x); bs.Read(pos.y); bs.Read(pos.z); bs.Read(radius); bs.Read(usePos);
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.audioSeq++;
    std::snprintf(g_state.audioUrl, sizeof(g_state.audioUrl), "%s", url.c_str());
    g_state.audioPos[0] = pos.x; g_state.audioPos[1] = pos.y; g_state.audioPos[2] = pos.z;
    g_state.audioRadius = radius; g_state.audioUsePos = usePos;
}
static void OnRpcStopAudioStream(RPCParameters *)
{
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.audioSeq++;
    g_state.audioUrl[0] = '\0';
}
static void OnRpcSpectatePlayer(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t pid = 0; uint8_t mode = 0;
    if (!bs.Read(pid) || !bs.Read(mode)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.spectating = 1;
    g_state.spectateTargetId = pid;
    g_state.spectateIsVehicle = 0;
    g_state.spectateMode = mode;
}
static void OnRpcSpectateVehicle(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t vid = 0; uint8_t mode = 0;
    if (!bs.Read(vid) || !bs.Read(mode)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.spectating = 1;
    g_state.spectateTargetId = vid;
    g_state.spectateIsVehicle = 1;
    g_state.spectateMode = mode;
}
static void OnRpcSetPlayerVirtualWorld(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    int32_t vw = 0; if (!bs.Read(vw)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.virtualWorld = vw;
}
static void OnRpcSetPlayerVelocity(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    Vec3Packed v = {0};
    if (!bs.Read(v.x) || !bs.Read(v.y) || !bs.Read(v.z)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyVelocity = 1;
    g_state.setVelocity[0] = v.x; g_state.setVelocity[1] = v.y; g_state.setVelocity[2] = v.z;
}
static void OnRpcSetPlayerSpecialAction(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint8_t act = 0; if (!bs.Read(act)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applySpecialAction = 1;
    g_state.specialAction = act;
}
static void OnRpcCreateExplosion(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    Vec3Packed pos = {0}; uint32_t type = 0; float radius = 0;
    if (!bs.Read(pos.x) || !bs.Read(pos.y) || !bs.Read(pos.z) || !bs.Read(type) || !bs.Read(radius)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyExplosion = 1;
    g_state.explosionPos[0] = pos.x; g_state.explosionPos[1] = pos.y; g_state.explosionPos[2] = pos.z;
    g_state.explosionType = (int)type;
    g_state.explosionRadius = radius;
}
static void OnRpcSetVehicleParams(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t vid = 0; uint8_t params[16];
    if (!bs.Read(vid) || !bs.Read(reinterpret_cast<char *>(params), 16)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_vehicles.find(vid);
    if (it != g_vehicles.end()) std::memcpy(it->second.params, params, 16);
}
static void OnRpcShowActor(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t aid = 0; uint32_t skin = 0, custom = 0;
    Vec3Packed pos = {0}; float angle = 0, health = 100; uint8_t invuln = 0;
    if (!bs.Read(aid) || !bs.Read(skin) || !bs.Read(custom) ||
        !bs.Read(pos.x) || !bs.Read(pos.y) || !bs.Read(pos.z) ||
        !bs.Read(angle) || !bs.Read(health) || !bs.Read(invuln)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_actors.size() >= SAMP_DL_MAX_ACTORS && g_actors.find(aid) == g_actors.end()) return;
    SampDlActor &ac = g_actors[aid];
    ac.active = 1; ac.actorId = aid; ac.skin = (int)skin; ac.customSkin = (int)custom;
    ac.pos[0] = pos.x; ac.pos[1] = pos.y; ac.pos[2] = pos.z;
    ac.headingDeg = angle; ac.health = health; ac.invulnerable = invuln; ac.dirty = 1;
    StampWorldLocked(ac.interior, ac.virtualWorld);
}
static void OnRpcHideActor(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t aid = 0; if (!bs.Read(aid)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_actors.erase(aid);
}
static void OnRpcSetActorPos(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t aid = 0; Vec3Packed pos = {0};
    if (!bs.Read(aid) || !bs.Read(pos.x) || !bs.Read(pos.y) || !bs.Read(pos.z)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_actors.find(aid);
    if (it != g_actors.end()) {
        it->second.pos[0] = pos.x; it->second.pos[1] = pos.y; it->second.pos[2] = pos.z;
        it->second.dirty = 1;
    }
}
static void OnRpcSetActorFacingAngle(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t aid = 0; float angle = 0;
    if (!bs.Read(aid) || !bs.Read(angle)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_actors.find(aid);
    if (it != g_actors.end()) { it->second.headingDeg = angle; it->second.dirty = 1; }
}
static void OnRpcSetActorHealth(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t aid = 0; float health = 0;
    if (!bs.Read(aid) || !bs.Read(health)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_actors.find(aid);
    if (it != g_actors.end()) it->second.health = health;
}
// Vehicle tuning events (AddVehicleComponent / ChangeVehicleColor /
// ChangeVehiclePaintjob and mod-shop changes by other players) all arrive as
// one SCM event: playerId, event type, then three params. Event 1 = paintjob
// (param1 vehicle, param2 paintjob 0..2, 3+ = remove), 2 = component
// (param1 vehicle, param2 component id), 3 = colour (param1 vehicle,
// param2 colour1, param3 colour2), 4 = enter/exit mod shop (ignored here).
static void OnRpcScmEvent(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t pid = 0;
    int32_t event = 0;
    uint32_t param1 = 0, param2 = 0, param3 = 0;
    if (!bs.Read(pid) || !bs.Read(event) || !bs.Read(param1) ||
        !bs.Read(param2) || !bs.Read(param3)) return;
    (void)pid;
    if (event < 1 || event > 3) return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_vehicles.find((int)param1);
    if (it == g_vehicles.end()) return;
    SampDlRemoteVehicle &rv = it->second;
    if (event == 1) {
        rv.paintjob = (param2 <= 2) ? (int)param2 : -1;
    } else if (event == 2) {
        int component = (int)param2;
        if (component < 1000 || component > 1193) return;
        for (int i = 0; i < 14; i++)
            if (rv.mods[i] == component) return;
        for (int i = 0; i < 14; i++) {
            if (rv.mods[i] == 0) { rv.mods[i] = component; return; }
        }
        // All slots full (stale replaced components): drop the oldest entry;
        // the bridge removes it from the game unless a same-slot part stays.
        std::memmove(&rv.mods[0], &rv.mods[1], sizeof(int) * 13);
        rv.mods[13] = component;
    } else if (event == 3) {
        if (param2 <= 255) rv.color1 = (int)param2;
        if (param3 <= 255) rv.color2 = (int)param3;
    }
}

static void OnRpcRemoveVehicleComponent(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t vid = 0;
    uint32_t component = 0;
    if (!bs.Read(vid) || !bs.Read(component)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_vehicles.find(vid);
    if (it == g_vehicles.end()) return;
    for (int i = 0; i < 14; i++)
        if (it->second.mods[i] == (int)component) it->second.mods[i] = 0;
}

// UpdateVehicleDamageStatus broadcast: vehicle, panels, doors, lights, tires
// (tires byte only present on newer servers).
static void OnRpcDamageVehicle(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t vid = 0;
    uint32_t panels = 0, doors = 0;
    uint8_t lights = 0, tires = 0;
    if (!bs.Read(vid) || !bs.Read(panels) || !bs.Read(doors) || !bs.Read(lights)) return;
    bool hasTires = bs.Read(tires);
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_vehicles.find(vid);
    if (it == g_vehicles.end()) return;
    it->second.panelDamage = panels;
    it->second.doorDamage = doors;
    it->second.lightDamage = lights;
    if (hasTires) it->second.tireDamage = tires;
}

static void OnRpcSetVehicleHealth(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t vid = 0;
    float health = 0.0f;
    if (!bs.Read(vid) || !bs.Read(health)) return;
    if (!std::isfinite(health)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_vehicles.find(vid);
    if (it != g_vehicles.end()) it->second.health = health;
}

static void OnRpcLinkVehicleToInterior(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t vid = 0;
    uint8_t interior = 0;
    if (!bs.Read(vid) || !bs.Read(interior)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_vehicles.find(vid);
    if (it != g_vehicles.end()) it->second.interior = interior;
}

static void OnRpcSetPlayerDrunkLevel(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    int32_t first = 0;
    if (!bs.Read(first)) return;
    int32_t level = first;
    // Some servers wrap this in a generic set-player op (op 1 = drunk level,
    // followed by the level); a plain level is a single int32.
    if (first == 1 && p->numberOfBitsOfData >= 64) {
        int32_t wrapped = 0;
        if (bs.Read(wrapped)) level = wrapped;
    }
    if (level < 0) level = 0;
    if (level > 50000) level = 50000;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyDrunkLevel = 1;
    g_state.drunkLevel = level;
}

static void OnRpcApplyActorAnimation(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t aid = 0;
    std::string lib, name;
    float delta = 4.1f;
    bool loop = false, lockX = false, lockY = false, freeze = false;
    int32_t timeMs = 0;
    if (!bs.Read(aid) || !ReadText8(bs, lib, 31) || !ReadText8(bs, name, 31) ||
        !bs.Read(delta) || !bs.Read(loop) || !bs.Read(lockX) || !bs.Read(lockY) ||
        !bs.Read(freeze) || !bs.Read(timeMs)) return;
    if (!std::isfinite(delta) || delta <= 0.0f) delta = 4.1f;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_actors.find(aid);
    if (it == g_actors.end()) return;
    SampDlActor &ac = it->second;
    ac.animSeq++;
    ac.animActive = 1;
    ac.animDelta = delta;
    ac.animLoop = loop ? 1 : 0;
    ac.animLockX = lockX ? 1 : 0;
    ac.animLockY = lockY ? 1 : 0;
    ac.animFreeze = freeze ? 1 : 0;
    ac.animTimeMs = timeMs;
    std::snprintf(ac.animLib, sizeof(ac.animLib), "%s", lib.c_str());
    std::snprintf(ac.animName, sizeof(ac.animName), "%s", name.c_str());
}

static void OnRpcClearActorAnimations(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t aid = 0;
    if (!bs.Read(aid)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_actors.find(aid);
    if (it == g_actors.end()) return;
    it->second.animSeq++;
    it->second.animActive = 0;
}

static void OnRpcSetAttachedObject(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t pid = 0; int32_t slot = 0; bool create = false;
    if (!bs.Read(pid) || !bs.Read(slot) || !bs.Read(create)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    int key = (int)pid * 10 + slot;
    if (!create) { g_attached.erase(key); return; }
    int32_t model = 0, bone = 0;
    Vec3Packed off = {0}, rot = {0}, scale = {0};
    uint32_t c1 = 0, c2 = 0;
    if (!bs.Read(model) || !bs.Read(bone) ||
        !bs.Read(off.x) || !bs.Read(off.y) || !bs.Read(off.z) ||
        !bs.Read(rot.x) || !bs.Read(rot.y) || !bs.Read(rot.z) ||
        !bs.Read(scale.x) || !bs.Read(scale.y) || !bs.Read(scale.z) ||
        !bs.Read(c1) || !bs.Read(c2)) return;
    SampDlAttachedObject &ao = g_attached[key];
    ao.active = 1; ao.playerId = pid; ao.slot = slot; ao.model = model; ao.bone = bone;
    ao.offset[0] = off.x; ao.offset[1] = off.y; ao.offset[2] = off.z;
    ao.rot[0] = rot.x; ao.rot[1] = rot.y; ao.rot[2] = rot.z;
    ao.scale[0] = scale.x; ao.scale[1] = scale.y; ao.scale[2] = scale.z;
    ao.color1 = c1; ao.color2 = c2;
}
static void OnRpcSelectTextDraw(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    bool enable = false; uint32_t col = 0;
    if (!bs.Read(enable)) return;
    bs.Read(col);
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.selectTextDraw = enable ? 1 : 0;
    g_state.selectTextDrawColor = col;
}


static void OnRpcSetObjectMaterial(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t oid = 0; uint8_t type = 0, matIndex = 0;
    if (!bs.Read(oid) || !bs.Read(type) || !bs.Read(matIndex)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_objects.find(oid);
    if (type == 1) {
        uint16_t model = 0; std::string txd, tex; uint32_t col = 0;
        if (!bs.Read(model) || !ReadText8(bs, txd, 63) || !ReadText8(bs, tex, 63) || !bs.Read(col)) return;
        if (it != g_objects.end()) {
            it->second.materialType = 1;
            it->second.materialIndex = matIndex;
            it->second.materialModel = model == 0xFFFF ? -1 : model;
            it->second.materialColor = col;
            std::snprintf(it->second.materialTxd, sizeof(it->second.materialTxd), "%s", txd.c_str());
            std::snprintf(it->second.materialTexture, sizeof(it->second.materialTexture), "%s", tex.c_str());
            it->second.materialText[0] = '\0';
            it->second.materialSeq++;
            it->second.dirty = 1;
        }
    } else if (type == 2) {
        uint8_t size = 0, fontSize = 0, bold = 0, align = 0;
        std::string font; uint32_t fontCol = 0, bgCol = 0;
        if (!bs.Read(size) || !ReadText8(bs, font, 63) || !bs.Read(fontSize) || !bs.Read(bold) ||
            !bs.Read(fontCol) || !bs.Read(bgCol) || !bs.Read(align)) return;
        std::string text = ReadPackedText(bs, 127);
        if (it != g_objects.end()) {
            it->second.materialType = 2;
            it->second.materialIndex = matIndex;
            it->second.materialModel = -1;
            it->second.materialColor = fontCol;
            it->second.materialBgColor = bgCol;
            it->second.materialSize = size;
            it->second.materialFontSize = fontSize;
            it->second.materialBold = bold;
            it->second.materialAlign = align;
            it->second.materialSeq++;
            std::snprintf(it->second.materialTxd, sizeof(it->second.materialTxd), "%s", font.c_str());
            std::snprintf(it->second.materialText, sizeof(it->second.materialText), "%s", CleanText(text).c_str());
            it->second.dirty = 1;
        }
    }
}

static void OnRpcConnectionRejected(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint8_t reason = 0; bs.Read(reason);
    std::lock_guard<std::mutex> lock(g_lock);
    SetStatusLocked(SAMP_STATE_FAILED, "Rejected (reason " + std::to_string(reason) + ")");
}

static void OnRpcClientCheck(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint8_t nType = 0; uint32_t nArg = 0; uint16_t nOffset = 0, nLength = 0;
    if (!bs.Read(nType) || !bs.Read(nArg) || !bs.Read(nOffset) || !bs.Read(nLength)) return;
    // Match K1X78/SampSourceClone netrpc.cpp:1347-1450 exactly
    if (nOffset > 256 || nLength > 256 || nLength < 2) return;
    uint32_t replyArg = nArg;
    uint8_t replyResult = 0;
    if (nType == 0x48) {
        replyArg = NowMs();
        replyResult = 0;
    } else if (nType == 2) {
        replyResult = 1; // 1 = on foot (2 = in vehicle)
        replyArg = 0;
    }
    fprintf(stderr, "samp-dl: ClientCheck type=0x%02x arg=%u off=%u len=%u -> reply arg=%u res=%u\n",
            nType, nArg, nOffset, nLength, replyArg, replyResult);
    std::lock_guard<std::mutex> lock(g_lock);
    OutMsg m;
    m.kind = OutMsg::CLIENT_CHECK; m.checkType = nType; m.checkArg = replyArg; m.checkResult = replyResult;
    g_outQueue.push_back(std::move(m));
}

static void MarkCustomModelsReadyLocked()
{
    bool changed = false;
    for (auto &kv : g_customModels) {
        SampDlCustomModel &cm = kv.second;
        if (!cm.ready && cm.dffPath[0] && cm.txdPath[0] &&
            FileExistsNonEmpty(cm.dffPath) && FileExistsNonEmpty(cm.txdPath)) {
            cm.ready = 1;
            changed = true;
        }
    }
    if (changed)
        g_state.customModelsVersion++;
}

static void CloseDirectDlLocked(bool commit)
{
    if (g_directDl.fp) {
        fclose(g_directDl.fp);
        g_directDl.fp = nullptr;
    }
    if (commit && g_directDl.downloaded > 0) {
        std::remove(g_directDl.finalPath.c_str());
        std::rename(g_directDl.tempPath.c_str(), g_directDl.finalPath.c_str());
        MarkCustomModelsReadyLocked();
    } else if (!g_directDl.tempPath.empty()) {
        std::remove(g_directDl.tempPath.c_str());
    }
    g_directDl.active = false;
    g_directDl.compressed.clear();
    g_directDl.downloaded = 0;
}

static void OnRpcCustomModelsReset(RPCParameters *)
{
    std::lock_guard<std::mutex> lock(g_lock);
    g_customModels.clear();
    g_seenModelKeys.clear();
    g_dlQueue.clear();
    CloseDirectDlLocked(false);
    g_state.modelsTotal = 0;
    g_state.modelsDone = 0;
    g_dlCurrent.active = false;
    g_state.dlStatus[0] = '\0';
    g_state.customModelsVersion++;
    fprintf(stderr, "samp-dl: RPC_ScrCustomModelsReset received\n");
}

static void OnRpcModelInfo(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint32_t nIndex = 0, nCount = 0, nDffCrc = 0, nTxdCrc = 0, nDffSize = 0, nTxdSize = 0;
    uint8_t nType = 0, nHourOn = 0, nHourOff = 0;
    int32_t nWorld = -1, nBaseModel = 0, nModel = 0;
    if (!bs.Read(nIndex) || !bs.Read(nCount) || !bs.Read(nType) || !bs.Read(nWorld) ||
        !bs.Read(nBaseModel) || !bs.Read(nModel) || !bs.Read(nDffCrc) || !bs.Read(nTxdCrc) ||
        !bs.Read(nDffSize) || !bs.Read(nTxdSize) || !bs.Read(nHourOn) || !bs.Read(nHourOff))
        return;

    std::lock_guard<std::mutex> lock(g_lock);
    g_sawModelsInfo = true;
    if (nDffCrc && nTxdCrc && nBaseModel >= 0 && nBaseModel < 20000) {
        if (g_customModels.size() < SAMP_DL_MAX_CUSTOM_MODELS || g_customModels.count(nModel)) {
            SampDlCustomModel &cm = g_customModels[nModel];
            std::memset(&cm, 0, sizeof(cm));
            cm.type = nType;
            cm.virtualWorld = nWorld;
            cm.baseModel = nBaseModel;
            cm.serverId = nModel;
            cm.dffCrc = nDffCrc;
            cm.txdCrc = nTxdCrc;
            cm.dffSize = nDffSize;
            cm.txdSize = nTxdSize;
            std::string dp = ModelFilePath(g_cacheDir, 1, nDffCrc);
            std::string tp = ModelFilePath(g_cacheDir, 2, nTxdCrc);
            std::snprintf(cm.dffPath, sizeof(cm.dffPath), "%s", dp.c_str());
            std::snprintf(cm.txdPath, sizeof(cm.txdPath), "%s", tp.c_str());
            if (FileExistsNonEmpty(dp) && FileExistsNonEmpty(tp)) {
                cm.ready = 1;
                g_state.customModelsVersion++;
            }
        }
    }

    auto queueIfNew = [&](int ftype, uint32_t crc, uint32_t sz) {
        if (!crc || !sz) return;
        uint64_t key = (uint64_t(ftype) << 32) | crc;
        if (g_seenModelKeys.insert(key).second) {
            g_state.modelsTotal++;
            g_dlQueue.push_back({ftype, crc, sz});
        }
    };
    queueIfNew(1, nDffCrc, nDffSize);
    queueIfNew(2, nTxdCrc, nTxdSize);

    if (nCount > 0 && nIndex + 1 >= nCount) {
        fprintf(stderr, "samp-dl: ModelInfo list complete (%u/%u, %d unique files, %zu models)\n",
                nIndex + 1, nCount, g_state.modelsTotal, g_customModels.size());
        PumpDownloadQueueLocked();
    }
}

static void *LzmaAllocFn(void *, size_t size) { return std::malloc(size); }
static void LzmaFreeFn(void *, void *ptr) { std::free(ptr); }

static void OnRpcModelFile(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint8_t status = 0;
    if (!bs.Read(status)) return;

    std::lock_guard<std::mutex> lock(g_lock);
    g_dlAnswerMs = NowMs();
    g_dlSilences = 0;
    if (status == TRANSFER_URL) {
        uint8_t ftype = 0; uint32_t crc = 0; std::string url;
        if (!bs.Read(ftype) || !bs.Read(crc) || !ReadText8(bs, url, 255)) return;
        std::string dest = ModelFilePath(g_cacheDir, ftype, crc);
        g_dlTask.active = 1;
        g_dlTask.seq++;
        g_dlTask.fileType = ftype;
        g_dlTask.crc = crc;
        std::snprintf(g_dlTask.url, sizeof(g_dlTask.url), "%s", url.c_str());
        std::snprintf(g_dlTask.destPath, sizeof(g_dlTask.destPath), "%s", dest.c_str());
        if (g_dlCurrent.active && g_dlCurrent.crc == crc) {
            g_dlCurrent.bytesDone = 0;
            g_dlCurrent.startMs = NowMs();
            UpdateDlStatusLocked();
        }
        fprintf(stderr, "samp-dl: ModelFile URL [%d/%d] 0x%08X -> %s\n",
                g_state.modelsDone + 1, g_state.modelsTotal, crc, url.c_str());
    } else if (status == TRANSFER_BEGIN) {
        uint8_t ftype = 0; uint32_t crc = 0;
        if (!bs.Read(ftype) || !bs.Read(crc)) return;
        CloseDirectDlLocked(false);
        g_directDl.active = true;
        g_directDl.fileType = ftype;
        g_directDl.crc = crc;
        g_directDl.finalPath = ModelFilePath(g_cacheDir, ftype, crc);
        g_directDl.tempPath = g_directDl.finalPath + ".temp";
        g_directDl.fp = std::fopen(g_directDl.tempPath.c_str(), "wb");
        if (g_dlCurrent.active && g_dlCurrent.crc == crc) {
            g_dlCurrent.bytesDone = 0;
            g_dlCurrent.startMs = NowMs();
            UpdateDlStatusLocked();
        }
        fprintf(stderr, "samp-dl: ModelFile DIRECT [%d/%d] 0x%08X.%s\n",
                g_state.modelsDone + 1, g_state.modelsTotal, crc, ftype == 2 ? "txd" : "dff");
    } else if (status == TRANSFER_CHUNK) {
        uint8_t stage = 0; uint32_t unpackedSize = 0; int32_t len = 0;
        if (!bs.Read(stage) || !bs.Read(unpackedSize) || !bs.Read(len)) return;
        if ((stage != 1 && stage != 2) || len < 0 || len > 4096 || unpackedSize > 4096) return;
        if (!g_directDl.active || !g_directDl.fp) return;
        if (len > 0) {
            size_t oldSz = g_directDl.compressed.size();
            if (oldSz + (size_t)len > 8192) { CloseDirectDlLocked(false); return; }
            g_directDl.compressed.resize(oldSz + (size_t)len);
            if (!bs.Read(reinterpret_cast<char *>(g_directDl.compressed.data() + oldSz), len)) return;
        }
        if (stage == 2) {
            if (unpackedSize > 0) {
                static const uint8_t kLzmaProps[LZMA_PROPS_SIZE] = {0x5D, 0, 0, 1, 0};
                static ISzAlloc kAlloc = {LzmaAllocFn, LzmaFreeFn};
                uint8_t outBuf[4096];
                SizeT outLen = unpackedSize;
                SizeT inLen = g_directDl.compressed.size();
                ELzmaStatus lzStatus = LZMA_STATUS_NOT_SPECIFIED;
                SRes res = LzmaDecode(outBuf, &outLen, g_directDl.compressed.data(), &inLen,
                                      kLzmaProps, LZMA_PROPS_SIZE, LZMA_FINISH_ANY, &lzStatus, &kAlloc);
                if (res == SZ_OK && outLen == unpackedSize) {
                    if (std::fwrite(outBuf, 1, outLen, g_directDl.fp) == outLen) {
                        g_directDl.downloaded += static_cast<uint32_t>(outLen);
                        if (g_dlCurrent.active && g_dlCurrent.crc == g_directDl.crc) {
                            g_dlCurrent.bytesDone = g_directDl.downloaded;
                            UpdateDlStatusLocked();
                        }
                    }
                } else {
                    fprintf(stderr, "samp-dl: LZMA decode failed res=%d out=%zu exp=%u\n",
                            (int)res, (size_t)outLen, unpackedSize);
                    CloseDirectDlLocked(false);
                }
            }
            g_directDl.compressed.clear();
        }
    } else if (status == TRANSFER_END || status == TRANSFER_ERROR) {
        if (g_directDl.active)
            CloseDirectDlLocked(status == TRANSFER_END);
        g_dlInFlight = false;
        g_dlTask.active = 0;
        g_state.modelsDone++;
        PumpDownloadQueueLocked();
    }
}

static void OnRpcModelsFinished(RPCParameters *)
{
    std::lock_guard<std::mutex> lock(g_lock);
    fprintf(stderr, "samp-dl: RPC_ScrFinishedDownloading received (pending=%zu inFlight=%d)\n",
            g_dlQueue.size(), g_dlInFlight ? 1 : 0);
    if (g_dlQueue.empty() && !g_dlInFlight) {
        FinishAllDownloadsLocked();
    } else {
        PumpDownloadQueueLocked();
    }
}

static void OnPacketPlayerSync(RakNet::BitStream &bs)
{
    uint16_t pid = 0, lr = 0, ud = 0, keys = 0, surfInfo = INVALID_VEH_ID;
    bool b = false;
    Vec3Packed pos = {0}, vel = {0}, surfOff = {0};
    QuatPacked q = {1, 0, 0, 0};
    uint8_t hp = 100, ar = 0, wep = 0, action = 0;
    uint32_t anim = 0;

    if (!bs.Read(pid)) return;
    bs.Read(b); if (b) bs.Read(lr);
    bs.Read(b); if (b) bs.Read(ud);
    if (!bs.Read(keys)) return;
    if (!bs.Read(reinterpret_cast<char *>(&pos), sizeof(pos))) return;
    ReadNormQuat(bs, q);
    ReadHealthArmour(bs, hp, ar);
    bs.Read(wep);
    bs.Read(action);
    ReadPackedVector(bs, vel);
    bs.Read(b); if (b) { bs.Read(surfInfo); bs.Read(reinterpret_cast<char *>(&surfOff), sizeof(surfOff)); }
    bs.Read(b); if (b) bs.Read(anim);

    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z)) return;

    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_players.find(pid);
    if (it == g_players.end()) return;
    SampDlRemotePlayer &pl = it->second.net;
    pl.streamed = 1;
    pl.pos[0] = pos.x; pl.pos[1] = pos.y; pl.pos[2] = pos.z;
    pl.vel[0] = vel.x; pl.vel[1] = vel.y; pl.vel[2] = vel.z;
    pl.headingRad = QuatToHeadingRad(q);
    pl.health = hp; pl.armour = ar;
    pl.weapon = wep & 0x3F;
    pl.specialAction = action;
    pl.keys = keys;
    pl.animId = (int)anim;
    pl.inVehicleId = -1;
    pl.seatId = 0;
    pl.dirtyPos = 1; pl.lastSyncMs = NowMs();
}

static void OnPacketVehicleSync(RakNet::BitStream &bs)
{
    uint16_t pid = 0, vid = 0, lr = 0, ud = 0, keys = 0, carHpU16 = 0, trailer = 0;
    QuatPacked q = {1, 0, 0, 0}; Vec3Packed pos = {0}, vel = {0};
    uint8_t hp = 100, ar = 0, wep = 0; bool b = false; uint32_t trainSpd = 0;

    if (!bs.Read(pid) || !bs.Read(vid) || !bs.Read(lr) || !bs.Read(ud) || !bs.Read(keys)) return;
    ReadNormQuat(bs, q);
    if (!bs.Read(reinterpret_cast<char *>(&pos), sizeof(pos))) return;
    ReadPackedVector(bs, vel);
    bs.Read(carHpU16); ReadHealthArmour(bs, hp, ar); bs.Read(wep);
    bs.Read(b); bs.Read(b);
    bs.Read(b); if (b) bs.Read(trainSpd);
    bs.Read(b); if (b) bs.Read(trailer);
    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z)) return;

    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_vehicles.find(vid);
    if (it != g_vehicles.end()) {
        SampDlRemoteVehicle &rv = it->second;
        rv.pos[0] = pos.x; rv.pos[1] = pos.y; rv.pos[2] = pos.z;
        rv.vel[0] = vel.x; rv.vel[1] = vel.y; rv.vel[2] = vel.z;
        rv.headingRad = QuatToHeadingRad(q);
        rv.health = static_cast<float>(carHpU16);
        rv.driverId = pid;
        rv.dirtyPos = 1;
    }
    auto pit = g_players.find(pid);
    if (pit != g_players.end()) {
        SampDlRemotePlayer &pl = pit->second.net;
        pl.streamed = 1;
        pl.inVehicleId = vid;
        pl.seatId = 0;
        pl.pos[0] = pos.x; pl.pos[1] = pos.y; pl.pos[2] = pos.z;
        pl.vel[0] = vel.x; pl.vel[1] = vel.y; pl.vel[2] = vel.z;
        pl.headingRad = QuatToHeadingRad(q);
        pl.health = hp; pl.armour = ar;
        pl.weapon = wep & 0x3F;
        pl.dirtyPos = 1; pl.lastSyncMs = NowMs();
    }
}

static void OnPacketPassengerSync(RakNet::BitStream &bs)
{
    uint16_t pid = 0, vid = 0, lr = 0, ud = 0, keys = 0;
    uint8_t seatByte = 0, wep = 0, hp = 100, ar = 0;
    Vec3Packed pos = {0};
    if (!bs.Read(pid) || !bs.Read(vid) || !bs.Read(seatByte) || !bs.Read(wep) ||
        !bs.Read(hp) || !bs.Read(ar) || !bs.Read(lr) || !bs.Read(ud) || !bs.Read(keys) ||
        !bs.Read(reinterpret_cast<char *>(&pos), sizeof(pos))) return;
    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    auto pit = g_players.find(pid);
    if (pit != g_players.end()) {
        SampDlRemotePlayer &pl = pit->second.net;
        pl.streamed = 1;
        pl.inVehicleId = vid;
        pl.seatId = seatByte & 0x3F;
        pl.pos[0] = pos.x; pl.pos[1] = pos.y; pl.pos[2] = pos.z;
        pl.health = hp; pl.armour = ar;
        pl.weapon = wep & 0x3F;
        pl.dirtyPos = 1; pl.lastSyncMs = NowMs();
    }
}

static void OnPacketBulletSync(RakNet::BitStream &bs)
{
    // Server relays other players' bullet sync with the shooter id first.
    // Record hits on us so death/damage reports name the real killer,
    // weapon and body part instead of guessing the nearest armed player.
    uint16_t pid = 0, hitId = 0xFFFF;
    uint8_t hitType = 0, weapon = 0;
    Vec3Packed origin = {0}, hitPos = {0}, offset = {0};
    if (!bs.Read(pid) || !bs.Read(hitType) || !bs.Read(hitId)) return;
    if (!bs.Read(reinterpret_cast<char *>(&origin), sizeof(origin))) return;
    if (!bs.Read(reinterpret_cast<char *>(&hitPos), sizeof(hitPos))) return;
    if (!bs.Read(reinterpret_cast<char *>(&offset), sizeof(offset))) return;
    if (!bs.Read(weapon)) return;
    if (!std::isfinite(offset.x) || !std::isfinite(offset.y) || !std::isfinite(offset.z)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    if (hitType != 1 || hitId != (uint16_t)g_state.playerId) return;
    int bodyPart;
    float ax = std::fabs(offset.x);
    if (offset.z > 0.55f) bodyPart = 9;                    // head
    else if (offset.z > 0.05f) bodyPart = ax > 0.38f ? (offset.x < 0.0f ? 5 : 6) : 3; // arms/torso
    else if (offset.z > -0.35f) bodyPart = 4;              // groin
    else bodyPart = offset.x < 0.0f ? 7 : 8;               // legs
    g_state.lastBulletKillerId = pid;
    g_state.lastBulletWeapon = weapon;
    g_state.lastBulletBodyPart = bodyPart;
    g_state.lastBulletMs = NowMs();
}

static void RegisterRpc(int id, void (*fn)(RPCParameters *))
{
    char c = static_cast<char>(id);
    g_client->RegisterAsRemoteProcedureCall(&c, fn);
}

static void ProcessOutgoing()
{
    std::deque<OutMsg> batch;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        uint32_t now = NowMs();
        // Timeout stuck 0.3.DL model requests so OpenMP silent CRCs or dead URLs never block dialogs forever
        if (g_dlInFlight && g_dlAnswerMs > 0) {
            uint32_t limitMs = g_dlTask.active ? 15000u : (g_dlSilences ? 3000u : 8000u);
            if (now - g_dlAnswerMs >= limitMs) {
                fprintf(stderr, "samp-dl: model download timeout (task=%d silence=%d), advancing\n",
                        g_dlTask.active, g_dlSilences + 1);
                if (g_directDl.active) CloseDirectDlLocked(false);
                g_dlTask.active = 0;
                g_dlInFlight = false;
                g_state.modelsDone++;
                if (++g_dlSilences >= 3) {
                    g_dlQueue.clear();
                    FinishAllDownloadsLocked();
                } else {
                    PumpDownloadQueueLocked();
                }
            }
        }
        // Fallback for non-custom-model servers that never send RPC_ScrModelInfo/FinishedDownloading
        if (g_state.connState >= SAMP_STATE_CONNECTED && !g_sentInitialClassReq &&
            !g_sawModelsInfo && g_initGameMs > 0 && now - g_initGameMs >= 2000) {
            g_sentInitialClassReq = true;
            OutMsg rc; rc.kind = OutMsg::REQUEST_CLASS; rc.classId = 0;
            g_outQueue.push_back(std::move(rc));
        }
        // Periodically request scores/pings for TAB scoreboard
        if (g_state.connState >= SAMP_STATE_CONNECTED && now - g_lastScoreReqMs >= 5000) {
            g_lastScoreReqMs = now;
            OutMsg sc; sc.kind = OutMsg::REQUEST_SCORES;
            g_outQueue.push_back(std::move(sc));
        }
        batch.swap(g_outQueue);
    }

    for (const OutMsg &m : batch) {
        if (!g_client || !g_client->IsConnected()) continue;
        if (m.kind == OutMsg::CHAT) {
            RakNet::BitStream bs; WriteText8(bs, m.text.c_str());
            char rpc = static_cast<char>(RPC_Chat);
            g_client->RPC(&rpc, &bs, HIGH_PRIORITY, RELIABLE_ORDERED, 0, false);
        } else if (m.kind == OutMsg::COMMAND) {
            RakNet::BitStream bs; WriteLongText(bs, m.text.c_str());
            char rpc = static_cast<char>(RPC_ServerCommand);
            g_client->RPC(&rpc, &bs, HIGH_PRIORITY, RELIABLE_ORDERED, 0, false);
        } else if (m.kind == OutMsg::REQUEST_CLASS) {
            RakNet::BitStream bs; bs.Write(static_cast<int32_t>(m.classId));
            char rpc = static_cast<char>(RPC_RequestClass);
            g_client->RPC(&rpc, &bs, HIGH_PRIORITY, RELIABLE, 0, false);
        } else if (m.kind == OutMsg::SPAWN) {
            RakNet::BitStream req; char reqRpc = static_cast<char>(RPC_RequestSpawn);
            g_client->RPC(&reqRpc, &req, HIGH_PRIORITY, RELIABLE_ORDERED, 0, false);
            RakNet::BitStream sp; char spRpc = static_cast<char>(RPC_Spawn);
            g_client->RPC(&spRpc, &sp, HIGH_PRIORITY, RELIABLE_ORDERED, 0, false);
        } else if (m.kind == OutMsg::DIALOG_RESPONSE) {
            RakNet::BitStream bs;
            bs.Write(static_cast<uint16_t>(m.dialogId));
            bs.Write(static_cast<uint8_t>(m.button));
            bs.Write(static_cast<uint16_t>(m.listItem));
            WriteText8(bs, m.text.c_str());
            char rpc = static_cast<char>(RPC_DialogResponse);
            g_client->RPC(&rpc, &bs, HIGH_PRIORITY, RELIABLE_ORDERED, 0, false);
        } else if (m.kind == OutMsg::CLIENT_CHECK) {
            RakNet::BitStream bs;
            bs.Write(m.checkType); bs.Write(m.checkArg); bs.Write(m.checkResult);
            char rpc = static_cast<char>(RPC_ClientCheck);
            g_client->RPC(&rpc, &bs, HIGH_PRIORITY, RELIABLE_ORDERED, 0, false);
        } else if (m.kind == OutMsg::REQUEST_MODEL_FILE) {
            RakNet::BitStream bs; bs.Write(m.reqCrc);
            char rpc = static_cast<char>(m.reqFileType == 2 ? RPC_RequestTXD : RPC_RequestDFF);
            g_client->RPC(&rpc, &bs, HIGH_PRIORITY, RELIABLE_ORDERED, 0, false);
        } else if (m.kind == OutMsg::MODELS_COMPLETE) {
            RakNet::BitStream bs; bs.Write(true);
            char rpc = static_cast<char>(RPC_RequestsComplete);
            g_client->RPC(&rpc, &bs, HIGH_PRIORITY, RELIABLE_ORDERED, 0, false);
        } else if (m.kind == OutMsg::REQUEST_SCORES) {
            RakNet::BitStream bs;
            char rpc = static_cast<char>(RPC_UpdateScoresPingsIPs);
            g_client->RPC(&rpc, &bs, LOW_PRIORITY, RELIABLE, 0, false);
        } else if (m.kind == OutMsg::DEATH) {
            RakNet::BitStream bs;
            bs.Write(static_cast<uint8_t>(m.a));
            bs.Write(static_cast<uint16_t>(m.b));
            char rpc = static_cast<char>(RPC_OnPlayerDeath);
            g_client->RPC(&rpc, &bs, HIGH_PRIORITY, RELIABLE_ORDERED, 0, false);
        } else if (m.kind == OutMsg::ENTER_VEHICLE) {
            RakNet::BitStream bs;
            bs.Write(static_cast<uint16_t>(m.a));
            bs.Write(static_cast<uint8_t>(m.b));
            char rpc = static_cast<char>(RPC_EnterVehicle);
            g_client->RPC(&rpc, &bs, HIGH_PRIORITY, RELIABLE_SEQUENCED, 0, false);
        } else if (m.kind == OutMsg::EXIT_VEHICLE) {
            RakNet::BitStream bs;
            bs.Write(static_cast<uint16_t>(m.a));
            char rpc = static_cast<char>(RPC_ExitVehicle);
            g_client->RPC(&rpc, &bs, HIGH_PRIORITY, RELIABLE_SEQUENCED, 0, false);
        } else if (m.kind == OutMsg::CLICK_TEXTDRAW) {
            RakNet::BitStream bs;
            bs.Write(static_cast<uint16_t>(m.a));
            char rpc = static_cast<char>(RPC_OnPlayerSelectTextDraw);
            g_client->RPC(&rpc, &bs, HIGH_PRIORITY, RELIABLE_ORDERED, 0, false);
        } else if (m.kind == OutMsg::CLICK_PLAYER) {
            RakNet::BitStream bs;
            bs.Write(static_cast<uint16_t>(m.a));
            bs.Write(static_cast<uint8_t>(m.b));
            char rpc = static_cast<char>(RPC_OnPlayerClickPlayer);
            g_client->RPC(&rpc, &bs, HIGH_PRIORITY, RELIABLE_ORDERED, 0, false);
        } else if (m.kind == OutMsg::DAMAGE) {
            RakNet::BitStream bs;
            bs.Write(m.a != 0);
            bs.Write(static_cast<uint16_t>(m.b));
            bs.Write(m.f);
            bs.Write(static_cast<int32_t>(m.c));
            bs.Write(static_cast<int32_t>(m.d));
            char rpc = static_cast<char>(RPC_OnPlayerGiveTakeDamage);
            g_client->RPC(&rpc, &bs, HIGH_PRIORITY, RELIABLE_ORDERED, 0, false);
        } else if (m.kind == OutMsg::AIM_SYNC) {
            RakNet::BitStream bs;
            bs.Write(static_cast<uint8_t>(ID_NET_AIM_SYNC));
            bs.Write(static_cast<uint8_t>(m.a));
            bs.Write(reinterpret_cast<const char *>(m.vec1), sizeof(m.vec1));
            bs.Write(reinterpret_cast<const char *>(m.vec2), sizeof(m.vec2));
            bs.Write(m.f);
            bs.Write(static_cast<uint8_t>(m.b));
            bs.Write(static_cast<uint8_t>(m.c));
            g_client->Send(&bs, HIGH_PRIORITY, UNRELIABLE_SEQUENCED, 1);
        } else if (m.kind == OutMsg::BULLET_SYNC) {
            RakNet::BitStream bs;
            bs.Write(static_cast<uint8_t>(ID_NET_BULLET_SYNC));
            bs.Write(static_cast<uint8_t>(m.a));
            bs.Write(static_cast<uint16_t>(m.b));
            bs.Write(reinterpret_cast<const char *>(m.vec1), sizeof(m.vec1));
            bs.Write(reinterpret_cast<const char *>(m.vec2), sizeof(m.vec2));
            bs.Write(reinterpret_cast<const char *>(m.vec3), sizeof(m.vec3));
            bs.Write(static_cast<uint8_t>(m.c));
            g_client->Send(&bs, HIGH_PRIORITY, UNRELIABLE_SEQUENCED, 0);
        } else if (m.kind == OutMsg::INTERIOR_CHANGE) {
            RakNet::BitStream bs;
            bs.Write(static_cast<uint8_t>(m.a));
            char rpc = static_cast<char>(RPC_OnPlayerInteriorChange);
            g_client->RPC(&rpc, &bs, HIGH_PRIORITY, RELIABLE_ORDERED, 0, false);
        } else if (m.kind == OutMsg::PICKUP_PICKUP) {
            RakNet::BitStream bs;
            bs.Write(static_cast<int32_t>(m.a));
            char rpc = static_cast<char>(RPC_OnPlayerPickUpPickup);
            g_client->RPC(&rpc, &bs, HIGH_PRIORITY, RELIABLE_ORDERED, 0, false);
        } else if (m.kind == OutMsg::VEHICLE_DAMAGE) {
            // Driver reports visual damage so the server can broadcast it
            // (OnVehicleDamageStatusUpdate): vehicle, panels, doors, lights, tires.
            RakNet::BitStream bs;
            bs.Write(static_cast<uint16_t>(m.a));
            bs.Write(m.u1);
            bs.Write(m.u2);
            bs.Write(static_cast<uint8_t>(m.b));
            bs.Write(static_cast<uint8_t>(m.c));
            char rpc = static_cast<char>(RPC_DamageVehicle);
            g_client->RPC(&rpc, &bs, HIGH_PRIORITY, RELIABLE_ORDERED, 0, false);
        } else if (m.kind == OutMsg::SPECTATING_SYNC) {
            // Spectating sync: analogs + keys + camera position, so the
            // server tracks where the spectator is looking (OnPlayerUpdate
            // camera data) instead of a frozen pre-spectate position.
            RakNet::BitStream bs;
            bs.Write(static_cast<uint8_t>(ID_NET_SPECTATING_SYNC));
            bs.Write(static_cast<uint16_t>(m.a));
            bs.Write(static_cast<uint16_t>(m.b));
            bs.Write(static_cast<uint16_t>(m.c));
            bs.Write(reinterpret_cast<const char *>(m.vec1), sizeof(m.vec1));
            g_client->Send(&bs, HIGH_PRIORITY, UNRELIABLE_SEQUENCED, 0);
        } else if (m.kind == OutMsg::ONFOOT) {
            RakNet::BitStream bs;
            bs.Write(static_cast<uint8_t>(ID_NET_PLAYER_SYNC));
            bs.Write(reinterpret_cast<const char *>(&m.onfoot), sizeof(m.onfoot));
            g_client->Send(&bs, HIGH_PRIORITY, UNRELIABLE_SEQUENCED, 0);
        } else if (m.kind == OutMsg::INCAR) {
            RakNet::BitStream bs;
            bs.Write(static_cast<uint8_t>(ID_NET_VEHICLE_SYNC));
            bs.Write(reinterpret_cast<const char *>(&m.incar), sizeof(m.incar));
            g_client->Send(&bs, HIGH_PRIORITY, UNRELIABLE_SEQUENCED, 0);
        }
    }
}

static void NetThreadMain()
{
    (void)StringCompressor::Instance();
    std::string ip = ResolveHostIPv4(g_host);
    if (ip.empty()) {
        std::lock_guard<std::mutex> lock(g_lock);
        SetStatusLocked(SAMP_STATE_FAILED, "DNS failed for " + g_host);
        g_running = false;
        return;
    }

    {
        std::lock_guard<std::mutex> lock(g_lock);
        SetStatusLocked(SAMP_STATE_CONNECTING, "Connecting to " + ip + ":" + std::to_string(g_port) + "...");
    }

    g_client = RakNetworkFactory::GetRakClientInterface();
    if (!g_client) {
        std::lock_guard<std::mutex> lock(g_lock);
        SetStatusLocked(SAMP_STATE_FAILED, "Failed to create RakClient");
        g_running = false;
        return;
    }

    RegisterRpc(RPC_ScrInitGame, OnRpcInitGame);
    RegisterRpc(RPC_ScrClientMessage, OnRpcClientMessage);
    RegisterRpc(RPC_Chat, OnRpcChat);
    RegisterRpc(RPC_ScrChatBubble, OnRpcChatBubble);
    RegisterRpc(RPC_ScrDeathMessage, OnRpcDeathMessage);
    RegisterRpc(RPC_RequestClass, OnRpcRequestClass);
    RegisterRpc(RPC_ScrSetSpawnInfo, OnRpcSetSpawnInfo);
    RegisterRpc(RPC_ScrSetPlayerName, OnRpcSetPlayerName);
    RegisterRpc(RPC_ScrSetPlayerColor, OnRpcSetPlayerColor);
    RegisterRpc(RPC_UpdateScoresPingsIPs, OnRpcUpdateScoresPings);
    RegisterRpc(RPC_ScrSetPlayerPosition, OnRpcSetPlayerPos);
    RegisterRpc(RPC_ScrSetPlayerPositionFindZ, OnRpcSetPlayerPosFindZ);
    RegisterRpc(RPC_ScrSetPlayerFacingAngle, OnRpcSetPlayerFacingAngle);
    RegisterRpc(RPC_ScrSetPlayerHealth, OnRpcSetPlayerHealth);
    RegisterRpc(RPC_ScrSetPlayerArmor, OnRpcSetPlayerArmour);
    RegisterRpc(RPC_ScrTogglePlayerControllable, OnRpcTogglePlayerControllable);
    RegisterRpc(RPC_ScrSetPlayerInterior, OnRpcSetPlayerInterior);
    RegisterRpc(RPC_ScrSetPlayerCameraPosition, OnRpcSetPlayerCameraPos);
    RegisterRpc(RPC_ScrSetPlayerCameraLookAt, OnRpcSetPlayerCameraLookAt);
    RegisterRpc(RPC_ScrSetCameraBehindPlayer, OnRpcSetCameraBehindPlayer);
    RegisterRpc(RPC_ScrInterpolateCamera, OnRpcInterpolateCamera);
    RegisterRpc(RPC_ScrAttachCameraToObject, OnRpcAttachCameraToObject);
    RegisterRpc(RPC_ScrTogglePlayerSpectating, OnRpcTogglePlayerSpectating);
    RegisterRpc(RPC_ScrGivePlayerMoney, OnRpcGivePlayerMoney);
    RegisterRpc(RPC_ScrResetPlayerMoney, OnRpcResetPlayerMoney);
    RegisterRpc(RPC_ScrResetPlayerWeapons, OnRpcResetPlayerWeapons);
    RegisterRpc(RPC_ScrGivePlayerWeapon, OnRpcGivePlayerWeapon);
    RegisterRpc(RPC_ScrSetPlayerArmedWeapon, OnRpcSetPlayerArmedWeapon);
    RegisterRpc(RPC_ScrPutPlayerInVehicle, OnRpcPutPlayerInVehicle);
    RegisterRpc(RPC_ScrRemovePlayerFromVehicle, OnRpcRemovePlayerFromVehicle);
    RegisterRpc(RPC_ScrDisplayGametext, OnRpcDisplayGametext);
    RegisterRpc(RPC_ScrSetPlayerSkin, OnRpcSetPlayerSkin);
    RegisterRpc(RPC_ScrSetWorldTime, OnRpcSetWorldTime);
    RegisterRpc(RPC_ScrSetPlayerTime, OnRpcSetPlayerTime);
    RegisterRpc(RPC_ScrSetWeather, OnRpcSetWeather);
    RegisterRpc(RPC_ScrSetGravity, OnRpcSetGravity);
    RegisterRpc(RPC_ScrShowDialog, OnRpcShowDialog);
    RegisterRpc(RPC_ScrServerJoin, OnRpcServerJoin);
    RegisterRpc(RPC_ScrServerQuit, OnRpcServerQuit);
    RegisterRpc(RPC_ScrWorldPlayerAdd, OnRpcWorldPlayerAdd);
    RegisterRpc(RPC_ScrWorldPlayerRemove, OnRpcWorldPlayerRemove);
    RegisterRpc(RPC_ScrWorldVehicleAdd, OnRpcWorldVehicleAdd);
    RegisterRpc(RPC_ScrWorldVehicleRemove, OnRpcWorldVehicleRemove);
    RegisterRpc(RPC_ScrCreateObject, OnRpcCreateObject);
    RegisterRpc(RPC_ScrSetObjectPosition, OnRpcSetObjectPos);
    RegisterRpc(RPC_ScrSetObjectRotation, OnRpcSetObjectRot);
    RegisterRpc(RPC_ScrDestroyObject, OnRpcDestroyObject);
    RegisterRpc(RPC_ScrMoveObject, OnRpcMoveObject);
    RegisterRpc(RPC_ScrStopObject, OnRpcStopObject);
    RegisterRpc(RPC_ScrCreatePickup, OnRpcCreatePickup);
    RegisterRpc(RPC_ScrDestroyPickup, OnRpcDestroyPickup);
    RegisterRpc(RPC_ScrSetCheckpoint, OnRpcSetCheckpoint);
    RegisterRpc(RPC_ScrDisableCheckpoint, OnRpcDisableCheckpoint);
    RegisterRpc(RPC_ScrSetRaceCheckpoint, OnRpcSetRaceCheckpoint);
    RegisterRpc(RPC_ScrDisableRaceCheckpoint, OnRpcDisableRaceCheckpoint);
    RegisterRpc(RPC_ScrRemoveBuildingForPlayer, OnRpcRemoveBuilding);
    RegisterRpc(RPC_EnterVehicle, OnRpcEnterVehicle);
    RegisterRpc(RPC_ExitVehicle, OnRpcExitVehicle);
    RegisterRpc(RPC_ScrCreate3DTextLabel, OnRpcCreate3DTextLabel);
    RegisterRpc(RPC_ScrDestroy3DTextLabel, OnRpcDestroy3DTextLabel);
    RegisterRpc(RPC_ScrShowTextDraw, OnRpcShowTextDraw);
    RegisterRpc(RPC_ScrTextDrawSetString, OnRpcTextDrawSetString);
    RegisterRpc(RPC_ScrHideTextDrawForPlayer, OnRpcHideTextDraw);
    RegisterRpc(RPC_ConnectionRejected, OnRpcConnectionRejected);
    RegisterRpc(RPC_ClientCheck, OnRpcClientCheck);
    RegisterRpc(RPC_ScrModelInfo, OnRpcModelInfo);
    RegisterRpc(RPC_ScrCustomModelsReset, OnRpcCustomModelsReset);
    RegisterRpc(RPC_ScrModelFile, OnRpcModelFile);
    RegisterRpc(RPC_ScrModelsFinished, OnRpcModelsFinished);
    RegisterRpc(RPC_ScrShowGangZone, OnRpcShowGangZone);
    RegisterRpc(RPC_ScrHideGangZone, OnRpcHideGangZone);
    RegisterRpc(RPC_ScrFlashGangZone, OnRpcFlashGangZone);
    RegisterRpc(RPC_ScrStopFlashGangZone, OnRpcStopFlashGangZone);
    RegisterRpc(RPC_ScrSetPlayerMapIcon, OnRpcSetPlayerMapIcon);
    RegisterRpc(RPC_ScrRemovePlayerMapIcon, OnRpcRemovePlayerMapIcon);
    RegisterRpc(RPC_ScrSetPlayerWantedLevel, OnRpcSetPlayerWantedLevel);
    RegisterRpc(RPC_ScrSetPlayerFightingStyle, OnRpcSetPlayerFightingStyle);
    RegisterRpc(RPC_ScrPlayAudioStream, OnRpcPlayAudioStream);
    RegisterRpc(RPC_ScrStopAudioStream, OnRpcStopAudioStream);
    RegisterRpc(RPC_ScrPlayerSpectatePlayer, OnRpcSpectatePlayer);
    RegisterRpc(RPC_ScrPlayerSpectateVehicle, OnRpcSpectateVehicle);
    RegisterRpc(RPC_ScrSetPlayerVirtualWorld, OnRpcSetPlayerVirtualWorld);
    RegisterRpc(RPC_ScrSetPlayerVelocity, OnRpcSetPlayerVelocity);
    RegisterRpc(RPC_ScrSetPlayerSpecialAction, OnRpcSetPlayerSpecialAction);
    RegisterRpc(RPC_ScrCreateExplosion, OnRpcCreateExplosion);
    RegisterRpc(RPC_ScrSetVehicleParams, OnRpcSetVehicleParams);
    RegisterRpc(RPC_ScrShowActor, OnRpcShowActor);
    RegisterRpc(RPC_ScrHideActor, OnRpcHideActor);
    RegisterRpc(RPC_ScrSetActorPos, OnRpcSetActorPos);
    RegisterRpc(RPC_ScrSetActorFacingAngle, OnRpcSetActorFacingAngle);
    RegisterRpc(RPC_ScrSetActorHealth, OnRpcSetActorHealth);
    RegisterRpc(RPC_ScrApplyActorAnimation, OnRpcApplyActorAnimation);
    RegisterRpc(RPC_ScrClearActorAnimations, OnRpcClearActorAnimations);
    RegisterRpc(RPC_ScmEvent, OnRpcScmEvent);
    RegisterRpc(RPC_DamageVehicle, OnRpcDamageVehicle);
    RegisterRpc(RPC_ScrRemoveVehicleComponent, OnRpcRemoveVehicleComponent);
    RegisterRpc(RPC_ScrSetVehicleHealth, OnRpcSetVehicleHealth);
    RegisterRpc(RPC_ScrLinkVehicleToInterior, OnRpcLinkVehicleToInterior);
    RegisterRpc(RPC_ScrSetPlayerDrunkLevel, OnRpcSetPlayerDrunkLevel);
    RegisterRpc(RPC_ScrSetPlayerAttachedObject, OnRpcSetAttachedObject);
    RegisterRpc(RPC_OnPlayerSelectTextDraw, OnRpcSelectTextDraw);
    RegisterRpc(RPC_ScrSetObjectMaterial, OnRpcSetObjectMaterial);

    g_client->SetPassword(g_pass.c_str());
    g_client->StartOccasionalPing();
    g_client->Connect(ip.c_str(), static_cast<unsigned short>(g_port), 0, 0, 10);

    while (!g_stop) {
        ProcessOutgoing();

        while (Packet *pkt = g_client->Receive()) {
            if (pkt->length > 0) {
                uint8_t id = pkt->data[0];
                RakNet::BitStream bs(pkt->data, pkt->length, false);
                bs.IgnoreBits(8);

                if (id == ID_NET_AUTH_KEY) {
                    std::string challenge;
                    if (ReadText8(bs, challenge)) {
                        char resp[41] = {0};
                        GenerateAuthKey(resp, challenge.c_str());
                        RakNet::BitStream out;
                        out.Write(static_cast<uint8_t>(ID_NET_AUTH_KEY));
                        WriteText8(out, resp);
                        g_client->Send(&out, SYSTEM_PRIORITY, RELIABLE, 0);
                    }
                } else if (id == ID_CONNECTION_REQUEST_ACCEPTED) {
                    uint32_t addr = 0, challenge = 0; uint16_t port = 0, pid = 0;
                    bs.Read(addr); bs.Read(port); bs.Read(pid); bs.Read(challenge);
                    { std::lock_guard<std::mutex> lock(g_lock); g_state.playerId = pid; }
                    SendClientJoin(challenge);
                } else if (id == ID_NET_PLAYER_SYNC) {
                    OnPacketPlayerSync(bs);
                } else if (id == ID_NET_VEHICLE_SYNC) {
                    OnPacketVehicleSync(bs);
                } else if (id == ID_NET_PASSENGER_SYNC) {
                    OnPacketPassengerSync(bs);
                } else if (id == ID_NET_BULLET_SYNC) {
                    OnPacketBulletSync(bs);
                } else if (id == ID_CONNECTION_ATTEMPT_FAILED) {
                    std::lock_guard<std::mutex> lock(g_lock);
                    SetStatusLocked(SAMP_STATE_FAILED, "Connection attempt failed");
                } else if (id == ID_NO_FREE_INCOMING_CONNECTIONS) {
                    std::lock_guard<std::mutex> lock(g_lock);
                    SetStatusLocked(SAMP_STATE_FAILED, "Server is full");
                } else if (id == ID_CONNECTION_BANNED) {
                    std::lock_guard<std::mutex> lock(g_lock);
                    SetStatusLocked(SAMP_STATE_FAILED, "You are banned from this server");
                } else if (id == ID_INVALID_PASSWORD) {
                    std::lock_guard<std::mutex> lock(g_lock);
                    SetStatusLocked(SAMP_STATE_FAILED, "Wrong server password");
                } else if (id == ID_DISCONNECTION_NOTIFICATION) {
                    std::lock_guard<std::mutex> lock(g_lock);
                    SetStatusLocked(SAMP_STATE_DISCONNECTED, "Server closed the connection");
                } else if (id == ID_CONNECTION_LOST) {
                    std::lock_guard<std::mutex> lock(g_lock);
                    SetStatusLocked(SAMP_STATE_DISCONNECTED, "Lost connection to server");
                }
            }
            g_client->DeallocatePacket(pkt);
        }

        if (g_client->IsConnected()) {
            std::lock_guard<std::mutex> lock(g_lock);
            g_state.ping = g_client->GetLastPing();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }

    if (g_client->IsConnected()) g_client->Disconnect(300);
    RakNetworkFactory::DestroyRakClientInterface(g_client);
    g_client = nullptr;
    g_running = false;
}

} // namespace

extern "C" void SampDlSetCacheDir(const char *dirPath)
{
    std::lock_guard<std::mutex> lock(g_lock);
    if (dirPath && dirPath[0]) {
        g_cacheDir = dirPath;
        mkdir(g_cacheDir.c_str(), 0770);
    }
}

extern "C" void SampDlStart(const char *host, int port, const char *nick, const char *pass)
{
    SampDlStop();
    {
        std::lock_guard<std::mutex> lock(g_lock);
        std::memset(&g_state, 0, sizeof(g_state));
        std::memset(&g_dialog, 0, sizeof(g_dialog));
        std::memset(&g_dlTask, 0, sizeof(g_dlTask));
        g_state.showNameTags = 1;
        g_state.camAttachObjectId = -1;
        g_state.spectateTargetId = -1;
        g_state.lastBulletKillerId = -1;
        g_state.nameTagDrawDist = 70.0f;
        g_state.fightingStyle = 4;
        g_chat.clear(); g_kills.clear(); g_outQueue.clear();
        g_players.clear(); g_vehicles.clear(); g_objects.clear();
        g_pickups.clear(); g_labels.clear(); g_textDraws.clear();
        g_customModels.clear(); g_removeBuildings.clear();
        g_gangZones.clear(); g_mapIcons.clear(); g_actors.clear(); g_attached.clear(); g_killExpireMs.clear();
        std::memset(&g_checkpoint, 0, sizeof(g_checkpoint));
        std::memset(&g_raceCheckpoint, 0, sizeof(g_raceCheckpoint));
        CloseDirectDlLocked(false);
        g_seenModelKeys.clear(); g_dlQueue.clear();
        g_dlInFlight = false; g_sentModelsComplete = false;
        g_sentInitialClassReq = false; g_sawModelsInfo = false;
        g_initGameMs = 0; g_lastScoreReqMs = 0;
        g_dlAnswerMs = 0; g_dlSilences = 0;
        g_host = host ? host : "";
        g_port = port > 0 ? port : 7777;
        g_nick = (nick && nick[0]) ? nick : "ShYPlayer";
        g_pass = pass ? pass : "";
        SetStatusLocked(SAMP_STATE_CONNECTING, "Starting SA-MP 0.3.DL-R1...");
    }
    g_stop = false; g_running = true;
    g_thread = std::thread(NetThreadMain);
}

extern "C" void SampDlStop(void)
{
    g_stop = true;
    if (g_thread.joinable()) g_thread.join();
    g_running = false;
}

extern "C" void SampDlPoll(SampDlState *out)
{
    if (!out) return;
    std::lock_guard<std::mutex> lock(g_lock);
    *out = g_state;
    // Expose bullet-hit age (ms) instead of the network clock timestamp so
    // the bridge can judge recency against its own frame time.
    if (g_state.lastBulletMs) {
        uint32_t age = NowMs() - g_state.lastBulletMs;
        out->lastBulletMs = age < 10000 ? age : 10000;
    }
    out->chatCount = static_cast<int>(g_chat.size());
    for (int i = 0; i < out->chatCount; i++) {
        out->chatColors[i] = g_chat[i].color;
        std::snprintf(out->chatLines[i], SAMP_DL_CHAT_LINE_LEN, "%s", g_chat[i].text.c_str());
    }
    uint32_t nowMs = NowMs();
    while (!g_kills.empty() && !g_killExpireMs.empty() && nowMs >= g_killExpireMs.back()) {
        g_kills.pop_back();
        g_killExpireMs.pop_back();
    }
    out->killCount = static_cast<int>(g_kills.size());
    for (int i = 0; i < out->killCount; i++)
        out->kills[i] = g_kills[i];

    g_state.applyPos = 0; g_state.applyPosFindZ = 0; g_state.applyRot = 0;
    g_state.applyHealth = 0; g_state.applyArmour = 0; g_state.applySkin = 0;
    g_state.applyWeather = 0; g_state.applyTime = 0; g_state.applyGravity = 0;
    g_state.applyInterior = 0; g_state.applyControllable = 0;
    g_state.applyCamPos = 0; g_state.applyCamLook = 0; g_state.applyCamBehind = 0;
    g_state.applyCamAttach = 0;
    g_state.applyInterpMove = 0; g_state.applyInterpTrack = 0;
    g_state.applyMoneySet = 0; g_state.applyMoneyDelta = 0; g_state.moneyDelta = 0;
    g_state.applyResetWeapons = 0; g_state.giveWeaponCount = 0;
    g_state.applyArmedWeapon = 0; g_state.applyPutVehicle = 0; g_state.applyRemoveVehicle = 0;
    g_state.applyVelocity = 0; g_state.applySpecialAction = 0; g_state.applyExplosion = 0;
    g_state.applyDrunkLevel = 0;
}

extern "C" void SampDlPollRemotePlayers(SampDlRemotePlayer *out, int maxCount, int *outCount)
{
    if (outCount) *outCount = 0;
    if (!out || maxCount <= 0) return;
    uint32_t now = NowMs();
    std::lock_guard<std::mutex> lock(g_lock);
    int n = 0;
    for (auto &kv : g_players) {
        if (kv.first == g_state.playerId || !kv.second.net.streamed) continue;
        if (n >= maxCount) break;
        SampDlRemotePlayer rp = kv.second.net;
        rp.bubbleActive = (rp.bubble[0] && now < kv.second.bubbleExpireMs) ? 1 : 0;
        out[n++] = rp;
        kv.second.net.dirtyPos = 0;
    }
    if (outCount) *outCount = n;
}

extern "C" void SampDlPollRemoteVehicles(SampDlRemoteVehicle *out, int maxCount, int *outCount)
{
    if (outCount) *outCount = 0;
    if (!out || maxCount <= 0) return;
    std::lock_guard<std::mutex> lock(g_lock);
    int n = 0;
    for (auto &kv : g_vehicles) {
        if (n >= maxCount) break;
        out[n++] = kv.second;
        kv.second.dirtyPos = 0;
    }
    if (outCount) *outCount = n;
}

extern "C" void SampDlPollObjects(SampDlObject *out, int maxCount, int *outCount)
{
    if (outCount) *outCount = 0;
    if (!out || maxCount <= 0) return;
    std::lock_guard<std::mutex> lock(g_lock);
    int n = 0;
    for (auto &kv : g_objects) {
        if (n >= maxCount) break;
        out[n++] = kv.second;
        kv.second.dirty = 0;
    }
    if (outCount) *outCount = n;
}

extern "C" void SampDlPollPickups(SampDlPickup *out, int maxCount, int *outCount)
{
    if (outCount) *outCount = 0;
    if (!out || maxCount <= 0) return;
    std::lock_guard<std::mutex> lock(g_lock);
    int n = 0;
    for (const auto &kv : g_pickups) {
        if (n >= maxCount) break;
        out[n++] = kv.second;
    }
    if (outCount) *outCount = n;
}

extern "C" void SampDlPollCheckpoints(SampDlCheckpoint *outNormal, SampDlCheckpoint *outRace)
{
    std::lock_guard<std::mutex> lock(g_lock);
    if (outNormal) *outNormal = g_checkpoint;
    if (outRace) *outRace = g_raceCheckpoint;
}

extern "C" int SampDlPollRemoveBuildings(SampDlRemoveBuilding *out, int maxCount)
{
    if (!out || maxCount <= 0) return 0;
    std::lock_guard<std::mutex> lock(g_lock);
    int n = 0;
    while (!g_removeBuildings.empty() && n < maxCount) {
        out[n++] = g_removeBuildings.front();
        g_removeBuildings.pop_front();
    }
    return n;
}

extern "C" void SampDlPollCustomModels(SampDlCustomModel *out, int maxCount, int *outCount)
{
    if (outCount) *outCount = 0;
    if (!out || maxCount <= 0) return;
    std::lock_guard<std::mutex> lock(g_lock);
    int n = 0;
    for (const auto &kv : g_customModels) {
        if (n >= maxCount) break;
        if (kv.second.ready) out[n++] = kv.second;
    }
    if (outCount) *outCount = n;
}

extern "C" void SampDlPollLabels(SampDlLabel *out, int maxCount, int *outCount)
{
    if (outCount) *outCount = 0;
    if (!out || maxCount <= 0) return;
    std::lock_guard<std::mutex> lock(g_lock);
    int n = 0;
    for (const auto &kv : g_labels) {
        if (n >= maxCount) break;
        out[n++] = kv.second;
    }
    if (outCount) *outCount = n;
}

extern "C" void SampDlPollTextDraws(SampDlTextDraw *out, int maxCount, int *outCount)
{
    if (outCount) *outCount = 0;
    if (!out || maxCount <= 0) return;
    std::lock_guard<std::mutex> lock(g_lock);
    int n = 0;
    for (const auto &kv : g_textDraws) {
        if (n >= maxCount) break;
        out[n++] = kv.second;
    }
    if (outCount) *outCount = n;
}

extern "C" void SampDlPollScoreboard(SampDlScoreEntry *out, int maxCount, int *outCount)
{
    if (outCount) *outCount = 0;
    if (!out || maxCount <= 0) return;
    std::lock_guard<std::mutex> lock(g_lock);
    int n = 0;
    for (const auto &kv : g_players) {
        if (n >= maxCount) break;
        out[n].playerId = kv.second.net.playerId;
        out[n].score = kv.second.score;
        out[n].ping = kv.second.ping;
        out[n].color = kv.second.net.color;
        std::snprintf(out[n].name, SAMP_DL_NAME_LEN, "%s", kv.second.net.name);
        n++;
    }
    if (outCount) *outCount = n;
}

extern "C" int SampDlPollDialog(SampDlDialog *out)
{
    if (!out) return 0;
    std::lock_guard<std::mutex> lock(g_lock);
    *out = g_dialog;
    return g_dialog.active;
}

extern "C" int SampDlPollDownloadTask(SampDlDownloadTask *out)
{
    if (!out) return 0;
    std::lock_guard<std::mutex> lock(g_lock);
    *out = g_dlTask;
    return g_dlTask.active;
}

extern "C" void SampDlCompleteDownloadTask(int seq, int success)
{
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_dlTask.active && g_dlTask.seq == seq) {
        g_dlTask.active = 0;
        g_dlInFlight = false;
        g_dlSilences = 0;
        g_dlAnswerMs = NowMs();
        g_state.modelsDone++;
        if (success)
            MarkCustomModelsReadyLocked();
        fprintf(stderr, "samp-dl: Download %s [%d/%d] 0x%08X\n",
                success ? "OK" : "FAILED", g_state.modelsDone, g_state.modelsTotal, g_dlTask.crc);
        PumpDownloadQueueLocked();
    }
}

extern "C" void SampDlSendDialogResponse(int dialogId, int button, int listItem, const char *input)
{
    std::lock_guard<std::mutex> lock(g_lock);
    g_dialog.active = 0; g_dialog.seq++;
    OutMsg m;
    m.kind = OutMsg::DIALOG_RESPONSE;
    m.dialogId = dialogId; m.button = button; m.listItem = listItem;
    m.text = input ? input : "";
    g_outQueue.push_back(std::move(m));
}

extern "C" void SampDlSendLocalOnFoot(const float pos[3], float headingRad, float health, float armour,
                                      const float vel[3], int weaponId, int specialAction,
                                      uint16_t lrAnalog, uint16_t udAnalog, uint16_t wKeys)
{
    OutMsg m;
    m.kind = OutMsg::ONFOOT;
    std::memset(&m.onfoot, 0, sizeof(m.onfoot));
    m.onfoot.lrAnalog = lrAnalog;
    m.onfoot.udAnalog = udAnalog;
    m.onfoot.wKeys = wKeys;
    m.onfoot.vecPos = {pos[0], pos[1], pos[2]};
    m.onfoot.vecMoveSpeed = {vel[0], vel[1], vel[2]};
    float half = headingRad * 0.5f;
    m.onfoot.quat = {std::cos(half), 0.0f, 0.0f, std::sin(half)};
    m.onfoot.byteHealth = static_cast<uint8_t>(std::max(0.0f, std::min(100.0f, health)));
    m.onfoot.byteArmour = static_cast<uint8_t>(std::max(0.0f, std::min(100.0f, armour)));
    m.onfoot.byteCurrentWeapon = static_cast<uint8_t>(weaponId & 0x3F);
    m.onfoot.byteSpecialAction = static_cast<uint8_t>(specialAction);
    m.onfoot.wSurfInfo = INVALID_VEH_ID;
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_outQueue.size() < 64) g_outQueue.push_back(std::move(m));
}

extern "C" void SampDlSendLocalInCar(int vehicleId, const float pos[3], float headingRad, float carHealth,
                                     float playerHealth, float playerArmour, const float vel[3], int weaponId)
{
    OutMsg m;
    m.kind = OutMsg::INCAR;
    std::memset(&m.incar, 0, sizeof(m.incar));
    m.incar.vehicleId = static_cast<uint16_t>(vehicleId);
    float half = headingRad * 0.5f;
    m.incar.quat = {std::cos(half), 0.0f, 0.0f, std::sin(half)};
    m.incar.vecPos = {pos[0], pos[1], pos[2]};
    m.incar.vecMoveSpeed = {vel[0], vel[1], vel[2]};
    m.incar.fCarHealth = carHealth;
    m.incar.bytePlayerHealth = static_cast<uint8_t>(std::max(0.0f, std::min(100.0f, playerHealth)));
    m.incar.bytePlayerArmour = static_cast<uint8_t>(std::max(0.0f, std::min(100.0f, playerArmour)));
    m.incar.byteCurrentWeapon = static_cast<uint8_t>(weaponId & 0x3F);
    m.incar.trailerId = INVALID_VEH_ID;
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_outQueue.size() < 64) g_outQueue.push_back(std::move(m));
}

extern "C" void SampDlSendChat(const char *text)
{
    if (!text || !text[0]) return;
    OutMsg m;
    m.kind = (text[0] == '/') ? OutMsg::COMMAND : OutMsg::CHAT;
    m.text = text;
    std::lock_guard<std::mutex> lock(g_lock);
    g_outQueue.push_back(std::move(m));
}

extern "C" void SampDlSendSpawn(void)
{
    OutMsg m; m.kind = OutMsg::SPAWN;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.spawnSeq++;
    g_outQueue.push_back(std::move(m));
    SetStatusLocked(SAMP_STATE_SPAWNED,
                    std::string(g_state.hostName) + " (ID " + std::to_string(g_state.playerId) + ")");
}

extern "C" void SampDlRequestClass(int classId)
{
    OutMsg m; m.kind = OutMsg::REQUEST_CLASS; m.classId = classId;
    std::lock_guard<std::mutex> lock(g_lock);
    g_outQueue.push_back(std::move(m));
}

static void QueueOut(OutMsg &&m)
{
    std::lock_guard<std::mutex> lock(g_lock);
    g_outQueue.push_back(std::move(m));
}
extern "C" void SampDlSendDeath(int reason, int killerId)
{
    OutMsg m; m.kind = OutMsg::DEATH; m.a = reason; m.b = killerId < 0 ? 0xFFFF : killerId;
    QueueOut(std::move(m));
}
extern "C" void SampDlSendEnterVehicle(int vehicleId, int passenger)
{
    OutMsg m; m.kind = OutMsg::ENTER_VEHICLE; m.a = vehicleId; m.b = passenger ? 1 : 0;
    QueueOut(std::move(m));
}
extern "C" void SampDlSendExitVehicle(int vehicleId)
{
    OutMsg m; m.kind = OutMsg::EXIT_VEHICLE; m.a = vehicleId;
    QueueOut(std::move(m));
}
extern "C" void SampDlSendClickTextDraw(int textDrawId)
{
    OutMsg m; m.kind = OutMsg::CLICK_TEXTDRAW; m.a = textDrawId < 0 ? 0xFFFF : textDrawId;
    QueueOut(std::move(m));
}
extern "C" void SampDlSendClickPlayer(int playerId, int source)
{
    OutMsg m; m.kind = OutMsg::CLICK_PLAYER; m.a = playerId; m.b = source;
    QueueOut(std::move(m));
}
extern "C" void SampDlSendGiveTakeDamage(int taking, int playerId, float damage, int weapon, int bodypart)
{
    OutMsg m; m.kind = OutMsg::DAMAGE; m.a = taking; m.b = playerId; m.f = damage; m.c = weapon; m.d = bodypart;
    QueueOut(std::move(m));
}
extern "C" void SampDlSendAimSync(int camMode, const float camFront[3], const float camPos[3], float aimZ, int zoomWeapon, int aspect)
{
    OutMsg m; m.kind = OutMsg::AIM_SYNC; m.a = camMode; m.b = zoomWeapon; m.c = aspect; m.f = aimZ;
    std::memcpy(m.vec1, camFront, sizeof(m.vec1));
    std::memcpy(m.vec2, camPos, sizeof(m.vec2));
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_outQueue.size() < 64) g_outQueue.push_back(std::move(m));
}
extern "C" void SampDlSendBulletSync(int hitType, int hitId, const float origin[3], const float hitPos[3], const float offset[3], int weapon)
{
    OutMsg m; m.kind = OutMsg::BULLET_SYNC; m.a = hitType; m.b = hitId < 0 ? 0xFFFF : hitId; m.c = weapon;
    std::memcpy(m.vec1, origin, sizeof(m.vec1));
    std::memcpy(m.vec2, hitPos, sizeof(m.vec2));
    std::memcpy(m.vec3, offset, sizeof(m.vec3));
    QueueOut(std::move(m));
}
extern "C" void SampDlSendInteriorChange(int interior)
{
    OutMsg m; m.kind = OutMsg::INTERIOR_CHANGE; m.a = interior;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.interior = interior;
    g_outQueue.push_back(std::move(m));
}
extern "C" void SampDlSendSpectatingSync(const float camPos[3], uint16_t lrAnalog, uint16_t udAnalog, uint16_t wKeys)
{
    OutMsg m; m.kind = OutMsg::SPECTATING_SYNC;
    m.a = lrAnalog; m.b = udAnalog; m.c = wKeys;
    std::memcpy(m.vec1, camPos, sizeof(m.vec1));
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_outQueue.size() < 64) g_outQueue.push_back(std::move(m));
}
extern "C" void SampDlSendPickupPickup(int pickupId)
{
    OutMsg m; m.kind = OutMsg::PICKUP_PICKUP; m.a = pickupId;
    QueueOut(std::move(m));
}
extern "C" void SampDlSendVehicleDamage(int vehicleId, uint32_t panels, uint32_t doors,
                                        uint8_t lights, uint8_t tires)
{
    OutMsg m;
    m.kind = OutMsg::VEHICLE_DAMAGE;
    m.a = vehicleId; m.u1 = panels; m.u2 = doors; m.b = lights; m.c = tires;
    QueueOut(std::move(m));
}

extern "C" void SampDlPollGangZones(SampDlGangZone *out, int maxCount, int *outCount)
{
    if (outCount) *outCount = 0;
    if (!out || maxCount <= 0) return;
    std::lock_guard<std::mutex> lock(g_lock);
    int n = 0;
    for (const auto &kv : g_gangZones) {
        if (n >= maxCount) break;
        out[n++] = kv.second;
    }
    if (outCount) *outCount = n;
}
extern "C" void SampDlPollMapIcons(SampDlMapIcon *out, int maxCount, int *outCount)
{
    if (outCount) *outCount = 0;
    if (!out || maxCount <= 0) return;
    std::lock_guard<std::mutex> lock(g_lock);
    int n = 0;
    for (const auto &kv : g_mapIcons) {
        if (n >= maxCount) break;
        out[n++] = kv.second;
    }
    if (outCount) *outCount = n;
}
extern "C" void SampDlPollActors(SampDlActor *out, int maxCount, int *outCount)
{
    if (outCount) *outCount = 0;
    if (!out || maxCount <= 0) return;
    std::lock_guard<std::mutex> lock(g_lock);
    int n = 0;
    for (auto &kv : g_actors) {
        if (n >= maxCount) break;
        out[n++] = kv.second;
        kv.second.dirty = 0;
    }
    if (outCount) *outCount = n;
}
extern "C" void SampDlPollAttachedObjects(SampDlAttachedObject *out, int maxCount, int *outCount)
{
    if (outCount) *outCount = 0;
    if (!out || maxCount <= 0) return;
    std::lock_guard<std::mutex> lock(g_lock);
    int n = 0;
    for (const auto &kv : g_attached) {
        if (n >= maxCount) break;
        out[n++] = kv.second;
    }
    if (outCount) *outCount = n;
}
