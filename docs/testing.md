# Does the workaround help on your machine?

The important measurement is **frames decoded by the receiver**. A local
camera preview can look fine even when nobody else can see you.

## Compare the real driver with the proxy

Run `make check` first. The optional browser test requires Node.js 22.4+
with the built-in WebSocket API and an active graphical session. It opens
a disposable profile, sends a moving canvas through two local WebRTC peers
and prints a table. No npm packages, account, meeting or camera are needed.
Leave the test window visible until it closes, about 30 seconds per run.

Use a native browser executable or a launcher that replaces itself with
the browser process. Supply the same browser and acceleration flags to
both runs. This shell example reads the path chosen by Make so the control
uses the very same Mesa driver that the proxy wraps.

```sh
browser=chromium
backend=$(cut -d '"' -f 2 build/backend.h)
LIBVA_DRIVERS_PATH="$(dirname "$backend")" node tests/webrtc.mjs "$browser" --enable-features=AcceleratedVideoEncoder
LIBVA_DRIVERS_PATH="$PWD/build" node tests/webrtc.mjs "$browser" --enable-features=AcceleratedVideoEncoder
```

If you use a custom driver filename, the control directory must expose
that driver under the name `radeonsi_drv_video.so`. The proxy itself opens
the exact file configured at build time.

Read the **encoder**, **keyframe** and **decoded** columns together.

| Observation | Interpretation |
| --- | --- |
| VA-API, `5,7,8`, frames received but zero decoded | Matches the original failure |
| VA-API, `7,8,5`, decoded close to received | The receiver is decoding hardware-encoded video |
| OpenH264 or another software encoder | The VA-API path was not exercised |
| No received frames | Investigate the loopback connection or encoder before blaming header order |
| A different NAL sequence | Outside the scope of this fix |

Exit 0 means every requested resolution produced VA-API video with the
expected order and at least one decoded frame. Compare the counts and
freezes to judge continuity. Exit 1 indicates the broken order or received
frames with zero decoded. Exit 2 indicates inconclusive results or setup
failure. A freeze count of zero means little if decoding never started.

## Local 0.1.0 candidate results

Fedora 44, Ryzen 7 5700G, Mesa freeworld 26.2.6 and libva 2.23.0.
Each cell shows decoded / received over eight seconds. Both browsers
reported `VaapiVideoEncodeAccelerator` with both drivers.

| Browser | Driver | First keyframe | 360p | 720p | 1080p |
| --- | --- | --- | ---: | ---: | ---: |
| Vivaldi 8.3.4191.52 | Mesa | 5,7,8 | 0/172 | 0/239 | 0/239 |
| Vivaldi 8.3.4191.52 | Proxy | 7,8,5 | 223/223 | 235/235 | 189/189 |
| Chrome 157.0.8103.78 | Mesa | 5,7,8 | 0/156 | 0/109 | 0/8 |
| Chrome 157.0.8103.78 | Proxy | 7,8,5 | 240/240 | 240/240 | 240/240 |

Both runs per browser used these flags. The render node was the AMD GPU
on this machine. Check your own device before selecting a node.

```text
--ozone-platform=wayland --use-gl=angle --use-angle=gl
--render-node-override=/dev/dri/renderD128 --enable-features=AcceleratedVideoEncoder
```

These are short functional tests. For a real call, have another participant
verify sustained motion in both the camera and the shared window. When
reporting results, include browser, GPU, Mesa and libva versions plus the
table. Omit private meeting details, browser profiles, SDP and recordings.
