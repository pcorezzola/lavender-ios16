#import <UIKit/UIKit.h>
#import <CoreGraphics/CoreGraphics.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "lvcam.h"
#include "lvcam_raw.h"

static void app_log(const char *msg) {
	FILE *f = fopen("/var/tmp/lavcam_app.log", "a");
	if (f) { fprintf(f, "%s\n", msg); fclose(f); }
}

@interface CamViewController : UIViewController
@property (nonatomic, strong) UIImageView *previewView;
@property (nonatomic, strong) UILabel *statusLabel;
@property (nonatomic, strong) UIButton *liveButton;
@property (nonatomic, strong) UIButton *torchButton;
@property (nonatomic, strong) UIButton *shutterButton;
@property (nonatomic, strong) UISegmentedControl *modeControl;
@property (nonatomic, strong) dispatch_queue_t camQueue;
@property (nonatomic, assign) int camFd;
@property (nonatomic, assign) BOOL live;
@property (nonatomic, assign) BOOL torchOn;
@property (nonatomic, assign) BOOL capturing;
@property (nonatomic, assign) NSUInteger captureGen;
@property (nonatomic, assign) uint32_t currentMode;
@end

@implementation CamViewController

- (uint32_t)modeForSegment:(NSInteger)idx {
	switch (idx) {
	case 0: return LVCAM_MODE_S5KGM1_1280x720;   /* Trasera principal */
	case 1: return LVCAM_MODE_OV13855_2112x1568; /* Frontal */
	case 2: return LVCAM_MODE_2592x1944;         /* Aux 5MP */
	default: return LVCAM_MODE_S5KGM1_1280x720;
	}
}

- (void)viewDidLoad {
	[super viewDidLoad];
	self.view.backgroundColor = [UIColor blackColor];
	self.camQueue = dispatch_queue_create("com.lavender.cam.capture", DISPATCH_QUEUE_SERIAL);
	self.currentMode = LVCAM_MODE_S5KGM1_1280x720;
	self.camFd = open("/dev/lvcam", O_RDWR);

	self.previewView = [[UIImageView alloc] initWithFrame:self.view.bounds];
	self.previewView.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
	self.previewView.contentMode = UIViewContentModeScaleAspectFit;
	self.previewView.backgroundColor = [UIColor blackColor];
	[self.view addSubview:self.previewView];

	self.statusLabel = [[UILabel alloc] init];
	self.statusLabel.translatesAutoresizingMaskIntoConstraints = NO;
	self.statusLabel.textColor = [UIColor whiteColor];
	self.statusLabel.backgroundColor = [[UIColor blackColor] colorWithAlphaComponent:0.55];
	self.statusLabel.font = [UIFont monospacedSystemFontOfSize:13 weight:UIFontWeightMedium];
	self.statusLabel.textAlignment = NSTextAlignmentCenter;
	self.statusLabel.adjustsFontSizeToFitWidth = YES;
	self.statusLabel.minimumScaleFactor = 0.7;
	self.statusLabel.layer.cornerRadius = 10;
	self.statusLabel.clipsToBounds = YES;
	self.statusLabel.text = (self.camFd >= 0) ? @" /dev/lvcam listo " : @" ERROR: /dev/lvcam ";
	[self.view addSubview:self.statusLabel];

	self.modeControl = [[UISegmentedControl alloc] initWithItems:@[@"Trasera", @"Frontal", @"Aux 5MP"]];
	self.modeControl.translatesAutoresizingMaskIntoConstraints = NO;
	self.modeControl.selectedSegmentIndex = 0;
	self.modeControl.backgroundColor = [[UIColor darkGrayColor] colorWithAlphaComponent:0.7];
	self.modeControl.selectedSegmentTintColor = [UIColor systemYellowColor];
	[self.modeControl setTitleTextAttributes:@{NSForegroundColorAttributeName: [UIColor whiteColor]} forState:UIControlStateNormal];
	[self.modeControl setTitleTextAttributes:@{NSForegroundColorAttributeName: [UIColor blackColor]} forState:UIControlStateSelected];
	[self.modeControl addTarget:self action:@selector(modeChanged:) forControlEvents:UIControlEventValueChanged];
	[self.view addSubview:self.modeControl];

	self.liveButton = [UIButton buttonWithType:UIButtonTypeSystem];
	self.liveButton.translatesAutoresizingMaskIntoConstraints = NO;
	self.liveButton.backgroundColor = [[UIColor systemGreenColor] colorWithAlphaComponent:0.85];
	[self.liveButton setTitle:@"LIVE" forState:UIControlStateNormal];
	[self.liveButton setTitleColor:[UIColor blackColor] forState:UIControlStateNormal];
	self.liveButton.titleLabel.font = [UIFont monospacedSystemFontOfSize:12 weight:UIFontWeightBold];
	self.liveButton.layer.cornerRadius = 10;
	self.liveButton.clipsToBounds = YES;
	[self.liveButton addTarget:self action:@selector(liveToggled:) forControlEvents:UIControlEventTouchUpInside];
	[self.view addSubview:self.liveButton];

	self.torchButton = [UIButton buttonWithType:UIButtonTypeSystem];
	self.torchButton.translatesAutoresizingMaskIntoConstraints = NO;
	self.torchButton.backgroundColor = [[UIColor darkGrayColor] colorWithAlphaComponent:0.75];
	[self.torchButton setTitle:@"LUZ" forState:UIControlStateNormal];
	[self.torchButton setTitleColor:[UIColor whiteColor] forState:UIControlStateNormal];
	self.torchButton.titleLabel.font = [UIFont monospacedSystemFontOfSize:13 weight:UIFontWeightBold];
	self.torchButton.layer.cornerRadius = 26;
	self.torchButton.clipsToBounds = YES;
	[self.torchButton addTarget:self action:@selector(torchToggled:) forControlEvents:UIControlEventTouchUpInside];
	[self.view addSubview:self.torchButton];

	self.shutterButton = [UIButton buttonWithType:UIButtonTypeCustom];
	self.shutterButton.translatesAutoresizingMaskIntoConstraints = NO;
	self.shutterButton.backgroundColor = [UIColor whiteColor];
	self.shutterButton.layer.cornerRadius = 36;
	self.shutterButton.layer.borderWidth = 4;
	self.shutterButton.layer.borderColor = [[UIColor lightGrayColor] CGColor];
	[self.shutterButton addTarget:self action:@selector(shutterTapped:) forControlEvents:UIControlEventTouchUpInside];
	[self.view addSubview:self.shutterButton];

	UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
	[NSLayoutConstraint activateConstraints:@[
		[self.statusLabel.topAnchor constraintEqualToAnchor:safe.topAnchor constant:12],
		[self.statusLabel.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:12],
		[self.statusLabel.trailingAnchor constraintEqualToAnchor:self.liveButton.leadingAnchor constant:-8],
		[self.statusLabel.heightAnchor constraintEqualToConstant:30],

		[self.liveButton.topAnchor constraintEqualToAnchor:safe.topAnchor constant:12],
		[self.liveButton.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-12],
		[self.liveButton.heightAnchor constraintEqualToConstant:30],
		[self.liveButton.widthAnchor constraintEqualToConstant:58],

		[self.shutterButton.bottomAnchor constraintEqualToAnchor:safe.bottomAnchor constant:-24],
		[self.shutterButton.centerXAnchor constraintEqualToAnchor:safe.centerXAnchor],
		[self.shutterButton.widthAnchor constraintEqualToConstant:72],
		[self.shutterButton.heightAnchor constraintEqualToConstant:72],

		[self.torchButton.centerYAnchor constraintEqualToAnchor:self.shutterButton.centerYAnchor],
		[self.torchButton.trailingAnchor constraintEqualToAnchor:self.shutterButton.leadingAnchor constant:-32],
		[self.torchButton.widthAnchor constraintEqualToConstant:52],
		[self.torchButton.heightAnchor constraintEqualToConstant:52],

		[self.modeControl.bottomAnchor constraintEqualToAnchor:self.shutterButton.topAnchor constant:-18],
		[self.modeControl.centerXAnchor constraintEqualToAnchor:safe.centerXAnchor],
		[self.modeControl.widthAnchor constraintEqualToConstant:280],
	]];

	[[NSNotificationCenter defaultCenter] addObserver:self
	    selector:@selector(appDidEnterBackground)
	    name:UIApplicationDidEnterBackgroundNotification object:nil];
	[[NSNotificationCenter defaultCenter] addObserver:self
	    selector:@selector(appWillEnterForeground)
	    name:UIApplicationWillEnterForegroundNotification object:nil];

	self.live = YES;
	[self updateLiveButton];
	if (self.camFd >= 0) {
		[self scheduleNextCapture];
	}
}

- (void)dealloc {
	[[NSNotificationCenter defaultCenter] removeObserver:self];
	if (self.camFd >= 0) {
		close(self.camFd);
		self.camFd = -1;
	}
}

- (void)updateLiveButton {
	if (self.live) {
		[self.liveButton setTitle:@"LIVE" forState:UIControlStateNormal];
		self.liveButton.backgroundColor = [[UIColor systemGreenColor] colorWithAlphaComponent:0.85];
	} else {
		[self.liveButton setTitle:@"PAUSA" forState:UIControlStateNormal];
		self.liveButton.backgroundColor = [[UIColor systemGrayColor] colorWithAlphaComponent:0.85];
	}
}

- (void)appDidEnterBackground {
	self.live = NO;
	self.captureGen++;
	[self updateLiveButton];
}

- (void)appWillEnterForeground {
	if (self.camFd >= 0) {
		self.live = YES;
		[self updateLiveButton];
		[self scheduleNextCapture];
	}
}

- (void)torchToggled:(UIButton *)sender {
	(void)sender;
	if (self.camFd < 0) {
		self.statusLabel.text = @" /dev/lvcam no disponible ";
		return;
	}
	BOOL next = !self.torchOn;
	uint32_t level = next ? 0x04u : 0u;
	if (ioctl(self.camFd, LVCAM_IOC_TORCH, &level) == 0) {
		self.torchOn = next;
		self.torchButton.backgroundColor = next
		    ? [[UIColor systemYellowColor] colorWithAlphaComponent:0.95]
		    : [[UIColor darkGrayColor] colorWithAlphaComponent:0.75];
		[self.torchButton setTitleColor:(next ? [UIColor blackColor] : [UIColor whiteColor])
		    forState:UIControlStateNormal];
	} else {
		int e = errno;
		self.statusLabel.text = [NSString stringWithFormat:@" ERR luz e=%d ", e];
	}
}

- (void)liveToggled:(UIButton *)sender {
	(void)sender;
	self.live = !self.live;
	[self updateLiveButton];
	if (self.live) {
		[self scheduleNextCapture];
	}
}

- (void)modeChanged:(UISegmentedControl *)sender {
	self.currentMode = [self modeForSegment:sender.selectedSegmentIndex];
	self.captureGen++;
	self.statusLabel.text = [NSString stringWithFormat:@" Cambiando a mode=%u... ", self.currentMode];
	[self scheduleNextCapture];
}

- (void)shutterTapped:(UIButton *)sender {
	(void)sender;
	[self captureOneFrame];
}

- (void)scheduleNextCapture {
	if (!self.live || self.capturing || self.camFd < 0) {
		return;
	}
	[self captureOneFrame];
}

- (void)captureOneFrame {
	if (self.camFd < 0) {
		self.statusLabel.text = @" /dev/lvcam no disponible ";
		return;
	}
	if (self.capturing) {
		return;
	}
	self.capturing = YES;
	uint32_t mode = self.currentMode;
	NSUInteger gen = self.captureGen;
	int fd = self.camFd;
	if (!self.live || self.previewView.image == nil) {
		self.statusLabel.text = [NSString stringWithFormat:@" Capturando mode=%u... ", mode];
	}
	app_log("capture start");
	dispatch_async(self.camQueue, ^{
		CFAbsoluteTime t0 = CFAbsoluteTimeGetCurrent();
		struct lvcam_capture_req req;
		memset(&req, 0, sizeof(req));
		req.mode = mode;
		if (ioctl(fd, LVCAM_IOC_CAPTURE, &req) < 0) {
			int e = errno;
			char buf[96];
			snprintf(buf, sizeof(buf), "ioctl CAPTURE failed mode=%u errno=%d (%s)", mode, e, strerror(e));
			app_log(buf);
			dispatch_async(dispatch_get_main_queue(), ^{
				self.capturing = NO;
				self.statusLabel.text = [NSString stringWithFormat:@" ERR cap m=%u e=%d ", mode, e];
				if (self.live) {
					dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.5 * NSEC_PER_SEC)),
					    dispatch_get_main_queue(), ^{ [self scheduleNextCapture]; });
				}
			});
			return;
		}
		struct lvcam_info info;
		memset(&info, 0, sizeof(info));
		if (ioctl(fd, LVCAM_IOC_INFO, &info) < 0 || info.frame_bytes == 0) {
			int e = errno;
			char buf[96];
			snprintf(buf, sizeof(buf), "ioctl INFO failed e=%d bytes=%u", e, info.frame_bytes);
			app_log(buf);
			dispatch_async(dispatch_get_main_queue(), ^{
				self.capturing = NO;
				self.statusLabel.text = [NSString stringWithFormat:@" ERR info e=%d ", e];
				if (self.live) {
					dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.5 * NSEC_PER_SEC)),
					    dispatch_get_main_queue(), ^{ [self scheduleNextCapture]; });
				}
			});
			return;
		}
		uint8_t *raw = (uint8_t *)malloc(info.frame_bytes);
		if (!raw) {
			app_log("malloc raw failed");
			dispatch_async(dispatch_get_main_queue(), ^{ self.capturing = NO; });
			return;
		}
		ssize_t got = 0;
		while ((size_t)got < info.frame_bytes) {
			ssize_t r = pread(fd, raw + got, info.frame_bytes - (size_t)got, got);
			if (r <= 0) {
				int e = errno;
				char buf[96];
				snprintf(buf, sizeof(buf), "pread failed got=%zd r=%zd e=%d", got, r, e);
				app_log(buf);
				free(raw);
				dispatch_async(dispatch_get_main_queue(), ^{
					self.capturing = NO;
					self.statusLabel.text = [NSString stringWithFormat:@" ERR read e=%d ", e];
				});
				return;
			}
			got += r;
		}
		uint32_t out_w = info.width >> 1;
		uint32_t out_h = info.height >> 1;
		size_t out_bytes = (size_t)out_w * out_h * 4u;
		uint8_t *bgra = (uint8_t *)malloc(out_bytes);
		if (!bgra) {
			free(raw);
			dispatch_async(dispatch_get_main_queue(), ^{ self.capturing = NO; });
			return;
		}
		lvcam_raw10_to_bgra_half(raw, info.width, info.height, info.stride, info.format, bgra);
		free(raw);

		/* Auto-exposure + simple gamma boost so dim indoor frames (luma 15..40) are clearly visible. */
		uint32_t maxv = 1u;
		size_t npix = (size_t)out_w * out_h;
		for (size_t i = 0; i < npix; i += 8) {
			uint8_t b = bgra[i * 4u + 0u];
			uint8_t g = bgra[i * 4u + 1u];
			uint8_t r = bgra[i * 4u + 2u];
			if (r > maxv) maxv = r;
			if (g > maxv) maxv = g;
			if (b > maxv) maxv = b;
		}
		if (maxv < 32u) maxv = 32u;
		uint8_t lut[256];
		for (int v = 0; v < 256; v++) {
			float n = (float)v / (float)maxv;
			if (n > 1.0f) n = 1.0f;
			int outv = (int)(sqrtf(n) * 255.0f + 0.5f);
			lut[v] = (uint8_t)(outv > 255 ? 255 : outv);
		}
		for (size_t i = 0; i < npix; i++) {
			bgra[i * 4u + 0u] = lut[bgra[i * 4u + 0u]];
			bgra[i * 4u + 1u] = lut[bgra[i * 4u + 1u]];
			bgra[i * 4u + 2u] = lut[bgra[i * 4u + 2u]];
			bgra[i * 4u + 3u] = 0xffu;
		}

		CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
		CGContextRef ctx = CGBitmapContextCreate(bgra, out_w, out_h, 8, out_w * 4u, cs,
		    (CGBitmapInfo)(kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little));
		CGImageRef cg = ctx ? CGBitmapContextCreateImage(ctx) : NULL;
		UIImageOrientation orient = (mode == LVCAM_MODE_OV13855_2112x1568)
		    ? UIImageOrientationRightMirrored
		    : UIImageOrientationRight;
		UIImage *img = cg ? [UIImage imageWithCGImage:cg scale:1.0 orientation:orient] : nil;
		if (cg) CGImageRelease(cg);
		if (ctx) CGContextRelease(ctx);
		CGColorSpaceRelease(cs);
		free(bgra);

		int ms = (int)((CFAbsoluteTimeGetCurrent() - t0) * 1000.0);
		dispatch_async(dispatch_get_main_queue(), ^{
			self.capturing = NO;
			if (img && gen == self.captureGen) {
				self.previewView.image = img;
			}
			self.statusLabel.text = [NSString stringWithFormat:@" %ux%u luma=%u #%u %dms ",
			    info.width, info.height, info.luma, info.seq, ms];
			if (self.live) {
				dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.05 * NSEC_PER_SEC)),
				    dispatch_get_main_queue(), ^{ [self scheduleNextCapture]; });
			}
		});
	});
}

@end

@interface AppDelegate : UIResponder <UIApplicationDelegate>
@property (nonatomic, strong) UIWindow *window;
@end

@implementation AppDelegate
- (BOOL)application:(UIApplication *)application didFinishLaunchingWithOptions:(NSDictionary *)launchOptions {
	(void)application; (void)launchOptions;
	self.window = [[UIWindow alloc] initWithFrame:[[UIScreen mainScreen] bounds]];
	self.window.rootViewController = [[CamViewController alloc] init];
	[self.window makeKeyAndVisible];
	return YES;
}
@end

int main(int argc, char *argv[]) {
	@autoreleasepool {
		return UIApplicationMain(argc, argv, nil, NSStringFromClass([AppDelegate class]));
	}
}
