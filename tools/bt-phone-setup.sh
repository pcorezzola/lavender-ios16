#!/usr/bin/env bash
# Point the phone's stock bluetoothd at the lavender Bluetooth port (docs/BLUETOOTH.md).
# This changes a file on the phone's root filesystem, so it has to be run again
# after the root image is flashed again. Takes effect after a reboot.
#
#   tools/bt-phone-setup.sh status    show the current environment of bluetoothd
#   tools/bt-phone-setup.sh apply     back the plist up, add the two variables and
#                                     set the MobileGestalt cache aside
#   tools/bt-phone-setup.sh bluetool FILE  install the BlueTool stand-in
#                                     (userland/bluetooth/build.sh builds it)
#   tools/bt-phone-setup.sh restore   put the plist and BlueTool back
#
# SWEET_PHONE (default root@192.168.7.2), SWEET_SSH_KEY (default
# ~/.ssh/id_ed25519_lavender), PYTHON (default python3).
set -eu

PHONE=${SWEET_PHONE:-root@192.168.7.2}
KEY=${SWEET_SSH_KEY:-$HOME/.ssh/id_ed25519_lavender}
PY=${PYTHON:-python3}
"$PY" -c '' 2>/dev/null || PY=python
# launchd reads its jobs from this cache, not from LaunchDaemons/*.plist. It
# holds every daemon (ssh too): a damaged file leaves the phone without services.
PLIST=/System/Library/xpc/launchd.plist
BACKUP=/var/root/launchd.plist.before-bt
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

phone() { ssh -i "$KEY" -o BatchMode=yes -o ConnectTimeout=15 "$PHONE" "$@"; }

# Replace the cache with a local file: write beside it, check it, then rename.
install_plist() {
	sum=$(sha256sum < "$1" | cut -d' ' -f1)
	phone "set -e; cat > $PLIST.tmp; [ \$(sha256sum < $PLIST.tmp | cut -d' ' -f1) = $sum ]; chown root:wheel $PLIST.tmp; chmod 644 $PLIST.tmp; mv $PLIST.tmp $PLIST; sync" < "$1"
}

# edit_plist show|add FILE [OUT]
edit_plist() {
	"$PY" - "$@" <<'EOF'
import plistlib, sys
mode, src = sys.argv[1], sys.argv[2]
with open(src, "rb") as f:
    d = plistlib.load(f)
job = d["LaunchDaemons"]["/System/Library/LaunchDaemons/com.apple.bluetoothd.plist"]
env = job.setdefault("EnvironmentVariables", {})
if mode == "add":
    # Without BT_CHIP bluetoothd crashes on this board (no chipset object).
    env["BT_CHIP"] = "ACI BT"
    env["BT_HCI_TRANSPORT"] = "H4BC:POSIX:com.apple.uart.bluetooth,115200"
    with open(sys.argv[3], "wb") as f:
        with open(src, "rb") as g:
            binary = g.read(8) == b"bplist00"
        plistlib.dump(d, f, fmt=plistlib.FMT_BINARY if binary else plistlib.FMT_XML, sort_keys=False)
for k in sorted(env):
    print("  %s=%s" % (k, env[k]))
EOF
}

TOOL=/usr/sbin/BlueTool
# MobileGestalt's cached answers. One made before there was a Bluetooth node
# keeps Settings without a Bluetooth row; iOS writes a new one at boot.
GESTALT=/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache/Library/Caches/com.apple.MobileGestalt.plist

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
		echo "bluetoothd environment already applied"
	else
		phone "[ -e $BACKUP ] || cp -p $PLIST $BACKUP"
		edit_plist add "$TMP/current.plist" "$TMP/new.plist"
		install_plist "$TMP/new.plist"
		echo "bluetoothd environment applied"
	fi
	# Only once: a cache made after this already knows about Bluetooth.
	phone "if [ -e $GESTALT ] && [ ! -e $GESTALT.before-bt ]; then mv $GESTALT $GESTALT.before-bt; sync; echo 'gestalt cache set aside'; fi"
	echo "reboot the phone"
	;;
bluetool)
	[ -s "${2:-}" ] || { echo "usage: $0 bluetool FILE" >&2; exit 2; }
	sum=$(sha256sum < "$2" | cut -d' ' -f1)
	# .orig is written once, so it stays Apple's binary.
	phone "[ -e $TOOL.orig ] || cp -p $TOOL $TOOL.orig"
	phone "set -e; cat > $TOOL.tmp; [ \$(sha256sum < $TOOL.tmp | cut -d' ' -f1) = $sum ]; chown root:wheel $TOOL.tmp; chmod 755 $TOOL.tmp; mv $TOOL.tmp $TOOL; sync" < "$2"
	echo "installed; reboot the phone"
	;;
restore)
	phone "if [ -s $TOOL.orig ]; then cp -p $TOOL.orig $TOOL.tmp && mv $TOOL.tmp $TOOL; fi"
	phone "[ -s $BACKUP ]" || { echo "no backup at $BACKUP on the phone" >&2; exit 1; }
	phone "cat $BACKUP" > "$TMP/backup.plist"
	install_plist "$TMP/backup.plist"
	phone "if [ -s $GESTALT.before-bt ]; then mv $GESTALT.before-bt $GESTALT; sync; fi"
	echo "restored; reboot the phone"
	;;
*)
	echo "usage: $0 status|apply|bluetool FILE|restore" >&2
	exit 2
	;;
esac
