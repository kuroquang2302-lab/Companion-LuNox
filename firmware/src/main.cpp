/**
 * LuNox — v1.0.0 Modular Firmware Orchestrator (src/main.cpp)
 *
 * Modules (strictly decoupled):
 *   - hw_bus        : Thread-safe I2C mutex, PCF8574 (P0..P3), 5-pattern Haptics, 3D MPU6050
 *   - sensors_input : Capacitive Touch (G32/G33, cat-petting hold ladder) + Radar (G34)
 *   - audio_engine  : Core 0 I2S 16 kHz synth SFX + 4 beat-synced Music Box melodies (melodies.h)
 *   - led_ring      : 24-LED WS2812FX ring (cap 90/255) + VU meter + festive beat lightshow
 *   - face_engine   : Single 240x240 8-bit sprite (20 monochrome eyes, CLIP 208x172, QR overlays)
 *   - game_engine   : 4-Pizza Menu + 4 focused mini-games (SLOT, PICK, ECHO, TIMER)
 *   - servo_motion  : 4-DOF MG90S choreography (CAD V6.5 limits) + spring-return Gesture FSM
 *   - net_ota       : AP/STA WebServer(80), 3-state QR onboarding, NVS, NTP occasions, OTA
 */

#include <Arduino.h>
#include <ctype.h>
#include "audio_engine.h"
#include "face_engine.h"
#include "first_time_guide.h"
#include "game_engine.h"
#include "hw_bus.h"
#include "led_ring.h"
#include "lunox_types.h"
#include "net_ota.h"
#include "sensors_input.h"
#include "servo_motion.h"

using namespace lunox;

namespace {

constexpr uint32_t NOX_SLEEP_ANIM_MS    = 2200;
constexpr uint32_t IDLE_AUTO_SLEEP_MS   = 180000;  // 3 min total inactivity -> Sleepy
constexpr uint32_t IDLE_SKIT_MIN_MS     = 14000;
constexpr uint32_t IDLE_SKIT_MAX_MS     = 22000;
constexpr uint32_t SHAKE_ANGRY_WINDOW   = 15000;
constexpr uint32_t HEAD_LOVE_WINDOW_MS  = 8000;
constexpr uint32_t MANUAL_WAKE_GRACE_MS = 1800000UL;  // 30 min override during Nox window
constexpr uint32_t NOX_IDLE_SLEEP_MS    = 60000UL;    // 60 s idle before night sleep inside Nox window
constexpr uint32_t BOOT_OVERLAY_MS      = 1500;
constexpr uint32_t WIFI_RESULT_MS       = 1800;
constexpr uint32_t MENU_AUTO_COOLDOWN_MS = 150000UL;  // 2.5 min between autonomous invites
constexpr uint32_t WAKE_GRUMPY_MS       = 2200;
constexpr uint32_t PURR_INTERVAL_MS     = 235;
constexpr uint32_t HEARTBEAT_INTERVAL_MS = 1400;

enum class IdleSkit : uint8_t {
  LaserPew = 0,
  Dance,
  TinySneeze,
  Curious,
  DaydreamLove,
  BoringWait,
  StretchYawn,
  WinkingPlay,
  CoolPose,
  SillyGoof,
  Count
};

Expression sCurrentExpr = Expression::Neutral;
uint32_t sExprEnterMs = 0;
uint32_t sExprDurationMs = 0;  // 0 = persistent until next event
uint32_t sLastInteractMs = 0;
uint32_t sNextIdleSkitMs = 0;
uint8_t sLastSkitIdx = 255;

bool sPendingNoxBlank = false;
uint32_t sNoxBlankAtMs = 0;

bool sSneezeStage2Pending = false;
uint32_t sSneezeBurstAtMs = 0;
uint8_t sLaserShotsFired = 0;

uint32_t sLastHeadTapMs = 0;
uint8_t sHeadTapCombo = 0;
uint32_t sLastShakeMs = 0;
bool sHasShaken = false;
bool sTiltedNow = false;

ArmLiveState sArmState;
uint32_t sLastAutoMenuMs = 0;
bool sHeadPetting = false;
uint32_t sLastPurrMs = 0;
uint32_t sLastHeartbeatMs = 0;
uint8_t sVibTestIdx = 0;

SystemOverlay sOverlay = SystemOverlay::None;
uint32_t sOverlayEndMs = 0;
bool sBootOnboardingDone = false;
bool sWifiConnectedFollowupHappy = false;
bool sWifiFailedReopenPortal = false;
bool sMorningGreetedToday = false;
bool sWakeGrumpyPending = false;
uint32_t sWakeGrumpyAtMs = 0;
uint32_t sLastEveningCheckMs = 0;
uint32_t sLastNoxCheckMs = 0;

uint8_t sFaceRot = 2;
uint8_t sSongTestIdx = 0;
bool sNoxInitSynced = false;
bool sWasInNoxWindow = false;
bool sManualWakeGrace = false;
uint32_t sManualWakeStartMs = 0;
bool sAutoSleepPending = false;
uint32_t sLastPortalFaceMs = 0;

bool sWifiCmdActive = false;
char sWifiCmdBuf[104] = {};
uint8_t sWifiCmdLen = 0;

bool sSysCmdActive = false;
char sSysCmdBuf[24] = {};
uint8_t sSysCmdLen = 0;

uint32_t sLoopLastUs = 0;
uint32_t sLoopMaxUs = 0;

void grantManualWake(uint32_t nowMs) {
  sManualWakeGrace = true;
  sManualWakeStartMs = nowMs;
}

void scheduleNextIdleSkit(uint32_t nowMs) {
  sNextIdleSkitMs = nowMs + IDLE_SKIT_MIN_MS + static_cast<uint32_t>(random(0, IDLE_SKIT_MAX_MS - IDLE_SKIT_MIN_MS));
}

AudioCmdType defaultSoundFor(Expression expr) {
  switch (expr) {
    case Expression::Happy:     return AudioCmdType::ToneHappy;
    case Expression::Love:      return AudioCmdType::ToneLove;
    case Expression::Enjoying:  return AudioCmdType::ToneEnjoy;
    case Expression::Excited:   return AudioCmdType::ToneLumos;
    case Expression::Curious:   return AudioCmdType::ToneCurious;
    case Expression::Shy:       return AudioCmdType::ToneHappy;
    case Expression::Surprised: return AudioCmdType::ToneSurprised;
    case Expression::Angry:     return AudioCmdType::ToneAngry;
    case Expression::Sad:       return AudioCmdType::ToneSad;
    case Expression::Dizzy:     return AudioCmdType::ToneDizzy;
    case Expression::Scared:    return AudioCmdType::ToneScared;
    case Expression::LaserPew:  return AudioCmdType::ToneLaserPew;
    case Expression::Dance:     return AudioCmdType::ToneDance;
    case Expression::Winking:   return AudioCmdType::ToneHappy;
    case Expression::Cool:      return AudioCmdType::ToneLumos;
    case Expression::Silly:     return AudioCmdType::ToneEnjoy;
    case Expression::Sleeping:  return AudioCmdType::ToneNox;
    default:                    return AudioCmdType::ToneLumos;
  }
}

AudioCmdType occasionToSong(Occasion occ) {
  switch (occ) {
    case Occasion::Christmas: return AudioCmdType::SongChristmas;
    case Occasion::Birthday:  return AudioCmdType::SongBirthday;
    case Occasion::Tet:       return AudioCmdType::SongTet;
    case Occasion::Magic:
    default:                  return AudioCmdType::SongMagic;
  }
}

Occasion songToOccasion(AudioCmdType song) {
  switch (song) {
    case AudioCmdType::SongChristmas: return Occasion::Christmas;
    case AudioCmdType::SongBirthday:  return Occasion::Birthday;
    case AudioCmdType::SongTet:       return Occasion::Tet;
    case AudioCmdType::SongMagic:     return Occasion::Magic;
    default:                          return Occasion::None;
  }
}

void setState(Expression expr,
              uint32_t nowMs,
              uint32_t durationMs = 0,
              bool playSound = true,
              uint32_t vibMs = 0) {
  if (sCurrentExpr == Expression::Dance && expr != Expression::Dance) {
    audioStop();
  }
  sCurrentExpr = expr;
  sExprEnterMs = nowMs;
  sExprDurationMs = durationMs;
  sPendingNoxBlank = false;
  sSneezeStage2Pending = false;
  sWakeGrumpyPending = false;
  sAutoSleepPending = false;
  sLaserShotsFired = 0;
  if (expr != Expression::Enjoying && expr != Expression::Love) {
    sHeadPetting = false;
  }

  faceSetExpression(expr, nowMs);
  ledApplyExpression(expr);

  if (expr == Expression::ArmMenu) {
    servoStartArmInput(nowMs, true);
  } else {
    if (gameIsActive()) {
      gameCancel();
    }
    if (expr == Expression::Neutral) {
      scheduleNextIdleSkit(nowMs);
    }
    servoSetExpression(expr, nowMs);
    if (playSound && expr != Expression::Neutral && expr != Expression::Sleepy &&
        expr != Expression::LaserPew) {
      audioEnqueue(defaultSoundFor(expr));
    }
  }

  if (vibMs > 0) {
    hwTriggerVibration(nowMs, vibMs);
  }
  if (expr == Expression::Love) {
    sLastHeartbeatMs = nowMs;
    hwPlayHaptic(nowMs, HapticPattern::Heartbeat);
  }

  if (expr == Expression::Sleeping) {
    sPendingNoxBlank = true;
    sNoxBlankAtMs = nowMs + NOX_SLEEP_ANIM_MS;
  }

  Serial.printf("[STATE] %s (dur=%lu ms)\n",
                expressionName(expr),
                static_cast<unsigned long>(durationMs));
}

void triggerIdleSkit(uint8_t idx, uint32_t nowMs) {
  sLastSkitIdx = idx;
  switch (static_cast<IdleSkit>(idx)) {
    case IdleSkit::LaserPew:
      setState(Expression::LaserPew, nowMs, 3300, false);
      break;
    case IdleSkit::Dance:
      setState(Expression::Dance, nowMs, 2600, true);
      break;
    case IdleSkit::TinySneeze:
      setState(Expression::Curious, nowMs, 0, false);
      servoTriggerSneeze(nowMs);
      audioEnqueue(AudioCmdType::ToneSneeze);
      sSneezeStage2Pending = true;
      sSneezeBurstAtMs = nowMs + 850;
      Serial.println(F("[SKIT] TinySneeze wind-up..."));
      break;
    case IdleSkit::Curious:
      setState(Expression::Curious, nowMs, 3800, true);
      break;
    case IdleSkit::DaydreamLove:
      setState(Expression::Love, nowMs, 3600, true);
      break;
    case IdleSkit::BoringWait:
      setState(Expression::Boring, nowMs, 4500, false);
      break;
    case IdleSkit::StretchYawn:
      setState(Expression::Sleepy, nowMs, 4000, false);
      break;
    case IdleSkit::WinkingPlay:
      setState(Expression::Winking, nowMs, 3400, true, 35);
      break;
    case IdleSkit::CoolPose:
      setState(Expression::Cool, nowMs, 3800, true);
      break;
    case IdleSkit::SillyGoof:
      setState(Expression::Silly, nowMs, 3600, true, 40);
      break;
    default:
      break;
  }
}

void setOverlay(SystemOverlay ov, uint32_t nowMs, uint32_t durationMs = 0) {
  sOverlay = ov;
  sOverlayEndMs = (durationMs > 0) ? (nowMs + durationMs) : 0;
  if (ov != SystemOverlay::None) {
    sPendingNoxBlank = false;
    sSneezeStage2Pending = false;
    sWakeGrumpyPending = false;
    sAutoSleepPending = false;
  }
  faceSetOverlay(ov, nowMs);
}

uint32_t songDurationMs(AudioCmdType songCmd) {
  switch (songCmd) {
    case AudioCmdType::SongChristmas: return 20000;
    case AudioCmdType::SongMagic:     return 17500;
    case AudioCmdType::SongBirthday:  return 14500;
    case AudioCmdType::SongTet:       return 12500;
    default:                          return 12000;
  }
}

void playMusicPerformance(AudioCmdType songCmd, Occasion occ, uint32_t nowMs) {
  if (gameIsActive()) {
    gameCancel();
    servoCancelArmMenu();
  }
  setState(Expression::Dance, nowMs, songDurationMs(songCmd), false);
  ledApplyOccasion(occ);
  audioEnqueue(songCmd);
  hwPlayHaptic(nowMs, HapticPattern::Fanfare);
}

void applyGameOutput(const GameTickOutput& out, uint32_t nowMs) {
  if (out.triggerAudio) {
    audioEnqueue(out.audioCmd);
  }
  if (out.haptic != HapticPattern::None) {
    hwPlayHaptic(nowMs, out.haptic);
  } else if (out.vibMs > 0) {
    hwTriggerVibration(nowMs, out.vibMs);
  }
  if (out.requestServoCancel) {
    servoCancelArmMenu();
  }
  if (out.requestServoClearStall) {
    servoClearArmStall(nowMs);
  } else if (out.requestServoQuiet) {
    servoEnterQuietPose(nowMs);
  } else if (out.requestServoEchoCue) {
    servoTriggerEchoCue(out.echoCueRight, nowMs);
  } else if (out.gameGesture != GameGesture::None) {
    servoTriggerGameGesture(out.gameGesture, nowMs);
  } else if (out.requestServoCelebrate) {
    servoTriggerCelebrate(nowMs);
  } else if (out.requestServoBounce) {
    servoBounceBackArms(nowMs);
  } else if (out.requestServoArms) {
    servoStartArmInput(nowMs, out.requestServoRaise);
  }
  if (out.exitToExpr) {
    if (out.nextExpr == Expression::Sleeping) {
      sManualWakeGrace = false;
    } else {
      sLastInteractMs = nowMs;
      grantManualWake(nowMs);
    }
    if (out.nextExpr == Expression::Dance) {
      const Occasion occ = netGetTodayOccasion();
      if (occ != Occasion::None) {
        playMusicPerformance(occasionToSong(occ), occ, nowMs);
        return;
      }
      if (random(0, 2) == 0) {
        playMusicPerformance(AudioCmdType::SongMagic, Occasion::Magic, nowMs);
        return;
      }
    }
    setState(out.nextExpr, nowMs, out.exprDurationMs, out.playDefaultSound, 0);
  }
}

void startRadialMenu(uint32_t nowMs) {
  if (!servoIsEnabled()) {
    Serial.println(F("[MENU] Servos OFF - press [s] to enable"));
    return;
  }
  sHeadPetting = false;
  sLastAutoMenuMs = nowMs;
  gameOpenRadialMenu(nowMs);
  setState(Expression::ArmMenu, nowMs, 0, false);
  audioEnqueue(AudioCmdType::ToneCurious);
}

void startMiniGame(uint32_t nowMs, bool isAuto) {
  if (!servoIsEnabled()) {
    if (!isAuto) {
      Serial.println(F("[MENU] Servos OFF - press [s] to enable"));
    }
    return;
  }
  sHeadPetting = false;
  sLastAutoMenuMs = nowMs;
  gameOpenQuickPick(nowMs, isAuto);
  setState(Expression::ArmMenu, nowMs, 0, false);
  audioEnqueue(AudioCmdType::ToneCurious);
}

void handleNetEvent(NetEvent ev, uint32_t nowMs) {
  switch (ev) {
    case NetEvent::PortalStarted:
      if (gameIsActive() || sCurrentExpr == Expression::ArmMenu) {
        gameCancel();
        servoCancelArmMenu();
      }
      sHeadPetting = false;
      sWifiConnectedFollowupHappy = false;
      sWifiFailedReopenPortal = false;
      setOverlay(SystemOverlay::WifiPortal, nowMs, 0);
      servoSetExpression(Expression::Neutral, nowMs);
      audioEnqueue(AudioCmdType::ToneConfirm);
      hwTriggerVibration(nowMs, 40);
      break;

    case NetEvent::Connecting:
      sWifiConnectedFollowupHappy = false;
      sWifiFailedReopenPortal = false;
      setOverlay(SystemOverlay::WifiConnecting, nowMs, 0);
      break;

    case NetEvent::Connected:
      sWifiConnectedFollowupHappy = true;
      sWifiFailedReopenPortal = false;
      setOverlay(SystemOverlay::WifiConnected, nowMs, WIFI_RESULT_MS);
      audioEnqueue(AudioCmdType::ToneConfirm);
      hwTriggerVibration(nowMs, 45);
      break;

    case NetEvent::ConnectFailed:
      sWifiConnectedFollowupHappy = false;
      sWifiFailedReopenPortal = true;
      setOverlay(SystemOverlay::WifiFailed, nowMs, WIFI_RESULT_MS);
      audioEnqueue(AudioCmdType::ToneError);
      hwTriggerVibration(nowMs, 90);
      break;

    case NetEvent::PortalTimeout:
      sWifiConnectedFollowupHappy = false;
      sWifiFailedReopenPortal = false;
      setOverlay(SystemOverlay::WifiFailed, nowMs, WIFI_RESULT_MS);
      audioEnqueue(AudioCmdType::ToneError);
      hwTriggerVibration(nowMs, 90);
      break;

    case NetEvent::PortalClosedOffline:
      sWifiConnectedFollowupHappy = false;
      sWifiFailedReopenPortal = false;
      setOverlay(SystemOverlay::None, nowMs, 0);
      setState(Expression::Neutral, nowMs, 0, false);
      audioEnqueue(AudioCmdType::ToneConfirm);
      break;

    default:
      break;
  }
}

void handleEvent(const RobotEvent& ev, uint32_t nowMs) {
  if (ev.type != RobotEventType::RadarLeft) {
    sLastInteractMs = nowMs;
  }

  switch (ev.type) {
    case RobotEventType::TouchBothHold2s:
      if (sOverlay != SystemOverlay::None || gameIsActive()) break;
      sHeadPetting = false;
      if (sCurrentExpr == Expression::Sleeping) {
        grantManualWake(nowMs);
        if (netIsInNoxWindow()) {
          setState(Expression::Sleepy, nowMs, 0, false, 40);
          sWakeGrumpyPending = true;
          sWakeGrumpyAtMs = nowMs + WAKE_GRUMPY_MS;
        } else {
          setState(Expression::Excited, nowMs, 3800, true, 45);
        }
      } else {
        sManualWakeGrace = false;
        setState(Expression::Sleeping, nowMs, 0, true, 45);
      }
      break;

    case RobotEventType::TouchHeadTap:
      if (sOverlay == SystemOverlay::WifiSettingsQr) {
        setOverlay(SystemOverlay::None, nowMs, 0);
        if (sWifiConnectedFollowupHappy) {
          sWifiConnectedFollowupHappy = false;
          setState(Expression::Happy, nowMs, 1800, false);
        } else {
          setState(Expression::Neutral, nowMs, 0, false);
        }
        break;
      }
      if (sOverlay != SystemOverlay::None) break;
      if (gameIsActive()) {
        applyGameOutput(gameHandleEvent(ev, nowMs, sArmState), nowMs);
        break;
      }
      if (sCurrentExpr == Expression::Sleeping) {
        grantManualWake(nowMs);
        sHeadTapCombo = 0;
        if (netIsInNoxWindow()) {
          setState(Expression::Sleepy, nowMs, 0, false, 35);
          sWakeGrumpyPending = true;
          sWakeGrumpyAtMs = nowMs + WAKE_GRUMPY_MS;
        } else {
          setState(Expression::Happy, nowMs, 3800, true, 40);
        }
      } else {
        if (netIsInNoxWindow()) {
          grantManualWake(nowMs);
        }
        if (nowMs - sLastHeadTapMs < HEAD_LOVE_WINDOW_MS) {
          sHeadTapCombo = (sHeadTapCombo < 3) ? static_cast<uint8_t>(sHeadTapCombo + 1) : 1;
        } else {
          sHeadTapCombo = 1;
        }
        if (sHeadTapCombo == 1) {
          setState(Expression::Happy, nowMs, 3800, true, 35);
        } else if (sHeadTapCombo == 2) {
          setState(Expression::Winking, nowMs, 3800, true, 40);
        } else {
          setState(Expression::Shy, nowMs, 4000, true, 35);
        }
      }
      sLastHeadTapMs = nowMs;
      break;

    case RobotEventType::TouchHeadPetStart:
      if (sOverlay != SystemOverlay::None) break;
      if (gameIsActive()) {
        applyGameOutput(gameHandleEvent(ev, nowMs, sArmState), nowMs);
        break;
      }
      if (sCurrentExpr != Expression::Sleeping) {
        grantManualWake(nowMs);
        sHeadPetting = true;
        sLastPurrMs = nowMs;
        setState(Expression::Enjoying, nowMs, 0, true, 35);
      }
      break;

    case RobotEventType::TouchHeadPetDeep:
      if (sOverlay != SystemOverlay::None) break;
      if (gameIsActive()) {
        applyGameOutput(gameHandleEvent(ev, nowMs, sArmState), nowMs);
        break;
      }
      if (sCurrentExpr != Expression::Sleeping) {
        grantManualWake(nowMs);
        sHeadPetting = true;
        setState(Expression::Love, nowMs, 0, true, 45);
      }
      break;

    case RobotEventType::TouchHeadPetEnd:
      if (sHeadPetting && !gameIsActive() && sOverlay == SystemOverlay::None &&
          (sCurrentExpr == Expression::Enjoying || sCurrentExpr == Expression::Love)) {
        sHeadPetting = false;
        sExprEnterMs = nowMs;
        sExprDurationMs = 1400;
      } else {
        sHeadPetting = false;
      }
      break;

    case RobotEventType::TouchBodyTap:
      if (sOverlay != SystemOverlay::None) break;
      if (gameIsActive()) {
        applyGameOutput(gameHandleEvent(ev, nowMs, sArmState), nowMs);
        break;
      }
      if (sCurrentExpr != Expression::Sleeping) {
        setState(Expression::Enjoying, nowMs, 3800, true, 40);
      }
      break;

    case RobotEventType::TouchBodyHold2s:
      if (sOverlay == SystemOverlay::None && sCurrentExpr != Expression::Sleeping && !gameIsActive()) {
        grantManualWake(nowMs);
        startRadialMenu(nowMs);
      }
      break;

    case RobotEventType::ArmPullConfirm:
      if (sOverlay == SystemOverlay::None && gameIsActive()) {
        applyGameOutput(gameHandleEvent(ev, nowMs, sArmState), nowMs);
      }
      break;

    case RobotEventType::MpuTap:
      if (sOverlay != SystemOverlay::None || gameIsActive()) break;
      if (sCurrentExpr == Expression::Sleeping) {
        grantManualWake(nowMs);
        if (netIsInNoxWindow()) {
          setState(Expression::Sleepy, nowMs, 0, false, 0);
          sWakeGrumpyPending = true;
          sWakeGrumpyAtMs = nowMs + WAKE_GRUMPY_MS;
        } else {
          setState(Expression::Surprised, nowMs, 2200, true, 0);
        }
        hwPlayHaptic(nowMs, HapticPattern::Tick);
      } else if (sCurrentExpr == Expression::Sleepy) {
        setState(Expression::Surprised, nowMs, 2400, true, 0);
        hwPlayHaptic(nowMs, HapticPattern::Tick);
      } else {
        setState(Expression::Surprised, nowMs, 3000, true, 140);
      }
      break;

    case RobotEventType::MpuShake:
      if (sOverlay != SystemOverlay::None || gameIsActive()) break;
      if (sCurrentExpr != Expression::Sleeping) {
        if (sHasShaken && (nowMs - sLastShakeMs < SHAKE_ANGRY_WINDOW)) {
          setState(Expression::Angry, nowMs, 4200, true, 0);
          hwPlayHaptic(nowMs, HapticPattern::Shiver);
        } else {
          setState(Expression::Dizzy, nowMs, 4500, true, 160);
        }
        sHasShaken = true;
        sLastShakeMs = nowMs;
      }
      break;

    case RobotEventType::MpuTiltStart:
      if (sOverlay != SystemOverlay::None || gameIsActive()) break;
      if (sCurrentExpr != Expression::Sleeping) {
        sTiltedNow = true;
        setState(Expression::Scared, nowMs, 0, true, 0);
        hwPlayHaptic(nowMs, HapticPattern::Shiver);
      }
      break;

    case RobotEventType::MpuUpsideDown:
      if (sOverlay != SystemOverlay::None || gameIsActive()) break;
      if (sCurrentExpr != Expression::Sleeping) {
        sTiltedNow = true;
        setState(Expression::Dizzy, nowMs, 0, true, 0);
        hwPlayHaptic(nowMs, HapticPattern::Shiver);
      }
      break;

    case RobotEventType::MpuTiltEnd:
      if (sTiltedNow) {
        sTiltedNow = false;
        if (sOverlay == SystemOverlay::None && !gameIsActive()) {
          setState(Expression::Happy, nowMs, 3200, true, 40);
        }
      }
      break;

    case RobotEventType::RadarArrived: {
      if (sOverlay != SystemOverlay::None || gameIsActive()) break;
      const int hour = netGetLocalHour();
      if (hour >= 7 && hour < 11 && !sMorningGreetedToday &&
          !sTiltedNow && sCurrentExpr != Expression::ArmMenu) {
        sMorningGreetedToday = true;
        const Occasion occ = netGetTodayOccasion();
        if (occ != Occasion::None) {
          playMusicPerformance(occasionToSong(occ), occ, nowMs);
        } else {
          setState(Expression::Excited, nowMs, 4200, true, 45);
        }
        Serial.println(F("[AUTO] Good morning greeting!"));
      } else if (sCurrentExpr == Expression::Neutral ||
                 sCurrentExpr == Expression::Sleepy ||
                 (sCurrentExpr == Expression::Sleeping && !netIsInNoxWindow())) {
        setState(Expression::Excited, nowMs, 4200, true);
      }
      break;
    }

    case RobotEventType::RadarLeft:
      if (sOverlay != SystemOverlay::None || gameIsActive()) break;
      if (sCurrentExpr == Expression::Neutral) {
        setState(Expression::Sleepy, nowMs, 10000, false);
        sAutoSleepPending = true;
      }
      break;

    case RobotEventType::ButtonPress:
      hwTriggerVibration(nowMs, 35);
      grantManualWake(nowMs);
      if (sOverlay == SystemOverlay::WifiPortal) {
        netStopSetupPortal(false);
        setOverlay(SystemOverlay::None, nowMs, 0);
        setState(Expression::Neutral, nowMs, 0, false);
        audioEnqueue(AudioCmdType::ToneConfirm);
        break;
      }
      if (sOverlay == SystemOverlay::WifiSettingsQr) {
        setOverlay(SystemOverlay::None, nowMs, 0);
        if (sWifiConnectedFollowupHappy) {
          sWifiConnectedFollowupHappy = false;
          setState(Expression::Happy, nowMs, 1800, false);
        } else {
          setState(Expression::Neutral, nowMs, 0, false);
        }
        break;
      }
      if (gameIsActive()) {
        setState(Expression::Neutral, nowMs, 0, false);
      } else if (sCurrentExpr == Expression::Sleeping) {
        setState(Expression::Excited, nowMs, 3500, true);
      } else if (sOverlay == SystemOverlay::None) {
        const uint8_t cur = static_cast<uint8_t>(sCurrentExpr);
        const uint8_t next = (cur >= static_cast<uint8_t>(Expression::Sleeping))
                                 ? 0
                                 : static_cast<uint8_t>((cur + 1) % static_cast<uint8_t>(Expression::Sleeping));
        const Expression nextExpr = static_cast<Expression>(next);
        const uint32_t dur = (nextExpr == Expression::LaserPew) ? 3300 : 4500;
        setState(nextExpr, nowMs, dur, true);
      }
      break;

    case RobotEventType::ButtonHold2s:
      grantManualWake(nowMs);
      if (sOverlay == SystemOverlay::WifiSettingsQr) {
        sWifiConnectedFollowupHappy = false;
        setOverlay(SystemOverlay::None, nowMs, 0);
        setState(Expression::Neutral, nowMs, 0, false);
      } else if (sOverlay == SystemOverlay::None && netIsConnected()) {
        if (gameIsActive()) {
          gameCancel();
          servoCancelArmMenu();
        }
        setOverlay(SystemOverlay::WifiSettingsQr, nowMs, 20000);
        audioEnqueue(AudioCmdType::ToneConfirm);
        hwPlayHaptic(nowMs, HapticPattern::Tick);
      } else if (sOverlay == SystemOverlay::None) {
        Serial.println(F("[NET] Offline - hold SW1 5s for LuNox-Setup"));
        audioEnqueue(AudioCmdType::ToneError);
      }
      break;

    case RobotEventType::ButtonHold5s:
      netStartSetupPortal(nowMs);
      break;

    default:
      break;
  }
}

void updateAutonomy(uint32_t nowMs) {
  // Timed System Overlays (BootLumos / WifiConnected / WifiFailed / WifiSettingsQr)
  if (sOverlay != SystemOverlay::None && sOverlayEndMs > 0 &&
      static_cast<int32_t>(nowMs - sOverlayEndMs) >= 0) {
    const SystemOverlay finishedOv = sOverlay;
    if (finishedOv == SystemOverlay::BootLumos && !sBootOnboardingDone && !netHasSavedWifi()) {
      sBootOnboardingDone = true;
      netStartSetupPortal(nowMs);
      return;
    }
    if (finishedOv == SystemOverlay::BootLumos) {
      sBootOnboardingDone = true;
    }
    if (finishedOv == SystemOverlay::WifiFailed && sWifiFailedReopenPortal) {
      sWifiFailedReopenPortal = false;
      netStartSetupPortal(nowMs);
      return;
    }
    setOverlay(SystemOverlay::None, nowMs, 0);
    if (finishedOv == SystemOverlay::WifiConnected || finishedOv == SystemOverlay::WifiFailed ||
        finishedOv == SystemOverlay::WifiSettingsQr) {
      grantManualWake(nowMs);
    }
    if (sWifiConnectedFollowupHappy) {
      sWifiConnectedFollowupHappy = false;
      setState(Expression::Happy, nowMs, 1800, false);
    } else {
      setState(Expression::Neutral, nowMs, 0, false);
    }
    scheduleNextIdleSkit(nowMs);
    return;
  }

  if (sWakeGrumpyPending && static_cast<int32_t>(nowMs - sWakeGrumpyAtMs) >= 0) {
    sWakeGrumpyPending = false;
    setState(Expression::Happy, nowMs, 2600, true);
    return;
  }

  if (sManualWakeGrace && (nowMs - sManualWakeStartMs >= MANUAL_WAKE_GRACE_MS)) {
    sManualWakeGrace = false;
  }

  if (sPendingNoxBlank && static_cast<int32_t>(nowMs - sNoxBlankAtMs) >= 0) {
    sPendingNoxBlank = false;
    faceEnterNoxDisplaySleep();
  }

  if (sSneezeStage2Pending && static_cast<int32_t>(nowMs - sSneezeBurstAtMs) >= 0) {
    sSneezeStage2Pending = false;
    setState(Expression::Surprised, nowMs, 1200, false, 110);
  }

  // Synced 2-side LaserPew shots (2 left + 2 right, matching servo recoil & face bolts)
  if (sOverlay == SystemOverlay::None && !gameIsActive() &&
      sCurrentExpr == Expression::LaserPew && sLaserShotsFired < 4) {
    static constexpr uint32_t kShotTimes[4] = {350, 750, 1850, 2250};
    if (nowMs - sExprEnterMs >= kShotTimes[sLaserShotsFired]) {
      audioEnqueue(AudioCmdType::ToneLaserShot);
      hwTriggerVibration(nowMs, 40);
      ++sLaserShotsFired;
    }
  }

  // Periodically adjust LED warmth & morning-greeting flag from NTP clock
  if (nowMs - sLastEveningCheckMs >= 15000) {
    sLastEveningCheckMs = nowMs;
    const int hour = netGetLocalHour();
    if (hour >= 0) {
      ledSetEveningWarmth(hour >= 19 && hour < 23);
      if (hour < 7) {
        sMorningGreetedToday = false;
      }
    }
  }

  if (sHeadPetting && !sensorsHeadTouched() &&
      (sCurrentExpr == Expression::Enjoying || sCurrentExpr == Expression::Love)) {
    sHeadPetting = false;
    sExprEnterMs = nowMs;
    sExprDurationMs = 1400;
  }
  if (sHeadPetting && sensorsHeadTouched() && sCurrentExpr == Expression::Enjoying &&
      (nowMs - sLastPurrMs >= PURR_INTERVAL_MS)) {
    sLastPurrMs = nowMs;
    hwPlayHaptic(nowMs, HapticPattern::Purr);
  }
  if (sCurrentExpr == Expression::Love && !gameIsActive() && sOverlay == SystemOverlay::None &&
      (nowMs - sLastHeartbeatMs >= HEARTBEAT_INTERVAL_MS)) {
    sLastHeartbeatMs = nowMs;
    hwPlayHaptic(nowMs, HapticPattern::Heartbeat);
  }

  // Automatic NTP Nox Night Schedule (default 23:00-07:00), checked at 1 Hz
  if (netIsNtpSynced() && !netIsPortalActive() && !servoIsCalibrating() &&
      sOverlay == SystemOverlay::None && !gameBlocksAutoSleep() && (nowMs - sLastNoxCheckMs >= 1000)) {
    sLastNoxCheckMs = nowMs;
    const bool inNox = netIsInNoxWindow();
    if (!sNoxInitSynced) {
      sNoxInitSynced = true;
      sWasInNoxWindow = inNox;
    } else {
      const bool enteredNox = (!sWasInNoxWindow && inNox);
      const bool noxIdleDue = (inNox && !sManualWakeGrace &&
                               (nowMs - sLastInteractMs >= NOX_IDLE_SLEEP_MS));
      if ((enteredNox || noxIdleDue) && !sTiltedNow &&
          sCurrentExpr != Expression::Sleeping &&
          !gameIsActive() && !sWakeGrumpyPending) {
        Serial.println(F("[AUTO] Nox bedtime -> Sleeping"));
        setState(Expression::Sleeping, nowMs, 0, true);
      } else if (!inNox && sWasInNoxWindow && sCurrentExpr == Expression::Sleeping) {
        sLastInteractMs = nowMs;
        setState(Expression::Neutral, nowMs, 0, false);
        scheduleNextIdleSkit(nowMs);
      }
      sWasInNoxWindow = inNox;
    }
  }

  if (gameIsActive()) {
    applyGameOutput(gameUpdate(nowMs, sArmState, sensorsRadarRawHigh()), nowMs);
    return;
  }

  if (sTiltedNow || sCurrentExpr == Expression::Sleeping || servoIsCalibrating() ||
      netIsPortalActive() || sOverlay != SystemOverlay::None) {
    return;
  }

  // Return transient expressions cleanly to Neutral (or Sleeping after idle Sleepy)
  if (sExprDurationMs > 0 && (nowMs - sExprEnterMs >= sExprDurationMs)) {
    if (sAutoSleepPending) {
      sAutoSleepPending = false;
      setState(Expression::Sleeping, nowMs, 0, false);
    } else {
      setState(Expression::Neutral, nowMs, 0, false);
      scheduleNextIdleSkit(nowMs);
    }
    return;
  }

  // Extended inactivity drifts gently into Sleepy -> Sleeping
  if (sCurrentExpr == Expression::Neutral && (nowMs - sLastInteractMs >= IDLE_AUTO_SLEEP_MS)) {
    setState(Expression::Sleepy, nowMs, 10000, false);
    sAutoSleepPending = true;
    return;
  }

  // Playful autonomous Idle Skits (occasionally invites user to a 2-Arm Mini-Game)
  if (sCurrentExpr == Expression::Neutral && static_cast<int32_t>(nowMs - sNextIdleSkitMs) >= 0) {
    if (sensorsRadarPresent() && servoIsEnabled() && !netIsInNoxWindow() &&
        (nowMs - sLastAutoMenuMs >= MENU_AUTO_COOLDOWN_MS) && random(0, 5) == 0) {
      startMiniGame(nowMs, true);
      scheduleNextIdleSkit(nowMs);
      return;
    }
    uint8_t pick = static_cast<uint8_t>(random(0, static_cast<long>(IdleSkit::Count)));
    if (pick == sLastSkitIdx) {
      pick = (pick + 1) % static_cast<uint8_t>(IdleSkit::Count);
    }
    triggerIdleSkit(pick, nowMs);
    scheduleNextIdleSkit(nowMs);
  }
}

void printHealth() {
  Serial.printf("[HEALTH] Heap=%u B | MaxAlloc=%u B | FPS=%.1f | LoopMax=%lu us | Expr=%s | Servo=%s | WiFi=%s | NTP=%s | Vol=%d%% | MPU=|G|=%.2f Tilt=%.1f | PCF=%s | Radar=%s | Touch=%u/%u\n",
                ESP.getFreeHeap(),
                ESP.getMaxAllocHeap(),
                faceGetFps(),
                static_cast<unsigned long>(sLoopMaxUs),
                expressionName(sCurrentExpr),
                servoIsEnabled() ? (servoIsMoving() ? "MOVING" : "ON") : "OFF",
                netIsConnected() ? "OK" : (netIsPortalActive() ? "AP" : "OFF"),
                netIsNtpSynced() ? (netIsInNoxWindow() ? "NOX" : "DAY") : "WAIT",
                audioGetVolume(),
                hwLastMagG(),
                hwLastTiltDeg(),
                hwHasPcf() ? "OK" : "MISSING",
                sensorsRadarPresent() ? "HIGH" : "LOW",
                sensorsHeadRaw(),
                sensorsBodyRaw());
  sLoopMaxUs = 0;
}

void printHelp() {
  Serial.println(F("\n=== LuNox Stage 2+3 Modular Firmware ==="));
  Serial.println(F("  1..9,0: Neutral,Happy,Love,Enjoy,Excited,Curious,Shy,Surprised,Angry,Sad"));
  Serial.println(F("  d:Dizzy | c:Scared | x:LaserPew | m:Dance | o:Boring | j:Wink | l:Cool | z:Silly"));
  Serial.println(F("  y:Sleepy | n:Nox(Sleep) | p: Idle Skit | g: 4-Pizza Menu | [: Xoay/Body | \\: Pull L | ]: Pull R | q: Thoat"));
  Serial.println(F("  s: Bat/tat 4 servo | k: Tam 90 | f: AP LuNox-Setup | @SSID|PASS: Wi-Fi | h: QR | u: Status"));
  Serial.println(F("  w: /test.wav | t: Lumos | e: Song | v: Rung P0 | b: BLK | r: Xoay TFT | +/-: Vol | !RESET | i: Health"));
}

void handleSerial(uint32_t nowMs) {
  while (Serial.available() > 0) {
    const char raw = static_cast<char>(Serial.read());

    // Fast Wi-Fi setup line mode: @SSID|PASS followed by Enter
    if (sWifiCmdActive) {
      if (raw == '\r' || raw == '\n') {
        sWifiCmdBuf[sWifiCmdLen] = '\0';
        sWifiCmdActive = false;
        sWifiCmdLen = 0;
        char* sep = strchr(sWifiCmdBuf, '|');
        if (sep != nullptr) {
          *sep = '\0';
          netSaveAndConnect(sWifiCmdBuf, sep + 1);
        } else {
          Serial.println(F("[NET] Dung cu phap: @TenWifi|MatKhau"));
        }
      } else if (sWifiCmdLen < sizeof(sWifiCmdBuf) - 1) {
        sWifiCmdBuf[sWifiCmdLen++] = raw;
      }
      continue;
    }

    if (raw == '@') {
      sWifiCmdActive = true;
      sWifiCmdLen = 0;
      continue;
    }

    // System command mode: !RESET followed by Enter
    if (sSysCmdActive) {
      if (raw == '\r' || raw == '\n') {
        sSysCmdBuf[sSysCmdLen] = '\0';
        sSysCmdActive = false;
        sSysCmdLen = 0;
        if (strcasecmp(sSysCmdBuf, "RESET") == 0) {
          netFactoryReset();
        } else {
          Serial.println(F("[CMD] Dung cu phap: !RESET"));
        }
      } else if (sSysCmdLen < sizeof(sSysCmdBuf) - 1) {
        sSysCmdBuf[sSysCmdLen++] = raw;
      }
      continue;
    }

    if (raw == '!') {
      sSysCmdActive = true;
      sSysCmdLen = 0;
      continue;
    }

    const char ch = static_cast<char>(tolower(static_cast<unsigned char>(raw)));
    if (ch == '\r' || ch == '\n' || ch == ' ') continue;

    sLastInteractMs = nowMs;
    if (ch >= '1' && ch <= '9') {
      grantManualWake(nowMs);
      setState(static_cast<Expression>(ch - '1'), nowMs, 0, true);
      continue;
    }
    switch (ch) {
      case '0': grantManualWake(nowMs); setState(Expression::Sad, nowMs, 0, true); break;
      case 'd': grantManualWake(nowMs); setState(Expression::Dizzy, nowMs, 4500, true); break;
      case 'c': grantManualWake(nowMs); setState(Expression::Scared, nowMs, 4000, true); break;
      case 'x': grantManualWake(nowMs); setState(Expression::LaserPew, nowMs, 3300, false); break;
      case 'm': grantManualWake(nowMs); setState(Expression::Dance, nowMs, 2600, true); break;
      case 'o': grantManualWake(nowMs); setState(Expression::Boring, nowMs, 0, false); break;
      case 'j': grantManualWake(nowMs); setState(Expression::Winking, nowMs, 0, true); break;
      case 'l': grantManualWake(nowMs); setState(Expression::Cool, nowMs, 0, true); break;
      case 'z': grantManualWake(nowMs); setState(Expression::Silly, nowMs, 0, true); break;
      case 'y': grantManualWake(nowMs); setState(Expression::Sleepy, nowMs, 0, false); break;
      case 'n': sManualWakeGrace = false; setState(Expression::Sleeping, nowMs, 0, true); break;
      case 'p': {
        grantManualWake(nowMs);
        const uint8_t count = static_cast<uint8_t>(IdleSkit::Count);
        const uint8_t next = (sLastSkitIdx >= count)
                                 ? 0
                                 : static_cast<uint8_t>((sLastSkitIdx + 1) % count);
        triggerIdleSkit(next, nowMs);
        break;
      }
      case 'g':
        grantManualWake(nowMs);
        if (!gameIsActive()) startRadialMenu(nowMs);
        else applyGameOutput(gameSimRotate(nowMs), nowMs);
        break;
      case '[':
        if (gameIsActive()) applyGameOutput(gameSimRotate(nowMs), nowMs);
        break;
      case '\\':
        if (gameIsActive()) applyGameOutput(gameSimPull(nowMs, false), nowMs);
        break;
      case ']':
        if (gameIsActive()) applyGameOutput(gameSimPull(nowMs, true), nowMs);
        break;
      case 'q':
        if (gameIsActive()) {
          gameCancel();
          servoCancelArmMenu();
          setState(Expression::Neutral, nowMs, 0, false);
        }
        break;
      case 's': {
        const bool next = !servoIsEnabled();
        servoSetEnabled(next);
        if (!next && gameIsActive()) {
          gameCancel();
          setState(Expression::Neutral, nowMs, 0, false);
        }
        Serial.printf("[SERVO] Output = %s\n", next ? "ON" : "OFF (DETACHED)");
        break;
      }
      case 'k': servoCenterForCalibration(); break;
      case 'w': audioEnqueue(AudioCmdType::PlayWav, "/test.wav"); break;
      case 't': audioEnqueue(AudioCmdType::ToneLumos); break;
      case 'e': {
        static constexpr AudioCmdType kSongs[4] = {
            AudioCmdType::SongChristmas, AudioCmdType::SongBirthday,
            AudioCmdType::SongTet, AudioCmdType::SongMagic};
        static constexpr Occasion kOccs[4] = {
            Occasion::Christmas, Occasion::Birthday, Occasion::Tet, Occasion::Magic};
        const uint8_t i = sSongTestIdx;
        sSongTestIdx = static_cast<uint8_t>((sSongTestIdx + 1) % 4);
        playMusicPerformance(kSongs[i], kOccs[i], nowMs);
        break;
      }
      case 'h':
        if (sOverlay == SystemOverlay::WifiSettingsQr) {
          sWifiConnectedFollowupHappy = false;
          setOverlay(SystemOverlay::None, nowMs, 0);
          setState(Expression::Neutral, nowMs, 0, false);
        } else if (netIsConnected()) {
          if (gameIsActive()) {
            gameCancel();
            servoCancelArmMenu();
          }
          setOverlay(SystemOverlay::WifiSettingsQr, nowMs, 20000);
        } else {
          Serial.println(F("[NET] Offline - use [f] to open LuNox-Setup AP"));
        }
        break;
      case 'v': {
        static constexpr HapticPattern kCycle[4] = {
            HapticPattern::Tick, HapticPattern::Heartbeat, HapticPattern::Shiver, HapticPattern::Fanfare};
        static constexpr const char* kNames[4] = {"Tick", "Heartbeat", "Shiver", "Fanfare"};
        const uint8_t i = sVibTestIdx;
        sVibTestIdx = static_cast<uint8_t>((sVibTestIdx + 1) % 4);
        hwPlayHaptic(nowMs, kCycle[i]);
        Serial.printf("[CMD] Haptic -> %s\n", kNames[i]);
        break;
      }
      case 'b': {
        const bool next = !hwIsBacklightOn();
        hwSetBacklight(next);
        Serial.printf("[CMD] BLK P3 = %s\n", next ? "ON" : "OFF");
        break;
      }
      case 'r':
        sFaceRot = (sFaceRot + 1) % 4;
        faceReinitAndRotate(sFaceRot);
        break;
      case 'f':
        if (netIsPortalActive()) {
          netStopSetupPortal();
        } else {
          netStartSetupPortal(nowMs);
        }
        break;
      case 'u':
        netPrintStatus();
        break;
      case '+':
      case '=': {
        const int nextVol = audioStepVolume(+1);
        netSaveVolume(nextVol);
        Serial.printf("[AUDIO] Vol = %d%% (saved)\n", nextVol);
        break;
      }
      case '-':
      case '_': {
        const int nextVol = audioStepVolume(-1);
        netSaveVolume(nextVol);
        Serial.printf("[AUDIO] Vol = %d%% (saved)\n", nextVol);
        break;
      }
      case 'i': printHealth(); break;
      default:  printHelp(); break;
    }
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println(F("\n[BOOT] LuNox Firmware v" LUNOX_FW_VERSION));

  hwBusInit();
  audioInit();
  faceInit();
  gameInit();
  firstTimeGuideInit();
  ledInit();
  servoInit();
  sensorsInit();
  netInit();
  audioSetVolume(netGetSavedVolume());

  const uint32_t now = millis();
  sLastInteractMs = now;
  scheduleNextIdleSkit(now);
  setState(Expression::Neutral, now, 0, false);
  setOverlay(SystemOverlay::BootLumos, now, BOOT_OVERLAY_MS);
  audioEnqueue(AudioCmdType::ToneLumos);

  printHelp();
  printHealth();
}

void loop() {
  const uint32_t nowUs = micros();
  if (sLoopLastUs != 0) {
    const uint32_t dtUs = nowUs - sLoopLastUs;
    if (dtUs > sLoopMaxUs) sLoopMaxUs = dtUs;
  }
  sLoopLastUs = nowUs;

  const uint32_t now = millis();

  handleSerial(now);
  hwUpdateVibration(now);

  RobotEvent events[6];
  uint8_t n = hwPollEvents(now, audioIsPlaying() || servoIsMoving(), events, 6);
  for (uint8_t i = 0; i < n; ++i) {
    handleEvent(events[i], now);
  }

  n = sensorsPoll(now, servoIsMoving(), events, 6);
  for (uint8_t i = 0; i < n; ++i) {
    handleEvent(events[i], now);
  }

  const RobotEvent menuEv = servoUpdate(now, faceGetGazeX(), sArmState);
  if (menuEv.type != RobotEventType::None) {
    handleEvent(menuEv, now);
  }

  NetEvent netEv = netPollEvent();
  while (netEv != NetEvent::None) {
    handleNetEvent(netEv, now);
    netEv = netPollEvent();
  }

  int webVol = 0;
  if (netConsumeVolumeUpdated(webVol)) {
    audioSetVolume(webVol);
    Serial.printf("[AUDIO] Web Vol = %d%%\n", webVol);
  }

  const AudioCmdType webSong = netPollWebSong();
  if (webSong != AudioCmdType::PlayWav) {
    if (sOverlay == SystemOverlay::WifiSettingsQr) {
      sWifiConnectedFollowupHappy = false;
      setOverlay(SystemOverlay::None, now, 0);
      playMusicPerformance(webSong, songToOccasion(webSong), now);
    } else if (sOverlay != SystemOverlay::None) {
      audioEnqueue(webSong);
    } else {
      playMusicPerformance(webSong, songToOccasion(webSong), now);
    }
  }

  updateAutonomy(now);
  const uint8_t bodyHoldPct = (sOverlay == SystemOverlay::None && !gameIsActive())
                                  ? sensorsBodyHoldPct()
                                  : 0;
  if (netIsPortalActive() || sOverlay == SystemOverlay::WifiPortal ||
      sOverlay == SystemOverlay::WifiSettingsQr) {
    // Yield Core 1 CPU so WebServer/DNSServer respond fast during Wi-Fi setup or QR view
    if (now - sLastPortalFaceMs >= 150) {
      sLastPortalFaceMs = now;
      faceUpdate(now, sArmState, bodyHoldPct);
    }
  } else {
    faceUpdate(now, sArmState, bodyHoldPct);
  }
  ledUpdate(now, audioIsPlaying(), audioGetLevel(), sOverlay, gameGetLedState());
  netUpdate(now);
}
