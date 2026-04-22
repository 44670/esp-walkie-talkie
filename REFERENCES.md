# M5 Cardputer ADV References

## Current Local Workspace

Sibling directories in `../`:

- `M5GFX`
- `M5Unified`
- `esp-tetris`
- `esp-walkie-talkie`

## Official References Prepared Locally

These references were fetched with shallow history:

- `refs/M5Cardputer-UserDemo`
  - source: https://github.com/m5stack/M5Cardputer-UserDemo
  - branch: `CardputerADV`
  - purpose: official Cardputer ADV user demo / hardware evaluation source
- `refs/M5Cardputer`
  - source: https://github.com/m5stack/M5Cardputer
  - purpose: official Arduino driver library for Cardputer and Cardputer-ADV
- `refs/M5_Hardware`
  - source: https://github.com/m5stack/M5_Hardware
  - checkout style: `--depth 1 --filter=blob:none --sparse`
  - sparse path: `Products/K132-Adv_Cardputer-Adv`
  - purpose: official structure files and hardware assets

Local sizes:

- `refs/M5Cardputer-UserDemo`: about `6.0M`
- `refs/M5Cardputer`: about `512K`
- `refs/M5_Hardware`: about `9.4M`

## Official Hardware Test / Factory Demo

The likely official hardware test program is:

- `m5stack/M5Cardputer-UserDemo` on branch `CardputerADV`

Why this is the right reference:

- M5Stack's Cardputer-Adv product page links its "Factory Firmware" to this repo.
- The repo README calls it "Cardputer ADV User Demo".
- The repo description says it is the "M5Cardputer user demo for hardware evaluation."
- The repo README targets `ESP-IDF v5.4.2`.

## Shallow Clone Commands

### Main official demo

```bash
git clone --depth 1 --branch CardputerADV \
  https://github.com/m5stack/M5Cardputer-UserDemo.git
```

### Official board library

```bash
git clone --depth 1 https://github.com/m5stack/M5Cardputer.git
```

### Official hardware files, minimized checkout

```bash
git clone --depth 1 --filter=blob:none --sparse \
  https://github.com/m5stack/M5_Hardware.git
git -C M5_Hardware sparse-checkout set Products/K132-Adv_Cardputer-Adv
```

## Demo Dependency Pins

From `refs/M5Cardputer-UserDemo/repos.json`:

- `M5GFX` -> branch/tag `0.2.15`
- `M5Unified` -> branch/tag `0.2.10`
- `mooncake` -> `v2.2.0`
- `mooncake_log` -> `v1.3.0`
- `smooth_ui_toolkit` -> `v2.4.0`

These can also be shallow-cloned if you want a fully pinned local mirror.

### Optional pinned shallow clones

```bash
git clone --depth 1 --branch 0.2.15 https://github.com/m5stack/M5GFX.git
git clone --depth 1 --branch 0.2.10 https://github.com/m5stack/M5Unified.git
git clone --depth 1 --branch v2.2.0 https://github.com/Forairaaaaa/mooncake.git
git clone --depth 1 --branch v1.3.0 https://github.com/Forairaaaaa/mooncake_log.git
git clone --depth 1 --branch v2.4.0 https://github.com/Forairaaaaa/smooth_ui_toolkit.git
```

## Existing Local Mismatch

Your sibling repos are newer than the demo's pins:

- `../M5GFX` is at `0.2.19`, while the demo pins `0.2.15`
- `../M5Unified` is at `0.2.13`, while the demo pins `0.2.10`

That may still work, but it is not the exact upstream demo baseline.

## Source Links

- Product page: https://docs.m5stack.com/en/core/Cardputer-Adv
- Factory firmware reference: https://github.com/m5stack/M5Cardputer-UserDemo/tree/CardputerADV
- Driver library: https://github.com/m5stack/M5Cardputer
- Hardware files: https://github.com/m5stack/M5_Hardware/tree/master/Products/K132-Adv_Cardputer-Adv/Structures
- M5Burner docs: https://docs.m5stack.com/en/uiflow/m5burner/intro
