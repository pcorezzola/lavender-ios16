# Technical overview

The long version of the [README](../README.md): state of every subsystem, measurements, milestones, hardware, boot
chain and build. Some sections describe an earlier date than the README; the newest state is in the README and in
[`ACHIEVEMENTS.md`](ACHIEVEMENTS.md).

## What works

| Area | Status | Evidence / notes |
| --- | --- | --- |
| XNU boot | **Works** | `xnu-8796`, `kernel.development.lavender`, Mach-O arm64 |
| CPU bring-up | **Works** | 4× Cortex-A73 Gold, 16 KiB pages; Silver A53 cores parked (they do not support 16 KiB) |
| GICv3 / timers | **Works** | GIC 0x17a00000/0x17b00000, virtual/physical timers |
| eMMC (SDCC v5) | **Works** | Enumeration, HFSX root, journal replay, reads and writes; log ring flushes |
| HFSX root in `userdata` | **Works** | `rd=emmcroot0`, read-write; no Android dual boot |
| Framebuffer / AppleCLCD | **Works** | 1080×2340, stride 4320, software composition via IOSurface |
| `launchd` / daemons | **Works** | `launchd`, `backboardd`, `SpringBoard`, `securityd`, `keybagd`, `usermanagerd`, etc. |
| iOS GUI | **Works** | Apple logo, progress bar and the iOS 16 lock screen |
| Home screen | **Works** | SpringBoard grid with app icons, the dock, a notification badge and the App Library pill (`docs/images/home-screen.jpg`); with the Bokeh wallpaper behind it; the Weather widget stays on its loading placeholder and the Calendar widget on a blank tile (see the widgets row below) |
| Settings | **Works** | The whole Settings list renders and scrolls (`docs/images/settings.jpg`) |
| Siri setup | **UI only** | The first-run Siri screen appears (`docs/images/siri-setup.jpg`); without a microphone or speaker Siri cannot answer |
| Skylight self-tests | **Pass** | The boot console prints the window server's software blit self-tests as `PASSED` (`docs/images/boot-self-tests.jpg`) |
| Code signing bring-up | **Works** | `cs_enforcement_disable=1`, `unentitled_ios_sim_launch=1`, `launchd_unsecure_cache=1` |
| Persistent kernel log | **Works** | 4 MiB `SANTONILOG1` ring on the SYSTEM partition |
| 4 Gold cores | **Works** | `cpus=4`; `SWEET CPU: requested=4 selected=4` |
| Panel orientation | **Works** | The lock screen and the home screen are portrait and upright, filling the 1080×2340 panel (`docs/images/lock-screen.jpg`, `docs/images/home-screen.jpg`) |
| Physical buttons | **Works** | Patch `0201`: Power/Volume Up/Volume Down through the SDM660 SPMI arbiter v3, delivered to iOS HID |
| USB network | **Works** | Patches `0200`, `0210`–`0213`: DWC3 + QUSB2 bring-up, CDC-NCM (Windows UsbNcm, macOS, Linux), `ping 192.168.7.2`, live kernel log on UDP 5140 (`sweetusb=2`; `tools/usbnet-windows.ps1`). Root SSH over the link (dropbear, `docs/SSH.md`) |
| Touch | **Works** | Novatek NT36672A on QUP1 I2C (bit-banged): patches `0193`–`0208`, `0230`, `0231`, `0234`. Taps, icons and the swipe-up unlock work; ~249 frames per 10 s with 0 I2C errors (~14 ms per read). `0234` makes SweetHID use the real 1080×2340 panel (it assumed 2400, which shifted touches and hid the bottom edge). Kernel must be built by the CI (Xcode 15): a local Xcode 16.2 build read garbage firmware info and left touch disabled |
| eMMC reads by ADMA2 | **Works** | Patches `0232`, `0233`: the SDCC v5 core has no SDMA, only ADMA2. Cold reads ~465 KB/s → ~16 MB/s, boot to the lock screen ~23 min → ~2–3 min. Writes stay PIO |
| Wallpaper | **Works** | The selected wallpaper (Bokeh) is drawn behind the home screen (`docs/images/home-screen.jpg`); the gallery opens, but most previews are still blank white (see Wallpapers below) |

## What does not work yet

| Area | Status | Notes |
| --- | --- | --- |
| GPU acceleration | **Works (not optimised)** | Own Adreno 512 kernel driver plus a Metal device plug-in ([lavender-metal](https://github.com/pcorezzola/lavender-metal)); `backboardd` draws the lock screen, Control Centre and wallpaper on the GPU. Animations and transitions are still slow (the CPU copy into the scanout IOSurface and shader compiles dominate; the GPU cannot touch memory above 4 GB). After a reboot the plug-in must be switched on (`lavmetal_switch on`) |
| Camera | **Missing** | Camera button and camera stack are not implemented |
| Wi-Fi / internet | **Missing** | No Wi-Fi driver or firmware for the WCN3990 radio, so no internet; the only network is USB |
| Bluetooth | **Missing** | No Bluetooth transport; `bluetoothd` respawns in a loop without hardware |
| Audio | **Speaker works** | iOS ringtones and alerts play on the speaker (MAX98937 smart amplifier on Primary MI2S): patch `0584` with `lavaud=14` makes `/dev/lavender-audio`, and the HAL plug-in in `userland/audio` connects iOS to it. Ready some minutes after boot. **Microphones, in progress:** both capture (patch `0585`, `lavmic=1`) and iOS lists the built-in one; recording in an app is not tried yet. No headset. See [Audio](#audio). |
| Brightness | **Works** | The iOS brightness slider (Settings > Display & Brightness, Control Center, auto-dim) drives the real panel through the PM660L WLED over SPMI. Boot-arg `sweetbl=1`, patches `0376`-`0380`; details in `docs/BRIGHTNESS.md` |
| Wallpaper gallery previews | **Partial** | The gallery opens and the wallpaper itself shows, but the previews are blank white (a real iPhone shows the picture, `docs/images/wallpaper-editor.jpg`); Astronomy (Metal) aborts on launch. See Wallpapers |
| Battery / charging UI | **Works** | Real level, voltage, current and charger state from the PM660, read-only (`0800`, on by default; `sweetbattery=0` goes back to a fixed 100 %). Temperature is not measured, and the charger is not controlled |
| Home screen widgets | **Partial** | The slots now draw: Weather shows a loading placeholder and Calendar a blank white tile. The Calendar widget extension spends minutes of CPU in SwiftUI layout on the slow cores and hands over no content yet |
| Screen colours | **To verify** | The date, clock and status bar render red/orange on the lock screen and home screen: wallpaper tint or a framebuffer colour-format issue, not checked yet |
| RTC / date | **Partial** | Patch `0220` reads the PM660 RTC. Its raw count is not Unix time (Android keeps its own offset), so each phone needs `sweetrtcoff=` measured once in TWRP (`docs/BOOT.md`); the home-screen clock still reads `mié 4 feb 05:28` instead of the real date, so this unit's offset is still to be set |
| `preboot` / data volume | **Partial** | `libignition` cannot find the preboot volume; the boot continues unsealed |
| Second boot / boot time | **Works** | The second boot runs without the data migration and reaches the lock screen in ~2–3 min since the ADMA2 read path (`0233`); it was ~18–23 min with PIO reads |

## Performance

Everything on screen is drawn by the CPU: QuartzCore falls back to its software OpenGL renderer (`CA::OGL::SW`) because there is no GPU. Measured on the device (4× Cortex-A73, panel 1080×2340):

| Metric | Value | How |
| --- | --- | --- |
| Frames presented | median **~13 fps** over a boot, peaks of **30–34 fps** while animating | `SWEET FB: swap` lines in the live log, counted per second (patch `0215`) |
| Panel refresh | **30 Hz** | `sweetfb_hz=30`; the framebuffer copies at most one frame every other 60 Hz vsync |
| `backboardd` CPU | **~150–170 %** (of 400 %) on the idle lock screen | `ps` cumulative CPU time over 60 s windows; sampled with `spindump` |
| Where the time goes | `CA::OGL::SW::scan_convert`, `image_sampler`, `tex_color_matrix_4x4_bias`, `tex_multiply_color`, `fill_round_rect` | `spindump` of `backboardd`, symbolised against the 20H392 dyld shared cache |
| eMMC read | **~16 MB/s** (was ~465 KB/s) | ADMA2 read path, `0233` |
| Touch | **~25 frames/s** read from the controller, 0 I2C errors | `WHYRED TOUCH: 10s frames` log line |
| Boot to lock screen | **~2–3 min** (was ~23 min) | live log timestamps |

What was tried to lower the compositor load, and what it did:

- Notifying the vsync to CoreAnimation at the panel rate instead of a fixed 60 Hz (`0235`): the idle lock-screen CPU stayed at ~150–170 %; not a measurable gain at idle, it only caps animations at 30 fps.
- *Reduce Transparency* and *Reduce Motion* in Settings: no change in idle CPU (still ~149 %).
- Freezing PosterBoard (the wallpaper process): no change, so the wallpaper is not what keeps the compositor busy. The idle lock screen still presents 7–16 frames per second; the process that drives them is not identified yet.

A real fix needs a GPU path (a kernel driver for the Adreno 512 plus a Metal-compatible layer, which does not exist for iOS) or a much cheaper software compositing path. Neither is started.

## Wallpapers

Opening *Settings → Wallpaper → Add New Wallpaper* used to show a blank gallery and abort PosterBoard. Findings:

- `lsd` could not load `/System/Library/xpc/extensions.plist` (AMFI is missing), so PlugInKit saw no extensions. The precompiled catalog was set aside so iOS scans natively, the LaunchServices databases were rebuilt once, and an extension-point definition for `com.apple.posterkit.provider` was added. `GradientPosterExtension` and `CollectionsPoster` now register and start.
- PosterBoard then aborted in `-[PBFHomeScreenPreviewImageBuilder _imageForView:]`: it renders the preview with Metal (`MTLCreateSystemDefaultDevice()` → `newCommandQueue`) and put a nil queue into an `NSDictionary`. A small replacement for that method (`tools/posterboard-preview.m`) avoids the crash.
- Result: the gallery opens and **Color shows a preview**. Applying it to the home and lock screens is still to be verified.
- **Astronomy** and other wallpapers that link Metal still fail: `AegirPoster` and `CollectionsPoster` are terminated with `extension check-in timeout` and the system gets very slow. This needs a Metal device, so it is the same limit as the GPU.

**Status on 2026-11-27.** Working: USB (network, SSH, live log), touch and graphics (GPU rendering, not optimised yet). Not working: audio, internet (Wi-Fi), brightness control, camera and Bluetooth.

**2026-11-27 — wallpapers working.** After repairing the root filesystem (the poster data store had unreadable files) and bringing `AegirPoster` back, the poster gallery opens and the home screen draws the wallpaper. The first photo is the home screen, the second *Settings → General → About* (iPhone X, iOS 16.7.16), the third the wallpaper editor next to a real iPhone: here the previews are still blank white.

| Home screen | About | Wallpaper editor (left: this port, right: a real iPhone) |
| --- | --- | --- |
| <img src="images/home-screen.jpg" width="230" alt="Home screen with the Bokeh wallpaper"> | <img src="images/settings-about.jpg" width="230" alt="Settings, General, About"> | <img src="images/wallpaper-editor.jpg" width="300" alt="Wallpaper editor on the port and on a real iPhone"> |

## Milestones

- **2026-11-27 — Animated wallpaper with transparencies, PhotosPicker Metal pipeline, and LAVTSENS (`0385`).** With GPU batching/perf (`0365`–`0370`), TSENS temperature telemetry (`0371`, `lavtsens=30`), `LavenderMetal` (`newDefaultLibraryWithBundle:error:` + Mesa `libair.a` `array<texture2d/3d>` slot `memcpy`), and XNU sandbox `op 4`/`5`/`6` (`sandbox_container_path_for_pid` → `"/var/tmp"` + TCC Photos extensions), the lock/home screens render animated wallpapers (`CollectionsPoster`) with system transparencies on the Adreno 512 GPU (`shim-gpu-lavender-0385-picker-tsens.img`).
- **2026-11-26 — Audio data path verified, no sound yet.** The ADSP boots, GLINK/APR answers, the AFE `INT4_MI2S_RX` port starts, ADM routes and ASM plays: a 16 KiB 1 kHz buffer is consumed twelve times with `WRITE_DONE` events. The LPASS MCLK (`0x15020018 = 1`) and the PM660L clock block/PA are applied. There is no audible output because the LPASS digital codec/SWR master that feeds the PM660L's SWR DAC port is not clocked/configured; AP reads of that block stall once the DSP audio is up. See [Audio](#audio).
- **2026-11-21 — Home screen, Settings and Siri setup on screen.** A device screenshot shows SpringBoard's home screen with app icons, the dock, a notification badge and the App Library pill; the two widget slots wait on `Esperando…`. Settings opens with its full list and the first-run Siri screen appears. The boot console shows Skylight's software blit self-tests passing before the lock screen. Evidence: `docs/images/home-screen.jpg`, `settings.jpg`, `siri-setup.jpg`, `boot-self-tests.jpg`.
- **2026-11-19 — Phase 0 safety net.** Verified stock fastboot ROM, TWRP, 15 partition backups + GPT, and a complete restore path.
- **2026-11-19 — First XNU boot.** Kernel built for `LAVENDER` in GitHub Actions; the first boot reached `launchd` but died with `CS_KILLED`.
- **2026-11-19 — Code-signing bring-up.** The CS/RW boot arguments let `launchd`, `xpcproxy`, `cfprefsd`, `powerd`, `distnoted`, `watchdogd` and `SpringBoard` run.
- **2026-11-19 — eMMC writes fixed.** Patch `0192` waits for DAT0 + `TRAN`/`READY_FOR_DATA` (CMD13) after every PIO write. Before it, CMD24/CMD25 timed out and the log ring stayed empty; after it, the ring flushed 100+ KiB with zero write timeouts.
- **2026-11-21 — eMMC reads by ADMA2.** The SDCC v5 core has no SDMA, only ADMA2. Patch `0233` moves reads to ADMA2 (PIO fallback, writes stay PIO): cold reads go from ~465 KB/s to ~16 MB/s and the boot to the lock screen from ~23 min to ~2 min.
- **2026-11-21 — Touch fixed for good.** Local kernel builds read garbage firmware info from the Novatek (`nvt fwinfo invalid`) and left touch disabled; kernels from the CI (Xcode 15) do not. `0234` makes SweetHID use the real 1080×2340 panel, so the swipe from the bottom edge now unlocks and icon taps land where they should.
- **2026-11-21 — Wallpaper gallery opens.** Extension points and providers registered, the Metal-less preview crash worked around: Color shows a preview. Astronomy is still slow.
- **2026-11-21 — Compositor profile.** `spindump` shows the CPU going into CoreAnimation's software renderer; `0235` aligns the vsync notification with the panel rate. No idle gain.
- **2026-11-19 — Four Gold cores.** `cpus=4` brings up all four A73 cores; the A53 Silver cores stay parked because they cannot run 16 KiB pages.
- **2026-11-19 — First-boot data migration.** A fresh root image needs one long `DataMigration` pass. The image now carries `com.apple.DataMigration.plist` with `LastSystemVersion = 20H392`, so subsequent boots should skip it.
- **2026-11-19 — iOS 16 lock screen.** The device reached the iOS 16.7.16 lock screen: `Wednesday, December 31`, `4:37`, the camera shortcut and the home indicator are visible. This is the current state.
- **2026-11-20 — USB and button drivers (host-tested).** `sweet_usb.c` and `sweet_keys.c` were compiled for lavender but never called (their only caller is the UFS path), and they used other SoCs' addresses. Patches `0200`/`0201` port them to SDM660 with addresses from the phone's DTB and start them on lavender. On the device the keys worked at once; USB needed three more fixes found with ~1-minute `sweetusbhold` boots: `0210` powers the QUSB2 PHY ABL leaves off, `0211` brings the DWC3 core up as Linux does, `0212` releases the PHY's UTMI test mux.
- **2026-11-20 — Touch works: iOS home screen reached by touch.** The Novatek driver had been reading the controller in slow motion: on this port `delay()` never spins (the CPUs are registered with `powergate_latency` 0, so XNU blocks for every delay), and the bit-banged I2C does ~1800 delays per frame. `0230` times the bit-bang with a busy-wait: 0 I2C errors, frames in ~14 ms instead of seconds, and the setup screens, home screen and app icons respond to taps.
- **2026-11-20 — 30 s off every boot.** Every boot stopped for exactly 30.000 s while XNU waited for an `IORTC` resource nothing publishes; that wait is also why the calendar started at 1970. `0220` skips it (as XNU does for BCM2837) and reads the PM660 RTC: eMMC and USB now come up at ~16 s instead of ~46 s.
- **2026-11-20 — USB network on Windows.** `0213` turns the gadget into CDC-NCM: Windows 11 binds its in-box UsbNcm driver, `ping 192.168.7.2` answers (70/70, 1400-byte frames) and the kernel console streams live to the PC. No more TWRP round-trips to read a log.

## Audio

Status (2026-12-29): **iOS ringtones and alerts play on the speaker.** The register-level detail and the traps are in
[`docs/AUDIO.md`](AUDIO.md).

```
iOS (mediaserverd) -> VirtualAudio.plugin -> LavenderAudio.driver (userland/audio)
  -> /dev/lavender-audio (48 kHz stereo S16LE) -> ASM stream -> ADM COPP -> AFE Primary MI2S RX (0x1000)
  -> gpio12-15 -> MAX98937 smart amplifier (I2C6, 0x3a) -> speaker
```

- One patch, `0584`, holds the final driver; it replaces the `0528`-`0583` experiments.
- Boot-args: `lavaud=14 lavaudforce=1`; add `lavaudchime=1` for a 1 s test tone. The device is ready
  about 140 s after boot.
- The HAL plug-in is installed once on the phone: [`userland/audio`](../userland/audio/README.md).
- Microphones: `/dev/lavender-mic` (patch `0585`, `lavmic=1`) feeds the same plug-in; an app recording is not tried yet.
- Missing: headset, earpiece and amplifier power-down while idle.

## Hardware

| | Redmi Note 7 (`lavender`) |
| --- | --- |
| SoC | Qualcomm SDM660 / Snapdragon 660 |
| CPU | 4× Cortex-A73 Gold + 4× Cortex-A53 Silver |
| Page size | 16 KiB on Gold only; Silver parked |
| RAM / storage | 4 GB / 64 GB eMMC 5.1 |
| eMMC controller | Qualcomm SDCC v5 at `0x0c0c4000`, GIC SPI 110 |
| Display | 1080×2340, stride 4320, framebuffer `0x9d400000` |
| Touch | Novatek NT36672 (QUP1 I2C, `0x62`); Synaptics is the alternative panel |
| PMIC | PM660 / PM660L |
| GPU | Adreno 512 (own kernel driver + Metal plug-in, not optimised) |
| Bootloader | Unlocked Xiaomi ABL; `fastboot boot` is stubbed on this unit |

See [`docs/HARDWARE.md`](HARDWARE.md) for the full audit and constraints.

## How it boots

```
Xiaomi ABL
  -> shim in the recovery partition (Power + Volume Up)
  -> XNU kernel + ADT + boot arguments
  -> HFSX root from userdata (rd=emmcroot0)
  -> launchd -> mount-phase-1/2 -> backboardd -> SpringBoard
  -> iOS 16 lock screen
```

The shim is flashed to `recovery`; `fastboot boot` is stubbed by this ABL. `fastboot reboot recovery` boots Android and MIUI restores the stock recovery, so the working sequence is: flash the shim, power off, then **Power + Volume Up**.

The current boot arguments include:

```
rd=emmcroot0 emmcrw=1 rootrw=1
cs_enforcement_disable=1 unentitled_ios_sim_launch=1 launchd_unsecure_cache=1
sweetlog=1 sweetfb_noconsole=1 sweetfb_stayon=1 sweetfb_hz=30
wdt=-1 wdt_test=no_user_checkin cpus=4
```

See [`docs/BOOT.md`](BOOT.md) for the full chain and the log-pull procedure.

## Build

The repository does not contain Apple binaries, the IPSW, the 16 GiB root image or the stock ROM. You need to provide those yourself.

1. **Kernel**: push a change to `xnu/patches/` (or run the workflow manually) and `.github/workflows/xnu.yml` builds `kernel.development.lavender` on `macos-15`.
2. **Shim**: `tools/build-shim.sh <kernel>` packs the kernel, ADT and boot arguments into an Android boot image.
3. **Root image** — extract `OS.dmg`, `SystemOS.dmg` and `AppOS.dmg` from the iPhone X 16.7.16 IPSW and build the HFSX image with `bergamota/tools/mkiosroot-macos.sh` plus `sweet-root-tweaks.py`.
4. **Flash** — `fastboot -S 512M flash userdata ios16-root.simg`, then `fastboot flash recovery shim-boot.img`, then Power + Volume Up.

The exact commands, hashes and caveats are in [`docs/BUILD.md`](BUILD.md).

## Repository layout

```
README.md, README.es.md   short presentation, English and Spanish
docs/                     TECHNICAL.md (this file), hardware, build, boot, audio, achievements, roadmap, legal
  images/                 lock screen, home screen, Settings, Siri setup and boot self-tests
xnu/patches/              the complete XNU patch series (0001-0192 base, 0200+ lavender)
shim/                     the boot shim (Android boot image -> XNU)
resources/lavender_dtb.bin the board DTB the ABL accepts
drivers/                  generated mirrors of the main drivers (read-only views of the patches)
userland/audio/           the CoreAudio HAL plug-in (iOS -> /dev/lavender-audio)
tools/                    shim/ADT/payload builders, log pull/decoder, root and DataMigration helpers
tests/                    patch checks and host tests; tests/host/ runs the USB/keys drivers on simulated registers
.github/workflows/xnu.yml kernel CI
```

The repository holds everything needed to build the lavender kernel and shim. Apple's XNU source comes from Apple's open-source release at build time. Apple binaries (IPSW, ADT, root image) are never included.

The audio bring-up (the PM660L/LPASS/ADSP chain, patches `0500`+) is summarised in [Audio](#audio); the register-level notes, patch ladder and traps are in [`docs/AUDIO.md`](AUDIO.md).

## Companion repository: lavender-metal

The GPU work lives in its own repository, [pcorezzola/lavender-metal](https://github.com/pcorezzola/lavender-metal): 
the Adreno 512 (A5xx) bring-up notes, the host-side register layer and PM4 builder with a fake command processor, and the 
plan towards a Metal-compatible layer. The kernel driver itself is shipped here, as patches `0236`-`0243`, `0249`-`0253` 
and `0300`+ in `xnu/patches/` (source mirror in `drivers/gpu/lavender_gpu.c`), and is enabled with the `lavgpu=N` boot-arg. 
GPU patches use the number range 0300-0399.
