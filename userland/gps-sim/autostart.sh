#!/usr/bin/env bash
# Start lavsignal at boot. This changes launchd's job cache on the phone's root filesystem, so it has to be run again after
# the root image is flashed again. Takes effect after a reboot. Same method as tools/bt-phone-setup.sh.
#
#   userland/gps-sim/autostart.sh apply LAVSIGNAL   copy the program and add the job (the cache is backed up first)
#   userland/gps-sim/autostart.sh remove            take the job out again
#
# SWEET_PHONE (default root@192.168.7.2), SWEET_SSH_KEY (default ~/.ssh/id_ed25519_lavender).
set -eu

PHONE=${SWEET_PHONE:-root@192.168.7.2}
KEY=${SWEET_SSH_KEY:-$HOME/.ssh/id_ed25519_lavender}
# launchd reads its jobs from this cache. It holds every daemon (ssh too): a damaged file leaves the phone without services.
PLIST=/System/Library/xpc/launchd.plist
BACKUP=/var/root/launchd.plist.before-lavsignal
TOOL=/usr/local/bin/lavsignal
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
phone() { ssh -i "$KEY" -o BatchMode=yes -o ConnectTimeout=15 "$PHONE" "$@"; }
sum() { shasum -a 256 < "$1" | cut -d' ' -f1; }

# Write beside the target, check it, then rename.
install_file() {    # local remote mode
	s=$(sum "$1")
	phone "set -e; cat > $2.tmp; [ \$(sha256sum < $2.tmp | cut -d' ' -f1) = $s ]; chown root:wheel $2.tmp; chmod $3 $2.tmp; mv $2.tmp $2; sync" < "$1"
}

edit() {    # add|remove in out
	python3 - "$@" <<'EOF'
import plistlib, sys
mode, src, dst = sys.argv[1:4]
data = open(src, "rb").read()
d = plistlib.loads(data)
jobs = d["LaunchDaemons"]
before = len(jobs)
key = "/System/Library/LaunchDaemons/com.lavender.lavsignal.plist"
if mode == "add":
    jobs[key] = {"Label": "com.lavender.lavsignal", "ProgramArguments": ["/usr/local/bin/lavsignal"],
                 "RunAtLoad": True, "KeepAlive": {"SuccessfulExit": False}, "UserName": "root"}
else:
    jobs.pop(key, None)
assert abs(len(jobs) - before) <= 1 and any("dropbear" in k for k in jobs), "unexpected job cache"
fmt = plistlib.FMT_BINARY if data[:8] == b"bplist00" else plistlib.FMT_XML
open(dst, "wb").write(plistlib.dumps(d, fmt=fmt, sort_keys=False))
assert plistlib.loads(open(dst, "rb").read()) == d
print("jobs: %d -> %d" % (before, len(jobs)))
EOF
}

case ${1:-} in
apply|remove)
	mode=add
	if [ "$1" = apply ]; then
		[ -s "${2:-}" ] || { echo "usage: $0 apply LAVSIGNAL" >&2; exit 2; }
		phone "mkdir -p /usr/local/bin"
		install_file "$2" $TOOL 755
	else
		mode=remove
	fi
	phone "cat $PLIST" > "$TMP/current.plist"
	edit $mode "$TMP/current.plist" "$TMP/new.plist"
	phone "[ -e $BACKUP ] || cp -p $PLIST $BACKUP"
	install_file "$TMP/new.plist" $PLIST 644
	echo "done; reboot the phone"
	;;
*)
	echo "usage: $0 apply LAVSIGNAL | remove" >&2
	exit 2
	;;
esac
