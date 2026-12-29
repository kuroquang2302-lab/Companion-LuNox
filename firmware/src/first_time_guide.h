#pragma once
#include <stdint.h>
#include <LovyanGFX.hpp>
#include "lunox_types.h"

namespace lunox {

// Per-game RAM-only 2-arm downward pull guide overlay (resets on power-cycle).
// - First visit to each game (bit == 0): shows immediately when arm.ready.
// - Exiting without pulling keeps bit == 0 so it shows again next visit.
// - After first pull in that game (bit == 1): shows only after 5 s of inactivity.
void firstTimeGuideInit();
void firstTimeGuideResetIdle(uint32_t nowMs);
void firstTimeGuideMarkCompleted(GameScreen screen);
bool firstTimeGuideShouldShow(GameScreen screen,
                              bool waitingForArmInput,
                              uint32_t nowMs,
                              const ArmLiveState& arm);
void firstTimeGuideDrawOverlay(lgfx::LGFX_Sprite& spr,
                               GameScreen screen,
                               uint32_t nowMs);

}  // namespace lunox
