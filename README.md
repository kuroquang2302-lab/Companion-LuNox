# LuNox: ESP32 Desktop Companion Robot

![LuNox 360° 3D Turntable](docs/images/lunox_turntable.gif)

A compact desktop companion robot powered by an ESP32, featuring a round 1.28" TFT procedural face, 4-DOF MG90S servo choreography with analog feedback gestures, synthesized 8-bit audio, an indirect 24-LED ring, and four built-in mini-games.

[3D Model (.glb)](cad/lunox_full_assembly.glb) · [17-STL Print Pack (.zip)](cad/LuNox_V1.3_Print_Pack_17_STL.zip) · [Firmware](firmware)

## Procedural Face UI

![Animated Expressions](docs/images/faces_anim.gif)

All 20 expressions are rendered live on a 240x240 round GC9A01 display using an 8-bit RGB332 sprite. No GIF or bitmap files are stored in flash; eye shapes, eyelid slopes, blinks, gaze tracking, heart morphs, and particles are computed procedurally on the ESP32.

![All 20 Expressions](docs/images/faces_preview.png)

## Interactive Mini-Games

![Animated Mini-Games](docs/images/games_anim.gif)

Both arms use 4th-wire potentiometer feedback on ADC1 so you can pull them directly to navigate the 4-slice menu and play:

- **Slot:** Three-reel spin with bounce settle and jackpot confetti.
- **Pick-Two:** Mystery gift choice with music and energy prompts.
- **Echo:** Memory repeat game where the robot raises a sequence of arms for you to copy.
- **Pomodoro Timer:** Focus countdown ring with a breathing pulse.

## Hardware

| Subsystem | Component | Role |
| --- | --- | --- |
| Main controller | ESP-WROOM-32 DevKit (30-pin, 4 MB Flash) | Drives display, audio, Wi-Fi, sensors, and servos |
| Display | 1.28" GC9A01 round TFT (240x240, 7-pin SPI) | Renders procedural faces and mini-games (`setRotation(2)`) |
| Actuators | 4x MG90S micro servos (arms with pot feedback) | Waist, neck, and two interactive gesture arms |
| Audio | MAX98357A I2S amp + 40x40 mm 4-ohm speaker | Plays synthesized 8-bit sound effects and melodies |
| Lighting | 24-LED WS2812B strip (5V, 400 mm) | Indirect cove base ring (brightness capped at `90/255`) |
| Sensors | MPU6050 IMU, HLK-LD2410C radar, capacitive touch | Tap/shake detection, presence wake, head/body petting |
| IO expander | PCF8574 (`0x20`) | Extra digital IO over I2C |
| Haptics | Coin vibration motor (`21x23 mm` PCB, 15 mm M3) | Short tactile feedback pulses |
| Power | 5V USB-C PD trigger + 1000 uF capacitor | Powers servos, LEDs, audio, and logic |

Pin mappings live in [`firmware/include/pins.h`](firmware/include/pins.h). Custom PCB layouts and private schematics are not included in this public release.

## Quick Start

Flash over USB with PlatformIO:

```bash
cd firmware
pio run -e main -t upload
pio device monitor -b 115200
```

For optional Wi-Fi OTA updates (disabled until a password is set):

1. Copy `firmware/include/secrets.example.h` to `firmware/include/secrets.h` and set `OTA_PASSWORD`.
2. Copy `firmware/secrets.example.ini` to `firmware/secrets.ini` and set the same `--auth=` password under `[env:main_ota]`.
3. Upload with `pio run -e main_ota -t upload`.

## Repository Layout

```text
firmware/     PlatformIO ESP32 project (v1.0.0)
cad/          lunox_full_assembly.glb and LuNox_V1.3_Print_Pack_17_STL.zip
docs/images/  3D hero sheet and animated UI GIFs
LICENSE       MIT License
```

## 3D Printing & Notes

- **Test-fit first:** Print `00_Test_Fit_Coupon/lunox_test_fit_coupon.stl` from the zip (~30 min) to verify your FR4 board, MG90S servo, horns, U3 M3 holes, and fastener clearances before printing the full shell.
- **Slicer tips:** Use `On build plate only` for `Tree (auto)` supports and place support blockers over horizontal screw holes. Print `lunox_base_bottom.stl` in white or cream for best indirect LED bounce.
- **Compact V1 base:** Use 90-degree headers or direct-soldered silicone wires on the `MPU6050` (`4.2 mm` gap under the Waist servo) and `PCF8574` instead of straight `14 mm` Dupont housings.
- **Servo care & network:** Pull arms gently (`18°-24°` is enough to trigger) to preserve MG90S gears. The LAN Web Settings page has no login, so use it on a trusted home network only.

## V2 Roadmap

- Upgrade to **ESP32-S3** (8 MB PSRAM, 16 MB Flash) for 16-bit color rendering and richer audio.
- Design a **circular 2-layer custom PCB** with a center cutout for the Waist servo to eliminate Dupont wiring.
- Switch to a slim `12-14 mm` passive-radiator oval speaker to shrink the base to ~`110x28 mm` and cut filament usage by roughly 50%.

## Credits

Built with [LovyanGFX](https://github.com/lovyan03/LovyanGFX), [ESP32Servo](https://github.com/madhephaestus/ESP32Servo), and [WS2812FX](https://github.com/kitesurfer1404/WS2812FX). Procedural eyelid slope and animation timing ideas are inspired by [txp666/otto-emoji-gif-component](https://github.com/txp666/otto-emoji-gif-component).

## License

Released under the [MIT License](LICENSE).
