# Project Agents Notes

## Mission
- Current project: ESP32-S3 raw Wi-Fi walkie-talkie for Cardputer ADV.
- Next goal: add support for `M5Stack CoreS3 SE` without regressing Cardputer ADV.

## Current State
- Raw 802.11 data frames only. No pairing, no association, no ESP-NOW.
- RX uses Wi-Fi promiscuous mode.
- Link mode is long range: `WIFI_PROTOCOL_LR`, `WIFI_PHY_RATE_LORA_250K` when accepted by IDF/firmware.
- TX requests max power via `esp_wifi_set_max_tx_power(84)`.
- `CONFIG_WALKIE_LOOPBACK_TEST` is normally `n`.
- No PSRAM assumed. Prefer static/global buffers.
- Zero external deps.

## Architecture
- `main/app_main.cpp`
  Main loop. Updates input, toggles push-to-talk, runs audio tick, draws status UI.
- `main/cardputer_adv_board.*`
  Cardputer ADV board layer: LCD, keyboard, framebuffer, boot/error UI, shared I2C bus.
- `main/audio_pipeline.*`
  Mic/speaker pipeline, ES8311 codec setup, I2S read/write, mic frontend, ADPCM encode/decode, TX/RX service.
- `main/walkie_radio.*`
  Raw Wi-Fi TX/RX, promiscuous callback, queueing, LR mode, fixed channel/BSSID/destination.
- `components/walkie_common/adpcm_ima.cpp`
  Codec implementation.
- `components/walkie_common/include/walkie_protocol.hpp`
  On-air packet format.
- `tests/adpcm_roundtrip_test.cpp`
  Host-side end-to-end ADPCM/packet tests.

## Audio / Protocol
- Audio is `8 kHz`, mono, IMA ADPCM.
- Codec block size is `160 samples` (`20 ms`).
- Air packet is protocol version `2`.
- One voice packet carries up to `5` ADPCM blocks (`100 ms` max per packet).
- Partial tail packets are allowed via `block_count`; do not reintroduce tail truncation.
- Current `VoicePacket` size is `433` bytes.
- RX/loss accounting is in block sequence space, not packet count.

## Cardputer ADV Assumptions
- Display + keyboard are Cardputer-specific today.
- PTT input is the left Ctrl key from the Cardputer keyboard matrix.
- Audio path is also board-specific today:
  ES8311 register setup, I2S pins, mic frontend tuning, speaker gain.
- This means board support is not fully abstracted yet; `audio_pipeline` still contains Cardputer ADV hardware assumptions.

## Build / Test
- Firmware build:
  `bash -lc 'source ~/esp-idf/export.sh >/dev/null && idf.py -B build build'`
- Host tests:
  `bash -lc 'cmake -S tests -B tests/build && cmake --build tests/build && ctest --test-dir tests/build --output-on-failure'`
- Prefer reading local ESP-IDF source in `~/esp-idf` before guessing driver behavior.

## Porting Goal: M5Stack CoreS3 SE
- Keep `walkie_common` and `walkie_radio` generic unless hardware forces a change.
- First refactor seam should be board support, not protocol.
- Likely split into:
  board/input/display abstraction
  board audio codec/I2S abstraction
- Verify actual CoreS3 SE hardware before coding:
  display controller and rotation
  touch/button/PTT input path
  mic/speaker/codec or PDM path
  GPIO assignments and I2C/I2S/SPI buses
- Preserve current radio behavior: raw Wi-Fi, LR250 target, fixed channel, no pairing.

## Style / Constraints
- Keep changes small and direct.
- Do not add heavy dependencies.
- Prefer static storage over heap allocation.
- Use local references (`~/esp-idf`, repo files) and update host tests when protocol/codec behavior changes.
