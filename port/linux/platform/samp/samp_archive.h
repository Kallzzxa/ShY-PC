#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Self-contained SA-MP samp.saa archive reader (ported from ReSAMP Core/Archive).
int SampArchiveLoad(const char *filePath);
int SampArchiveIsLoaded(void);
const uint8_t *SampArchiveGetFile(const char *path, uint32_t *outSize);
int SampArchiveExtractFile(const char *archiveName, const char *destPath);
const char *SampArchiveImgOverride(const char *path);

#ifdef __cplusplus
}
#endif
