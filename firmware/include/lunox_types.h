#pragma once
#include <stdint.h>

#define LUNOX_FW_VERSION "1.0.0"

namespace lunox {

enum class Expression : uint8_t {
  Neutral = 0,
  Happy,
  Love,
  Enjoying,
  Excited,
  Curious,
  Shy,
  Surprised,
  Angry,
  Sad,
  Dizzy,
  Scared,
  LaserPew,
  Dance,
  Boring,
  Winking,
  Cool,
  Silly,
  Sleepy,
  Sleeping,
  ArmMenu,
  Count
};

enum class AudioCmdType : uint8_t {
  PlayWav = 0,
  ToneLumos,
  ToneHappy,
  ToneLove,
  ToneEnjoy,
  ToneCurious,
  ToneSurprised,
  ToneAngry,
  ToneSad,
  ToneDizzy,
  ToneScared,
  ToneLaserPew,
  ToneLaserShot,
  ToneDance,
  ToneSneeze,
  ToneNox,
  ToneConfirm,
  ToneError,
  ToneWheelTick,
  ToneSlotStop,
  ToneJackpot,
  ToneDiceRattle,
  ToneNearMiss,
  ToneEchoLeft,
  ToneEchoRight,
  SongChristmas,
  SongBirthday,
  SongTet,
  SongMagic
};

enum class SystemOverlay : uint8_t {
  None = 0,
  BootLumos,
  WifiPortal,
  WifiConnecting,
  WifiConnected,
  WifiFailed,
  WifiSettingsQr
};

enum class NetEvent : uint8_t {
  None = 0,
  PortalStarted,
  Connecting,
  Connected,
  ConnectFailed,
  PortalTimeout,
  PortalClosedOffline
};

enum class Occasion : uint8_t {
  None = 0,
  Christmas,
  Birthday,
  Tet,
  Magic
};

enum class MiniGameKind : uint8_t {
  GuessBox = 0,
  Snack,
  PlayMode,
  Count
};

enum class RadialItem : uint8_t {
  Slot = 0,
  Pick,
  Echo,
  Timer,
  Count
};

enum class GameScreen : uint8_t {
  Inactive = 0,
  RadialMenu,
  SlotMachine,
  PickTwo,
  Echo,
  Pomodoro
};

enum class HapticPattern : uint8_t {
  None = 0,
  Tick,
  Heartbeat,
  Purr,
  Shiver,
  Fanfare
};

enum class GameGesture : uint8_t {
  None = 0,
  Nod,
  HeadShake,
  HipWiggle,
  LeanSigh
};

enum class RobotEventType : uint8_t {
  None = 0,
  TouchHeadTap,
  TouchHeadPetStart,
  TouchHeadPetDeep,
  TouchHeadPetEnd,
  TouchBothHold2s,
  TouchBodyTap,
  TouchBodyHold2s,
  MpuTap,
  MpuShake,
  MpuTiltStart,
  MpuTiltEnd,
  MpuUpsideDown,
  RadarArrived,
  RadarLeft,
  ButtonPress,
  ButtonHold2s,
  ButtonHold5s,
  ArmPullConfirm
};

struct RobotEvent {
  RobotEventType type = RobotEventType::None;
  float value = 0.0f;
};

struct ArmLiveState {
  bool active = false;
  bool ready = false;
  bool stalled = false;
  float leftP = 0.0f;
  float rightP = 0.0f;
  float lastPullVMax = 0.0f;
  bool anyPulling = false;
};

struct ArmMenuVisual {
  bool active = false;
  bool confirming = false;
  uint8_t leftPct = 0;
  uint8_t rightPct = 0;
  uint8_t confirmProgressPct = 0;
  int8_t confirmedSide = -1;  // -1 = waiting, 0 = left, 1 = right
  MiniGameKind game = MiniGameKind::GuessBox;
  bool outcomePositive = true;
};

struct GameLedState {
  bool active = false;
  GameScreen screen = GameScreen::Inactive;
  uint8_t radialIdx = 0;
  uint8_t slotLockMask = 0;
  bool jackpotFlash = false;
  bool nearMissFlash = false;
  int8_t echoLitSide = -1;
  bool echoWinFlash = false;
  bool echoMissFlash = false;
  bool armStalled = false;
  float timerFrac = 0.0f;
  bool timerPaused = false;
  ArmMenuVisual pickVis;
};

inline const char* expressionName(Expression expr) {
  switch (expr) {
    case Expression::Neutral:   return "NEUTRAL";
    case Expression::Happy:     return "HAPPY";
    case Expression::Love:      return "LOVE";
    case Expression::Enjoying:  return "ENJOYING";
    case Expression::Excited:   return "EXCITED";
    case Expression::Curious:   return "CURIOUS";
    case Expression::Shy:       return "SHY";
    case Expression::Surprised: return "SURPRISED";
    case Expression::Angry:     return "ANGRY";
    case Expression::Sad:       return "SAD";
    case Expression::Dizzy:     return "DIZZY";
    case Expression::Scared:    return "SCARED";
    case Expression::LaserPew:  return "LASER_PEW";
    case Expression::Dance:     return "DANCE";
    case Expression::Boring:    return "BORING";
    case Expression::Winking:   return "WINKING";
    case Expression::Cool:      return "COOL";
    case Expression::Silly:     return "SILLY";
    case Expression::Sleepy:    return "SLEEPY";
    case Expression::Sleeping:  return "SLEEPING(NOX)";
    case Expression::ArmMenu:   return "ARM_MENU";
    default:                    return "UNKNOWN";
  }
}

}  // namespace lunox
