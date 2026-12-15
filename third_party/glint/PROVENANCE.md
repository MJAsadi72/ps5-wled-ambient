# Vendored from Glint

Files in this folder are copied from Glint by MiladRTX. `capture_ps5.c`, `inject.c`, `inject.h` and `glint.h` carry local changes, listed under [Local modifications](#local-modifications):

- Repository: https://github.com/MiladRTX/Glint
- Commit: `e555d23` (Glint 1.3, 31 Oct 2026)
- License: GNU GPL v3.0 (see `LICENSE`)

| File | Upstream path |
|---|---|
| `capture_ps5.c` | `payload/src/capture_ps5.c` |
| `inject.c` | `payload/src/inject.c` |
| `inject.h` | `payload/src/inject.h` |
| `glint.h` | `payload/include/glint.h` |

They drive the console's H.264 encoder (libSceAvcap2) from inside the
`SceRemotePlay` process through a ptrace trampoline. This project does not
use Glint's HTTP server: `src/capture_glint.c` implements the small set of
`sl_*` functions the capture backend calls (stream start, publish H.264,
keyframe requests, notifications) and turns the encoded frames into pixels.

Glint's capture log still goes to `/data/glint/capture.log`.

Glint documents that this capture path has only been tested on firmware 13.60,
works only while the console outputs 60 Hz, and that the capture approach was
learned from PBS Studio by seregonwar.

## Local modifications

`capture_ps5.c`, `inject.c`, `inject.h` and `glint.h` differ from the upstream
files:

- `capture_ps5.c`: adds 720p and 1440p (experimental) capture profiles next to
  Glint's 1080p, tries several OpenVideo configurations at startup with a 1080p
  fallback, and resets capture state in `sl_capture_start()` / `sl_capture_stop()`
  so capture can be stopped and started again. Each profile puts the
  resolution class of its height into the OpenVideo request (3 for 720p, 4
  for 1080p, 5 for 1440p), the field PBS-Payload and ps5-web-stream use to
  select the picture size. Glint's request has the fixed value 4 there, which
  asks for 1080p. It also counts frames, audio
  drains and `ReadVideo` wait times for `sl_capture_get_counts()`, drains the
  audio every `sl_opts.audio_drain` video frames instead of after each one, and
  with `SL_AMBIENT` defined no longer copies the PCM out of the target process.
- `inject.c`: with `SL_AMBIENT` defined, `wait_stop_sig()` polls at a coarser
  interval once a call blocks, which saves CPU while waiting on `ReadVideo`.
  `inj_call_fast()` raises the payload's ptrace credentials once for its setup
  requests and once for its teardown, instead of around every single request,
  and retries a failed credential restore. `inj_call_wait()` is the same call
  with an expected duration: the first poll for the result is delayed by that
  much. `sl_inject_get_counts()` reports the ptrace requests, credential
  changes and polls made.
- `capture_ps5.c` passes that expected duration for `ReadVideo`: how long the
  previous calls took, less a margin.
- `inject.h`, `glint.h`: declare the counter function and `inj_call_wait()`,
  and `glint.h` adds `audio_drain` to `sl_options`.
