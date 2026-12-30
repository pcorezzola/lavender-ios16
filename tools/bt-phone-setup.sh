#!/usr/bin/env bash
# Point the phone's stock bluetoothd at the lavender Bluetooth port (docs/BLUETOOTH.md).
# This changes a file on the phone's root filesystem, so it has to be run again
# after the root image is flashed again. Takes effect after a reboot.
#
#   tools/bt-phone-setup.sh status    show the current environment of bluetoothd
#   tools/bt-phone-setup.sh apply     back the plist up and add the two variables
#   tools/bt-phone-setup.sh restore   put the backed-up plist back
#
# SWEET_PHONE (default root@192.168.7.2), SWEET_SSH_KEY (default
# ~/.ssh/id_ed25519_lavender), PYTHON (default python3).
set -eu

PHONE=${SWEET_PHONE:-root@192.168.7.2}
KEY=${SWEET_SSH_KEY:-$HOME/.ssh/id_ed25519_lavender}
PY=${PYTHON:-python3}
"$PY" -c '' 2>/dev/null || PY=python
PLIST=/System/Library/LaunchDaemons/com.apple.bluetoothd.plist
# Not in LaunchDaemons: launchd must not load the copy.
BACKUP=/var/root/com.apple.bluetoothd.plist.before-bt
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

phone() { ssh -i "$KEY" -o BatchMode=yes -o ConnectTimeout=15 "$PHONE" "$@"; }

# Replace the plist from stdin: write beside it, then rename.
install_plist() {
	phone "set -e; cat > $PLIST.tmp; chown root:wheel $PLIST.tmp; chmod 644 $PLIST.tmp; mv $PLIST.tmp $PLIST; sync"
}

# edit_plist show|add FILE [OUT]
edit_plist() {
	"$PY" - "$@" <<'EOF'
import plistlib, sys
mode, src = sys.argv[1], sys.argv[2]
with open(src, "rb") as f:
    d = plistlib.load(f)
env = d.setdefault("EnvironmentVariables", {})
if mode == "add":
    # Without BT_CHIP bluetoothd crashes on this board (no chipset object).
    env["BT_CHIP"] = "ACI BT"
    env["BT_HCI_TRANSPORT"] = "H4BC:POSIX:com.apple.uart.bluetooth,115200"
    with open(sys.argv[3], "wb") as f:
        plistlib.dump(d, f, fmt=plistlib.FMT_BINARY, sort_keys=False)
for k in sorted(env):
    print("  %s=%s" % (k, env[k]))
EOF
}

fetch() { phone "cat $PLIST" > "$TMP/current.plist"; }

case ${1:-} in
status)
	fetch
	edit_plist show "$TMP/current.plist"
	phone "ls -l $BACKUP* 2>/dev/null || echo 'no backup on the phone'"
	;;
apply)
	fetch
	if edit_plist show "$TMP/current.plist" | grep -q 'BT_CHIP='; then
		echo "already applied; nothing changed"
		exit 0
	fi
	phone "[ -e $BACKUP ] || cp -p $PLIST $BACKUP"
	edit_plist add "$TMP/current.plist" "$TMP/new.plist"
	install_plist < "$TMP/new.plist"
	echo "applied; reboot the phone"
	;;
restore)
	phone "[ -s $BACKUP ]" || { echo "no backup at $BACKUP on the phone" >&2; exit 1; }
	phone "cat $BACKUP" | install_plist
	echo "restored; reboot the phone"
	;;
*)
	echo "usage: $0 status|apply|restore" >&2
	exit 2
	;;
esac
