# GPS and SIM card (patches 0708-0751, 1200, 1210, 1212 and 1218)

**Status 2027-01-01, on the phone:** the modem stays up, the SIM in slot 2 is detected (`card PRESENT`) and the GPS hears
satellites (2 at most, 30 dB-Hz at best). **No position yet:** that needs 4 and a wide open sky.

Both live in the modem (MSS). iOS does not talk to them: a kernel driver, `drivers/wifi/lavender_qmi.c`, uses Qualcomm's QMI
messages over the link that the Wi-Fi work already built (modem boot, SMEM, GLINK, QRTR, rmtfs, tftp, pd-mapper).

| Boot-arg | What it does |
| --- | --- |
| `lavgps=1` | Gives the modem the 2 MiB its GPS engine asks for (memshare), then runs a standalone GPS session |
| `lavsim=1` | Reads the SIM card state and the modem mode. Sends nothing over the air |
| `lavsim=2` | The same, and also sets the modem online, activates the SIM application and follows the network registration. **Transmits** |

They need `sweetwlan=3 sweetmodem=3 sweetmodemdelay=45`. With `lavgps` or `lavsim` the Wi-Fi part of the modem is not started: its
chip has no power yet, and patches 0752 and later (RPM power votes, not included here) reset the phone.

## Reading the result

In the live log: `SWEET GPS:`, `SWEET SIM:` and `SWEET QMI:`. Over SSH, `lavstate` prints the sysctls `debug.lav_gps` and
`debug.lav_sim` (root only; the phone has no `sysctl` tool). Build it on macOS with `userland/gps-sim/build.sh OUTDIR`, copy it to
`/usr/local/bin` as `docs/SSH.md` explains ("Copy files"), and run:

```powershell
ssh -i $HOME\.ssh\id_ed25519_lavender root@192.168.7.2 /usr/local/bin/lavstate gps
```

Coordinates are only in the sysctl, never in the log. The driver never asks for the ICCID, IMSI or phone number.

- GPS works: `session STARTED`, then `N satellites heard`, then `POSITION`. A first fix without network help needs open sky and can
  take many minutes; indoors, satellites heard is already a good result.
- Shim 1200 (2026-12-31): the modem started, but `modemst2` could not be copied to RAM and the GPS service never came up. Fixed in 1202.
- SIM read works: `card PRESENT ... application type 2 READY` (or `PIN required`).

## What kept the modem from running

- The modem's `diag` task starved and the modem crashed 44 s after READY (`dog_hb.c:266:Task starvation: diag`). It wants
  the DIAG sockets Android serves over QRTR: service `0x1001`, instances 0 (control), 2 (data) and 4 (DCI), plus a feature
  mask (patch 1212). With them it did not crash again. `SWEET DIAG:` lines show the exchange.
- Patch 1210 acknowledges every GLINK channel the modem opens, as Linux does. It did not change the crash.
- Seen once: after several warm reboots the phone looped while loading the modem. Powering it off and unplugging it for 30 s
  cured it. Cause not established.

## Network registration

With `lavsim=2` the USIM application stays `detected` until somebody starts the primary provisioning session (Android's RIL
does). Patch 1218 sends it once (QMI UIM `0x38`). Seen on 2027-01-01: application `READY`, then `network REGISTERED, operator
722-310`, still registered 4 minutes later. Some boots reset right after activation, with a damaged battery reading about
2.5 V; the link between the two is not proven. iOS itself shows no signal.

## Signal bars in iOS

`userland/gps-sim/lavsignal` reads `debug.lav_sim` and publishes it through SystemStatus' telephony domain, so the status bar
shows the real registration, operator and (patch 1224) signal strength. `userland/gps-sim/autostart.sh apply OUT/lavsignal` makes it
start at every boot (on shims without `lavsim=` it exits at once); `autostart.sh remove` takes it out. It is
only an indicator: iOS still has no telephony (no `baseband` node, `CommCenter` does not run).

## Storage

The modem's EFS partitions are read once into RAM. Its writes change that copy only; the flash is never written.

## Not done

- iOS apps do not get the position: `locationd` still has no GPS provider.
- Calls, SMS and mobile data: iOS needs a baseband that `CommCenter` understands, a much larger job than reading the SIM.

## Tests

`tests/host/test_lavender_qmi.c` plays the modem's side (memshare, session start, lost answers, positions, SIM states) and sends
300,000 malformed packets against a guard page:
`clang -fsanitize=undefined -fsanitize-trap=all -Wall -Wextra -Wno-unused-function -Itests/host -o /tmp/t tests/host/test_lavender_qmi.c && /tmp/t`
