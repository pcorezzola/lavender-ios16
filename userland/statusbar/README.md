# lavstatusbar

Replaces the red bar at the top of the screen with the iPhone X status bar.

UIKit chooses the status bar by comparing the screen with the iPhones it knows. 1080x2340 at scale 3 with the iPhone X's
notch matches none of them, so it draws a red fallback bar (`rdar:45025538`) with no clock and no battery. UIKit reads the
preference `UIStatusBarVisualProviderClassName` (`com.apple.UIKit`) before that comparison; this tool sets it. No code is
injected into any process.

- `build.sh` builds it on a Mac. Copy `out/lavstatusbar` to `/var/root` on the phone.
- `lavstatusbar on` selects `_UIStatusBarVisualProvider_Split1125`, `lavstatusbar off` goes back to UIKit's own choice, and
  with no argument it only prints the current value. `lavstatusbar on CLASS` selects another class.
- Restart SpringBoard after a change: `kill -9` its process, launchd starts it again.
- The value is stored in `/var/mobile/Library/Preferences/com.apple.UIKit.plist`, so a new root image needs it again.
