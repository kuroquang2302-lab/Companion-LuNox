#include "first_time_guide.h"
#include <Arduino.h>
#include <math.h>

namespace lunox {
namespace {

constexpr uint32_t GUIDE_FIRST_DELAY_MS = 220UL;
constexpr uint32_t GUIDE_IDLE_DELAY_MS = 5000UL;
constexpr uint32_t GUIDE_CYCLE_MS = 1100UL;

constexpr int16_t CX = 120;
constexpr int16_t CY = 120;
constexpr float DEG2RAD = static_cast<float>(PI) / 180.0f;

constexpr uint16_t COL_BLACK = 0x0000;
constexpr uint16_t COL_WHITE = 0xFFFF;
constexpr uint16_t COL_GRAY  = 0x94B5;
constexpr uint16_t COL_GOLD  = 0xFFE0;
constexpr uint16_t COL_CYAN  = 0x07FF;

uint8_t sDimLut[256];
uint8_t sSeenMask = 0;  // 1 bit per GameScreen in RAM (resets on power cycle)
bool sShowing = false;
uint32_t sIdleStartMs = 0;
uint32_t sShowStartMs = 0;

uint8_t bitForScreen(GameScreen screen) {
  switch (screen) {
    case GameScreen::RadialMenu:  return 0x01;
    case GameScreen::SlotMachine: return 0x02;
    case GameScreen::PickTwo:     return 0x04;
    case GameScreen::Echo:        return 0x08;
    case GameScreen::Pomodoro:    return 0x10;
    default:                      return 0x00;
  }
}

void buildDimLut() {
  for (uint16_t px = 0; px < 256; ++px) {
    const uint8_t r3 = (px >> 5) & 0x07;
    const uint8_t g3 = (px >> 2) & 0x07;
    const uint8_t b2 = px & 0x03;
    const uint8_t dr3 = static_cast<uint8_t>((r3 * 58U + 50U) / 100U);
    const uint8_t dg3 = static_cast<uint8_t>((g3 * 58U + 50U) / 100U);
    const uint8_t db2 = static_cast<uint8_t>((b2 * 58U + 50U) / 100U);
    sDimLut[px] = static_cast<uint8_t>((dr3 << 5) | (dg3 << 2) | db2);
  }
}

void applyDimScrim(lgfx::LGFX_Sprite& spr) {
  if (spr.getColorDepth() != 8) return;
  uint8_t* buf = static_cast<uint8_t*>(spr.getBuffer());
  if (buf == nullptr) return;
  const size_t total = static_cast<size_t>(spr.width()) * static_cast<size_t>(spr.height());
  for (size_t i = 0; i < total; ++i) {
    buf[i] = sDimLut[buf[i]];
  }
}

float easeInOutSine(float t) {
  const float x = constrain(t, 0.0f, 1.0f);
  return 0.5f - 0.5f * cosf(static_cast<float>(PI) * x);
}

void fillArcNorm(lgfx::LGFX_Sprite& spr,
                 int16_t rOut,
                 int16_t rIn,
                 float degStart,
                 float degEnd,
                 uint16_t col) {
  const float span = degEnd - degStart;
  if (span <= 0.5f) return;
  float a0 = fmodf(degStart, 360.0f);
  if (a0 < 0.0f) a0 += 360.0f;
  spr.fillArc(CX, CY, rOut, max<int16_t>(1, rIn), a0, a0 + min(360.0f, span), col);
}

void drawCurvedArrowSide(lgfx::LGFX_Sprite& spr,
                         float rArc,
                         float startDeg,
                         float endDeg,
                         float spanDeg,
                         uint16_t colMain,
                         float phaseU) {
  float headDeg = endDeg;
  if (phaseU <= 0.80f) {
    const float u = easeInOutSine(phaseU / 0.80f);
    headDeg = startDeg + (endDeg - startDeg) * u;
  }
  const float tailDeg = (endDeg > startDeg) ? (headDeg - spanDeg) : (headDeg + spanDeg);

  const float direction = (endDeg > startDeg) ? 1.0f : -1.0f;
  const float aMin = min(tailDeg, headDeg);
  const float aMax = max(tailDeg, headDeg);
  const float trackStart = (endDeg > startDeg) ? (startDeg - spanDeg) : (startDeg + spanDeg);
  const float tMin = min(trackStart, endDeg);
  const float tMax = max(trackStart, endDeg);

  float pulse = 0.0f;
  if (phaseU > 0.72f && phaseU <= 0.90f) {
    pulse = sinf(static_cast<float>(PI) * (phaseU - 0.72f) / 0.18f);
  }

  const int16_t shaftHt = static_cast<int16_t>(lroundf(3.2f + pulse * 0.6f));
  const int16_t rI = static_cast<int16_t>(lroundf(rArc));

  // Faint curved track showing the pull corridor
  fillArcNorm(spr, rI + 3, rI - 3, tMin - 1.0f, tMax + 1.0f, COL_BLACK);
  fillArcNorm(spr, rI + 1, rI - 1, tMin, tMax, COL_GRAY);

  // Arrowhead tangent geometry at headDeg
  const float hr = headDeg * DEG2RAD;
  const float hx = CX + cosf(hr) * rArc;
  const float hy = CY + sinf(hr) * rArc;
  const float tx = -sinf(hr) * direction;
  const float ty = cosf(hr) * direction;
  const float nx = cosf(hr);
  const float ny = sinf(hr);

  const float tipLen = 12.0f + pulse * 1.4f;
  const float wingW = 8.5f + pulse * 0.9f;
  const float baseLen = 2.0f;

  auto drawHead = [&](float pad, uint16_t col) {
    const int16_t x0 = static_cast<int16_t>(lroundf(hx + tx * (tipLen + pad)));
    const int16_t y0 = static_cast<int16_t>(lroundf(hy + ty * (tipLen + pad)));
    const int16_t x1 = static_cast<int16_t>(lroundf(hx - tx * (baseLen + pad * 0.5f) - nx * (wingW + pad)));
    const int16_t y1 = static_cast<int16_t>(lroundf(hy - ty * (baseLen + pad * 0.5f) - ny * (wingW + pad)));
    const int16_t x2 = static_cast<int16_t>(lroundf(hx - tx * (baseLen + pad * 0.5f) + nx * (wingW + pad)));
    const int16_t y2 = static_cast<int16_t>(lroundf(hy - ty * (baseLen + pad * 0.5f) + ny * (wingW + pad)));
    spr.fillTriangle(x0, y0, x1, y1, x2, y2, col);
  };

  // 1) Crisp black contrast outline (3.5 px pad)
  if (aMax - aMin > 1.0f) {
    fillArcNorm(spr, rI + shaftHt + 3, rI - shaftHt - 3, aMin - 2.5f, aMax + 2.5f, COL_BLACK);
  }
  drawHead(3.5f, COL_BLACK);

  // 2) Bold colored shaft + downward arrowhead
  if (aMax - aMin > 1.0f) {
    fillArcNorm(spr, rI + shaftHt, rI - shaftHt, aMin, aMax, colMain);
  }
  drawHead(0.0f, colMain);
}

void drawMenuPill(lgfx::LGFX_Sprite& spr, int16_t cx, int16_t cy, const char* text, uint16_t col) {
  const int16_t len = static_cast<int16_t>(strlen(text));
  const int16_t pw = len * 12 + 12;
  const int16_t ph = 20;
  const int16_t x0 = cx - pw / 2;
  const int16_t y0 = cy - ph / 2;
  spr.fillRoundRect(x0, y0, pw, ph, 6, COL_BLACK);
  spr.drawRoundRect(x0, y0, pw, ph, 6, col);
  spr.drawRoundRect(x0 + 1, y0 + 1, pw - 2, ph - 2, 5, col);
  spr.setTextDatum(MC_DATUM);
  spr.setTextSize(2);
  spr.setTextColor(col, COL_BLACK);
  spr.drawString(text, cx, cy + 1);
}

void drawBrightHint(lgfx::LGFX_Sprite& spr, const char* text, int16_t y, uint8_t sz) {
  const int16_t tw = static_cast<int16_t>(strlen(text)) * 6 * sz + 8;
  const int16_t th = 8 * sz + 6;
  spr.fillRect(CX - tw / 2, y - th / 2, tw, th, COL_BLACK);
  spr.setTextDatum(MC_DATUM);
  spr.setTextSize(sz);
  spr.setTextColor(COL_WHITE, COL_BLACK);
  spr.drawString(text, CX, y);
}

}  // namespace

void firstTimeGuideInit() {
  buildDimLut();
  sSeenMask = 0;
  sShowing = false;
  sIdleStartMs = 0;
  sShowStartMs = 0;
  Serial.println(F("[GUIDE] Per-game RAM guide ready (first visit=0ms, next=5s idle)"));
}

void firstTimeGuideResetIdle(uint32_t nowMs) {
  sIdleStartMs = nowMs;
  sShowing = false;
}

void firstTimeGuideMarkCompleted(GameScreen screen) {
  const uint8_t bit = bitForScreen(screen);
  if (bit == 0) return;
  if ((sSeenMask & bit) == 0) {
    sSeenMask |= bit;
    Serial.printf("[GUIDE] Learned screen=%u (mask=0x%02X)\n",
                  static_cast<unsigned>(screen),
                  static_cast<unsigned>(sSeenMask));
  }
  sShowing = false;
}

bool firstTimeGuideShouldShow(GameScreen screen,
                              bool waitingForArmInput,
                              uint32_t nowMs,
                              const ArmLiveState& arm) {
  const uint8_t bit = bitForScreen(screen);
  if (bit == 0 || !waitingForArmInput || !arm.ready || arm.stalled || arm.anyPulling) {
    sIdleStartMs = nowMs;
    sShowing = false;
    return false;
  }
  if (sIdleStartMs == 0) {
    sIdleStartMs = nowMs;
  }
  const bool firstVisit = (sSeenMask & bit) == 0;
  const uint32_t delayMs = firstVisit ? GUIDE_FIRST_DELAY_MS : GUIDE_IDLE_DELAY_MS;
  if (nowMs - sIdleStartMs >= delayMs) {
    if (!sShowing) {
      sShowing = true;
      sShowStartMs = nowMs;
    }
    return true;
  }
  sShowing = false;
  return false;
}

void firstTimeGuideDrawOverlay(lgfx::LGFX_Sprite& spr, GameScreen screen, uint32_t nowMs) {
  applyDimScrim(spr);

  const float u = static_cast<float>((nowMs - sShowStartMs) % GUIDE_CYCLE_MS) /
                  static_cast<float>(GUIDE_CYCLE_MS);
  const float rArc = (screen == GameScreen::Pomodoro) ? 94.0f : 101.0f;

  // Left rim: head 186 -> 152 (tail +28 deg, Gold); Right rim: head 354 -> 388 (tail -28 deg, Cyan)
  drawCurvedArrowSide(spr, rArc, 186.0f, 152.0f, 28.0f, COL_GOLD, u);
  drawCurvedArrowSide(spr, rArc, 354.0f, 388.0f, 28.0f, COL_CYAN, u);

  switch (screen) {
    case GameScreen::RadialMenu:
      drawMenuPill(spr, 60, 152, "NEXT", COL_GOLD);
      drawMenuPill(spr, 180, 152, "OK", COL_CYAN);
      break;
    case GameScreen::SlotMachine:
      drawBrightHint(spr, "PULL!", 198, 3);
      break;
    case GameScreen::Echo:
      drawBrightHint(spr, "PULL L/R", 202, 2);
      break;
    case GameScreen::PickTwo:
      drawBrightHint(spr, "PULL", 198, 3);
      break;
    case GameScreen::Pomodoro:
      drawBrightHint(spr, "L:MIN R:GO", 172, 2);
      break;
    default:
      break;
  }
}

}  // namespace lunox
