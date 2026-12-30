/*
 * lavender: Bluetooth bring-up. Boot-arg gated.
 *
 *   lavbt=1        B0: the read-only platform probe
 *   lavbt=2        B0, then B1: turn on the UART1 clocks and pins, send the
 *                  WCN3990 power pulses and ask the controller to answer HCI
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
 * qcom_spmi-regulator.c, msm_serial.c, msm_serial_hs_hwreg.h, hci_qca.c and
 * btqca.c, read as references (values only, no code copied).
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

#define QCA_POWER_ON_PULSE  0xfcu
#define QCA_POWER_OFF_PULSE 0xc0u

static struct {
	vm_offset_t gcc;
	vm_offset_t uart;
	vm_offset_t pin[4];         /* gpio16..19 */
	uint32_t taken;             /* RX bytes read of the running transfer */
	uint8_t rx[512];
	unsigned rxn;
	uint32_t errors;
} bt;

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
	bt_wr(bt.gcc, BT_GCC_RCG_CMD + 0x4u, BT_RCG_CFG);
	bt_wr(bt.gcc, BT_GCC_RCG_CMD + 0x8u, BT_RCG_M);
	bt_wr(bt.gcc, BT_GCC_RCG_CMD + 0xcu, ~(BT_RCG_N - BT_RCG_M) & 0xffffu);
	bt_wr(bt.gcc, BT_GCC_RCG_CMD + 0x10u, ~BT_RCG_N & 0xffffu);
	bt_wr(bt.gcc, BT_GCC_RCG_CMD, bt_rd(bt.gcc, BT_GCC_RCG_CMD) | 1u);
	if (!bt_gcc_wait_clear(BT_GCC_RCG_CMD, 1u)) {
		printf("SWEET BT: RCG update did not finish, cmd %08x\n",
		    bt_rd(bt.gcc, BT_GCC_RCG_CMD));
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
	bt_wr(bt.uart, U_RFWR, 48);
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

/* Move whatever arrived into bt.rx. A short tail shows up on the stale event. */
static void
bt_rx_poll(void)
{
	uint32_t sr = bt_rd(bt.uart, U_SR);

	if (sr & (SR_OVERRUN | SR_FRAME_ERR)) {
		bt.errors |= sr & (SR_OVERRUN | SR_FRAME_ERR);
		bt_wr(bt.uart, U_CR, CR_RESET_ERR);
	}
	if (bt_rd(bt.uart, U_ISR) & ISR_RXSTALE) {
		uint32_t total = bt_rd(bt.uart, U_SNAP) & 0xffffffu;

		while (bt.taken < total &&
		    (bt_rd(bt.uart, U_SR) & SR_RX_READY)) {
			unsigned n = total - bt.taken >= 4 ? 4 : total - bt.taken;

			bt_rx_word(n);
			bt.taken += n;
		}
		bt_rx_arm();
		return;
	}
	for (unsigned i = 0; i < 64 &&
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

static void
bt_bringup(void)
{
	static const uint8_t off_pulse[] = { QCA_POWER_OFF_PULSE };
	static const uint8_t on_pulse[] = { QCA_POWER_ON_PULSE };
	static const uint8_t hci_reset[] = { 0x01, 0x03, 0x0c, 0x00 };
	static const uint8_t read_version[] = { 0x01, 0x01, 0x10, 0x00 };
	static const uint8_t qca_version[] = { 0x01, 0x00, 0xfc, 0x01, 0x19 };

	bt.gcc = ml_io_map(BT_GCC_PA, BT_GCC_SIZE);
	if (bt.gcc == 0 || !bt_clocks_on() || !bt_pins_uart()) {
		printf("SWEET BT: B1 stopped before the UART\n");
		return;
	}
	bt_announce("set up the UART at 2400 baud and send the power-off pulse");
	bt.uart = ml_io_map(BT_UART_PA, 0x1000);
	if (bt.uart == 0) {
		printf("SWEET BT: UART map failed\n");
		return;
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
	bt_hci("Read Local Version", read_version, sizeof(read_version));
	bt_hci("QCA patch version", qca_version, sizeof(qca_version));
	bt_levels("end of B1");
	printf("SWEET BT: B1 done; the port and the controller stay on\n");
}

static void
lavender_bt_thread(__unused void *arg, __unused wait_result_t wr)
{
	uint32_t delay_s = 30;
	uint32_t stage = 0;
	bool clocked;

	(void)PE_parse_boot_argn("lavbt", &stage, sizeof(stage));
	(void)PE_parse_boot_argn("lavbtdelay", &delay_s, sizeof(delay_s));
	if (delay_s > 300) {
		delay_s = 300;
	}
	printf("SWEET BT: lavbt=%u, probe in %u s\n", stage, delay_s);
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
	if (stage >= 2) {
		bt_bringup();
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
