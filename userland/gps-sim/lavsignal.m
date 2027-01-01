/*
 * lavsignal: show the modem's real signal and operator in the iOS status bar.
 *
 * Reads debug.lav_sim (kernel driver lavender_qmi.c, needs lavsim=2) every 5 s and publishes it through SystemStatus'
 * telephony domain, which SpringBoard draws. It is only the indicator: iOS has no telephony here, no calls, SMS or data.
 * The bars disappear when the program ends. Root only. Started at boot by autostart.sh; on a shim without lavsim= it
 * exits at once, so other tests see the phone as before. Entitlements: lavsignal.entitlements.
 */
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <unistd.h>

static int field(const char *s, const char *key, int missing) {
	const char *p = strstr(s, key);
	return p ? atoi(p + strlen(key)) : missing;
}

/* Bars out of 4, from LTE RSRP or 2G/3G RSSI in dBm. */
static int bars(int rat, int dbm) {
	if (dbm == 0) return 1;
	int a = rat == 8 ? -85 : -70, b = rat == 8 ? -95 : -85, c = rat == 8 ? -105 : -95;
	return dbm >= a ? 4 : dbm >= b ? 3 : dbm >= c ? 2 : 1;
}

static const char *argentina(int mcc, int mnc) {
	if (mcc != 722) return "";
	if (mnc == 310 || mnc == 320 || mnc == 330) return "Claro";
	if (mnc == 7 || mnc == 10 || mnc == 70) return "Movistar";
	if (mnc == 34 || mnc == 340 || mnc == 341) return "Personal";
	return "";
}

int main(void) { @autoreleasepool {
	char args[1024] = "";
	size_t len = sizeof(args) - 1;
	if (sysctlbyname("kern.bootargs", args, &len, NULL, 0) != 0 || !strstr(args, "lavsim=")) return 0;
	if (!dlopen("/System/Library/PrivateFrameworks/SystemStatus.framework/SystemStatus", RTLD_NOW)) return 1;
	id pub = [NSClassFromString(@"STTelephonyStatusDomainPublisher") new];
	Class simClass = NSClassFromString(@"STMutableTelephonyStatusDomainSIMInfo");
	Class dataClass = NSClassFromString(@"STMutableTelephonyStatusDomainData");
	if (!pub || !simClass || !dataClass) { fprintf(stderr, "lavsignal: SystemStatus has changed\n"); return 1; }
	NSString *last = nil;
	unsigned age = 0;
	for (;;) { @autoreleasepool {
		char s[512] = "";
		size_t n = sizeof(s) - 1;
		if (sysctlbyname("debug.lav_sim", s, &n, NULL, 0) != 0) s[0] = 0;
		if (field(s, "known=", 0) != 1) { sleep(5); continue; }    /* the modem has not answered yet */
		int card = field(s, "card=", 0), reg = field(s, "reg=", -1), rat = field(s, "rat=", 0);
		int dbm = field(s, "dbm=", 0), mcc = field(s, "mcc=", 0), mnc = field(s, "mnc=", 0);
		const char *name = strstr(s, "name=");
		/* The network's own description can come packed (seen "CvX" for 722-310): known codes first. */
		const char *known = argentina(mcc, mnc);
		name = known[0] ? known : name ? name + 5 : "";
		int state = reg == 1 ? 2 : reg == 2 ? 1 : 0;          /* Service, Searching, No Service */
		int level = reg == 1 ? bars(rat, dbm) : 0;
		NSString *now = [NSString stringWithFormat:@"%d %d %d %s", card == 1, state, level, name];
		/* Again once a minute: SpringBoard forgets it if it restarts. */
		if (![now isEqualToString:last] || ++age >= 12) {
			age = 0;
			id sim = [simClass new];
			[sim setValue:@(card == 1) forKey:@"SIMPresent"];
			[sim setValue:@(level) forKey:@"signalStrengthBars"];
			[sim setValue:@4 forKey:@"maxSignalStrengthBars"];
			[sim setValue:@(state) forKey:@"serviceState"];
			[sim setValue:@(state) forKey:@"cellularServiceState"];
			if (state == 2 && name[0]) [sim setValue:@(name) forKey:@"serviceDescription"];
			id data = [dataClass new];
			[data setValue:@YES forKey:@"cellularRadioCapabilityEnabled"];
			[data setValue:sim forKey:@"SIMOneInfo"];
			[pub performSelector:NSSelectorFromString(@"setData:") withObject:data];
			printf("lavsignal: card %d, state %d, %d bars (%d dBm), %s\n", card == 1, state, level, dbm, name);
			fflush(stdout);
			last = now;
		}
		sleep(5);
	} }
} }
