# How the proxy works

A fresh H.264 decoder needs the sequence and picture parameter sets (SPS
and PPS) before decoding the initial IDR picture that references them.
In the affected [Chromium encoder](https://chromium.googlesource.com/chromium/src/+/refs/heads/main/media/gpu/vaapi/h264_vaapi_video_encoder_delegate.cc),
the packed slice header is queued before the packed parameter sets.
Mesa radeonsi can preserve that order. Other drivers may reorder the data,
which can hide the problem. [libva recommends bitstream order](https://github.com/intel/libva/pull/902).

The proxy loads Mesa with `dlopen` and intercepts selected functions in
`VADriverVTable`. Configuration, context and buffer IDs identify H.264
encoding output. The input passed to `vaRenderPicture` is unchanged.
When the browser maps a tracked coded buffer, the proxy looks for exactly
three Annex B NAL units and rotates whole units in a private copy.

```text
Mesa output          IDR (5)   SPS (7)   PPS (8)
Browser receives     SPS (7)   PPS (8)   IDR (5)
```

The parser checks delimiters and NAL types without decoding payloads.
It supports three- and four-byte start codes, including those split
across linked segments. It preserves byte counts and clears the single-NAL
segment hint when rewriting. Repeated mappings share a copy until final
unmap. Extra units, multi-slice frames, buffers over 32 MiB, more than
16 segments and unsupported layouts pass through.

## Driver selection

1. The build reads `driverdir` from `pkg-config --variable=driverdir libva`.
   If a `radeonsi_drv_video.so` exists in the sibling directory with suffix
   `-freeworld`, that variant takes precedence. Use `BACKEND` to override
   the selection with an absolute path to a trusted driver. Keep Mesa's
   stable filename rather than a versioned libgallium target.
2. At launch, `LIBVA_DRIVERS_PATH` points libva to the directory containing
   the proxy. This replaces the normal search path for the process.
   On hybrid systems select the AMD GPU in the browser. Forcing a driver
   name cannot change which hardware the browser opens.
3. The proxy opens the compiled-in backend and requires a matching VA
   driver initialization symbol. Rebuild with `make clean` followed by
   `make check` after changing libva headers or the backend ABI.

To check the load path, run `LIBVA_DRIVERS_PATH="$PWD/build" vainfo` on
the AMD display. Look for `AMD-H264-FIX`, `event=loaded` and an H.264
encoding entry point. In browser stderr, `event=headers-reordered`
indicates an actual correction. Counters reflect buffer mappings, which
can outnumber encoded frames. The proxy logs no video bytes.

## Packaging

```sh
make BACKEND=/absolute/target/path/to/radeonsi_drv_video.so
make check
make install PREFIX=/usr DESTDIR="$PWD/build/stage"
```

The default prefix is `/usr/local`. Set `LIBDIR` to override `PREFIX/lib`.
The private subdirectory is always `chromium-vaapi-h264-fix`. Use the
same arguments for `make uninstall`. The install rule replaces the library
by rename so existing mappings remain valid. Restart the browser to load
a new build. Package the license with any distribution.

The target driver can be absent from the build host. Unit tests use
mock driver operations. Select the target path explicitly when packaging
on a different system. Use a clean build when changing compiler flags.
