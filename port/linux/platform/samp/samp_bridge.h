#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// SA-MP 0.3.DL-R1 bridge into the ShY-PC game loop.
void PortSampInitialise(void);
void PortSampStartConnect(void);
void PortSampTick(void);
void PortSampDraw2D(void); // font 4/5 textdraws, from Render2dStuff
int PortSampIsActive(void);
void PortSampChat(const char *text);
void PortSampSpawnNow(void);
void PortSampHud(char *out, int size);
void PortSampChatLines(char *out, int size);
void PortSampDialog(char *out, int size);
void PortSampDialogRespond(int dialogId, int button, int listItem, const char *input);
void PortSampScoreboard(char *out, int size);
void PortSampGameText(char *out, int size);
void PortSampOverlays(char *out, int size);
void PortSampDownloadTask(char *out, int size);
void PortSampDownloadDone(int seq, int success);
void PortSampDownloadStatus(char *out, int size);
void PortSampKillfeed(char *out, int size);
void PortSampTextDraws(char *out, int size);
void PortSampExtra(char *out, int size);
void PortSampClickTextDraw(int textDrawId);
void PortSampClickPlayer(int playerId);
void PortSampClass(int dir);
// Radar drawing hooks, called from CRadar::DrawRadarMap / DrawBlips (minimap)
// and the frontend map (fullMap=1): gang zones, map icons, checkpoint blips.
void PortSampDrawRadarAreas(int fullMap);
void PortSampDrawRadarBlips(int fullMap);

#ifdef __cplusplus
}
#endif
