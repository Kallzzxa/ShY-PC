#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// SA-MP 0.3.DL-R1 bridge into the ShY-PC game loop (follows the same pattern as coop.h).
void PortSampInitialise(void);
void PortSampTick(void);
int PortSampIsActive(void);
void PortSampChat(const char *text);
void PortSampHud(char *out, int size);

#ifdef __cplusplus
}
#endif
