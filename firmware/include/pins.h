#pragma once
#include <stdint.h>

/**
 * LuNox Hardware Pin Map (ESP-WROOM-32, 30-pin DevKit + PCF8574).
 * 20 clean GPIOs + EN + PCF8574 P0..P3.
 * Avoids boot-glitch/strapping pins (GPIO0, 2, 6-12, 15).
 */
namespace lunox {

// TFT 1.28" Round GC9A01 SPI (TFT_RST wired to EN, define TFT_RST = -1; BLK -> PCF8574 P3 if 8-pin)
constexpr uint8_t PIN_TFT_SCL = 18;
constexpr uint8_t PIN_TFT_SDA = 23;
constexpr uint8_t PIN_TFT_DC  = 14;  // CMOS high-Z input, safe on boot
constexpr uint8_t PIN_TFT_CS  = 5;

// 4-DOF MG90S Servos (50 Hz LEDC PWM)
constexpr uint8_t PIN_SERVO_WAIST = 13;
constexpr uint8_t PIN_SERVO_NECK  = 16;  // Moved from GPIO21 to free I2C SDA
constexpr uint8_t PIN_SERVO_ARM_L = 27;
constexpr uint8_t PIN_SERVO_ARM_R = 19;

// 2-Arm Potentiometer Analog Feedback (ADC1, via 22k+22k or 10k series + 100nF on base board)
constexpr uint8_t PIN_FB_ARM_L = 36;
constexpr uint8_t PIN_FB_ARM_R = 39;

// MAX98357A I2S Amplifier (locked to 16 kHz / 8 kHz / 44.1 kHz sample rates)
constexpr uint8_t PIN_I2S_BCLK = 26;
constexpr uint8_t PIN_I2S_LRC  = 25;
constexpr uint8_t PIN_I2S_DIN  = 17;  // Moved from GPIO22 to free I2C SCL

// I2C Bus 3.3V (100 kHz, Wire.setTimeOut(50)) -> MPU6050 (0x68) + PCF8574 (0x20..0x27)
constexpr uint8_t PIN_I2C_SDA = 21;
constexpr uint8_t PIN_I2C_SCL = 22;

// PCF8574 Expander Pins (VCC = 3.3V)
constexpr uint8_t PCF_PIN_VIB      = 0;  // 5V MOSFET vibration motor (requires 2.2k pull-up to 3.3V)
constexpr uint8_t PCF_PIN_AMP_SD   = 1;  // MAX98357A SD shutdown (LOW = mute <0.16V, HIGH = active >1.4V)
constexpr uint8_t PCF_PIN_BTN      = 2;  // Multi-function / 5s Wi-Fi reset button (to GND)
constexpr uint8_t PCF_PIN_BLK_MUTE = 3;  // TFT BLK (8-pin) or hardware mute switch

// HLK-LD2410C 24GHz Presence Radar (MVP reads OUT; TX wired for future upgrade)
constexpr uint8_t PIN_RADAR_OUT = 34;
constexpr uint8_t PIN_RADAR_TX  = 35;

// Addressable 24-LED Base Ring (5.5 mm IP20 WS2812B 60 LED/m, 400 mm on Ø130.4 mm, 330 ohm series resistor on DI)
constexpr uint8_t PIN_LED_DI         = 4;
constexpr uint8_t LED_COUNT          = 24;
constexpr uint8_t LED_MAX_BRIGHTNESS = 90;  // ~35% cap (~0.508 A full white on 24 LEDs)

// Native ESP32 Capacitive Touch (ADC1 domain)
constexpr uint8_t PIN_TOUCH_HEAD = 32;  // Touch9
constexpr uint8_t PIN_TOUCH_BODY = 33;  // Touch8

}  // namespace lunox
