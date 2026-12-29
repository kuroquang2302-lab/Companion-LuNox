#pragma once
#include <stdint.h>
#include "lunox_types.h"

namespace lunox {

void hwBusInit();

// Thread-safe PCF8574 outputs (serialized via internal FreeRTOS i2cMutex)
bool hwSetAmpEnable(bool enable);
bool hwSetBacklight(bool on);
bool hwIsBacklightOn();
void hwTriggerVibration(uint32_t nowMs, uint32_t durationMs);
void hwPlayHaptic(uint32_t nowMs, HapticPattern pat);
void hwUpdateVibration(uint32_t nowMs);

// Non-blocking poll for MPU6050 events & PCF8574 P2 button
uint8_t hwPollEvents(uint32_t nowMs,
                     bool suppressTapForAudio,
                     RobotEvent* outEvents,
                     uint8_t maxOut);

// Diagnostics & gravity gaze
bool hwHasPcf();
bool hwHasMpu();
float hwLastMagG();
float hwLastTiltDeg();
float hwTiltGazeX();
float hwTiltGazeY();

}  // namespace lunox
