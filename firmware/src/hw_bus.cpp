#include "hw_bus.h"
#include <Arduino.h>
#include <Wire.h>
#include <math.h>
#include "pins.h"

namespace lunox {
namespace {

constexpr uint8_t MPU_REG_PWR_MGMT_1   = 0x6B;
constexpr uint8_t MPU_REG_CONFIG       = 0x1A;
constexpr uint8_t MPU_REG_ACCEL_CONFIG = 0x1C;
constexpr uint8_t MPU_REG_ACCEL_XOUT_H = 0x3B;
constexpr uint8_t MPU_REG_WHO_AM_I     = 0x75;

constexpr uint8_t ZERO_SAMPLES = 12;
constexpr uint32_t ERM_MIN_PULSE_MS = 55;

// Alternating ON, OFF, ON, ... step durations (ms) tuned for ERM spin-up inertia
constexpr uint16_t kPatTick[]      = {60};
constexpr uint16_t kPatHeartbeat[] = {70, 110, 55};
constexpr uint16_t kPatPurr[]      = {65};
constexpr uint16_t kPatShiver[]    = {55, 55, 55, 55, 55, 55, 55};
constexpr uint16_t kPatFanfare[]   = {90, 65, 90, 65, 130};

SemaphoreHandle_t sI2cMutex = nullptr;

bool sHasPcf = false;
uint8_t sPcfAddr = 0x20;
// P0=LOW (vib off), P1=LOW (amp mute), P2=HIGH (btn pull-up), P3=HIGH (BLK on)
uint8_t sPcfOutState = 0xFC;
bool sBlkOn = true;

bool sHasMpu = false;
uint8_t sMpuAddr = 0x68;
float sBaseAx = 0.0f;
float sBaseAy = 0.0f;
float sBaseAz = 1.0f;
float sBaseMagG = 1.0f;
float sLastMagG = 1.0f;
float sLastTiltDeg = 0.0f;
float sGazeTiltX = 0.0f;
float sGazeTiltY = 0.0f;

uint32_t sLastMpuPollMs = 0;
uint32_t sLastTapMs = 0;
uint32_t sLastShakeMs = 0;
uint32_t sTiltStartMs = 0;
uint32_t sUpsideStartMs = 0;
uint32_t sTiltEndStartMs = 0;
bool sTilted = false;
bool sUpsideDown = false;

bool sVibActive = false;
bool sVibPinHigh = false;
uint16_t sVibSingleMs = 0;
const uint16_t* sVibSeq = nullptr;
uint8_t sVibLen = 0;
uint8_t sVibIdx = 0;
uint32_t sVibNextMs = 0;
uint32_t sVibStopMs = 0;

bool sLastBtnPressed = false;
bool sBtnCandidate = false;
uint8_t sBtnStableCount = 0;
bool sBtnHold5sFired = false;
uint32_t sBtnPressStartMs = 0;
uint32_t sLastBtnPollMs = 0;

bool i2cLock(uint32_t timeoutMs = 60) {
  return (sI2cMutex != nullptr) && (xSemaphoreTake(sI2cMutex, pdMS_TO_TICKS(timeoutMs)) == pdTRUE);
}

void i2cUnlock() {
  if (sI2cMutex != nullptr) {
    xSemaphoreGive(sI2cMutex);
  }
}

bool pcfWriteLocked(uint8_t val) {
  if (!sHasPcf) return false;
  Wire.beginTransmission(sPcfAddr);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

bool pcfSetBit(uint8_t bit, bool high) {
  if (!sHasPcf || !i2cLock()) return false;
  if (high) {
    sPcfOutState |= (1u << bit);
  } else {
    sPcfOutState &= static_cast<uint8_t>(~(1u << bit));
  }
  const bool ok = pcfWriteLocked(sPcfOutState);
  i2cUnlock();
  return ok;
}

bool pcfReadByte(uint8_t& outByte) {
  if (!sHasPcf || !i2cLock(20)) return false;
  bool ok = false;
  if (Wire.requestFrom(sPcfAddr, static_cast<uint8_t>(1)) == 1) {
    outByte = Wire.read();
    ok = true;
  }
  i2cUnlock();
  return ok;
}

bool mpuWriteRegLocked(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(sMpuAddr);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

uint8_t mpuReadRegLocked(uint8_t reg) {
  Wire.beginTransmission(sMpuAddr);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return 0xFF;
  if (Wire.requestFrom(sMpuAddr, static_cast<uint8_t>(1)) == 1) {
    return Wire.read();
  }
  return 0xFF;
}

bool mpuReadAccelLocked(float& ax, float& ay, float& az, float& magG) {
  Wire.beginTransmission(sMpuAddr);
  Wire.write(MPU_REG_ACCEL_XOUT_H);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(sMpuAddr, static_cast<uint8_t>(6)) != 6) return false;

  const int16_t rx = static_cast<int16_t>((Wire.read() << 8) | Wire.read());
  const int16_t ry = static_cast<int16_t>((Wire.read() << 8) | Wire.read());
  const int16_t rz = static_cast<int16_t>((Wire.read() << 8) | Wire.read());

  ax = static_cast<float>(rx) / 8192.0f;
  ay = static_cast<float>(ry) / 8192.0f;
  az = static_cast<float>(rz) / 8192.0f;
  magG = sqrtf(ax * ax + ay * ay + az * az);
  return true;
}

void pushEvent(RobotEvent* out, uint8_t& count, uint8_t maxOut, RobotEventType type, float val = 0.0f) {
  if (count < maxOut) {
    out[count].type = type;
    out[count].value = val;
    ++count;
  }
}

}  // namespace

void hwBusInit() {
  if (sI2cMutex == nullptr) {
    sI2cMutex = xSemaphoreCreateMutex();
  }

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.setClock(100000);
  Wire.setTimeOut(50);

  sHasPcf = false;
  sHasMpu = false;

  if (!i2cLock(100)) return;
  for (uint8_t addr = 0x08; addr <= 0x77; ++addr) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() != 0) continue;

    if (addr == 0x68 || addr == 0x69) {
      sMpuAddr = addr;
      const uint8_t who = mpuReadRegLocked(MPU_REG_WHO_AM_I);
      if (who == 0x68 || who == 0x98 || who == 0x70) {
        sHasMpu = true;
        mpuWriteRegLocked(MPU_REG_PWR_MGMT_1, 0x00);
        mpuWriteRegLocked(MPU_REG_CONFIG, 0x04);        // DLPF ~21 Hz
        mpuWriteRegLocked(MPU_REG_ACCEL_CONFIG, 0x08);  // +-4g (8192 LSB/g)
        Serial.printf("[I2C] MPU6050 OK @ 0x%02X (WHO=0x%02X)\n", addr, who);
      }
    } else if ((addr >= 0x20 && addr <= 0x27) || (addr >= 0x38 && addr <= 0x3F)) {
      sHasPcf = true;
      sPcfAddr = addr;
      sPcfOutState = 0xFC;
      pcfWriteLocked(sPcfOutState);
      Serial.printf("[I2C] PCF8574 OK @ 0x%02X (P0=LOW P1=MUTE P3=BLK_ON)\n", addr);
    }
  }

  if (sHasMpu) {
    float axSum = 0.0f, aySum = 0.0f, azSum = 0.0f, magSum = 0.0f;
    uint8_t okCount = 0;
    for (uint8_t i = 0; i < ZERO_SAMPLES; ++i) {
      float ax = 0.0f, ay = 0.0f, az = 1.0f, m = 1.0f;
      if (mpuReadAccelLocked(ax, ay, az, m)) {
        axSum += ax;
        aySum += ay;
        azSum += az;
        magSum += m;
        ++okCount;
      }
      delay(4);  // Boot-only auto-zero sampling
    }
    if (okCount > 0) {
      const float inv = 1.0f / static_cast<float>(okCount);
      sBaseAx = axSum * inv;
      sBaseAy = aySum * inv;
      sBaseAz = azSum * inv;
      sBaseMagG = magSum * inv;
      sLastMagG = sBaseMagG;
      sLastTiltDeg = 0.0f;
      Serial.printf("[MPU] Auto-zero: |G|=%.2f, base=(%.2f, %.2f, %.2f)\n",
                    sBaseMagG, sBaseAx, sBaseAy, sBaseAz);
    }
  }
  i2cUnlock();
}

bool hwSetAmpEnable(bool enable) {
  return pcfSetBit(PCF_PIN_AMP_SD, enable);
}

bool hwSetBacklight(bool on) {
  sBlkOn = on;
  return pcfSetBit(PCF_PIN_BLK_MUTE, on);
}

bool hwIsBacklightOn() {
  return sBlkOn;
}

void hwTriggerVibration(uint32_t nowMs, uint32_t durationMs) {
  if (!sHasPcf || durationMs == 0) return;
  sVibSingleMs = static_cast<uint16_t>(min<uint32_t>(2000U, max<uint32_t>(ERM_MIN_PULSE_MS, durationMs)));
  sVibSeq = &sVibSingleMs;
  sVibLen = 1;
  sVibIdx = 0;
  sVibActive = true;
  sVibPinHigh = true;
  sVibNextMs = nowMs + sVibSingleMs;
  pcfSetBit(PCF_PIN_VIB, true);
}

void hwPlayHaptic(uint32_t nowMs, HapticPattern pat) {
  if (!sHasPcf || pat == HapticPattern::None) return;
  switch (pat) {
    case HapticPattern::Tick:
      sVibSeq = kPatTick;
      sVibLen = sizeof(kPatTick) / sizeof(kPatTick[0]);
      break;
    case HapticPattern::Heartbeat:
      sVibSeq = kPatHeartbeat;
      sVibLen = sizeof(kPatHeartbeat) / sizeof(kPatHeartbeat[0]);
      break;
    case HapticPattern::Purr:
      sVibSeq = kPatPurr;
      sVibLen = sizeof(kPatPurr) / sizeof(kPatPurr[0]);
      break;
    case HapticPattern::Shiver:
      sVibSeq = kPatShiver;
      sVibLen = sizeof(kPatShiver) / sizeof(kPatShiver[0]);
      break;
    case HapticPattern::Fanfare:
      sVibSeq = kPatFanfare;
      sVibLen = sizeof(kPatFanfare) / sizeof(kPatFanfare[0]);
      break;
    default:
      return;
  }
  sVibIdx = 0;
  sVibActive = true;
  sVibPinHigh = true;
  sVibNextMs = nowMs + sVibSeq[0];
  pcfSetBit(PCF_PIN_VIB, true);
}

void hwUpdateVibration(uint32_t nowMs) {
  if (!sVibActive || static_cast<int32_t>(nowMs - sVibNextMs) < 0) return;
  ++sVibIdx;
  if (sVibSeq == nullptr || sVibIdx >= sVibLen) {
    sVibActive = false;
    sVibPinHigh = false;
    sVibSeq = nullptr;
    sVibStopMs = nowMs;
    pcfSetBit(PCF_PIN_VIB, false);
    return;
  }
  sVibPinHigh = !sVibPinHigh;
  if (!sVibPinHigh) sVibStopMs = nowMs;
  sVibNextMs = nowMs + sVibSeq[sVibIdx];
  pcfSetBit(PCF_PIN_VIB, sVibPinHigh);
}

uint8_t hwPollEvents(uint32_t nowMs,
                     bool suppressTapForAudio,
                     RobotEvent* outEvents,
                     uint8_t maxOut) {
  uint8_t count = 0;

  // Poll MPU6050 every 25 ms (3D mounting-agnostic 0..180 deg tilt + gravity gaze)
  if (sHasMpu && (nowMs - sLastMpuPollMs >= 25)) {
    sLastMpuPollMs = nowMs;
    float ax = sBaseAx, ay = sBaseAy, az = sBaseAz, magG = sLastMagG;
    bool ok = false;
    if (i2cLock(15)) {
      ok = mpuReadAccelLocked(ax, ay, az, magG);
      i2cUnlock();
    }
    if (ok) {
      sLastMagG = magG;
      float relTilt = 0.0f;
      const float denom = max(0.01f, magG * sBaseMagG);
      const float cosA = constrain((ax * sBaseAx + ay * sBaseAy + az * sBaseAz) / denom, -1.0f, 1.0f);
      relTilt = acosf(cosA) * (180.0f / static_cast<float>(PI));
      sLastTiltDeg = relTilt;

      // Subtle gravity-following eye gaze when gently tilted (8..35 deg)
      if (relTilt >= 8.0f && relTilt <= 35.0f) {
        const float tx = constrain((ax - sBaseAx) * 2.2f, -1.0f, 1.0f);
        const float ty = constrain((ay - sBaseAy) * 2.2f, -1.0f, 1.0f);
        sGazeTiltX = sGazeTiltX * 0.78f + tx * 0.22f;
        sGazeTiltY = sGazeTiltY * 0.78f + ty * 0.22f;
      } else {
        sGazeTiltX *= 0.85f;
        sGazeTiltY *= 0.85f;
      }

      // Audio/vibration/servo-proof shake & tap gating
      const bool vibBusy = sVibActive || (sVibStopMs != 0 && (nowMs - sVibStopMs < 120U));
      const bool suppressTap = suppressTapForAudio || vibBusy;
      const float deltaG = fabsf(magG - sBaseMagG);
      const float shakeThresh = suppressTap ? 0.95f : 0.85f;
      if (deltaG > shakeThresh && (nowMs - sLastShakeMs > 500)) {
        sLastShakeMs = nowMs;
        sLastTapMs = nowMs;
        pushEvent(outEvents, count, maxOut, RobotEventType::MpuShake, magG);
      } else if (!suppressTap && deltaG > 0.45f && (nowMs - sLastTapMs > 450)) {
        sLastTapMs = nowMs;
        pushEvent(outEvents, count, maxOut, RobotEventType::MpuTap, magG);
      }

      // Upside-down (> 110 deg) vs sideways/tilt (35..110 deg)
      if (!sUpsideDown && relTilt > 110.0f) {
        if (sUpsideStartMs == 0) {
          sUpsideStartMs = nowMs;
        } else if (nowMs - sUpsideStartMs >= 400) {
          sUpsideDown = true;
          sTilted = true;
          sUpsideStartMs = 0;
          sTiltStartMs = 0;
          sTiltEndStartMs = 0;
          pushEvent(outEvents, count, maxOut, RobotEventType::MpuUpsideDown, relTilt);
        }
      } else {
        sUpsideStartMs = 0;
      }

      if (!sTilted) {
        if (relTilt > 35.0f && relTilt <= 110.0f) {
          if (sTiltStartMs == 0) {
            sTiltStartMs = nowMs;
          } else if (nowMs - sTiltStartMs >= 350) {
            sTilted = true;
            sTiltStartMs = 0;
            sTiltEndStartMs = 0;
            pushEvent(outEvents, count, maxOut, RobotEventType::MpuTiltStart, relTilt);
          }
        } else {
          sTiltStartMs = 0;
        }
      } else {
        if (relTilt < 22.0f) {
          if (sTiltEndStartMs == 0) {
            sTiltEndStartMs = nowMs;
          } else if (nowMs - sTiltEndStartMs >= 250) {
            sTilted = false;
            sUpsideDown = false;
            sTiltEndStartMs = 0;
            pushEvent(outEvents, count, maxOut, RobotEventType::MpuTiltEnd, relTilt);
          }
        } else {
          sTiltEndStartMs = 0;
        }
      }
    }
  }

  // Poll PCF8574 P2 button every 50 ms (require 2 consecutive identical samples = 100 ms debounce)
  if (sHasPcf && (nowMs - sLastBtnPollMs >= 50)) {
    sLastBtnPollMs = nowMs;
    uint8_t inByte = 0xFF;
    if (pcfReadByte(inByte)) {
      const bool pressed = ((inByte >> PCF_PIN_BTN) & 0x01) == 0;
      if (pressed == sBtnCandidate) {
        if (sBtnStableCount < 2) ++sBtnStableCount;
      } else {
        sBtnCandidate = pressed;
        sBtnStableCount = 1;
      }
      if (sBtnStableCount >= 2 && sBtnCandidate != sLastBtnPressed) {
        sLastBtnPressed = sBtnCandidate;
        if (sLastBtnPressed) {
          sBtnPressStartMs = nowMs;
          sBtnHold5sFired = false;
        } else {
          if (!sBtnHold5sFired) {
            const uint32_t heldMs = nowMs - sBtnPressStartMs;
            if (heldMs >= 1800) {
              pushEvent(outEvents, count, maxOut, RobotEventType::ButtonHold2s);
            } else {
              pushEvent(outEvents, count, maxOut, RobotEventType::ButtonPress);
            }
          }
          sBtnHold5sFired = false;
        }
      } else if (sLastBtnPressed && !sBtnHold5sFired && (nowMs - sBtnPressStartMs >= 5000)) {
        sBtnHold5sFired = true;
        pushEvent(outEvents, count, maxOut, RobotEventType::ButtonHold5s);
      }
    }
  }

  return count;
}

bool hwHasPcf() { return sHasPcf; }
bool hwHasMpu() { return sHasMpu; }
float hwLastMagG() { return sLastMagG; }
float hwLastTiltDeg() { return sLastTiltDeg; }
float hwTiltGazeX() { return sGazeTiltX; }
float hwTiltGazeY() { return sGazeTiltY; }

}  // namespace lunox
