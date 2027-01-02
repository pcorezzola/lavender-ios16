/* appreg /Applications/X.app: shows a system app on the home screen (LaunchServices). Run as root; appreg -u removes it. */
#import <Foundation/Foundation.h>
#include <dlfcn.h>

@interface LSApplicationWorkspace : NSObject
+ (instancetype)defaultWorkspace;
- (BOOL)registerApplicationDictionary:(NSDictionary *)dict;
- (BOOL)unregisterApplication:(NSURL *)url;
@end

int
main(int argc, char **argv)
{
	@autoreleasepool {
		BOOL del = argc == 3 && !strcmp(argv[1], "-u");
		if (argc != 2 && !del) {
			fprintf(stderr, "usage: appreg [-u] /Applications/X.app\n");
			return 2;
		}
		NSString *path = @(argv[argc - 1]);
		dlopen("/System/Library/Frameworks/MobileCoreServices.framework/MobileCoreServices", RTLD_NOW);
		LSApplicationWorkspace *ws = [NSClassFromString(@"LSApplicationWorkspace") defaultWorkspace];
		NSString *bid = [NSDictionary dictionaryWithContentsOfFile:[path stringByAppendingPathComponent:@"Info.plist"]][@"CFBundleIdentifier"];
		if (ws == nil || (bid == nil && !del)) {
			fprintf(stderr, "appreg: %s\n", ws ? "no Info.plist with a bundle identifier" : "no LaunchServices");
			return 1;
		}
		BOOL ok = del ? [ws unregisterApplication:[NSURL fileURLWithPath:path]] : [ws registerApplicationDictionary:@{
			@"ApplicationType": @"System", @"CFBundleIdentifier": bid, @"CodeInfoIdentifier": bid, @"CompatibilityState": @0,
			@"IsDeletable": @NO, @"Path": path, @"SignerOrganization": @"Apple Inc.", @"SignerIdentity": @"Apple iPhone OS Application Signing",
		}];
		printf("appreg: %s %s\n", path.UTF8String, ok ? "ok" : "FAILED");
		return !ok;
	}
}
