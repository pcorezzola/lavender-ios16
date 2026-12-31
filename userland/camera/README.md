# userland/camera

Userspace camera bridge between `/dev/lvcam` (SDM660 CAMSS: `OV13855`, `S5KGM1`, `S5K5E8`)
and iOS 16.7.16 `AVFCapture` / `CMCapture` (`AVCaptureFigVideoDevice`, `BWFigVideoCaptureDevice`).

- `lvcam_raw.h`: fast packed MIPI RAW10 -> BGRA8888 debayer (`GRBG` and `BGGR`).
- `lvcam_bridge.m`: prototype dylib (`liblvcam.dylib`) with `/dev/lvcam` capture helper and
  `AVCaptureFigVideoDevice` discovery/torch hooks (logs to `/var/tmp/lvcam_bridge.log`).
- `build.sh`: builds `out/liblvcam.dylib` and `out/lvcam_test` on macOS with Xcode.
