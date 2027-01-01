/*
 * lavstate: print the GPS and SIM state of the kernel driver (patch 1200).
 * The phone has no sysctl tool. Run as root:  lavstate gps | sim | (both)
 */
#include <stdio.h>
#include <string.h>
#include <sys/sysctl.h>

static int
show(const char *name)
{
	char b[512];
	size_t n = sizeof(b) - 1;

	if (sysctlbyname(name, b, &n, NULL, 0) != 0) {
		perror(name);
		return 1;
	}
	b[n] = 0;
	puts(b);
	return 0;
}

int
main(int argc, char **argv)
{
	int gps = argc < 2 || strcmp(argv[1], "gps") == 0;
	int sim = argc < 2 || strcmp(argv[1], "sim") == 0;
	int r = 0;

	if (!gps && !sim) {
		fprintf(stderr, "usage: lavstate [gps|sim]\n");
		return 2;
	}
	if (gps) {
		r |= show("debug.lav_gps");
	}
	if (sim) {
		r |= show("debug.lav_sim");
	}
	return r;
}
