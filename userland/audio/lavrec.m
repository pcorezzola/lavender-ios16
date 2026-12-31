/*
 * lavrec [seconds [FILE]]: records with the iOS recorder (AVAudioRecorder) and prints the levels it reports, twice a second.
 * The recording is deleted at the end unless a FILE to keep it in is given.
 */
#import <Foundation/Foundation.h>
#import <AVFoundation/AVFoundation.h>
int main(int c, char **v) { @autoreleasepool {
	double secs = c > 1 ? atof(v[1]) : 5; NSString *path = c > 2 ? @(v[2]) : @"/var/tmp/lavrec.caf";
	AVAudioSession *s = AVAudioSession.sharedInstance; NSError *e = nil;
	setvbuf(stdout, NULL, _IOLBF, 0);
	BOOL k = [s setCategory:AVAudioSessionCategoryPlayAndRecord error:&e]; printf("category %d %s\n", k, e.description.UTF8String);
	e = nil; k = [s setActive:YES error:&e]; printf("active %d %s\n", k, e.description.UTF8String);
	printf("permission %.4s input available %d\nroute %s\n", (char[]){ (char)(s.recordPermission >> 24), (char)(s.recordPermission >> 16),
	    (char)(s.recordPermission >> 8), (char)s.recordPermission }, s.inputAvailable, s.currentRoute.description.UTF8String);
	NSDictionary *f = @{ AVFormatIDKey: @(kAudioFormatLinearPCM), AVSampleRateKey: @48000, AVNumberOfChannelsKey: @1, AVLinearPCMBitDepthKey: @16 };
	e = nil; AVAudioRecorder *r = [[AVAudioRecorder alloc] initWithURL:[NSURL fileURLWithPath:path] settings:f error:&e];
	r.meteringEnabled = YES; printf("recorder %p %s\n", r, e.description.UTF8String); printf("record %d\n", [r record]);
	for (int i = 1; i <= secs * 2; i++) {
		[NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:.5]]; [r updateMeters];
		printf("%.1f s average %.1f dB peak %.1f dB\n", r.currentTime, [r averagePowerForChannel:0], [r peakPowerForChannel:0]);
	}
	[r stop];
	printf("%llu bytes\n", [NSFileManager.defaultManager attributesOfItemAtPath:path error:nil].fileSize);
	if (c <= 2) [r deleteRecording];
	[s setActive:NO error:nil];
} return 0; }
