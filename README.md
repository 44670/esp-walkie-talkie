# ESP Walkie Talkie

Raw 802.11 long-range walkie-talkie firmware for ESP32-S3 handheld boards.

This project sends voice over raw Wi-Fi data frames. It does not use pairing, association, TCP/IP, or ESP-NOW. The current transport targets ESP-IDF long-range mode (`WIFI_PROTOCOL_LR`) and requests `WIFI_PHY_RATE_LORA_250K` when the firmware accepts it.

## Status

- Audio codec: `8 kHz`, mono, IMA ADPCM
- Air packet: protocol version `2`
- Packet payload: up to `5` ADPCM blocks per packet (`100 ms` max)
- RX path: Wi-Fi promiscuous mode
- Runtime assumptions: no PSRAM, prefer static buffers, zero extra runtime dependencies

## Supported Boards

- `Cardputer ADV`
- `M5Stack CoreS3 SE`

Board selection is compile-time configurable through Kconfig:

- `CONFIG_WALKIE_BOARD_CARDPUTER_ADV`
- `CONFIG_WALKIE_BOARD_CORES3SE`

The Kconfig default is `Cardputer ADV`. Select `M5Stack CoreS3 SE` explicitly when needed.

## Cardputer ADV controls

Set all radios to the same channel. Channel 6 is the default and works with the
original firmware. If the channel is busy, release Ctrl and try again when it clears.

| Key | Action |
| --- | --- |
| Hold `Ctrl` | Talk. Release to listen. |
| `[` / `]` | Change channel (1–11) |
| `-` / `=` | Adjust speaker volume (0–10) |
| `M` | Set your nickname, channel, volume or end beep |
| `D` | Show diagnostics |

In the menu, use `;` and `.` to move, `[` and `]` to adjust, and `Esc` to exit.
Press `Enter` on Nickname, type up to eight letters or digits, then press `Enter` to save.

## Project Layout

- `main/app_main.cpp`
  Main loop, status UI, push-to-talk flow.
- `main/walkie_radio.cpp`
  Raw Wi-Fi TX/RX, channel selection, LR mode, promiscuous callback and RX queue.
- `main/audio_pipeline.cpp`
  Mic/speaker pipeline, frontend processing, ADPCM encode/decode, loopback mode.
- `main/walkie_board.cpp`
  Board selection entry point.
- `main/audio_backend.cpp`
  Audio backend selection entry point.
- `main/cardputer_adv_board.cpp`
  Cardputer ADV board implementation.
- `main/cardputer_adv_audio_backend.cpp`
  Cardputer ADV audio backend.
- `main/cores3se_board.cpp`
  CoreS3 SE board implementation.
- `main/cores3se_audio_backend.cpp`
  CoreS3 SE audio backend.
- `components/walkie_common/include/walkie_protocol.hpp`
  On-air packet format.
- `tests/adpcm_roundtrip_test.cpp`
  Host-side ADPCM and packet end-to-end tests.

## References

The current board bring-up follows the official M5 libraries and demos under `refs/`:

- `refs/M5Unified`
- `refs/M5GFX`
- `refs/CoreS3-UserDemo`

## Build

Requirements:

- ESP-IDF 6.x installed locally
- ESP32-S3 toolchain installed through ESP-IDF

Run the following commands from an activated `esp-idf` shell.

Build firmware:

```bash
cd ~/work/CardPuterADV/esp-walkie-talkie
idf.py -B build build
```

This uses the default board selection, which is `Cardputer ADV`.

If you want to switch board target interactively:

```bash
cd ~/work/CardPuterADV/esp-walkie-talkie
idf.py -B build menuconfig
idf.py -B build build
```

Use `menuconfig` to switch to `M5Stack CoreS3 SE`.

## Flash

Example:

```bash
cd ~/work/CardPuterADV/esp-walkie-talkie
idf.py -B build -p /dev/ttyACM0 flash monitor
```

## Host Tests

Run the ADPCM and packet round-trip tests on the host:

```bash
cd ~/work/CardPuterADV/esp-walkie-talkie
cmake -S tests -B tests/build
cmake --build tests/build
ctest --test-dir tests/build --output-on-failure
```

The current test coverage includes:

- metadata and partial packet handling
- silence round trip
- sine-wave quality regression
- clipped voice-like signal round trip
- packet loss isolation across packet boundaries
- end-to-end packet encode/decode

## Loopback Test Mode

Enable `CONFIG_WALKIE_LOOPBACK_TEST` to disable radio init and use a local record/playback path instead:

- hold push-to-talk to record about 3 seconds into RAM
- release push-to-talk to play it back locally

This is useful for audio bring-up before raw Wi-Fi is validated.

## Known Limits

- The link broadcasts without discovery or pairing. Only one person should speak at a time.
- RX power saving is not a focus right now; the raw receiver uses promiscuous mode.
- `M5Stack CoreS3 SE` support follows the shared upstream `CoreS3/CoreS3SE` hardware path and should still be treated as bring-up quality until fully validated on hardware.
- The project prefers primary references from `esp-idf` and the official M5 libraries in `refs/` over guesswork when changing low-level drivers.
