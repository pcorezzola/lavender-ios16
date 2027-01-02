#!/usr/bin/env bash
# Put the vibration userland on a running phone over USB (docs/HAPTICS.md). The phone must run a kernel with patch 1300 and
# a shim with lavvib=1.
#
#   tools/haptic-phone-setup.sh apply LavenderAudio.tar LavVibra.tar
#
# It installs the HAL plug-in (userland/audio/install.sh) and the test app (userland/haptic), and sets MobileGestalt's cache
# aside, so that iOS notices the haptics node; reboot the phone afterwards. The cache is renamed, not deleted.
# SWEET_PHONE (default root@192.168.7.2), SWEET_SSH_KEY (default ~/.ssh/id_ed25519_lavender).
set -eu
PHONE=${SWEET_PHONE:-root@192.168.7.2}
KEY=${SWEET_SSH_KEY:-$HOME/.ssh/id_ed25519_lavender}
BASE="$(cd "$(dirname "$0")/.." && pwd)"
GESTALT=/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache/Library/Caches/com.apple.MobileGestalt.plist
phone() { ssh -i "$KEY" -o BatchMode=yes -o ConnectTimeout=15 "$PHONE" "$@"; }

[ "${1:-}" = apply ] && [ -f "${2:-}" ] && [ -f "${3:-}" ] || { sed -n 2,12p "$0"; exit 2; }
phone '[ -c /dev/lavender-haptic ]' || { echo "no /dev/lavender-haptic: this is not a lavvib=1 kernel" >&2; exit 1; }
SWEET_PHONE="$PHONE" bash "$BASE/userland/audio/install.sh" "$2" -i "$KEY" -o BatchMode=yes
phone 'cat > /var/tmp/LavVibra.tar' < "$3"
phone "cd / && tar xf /var/tmp/LavVibra.tar && rm /var/tmp/LavVibra.tar && /var/root/appreg /Applications/LavVibra.app &&
	{ [ ! -f $GESTALT ] || mv $GESTALT $GESTALT.before-haptics; } && sync"
echo "done: reboot the phone"
