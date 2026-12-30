/*
 * lavreboot: restart the phone into fastboot (kernel patch 0609).
 * Run as root. Without the patch it does nothing.
 */
#include <stdio.h>
#include <sys/syscall.h>
#include <sys/sysctl.h>
#include <unistd.h>

int
main(void)
{
	int one = 1;

	if (sysctlbyname("debug.lav_fastboot", NULL, NULL, &one, sizeof(one)) != 0) {
		perror("lavreboot: debug.lav_fastboot (root, kernel with patch 0609?)");
		return 1;
	}
	puts("lavreboot: restarting into fastboot");
	fflush(stdout);
	sync();
	/* RB_AUTOBOOT; the kernel syncs and unmounts before the reset */
	if (syscall(SYS_reboot, 0, NULL) != 0) {
		perror("lavreboot: reboot");
		return 1;
	}
	return 0;
}
