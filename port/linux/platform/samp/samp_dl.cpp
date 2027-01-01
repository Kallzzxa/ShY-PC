// Standalone SA-MP 0.3.DL-R1 network core (Stage 1) adapted from ReSAMP & 1therealcloud/samp.
// Compiled in its own C++14 static library (gtasa_samp) linked to 1therealcloud/raknet,
// keeping it completely isolated from the game's C++98 code.
#include "samp_dl.h"
#include "SHA1.h"

#include <BitStream.h>
#include <NetworkTypes.h>
#include <PacketEnumerations.h>
#include <RakClientInterface.h>
#include <RakNetworkFactory.h>
#include <StringCompressor.h>

#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

static const uint32_t NETGAME_VERSION_DL = 4062;
static const char *const NETGAME_CLIENT_VERSION_DL = "0.3.DL-R1";

// User packet IDs (from ReSAMP Synchronization.h)
enum {
    ID_NET_AUTH_KEY = 12,
    ID_NET_PLAYER_SYNC = 207,
};

// RPC IDs (from ReSAMP RPCIDs.h)
enum {
    RPC_ScrSetPlayerPosition = 12,
    RPC_ScrSetPlayerPositionFindZ = 13,
    RPC_ScrSetPlayerHealth = 14,
    RPC_ScrSetPlayerFacingAngle = 19,
    RPC_ClientJoin = 25,
    RPC_ScrSetPlayerTime = 29,
    RPC_ServerCommand = 50,
    RPC_Spawn = 52,
    RPC_ScrShowDialog = 61,
    RPC_ScrSetPlayerArmor = 66,
    RPC_ScrSetSpawnInfo = 68,
    RPC_ScrClientMessage = 93,
    RPC_ScrSetWorldTime = 94,
    RPC_Chat = 101,
    RPC_RequestClass = 128,
    RPC_RequestSpawn = 129,
    RPC_ConnectionRejected = 130,
    RPC_ScrServerJoin = 137,
    RPC_ScrServerQuit = 138,
    RPC_ScrInitGame = 139,
    RPC_ScrSetGravity = 146,
    RPC_ScrSetWeather = 152,
    RPC_ScrSetPlayerSkin = 153,
    RPC_ScrModelRequest = 179,
    RPC_ScrModelsFinished = 185,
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
#pragma pack(pop)

// Auth key table (first 100 bytes of samp.saa entry 0xbaddea6b) and 20 code bytes from ReSAMP NetGame.cpp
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

static std::string StripSampColors(const std::string &in)
{
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); i++) {
        if (in[i] == '{' && i + 7 < in.size() && in[i + 7] == '}') {
            bool hex = true;
            for (size_t j = 1; j <= 6; j++) {
                char c = in[i + j];
                if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
                    hex = false;
                    break;
                }
            }
            if (hex) {
                i += 7;
                continue;
            }
        }
        if (in[i] != '\r')
            out.push_back(in[i]);
    }
    return out;
}

struct OutMsg {
    enum Kind { CHAT, COMMAND, SPAWN, REQUEST_CLASS, ONFOOT } kind;
    std::string text;
    int classId = 0;
    OnFootSyncWire onfoot;
};

static std::mutex g_lock;
static std::atomic<bool> g_running(false);
static std::atomic<bool> g_stop(false);
static std::thread g_thread;
static RakClientInterface *g_client = nullptr;
static std::string g_host, g_nick, g_pass;
static int g_port = 7777;
static SampDlState g_state;
static std::deque<std::string> g_chat;
static std::deque<OutMsg> g_outQueue;

static void SetStatusLocked(int connState, const std::string &text)
{
    g_state.connState = connState;
    std::snprintf(g_state.statusText, sizeof(g_state.statusText), "%s", text.c_str());
    fprintf(stderr, "samp-dl: %s\n", g_state.statusText);
}

static void PushChatLocked(const std::string &line)
{
    std::string clean = StripSampColors(line);
    if (clean.empty())
        return;
    if (clean.size() >= SAMP_DL_CHAT_LINE_LEN)
        clean.resize(SAMP_DL_CHAT_LINE_LEN - 1);
    g_chat.push_back(clean);
    while (g_chat.size() > SAMP_DL_MAX_CHAT_LINES)
        g_chat.pop_front();
    fprintf(stderr, "samp-dl chat: %s\n", clean.c_str());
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
    g_client->RPC(&rpcId, &bs, HIGH_PRIORITY, RELIABLE, 0, false);

    std::lock_guard<std::mutex> lock(g_lock);
    SetStatusLocked(SAMP_STATE_AWAIT_JOIN, "Joined handshake sent (" + g_nick + ")...");
}

// ---- Incoming RPC handlers ----

static void OnRpcInitGame(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    bool bZoneNames, bUseCJWalk, bAllowWeapons, bLimitChat, bStuntBonus, bDisableEnter, bNameTagLOS, bManualVeh;
    float fChatRadius, fNameTagDist, fGravity;
    int32_t nSpawns, nMarkers, nDeathMoney, nOnfootRate, nIncarRate, nFiringRate, nMult, nLagComp;
    uint16_t myId = 0;
    bool bShowTags, bLan, bInstagib;
    uint8_t nHour = 12, nWeather = 1;
    std::string hostName;

    bs.Read(bZoneNames);
    bs.Read(bUseCJWalk);
    bs.Read(bAllowWeapons);
    bs.Read(bLimitChat);
    bs.Read(fChatRadius);
    bs.Read(bStuntBonus);
    bs.Read(fNameTagDist);
    bs.Read(bDisableEnter);
    bs.Read(bNameTagLOS);
    bs.Read(bManualVeh);
    bs.Read(nSpawns);
    bs.Read(myId);
    bs.Read(bShowTags);
    bs.Read(nMarkers);
    bs.Read(nHour);
    bs.Read(nWeather);
    bs.Read(fGravity);
    bs.Read(bLan);
    bs.Read(nDeathMoney);
    bs.Read(bInstagib);
    bs.Read(nOnfootRate);
    bs.Read(nIncarRate);
    bs.Read(nFiringRate);
    bs.Read(nMult);
    bs.Read(nLagComp);
    ReadText8(bs, hostName, 127);

    std::lock_guard<std::mutex> lock(g_lock);
    g_state.playerId = myId;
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
    SetStatusLocked(SAMP_STATE_CONNECTED,
                    "Connected: " + hostName + " (ID " + std::to_string(myId) + ")");
    PushChatLocked("Connected to " + hostName);

    // Automatically request class 0 so server sends initial spawn/camera info
    OutMsg m;
    m.kind = OutMsg::REQUEST_CLASS;
    m.classId = 0;
    g_outQueue.push_back(std::move(m));
}

static void OnRpcClientMessage(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint32_t color = 0, len = 0;
    if (!bs.Read(color) || !bs.Read(len) || len >= 256)
        return;
    std::vector<char> buf(len + 1, 0);
    if (len > 0 && !bs.Read(buf.data(), len))
        return;
    std::lock_guard<std::mutex> lock(g_lock);
    PushChatLocked(buf.data());
}

static void OnRpcChat(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t pid = 0;
    std::string text;
    if (!bs.Read(pid) || !ReadText8(bs, text, 200))
        return;
    std::lock_guard<std::mutex> lock(g_lock);
    PushChatLocked("[" + std::to_string(pid) + "] " + text);
}

static void OnRpcRequestClass(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint8_t outcome = 0;
    float pos[3] = {0}, rot = 0.0f;
    int skin = 0, customSkin = 0;
    if (!bs.Read(outcome))
        return;
    if (!ReadSpawnInfoDL(bs, pos, rot, skin, customSkin))
        return;

    std::lock_guard<std::mutex> lock(g_lock);
    g_state.hasSpawnInfo = 1;
    g_state.spawnPos[0] = pos[0];
    g_state.spawnPos[1] = pos[1];
    g_state.spawnPos[2] = pos[2];
    g_state.spawnRot = rot;
    g_state.spawnSkin = skin;
    g_state.spawnCustomSkin = customSkin;
    fprintf(stderr, "samp-dl: RequestClass outcome=%u skin=%d custom=%d pos=(%.1f,%.1f,%.1f)\n",
            outcome, skin, customSkin, pos[0], pos[1], pos[2]);
}

static void OnRpcSetSpawnInfo(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    float pos[3] = {0}, rot = 0.0f;
    int skin = 0, customSkin = 0;
    if (!ReadSpawnInfoDL(bs, pos, rot, skin, customSkin))
        return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.hasSpawnInfo = 1;
    g_state.spawnPos[0] = pos[0];
    g_state.spawnPos[1] = pos[1];
    g_state.spawnPos[2] = pos[2];
    g_state.spawnRot = rot;
    g_state.spawnSkin = skin;
    g_state.spawnCustomSkin = customSkin;
}

static void OnRpcSetPlayerPos(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    float x = 0, y = 0, z = 0;
    if (!bs.Read(x) || !bs.Read(y) || !bs.Read(z))
        return;
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
        return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyPos = 1;
    g_state.setPos[0] = x;
    g_state.setPos[1] = y;
    g_state.setPos[2] = z;
}

static void OnRpcSetPlayerFacingAngle(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    float a = 0;
    if (!bs.Read(a) || !std::isfinite(a))
        return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyRot = 1;
    g_state.setRot = a;
}

static void OnRpcSetPlayerHealth(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    float hp = 0;
    if (!bs.Read(hp) || !std::isfinite(hp))
        return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyHealth = 1;
    g_state.setHealth = hp;
}

static void OnRpcSetPlayerArmour(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    float ar = 0;
    if (!bs.Read(ar) || !std::isfinite(ar))
        return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyArmour = 1;
    g_state.setArmour = ar;
}

static void OnRpcSetPlayerSkin(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint16_t id = 0;
    int32_t model = 0, custom = 0;
    if (!bs.Read(id) || !bs.Read(model) || !bs.Read(custom))
        return;
    std::lock_guard<std::mutex> lock(g_lock);
    if (id == g_state.playerId) {
        g_state.applySkin = 1;
        g_state.setSkin = model;
        g_state.setCustomSkin = custom;
    }
}

static void OnRpcSetWorldTime(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint8_t h = 0;
    if (!bs.Read(h))
        return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyTime = 1;
    g_state.setHour = h;
    g_state.setMinute = 0;
}

static void OnRpcSetPlayerTime(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint8_t h = 0, m = 0;
    if (!bs.Read(h) || !bs.Read(m))
        return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyTime = 1;
    g_state.setHour = h;
    g_state.setMinute = m;
}

static void OnRpcSetWeather(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint8_t w = 0;
    if (!bs.Read(w))
        return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyWeather = 1;
    g_state.setWeather = w;
}

static void OnRpcSetGravity(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    float g = 0;
    if (!bs.Read(g) || !std::isfinite(g))
        return;
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.applyGravity = 1;
    g_state.setGravity = g;
}

static void OnRpcShowDialog(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    int16_t id = 0;
    uint8_t style = 0;
    std::string caption, btn1, btn2;
    if (!bs.Read(id) || !bs.Read(style))
        return;
    ReadText8(bs, caption);
    ReadText8(bs, btn1);
    ReadText8(bs, btn2);
    std::lock_guard<std::mutex> lock(g_lock);
    PushChatLocked("[Dialog #" + std::to_string(id) + "] " + caption);
}

static void OnRpcServerJoin(RPCParameters *)
{
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.playerCount++;
}

static void OnRpcServerQuit(RPCParameters *)
{
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_state.playerCount > 0)
        g_state.playerCount--;
}

static void OnRpcConnectionRejected(RPCParameters *p)
{
    RakNet::BitStream bs(p->input, (p->numberOfBitsOfData + 7) / 8, false);
    uint8_t reason = 0;
    bs.Read(reason);
    std::lock_guard<std::mutex> lock(g_lock);
    SetStatusLocked(SAMP_STATE_FAILED, "Rejected (reason " + std::to_string(reason) + ")");
}

static void OnRpcModelRequest(RPCParameters *)
{
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.modelsQueued++;
}

static void OnRpcModelsFinished(RPCParameters *)
{
    std::lock_guard<std::mutex> lock(g_lock);
    g_state.modelsReady = 1;
    PushChatLocked("0.3.DL model list received (" + std::to_string(g_state.modelsQueued) + " models)");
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
        batch.swap(g_outQueue);
    }
    for (const OutMsg &m : batch) {
        if (!g_client || !g_client->IsConnected())
            continue;
        if (m.kind == OutMsg::CHAT) {
            RakNet::BitStream bs;
            WriteText8(bs, m.text.c_str());
            char rpc = static_cast<char>(RPC_Chat);
            g_client->RPC(&rpc, &bs, HIGH_PRIORITY, RELIABLE, 0, false);
        } else if (m.kind == OutMsg::COMMAND) {
            RakNet::BitStream bs;
            WriteLongText(bs, m.text.c_str());
            char rpc = static_cast<char>(RPC_ServerCommand);
            g_client->RPC(&rpc, &bs, HIGH_PRIORITY, RELIABLE, 0, false);
        } else if (m.kind == OutMsg::REQUEST_CLASS) {
            RakNet::BitStream bs;
            bs.Write(static_cast<int32_t>(m.classId));
            char rpc = static_cast<char>(RPC_RequestClass);
            g_client->RPC(&rpc, &bs, HIGH_PRIORITY, RELIABLE, 0, false);
        } else if (m.kind == OutMsg::SPAWN) {
            RakNet::BitStream req;
            char reqRpc = static_cast<char>(RPC_RequestSpawn);
            g_client->RPC(&reqRpc, &req, HIGH_PRIORITY, RELIABLE, 0, false);
            RakNet::BitStream sp;
            char spRpc = static_cast<char>(RPC_Spawn);
            g_client->RPC(&spRpc, &sp, HIGH_PRIORITY, RELIABLE, 0, false);
        } else if (m.kind == OutMsg::ONFOOT) {
            RakNet::BitStream bs;
            bs.Write(static_cast<uint8_t>(ID_NET_PLAYER_SYNC));
            bs.Write(reinterpret_cast<const char *>(&m.onfoot), sizeof(m.onfoot));
            g_client->Send(&bs, HIGH_PRIORITY, UNRELIABLE_SEQUENCED, 0);
        }
    }
}

static void NetThreadMain()
{
    StringCompressor::AddReference();
    std::string ip = ResolveHostIPv4(g_host);
    if (ip.empty()) {
        std::lock_guard<std::mutex> lock(g_lock);
        SetStatusLocked(SAMP_STATE_FAILED, "DNS failed for " + g_host);
        StringCompressor::RemoveReference();
        g_running = false;
        return;
    }

    {
        std::lock_guard<std::mutex> lock(g_lock);
        SetStatusLocked(SAMP_STATE_CONNECTING,
                        "Connecting to " + ip + ":" + std::to_string(g_port) + " (0.3.DL-R1)...");
    }

    g_client = RakNetworkFactory::GetRakClientInterface();
    if (!g_client) {
        std::lock_guard<std::mutex> lock(g_lock);
        SetStatusLocked(SAMP_STATE_FAILED, "Failed to create RakClient");
        StringCompressor::RemoveReference();
        g_running = false;
        return;
    }

    RegisterRpc(RPC_ScrInitGame, OnRpcInitGame);
    RegisterRpc(RPC_ScrClientMessage, OnRpcClientMessage);
    RegisterRpc(RPC_Chat, OnRpcChat);
    RegisterRpc(RPC_RequestClass, OnRpcRequestClass);
    RegisterRpc(RPC_ScrSetSpawnInfo, OnRpcSetSpawnInfo);
    RegisterRpc(RPC_ScrSetPlayerPosition, OnRpcSetPlayerPos);
    RegisterRpc(RPC_ScrSetPlayerPositionFindZ, OnRpcSetPlayerPos);
    RegisterRpc(RPC_ScrSetPlayerFacingAngle, OnRpcSetPlayerFacingAngle);
    RegisterRpc(RPC_ScrSetPlayerHealth, OnRpcSetPlayerHealth);
    RegisterRpc(RPC_ScrSetPlayerArmor, OnRpcSetPlayerArmour);
    RegisterRpc(RPC_ScrSetPlayerSkin, OnRpcSetPlayerSkin);
    RegisterRpc(RPC_ScrSetWorldTime, OnRpcSetWorldTime);
    RegisterRpc(RPC_ScrSetPlayerTime, OnRpcSetPlayerTime);
    RegisterRpc(RPC_ScrSetWeather, OnRpcSetWeather);
    RegisterRpc(RPC_ScrSetGravity, OnRpcSetGravity);
    RegisterRpc(RPC_ScrShowDialog, OnRpcShowDialog);
    RegisterRpc(RPC_ScrServerJoin, OnRpcServerJoin);
    RegisterRpc(RPC_ScrServerQuit, OnRpcServerQuit);
    RegisterRpc(RPC_ConnectionRejected, OnRpcConnectionRejected);
    RegisterRpc(RPC_ScrModelRequest, OnRpcModelRequest);
    RegisterRpc(RPC_ScrModelsFinished, OnRpcModelsFinished);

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
                        std::lock_guard<std::mutex> lock(g_lock);
                        SetStatusLocked(SAMP_STATE_CONNECTING, "AuthKey sent...");
                    }
                } else if (id == ID_CONNECTION_REQUEST_ACCEPTED) {
                    uint32_t addr = 0, challenge = 0;
                    uint16_t port = 0, pid = 0;
                    bs.Read(addr);
                    bs.Read(port);
                    bs.Read(pid);
                    bs.Read(challenge);
                    {
                        std::lock_guard<std::mutex> lock(g_lock);
                        g_state.playerId = pid;
                    }
                    SendClientJoin(challenge);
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

    if (g_client->IsConnected())
        g_client->Disconnect(300);
    RakNetworkFactory::DestroyRakClientInterface(g_client);
    g_client = nullptr;
    StringCompressor::RemoveReference();
    g_running = false;
}

}  // namespace

extern "C" void SampDlStart(const char *host, int port, const char *nick, const char *pass)
{
    SampDlStop();
    if (!host || !host[0] || port <= 0 || port > 65535)
        return;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        std::memset(&g_state, 0, sizeof(g_state));
        g_chat.clear();
        g_outQueue.clear();
        g_host = host;
        g_port = port;
        g_nick = (nick && nick[0]) ? nick : "ShYPlayer";
        g_pass = pass ? pass : "";
        SetStatusLocked(SAMP_STATE_CONNECTING, "Starting SA-MP 0.3.DL-R1...");
    }
    g_stop = false;
    g_running = true;
    g_thread = std::thread(NetThreadMain);
}

extern "C" void SampDlStop(void)
{
    if (g_running || g_thread.joinable()) {
        g_stop = true;
        if (g_thread.joinable())
            g_thread.join();
    }
}

extern "C" void SampDlPoll(SampDlState *out)
{
    if (!out)
        return;
    std::lock_guard<std::mutex> lock(g_lock);
    *out = g_state;
    out->chatCount = static_cast<int>(g_chat.size());
    for (int i = 0; i < out->chatCount && i < SAMP_DL_MAX_CHAT_LINES; i++)
        std::snprintf(out->chatLines[i], SAMP_DL_CHAT_LINE_LEN, "%s", g_chat[i].c_str());

    // Clear one-shot apply flags after handing them to the game thread
    g_state.applyPos = 0;
    g_state.applyRot = 0;
    g_state.applyHealth = 0;
    g_state.applyArmour = 0;
    g_state.applySkin = 0;
    g_state.applyWeather = 0;
    g_state.applyTime = 0;
    g_state.applyGravity = 0;
}

extern "C" void SampDlSendLocalOnFoot(const float pos[3], float headingRad, float health, float armour,
                                      const float vel[3], int weaponId, int specialAction)
{
    if (!g_running)
        return;
    OutMsg m;
    m.kind = OutMsg::ONFOOT;
    std::memset(&m.onfoot, 0, sizeof(m.onfoot));
    m.onfoot.vecPos.x = pos[0];
    m.onfoot.vecPos.y = pos[1];
    m.onfoot.vecPos.z = pos[2];
    float half = headingRad * 0.5f;
    m.onfoot.quat.w = std::cos(half);
    m.onfoot.quat.x = 0.0f;
    m.onfoot.quat.y = 0.0f;
    m.onfoot.quat.z = std::sin(half);
    m.onfoot.byteHealth = static_cast<uint8_t>(health < 0 ? 0 : (health > 255 ? 255 : health));
    m.onfoot.byteArmour = static_cast<uint8_t>(armour < 0 ? 0 : (armour > 255 ? 255 : armour));
    m.onfoot.byteCurrentWeapon = static_cast<uint8_t>(weaponId & 0x3F);
    m.onfoot.byteSpecialAction = static_cast<uint8_t>(specialAction & 0xFF);
    m.onfoot.vecMoveSpeed.x = vel[0];
    m.onfoot.vecMoveSpeed.y = vel[1];
    m.onfoot.vecMoveSpeed.z = vel[2];

    std::lock_guard<std::mutex> lock(g_lock);
    if (g_outQueue.size() < 64)
        g_outQueue.push_back(std::move(m));
}

extern "C" void SampDlSendChat(const char *text)
{
    if (!g_running || !text || !text[0])
        return;
    OutMsg m;
    if (text[0] == '/') {
        m.kind = OutMsg::COMMAND;
        m.text = text;
    } else {
        m.kind = OutMsg::CHAT;
        m.text = text;
    }
    std::lock_guard<std::mutex> lock(g_lock);
    g_outQueue.push_back(std::move(m));
}

extern "C" void SampDlSendSpawn(void)
{
    if (!g_running)
        return;
    OutMsg m;
    m.kind = OutMsg::SPAWN;
    std::lock_guard<std::mutex> lock(g_lock);
    g_outQueue.push_back(std::move(m));
    g_state.connState = SAMP_STATE_SPAWNED;
}

extern "C" void SampDlRequestClass(int classId)
{
    if (!g_running)
        return;
    OutMsg m;
    m.kind = OutMsg::REQUEST_CLASS;
    m.classId = classId;
    std::lock_guard<std::mutex> lock(g_lock);
    g_outQueue.push_back(std::move(m));
}
