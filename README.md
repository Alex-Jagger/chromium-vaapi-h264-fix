# chromium-vaapi-h264-fix

**Does your camera preview move while everyone else sees a frozen frame?**
On some Linux systems with AMD graphics, Chromium can report hardware H.264
encoding and send hundreds of frames that a new WebRTC receiver cannot decode.
This small VA-API proxy repairs one specific cause, an IDR slice appearing
before its SPS and PPS headers.

Use it only if your browser already supports H.264 hardware encoding through
Mesa's `radeonsi` driver. It cannot add codec support or enable acceleration
by itself. If your unmodified browser already sends working video, skip it.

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

**Check the result** with a second participant or the
[optional synthetic WebRTC test](docs/testing.md). A local preview and a
hardware encoder indicator alone cannot verify that a receiver sees motion.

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

Tested with native Chrome and Vivaldi on a Ryzen 7 5700G running Fedora 44.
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
