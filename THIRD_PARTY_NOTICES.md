# Third-party code

| Component | License | Where |
|---|---|---|
| Glint encoder backend (MiladRTX) | GPL-3.0 | `third_party/glint/` |
| FFmpeg (libavcodec, libavutil) | LGPL-2.1+ | `scripts/build-ffmpeg.sh` |
| ps5-payload-sdk runtime | see SDK | https://github.com/ps5-payload-dev/sdk |
| ps5-hue-ambient / ps5-wled-ambient capture glue | GPL-3.0 | `src/capture_*.c`, `src/h264dec.c`, `src/hfr.c` (adapted) |
| PS4-Ambilight DDP sender | GPL-3.0 | `src/ddp.c` (adapted from companion-app) |

Glint credits PBS Studio for the capture approach. `src/hfr.c` follows Glint's 120 Hz handling.

The project is distributed under GPL-3.0 (`LICENSE`).