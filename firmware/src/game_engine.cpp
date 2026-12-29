#include "game_engine.h"
#include <Arduino.h>
#include <math.h>
#include <stdio.h>
#include "first_time_guide.h"
#include "lunox_types.h"

namespace lunox {
namespace {

constexpr int16_t CX = 120;
constexpr int16_t CY = 120;
constexpr float DEG2RAD = static_cast<float>(PI) / 180.0f;

// High-contrast RGB565 palette tuned to survive 8-bit RGB332 quantization cleanly
constexpr uint16_t COL_BLACK   = 0x0000;
constexpr uint16_t COL_WHITE   = 0xFFFF;
constexpr uint16_t COL_DARK    = 0x4208;  // Neutral dark charcoal gray on 8-bit RGB332
constexpr uint16_t COL_GRAY    = 0x94B5;  // Crisp silver-gray
constexpr uint16_t COL_HINT    = 0xAD55;  // Readable neutral hint gray on black
constexpr uint16_t COL_DIM_BAR = 0x4208;  // Shared neutral dark surface (no olive tint)
constexpr uint16_t COL_CYAN    = 0x07FF;
constexpr uint16_t COL_GOLD    = 0xFFE0;
constexpr uint16_t COL_ORANGE  = 0xFD20;
constexpr uint16_t COL_RED     = 0xF800;
constexpr uint16_t COL_PINK    = 0xF995;
constexpr uint16_t COL_BLUSH   = 0xFC98;
constexpr uint16_t COL_GREEN   = 0x07E0;
constexpr uint16_t COL_RING    = 0x67FF;

// Timing & guard constants
constexpr uint32_t MENU_GUARD_MS        = 400;
constexpr uint32_t MENU_STEP_CD_MS      = 280;
constexpr uint32_t PICK_AUTO_IDLE_MS    = 12000;
constexpr uint32_t PICK_AUTO_RADAR_MS   = 4000;
constexpr uint32_t PICK_CONFIRM_MS      = 700;
constexpr uint32_t SLOT_STOP_0_MS       = 1400;
constexpr uint32_t SLOT_STOP_1_MS       = 2100;
constexpr uint32_t SLOT_STOP_2_MS       = 3000;
constexpr uint32_t SLOT_NEAR_MISS_MS    = 3600;
constexpr uint32_t SLOT_RESULT_HOLD_MS  = 1600;
constexpr uint32_t ECHO_INTRO_MS        = 750;
constexpr uint32_t ECHO_CUE_MS          = 560;
constexpr uint32_t ECHO_GAP_MS          = 220;
constexpr uint32_t ECHO_COPY_GUARD_MS   = 350;
constexpr uint32_t ECHO_ROUND_CLEAR_MS  = 750;
constexpr uint32_t ECHO_RESULT_HOLD_MS  = 1400;
constexpr uint32_t ECHO_RETRY_GUARD_MS  = 500;
constexpr uint32_t ECHO_RETRY_TIMEOUT_MS = 20000;
constexpr uint8_t  ECHO_MAX_LEVEL       = 5;
constexpr uint32_t POMO_CELEB_MS        = 2200;

constexpr const char* kPizzaNames[static_cast<uint8_t>(RadialItem::Count)] = {
    "SLOT", "PICK", "ECHO", "TIMER"
};
constexpr uint16_t kPizzaColors[static_cast<uint8_t>(RadialItem::Count)] = {
    COL_GOLD, COL_PINK, COL_CYAN, COL_GREEN
};
// Wedge center angles: 0=Top(SLOT), 1=Right(PICK), 2=Bottom(ECHO), 3=Left(TIMER)
constexpr float kPizzaMidDeg[4] = {-90.0f, 0.0f, 90.0f, 180.0f};

constexpr uint8_t kPomoPresets[] = {25, 45, 15};
constexpr uint8_t kPomoPresetCount = sizeof(kPomoPresets) / sizeof(kPomoPresets[0]);

// Game engine state
GameScreen sScreen = GameScreen::Inactive;
uint32_t sScreenEnterMs = 0;
uint32_t sLastActivityMs = 0;
uint32_t sRadarLostStartMs = 0;

// 4-Pizza menu state
uint8_t sRadialIdx = 0;
uint32_t sLastRadialStepMs = 0;

// Slot machine state
enum class SlotPhase : uint8_t { Idle = 0, Spinning, Result };
SlotPhase sSlotPhase = SlotPhase::Idle;
uint32_t sSlotStartMs = 0;
uint8_t sSlotTarget[3] = {0, 1, 2};
uint8_t sSlotDisplay[3] = {0, 1, 2};
uint8_t sSlotLockMask = 0;
bool sSlotNearMiss = false;
bool sSlotJackpot = false;
uint32_t sSlotStop2Ms = SLOT_STOP_2_MS;
uint32_t sSlotResultMs = 0;

// ECHO 5-step copycat game state (0=Left/Gold, 1=Right/Cyan)
enum class EchoPhase : uint8_t { WatchIntro = 0, WatchCue, WatchGap, Copy, RoundClear, Win, Miss, AskRetry };
EchoPhase sEchoPhase = EchoPhase::WatchIntro;
uint32_t sEchoPhaseStartMs = 0;
uint8_t sEchoSeq[ECHO_MAX_LEVEL] = {0, 1, 0, 1, 0};
uint8_t sEchoLastFirst = 255;
uint8_t sEchoLevel = 1;       // Current sequence length (1..5)
uint8_t sEchoCueIdx = 0;      // Step being demonstrated by LuNox
uint8_t sEchoInputIdx = 0;    // Steps matched by player in current level
uint8_t sEchoWrongSide = 0;   // Side player pulled wrongly on Miss
bool sEchoLastWon = false;    // Remembers Win vs Miss during AskRetry
bool sEchoArmStalled = false; // Mirrors live arm.stalled for LED/draw

// Pomodoro state
enum class PomoPhase : uint8_t { Setup = 0, Running, Paused, Celebrate };
PomoPhase sPomoPhase = PomoPhase::Setup;
uint8_t sPomoPresetIdx = 0;
uint8_t sPomoMinutes = 25;
uint32_t sPomoTotalMs = 25UL * 60000UL;
uint32_t sPomoRemainingMs = 25UL * 60000UL;
uint32_t sPomoLastTickMs = 0;
uint32_t sPomoPhaseStartMs = 0;

// PickTwo state (3 favorites: GuessBox, Snack, PlayMode)
ArmMenuVisual sPickVis;
uint8_t sLastPickIdx = 255;
bool sPickIsAuto = false;
uint32_t sPickConfirmStartMs = 0;
bool sSimulatingSerial = false;

void markArmGuideIfReal() {
  if (!sSimulatingSerial) {
    firstTimeGuideMarkCompleted(sScreen);
  }
}

float easeOutBack(float t) {
  const float x = constrain(t, 0.0f, 1.0f);
  constexpr float c1 = 1.70158f;
  constexpr float c3 = c1 + 1.0f;
  const float u = x - 1.0f;
  return 1.0f + c3 * u * u * u + c1 * u * u;
}

void queueAudio(GameTickOutput& out, AudioCmdType cmd) {
  out.triggerAudio = true;
  out.audioCmd = cmd;
}

void exitGame(GameTickOutput& out, Expression expr, uint32_t durMs, bool playDefSnd, uint32_t vibMs = 0) {
  sScreen = GameScreen::Inactive;
  sPickVis.active = false;
  sPickVis.confirming = false;
  sEchoArmStalled = false;
  firstTimeGuideResetIdle(millis());
  out.exitToExpr = true;
  out.nextExpr = expr;
  out.exprDurationMs = durMs;
  out.playDefaultSound = playDefSnd;
  out.requestServoCancel = true;
  out.vibMs = vibMs;
}

// ---------- Vector Primitives ----------
void drawThickArc(lgfx::LGFX_Sprite& spr, int16_t cx, int16_t cy, int16_t r,
                  float degStart, float degEnd, int16_t thick, uint16_t col) {
  const float span = degEnd - degStart;
  if (span <= 0.1f) return;
  float a0 = fmodf(degStart, 360.0f);
  if (a0 < 0.0f) a0 += 360.0f;
  const int16_t halfT = max<int16_t>(1, thick / 2);
  const int16_t rOut = r + halfT;
  const int16_t rIn = max<int16_t>(1, r - halfT);
  spr.fillArc(cx, cy, rOut, rIn, a0, a0 + min(360.0f, span), col);
}

void drawStar(lgfx::LGFX_Sprite& spr, int16_t cx, int16_t cy, int16_t outerR, int16_t innerR, uint16_t col, float rotRad) {
  int16_t px[10], py[10];
  for (int i = 0; i < 10; ++i) {
    const float a = rotRad - static_cast<float>(PI) * 0.5f + i * (static_cast<float>(PI) / 5.0f);
    const float r = (i % 2 == 0) ? outerR : innerR;
    px[i] = cx + static_cast<int16_t>(roundf(cosf(a) * r));
    py[i] = cy + static_cast<int16_t>(roundf(sinf(a) * r));
  }
  for (int i = 0; i < 10; ++i) {
    const int j = (i + 1) % 10;
    spr.fillTriangle(cx, cy, px[i], py[i], px[j], py[j], col);
  }
}

void drawHeart(lgfx::LGFX_Sprite& spr, int16_t cx, int16_t cy, int16_t s, uint16_t col) {
  const int16_t r = max<int16_t>(4, s / 2);
  spr.fillCircle(cx - r / 2 - 1, cy - r / 4, r, col);
  spr.fillCircle(cx + r / 2 + 1, cy - r / 4, r, col);
  spr.fillTriangle(cx - s + 1, cy, cx + s - 1, cy, cx, cy + s + 2, col);
}

void drawBolt(lgfx::LGFX_Sprite& spr, int16_t cx, int16_t cy, int16_t s, uint16_t col) {
  spr.fillTriangle(cx + 2, cy - s, cx - s / 2 - 2, cy + 2, cx + 2, cy + 2, col);
  spr.fillTriangle(cx - 2, cy + s, cx + s / 2 + 2, cy - 2, cx - 2, cy - 2, col);
}

void drawDiamond(lgfx::LGFX_Sprite& spr, int16_t cx, int16_t cy, int16_t s, uint16_t col) {
  spr.fillTriangle(cx, cy - s, cx - s, cy, cx + s, cy, col);
  spr.fillTriangle(cx - s, cy, cx + s, cy, cx, cy + s, col);
  spr.drawLine(cx, cy - s, cx - s / 2, cy, COL_WHITE);
}

void drawCherry(lgfx::LGFX_Sprite& spr, int16_t cx, int16_t cy, int16_t s) {
  const int16_t r = max<int16_t>(4, s / 3);
  spr.drawLine(cx - r, cy + r / 2, cx, cy - s + 2, COL_GREEN);
  spr.drawLine(cx + r, cy + r / 2, cx, cy - s + 2, COL_GREEN);
  spr.drawLine(cx - r + 1, cy + r / 2, cx + 1, cy - s + 2, COL_GREEN);
  spr.fillCircle(cx - r, cy + s / 2 - 1, r, COL_RED);
  spr.fillCircle(cx + r, cy + s / 2 - 1, r, COL_RED);
  spr.fillCircle(cx - r - 1, cy + s / 2 - 3, 2, COL_WHITE);
  spr.fillCircle(cx + r - 1, cy + s / 2 - 3, 2, COL_WHITE);
}

void drawGiftBox(lgfx::LGFX_Sprite& spr, int16_t cx, int16_t cy, int16_t s, uint16_t boxCol, uint16_t ribCol) {
  const int16_t hw = s;
  const int16_t hh = (s * 4) / 5;
  spr.fillRoundRect(cx - hw, cy - hh + 4, hw * 2, hh * 2 - 4, 4, boxCol);
  spr.fillRoundRect(cx - hw - 2, cy - hh, hw * 2 + 4, 8, 3, boxCol);
  spr.fillRect(cx - 3, cy - hh, 6, hh * 2, ribCol);
  spr.fillRect(cx - hw, cy + 1, hw * 2, 5, ribCol);
  spr.fillCircle(cx - 5, cy - hh - 3, 4, ribCol);
  spr.fillCircle(cx + 5, cy - hh - 3, 4, ribCol);
  // High-contrast circular badge so '?' is unmistakably readable on 1.28"
  spr.fillCircle(cx, cy + 4, max<int16_t>(7, s / 2), COL_BLACK);
  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(COL_WHITE, COL_BLACK);
  spr.setTextSize((s >= 16) ? 2 : 1);
  spr.drawString("?", cx, cy + 5);
}

void drawCake(lgfx::LGFX_Sprite& spr, int16_t cx, int16_t cy, int16_t s) {
  spr.fillRoundRect(cx - s, cy - 2, s * 2, s - 2, 4, COL_BLUSH);
  spr.fillRoundRect(cx - s, cy - 6, s * 2, 9, 4, COL_WHITE);
  spr.fillRect(cx - 2, cy - s, 4, s - 5, COL_CYAN);
  spr.fillCircle(cx, cy - s - 3, 4, COL_GOLD);
  spr.fillCircle(cx, cy - s - 3, 2, COL_ORANGE);
}

void drawChili(lgfx::LGFX_Sprite& spr, int16_t cx, int16_t cy, int16_t s) {
  // Curved tapered J-shaped red chili pepper (scales cleanly with s)
  const float k = static_cast<float>(s) / 20.0f;
  const int16_t x0 = cx - static_cast<int16_t>(roundf(8.0f * k));
  const int16_t y0 = cy - static_cast<int16_t>(roundf(4.0f * k));
  const int16_t x1 = cx - static_cast<int16_t>(roundf(2.0f * k));
  const int16_t y1 = cy + static_cast<int16_t>(roundf(4.0f * k));
  const int16_t x2 = cx + static_cast<int16_t>(roundf(7.0f * k));
  const int16_t y2 = cy + static_cast<int16_t>(roundf(8.0f * k));
  const int16_t x3 = cx + static_cast<int16_t>(roundf(15.0f * k));
  const int16_t y3 = cy + static_cast<int16_t>(roundf(5.0f * k));
  const int16_t tx = cx + static_cast<int16_t>(roundf(21.0f * k));
  const int16_t ty = cy - static_cast<int16_t>(roundf(5.0f * k));
  spr.fillCircle(x0, y0, max<int16_t>(3, static_cast<int16_t>(roundf(9.0f * k))), COL_RED);
  spr.fillCircle(x1, y1, max<int16_t>(3, static_cast<int16_t>(roundf(8.0f * k))), COL_RED);
  spr.fillCircle(x2, y2, max<int16_t>(2, static_cast<int16_t>(roundf(6.0f * k))), COL_RED);
  spr.fillCircle(x3, y3, max<int16_t>(2, static_cast<int16_t>(roundf(4.0f * k))), COL_RED);
  spr.fillTriangle(x2 + 2, y2 - 3, x3 + 2, y3 + 2, tx, ty, COL_RED);
  // Subtle glossy highlight on chili belly
  spr.drawLine(x0 - 2, y0 + 2, x1 - 1, y1 + 2, COL_WHITE);
  spr.drawLine(x1 - 1, y1 + 2, x2 - 1, y2 + 1, COL_WHITE);
  // Green calyx cap + curved stem at thick upper-left end
  const int16_t capR = max<int16_t>(3, static_cast<int16_t>(roundf(7.0f * k)));
  spr.fillCircle(x0 - 2, y0 - capR + 2, max<int16_t>(2, capR - 2), COL_GREEN);
  spr.fillRect(x0 - capR, y0 - capR + 1, capR * 2 - 2, max<int16_t>(2, static_cast<int16_t>(roundf(5.0f * k))), COL_GREEN);
  for (int16_t o = 0; o < 2; ++o) {
    spr.drawLine(x0 - 2 + o, y0 - capR + 1, x0 - 7 + o, y0 - capR - 7, COL_GREEN);
  }
}

void drawMusicNote(lgfx::LGFX_Sprite& spr, int16_t cx, int16_t cy, int16_t s, uint16_t col) {
  spr.fillCircle(cx - 2, cy + s, max<int16_t>(2, s / 2), col);
  spr.fillRect(cx + s / 2 - 2, cy - s, 2, s * 2, col);
  spr.fillTriangle(cx + s / 2, cy - s, cx + s + 3, cy - s / 2, cx + s / 2, cy, col);
}

void drawPickIcon(lgfx::LGFX_Sprite& spr, MiniGameKind game, bool isRight, int16_t cx, int16_t cy, float scale) {
  const int16_t sz = max<int16_t>(8, static_cast<int16_t>(roundf(20.0f * scale)));
  switch (game) {
    case MiniGameKind::GuessBox: drawGiftBox(spr, cx, cy, sz, isRight ? COL_CYAN : COL_GOLD, COL_WHITE); break;
    case MiniGameKind::Snack:    if (!isRight) drawCake(spr, cx, cy, sz); else drawChili(spr, cx, cy, sz); break;
    case MiniGameKind::PlayMode: if (!isRight) drawMusicNote(spr, cx, cy - 2, (sz * 3) / 4, COL_PINK); else drawBolt(spr, cx, cy, sz, COL_GREEN); break;
    default: break;
  }
}

void drawLuckySeven(lgfx::LGFX_Sprite& spr, int16_t cx, int16_t cy) {
  // Bold casino vector '7' with left serif and gold shine accent
  spr.fillRoundRect(cx - 14, cy - 17, 28, 8, 3, COL_GREEN);
  spr.fillRoundRect(cx - 14, cy - 17, 7, 13, 2, COL_GREEN);
  spr.fillTriangle(cx + 5, cy - 11, cx + 14, cy - 11, cx - 9, cy + 17, COL_GREEN);
  spr.fillTriangle(cx + 14, cy - 11, cx + 1, cy + 17, cx - 9, cy + 17, COL_GREEN);
  spr.fillRect(cx - 11, cy - 15, 22, 2, COL_GOLD);
  spr.drawLine(cx + 10, cy - 11, cx - 4, cy + 14, COL_GOLD);
  spr.drawLine(cx + 11, cy - 11, cx - 3, cy + 14, COL_GOLD);
}

void drawSlotSymbol(lgfx::LGFX_Sprite& spr, uint8_t sym, int16_t cx, int16_t cy, int16_t sz) {
  switch (sym % 6) {
    case 0: drawStar(spr, cx, cy, sz, sz / 2, COL_GOLD, 0.0f); break;
    case 1: drawHeart(spr, cx, cy - 2, (sz * 3) / 4, COL_PINK); break;
    case 2: drawBolt(spr, cx, cy, sz, COL_CYAN); break;
    case 3: drawDiamond(spr, cx, cy, sz, COL_RING); break;
    case 4: drawCherry(spr, cx, cy, sz); break;
    default: drawLuckySeven(spr, cx, cy); break;
  }
}

// Shared layout helpers so every game screen shares consistent title & hint placement
void drawGameTitle(lgfx::LGFX_Sprite& spr, const char* text, uint16_t col, int16_t y = 38) {
  spr.setTextDatum(MC_DATUM);
  spr.setTextSize(2);
  spr.setTextColor(col, COL_BLACK);
  spr.drawString(text, CX, y);
}

void drawGameHint(lgfx::LGFX_Sprite& spr, const char* text, uint16_t col = COL_HINT, int16_t y = 200, uint8_t sz = 2) {
  spr.setTextDatum(MC_DATUM);
  spr.setTextSize(sz);
  spr.setTextColor(col, COL_BLACK);
  spr.drawString(text, CX, y);
}

// ---------- Screen Drawers ----------
void drawPizzaMenuScreen(lgfx::LGFX_Sprite& spr, uint32_t nowMs, const ArmLiveState& arm) {
  spr.fillSprite(COL_BLACK);
  constexpr int16_t rBaseOuter = 112;
  constexpr int16_t rInner = 18;
  // Exact circular wedges matching 0=Top(SLOT), 1=Right(PICK), 2=Bottom(ECHO), 3=Left(TIMER)
  static constexpr float kArcStart[4] = {225.0f, 315.0f, 45.0f, 135.0f};
  static constexpr float kArcEnd[4]   = {315.0f, 405.0f, 135.0f, 225.0f};

  // Time-based pop-out on active slice (independent of frame rate)
  const float popU = constrain(static_cast<float>(nowMs - sLastRadialStepMs) / 180.0f, 0.0f, 1.0f);
  const int16_t rSel = min<int16_t>(119, 113 + static_cast<int16_t>(roundf(5.0f * easeOutBack(popU))));

  for (uint8_t i = 0; i < 4; ++i) {
    if (i == sRadialIdx) continue;
    spr.fillArc(CX, CY, rBaseOuter, rInner, kArcStart[i], kArcEnd[i], COL_DARK);
  }
  spr.fillArc(CX, CY, rSel, rInner, kArcStart[sRadialIdx], kArcEnd[sRadialIdx], COL_WHITE);

  // Crisp 3 px black diagonal dividers separating all 4 circular slices
  for (int16_t o = -1; o <= 1; ++o) {
    spr.drawLine(0, 0 + o, 240, 240 + o, COL_BLACK);
    spr.drawLine(240, 0 + o, 0, 240 + o, COL_BLACK);
  }

  // Bold 3 px white outer arc highlight on popped active slice
  spr.fillArc(CX, CY, rSel, rSel - 3, kArcStart[sRadialIdx], kArcEnd[sRadialIdx], COL_WHITE);

  // Big bold text labels centered in each pizza slice
  spr.setTextDatum(MC_DATUM);
  spr.setTextSize(2);
  for (uint8_t i = 0; i < 4; ++i) {
    const bool sel = (i == sRadialIdx);
    const float rLabel = (i == 1 || i == 3) ? 68.0f : 66.0f;
    const float rad = kPizzaMidDeg[i] * DEG2RAD;
    const int16_t lx = CX + static_cast<int16_t>(roundf(cosf(rad) * rLabel));
    const int16_t ly = CY + static_cast<int16_t>(roundf(sinf(rad) * rLabel));
    spr.setTextColor(sel ? COL_BLACK : kPizzaColors[i], sel ? COL_WHITE : COL_DARK);
    spr.drawString(kPizzaNames[i], lx, ly);
  }

  // Center hub badge with pointer into active slice
  spr.fillCircle(CX, CY, 16, COL_BLACK);
  spr.drawCircle(CX, CY, 16, COL_WHITE);
  spr.drawCircle(CX, CY, 15, COL_WHITE);
  const float pRad = kPizzaMidDeg[sRadialIdx] * DEG2RAD;
  const int16_t px = CX + static_cast<int16_t>(roundf(cosf(pRad) * 9.0f));
  const int16_t py = CY + static_cast<int16_t>(roundf(sinf(pRad) * 9.0f));
  spr.fillCircle(px, py, 4, COL_WHITE);

  // Outer live arm-pull progress rings (Right = cyan GO, Left = gold NEXT)
  if (arm.rightP > 0.05f) {
    drawThickArc(spr, CX, CY, 114, -90.0f, -90.0f + 360.0f * constrain(arm.rightP, 0.0f, 1.0f), 6, COL_CYAN);
  } else if (arm.leftP > 0.05f) {
    drawThickArc(spr, CX, CY, 114, -90.0f, -90.0f + 360.0f * constrain(arm.leftP, 0.0f, 1.0f), 6, COL_GOLD);
  }
}

void drawSlotConfetti(lgfx::LGFX_Sprite& spr, uint32_t elapsedMs) {
  static constexpr uint16_t kConfCols[5] = {COL_GOLD, COL_PINK, COL_CYAN, COL_GREEN, COL_WHITE};
  const float t = static_cast<float>(elapsedMs) * 0.001f;
  for (int i = 0; i < 14; ++i) {
    const float fi = static_cast<float>(i);
    const float baseX = 28.0f + static_cast<float>((i * 47) % 184);
    const float speed = 78.0f + static_cast<float>((i * 19) % 45);
    const float y = fmodf(static_cast<float>((i * 23) % 60) + t * speed, 220.0f) + 10.0f;
    const float x = baseX + sinf(t * 5.0f + fi * 1.1f) * 8.0f;
    const int16_t w = (i % 2 == 0) ? 5 : 4;
    const int16_t h = (i % 3 == 0) ? 7 : 4;
    spr.fillRect(static_cast<int16_t>(roundf(x)), static_cast<int16_t>(roundf(y)), w, h, kConfCols[i % 5]);
  }
}

void drawSlotScreen(lgfx::LGFX_Sprite& spr, uint32_t nowMs, const ArmLiveState& arm) {
  spr.fillSprite(COL_BLACK);
  const uint32_t e = nowMs - sSlotStartMs;

  const bool showNearMiss = sSlotNearMiss && !sSlotJackpot &&
                            ((sSlotPhase == SlotPhase::Spinning && sSlotLockMask == 0x03) ||
                             sSlotPhase == SlotPhase::Result);
  drawGameTitle(spr,
                sSlotJackpot ? "JACKPOT!" : (showNearMiss ? "SO CLOSE!" : "CASINO"),
                sSlotJackpot ? COL_GOLD : (showNearMiss ? COL_ORANGE : COL_CYAN));

  const bool flashBorder = (sSlotPhase == SlotPhase::Spinning && sSlotNearMiss &&
                            (sSlotLockMask == 0x03) && ((nowMs / 100) % 2 == 0));
  const uint16_t frameCol = sSlotJackpot ? COL_GOLD : (flashBorder ? COL_ORANGE : COL_WHITE);
  // Narrowed frame (w=172, x=34..206) leaves clean side room for first-time pull arrows
  spr.fillRoundRect(34, 62, 172, 116, 10, COL_DIM_BAR);
  spr.drawRoundRect(34, 62, 172, 116, 10, frameCol);
  spr.drawRoundRect(35, 63, 170, 114, 9, frameCol);

  const float tensionY = (sSlotPhase == SlotPhase::Idle) ? (-8.0f * max(arm.leftP, arm.rightP)) : 0.0f;
  const uint32_t stopMs[3] = {SLOT_STOP_0_MS, SLOT_STOP_1_MS, sSlotStop2Ms};

  for (int r = 0; r < 3; ++r) {
    const int16_t rx = 40 + r * 54;
    const int16_t ry = 68;
    const int16_t rw = 52;
    const int16_t rh = 104;
    spr.fillRoundRect(rx, ry, rw, rh, 6, COL_BLACK);
    spr.drawRoundRect(rx, ry, rw, rh, 6, ((sSlotLockMask & (1 << r)) != 0) ? COL_CYAN : COL_GRAY);

    spr.setClipRect(rx + 2, ry + 2, rw - 4, rh - 4);
    int16_t yShift = static_cast<int16_t>(roundf(tensionY));
    uint8_t sym = sSlotDisplay[r];

    if (sSlotPhase == SlotPhase::Spinning && (sSlotLockMask & (1 << r)) == 0) {
      // Time-based ease-out cubic deceleration landing cleanly on sSlotTarget[r]
      constexpr int32_t REEL_PITCH = 48;
      const int32_t totalSteps = 18 + r * 8;
      const float u = constrain(static_cast<float>(e) / static_cast<float>(max<uint32_t>(1U, stopMs[r])),
                                0.0f, 1.0f);
      const float inv = 1.0f - u;
      const float p = 1.0f - inv * inv * inv;
      const int32_t pos = static_cast<int32_t>(roundf(p * static_cast<float>(totalSteps * REEL_PITCH)));
      const int32_t baseIdx = pos / REEL_PITCH;
      const int16_t frac = static_cast<int16_t>(pos % REEL_PITCH);
      for (int32_t k = -2; k <= 1; ++k) {
        const int16_t sy = ry + rh / 2 + frac + static_cast<int16_t>(k * REEL_PITCH);
        if (sy < ry - 20 || sy > ry + rh + 20) continue;
        const int32_t idx = static_cast<int32_t>(sSlotTarget[r]) + (baseIdx - k - totalSteps);
        const uint8_t s = static_cast<uint8_t>(((idx % 6) + 6) % 6);
        drawSlotSymbol(spr, s, rx + rw / 2, sy, 17);
      }
    } else {
      if (sSlotPhase == SlotPhase::Spinning || sSlotPhase == SlotPhase::Result) {
        const uint32_t sinceStop = (e > stopMs[r]) ? (e - stopMs[r]) : 0;
        if (sinceStop < 200) {
          const float b = easeOutBack(static_cast<float>(sinceStop) / 200.0f);
          yShift = static_cast<int16_t>(roundf((1.0f - b) * 6.0f));
        }
        sym = sSlotTarget[r];
      }
      drawSlotSymbol(spr, sym, rx + rw / 2, ry + rh / 2 + yShift, 17);
    }
    spr.clearClipRect();
  }

  if (sSlotJackpot && sSlotPhase == SlotPhase::Result) {
    drawSlotConfetti(spr, nowMs - sSlotResultMs);
  }
  if (sSlotPhase == SlotPhase::Idle) {
    drawGameHint(spr, "PULL!", COL_HINT, 200, 2);
  }
}

void drawEchoStepDots(lgfx::LGFX_Sprite& spr, uint8_t level, uint8_t doneCount,
                      int8_t activeIdx, const uint8_t* seq, bool allGreen,
                      int16_t y = 180, bool hideActiveColor = false) {
  constexpr int16_t gap = 22;
  const uint8_t count = constrain(level, 1, ECHO_MAX_LEVEL);
  const int16_t x0 = CX - ((count - 1) * gap) / 2;
  for (uint8_t i = 0; i < count; ++i) {
    const int16_t dx = x0 + static_cast<int16_t>(i) * gap;
    if (i < doneCount) {
      const uint16_t col = allGreen ? COL_GREEN : (seq[i] == 0 ? COL_GOLD : COL_CYAN);
      spr.fillCircle(dx, y, 6, col);
      spr.drawCircle(dx, y, 6, COL_WHITE);
    } else if (static_cast<int8_t>(i) == activeIdx) {
      const uint16_t col = hideActiveColor ? COL_GRAY : ((seq[i] == 0) ? COL_GOLD : COL_CYAN);
      spr.fillCircle(dx, y, 7, col);
      spr.drawCircle(dx, y, 8, COL_WHITE);
    } else {
      spr.fillCircle(dx, y, 5, COL_DARK);
      spr.drawCircle(dx, y, 5, COL_GRAY);
    }
  }
}

void drawEchoPad(lgfx::LGFX_Sprite& spr, int16_t px, int16_t py, int16_t r,
                 const char* label, uint16_t sideCol, bool lit, bool wrong, float pullP) {
  if (wrong) {
    spr.fillCircle(px, py, r + 4, COL_WHITE);
    spr.fillCircle(px, py, r, COL_RED);
    for (int16_t o = -2; o <= 2; ++o) {
      spr.drawLine(px - 14 + o, py - 14, px + 14 + o, py + 14, COL_WHITE);
      spr.drawLine(px + 14 + o, py - 14, px - 14 + o, py + 14, COL_WHITE);
    }
    return;
  }
  spr.setTextDatum(MC_DATUM);
  spr.setTextSize(3);
  if (lit) {
    spr.fillCircle(px, py, r + 5, COL_WHITE);
    spr.fillCircle(px, py, r + 1, sideCol);
    spr.setTextColor(COL_BLACK, sideCol);
    spr.drawString(label, px, py + 1);
    return;
  }
  spr.fillCircle(px, py, r, COL_DARK);
  spr.drawCircle(px, py, r, sideCol);
  spr.drawCircle(px, py, r - 1, sideCol);
  if (pullP > 0.05f) {
    const float frac = constrain(pullP, 0.0f, 1.0f);
    drawThickArc(spr, px, py, r + 1, -90.0f, -90.0f + 360.0f * frac, 6, sideCol);
    const int16_t fillR = static_cast<int16_t>(roundf((r - 5) * frac));
    if (fillR > 2) spr.fillCircle(px, py, fillR, sideCol);
    spr.setTextColor((frac > 0.45f) ? COL_BLACK : sideCol);
    spr.drawString(label, px, py + 1);
  } else {
    spr.setTextColor(sideCol, COL_DARK);
    spr.drawString(label, px, py + 1);
  }
}

void drawEchoScreen(lgfx::LGFX_Sprite& spr, uint32_t nowMs, const ArmLiveState& arm) {
  spr.fillSprite(COL_BLACK);
  char lvlBuf[12];
  snprintf(lvlBuf, sizeof(lvlBuf), "LVL %u/%u", sEchoLevel, ECHO_MAX_LEVEL);

  if (sEchoPhase == EchoPhase::Win) {
    drawSlotConfetti(spr, nowMs - sEchoPhaseStartMs);
    spr.fillArc(CX, CY, 113, 105, 0.0f, 360.0f, COL_GREEN);
    spr.fillArc(CX, CY, 110, 107, 0.0f, 360.0f, COL_GOLD);
    spr.setTextDatum(MC_DATUM);
    spr.setTextSize(3);
    spr.setTextColor(COL_GOLD, COL_BLACK);
    spr.drawString("YOU WIN!", CX, 86);
    spr.setTextColor(COL_WHITE, COL_BLACK);
    spr.drawString("5 / 5", CX, 122);
    drawEchoStepDots(spr, ECHO_MAX_LEVEL, ECHO_MAX_LEVEL, -1, sEchoSeq, true, 166);
    drawGameHint(spr, "AWESOME!", COL_GREEN, 194, 2);
    return;
  }

  if (sEchoPhase == EchoPhase::Miss) {
    spr.fillArc(CX, CY, 113, 107, 0.0f, 360.0f, COL_RED);
    spr.setTextDatum(MC_DATUM);
    spr.setTextSize(3);
    spr.setTextColor(COL_ORANGE, COL_BLACK);
    spr.drawString("OOPS!", CX, 38);
    drawGameHint(spr, lvlBuf, COL_HINT, 62, 2);
    // Show red X on wrong side AND light up the expected correct side
    drawEchoPad(spr, 72, 118, 36, "L", COL_GOLD, sEchoWrongSide == 1, sEchoWrongSide == 0, 0.0f);
    drawEchoPad(spr, 168, 118, 36, "R", COL_CYAN, sEchoWrongSide == 0, sEchoWrongSide == 1, 0.0f);
    drawEchoStepDots(spr, sEchoLevel, sEchoInputIdx, -1, sEchoSeq, true, 180);
    drawGameHint(spr, "TRY AGAIN", COL_GRAY, 200, 2);
    return;
  }

  if (sEchoPhase == EchoPhase::AskRetry) {
    drawGameTitle(spr, sEchoLastWon ? "YOU WIN!" : "OOPS!", sEchoLastWon ? COL_GOLD : COL_ORANGE, 42);
    drawGameHint(spr, lvlBuf, COL_HINT, 64, 2);
    spr.setTextDatum(MC_DATUM);
    spr.setTextSize(2);
    // Left (Gold) = PLAY again, Right (Cyan) = EXIT
    const float pL = arm.leftP;
    const float pR = arm.rightP;
    spr.fillCircle(72, 122, 36, (pL > 0.45f) ? COL_GOLD : COL_DARK);
    spr.drawCircle(72, 122, 36, COL_GOLD);
    spr.drawCircle(72, 122, 35, COL_GOLD);
    spr.setTextColor((pL > 0.45f) ? COL_BLACK : COL_GOLD, (pL > 0.45f) ? COL_GOLD : COL_DARK);
    spr.drawString("PLAY", 72, 123);

    spr.fillCircle(168, 122, 36, (pR > 0.45f) ? COL_CYAN : COL_DARK);
    spr.drawCircle(168, 122, 36, COL_CYAN);
    spr.drawCircle(168, 122, 35, COL_CYAN);
    spr.setTextColor((pR > 0.45f) ? COL_BLACK : COL_CYAN, (pR > 0.45f) ? COL_CYAN : COL_DARK);
    spr.drawString("EXIT", 168, 123);

    drawGameHint(spr, "L:PLAY R:EXIT", COL_WHITE, 196, 2);
    return;
  }

  const bool isWatch = (sEchoPhase == EchoPhase::WatchIntro ||
                        sEchoPhase == EchoPhase::WatchCue ||
                        sEchoPhase == EchoPhase::WatchGap);
  const int8_t litSide = (sEchoPhase == EchoPhase::WatchCue && sEchoCueIdx < ECHO_MAX_LEVEL)
                             ? static_cast<int8_t>(sEchoSeq[sEchoCueIdx])
                             : -1;

  if (litSide == 0) {
    spr.fillArc(CX, CY, 113, 108, 120.0f, 240.0f, COL_GOLD);
  } else if (litSide == 1) {
    spr.fillArc(CX, CY, 113, 108, 300.0f, 420.0f, COL_CYAN);
  }

  const char* title = isWatch ? "WATCH" : (sEchoPhase == EchoPhase::RoundClear ? "NICE!" : "COPY!");
  const uint16_t titleCol = isWatch
                                ? ((litSide == 0) ? COL_GOLD : ((litSide == 1) ? COL_CYAN : COL_WHITE))
                                : ((sEchoPhase == EchoPhase::RoundClear) ? COL_GREEN : COL_WHITE);
  drawGameTitle(spr, title, titleCol, 38);
  drawGameHint(spr, lvlBuf, COL_HINT, 58, 2);

  const float pL = (sEchoPhase == EchoPhase::Copy) ? arm.leftP : 0.0f;
  const float pR = (sEchoPhase == EchoPhase::Copy) ? arm.rightP : 0.0f;
  drawEchoPad(spr, 72, 118, 36, "L", COL_GOLD, litSide == 0, false, pL);
  drawEchoPad(spr, 168, 118, 36, "R", COL_CYAN, litSide == 1, false, pR);

  if (isWatch) {
    drawEchoStepDots(spr, sEchoLevel, sEchoCueIdx, litSide >= 0 ? static_cast<int8_t>(sEchoCueIdx) : -1, sEchoSeq, false, 180);
    drawGameHint(spr, "WAIT", COL_GRAY, 202, 2);
  } else if (sEchoPhase == EchoPhase::RoundClear) {
    drawEchoStepDots(spr, sEchoLevel, sEchoLevel, -1, sEchoSeq, true, 180);
    drawGameHint(spr, "NEXT!", COL_GREEN, 202, 2);
  } else {
    drawEchoStepDots(spr, sEchoLevel, sEchoInputIdx, static_cast<int8_t>(sEchoInputIdx), sEchoSeq, true, 180, true);
    drawGameHint(spr, "PULL L/R", COL_WHITE, 202, 2);
  }
}

void drawArmStallScreen(lgfx::LGFX_Sprite& spr) {
  spr.fillSprite(COL_BLACK);
  spr.fillArc(CX, CY, 112, 104, 0.0f, 360.0f, COL_ORANGE);
  spr.fillTriangle(CX, 44, CX - 24, 84, CX + 24, 84, COL_ORANGE);
  spr.fillTriangle(CX, 52, CX - 16, 79, CX + 16, 79, COL_BLACK);
  spr.fillRect(CX - 2, 58, 4, 12, COL_ORANGE);
  spr.fillRect(CX - 2, 73, 4, 4, COL_ORANGE);
  spr.setTextDatum(MC_DATUM);
  spr.setTextSize(3);
  spr.setTextColor(COL_ORANGE, COL_BLACK);
  spr.drawString("LET GO!", CX, 112);
  drawGameHint(spr, "RELEASE ARM", COL_WHITE, 146, 2);
  drawGameHint(spr, "TAP HEAD", COL_CYAN, 178, 2);
}

void drawPomodoroScreen(lgfx::LGFX_Sprite& spr, uint32_t nowMs) {
  spr.fillSprite(COL_BLACK);
  spr.setTextDatum(MC_DATUM);

  const uint32_t secTotal = (sPomoPhase == PomoPhase::Setup)
                                ? (static_cast<uint32_t>(sPomoMinutes) * 60UL)
                                : ((sPomoRemainingMs + 999UL) / 1000UL);
  const uint32_t mm = secTotal / 60UL;
  const uint32_t ss = secTotal % 60UL;
  char buf[16];
  snprintf(buf, sizeof(buf), "%02lu:%02lu", static_cast<unsigned long>(mm), static_cast<unsigned long>(ss));

  uint16_t arcCol = COL_CYAN;
  uint16_t timeCol = COL_WHITE;
  int16_t ringThick = 7;
  // Setup uses a 60-minute clock face (15=1/4, 25=5/12, 45=3/4)
  float frac = static_cast<float>(sPomoMinutes) / 60.0f;
  if (sPomoPhase == PomoPhase::Running || sPomoPhase == PomoPhase::Paused) {
    frac = (sPomoTotalMs > 0) ? (static_cast<float>(sPomoRemainingMs) / static_cast<float>(sPomoTotalMs)) : 0.0f;
    if (sPomoPhase == PomoPhase::Running) {
      const double phase = fmod(static_cast<double>(nowMs) * 0.003, 2.0 * PI);
      ringThick = 7 + static_cast<int16_t>(roundf(1.5f * sinf(static_cast<float>(phase))));
    }
    if (sPomoRemainingMs <= 10000UL && sPomoPhase == PomoPhase::Running) {
      const bool hi = ((nowMs / 250U) % 2 == 0);
      arcCol = hi ? COL_RED : COL_WHITE;
      timeCol = hi ? COL_RED : COL_WHITE;
    } else if (sPomoRemainingMs < 60000UL) {
      arcCol = COL_ORANGE;
    } else if (sPomoRemainingMs < 300000UL) {
      arcCol = COL_GOLD;
    }
  } else if (sPomoPhase == PomoPhase::Celebrate) {
    frac = 1.0f;
    arcCol = ((nowMs / 180) % 2 == 0) ? COL_GREEN : COL_GOLD;
  }

  spr.fillArc(CX, CY, 111, 105, 0.0f, 360.0f, COL_DARK);
  if (frac > 0.01f) {
    drawThickArc(spr, CX, CY, 108, -90.0f, -90.0f + 360.0f * constrain(frac, 0.0f, 1.0f), ringThick, arcCol);
  }

  spr.setTextSize(2);
  spr.setTextColor(arcCol, COL_BLACK);
  const char* label = (sPomoPhase == PomoPhase::Setup) ? "TIMER"
                    : (sPomoPhase == PomoPhase::Running) ? "FOCUS"
                    : (sPomoPhase == PomoPhase::Paused) ? "PAUSE"
                    : "DONE!";
  spr.drawString(label, CX, 70);

  spr.setTextSize(4);
  spr.setTextColor(timeCol, COL_BLACK);
  spr.drawString(buf, CX, CY + 4);

  if (sPomoPhase == PomoPhase::Setup) {
    drawGameHint(spr, "L:MIN R:GO", COL_HINT, 172, 2);
  } else if (sPomoPhase == PomoPhase::Running) {
    drawGameHint(spr, "PAUSE", COL_HINT, 172, 2);
  } else if (sPomoPhase == PomoPhase::Paused) {
    drawGameHint(spr, "RESUME", COL_HINT, 172, 2);
  }
}

const char* titleForPick(MiniGameKind game) {
  switch (game) {
    case MiniGameKind::GuessBox: return "GUESS!";
    case MiniGameKind::Snack:    return "SNACK?";
    case MiniGameKind::PlayMode: return "PLAY?";
    default:                     return "PICK";
  }
}

void drawPickTwoScreen(lgfx::LGFX_Sprite& spr, uint32_t nowMs, const ArmLiveState& arm) {
  sPickVis.leftPct = static_cast<uint8_t>(constrain(roundf(arm.leftP * 100.0f), 0.0f, 100.0f));
  sPickVis.rightPct = static_cast<uint8_t>(constrain(roundf(arm.rightP * 100.0f), 0.0f, 100.0f));

  spr.fillSprite(COL_BLACK);
  drawGameTitle(spr, titleForPick(sPickVis.game), COL_CYAN, 52);

  if (!sPickVis.confirming) {
    const float scL = 1.0f + 0.18f * (sPickVis.leftPct * 0.01f);
    const float scR = 1.0f + 0.18f * (sPickVis.rightPct * 0.01f);
    drawPickIcon(spr, sPickVis.game, false, 72, 114, scL);
    drawPickIcon(spr, sPickVis.game, true, 168, 114, scR);

    spr.fillRoundRect(39, 159, 66, 14, 7, COL_DIM_BAR);
    spr.drawRoundRect(39, 159, 66, 14, 7, COL_GOLD);
    spr.drawRoundRect(40, 160, 64, 12, 6, COL_GOLD);
    const int16_t fillL = static_cast<int16_t>((60 * sPickVis.leftPct) / 100);
    if (fillL > 0) spr.fillRoundRect(42, 162, max<int16_t>(6, fillL), 8, 4, COL_GOLD);

    spr.fillRoundRect(135, 159, 66, 14, 7, COL_DIM_BAR);
    spr.drawRoundRect(135, 159, 66, 14, 7, COL_CYAN);
    spr.drawRoundRect(136, 160, 64, 12, 6, COL_CYAN);
    const int16_t fillR = static_cast<int16_t>((60 * sPickVis.rightPct) / 100);
    if (fillR > 0) spr.fillRoundRect(138, 162, max<int16_t>(6, fillR), 8, 4, COL_CYAN);

    drawGameHint(spr, "PULL", COL_HINT, 200, 2);
  } else {
    const float p = sPickVis.confirmProgressPct * 0.01f;
    const float ease = easeOutBack(constrain(p * 1.15f, 0.0f, 1.0f));
    const bool rightChosen = (sPickVis.confirmedSide == 1);
    const int16_t chosenX = rightChosen
                                ? static_cast<int16_t>(roundf(168.0f + (CX - 168.0f) * ease))
                                : static_cast<int16_t>(roundf(72.0f + (CX - 72.0f) * ease));
    const int16_t otherX = rightChosen
                               ? static_cast<int16_t>(roundf(72.0f - 76.0f * p))
                               : static_cast<int16_t>(roundf(168.0f + 76.0f * p));
    const float chosenScale = 1.0f + 0.35f * ease;
    const float otherScale = max(0.35f, 1.0f - 0.65f * p);

    const int16_t haloR = static_cast<int16_t>(22.0f + 42.0f * p);
    const uint16_t haloCol = (sPickVis.game == MiniGameKind::GuessBox && !sPickVis.outcomePositive)
                                 ? COL_ORANGE
                                 : COL_RING;
    if (p < 0.92f) {
      spr.drawCircle(CX, 114, haloR, haloCol);
      spr.drawCircle(CX, 114, max<int16_t>(1, haloR - 1), haloCol);
      spr.drawCircle(CX, 114, max<int16_t>(1, haloR - 2), haloCol);
    }

    drawPickIcon(spr, sPickVis.game, !rightChosen, otherX, 114, otherScale);
    if (sPickVis.game == MiniGameKind::GuessBox && p >= 0.35f) {
      if (sPickVis.outcomePositive) drawStar(spr, chosenX, 114, static_cast<int16_t>(26 * (0.9f + 0.1f * ease)), 11, COL_GOLD, static_cast<float>(nowMs - sPickConfirmStartMs) * 0.005f);
      else drawBolt(spr, chosenX, 114, static_cast<int16_t>(26 * (0.9f + 0.1f * ease)), COL_ORANGE);
      spr.setTextSize(2);
      spr.setTextColor(sPickVis.outcomePositive ? COL_GREEN : COL_ORANGE, COL_BLACK);
      spr.drawString(sPickVis.outcomePositive ? "WIN!" : "OOPS!", CX, 174);
    } else {
      drawPickIcon(spr, sPickVis.game, rightChosen, chosenX, 114, chosenScale);
    }
  }
}

void generateEchoSequence() {
  // Balanced bag (2L+3R or 3L+2R) shuffled with hardware TRNG esp_random()
  for (int attempt = 0; attempt < 32; ++attempt) {
    const uint8_t extra = static_cast<uint8_t>(esp_random() & 1U);
    sEchoSeq[0] = 0;
    sEchoSeq[1] = 0;
    sEchoSeq[2] = 1;
    sEchoSeq[3] = 1;
    sEchoSeq[4] = extra;
    for (int i = ECHO_MAX_LEVEL - 1; i > 0; --i) {
      const int j = static_cast<int>(esp_random() % static_cast<uint32_t>(i + 1));
      const uint8_t tmp = sEchoSeq[i];
      sEchoSeq[i] = sEchoSeq[j];
      sEchoSeq[j] = tmp;
    }
    if (sEchoLastFirst < 2 && sEchoSeq[0] == sEchoLastFirst) continue;
    if (sEchoSeq[0] == sEchoSeq[1]) continue;
    bool triple = false;
    for (uint8_t i = 2; i < ECHO_MAX_LEVEL; ++i) {
      if (sEchoSeq[i] == sEchoSeq[i - 1] && sEchoSeq[i] == sEchoSeq[i - 2]) {
        triple = true;
        break;
      }
    }
    if (!triple) break;
  }
  sEchoLastFirst = sEchoSeq[0];
  Serial.printf("[ECHO] New seq: %c-%c-%c-%c-%c\n",
                sEchoSeq[0] ? 'R' : 'L', sEchoSeq[1] ? 'R' : 'L',
                sEchoSeq[2] ? 'R' : 'L', sEchoSeq[3] ? 'R' : 'L',
                sEchoSeq[4] ? 'R' : 'L');
}

void startEchoGame(uint32_t nowMs) {
  generateEchoSequence();
  sEchoLevel = 1;
  sEchoCueIdx = 0;
  sEchoInputIdx = 0;
  sEchoWrongSide = 0;
  sEchoPhase = EchoPhase::WatchIntro;
  sEchoPhaseStartMs = nowMs;
}

void launchRadialItem(RadialItem item, uint32_t nowMs) {
  sScreenEnterMs = nowMs;
  sLastActivityMs = nowMs;
  sRadarLostStartMs = 0;
  firstTimeGuideResetIdle(nowMs);
  Serial.printf("[MENU] Launch -> %s\n", kPizzaNames[static_cast<uint8_t>(item)]);
  switch (item) {
    case RadialItem::Slot:
      sScreen = GameScreen::SlotMachine;
      sSlotPhase = SlotPhase::Idle;
      sSlotLockMask = 0;
      sSlotNearMiss = false;
      sSlotJackpot = false;
      break;
    case RadialItem::Echo:
      sScreen = GameScreen::Echo;
      startEchoGame(nowMs);
      break;
    case RadialItem::Timer:
      sScreen = GameScreen::Pomodoro;
      sPomoPhase = PomoPhase::Setup;
      sPomoPresetIdx = 0;
      sPomoMinutes = 25;
      sPomoTotalMs = 25UL * 60000UL;
      sPomoRemainingMs = sPomoTotalMs;
      break;
    case RadialItem::Pick:
    default:
      gameOpenQuickPick(nowMs, false);
      break;
  }
}

void startSlotSpin(uint32_t nowMs, GameTickOutput& out) {
  sSlotPhase = SlotPhase::Spinning;
  sSlotStartMs = nowMs;
  sSlotLockMask = 0;
  sSlotJackpot = false;
  sSlotNearMiss = false;
  sSlotTarget[0] = static_cast<uint8_t>(random(0, 6));
  sSlotTarget[1] = static_cast<uint8_t>(random(0, 6));
  sSlotTarget[2] = static_cast<uint8_t>(random(0, 6));
  if (sSlotTarget[0] == sSlotTarget[1]) {
    sSlotNearMiss = true;
    sSlotStop2Ms = SLOT_NEAR_MISS_MS;
  } else {
    sSlotStop2Ms = SLOT_STOP_2_MS;
  }
  queueAudio(out, AudioCmdType::ToneConfirm);
  out.haptic = HapticPattern::Tick;
}

void startPomodoroRun(uint32_t nowMs, GameTickOutput& out) {
  sPomoTotalMs = static_cast<uint32_t>(sPomoMinutes) * 60000UL;
  sPomoRemainingMs = sPomoTotalMs;
  sPomoLastTickMs = nowMs;
  sPomoPhase = PomoPhase::Running;
  out.requestServoQuiet = true;
  queueAudio(out, AudioCmdType::ToneConfirm);
  out.haptic = HapticPattern::Tick;
}

void resolvePickChoice(bool isRight, uint32_t nowMs, GameTickOutput& out) {
  const MiniGameKind g = sPickVis.game;
  const bool pos = sPickVis.outcomePositive;
  switch (g) {
    case MiniGameKind::GuessBox:
      exitGame(out, pos ? Expression::Excited : Expression::Dizzy, 4000, true, pos ? 45 : 140);
      break;
    case MiniGameKind::Snack:
      exitGame(out, !isRight ? Expression::Enjoying : Expression::Angry, 3800, true, !isRight ? 40 : 160);
      break;
    case MiniGameKind::PlayMode:
      exitGame(out, !isRight ? Expression::Dance : Expression::LaserPew, !isRight ? 4500 : 3300, !isRight);
      break;
    default:
      exitGame(out, Expression::Happy, 3200, true);
      break;
  }
}

}  // namespace

void gameInit() {
  sScreen = GameScreen::Inactive;
}

void gameOpenRadialMenu(uint32_t nowMs) {
  sScreen = GameScreen::RadialMenu;
  sScreenEnterMs = nowMs;
  sLastActivityMs = nowMs;
  sRadarLostStartMs = 0;
  sLastRadialStepMs = nowMs;
  sPickVis.active = false;
  sPickVis.confirming = false;
  firstTimeGuideResetIdle(nowMs);
  Serial.printf("[MENU] Open -> %s\n", kPizzaNames[sRadialIdx]);
}

void gameOpenQuickPick(uint32_t nowMs, bool isAuto) {
  uint8_t pick = static_cast<uint8_t>(random(0, static_cast<long>(MiniGameKind::Count)));
  if (pick == sLastPickIdx) {
    pick = static_cast<uint8_t>((pick + 1) % static_cast<uint8_t>(MiniGameKind::Count));
  }
  sLastPickIdx = pick;
  sPickIsAuto = isAuto;
  sScreen = GameScreen::PickTwo;
  sScreenEnterMs = nowMs;
  sLastActivityMs = nowMs;
  sRadarLostStartMs = 0;
  firstTimeGuideResetIdle(nowMs);
  sPickVis.active = true;
  sPickVis.confirming = false;
  sPickVis.confirmedSide = -1;
  sPickVis.confirmProgressPct = 0;
  sPickVis.game = static_cast<MiniGameKind>(pick);
  sPickVis.outcomePositive = (random(0, 2) == 1);
}

void gameCancel() {
  sScreen = GameScreen::Inactive;
  sPickVis.active = false;
  sPickVis.confirming = false;
  sEchoArmStalled = false;
}

bool gameIsActive() {
  return sScreen != GameScreen::Inactive;
}

bool gameBlocksAutoSleep() {
  return sScreen != GameScreen::Inactive;
}

GameScreen gameGetScreen() {
  return sScreen;
}

GameTickOutput gameHandleEvent(const RobotEvent& ev, uint32_t nowMs, const ArmLiveState& arm) {
  GameTickOutput out;
  if (sScreen == GameScreen::Inactive) return out;
  sLastActivityMs = nowMs;
  firstTimeGuideResetIdle(nowMs);

  // Stall-protection recovery: tap head to retry lifting after user releases arm
  if (arm.stalled) {
    if (ev.type == RobotEventType::TouchHeadTap) {
      out.requestServoClearStall = true;
      queueAudio(out, AudioCmdType::ToneConfirm);
      out.haptic = HapticPattern::Tick;
    }
    return out;
  }

  const bool canTapExit = (!arm.active || arm.ready);

  switch (sScreen) {
    case GameScreen::RadialMenu: {
      if (nowMs - sScreenEnterMs < MENU_GUARD_MS) return out;
      if (ev.type == RobotEventType::TouchHeadTap && canTapExit) {
        exitGame(out, Expression::Neutral, 0, false);
        return out;
      }
      const bool rotateByArm = (ev.type == RobotEventType::ArmPullConfirm && ev.value < 0.5f);
      const bool rotateByBody = (ev.type == RobotEventType::TouchBodyTap && !arm.anyPulling);
      if ((rotateByArm || rotateByBody) && (nowMs - sLastRadialStepMs >= MENU_STEP_CD_MS)) {
        sLastRadialStepMs = nowMs;
        sRadialIdx = static_cast<uint8_t>((sRadialIdx + 1) % static_cast<uint8_t>(RadialItem::Count));
        queueAudio(out, AudioCmdType::ToneWheelTick);
        out.haptic = HapticPattern::Tick;
        if (rotateByArm) {
          markArmGuideIfReal();
          out.requestServoBounce = true;  // Spring-return arm back to ready pose
        }
        Serial.printf("[MENU] Select -> %s\n", kPizzaNames[sRadialIdx]);
        return out;
      }
      if (ev.type == RobotEventType::ArmPullConfirm && ev.value > 0.5f) {
        markArmGuideIfReal();
        launchRadialItem(static_cast<RadialItem>(sRadialIdx), nowMs);
        queueAudio(out, AudioCmdType::ToneConfirm);
        out.haptic = HapticPattern::Tick;
        out.requestServoBounce = true;  // Spring-return Right arm ready inside the chosen game
      }
      break;
    }

    case GameScreen::SlotMachine:
      if (ev.type == RobotEventType::TouchHeadTap && canTapExit) {
        exitGame(out, Expression::Neutral, 0, false);
      } else if (ev.type == RobotEventType::ArmPullConfirm && sSlotPhase == SlotPhase::Idle) {
        markArmGuideIfReal();
        startSlotSpin(nowMs, out);
        out.requestServoBounce = true;  // Lever springs right back up while reels spin
      }
      break;

    case GameScreen::Echo:
      if (sEchoPhase == EchoPhase::Copy) {
        if (ev.type == RobotEventType::TouchHeadTap && canTapExit) {
          exitGame(out, Expression::Neutral, 0, false);
        } else if (ev.type == RobotEventType::ArmPullConfirm &&
                   (nowMs - sEchoPhaseStartMs >= ECHO_COPY_GUARD_MS) &&
                   (arm.ready || sSimulatingSerial)) {
          markArmGuideIfReal();
          const uint8_t side = (ev.value > 0.5f) ? 1 : 0;
          const uint8_t expected = sEchoSeq[sEchoInputIdx];
          if (side == expected) {
            ++sEchoInputIdx;
            queueAudio(out, side == 0 ? AudioCmdType::ToneEchoLeft : AudioCmdType::ToneEchoRight);
            out.haptic = HapticPattern::Tick;
            Serial.printf("[ECHO] OK %u/%u (%c)\n", sEchoInputIdx, sEchoLevel, side ? 'R' : 'L');
            if (sEchoInputIdx >= sEchoLevel) {
              if (sEchoLevel >= ECHO_MAX_LEVEL) {
                sEchoPhase = EchoPhase::Win;
                sEchoPhaseStartMs = nowMs;
                queueAudio(out, AudioCmdType::ToneJackpot);
                out.haptic = HapticPattern::Fanfare;
                out.gameGesture = GameGesture::HipWiggle;
                Serial.println(F("[ECHO] WIN 5/5!"));
              } else {
                sEchoPhase = EchoPhase::RoundClear;
                sEchoPhaseStartMs = nowMs;
                queueAudio(out, AudioCmdType::ToneConfirm);
                out.gameGesture = GameGesture::Nod;
              }
            } else {
              out.requestServoBounce = true;
            }
          } else {
            sEchoWrongSide = side;
            sEchoPhase = EchoPhase::Miss;
            sEchoPhaseStartMs = nowMs;
            queueAudio(out, AudioCmdType::ToneError);
            out.haptic = HapticPattern::Shiver;
            out.gameGesture = GameGesture::HeadShake;
            Serial.printf("[ECHO] MISS at step %u/%u: got %c, want %c\n",
                          sEchoInputIdx + 1, sEchoLevel, side ? 'R' : 'L', expected ? 'R' : 'L');
          }
        }
      } else if (sEchoPhase == EchoPhase::AskRetry) {
        if (nowMs - sEchoPhaseStartMs < ECHO_RETRY_GUARD_MS) break;
        if (ev.type == RobotEventType::TouchHeadTap && canTapExit) {
          exitGame(out, Expression::Neutral, 0, false);
        } else if (ev.type == RobotEventType::ArmPullConfirm && (arm.ready || sSimulatingSerial)) {
          markArmGuideIfReal();
          if (ev.value < 0.5f) {
            startEchoGame(nowMs);
            queueAudio(out, AudioCmdType::ToneConfirm);
            out.haptic = HapticPattern::Tick;
            out.requestServoBounce = true;  // Lift Left arm back to 89% during WatchIntro
          } else {
            exitGame(out, sEchoLastWon ? Expression::Excited : Expression::Sad,
                     sEchoLastWon ? 3800 : 2800, true, sEchoLastWon ? 45 : 0);
          }
        }
      }
      break;

    case GameScreen::Pomodoro:
      if (sPomoPhase == PomoPhase::Setup) {
        const bool cycleByArm = (ev.type == RobotEventType::ArmPullConfirm && ev.value < 0.5f);
        const bool cycleByBody = (ev.type == RobotEventType::TouchBodyTap);
        if (cycleByArm || cycleByBody) {
          sPomoPresetIdx = static_cast<uint8_t>((sPomoPresetIdx + 1) % kPomoPresetCount);
          sPomoMinutes = kPomoPresets[sPomoPresetIdx];
          queueAudio(out, AudioCmdType::ToneWheelTick);
          if (cycleByArm) {
            markArmGuideIfReal();
            out.requestServoBounce = true;
          }
        } else if (ev.type == RobotEventType::TouchHeadPetDeep ||
                   (ev.type == RobotEventType::ArmPullConfirm && ev.value > 0.5f)) {
          if (ev.type == RobotEventType::ArmPullConfirm) {
            markArmGuideIfReal();
          }
          startPomodoroRun(nowMs, out);
        } else if (ev.type == RobotEventType::TouchHeadTap && canTapExit) {
          exitGame(out, Expression::Neutral, 0, false);
        }
      } else if (sPomoPhase == PomoPhase::Running) {
        if (ev.type == RobotEventType::TouchBodyTap) {
          sPomoPhase = PomoPhase::Paused;
          queueAudio(out, AudioCmdType::ToneWheelTick);
        }
      } else if (sPomoPhase == PomoPhase::Paused) {
        if (ev.type == RobotEventType::TouchBodyTap) {
          sPomoLastTickMs = nowMs;
          sPomoPhase = PomoPhase::Running;
          queueAudio(out, AudioCmdType::ToneConfirm);
        } else if (ev.type == RobotEventType::TouchHeadTap) {
          exitGame(out, Expression::Neutral, 0, false);
        }
      }
      break;

    case GameScreen::PickTwo:
      if (ev.type == RobotEventType::TouchHeadTap && !sPickVis.confirming && canTapExit) {
        exitGame(out, Expression::Neutral, 0, false);
      } else if (ev.type == RobotEventType::ArmPullConfirm && !sPickVis.confirming) {
        markArmGuideIfReal();
        sPickVis.confirming = true;
        sPickVis.confirmedSide = (ev.value > 0.5f) ? 1 : 0;
        sPickVis.confirmProgressPct = 0;
        sPickConfirmStartMs = nowMs;
        queueAudio(out, AudioCmdType::ToneConfirm);
        out.vibMs = 40;
      }
      break;

    default:
      break;
  }

  return out;
}

GameTickOutput gameUpdate(uint32_t nowMs, const ArmLiveState& arm, bool radarRawHigh) {
  GameTickOutput out;
  if (sScreen == GameScreen::Inactive) return out;

  // Hard-lock Menu and user-opened games: only auto-abandon bored PickTwo invites
  if (sScreen == GameScreen::PickTwo && sPickIsAuto && !sPickVis.confirming) {
    if (arm.anyPulling) sLastActivityMs = nowMs;
    if (!radarRawHigh) {
      if (sRadarLostStartMs == 0) sRadarLostStartMs = nowMs;
    } else {
      sRadarLostStartMs = 0;
    }
    const bool radarLost = (sRadarLostStartMs != 0 && (nowMs - sRadarLostStartMs >= PICK_AUTO_RADAR_MS));
    const bool idleExp = (nowMs - sLastActivityMs >= PICK_AUTO_IDLE_MS);
    if (radarLost || idleExp) {
      if (random(0, 2) == 0) exitGame(out, Expression::Sad, 4000, true);
      else exitGame(out, Expression::Angry, 3500, true, 140);
      return out;
    }
  }

  switch (sScreen) {
    case GameScreen::SlotMachine: {
      if (sSlotPhase == SlotPhase::Spinning) {
        const uint32_t e = nowMs - sSlotStartMs;
        if ((sSlotLockMask & 0x01) == 0 && e >= SLOT_STOP_0_MS) {
          sSlotLockMask |= 0x01;
          queueAudio(out, AudioCmdType::ToneSlotStop);
          out.haptic = HapticPattern::Tick;
        }
        if ((sSlotLockMask & 0x02) == 0 && e >= SLOT_STOP_1_MS) {
          sSlotLockMask |= 0x02;
          queueAudio(out, AudioCmdType::ToneSlotStop);
          out.haptic = HapticPattern::Tick;
        }
        if ((sSlotLockMask & 0x04) == 0 && e >= sSlotStop2Ms) {
          sSlotLockMask |= 0x04;
          sSlotDisplay[0] = sSlotTarget[0];
          sSlotDisplay[1] = sSlotTarget[1];
          sSlotDisplay[2] = sSlotTarget[2];
          sSlotPhase = SlotPhase::Result;
          sSlotResultMs = nowMs;
          if (sSlotTarget[0] == sSlotTarget[1] && sSlotTarget[1] == sSlotTarget[2]) {
            sSlotJackpot = true;
            queueAudio(out, AudioCmdType::ToneJackpot);
            out.requestServoCelebrate = true;
            out.haptic = HapticPattern::Fanfare;
          } else if (sSlotTarget[0] == sSlotTarget[1] || sSlotTarget[1] == sSlotTarget[2] || sSlotTarget[0] == sSlotTarget[2]) {
            sSlotNearMiss = true;
            queueAudio(out, AudioCmdType::ToneNearMiss);
            out.haptic = HapticPattern::Shiver;
            out.gameGesture = GameGesture::LeanSigh;
          } else {
            queueAudio(out, AudioCmdType::ToneSlotStop);
            out.haptic = HapticPattern::Tick;
          }
        }
      } else if (sSlotPhase == SlotPhase::Result && (nowMs - sSlotResultMs >= SLOT_RESULT_HOLD_MS)) {
        if (sSlotJackpot) {
          exitGame(out, Expression::Excited, 3800, true, 0);
          out.haptic = HapticPattern::Fanfare;
        } else {
          const bool needArmReentry = sSlotNearMiss;
          sSlotDisplay[0] = sSlotTarget[0];
          sSlotDisplay[1] = sSlotTarget[1];
          sSlotDisplay[2] = sSlotTarget[2];
          sSlotPhase = SlotPhase::Idle;
          sSlotLockMask = 0;
          sSlotNearMiss = false;
          sSlotJackpot = false;
          sLastActivityMs = nowMs;
          if (needArmReentry) {
            out.requestServoArms = true;
            out.requestServoRaise = false;  // Arms already at 89% after LeanSigh
          }
        }
      }
      break;
    }

    case GameScreen::Echo: {
      const uint32_t e = nowMs - sEchoPhaseStartMs;
      if (sEchoPhase == EchoPhase::WatchIntro && e >= ECHO_INTRO_MS) {
        sEchoPhase = EchoPhase::WatchCue;
        sEchoPhaseStartMs = nowMs;
        const bool isRight = (sEchoSeq[sEchoCueIdx] == 1);
        out.requestServoEchoCue = true;
        out.echoCueRight = isRight;
        queueAudio(out, isRight ? AudioCmdType::ToneEchoRight : AudioCmdType::ToneEchoLeft);
        out.haptic = HapticPattern::Tick;
      } else if (sEchoPhase == EchoPhase::WatchCue && e >= ECHO_CUE_MS) {
        sEchoPhase = EchoPhase::WatchGap;
        sEchoPhaseStartMs = nowMs;
      } else if (sEchoPhase == EchoPhase::WatchGap && e >= ECHO_GAP_MS) {
        ++sEchoCueIdx;
        if (sEchoCueIdx < sEchoLevel) {
          sEchoPhase = EchoPhase::WatchCue;
          sEchoPhaseStartMs = nowMs;
          const bool isRight = (sEchoSeq[sEchoCueIdx] == 1);
          out.requestServoEchoCue = true;
          out.echoCueRight = isRight;
          queueAudio(out, isRight ? AudioCmdType::ToneEchoRight : AudioCmdType::ToneEchoLeft);
          out.haptic = HapticPattern::Tick;
        } else {
          sEchoInputIdx = 0;
          sEchoPhase = EchoPhase::Copy;
          sEchoPhaseStartMs = nowMs;
          sLastActivityMs = nowMs;
          firstTimeGuideResetIdle(nowMs);
          out.requestServoArms = true;
          out.requestServoRaise = false;  // Already at 89% ready pose; detach immediately
          Serial.printf("[ECHO] COPY! lvl=%u/%u\n", sEchoLevel, ECHO_MAX_LEVEL);
        }
      } else if (sEchoPhase == EchoPhase::RoundClear && e >= ECHO_ROUND_CLEAR_MS) {
        ++sEchoLevel;
        sEchoCueIdx = 0;
        sEchoInputIdx = 0;
        sEchoPhase = EchoPhase::WatchIntro;
        sEchoPhaseStartMs = nowMs;
      } else if ((sEchoPhase == EchoPhase::Win || sEchoPhase == EchoPhase::Miss) && e >= ECHO_RESULT_HOLD_MS) {
        sEchoLastWon = (sEchoPhase == EchoPhase::Win);
        sEchoPhase = EchoPhase::AskRetry;
        sEchoPhaseStartMs = nowMs;
        sLastActivityMs = nowMs;
        out.requestServoArms = true;
        out.requestServoRaise = false;  // Arms already at 89% after HipWiggle / HeadShake
      } else if (sEchoPhase == EchoPhase::AskRetry && e >= ECHO_RETRY_TIMEOUT_MS) {
        exitGame(out, Expression::Neutral, 0, false);
      }
      break;
    }

    case GameScreen::Pomodoro: {
      if (sPomoPhase == PomoPhase::Running) {
        const uint32_t dt = nowMs - sPomoLastTickMs;
        sPomoLastTickMs = nowMs;
        if (dt >= sPomoRemainingMs) {
          sPomoRemainingMs = 0;
          sPomoPhaseStartMs = nowMs;
          sPomoPhase = PomoPhase::Celebrate;
          queueAudio(out, AudioCmdType::ToneLumos);
          out.requestServoCelebrate = true;
          out.haptic = HapticPattern::Fanfare;
        } else {
          sPomoRemainingMs -= dt;
        }
      } else if (sPomoPhase == PomoPhase::Celebrate && (nowMs - sPomoPhaseStartMs >= POMO_CELEB_MS)) {
        exitGame(out, Expression::Happy, 3000, true, 45);
      }
      break;
    }

    case GameScreen::PickTwo: {
      if (sPickVis.confirming) {
        const uint32_t elapsed = nowMs - sPickConfirmStartMs;
        sPickVis.confirmProgressPct = static_cast<uint8_t>(min<uint32_t>(100U, (elapsed * 100U) / PICK_CONFIRM_MS));
        if (elapsed >= PICK_CONFIRM_MS) {
          sPickVis.confirming = false;
          resolvePickChoice(sPickVis.confirmedSide == 1, nowMs, out);
        }
      }
      break;
    }

    default:
      break;
  }

  return out;
}

void gameDraw(lgfx::LGFX_Sprite& spr, uint32_t nowMs, const ArmLiveState& arm) {
  sEchoArmStalled = arm.stalled;
  if (arm.stalled && sScreen != GameScreen::Inactive) {
    drawArmStallScreen(spr);
    return;
  }
  bool waitingForArmInput = false;
  switch (sScreen) {
    case GameScreen::RadialMenu:
      drawPizzaMenuScreen(spr, nowMs, arm);
      waitingForArmInput = true;
      break;
    case GameScreen::SlotMachine:
      drawSlotScreen(spr, nowMs, arm);
      waitingForArmInput = (sSlotPhase == SlotPhase::Idle);
      break;
    case GameScreen::PickTwo:
      drawPickTwoScreen(spr, nowMs, arm);
      waitingForArmInput = !sPickVis.confirming;
      break;
    case GameScreen::Echo:
      drawEchoScreen(spr, nowMs, arm);
      waitingForArmInput = (sEchoPhase == EchoPhase::Copy);
      break;
    case GameScreen::Pomodoro:
      drawPomodoroScreen(spr, nowMs);
      waitingForArmInput = (sPomoPhase == PomoPhase::Setup);
      break;
    default:
      break;
  }
  if (firstTimeGuideShouldShow(sScreen, waitingForArmInput, nowMs, arm)) {
    firstTimeGuideDrawOverlay(spr, sScreen, nowMs);
  }
}

GameLedState gameGetLedState() {
  GameLedState st;
  st.active = (sScreen != GameScreen::Inactive);
  st.screen = sScreen;
  st.radialIdx = sRadialIdx;
  st.slotLockMask = sSlotLockMask;
  st.jackpotFlash = sSlotJackpot;
  st.nearMissFlash = sSlotNearMiss && !sSlotJackpot &&
                     ((sSlotPhase == SlotPhase::Spinning && sSlotLockMask == 0x03) ||
                      sSlotPhase == SlotPhase::Result);
  st.armStalled = sEchoArmStalled;
  if (sScreen == GameScreen::Echo) {
    st.echoLitSide = (sEchoPhase == EchoPhase::WatchCue && sEchoCueIdx < ECHO_MAX_LEVEL)
                         ? static_cast<int8_t>(sEchoSeq[sEchoCueIdx])
                         : -1;
    st.echoWinFlash = (sEchoPhase == EchoPhase::Win);
    st.echoMissFlash = (sEchoPhase == EchoPhase::Miss);
  }
  st.timerPaused = (sPomoPhase == PomoPhase::Paused);
  if (sPomoPhase == PomoPhase::Setup) {
    st.timerFrac = static_cast<float>(sPomoMinutes) / 60.0f;
  } else if (sPomoTotalMs > 0) {
    st.timerFrac = static_cast<float>(sPomoRemainingMs) / static_cast<float>(sPomoTotalMs);
  }
  st.pickVis = sPickVis;
  return st;
}

GameTickOutput gameSimRotate(uint32_t nowMs) {
  ArmLiveState dummy;
  RobotEvent ev;
  ev.type = RobotEventType::TouchBodyTap;
  ev.value = 0.0f;
  sScreenEnterMs = nowMs - MENU_GUARD_MS - 10;
  sLastRadialStepMs = nowMs - MENU_STEP_CD_MS - 10;
  return gameHandleEvent(ev, nowMs, dummy);
}

GameTickOutput gameSimPull(uint32_t nowMs, bool isRight) {
  ArmLiveState dummy;
  dummy.lastPullVMax = 4.0f;
  RobotEvent ev;
  ev.type = RobotEventType::ArmPullConfirm;
  ev.value = isRight ? 1.0f : 0.0f;
  sScreenEnterMs = nowMs - MENU_GUARD_MS - 10;
  sLastRadialStepMs = nowMs - MENU_STEP_CD_MS - 10;
  sSimulatingSerial = true;
  const GameTickOutput out = gameHandleEvent(ev, nowMs, dummy);
  sSimulatingSerial = false;
  return out;
}

}  // namespace lunox
