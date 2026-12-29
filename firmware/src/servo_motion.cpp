#include "servo_motion.h"
#include <Arduino.h>
#include <ESP32Servo.h>
#include <math.h>
#include "audio_engine.h"
#include "pins.h"

namespace lunox
{
  namespace
  {

    // CAD V6.5 verified collision-free limits (assemble_check.py 0.00 mm3 sweeps)
    constexpr float WAIST_MIN = 30.0f;
    constexpr float WAIST_MAX = 150.0f; // +-60 deg safe for waist cable bundle
    constexpr float NECK_MIN = 55.0f;
    constexpr float NECK_MAX = 125.0f;   // +-35 deg safe for 7P TFT harness
    constexpr float ARM_L_DOWN = 20.0f;  // 0% lift
    constexpr float ARM_L_UP = 160.0f;   // 100% lift (140 deg travel <= 145 deg CAD)
    constexpr float ARM_R_DOWN = 160.0f; // 0% lift (mirrored)
    constexpr float ARM_R_UP = 20.0f;    // 100% lift

    constexpr uint8_t SERVO_COUNT = 4;
    constexpr uint8_t IDX_WAIST = 0;
    constexpr uint8_t IDX_NECK = 1;
    constexpr uint8_t IDX_ARM_L = 2;
    constexpr uint8_t IDX_ARM_R = 3;

    constexpr uint32_t FRAME_MS = 20;
    constexpr uint32_t IDLE_DETACH_MS = 650;
    constexpr float MAX_VEL = 400.0f;  // deg/s
    constexpr float MAX_ACC = 4000.0f; // deg/s^2

    // Normalized analog 2-arm Gesture FSM (EMA smoothed, CAD V6.5 safe)
    constexpr uint8_t ADC_SAMPLES = 8;
    constexpr uint32_t MENU_RAISE_MS = 800;
    constexpr uint32_t MENU_BOUNCE_DELAY_MS = 150; 
    constexpr uint32_t MENU_BOUNCE_DELAY_MAX_MS = 1400;
    constexpr uint32_t MENU_BOUNCE_MS = 500;
    constexpr uint32_t FB_STABLE_MS = 60;
    constexpr float FB_STABLE_DEG = 2.0f;

    // Measured feedback (mean of 2 calibration runs): mV at servo 20 deg and 160 deg
    constexpr float FB_MV_20[2] = {1479.0f, 1455.0f}; // L, R
    constexpr float FB_MV_160[2] = {319.0f, 319.0f};
    constexpr float ARM_READY_PCT = 89.0f;
    constexpr float FB_DEAD_DEG = 8.0f;  // ignore smaller pulls
    constexpr float FB_FULL_DEG = 28.0f; // p = 1.0
    constexpr float FB_EMA_ALPHA = 0.28f;
    constexpr float FB_PREVIEW_P = 0.15f;
    constexpr float FB_HOLD_P = 0.50f;
    constexpr float FB_RELEASE_P = 0.30f;
    constexpr float FB_CONFIRM_P = 0.78f;
    constexpr float FB_STILL_DELTA_P = 0.025f;
    constexpr uint32_t FB_FAST_DEBOUNCE_MS = 40;
    constexpr uint32_t FB_HOLD_CONFIRM_MS = 250;
    constexpr uint32_t FB_ABANDON_RETURN_MS = 1600; // half-pull (15%..49%) left untouched -> auto return
    constexpr uint32_t FB_LOCKED_RETURN_MS = 1200;  // > PICK_CONFIRM_MS (700) so PickTwo never mid-bounces
    constexpr uint32_t FB_STALL_COOLDOWN_MS = 3500; // rest 3.5 s after a failed lift so servo stays cool
    constexpr uint8_t FB_STALL_MAX_FAILS = 3;       // 3 failed lifts -> stop & show LET GO! until head tap

    struct ServoSlot
    {
      uint8_t pin;
      float minDeg;
      float maxDeg;
      float centerDeg;
      Servo hw;
      bool attached;
      float currentDeg;
      float targetDeg;
    };

    ServoSlot sServos[SERVO_COUNT] = {
        {PIN_SERVO_WAIST, WAIST_MIN, WAIST_MAX, 90.0f, Servo(), false, 90.0f, 90.0f},
        {PIN_SERVO_NECK, NECK_MIN, NECK_MAX, 90.0f, Servo(), false, 90.0f, 90.0f},
        {PIN_SERVO_ARM_L, 20.0f, 160.0f, 90.0f, Servo(), false, 20.0f, 20.0f},
        {PIN_SERVO_ARM_R, 20.0f, 160.0f, 90.0f, Servo(), false, 160.0f, 160.0f},
    };

    enum class MenuStage : uint8_t
    {
      Inactive = 0,
      BounceDelay,
      RaiseArms,
      WaitingInput
    };

    struct ArmInput
    {
      uint8_t pin;
      float p;
      float prevP;
      float vMax;
      bool locked;
      uint32_t fastStartMs;
      uint32_t holdStartMs;
      uint32_t stillStartMs;
      uint32_t lockedStartMs;
    };

    bool sEnabled = true; // Default ON at boot (CAD V6.5 limits; press [s] to toggle)
    bool sReleased = true;
    bool sCalibHold = false;
    Expression sExpr = Expression::Neutral;
    uint32_t sExprStartMs = 0;
    uint32_t sLastFrameMs = 0;
    uint32_t sLastMoveMs = 0;
    float sEasingAlpha = 0.20f;
    float sVel[SERVO_COUNT] = {0.0f, 0.0f, 0.0f, 0.0f};
    uint32_t sStepLastMs = 0;
    float sDancePhase = 0.0f;
    uint32_t sDanceLastMs = 0;
    bool sMoving = false;
    bool sSneezeActive = false;
    uint32_t sSneezeStartMs = 0;
    bool sEchoCueActive = false;
    bool sEchoCueRight = false;
    uint32_t sEchoCueStartMs = 0;
    GameGesture sGameGesture = GameGesture::None;
    uint32_t sGameGestureStartMs = 0;
    bool sCelebrateActive = false;
    uint32_t sCelebrateStartMs = 0;
    bool sQuietPoseActive = false;
    uint32_t sQuietPoseStartMs = 0;

    MenuStage sMenuStage = MenuStage::Inactive;
    uint32_t sMenuStageStartMs = 0;
    uint32_t sRaiseDurationMs = MENU_RAISE_MS;
    float sLastPullVMax = 1.0f;
    ArmInput sArmIn[2] = {
        {PIN_FB_ARM_L, 0.0f, 0.0f, 0.0f, false, 0, 0, 0, 0},
        {PIN_FB_ARM_R, 0.0f, 0.0f, 0.0f, false, 0, 0, 0, 0},
    };
    bool sMoved[2] = {true, true};
    float sStableDeg[2] = {0.0f, 0.0f};
    uint32_t sStableSinceMs = 0;
    uint8_t sStallFails = 0;
    bool sArmStalled = false;
    bool sLastLiftStalled = false;

    void resetStallState()
    {
      sStallFails = 0;
      sArmStalled = false;
      sLastLiftStalled = false;
    }

    uint32_t readArmMv(uint8_t pin);

    float armLiftPctToDeg(bool isRight, float pct)
    {
      const float p = constrain(pct, 0.0f, 100.0f) * 0.01f;
      return isRight ? (ARM_R_DOWN + (ARM_R_UP - ARM_R_DOWN) * p)
                     : (ARM_L_DOWN + (ARM_L_UP - ARM_L_DOWN) * p);
    }

    float readArmDeg(uint8_t arm)
    { // arm: 0 = left, 1 = right
      const float mv = static_cast<float>(readArmMv(sArmIn[arm].pin));
      const float deg = 20.0f + (FB_MV_20[arm] - mv) * 140.0f / (FB_MV_20[arm] - FB_MV_160[arm]);
      return constrain(deg, 20.0f, 160.0f);
    }

    // Degrees pulled DOWN from the ready pose (negative = above it)
    float pullDeg(uint8_t arm)
    {
      const float up = armLiftPctToDeg(arm == 1, ARM_READY_PCT);
      return (arm == 0) ? (up - readArmDeg(arm)) : (readArmDeg(arm) - up);
    }

    float pullToP(float d)
    {
      return constrain((d - FB_DEAD_DEG) / (FB_FULL_DEG - FB_DEAD_DEG), 0.0f, 1.0f);
    }

    // Real position of any arm that is not being driven, so the next PWM starts where the arm is
    void syncArmCurrentDegFromFeedback()
    {
      for (uint8_t arm = 0; arm < 2; ++arm)
      {
        const uint8_t i = IDX_ARM_L + arm;
        if (sServos[i].attached && !sReleased)
          continue;
        sServos[i].currentDeg = readArmDeg(arm);
        sVel[i] = 0.0f;
      }
    }

    void attachSlot(uint8_t i)
    {
      if (!sEnabled)
        return;
      if (!sServos[i].attached)
      {
        if (i == IDX_ARM_L || i == IDX_ARM_R)
          sServos[i].currentDeg = readArmDeg(i - IDX_ARM_L);
        sServos[i].hw.setPeriodHertz(50);
        sServos[i].hw.attach(sServos[i].pin, 500, 2400);
        sServos[i].hw.setTimerWidth(16); // Must be called AFTER attach() (library resets to 10-bit)
        const int us = static_cast<int>(lroundf(500.0f + sServos[i].currentDeg * 1900.0f / 180.0f));
        sServos[i].hw.writeMicroseconds(us); // Prime LEDC immediately so stale duty never glitches pin
        sServos[i].attached = true;
      }
    }

    void attachAll()
    {
      for (uint8_t i = 0; i < SERVO_COUNT; ++i)
      {
        attachSlot(i);
      }
    }

    void detachSlot(uint8_t i)
    {
      if (sServos[i].attached)
      {
        sServos[i].hw.release(); // Zero LEDC duty before detach to avoid stale duty on re-attach
        sServos[i].hw.detach();
        sServos[i].attached = false;
      }
      sVel[i] = 0.0f;
      sStepLastMs = 0;
      // Actively pull detached servo signal pin LOW so adjacent SPI clock (GPIO18)
      // cannot couple into floating High-Z GPIO19 (right-arm twitch fix).
      pinMode(sServos[i].pin, OUTPUT);
      digitalWrite(sServos[i].pin, LOW);
    }

    void detachAll()
    {
      for (uint8_t i = 0; i < SERVO_COUNT; ++i)
      {
        detachSlot(i);
      }
      sReleased = true;
      sMoving = false;
    }

    void releaseAll()
    {
      for (uint8_t i = 0; i < SERVO_COUNT; ++i)
      {
        if (sServos[i].attached)
        {
          sServos[i].hw.release(); // Hardware 0% duty = solid 0V LOW, no LEDC thrash
        }
        sVel[i] = 0.0f;
      }
      sStepLastMs = 0;
      sReleased = true;
      sMoving = false;
    }

    uint32_t readArmMv(uint8_t pin)
    {
      uint32_t sum = 0;
      for (uint8_t i = 0; i < ADC_SAMPLES; ++i)
      {
        sum += analogReadMilliVolts(pin);
      }
      return sum / ADC_SAMPLES;
    }

    void setTargets(float waistDeg, float neckDeg, float armLPct, float armRPct, float alpha = 0.20f)
    {
      sServos[IDX_WAIST].targetDeg = constrain(waistDeg, WAIST_MIN, WAIST_MAX);
      sServos[IDX_NECK].targetDeg = constrain(neckDeg, NECK_MIN, NECK_MAX);
      sServos[IDX_ARM_L].targetDeg = armLiftPctToDeg(false, armLPct);
      sServos[IDX_ARM_R].targetDeg = armLiftPctToDeg(true, armRPct);
      sEasingAlpha = alpha;
    }

    void stepWrite(uint32_t nowMs)
    {
      if (sStepLastMs == 0)
      {
        sStepLastMs = nowMs - FRAME_MS;
      }
      const float dt = min<uint32_t>(nowMs - sStepLastMs, 40U) * 0.001f;
      sStepLastMs = nowMs;
      if (dt <= 0.0f)
        return;

      bool anyMoving = false;
      for (uint8_t i = 0; i < SERVO_COUNT; ++i)
      {
        if (!sServos[i].attached)
          continue;
        const float diff = sServos[i].targetDeg - sServos[i].currentDeg;
        const float lim = min(MAX_VEL, sqrtf(2.0f * MAX_ACC * fabsf(diff)));
        const float want = constrain(diff * sEasingAlpha / 0.02f, -lim, lim);
        sVel[i] += constrain(want - sVel[i], -MAX_ACC * dt, MAX_ACC * dt);
        sServos[i].currentDeg = constrain(sServos[i].currentDeg + sVel[i] * dt,
                                          sServos[i].minDeg,
                                          sServos[i].maxDeg);
        const float rem = sServos[i].targetDeg - sServos[i].currentDeg;
        if (fabsf(rem) > 0.6f || fabsf(sVel[i]) > 5.0f)
        {
          anyMoving = true;
          sLastMoveMs = nowMs;
        }
        const int us = static_cast<int>(lroundf(500.0f + sServos[i].currentDeg * 1900.0f / 180.0f));
        sServos[i].hw.writeMicroseconds(us);
      }
      sMoving = anyMoving;
    }

    void applyChoreography(uint32_t nowMs, float gazeXHint)
    {
      const uint32_t e = nowMs - sExprStartMs;
      const float t = e * 0.001f;

      if (sSneezeActive)
      {
        const uint32_t se = nowMs - sSneezeStartMs;
        if (se < 850)
        {
          setTargets(90.0f, 90.0f, 45.0f, 45.0f, 0.14f);
        }
        else if (se < 1200)
        {
          setTargets(90.0f, 75.0f, 95.0f, 95.0f, 0.45f);
        }
        else
        {
          sSneezeActive = false;
        }
        return;
      }

      if (sEchoCueActive)
      {
        const uint32_t ee = nowMs - sEchoCueStartMs;
        const float waistDeg = sEchoCueRight ? 98.0f : 82.0f;
        const float neckDeg = sEchoCueRight ? 100.0f : 80.0f;
        if (ee < 240)
        {
          // Distinct dip of cued arm + subtle waist/neck lean toward cued side
          setTargets(waistDeg, neckDeg,
                     sEchoCueRight ? ARM_READY_PCT : 45.0f,
                     sEchoCueRight ? 45.0f : ARM_READY_PCT,
                     0.42f);
        }
        else if (ee < 500)
        {
          setTargets(90.0f, 90.0f, ARM_READY_PCT, ARM_READY_PCT, 0.45f);
        }
        else
        {
          sEchoCueActive = false;
        }
        return;
      }

      if (sGameGesture != GameGesture::None)
      {
        const uint32_t ge = nowMs - sGameGestureStartMs;
        switch (sGameGesture)
        {
        case GameGesture::Nod:
          if (ge < 200)
            setTargets(90.0f, 106.0f, ARM_READY_PCT, ARM_READY_PCT, 0.34f);
          else if (ge < 420)
            setTargets(90.0f, 90.0f, ARM_READY_PCT, ARM_READY_PCT, 0.34f);
          else
            sGameGesture = GameGesture::None;
          break;
        case GameGesture::HeadShake:
          if (ge < 150)
            setTargets(90.0f, 74.0f, ARM_READY_PCT, ARM_READY_PCT, 0.38f);
          else if (ge < 310)
            setTargets(90.0f, 106.0f, ARM_READY_PCT, ARM_READY_PCT, 0.38f);
          else if (ge < 460)
            setTargets(90.0f, 78.0f, ARM_READY_PCT, ARM_READY_PCT, 0.38f);
          else if (ge < 620)
            setTargets(90.0f, 90.0f, ARM_READY_PCT, ARM_READY_PCT, 0.34f);
          else
            sGameGesture = GameGesture::None;
          break;
        case GameGesture::HipWiggle:
          if (ge < 620)
          {
            const float gt = static_cast<float>(ge) * 0.001f;
            setTargets(90.0f + 18.0f * sinf(gt * 16.0f),
                       90.0f + 8.0f * sinf(gt * 16.0f),
                       ARM_READY_PCT, ARM_READY_PCT, 0.34f);
          }
          else if (ge < 780)
          {
            setTargets(90.0f, 90.0f, ARM_READY_PCT, ARM_READY_PCT, 0.34f);
          }
          else
          {
            sGameGesture = GameGesture::None;
          }
          break;
        case GameGesture::LeanSigh:
          if (ge < 320)
            setTargets(104.0f, 76.0f, ARM_READY_PCT, ARM_READY_PCT, 0.28f);
          else if (ge < 620)
            setTargets(90.0f, 106.0f, ARM_READY_PCT, ARM_READY_PCT, 0.22f);
          else if (ge < 780)
            setTargets(90.0f, 90.0f, ARM_READY_PCT, ARM_READY_PCT, 0.24f);
          else
            sGameGesture = GameGesture::None;
          break;
        default:
          sGameGesture = GameGesture::None;
          break;
        }
        return;
      }

      if (sCelebrateActive)
      {
        const uint32_t ce = nowMs - sCelebrateStartMs;
        if (ce < 1500)
        {
          const float ct = static_cast<float>(ce) * 0.001f;
          setTargets(90.0f + 22.0f * sinf(ct * 8.0f),
                     90.0f + 10.0f * sinf(ct * 7.0f),
                     80.0f + 20.0f * sinf(ct * 14.0f),
                     80.0f + 20.0f * sinf(ct * 14.0f + 0.8f),
                     0.32f);
        }
        else
        {
          sCelebrateActive = false;
        }
        return;
      }

      if (sQuietPoseActive)
      {
        const uint32_t qe = nowMs - sQuietPoseStartMs;
        setTargets(90.0f, 90.0f, 5.0f, 5.0f, 0.16f);
        if (qe >= IDLE_DETACH_MS && !sMoving)
        {
          sQuietPoseActive = false;
          releaseAll();
        }
        return;
      }

      switch (sExpr)
      {
      case Expression::Neutral:
      {
        const float neckGaze = 90.0f - constrain(gazeXHint * 0.7f, -12.0f, 12.0f);
        setTargets(90.0f, neckGaze, 5.0f, 5.0f, 0.12f);
        break;
      }
      case Expression::Happy:
        setTargets(90.0f + 20.0f * sinf(t * 5.0f),
                   90.0f + 10.0f * sinf(t * 5.0f),
                   75.0f + 20.0f * sinf(t * 8.0f),
                   75.0f + 20.0f * sinf(t * 8.0f),
                   0.24f);
        break;
      case Expression::Love:
        setTargets(90.0f + 10.0f * sinf(t * 3.0f),
                   90.0f + 14.0f * sinf(t * 3.2f),
                   82.0f + 10.0f * sinf(t * 4.5f),
                   82.0f - 10.0f * sinf(t * 4.5f),
                   0.18f);
        break;
      case Expression::Enjoying:
        setTargets(90.0f + 16.0f * sinf(t * 6.5f),
                   90.0f + 8.0f * sinf(t * 6.5f),
                   65.0f + 20.0f * sinf(t * 9.0f),
                   65.0f - 20.0f * sinf(t * 9.0f),
                   0.24f);
        break;
      case Expression::Excited:
        setTargets(90.0f + 22.0f * sinf(t * 6.0f),
                   90.0f,
                   88.0f + 12.0f * sinf(t * 10.0f),
                   88.0f + 12.0f * sinf(t * 10.0f + 1.0f),
                   0.28f);
        break;
      case Expression::Curious:
        setTargets(90.0f, 68.0f, 38.0f, 10.0f, 0.16f);
        break;
      case Expression::Shy:
        setTargets(72.0f, 76.0f, 34.0f, 34.0f, 0.14f);
        break;
      case Expression::Surprised:
        if (e < 500)
        {
          setTargets(90.0f, 90.0f, 96.0f, 96.0f, 0.42f);
        }
        else
        {
          setTargets(90.0f, 90.0f, 35.0f, 35.0f, 0.14f);
        }
        break;
      case Expression::Angry:
        setTargets(90.0f + 12.0f * sinf(t * 11.0f),
                   90.0f + 8.0f * sinf(t * 11.0f),
                   45.0f + 35.0f * sinf(t * 13.0f),
                   45.0f - 35.0f * sinf(t * 13.0f),
                   0.35f);
        break;
      case Expression::Sad:
        setTargets(90.0f, 70.0f, 0.0f, 0.0f, 0.10f);
        break;
      case Expression::Dizzy:
      {
        const float decay = expf(-t * 0.45f);
        setTargets(90.0f + 18.0f * decay * sinf(t * 7.0f),
                   90.0f + 26.0f * decay * sinf(t * 9.0f),
                   50.0f + 30.0f * decay * sinf(t * 6.0f),
                   50.0f - 30.0f * decay * sinf(t * 6.0f),
                   0.22f);
        break;
      }
      case Expression::Scared:
        setTargets(90.0f + 8.0f * sinf(t * 12.0f),
                   90.0f + 12.0f * sinf(t * 13.0f),
                   80.0f + 20.0f * sinf(t * 14.0f),
                   80.0f - 20.0f * sinf(t * 14.0f),
                   0.34f);
        break;
      case Expression::LaserPew:
      {
        // 2-side LaserPew: turn LEFT (2 left-arm recoil kicks), then RIGHT (2 right-arm recoil kicks)
        if (e < 1500)
        {
          const bool kick = ((e >= 350 && e < 510) || (e >= 750 && e < 910));
          setTargets(65.0f, 65.0f, kick ? 96.0f : 48.0f, 10.0f, kick ? 0.42f : 0.26f);
        }
        else if (e < 3000)
        {
          const bool kick = ((e >= 1850 && e < 2010) || (e >= 2250 && e < 2410));
          setTargets(115.0f, 115.0f, 10.0f, kick ? 96.0f : 48.0f, kick ? 0.42f : 0.26f);
        }
        else
        {
          setTargets(90.0f, 90.0f, 10.0f, 10.0f, 0.22f);
        }
        break;
      }
      case Expression::Dance:
      {
        const uint16_t bpm = audioGetTempoBpm();
        if (bpm > 0)
        {
          const float dt = min<uint32_t>(nowMs - sDanceLastMs, 50U) * 0.001f;
          sDanceLastMs = nowMs;
          sDancePhase = fmodf(sDancePhase + dt * (static_cast<float>(bpm) / 60.0f) * static_cast<float>(PI),
                              2.0f * static_cast<float>(PI));
          const float pulse = audioGetBeatPulse(nowMs);
          const bool oddBeat = (audioGetBeatCount() & 1u) != 0;
          const float sway = sinf(sDancePhase);
          const float waist = 90.0f + 24.0f * sway;
          const float neck = 90.0f + 13.0f * sway + (oddBeat ? 4.0f : -4.0f) * pulse;
          const float baseArm = 44.0f + 16.0f * sinf(sDancePhase * 2.0f);
          const float armL = constrain(baseArm + (oddBeat ? -10.0f : 34.0f) * pulse, 8.0f, 96.0f);
          const float armR = constrain(baseArm + (oddBeat ? 34.0f : -10.0f) * pulse, 8.0f, 96.0f);
          setTargets(waist, neck, armL, armR, 0.34f);
        }
        else
        {
          sDanceLastMs = nowMs;
          setTargets(90.0f + 24.0f * sinf(t * 5.2f),
                     90.0f + 14.0f * sinf(t * 5.2f),
                     60.0f + 32.0f * sinf(t * 10.4f),
                     60.0f - 32.0f * sinf(t * 10.4f),
                     0.26f);
        }
        break;
      }
      case Expression::Boring:
      {
        const float neckLazy = 90.0f - constrain(gazeXHint * 0.55f, -10.0f, 10.0f);
        setTargets(90.0f, neckLazy, 0.0f, 0.0f, 0.08f);
        break;
      }
      case Expression::Winking:
        setTargets(90.0f + 10.0f * sinf(t * 2.5f),
                   76.0f,
                   18.0f,
                   65.0f + 15.0f * sinf(t * 6.0f),
                   0.22f);
        break;
      case Expression::Cool:
        setTargets(90.0f + 12.0f * sinf(t * 1.8f),
                   90.0f + 10.0f * sinf(t * 1.5f),
                   32.0f,
                   32.0f,
                   0.16f);
        break;
      case Expression::Silly:
        setTargets(90.0f + 18.0f * sinf(t * 4.5f),
                   90.0f + 18.0f * cosf(t * 4.0f),
                   55.0f + 30.0f * sinf(t * 7.5f),
                   55.0f - 30.0f * sinf(t * 7.5f),
                   0.26f);
        break;
      case Expression::Sleepy:
        // Gentle stretch-yawn lift then relax
        if (e < 1600)
        {
          setTargets(90.0f, 90.0f, 82.0f, 82.0f, 0.08f);
        }
        else
        {
          setTargets(90.0f, 90.0f, 4.0f, 4.0f, 0.10f);
        }
        break;
      case Expression::Sleeping:
        setTargets(90.0f, 90.0f, 0.0f, 0.0f, 0.12f);
        break;
      default:
        break;
      }
    }

    void clearOverrides()
    {
      sSneezeActive = false;
      sEchoCueActive = false;
      sGameGesture = GameGesture::None;
      sCelebrateActive = false;
      sQuietPoseActive = false;
    }

    void resetArmInput(ArmInput &a)
    {
      a.p = 0.0f;
      a.prevP = 0.0f;
      a.vMax = 0.0f;
      a.locked = false;
      a.fastStartMs = 0;
      a.holdStartMs = 0;
      a.stillStartMs = 0;
      a.lockedStartMs = 0;
    }

    // Arms are free: listen. An arm that is still down stays locked until it is back up.
    void enterWaiting(uint32_t nowMs)
    {
      for (uint8_t arm = 0; arm < 2; ++arm)
      {
        ArmInput &a = sArmIn[arm];
        resetArmInput(a);
        a.p = pullToP(pullDeg(arm));
        a.locked = (a.p >= FB_RELEASE_P);
        a.lockedStartMs = a.locked ? nowMs : 0;
      }
      sMenuStage = MenuStage::WaitingInput;
    }

    RobotEventType evaluateArm(ArmInput &a, uint32_t nowMs)
    {
      const float rawP = pullToP(pullDeg(&a == &sArmIn[1] ? 1 : 0));
      a.prevP = a.p;
      a.p = a.p * (1.0f - FB_EMA_ALPHA) + rawP * FB_EMA_ALPHA;
      if (a.p < 0.02f)
        a.p = 0.0f;

      const float vel = (a.p - a.prevP) / (static_cast<float>(FRAME_MS) * 0.001f);
      if (a.p >= FB_PREVIEW_P)
      {
        if (vel > a.vMax)
          a.vMax = vel;
      }
      else
      {
        a.vMax = 0.0f;
      }

      if (a.locked)
      {
        a.stillStartMs = 0;
        if (a.p < FB_RELEASE_P)
        {
          a.locked = false;
          a.fastStartMs = 0;
          a.holdStartMs = 0;
          a.lockedStartMs = 0;
        }
        return RobotEventType::None;
      }

      // Track half-pull (15%..34%) left untouched so the arm springs back up cleanly
      if (a.p >= FB_PREVIEW_P && a.p < FB_HOLD_P)
      {
        if (fabsf(a.p - a.prevP) < FB_STILL_DELTA_P)
        {
          if (a.stillStartMs == 0)
            a.stillStartMs = nowMs;
        }
        else
        {
          a.stillStartMs = 0;
        }
      }
      else
      {
        a.stillStartMs = 0;
      }

      // Hard pull confirm (fast debounce)
      if (a.p >= FB_CONFIRM_P)
      {
        if (a.fastStartMs == 0)
        {
          a.fastStartMs = nowMs;
        }
        else if (nowMs - a.fastStartMs >= FB_FAST_DEBOUNCE_MS)
        {
          a.locked = true;
          a.lockedStartMs = nowMs;
          sLastPullVMax = max(1.0f, a.vMax);
          return RobotEventType::ArmPullConfirm;
        }
        return RobotEventType::None;
      }
      a.fastStartMs = 0;

      // Soft deliberate hold confirm
      if (a.p >= FB_HOLD_P)
      {
        if (a.holdStartMs == 0)
        {
          a.holdStartMs = nowMs;
        }
        else if (nowMs - a.holdStartMs >= FB_HOLD_CONFIRM_MS)
        {
          a.locked = true;
          a.lockedStartMs = nowMs;
          sLastPullVMax = max(1.0f, a.vMax);
          return RobotEventType::ArmPullConfirm;
        }
        return RobotEventType::None;
      }

      a.holdStartMs = 0;
      return RobotEventType::None;
    }

  } // namespace

  void servoInit()
  {
    for (uint8_t i = 0; i < SERVO_COUNT; ++i)
    {
      sVel[i] = 0.0f;
      pinMode(sServos[i].pin, OUTPUT);
      digitalWrite(sServos[i].pin, LOW);
    }
    sStepLastMs = 0;
    resetStallState();
    Serial.println(F("[SERVO] 4-DOF MG90S ready (16-bit PWM, vel/acc limited, CAD V6.5 limits; press [s] to toggle)"));
  }

  void servoSetEnabled(bool enabled)
  {
    sEnabled = enabled;
    if (!enabled)
    {
      sCalibHold = false;
      sMenuStage = MenuStage::Inactive;
      resetStallState();
      detachAll();
    }
    else
    {
      attachAll();
      sReleased = false;
      sLastMoveMs = millis();
    }
  }

  bool servoIsEnabled()
  {
    return sEnabled;
  }

  void servoCenterForCalibration()
  {
    if (!sEnabled)
      sEnabled = true;
    sCalibHold = true;
    sReleased = false;
    sMenuStage = MenuStage::Inactive;
    resetStallState();
    attachAll();
    for (uint8_t i = 0; i < SERVO_COUNT; ++i)
    {
      sServos[i].targetDeg = sServos[i].centerDeg;
    }
    sEasingAlpha = 0.25f;
    Serial.println(F("[SERVO] Giu tam 90 do tat ca 4 servo (de lap horn)"));
  }

  bool servoIsCalibrating()
  {
    return sCalibHold;
  }

  void servoPrepareForOta()
  {
    sEnabled = false;
    sCalibHold = false;
    sMenuStage = MenuStage::Inactive;
    resetStallState();
    detachAll();
  }

  void servoSetExpression(Expression expr, uint32_t nowMs)
  {
    sCalibHold = false;
    clearOverrides();
    if (expr != Expression::ArmMenu)
    {
      sMenuStage = MenuStage::Inactive;
      resetStallState();
    }
    syncArmCurrentDegFromFeedback();
    if (expr == Expression::Dance)
    {
      sDancePhase = 0.0f;
      sDanceLastMs = nowMs;
    }
    sExpr = expr;
    sExprStartMs = nowMs;
    sLastMoveMs = nowMs;
    if (sEnabled)
    {
      attachAll();
      sReleased = false;
    }
  }

  void servoTriggerSneeze(uint32_t nowMs)
  {
    clearOverrides();
    syncArmCurrentDegFromFeedback();
    sSneezeActive = true;
    sSneezeStartMs = nowMs;
    sLastMoveMs = nowMs;
    if (sEnabled)
    {
      attachAll();
      sReleased = false;
    }
  }

  void servoTriggerEchoCue(bool isRight, uint32_t nowMs)
  {
    clearOverrides();
    resetStallState();
    syncArmCurrentDegFromFeedback();
    sEchoCueActive = true;
    sEchoCueRight = isRight;
    sEchoCueStartMs = nowMs;
    sLastMoveMs = nowMs;
    if (sEnabled)
    {
      sMenuStage = MenuStage::Inactive;
      attachAll();
      sReleased = false;
    }
  }

  void servoTriggerGameGesture(GameGesture gesture, uint32_t nowMs)
  {
    if (gesture == GameGesture::None)
      return;
    clearOverrides();
    resetStallState();
    syncArmCurrentDegFromFeedback();
    sGameGesture = gesture;
    sGameGestureStartMs = nowMs;
    sLastMoveMs = nowMs;
    if (sEnabled)
    {
      sMenuStage = MenuStage::Inactive;
      attachAll();
      sReleased = false;
    }
  }

  void servoTriggerCelebrate(uint32_t nowMs)
  {
    clearOverrides();
    syncArmCurrentDegFromFeedback();
    sCelebrateActive = true;
    sCelebrateStartMs = nowMs;
    sLastMoveMs = nowMs;
    if (sEnabled)
    {
      sMenuStage = MenuStage::Inactive;
      attachAll();
      sReleased = false;
    }
  }

  void servoEnterQuietPose(uint32_t nowMs)
  {
    clearOverrides();
    syncArmCurrentDegFromFeedback();
    sMenuStage = MenuStage::Inactive;
    sQuietPoseActive = true;
    sQuietPoseStartMs = nowMs;
    sLastMoveMs = nowMs;
    if (sEnabled)
    {
      attachAll();
      sReleased = false;
    }
  }

  void servoStartArmInput(uint32_t nowMs, bool raiseFirst)
  {
    sCalibHold = false;
    clearOverrides();
    resetStallState();
    sExpr = Expression::ArmMenu;
    resetArmInput(sArmIn[0]);
    resetArmInput(sArmIn[1]);

    if (!sEnabled)
    {
      sMenuStage = MenuStage::Inactive;
      return;
    }

    sRaiseDurationMs = MENU_RAISE_MS;
    sMenuStageStartMs = nowMs;
    sMoved[0] = true;
    sMoved[1] = true;
    if (raiseFirst)
    {
      syncArmCurrentDegFromFeedback();
      attachAll();
      sReleased = false;
      setTargets(90.0f, 90.0f, ARM_READY_PCT, ARM_READY_PCT, 0.24f);
      sMenuStage = MenuStage::RaiseArms;
    }
    else
    {
      detachSlot(IDX_ARM_L);
      detachSlot(IDX_ARM_R);
      enterWaiting(nowMs);
    }
  }

  void servoBounceBackArms(uint32_t nowMs)
  {
    sCalibHold = false;
    clearOverrides();
    sExpr = Expression::ArmMenu;

    if (!sEnabled)
    {
      resetArmInput(sArmIn[0]);
      resetArmInput(sArmIn[1]);
      sMenuStage = MenuStage::Inactive;
      return;
    }

    sMoved[0] = pullDeg(0) > FB_DEAD_DEG;
    sMoved[1] = pullDeg(1) > FB_DEAD_DEG;
    if (!sMoved[0] && !sMoved[1])
    {
      enterWaiting(nowMs); // nothing to lift
      return;
    }

    resetArmInput(sArmIn[0]);
    resetArmInput(sArmIn[1]);
    if (sMoved[0])
      detachSlot(IDX_ARM_L);
    if (sMoved[1])
      detachSlot(IDX_ARM_R);
    sStableDeg[0] = readArmDeg(0);
    sStableDeg[1] = readArmDeg(1);
    sStableSinceMs = nowMs;
    sRaiseDurationMs = MENU_BOUNCE_MS;
    sMenuStageStartMs = nowMs;
    sMenuStage = MenuStage::BounceDelay;
  }

  void servoClearArmStall(uint32_t nowMs)
  {
    resetStallState();
    servoStartArmInput(nowMs, true);
  }

  void servoCancelArmMenu()
  {
    syncArmCurrentDegFromFeedback();
    sMenuStage = MenuStage::Inactive;
    resetStallState();
    resetArmInput(sArmIn[0]);
    resetArmInput(sArmIn[1]);
  }

  RobotEvent servoUpdate(uint32_t nowMs, float gazeXHint, ArmLiveState &outArm)
  {
    RobotEvent ev;
    outArm.active = (sMenuStage != MenuStage::Inactive);
    outArm.stalled = sArmStalled;
    outArm.ready = (sMenuStage == MenuStage::WaitingInput && !sArmStalled);
    outArm.leftP = sArmIn[0].p;
    outArm.rightP = sArmIn[1].p;
    outArm.lastPullVMax = sLastPullVMax;
    outArm.anyPulling = (sArmIn[0].p >= FB_PREVIEW_P || sArmIn[1].p >= FB_PREVIEW_P);

    if (!sEnabled || (nowMs - sLastFrameMs < FRAME_MS))
      return ev;
    sLastFrameMs = nowMs;

    if (sCalibHold)
    {
      stepWrite(nowMs);
      return ev;
    }

    if (sMenuStage != MenuStage::Inactive)
    {
      switch (sMenuStage)
      {
      case MenuStage::BounceDelay:
      {
        sMoving = false;
        const float l = readArmDeg(0);
        const float r = readArmDeg(1);
        if (fabsf(l - sStableDeg[0]) > FB_STABLE_DEG || fabsf(r - sStableDeg[1]) > FB_STABLE_DEG)
        {
          sStableSinceMs = nowMs;
          sStableDeg[0] = l;
          sStableDeg[1] = r;
        }
        const uint32_t waited = nowMs - sMenuStageStartMs;
        if ((waited >= MENU_BOUNCE_DELAY_MS && nowMs - sStableSinceMs >= FB_STABLE_MS) ||
            waited >= MENU_BOUNCE_DELAY_MAX_MS)
        {
          attachSlot(IDX_WAIST);
          attachSlot(IDX_NECK);
          if (sMoved[0])
            attachSlot(IDX_ARM_L); // attachSlot reads the real angle
          if (sMoved[1])
            attachSlot(IDX_ARM_R);
          sReleased = false;
          sStepLastMs = 0;
          setTargets(90.0f, 90.0f, ARM_READY_PCT, ARM_READY_PCT, 0.50f);
          sMenuStage = MenuStage::RaiseArms;
          sMenuStageStartMs = nowMs;
        }
        break;
      }
      case MenuStage::RaiseArms:
      {
        stepWrite(nowMs);
        const bool isBounce = (sRaiseDurationMs == MENU_BOUNCE_MS);
        const bool arrived = isBounce &&
                             (!sMoved[0] || pullDeg(0) < 3.0f) &&
                             (!sMoved[1] || pullDeg(1) < 3.0f);
        if (arrived || nowMs - sMenuStageStartMs >= sRaiseDurationMs)
        {
          if (isBounce)
          {
            const bool stillDown = (sMoved[0] && pullDeg(0) >= 14.0f) ||
                                   (sMoved[1] && pullDeg(1) >= 14.0f);
            if (!stillDown)
            {
              resetStallState();
            }
            else
            {
              sLastLiftStalled = true;
              if (sStallFails < 255)
                ++sStallFails;
              if (sStallFails >= FB_STALL_MAX_FAILS)
              {
                sArmStalled = true;
                Serial.println(F("[ARM] Stalled 3x -> LET GO! (tap head to retry)"));
              }
              else
              {
                Serial.printf("[ARM] Lift stalled (%u/%u) -> cooling %lums\n",
                              sStallFails,
                              FB_STALL_MAX_FAILS,
                              static_cast<unsigned long>(FB_STALL_COOLDOWN_MS));
              }
            }
          }
          detachSlot(IDX_ARM_L);
          detachSlot(IDX_ARM_R);
          enterWaiting(nowMs);
          outArm.stalled = sArmStalled;
          outArm.ready = !sArmStalled;
        }
        break;
      }
      case MenuStage::WaitingInput:
      {
        sMoving = false;
        if (sArmStalled)
        {
          outArm.stalled = true;
          outArm.ready = false;
          outArm.leftP = 0.0f;
          outArm.rightP = 0.0f;
          outArm.anyPulling = false;
          break;
        }
        const RobotEventType evL = evaluateArm(sArmIn[0], nowMs);
        const RobotEventType evR = evaluateArm(sArmIn[1], nowMs);
        if (evR == RobotEventType::ArmPullConfirm)
        {
          ev.type = RobotEventType::ArmPullConfirm;
          ev.value = 1.0f;
        }
        else if (evL == RobotEventType::ArmPullConfirm)
        {
          ev.type = RobotEventType::ArmPullConfirm;
          ev.value = 0.0f;
        }
        else
        {
          const uint32_t abandonMs = sLastLiftStalled ? FB_STALL_COOLDOWN_MS : FB_ABANDON_RETURN_MS;
          const uint32_t lockedRetryMs = sLastLiftStalled ? FB_STALL_COOLDOWN_MS : FB_LOCKED_RETURN_MS;
          for (uint8_t i = 0; i < 2; ++i)
          {
            const bool halfAbandoned = (sArmIn[i].stillStartMs != 0 &&
                                        (nowMs - sArmIn[i].stillStartMs >= abandonMs));
            const bool ignoredLocked = (sArmIn[i].locked && sArmIn[i].lockedStartMs != 0 &&
                                        (nowMs - sArmIn[i].lockedStartMs >= lockedRetryMs));
            if (halfAbandoned || ignoredLocked)
            {
              servoBounceBackArms(nowMs);
              outArm.ready = false;
              outArm.leftP = 0.0f;
              outArm.rightP = 0.0f;
              outArm.anyPulling = false;
              Serial.println(F("[ARM] Auto-return half/ignored pull -> ready pose"));
              break;
            }
          }
        }
        if (ev.type != RobotEventType::None || sMenuStage == MenuStage::WaitingInput)
        {
          outArm.leftP = sArmIn[0].p;
          outArm.rightP = sArmIn[1].p;
          outArm.lastPullVMax = sLastPullVMax;
          outArm.anyPulling = (sArmIn[0].p >= FB_PREVIEW_P || sArmIn[1].p >= FB_PREVIEW_P);
        }
        break;
      }
      default:
        break;
      }
      return ev;
    }

    if (sReleased)
    {
      return ev;
    }

    applyChoreography(nowMs, gazeXHint);
    if (sReleased)
      return ev;
    stepWrite(nowMs);

    // Release PWM duty to 0V when resting quietly (keeps LEDC allocated, zero crosstalk)
    if ((sExpr == Expression::Neutral || sExpr == Expression::Boring ||
         sExpr == Expression::Sad || sExpr == Expression::Sleeping) &&
        !sSneezeActive && !sEchoCueActive && (sGameGesture == GameGesture::None) && !sCelebrateActive && !sQuietPoseActive &&
        !sMoving && (nowMs - sLastMoveMs >= IDLE_DETACH_MS))
    {
      releaseAll();
    }

    return ev;
  }

  bool servoIsMoving()
  {
    return sMoving;
  }

} // namespace lunox