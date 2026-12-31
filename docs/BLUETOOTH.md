# Bluetooth

Status 2026-12-31: **experimental.** A speaker connects and plays iOS notification sounds, but the sound is
choppy. This page records every step, including the ones that are not in any
source file, so that someone else can repeat them.

| Step | State on the phone |
| --- | --- |
| Power, clocks, pins (`lavbt=1`) | verified |
| UART and first HCI commands (`lavbt=2`) | verified |
| Firmware download (`lavbt=3`) | verified: HCI 5.0, patch version `0x0200` |
| Kernel control and ADT `bluetooth` node (`lavbt=4`) | control registers; no client connected yet |
| `bluetoothd` environment on the phone (step 3) | verified: `bluetoothd` no longer crashes |
| Keychain (AppleKeyStore key wrap, patch `0605`) | verified: `bluetoothd` stays up |
| BlueTool stand-in (step 5) | verified: `boot` and `init` answered, `bluetoothd` opens the port |
| HCI through the port | standard init commands answered; `bluetoothd` closes the port after `0x0c31` |
| HCI compatibility (patch `0606`) | verified: the stack stays up and receives LE advertising reports (it hears nearby devices) |
| Pairing and sound on a speaker | verified 2026-12-31: connects and plays notification sounds, choppy |

## Hardware

The controller is the Bluetooth half of the WCN3990. HCI (H4) runs on the UART at `0x0c1af000`
(BLSP2 UART1, UARTDM), GPIO16-19, function 1. SLIMbus is only for audio. The bootloader leaves the rails and
the RF clock on, so the driver requests nothing from the RPM. The line starts at 115200 baud with RTS/CTS.

## Steps to reproduce

Only step 1 and 2 involve files of this repository; steps 1 (firmware) and 3 (phone) must be done by hand
or with the scripts below, on your own phone.

### 1. Firmware, from your own stock ROM

The two files are Qualcomm's and are **not** in the repository. They are in the stock ROM's `bluetooth`
partition image (`BTFM.bin`), directory `image/`:

```bash
7z e BTFM.bin image/crbtfw21.tlv image/crnv21.bin -ofw
python3 tools/bt_fw_patch.py fw/crbtfw21.tlv fw/crnv21.bin 0699-local-bt-firmware.patch
```

7-Zip may report `Unexpected end of archive`; check that both files were written. Sizes on the tested unit:
119812 and 4497 bytes. Copy the generated patch into the XNU build tree's patches directory together with
`xnu/patches/`, and **do not commit it**. A kernel built without it cannot load the firmware.

### 2. Kernel and shim

Build XNU as usual ([BUILD.md](BUILD.md)). Build the shim with the usual command line plus `lavbt=4`
(the whole boot command line is limited to 607 bytes). `shim/build.sh` adds the `bluetooth` node to the device
tree only when the command line has `lavbt=`. Without `lavbt=` the kernel also leaves the keychain and Skywalk
additions (`0605`, `0607`) off (patch `0998`).

| Boot-arg | Meaning |
| --- | --- |
| `lavbt=1..3` | bring-up stages for diagnosis, see the header of `lavender_bt.c` |
| `lavbt=4` | firmware, then serve the controller to iOS as `com.apple.uart.bluetooth` |
| `lavbtbaud=3000000` | move the line to 3 Mbaud before the firmware download; falls back to 115200 (patch `0611`, not yet run on the phone) |
| `lavbtdelay=S` | seconds after boot (default 2 for `lavbt=4`, 30 otherwise) |
| `lavbtcompat=0..2` | correct HCI replies for `bluetoothd`: 0 off, 1 standard commands, 2 (default) Broadcom ones too |

### 3. Phone: the environment of `bluetoothd`

This edits the `bluetoothd` job inside `/System/Library/xpc/launchd.plist` on the phone. launchd reads that cache,
**not** `/System/Library/LaunchDaemons/com.apple.bluetoothd.plist`: editing the latter changes nothing. The cache
holds every daemon, SSH included, so a damaged file leaves the phone without services (flash the root image again). It is a change to the
root filesystem: **flashing the root image again removes it.** With SSH working ([SSH.md](SSH.md)):

```bash
tools/bt-phone-setup.sh apply     # backs the plist up first; then reboot
tools/bt-phone-setup.sh restore   # undo
```

It adds to `EnvironmentVariables`:

| Variable | Why |
| --- | --- |
| `BT_CHIP` = `ACI BT` | with the ADT `bluetooth` node and no variable, `bluetoothd` crashed every 10 s: its chipset object stayed null (`SIGSEGV` at `0x260`). Read from its disassembly, this value selects a chipset without checking the device model. |
| `BT_HCI_TRANSPORT` = `H4BC:POSIX:com.apple.uart.bluetooth,115200` | use the plain kernel control instead of the Skywalk one |

Do step 3 while running a shim **without** `lavbt`: without the node `bluetoothd` does not crash and SSH is
not disturbed.

On the unit used for the port, the first attempt edited the LaunchDaemons file by hand (no effect); its backup is
`/var/root/com.apple.bluetoothd.plist.before-bt-2026-12-30`.

### 4. Keychain

Patch `0605` lets securityd save keys. There is no Secure Enclave and no passcode, so **keychain items are then
readable from the disk**, Wi-Fi passwords included. Do not keep sensitive credentials on such a phone.

### 5. BlueTool

`bluetoothd` asks `/usr/sbin/BlueTool` to boot the chip before it opens the port. The stock tool only knows
Broadcom controllers. [`userland/bluetooth`](../userland/bluetooth) is a stand-in that answers "done", because the
kernel already loaded the firmware:

```bash
userland/bluetooth/build.sh out                       # on macOS with Xcode
tools/bt-phone-setup.sh bluetool out/BlueTool         # keeps Apple's as BlueTool.orig; then reboot
```

It logs what it is asked in `/var/tmp/bluetool-stub.log`. `restore` puts Apple's binary back.

### Settings has no Bluetooth row

iOS caches what the device can do (`com.apple.MobileGestalt.plist`). A cache written
before the phone had a Bluetooth node leaves Settings without the Bluetooth row even
though `bluetoothd` works. `tools/bt-phone-setup.sh apply` renames it to
`*.before-bt`; iOS writes a new one at the next boot. Verified 2026-12-30.

## Checking

In the live log ([SSH.md](SSH.md) for access):

- `SWEET BT: NVM sent in 19 segments, errors 00`: the firmware is loaded.
- `SWEET BT: kernel control com.apple.uart.bluetooth registered: 0`
- `SWEET BT: client connect`, then `TX`/`RX` lines: iOS is talking to the controller.
- repeated `CRASH bluetoothd`: go back to a shim without `lavbt`.
- `bluetoothd` exiting every 10 s without a `CRASH` line: read the `reason` of the newest
  `/var/mobile/Library/Logs/CrashReporter/stacks-*.ips` on the phone.

## Not done

- The controller has the firmware's default address (`39:90:21:64:07:00`), not the phone's own.
- 115200 baud only: too slow for audio, the likely cause of the choppy sound.
- Sound was tested without the GPU and speaker-amplifier boot-args; with them it is not tested.

Research on the iOS side of the transport comes from the bergamota port's notes.
