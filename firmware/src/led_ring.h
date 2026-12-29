#pragma once
#include <stdint.h>
#include "lunox_types.h"

namespace lunox {

void ledInit();
void ledApplyExpression(Expression expr);
void ledApplyOccasion(Occasion occ);
void ledSetEveningWarmth(bool evening);
void ledUpdate(uint32_t nowMs,
               bool audioPlaying,
               uint8_t audioLevel,
               SystemOverlay overlay,
               const GameLedState& gameLed);

}  // namespace lunox
