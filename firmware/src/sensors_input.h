#pragma once
#include <stdint.h>
#include "lunox_types.h"

namespace lunox {

void sensorsInit();

// freezeBaseline MUST be true while servos are moving to prevent EMA drift
uint8_t sensorsPoll(uint32_t nowMs,
                    bool freezeBaseline,
                    RobotEvent* outEvents,
                    uint8_t maxOut);

bool sensorsRadarPresent();
bool sensorsRadarRawHigh();
bool sensorsHeadTouched();
uint8_t sensorsBodyHoldPct();
uint16_t sensorsHeadRaw();
uint16_t sensorsBodyRaw();

}  // namespace lunox
