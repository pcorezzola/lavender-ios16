# Native camera (mediaserverd / Camera.app) on lavender

Status 2026-12-31: Camera.app opens with its UI. No preview yet. LavCamera (`/dev/lvcam`) is the working camera.

## Phone-side changes (not files of the image)

Apply with `python -I tools/camera-native-setup.py` (`--restore` undoes them; originals are kept as `*.lavbak`).

| File on the phone | Change | Why |
| --- | --- | --- |
| `MediaToolbox.framework/D22/SubServerConfiguration.plist` | `StartRecorderServer = true` | Without it `FigMediaServerStart` skips the five CMCapture servers and Camera.app hangs. |
| `CMCapture.framework/D22/CameraSetup.plist` | Remove the infrared and telephoto port types and the depth / portrait parameters | With them `mediaserverd` prewarms the CoreImage portrait filter and crashes (`pc 0x0` in `CI::GLContext::init`). |

The `SubServerConfiguration.plist` change was first made by hand before this script, so its `.lavbak` may already contain it.

## Why CoreImage crashed

`mediaserverd` gets no Metal device (the LavenderMetal plug-in is off by default), so CoreImage picks OpenGL ES, and
there is no GL engine on this port.

Enabling Metal for `mediaserverd` (`lavmetal_switch on`) was tried and is not enough by itself. Missing in the plug-in:

- `-[LavenderMetalQueue setGPUPriority:]` and `setBackgroundGPUPriority:`
- `-[LavenderMetalLibrary newFunctionWithName:constantValues:functionCache:specializedName:error:]`
- `-[LavenderMetalLibrary externFunctionNames]`, `-[LavenderMetalFunction bitCodeHash]`
- `supportsFamily:` answering Apple1/Apple2
- the function reflection CoreImage reads in `CI::MetalKernel` (large; this is where it stopped)

Camera processors that use Metal (video stabilization, denoise) will need the first items when they are used.

## Why there is still no preview (2026-12-31)

`mediaserverd` builds its camera list from the H10ISP plug-in, which asks `AppleH10CamIn`. In this port that driver is
a diagnostic stub (patches 1137-1152, `lavcamin`): it answers success with zeros, so the channel count (selector `0x27`)
is 0. The plug-in prints `no valid streams detected` and the cached list (`com.apple.cameracapture.volatile.plist`,
key `CaptureSourceInfo`) holds only the microphone. Nothing connects the stub to the real sensor driver (`/dev/lvcam`).
The stub stops logging selectors after 120 lines.

Making `AppleH10CamIn` real means emulating Apple's ISP firmware protocol (channel info, configuration, buffers,
frame-done messages), not only the channel count.

## ISP emulator in user space (`tools/fake-isp-probe.m`, 2026-12-31)

The chosen route is a driver that answers like Apple's ISP, with the H10ISP plug-in unmodified. The probe runs that
plug-in in its own process and redirects its IOKit call stubs to an emulator, so the protocol can be worked out without
reflashing. Arguments: number of channels, unused, any third argument builds the iOS camera list. It needs
`-framework CoreMedia` and IOKit's `.tbd`, and is run over SSH on the phone. Stub addresses are for this iOS build.

Protocol found so far (IOKit selectors of `AppleH10CamIn`):

| Selector / command | Answer needed |
| --- | --- |
| IORegistry `sensor-type` (CFData u32) | `0xa2` (iPhone X: channels rear, rear tele, front, front IR) |
| 39 | channel count (scalar) |
| 14 (module params, 1688 bytes) | byte 4 = 1 if the channel has a camera |
| 10 cmd `0x3` | +8 timestamp frequency (24000000), +0xc channel count |
| 10 cmd `0x10d` (channel info, ch at +8) | +0x20 sensor ID (rear `0x372`, front `0x314`), +0x60 number of sensor modes (16) |
| 10 cmd `0x106` (sensor mode, ch +8, index +0xc) | 0xa0 bytes from +0x10, offsets below are from there |

Sensor mode reply (offset: meaning): +0x0/+0x2 and +0x4/+0x6 width/height (u16); +0xc/+0xe max/min frame rate
(8.8 fixed point); +0x44 = 1 (10-bit raw); +0x60/+0x64 integration times; +0x68 base ISO; +0x6c max AE gain;
+0x84/+0x88 sensor width/height (u32, this is what iOS matches against).

iOS keeps a stream format only if sensor size **and** maximum frame rate match its per-camera list
(`FigCaptureStreamFormats` in `AVCaptureSession.plist`), so each mode index needs the right rate
(rear: mode 2 = 60, 3 and 5 = 240, 4 = 120, 7 and 8 = 60, others 30).

State (2026-12-31): iOS lists both cameras with video formats, 16 entries for the rear one (up to 4032x3024 photo,
4K, 1080p) and 18 for the front one. Next: the streaming commands (configuration, buffers, start, frame done),
still in the emulator, then moving the answers into the kernel driver.

### Stream start (emulator, 2026-12-31)

Running `/tmp/fake_isp 3 x run0` (rear) requests control of the stream and calls `start`, which returns 0 and posts
`StreamStarted` with every command answered "success, all zeros". Driver traffic, in order:

1. Configuration commands through selector 10 (`0x157`, `0x13b`, `0x107`, `0x10e`, `0x10f`, `0x126`, `0x10d`,
   `0x411`, ... `0xc101`); selectors 52, 21, 25, 48, 63, 82/83 in between.
2. Selector 58 (start camera).
3. Command `0x117` twice (buffer pool configuration, 156 bytes).
4. Selector 6 (send buffers): async, 896-byte structure, on a Mach port the plug-in waits on.
5. Stop: selector 59, command `0x104`; the frame receiver then waits for something the emulator does not send yet.

Still unknown: the buffer descriptors inside selector 6, and the "frame done" message the driver must send back on
that port. No video output was attached in this test.

## First frames delivered to the client (emulator, 2026-12-31)

The unmodified H10ISP component calls the client's PrimaryScaler PixelBufferHandler with 320x240 420v buffers.
What it took, on top of the stream start above:

- Channel info (cmd 0x10d): u32 at +0xf0/+0xf4/+0xf8 = crop alignment (2). Zero makes SetVideoOutputConfigurations fail with -12780.
- Sensor mode (cmd 0x106): u32 at mode+0x10 is the video buffer pool ID. It must differ from the metadata pool (0); use 1.
- VideoOutputConfigurations: output width >= crop width / 4 (maximum 4x downscale) and <= crop width.
- A frame is completed with FrameDone args {0, frame number, video IOSurface ID, metadata IOSurface ID}.
- sel 6 entry (0x38 bytes): q0 callback, q1 refcon, q2 = IOSurface ID | width << 32. Metadata buffers are 1x8.

Still open: stop hangs after cmd 0x104 (the component waits for something); metadata is all zeros.

## IOSurface budget on a long-running phone

drivers/display/SweetSurface.cpp caps the sum of all buffer surfaces at SWEET_SURFACE_WIRED_MAX (1536 MB).
On 2026-12-31, after about 3 h of uptime, IOSurfaceCreate failed above 512 KB in any process (wired memory 1950 MB),
so no full-size camera buffer can be allocated until a reboot. Cause of the growth not identified yet.

## Kernel driver (patch 1160, 2026-12-31; NOT yet tried on the phone)

`drivers/camera/LavenderCamIn.cpp` (mirror of the file patch 1160 adds) replaces the 1137-1152 diagnostic stub and gives
the same answers as the emulator. On start camera (sel 58, channel 0 rear / 2 front) a kernel thread captures with the
RAW10 path of lavender_cam.c (S5KGM1 1280x720 or OV13855 2112x1568), converts to NV12 into the component's surfaces and
sends the FrameDone completion. Boot-arg: lavcamin=2.

Build: Mac, ~/lav-main-cam/dxb, all branch patches + 1160. Patch 1133 needed one blank context line removed to apply.
Image: camara-lavender-1160-isp-real-2026-12-31.img (boot args as the 1152 image, sweetkeys=1).

Known limits: metadata surface is all zeros (no timestamps); frame rate is whatever one full sensor power cycle per
frame allows; white balance and tone are a rough grey-world + square-root curve; stop takes about 2 s.

## First boot of the 1160 driver (2026-12-31)

sensor-type, 3 channels and large IOSurfaces work; `CaptureSourceInfo` now lists Back and Front Camera. Camera.app
showed a dark blue screen with dashes: no video surface existed because mediaserverd aborted while building the preview
(`FigGetAlignmentForIOSurfaceOutputToDisplayService`: unrecognized selector). The kernel published
`DisplayPipePlaneBaseAlignment` as a number; VideoToolbox and QuartzCore read a dictionary
`{PlaneBaseAlignmentLinear: n}`. Fixed by patch 1161 (image `camara-lavender-1161-plano-diccionario-2026-12-31.img`,
not yet tried). The driver's IOLog lines did not show up in the Shim Manager network log.

## Second boot (1161) and fixes for 1162 (2026-12-31)

With 1161 mediaserverd stays up, the app asks for location and the component starts the camera, but every run ended with
"stop camera after 0 frames": the first buffer submission (sel 6) reset the state set by start (sel 58), which the
component sends first. Also the 1504x1128 420f pool surface reported 0 bytes per row for both planes.
`/dev/lvcam` on this kernel: rear 0.93 s per frame, front 1.10 s (so frame rate will be about 1 fps).
Fixed: ownership is claimed by sel 58 or sel 6 (driver), SweetSurface lays out planes that come with no row size
(patch 1162). Image `camara-lavender-1162-arranque-y-planos-2026-12-31.img`, not yet tried.

## Third boot (1162): frames arrive, the app cannot read them

Frames are delivered continuously (about 1.1 s each) and a frame copied out of the surface with the kernel's layout is a
correct photo (rotated, sensor orientation). The app shows black because IOSurfaceClientGetBytesPerRowOfPlane reads plane
record + 0x10 of the lock result while the kernel wrote it at + 0x08 (other plane fields match). Fixed by patch 1163;
image `camara-lavender-1163-filas-para-la-app-2026-12-31.img`, not yet tried.

## Fourth boot (1163): frames correct, the display drops the video layer

Frames (1504x1128) and the rotated preview buffers (1128x1504) hold the real picture. The preview reaches
IOMobileFramebuffer as a separate layer (index 2, 420f), kept across swaps whose mask does not include it; the UI layer is
opaque black there, so video goes on top. SweetFramebuffer copies it as BGRA (lines, then black). Next: scale and convert
that layer in the display driver. Details in F:/port_ios/avances/handoffs/camara.md (Mac: ~/port_ios/avances/handoffs/).

## Lock screen camera and flashlight buttons (2027-01-01, confirmed on the phone)

- The buttons need the `/product/camera` properties in the device tree (`tools/mkadt.py`).
- MobileGestalt caches its answers. After changing those properties, or after booting an image without them that
  regenerated the cache, rename it on the phone and reboot (manual step, not part of the image):
  `/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache/Library/Caches/com.apple.MobileGestalt.plist`
- Flashlight: H10ISP refuses `TorchLevel` unless channel information (command 0x10d, offset 0x3c) is non-zero.
  With two LEDs it sends 0x612 (channel, levels 0..127 in bytes 1 and 3), not 0x603; 0x602 turns it off.
