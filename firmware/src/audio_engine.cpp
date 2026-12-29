#include "audio_engine.h"
#include <Arduino.h>
#include <LittleFS.h>
#include <driver/i2s.h>
#include <atomic>
#include <math.h>
#include <string.h>
#include "hw_bus.h"
#include "melodies.h"
#include "pins.h"

namespace lunox {
namespace {

constexpr uint32_t SAMPLE_RATE_HZ = 16000;
constexpr i2s_port_t I2S_PORT = I2S_NUM_0;
constexpr size_t DMA_FRAME_CHUNK = 128;

constexpr int VOL_MIN_PCT  = 0;
constexpr int VOL_MAX_PCT  = 40;
constexpr int VOL_STEP_PCT = 5;

struct AudioCmd {
  AudioCmdType type;
  char path[32];
};

QueueHandle_t sAudioQueue = nullptr;
bool sFsReady = false;
bool sI2sReady = false;

std::atomic<bool> sAudioPlaying{false};
std::atomic<bool> sAbortPlayback{false};
std::atomic<uint8_t> sAudioLevel{0};
std::atomic<uint16_t> sActiveBpm{0};
std::atomic<uint32_t> sBeatCount{0};
std::atomic<uint32_t> sLastBeatMs{0};
std::atomic<int> sVolumePct{25};

int16_t sStereoBuf[DMA_FRAME_CHUNK * 2];
uint32_t sRngState = 0x12345678u;

float nextNoise() {
  sRngState = sRngState * 1664525u + 1013904223u;
  return (static_cast<int32_t>(sRngState >> 16) / 32768.0f) - 1.0f;
}

int16_t scaleSample(int16_t raw, int volPct) {
  const int32_t scaled = (static_cast<int32_t>(raw) * volPct) / 100;
  if (scaled > 32767) return 32767;
  if (scaled < -32768) return -32768;
  return static_cast<int16_t>(scaled);
}

void publishLevel(int32_t peakAbs) {
  const int32_t scaled = (peakAbs * 255) / 22000;
  sAudioLevel.store(static_cast<uint8_t>(constrain(scaled, 0, 255)), std::memory_order_relaxed);
}

void publishBeatOnset() {
  // Compensate ~64 ms I2S DMA latency so face/servo bounce matches audible beat
  sLastBeatMs.store(millis() + 64u, std::memory_order_release);
  sBeatCount.fetch_add(1u, std::memory_order_relaxed);
}

void writeStereoFrames(size_t frames) {
  size_t written = 0;
  i2s_write(I2S_PORT, sStereoBuf, frames * 2 * sizeof(int16_t), &written, portMAX_DELAY);
}

void writeSilenceMs(uint32_t ms) {
  const uint32_t totalFrames = (SAMPLE_RATE_HZ * ms) / 1000u;
  memset(sStereoBuf, 0, sizeof(sStereoBuf));
  publishLevel(0);
  uint32_t done = 0;
  while (done < totalFrames) {
    if (sAbortPlayback.load(std::memory_order_relaxed)) return;
    const size_t n = min<size_t>(DMA_FRAME_CHUNK, totalFrames - done);
    writeStereoFrames(n);
    done += n;
  }
}

void playSweep(float fStart, float fEnd, uint32_t durationMs, float amp = 0.72f, uint8_t wave = 0) {
  const uint32_t totalFrames = (SAMPLE_RATE_HZ * durationMs) / 1000u;
  float phase = 0.0f;
  uint32_t idx = 0;
  const int vol = sVolumePct.load(std::memory_order_relaxed);

  while (idx < totalFrames) {
    if (sAbortPlayback.load(std::memory_order_relaxed)) return;
    const size_t n = min<size_t>(DMA_FRAME_CHUNK, totalFrames - idx);
    int32_t peak = 0;
    for (size_t i = 0; i < n; ++i) {
      const float t = static_cast<float>(idx + i) / static_cast<float>(totalFrames);
      const float freq = fStart + (fEnd - fStart) * t;
      phase += (2.0f * static_cast<float>(PI) * freq) / static_cast<float>(SAMPLE_RATE_HZ);
      if (phase > 2.0f * static_cast<float>(PI)) phase -= 2.0f * static_cast<float>(PI);

      // Smooth fade-in/out envelope to prevent clicks
      float env = 1.0f;
      if (t < 0.06f) env = t / 0.06f;
      else if (t > 0.85f) env = (1.0f - t) / 0.15f;

      float s = 0.0f;
      if (wave == 0) {
        s = sinf(phase);
      } else if (wave == 1) {
        // Soft gritty saw/sine blend for grumpy tones
        s = 0.55f * sinf(phase) + 0.45f * ((phase / static_cast<float>(PI)) - 1.0f);
      } else {
        // Band-limited bursty noise for sneeze
        s = 0.65f * nextNoise() + 0.35f * sinf(phase);
      }

      const int16_t raw = static_cast<int16_t>(s * 24000.0f * amp * env);
      const int16_t out = scaleSample(raw, vol);
      const int32_t a = abs(static_cast<int32_t>(out));
      if (a > peak) peak = a;
      sStereoBuf[i * 2]     = out;
      sStereoBuf[i * 2 + 1] = out;
    }
    publishLevel(peak);
    writeStereoFrames(n);
    idx += n;
  }
}

void playWavFile(const char* path) {
  if (!sFsReady || path[0] == '\0') return;
  File f = LittleFS.open(path, "r");
  if (!f || f.size() < 44) {
    Serial.printf("[AUDIO] Khong mo duoc %s\n", path);
    return;
  }

  uint8_t hdr[44];
  if (f.read(hdr, 44) != 44) {
    f.close();
    return;
  }
  const uint16_t channels = static_cast<uint16_t>(hdr[22] | (hdr[23] << 8));
  const uint32_t sampleRate = static_cast<uint32_t>(hdr[24] | (hdr[25] << 8) | (hdr[26] << 16) | (hdr[27] << 24));
  const uint16_t bits = static_cast<uint16_t>(hdr[34] | (hdr[35] << 8));
  if (bits != 16 || (channels != 1 && channels != 2)) {
    Serial.printf("[AUDIO] WAV dinh dang khong ho tro (%u-bit, %u ch)\n", bits, channels);
    f.close();
    return;
  }
  if (sampleRate != SAMPLE_RATE_HZ && sampleRate >= 8000 && sampleRate <= 48000) {
    i2s_set_clk(I2S_PORT, sampleRate, I2S_BITS_PER_SAMPLE_16BIT, I2S_CHANNEL_STEREO);
  }

  int16_t inBuf[DMA_FRAME_CHUNK * 2];
  const size_t bytesPerFrame = static_cast<size_t>(channels) * sizeof(int16_t);
  while (f.available()) {
    if (sAbortPlayback.load(std::memory_order_relaxed)) break;
    const int vol = sVolumePct.load(std::memory_order_relaxed);
    const size_t nRead = f.read(reinterpret_cast<uint8_t*>(inBuf), DMA_FRAME_CHUNK * bytesPerFrame);
    const size_t frames = nRead / bytesPerFrame;
    if (frames == 0) break;
    int32_t peak = 0;
    for (size_t i = 0; i < frames; ++i) {
      const int16_t l = scaleSample(inBuf[i * channels], vol);
      const int16_t r = (channels == 2) ? scaleSample(inBuf[i * 2 + 1], vol) : l;
      const int32_t a = abs(static_cast<int32_t>(l));
      if (a > peak) peak = a;
      sStereoBuf[i * 2]     = l;
      sStereoBuf[i * 2 + 1] = r;
    }
    publishLevel(peak);
    writeStereoFrames(frames);
  }
  f.close();

  if (sampleRate != SAMPLE_RATE_HZ) {
    i2s_set_clk(I2S_PORT, SAMPLE_RATE_HZ, I2S_BITS_PER_SAMPLE_16BIT, I2S_CHANNEL_STEREO);
  }
}

void playMusicBoxNote(float freqHz, uint32_t durMs) {
  if (durMs == 0 || sAbortPlayback.load(std::memory_order_relaxed)) return;
  if (freqHz <= 0.0f) {
    writeSilenceMs(durMs);
    return;
  }
  const uint32_t playMs = max<uint32_t>(12U, (durMs * 9U) / 10U);
  const uint32_t gapMs = (durMs > playMs) ? (durMs - playMs) : 0U;
  const uint32_t totalFrames = (SAMPLE_RATE_HZ * playMs) / 1000u;
  const uint32_t attackFrames = max<uint32_t>(1U, (SAMPLE_RATE_HZ * 5U) / 1000u);
  const float twoPi = 2.0f * static_cast<float>(PI);
  const float inc = (twoPi * freqHz) / static_cast<float>(SAMPLE_RATE_HZ);
  float phase = 0.0f;
  uint32_t idx = 0;

  while (idx < totalFrames) {
    if (sAbortPlayback.load(std::memory_order_relaxed)) return;
    const int vol = sVolumePct.load(std::memory_order_relaxed);
    const size_t n = min<size_t>(DMA_FRAME_CHUNK, totalFrames - idx);
    int32_t peak = 0;
    for (size_t i = 0; i < n; ++i) {
      const uint32_t cur = idx + static_cast<uint32_t>(i);
      const float t = static_cast<float>(cur) / static_cast<float>(totalFrames);
      // Warm Celesta / Music-Box harmonics with exponential decay
      float env = expf(-t * 3.6f);
      if (cur < attackFrames) {
        env *= static_cast<float>(cur) / static_cast<float>(attackFrames);
      } else if (t > 0.95f) {
        env *= (1.0f - t) / 0.05f;
      }
      const float s = 0.68f * sinf(phase) + 0.22f * sinf(2.0f * phase) + 0.10f * sinf(3.0f * phase);
      phase += inc;
      if (phase >= twoPi) phase -= twoPi;
      const int16_t raw = static_cast<int16_t>(s * 21000.0f * env);
      const int16_t out = scaleSample(raw, vol);
      const int32_t a = abs(static_cast<int32_t>(out));
      if (a > peak) peak = a;
      sStereoBuf[i * 2]     = out;
      sStereoBuf[i * 2 + 1] = out;
    }
    publishLevel(peak);
    writeStereoFrames(n);
    idx += n;
  }
  if (gapMs > 0) {
    writeSilenceMs(gapMs);
  }
}

void playMelody(const MelodySpec& spec) {
  sActiveBpm.store(spec.tempo, std::memory_order_release);
  const uint32_t wholenote = (60000U * 4U) / spec.tempo;
  for (size_t i = 0; i < spec.noteCount; ++i) {
    if (sAbortPlayback.load(std::memory_order_relaxed)) break;
    const int16_t freq = static_cast<int16_t>(pgm_read_word(&spec.data[i * 2]));
    const int16_t divider = static_cast<int16_t>(pgm_read_word(&spec.data[i * 2 + 1]));
    if (divider == 0) continue;
    uint32_t durMs = 0;
    if (divider > 0) {
      durMs = wholenote / static_cast<uint32_t>(divider);
    } else {
      durMs = (wholenote / static_cast<uint32_t>(-divider)) * 3U / 2U;
    }
    if (freq > 0) {
      publishBeatOnset();
    }
    playMusicBoxNote(static_cast<float>(freq), durMs);
  }
}

void runAudioCmd(const AudioCmd& cmd) {
  switch (cmd.type) {
    case AudioCmdType::PlayWav:
      playWavFile(cmd.path);
      break;
    case AudioCmdType::ToneLumos:
      playSweep(523.0f, 659.0f, 95, 0.65f);
      playSweep(659.0f, 988.0f, 130, 0.72f);
      break;
    case AudioCmdType::ToneHappy:
      playSweep(587.0f, 880.0f, 90, 0.65f);
      writeSilenceMs(35);
      playSweep(784.0f, 1174.0f, 110, 0.70f);
      break;
    case AudioCmdType::ToneLove:
      playSweep(523.0f, 659.0f, 120, 0.60f);
      writeSilenceMs(25);
      playSweep(659.0f, 880.0f, 140, 0.65f);
      writeSilenceMs(25);
      playSweep(880.0f, 1046.0f, 160, 0.62f);
      break;
    case AudioCmdType::ToneEnjoy:
      for (int i = 0; i < 3; ++i) {
        playSweep(680.0f + i * 70.0f, 920.0f + i * 80.0f, 65, 0.58f);
        writeSilenceMs(35);
      }
      break;
    case AudioCmdType::ToneCurious:
      playSweep(480.0f, 900.0f, 170, 0.62f);
      break;
    case AudioCmdType::ToneSurprised:
      playSweep(460.0f, 1360.0f, 110, 0.72f);
      break;
    case AudioCmdType::ToneAngry:
      playSweep(210.0f, 140.0f, 150, 0.72f, 1);
      writeSilenceMs(40);
      playSweep(185.0f, 125.0f, 160, 0.72f, 1);
      break;
    case AudioCmdType::ToneSad:
      playSweep(540.0f, 360.0f, 190, 0.55f);
      writeSilenceMs(40);
      playSweep(360.0f, 260.0f, 240, 0.48f);
      break;
    case AudioCmdType::ToneDizzy:
      playSweep(420.0f, 780.0f, 90, 0.58f);
      playSweep(780.0f, 380.0f, 100, 0.58f);
      playSweep(380.0f, 720.0f, 100, 0.55f);
      playSweep(720.0f, 340.0f, 120, 0.50f);
      break;
    case AudioCmdType::ToneScared:
      for (int i = 0; i < 3; ++i) {
        playSweep(950.0f, 1280.0f, 55, 0.62f);
        playSweep(1280.0f, 900.0f, 55, 0.58f);
      }
      break;
    case AudioCmdType::ToneLaserPew:
      // Classic 3-shot "chiu! chiu! chiu!" laser sweeps
      for (int i = 0; i < 3; ++i) {
        playSweep(1900.0f, 320.0f, 95, 0.72f);
        writeSilenceMs(110);
      }
      break;
    case AudioCmdType::ToneLaserShot:
      playSweep(1900.0f, 320.0f, 95, 0.72f);
      break;
    case AudioCmdType::ToneDance: {
      // 2 upbeat bars (~2.0 s) matching IdleSkit::Dance duration
      sActiveBpm.store(135, std::memory_order_release);
      static constexpr float kNotes[8] = {523.0f, 659.0f, 784.0f, 1046.0f,
                                          784.0f, 659.0f, 880.0f, 1046.0f};
      static constexpr uint32_t kDur[8] = {180, 180, 180, 260,
                                           180, 180, 180, 320};
      for (int i = 0; i < 8; ++i) {
        if (sAbortPlayback.load(std::memory_order_relaxed)) break;
        publishBeatOnset();
        playSweep(kNotes[i], kNotes[i] * ((i == 3 || i == 7) ? 0.96f : 1.0f), kDur[i], 0.64f);
        writeSilenceMs(45);
      }
      break;
    }
    case AudioCmdType::ToneSneeze:
      playSweep(420.0f, 780.0f, 220, 0.50f);
      writeSilenceMs(140);
      playSweep(900.0f, 220.0f, 130, 0.78f, 2);
      break;
    case AudioCmdType::ToneNox:
      playSweep(520.0f, 360.0f, 140, 0.45f);
      writeSilenceMs(35);
      playSweep(360.0f, 240.0f, 180, 0.38f);
      break;
    case AudioCmdType::ToneConfirm:
      playSweep(740.0f, 988.0f, 75, 0.65f);
      writeSilenceMs(25);
      playSweep(988.0f, 1318.0f, 110, 0.68f);
      break;
    case AudioCmdType::ToneError:
      playSweep(360.0f, 280.0f, 90, 0.55f);
      writeSilenceMs(30);
      playSweep(280.0f, 200.0f, 120, 0.55f);
      break;
    case AudioCmdType::ToneWheelTick:
      playSweep(1400.0f, 820.0f, 18, 0.58f);
      break;
    case AudioCmdType::ToneSlotStop:
      playSweep(480.0f, 760.0f, 55, 0.65f);
      break;
    case AudioCmdType::ToneJackpot:
      playSweep(523.0f, 523.0f, 55, 0.66f);
      writeSilenceMs(12);
      playSweep(659.0f, 659.0f, 55, 0.66f);
      writeSilenceMs(12);
      playSweep(784.0f, 784.0f, 55, 0.68f);
      writeSilenceMs(12);
      playSweep(1046.0f, 1046.0f, 65, 0.72f);
      writeSilenceMs(12);
      playSweep(1318.0f, 1318.0f, 95, 0.75f);
      break;
    case AudioCmdType::ToneDiceRattle:
      for (int i = 0; i < 3; ++i) {
        playSweep(520.0f + i * 110.0f, 280.0f + i * 80.0f, 28, 0.62f, 2);
        if (i < 2) writeSilenceMs(18);
      }
      break;
    case AudioCmdType::ToneNearMiss:
      playSweep(680.0f, 340.0f, 160, 0.60f);
      break;
    case AudioCmdType::ToneEchoLeft:
      playSweep(440.0f, 440.0f, 130, 0.65f);
      break;
    case AudioCmdType::ToneEchoRight:
      playSweep(880.0f, 880.0f, 130, 0.65f);
      break;
    case AudioCmdType::SongChristmas:
      playMelody(kSpecXmas);
      break;
    case AudioCmdType::SongBirthday:
      playMelody(kSpecBirthday);
      break;
    case AudioCmdType::SongTet:
      playMelody(kSpecTet);
      break;
    case AudioCmdType::SongMagic:
      playMelody(kSpecMagic);
      break;
  }
}

void drainSilenceIfIdleMs(uint32_t ms) {
  const uint32_t totalFrames = (SAMPLE_RATE_HZ * ms) / 1000u;
  memset(sStereoBuf, 0, sizeof(sStereoBuf));
  publishLevel(0);
  uint32_t done = 0;
  while (done < totalFrames) {
    if (sAbortPlayback.load(std::memory_order_acquire) ||
        uxQueueMessagesWaiting(sAudioQueue) > 0) {
      return;
    }
    const size_t n = min<size_t>(DMA_FRAME_CHUNK, totalFrames - done);
    writeStereoFrames(n);
    done += n;
  }
}

void audioTask(void*) {
  AudioCmd cmd = {};
  for (;;) {
    if (xQueueReceive(sAudioQueue, &cmd, portMAX_DELAY) == pdTRUE) {
      sAbortPlayback.store(false, std::memory_order_release);
      if (sVolumePct.load(std::memory_order_relaxed) <= 0) {
        sActiveBpm.store(0, std::memory_order_release);
        if (uxQueueMessagesWaiting(sAudioQueue) == 0) {
          i2s_zero_dma_buffer(I2S_PORT);
          hwSetAmpEnable(false);
        }
        publishLevel(0);
        sAudioPlaying.store(false, std::memory_order_relaxed);
        continue;
      }
      sAudioPlaying.store(true, std::memory_order_relaxed);
      hwSetAmpEnable(true);
      runAudioCmd(cmd);
      sActiveBpm.store(0, std::memory_order_release);
      if (uxQueueMessagesWaiting(sAudioQueue) == 0) {
        drainSilenceIfIdleMs(100);  // Drain 64 ms DMA before zeroing/muting; exits early if new SFX arrives
      }
      if (uxQueueMessagesWaiting(sAudioQueue) == 0) {
        i2s_zero_dma_buffer(I2S_PORT);
        hwSetAmpEnable(false);
      }
      publishLevel(0);
      sAudioPlaying.store(false, std::memory_order_relaxed);
    }
  }
}

bool initI2s() {
  i2s_config_t cfg = {};
  cfg.mode = static_cast<i2s_mode_t>(I2S_MODE_MASTER | I2S_MODE_TX);
  cfg.sample_rate = SAMPLE_RATE_HZ;
  cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  cfg.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
  cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  cfg.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  cfg.dma_buf_count = 8;
  cfg.dma_buf_len = DMA_FRAME_CHUNK;
  cfg.use_apll = false;
  cfg.tx_desc_auto_clear = true;

  i2s_pin_config_t pins = {};
  pins.bck_io_num = PIN_I2S_BCLK;
  pins.ws_io_num = PIN_I2S_LRC;
  pins.data_out_num = PIN_I2S_DIN;
  pins.data_in_num = I2S_PIN_NO_CHANGE;

  if (i2s_driver_install(I2S_PORT, &cfg, 0, nullptr) != ESP_OK) return false;
  if (i2s_set_pin(I2S_PORT, &pins) != ESP_OK) return false;
  i2s_zero_dma_buffer(I2S_PORT);
  return true;
}

}  // namespace

void audioInit() {
  sFsReady = LittleFS.begin(true);
  if (sAudioQueue == nullptr) {
    sAudioQueue = xQueueCreate(6, sizeof(AudioCmd));
  }
  sI2sReady = initI2s();
  if (!sI2sReady) {
    Serial.println(F("[AUDIO] I2S init FAILED!"));
    return;
  }
  xTaskCreatePinnedToCore(audioTask, "LuNoxAudio", 6144, nullptr, 1, nullptr, 0);
  Serial.printf("[AUDIO] Core 0 I2S 16kHz ready (LittleFS=%s)\n", sFsReady ? "OK" : "ERR");
}

bool audioEnqueue(AudioCmdType type, const char* path) {
  if (!sI2sReady || sAudioQueue == nullptr) return false;
  const bool preempt = (type == AudioCmdType::SongChristmas ||
                        type == AudioCmdType::SongBirthday ||
                        type == AudioCmdType::SongTet ||
                        type == AudioCmdType::SongMagic ||
                        type == AudioCmdType::ToneNox);
  if (preempt) {
    sAbortPlayback.store(true, std::memory_order_release);
    sActiveBpm.store(0, std::memory_order_release);
    xQueueReset(sAudioQueue);
  } else if (sActiveBpm.load(std::memory_order_acquire) > 0 &&
             !sAbortPlayback.load(std::memory_order_acquire)) {
    // Drop non-preempting SFX while a melody/dance is active so tones never pile up afterward
    return false;
  }
  AudioCmd cmd = {};
  cmd.type = type;
  if (path != nullptr && path[0] != '\0') {
    strncpy(cmd.path, path, sizeof(cmd.path) - 1);
  }
  return xQueueSend(sAudioQueue, &cmd, 0) == pdTRUE;
}

bool audioIsPlaying() {
  return sAudioPlaying.load(std::memory_order_relaxed);
}

uint8_t audioGetLevel() {
  return sAudioLevel.load(std::memory_order_relaxed);
}

uint16_t audioGetTempoBpm() {
  return sActiveBpm.load(std::memory_order_acquire);
}

uint32_t audioGetBeatCount() {
  return sBeatCount.load(std::memory_order_acquire);
}

float audioGetBeatPulse(uint32_t nowMs) {
  if (!sAudioPlaying.load(std::memory_order_relaxed) ||
      sActiveBpm.load(std::memory_order_acquire) == 0) {
    return 0.0f;
  }
  const uint32_t lastMs = sLastBeatMs.load(std::memory_order_acquire);
  if (lastMs == 0) return 0.0f;
  const int32_t dt = static_cast<int32_t>(nowMs - lastMs);
  if (dt < 0 || dt > 400) return 0.0f;
  return expf(-static_cast<float>(dt) / 140.0f);
}

int audioGetVolume() {
  return sVolumePct.load(std::memory_order_relaxed);
}

int audioSetVolume(int pct) {
  const int next = constrain(pct, VOL_MIN_PCT, VOL_MAX_PCT);
  sVolumePct.store(next, std::memory_order_relaxed);
  return next;
}

int audioStepVolume(int delta) {
  const int cur = sVolumePct.load(std::memory_order_relaxed);
  return audioSetVolume(cur + delta * VOL_STEP_PCT);
}

void audioStop() {
  if (sAudioQueue == nullptr) return;
  sAbortPlayback.store(true, std::memory_order_release);
  sActiveBpm.store(0, std::memory_order_release);
  xQueueReset(sAudioQueue);
}

}  // namespace lunox
