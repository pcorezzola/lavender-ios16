/*
 * LavVibra: try the vibration motor of the Redmi Note 7, both ways (docs/HAPTICS.md):
 *   - as iOS asks for it (UIKit feedbacks, system sounds, CoreHaptics), which goes through the audio server and
 *     LavenderAudio.driver's "Actuator": what an app or the system would feel like;
 *   - straight to the kernel (/dev/lavender-haptic), with any duration and voltage, to find good values.
 */
#import <UIKit/UIKit.h>
#import <AudioToolbox/AudioToolbox.h>
#import <CoreHaptics/CoreHaptics.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

struct lav_haptic_on {
	uint32_t ms, mv;
};
struct lav_haptic_info {
	uint32_t status, pulses, shorts, errors;
};
#define LAV_HAPTIC_ON   _IOW('V', 1, struct lav_haptic_on)
#define LAV_HAPTIC_OFF  _IO('V', 2)
#define LAV_HAPTIC_INFO _IOR('V', 3, struct lav_haptic_info)

@interface VibraController : UIViewController
@end

@implementation VibraController {
	int _motor;
	UILabel *_state, *_msLabel, *_mvLabel;
	UISlider *_ms, *_mv;
	CHHapticEngine *_engine;
}

- (void)viewDidLoad
{
	[super viewDidLoad];
	self.view.backgroundColor = UIColor.systemBackgroundColor;
	_motor = open("/dev/lavender-haptic", O_WRONLY);
	int openError = errno;

	UIScrollView *scroll = [UIScrollView new];
	UIStackView *stack = [UIStackView new];
	stack.axis = UILayoutConstraintAxisVertical;
	stack.spacing = 8;
	scroll.translatesAutoresizingMaskIntoConstraints = stack.translatesAutoresizingMaskIntoConstraints = NO;
	[self.view addSubview:scroll];
	[scroll addSubview:stack];
	UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
	[NSLayoutConstraint activateConstraints:@[
		[scroll.topAnchor constraintEqualToAnchor:safe.topAnchor], [scroll.bottomAnchor constraintEqualToAnchor:safe.bottomAnchor],
		[scroll.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor], [scroll.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor],
		[stack.topAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.topAnchor constant:12],
		[stack.bottomAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.bottomAnchor constant:-12],
		[stack.leadingAnchor constraintEqualToAnchor:scroll.frameLayoutGuide.leadingAnchor constant:16],
		[stack.trailingAnchor constraintEqualToAnchor:scroll.frameLayoutGuide.trailingAnchor constant:-16],
	]];

	_state = [self label:@""];
	[stack addArrangedSubview:_state];
	BOOL supports = CHHapticEngine.capabilitiesForHardware.supportsHaptics;
	NSString *kernel = _motor >= 0 ? @"Motor (kernel): listo" : [NSString stringWithFormat:@"Motor (kernel): no abre (%s). ¿Falta lavvib=1?", strerror(openError)];
	_state.text = [NSString stringWithFormat:@"%@\niOS dice que hay hápticos: %@", kernel, supports ? @"sí" : @"no"];

	[stack addArrangedSubview:[self title:@"Directo al motor"]];
	_msLabel = [self label:@""];
	_ms = [self slider:10 max:1000 value:40 into:stack label:_msLabel];
	_mvLabel = [self label:@""];
	_mv = [self slider:1200 max:3200 value:3200 into:stack label:_mvLabel];
	[self sliderMoved];
	__weak VibraController *me = self;
	[stack addArrangedSubview:[self button:@"Vibrar con estos valores" action:^{ [me direct]; }]];
	[stack addArrangedSubview:[self button:@"Parar" action:^{ [me stop]; }]];
	[stack addArrangedSubview:[self button:@"Estado del chip" action:^{ [me info]; }]];

	[stack addArrangedSubview:[self title:@"Como lo pide iOS"]];
	NSArray<NSString *> *impacts = @[ @"Toque suave", @"Toque medio", @"Toque fuerte" ];
	for (NSInteger i = 0; i < 3; i++) {
		[stack addArrangedSubview:[self button:impacts[i] action:^{
			[[[UIImpactFeedbackGenerator alloc] initWithStyle:(UIImpactFeedbackStyle)i] impactOccurred];
		}]];
	}
	[stack addArrangedSubview:[self button:@"Selección (rueda)" action:^{ [[UISelectionFeedbackGenerator new] selectionChanged]; }]];
	NSArray<NSString *> *notes = @[ @"Éxito", @"Aviso", @"Error (desbloqueo fallido)" ];
	for (NSInteger i = 0; i < 3; i++) {
		[stack addArrangedSubview:[self button:notes[i] action:^{
			[[UINotificationFeedbackGenerator new] notificationOccurred:(UINotificationFeedbackType)i];
		}]];
	}
	NSArray *sounds = @[ @[ @"Vibración de llamada (4095)", @4095 ], @[ @"Peek (1519)", @1519 ], @[ @"Pop (1520)", @1520 ], @[ @"Tres golpes (1521)", @1521 ] ];
	for (NSArray *s in sounds) {
		[stack addArrangedSubview:[self button:s[0] action:^{ AudioServicesPlaySystemSound((SystemSoundID)[s[1] unsignedIntValue]); }]];
	}
	[stack addArrangedSubview:[self button:@"CoreHaptics: 1 s continuo" action:^{ [me coreHaptics]; }]];
}

- (UILabel *)label:(NSString *)text
{
	UILabel *l = [UILabel new];
	l.text = text;
	l.numberOfLines = 0;
	l.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
	return l;
}

- (UILabel *)title:(NSString *)text
{
	UILabel *l = [self label:text];
	l.font = [UIFont preferredFontForTextStyle:UIFontTextStyleTitle2];
	return l;
}

- (UISlider *)slider:(float)min max:(float)max value:(float)value into:(UIStackView *)stack label:(UILabel *)label
{
	UISlider *s = [UISlider new];
	s.minimumValue = min;
	s.maximumValue = max;
	s.value = value;
	[s addTarget:self action:@selector(sliderMoved) forControlEvents:UIControlEventValueChanged];
	[stack addArrangedSubview:label];
	[stack addArrangedSubview:s];
	return s;
}

- (UIButton *)button:(NSString *)title action:(void (^)(void))block
{
	UIButtonConfiguration *c = UIButtonConfiguration.grayButtonConfiguration;
	c.title = title;
	return [UIButton buttonWithConfiguration:c primaryAction:[UIAction actionWithHandler:^(__unused UIAction *a) { block(); }]];
}

- (void)sliderMoved
{
	_msLabel.text = [NSString stringWithFormat:@"Duración: %.0f ms", _ms.value];
	_mvLabel.text = [NSString stringWithFormat:@"Fuerza: %.0f mV", _mv.value];
}

- (void)direct
{
	struct lav_haptic_on on = { (uint32_t)_ms.value, (uint32_t)_mv.value };

	if (ioctl(_motor, LAV_HAPTIC_ON, &on) != 0) {
		_state.text = [NSString stringWithFormat:@"El motor no aceptó la orden: %s", strerror(errno)];
	}
}

- (void)stop
{
	(void)ioctl(_motor, LAV_HAPTIC_OFF);
}

- (void)info
{
	struct lav_haptic_info i;

	if (ioctl(_motor, LAV_HAPTIC_INFO, &i) != 0) {
		_state.text = [NSString stringWithFormat:@"No se pudo leer el chip: %s", strerror(errno)];
		return;
	}
	_state.text = [NSString stringWithFormat:@"Estado 0x%02x · arranques %u · cortocircuitos %u · errores SPMI %u",
	    i.status, i.pulses, i.shorts, i.errors];
}

- (void)coreHaptics
{
	NSError *error = nil;

	if (_engine == nil) {
		_engine = [[CHHapticEngine alloc] initAndReturnError:&error];
	}
	CHHapticEvent *event = [[CHHapticEvent alloc] initWithEventType:CHHapticEventTypeHapticContinuous
	    parameters:@[ [[CHHapticEventParameter alloc] initWithParameterID:CHHapticEventParameterIDHapticIntensity value:1] ]
	    relativeTime:0 duration:1];
	CHHapticPattern *pattern = [[CHHapticPattern alloc] initWithEvents:@[ event ] parameters:@[] error:&error];
	id<CHHapticPatternPlayer> player = [_engine startAndReturnError:&error] ? [_engine createPlayerWithPattern:pattern error:&error] : nil;
	if (![player startAtTime:0 error:&error]) {
		_state.text = [NSString stringWithFormat:@"CoreHaptics no arrancó: %@", error.localizedDescription ?: @"sin motor de hápticos"];
	}
}
@end

@interface AppDelegate : UIResponder <UIApplicationDelegate>
@property (nonatomic, strong) UIWindow *window;
@end

@implementation AppDelegate
- (BOOL)application:(UIApplication *)app didFinishLaunchingWithOptions:(NSDictionary *)options
{
	self.window = [[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];
	self.window.rootViewController = [VibraController new];
	[self.window makeKeyAndVisible];
	return YES;
}
@end

int
main(int argc, char **argv)
{
	@autoreleasepool {
		return UIApplicationMain(argc, argv, nil, NSStringFromClass(AppDelegate.class));
	}
}
