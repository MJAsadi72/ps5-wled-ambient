# PS5 WLED Ambient — plan & status

Saved from the approved design (Dec 2025). This document is the in-repo source of truth; the Cursor plan file is not updated from here.

## Goal

Console-only ambilight for a **jailbroken PS5** (target **FW 12.70**, **60 Hz** TV): **WLED via DDP**, no PC in the loop. Uses **`libSceAvcap2`** (Glint backend) → **H.264** IDR decode → per-LED edge sampling → DDP.

Complements [Universal Ambient Light](https://github.com/vasmarfas/universal-ambient-light) (calibration / camera sources) and is unrelated to [PS4-Ambilight](../PS4-Ambilight) (GoldHEN + Gnm hooks).

## Architecture

```
libSceAvcap2 (Glint) → H.264 IDR (~sample_hz/s) → FFmpeg decode (YUV)
  → sampler.c (per LED, letterbox) → color.c → UDP DDP → WLED
```

- **Codec:** **H.264 only** for v1 (HEVC possible on PS5 via Avcap2 elsewhere; not used here).
- **LED count:** universal up to **512** (`WA_MAX_LEDS`); four side counts must sum to WLED length.
- **Start position:** any UAL corner — `top_left`, `top_right`, `bottom_left`, `bottom_right`, `bottom_center` (`bottom_middle` alias), `clockwise` / `counterclockwise`.
- **Web UI:** `http://<ps5-ip>:8240/` — edit config + trigger layout test (not a `.pkg` app).

## Deliverables

| Artifact | Role |
|----------|------|
| `WledAmbient-1.0.0-ps5.elf` | Full capture pipeline; layout test runs from the Web UI |

Data on console: `/data/wled-ambient/` (`config.ini`, `log.txt`, `stop`).

## Implementation checklist

| Phase | Item | Status |
|-------|------|--------|
| A | Repo, GPL-3.0, Glint vendored, FFmpeg build scripts | Done |
| B | DDP, config.ini, led_layout, layout test | Done |
| B | Web UI (plan iteration) | Done |
| C | capture_glint + h264dec + capture_test/file | Done |
| C | Host `test_led_layout` | Done |
| C | Host fake Glint backend (`tests/fake_glint_backend.c`) | Done |
| D | sampler, color, main loop, live ELF | Done |
| E | README 12.70 / Glint gate / UAL | Done |
| — | GitHub Actions (host `check` only) | Done |
| — | Hardware validation on 12.70 | **User** |

### Host fake capture (optional)

```sh
make -f Makefile.host deps
scripts/gen-test-h264.sh
export WA_FAKE_H264=build-host/test.h264
# Edit config: capture=glint, wled_host=…
./build-host/wled-ambient-fakeconsole --live --seconds 5
```

## On-console procedure

1. Glint gate: `http://<ps5>:7231` → reboot.
2. Config via FTP or Web UI (`8240`).
3. Load `WledAmbient-1.0.0-ps5.elf` from Home.
4. Web UI (`8240`): **Preview layout** to verify the strip, then **Start ambilight** with a game at 60 Hz.
5. Do not run Glint and WledAmbient together.

## Non-goals (v1)

- HEVC / HDR sampling (encoder path is SDR H.264).
- PS5 `.pkg` settings app (Web UI + ini instead).
- GoldHEN-style per-game PRX injection.
- 120 Hz capture while encoder locked to 60 Hz class behaviour.

## Success criteria

1. Test ELF: all LEDs follow layout test in correct wire order.
2. Live ELF on 12.70: edge colours track picture ~12–20 Hz for 30+ minutes.
3. `make -f Makefile.host check` passes.

## References

- [Glint](https://github.com/MiladRTX/Glint) — encoder backend
- [ps5-hue-ambient](https://github.com/marioRelajao/ps5-hue-ambient) — capture glue template
- PS4-Ambilight `companion-app/source/ddp.c` — DDP wire format