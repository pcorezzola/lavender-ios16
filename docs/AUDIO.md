# Audio

Status 2026-12-29: **iOS ringtones and alerts play on the speaker**, through the HAL plug-in in
[`userland/audio`](../userland/audio/README.md). (1 kHz tone heard with audio shim `0582`; `/dev/lavender-audio` created by `0583`.) Patch `0584` carries the final driver on top of the GPU series.

## How it works

| Piece | Value |
| --- | --- |
| Amplifier | MAX98937 (`0x0600` = `43`), I2C6 `0x3a`, bit-banged on gpio22/23 |
| Digital audio | AFE Primary MI2S RX, port `0x1000`: gpio12 clock, gpio13 word select, gpio14 data out, gpio15 data in |
| ADSP | firmware from the modem partition, loaded through TrustZone; GLINK `apr_audio_svc`; AFE, ADM, ASM |
| PCM buffer | 4 x 16 KiB at IOVA `0x10000000`, `pool=3`, `high=1` (SID 1), with the real map handle |
| LPASS SMMU | `0x05100000`, context bank 0, stage 1; PTEs `0x643`/`0x641` (`AP=01`, RW EL0+EL1) |
| Userland | `/dev/lavender-audio`, 48 kHz, 2 channels, S16LE; up to four buffers are queued in the ADSP, then writes block |

Boot-args: `lavaud=14` (full bring-up), `lavaudforce=1` (reload the ADSP), `lavaudchime=1` (1 s test tone;
silent without it), `lavauddelay=S` (default 25). The whole boot command line is limited to 607 bytes.

## Microphones (0585)

Status 2027-01-01: **both microphones capture** (shim 0588, self-test on the phone). The microphone works in iOS: an app
recorded a voice and played it back, heard by the user (shim 0590). iOS uses the main one. Off unless `lavmic` is on the command line;
nothing of the speaker's path changes.

| Piece | Value |
| --- | --- |
| Main microphone | analog, AMIC1 -> PM660L `ADC1` (`TX_1_EN`), bias `MICB_1` |
| Second microphone | analog, AMIC3 -> PM660L `ADC3` (`TX_3_EN`, the second TX line), bias `MICB_1` |
| Headset microphone | analog, AMIC2 -> `ADC2`, bias `MICB_2`: not done |
| Bias | 2.6 V (`MICBIAS_DEFAULT_VAL` for this phone, F7A), external capacitor, from the rail PM660L L7 (also the USB PHY's) |
| PM660L -> SoC | PDM over the LPI pins 18 (clock), 19 (sync), 20 (data), function 1 |
| LPASS digital codec | `0x152c0000`, 8-bit registers: decimator 1 = ADC1, decimator 2 = ADC2 line, I2S TX, 48 kHz |
| AFE | port `INT3_MI2S_TX` `0x1035`, bit clock `0x112` at 1.536 MHz, SD0, 16-bit stereo |
| ADM / ASM | COPP with path 2 (live record), matrix 1 (TX); read stream `0x0201` (session 2) |
| Buffer | 8 x 4 KiB at IOVA `0x10010000`, right after the speaker's, with its own map handle |
| Userland | `/dev/lavender-mic` (mobile only, 0600): 48 kHz S16LE, left = main, right = second microphone |

The sources: the phone's DTB (`qcom,audio-routing`, `cdc_pdm_gpios`), the stock `mixer_paths.xml` and
`audio_platform_info_intcodec.xml`, and the stock kernel's `sdm660_cdc` and `qdsp6v2` drivers.

Boot-args, next to `lavaud=14 lavaudforce=1`:

- `lavmic=1`: `/dev/lavender-mic`. The bias, the converters, the port and the stream are on only while it is open.
- `lavmic=3`: also a 24 s self-test when the speaker is ready. One line of levels a second (peak, RMS and the amplitude
  at 1 kHz; never samples), with a 1 kHz tone on the speaker from second 8 to 13. It ends with `MIC_TEST_END` and
  whether the microphones heard the speaker, or `MIC_TEST_FAIL`.

2027-01-01, shim 0586 on the phone: it reset twice, at 64 s and 55 s, with the battery at 3 % and no panic in the log. The
microphone was never reached, so the test says nothing about it.

Shim 0588 (the same, in low power) finished the self-test, with no error and no empty buffer. Amplitude at 1 kHz:

| | Quiet | With the speaker's tone |
| --- | --- | --- |
| Main microphone | 0.0 | 6070 |
| Second microphone | 0.1 | 1510 |

In silence both read about 10-13 RMS. The battery charged through the whole test (82 % to 85 %, 4.2 V).

With a worn battery add `lavlow=1` (patches 1230 and 0587): the services of iOS are frozen and the screen is off until the next
boot, and the audio starts only once the battery has held `lavlowmv=` (default 3800) millivolts for a minute, or after 40
minutes. Combine it with `cpus=2`, without `sweetcpul=` and the touch arguments. The `SWEET LOW:` lines show the voltage.

The digital codec answers only while its master clock (AFE clock `0x305`, which the speaker's bring-up turns on) runs;
without it an access stops the machine.

### Steps on the phone that are not in the repository

The plug-in, 2027-01-01 (shim 0588, the frozen services woken with `kill -CONT` over ssh): `mediaserverd` loaded it, iOS played a
sound on the speaker with no frame lost, and the route was "iPhone Microphone" (`MicrophoneBuiltIn`) and "Speaker". In a 9 s
recording the plug-in received 8.93 s with no frame missing, but the file was silent: `lavrec` is no app and iOS reports its
microphone permission as `deny`. `LavMic`, which asks for the permission, recorded
7.1 s in shim 0590 with a loudest level of -8 dB and no frame missing, and played them whole.
Apple's Voice Memos records too (same shim, confirmed by the user).

1. `userland/audio/build.sh` on a Mac, then `userland/audio/install.sh out/LavenderAudio.tar`: the HAL plug-in with the
   microphone replaces the one in `/System/Library/Audio/Plug-Ins/HAL` (keep a copy of the old one first).
2. `userland/audio/app/build.sh` makes `LavMic.app`, the test as an app does it (permission, level, listen back): unpack
   `LavMic.tar` on `/`, then `/var/root/appreg /Applications/LavMic.app`. It deletes the recording when it leaves the screen.
3. `lavrec 10` (built by `userland/audio/build.sh`) records through iOS and prints the levels; it deletes the recording.

## Do not

- read `SMR[16..31]` of the LPASS SMMU (hangs the bus) or context bank 14 (hangs the thread);
- use `S2CR` BYPASS (it reads back as FAULT);
- write with `high=0` and a physical address (freezes the phone);
- map the 12 MB of the TLMM, or use the RPM GLINK/PM660 S4 vote from the audio driver.

## Differences between 0584 and the tested 0583

- DMA buffers are allocated below 4 GB, as `0350` does for the eMMC, USB and GPU: the audio shims ran with
  1 GB of RAM and this build uses 3.5 GB.
- The RPM message RAM, SMEM APPS<->RPM and PM660 S4 probes are not run, and `sweet_spmi.c` is unchanged:
  the BIMC vote, the keys and the brightness use those buses.
- The four-buffer queue replaced the single buffer of the first `0584`. The ringtones were heard with the single
  buffer (shim `0404`); the queue is built (shim `0405`) but not tested on the phone yet.
- The bring-up thread runs below the user interface, and nothing is logged per write once the device is ready.

## Missing

- Amplifier power-down while idle, headset and earpiece.

# History (before the MAX98937 was found)

The notes below assume the PM660L internal codec is the speaker path. **That was wrong**; they are kept for
the ADSP, GLINK and APR details.

Status: **bring-up started (2026-11-21)**. No sound yet. Patches `0500` (read-only probe),
`0501` (LPASS/ADSP power-up), `0502` (ADSP firmware dry run), `0503` (TrustZone PAS load),
`0504` (post-PAS inventory), `0505` (SDM660 SMP2P v1 layout + vendor ids), `0506` (SMP2P
out 429 + kick), `0507` (power order), `0508` (PAS metadata/hash and SCM status) and
`0508b` (carve-out copy diagnostics) are written; `0507` run `44938672875` and `0508`
run `44942180169` are green. Two device boots have run:
the `0505` kernel with `lavaud=3` and the `0508` kernel with `lavaud=4`. The second one
proved the power fix and the loader:

- `0507` works: GDSC `00000001` -> `80000000` (on), SMMU CBCR `80000000` -> `00000001`
  (on), Q6SS/SMMU/codec readable.
- Dry run: hash phdr 1 (`PT_NULL`, 7176 B), 21 segments (incl. BSS `B22`),
  31,352,804 bytes, 0 bad; metadata 7964 B; image `92a00000..94800000`, entry in range.
- `PAS INIT_IMAGE` `ret 0 res 0`, `PAS MEM_SETUP` `ret 0 res 0`; then the segment copy
  wedged at **B04/0x92a20000** after B02 and B03, while the rest of iOS stayed alive
  (lockscreen). The handoff (`research/audio-refs/HANDOFF-AUDIO-F3F6.md`) warns that
  only byte stores are safe on this carve-out; `0508b` switches the copy to byte
  stores, adds the `lavaudprobe=1` carve-out read/progress and `lavaudcopy=0` to test
  a preloaded carve-out.

- **F3 (0509/0509b), `lavaud=7`:** GLINK `lpass` arriba — descriptor 478, RX 480,
  TX 479 allocado, `VERSION_ACK`, `OPEN_ACK apr_audio_svc` rcid 1 — y el ADSP
  respondió al `APR GET_FWK_VERSION` con `APR_BASIC_RSP_RESULT` (`0x110e8`,
  token 1, len 40). El `CMD_INTENT` del ADSP usa `p1=2` (su canal), no el rcid;
  el filtro viejo `p1==rcid` era el bug, corregido en 0509b. El status del basic
  response y la primera query AFE quedan como siguiente paso.

The full plan and the hardware evidence are in
[`docs/AUDIO-BRIEF.md`](AUDIO-BRIEF.md).

## Status 2026-11-26

**The AFE/ADM/ASM data path is verified; there is no audible output yet.** Patches `0500`–`0522`.
The ADSP boots, GLINK/APR answers, the AFE `INT4_MI2S_RX` (0x1036) port starts, ADM routes and
ASM plays: a 16 KiB 1 kHz buffer is consumed **twelve times** with `ASM_DATA_EVENT_WRITE_DONE_V2`
(`0x10D99`) when the write uses **map handle 0** (`0517c`). The LPASS MCLK register `0x15020018`
reads 1 (`0520`) and the PM660L clock block + speaker PA writes return 0.

The missing link is the **LPASS digital codec / SoundWire master** that feeds the PM660L's
**SWR DAC port**: reading `0x152c0000` or `0x152c1000` after the DSP audio is up stalls the
kernel (`0519`, `0522`). The AFE LPASS vote (`0x100f4`) only supports **AVTIMER (2)**; MACRO
(3) and DCODEC (4) return `ADSP_EUNSUPPORTED` (`0526`). The AFE NPL (`0x307`, 153.6 MHz) and
INT_MCLK_1 (`0x306`, 9.6 MHz) clocks are accepted (`0525`), but the SWR master APB write still
stalls. The **WSA881x amplifiers are not fitted**
(`qcom,wsa-disable`), so the speaker path is the PM660L's internal SWR DAC port, not an
external amp. The headset path uses the same LPASS/SWR block.

The [technical overview](TECHNICAL.md#audio) has the summary, the grouped patch table and
the traps; this document keeps the register-level notes and the early ladder.

## What the phone actually has

The port's first assumption ("no codec driver, port the WCD9335") was wrong for this
board. The live DTBO (`artifacts/backup/dtbo.img`) disables the SLIMbus audio controller
(`slim_aud`), so the `tasha` (WCD9335) and `tavil` (WCD9341) nodes are off. The enabled
card is `qcom,sdm660-asoc-snd` with:

- **PM660L analog codec** at SPMI SID 3, base `0xf000` (`qcom,pmic-analog-codec`, with
  the speaker OCP/boost and MBHC blocks);
- **LPASS digital codec** at `0x152c0000` and its **SoundWire master** at `0x152c1000`
  (`msm-dig-codec`, `msm_sdw_codec`); the WSA881x amplifiers are not fitted
  (`qcom,wsa-disable`);
- **ADSP** (LPASS Hexagon) at `0x15700000`, TrustZone PAS id **1**, firmware `adsp`,
  carve-out `0x92a00000` + 30 MiB;
- the stock vendor image's `audio_platform_info_intcodec.xml` maps the speaker to AFE
  port **`INT4_MI2S_RX`**, headphones/handset to `INT0_MI2S_RX` and the built-in mic to
  `INT3_MI2S`; the speaker mixer path is `INT4_MI2S_RX -> RX4/RX5 -> COMP -> Spkr BOOST
  -> SWR DAC_Port` on the PM660L.

So the path is `ASM stream -> ADM COPP -> AFE INT4_MI2S_RX -> LPASS digital codec/SWR ->
PM660L codec -> speaker`. SLIMbus and WCD9335 are not part of it.

## iOS side

iOS 16 on this port has no `IOAudio2` device; Apple's audio kernel drivers are closed and
not in the open-source XNU build. As in the topaz port, the user-visible device will be a
userland AudioServer plug-in in `/System/Library/Audio/Plug-Ins/HAL` presenting
`Speaker` (and the `Hawking` companion), writing 48 kHz stereo S16_LE frames to a kernel
`/dev/lavender-audio` node. The kernel then feeds the AFE path above. The topaz plug-in
(`refs/ios-topaz/userland/audio/audio_plugin.c`) is the template.

## Ladder (patches 0500–0599)

| Patch | What | State |
| --- | --- | --- |
| `0500` | read-only probe: GCC LPASS GDSC/vote, Q6SS, LPASS SMMU, digital codec/MCLK/AVTIMER/pinctrl, SMEM TOC + ADSP partition items, APCS IPC | **device run** (`0505` kernel, `lavaud=3`); CI `44927793793` green |
| `0501` | LPASS/ADSP power-up (SMMU vote, GDSC un-collapse, re-read Q6SS); restores the collapse on failure | device run reached this path, but the old order returned at the SMMU CBCR before the GDSC; retested by `0507` |
| `0502` | read `adsp.mdt` + `adsp.bNN` from the modem FAT16, parse the ELF/hash table and check every segment against the `0x92a00000` carve-out (read-only dry run) | **device run** (`lavaud=3`): 20 blobs, 29,018,084 bytes, 0 bad; `0508` adds the 0x23a000 BSS phdr and fixes the hash parser |
| `0503` | TrustZone PAS load (`lavaud=4`): refuse over stale SMEM, `INIT_IMAGE`, `MEM_SETUP`, copy the segments into `0x92a00000`, `AUTH_AND_RESET`, then read the Q6SS; `lavaudforce=1` overrides the stale check | **device run**: INIT_IMAGE and MEM_SETUP `ret 0 res 0`; copy wedged at B04/0x92a20000 (0508b) |
| `0504` | read-only inventory after PAS (`lavaud=5`): wait up to 3 s for the ADSP's SMP2P item, dump the apps↔ADSP partition items, `$SMP` headers/entries and the GLINK fifo candidates | written; pending device boot |
| `0505` | fix the SDM660 SMP2P **v1 packed header** (`feature_version`/`rem_loc_proc_id`/`valid_total_ent`, not the SM6225 layout) and print the vendor ids: AP→ADSP 429, ADSP→AP 443, GLINK 478/479/480 | written; the pre-PAS partition dump from `lavaud=3` is empty (no entries yet) |
| `0506` | `lavaud=6`: creates the AP SMP2P item 429 in the apps↔ADSP partition (hwlock 3, v1 header, `master-kernel`/`sleepstate`), kicks the ADSP on APCS bit 10 and waits up to 5 s for item 443's `slave-kernel` READY. First SMEM write of the series | written; pending device boot |
| `0507` | power-order fix from the first device log: the LPASS ADSP GDSC must be un-collapsed **before** voting the SMMU branch; the old order left the branch at `80000001` (EN, OFF). GDSC first, then CBCR, with the old failure text preserved | **device-verified**: GDSC `80000000` and CBCR `00000001` |
| `0508` | PAS metadata/hash fixes from that log: find the hash phdr by `p_flags` at phdr+24 (`PT_NULL`, 7176 bytes); assemble header+phdrs+hash for `INIT_IMAGE` (the MDT is that concatenation even though `p_offset` lies); load and zero the `B22` BSS phdr (`filesz 0`, 0x23a000); require SCM x1 status; check the ELF entry; never read the Q6SS when the LPASS domain reported off | **device-verified** through MEM_SETUP; CI run `44942180169` green |
| `0508b` | carve-out copy diagnostics from the `lavaud=4` hang: byte-wise `audio_io_copy`/`audio_io_zero` (the handoff says only byte stores are safe), `lavaudprobe=1` reads nine carve-out offsets and prints each 256 KiB read/copy point, `lavaudcopy=0` skips the segment copy to test a preloaded carve-out | written; pending kernel CI and device boot |
| `0509` | GLINK `lpass` edge 478/479/480, channel open/version and APR `apr_audio_svc` | planned |
| `0510` | PM660L codec over SPMI: add an isolated lavender SPMI arbiter v3 path (`0x0800f000`, observer `0x09400000 + 0x8000*apid`) and read the PM660L (SID 3, peripheral `0xf0`) ID/revision registers at `0xf000` (`lavaud=8`, read-only). Supplies, reset, MCLK, HP/SPK/MBHC come next | **device-verified read-only**: `0xF004=0x23` (digital PERPH_TYPE), `0xF005=0x04`; all reads return 0 |
| `0510b`–`0511c` | AFE `INT4_MI2S_RX` clock/I2S/start; 12-byte `mem_mapping_hdr`; 32-byte APR header | **device-verified**: all status 0 |
| `0512`–`0513d` | ADM `DEVICE_OPEN_V5`/route; ASM open/format/run; intents and `RX_DONE` | **device-verified** |
| `0514`/`0514b` | 16 KiB 1 kHz tone, map and write; PM660L clock block/PA/boost | **data path verified**, no sound |
| `0515`/`0515b` | read-only PM660L clock/PA state | device-verified |
| `0516`–`0518` | MCLK register, clock block, PA with map handle 0 | device-verified, no sound |
| `0519` | read-only LPASS digital codec state | **hangs the kernel; do not use** |
| `0520` | LPASS MCLK `0x15020018 = 1` | device-verified |
| `0521` | primary MI2S `INT0 0x102e` experiment | device-verified, no sound (the speaker is INT4) |
| `0522` | read-only SWR master state | **stalls at the read**; the DSP owns the block |
| `0523` | AFE remote LPASS vote (`0x100f4`) | status 3 (`unsupported`) for MACRO/DCODEC |
| `0524` | SWR master soft reset | **stalls the audio thread** |
| `0525` | SWR NPL (`0x307`) + INT_MCLK_1 (`0x306`) AFE clocks | clocks accepted; SWR write still stalls |
| `0526` | vote variants (blocks 2/3/4, src 1) | only **AVTIMER (2)** returns a handle |
| `0527`+ | AFE topology (`ADD_TOPOLOGIES`, ACDB 15) or the LPASS clock controller; then SWR master init and the PM660L SWR DAC port | next |

## Running the probe

Build the shim with the audio boot args and boot it like any other test image:

```
lavaud=1 lavauddelay=25    # read-only probe
lavaud=2 lavauddelay=25    # probe + LPASS ADSP power-up
lavaud=3 lavauddelay=25    # + adsp.mdt/adsp.bNN dry run from the modem FAT16
lavaud=4 lavauddelay=25    # + TrustZone PAS load and ADSP start
lavaud=5 lavauddelay=25    # + post-PAS SMEM/SMP2P inventory (read only)
lavaud=6 lavauddelay=25    # + create SMP2P out 429, kick the ADSP, wait READY
```

`lavaud=0` (or absent) keeps the driver silent. The thread waits 25 s after the eMMC
probe so the persistent log and the USB live log are up, then announces each access 2 s
in advance. Expected lines in `SANTONILOG1` / the UDP live log:

```
SWEET AUDIO: A0/A1 probe (lavaud=N) in 25 s
SWEET AUDIO: gcc lpass_smmu_cbcr ... lpass_adsp_gdscr ...
SWEET AUDIO: LPASS ADSP domain is ON|OFF
SWEET AUDIO: adsp gdscr before/after ...       (lavaud>=2, only if off)
SWEET AUDIO: smmu cbcr before/after ...        (lavaud>=2, only if off; after the GDSC)
SWEET AUDIO: q6 reset ...                      (domain on)
SWEET AUDIO: lpass smmu sCR0 ...
SWEET AUDIO: codec ... swr ...
SWEET AUDIO: smem TOC ... apps<->adsp ... item ... (SMP2P/GLINK ids)
SWEET AUDIO: apcs ipc ...
SWEET AUDIO: ADSP.MDT ... hash phdr N at off+len (inline|ADSP.Bnn blob)
SWEET AUDIO: ADSP firmware dry run: N segments, ... bad, N relocatable  (lavaud>=3)
SWEET AUDIO: ADSP metadata N bytes ... ADSP image start..end, entry ...  (lavaud>=4)
SWEET AUDIO: PAS init_image/mem_setup/auth_and_reset: ret ... res ...
SWEET AUDIO: probe done (lavaud=N)
```

At `lavaud=1`, if the domain is off after ABL, the probe deliberately skips the Q6SS,
codec and SMMU reads: a read of a gated LPASS block on this SoC can hang the bus.
`lavaud=2` is the step that turns the domain on and then re-reads them; if the GDSC never
reports `PWR_ON`, the collapse bit is put back and the rest is skipped. `0507` powers the
GDSC before voting the SMMU branch; `0508` composes the metadata for `INIT_IMAGE`, refuses
to start PAS without a hash table or with an entry outside every segment, checks the SCM
x1 result as well as x0, and does not touch the Q6SS after auth when the LPASS domain
reported off.

## References

- Hardware facts and the full ladder: [`docs/AUDIO-BRIEF.md`](AUDIO-BRIEF.md)
- Reusable ADSP/GLINK/APR shape: `refs/ios-topaz/xnu/patches/0144`–`0146`,
  `refs/ios-lavender/drivers/audio/hakios/`
- TrustZone PIL sequence: `xnu/patches/0241` (GPU zap) and Linux
  `drivers/soc/qcom/subsys-pil-tz.c`
- Vendor codec reference: `MiCode/Xiaomi_Kernel_OpenSource`, branch `lavender-q-oss`,
  `sound/soc/codecs/` (`wcd9335` is not used; the PM660L driver and `msm-dig-codec`
  are the ones to read)
