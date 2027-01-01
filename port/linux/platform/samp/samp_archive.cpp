// Self-contained SA-MP samp.saa archive reader (RSA verify + XTEA-CBC decrypt + Jenkins hash).
// Ported cleanly from ReSAMP Core/Archive/ (ArchiveFS, KeyPair, Signer, TinyEncrypt).
#include "samp_archive.h"
#include "SHA1.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <sys/stat.h>

namespace {

static const uint32_t SAA_FILE_ID = 0x83433;
static const uint32_t SAA_FILE_VERSION = 2;
static const uint32_t SAA_BLOCK_SIZE = 2048;
static const uint32_t SAA_MAX_ENTRIES = 256;
static const uint32_t SAA_MAX_FAKEDATA = 120;
static const uint32_t SAA_SIGNATURE_SIZE = 128;
static const uint32_t OBFUSCATE_KEY = 0xC103D3E7u;
static const uint32_t TEA_ROUNDS = 32;
static const uint32_t TEA_DELTA = 0x9E3779B9u;
static const uint32_t KEYPAIR_MAX_MODULUS_SIZE = 128;
static const uint32_t SIGNER_HASH_SIZE = 20;
static const uint32_t SIGNER_MAX_WORDS = (KEYPAIR_MAX_MODULUS_SIZE / 4) + 1;
static const uint32_t SIGNER_MIN_PADDING = 8;

static const uint8_t kTeaXorKey = 170;
static const uint8_t kTeaKey[16] = {
    0xb9, 0xea, 0x40, 0x0a, 0xa3, 0x1f, 0x01, 0x23,
    0xb0, 0xea, 0x46, 0x64, 0x78, 0xaf, 0x50, 0x80
};

static const uint8_t kRsaXorKey = 170;
static const uint8_t kRsaPubKey[0x94] = {
    0xac, 0xa8, 0xaa, 0xaa, 0xaa, 0x8e, 0xaa, 0xaa, 0xf8, 0xf9, 0xeb, 0x9b, 0xaa, 0xae, 0xaa, 0xaa,
    0xab, 0xaa, 0xab, 0xaa, 0x45, 0x7f, 0xed, 0xcd, 0x03, 0x0a, 0x2a, 0x39, 0xf8, 0xc1, 0xce, 0xb1,
    0x9c, 0xc5, 0x86, 0x5a, 0xa2, 0x1d, 0x0b, 0xbe, 0xe4, 0xf5, 0xf4, 0xa6, 0xe2, 0x44, 0x12, 0x06,
    0xee, 0x4c, 0xc7, 0x4a, 0x76, 0xb9, 0xec, 0xec, 0x70, 0xc6, 0x22, 0x6a, 0x3c, 0x9f, 0x30, 0x42,
    0x15, 0xcb, 0x97, 0x88, 0xa9, 0x09, 0x1a, 0xa2, 0xe2, 0x0a, 0x70, 0x5d, 0xdf, 0x71, 0x2e, 0x1e,
    0xff, 0x73, 0x13, 0xb1, 0xe8, 0xe5, 0x93, 0x9f, 0x74, 0xf3, 0x4c, 0xe9, 0x98, 0xa4, 0x38, 0xd7,
    0x03, 0xc5, 0x88, 0x14, 0x8a, 0x59, 0x30, 0x55, 0xeb, 0x21, 0x4f, 0xdb, 0xb5, 0xfe, 0x11, 0xea,
    0x7a, 0xbb, 0x2c, 0x94, 0x30, 0x9c, 0x7d, 0xd8, 0x40, 0x29, 0x6d, 0x4e, 0x1e, 0x1d, 0x35, 0xbe,
    0xa0, 0x5c, 0x33, 0x79, 0xec, 0xac, 0x4c, 0x2d, 0x8c, 0x7c, 0x03, 0x02, 0xaa, 0x2f, 0x12, 0x33,
    0x03, 0x5e, 0xc6, 0x17
};

struct SaaEntry {
    uint32_t dwFileNameHash;
    union {
        struct {
            uint32_t dwPrevEntry : 8;
            uint32_t dwFileSize : 24;
        };
        uint32_t dwDataBlock;
    };
};

struct SaaFileHeader {
    struct {
        uint32_t dwSAAV;
        uint32_t dwFileCount;
        uint16_t wFakeData[SAA_MAX_FAKEDATA];
    } headerV1;
    struct {
        union {
            struct {
                uint32_t dwSAMPID : 20;
                uint32_t dwVersion : 3;
                uint32_t dwSignSize : 8;
                uint32_t dwPadding1 : 1;
            };
            uint32_t dwCompleteID;
        };
        union {
            struct {
                uint32_t dwPadding2 : 5;
                uint32_t dwInvalidIndex : 8;
                uint32_t dwPadding3 : 19;
            };
            uint32_t dwXORKey;
        };
    } headerV2;
};

static inline uint32_t UnobfuscateData(uint32_t a)
{
    uint32_t x = a ^ OBFUSCATE_KEY;
    return (x >> 19) | (x << 13);
}

static inline uint32_t RoundToBlock(uint32_t n)
{
    return (n + SAA_BLOCK_SIZE - 1) / SAA_BLOCK_SIZE * SAA_BLOCK_SIZE;
}

static void TeaDecrypt(const uint8_t keyBytes[16], uint8_t xorKey, uint8_t *data, uint32_t len)
{
    uint32_t k[4];
    std::memcpy(k, keyBytes, 16);
    if (xorKey) {
        uint8_t *kb = reinterpret_cast<uint8_t *>(k);
        for (int i = 0; i < 16; i++)
            kb[i] ^= xorKey;
    }
    uint32_t blocks = len / 8;
    for (uint32_t i = 0; i < blocks; i++) {
        uint32_t v0 = 0, v1 = 0;
        std::memcpy(&v0, data + i * 8, 4);
        std::memcpy(&v1, data + i * 8 + 4, 4);
        uint32_t v0old = v0, v1old = v1;
        uint32_t sum = TEA_DELTA * TEA_ROUNDS;
        for (uint32_t r = 0; r < TEA_ROUNDS; r++) {
            v1 -= (((v0 << 4) ^ (v0 >> 5)) + v0) ^ (sum + k[(sum >> 11) & 3]);
            sum -= TEA_DELTA;
            v0 -= (((v1 << 4) ^ (v1 >> 5)) + v1) ^ (sum + k[sum & 3]);
        }
        k[0] ^= v0old;
        k[1] ^= v1old;
        k[2] ^= v0old;
        k[3] ^= v1old;
        std::memcpy(data + i * 8, &v0, 4);
        std::memcpy(data + i * 8 + 4, &v1, 4);
    }
}

static uint32_t ReadKeyDword(const uint8_t *p, uint8_t xk)
{
    return static_cast<uint32_t>(p[0] ^ xk) |
           (static_cast<uint32_t>(p[1] ^ xk) << 8) |
           (static_cast<uint32_t>(p[2] ^ xk) << 16) |
           (static_cast<uint32_t>(p[3] ^ xk) << 24);
}

static void FromBytes(uint32_t *out, int nWords, const uint8_t *in, uint32_t len)
{
    std::memset(out, 0, nWords * sizeof(uint32_t));
    for (uint32_t i = 0; i < len; i++)
        out[i / 4] |= static_cast<uint32_t>(in[i]) << ((i % 4) * 8);
}

static int CompareBig(const uint32_t *a, const uint32_t *b, int n)
{
    for (int i = n - 1; i >= 0; i--) {
        if (a[i] != b[i])
            return a[i] < b[i] ? -1 : 1;
    }
    return 0;
}

static void SubBig(uint32_t *a, const uint32_t *b, int n)
{
    uint32_t borrow = 0;
    for (int i = 0; i < n; i++) {
        unsigned long long d = static_cast<unsigned long long>(a[i]) - b[i] - borrow;
        a[i] = static_cast<uint32_t>(d);
        borrow = static_cast<uint32_t>(d >> 63);
    }
}

static void AddBig(uint32_t *a, const uint32_t *b, int n)
{
    uint32_t carry = 0;
    for (int i = 0; i < n; i++) {
        unsigned long long s = static_cast<unsigned long long>(a[i]) + b[i] + carry;
        a[i] = static_cast<uint32_t>(s);
        carry = static_cast<uint32_t>(s >> 32);
    }
}

static void MulModBig(uint32_t *out, const uint32_t *a, const uint32_t *b, const uint32_t *mod, int n)
{
    uint32_t res[SIGNER_MAX_WORDS] = {0};
    for (int bit = (n - 1) * 32 - 1; bit >= 0; bit--) {
        for (int i = n - 1; i > 0; i--)
            res[i] = (res[i] << 1) | (res[i - 1] >> 31);
        res[0] <<= 1;
        if (CompareBig(res, mod, n) >= 0)
            SubBig(res, mod, n);
        if ((a[bit / 32] >> (bit % 32)) & 1u) {
            AddBig(res, b, n);
            if (CompareBig(res, mod, n) >= 0)
                SubBig(res, mod, n);
        }
    }
    std::memcpy(out, res, n * sizeof(uint32_t));
}

static bool VerifyRsaSig(const uint8_t *sig, uint32_t sigLen, const uint8_t hash[SIGNER_HASH_SIZE])
{
    if (sizeof(kRsaPubKey) < 20) return false;
    if ((kRsaPubKey[0] ^ kRsaXorKey) != 0x06) return false;
    if (ReadKeyDword(kRsaPubKey + 8, kRsaXorKey) != 0x31415352u) return false;
    uint32_t modSize = ReadKeyDword(kRsaPubKey + 12, kRsaXorKey) / 8;
    if (modSize == 0 || modSize > KEYPAIR_MAX_MODULUS_SIZE || sizeof(kRsaPubKey) < 20 + modSize)
        return false;
    if (sigLen != modSize || modSize < 3 + SIGNER_MIN_PADDING + SIGNER_HASH_SIZE)
        return false;

    uint32_t pubExp = ReadKeyDword(kRsaPubKey + 16, kRsaXorKey);
    uint8_t modBytes[KEYPAIR_MAX_MODULUS_SIZE];
    for (uint32_t i = 0; i < modSize; i++)
        modBytes[i] = kRsaPubKey[20 + i] ^ kRsaXorKey;

    int nWords = static_cast<int>((modSize + 3) / 4) + 1;
    uint32_t modW[SIGNER_MAX_WORDS] = {0}, sigW[SIGNER_MAX_WORDS] = {0}, resW[SIGNER_MAX_WORDS] = {0};
    FromBytes(modW, nWords, modBytes, modSize);
    FromBytes(sigW, nWords, sig, sigLen);
    if (CompareBig(sigW, modW, nWords) >= 0)
        return false;

    resW[0] = 1;
    for (int bit = 31; bit >= 0; bit--) {
        MulModBig(resW, resW, resW, modW, nWords);
        if ((pubExp >> bit) & 1u)
            MulModBig(resW, resW, sigW, modW, nWords);
    }

    uint8_t block[KEYPAIR_MAX_MODULUS_SIZE];
    for (uint32_t i = 0; i < modSize; i++)
        block[modSize - 1 - i] = static_cast<uint8_t>(resW[i / 4] >> ((i % 4) * 8));

    if (block[0] != 0x00 || block[1] != 0x01)
        return false;
    uint32_t padEnd = modSize - SIGNER_HASH_SIZE - 1;
    for (uint32_t i = 2; i < padEnd; i++) {
        if (block[i] != 0xFF)
            return false;
    }
    if (block[padEnd] != 0x00)
        return false;
    return std::memcmp(block + padEnd + 1, hash, SIGNER_HASH_SIZE) == 0;
}

static void HashMix(uint32_t &a, uint32_t &b, uint32_t &c)
{
    a = (a - b - c) ^ (c >> 13);
    b = (b - c - a) ^ (a << 8);
    c = (c - a - b) ^ (b >> 13);
    a = (a - b - c) ^ (c >> 12);
    b = (b - c - a) ^ (a << 16);
    c = (c - a - b) ^ (b >> 5);
    a = (a - b - c) ^ (c >> 3);
    b = (b - c - a) ^ (a << 10);
    c = (c - a - b) ^ (b >> 15);
}

static uint32_t JenkinsHash(const char *s)
{
    const uint8_t *k = reinterpret_cast<const uint8_t *>(s);
    uint32_t length = static_cast<uint32_t>(std::strlen(s));
    uint32_t len = length;
    uint32_t a = 0x9E3779B9u, b = a, c = 0x12345678u;
    while (len >= 12) {
        a += (k[0] + (uint32_t(k[1]) << 8) + (uint32_t(k[2]) << 16) + (uint32_t(k[3]) << 24));
        b += (k[4] + (uint32_t(k[5]) << 8) + (uint32_t(k[6]) << 16) + (uint32_t(k[7]) << 24));
        c += (k[8] + (uint32_t(k[9]) << 8) + (uint32_t(k[10]) << 16) + (uint32_t(k[11]) << 24));
        HashMix(a, b, c);
        k += 12;
        len -= 12;
    }
    c += length;
    switch (len) {
        case 11: c += uint32_t(k[10]) << 24;
        case 10: c += uint32_t(k[9]) << 16;
        case 9:  c += uint32_t(k[8]) << 8;
        case 8:  b += uint32_t(k[7]) << 24;
        case 7:  b += uint32_t(k[6]) << 16;
        case 6:  b += uint32_t(k[5]) << 8;
        case 5:  b += uint32_t(k[4]);
        case 4:  a += uint32_t(k[3]) << 24;
        case 3:  a += uint32_t(k[2]) << 16;
        case 2:  a += uint32_t(k[1]) << 8;
        case 1:  a += uint32_t(k[0]);
        default: break;
    }
    HashMix(a, b, c);
    return c;
}

static std::string FileNameLower(const char *path)
{
    const char *base = path;
    for (const char *p = path; *p; p++) {
        if (*p == '/' || *p == '\\')
            base = p + 1;
    }
    std::string out(base);
    if (!out.empty() && out.back() == ' ')
        out.pop_back();
    for (char &ch : out)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

static std::mutex g_archLock;
static bool g_loaded = false;
static FILE *g_file = nullptr;
static SaaFileHeader g_header;
static SaaEntry g_entries[SAA_MAX_ENTRIES];
static uint8_t *g_cache[SAA_MAX_ENTRIES];
static uint32_t g_obfsMask = 0;
static std::string g_scriptImgPath;

static SaaEntry GetEntry(uint32_t idx)
{
    SaaEntry e = g_entries[idx];
    e.dwDataBlock = UnobfuscateData(e.dwDataBlock) ^ (e.dwFileNameHash & g_obfsMask);
    return e;
}

static int FindIndex(uint32_t hash)
{
    for (uint32_t i = 0; i < SAA_MAX_ENTRIES; i++) {
        if (g_entries[i].dwFileNameHash == hash)
            return GetEntry(i).dwPrevEntry != i ? static_cast<int>(i) : -1;
    }
    return -1;
}

static const uint8_t *LoadEntryData(int idx, uint32_t *outSize)
{
    SaaEntry e = GetEntry(static_cast<uint32_t>(idx));
    if (outSize)
        *outSize = e.dwFileSize;
    if (g_cache[idx])
        return g_cache[idx];

    uint32_t offset = sizeof(g_header);
    uint32_t prev = e.dwPrevEntry;
    for (uint32_t steps = 0; prev != g_header.headerV2.dwInvalidIndex && steps < SAA_MAX_ENTRIES; steps++) {
        SaaEntry pe = GetEntry(prev);
        offset += RoundToBlock(pe.dwFileSize);
        prev = pe.dwPrevEntry;
    }

    uint32_t allocSize = RoundToBlock(e.dwFileSize);
    uint8_t *buf = new uint8_t[allocSize];
    std::fseek(g_file, static_cast<long>(offset), SEEK_SET);
    size_t got = std::fread(buf, 1, allocSize, g_file);
    if (got < allocSize)
        std::memset(buf + got, 0, allocSize - got);

    const uint8_t *keyPtr = reinterpret_cast<const uint8_t *>(g_entries) +
                            (e.dwFileNameHash % (sizeof(g_entries) - 16));
    TeaDecrypt(keyPtr, 0, buf, allocSize);
    g_cache[idx] = buf;
    return buf;
}

}  // namespace

extern "C" int SampArchiveLoad(const char *filePath)
{
    std::lock_guard<std::mutex> lock(g_archLock);
    if (g_loaded)
        return 1;
    if (!filePath || !filePath[0])
        return 0;

    FILE *fp = std::fopen(filePath, "rb");
    if (!fp) {
        fprintf(stderr, "samp-archive: %s not found (optional fallback mode)\n", filePath);
        return 0;
    }
    if (std::fread(&g_header, sizeof(g_header), 1, fp) != 1) {
        std::fclose(fp);
        return 0;
    }
    g_header.headerV2.dwCompleteID ^= g_header.headerV2.dwXORKey;
    if (g_header.headerV2.dwSAMPID != SAA_FILE_ID || g_header.headerV2.dwVersion != SAA_FILE_VERSION) {
        std::fclose(fp);
        fprintf(stderr, "samp-archive: invalid header in %s\n", filePath);
        return 0;
    }

    std::fseek(fp, 0, SEEK_END);
    uint32_t fileSize = static_cast<uint32_t>(std::ftell(fp));
    if (fileSize < sizeof(g_header) + sizeof(g_entries) + SAA_SIGNATURE_SIZE) {
        std::fclose(fp);
        return 0;
    }
    uint32_t signOffset = fileSize - SAA_SIGNATURE_SIZE;

    CSHA1 sha1;
    sha1.Reset();
    uint8_t tmp[10 * 1024];
    std::fseek(fp, sizeof(g_header), SEEK_SET);
    for (uint32_t left = signOffset - sizeof(g_header); left != 0;) {
        uint32_t chunk = static_cast<uint32_t>(std::fread(tmp, 1, std::min<uint32_t>(left, sizeof(tmp)), fp));
        if (chunk == 0) {
            std::fclose(fp);
            return 0;
        }
        sha1.Update(tmp, chunk);
        left -= chunk;
    }
    sha1.Final();
    uint8_t hash[SIGNER_HASH_SIZE];
    sha1.GetHash(hash);

    uint8_t sig[SAA_SIGNATURE_SIZE];
    if (std::fread(sig, sizeof(sig), 1, fp) != 1) {
        std::fclose(fp);
        return 0;
    }
    bool verified = VerifyRsaSig(sig, sizeof(sig), hash);
    g_obfsMask = verified ? 0xFFFFFFFFu : 0;

    std::fseek(fp, static_cast<long>(signOffset - sizeof(g_entries)), SEEK_SET);
    if (std::fread(g_entries, sizeof(g_entries), 1, fp) != 1) {
        std::fclose(fp);
        return 0;
    }
    TeaDecrypt(kTeaKey, kTeaXorKey, reinterpret_cast<uint8_t *>(g_entries), sizeof(g_entries));
    std::memset(g_cache, 0, sizeof(g_cache));
    g_file = fp;
    g_loaded = true;

    int count = 0;
    for (uint32_t i = 0; i < SAA_MAX_ENTRIES; i++) {
        if (GetEntry(i).dwPrevEntry != i)
            count++;
    }
    fprintf(stderr, "samp-archive: loaded %s (%d files, RSA=%s)\n",
            filePath, count, verified ? "OK" : "INVALID");
    return 1;
}

extern "C" int SampArchiveIsLoaded(void)
{
    std::lock_guard<std::mutex> lock(g_archLock);
    return g_loaded ? 1 : 0;
}

extern "C" const uint8_t *SampArchiveGetFile(const char *path, uint32_t *outSize)
{
    if (!path || !path[0])
        return nullptr;
    std::lock_guard<std::mutex> lock(g_archLock);
    if (!g_loaded)
        return nullptr;
    std::string name = FileNameLower(path);
    int idx = FindIndex(JenkinsHash(name.c_str()));
    if (idx < 0)
        return nullptr;
    return LoadEntryData(idx, outSize);
}

extern "C" int SampArchiveExtractFile(const char *archiveName, const char *destPath)
{
    uint32_t size = 0;
    const uint8_t *data = SampArchiveGetFile(archiveName, &size);
    if (!data || size == 0)
        return 0;
    FILE *out = std::fopen(destPath, "wb");
    if (!out)
        return 0;
    size_t w = std::fwrite(data, 1, size, out);
    std::fclose(out);
    if (w == size && FileNameLower(archiveName) == "script.img")
        g_scriptImgPath = destPath;
    return w == size ? 1 : 0;
}

extern "C" const char *SampArchiveImgOverride(const char *path)
{
    if (!path || !path[0] || g_scriptImgPath.empty())
        return nullptr;
    if (FileNameLower(path) == "script.img")
        return g_scriptImgPath.c_str();
    return nullptr;
}
