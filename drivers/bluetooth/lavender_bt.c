/*
 * lavender: Bluetooth bring-up. Boot-arg gated.
 *
 *   lavbt=1        B0: the read-only platform probe
 *   lavbt=2        B0, then B1: turn on the UART1 clocks and pins, send the
 *                  WCN3990 power pulses and ask the controller to answer HCI
 *   lavbt=3        B0, B1, then B2: load the rampatch and NVM into the
 *                  controller's RAM and reset it
 *   lavbt=4        B1, B2 (no B0), then B3: serve the controller to iOS as the
 *                  kernel control com.apple.uart.bluetooth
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
 * B0 writes no hardware register apart from the SPMI read command to the
 * arbiter's observer channel, under the arbiter lock of patch 0801. B1 writes
 * GCC (the BLSP2 AHB vote bit, the UART1 RCG and branch), TLMM GPIO16-19 and
 * the UARTDM block. It never talks to the RPM. The UART is polled with its
 * interrupts masked. Each group is announced first, with a pause, so the log
 * leaves the machine even if the access kills it.
 *
 * Register meanings from Linux gcc-sdm660.c, pinctrl-sdm660.c,
 * The firmware is not in the source tree: tools/bt_fw_patch.py adds
 * lavender_bt_fw.h to the build tree. Without it B2 only says so.
 *
 * qcom_spmi-regulator.c, msm_serial.c, msm_serial_hs_hwreg.h, hci_qca.c and
 * btqca.c, read as references (values only, no code copied).
 */
#if defined(ARM64_BOARD_CONFIG_LAVENDER)

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/errno.h>
#include <sys/kern_control.h>
#include <sys/kpi_mbuf.h>
#include <kern/locks.h>
#include <libkern/libkern.h>
#include <kern/thread.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>

#if __has_include("lavender_bt_fw.h")
#include "lavender_bt_fw.h"
#define LAV_BT_HAS_FW 1
#endif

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

static bool bt_quick;           /* lavbt=4: no pause after each breadcrumb */

static void
bt_announce(const char *what)
{
	printf("SWEET BT: about to %s\n", what);
	if (!bt_quick) {
		IOSleep(1500);
	}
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

/*
 * B1. UARTDM v1.4 registers (the layout of msm_serial_hs_hwreg.h).
 */
#define U_MR1               0x000u      /* bit 6 CTS gates TX, bit 7 auto RFR */
#define U_MR2               0x004u
#define U_IPR               0x018u
#define U_TFWR              0x01cu
#define U_RFWR              0x020u
#define U_DMRX              0x034u
#define U_DMEN              0x03cu
#define U_NCF_TX            0x040u
#define U_CSR               0x0a0u      /* write */
#define U_SR                0x0a4u      /* read */
#define U_CR                0x0a8u
#define U_IMR               0x0b0u      /* write */
#define U_ISR               0x0b4u      /* read */
#define U_SNAP              0x0bcu
#define U_TF                0x100u
#define U_RF                0x140u

#define SR_RX_READY         (1u << 0)
#define SR_TX_READY         (1u << 2)
#define SR_TX_EMPTY         (1u << 3)
#define SR_OVERRUN          (1u << 4)
#define SR_FRAME_ERR        (1u << 5)
#define ISR_RXSTALE         (1u << 3)
#define ISR_RXLEV           (1u << 4)
#define RX_WATERMARK        48u         /* words */

#define CR_RX_ENABLE        0x001u
#define CR_TX_ENABLE        0x004u
#define CR_RESET_RX         0x010u
#define CR_RESET_TX         0x020u
#define CR_RESET_ERR        0x030u
#define CR_RESET_BREAK      0x040u
#define CR_RESET_CTS        0x070u
#define CR_RESET_STALE      0x080u
#define CR_PROTECTION_EN    0x100u
#define CR_RESET_TX_READY   0x300u
#define CR_STALE_ENABLE     0x500u
#define CR_RESET_RFR        0x0e0u

#define MR1_CTS_CTL         (1u << 6)
#define MR1_RX_RDY_CTL      (1u << 7)
#define MR1_RFR_LEVEL       48u         /* words left when RFR drops */
#define MR2_8N1             0x34u

/* 3.6864 MHz = GPLL0 600 MHz * 96 / 15625: 2400 and 115200 both divide it. */
#define BT_RCG_CFG          ((2u << 12) | (1u << 8) | 1u) /* dual edge, GPLL0 */
#define BT_RCG_M            96u
#define BT_RCG_N            15625u
#define CSR_2400            0x44u       /* / (16 * 96) */
#define CSR_115200          0xeeu       /* / (16 * 2) */

/* 48 MHz = GPLL0 600 MHz * 2 / 25: 3 Mbaud is that divided by 16. */
#define BT_RCG_M_3M         2u
#define BT_RCG_N_3M         25u
#define CSR_3000000         0xffu       /* / (16 * 1) */
#define QCA_BAUD_3000000    0x0eu       /* vendor command 0xfc48 */
#define BT_BAUD_3M          3000000u

#define QCA_POWER_ON_PULSE  0xfcu
#define QCA_POWER_OFF_PULSE 0xc0u

static struct {
	vm_offset_t gcc;
	vm_offset_t uart;
	vm_offset_t pin[4];         /* gpio16..19 */
	uint32_t taken;             /* RX bytes read of the running transfer */
	uint8_t rx[1024];
	unsigned rxn;
	uint32_t errors;
} bt;

/* The line rate after bring-up: 115200, or 3000000 with boot-arg lavbtbaud. */
static uint32_t bt_baud = 115200;

static void
bt_wr(vm_offset_t base, uint32_t off, uint32_t v)
{
	__asm__ volatile("dmb oshst" ::: "memory");
	*(volatile uint32_t *)(base + off) = v;
	__asm__ volatile("dsb osh" ::: "memory");
}

/* Wait up to about 2 ms for a GCC bit to clear. */
static bool
bt_gcc_wait_clear(uint32_t off, uint32_t mask)
{
	for (unsigned i = 0; i < 2000; i++) {
		if ((bt_rd(bt.gcc, off) & mask) == 0) {
			return true;
		}
		delay(1);
	}
	return false;
}

/* UART1 source clock: GPLL0 600 MHz * m / n. */
static bool
bt_rcg_set(uint32_t m, uint32_t n)
{
	bt_wr(bt.gcc, BT_GCC_RCG_CMD + 0x4u, BT_RCG_CFG);
	bt_wr(bt.gcc, BT_GCC_RCG_CMD + 0x8u, m);
	bt_wr(bt.gcc, BT_GCC_RCG_CMD + 0xcu, ~(n - m) & 0xffffu);
	bt_wr(bt.gcc, BT_GCC_RCG_CMD + 0x10u, ~n & 0xffffu);
	bt_wr(bt.gcc, BT_GCC_RCG_CMD, bt_rd(bt.gcc, BT_GCC_RCG_CMD) | 1u);
	if (!bt_gcc_wait_clear(BT_GCC_RCG_CMD, 1u)) {
		printf("SWEET BT: RCG update did not finish, cmd %08x\n",
		    bt_rd(bt.gcc, BT_GCC_RCG_CMD));
		return false;
	}
	return true;
}

static bool
bt_clocks_on(void)
{
	bt_announce("turn on the BLSP2 AHB and UART1 clocks");
	bt_wr(bt.gcc, BT_GCC_VOTE, bt_rd(bt.gcc, BT_GCC_VOTE) | (1u << 15));
	if (!bt_gcc_wait_clear(BT_GCC_AHB_CBCR, BT_CLK_OFF)) {
		printf("SWEET BT: blsp2 ahb stayed off, cbcr %08x\n",
		    bt_rd(bt.gcc, BT_GCC_AHB_CBCR));
		return false;
	}
	if (!bt_rcg_set(BT_RCG_M, BT_RCG_N)) {
		return false;
	}
	bt_wr(bt.gcc, BT_GCC_APPS_CBCR, bt_rd(bt.gcc, BT_GCC_APPS_CBCR) | 1u);
	if (!bt_gcc_wait_clear(BT_GCC_APPS_CBCR, BT_CLK_OFF)) {
		printf("SWEET BT: uart1 clock stayed off, cbcr %08x\n",
		    bt_rd(bt.gcc, BT_GCC_APPS_CBCR));
		return false;
	}
	printf("SWEET BT: clocks on: ahb %08x uart1 %08x rcg cmd %08x cfg %08x\n",
	    bt_rd(bt.gcc, BT_GCC_AHB_CBCR), bt_rd(bt.gcc, BT_GCC_APPS_CBCR),
	    bt_rd(bt.gcc, BT_GCC_RCG_CMD), bt_rd(bt.gcc, BT_GCC_RCG_CMD + 4u));
	return true;
}

/* Pad levels, readable whatever the mux: RX, CTS (from the chip), RFR. */
static void
bt_levels(const char *when)
{
	printf("SWEET BT: %s: rx(17) %u cts(18) %u rfr(19) %u\n", when,
	    bt_rd(bt.pin[1], 0x4) & 1u, bt_rd(bt.pin[2], 0x4) & 1u,
	    bt_rd(bt.pin[3], 0x4) & 1u);
}

static bool
bt_pins_uart(void)
{
	/* function 1 = blsp_uart5; RX pulled up, CTS pulled down, 2 mA */
	static const uint32_t ctl[4] = { 0x4u, 0x7u, 0x5u, 0x4u };

	bt_announce("mux GPIO16-19 to the UART");
	for (unsigned i = 0; i < 4; i++) {
		bt.pin[i] = ml_io_map(BT_TLMM_CENTER_PA + 0x1000u * (16u + i),
		    0x1000);
		if (bt.pin[i] == 0) {
			printf("SWEET BT: pin map failed\n");
			return false;
		}
	}
	for (unsigned i = 0; i < 4; i++) {
		bt_wr(bt.pin[i], 0x0, ctl[i]);
	}
	bt_levels("after the mux");
	return true;
}

static void
bt_rx_arm(void)
{
	bt_wr(bt.uart, U_CR, CR_RESET_STALE);
	bt_wr(bt.uart, U_DMRX, 0xffffffu);
	bt_wr(bt.uart, U_CR, CR_STALE_ENABLE);
	bt.taken = 0;
}

/* Reset the port and set its baud rate. Flow control is left off. */
static void
bt_uart_setup(uint32_t csr, uint32_t rxstale)
{
	bt_wr(bt.uart, U_CR, CR_RESET_RX);
	bt_wr(bt.uart, U_CR, CR_RESET_TX);
	bt_wr(bt.uart, U_CR, CR_RESET_ERR);
	bt_wr(bt.uart, U_CR, CR_RESET_BREAK);
	bt_wr(bt.uart, U_CR, CR_RESET_CTS);
	bt_wr(bt.uart, U_CR, CR_RESET_RFR);
	bt_wr(bt.uart, U_IMR, 0);
	bt_wr(bt.uart, U_DMEN, 0);
	bt_wr(bt.uart, U_MR1, 0);
	bt_wr(bt.uart, U_MR2, MR2_8N1);
	bt_wr(bt.uart, U_CSR, csr);
	bt_wr(bt.uart, U_IPR, (rxstale & 0x1fu) | ((rxstale << 2) & 0xffffff80u));
	bt_wr(bt.uart, U_RFWR, RX_WATERMARK);
	bt_wr(bt.uart, U_TFWR, 10);
	bt_wr(bt.uart, U_CR, CR_PROTECTION_EN);
	bt_wr(bt.uart, U_CR, CR_TX_ENABLE | CR_RX_ENABLE);
	bt_rx_arm();
}

static void
bt_rx_word(unsigned bytes)
{
	uint32_t w = bt_rd(bt.uart, U_RF);

	for (unsigned i = 0; i < bytes; i++) {
		if (bt.rxn < sizeof(bt.rx)) {
			bt.rx[bt.rxn++] = (uint8_t)(w >> (8u * i));
		}
	}
}

/*
 * Move what arrived into bt.rx, as msm_serial.c does: on the stale event, or a
 * watermark's worth of words when the FIFO reaches it. Reading a lone word
 * before the stale event lost the tail of a 6 byte event on the phone.
 */
static void
bt_rx_poll(void)
{
	uint32_t sr = bt_rd(bt.uart, U_SR);

	if (sr & (SR_OVERRUN | SR_FRAME_ERR)) {
		bt.errors |= sr & (SR_OVERRUN | SR_FRAME_ERR);
		bt_wr(bt.uart, U_CR, CR_RESET_ERR);
	}
	if (bt_rd(bt.uart, U_ISR) & ISR_RXSTALE) {
		uint32_t snap = bt_rd(bt.uart, U_SNAP) & 0xffffffu;

		while (bt.taken < snap &&
		    (bt_rd(bt.uart, U_SR) & SR_RX_READY)) {
			unsigned n = snap - bt.taken >= 4 ? 4 : snap - bt.taken;

			bt_rx_word(n);
			bt.taken += n;
		}
		bt_rx_arm();
		return;
	}
	if ((bt_rd(bt.uart, U_ISR) & ISR_RXLEV) == 0) {
		return;
	}
	for (unsigned i = 0; i < RX_WATERMARK &&
	    (bt_rd(bt.uart, U_SR) & SR_RX_READY); i++) {
		bt_rx_word(4);
		bt.taken += 4;
	}
}

static bool
bt_tx_wait(uint32_t mask)
{
	for (unsigned i = 0; i < 100000; i++) {
		if (bt_rd(bt.uart, U_SR) & mask) {
			return true;
		}
		delay(2);
	}
	return false;
}

static bool
bt_tx(const uint8_t *p, unsigned len)
{
	if (!bt_tx_wait(SR_TX_EMPTY)) {
		printf("SWEET BT: tx not empty before send, sr %08x\n",
		    bt_rd(bt.uart, U_SR));
		return false;
	}
	bt_wr(bt.uart, U_CR, CR_RESET_TX_READY);
	bt_wr(bt.uart, U_NCF_TX, len);
	(void)bt_rd(bt.uart, U_NCF_TX);
	for (unsigned done = 0; done < len; done += 4) {
		uint32_t w = 0;

		for (unsigned i = 0; i < 4 && done + i < len; i++) {
			w |= (uint32_t)p[done + i] << (8u * i);
		}
		if (!bt_tx_wait(SR_TX_READY)) {
			printf("SWEET BT: tx fifo not ready, sr %08x\n",
			    bt_rd(bt.uart, U_SR));
			return false;
		}
		bt_wr(bt.uart, U_TF, w);
	}
	if (!bt_tx_wait(SR_TX_EMPTY)) {
		printf("SWEET BT: tx did not drain, sr %08x (CTS holding?)\n",
		    bt_rd(bt.uart, U_SR));
		return false;
	}
	return true;
}

/* Poll the receiver for about ms milliseconds. */
static void
bt_rx_for(unsigned ms)
{
	for (unsigned t = 0; t < ms; t++) {
		bt_rx_poll();
		IOSleep(1);
	}
}

static void
bt_print_rx(const char *what)
{
	static const char hex[] = "0123456789abcdef";
	char line[3 * 40 + 1];
	unsigned n = bt.rxn < 40 ? bt.rxn : 40;

	for (unsigned i = 0; i < n; i++) {
		line[3 * i] = hex[bt.rx[i] >> 4];
		line[3 * i + 1] = hex[bt.rx[i] & 0xfu];
		line[3 * i + 2] = ' ';
	}
	line[3 * n] = '\0';
	printf("SWEET BT: %s: %u byte(s), sr %08x errors %02x: %s\n", what,
	    bt.rxn, bt_rd(bt.uart, U_SR), bt.errors, line);
}

static void
bt_hci(const char *name, const uint8_t *cmd, unsigned len)
{
	bt.rxn = 0;
	bt.errors = 0;
	printf("SWEET BT: send %s\n", name);
	if (!bt_tx(cmd, len)) {
		return;
	}
	bt_rx_for(500);
	bt_print_rx(name);
}

/* True if the controller answered HCI Reset. */
static bool
bt_bringup(void)
{
	static const uint8_t off_pulse[] = { QCA_POWER_OFF_PULSE };
	static const uint8_t on_pulse[] = { QCA_POWER_ON_PULSE };
	static const uint8_t hci_reset[] = { 0x01, 0x03, 0x0c, 0x00 };
	static const uint8_t read_version[] = { 0x01, 0x01, 0x10, 0x00 };
	static const uint8_t qca_version[] = { 0x01, 0x00, 0xfc, 0x01, 0x19 };

	bool answered;

	bt.gcc = ml_io_map(BT_GCC_PA, BT_GCC_SIZE);
	if (bt.gcc == 0 || !bt_clocks_on() || !bt_pins_uart()) {
		printf("SWEET BT: B1 stopped before the UART\n");
		return false;
	}
	bt_announce("set up the UART at 2400 baud and send the power-off pulse");
	bt.uart = ml_io_map(BT_UART_PA, 0x1000);
	if (bt.uart == 0) {
		printf("SWEET BT: UART map failed\n");
		return false;
	}
	bt_uart_setup(CSR_2400, 1);
	printf("SWEET BT: uart sr %08x isr %08x mr2 %08x\n",
	    bt_rd(bt.uart, U_SR), bt_rd(bt.uart, U_ISR),
	    bt_rd(bt.uart, U_MR2));
	(void)bt_tx(off_pulse, sizeof(off_pulse));
	bt_rx_for(20);
	bt_levels("after the power-off pulse");

	bt_announce("send the power-on pulse at 115200 baud");
	bt_uart_setup(CSR_115200, 16);
	bt.rxn = 0;
	bt.errors = 0;
	(void)bt_tx(on_pulse, sizeof(on_pulse));
	bt_rx_for(100);
	bt_levels("after the power-on pulse");
	bt_print_rx("stray bytes");

	/* Flow control on: RFR always; CTS only if the chip is asserting it. */
	bt_uart_setup(CSR_115200, 16);
	bt_wr(bt.uart, U_MR1, MR1_RX_RDY_CTL | MR1_RFR_LEVEL |
	    ((bt_rd(bt.pin[2], 0x4) & 1u) ? 0u : MR1_CTS_CTL));
	IOSleep(10);
	bt_levels("flow control on");

	bt_announce("talk HCI to the controller");
	bt_hci("HCI Reset", hci_reset, sizeof(hci_reset));
	answered = bt.rxn >= 7 && bt.rx[0] == 0x04;
	bt_hci("Read Local Version", read_version, sizeof(read_version));
	bt_hci("QCA patch version", qca_version, sizeof(qca_version));
	bt_levels("end of B1");
	printf("SWEET BT: B1 done; the port and the controller stay on\n");
	return answered;
}

/*
 * Move controller and port to 3 Mbaud, as Linux hci_qca.c does before the
 * firmware download: RFR is held off while both sides change, so what the
 * controller says at the new rate waits for the port. True if it then answers.
 * On failure the next bt_bringup() power-cycles the controller, so any state
 * it was left in does not matter.
 */
static bool
bt_go_3m(void)
{
	static const uint8_t set_baud[] = {
		0x01, 0x48, 0xfc, 0x01, QCA_BAUD_3000000
	};
	static const uint8_t read_version[] = { 0x01, 0x01, 0x10, 0x00 };

	bt_announce("switch the line to 3 Mbaud");
	bt_wr(bt.uart, U_MR1, 0);
	bt_wr(bt.uart, U_CR, CR_RESET_RFR);
	if (!bt_tx(set_baud, sizeof(set_baud))) {
		return false;
	}
	IOSleep(10);
	if (!bt_rcg_set(BT_RCG_M_3M, BT_RCG_N_3M)) {
		return false;
	}
	bt_uart_setup(CSR_3000000, 31);
	bt_wr(bt.uart, U_MR1, MR1_RX_RDY_CTL | MR1_RFR_LEVEL |
	    ((bt_rd(bt.pin[2], 0x4) & 1u) ? 0u : MR1_CTS_CTL));
	bt.rxn = 0;
	bt.errors = 0;
	bt_rx_for(100);
	bt_print_rx("after the baud change");
	bt_hci("Read Local Version at 3 Mbaud", read_version,
	    sizeof(read_version));
	return bt.rxn >= 7 && bt.rx[0] == 0x04;
}

#ifdef LAV_BT_HAS_FW
/*
 * B2. Firmware download as Linux btqca.c does it for the WCN3990, staying at
 * 115200 baud: vendor command 0xfc00, sub-command 0x1e, 243 bytes a segment.
 */
#define BT_SEG              243u
#define BT_DNLD_SKIP_ALL    3u          /* patch header download_mode */

static uint8_t bt_nvm_copy[sizeof(lav_bt_nvm)];

/*
 * Wait for an event: code 0xff (vendor specific) or 0x0e (command complete
 * for opcode). It is copied to ev (at most 32 bytes) and, with everything
 * before it, removed from the RX buffer. Returns its length or 0.
 */
static unsigned
bt_wait_event(uint8_t code, uint16_t opcode, unsigned ms, uint8_t *ev)
{
	for (unsigned t = 0; t <= ms; t++) {
		unsigned pos = 0;

		bt_rx_poll();
		while (pos + 3 <= bt.rxn) {
			unsigned len;

			if (bt.rx[pos] != 0x04) {
				pos++;
				continue;
			}
			len = 3u + bt.rx[pos + 2];
			if (pos + len > bt.rxn) {
				break;
			}
			if (bt.rx[pos + 1] == code && (code != 0x0e ||
			    (len >= 7 && bt.rx[pos + 4] == (opcode & 0xffu) &&
			    bt.rx[pos + 5] == (opcode >> 8)))) {
				unsigned n = len < 32 ? len : 32;

				memcpy(ev, bt.rx + pos, n);
				bt.rxn -= pos + len;
				memmove(bt.rx, bt.rx + pos + len, bt.rxn);
				return n;
			}
			pos += len;
		}
		IOSleep(1);
	}
	return 0;
}

/* Send one TLV file. every = a vendor event answers each segment. */
static bool
bt_download(const char *name, const uint8_t *fw, unsigned size, bool every)
{
	uint8_t pkt[6 + BT_SEG], ev[32];
	unsigned segs = 0;

	printf("SWEET BT: download %s, %u bytes, %s\n", name, size,
	    every ? "every segment answered" : "only the last answered");
	bt.rxn = 0;
	bt.errors = 0;
	for (unsigned off = 0; off < size; segs++) {
		unsigned n = size - off < BT_SEG ? size - off : BT_SEG;
		bool last = off + n >= size;

		pkt[0] = 0x01;
		pkt[1] = 0x00;
		pkt[2] = 0xfc;
		pkt[3] = (uint8_t)(n + 2);
		pkt[4] = 0x1e;
		pkt[5] = (uint8_t)n;
		memcpy(pkt + 6, fw + off, n);
		if (!bt_tx(pkt, 6 + n)) {
			printf("SWEET BT: %s: tx failed at offset %u\n", name, off);
			return false;
		}
		off += n;
		if (every || last) {
			/* 04 ff len cresp(0) rtype(4) result */
			if (bt_wait_event(0xff, 0, 2000, ev) < 6 ||
			    ev[3] != 0x00 || ev[4] != 0x04) {
				printf("SWEET BT: %s: no download event at offset %u\n",
				    name, off);
				bt_print_rx("pending bytes");
				printf("SWEET BT: isr %08x snap %u taken %u\n",
				    bt_rd(bt.uart, U_ISR),
				    bt_rd(bt.uart, U_SNAP), bt.taken);
				return false;
			}
			if (ev[5] != 0 || last) {
				printf("SWEET BT: %s: event result %02x at %u of %u\n",
				    name, ev[5], off, size);
			}
		} else {
			bt_rx_poll();
		}
		if ((segs & 63u) == 63u) {
			printf("SWEET BT: %s: %u of %u\n", name, off, size);
		}
	}
	printf("SWEET BT: %s sent in %u segments, errors %02x\n", name,
	    segs, bt.errors);
	return true;
}

/*
 * Copy of the NVM with the host settings Linux writes, except that both sleep
 * modes stay off (nothing here speaks the in-band sleep bytes). HCI tag 17:
 * data[0] bit 7 = in-band sleep, data[2] = baud code (0 = 115200). Tag 27
 * data[0] bit 0 = deep sleep.
 */
static void
bt_nvm_prepare(void)
{
	uint8_t *p = bt_nvm_copy;
	unsigned size = sizeof(bt_nvm_copy), i = 8, end;

	memcpy(p, lav_bt_nvm, size);
	/* container header, then the tag section header {type 2, length} */
	end = i + (p[5] | ((unsigned)p[6] << 8) | ((unsigned)p[7] << 16));
	if (p[4] != 2 || end > size) {
		printf("SWEET BT: NVM layout not recognised, sent unchanged\n");
		return;
	}
	while (i + 12 <= end) {
		unsigned id = p[i] | ((unsigned)p[i + 1] << 8);
		unsigned len = p[i + 2] | ((unsigned)p[i + 3] << 8);
		uint8_t *d = p + i + 12;

		if (i + 12 + len > end) {
			break;
		}
		if (id == 17 && len >= 3) {
			printf("SWEET BT: NVM HCI tag: %02x %02x %02x -> %02x %02x %02x\n",
			    d[0], d[1], d[2], d[0] & 0x7f, d[1],
			    bt_baud == BT_BAUD_3M ? QCA_BAUD_3000000 : 0);
			d[0] &= 0x7f;
			d[2] = bt_baud == BT_BAUD_3M ? QCA_BAUD_3000000 : 0;
		} else if (id == 27 && len >= 1) {
			printf("SWEET BT: NVM deep sleep tag: %02x -> %02x\n",
			    d[0], d[0] & 0xfe);
			d[0] &= 0xfe;
		}
		i += 12 + len;
	}
}

/* True if the controller answered HCI Reset with the firmware loaded. */
static bool
bt_firmware(void)
{
	static const uint8_t log_off[] = { 0x01, 0x17, 0xfc, 0x02, 0x14, 0x00 };
	static const uint8_t hci_reset[] = { 0x01, 0x03, 0x0c, 0x00 };
	static const uint8_t read_version[] = { 0x01, 0x01, 0x10, 0x00 };
	static const uint8_t qca_version[] = { 0x01, 0x00, 0xfc, 0x01, 0x19 };
	static const uint8_t read_addr[] = { 0x01, 0x09, 0x10, 0x00 };
	uint8_t ev[32];
	bool every, alive;

	bt_announce("download the rampatch and the NVM");
	/* rampatch header: byte 14 = download_mode */
	every = lav_bt_rampatch[14] != BT_DNLD_SKIP_ALL;
	if (!bt_download("rampatch", lav_bt_rampatch,
	    sizeof(lav_bt_rampatch), every)) {
		return false;
	}
	IOSleep(10);
	bt_nvm_prepare();
	if (!bt_download("NVM", bt_nvm_copy, sizeof(bt_nvm_copy), true)) {
		return false;
	}
	IOSleep(10);

	bt_announce("reset the controller and ask who it is now");
	bt.rxn = 0;
	if (!bt_tx(log_off, sizeof(log_off)) ||
	    bt_wait_event(0x0e, 0xfc17, 1000, ev) == 0) {
		printf("SWEET BT: no answer to the logging-off command\n");
	}
	bt_hci("HCI Reset after download", hci_reset, sizeof(hci_reset));
	alive = bt.rxn >= 7 && bt.rx[0] == 0x04;
	bt_hci("Read Local Version after download", read_version,
	    sizeof(read_version));
	bt_hci("QCA patch version after download", qca_version,
	    sizeof(qca_version));
	bt_hci("Read BD_ADDR", read_addr, sizeof(read_addr));
	printf("SWEET BT: B2 done\n");
	return alive;
}
#else
static bool
bt_firmware(void)
{
	printf("SWEET BT: B2: this kernel was built without the firmware\n");
	return false;
}
#endif

/*
 * B3. iOS talks to its controller through a PF_SYSTEM kernel control named
 * com.apple.uart.bluetooth: a plain H4 byte stream plus termios through socket
 * options (research/bergamota/docs/BT_IOS_TRANSPORT.md). The stream is cut into
 * H4 packets so that HCI replies can be corrected (see below); the controller's
 * sleep modes are off, so there is nothing else to filter. The line stays at
 * 115200 with RFR/CTS flow control whatever userland asks for. bt_lock covers
 * the UART, the packet buffers and the queue towards userland.
 */
#define BT_CTL_NAME         "com.apple.uart.bluetooth"
#define BT_TIOCGETA         0x40487413u
#define BT_TIOCSETA         0x80487414u
#define BT_TIOCSETAW        0x80487415u
#define BT_TIOCSETAF        0x80487416u
#define BT_LINE_BAUD        ((unsigned long)bt_baud)
#define BT_CRTSCTS          0x30000ul

struct bt_termios {                     /* Darwin LP64 struct termios */
	unsigned long c_iflag, c_oflag, c_cflag, c_lflag;
	unsigned char c_cc[20];
	unsigned long c_ispeed, c_ospeed;
};

static LCK_GRP_DECLARE(bt_grp, "lavender_bt");
static LCK_MTX_DECLARE(bt_lock, &bt_grp);

static struct {
	kern_ctl_ref ref;
	bool connected;
	uint32_t unit;
	struct bt_termios tio;
	uint64_t rx_bytes, tx_bytes;
	unsigned traced, enq_full, tx_failed;
} ctl;

static uint8_t bt_out[1024];            /* only the service thread uses it */

#define BT_PKT_MAX          2048u
#define BT_Q_SIZE           8192u

struct bt_asm {                         /* one H4 packet being put together */
	uint8_t b[BT_PKT_MAX];
	unsigned n;
};
static struct bt_asm bt_from_host, bt_from_chip;
static uint8_t bt_q[BT_Q_SIZE];         /* towards userland */
static unsigned bt_qn;

/*
 * The trace is for connections and pairing: advertising and inquiry reports,
 * scan setup and Broadcom vendor commands would fill it in the first minute.
 * Keys are cut off.
 */
#define BT_TRACE_LINES      1500
#define BT_TRACE_BYTES      32u

static bool
bt_trace_noise(unsigned op)
{
	return (op >> 10) == 0x3f || op == 0x200b || op == 0x200c ||
	       op == 0x2041 || op == 0x2042;
}

/* Bytes of the packet worth logging; 0 to leave it out. */
static unsigned
bt_trace_len(const uint8_t *p, unsigned n)
{
	unsigned m = n < BT_TRACE_BYTES ? n : BT_TRACE_BYTES;

	/* long ACL packets are audio: logging them would slow the line down */
	if (n > 64 && p[0] == 0x02) {
		return 0;
	}

	if (n >= 4 && p[0] == 0x01) {
		unsigned op = p[1] | ((unsigned)p[2] << 8);

		if (bt_trace_noise(op)) {
			return 0;
		}
		/* link key, stored link key, LE encryption, LE long term key */
		if (op == 0x040b || op == 0x0c11 || op == 0x2019 || op == 0x201a) {
			return 4;
		}
	} else if (n >= 4 && p[0] == 0x04) {
		if (p[1] == 0x3e && (p[3] == 0x02 || p[3] == 0x0d)) {
			return 0;
		}
		if (p[1] == 0x02 || p[1] == 0x13 || p[1] == 0x22 || p[1] == 0x2f) {
			return 0;
		}
		if (p[1] == 0x0e && n >= 6 &&
		    bt_trace_noise(p[4] | ((unsigned)p[5] << 8))) {
			return 0;
		}
		if (p[1] == 0x18 || p[1] == 0x15) {     /* link keys */
			return m < 9 ? m : 9;
		}
	} else if (n >= 10 && p[0] == 0x02 && p[7] == 0x06 && p[8] == 0x00 &&
	    p[9] >= 0x03) {
		return 10;              /* LE security manager: may carry keys */
	}
	return m;
}

static void
bt_trace(const char *dir, const uint8_t *p, unsigned n)
{
	static const char hex[] = "0123456789abcdef";
	char line[3 * BT_TRACE_BYTES + 1];
	unsigned m = bt_trace_len(p, n);

	if (m == 0 || ctl.traced >= BT_TRACE_LINES) {
		return;
	}
	ctl.traced++;
	for (unsigned i = 0; i < m; i++) {
		line[3 * i] = hex[p[i] >> 4];
		line[3 * i + 1] = hex[p[i] & 0xfu];
		line[3 * i + 2] = ' ';
	}
	line[3 * m] = '\0';
	printf("SWEET BT: %s %u: %s\n", dir, n, line);
}

static void
bt_q_push(const uint8_t *p, unsigned n)
{
	if (n > sizeof(bt_q) - bt_qn) {
		printf("SWEET BT: queue to userland full, %u bytes dropped\n", n);
		return;
	}
	memcpy(bt_q + bt_qn, p, n);
	bt_qn += n;
}

/*
 * HCI compatibility, from the bergamota port (0239-beryllium-bt-hci-compat,
 * found on the same controller). bluetoothd's stack treats any failed command as
 * fatal and expects Apple's Broadcom controllers. lavbtcompat=1 turns "Unknown
 * HCI Command" into success for standard commands, =2 (default) for Broadcom
 * vendor commands too, =0 turns everything here off.
 */
#define BT_COMPAT_PAD       16u         /* parameter bytes of a made-up reply */

static uint32_t bt_compat = 2;
static unsigned bt_compat_count, bt_err_budget = 64;

/*
 * First parameter byte of the last commands sent, one slot per opcode: it is the
 * sub-opcode of Broadcom vendor commands, and bluetoothd matches the reply to
 * the pending command by it.
 */
static struct { uint16_t op; uint8_t p0; } bt_last_cmd[8];
static unsigned bt_last_next;

static void
bt_cmd_note(unsigned op, uint8_t p0)
{
	const unsigned n = sizeof(bt_last_cmd) / sizeof(bt_last_cmd[0]);
	unsigned i;

	for (i = 0; i < n && bt_last_cmd[i].op != op; i++) {
	}
	if (i == n) {
		i = bt_last_next++ % n;
	}
	bt_last_cmd[i].op = (uint16_t)op;
	bt_last_cmd[i].p0 = p0;
}

static uint8_t
bt_cmd_p0(unsigned op)
{
	for (unsigned i = 0;
	    i < sizeof(bt_last_cmd) / sizeof(bt_last_cmd[0]); i++) {
		if (bt_last_cmd[i].op == op) {
			return bt_last_cmd[i].p0;
		}
	}
	return 0;
}

/*
 * Commands bluetoothd's init needs listed in Read Local Supported Commands, or
 * it gives up without sending them. They are listed and answered here.
 */
static const struct { uint16_t op; uint8_t octet, bit; } bt_local_cmds[] = {
	{ 0x0c5b, 18, 3 },      /* Write Default Erroneous Data Reporting */
};
#define BT_LOCAL_CMDS  (sizeof(bt_local_cmds) / sizeof(bt_local_cmds[0]))

/* A complete packet from userland. */
static void
bt_host_packet(const uint8_t *p, unsigned n)
{
	bt_trace("TX", p, n);
	if (n >= 4 && p[0] == 0x01) {
		unsigned op = p[1] | ((unsigned)p[2] << 8);

		bt_cmd_note(op, p[3] != 0 && n >= 5 ? p[4] : 0);
		for (unsigned i = 0; bt_compat && i < BT_LOCAL_CMDS; i++) {
			if (bt_local_cmds[i].op != op) {
				continue;
			}
			const uint8_t done[7] = { 0x04, 0x0e, 0x04, 0x01,
				                  p[1], p[2], 0x00 };

			printf("SWEET BT: compat: opcode %#06x answered by "
			    "the kernel\n", op);
			bt_q_push(done, sizeof(done));
			return;
		}
	}
	if (bt_tx(p, n)) {
		ctl.tx_bytes += n;
	} else {
		ctl.tx_failed++;
	}
}

/* Correct a Command Complete / Command Status in ev; returns its new length. */
static unsigned
bt_compat_event(uint8_t *ev, unsigned n)
{
	unsigned op, st;

	if (n >= 7 && ev[1] == 0x0e) {          /* 04 0e len ncmd op op status */
		op = ev[4] | ((unsigned)ev[5] << 8);
		st = ev[6];
	} else if (n >= 7 && ev[1] == 0x0f) {   /* 04 0f len status ncmd op op */
		op = ev[5] | ((unsigned)ev[6] << 8);
		st = ev[3];
	} else {
		return n;
	}
	if (!bt_compat) {
		return n;
	}
	if (st == 0) {
		/* Read Local Supported Commands */
		if (ev[1] == 0x0e && op == 0x1002 && n >= 7 + 64) {
			for (unsigned i = 0; i < BT_LOCAL_CMDS; i++) {
				uint8_t *b = &ev[7 + bt_local_cmds[i].octet];
				uint8_t was = *b;

				*b |= (uint8_t)(1u << bt_local_cmds[i].bit);
				printf("SWEET BT: compat: supported commands "
				    "octet %u %#04x -> %#04x\n",
				    bt_local_cmds[i].octet, was, *b);
			}
		}
		return n;
	}
	/*
	 * Command Disallowed for LE advertising and scan commands while busy:
	 * Apple's controllers accept them, this one follows the specification.
	 */
	if (ev[1] == 0x0e && st == 0x0c &&
	    (op == 0x2006 || op == 0x2007 || op == 0x200a || op == 0x200b ||
	    op == 0x200c)) {
		ev[6] = 0;
		printf("SWEET BT: compat: LE opcode %#06x disallowed, "
		    "answered as success (%u)\n", op, ++bt_compat_count);
		return n;
	}
	/*
	 * Unknown HCI Command: success, with the command's first parameter byte
	 * and zeros, which satisfies bluetoothd's parsers of vendor replies.
	 */
	if (ev[1] == 0x0e && n == 7 && op != 0 && st == 0x01 &&
	    ((op >> 10) != 0x3f || bt_compat >= 2)) {
		ev[2] = 4 + BT_COMPAT_PAD;
		ev[6] = 0;
		ev[7] = bt_cmd_p0(op);
		memset(&ev[8], 0, BT_COMPAT_PAD - 1);
		printf("SWEET BT: compat: unknown opcode %#06x (first byte "
		    "%#04x) answered as success (%u)\n", op, ev[7],
		    ++bt_compat_count);
		return 7 + BT_COMPAT_PAD;
	}
	if (bt_err_budget != 0) {
		bt_err_budget--;
		printf("SWEET BT: opcode %#06x: status %#04x\n", op, st);
	}
	return n;
}

/* A complete packet from the controller. */
static void
bt_chip_packet(const uint8_t *p, unsigned n)
{
	static uint8_t ev[3 + 255 + BT_COMPAT_PAD];

	if (p[0] == 0x04 && n <= 3 + 255) {
		memcpy(ev, p, n);
		n = bt_compat_event(ev, n);
		p = ev;
	}
	bt_trace("RX", p, n);
	bt_q_push(p, n);
}

/*
 * Total length of the H4 packet that starts at p: 0 if the header is not all
 * there yet, ~0 if it is not a packet type.
 */
static unsigned
bt_h4_len(const uint8_t *p, unsigned n)
{
	switch (p[0]) {
	case 0x01:                      /* command: opcode, length */
	case 0x03:                      /* SCO: handle, length */
		return n < 4 ? 0 : 4u + p[3];
	case 0x02:                      /* ACL: handle, 16 bit length */
		return n < 5 ? 0 : 5u + (p[3] | ((unsigned)p[4] << 8));
	case 0x04:                      /* event: code, length */
		return n < 3 ? 0 : 3u + p[2];
	default:
		return ~0u;
	}
}

/* Add one byte; hand over the packet when it is whole. */
static void
bt_feed(struct bt_asm *a, uint8_t c, void (*done)(const uint8_t *, unsigned))
{
	unsigned len;

	a->b[a->n++] = c;
	len = bt_h4_len(a->b, a->n);
	if (len == ~0u || (len != 0 && len > sizeof(a->b))) {
		/* not a packet: pass it on as it came */
		done(a->b, a->n);
		a->n = 0;
	} else if (len != 0 && a->n >= len) {
		done(a->b, a->n);
		a->n = 0;
	}
}

static errno_t
bt_ctl_send(__unused kern_ctl_ref ref, __unused u_int32_t unit,
    __unused void *unitinfo, mbuf_t m, __unused int flags)
{
	for (mbuf_t seg = m; seg != NULL; seg = mbuf_next(seg)) {
		const uint8_t *p = (const uint8_t *)mbuf_data(seg);
		size_t len = mbuf_len(seg);

		lck_mtx_lock(&bt_lock);
		for (size_t i = 0; i < len; i++) {
			bt_feed(&bt_from_host, p[i], bt_host_packet);
		}
		lck_mtx_unlock(&bt_lock);
	}
	mbuf_freem(m);
	return 0;
}

static errno_t
bt_ctl_connect(__unused kern_ctl_ref ref, struct sockaddr_ctl *sac,
    void **unitinfo)
{
	errno_t err = 0;

	lck_mtx_lock(&bt_lock);
	if (ctl.connected) {
		err = EBUSY;
	} else {
		ctl.connected = true;
		ctl.unit = sac->sc_unit;
		bt.rxn = 0;
		bt_qn = 0;
		bt_from_host.n = bt_from_chip.n = 0;
		*unitinfo = &ctl;
	}
	lck_mtx_unlock(&bt_lock);
	printf("SWEET BT: client connect unit %u pid %d: %d\n", sac->sc_unit,
	    proc_selfpid(), (int)err);
	return err;
}

static errno_t
bt_ctl_disconnect(__unused kern_ctl_ref ref, u_int32_t unit,
    __unused void *unitinfo)
{
	lck_mtx_lock(&bt_lock);
	if (ctl.unit == unit) {
		ctl.connected = false;
		bt.rxn = 0;
	}
	lck_mtx_unlock(&bt_lock);
	printf("SWEET BT: client disconnect unit %u: tx %llu B, rx %llu B, "
	    "socket full %u, tx failed %u, uart errors %02x\n", unit,
	    ctl.tx_bytes, ctl.rx_bytes, ctl.enq_full, ctl.tx_failed, bt.errors);
	return 0;
}

static errno_t
bt_ctl_setopt(__unused kern_ctl_ref ref, __unused u_int32_t unit,
    __unused void *unitinfo, int opt, void *data, size_t len)
{
	struct bt_termios t;

	if ((unsigned)opt != BT_TIOCSETA && (unsigned)opt != BT_TIOCSETAW &&
	    (unsigned)opt != BT_TIOCSETAF) {
		printf("SWEET BT: setopt %#x not supported\n", (unsigned)opt);
		return ENOTSUP;
	}
	if (data == NULL || len != sizeof(t)) {
		return EINVAL;
	}
	memcpy(&t, data, sizeof(t));
	printf("SWEET BT: termios set: cflag %#lx speed %lu (line stays %lu)\n",
	    t.c_cflag, t.c_ospeed, BT_LINE_BAUD);
	t.c_ispeed = t.c_ospeed = BT_LINE_BAUD;
	t.c_cflag |= BT_CRTSCTS;
	ctl.tio = t;
	return 0;
}

static errno_t
bt_ctl_getopt(__unused kern_ctl_ref ref, __unused u_int32_t unit,
    __unused void *unitinfo, int opt, void *data, size_t *len)
{
	if ((unsigned)opt != BT_TIOCGETA) {
		printf("SWEET BT: getopt %#x not supported\n", (unsigned)opt);
		return ENOTSUP;
	}
	if (data == NULL) {
		*len = sizeof(ctl.tio);
		return 0;
	}
	if (*len < sizeof(ctl.tio)) {
		return EINVAL;
	}
	memcpy(data, &ctl.tio, sizeof(ctl.tio));
	*len = sizeof(ctl.tio);
	return 0;
}

/*
 * Register the control and move RX to the socket, forever. Polled: at 115200
 * the 256 byte FIFO takes 22 ms to fill, and RFR holds the controller off. If
 * the socket is full the bytes wait here and the UART is left alone.
 */
static void
bt_serve(void)
{
	struct kern_ctl_reg reg;
	errno_t err;
	unsigned pending = 0;

	bzero(&reg, sizeof(reg));
	strlcpy(reg.ctl_name, BT_CTL_NAME, sizeof(reg.ctl_name));
	reg.ctl_flags = CTL_FLAG_REG_SOCK_STREAM; /* bluetoothd is mobile */
	reg.ctl_sendsize = 64 * 1024;
	reg.ctl_recvsize = 128 * 1024;
	reg.ctl_connect = bt_ctl_connect;
	reg.ctl_disconnect = bt_ctl_disconnect;
	reg.ctl_send = bt_ctl_send;
	reg.ctl_setopt = bt_ctl_setopt;
	reg.ctl_getopt = bt_ctl_getopt;
	(void)PE_parse_boot_argn("lavbtcompat", &bt_compat, sizeof(bt_compat));
	ctl.tio.c_cflag = 0x38b00ul;
	ctl.tio.c_ispeed = ctl.tio.c_ospeed = BT_LINE_BAUD;
	bt.rxn = 0;
	err = ctl_register(&reg, &ctl.ref);
	printf("SWEET BT: kernel control %s registered: %d\n", BT_CTL_NAME,
	    (int)err);
	if (err != 0) {
		return;
	}
	for (;;) {
		bool connected;
		uint32_t unit;

		lck_mtx_lock(&bt_lock);
		connected = ctl.connected;
		unit = ctl.unit;
		/* a half full queue leaves the UART alone: RFR holds the chip */
		if (bt_qn < sizeof(bt_q) / 2) {
			bt_rx_poll();
			for (unsigned i = 0; connected && i < bt.rxn; i++) {
				bt_feed(&bt_from_chip, bt.rx[i], bt_chip_packet);
			}
			bt.rxn = 0;
		}
		if (pending == 0 && bt_qn != 0) {
			pending = bt_qn < sizeof(bt_out) ? bt_qn :
			    (unsigned)sizeof(bt_out);
			memcpy(bt_out, bt_q, pending);
			bt_qn -= pending;
			memmove(bt_q, bt_q + pending, bt_qn);
		}
		lck_mtx_unlock(&bt_lock);
		if (pending != 0) {
			if (!connected) {
				pending = 0;
			} else if (ctl_enqueuedata(ctl.ref, unit, bt_out,
			    pending, 0) == 0) {
				ctl.rx_bytes += pending;
				pending = 0;
			} else {
				ctl.enq_full++;
			}
		}
		IOSleep(connected ? 1 : 20);
	}
}

static void
lavender_bt_thread(__unused void *arg, __unused wait_result_t wr)
{
	uint32_t delay_s;
	uint32_t stage = 0;
	uint32_t want_baud = 115200;
	bool clocked, alive;

	(void)PE_parse_boot_argn("lavbt", &stage, sizeof(stage));
	/* The control must exist before launchd's bluetoothd (about 32 s). */
	bt_quick = stage >= 4;
	delay_s = bt_quick ? 2 : 30;
	(void)PE_parse_boot_argn("lavbtdelay", &delay_s, sizeof(delay_s));
	if (delay_s > 300) {
		delay_s = 300;
	}
	printf("SWEET BT: lavbt=%u, probe in %u s\n", stage, delay_s);
	IOSleep(delay_s * 1000);

	if (stage < 4) {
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
	if (stage < 2) {
		return;
	}
	(void)PE_parse_boot_argn("lavbtbaud", &want_baud, sizeof(want_baud));
	alive = bt_bringup();
	if (alive && stage >= 3 && want_baud == BT_BAUD_3M) {
		bt_baud = BT_BAUD_3M;
		alive = bt_go_3m() && bt_firmware();
		if (!alive) {
			printf("SWEET BT: 3 Mbaud failed, starting over at 115200\n");
			bt_baud = 115200;
			(void)bt_rcg_set(BT_RCG_M, BT_RCG_N);
			alive = bt_bringup() && bt_firmware();
		}
	} else if (alive && stage >= 3) {
		alive = bt_firmware();
	}
	printf("SWEET BT: line at %u baud, %s\n", bt_baud,
	    alive ? "controller answering" : "controller not answering");
	if (alive && stage >= 4) {
		bt_serve();
	}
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
