# Changelog

## 1.0.0 (unreleased)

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