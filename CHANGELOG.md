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