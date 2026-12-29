#pragma once
#include <stdint.h>
#include "lunox_types.h"

namespace lunox {

void faceInit();
void faceSetExpression(Expression expr, uint32_t nowMs);
void faceSetOverlay(SystemOverlay overlay, uint32_t nowMs);
void faceReinitAndRotate(uint8_t nextRot);
void faceEnterNoxDisplaySleep();
void faceWakeDisplay();
void faceUpdate(uint32_t nowMs, const ArmLiveState& arm, uint8_t bodyHoldPct);

float faceGetFps();
float faceGetGazeX();

}  // namespace lunox
