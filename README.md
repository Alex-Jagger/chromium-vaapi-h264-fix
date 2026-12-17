# VA-API H.264 workaround for AMD on Linux

Some Chromium-based browsers using Mesa radeonsi send an H.264 keyframe
before its decoder configuration. The sender reports healthy hardware
encoding while a WebRTC receiver sees frozen or missing video.

This experimental VA-API proxy recognizes exactly three Annex B NAL units
in the order IDR, SPS, PPS (5, 7, 8). It returns a copy ordered SPS, PPS,
IDR (7, 8, 5), preserving the bytes of each unit. Other layouts pass through.

## Build and test

The current source targets Fedora x86-64 with GCC, libva development headers
and the RPM Fusion driver at `/usr/lib64/dri-freeworld/radeonsi_drv_video.so`.
That path is compiled into the proxy. Check it before use.

```sh
./build.sh . build
```

The script runs unit tests and optionally Valgrind. Use a new output directory
for each rebuild. Rebuild after libva ABI changes.

## Try a separate browser process

From this directory, use a temporary profile so an existing browser process
cannot silently take over the launch. Use only a build you trust.

```sh
profile=$(mktemp -d) || exit 1
LIBVA_DRIVER_NAME=radeonsi LIBVA_DRIVERS_PATH="$PWD/build" AMD_H264_FIX=1 \
  vivaldi-stable --user-data-dir="$profile" --ozone-platform=wayland \
  --use-gl=angle --use-angle=gl --enable-features=AcceleratedVideoEncoder \
  --enable-logging=stderr
```

Check stderr for `AMD-H264-FIX` and `headers-reordered` during a hardware
H.264 call. Confirm motion at the receiver. Hardware selection depends on
the browser and GPU. Exit the test browser to stop using the proxy. The
temporary profile remains on disk. No system driver changes are required.

## Evidence and scope

Earlier tests on a Ryzen 7 5700G with Fedora 44 verified Chrome in Teams
and Vivaldi 8.3 in synthetic WebRTC loopback at 360p, 720p and 1080p.
The Vivaldi hardware tests explicitly selected the AMD render node and
overrode the GPU blocklist. The example above leaves those choices to the
browser. Other browsers and distributions remain unverified.

See [Chromium 574768145](https://issues.chromium.org/issues/574768145),
[the reproducer](https://issues.chromium.org/issues/585794850) and
[libva header ordering guidance](https://github.com/intel/libva/pull/902).
