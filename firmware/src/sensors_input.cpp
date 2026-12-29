#include "sensors_input.h"
#include <Arduino.h>
#include "pins.h"

namespace lunox {
namespace {

constexpr uint32_t TOUCH_POLL_MS = 25;
constexpr uint32_t TOUCH_DEBOUNCE_MS = 50;
constexpr uint32_t TOUCH_PET_STAGE1_MS = 500;
constexpr uint32_t TOUCH_PET_STAGE2_MS = 2000;
constexpr uint32_t TOUCH_BODY_HOLD_MS = 2000;
constexpr uint32_t TOUCH_BOTH_HOLD_MS = 2000;
constexpr float TOUCH_ENTER_RATIO = 0.84f;
constexpr float TOUCH_EXIT_RATIO = 0.90f;
constexpr uint32_t TOUCH_RELEASE_MS = 25;    // ignore a single noisy "released" sample
constexpr uint32_t TOUCH_STUCK_MS = 15000;   // force release + re-baseline

constexpr uint32_t RADAR_DEBOUNCE_MS = 100;
constexpr uint32_t RADAR_ABSENT_MS = 60000;

struct TouchChannel {
  uint8_t pin;
  bool isHead;
  float baseline;
  uint16_t lastRaw;
  bool initialized;
  bool touched;
  uint8_t holdStage;  // 0 = none, 1 = stage1, 2 = stage2
  bool suppressed;
  uint32_t touchStartMs;
  uint32_t candidateStartMs;
  uint32_t releaseStartMs;
};

TouchChannel sHead = {PIN_TOUCH_HEAD, true, 0.0f, 0, false, false, 0, false, 0, 0, 0};
TouchChannel sBody = {PIN_TOUCH_BODY, false, 0.0f, 0, false, false, 0, false, 0, 0, 0};
uint32_t sLastTouchPollMs = 0;
uint32_t sBothHoldStartMs = 0;
bool sBothHoldFired = false;
uint8_t sBodyHoldPct = 0;

int sLastRadarRaw = -1;
bool sRadarPresent = false;
bool sRadarLeftSent = false;
uint32_t sLastRadarEdgeMs = 0;
uint32_t sRadarLowSinceMs = 0;

void pushEvent(RobotEvent* out, uint8_t& count, uint8_t maxOut, RobotEventType type, float val = 0.0f) {
  if (count < maxOut) {
    out[count].type = type;
    out[count].value = val;
    ++count;
  }
}

void updateTouchSample(TouchChannel& ch,
                       uint32_t nowMs,
                       bool freezeBaseline,
                       RobotEvent* out,
                       uint8_t& count,
                       uint8_t maxOut) {
  const uint16_t raw = touchRead(ch.pin);
  ch.lastRaw = raw;

  if (!ch.initialized) {
    ch.baseline = static_cast<float>(raw);
    ch.initialized = true;
    return;
  }

  if (!ch.touched) {
    if (raw < ch.baseline * TOUCH_ENTER_RATIO) {
      if (ch.candidateStartMs == 0) {
        ch.candidateStartMs = nowMs;
      } else if (nowMs - ch.candidateStartMs >= TOUCH_DEBOUNCE_MS) {
        ch.touched = true;
        ch.holdStage = 0;
        ch.suppressed = false;
        ch.touchStartMs = nowMs;
        ch.candidateStartMs = 0;
        ch.releaseStartMs = 0;
      }
    } else {
      ch.candidateStartMs = 0;
      if (!freezeBaseline) {
        // Recover faster upwards (e.g. after a forced re-baseline)
        const float a = (raw > ch.baseline) ? 0.25f : 0.05f;
        ch.baseline += (static_cast<float>(raw) - ch.baseline) * a;
      }
    }
    return;
  }

  const bool stuck = (nowMs - ch.touchStartMs >= TOUCH_STUCK_MS);
  bool released = false;
  if (raw > ch.baseline * TOUCH_EXIT_RATIO) {
    if (ch.releaseStartMs == 0) {
      ch.releaseStartMs = nowMs;
    } else if (nowMs - ch.releaseStartMs >= TOUCH_RELEASE_MS) {
      released = true;
    }
  } else {
    ch.releaseStartMs = 0;
  }

  if (released || stuck) {
    if (stuck) ch.baseline = static_cast<float>(raw);
    ch.releaseStartMs = 0;
    const uint32_t heldMs = nowMs - ch.touchStartMs;
    const uint8_t stage = ch.holdStage;
    const bool wasSuppressed = ch.suppressed;
    ch.touched = false;
    ch.holdStage = 0;
    ch.suppressed = false;
    if (!ch.isHead) {
      sBodyHoldPct = 0;
    }
    if (sBothHoldStartMs != 0 || sBothHoldFired) {
      sBothHoldStartMs = 0;
      sBothHoldFired = false;
    }
    if (!wasSuppressed) {
      if (ch.isHead) {
        if (stage >= 1) {
          pushEvent(out, count, maxOut, RobotEventType::TouchHeadPetEnd, static_cast<float>(heldMs));
        } else if (!stuck) {
          pushEvent(out, count, maxOut, RobotEventType::TouchHeadTap, static_cast<float>(heldMs));
        }
      } else {
        if (!stuck && stage == 0 && heldMs < TOUCH_PET_STAGE1_MS) {
          pushEvent(out, count, maxOut, RobotEventType::TouchBodyTap, static_cast<float>(heldMs));
        }
      }
    }
  }
}

void evaluateTouchHolds(uint32_t nowMs,
                        RobotEvent* out,
                        uint8_t& count,
                        uint8_t maxOut) {
  if (sHead.touched && sBody.touched) {
    sHead.suppressed = true;
    sBody.suppressed = true;
    sBodyHoldPct = 0;
    if (sBothHoldStartMs == 0) {
      sBothHoldStartMs = nowMs;
      sBothHoldFired = false;
    } else if (!sBothHoldFired && (nowMs - sBothHoldStartMs >= TOUCH_BOTH_HOLD_MS)) {
      sBothHoldFired = true;
      pushEvent(out, count, maxOut, RobotEventType::TouchBothHold2s);
    }
    return;
  }

  if (sHead.touched && !sHead.suppressed) {
    const uint32_t heldMs = nowMs - sHead.touchStartMs;
    if (sHead.holdStage == 0 && heldMs >= TOUCH_PET_STAGE1_MS) {
      sHead.holdStage = 1;
      pushEvent(out, count, maxOut, RobotEventType::TouchHeadPetStart);
    } else if (sHead.holdStage == 1 && heldMs >= TOUCH_PET_STAGE2_MS) {
      sHead.holdStage = 2;
      pushEvent(out, count, maxOut, RobotEventType::TouchHeadPetDeep);
    }
  }

  if (sBody.touched && !sBody.suppressed) {
    const uint32_t heldMs = nowMs - sBody.touchStartMs;
    if (heldMs < TOUCH_PET_STAGE1_MS) {
      sBodyHoldPct = 0;
    } else if (heldMs < TOUCH_BODY_HOLD_MS) {
      sBodyHoldPct = static_cast<uint8_t>(
          ((heldMs - TOUCH_PET_STAGE1_MS) * 100U) / (TOUCH_BODY_HOLD_MS - TOUCH_PET_STAGE1_MS));
    } else {
      if (sBody.holdStage == 0) {
        sBody.holdStage = 1;
        sBodyHoldPct = 0;
        pushEvent(out, count, maxOut, RobotEventType::TouchBodyHold2s);
      } else {
        sBodyHoldPct = 0;
      }
    }
  } else {
    sBodyHoldPct = 0;
  }
}

}  // namespace

void sensorsInit() {
  pinMode(PIN_RADAR_OUT, INPUT);
  sLastRadarRaw = digitalRead(PIN_RADAR_OUT);
  sRadarPresent = (sLastRadarRaw == HIGH);
  sRadarLeftSent = !sRadarPresent;
  sRadarLowSinceMs = sRadarPresent ? 0 : millis();
  sLastRadarEdgeMs = millis();
  Serial.printf("[SENS] Touch G32/G33 + Radar G34 ready (init=%s)\n",
                sRadarPresent ? "PRESENT" : "EMPTY");
}

uint8_t sensorsPoll(uint32_t nowMs,
                    bool freezeBaseline,
                    RobotEvent* outEvents,
                    uint8_t maxOut) {
  uint8_t count = 0;

  if (nowMs - sLastTouchPollMs >= TOUCH_POLL_MS) {
    sLastTouchPollMs = nowMs;
    updateTouchSample(sHead, nowMs, freezeBaseline, outEvents, count, maxOut);
    updateTouchSample(sBody, nowMs, freezeBaseline, outEvents, count, maxOut);
    evaluateTouchHolds(nowMs, outEvents, count, maxOut);
  }

  const int val = digitalRead(PIN_RADAR_OUT);
  if (val != sLastRadarRaw && (nowMs - sLastRadarEdgeMs >= RADAR_DEBOUNCE_MS)) {
    sLastRadarRaw = val;
    sLastRadarEdgeMs = nowMs;
    if (val == HIGH) {
      if (!sRadarPresent) {
        sRadarPresent = true;
        sRadarLeftSent = false;
        sRadarLowSinceMs = 0;
        pushEvent(outEvents, count, maxOut, RobotEventType::RadarArrived);
      }
    } else {
      sRadarLowSinceMs = nowMs;
    }
  } else if (val == LOW && sRadarPresent && !sRadarLeftSent &&
             sRadarLowSinceMs != 0 && (nowMs - sRadarLowSinceMs >= RADAR_ABSENT_MS)) {
    sRadarPresent = false;
    sRadarLeftSent = true;
    pushEvent(outEvents, count, maxOut, RobotEventType::RadarLeft);
  }

  return count;
}

bool sensorsRadarPresent() { return sRadarPresent; }
bool sensorsRadarRawHigh() { return sLastRadarRaw == HIGH; }
bool sensorsHeadTouched() { return sHead.touched && !sHead.suppressed; }
uint8_t sensorsBodyHoldPct() { return sBodyHoldPct; }
uint16_t sensorsHeadRaw() { return sHead.lastRaw; }
uint16_t sensorsBodyRaw() { return sBody.lastRaw; }

}  // namespace lunox
