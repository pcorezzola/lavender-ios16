#!/bin/bash
# Installs the plug-in on a running phone over USB: ./install.sh out/LavenderAudio.tar [ssh options]
# Undo: move LavenderAudio.driver out of the HAL folder and VirtualAudio.plugin back to HAL.disabled.
set -e
TAR=$1; shift
PHONE="ssh $* root@192.168.7.2"
$PHONE 'cat > /var/tmp/LavenderAudio.tar' < "$TAR"
$PHONE 'H=/System/Library/Audio/Plug-Ins/HAL; L=/Library/Audio/Plug-Ins
cd /var/tmp && tar xf LavenderAudio.tar && rm -rf $H/LavenderAudio.driver && mv LavenderAudio.driver $H/ && rm LavenderAudio.tar
chown -R root:wheel $H/LavenderAudio.driver
# the bring-up root image keeps the virtual audio device out of the way: iOS routes nothing without it
[ -d $L/HAL.disabled/VirtualAudio.plugin ] && mv $L/HAL.disabled/VirtualAudio.plugin $L/HAL/
sync; kill -9 $(ps -A -o pid,args | grep "/usr/sbin/[m]ediaserverd" | while read p r; do echo $p; done)'
