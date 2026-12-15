# PS5 WLED Ambient

Design and implementation status: [`docs/PLAN.md`](docs/PLAN.md).

Console-only ambilight for a **jailbroken PS5**: captures the system encoder picture (same path as [Glint](https://github.com/MiladRTX/Glint) and [ps5-hue-ambient](https://github.com/marioRelajao/ps5-hue-ambient)), samples your **per-edge LED layout**, and streams to **WLED over DDP**. No PC in the loop.

Pairs with [Universal Ambient Light](https://github.com/vasmarfas/universal-ambient-light) on Android/TV for calibration: copy your WLED IP, color order, and LED counts into this project’s config (or use the built-in Web UI).

## What you need

- Jailbroken PS5 (tested path: **firmware 12.70** — run the [Glint](https://github.com/MiladRTX/Glint) gate test first on your FW)
- WLED on the same LAN (DDP port **4048** by default)
- LED layout: any total up to **512** LEDs (`led_count_top/right/bottom/left` must sum to WLED length)
- **Start anywhere on the frame**: `led_start_corner` = `top_left`, `top_right`, `bottom_left`, `bottom_right`, or `bottom_center` (alias `bottom_middle`), with `led_direction` = `clockwise` or `counterclockwise` — same options as Universal Ambient Light
- Linux build host with [PS5 payload SDK](https://github.com/ps5-payload-dev/sdk)

## Quick start (console)

1. **Glint gate (once):** After jailbreak, load **Glint** from Home, open `http://<ps5-ip>:7231`. If there is no picture, fix capture before this project. Reboot before step 2.
2. Build and send the ELF (see [Build](#build)), or copy from a release.
3. From **Home**, load **`WledAmbient-1.0.0-ps5.elf`**. With no WLED IP saved it starts **stopped** and the Web UI stays up; with `auto_start_live=1` (the default) and a WLED IP saved, it starts live right away.
4. Open **`http://<ps5-ip>:8240/`** — set WLED IP and LED counts on the layout screen, **Save**, then **Preview layout** (solid edge colours) or **Start ambilight** (live capture). **Stop** turns the strip off without exiting the payload.

### Web UI

Visual layout editor (TV + strip preview): corner start, per-side LED counts, direction, offset, and colour tuning. Status shows `stopped`, `layout_test`, or `live`.

Config file path: `/data/wled-ambient/config.ini`  
Log: `/data/wled-ambient/log.txt`  
Stop: upload an empty file to `/data/wled-ambient/stop` (FTP)

### Payload Manager

- `WledAmbient-1.0.0-ps5.elf` → `/data/pldmgr/payloads/local/wledambient/`
- **Active Processes** lists the running payload as **`WledAmbient.elf`** (process name must end in `.elf` for [Payload Manager](https://github.com/itsPLK/ps5-payload-manager); no need for “show all system processes” when this build is loaded).

Or: `nc -q0 <ps5-ip> 9021 < WledAmbient-1.0.0-ps5.elf`

**Do not** run Glint and WledAmbient at the same time (one encoder consumer).

## Build

```sh
export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk   # needs nasm on the build machine
cd ps5-wled-ambient
make deps          # FFmpeg for PS5, once (~minutes)
make               # build/WledAmbient-1.0.0-ps5.elf
make deploy PS5_HOST=192.168.x.x
```

Host tests (layout math, no console):

```sh
make -f Makefile.host check
# Full host binary (needs: make -f Makefile.host deps):
make -f Makefile.host deps && make -f Makefile.host
```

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

Live reload: change `config_reload_check_seconds` (default 5).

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
- **HDR:** encoder is SDR; colors follow that picture, not the TV’s HDR tone map.
- **Home mid-game:** capture may stop until reboot (Glint-class issue); lights idle after `idle_timeout_s`.
- **Firmware:** Glint officially tested on 13.60; community reports on 12.40. **12.70:** use Glint gate on your console.

## Related projects

- [PS4-Ambilight](https://github.com/mitchshimy/PS4-Ambilight) — GoldHEN plugin + WLED (PS4)
- [ps5-hue-ambient](https://github.com/marioRelajao/ps5-hue-ambient) — same capture stack, Philips Hue output
- [Glint](https://github.com/MiladRTX/Glint) — encoder reference

## License

GPL-3.0 — see `LICENSE` and `THIRD_PARTY_NOTICES.md`.