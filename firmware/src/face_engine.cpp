#include "face_engine.h"
#include <Arduino.h>
#include <LovyanGFX.hpp>
#include <math.h>
#include <string.h>
#include "audio_engine.h"
#include "game_engine.h"
#include "hw_bus.h"
#include "net_ota.h"
#include "pins.h"

namespace lunox {
namespace {

class LGFX_LuNox : public lgfx::LGFX_Device {
  lgfx::Panel_GC9A01 panel_;
  lgfx::Bus_SPI bus_;

 public:
  LGFX_LuNox() {
    {
      auto cfg = bus_.config();
      cfg.spi_host = VSPI_HOST;
      cfg.spi_mode = 0;
      cfg.freq_write = 27000000;  // 27 MHz smooth FPS (no-DMA VSPI)
      cfg.freq_read = 16000000;
      cfg.spi_3wire = true;
      cfg.use_lock = true;
      cfg.dma_channel = 0;  // Synchronous FIFO write: zero DMA contention with I2S Core 0
      cfg.pin_sclk = PIN_TFT_SCL;
      cfg.pin_mosi = PIN_TFT_SDA;
      cfg.pin_miso = -1;
      cfg.pin_dc = PIN_TFT_DC;
      bus_.config(cfg);
      panel_.setBus(&bus_);
    }
    {
      auto cfg = panel_.config();
      cfg.pin_cs = PIN_TFT_CS;
      cfg.pin_rst = -1;
      cfg.pin_busy = -1;
      cfg.panel_width = 240;
      cfg.panel_height = 240;
      cfg.offset_x = 0;
      cfg.offset_y = 0;
      cfg.offset_rotation = 0;
      cfg.dummy_read_pixel = 8;
      cfg.dummy_read_bits = 1;
      cfg.readable = false;
      cfg.invert = true;
      cfg.rgb_order = false;
      cfg.dlen_16bit = false;
      cfg.bus_shared = false;
      panel_.config(cfg);
    }
    setPanel(&panel_);
  }
};

constexpr int16_t FULL_W = 240;
constexpr int16_t FULL_H = 240;
constexpr int16_t SPRITE_W = 200;
constexpr int16_t SPRITE_H = 160;
constexpr int16_t SPRITE_X = (FULL_W - SPRITE_W) / 2;  // 20 (kept for existing anchors)
constexpr int16_t SPRITE_Y = (FULL_H - SPRITE_H) / 2;  // 40 (kept for existing anchors)

constexpr int16_t CLIP_X = 16;
constexpr int16_t CLIP_Y = 34;
constexpr int16_t CLIP_W = 208;
constexpr int16_t CLIP_H = 172;

constexpr int16_t FACE_CX = FULL_W / 2;   // 120 (centered on 240x240 display)
constexpr int16_t EYE_Y = FULL_H / 2;     // 120
constexpr int16_t EYE_SPACING = 48;       // Screen centers X=72 / 168 (Otto proportions)
constexpr int16_t CLOSED_STROKE = 12;     // Bold 12 px rounded stroke for ^ ^ / U U / > <
constexpr uint8_t HEART_N = 36;           // Divisible by 4 for exact top cleft & bottom tip symmetry

// RGB565 vibrant palette (maps cleanly onto 8-bit RGB332 sprite)
constexpr uint16_t COL_WHITE      = 0xFFFF;
constexpr uint16_t COL_BLACK      = 0x0000;
constexpr uint16_t COL_PINK       = 0xF995;
constexpr uint16_t COL_RED        = 0xF800;
constexpr uint16_t COL_BLUSH      = 0xFC98;
constexpr uint16_t COL_GOLD       = 0xFFE0;
constexpr uint16_t COL_ORANGE     = 0xFD20;
constexpr uint16_t COL_CYAN       = 0x07FF;
constexpr uint16_t COL_TEAR       = 0x56DF;
constexpr uint16_t COL_PURPLE     = 0xB3DF;
constexpr uint16_t COL_DIM_BAR    = 0x2104;
constexpr uint16_t COL_GREEN      = 0x07E0;
constexpr uint16_t COL_RING       = 0x67FF;

struct EyeTarget {
  float w;
  float h;
  float r;
  float topLid;    // 0..1 fraction covered by upper eyelid
  float topSlope;  // upper-lid slant in degrees (+ = angry inner down, - = sad outer down)
  float botArc;    // 0..1 upward black crescent carve for thick smiling eyes
  float offY;      // vertical offset from EYE_Y
  float open;      // 1 = open rounded eye, 0 = closed thick stroke
  float bend;      // closed arc curve: negative = ^ ^, positive = U U
  float kink;      // closed inward chevron half-height (> <)
  float heart;     // >= 0.5 draws full plump heart-shaped eye
  float hole;      // > 0.05 carves black pupil opening
};

struct EyeState {
  float w = 76.0f;
  float h = 76.0f;
  float r = 38.0f;
  float topLid = 0.0f;
  float topSlope = 0.0f;
  float botArc = 0.0f;
  float offY = 0.0f;
  float open = 1.0f;
  float bend = 0.0f;
  float kink = 0.0f;
  float heart = 0.0f;
  float hole = 0.0f;
};

enum class ParticleKind : uint8_t {
  None = 0,
  Tear,
  Sweat,
  LaserBolt,
  Zzz
};

struct Particle {
  ParticleKind kind = ParticleKind::None;
  float x = 0.0f;
  float y = 0.0f;
  float vx = 0.0f;
  float vy = 0.0f;
  float size = 6.0f;
  uint32_t bornMs = 0;
  uint32_t lifeMs = 1000;
  bool active = false;
};

constexpr uint8_t MAX_PARTICLES = 16;

LGFX_LuNox sTft;
LGFX_Sprite sSprite(&sTft);
bool sSpriteReady = false;
bool sDisplayAsleep = false;
bool sWasFullScreen = false;
char sLastQrText[64] = "";
bool sQrDrawn = false;
uint8_t sRotation = 2;

Expression sExpr = Expression::Neutral;
SystemOverlay sOverlay = SystemOverlay::None;
uint32_t sOverlayStartMs = 0;
uint32_t sExprStartMs = 0;
bool sTransActive = false;
bool sTransUsePop = false;
uint32_t sTransDurMs = 220;
uint32_t sLastFrameMs = 0;
uint32_t sLastSpawnMs = 0;
uint8_t sLaserShotIdx = 0;

EyeState sEyeL;
EyeState sEyeR;
EyeState sStartEyeL;
EyeState sStartEyeR;

float sHeartUnitX[HEART_N];
float sHeartUnitY[HEART_N];
float sEllipseUnitX[HEART_N];
float sEllipseUnitY[HEART_N];
bool sHeartTableReady = false;

bool sBlinking = false;
uint32_t sBlinkStartMs = 0;
uint32_t sNextBlinkMs = 0;

float sGazeX = 0.0f;
float sGazeY = 0.0f;
float sTargetGazeX = 0.0f;
float sTargetGazeY = 0.0f;
uint32_t sNextGazeMs = 0;

Particle sParticles[MAX_PARTICLES];

uint32_t sFpsWindowMs = 0;
uint16_t sFpsCount = 0;
float sMeasuredFps = 0.0f;

void clearParticles() {
  for (uint8_t i = 0; i < MAX_PARTICLES; ++i) {
    sParticles[i].active = false;
  }
}

void spawnParticle(ParticleKind kind,
                   float x, float y,
                   float vx, float vy,
                   float size,
                   uint32_t nowMs,
                   uint32_t lifeMs) {
  for (uint8_t i = 0; i < MAX_PARTICLES; ++i) {
    if (!sParticles[i].active) {
      Particle& p = sParticles[i];
      p.kind = kind;
      p.x = x;
      p.y = y;
      p.vx = vx;
      p.vy = vy;
      p.size = size;
      p.bornMs = nowMs;
      p.lifeMs = lifeMs;
      p.active = true;
      return;
    }
  }
}

// Precision-safe periodic helpers (avoid float drift after ~3 days uptime)
float waveSin(uint32_t nowMs, double radPerMs, double phaseRad = 0.0) {
  const double a = fmod(static_cast<double>(nowMs) * radPerMs + phaseRad, 2.0 * PI);
  return sinf(static_cast<float>(a));
}

float waveCos(uint32_t nowMs, double radPerMs, double phaseRad = 0.0) {
  const double a = fmod(static_cast<double>(nowMs) * radPerMs + phaseRad, 2.0 * PI);
  return cosf(static_cast<float>(a));
}

float cycle01(uint32_t nowMs, double cyclesPerMs) {
  return static_cast<float>(fmod(static_cast<double>(nowMs) * cyclesPerMs, 1.0));
}

void getTargets(Expression expr, EyeTarget& left, EyeTarget& right) {
  // Default plump round white eye (76x76 centered at 72/168, monochrome style)
  left  = {76.0f, 76.0f, 38.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
  right = left;

  switch (expr) {
    case Expression::Neutral:
      break;
    case Expression::Happy:
      left  = {80.0f, 78.0f, 39.0f, 0.0f, 0.0f, 0.54f, -6.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
      right = left;
      break;
    case Expression::Love:
      left  = {80.0f, 76.0f, 38.0f, 0.0f, 0.0f, 0.0f, -2.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f};
      right = left;
      break;
    case Expression::Enjoying:
      left  = {64.0f, 64.0f, 26.0f, 0.0f, 0.0f, 0.0f, -4.0f, 0.0f, -14.0f, 0.0f, 0.0f, 0.0f};
      right = left;
      break;
    case Expression::Excited:
      left  = {78.0f, 80.0f, 39.0f, 0.0f, 0.0f, 0.0f, -4.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
      right = left;
      break;
    case Expression::Curious:
      // Asymmetric confused look: left tall & big, right smaller slanted down
      left  = {72.0f, 86.0f, 36.0f, 0.0f, 0.0f, 0.0f, -6.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
      right = {74.0f, 58.0f, 26.0f, 0.34f, -16.0f, 0.0f, 8.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
      break;
    case Expression::Shy:
      left  = {68.0f, 64.0f, 32.0f, 0.24f, -10.0f, 0.0f, 4.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
      right = left;
      break;
    case Expression::Surprised:
      left  = {64.0f, 96.0f, 32.0f, 0.0f, 0.0f, 0.0f, -6.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
      right = left;
      break;
    case Expression::Angry:
      // Verified Otto Angry lid angle (+26 deg, lid 0.42)
      left  = {82.0f, 72.0f, 26.0f, 0.42f, 26.0f, 0.0f, 6.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
      right = left;
      break;
    case Expression::Sad:
      // Verified Otto Sad lid angle (-16 deg, lid 0.30)
      left  = {70.0f, 70.0f, 35.0f, 0.30f, -16.0f, 0.0f, 12.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
      right = left;
      break;
    case Expression::Dizzy:
      left  = {74.0f, 74.0f, 37.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
      right = left;
      break;
    case Expression::Scared:
      left  = {74.0f, 92.0f, 37.0f, 0.0f, 0.0f, 0.0f, -4.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.58f};
      right = left;
      break;
    case Expression::LaserPew:
      left  = {74.0f, 56.0f, 20.0f, 0.28f, 18.0f, 0.20f, 2.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
      right = left;
      break;
    case Expression::Dance:
      left  = {60.0f, 60.0f, 26.0f, 0.0f, 0.0f, 0.0f, -4.0f, 0.0f, 0.0f, 18.0f, 0.0f, 0.0f};
      right = left;
      break;
    case Expression::Boring:
      left  = {76.0f, 76.0f, 38.0f, 0.52f, 0.0f, 0.0f, 4.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
      right = left;
      break;
    case Expression::Winking:
      left  = {78.0f, 80.0f, 39.0f, 0.0f, 0.0f, 0.0f, -2.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
      right = {64.0f, 64.0f, 26.0f, 0.0f, 0.0f, 0.0f, -6.0f, 0.0f, -12.0f, 0.0f, 0.0f, 0.0f};
      break;
    case Expression::Cool:
      left  = {80.0f, 50.0f, 12.0f, 0.0f, 0.0f, 0.0f, -2.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
      right = left;
      break;
    case Expression::Silly:
      left  = {82.0f, 82.0f, 41.0f, 0.0f, 0.0f, 0.0f, -2.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.34f};
      right = {56.0f, 56.0f, 24.0f, 0.0f, 0.0f, 0.0f, 2.0f, 0.0f, 0.0f, 16.0f, 0.0f, 0.0f};
      break;
    case Expression::Sleepy:
      left  = {70.0f, 66.0f, 33.0f, 0.56f, 0.0f, 0.0f, 8.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
      right = left;
      break;
    case Expression::Sleeping:
      left  = {68.0f, 64.0f, 26.0f, 0.0f, 0.0f, 0.0f, 6.0f, 0.0f, 10.0f, 0.0f, 0.0f, 0.0f};
      right = left;
      break;
    default:
      break;
  }
}

float lerpf(float a, float b, float t) {
  return a + (b - a) * t;
}

float smooth01(float t) {
  const float x = constrain(t, 0.0f, 1.0f);
  return x * x * (3.0f - 2.0f * x);
}

float pop01(float t, float overshoot = 1.7f) {
  const float x = constrain(t, 0.0f, 1.0f) - 1.0f;
  return 1.0f + x * x * ((overshoot + 1.0f) * x + overshoot);
}

void poseEye(EyeState& out, const EyeState& start, const EyeTarget& tgt, float amount, float heartAmount) {
  const bool openingToClosed =
      (start.open > 0.05f && tgt.open <= 0.05f &&
       (fabsf(tgt.bend) > 0.1f || fabsf(tgt.kink) > 0.1f));
  const bool closedToOpening =
      (start.open <= 0.05f && tgt.open > 0.05f &&
       (fabsf(start.bend) > 0.1f || fabsf(start.kink) > 0.1f));

  if (openingToClosed) {
    const float u1 = constrain(amount * 2.0f, 0.0f, 1.0f);
    const float u2 = constrain(amount * 2.0f - 1.0f, 0.0f, 1.0f);
    out.w        = max(12.0f, lerpf(start.w, tgt.w, u1));
    out.h        = max(static_cast<float>(CLOSED_STROKE), lerpf(start.h, tgt.h, u1));
    out.r        = max(2.0f, lerpf(start.r, tgt.r, u1));
    out.topLid   = constrain(lerpf(start.topLid, tgt.topLid, u1), 0.0f, 1.0f);
    out.topSlope = constrain(lerpf(start.topSlope, tgt.topSlope, u1), -45.0f, 45.0f);
    out.botArc   = constrain(lerpf(start.botArc, tgt.botArc, u1), 0.0f, 1.0f);
    out.offY     = lerpf(start.offY, tgt.offY, u1);
    out.open     = constrain(lerpf(start.open, 0.0f, u1), 0.0f, 1.0f);
    out.bend     = tgt.bend * u2;
    out.kink     = tgt.kink * u2;
    out.heart    = constrain(lerpf(start.heart, tgt.heart, u1), 0.0f, 1.0f);
    out.hole     = constrain(lerpf(start.hole, tgt.hole, u1), 0.0f, 0.90f);
    return;
  }

  if (closedToOpening) {
    const float u1 = constrain(amount * 2.0f, 0.0f, 1.0f);
    const float u2 = constrain(amount * 2.0f - 1.0f, 0.0f, 1.0f);
    out.w        = max(12.0f, lerpf(start.w, tgt.w, u2));
    out.h        = max(static_cast<float>(CLOSED_STROKE), lerpf(start.h, tgt.h, u2));
    out.r        = max(2.0f, lerpf(start.r, tgt.r, u2));
    out.topLid   = constrain(lerpf(start.topLid, tgt.topLid, u2), 0.0f, 1.0f);
    out.topSlope = constrain(lerpf(start.topSlope, tgt.topSlope, u2), -45.0f, 45.0f);
    out.botArc   = constrain(lerpf(start.botArc, tgt.botArc, u2), 0.0f, 1.0f);
    out.offY     = lerpf(start.offY, tgt.offY, u2);
    out.open     = constrain(tgt.open * u2, 0.0f, 1.0f);
    out.bend     = start.bend * (1.0f - u1);
    out.kink     = start.kink * (1.0f - u1);
    out.heart    = constrain(lerpf(start.heart, tgt.heart, u2), 0.0f, 1.0f);
    out.hole     = constrain(lerpf(start.hole, tgt.hole, u2), 0.0f, 0.90f);
    return;
  }

  out.w        = max(12.0f, lerpf(start.w, tgt.w, amount));
  out.h        = max(static_cast<float>(CLOSED_STROKE), lerpf(start.h, tgt.h, amount));
  out.r        = max(2.0f, lerpf(start.r, tgt.r, amount));
  out.topLid   = constrain(lerpf(start.topLid, tgt.topLid, amount), 0.0f, 1.0f);
  out.topSlope = constrain(lerpf(start.topSlope, tgt.topSlope, amount), -45.0f, 45.0f);
  out.botArc   = constrain(lerpf(start.botArc, tgt.botArc, amount), 0.0f, 1.0f);
  out.offY     = lerpf(start.offY, tgt.offY, amount);
  out.open     = constrain(lerpf(start.open, tgt.open, amount), 0.0f, 1.0f);
  out.bend     = lerpf(start.bend, tgt.bend, amount);
  out.kink     = lerpf(start.kink, tgt.kink, amount);
  out.heart    = constrain(lerpf(start.heart, tgt.heart, heartAmount), 0.0f, 1.0f);
  out.hole     = constrain(lerpf(start.hole, tgt.hole, amount), 0.0f, 0.90f);
}

void drawThickArc(int16_t cx, int16_t cy, int16_t rx, int16_t ry,
                  float startDeg, float endDeg, uint8_t thickness, uint16_t color) {
  constexpr int steps = 22;
  const float radStart = startDeg * static_cast<float>(PI) / 180.0f;
  const float radEnd = endDeg * static_cast<float>(PI) / 180.0f;
  const int16_t halfT = max<int16_t>(1, thickness / 2);
  for (int i = 0; i <= steps; ++i) {
    const float t = static_cast<float>(i) / static_cast<float>(steps);
    const float a = radStart + (radEnd - radStart) * t;
    const int16_t px = cx + static_cast<int16_t>(roundf(cosf(a) * rx));
    const int16_t py = cy + static_cast<int16_t>(roundf(sinf(a) * ry));
    sSprite.fillCircle(px, py, halfT, color);
  }
}

void initHeartTable() {
  if (sHeartTableReady) return;
  float rawX[HEART_N];
  float rawY[HEART_N];
  float minX = 1e9f, maxX = -1e9f;
  float minY = 1e9f, maxY = -1e9f;
  for (uint8_t i = 0; i < HEART_N; ++i) {
    const float t = 2.0f * static_cast<float>(PI) * static_cast<float>(i) / static_cast<float>(HEART_N);
    const float s = sinf(t);
    const float x = 16.0f * s * s * s;
    const float y = -(13.0f * cosf(t) - 5.0f * cosf(2.0f * t) - 2.0f * cosf(3.0f * t) - cosf(4.0f * t));
    rawX[i] = x;
    rawY[i] = y;
    if (x < minX) minX = x;
    if (x > maxX) maxX = x;
    if (y < minY) minY = y;
    if (y > maxY) maxY = y;
    sEllipseUnitX[i] = 0.5f * sinf(t);
    sEllipseUnitY[i] = -0.5f * cosf(t);
  }
  const float spanX = max(1e-3f, maxX - minX);
  const float spanY = max(1e-3f, maxY - minY);
  for (uint8_t i = 0; i < HEART_N; ++i) {
    sHeartUnitX[i] = (rawX[i] - minX) / spanX - 0.5f;
    sHeartUnitY[i] = (rawY[i] - minY) / spanY - 0.5f;
  }
  sHeartTableReady = true;
}

void drawHeartMorphEye(int16_t cx, int16_t cy, int16_t w, int16_t h, float amount, uint16_t col) {
  initHeartTable();
  const float a = constrain(amount, 0.0f, 1.0f);
  int16_t px[HEART_N];
  int16_t py[HEART_N];
  const float fw = static_cast<float>(w);
  const float fh = static_cast<float>(h);
  for (uint8_t i = 0; i < HEART_N; ++i) {
    px[i] = cx + static_cast<int16_t>(roundf((sEllipseUnitX[i] + (sHeartUnitX[i] - sEllipseUnitX[i]) * a) * fw));
    py[i] = cy + static_cast<int16_t>(roundf((sEllipseUnitY[i] + (sHeartUnitY[i] - sEllipseUnitY[i]) * a) * fh));
  }
  for (uint8_t i = 0; i < HEART_N; ++i) {
    const uint8_t n = (i + 1) % HEART_N;
    sSprite.fillTriangle(cx, cy, px[i], py[i], px[n], py[n], col);
  }
}

void drawStar(int16_t cx, int16_t cy, int16_t outerR, int16_t innerR, uint16_t color, float rotRad) {
  int16_t px[10], py[10];
  for (int i = 0; i < 10; ++i) {
    const float ang = rotRad + (i * static_cast<float>(PI) / 5.0f) - static_cast<float>(PI) * 0.5f;
    const float rad = (i % 2 == 0) ? outerR : innerR;
    px[i] = cx + static_cast<int16_t>(roundf(cosf(ang) * rad));
    py[i] = cy + static_cast<int16_t>(roundf(sinf(ang) * rad));
  }
  for (int i = 0; i < 10; ++i) {
    const int n = (i + 1) % 10;
    sSprite.fillTriangle(cx, cy, px[i], py[i], px[n], py[n], color);
  }
}

void drawSpiral(int16_t cx, int16_t cy, float radius, float phaseRad, uint16_t color) {
  constexpr int steps = 42;
  for (int i = 0; i < steps; ++i) {
    const float t = static_cast<float>(i) / static_cast<float>(steps);
    const float a = phaseRad + t * 4.5f * static_cast<float>(PI);
    const float r = 3.0f + t * radius;
    const int16_t px = cx + static_cast<int16_t>(roundf(cosf(a) * r));
    const int16_t py = cy + static_cast<int16_t>(roundf(sinf(a) * r));
    sSprite.fillCircle(px, py, (t > 0.5f) ? 3 : 2, color);
  }
}

void drawMangaAngerVein(int16_t cx, int16_t cy, int16_t s, uint16_t col) {
  // Bold 5 px 4-arc comic anger mark
  const int16_t off = (s * 4) / 5;
  const int16_t r = max<int16_t>(3, (s * 3) / 5);
  drawThickArc(cx - off, cy - off, r, r, 10.0f, 80.0f, 5, col);
  drawThickArc(cx + off, cy - off, r, r, 100.0f, 170.0f, 5, col);
  drawThickArc(cx - off, cy + off, r, r, 280.0f, 350.0f, 5, col);
  drawThickArc(cx + off, cy + off, r, r, 190.0f, 260.0f, 5, col);
}

void drawAnimeBlush(int16_t cx, int16_t cy, uint16_t col, uint32_t nowMs) {
  const float pulse = 0.88f + 0.12f * waveSin(nowMs, 0.008);
  const int16_t dx = static_cast<int16_t>(roundf(4.0f * pulse));
  const int16_t dy = static_cast<int16_t>(roundf(8.0f * pulse));
  for (int16_t i = -1; i <= 1; ++i) {
    const int16_t sx = cx + i * 12;
    for (int16_t o = -2; o <= 2; ++o) {
      sSprite.drawLine(sx - dx + o, cy + dy, sx + dx + o, cy - dy, col);
    }
  }
}

void drawBoldQuestionMark(int16_t cx, int16_t cy, int16_t s, uint16_t col) {
  // Bold rounded vector '?' matching eye stroke weight
  drawThickArc(cx, cy - s / 3, s / 2 + 2, s / 2, 190.0f, 420.0f, 6, col);
  sSprite.fillCircle(cx, cy + s / 3, 3, col);
  sSprite.fillCircle(cx, cy + s + 1, 4, col);
}

void drawBoldExclamation(int16_t cx, int16_t cy, int16_t s, uint16_t col) {
  sSprite.fillRoundRect(cx - 4, cy - s, 8, s + 4, 4, col);
  sSprite.fillCircle(cx, cy + 12, 4, col);
}

void drawBoldZ(int16_t cx, int16_t cy, int16_t s, uint16_t col) {
  for (int16_t o = -1; o <= 2; ++o) {
    sSprite.drawLine(cx - s, cy - s + o, cx + s, cy - s + o, col);
    sSprite.drawLine(cx + s, cy - s + o, cx - s, cy + s + o, col);
    sSprite.drawLine(cx - s, cy + s + o, cx + s, cy + s + o, col);
  }
}

void drawClosedStrokeEye(int16_t cx, int16_t cy, int16_t w, float bend, float kink,
                         bool isRight, uint16_t col) {
  constexpr int16_t rad = CLOSED_STROKE / 2;  // 6 -> 12 px bold rounded stroke
  const int16_t halfW = max<int16_t>(8, w / 2 - rad);
  if (fabsf(kink) > 1.0f) {
    const int16_t dir = isRight ? -1 : 1;
    const int16_t outerX = cx - dir * halfW;
    const int16_t innerX = cx + dir * halfW;
    const int16_t k = static_cast<int16_t>(roundf(kink));
    constexpr int steps = 8;
    for (int i = 0; i <= steps; ++i) {
      const float t = static_cast<float>(i) / static_cast<float>(steps);
      const int16_t px = outerX + static_cast<int16_t>(roundf((innerX - outerX) * t));
      const int16_t pyTop = (cy - k) + static_cast<int16_t>(roundf(k * t));
      const int16_t pyBot = (cy + k) - static_cast<int16_t>(roundf(k * t));
      sSprite.fillCircle(px, pyTop, rad, col);
      sSprite.fillCircle(px, pyBot, rad, col);
    }
  } else {
    constexpr int steps = 16;
    for (int i = 0; i <= steps; ++i) {
      const float u = (static_cast<float>(i) / static_cast<float>(steps)) * 2.0f - 1.0f;
      const int16_t px = cx + static_cast<int16_t>(roundf(halfW * u));
      const int16_t py = cy + static_cast<int16_t>(roundf(bend * (1.0f - u * u)));
      sSprite.fillCircle(px, py, rad, col);
    }
  }
}

void cutLid(int16_t cx, int16_t top, int16_t w, int16_t h, float lid, float deg, bool isRight) {
  const float s = tanf(deg * (static_cast<float>(PI) / 180.0f)) * (isRight ? -1.0f : 1.0f);
  const int16_t reach = w / 2 + 4;
  const int16_t y = top + static_cast<int16_t>(lroundf(lid * h));
  const int16_t yl = y - static_cast<int16_t>(lroundf(s * reach));
  const int16_t yr = y + static_cast<int16_t>(lroundf(s * reach));
  const int16_t up = min<int16_t>(top - 4, min<int16_t>(yl, yr));
  sSprite.fillTriangle(cx - reach, up, cx + reach, up, cx - reach, yl, COL_BLACK);
  sSprite.fillTriangle(cx + reach, up, cx + reach, yr, cx - reach, yl, COL_BLACK);
}

void drawSurpriseLines(int16_t lx, int16_t cy) {
  // Draw left burst high & outward so it clears both the left eye and '!' on the right
  const int16_t bx = lx - 38;
  const int16_t by = cy - 46;
  for (int k = -1; k <= 1; ++k) {
    const float a = (k * 34.0f - 32.0f) * static_cast<float>(PI) / 180.0f;
    const int16_t x1 = bx + static_cast<int16_t>(roundf(sinf(a) * 6.0f));
    const int16_t y1 = by - static_cast<int16_t>(roundf(cosf(a) * 6.0f));
    const int16_t x2 = bx + static_cast<int16_t>(roundf(sinf(a) * 16.0f));
    const int16_t y2 = by - static_cast<int16_t>(roundf(cosf(a) * 16.0f));
    for (int16_t o = -2; o <= 2; ++o) {
      sSprite.drawLine(x1 + o, y1, x2 + o, y2, COL_WHITE);
    }
  }
}

void drawGloomLines(int16_t cx, uint32_t nowMs) {
  for (int i = -1; i <= 1; ++i) {
    const int16_t x = cx + i * 16;
    const int16_t len = 14 + static_cast<int16_t>(roundf(4.0f * waveSin(nowMs, 0.012, static_cast<double>(i))));
    sSprite.fillRoundRect(x - 2, SPRITE_Y + 12, 5, len, 2, COL_WHITE);
  }
}

void drawCoolGlassesDecor(int16_t lx, int16_t rx, int16_t cy, int16_t w, int16_t h, uint32_t nowMs) {
  const int16_t topY = cy - h / 2 + 4;
  // Bold 7 px white bridge + angled outer temple stems (clamped inside CLIP_X..CLIP_X+CLIP_W)
  sSprite.fillRect(lx + w / 2 - 4, topY, (rx - w / 2) - (lx + w / 2) + 8, 7, COL_WHITE);
  for (int16_t o = 0; o < 6; ++o) {
    sSprite.drawLine(lx - w / 2 + 2, topY + o, lx - w / 2 - 10, topY - 9 + o, COL_WHITE);
    sSprite.drawLine(rx + w / 2 - 2, topY + o, rx + w / 2 + 10, topY - 9 + o, COL_WHITE);
  }
  // Smooth continuous diagonal reflection sweep clipped cleanly to each lens
  const float phase = cycle01(nowMs, 0.00050);
  const int16_t hh = h / 2;
  for (int side = 0; side < 2; ++side) {
    const float pStart = (side == 0) ? 0.12f : 0.18f;
    const float pEnd   = (side == 0) ? 0.36f : 0.42f;
    if (phase < pStart || phase > pEnd) continue;
    const float t = (phase - pStart) / (pEnd - pStart);
    const int16_t ecx = (side == 0) ? lx : rx;
    const int16_t x0 = ecx - w / 2;
    const int16_t y0 = cy - hh;
    const float span = static_cast<float>(w) + 48.0f;
    const int16_t bx = x0 - 24 + static_cast<int16_t>(roundf(span * t));
    sSprite.setClipRect(x0, y0, w, h);
    for (int16_t o = -3; o <= 3; ++o) {
      sSprite.drawLine(bx - 16 + o, cy + hh + 2, bx + 16 + o, cy - hh - 2, COL_BLACK);
    }
    for (int16_t o = -1; o <= 1; ++o) {
      sSprite.drawLine(bx - 4 + o, cy + hh + 2, bx + 28 + o, cy - hh - 2, COL_BLACK);
    }
    sSprite.clearClipRect();
  }
}

void drawPlumpEye(int16_t cx, int16_t cy, const EyeState& st, bool isRight, uint32_t nowMs) {
  // Cohesive monochrome-white parametric eye with 2-phase open->closed transitions
  int16_t w = static_cast<int16_t>(roundf(st.w));
  int16_t h = static_cast<int16_t>(roundf(CLOSED_STROKE + (st.h - CLOSED_STROKE) * constrain(st.open, 0.0f, 1.0f)));
  int16_t r = static_cast<int16_t>(roundf(st.r));
  int16_t y = cy + static_cast<int16_t>(roundf(st.offY));

  const bool exprUsesClosed = (sExpr == Expression::Enjoying || sExpr == Expression::Dance ||
                               sExpr == Expression::Sleeping ||
                               (sExpr == Expression::Winking && isRight) ||
                               (sExpr == Expression::Silly && isRight));

  if (st.open <= 0.05f && !sBlinking) {
    float bend = st.bend;
    float kink = st.kink;
    if (sExpr == Expression::Dance) {
      kink *= (1.0f + 0.18f * waveSin(nowMs, 0.015));
    }
    if (sExpr == Expression::Sleeping) {
      w = static_cast<int16_t>(roundf(w * (1.0f + 0.04f * waveSin(nowMs, 0.004))));
    }
    drawClosedStrokeEye(cx, y, w, bend, kink, isRight, COL_WHITE);
    return;
  }

  // Squash & stretch blink or subtle idle breathing
  if (sBlinking && !exprUsesClosed && sExpr != Expression::Happy) {
    y += static_cast<int16_t>(roundf(h * st.topLid * 0.5f));
    w += 6;
    h = 10;
    r = 5;
  } else if (sExpr == Expression::Neutral && !sBlinking) {
    const float breath = 1.0f + 0.015f * waveSin(nowMs, 0.0045);
    // Subtle 3D perspective scale when looking left/right
    const float persp = isRight ? (1.0f + 0.003f * sGazeX) : (1.0f - 0.003f * sGazeX);
    w = static_cast<int16_t>(roundf(w * breath * persp));
    h = static_cast<int16_t>(roundf(h * breath * persp));
  }

  // Lub-dub double heartbeat scaled by heart morph amount
  const float heartAmt = constrain(st.heart, 0.0f, 1.0f);
  if (sExpr == Expression::Love && !sBlinking && heartAmt > 0.02f) {
    const float bp = cycle01(nowMs, 0.0014);
    float rawBeat = 1.0f;
    if (bp < 0.16f) rawBeat = 1.0f + 0.10f * sinf(static_cast<float>(PI) * (bp / 0.16f));
    else if (bp >= 0.22f && bp < 0.36f) rawBeat = 1.0f + 0.06f * sinf(static_cast<float>(PI) * ((bp - 0.22f) / 0.14f));
    const float beat = 1.0f + (rawBeat - 1.0f) * heartAmt;
    w = static_cast<int16_t>(roundf(w * beat));
    h = static_cast<int16_t>(roundf(h * beat));
  }

  if (r > w / 2) r = w / 2;
  if (r > h / 2) r = h / 2;

  const int16_t x0 = cx - w / 2;
  const int16_t y0 = y - h / 2;
  if (heartAmt > 0.02f && !sBlinking) {
    drawHeartMorphEye(cx, y, w, h, heartAmt, COL_WHITE);
  } else {
    sSprite.fillRoundRect(x0, y0, w, h, r, COL_WHITE);
  }

  // Cohesive monochrome inner-eye details
  if (sExpr == Expression::Excited && !sBlinking) {
    const float rot = static_cast<float>(fmod(static_cast<double>(nowMs) * (isRight ? -0.0030 : 0.0030), 2.0 * PI));
    const float pulse = 1.0f + 0.10f * waveSin(nowMs, 0.014);
    drawStar(cx, y, static_cast<int16_t>(20 * pulse), static_cast<int16_t>(8 * pulse), COL_BLACK, rot);
    drawStar(cx, y, static_cast<int16_t>(9 * pulse), static_cast<int16_t>(4 * pulse), COL_WHITE, -rot);
  } else if (sExpr == Expression::Dizzy && !sBlinking) {
    const float phase = static_cast<float>(fmod(static_cast<double>(nowMs) * (isRight ? -0.012 : 0.012), 2.0 * PI));
    drawSpiral(cx, y, 22.0f, phase, COL_BLACK);
  } else if (st.hole > 0.05f && !sBlinking) {
    const int16_t pr = max<int16_t>(6, static_cast<int16_t>(roundf(min(w, h) * st.hole * 0.45f)));
    if (sExpr == Expression::Silly && !isRight) {
      const int16_t ox = static_cast<int16_t>(roundf(waveCos(nowMs, 0.009) * 11.0f));
      const int16_t oy = static_cast<int16_t>(roundf(waveSin(nowMs, 0.009) * 11.0f));
      sSprite.fillCircle(cx + ox, y + oy, pr, COL_BLACK);
      sSprite.fillCircle(cx + ox - 3, y + oy - 3, 3, COL_WHITE);
    } else {
      const int16_t jx = (sExpr == Expression::Scared) ? static_cast<int16_t>(random(-2, 3)) : 0;
      const int16_t jy = (sExpr == Expression::Scared) ? static_cast<int16_t>(random(-2, 3)) : 0;
      sSprite.fillCircle(cx + jx, y + jy, pr, COL_BLACK);
      sSprite.fillCircle(cx + jx - 4, y + jy - 4, 4, COL_WHITE);
    }
  }

  // Single angled upper-eyelid cut (preserves crisp Angry/Sad slant & decor above eye)
  if (!sBlinking && (st.topLid > 0.02f || fabsf(st.topSlope) > 0.5f)) {
    cutLid(cx, y0, w, h, st.topLid, st.topSlope, isRight);
  }

  // Bottom crescent carve for thick plump smiling eyes
  if (st.botArc > 0.04f && !sBlinking) {
    const int16_t rx = static_cast<int16_t>(w * 0.62f);
    const int16_t ry = static_cast<int16_t>(h * 0.60f * st.botArc);
    sSprite.fillEllipse(cx, y0 + h + 4, rx, ry + 6, COL_BLACK);
  }

  // LaserPew muzzle flash drawn AFTER botArc so the black crescent never erases it
  if (sExpr == Expression::LaserPew && !sBlinking) {
    const uint32_t e = nowMs - sExprStartMs;
    const bool shot = isRight ? ((e >= 1850 && e < 1990) || (e >= 2250 && e < 2390))
                              : ((e >= 350 && e < 490) || (e >= 750 && e < 890));
    if (shot) {
      const int16_t fy = y0 + h + 6;
      sSprite.fillCircle(cx, fy, 8, COL_WHITE);
      sSprite.fillCircle(cx, fy, 3, COL_BLACK);
    }
  }

  // No colored glint on Sad eyes (pure monochrome cohesion)
}

void spawnEffectsForExpr(uint32_t nowMs, int16_t lx, int16_t rx, int16_t gy) {
  switch (sExpr) {
    case Expression::Sad:
      if (nowMs - sLastSpawnMs >= 650) {
        sLastSpawnMs = nowMs;
        const float tx = (random(0, 2) == 0)
                             ? static_cast<float>(FACE_CX - EYE_SPACING - 30)
                             : static_cast<float>(FACE_CX + EYE_SPACING + 30);
        spawnParticle(ParticleKind::Tear, tx, EYE_Y + 54, 0.0f, 0.055f, 6.0f, nowMs, 450);
      }
      break;
    case Expression::Scared:
      if (nowMs - sLastSpawnMs >= 700) {
        sLastSpawnMs = nowMs;
        spawnParticle(ParticleKind::Sweat, FACE_CX + 92, 64, 0.0f, 0.036f, 6.0f, nowMs, 950);
      }
      break;
    case Expression::LaserPew: {
      // 4 crisp white diagonal shots fired from beneath eyes (matching muzzle flash & recoil)
      static constexpr uint32_t kShotMs[4] = {350, 750, 1850, 2250};
      const uint32_t elapsed = nowMs - sExprStartMs;
      if (sLaserShotIdx < 4 && elapsed >= kShotMs[sLaserShotIdx]) {
        const bool isRight = (sLaserShotIdx >= 2);
        const float sx = static_cast<float>(isRight ? rx : lx);
        const float sy = static_cast<float>(EYE_Y + gy + 42);
        const float vx = isRight ? 0.12f : -0.12f;
        spawnParticle(ParticleKind::LaserBolt, sx, sy, vx, 0.16f, 7.0f, nowMs, 360);
        ++sLaserShotIdx;
      }
      break;
    }
    case Expression::Sleeping:
      if (nowMs - sLastSpawnMs >= 700) {
        sLastSpawnMs = nowMs;
        spawnParticle(ParticleKind::Zzz, FACE_CX + 50, SPRITE_Y + 56, 0.014f, -0.018f, 5.0f, nowMs, 1650);
      }
      break;
    default:
      break;
  }
}

void updateAndDrawParticles(uint32_t nowMs, float dtMs) {
  for (uint8_t i = 0; i < MAX_PARTICLES; ++i) {
    Particle& p = sParticles[i];
    if (!p.active) continue;
    const uint32_t age = nowMs - p.bornMs;
    if (age >= p.lifeMs) {
      p.active = false;
      continue;
    }
    p.x += p.vx * dtMs;
    p.y += p.vy * dtMs;
    const int16_t ix = static_cast<int16_t>(roundf(p.x));
    const int16_t iy = static_cast<int16_t>(roundf(p.y));

    switch (p.kind) {
      case ParticleKind::Tear:
      case ParticleKind::Sweat:
        sSprite.fillCircle(ix, iy, static_cast<int16_t>(p.size), COL_WHITE);
        sSprite.fillTriangle(ix - static_cast<int16_t>(p.size) + 1, iy - 1,
                             ix + static_cast<int16_t>(p.size) - 1, iy - 1,
                             ix, iy - static_cast<int16_t>(p.size) * 2, COL_WHITE);
        break;
      case ParticleKind::LaserBolt: {
        const int16_t tx = ix - static_cast<int16_t>(p.vx * 90.0f);
        const int16_t ty = iy - static_cast<int16_t>(p.vy * 90.0f);
        for (int16_t o = -2; o <= 2; ++o) {
          sSprite.drawLine(ix, iy + o, tx, ty + o, COL_WHITE);
        }
        break;
      }
      case ParticleKind::Zzz: {
        const int16_t zSz = static_cast<int16_t>(roundf(p.size + (static_cast<float>(age) / static_cast<float>(p.lifeMs)) * 4.0f));
        drawBoldZ(ix, iy, zSz, COL_WHITE);
        break;
      }
      default:
        break;
    }
  }
}

void drawStaticDecor(uint32_t nowMs, int16_t lx, int16_t rx, int16_t gy) {
  switch (sExpr) {
    case Expression::Shy:
      drawAnimeBlush(lx - 4, EYE_Y + gy + 48, COL_WHITE, nowMs);
      drawAnimeBlush(rx + 4, EYE_Y + gy + 48, COL_WHITE, nowMs);
      break;
    case Expression::Angry: {
      const int16_t pulse = ((nowMs / 180) % 2 == 0) ? 12 : 10;
      drawMangaAngerVein(SPRITE_X + SPRITE_W - 24, SPRITE_Y + 22, pulse, COL_WHITE);
      break;
    }
    case Expression::Surprised:
      drawSurpriseLines(lx, EYE_Y + gy);
      drawBoldExclamation(SPRITE_X + SPRITE_W - 18, SPRITE_Y + 18 + (((nowMs / 120) % 2 == 0) ? -2 : 0), 13, COL_WHITE);
      break;
    case Expression::Scared:
      drawGloomLines(FACE_CX, nowMs);
      break;
    case Expression::Curious: {
      const int16_t bob = static_cast<int16_t>(roundf(waveSin(nowMs, 0.008) * 3.0f));
      drawBoldQuestionMark(SPRITE_X + SPRITE_W - 22, SPRITE_Y + 22 + bob, 13, COL_WHITE);
      break;
    }
    case Expression::Winking: {
      const int16_t sz = 9 + static_cast<int16_t>(roundf(3.0f * fabsf(waveSin(nowMs, 0.009))));
      const float rot = static_cast<float>(fmod(static_cast<double>(nowMs) * 0.004, 2.0 * PI));
      drawStar(FACE_CX + EYE_SPACING + 32, EYE_Y - 28, sz, max<int16_t>(3, sz / 3),
               COL_WHITE, rot);
      break;
    }
    default:
      break;
  }
}

float easeOutBack(float t) {
  const float x = constrain(t, 0.0f, 1.0f);
  constexpr float c1 = 1.70158f;
  constexpr float c3 = c1 + 1.0f;
  const float u = x - 1.0f;
  return 1.0f + c3 * u * u * u + c1 * u * u;
}

void drawWifiSymbol(int16_t cx, int16_t cy, int16_t r, uint8_t activeArcs, uint16_t col) {
  sSprite.fillCircle(cx, cy + r - 4, 5, (activeArcs >= 1) ? col : COL_DIM_BAR);
  for (uint8_t a = 1; a <= 3; ++a) {
    const int16_t ar = (r * a) / 3;
    const uint16_t c = (activeArcs >= a) ? col : COL_DIM_BAR;
    drawThickArc(cx, cy + r - 4, ar, ar, 225.0f, 315.0f, 5, c);
  }
}

void drawCheckmark(int16_t cx, int16_t cy, int16_t size, float prog, uint16_t col) {
  const float p = constrain(prog, 0.0f, 1.0f);
  const int16_t x0 = cx - size;
  const int16_t y0 = cy + 2;
  const int16_t x1 = cx - size / 4;
  const int16_t y1 = cy + (size * 3) / 4;
  const int16_t x2 = cx + size + 2;
  const int16_t y2 = cy - (size * 2) / 3;

  const float seg1 = constrain(p / 0.42f, 0.0f, 1.0f);
  const int16_t m1x = x0 + static_cast<int16_t>(roundf((x1 - x0) * seg1));
  const int16_t m1y = y0 + static_cast<int16_t>(roundf((y1 - y0) * seg1));
  for (int16_t o = -2; o <= 2; ++o) {
    sSprite.drawLine(x0, y0 + o, m1x, m1y + o, col);
    sSprite.drawLine(x0 + o, y0, m1x + o, m1y, col);
  }
  if (p > 0.42f) {
    const float seg2 = constrain((p - 0.42f) / 0.58f, 0.0f, 1.0f);
    const int16_t m2x = x1 + static_cast<int16_t>(roundf((x2 - x1) * seg2));
    const int16_t m2y = y1 + static_cast<int16_t>(roundf((y2 - y1) * seg2));
    for (int16_t o = -2; o <= 2; ++o) {
      sSprite.drawLine(x1, y1 + o, m2x, m2y + o, col);
      sSprite.drawLine(x1 + o, y1, m2x + o, m2y, col);
    }
  }
}

void drawCrossX(int16_t cx, int16_t cy, int16_t s, uint16_t col) {
  for (int16_t o = -3; o <= 3; ++o) {
    sSprite.drawLine(cx - s + o, cy - s, cx + s + o, cy + s, col);
    sSprite.drawLine(cx - s + o, cy + s, cx + s + o, cy - s, col);
  }
}

void drawQrScreen(const char* title,
                  uint16_t titleCol,
                  const char* qrPayload,
                  const char* footer1,
                  uint16_t footer1Col,
                  const char* footer2) {
  if (sQrDrawn && strcmp(sLastQrText, qrPayload) == 0) return;
  strncpy(sLastQrText, qrPayload, sizeof(sLastQrText) - 1);
  sLastQrText[sizeof(sLastQrText) - 1] = '\0';
  sQrDrawn = true;

  sSprite.fillSprite(COL_BLACK);
  sSprite.setTextDatum(MC_DATUM);
  sSprite.setTextColor(titleCol, COL_BLACK);
  sSprite.setTextSize(2);
  sSprite.drawString(title, FACE_CX, 26);

  // Full white rounded frame (48,44)..(192,188) max corner r=104.7 px < 114 px bezel
  // QR drawn with margin=false fills 125-126 px inside the 144 px white frame (~9 px border)
  sSprite.fillRoundRect(48, 44, 144, 144, 8, COL_WHITE);
  sSprite.qrcode(qrPayload, 56, 52, 128, 1, false);

  sSprite.setTextColor(footer1Col, COL_BLACK);
  sSprite.setTextSize((strlen(footer1) <= 11) ? 2 : 1);
  sSprite.drawString(footer1, FACE_CX, 200);
  if (footer2 != nullptr && footer2[0] != '\0') {
    sSprite.setTextColor(0x94B2, COL_BLACK);
    sSprite.setTextSize(1);
    sSprite.drawString(footer2, FACE_CX, 216);
  }
  sSprite.pushSprite(0, 0);
  sWasFullScreen = true;
}

void drawSystemOverlay(uint32_t nowMs) {
  const uint32_t e = nowMs - sOverlayStartMs;
  if (sOverlay == SystemOverlay::WifiPortal) {
    const uint8_t clients = netGetApClientCount();
    if (clients == 0) {
      drawQrScreen("WI-FI", COL_CYAN, "WIFI:T:nopass;S:LuNox-Setup;;",
                   "LuNox-Setup", COL_WHITE, "SW1: OFFLINE");
      return;
    }
    if (netHasPortalPageOpened()) {
      sQrDrawn = false;
      sLastQrText[0] = '\0';
      if (sWasFullScreen) {
        sTft.fillScreen(COL_BLACK);
        sWasFullScreen = false;
      }
      sSprite.fillSprite(COL_BLACK);
      sSprite.setTextDatum(MC_DATUM);
      const uint8_t arcs = static_cast<uint8_t>(1 + ((e / 320) % 3));
      drawWifiSymbol(FACE_CX, SPRITE_Y + 38, 30, arcs, COL_CYAN);
      sSprite.setTextColor(COL_WHITE, COL_BLACK);
      sSprite.setTextSize(2);
      sSprite.drawString("SETTING UP", FACE_CX, SPRITE_Y + 102);
      sSprite.setTextColor(COL_CYAN, COL_BLACK);
      sSprite.setTextSize(1);
      sSprite.drawString("ON YOUR PHONE", FACE_CX, SPRITE_Y + 128);
      sTft.setClipRect(SPRITE_X, SPRITE_Y, SPRITE_W, SPRITE_H);
      sSprite.pushSprite(0, 0);
      sTft.clearClipRect();
      return;
    }
    const uint32_t joinedMs = netGetPortalClientJoinedMs();
    if (joinedMs != 0 && (nowMs - joinedMs < 3500)) {
      sQrDrawn = false;
      sLastQrText[0] = '\0';
      if (sWasFullScreen) {
        sTft.fillScreen(COL_BLACK);
        sWasFullScreen = false;
      }
      sSprite.fillSprite(COL_BLACK);
      sSprite.setTextDatum(MC_DATUM);
      const uint8_t arcs = static_cast<uint8_t>(1 + ((e / 260) % 3));
      drawWifiSymbol(FACE_CX, SPRITE_Y + 42, 30, arcs, COL_GREEN);
      sSprite.setTextColor(COL_WHITE, COL_BLACK);
      sSprite.setTextSize(2);
      sSprite.drawString("OPENING...", FACE_CX, SPRITE_Y + 114);
      sTft.setClipRect(SPRITE_X, SPRITE_Y, SPRITE_W, SPRITE_H);
      sSprite.pushSprite(0, 0);
      sTft.clearClipRect();
      return;
    }
    drawQrScreen("OPEN WEB", COL_GREEN, "http://10.10.10.1",
                 "10.10.10.1", COL_CYAN, "SW1: OFFLINE");
    return;
  }
  if (sOverlay == SystemOverlay::WifiSettingsQr) {
    const char* url = netGetSettingsUrl();
    drawQrScreen("SETTINGS", COL_CYAN, url, url, COL_WHITE, "SW1: CLOSE");
    return;
  }

  if (sWasFullScreen) {
    sTft.fillScreen(COL_BLACK);
    sWasFullScreen = false;
  }

  sSprite.fillSprite(COL_BLACK);
  sSprite.setTextDatum(MC_DATUM);

  switch (sOverlay) {
    case SystemOverlay::BootLumos: {
      const float p = constrain(static_cast<float>(e) / 1500.0f, 0.0f, 1.0f);
      EyeState eye = {};
      eye.w = 76.0f;
      eye.r = 38.0f;
      eye.open = 1.0f;
      if (p < 0.55f) {
        const float k = p / 0.55f;
        eye.h = 8.0f + 68.0f * (1.0f - (1.0f - k) * (1.0f - k));
      } else if (p < 0.72f) {
        eye.w = 80.0f;
        eye.h = 10.0f;
        eye.r = 5.0f;
      } else {
        eye.h = 76.0f;
      }
      drawPlumpEye(FACE_CX - EYE_SPACING, EYE_Y, eye, false, nowMs);
      drawPlumpEye(FACE_CX + EYE_SPACING, EYE_Y, eye, true, nowMs);
      break;
    }
    case SystemOverlay::WifiConnecting: {
      const uint8_t arcs = static_cast<uint8_t>(1 + ((e / 220) % 3));
      drawWifiSymbol(FACE_CX, SPRITE_Y + 44, 34, arcs, COL_GOLD);
      sSprite.setTextColor(COL_WHITE, COL_BLACK);
      sSprite.setTextSize(2);
      const uint8_t dots = static_cast<uint8_t>((e / 300) % 4);
      char buf[16] = "CONNECT";
      for (uint8_t d = 0; d < dots; ++d) buf[7 + d] = '.';
      buf[7 + dots] = '\0';
      sSprite.drawString(buf, FACE_CX, SPRITE_Y + 118);
      break;
    }
    case SystemOverlay::WifiConnected: {
      const float p = constrain(static_cast<float>(e) / 340.0f, 0.0f, 1.0f);
      const float pop = easeOutBack(constrain(static_cast<float>(e) / 280.0f, 0.0f, 1.0f));
      const int16_t rad = static_cast<int16_t>(roundf(32.0f * pop));
      sSprite.fillCircle(FACE_CX, SPRITE_Y + 64, rad, COL_GREEN);
      drawCheckmark(FACE_CX, SPRITE_Y + 64, 18, p, COL_BLACK);
      sSprite.setTextColor(COL_WHITE, COL_BLACK);
      sSprite.setTextSize(2);
      sSprite.drawString("WIFI OK", FACE_CX, SPRITE_Y + 126);
      break;
    }
    case SystemOverlay::WifiFailed: {
      const float t = static_cast<float>(e) * 0.001f;
      const int16_t shake = static_cast<int16_t>(roundf(sinf(t * 28.0f) * expf(-t * 4.5f) * 9.0f));
      sSprite.fillCircle(FACE_CX + shake, SPRITE_Y + 64, 30, COL_RED);
      drawCrossX(FACE_CX + shake, SPRITE_Y + 64, 14, COL_WHITE);
      sSprite.setTextColor(COL_ORANGE, COL_BLACK);
      sSprite.setTextSize(2);
      sSprite.drawString("TRY AGAIN", FACE_CX, SPRITE_Y + 126);
      break;
    }
    default:
      break;
  }

  sTft.setClipRect(CLIP_X, CLIP_Y, CLIP_W, CLIP_H);
  sSprite.pushSprite(0, 0);
  sTft.clearClipRect();
}

void drawBodyHoldArc(uint8_t pct) {
  const float frac = constrain(static_cast<float>(pct) / 100.0f, 0.0f, 1.0f);
  if (frac <= 0.01f) return;
  drawThickArc(FACE_CX, EYE_Y, 110, 110, -90.0f, -90.0f + 360.0f * frac, 6, COL_CYAN);
  sSprite.setTextDatum(MC_DATUM);
  sSprite.setTextColor(COL_CYAN, COL_BLACK);
  sSprite.setTextSize(1);
  sSprite.drawString("MENU", FACE_CX, 206);
}

}  // namespace

void faceInit() {
  const bool initOk = sTft.init();
  sTft.wakeup();  // Recover panel if external 5V kept GC9A01 in SLPIN across ESP32 reset
  sTft.setRotation(sRotation);
  sTft.fillScreen(COL_BLACK);
  sSprite.setColorDepth(8);
  sSpriteReady = (sSprite.createSprite(FULL_W, FULL_H) != nullptr);
  if (!sSpriteReady) {
    Serial.println(F("[FACE] ERROR: khong du RAM tao sprite 240x240!"));
  }
  const uint32_t now = millis();
  initHeartTable();
  sStartEyeL = sEyeL;
  sStartEyeR = sEyeR;
  sExprStartMs = now;
  sNextBlinkMs = now + 2200;
  sNextGazeMs = now + 1500;
  sFpsWindowMs = now;
  // Draw an immediate first frame before servos attach
  if (sSpriteReady) {
    sSprite.fillSprite(COL_BLACK);
    drawPlumpEye(FACE_CX - EYE_SPACING, EYE_Y, sEyeL, false, now);
    drawPlumpEye(FACE_CX + EYE_SPACING, EYE_Y, sEyeR, true, now);
    sTft.setClipRect(CLIP_X, CLIP_Y, CLIP_W, CLIP_H);
    sSprite.pushSprite(0, 0);
    sTft.clearClipRect();
  }
  Serial.printf("[FACE] VSPI 27MHz (no-DMA) init=%s rot=%u sprite240=%s\n",
                initOk ? "OK" : "FAIL",
                sRotation,
                sSpriteReady ? "OK" : "FAIL");
}

void faceReinitAndRotate(uint8_t nextRot) {
  sRotation = nextRot % 4;
  sDisplayAsleep = false;
  sQrDrawn = false;
  sLastQrText[0] = '\0';
  sTft.wakeup();
  sTft.setRotation(sRotation);
  sTft.fillScreen(COL_BLACK);
  hwSetBacklight(true);
  sLastFrameMs = 0;  // Force immediate redraw
  sQrDrawn = false;
  sLastQrText[0] = '\0';
  Serial.printf("[FACE] Wake + Rotate=%u (%u deg)\n", sRotation, sRotation * 90);
}

void faceSetExpression(Expression expr, uint32_t nowMs) {
  if (sDisplayAsleep && expr != Expression::Sleeping) {
    faceWakeDisplay();
  }
  sStartEyeL = sEyeL;
  sStartEyeR = sEyeR;
  sTransActive = (expr != sExpr && expr != Expression::ArmMenu);
  sTransUsePop = (expr == Expression::Surprised || expr == Expression::Scared ||
                  expr == Expression::Love || expr == Expression::Excited);
  sTransDurMs = (expr == Expression::Love) ? 260 : (sTransUsePop ? 240 : 220);
  sExpr = expr;
  sExprStartMs = nowMs;
  sLastSpawnMs = nowMs - 600;
  sLaserShotIdx = 0;
  sBlinking = false;
  clearParticles();
}

void faceSetOverlay(SystemOverlay overlay, uint32_t nowMs) {
  if (sDisplayAsleep && overlay != SystemOverlay::None) {
    faceWakeDisplay();
  }
  sOverlay = overlay;
  sOverlayStartMs = nowMs;
  sQrDrawn = false;
  sLastQrText[0] = '\0';
}

void faceEnterNoxDisplaySleep() {
  if (sDisplayAsleep) return;
  sDisplayAsleep = true;
  sTft.fillScreen(COL_BLACK);
  sTft.sleep();
  hwSetBacklight(false);
}

void faceWakeDisplay() {
  if (!sDisplayAsleep) return;
  sDisplayAsleep = false;
  sQrDrawn = false;
  sLastQrText[0] = '\0';
  sTft.wakeup();
  sTft.fillScreen(COL_BLACK);
  hwSetBacklight(true);
}

void faceUpdate(uint32_t nowMs, const ArmLiveState& arm, uint8_t bodyHoldPct) {
  if (!sSpriteReady || sDisplayAsleep) return;
  if (nowMs - sLastFrameMs < 20) return;  // ~50 Hz cap
  const float dtMs = static_cast<float>(min<uint32_t>(60, nowMs - sLastFrameMs));
  sLastFrameMs = nowMs;

  if (sOverlay != SystemOverlay::None) {
    drawSystemOverlay(nowMs);
    return;
  }

  if (gameIsActive()) {
    gameDraw(sSprite, nowMs, arm);
    sSprite.pushSprite(0, 0);
    sWasFullScreen = true;
    ++sFpsCount;
    if (nowMs - sFpsWindowMs >= 1000) {
      sMeasuredFps = (sFpsCount * 1000.0f) / static_cast<float>(nowMs - sFpsWindowMs);
      sFpsCount = 0;
      sFpsWindowMs = nowMs;
    }
    return;
  }

  if (sWasFullScreen && bodyHoldPct == 0) {
    sTft.fillScreen(COL_BLACK);
    sWasFullScreen = false;
  }

  // Blink controller (includes double-blink micro-motion for Surprised & Shy)
  const uint32_t exprElapsed = nowMs - sExprStartMs;
  const bool inDoubleBlinkWindow =
      (sExpr == Expression::Surprised || sExpr == Expression::Shy) &&
      ((exprElapsed >= 1050 && exprElapsed < 1120) ||
       (exprElapsed >= 1240 && exprElapsed < 1310));
  if (inDoubleBlinkWindow) {
    sBlinking = true;
  } else if (sExpr == Expression::Neutral || sExpr == Expression::Curious ||
             sExpr == Expression::Boring || sExpr == Expression::Sleepy ||
             (sExpr == Expression::Shy && exprElapsed >= 1500)) {
    if (!sBlinking && static_cast<int32_t>(nowMs - sNextBlinkMs) >= 0) {
      sBlinking = true;
      sBlinkStartMs = nowMs;
    } else if (sBlinking && (nowMs - sBlinkStartMs >= 120)) {
      sBlinking = false;
      sNextBlinkMs = nowMs + 2400 + static_cast<uint32_t>(random(0, 2800));
    }
  } else {
    sBlinking = false;
  }

  // 2D Gaze controller (clamped inside R_safe <= 114 px circle)
  if (sExpr == Expression::Neutral || sExpr == Expression::Sleepy || sExpr == Expression::Boring) {
    if (static_cast<int32_t>(nowMs - sNextGazeMs) >= 0) {
      const int8_t gxChoices[] = {-12, -7, 0, 0, 7, 12};
      const int8_t gyChoices[] = {-4, 0, 0, 4};
      sTargetGazeX = static_cast<float>(gxChoices[random(0, 6)]);
      sTargetGazeY = static_cast<float>(gyChoices[random(0, 4)]);
      sNextGazeMs = (sExpr == Expression::Boring)
                        ? (nowMs + 2200 + static_cast<uint32_t>(random(0, 1400)))
                        : (nowMs + 1400 + static_cast<uint32_t>(random(0, 2000)));
    }
  } else if (sExpr == Expression::Shy) {
    sTargetGazeX = -12.0f;
    sTargetGazeY = 4.0f;
  } else if (sExpr == Expression::Curious) {
    sTargetGazeX = 10.0f;
    sTargetGazeY = -3.0f;
  } else if (sExpr == Expression::LaserPew) {
    sTargetGazeX = ((nowMs - sExprStartMs) < 1500) ? -10.0f : 10.0f;
    sTargetGazeY = 0.0f;
  } else {
    sTargetGazeX = 0.0f;
    sTargetGazeY = 0.0f;
  }
  sGazeX += (sTargetGazeX - sGazeX) * 0.18f;
  sGazeY += (sTargetGazeY - sGazeY) * 0.18f;

  // Smooth time-based morphing toward target eye shape (with optional pop overshoot)
  EyeTarget tgtL, tgtR;
  getTargets(sExpr, tgtL, tgtR);
  if (sTransActive) {
    const uint32_t dur = max<uint32_t>(1, sTransDurMs);
    const float u = constrain(static_cast<float>(nowMs - sExprStartMs) / static_cast<float>(dur), 0.0f, 1.0f);
    const float smoothAmt = smooth01(u);
    const float amt = sTransUsePop ? pop01(u, 1.7f) : smoothAmt;
    poseEye(sEyeL, sStartEyeL, tgtL, amt, smoothAmt);
    poseEye(sEyeR, sStartEyeR, tgtR, amt, smoothAmt);
    if (u >= 1.0f) {
      sTransActive = false;
    }
  } else {
    poseEye(sEyeL, sStartEyeL, tgtL, 1.0f, 1.0f);
    poseEye(sEyeR, sStartEyeR, tgtR, 1.0f, 1.0f);
  }

  // Subtle idle breathing / gravity-tilt gaze / playful sway per expression
  int16_t gx = static_cast<int16_t>(roundf(sGazeX));
  int16_t gy = static_cast<int16_t>(roundf(sGazeY)) +
               static_cast<int16_t>(roundf(waveSin(nowMs, 0.0045) * 2.0f));
  if (sExpr == Expression::Neutral || sExpr == Expression::Curious ||
      sExpr == Expression::Boring || sExpr == Expression::Sleepy) {
    gx = constrain(static_cast<int16_t>(gx + roundf(hwTiltGazeX() * 12.0f)), -12, 12);
    gy = constrain(static_cast<int16_t>(gy + roundf(hwTiltGazeY() * 8.0f)), -10, 10);
  }
  gx = constrain(gx, static_cast<int16_t>(-12), static_cast<int16_t>(12));
  int16_t swayL = 0;
  int16_t swayR = 0;
  if (sExpr == Expression::Angry) {
    gx += static_cast<int16_t>(roundf(waveSin(nowMs, 0.065) * 2.0f));
  } else if (sExpr == Expression::Dance) {
    if (audioGetTempoBpm() > 0) {
      const float pulse = audioGetBeatPulse(nowMs);
      gy -= static_cast<int16_t>(roundf(pulse * 8.0f));
      const int16_t tilt = static_cast<int16_t>(roundf(pulse * 4.0f));
      swayL = ((audioGetBeatCount() & 1u) == 0) ? -tilt : tilt;
      swayR = -swayL;
    } else {
      gy -= static_cast<int16_t>(roundf(fabsf(waveSin(nowMs, 0.014)) * 5.0f));
    }
  } else if (sExpr == Expression::Silly) {
    swayL = static_cast<int16_t>(roundf(waveSin(nowMs, 0.010) * 5.0f));
    swayR = -swayL;
  }

  const int16_t lx = FACE_CX - EYE_SPACING + gx;
  const int16_t rx = FACE_CX + EYE_SPACING + gx;

  sSprite.fillSprite(COL_BLACK);
  drawPlumpEye(lx, EYE_Y + gy + swayL, sEyeL, false, nowMs);
  drawPlumpEye(rx, EYE_Y + gy + swayR, sEyeR, true, nowMs);
  if (sExpr == Expression::Cool && !sBlinking) {
    drawCoolGlassesDecor(lx, rx, EYE_Y + gy + static_cast<int16_t>(roundf(sEyeL.offY)),
                         static_cast<int16_t>(roundf(sEyeL.w)),
                         static_cast<int16_t>(roundf(sEyeL.h)), nowMs);
  }
  // Draw decor AFTER eyes so cutLid() never erases icons above eyes
  drawStaticDecor(nowMs, lx, rx, gy);

  spawnEffectsForExpr(nowMs, lx, rx, gy);
  updateAndDrawParticles(nowMs, dtMs);
  if (bodyHoldPct > 0) {
    drawBodyHoldArc(bodyHoldPct);
    sSprite.pushSprite(0, 0);
    sWasFullScreen = true;
  } else {
    sTft.setClipRect(CLIP_X, CLIP_Y, CLIP_W, CLIP_H);
    sSprite.pushSprite(0, 0);
    sTft.clearClipRect();
  }

  ++sFpsCount;
  if (nowMs - sFpsWindowMs >= 1000) {
    sMeasuredFps = (sFpsCount * 1000.0f) / static_cast<float>(nowMs - sFpsWindowMs);
    sFpsCount = 0;
    sFpsWindowMs = nowMs;
  }
}

float faceGetFps() { return sMeasuredFps; }
float faceGetGazeX() { return sGazeX; }

}  // namespace lunox
