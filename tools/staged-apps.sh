#!/bin/sh
# The basic apps (Calculator, Voice Memos, Notes, Clock...) come with iOS in /private/var/staged_system_apps, and this port never
# installs them. This copies the ones named to /Applications and registers them; the originals stay. Run it on the phone as root:
#   sh staged-apps.sh Calculator VoiceMemos MobileTimer MobileNotes Contacts Files Reminders Compass Magnifier
# It needs /var/root/appreg (userland/haptic). To take one out: /var/root/appreg -u /Applications/X.app; rm -r /Applications/X.app
S=/private/var/staged_system_apps
for a in "$@"; do
  [ -d $S/$a.app ] || { echo "$a: no esta"; continue; }
  [ -e /Applications/$a.app ] && { echo "$a: ya estaba"; continue; }
  cp -a $S/$a.app /Applications/$a.app.new && chown -R root:wheel /Applications/$a.app.new && mv /Applications/$a.app.new /Applications/$a.app && /var/root/appreg /Applications/$a.app
done; sync; df -h / | tail -1
