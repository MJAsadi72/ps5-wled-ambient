# PS5 WLED Ambient

[![Release](https://img.shields.io/github/v/release/MJAsadi72/ps5-wled-ambient?sort=semver)](https://github.com/MJAsadi72/ps5-wled-ambient/releases)
[![CI](https://github.com/MJAsadi72/ps5-wled-ambient/actions/workflows/ci.yml/badge.svg)](https://github.com/MJAsadi72/ps5-wled-ambient/actions/workflows/ci.yml)
[![License: GPL-3.0](https://img.shields.io/badge/license-GPL--3.0-blue)](LICENSE)

Console-only **ambilight** for a **jailbroken PS5**: it captures the picture the console's own encoder produces, samples the edges for your LED layout, and streams the colours to **WLED** over DDP. No PC in the loop.

- **Runs on the console** as a payload — same capture path as [Glint](https://github.com/MiladRTX/Glint) and [ps5-hue-ambient](https://github.com/marioRelajao/ps5-hue-ambient)
- **Any layout** up to **512** LEDs: start in any corner, clockwise or counterclockwise — the same options as [Universal Ambient Light](https://github.com/vasmarfas/universal-ambient-light)
- **Built-in Web UI** at `http://<ps5-ip>:8240/` — visual layout editor, colour tuning, start/stop

Design notes and implementation status: [`docs/PLAN.md`](docs/PLAN.md).

## What you need

| | |
|---|---|
| **Jailbroken PS5** | Tested path: firmware **12.70** — run the Glint gate first (step 1 below). Glint is officially tested on 13.60, with community reports on 12.40 |
| **WLED** on the same LAN | DDP port **4048** by default |
| **LED strip** | Any total up to **512** LEDs; the per-side counts must sum to your WLED "Length" |
| **A way to load payloads** | [Payload Manager](https://github.com/itsPLK/ps5-payload-manager), or `nc` / FTP from another machine |

## Install

1. **Glint gate (once):** after jailbreak, load **[Glint](https://github.com/MiladRTX/Glint)** from Home and open `http://<ps5-ip>:7231`. If there is no picture, capture is broken on your firmware — fix that before this project. Reboot before step 2.
2. Install the payload on the console — from **Payload Manager** (recommended) or by hand:

   **Payload Manager (custom source):** in the dashboard, open **Settings** → **Manage Sources** → **Add Source** and add
   ```
   https://raw.githubusercontent.com/MJAsadi72/ps5-wled-ambient/master/payloads.json
   ```
   WledAmbient then appears in the catalog under **Utilities & Tools**, with its version and SHA-256 checksum. Install it from there and optionally add it to **Autoload** so it starts with the manager. The catalog updates itself on every release.

   **By hand:** download **`WledAmbient-<version>-ps5.elf`** from the [latest release](https://github.com/MJAsadi72/ps5-wled-ambient/releases/latest) and verify it against `SHA256SUMS`:
   ```sh
   sha256sum -c SHA256SUMS
   ```
   Then copy it to the console — either with Payload Manager:
   ```
   WledAmbient-<version>-ps5.elf → /data/pldmgr/payloads/local/wledambient/
   ```
   or straight to the ELF loader:
   ```sh
   nc -q0 <ps5-ip> 9021 < WledAmbient-<version>-ps5.elf
   ```
3. From **Home**, load the payload. In Payload Manager's **Active Processes** it is listed as **`WledAmbient.elf`** (the process name must end in `.elf`; no need for "show all system processes" with this build).
4. Open **`http://<ps5-ip>:8240/`** in any browser and do the first-time setup below.

With no WLED IP saved, the payload starts **stopped** and only serves the Web UI. With `auto_start_live=1` (the default) and a WLED IP saved, it starts live right away.

### First-time setup (Web UI)

The layout screen shows a TV and strip preview:

1. Enter your **WLED IP** and the **LED count per side** (top / right / bottom / left — the sum must match your WLED length).
2. Pick the **start corner** — `top_left`, `top_right`, `bottom_left`, `bottom_right`, or `bottom_center` (alias `bottom_middle`) — and the **direction**, `clockwise` or `counterclockwise`, matching where LED 0 physically sits on your strip.
3. **Save**, then **Preview layout**: the strip lights up in solid edge colours so you can check the mapping.
4. **Start ambilight** to begin live capture. **Stop** turns the strip off without exiting the payload.

Tip: [Universal Ambient Light](https://github.com/vasmarfas/universal-ambient-light) on Android/TV can calibrate your setup — copy its WLED IP, colour order and LED counts into the Web UI.

### Everyday use

- **Auto-start:** with `auto_start_live=1` the lights come on as soon as the payload loads. Load it after each jailbreak/reboot, e.g. from Payload Manager.
- **Stop:** the **Stop** button in the Web UI, or upload an empty file to `/data/wled-ambient/stop` (FTP).
- **Config:** `/data/wled-ambient/config.ini` — edit over FTP; changes are picked up every `config_reload_check_seconds` (default 5).
- **Log:** `/data/wled-ambient/log.txt` — status every 30 s, capture stats every 10 s.
- **Do not** run Glint and WledAmbient at the same time (one encoder consumer).

## Configuration

See [`config/wled_ambient.ini.example`](config/wled_ambient.ini.example). Keys match PS4-Ambilight / Universal Ambient Light ideas:

| Section | Important keys |
|---------|------------------|
| `network` | `wled_host`, `wled_port` |
| `layout` | `led_start_corner=bottom_center`, per-side counts, `led_offset`, `scan_depth` |
| `color` | `color_order`, `brightness`, `saturation`, `letterbox` |
| `timing` | `update_frequency_hz`, `smoothing_ms` (both capped at 60 Hz with encoder) |
| `capture` | `capture_height` (720 / 1080 / **1440 experimental**), `sample_hz`, `capture_bitrate`, `capture_audio_drain`, `hfr_off`, `idle_timeout_s` |
| `webui` | `webui_enable`, `webui_port`, `auto_start_live` (begin capture when payload loads) |

## Troubleshooting

- **No picture at all** — run the Glint gate (Install, step 1). If Glint shows no picture on your firmware, WledAmbient cannot capture either.
- **Lights stop mid-game** (Home opened during a game) — Glint-class issue; capture may stop until reboot. The lights idle after `idle_timeout_s` and resume when capture returns.
- **Colours differ from the TV in HDR** — the encoder picture is SDR; the lights follow that, not the TV's HDR tone map.
- **Running a 120 Hz display** — capture is 60 Hz (same as Glint); the payload can turn **120 Hz Output** off while running (`hfr_off=1`, default).

### Lower CPU load

Decode time follows the size of a key picture: bright, detailed scenes make large ones, so the `cpu` at the end of the `status:` lines in `log.txt` rises with them. The `capture:` lines show why: `key pictures … KB avg, … KB max` is what the encoder delivers and `ms last 10 s` is what each one cost.

A third line every 10 s, `cpu: … of a core: capture … | decoder … | main … | webui … | rest …`, splits the payload's processor time between its threads, again as a percentage of one core. The capture thread is split into its steps (`ReadVideo` together with the copy of the picture, `audio`, `key request`, `publish`) and the decoder thread into `decode` and `sampling`, so the line shows which work a change has to target. `system` in it is the part of a thread's time spent in the kernel, in system calls.

The `capture:` lines show what the remote calls into the encoder process cost: `calls cost …% of a core` splits their processor time into `credentials`, `protection`, `ptrace` and `waiting`. Every call has the payload's credentials raised before its requests and put back after, which are system calls; `ptrace` is the requests themselves and `waiting` the time spent asking whether the call has returned. `protection` is the cost of changing a page's protection, which no call needs: the borrowed page is no longer made executable for each call. A line at startup in the injector's own log (`/data/glint/capture.log` on the console) says which of the two ways the calls take: back to an `int3` that already exists in the encoder's code, or to the borrowed page, which is left as it is; for the second it also says what the search for an `int3` in the code found.

Three `[capture]` settings trade quality for CPU. Change one at a time and compare `cpu` at the end of the `status:` lines in `log.txt` (every 30 s; the payload's own processor time, 100 % = one core):

- `capture_bitrate` (default `4000000`, 4 Mbit/s): the size of the picture stream. The payload copies every frame and decodes only key pictures, so a lower rate means a smaller stream to copy and decode. 4 Mbit/s is enough for edge colours at 720p; raise it for 1080p and up, or if dark scenes look blocky in the lights.
- `sample_hz` (default `8`): key pictures decoded per second. Each costs a remote call into the encoder and a software decode, so `4` halves that work and the lights follow scene cuts a little more slowly.
- `capture_audio_drain` (default `1`): the sound is not used, but the encoder's audio is still read after every video frame, at the cost of a remote call each time. `4` reads it every fourth frame, `16` every sixteenth, `0` never. One call after a frame takes one block, which is about how many arrive in that time; the payload reads the queue until it is empty only when it may have fallen behind.

The encoder takes its bitrate once per boot, so reboot after changing `capture_bitrate`. For `capture_audio_drain`, whether the encoder keeps running with fewer reads can only be seen on a console: go up one step at a time (1 → 4 → 16 → 0), reboot between steps, and stay at the last step where capture kept working.

Two things are set in the build, not in the config: the encoder is held to a quantiser of at least 34 (`minqp` in `src/capture_glint.c`; 18 is Glint's value and 35 is what the console's own Remote Play asks for), which keeps key pictures small on bright scenes, and FFmpeg is built with x86 assembly, which makes each decode 7–17 % faster.

## Limits

- **60 Hz** encoder capture (same as Glint). Payload can turn **120 Hz Output** off while running.
- **HDR:** encoder is SDR; colors follow that picture, not the TV's HDR tone map.
- **Home mid-game:** capture may stop until reboot (Glint-class issue); lights idle after `idle_timeout_s`.
- **Firmware:** Glint officially tested on 13.60; community reports on 12.40. **12.70:** use Glint gate on your console.

## Building from source

```sh
export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk   # needs nasm on the build machine
cd ps5-wled-ambient
make deps          # FFmpeg for PS5, once (~minutes)
make               # build/WledAmbient-1.0.0-ps5.elf
make deploy PS5_HOST=192.168.x.x
```

The SDK comes from [ps5-payload-dev/sdk](https://github.com/ps5-payload-dev/sdk) (binary distribution in its releases). `make dist` builds the stripped release ELF plus `SHA256SUMS` into `dist/`.

Host tests (layout math, injector model — no console or SDK needed):

```sh
make -f Makefile.host check
# Full host binary (needs: make -f Makefile.host deps):
make -f Makefile.host deps && make -f Makefile.host
```

### Releases

CI runs the host tests and a full PS5 build on every push and pull request. Pushing a tag **`vX.Y.Z`** that matches `VERSION` in the `Makefile` builds the payload and publishes a GitHub release with `WledAmbient-X.Y.Z-ps5.elf`, `SHA256SUMS`, and the matching section of `CHANGELOG.md` as the release notes. The same run regenerates **`payloads.json`** — the [Payload Manager](https://github.com/itsPLK/ps5-payload-manager) custom-source catalog for that release — attaches it to the release, and keeps the copy on `master` current.

## Related projects

- [PS4-Ambilight](https://github.com/mitchshimy/PS4-Ambilight) — GoldHEN plugin + WLED (PS4)
- [ps5-hue-ambient](https://github.com/marioRelajao/ps5-hue-ambient) — same capture stack, Philips Hue output
- [Glint](https://github.com/MiladRTX/Glint) — encoder reference

## License

GPL-3.0 — see `LICENSE` and `THIRD_PARTY_NOTICES.md`.
