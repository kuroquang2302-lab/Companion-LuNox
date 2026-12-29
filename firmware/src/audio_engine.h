#pragma once
#include <stdint.h>
#include "lunox_types.h"

namespace lunox {

void audioInit();
bool audioEnqueue(AudioCmdType type, const char* path = "");
bool audioIsPlaying();
uint8_t audioGetLevel();
uint16_t audioGetTempoBpm();
uint32_t audioGetBeatCount();
float audioGetBeatPulse(uint32_t nowMs);
int audioGetVolume();
int audioSetVolume(int pct);
int audioStepVolume(int delta);
void audioStop();

}  // namespace lunox
