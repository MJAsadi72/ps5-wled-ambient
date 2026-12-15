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
- Lower CPU load per decode: FFmpeg for the PS5 is built with x86 assembly,
  7–17 % faster on three photographs in a host test with the console
  toolchain's compiler version. The build machine needs `nasm`.
  `make deps` rebuilds FFmpeg when `scripts/build-ffmpeg.sh` changes.