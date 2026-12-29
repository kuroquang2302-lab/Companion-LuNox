#pragma once
#include <stdint.h>
#include "lunox_types.h"

namespace lunox {

void netInit();
void netUpdate(uint32_t nowMs);

void netStartSetupPortal(uint32_t nowMs);
void netStopSetupPortal(bool allowStaReconnect = true);
void netSaveAndConnect(const char* ssid, const char* pass);
bool netIsPortalActive();
bool netHasSavedWifi();

int netGetSavedVolume();
void netSaveVolume(int pct);
bool netConsumeVolumeUpdated(int& outVol);

uint8_t netGetApClientCount();
bool netHasPortalPageOpened();
uint32_t netGetPortalClientJoinedMs();
const char* netGetSettingsUrl();
Occasion netGetTodayOccasion();
AudioCmdType netPollWebSong();
void netFactoryReset();

NetEvent netPollEvent();
bool netIsConnected();
bool netIsNtpSynced();
bool netIsInNoxWindow();
int netGetLocalHour();  // 0..23 when NTP synced, -1 otherwise
void netPrintStatus();

}  // namespace lunox
