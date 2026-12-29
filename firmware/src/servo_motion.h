#pragma once
#include <stdint.h>
#include "lunox_types.h"

namespace lunox {

void servoInit();
void servoSetEnabled(bool enabled);
bool servoIsEnabled();
void servoCenterForCalibration();
bool servoIsCalibrating();
void servoPrepareForOta();

void servoSetExpression(Expression expr, uint32_t nowMs);
void servoTriggerSneeze(uint32_t nowMs);
void servoTriggerEchoCue(bool isRight, uint32_t nowMs);
void servoTriggerGameGesture(GameGesture gesture, uint32_t nowMs);
void servoTriggerCelebrate(uint32_t nowMs);
void servoEnterQuietPose(uint32_t nowMs);
void servoStartArmInput(uint32_t nowMs, bool raiseFirst = true);
void servoBounceBackArms(uint32_t nowMs);
void servoClearArmStall(uint32_t nowMs);
void servoCancelArmMenu();

// Returns ArmPullConfirm (value: 0=L, 1=R)
RobotEvent servoUpdate(uint32_t nowMs, float gazeXHint, ArmLiveState& outArm);

// True while any servo is attached and actively moving (used to freeze Touch EMA)
bool servoIsMoving();

}  // namespace lunox
