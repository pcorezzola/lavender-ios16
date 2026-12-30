/*
 * lavender: Bluetooth platform probe, B0. Boot-arg gated, read only.
 *
 *   lavbt=1        run the probe
 *   lavbtdelay=S   seconds to wait after boot before it (default 30), so the
 *                  console ring flusher and the USB live log are up
 *
 * The controller is a Qualcomm WCN3990. In the live DTB /bt_wcn3990 takes
 * PM660 l9 (vdd-core), l6 (vdd-pa), l19 (vdd-ldo), the PM660L BOB (chip
 * power) and the rf_clk1 clock buffer. The only enabled high-speed UART is
 * uart@c1af000 (BLSP2 UART1, UARTDM, GPIO16-19, function blsp_uart5), taken
 * to be the HCI port. Before anything drives it, this probe answers:
 *
 *   - which of those rails and the RF clock did the bootloader leave on?
 *     (RPM requests reset this board, so knowing this matters)
 *   - are the BLSP2 AHB and UART1 clocks on, and at what source setting?
 *   - how are GPIO16-19 muxed?
 *   - only if both clocks are on: what do the UARTDM status registers say?
 *
 * It writes no hardware register. The one write is the SPMI read command to
 * the arbiter's observer channel, under the arbiter lock of patch 0801. Each
 * group is announced first, with a pause, so the log leaves the machine even
 * if the access kills it.
 *
 * Register meanings from Linux gcc-sdm660.c, pinctrl-sdm660.c,
 * qcom_spmi-regulator.c and msm_serial.c, read as references (values only,
 * no code copied).
 */
#if defined(ARM64_BOARD_CONFIG_LAVENDER)

#include <sys/param.h>
#include <sys/systm.h>
#include <kern/thread.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>

extern vm_offset_t ml_io_map(vm_offset_t, vm_size_t);
extern void IOSleep(unsigned milliseconds);
extern void delay(int usec);
extern void sweet_spmi_bus_lock(void);
extern void sweet_spmi_bus_unlock(void);

#define BT_GCC_PA           0x00100000u
#define BT_GCC_SIZE         0x00090000u
#define BT_GCC_VOTE         0x52004u    /* bit 15 = blsp2 ahb vote */
#define BT_GCC_AHB_CBCR     0x25004u    /* bit 31 = clock off */
#define BT_GCC_APPS_CBCR    0x27004u    /* bit 31 = clock off */
#define BT_GCC_RCG_CMD      0x2700cu    /* CFG +4, M +8, N +c, D +10 */
#define BT_CLK_OFF          (1u << 31)

#define BT_TLMM_CENTER_PA   0x03500000u /* one 4K page per GPIO */
#define BT_UART_PA          0x0c1af000u

#define BT_SPMI_CORE_PA     0x0800f000u
#define BT_SPMI_CFG_PA      0x0800a000u
#define BT_SPMI_OBS_PA      0x09400000u
#define BT_SPMI_APID_MAP    0x800u
#define BT_SPMI_OBS_STRIDE  0x8000u
#define BT_SPMI_APIDS       512u

static uint32_t
bt_rd(vm_offset_t base, uint32_t off)
{
	uint32_t v = *(volatile uint32_t *)(base + off);

	__asm__ volatile("dsb osh" ::: "memory");
	return v;
}

static void
bt_announce(const char *what)
{
	printf("SWEET BT: about to %s\n", what);
	IOSleep(1500);
}

/* One byte, EXT_READL on the observer channel. Returns 0 on success. */
static int
bt_spmi_read(vm_offset_t chan, uint16_t addr, uint8_t *out)
{
	int ret = -1;

	sweet_spmi_bus_lock();
	__asm__ volatile("dmb oshst" ::: "memory");
	*(volatile uint32_t *)chan = (1u << 27) | ((uint32_t)(addr & 0xffu) << 4);
	__asm__ volatile("dsb osh" ::: "memory");
	for (unsigned i = 0; i < 1000; i++) {
		uint32_t status = bt_rd(chan, 0x08u);

		if (status & 1u) {
			if ((status & 0x0eu) == 0) {
				*out = (uint8_t)bt_rd(chan, 0x18u);
				ret = 0;
			}
			break;
		}
		delay(1);
	}
	sweet_spmi_bus_unlock();
	return ret;
}

/*
 * One PMIC peripheral: its arbiter owner and the raw bytes. "--" is a read
 * the arbiter refused or that timed out.
 */
static void
bt_pmic(vm_offset_t core, vm_offset_t cfg, const char *name, unsigned sid,
    unsigned base)
{
	static const uint8_t regs[] = {
		0x04, 0x05, 0x08, 0x40, 0x41, 0x45, 0x46, 0x48,
	};
	static const char hex[] = "0123456789abcdef";
	uint16_t ppid = (uint16_t)((sid << 8) | (base >> 8));
	uint32_t apid;
	char text[8 * 3 + 1];
	vm_offset_t chan;

	for (apid = 0; apid < BT_SPMI_APIDS; apid++) {
		uint32_t map = bt_rd(core, BT_SPMI_APID_MAP + 4u * apid);

		if (map != 0 && ((map >> 8) & 0xfffu) == ppid) {
			break;
		}
	}
	if (apid == BT_SPMI_APIDS) {
		printf("SWEET BT: %s sid %u %04x: no APID\n", name, sid, base);
		return;
	}
	chan = ml_io_map(BT_SPMI_OBS_PA + BT_SPMI_OBS_STRIDE * apid, 0x1000);
	if (chan == 0) {
		printf("SWEET BT: %s: channel map failed\n", name);
		return;
	}
	for (unsigned i = 0; i < sizeof(regs); i++) {
		uint8_t v = 0;
		int err = bt_spmi_read(chan, (uint16_t)(base + regs[i]), &v);

		text[3 * i] = err ? '-' : hex[v >> 4];
		text[3 * i + 1] = err ? '-' : hex[v & 0xfu];
		text[3 * i + 2] = ' ';
	}
	text[8 * 3 - 1] = '\0';
	printf("SWEET BT: %s apid %u own %u: 04 05 08 40 41 45 46 48 = %s\n",
	    name, apid, bt_rd(cfg, 0x700u + 4u * apid) & 7u, text);
	IOSleep(100);
}

static void
bt_rails(void)
{
	vm_offset_t core, cfg;

	bt_announce("read the BT rails and rf_clk1 over SPMI");
	core = ml_io_map(BT_SPMI_CORE_PA, 0x1000);
	cfg = ml_io_map(BT_SPMI_CFG_PA, 0x1000);
	if (core == 0 || cfg == 0) {
		printf("SWEET BT: SPMI map failed\n");
		return;
	}
	bt_pmic(core, cfg, "l9   vdd-core", 1, 0x4800);
	bt_pmic(core, cfg, "l6   vdd-pa  ", 1, 0x4500);
	bt_pmic(core, cfg, "l19  vdd-ldo ", 1, 0x5200);
	bt_pmic(core, cfg, "bob  chip-pwd", 3, 0xa000);
	/* 0x5400 as rf_clk1 is an assumption: check TYPE (04) in the log. */
	bt_pmic(core, cfg, "rf_clk1      ", 0, 0x5400);
}

/* True only if both UART clocks run, so its registers can be read. */
static bool
bt_clocks(void)
{
	vm_offset_t gcc;
	uint32_t ahb, apps;

	bt_announce("read the GCC BLSP2 UART1 clock registers");
	gcc = ml_io_map(BT_GCC_PA, BT_GCC_SIZE);
	if (gcc == 0) {
		printf("SWEET BT: GCC map failed\n");
		return false;
	}
	ahb = bt_rd(gcc, BT_GCC_AHB_CBCR);
	apps = bt_rd(gcc, BT_GCC_APPS_CBCR);
	printf("SWEET BT: gcc vote %08x (blsp2 ahb %u) ahb cbcr %08x (%s) "
	    "uart1 cbcr %08x (%s)\n", bt_rd(gcc, BT_GCC_VOTE),
	    (bt_rd(gcc, BT_GCC_VOTE) >> 15) & 1u, ahb,
	    (ahb & BT_CLK_OFF) ? "off" : "on", apps,
	    (apps & BT_CLK_OFF) ? "off" : "on");
	printf("SWEET BT: uart1 rcg cmd %08x cfg %08x m %08x n %08x d %08x\n",
	    bt_rd(gcc, BT_GCC_RCG_CMD), bt_rd(gcc, BT_GCC_RCG_CMD + 0x4u),
	    bt_rd(gcc, BT_GCC_RCG_CMD + 0x8u),
	    bt_rd(gcc, BT_GCC_RCG_CMD + 0xcu),
	    bt_rd(gcc, BT_GCC_RCG_CMD + 0x10u));
	return (ahb & BT_CLK_OFF) == 0 && (apps & BT_CLK_OFF) == 0;
}

static void
bt_pins(void)
{
	bt_announce("read TLMM GPIO16-19 (center tile)");
	for (unsigned gpio = 16; gpio <= 19; gpio++) {
		vm_offset_t pin = ml_io_map(BT_TLMM_CENTER_PA + 0x1000u * gpio,
		    0x1000);
		uint32_t ctl, io;

		if (pin == 0) {
			printf("SWEET BT: gpio%u map failed\n", gpio);
			continue;
		}
		ctl = bt_rd(pin, 0x0);
		io = bt_rd(pin, 0x4);
		printf("SWEET BT: gpio%u ctl %08x (func %u pull %u drv %umA "
		    "oe %u) io %08x\n", gpio, ctl, (ctl >> 2) & 0xfu, ctl & 3u,
		    (((ctl >> 6) & 7u) + 1u) * 2u, (ctl >> 9) & 1u, io);
		IOSleep(100);
	}
}

static void
bt_uart(void)
{
	vm_offset_t uart;

	bt_announce("read the UARTDM status registers at 0x0c1af000");
	uart = ml_io_map(BT_UART_PA, 0x1000);
	if (uart == 0) {
		printf("SWEET BT: UART map failed\n");
		return;
	}
	/* Status only: reading RXFIFO would consume data. */
	printf("SWEET BT: uart mr1 %08x mr2 %08x sr %08x isr %08x dmen %08x\n",
	    bt_rd(uart, 0x00), bt_rd(uart, 0x04), bt_rd(uart, 0xa4),
	    bt_rd(uart, 0xb4), bt_rd(uart, 0x3c));
}

static void
lavender_bt_thread(__unused void *arg, __unused wait_result_t wr)
{
	uint32_t delay_s = 30;
	bool clocked;

	(void)PE_parse_boot_argn("lavbtdelay", &delay_s, sizeof(delay_s));
	if (delay_s > 300) {
		delay_s = 300;
	}
	printf("SWEET BT: B0 platform probe in %u s\n", delay_s);
	IOSleep(delay_s * 1000);

	bt_rails();
	clocked = bt_clocks();
	bt_pins();
	if (clocked) {
		bt_uart();
	} else {
		printf("SWEET BT: UART clocks off, registers not read\n");
	}
	printf("SWEET BT: B0 probe done\n");
}

int lavender_bt_probe(void);
int
lavender_bt_probe(void)
{
	static int started;
	uint32_t on = 0;
	thread_t thread;

	if (started ||
	    !PE_parse_boot_argn("lavbt", &on, sizeof(on)) || on == 0) {
		return 0;
	}
	started = 1;
	if (kernel_thread_start(lavender_bt_thread, NULL, &thread) ==
	    KERN_SUCCESS) {
		thread_deallocate(thread);
	}
	return 0;
}

#else /* !ARM64_BOARD_CONFIG_LAVENDER */

int lavender_bt_probe(void);
int
lavender_bt_probe(void)
{
	return 0;
}

#endif
