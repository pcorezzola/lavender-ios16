# Vibration

**State: works (2027-01-01, shim 1300). The motor answers the kernel and, with the audio plug-in installed, the
feedbacks of the test app LavVibra feel the same as the same app on a real iPhone X with iOS 16.7.16 (compared by the
user). Keyboard haptics vibrate (Settings > Sounds & Haptics > Keyboard Feedback > Haptic, off by default). Unlocking does not
vibrate, and neither does the iPhone X. Incoming calls and alerts were not tried.**

## Hardware

The Redmi Note 7 has an eccentric rotating mass motor (ERM) on the haptics block of the PM660 (SPMI slave 1,
peripheral `0xc000`). Android's device tree (`qcom,haptic@c000`): ERM, direct play, 3200 mV, 800 mA, square wave,
6667 us, brake pattern. The iPhone X has a Taptic Engine, a linear actuator driven with waveforms.

## How iOS reaches the motor

1. `/product/haptics` in the device tree (`tools/mkadt.py --haptics`, added by `shim/build.sh` when the command line
   has `lavvib=1`) makes iOS believe it has the iPhone X's haptics. Without it iOS does not vibrate at all.
2. iOS then plays vibrations and feedbacks as audio on the HAL device `Actuator`.
3. `LavenderAudio.driver` (`userland/audio`) turns each buffer that is not silent into "run the motor at this
   strength for this long". A spinning weight cannot follow a waveform: a tap lasts 35 to 110 ms by how loud it is.
4. The kernel (patch `1300`, `bsd/dev/lavender_haptic.c`) drives the PM660 and stops the motor by itself.

## Steps by hand (not in the repository's build)

- The shim needs `lavvib=1`.
- `tools/haptic-phone-setup.sh apply LavenderAudio.tar LavVibra.tar` installs the plug-in and the test app and
  sets MobileGestalt's cache aside (`com.apple.MobileGestalt.plist.before-haptics`), so that iOS reads the new
  device-tree node. Reboot afterwards.
- Build the two tar files on a Mac: `userland/audio/build.sh`, `userland/haptic/build.sh`.

If a shim without `lavvib=1` ever makes that cache again, iOS stops vibrating: it never opens the `Actuator` (nothing in
`/var/tmp/lavaudio.log`). Seen on 2027-01-01 after a camera shim; the cache was byte for byte the one from before the haptics.

## Trying it

- From a shell on the phone, without iOS: `echo 300 > /dev/lavender-haptic` (300 ms), `echo "300 1800" > ...`.
- `LavVibra` (home screen): straight to the motor with sliders, or the way iOS asks (feedback generators, system
  sounds, CoreHaptics).
- Tuning without rebuilding: `/var/mobile/Library/Preferences/lavhaptic.conf` with `min_ms max_ms min_mv max_mv full_peak`
  (default `35 110 2400 3200 16000`).
- The kernel log says `SWEET HAPTIC: ...`; the plug-in logs to `/var/tmp/lavaudio.log` (`actuator: ...`).

## Limits and open points

- One request is at most 2 s; 15 s without a pause and the motor rests for 1 s; 5 short circuits and it stays off.
- A kernel panic while the motor runs leaves it running until the phone is restarted.
- To check on the phone: that the PM660 block is writable from the kernel, which gestures of iOS vibrate, and the
  strength and length of the taps.
