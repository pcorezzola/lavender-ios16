# Quickstart: the full current build (2026-12-29)

What this gives you on a Redmi Note 7 (lavender): iOS 16.7.16 with USB network + ssh, touch, GPU rendering (Metal plug-in), the real
brightness slider, eMMC at HS200 and the Gold cores at 1.1 GHz. Ringtones and alerts play on the speaker once the plug-in in `userland/audio` is installed. Not working: Wi-Fi, Bluetooth, camera (see `README.md`).
Everything below is on `main`; nothing else is needed from other branches.

## 1. Kernel (GitHub Actions)

1. Fork this repository and run the **xnu** workflow (`Actions > xnu > Run workflow`, `build_mode=normal`, `panel_console=hidden`).
2. Download the artifact `xnu-kernel` -> `kernel.development.lavender`. The kernel is not published as a release on purpose: it links Apple KDK libraries
   (`docs/LEGAL.md`), so each fork builds its own.

## 2. Boot shim with the full profile

```bash
PROFILE=lavender-full SWEETRTCOFF=<your unit's RTC offset> tools/build-shim.sh /path/to/kernel.development.lavender
```

`tools/profiles/lavender-full.env` lists every boot-arg with what it does. Per-device values (RTC offset, `SWEET_MEM_SIZE`) are yours to set
(`docs/BOOT.md`). Build requirements and the product ADT are described in `tools/build-shim.sh` and `docs/BUILD.md`.
Flash/boot as in `docs/BOOT.md` (`fastboot boot`).

## 3. Metal plug-in (GPU in backboardd)

1. In [lavender-metal](https://github.com/pcorezzola/lavender-metal) run the **plugin** workflow, or take the assets of the latest
   [lavender-metal release](https://github.com/pcorezzola/lavender-metal/releases): `LavenderMetal.bundle.tgz`, `lavbl`, `lavmetal_switch`.
2. Install on the phone (dropbear has no sftp):
   ```bash
   ssh root@192.168.7.2 'cat > /var/root/lm.tgz' < LavenderMetal.bundle.tgz
   ssh root@192.168.7.2 'cd /var/root && tar xzf lm.tgz && cp -R LavenderMetal.bundle/. /System/Library/Extensions/LavenderMetal.bundle/ && chown -R root:wheel /System/Library/Extensions/LavenderMetal.bundle'
   ```
3. After every reboot the plug-in is off. Run `lavmetal_switch on` (never any other argument: they all turn it off), then restart `backboardd`
   (SpringBoard follows by itself; wait ~60 s). Never run two clients of the plug-in at once.
4. Optional: `echo 32 > /var/tmp/lavexp` (cacheable textures, much cheaper surface sync) and restart `backboardd`.

## 4. Brightness

Nothing to install: `sweetbl=1` is in the profile. Move the slider in Settings > Display & Brightness. `lavbl N` (N = nits 0..500) sets it by hand.
Details: `docs/BRIGHTNESS.md`.

## 5. Status bar

Without this step iOS draws a red bar instead of the clock and the battery. Build `userland/statusbar` on a Mac (`build.sh`), then, once per root image:

```bash
ssh root@192.168.7.2 'cat > /var/root/lavstatusbar && chmod 755 /var/root/lavstatusbar && /var/root/lavstatusbar on' < userland/statusbar/out/lavstatusbar
```

Restart SpringBoard to see it. `lavstatusbar off` undoes it.

## Keeping this current

Every improvement that is confirmed on a phone goes to `main` with: its patch, its boot-arg in `tools/profiles/lavender-full.env` (or a note
there if it is opt-in/experimental), and a line in `README.md` and `docs/ACHIEVEMENTS.md`. Experiments live in branches until then.
