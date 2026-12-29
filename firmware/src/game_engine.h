#pragma once
#include <stdint.h>
#include <LovyanGFX.hpp>
#include "lunox_types.h"

namespace lunox {

struct GameTickOutput {
  bool exitToExpr = false;
  Expression nextExpr = Expression::Neutral;
  uint32_t exprDurationMs = 0;
  bool playDefaultSound = false;
  bool requestServoArms = false;
  bool requestServoRaise = true;
  bool requestServoBounce = false;
  bool requestServoCancel = false;
  bool requestServoEchoCue = false;
  bool echoCueRight = false;
  bool requestServoClearStall = false;
  bool requestServoCelebrate = false;
  bool requestServoQuiet = false;
  GameGesture gameGesture = GameGesture::None;
  bool triggerAudio = false;
  AudioCmdType audioCmd = AudioCmdType::ToneConfirm;
  HapticPattern haptic = HapticPattern::None;
  uint32_t vibMs = 0;
};

void gameInit();
void gameOpenRadialMenu(uint32_t nowMs);
void gameOpenQuickPick(uint32_t nowMs, bool isAuto);
void gameCancel();

bool gameIsActive();
bool gameBlocksAutoSleep();
GameScreen gameGetScreen();

GameTickOutput gameHandleEvent(const RobotEvent& ev, uint32_t nowMs, const ArmLiveState& arm);
GameTickOutput gameUpdate(uint32_t nowMs, const ArmLiveState& arm, bool radarRawHigh);
void gameDraw(lgfx::LGFX_Sprite& spr, uint32_t nowMs, const ArmLiveState& arm);
GameLedState gameGetLedState();

// Serial test helpers
GameTickOutput gameSimRotate(uint32_t nowMs);
GameTickOutput gameSimPull(uint32_t nowMs, bool isRight);

}  // namespace lunox
