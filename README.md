# chromium-vaapi-h264-fix

I ran into this problem using Microsoft Teams in Chrome on Fedora 44 with
a Ryzen 7 5700G. With hardware H.264 encoding enabled, my camera preview
looked fine and Teams reported that it was sending video. The other
participant saw one frozen frame from my camera and never saw my screen
share. Both worked when I switched to software encoding.

On this setup, Chromium and Mesa's `radeonsi` driver produced H.264 video
with the first keyframe (IDR) before the headers needed to decode it
(SPS and PPS). This VA-API proxy moves those headers ahead of the IDR
without re-encoding the video. That fixed both the camera and screen
sharing in my Teams call.

Given the limited upstream attention [this issue](https://issues.chromium.org/issues/574768145)
has received so far, and [Chromium's official stance on Linux VA-API support](https://chromium.googlesource.com/chromium/src/+/refs/heads/main/docs/gpu/vaapi.md#vaapi-on-linux),
I decided to share the workaround I've been using myself.

**All code in this repository was written by AI (OpenAI Codex).**

## Build and try it

Use GNU Make, a C11 compiler, pkg-config and libva development headers.
The driver and headers should come from the same system. Run these commands
from the repository root.

```sh
make
make check
```

Check the **Mesa backend** path printed by the build. It must point to the
real H.264-capable Mesa driver. To change it, use
`make BACKEND=/absolute/path/to/radeonsi_drv_video.so`. The build remembers
that choice until `make clean`.

Fully quit the browser, including background processes. Set `browser` to its
executable name or path and keep your usual video acceleration flags.

```sh
browser=chromium
LIBVA_DRIVERS_PATH="$PWD/build" "$browser" --enable-features=AcceleratedVideoEncoder
```

The proxy activates when loaded. The environment setting applies only to this
process and its children. Existing browser processes can silently reuse the
old driver. Keep the override out of your global environment.

Ask another participant to confirm they can see motion, or run the
[local WebRTC test](docs/testing.md).

## Install or remove

```sh
make install PREFIX="$HOME/.local"
LIBVA_DRIVERS_PATH="$HOME/.local/lib/chromium-vaapi-h264-fix" "$browser" --enable-features=AcceleratedVideoEncoder
```

The only installed file is `radeonsi_drv_video.so` in the private directory
above. Never replace the driver in your system's DRI directory.
To stop using the proxy, quit the browser and relaunch without the override.
Remove the installed copy with `make uninstall PREFIX="$HOME/.local"`.

## Scope

The local WebRTC test reproduced the problem in both Chrome and Vivaldi.
The proxy requires a working H.264 hardware encoder on Mesa `radeonsi`.
Other Chromium builds may work if they load the system libva driver.
Flatpak and Snap packages may use a different driver stack or lack access
to the library. Keep the browser sandbox enabled.

- [Test procedure and results](docs/testing.md)
- [How the fix works, driver selection and packaging](docs/technical-details.md)
- [Chromium issue](https://issues.chromium.org/issues/574768145) · [Reproducer](https://issues.chromium.org/issues/585794850) · [libva guidance](https://github.com/intel/libva/pull/902)

After a browser or driver update, retest without the proxy. Retire the
workaround when the system driver alone produces working video.

## License

[GNU GPL version 3 or later](LICENSE) (`GPL-3.0-or-later`).
