#!/usr/bin/env bash
# Send the running phone to fastboot over SSH, ready for the next shim
# (kernel patch 0609 and /usr/local/bin/lavreboot on the phone).
# The phone is shared: only run it when your own test is over.
#
# SWEET_PHONE (default root@192.168.7.2), SWEET_SSH_KEY (default
# ~/.ssh/id_ed25519_lavender).
set -u
PHONE=${SWEET_PHONE:-root@192.168.7.2}
KEY=${SWEET_SSH_KEY:-$HOME/.ssh/id_ed25519_lavender}

# The connection dies with the reboot, so only fastboot itself confirms it.
ssh -i "$KEY" -o BatchMode=yes -o ConnectTimeout=15 -o ServerAliveInterval=5 \
	-o ServerAliveCountMax=3 "$PHONE" /usr/local/bin/lavreboot
for _ in $(seq 60); do
	if fastboot devices 2>/dev/null | grep -q fastboot; then
		echo "phone is in fastboot"
		exit 0
	fi
	sleep 2
done
echo "no fastboot device after 2 minutes; check the phone" >&2
exit 1
