<div align="center">

<h1>LuNox</h1>
<p><strong>ESP32 Desktop Companion Robot</strong></p>

<img src="docs/images/lunox_turntable.gif" alt="LuNox 360° 3D Turntable" width="300" />

<p>
  <a href="cad/lunox_full_assembly.glb">3D Model</a> ·
  <a href="cad/LuNox_V1.3_Print_Pack_17_STL.zip">17-STL Print Pack</a> ·
  <a href="firmware">Firmware</a>
</p>

</div>

Desktop companion robot built on an ESP32 DevKit with a round 1.28" TFT display, four MG90S servos, synthesized 8-bit audio, an indirect 24-LED base ring, and four mini-games. Both arms carry a fourth feedback wire from the internal potentiometer to ADC1, so pulling either arm directly controls the menu and games.

## Procedural Face UI

<p align="center">
  <img src="docs/images/faces_anim.gif" alt="Animated Expressions" width="640" />
  <br />
  <sub>Real-time procedural transitions, heart morph, two-side laser pew, and lens gleam.</sub>
</p>

All 20 expressions render live on a 240x240 GC9A01 display inside an 8-bit RGB332 sprite. No GIF or bitmap assets sit in flash. Eye geometry, eyelid slopes, blinks, gaze offsets, heart morphs, and particles are computed in real time on the ESP32.

<p align="center">
  <img src="docs/images/faces_preview.png" alt="All 20 Expressions" width="740" />
  <br />
  <sub>All 20 expressions rendered on the 240x240 round display geometry.</sub>
</p>

## Interactive Mini-Games

<p align="center">
  <img src="docs/images/games_anim.gif" alt="Animated Mini-Games" width="440" />
  <br />
  <sub>4-slice menu, Slot, Echo, Pomodoro Timer, and Pick-Two.</sub>
</p>

Pulling the left arm cycles the 4-slice menu; pulling the right arm confirms. Slot spins three reels with a bounce settle and confetti on jackpot. Pick-Two offers a choice between two mystery gifts or music and energy prompts. Echo asks you to watch an arm sequence and pull the same side back. Pomodoro Timer draws a focus countdown ring with a breathing pulse.

## Hardware

| Subsystem | Component | Role |
| --- | --- | --- |
| Main controller | ESP-WROOM-32 DevKit, 30-pin, 4 MB Flash | Runs display, audio, Wi-Fi, sensors, and servos |
| Display | 1.28" GC9A01 round TFT, 240x240, 7-pin SPI | Renders procedural faces and mini-games with `setRotation(2)` |
| Actuators | 4x MG90S micro servos | Waist, neck, and two feedback-modified gesture arms |
| Audio | MAX98357A I2S amp and 40x40 mm 4-ohm speaker | Plays synthesized 8-bit sound effects and melodies |
| Lighting | 24-LED WS2812B strip, 5V, 400 mm | Indirect base ring capped at `90/255` brightness |
| Sensors | MPU6050 IMU, HLK-LD2410C radar, capacitive touch | Detects taps, shakes, presence, and head or body petting |
| IO expander | PCF8574 at `0x20` | Expands digital IO over I2C |
| Haptics | Coin vibration motor module, 21x23 mm PCB, 15 mm M3 | Provides short tactile pulses |
| Power | 5V USB-C PD trigger and 1000 uF capacitor | Supplies servos, LEDs, audio, and logic |

Pin assignments are in [`firmware/include/pins.h`](firmware/include/pins.h). Custom PCB files and private schematics are excluded from this repository.

## Quick Start

Build and flash over USB with PlatformIO:

```bash
cd firmware
pio run -e main -t upload
pio device monitor -b 115200
```

Wi-Fi OTA stays disabled until a password is set. To turn it on, copy `firmware/include/secrets.example.h` to `firmware/include/secrets.h` and set `OTA_PASSWORD`. Then copy `firmware/secrets.example.ini` to `firmware/secrets.ini`, enter the same password under `--auth=` in `[env:main_ota]`, and run `pio run -e main_ota -t upload`.

## Repository Layout

```text
firmware/     PlatformIO ESP32 project v1.0.0
cad/          lunox_full_assembly.glb and LuNox_V1.3_Print_Pack_17_STL.zip
docs/images/  3D turntable and animated UI GIFs
LICENSE       MIT License
```

## 3D Printing and Notes

Print `00_Test_Fit_Coupon/lunox_test_fit_coupon.stl` from the zip first, about 30 minutes, to verify the FR4 board, MG90S servo, horns, U3 M3 holes, and screw clearances before printing the full shell. Enable `On build plate only` for `Tree (auto)` supports and place blockers over horizontal screw holes so supports do not seal them. White or cream filament works best for `lunox_base_bottom.stl` because the bottom cove reflects the LED strip upward.

The V1 base is tight around the FR4 board and square speaker. Use 90-degree headers or direct-soldered silicone wires on the MPU6050, which has 4.2 mm of clearance under the waist servo, and on the PCF8574 instead of straight 14 mm Dupont plugs. Pull the arms gently: 18 to 24 degrees is enough to register and keeps the MG90S gears intact. The local Web Settings page has no authentication, so keep it on a trusted home network.

## V2 Roadmap

V2 moves to an ESP32-S3 with 8 MB PSRAM and 16 MB Flash for 16-bit color rendering and higher-quality audio. A circular 2-layer PCB with a center cutout for the waist servo will replace the hand-soldered FR4 board and Dupont jumpers. Swapping the 40x40x25 mm speaker for a 12 to 14 mm passive-radiator oval enclosure targets a 110x28 mm base with roughly half the filament.

## Credits

Built with [LovyanGFX](https://github.com/lovyan03/LovyanGFX), [ESP32Servo](https://github.com/madhephaestus/ESP32Servo), and [WS2812FX](https://github.com/kitesurfer1404/WS2812FX). Procedural eyelid slope and animation timing ideas come from [txp666/otto-emoji-gif-component](https://github.com/txp666/otto-emoji-gif-component).

## License

Released under the [MIT License](LICENSE).
