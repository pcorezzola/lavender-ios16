# Brightness slider (works, 2026-12-20)

The iOS brightness slider changes the real backlight of the Redmi Note 7 (lavender). Confirmed on the device: the slider, the dim on
screen-off and the minimum level all move the panel. It is opt-in with the boot-arg `sweetbl=1`; without it nothing changes.

## How it works

```
CoreBrightness (backboardd/SpringBoard)
  -> AppleARMBacklight (kernel, published by AppleCLCD, iokit/Kernel/arm/SweetFramebuffer.cpp)
  -> AppleCLCD blWork / setPanelLevel
  -> sweet_wled_set_level (bsd/dev/sweet_keys.c) -> SPMI write -> PM660L WLED
```

- **Hardware.** The backlight is the PM660L WLED (SPMI SID 3). Control PPID `0x3d8`, sink PPID `0x3d9`. The level is 12 bits (1..4095): string n
  has `BRIGHT_LSB 0x57+0x10n` and `BRIGHT_MSB 0x58+0x10n`, then the SYNC register `0x47` gets `0x0f`, 1 ms, `0x00`. Both strings are written.
- **SPMI.** The arbiter is v3; writes go through the owner channel `0x08400000 + 0x8000*apid` (the read-only observer channel is at `0x09400000`).
  Before the first write the driver checks that the owner and observer channels read the same values and never writes if they differ.
- **What made the slider work.** CoreBrightness only starts its display module when the service publishes `IODisplayParameters` with
  `brightness`, `BrightnessMilliNits` and `BrightnessMicroAmps`, each `{min, max, value}` (it asserts `max >= min`). Without them it never sends anything.
  Patch `0379` publishes them; `0376` is the service and the WLED write; `0380` raises the floor to 24/4095 (about 3 nits), because 4/4095 is black.
- **Scale.** `brightness-nits` (nits, or 16.16 fixed point) is mapped linearly onto 1..4095 with a 500 nit peak (`SWEET_FB_MAX_NITS`).

## Patches (`xnu/patches/`)

| Patch | What |
| --- | --- |
| `0374` | `lavwled=1`: dump of the WLED registers every 60 s (diagnostic) |
| `0376` | `sweetbl=1`: `AppleARMBacklight` service and the SPMI write to the WLED |
| `0377`, `0378` | `lavblsweep=1`: hardware test sweep (levels, read-back, string current); diagnostic only |
| `0379` | `IODisplayParameters` on the service: this is what makes the slider work |
| `0380` | level floor 24 of 4095 |

## Using it

Add `sweetbl=1` to the shim boot-args. To set the level by hand from the phone, use `lavbl N` (N = nits, 0..500) from
[lavender-metal](https://github.com/pcorezzola/lavender-metal) (`userland/lavbl.c`).

## Notes

- Logs: `SWEET BL:` lines show what iOS sets, `SWEET WLED: level N of 4095: written` the value written.
- CoreBrightness also enables digital dimming when the service exists; with the CPU renderer that costs frame rate, with the GPU plug-in it is fine.
- The WLED current (`FS_CURR`) is left as the ABL set it (25 mA); the brightness only changes the digital level.
