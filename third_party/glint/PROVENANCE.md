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
  drains and `ReadVideo` wait times for `sl_capture_get_counts()`, and drains
  the audio every `sl_opts.audio_drain` video frames instead of after each
  one. A due drain reads one block of the encoder's audio; it reads the queue
  until it is empty only when the queue may have fallen behind (after a drain
  was skipped, when a drain is due after several frames, or when more time has
  passed since the count started than the blocks read account for), as
  decided by `sl_audio_drain_begin()` and `sl_audio_drain_end()` in `glint.h`.
  With `SL_AMBIENT` defined it no longer copies the PCM out of the target
  process.
- `inject.c`: with `SL_AMBIENT` defined, `wait_stop_sig()` polls at a coarser
  interval once a call blocks, which saves CPU while waiting on `ReadVideo`.
  `inj_call_fast()` raises the payload's ptrace credentials once for its setup
  requests and once for its teardown, instead of around every single request,
  and retries a failed credential restore. `inj_call_wait()` is the same call
  with an expected duration: the first poll for the result is delayed by that
  much. `sl_inject_get_counts()` reports the ptrace requests, credential
  changes and polls made, and the CPU time of the parts of the sampled calls.
- `inject.c` reads what does not change once, not for every call (local
  modification): the payload's own authid and caps. Every call puts the
  credentials back. A call whose credentials could not be given back makes
  the next call refuse if it has not read the payload's own credentials
  yet, rather than take the debugger's for them.
- `inject.c`, `inject.h`: the target returns from a call to an int3 in its
  own code where one is found (`find_code_trap()`; `code_trap` and
  `code_trap_none` in `sl_inject`), in the pages around the first function
  called. Every page is read; a byte is only taken from a page the kernel
  reports as mapped and not writable. When `probe_fn` is set before the
  first call (the capture sets the target's `getpid`), each byte found is
  tried with a call of that function: a stop at the byte means the page
  cannot be run; the call is dropped, the target resumes where it was
  without the signal and the next page is tried. Without `probe_fn`, only a
  page the kernel reports as executable is used, untried. Nothing is then
  written to the target but the return address on its stack.
- `inject.c`: where no such byte can be used, the calls return to the
  scratch window as in upstream, but the window is not made executable
  (`scratch_trap_fault` in `sl_inject`): code cannot be run from it, so
  the target stops at the return address with a fault, and that stop ends
  the call. The first call through the window writes an int3 there, as
  upstream does, and puts it back; if the int3 ran instead, one is written
  for every call. No page's protection is changed by a call, which is
  what upstream does for each: `capture_ps5.c` logs which of the two ways
  the calls take and what the search found.
- `capture_ps5.c` passes that expected duration for `ReadVideo`: how long the
  previous calls took, less a margin.
- `capture_ps5.c` registers the capture thread at start and adds the CPU
  time of each step of its loop (key picture request, `ReadVideo` with the
  copy of the picture, publishing it, draining audio) through
  `sl_cpu_thread_attach()`, `sl_cpu_thread_ns()` and `sl_cpu_stage_add()`,
  for the payload's periodic CPU breakdown.
- `inject.h`, `glint.h`: declare the counter function and `inj_call_wait()`,
  `glint.h` adds `audio_drain` to `sl_options`, `sl_audio_drain` and its two
  functions, and the CPU time of the remote calls' parts to
  `sl_capture_counts`, and declares the three CPU time functions next to the
  `SL_CPU_CAP_*` steps.
- `tests/test_inject.c` (outside this folder) runs `inject.c` on the host
  against a model of the target process and of the kernel calls it makes
  (`tests/fake_ps5/` stands in for the console's headers), and checks that
  every kind of call, also a failed one, leaves the target's registers and
  memory, the payload's credentials and the window's protection as they were.
  `make -f Makefile.host check` runs it.
