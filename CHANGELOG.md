# Changelog

## 1.0.1 (2026-12-18)

- Payload Manager custom source: every release publishes a `payloads.json`
  catalog (name, version, download URL, SHA-256 checksum) as a release asset
  and keeps the copy on `master` current, so the payload can be installed
  and updated from the console by adding
  `https://raw.githubusercontent.com/MJAsadi72/ps5-wled-ambient/master/payloads.json`
  in Payload Manager under Settings → Manage Sources.

## 1.0.0 (2026-12-18)

- Initial PS5 payload: H.264 capture (Glint `libSceAvcap2`), per-LED sampling, WLED DDP.
- Universal layout: all UAL start corners, up to 512 LEDs.
- Web UI on port 8240 for config and layout test.
- `WledAmbient-1.0.0-ps5.elf` — layout test included, no separate test ELF.
- `log.txt` gains a capture line every 10 s (frames/s, remote calls, ptrace steps,
  credential changes, polls, audio drains, `ReadVideo` wait, payload CPU), and
  the 30 s `status:` line ends with the payload CPU. Use them to compare settings.
- Lower CPU load: a remote call into the console's encoder process takes a
  quarter of the kernel calls it used to (25 instead of 91 when measured in a
  host simulation of the injector), because the payload now raises its ptrace
  credentials once per group of requests instead of once per request.
- New setting `capture_audio_drain` (`[capture]`, default 1): the encoder's
  audio is drained every N video frames instead of after each one; 0 never
  drains it. The ambient light does not use the sound, so this only changes
  how often the payload reads and discards it. The audio is no longer copied
  out of the encoder process.
- Lower CPU load while waiting for a frame: the capture loop tells the
  injector how long `ReadVideo` usually takes, and the injector sleeps through
  most of that before it starts polling (9 polls down to 3 for a call blocking
  for 15 ms, measured in the host simulation of the injector). A frame can
  now be taken up to about 14 ms later than before, at most, right after the
  usual call duration changes.
- Default `capture_bitrate` lowered from 10 Mbit/s to 4 Mbit/s, enough for
  edge colours at 720p. An existing `config.ini` keeps the value it has.
  README gains a "Lower CPU load" section for `capture_bitrate`, `sample_hz`
  and `capture_audio_drain`.
- Lower CPU load on bright scenes: the encoder is held to a quantiser of at
  least 34 (`minqp` in `src/capture_glint.c`; 18 was Glint's value and 35 is
  what the console's own Remote Play asks for). Decode time follows the size of
  a key picture, and bright, detailed scenes make large ones. In a host test
  (x264, three photographs) key pictures were a quarter to a tenth of their
  size at 18 and decoded 1.1 to 1.5 times faster than at 30, with the mean
  colour of LED-sized boxes within 0.82 of 255 levels of the 18 pictures.
- Lower CPU load per decode: FFmpeg for the PS5 is built with x86 assembly,
  7–17 % faster on three photographs in a host test with the console
  toolchain's compiler version. The build machine needs `nasm`.
  `make deps` rebuilds FFmpeg when `scripts/build-ffmpeg.sh` changes.
- `capture_height=720` now asks the encoder for 720p. The OpenVideo request
  carries the resolution class of the configured height (3 for 720p, 4 for
  1080p), the field that selects the picture size in the request records of
  PBS-Payload and ps5-web-stream. Every profile asked for the 1080p class
  before, so the encoder delivered 1080p pictures for a 720p setting.
- `log.txt` shows what drives the CPU: the `capture:` lines give the average
  and largest key picture (`key pictures … KB avg, … KB max`) and the decode
  time over the last 10 s, a line names the sizes when the encoder delivers
  pictures of another size than the one asked for, and a `cpu:` line every
  10 s splits the payload's processor time between its threads and the steps
  of the capture thread, with the part spent in the kernel for each thread.
- Lower CPU load in the capture thread: a remote call into the encoder
  process makes fewer system calls, which was nearly all of that thread's
  time. The payload's own credentials are read from the kernel once, not
  for every call; a call that returns at once (the key picture request, an
  audio read) opens one credential window instead of two; and the picture
  is copied out inside the `ReadVideo` call instead of through a window of
  its own. In the host test of the injector, a video frame (key picture
  request, picture with its copy, one audio read) now changes the
  credentials 16 times and the page protection not at all, and reads
  neither from the kernel again. While the target runs a call that is
  expected to return at once, the payload's credentials stay raised for at
  most 50 ms; a call that takes longer is handled like any other.
- Lower CPU load in the capture thread: a remote call no longer makes the
  borrowed page executable, which upstream did for every call and put
  back after it. On the console a change of protection cost about 57 us
  against 15 us for a ptrace request. Where the encoder's code holds an
  `int3` near the first function called, the target returns to it, and a
  call writes nothing to the target but the return address on its stack.
  The `int3` is looked for once, and each one found is tried with a call
  of the target's `getpid` before the calls rely on it; a page the kernel
  reports as writable is never used. If none can be used, the target
  returns to the borrowed page all the same, without the page being made
  executable: code cannot be run from it, so the target stops at the
  return address with a fault, which ends the call as an `int3` would.
  In the host test of the injector, a video frame now makes 25 ptrace
  requests instead of 34 and no change of page protection. A line at
  startup in the injector's own log (`/data/glint/capture.log`) says
  which of the two ways the calls take and what the search found.
- The encoder's audio is read once after a frame instead of until its queue
  is empty, which cost a second remote call for almost every frame. The
  queue is still read until it is empty when it may have fallen behind.
- `capture:` lines in `log.txt` add `calls cost …% of a core`: the processor
  time of the remote calls, split into credentials, protection, ptrace
  requests and waiting, counted on one call in sixteen. The `cpu:` line
  counts the copy of the picture as part of `ReadVideo`.
- New host test for the injector (`tests/test_inject.c`, run by
  `make -f Makefile.host check`): the injector, which only runs on the
  console, is run against a model of the target process and of the kernel
  calls it makes. It checks that after every kind of call, also a failed or
  interrupted one, the target's registers and memory, the payload's
  credentials and the protection of the borrowed page are as they were, and
  how many kernel calls each kind of call makes.