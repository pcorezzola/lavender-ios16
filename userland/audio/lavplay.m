/* lavplay ID | lavplay FILE [seconds]: a system sound, or a file through AVAudioPlayer; says what iOS answers. */
#import <Foundation/Foundation.h>
#import <AudioToolbox/AudioToolbox.h>
#import <AVFoundation/AVFoundation.h>
int main(int c, char **v) { @autoreleasepool {
	if (c < 2) return 1;
	NSString *a = @(v[1]); double secs = c > 2 ? atof(v[2]) : 5;
	AVAudioSession *s = AVAudioSession.sharedInstance; NSError *e = nil;
	if ([a hasPrefix:@"/"]) {
		BOOL k = [s setCategory:AVAudioSessionCategoryPlayback error:&e]; printf("category %d %s\n", k, e.description.UTF8String);
		e = nil; k = [s setActive:YES error:&e]; printf("active %d %s\n", k, e.description.UTF8String);
		e = nil; AVAudioPlayer *p = [[AVAudioPlayer alloc] initWithContentsOfURL:[NSURL fileURLWithPath:a] error:&e];
		printf("player %p %s\n", p, e.description.UTF8String); p.volume = 1; printf("play %d, %.1f s\n", [p play], p.duration);
		printf("route %s volume %.2f\n", s.currentRoute.description.UTF8String, s.outputVolume);
		[NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:secs]]; printf("at %.2f playing %d\n", p.currentTime, p.playing); [p stop];
	} else {
		__block int done = 0; printf("route %s volume %.2f\n", s.currentRoute.description.UTF8String, s.outputVolume);
		AudioServicesPlaySystemSoundWithCompletion((SystemSoundID)a.intValue, ^{ done = 1; });
		for (int i = 0; i < secs * 10 && !done; i++) [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:.1]];
		printf("system sound %d done %d\n", a.intValue, done);
	}
} return 0; }
