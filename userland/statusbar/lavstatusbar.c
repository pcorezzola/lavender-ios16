/*
 * lavstatusbar [on [CLASS] | off]: which status bar UIKit draws, through its own preference (no code in any process).
 * _UIStatusBarGetVisualProviderClassForScreen looks at UIStatusBarVisualProviderClassName in com.apple.UIKit before it matches the screen
 * against the iPhones it knows. 1080x2340 at scale 3 with the iPhone X's notch matches none, and UIKit draws its red fallback bar
 * (rdar:45025538), with no clock and no battery. Restart SpringBoard after a change. Without an argument it only reads.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <stdio.h>
#include <string.h>
#define KEY CFSTR("UIStatusBarVisualProviderClassName")
#define APP CFSTR("com.apple.UIKit")
#define USER CFSTR("mobile")
int main(int c, char **v) {
	if (c > 1 && strcmp(v[1], "on") && strcmp(v[1], "off")) { fprintf(stderr, "lavstatusbar [on [CLASS] | off]\n"); return 2; }
	if (c > 1) {
		CFStringRef s = NULL;
		if (!strcmp(v[1], "on")) s = CFStringCreateWithCString(NULL, c > 2 ? v[2] : "_UIStatusBarVisualProvider_Split1125", kCFStringEncodingUTF8);
		CFPreferencesSetValue(KEY, s, APP, USER, kCFPreferencesAnyHost);
		if (!CFPreferencesSynchronize(APP, USER, kCFPreferencesAnyHost)) { fprintf(stderr, "not saved\n"); return 1; }
	}
	CFPropertyListRef r = CFPreferencesCopyValue(KEY, APP, USER, kCFPreferencesAnyHost);
	char b[256] = "(not set: UIKit chooses)";
	if (r) CFStringGetCString(r, b, sizeof(b), kCFStringEncodingUTF8);
	printf("status bar: %s\n", b);
	return 0;
}
