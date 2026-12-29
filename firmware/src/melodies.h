#pragma once
#include <Arduino.h>
#include <stddef.h>
#include <stdint.h>

namespace lunox {

// Standard pitch frequencies (Hz) for music-box playback
constexpr int16_t REST     = 0;
constexpr int16_t NOTE_CS4 = 277;
constexpr int16_t NOTE_D4  = 294;
constexpr int16_t NOTE_DS4 = 311;
constexpr int16_t NOTE_E4  = 330;
constexpr int16_t NOTE_F4  = 349;
constexpr int16_t NOTE_FS4 = 370;
constexpr int16_t NOTE_G4  = 392;
constexpr int16_t NOTE_GS4 = 415;
constexpr int16_t NOTE_A4  = 440;
constexpr int16_t NOTE_AS4 = 466;
constexpr int16_t NOTE_B4  = 494;
constexpr int16_t NOTE_C4  = 262;
constexpr int16_t NOTE_C5  = 523;
constexpr int16_t NOTE_CS5 = 554;
constexpr int16_t NOTE_D5  = 587;
constexpr int16_t NOTE_DS5 = 622;
constexpr int16_t NOTE_E5  = 659;
constexpr int16_t NOTE_F5  = 698;
constexpr int16_t NOTE_FS5 = 740;
constexpr int16_t NOTE_G5  = 784;
constexpr int16_t NOTE_GS5 = 831;
constexpr int16_t NOTE_A5  = 880;
constexpr int16_t NOTE_AS5 = 932;
constexpr int16_t NOTE_B5  = 988;
constexpr int16_t NOTE_C6  = 1047;

struct MelodySpec {
  const int16_t* data;
  size_t noteCount;
  uint16_t tempo;
};

// Format: {freqHz, divider}. Positive divider = regular note, negative = dotted (1.5x).
// Public-domain traditional tunes and original music-box motifs.

// Happy Birthday (25 notes, tempo 140)
const int16_t kMelodyBirthday[] PROGMEM = {
    NOTE_C4, 4, NOTE_C4, 8,
    NOTE_D4, -4, NOTE_C4, -4, NOTE_F4, -4,
    NOTE_E4, -2, NOTE_C4, 4, NOTE_C4, 8,
    NOTE_D4, -4, NOTE_C4, -4, NOTE_G4, -4,
    NOTE_F4, -2, NOTE_C4, 4, NOTE_C4, 8,
    NOTE_C5, -4, NOTE_A4, -4, NOTE_F4, -4,
    NOTE_E4, -4, NOTE_D4, -4, NOTE_AS4, 4, NOTE_AS4, 8,
    NOTE_A4, -4, NOTE_F4, -4, NOTE_G4, -4,
    NOTE_F4, -2
};

// We Wish You a Merry Christmas (chorus + bridge + finale, 53 notes, tempo 140)
const int16_t kMelodyXmas[] PROGMEM = {
    NOTE_C5, 4,
    NOTE_F5, 4, NOTE_F5, 8, NOTE_G5, 8, NOTE_F5, 8, NOTE_E5, 8,
    NOTE_D5, 4, NOTE_D5, 4, NOTE_D5, 4,
    NOTE_G5, 4, NOTE_G5, 8, NOTE_A5, 8, NOTE_G5, 8, NOTE_F5, 8,
    NOTE_E5, 4, NOTE_C5, 4, NOTE_C5, 4,
    NOTE_A5, 4, NOTE_A5, 8, NOTE_AS5, 8, NOTE_A5, 8, NOTE_G5, 8,
    NOTE_F5, 4, NOTE_D5, 4, NOTE_C5, 8, NOTE_C5, 8,
    NOTE_D5, 4, NOTE_G5, 4, NOTE_E5, 4,
    NOTE_F5, 2, NOTE_C5, 4,
    NOTE_F5, 4, NOTE_F5, 4, NOTE_F5, 4,
    NOTE_E5, 2, NOTE_E5, 4,
    NOTE_F5, 4, NOTE_E5, 4, NOTE_D5, 4,
    NOTE_C5, 2, NOTE_A5, 4,
    NOTE_AS5, 4, NOTE_A5, 4, NOTE_G5, 4,
    NOTE_C6, 4, NOTE_C5, 4, NOTE_C5, 8, NOTE_C5, 8,
    NOTE_D5, 4, NOTE_G5, 4, NOTE_E5, 4,
    NOTE_F5, 2, REST, 4
};

// Original whimsical music-box waltz in E minor (3/4 feel, 32 notes, tempo 144)
const int16_t kMelodyMagic[] PROGMEM = {
    NOTE_E4, 4, NOTE_G4, 4, NOTE_B4, 4,
    NOTE_C5, -4, NOTE_B4, 8, NOTE_A4, 4,
    NOTE_FS4, 4, NOTE_A4, 4, NOTE_B4, 4,
    NOTE_G4, 2, NOTE_E4, 4,
    NOTE_B4, 4, NOTE_E5, 4, NOTE_D5, 4,
    NOTE_C5, -4, NOTE_A4, 8, NOTE_B4, 4,
    NOTE_G4, 4, NOTE_FS4, 4, NOTE_E4, 4,
    NOTE_B4, 2, REST, 4,
    NOTE_E5, 4, NOTE_D5, 4, NOTE_B4, 4,
    NOTE_C5, 4, NOTE_A4, 4, NOTE_G4, 4,
    NOTE_FS4, 4, NOTE_G4, 4, NOTE_A4, 4,
    NOTE_B4, 2, NOTE_E4, 4,
    NOTE_G4, 4, NOTE_A4, 4, NOTE_B4, 4,
    NOTE_E5, 4, NOTE_B4, 4, NOTE_G4, 4,
    NOTE_A4, 4, NOTE_FS4, 4, NOTE_DS4, 4,
    NOTE_E4, -2, REST, 4
};

// Festive Tet / New Year C-major pentatonic music-box tune (32 notes, tempo 148)
const int16_t kMelodyTet[] PROGMEM = {
    NOTE_C5, 4, NOTE_E5, 4, NOTE_G5, 4, NOTE_E5, 8, NOTE_G5, 8,
    NOTE_A5, 4, NOTE_G5, 4, NOTE_E5, 2,
    NOTE_D5, 4, NOTE_E5, 4, NOTE_G5, 4, NOTE_A5, 8, NOTE_G5, 8,
    NOTE_E5, 4, NOTE_D5, 4, NOTE_C5, 2,
    NOTE_C5, 8, NOTE_D5, 8, NOTE_E5, 4, NOTE_G5, 4, NOTE_A5, 4,
    NOTE_C6, 4, NOTE_A5, 4, NOTE_G5, 2,
    NOTE_E5, 4, NOTE_G5, 8, NOTE_A5, 8, NOTE_G5, 4, NOTE_E5, 4,
    NOTE_D5, 4, NOTE_E5, 4, NOTE_C5, 2
};

constexpr MelodySpec kSpecBirthday = {
    kMelodyBirthday, sizeof(kMelodyBirthday) / sizeof(kMelodyBirthday[0]) / 2, 140};
constexpr MelodySpec kSpecXmas = {
    kMelodyXmas, sizeof(kMelodyXmas) / sizeof(kMelodyXmas[0]) / 2, 140};
constexpr MelodySpec kSpecMagic = {
    kMelodyMagic, sizeof(kMelodyMagic) / sizeof(kMelodyMagic[0]) / 2, 144};
constexpr MelodySpec kSpecTet = {
    kMelodyTet, sizeof(kMelodyTet) / sizeof(kMelodyTet[0]) / 2, 148};

}  // namespace lunox
