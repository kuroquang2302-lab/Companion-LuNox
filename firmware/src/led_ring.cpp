#include "led_ring.h"
#include <Arduino.h>
#include <WS2812FX.h>
#include <math.h>
#include "audio_engine.h"
#include "pins.h"

namespace lunox {
namespace {

WS2812FX sStrip(LED_COUNT, PIN_LED_DI, NEO_GRB + NEO_KHZ800);

Expression sCurrentExpr = Expression::Neutral;
Occasion sFestiveOccasion = Occasion::None;
uint32_t sActiveColor = 0xFFE0A0;
uint32_t sLastVuMs = 0;
float sSmoothedLevel = 0.0f;
bool sCustomOverride = false;
bool sEveningWarmth = false;
SystemOverlay sLastOverlay = SystemOverlay::None;
uint32_t sOverlayStartMs = 0;

void setCapBrightness(uint8_t desired) {
  sStrip.setBrightness(min<uint8_t>(LED_MAX_BRIGHTNESS, desired));
}

float waveSin(uint32_t nowMs, double radPerMs) {
  const double a = fmod(static_cast<double>(nowMs) * radPerMs, 2.0 * PI);
  return sinf(static_cast<float>(a));
}

void setPixelHex(uint16_t idx, uint32_t hexColor, float scale) {
  const float k = constrain(scale, 0.0f, 1.0f);
  const uint8_t r = static_cast<uint8_t>(((hexColor >> 16) & 0xFF) * k);
  const uint8_t g = static_cast<uint8_t>(((hexColor >> 8) & 0xFF) * k);
  const uint8_t b = static_cast<uint8_t>((hexColor & 0xFF) * k);
  sStrip.setPixelColor(idx, r, g, b);
}

uint32_t sideColorForGame(MiniGameKind game, bool isRight, bool positive) {
  (void)positive;
  switch (game) {
    case MiniGameKind::GuessBox:
      return isRight ? 0x00D8FF : 0xFFD040;
    case MiniGameKind::Snack:
      return isRight ? 0xFF3A1A : 0xFF90B8;
    case MiniGameKind::PlayMode:
      return isRight ? 0x00FFAA : 0xFF80FF;
    default:
      return isRight ? 0x00D8FF : 0xFF5599;
  }
}

}  // namespace

void ledInit() {
  sStrip.init();
  sStrip.start();
  ledApplyExpression(Expression::Neutral);
  Serial.printf("[LED] WS2812FX %u LEDs @ GPIO%u (cap=%u/255)\n",
                LED_COUNT, PIN_LED_DI, LED_MAX_BRIGHTNESS);
}

void ledSetEveningWarmth(bool evening) {
  if (sEveningWarmth == evening) return;
  sEveningWarmth = evening;
  if (sCurrentExpr == Expression::Neutral && !sCustomOverride) {
    ledApplyExpression(sCurrentExpr);
  }
}

void ledApplyOccasion(Occasion occ) {
  sFestiveOccasion = occ;
}

void ledApplyExpression(Expression expr) {
  sCurrentExpr = expr;
  if (expr != Expression::Dance) {
    sFestiveOccasion = Occasion::None;
  }
  switch (expr) {
    case Expression::Neutral:
      sActiveColor = sEveningWarmth ? 0xFFB860 : 0xFFE0A0;  // Warm evening / Lumos Gold
      setCapBrightness(sEveningWarmth ? 60 : 80);
      sStrip.setSpeed(1900);
      sStrip.setColor(sActiveColor);
      sStrip.setMode(FX_MODE_BREATH);
      break;
    case Expression::Happy:
      sActiveColor = 0xFFD040;
      setCapBrightness(LED_MAX_BRIGHTNESS);
      sStrip.setSpeed(1100);
      sStrip.setColor(sActiveColor);
      sStrip.setMode(FX_MODE_BREATH);
      break;
    case Expression::Love:
      sActiveColor = 0xFF3B6B;  // Coral Heart
      setCapBrightness(LED_MAX_BRIGHTNESS);
      sStrip.setSpeed(900);
      sStrip.setColor(sActiveColor);
      sStrip.setMode(FX_MODE_TWINKLE_FADE);
      break;
    case Expression::Enjoying:
      sActiveColor = 0xFF7090;
      setCapBrightness(85);
      sStrip.setSpeed(1000);
      sStrip.setColor(sActiveColor);
      sStrip.setMode(FX_MODE_TWINKLE_FADE);
      break;
    case Expression::Excited:
      sActiveColor = 0xFFE040;
      setCapBrightness(LED_MAX_BRIGHTNESS);
      sStrip.setSpeed(700);
      sStrip.setColor(sActiveColor);
      sStrip.setMode(FX_MODE_RAINBOW_CYCLE);
      break;
    case Expression::Curious:
      sActiveColor = 0x40E0FF;
      setCapBrightness(80);
      sStrip.setSpeed(1200);
      sStrip.setColor(sActiveColor);
      sStrip.setMode(FX_MODE_LARSON_SCANNER);
      break;
    case Expression::Shy:
      sActiveColor = 0xFF8FB8;
      setCapBrightness(70);
      sStrip.setSpeed(1800);
      sStrip.setColor(sActiveColor);
      sStrip.setMode(FX_MODE_BREATH);
      break;
    case Expression::Surprised:
      sActiveColor = 0x60D8FF;
      setCapBrightness(LED_MAX_BRIGHTNESS);
      sStrip.setSpeed(450);
      sStrip.setColor(sActiveColor);
      sStrip.setMode(FX_MODE_FLASH_SPARKLE);
      break;
    case Expression::Angry:
      sActiveColor = 0xFF1818;
      setCapBrightness(LED_MAX_BRIGHTNESS);
      sStrip.setSpeed(400);
      sStrip.setColor(sActiveColor);
      sStrip.setMode(FX_MODE_BLINK);
      break;
    case Expression::Sad:
      sActiveColor = 0x2060CC;
      setCapBrightness(55);
      sStrip.setSpeed(2600);
      sStrip.setColor(sActiveColor);
      sStrip.setMode(FX_MODE_BREATH);
      break;
    case Expression::Dizzy:
      sActiveColor = 0xB050FF;
      setCapBrightness(LED_MAX_BRIGHTNESS);
      sStrip.setSpeed(500);
      sStrip.setColor(sActiveColor);
      sStrip.setMode(FX_MODE_COMET);
      break;
    case Expression::Scared:
      sActiveColor = 0x40B0FF;
      setCapBrightness(LED_MAX_BRIGHTNESS);
      sStrip.setSpeed(350);
      sStrip.setColor(sActiveColor);
      sStrip.setMode(FX_MODE_FLASH_SPARKLE);
      break;
    case Expression::LaserPew:
      sActiveColor = 0x00FFAA;
      setCapBrightness(LED_MAX_BRIGHTNESS);
      sStrip.setSpeed(300);
      sStrip.setColor(sActiveColor);
      sStrip.setMode(FX_MODE_DUAL_SCAN);
      break;
    case Expression::Dance:
      sActiveColor = 0xFF80FF;
      setCapBrightness(LED_MAX_BRIGHTNESS);
      sStrip.setSpeed(450);
      sStrip.setColor(sActiveColor);
      sStrip.setMode(FX_MODE_RAINBOW_CYCLE);
      break;
    case Expression::Boring:
      sActiveColor = 0x7088B8;  // Cool calm slate-blue
      setCapBrightness(55);
      sStrip.setSpeed(2400);
      sStrip.setColor(sActiveColor);
      sStrip.setMode(FX_MODE_BREATH);
      break;
    case Expression::Winking:
      sActiveColor = 0xFFCC44;  // Warm cheeky gold
      setCapBrightness(85);
      sStrip.setSpeed(900);
      sStrip.setColor(sActiveColor);
      sStrip.setMode(FX_MODE_TWINKLE_FADE);
      break;
    case Expression::Cool:
      sActiveColor = 0x00D4FF;  // Sleek cyan visor sweep
      setCapBrightness(85);
      sStrip.setSpeed(800);
      sStrip.setColor(sActiveColor);
      sStrip.setMode(FX_MODE_LARSON_SCANNER);
      break;
    case Expression::Silly:
      sActiveColor = 0xFF60E0;  // Playful magenta rainbow
      setCapBrightness(LED_MAX_BRIGHTNESS);
      sStrip.setSpeed(650);
      sStrip.setColor(sActiveColor);
      sStrip.setMode(FX_MODE_RAINBOW_CYCLE);
      break;
    case Expression::Sleepy:
    case Expression::Sleeping:
      sActiveColor = 0xFF8C24;  // Nox Amber
      setCapBrightness(50);
      sStrip.setSpeed(2600);
      sStrip.setColor(sActiveColor);
      sStrip.setMode(FX_MODE_FIRE_FLICKER_SOFT);
      break;
    case Expression::ArmMenu:
      sActiveColor = 0x60D8FF;
      setCapBrightness(85);
      sStrip.setSpeed(1100);
      sStrip.setColor(sActiveColor);
      sStrip.setMode(FX_MODE_DUAL_SCAN);
      break;
    default:
      break;
  }
}

void ledUpdate(uint32_t nowMs,
               bool audioPlaying,
               uint8_t audioLevel,
               SystemOverlay overlay,
               const GameLedState& gameLed) {
  if (overlay != sLastOverlay) {
    sLastOverlay = overlay;
    sOverlayStartMs = nowMs;
  }

  const float halfSpan = (LED_COUNT > 1)
                             ? ((static_cast<float>(LED_COUNT) - 1.0f) * 0.5f)
                             : 0.0f;

  // 1) System Overlays (Boot / Wi-Fi Setup / Connected / Failed)
  if (overlay != SystemOverlay::None) {
    sCustomOverride = true;
    if (nowMs - sLastVuMs < 25) return;
    sLastVuMs = nowMs;
    const uint32_t e = nowMs - sOverlayStartMs;
    setCapBrightness(LED_MAX_BRIGHTNESS);

    if (overlay == SystemOverlay::BootLumos) {
      const float prog = constrain(static_cast<float>(e) / 1400.0f, 0.0f, 1.0f);
      const float radius = prog * (halfSpan + 0.8f);
      for (uint16_t i = 0; i < LED_COUNT; ++i) {
        const float dist = fabsf(static_cast<float>(i) - halfSpan);
        const float k = constrain((radius - dist) * 0.85f, 0.0f, 1.0f);
        setPixelHex(i, 0xFFE0A0, k);
      }
    } else if (overlay == SystemOverlay::WifiPortal || overlay == SystemOverlay::WifiConnecting) {
      setCapBrightness(overlay == SystemOverlay::WifiPortal ? 50 : LED_MAX_BRIGHTNESS);
      const float speed = (overlay == SystemOverlay::WifiConnecting) ? 0.016f : 0.007f;
      const float head = fmodf(static_cast<float>(e) * speed, static_cast<float>(LED_COUNT));
      for (uint16_t i = 0; i < LED_COUNT; ++i) {
        float d = fabsf(static_cast<float>(i) - head);
        if (d > LED_COUNT * 0.5f) d = LED_COUNT - d;
        const float k = constrain(1.0f - (d / 4.2f), 0.08f, 1.0f);
        setPixelHex(i, 0x00B8FF, k);
      }
    } else if (overlay == SystemOverlay::WifiSettingsQr) {
      setCapBrightness(45);
      const float pulse = 0.30f + 0.70f * (0.5f + 0.5f * sinf(e * 0.003f));
      for (uint16_t i = 0; i < LED_COUNT; ++i) {
        setPixelHex(i, 0x00B8FF, pulse);
      }
    } else if (overlay == SystemOverlay::WifiConnected) {
      const float prog = constrain(static_cast<float>(e) / 360.0f, 0.0f, 1.0f);
      const uint16_t lit = static_cast<uint16_t>(ceilf(prog * LED_COUNT));
      const float pulse = 0.72f + 0.28f * sinf(e * 0.010f);
      for (uint16_t i = 0; i < LED_COUNT; ++i) {
        setPixelHex(i, 0x00E676, (i < lit) ? pulse : 0.05f);
      }
    } else {
      // WifiFailed: gentle double red pulse
      const float wave = 0.5f + 0.5f * sinf(e * 0.018f);
      const float k = 0.12f + 0.88f * wave * wave;
      for (uint16_t i = 0; i < LED_COUNT; ++i) {
        setPixelHex(i, 0xFF2A2A, k);
      }
    }
    sStrip.show();
    return;
  }

  // 2) Active Radial Menu / Mini-Games / Pomodoro LED sync
  if (gameLed.active) {
    sCustomOverride = true;
    if (nowMs - sLastVuMs < 25) return;
    sLastVuMs = nowMs;

    if (gameLed.armStalled) {
      setCapBrightness(LED_MAX_BRIGHTNESS);
      const float pulse = 0.25f + 0.75f * fabsf(waveSin(nowMs, 0.012));
      for (uint16_t i = 0; i < LED_COUNT; ++i) {
        setPixelHex(i, 0xFF7000, pulse);
      }
      sStrip.show();
      return;
    }

    if (gameLed.screen == GameScreen::Pomodoro) {
      setCapBrightness(45);  // Gentle non-distracting focus ring
      const uint16_t lit = static_cast<uint16_t>(ceilf(constrain(gameLed.timerFrac, 0.0f, 1.0f) * LED_COUNT));
      uint32_t col = 0x00B8FF;
      if (gameLed.timerFrac < 0.10f) col = 0xFF6020;
      else if (gameLed.timerFrac < 0.25f) col = 0xFFD040;
      const float pulse = gameLed.timerPaused ? (0.45f + 0.45f * waveSin(nowMs, 0.008)) : 1.0f;
      for (uint16_t i = 0; i < LED_COUNT; ++i) {
        setPixelHex(i, col, (i < lit) ? pulse : 0.04f);
      }
    } else if (gameLed.screen == GameScreen::RadialMenu) {
      setCapBrightness(LED_MAX_BRIGHTNESS);
      const uint16_t sectorStart = static_cast<uint16_t>((gameLed.radialIdx * 6) % LED_COUNT);
      for (uint16_t i = 0; i < LED_COUNT; ++i) {
        const uint16_t d = static_cast<uint16_t>((i + LED_COUNT - sectorStart) % LED_COUNT);
        setPixelHex(i, (d < 6) ? 0xFFFFFF : 0x204060, (d < 6) ? 1.0f : 0.18f);
      }
    } else if (gameLed.screen == GameScreen::SlotMachine) {
      setCapBrightness(LED_MAX_BRIGHTNESS);
      if (gameLed.jackpotFlash) {
        const uint8_t shift = static_cast<uint8_t>((nowMs / 40) % 24);
        for (uint16_t i = 0; i < LED_COUNT; ++i) {
          setPixelHex(i, sStrip.color_wheel(((i + shift) * 255) / LED_COUNT), 1.0f);
        }
      } else if (gameLed.nearMissFlash) {
        const float pulse = 0.25f + 0.75f * fabsf(waveSin(nowMs, 0.015));
        for (uint16_t i = 0; i < LED_COUNT; ++i) {
          setPixelHex(i, 0xFF6020, pulse);
        }
      } else {
        for (uint16_t i = 0; i < LED_COUNT; ++i) {
          const uint8_t zone = static_cast<uint8_t>(i / 8);
          const bool locked = (gameLed.slotLockMask & (1 << zone)) != 0;
          setPixelHex(i, locked ? 0x00E5FF : 0x8040FF, locked ? 0.95f : 0.35f);
        }
      }
    } else if (gameLed.screen == GameScreen::PickTwo) {
      setCapBrightness(LED_MAX_BRIGHTNESS);
      const ArmMenuVisual& menu = gameLed.pickVis;
      if (menu.confirming) {
        const bool rightChosen = (menu.confirmedSide == 1);
        uint32_t col = sideColorForGame(menu.game, rightChosen, menu.outcomePositive);
        if (menu.game == MiniGameKind::GuessBox) {
          col = menu.outcomePositive ? 0x00E676 : 0xFF6020;
        }
        const float p = menu.confirmProgressPct * 0.01f;
        const float burst = 0.55f + 0.45f * sinf(p * static_cast<float>(PI) * 3.0f);
        for (uint16_t i = 0; i < LED_COUNT; ++i) {
          setPixelHex(i, col, burst);
        }
      } else {
        const uint32_t colL = sideColorForGame(menu.game, false, true);
        const uint32_t colR = sideColorForGame(menu.game, true, true);
        const int halfCount = LED_COUNT / 2;
        const float litL = (menu.leftPct * 0.01f) * static_cast<float>(halfCount);
        const float litR = (menu.rightPct * 0.01f) * static_cast<float>(halfCount);
        for (int i = 0; i < halfCount; ++i) {
          const float kL = constrain(litL - static_cast<float>(i) + 0.35f, 0.10f, 1.0f);
          const float kR = constrain(litR - static_cast<float>(i) + 0.35f, 0.10f, 1.0f);
          setPixelHex(static_cast<uint16_t>(halfCount - 1 - i), colL, kL);
          setPixelHex(static_cast<uint16_t>(halfCount + i), colR, kR);
        }
      }
    } else if (gameLed.screen == GameScreen::Echo) {
      setCapBrightness(LED_MAX_BRIGHTNESS);
      const int halfCount = LED_COUNT / 2;
      if (gameLed.echoWinFlash) {
        const uint8_t shift = static_cast<uint8_t>((nowMs / 45) % LED_COUNT);
        for (uint16_t i = 0; i < LED_COUNT; ++i) {
          const uint32_t c = (((i + shift) % 2) == 0) ? 0x00E676 : 0xFFD000;
          setPixelHex(i, c, 1.0f);
        }
      } else if (gameLed.echoMissFlash) {
        const float pulse = 0.25f + 0.75f * fabsf(waveSin(nowMs, 0.016));
        for (uint16_t i = 0; i < LED_COUNT; ++i) {
          setPixelHex(i, 0xFF2020, pulse);
        }
      } else if (gameLed.echoLitSide == 0) {
        for (int i = 0; i < halfCount; ++i) {
          setPixelHex(static_cast<uint16_t>(halfCount - 1 - i), 0xFFD000, 1.0f);
          setPixelHex(static_cast<uint16_t>(halfCount + i), 0x00E5FF, 0.08f);
        }
      } else if (gameLed.echoLitSide == 1) {
        for (int i = 0; i < halfCount; ++i) {
          setPixelHex(static_cast<uint16_t>(halfCount - 1 - i), 0xFFD000, 0.08f);
          setPixelHex(static_cast<uint16_t>(halfCount + i), 0x00E5FF, 1.0f);
        }
      } else {
        for (int i = 0; i < halfCount; ++i) {
          setPixelHex(static_cast<uint16_t>(halfCount - 1 - i), 0xFFD000, 0.25f);
          setPixelHex(static_cast<uint16_t>(halfCount + i), 0x00E5FF, 0.25f);
        }
      }
    } else {
      setCapBrightness(LED_MAX_BRIGHTNESS);
      const float pulse = 0.35f + 0.65f * fabsf(waveSin(nowMs, 0.008));
      for (uint16_t i = 0; i < LED_COUNT; ++i) {
        setPixelHex(i, 0x60D8FF, pulse);
      }
    }
    sStrip.show();
    return;
  }

  // 2.5) Festive Occasion Music-Box Lightshow during Dance
  if (sFestiveOccasion != Occasion::None && sCurrentExpr == Expression::Dance) {
    sCustomOverride = true;
    if (nowMs - sLastVuMs < 35) return;
    sLastVuMs = nowMs;
    setCapBrightness(LED_MAX_BRIGHTNESS);
    const uint16_t bpm = audioGetTempoBpm();
    const float pulse = audioGetBeatPulse(nowMs);
    const float vuScale = (bpm > 0)
                              ? constrain(0.35f + 0.65f * max(pulse, static_cast<float>(audioLevel) / 255.0f), 0.35f, 1.0f)
                              : (audioPlaying
                                     ? constrain(0.45f + (static_cast<float>(audioLevel) / 255.0f) * 0.55f, 0.45f, 1.0f)
                                     : 0.78f);
    const uint8_t shift = (bpm > 0)
                              ? static_cast<uint8_t>((audioGetBeatCount() * 2u) % LED_COUNT)
                              : static_cast<uint8_t>((nowMs / 180) % LED_COUNT);
    for (uint16_t i = 0; i < LED_COUNT; ++i) {
      const uint16_t p = static_cast<uint16_t>((i + shift) % LED_COUNT);
      uint32_t col = 0xFFE060;
      if (sFestiveOccasion == Occasion::Christmas) {
        col = ((p / 2) % 2 == 0) ? 0xFF1818 : 0x00E040;
      } else if (sFestiveOccasion == Occasion::Tet) {
        col = ((p % 3) == 0) ? 0xFFD020 : 0xFF1810;
      } else if (sFestiveOccasion == Occasion::Birthday) {
        col = sStrip.color_wheel(((i + shift) * 255) / LED_COUNT);
      } else {
        col = ((p % 2) == 0) ? 0xFFE060 : 0x40D8FF;
      }
      setPixelHex(i, col, vuScale);
    }
    sStrip.show();
    return;
  }

  // 3) Center-out Audio VU meter
  if (audioPlaying) {
    sCustomOverride = true;
    if (nowMs - sLastVuMs < 25) return;
    sLastVuMs = nowMs;

    const float raw = static_cast<float>(audioLevel);
    sSmoothedLevel = (raw > sSmoothedLevel)
                         ? (sSmoothedLevel * 0.4f + raw * 0.6f)
                         : (sSmoothedLevel * 0.78f + raw * 0.22f);

    const float activeRadius = (sSmoothedLevel / 255.0f) * (halfSpan + 0.6f);

    setCapBrightness(LED_MAX_BRIGHTNESS);
    for (uint16_t i = 0; i < LED_COUNT; ++i) {
      const float dist = fabsf(static_cast<float>(i) - halfSpan);
      const float intensity = constrain(activeRadius - dist + 0.4f, 0.08f, 1.0f);
      setPixelHex(i, sActiveColor, intensity);
    }
    sStrip.show();
    return;
  }

  if (sCustomOverride) {
    sCustomOverride = false;
    ledApplyExpression(sCurrentExpr);
  }
  sSmoothedLevel = 0.0f;
  sStrip.service();
}

}  // namespace lunox
