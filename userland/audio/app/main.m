/*
 * LavMic: try the microphone the way an app uses it (docs/AUDIO.md): ask for the permission, record, show the level, play the
 * recording back. There is one recording at a time, in /var/tmp/lavmic.caf; it is deleted when the app leaves the screen.
 * /var/tmp/lavmic.log gets the permission, the route and the levels, never sound.
 */
#import <UIKit/UIKit.h>
#import <AVFoundation/AVFoundation.h>
#import <AudioToolbox/AudioToolbox.h>

#define RECORDING       @"/var/tmp/lavmic.caf"
#define MAX_SECONDS     20

static void note(NSString *format, ...) NS_FORMAT_FUNCTION(1, 2);

static void
note(NSString *format, ...)
{
	va_list ap;
	FILE *f = fopen("/var/tmp/lavmic.log", "a");

	va_start(ap, format);
	NSString *line = [[NSString alloc] initWithFormat:format arguments:ap];
	va_end(ap);
	if (f != NULL) {
		fprintf(f, "%.1f %s\n", NSProcessInfo.processInfo.systemUptime, line.UTF8String);
		fclose(f);
	}
}

@interface MicController : UIViewController <AVAudioPlayerDelegate>
- (void)forget;
@end

@implementation MicController {
	UILabel *_state, *_level;
	UIProgressView *_bar;
	UIButton *_record, *_play;
	AVAudioRecorder *_recorder;
	AVAudioPlayer *_player;
	NSTimer *_timer;
	float _loudest;
}

- (void)viewDidLoad
{
	[super viewDidLoad];
	self.view.backgroundColor = UIColor.systemBackgroundColor;
	UIStackView *stack = [UIStackView new];
	stack.axis = UILayoutConstraintAxisVertical;
	stack.spacing = 20;
	stack.translatesAutoresizingMaskIntoConstraints = NO;
	[self.view addSubview:stack];
	UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
	[NSLayoutConstraint activateConstraints:@[
		[stack.topAnchor constraintEqualToAnchor:safe.topAnchor constant:24],
		[stack.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:20],
		[stack.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-20],
	]];

	__weak MicController *me = self;
	_state = [self label:@"Tocá Grabar y hablale al teléfono." style:UIFontTextStyleTitle2];
	_level = [self label:@"Nivel: --" style:UIFontTextStyleBody];
	_bar = [[UIProgressView alloc] initWithProgressViewStyle:UIProgressViewStyleDefault];
	_bar.transform = CGAffineTransformMakeScale(1, 4);
	_record = [self button:@"Grabar" action:^{ [me recordOrStop]; }];
	_play = [self button:@"Escuchar" action:^{ [me play]; }];
	_play.enabled = NO;
	UIButton *shake = [self button:@"Probar vibración" action:^{
		[[[UIImpactFeedbackGenerator alloc] initWithStyle:UIImpactFeedbackStyleHeavy] impactOccurred];
		AudioServicesPlaySystemSound(kSystemSoundID_Vibrate);
	}];
	for (UIView *v in @[ _state, _bar, _level, _record, _play, shake ]) {
		[stack addArrangedSubview:v];
	}
	note(@"LavMic open, permission %ld", (long)AVAudioSession.sharedInstance.recordPermission);
}

- (UILabel *)label:(NSString *)text style:(UIFontTextStyle)style
{
	UILabel *l = [UILabel new];
	l.text = text;
	l.numberOfLines = 0;
	l.font = [UIFont preferredFontForTextStyle:style];
	return l;
}

- (UIButton *)button:(NSString *)title action:(void (^)(void))block
{
	UIButtonConfiguration *c = UIButtonConfiguration.filledButtonConfiguration;
	c.title = title;
	c.buttonSize = UIButtonConfigurationSizeLarge;
	return [UIButton buttonWithConfiguration:c primaryAction:[UIAction actionWithHandler:^(__unused UIAction *a) { block(); }]];
}

- (void)setTitle:(NSString *)title of:(UIButton *)button
{
	UIButtonConfiguration *c = button.configuration;
	c.title = title;
	button.configuration = c;
}

- (void)fail:(NSString *)what error:(NSError *)error
{
	_state.text = [NSString stringWithFormat:@"%@: %@", what, error.localizedDescription ?: @"sin detalle"];
	note(@"FAILED %@: %@", what, error);
}

- (void)recordOrStop
{
	if (_recorder != nil) {
		[self stop];
		return;
	}
	_record.enabled = NO;
	_state.text = @"Esperando el permiso…";
	[AVAudioSession.sharedInstance requestRecordPermission:^(BOOL granted) {
		dispatch_async(dispatch_get_main_queue(), ^{
			self->_record.enabled = YES;
			note(@"permission %s", granted ? "granted" : "denied");
			if (granted) {
				[self record];
			} else {
				self->_state.text = @"iOS no dio permiso para el micrófono. Ajustes > Privacidad > Micrófono.";
			}
		});
	}];
}

- (void)record
{
	AVAudioSession *session = AVAudioSession.sharedInstance;
	NSError *error = nil;

	[_player stop];
	_player = nil;
	if (![session setCategory:AVAudioSessionCategoryPlayAndRecord mode:AVAudioSessionModeDefault
	    options:AVAudioSessionCategoryOptionDefaultToSpeaker error:&error] || ![session setActive:YES error:&error]) {
		[self fail:@"No se pudo activar el audio" error:error];
		return;
	}
	AVAudioRecorder *r = [[AVAudioRecorder alloc] initWithURL:[NSURL fileURLWithPath:RECORDING] settings:@{
		AVFormatIDKey: @(kAudioFormatLinearPCM), AVSampleRateKey: @48000, AVNumberOfChannelsKey: @1, AVLinearPCMBitDepthKey: @16,
	} error:&error];
	r.meteringEnabled = YES;
	if (r == nil || ![r recordForDuration:MAX_SECONDS]) {
		[self fail:@"No se pudo grabar" error:error];
		return;
	}
	note(@"recording from %@", session.currentRoute.inputs.firstObject.portType ?: @"nothing");
	_recorder = r;
	_loudest = -160;
	_play.enabled = NO;
	_state.text = @"Grabando… hablá ahora.";
	[self setTitle:@"Parar" of:_record];
	_timer = [NSTimer scheduledTimerWithTimeInterval:0.15 target:self selector:@selector(measure) userInfo:nil repeats:YES];
}

- (void)measure
{
	[_recorder updateMeters];
	if (!_recorder.recording) {
		[self stop];
		return;
	}
	float peak = [_recorder peakPowerForChannel:0];

	_loudest = MAX(_loudest, peak);
	_bar.progress = MAX(0, MIN(1, (peak + 70) / 70));
	_level.text = [NSString stringWithFormat:@"Nivel: %.0f dB · máximo: %.0f dB", peak, _loudest];
}

- (void)stop
{
	[_timer invalidate];
	_timer = nil;
	[_recorder stop];
	_recorder = nil;
	_bar.progress = 0;
	[self setTitle:@"Grabar" of:_record];

	NSError *error = nil;
	AVAudioPlayer *p = [[AVAudioPlayer alloc] initWithContentsOfURL:[NSURL fileURLWithPath:RECORDING] error:&error];
	note(@"recorded %.1f s, loudest %.1f dB", p.duration, _loudest);
	if (p == nil || p.duration < 0.2) {
		[self fail:@"La grabación quedó vacía" error:error];
		return;
	}
	_state.text = _loudest <= -100 ? @"Grabó, pero solo silencio: iOS no recibió sonido." :
	    [NSString stringWithFormat:@"Grabados %.0f segundos. Tocá Escuchar.", p.duration];
	_player = p;
	_player.delegate = self;
	_play.enabled = YES;
}

- (void)play
{
	_player.currentTime = 0;
	if ([_player play]) {
		_state.text = @"Reproduciendo…";
		note(@"playing");
	} else {
		[self fail:@"No se pudo reproducir" error:nil];
	}
}

- (void)audioPlayerDidFinishPlaying:(__unused AVAudioPlayer *)player successfully:(BOOL)flag
{
	_state.text = flag ? @"¿Te escuchaste? Podés grabar de nuevo." : @"La reproducción se cortó.";
	note(@"played, %s", flag ? "whole" : "cut");
}

/* Nobody's voice stays on the phone. */
- (void)forget
{
	if (_recorder != nil) {
		[self stop];
	}
	[_player stop];
	_player = nil;
	_play.enabled = NO;
	_state.text = @"Tocá Grabar y hablale al teléfono.";
	[NSFileManager.defaultManager removeItemAtPath:RECORDING error:nil];
	[AVAudioSession.sharedInstance setActive:NO error:nil];
}
@end

@interface AppDelegate : UIResponder <UIApplicationDelegate>
@property (nonatomic, strong) UIWindow *window;
@end

@implementation AppDelegate
- (BOOL)application:(__unused UIApplication *)app didFinishLaunchingWithOptions:(__unused NSDictionary *)options
{
	self.window = [[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];
	self.window.rootViewController = [MicController new];
	[self.window makeKeyAndVisible];
	return YES;
}

- (void)applicationDidEnterBackground:(__unused UIApplication *)app
{
	[(MicController *)self.window.rootViewController forget];
}
@end

int
main(int argc, char **argv)
{
	@autoreleasepool {
		return UIApplicationMain(argc, argv, nil, NSStringFromClass(AppDelegate.class));
	}
}
