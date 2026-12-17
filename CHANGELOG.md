# Changelog

## 0.1.0

I used this workaround for frozen camera video and missing screen shares
in Microsoft Teams on Linux. It keeps H.264 hardware encoding enabled on
AMD GPUs using Mesa's `radeonsi` driver.

The proxy handles one specific ordering problem. When a keyframe contains
only IDR, SPS and PPS in that order, it moves SPS and PPS ahead of the IDR.
Other layouts pass through unchanged.

I tested Chrome 157 and Vivaldi 8.3 on Fedora 44 with a Ryzen 7 5700G.
In local WebRTC tests at 360p, 720p and 1080p, both browsers decoded every
received frame with the proxy and zero frames without it. See
[the test results and reproduction steps](docs/testing.md).

This is a source-only release. Build against your system's libva headers
with `make` and run `make check`. See the [README](README.md) for how to
try the proxy without installing it.

All code was written by AI (OpenAI Codex). Licensed under GPL-3.0-or-later.
