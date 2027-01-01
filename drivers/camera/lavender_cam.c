/*
 * lavender: camera (CAMSS SDM660) platform probe, F0. Boot-arg gated.
 * 1001b: the camera pins live in the TLMM south tile (0x03100000); 1001
 * read 0x03000000 and got zeros. SMMU IDR fields decoded per arm-smmu.h.
 *
 *   lvcam=1         run the F0 read-only probe: the MMCC camera power
 *                   domains, clock branches, MMPLL10 and the camera RCGs as
 *                   the bootloader left them, the camera pins, the MMSS SMMU
 *                   identity, and (only when the CAMSS domain and its AHB
 *                   clock are already on) the blocks' hardware versions
 *   lvcam=2         ... and when the CAMSS domain is off, switch it on the
 *                   way Linux does (the camss_top GDSC, then the AHB
 *                   branches), read the CSI clock muxes and the CSIPHY
 *                   register interfaces, and switch back off exactly what
 *                   this probe switched on
 *   lvcam=3         ... and power camera@0 (reset low, VANA on gpio46, VDIG
 *                   on PM660L pad 3, MCLK0 at 24 MHz, reset high) and walk
 *                   the sensor bus by hand on the CCI pins, printing every
 *                   address that answers and the two chip IDs it can read;
 *                   the rails go off again afterwards. Only camera@0
 *                   (lvcamsel=0) in this build.
 *   lvcam=4         the same rails without the PM660L step (VANA and the
 *                   reset only, VDIG left as found; lvcamsmoke=1 forces
 *                   this at lvcam=3). 1011 prints one line before every
 *                   access and gives the flusher 300 ms, so the last line
 *                   of a frozen boot names the access that wedged it.
 *   lvcam=6         F2c (1048): 1047 minus catch-all SMR (which hijacks
 *                   MDP/display DMA on MMSS SMMU) and minus 0x448+ reads;
 *                   keeps safe SMMU fault probe (0x48 + CB1 FSR/FAR/FSYNR);
 *   lvcam=7         F2a + F2c only (skip F2b) to isolate F2c from any
 *                   state left by F2b; initializes SMMU CB1 if needed;
 *   lvcam=8         F3a (1049): power camera@0 (S5K5E8, 0x18), read
 *                   reset defaults (PLL/VTS/HTS/size/format/TP), test
 *                   I2C writes (test pattern + stream on 0x0100=1),
 *                   power CSIPHY0 clocks and read CSIPHY0 status;
 *   lvcam=9         F3b (1051): full raw pipeline from real S5K5E8
 *                   (colour-bar TP, 640x480 RAW10, 2-lane) -> CSIPHY0
 *                   -> CSID0 (sensor mode) -> ISPIF RDI0 -> VFE0 RDI0
 *                   -> WM0 -> SMMU CB1 -> DRAM (2x512 KB slots);
 *                   cache clean/invalidate around the VFE DMA
 *                   buffer; WM0 frame-drop pattern 1 (NO_SKIP), PIX
 *                   module config (demux/scale/crop/clamp)
 *                   before the CAMIF, WM0 UB allocation,
 *                   64x256 frame (valid epoch for the reg_update),
 *                   VFE48 0xca10000, line-based WM0 (frame_based=0,
 *                   WR_IMAGE_SIZE 0x1002f, WR_BUFFER_CFG 0x400bf), reload_wm
 *                   0x80 = 1, testgen
 *                   CAMIF enable and testgen GO (0xC58); WM0 frame-based
 *                   a contiguous kernel buffer, poll the WM0 frame-done IRQ
 *                   and report the first words of the frame.
 *   lvcam=5         F2a: power the VFE0/CSID0/CSI0 clock tree (VFE0 GDSC,
 *                   vfe0/csi0 RCGs at 120/200 MHz, AHB/core/pix/rdi
 *                   branches), read the VFE48 and CSID v3.5 hardware
 *                   versions, and put everything back.
 *   lvcamdelay=S    seconds to wait after boot before the probe (default 25),
 *                   so the console ring flusher and the USB live log are up
 *   lvcamspmi=S     (1012) spawn a helper thread that reads the SPMI
 *   lvcamspmi2=S    arbiter version S seconds after the probe thread starts
 *                   (the second one too, if given); a stalled read loses the
 *                   helper only, so one boot shows whether the arbiter
 *                   answers before this probe touches anything. 1013 stops
 *                   unmapping: ml_io_unmap() panics in this port
 *                   (pmap_remove_options: invalid address range). 1014 first
 *                   prints the register set of PM660L pads 0xc0-0xc7 and
 *                   accepts type 0x01 (what this PM660L returns) as GPIO, so
 *                   F1 drives VDIG instead of aborting. 1015 drives LV/MV
 *                   pads (VDIG is subtype 0x10) the way mainline does: mode
 *                   in MODE_CTL, the value in DIG_OUT_SOURCE_CTL bit 7.
 *                   1016 enables MCLK0 at 24 MHz (MMPLL10 576 MHz / 24)
 *                   between VDIG and the reset, as the DTB's
 *                   qcom,cam-power-seq-* does; the sensor does not answer
 *                   on I2C without it.
 *   lvcamsel=0/1/2  the camera the driver works on from F1 on: 0 the rear
 *                   main (camera@0, csiphy0/csid0, CCI master 0), 1 the
 *                   second rear (camera@1, csiphy1/csid1, master 1, has
 *                   VAF), 2 the front (camera@2, csiphy2/csid2, master 1,
 *                   mount 270). F0 only prints the choice.
 *
 * lvcam=1 READS ONLY. The CAMSS blocks sit behind the MMCC power domain
 * camss_top and its AHB clock; a block read with either one off can hang
 * the bus, so CAMSS registers are only read when the GDSCR reports PWR_ON
 * without SW_COLLAPSE and the AHB branches are running, the rule the
 * audio probe applies to LPASS. MMCC itself, TLMM and the SMMU's AHB clock
 * bit are always readable. CCI, CSID and VFE are not read at either step:
 * each needs its own clocks, and in SDM660 the CSID is inside the VFE's
 * power domain (F1 and F2 bring them up with those).
 *
 * lvcam=2 changes five MMCC registers, each change printed and read back:
 * the camss_top GDSCR (SW_COLLAPSE cleared), camss_top_ahb, camss_ahb,
 * ispif_ahb and csiphy_ahb2crif (CLOCK_ENABLE set). Whatever was already
 * on is left alone. At the end the branches this probe enabled are
 * disabled again and, when this probe powered the domain, it is
 * collapsed again. The VFE GDSCs, every RCG, the bimc_smmu GDSC (which
 * mmcc-sdm660.c says hangs the multimedia subsystem) and the sensor's
 * rails, pins and MCLK are not touched: those are F1.
 *
 * The questions F0 answers decide the port:
 *   - did the bootloader leave camss_top (and the VFE GDSCs) on?
 *   - which camera clock branches are enabled, and is MMPLL10 (the 24 MHz
 *     MCLK source) locked?
 *   - does the camss_top domain come up when asked, do its AHB branches
 *     stop, and do the CSI clock muxes and the CSIPHY register interfaces
 *     answer (their hardware versions, CCI/CSID/VFE, come in F1 and F2)?
 *   - how are the camera GPIOs left (MCLK 32/33/35, CCI 36-39, resets
 *     47/48/52, standby 45, VAF 50, all in the TLMM's south tile)?
 *   - is the MMSS SMMU (0xcd00000, the one the VFE writes through) up?
 *
 * Register meanings: Linux gdsc.c, clk-branch.c, clk-rcg2.c,
 * clk-alpha-pll.c, mmcc-sdm660.c, pinctrl-msm.c/pinctrl-sdm660.c and the
 * mainline camss driver for SDM660, read as a behaviour reference (values
 * only, no code copied); DTB values from resources/lavender_dtb.bin (the
 * phone's DTBO is a stub, so the base DTB is the only truth).
 */
#if defined(ARM64_BOARD_CONFIG_LAVENDER)

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/errno.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <sys/conf.h>
#include <sys/uio.h>
#include <sys/ioccom.h>
#include <miscfs/devfs/devfs.h>
#include <kern/sched_prim.h>
#include <libkern/libkern.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <vm/pmap.h>
#include <vm/vm_kern.h>
#include <vm/memory_types.h>

extern vm_offset_t ml_io_map(vm_offset_t, vm_size_t);
extern ppnum_t pmap_find_phys(pmap_t pmap, addr64_t va);
extern void flush_dcache64(addr64_t addr, unsigned length, int phys);

#define CAM_NITEMS(a)   (sizeof(a) / sizeof((a)[0]))

/* MMCC (clock-controller@c8c0000): every camera clock lives here, none in
 * GCC. */
#define CAM_MMCC_PA             0x0c8c0000u
#define CAM_MMCC_SIZE           0x00040000u

/* GDSCR (gdsc.c): PWR_ON bit 31, SW_COLLAPSE bit 0. */
#define CAM_GDSC_PWR_ON         (1u << 31)
#define CAM_GDSC_SW_COLLAPSE    (1u << 0)
#define CAM_MMCC_CAMSS_TOP_GDSCR    0x34a0u
#define CAM_MMCC_CAMSS_VFE0_GDSCR   0x3664u
#define CAM_MMCC_CAMSS_VFE1_GDSCR   0x3674u
#define CAM_MMCC_CAMSS_CPP_GDSCR    0x36d4u
/* Commented out of mmcc-sdm660.c because it hangs the subsystem: read only. */
#define CAM_MMCC_BIMC_SMMU_GDSCR    0xe020u

/* CBCR (clk-branch.h): CLOCK_ENABLE bit 0, CLK_OFF bit 31. camss_ahb's
 * hardware clock gating bit is bit 1 of its own CBCR. */
#define CAM_CBCR_EN             (1u << 0)
#define CAM_CBCR_HWCG           (1u << 1)
#define CAM_CBCR_CLK_OFF        (1u << 31)
#define CAM_MMCC_CAMSS_AHB_CBCR     0x348cu
#define CAM_MMCC_BIMC_SMMU_AHB_CBCR 0xe004u
#define CAM_MMCC_BIMC_SMMU_AXI_CBCR 0xe008u

/* MMPLL10: MODE at the PLL offset (bit 31 = LOCK_DET, bits 0/1/2 =
 * OUTCTRL/BYPASSNL/RESET_N, clk-alpha-pll.c); STATUS at +0x24 is only
 * informative. */
#define CAM_MMCC_MMPLL10_MODE       0x0190u
#define CAM_MMCC_MMPLL10_STATUS     0x01b4u
#define CAM_PLL_LOCK_DET            (1u << 31)

/* RCG2: CMD at cmd_rcgr (UPDATE bit 0, ROOT_EN bit 1, ROOT_OFF bit 31),
 * CFG at +4 (SRC_DIV bits 7:0, SRC_SEL bits 10:8, MODE bits 13:12). */
#define CAM_RCG_CMD_UPDATE      (1u << 0)
#define CAM_RCG_CMD_ROOT_EN     (1u << 1)
#define CAM_RCG_CMD_ROOT_OFF    (1u << 31)

/* CAMSS blocks on one bus window, 0xca00000: the ispif's csi_clk_mux
 * 0x00020, the CSIPHYs' clk muxes 0x00120-128, and (F1/F2) cci 0x0c000,
 * vfe0/1 0x10000/0x14000, csid 0x30000+0x400*i. */
#define CAM_CAMSS_PA            0x0ca00000u
#define CAM_CAMSS_SIZE          0x00050000u
/* 1021: VFE0 is at 0xca10000 (0x4000) and its VBIF at 0xca40000
 * (0x3000); 0xca00000 is qcom,msm-cam, the CAMSS wrapper. */
#define CAM_VFE0_PA             0x0ca10000u
#define CAM_VFE0_SIZE           0x00004000u
#define CAM_VFE_VBIF_PA         0x0ca40000u
#define CAM_VFE_VBIF_SIZE       0x00003000u
#define CAM_CAMSS_CSI_CLK_MUX   0x00020u
#define CAM_CAMSS_CSIPHY_CLK_MUX(n)  (0x00120u + 4u * (n))

/* CSIPHY0..2 (v3.5) at 0xc824000, 0x1000 apart; common registers at +0x800. */
#define CAM_CSIPHY_PA           0x0c824000u
#define CAM_CSIPHY_SIZE         0x00003000u
#define CAM_CSIPHY_STRIDE       0x1000u
#define CAM_CSIPHY_CTRL5        0x00814u     /* data lanes + CLK_EN bit 7 */
#define CAM_CSIPHY_CTRL6        0x00818u     /* bit 0 PWRDN_B */
#define CAM_CSIPHY_STATUS0      0x008b0u     /* interrupt status 0 */

/* TLMM: three 4 MB tiles looked up by name (mainline sdm630.dtsi):
 * south 0x03100000, center 0x03500000, north 0x03900000. The camera pins
 * (32-52) are all in the south tile: 0x1000 per GPIO, CTL at +0 (pull 1:0,
 * func 4:2, drive 8:6, OE 9), IO at +4 (in bit 0, out bit 1).
 * Device result (1001, lvcam=1): the vendor DTB declares one 0xc00000 range
 * from 0x03000000, but the pin registers start at the tile bases; reading
 * 0x03000000 + 0x1000*n returned zeros, so 1001b moves to the south base. */
#define CAM_TLMM_SOUTH_PA       0x03100000u
#define CAM_TLMM_SOUTH_SIZE     0x00040000u

/* MMSS SMMU (qcom,smmu-v2 at 0xcd00000): sCR0, IDR0..IDR1, s2cr0. */
#define CAM_SMMU_PA             0x0cd00000u
#define CAM_SMMU_SIZE           0x00040000u
#define CAM_SMMU_SCR0           0x00000u
#define CAM_SMMU_IDR0           0x00020u
#define CAM_SMMU_IDR1           0x00024u
#define CAM_SMMU_IDR2           0x00028u
#define CAM_SMMU_S2CR0          0x00c00u
#define CAM_SMMU_SGFSR          0x00048u
#define CAM_SMMU_SGFSYNR0       0x00050u
#define CAM_SMMU_SGFSYNR1       0x00054u
#define CAM_SMMU_SGFSYNR2       0x00058u
#define CAM_SMMU_SMR(n)         (0x00800u + 4u * (n))
#define CAM_SMMU_S2CR(n)        (0x00c00u + 4u * (n))
#define CAM_SMMU_CB_ACTLR       0x004u
#define CAM_SMMU_CB_FAR         0x060u
#define CAM_SMMU_CB_FSYNR0      0x068u
#define CAM_SMMU_CBFRSYNRA(n)   (0x01400u + 4u * (n))
#define CAM_GCC_PA              0x00100000u
#define CAM_GCC_SIZE            0x00010000u
#define CAM_SMMU_CBAR(n)        (0x01000u + 4u * (n))
#define CAM_SMMU_CBA2R(n)       (0x01800u + 4u * (n))
#define CAM_SMMU_CB_BASE        0x20000u
#define CAM_SMMU_CB_STRIDE      0x01000u
#define CAM_SMMU_CB_SCTLR       0x000u
#define CAM_SMMU_CB_TCR2        0x010u
#define CAM_SMMU_CB_TTBR0       0x020u
#define CAM_SMMU_CB_TCR         0x030u
#define CAM_SMMU_CB_MAIR0       0x038u
#define CAM_SMMU_CB_FSR         0x058u
#define CAM_SMMU_CB_TLBIALL     0x618u
#define CAM_SMMU_CB_TLBSYNC     0x7f0u
#define CAM_SMMU_CB_TLBSTATUS   0x7f4u

/*
 * The AHB branches Linux enables before it reads a CAMSS block, in its
 * order (camss.c, the csiphy/ispif resources of SDM660). BRANCH_HALT ones
 * report CLK_OFF; camss_ahb also has the hardware clock gating bit.
 */
static const struct {
	uint32_t off;
	const char *name;
	uint32_t hwcg;
} cam_ahb[] = {
	{ 0x3484u, "camss_top_ahb", 0 },
	{ 0x348cu, "camss_ahb", CAM_CBCR_HWCG },
	{ 0x3224u, "ispif_ahb", 0 },
	{ 0x374cu, "csiphy_ahb2crif", 0 },
};

static vm_offset_t mmcc, camss, csiphy, tlmm, smmu_mmss;
static vm_offset_t vfe, vbif;
static int cam_domain_on;       /* camss_top was on when first read */
static int cam_domain_by_us;    /* this probe switched camss_top on */
static int cam_ahb_on;          /* the AHB path to the blocks is running */
static uint32_t cam_ahb_saved[CAM_NITEMS(cam_ahb)];
static int cam_ahb_by_us[CAM_NITEMS(cam_ahb)];
static uint32_t cam_step, cam_sel;
static int cam_chan;

static inline uint32_t
cam_rd(vm_offset_t base, uint32_t off)
{
	uint32_t v = *(volatile uint32_t *)(base + off);

	__asm__ volatile("dsb ld" ::: "memory");
	return v;
}

static void
cam_wr(vm_offset_t base, uint32_t off, uint32_t val)
{
	*(volatile uint32_t *)(base + off) = val;
	__asm__ volatile("dsb sy" ::: "memory");
}

static void
cam_wait(unsigned ms)
{
	uint64_t deadline;

	clock_interval_to_deadline(ms, NSEC_PER_MSEC, &deadline);
	(void)assert_wait_deadline(&cam_chan, THREAD_UNINT, deadline);
	thread_block(THREAD_CONTINUE_NULL);
}

/* 1147: skip the 2 s debug log pauses in cam_announce() while serving
 * /dev/lvcam captures so live preview runs at real speed instead of ~12 s/frame. */
static int g_lvcam_fast;

/* Announce, then give the log 2 s to leave the machine. */
static void
cam_announce(const char *what)
{
	if (g_lvcam_fast) {
		return;
	}
	printf("SWEET CAM: about to %s\n", what);
	cam_wait(2000);
}

/* Wait up to ms milliseconds for a register field to read "want". */
static int
cam_poll(vm_offset_t base, uint32_t off, uint32_t mask, uint32_t want,
    unsigned ms)
{
	unsigned i;

	for (i = 0; i < ms; i++) {
		if ((cam_rd(base, off) & mask) == want) {
			return 0;
		}
		cam_wait(1);
	}
	return ETIMEDOUT;
}

static void
cam_dt_facts(void)
{
	static const struct { const char *name; const char *desc; } s[] = {
		{ "camera@0", "rear main: csiphy0/csid0, cci-master 0, mclk0 "
		    "gpio32 reset0 gpio48, eeproms ov02a10/s5k5e8" },
		{ "camera@1", "rear 2: csiphy1/csid1, cci-master 1, mclk3 "
		    "gpio35 reset3 gpio52 vaf gpio50, eeprom s5k5e8" },
		{ "camera@2", "front: csiphy2/csid2, cci-master 1, mclk1 "
		    "gpio33 reset1 gpio47 stby1 gpio45, mount 270" },
	};

	printf("SWEET CAM: lvcamsel=%u -> %s (%s)\n", cam_sel,
	    s[cam_sel].name, s[cam_sel].desc);
}

static void
cam_gdsc(void)
{
	static const struct { uint32_t off; const char *name; } d[] = {
		{ CAM_MMCC_CAMSS_TOP_GDSCR, "camss_top" },
		{ CAM_MMCC_CAMSS_VFE0_GDSCR, "camss_vfe0" },
		{ CAM_MMCC_CAMSS_VFE1_GDSCR, "camss_vfe1" },
		{ CAM_MMCC_CAMSS_CPP_GDSCR, "camss_cpp" },
		{ CAM_MMCC_BIMC_SMMU_GDSCR, "bimc_smmu (read only)" },
	};
	uint32_t gdscr;
	unsigned i;

	cam_announce("read the MMCC camera power domains (read only)");
	for (i = 0; i < CAM_NITEMS(d); i++) {
		gdscr = cam_rd(mmcc, d[i].off);
		printf("SWEET CAM: mmcc %s gdscr %08x (pwr_on %u, collapse %u)\n",
		    d[i].name, gdscr, (gdscr & CAM_GDSC_PWR_ON) != 0,
		    (gdscr & CAM_GDSC_SW_COLLAPSE) != 0);
	}
	gdscr = cam_rd(mmcc, CAM_MMCC_CAMSS_TOP_GDSCR);
	cam_domain_on = (gdscr & CAM_GDSC_PWR_ON) != 0 &&
	    (gdscr & CAM_GDSC_SW_COLLAPSE) == 0;
	printf("SWEET CAM: camss_top domain is %s\n",
	    cam_domain_on ? "ON" : "OFF");
}

static void
cam_branches(void)
{
	static const struct { uint32_t off; const char *name; } b[] = {
		{ 0x5024u, "mnoc_ahb" },
		{ CAM_MMCC_BIMC_SMMU_AHB_CBCR, "bimc_smmu_ahb" },
		{ CAM_MMCC_BIMC_SMMU_AXI_CBCR, "bimc_smmu_axi" },
		{ 0x3484u, "camss_top_ahb" },
		{ CAM_MMCC_CAMSS_AHB_CBCR, "camss_ahb" },
		{ 0x3224u, "ispif_ahb" },
		{ 0x374cu, "csiphy_ahb2crif" },
		{ 0x3344u, "cci" },
		{ 0x3348u, "cci_ahb" },
		{ 0x3384u, "mclk0" },
		{ 0x33b4u, "mclk1" },
		{ 0x3414u, "mclk3" },
		{ 0x3740u, "csiphy0" },
		{ 0x3744u, "csiphy1" },
		{ 0x3748u, "csiphy2" },
		{ 0x30b4u, "csi0" },
		{ 0x30bcu, "csi0_ahb" },
		{ 0x30d4u, "csi0_rdi" },
		{ 0x30e4u, "csi0_pix" },
		{ 0x3730u, "cphy_csid0" },
		{ 0x3668u, "vfe0_ahb" },
		{ 0x36a8u, "vfe0" },
		{ 0x3720u, "vfe0_stream" },
		{ 0x3704u, "csi_vfe0" },
		{ 0x3678u, "vfe1_ahb" },
		{ 0x36acu, "vfe1" },
		{ 0x3724u, "vfe1_stream" },
		{ 0x3714u, "csi_vfe1" },
		{ 0x36b8u, "vfe_vbif_ahb" },
		{ 0x36bcu, "vfe_vbif_axi" },
		{ 0x3c3cu, "throttle_camss_axi" },
	};
	uint32_t cbcr;
	unsigned i;

	cam_announce("read the MMCC camera branches (read only)");
	for (i = 0; i < CAM_NITEMS(b); i++) {
		cbcr = cam_rd(mmcc, b[i].off);
		printf("SWEET CAM: mmcc %s cbcr %08x (en %u, %s)\n", b[i].name,
		    cbcr, cbcr & CAM_CBCR_EN,
		    (cbcr & CAM_CBCR_CLK_OFF) ? "OFF" : "on");
	}
}

static void
cam_plls_rcg(void)
{
	static const struct { uint32_t off; const char *name; } r[] = {
		{ 0x3360u, "mclk0_src" },
		{ 0x3390u, "mclk1_src" },
		{ 0x33f0u, "mclk3_src" },
		{ 0x3300u, "cci_src" },
		{ 0x3090u, "csi0_src" },
		{ 0x3160u, "csi2_src" },
		{ 0x3800u, "csiphy_src" },
		{ 0x3000u, "csiphy0_timer_src" },
		{ 0x3600u, "vfe0_src" },
	};
	uint32_t mode, status, cmd, cfg;
	unsigned i;

	cam_announce("read MMPLL10 and the camera RCGs (read only)");
	mode = cam_rd(mmcc, CAM_MMCC_MMPLL10_MODE);
	status = cam_rd(mmcc, CAM_MMCC_MMPLL10_STATUS);
	printf("SWEET CAM: mmpll10 mode %08x status %08x (outctrl %u, "
	    "bypassnl %u, reset_n %u, lock %u)\n", mode, status, mode & 1u,
	    (mode >> 1) & 1u, (mode >> 2) & 1u,
	    (status & CAM_PLL_LOCK_DET) != 0);
	for (i = 0; i < CAM_NITEMS(r); i++) {
		cmd = cam_rd(mmcc, r[i].off);
		cfg = cam_rd(mmcc, r[i].off + 4);
		printf("SWEET CAM: mmcc %s cmd %08x cfg %08x (root_en %u, "
		    "root_off %u, src %u, div %u, mode %u)\n", r[i].name, cmd,
		    cfg, (cmd & CAM_RCG_CMD_ROOT_EN) != 0,
		    (cmd & CAM_RCG_CMD_ROOT_OFF) != 0, (cfg >> 8) & 0x7u,
		    cfg & 0xffu, (cfg >> 12) & 0x3u);
	}
}

/* Is the AHB path to the CAMSS blocks running? camss_ahb in hardware clock
 * gating mode may read CLK_OFF while idle, so its gating bit counts too. */
static int
cam_ahb_running(void)
{
	uint32_t top = cam_rd(mmcc, cam_ahb[0].off);
	uint32_t ahb = cam_rd(mmcc, cam_ahb[1].off);

	return (top & CAM_CBCR_CLK_OFF) == 0 &&
	    ((ahb & CAM_CBCR_CLK_OFF) == 0 || (ahb & cam_ahb[1].hwcg) != 0);
}

/*
 * Linux gdsc_toggle_logic(on): clear SW_COLLAPSE, then poll the status.
 * If the domain never reports on, the collapse bit goes back and the
 * caller skips every write and read of the CAMSS blocks.
 */
static int
cam_domain_power_up(void)
{
	uint32_t gdscr;

	if (cam_domain_on) {
		printf("SWEET CAM: camss_top was already on; nothing to "
		    "write\n");
		return 0;
	}
	cam_announce("clear camss_top SW_COLLAPSE (lvcam>=2)");
	gdscr = cam_rd(mmcc, CAM_MMCC_CAMSS_TOP_GDSCR);
	printf("SWEET CAM: camss_top gdscr before %08x\n", gdscr);
	cam_wr(mmcc, CAM_MMCC_CAMSS_TOP_GDSCR, gdscr & ~CAM_GDSC_SW_COLLAPSE);
	if (cam_poll(mmcc, CAM_MMCC_CAMSS_TOP_GDSCR,
	    CAM_GDSC_PWR_ON | CAM_GDSC_SW_COLLAPSE, CAM_GDSC_PWR_ON, 200)) {
		gdscr = cam_rd(mmcc, CAM_MMCC_CAMSS_TOP_GDSCR);
		printf("SWEET CAM: camss_top gdscr %08x (STILL OFF); putting "
		    "the collapse back\n", gdscr);
		cam_wr(mmcc, CAM_MMCC_CAMSS_TOP_GDSCR,
		    gdscr | CAM_GDSC_SW_COLLAPSE);
		return EIO;
	}
	gdscr = cam_rd(mmcc, CAM_MMCC_CAMSS_TOP_GDSCR);
	printf("SWEET CAM: camss_top gdscr after %08x (on)\n", gdscr);
	cam_domain_by_us = 1;
	return 0;
}

/* Linux clk_branch_enable: set CLOCK_ENABLE and, unless the branch is in
 * hardware clock gating mode, wait for CLK_OFF to clear. */
static void
cam_ahb_power_up(void)
{
	uint32_t cbcr;
	unsigned i;

	cam_announce("enable the CAMSS AHB clock branches (lvcam>=2)");
	for (i = 0; i < CAM_NITEMS(cam_ahb); i++) {
		cbcr = cam_rd(mmcc, cam_ahb[i].off);
		cam_ahb_saved[i] = cbcr;
		if (cbcr & CAM_CBCR_EN) {
			printf("SWEET CAM: mmcc %s already enabled (cbcr "
			    "%08x)\n", cam_ahb[i].name, cbcr);
			continue;
		}
		cam_wr(mmcc, cam_ahb[i].off, cbcr | CAM_CBCR_EN);
		if (((cbcr & cam_ahb[i].hwcg) == 0) &&
		    cam_poll(mmcc, cam_ahb[i].off, CAM_CBCR_CLK_OFF, 0, 20)) {
			printf("SWEET CAM: mmcc %s did not come on (cbcr "
			    "%08x); putting it back\n", cam_ahb[i].name,
			    cam_rd(mmcc, cam_ahb[i].off));
			cam_wr(mmcc, cam_ahb[i].off, cbcr);
			continue;
		}
		cam_ahb_by_us[i] = 1;
		printf("SWEET CAM: mmcc %s on (cbcr %08x)\n", cam_ahb[i].name,
		    cam_rd(mmcc, cam_ahb[i].off));
	}
	cam_ahb_on = cam_ahb_running() ||
	    (cam_ahb_by_us[0] && cam_ahb_by_us[1]);
}

/* Linux clk_branch_disable: clear CLOCK_ENABLE, wait for CLK_OFF (not in
 * hardware clock gating mode), then the register goes back as found. */
static void
cam_ahb_power_down(void)
{
	uint32_t cbcr;
	unsigned i;

	cam_announce("put the CAMSS AHB clock branches back (lvcam>=2)");
	for (i = CAM_NITEMS(cam_ahb); i-- > 0; ) {
		if (!cam_ahb_by_us[i]) {
			continue;
		}
		cbcr = cam_rd(mmcc, cam_ahb[i].off);
		cam_wr(mmcc, cam_ahb[i].off, cbcr & ~CAM_CBCR_EN);
		if ((cam_ahb_saved[i] & cam_ahb[i].hwcg) == 0) {
			(void)cam_poll(mmcc, cam_ahb[i].off, CAM_CBCR_CLK_OFF,
			    CAM_CBCR_CLK_OFF, 20);
		}
		cam_wr(mmcc, cam_ahb[i].off, cam_ahb_saved[i]);
		cam_ahb_by_us[i] = 0;
		printf("SWEET CAM: mmcc %s back to %08x\n", cam_ahb[i].name,
		    cam_rd(mmcc, cam_ahb[i].off));
	}
	cam_ahb_on = 0;
}

static void
cam_domain_power_down(void)
{
	uint32_t gdscr;

	if (!cam_domain_by_us) {
		return;
	}
	cam_announce("collapse camss_top again (lvcam>=2)");
	gdscr = cam_rd(mmcc, CAM_MMCC_CAMSS_TOP_GDSCR);
	cam_wr(mmcc, CAM_MMCC_CAMSS_TOP_GDSCR,
	    gdscr | CAM_GDSC_SW_COLLAPSE);
	(void)cam_poll(mmcc, CAM_MMCC_CAMSS_TOP_GDSCR, CAM_GDSC_PWR_ON, 0,
	    200);
	gdscr = cam_rd(mmcc, CAM_MMCC_CAMSS_TOP_GDSCR);
	printf("SWEET CAM: camss_top gdscr after %08x (%s)\n", gdscr,
	    (gdscr & CAM_GDSC_PWR_ON) ? "STILL ON" : "off");
	cam_domain_by_us = 0;
	cam_domain_on = 0;
}

/*
 * Only what camss_top and the AHB branches feed is read here: the CSI
 * clock muxes (the ispif's 0xca00020 and the CSIPHYs' 0xca00120-128) and
 * the CSIPHY register interfaces. CCI, CSID and VFE each need their own
 * clocks on top, and in SDM660 the CSID sits in the VFE's power domain
 * (mainline csid_set_power powers the VFE first), so their registers wait
 * for F1 and F2.
 */
static void
cam_muxes(void)
{
	uint32_t mux;
	unsigned i;

	cam_announce("read the CAMSS clock muxes (read only)");
	/* Each mux keeps a CSID index in bits 3:0 (camss-ispif.c,
	 * camss-csiphy.c). Only the registers the DTB declares are read. */
	mux = cam_rd(camss, CAM_CAMSS_CSI_CLK_MUX);
	printf("SWEET CAM: csi_pix_clk_mux %08x (csid %u)\n", mux,
	    mux & 0xfu);
	for (i = 0; i < 3; i++) {
		mux = cam_rd(camss, CAM_CAMSS_CSIPHY_CLK_MUX(i));
		printf("SWEET CAM: csiphy%u_clk_mux %08x (csid %u)\n", i, mux,
		    mux & 0xfu);
	}
}

static void
cam_csiphy(void)
{
	uint32_t ctrl5, ctrl6, status0;
	unsigned i;

	cam_announce("read the CSIPHY controls (read only)");
	for (i = 0; i < 3; i++) {
		ctrl5 = cam_rd(csiphy, i * CAM_CSIPHY_STRIDE + CAM_CSIPHY_CTRL5);
		ctrl6 = cam_rd(csiphy, i * CAM_CSIPHY_STRIDE + CAM_CSIPHY_CTRL6);
		status0 = cam_rd(csiphy, i * CAM_CSIPHY_STRIDE +
		    CAM_CSIPHY_STATUS0);
		printf("SWEET CAM: csiphy%u ctrl5 %08x (clk_en %u, lanes "
		    "%u%u%u%u) ctrl6 %08x (pwrdn_b %u) status0 %08x\n", i,
		    ctrl5, (ctrl5 >> 7) & 1u, ctrl5 & 1u, (ctrl5 >> 1) & 1u,
		    (ctrl5 >> 2) & 1u, (ctrl5 >> 3) & 1u, ctrl6, ctrl6 & 1u,
		    status0);
	}
}

static void
cam_gpios(void)
{
	static const uint32_t pins[] = { 32, 33, 35, 36, 37, 38, 39, 45, 47,
	    48, 50, 52 };
	static const char *const names[] = { "MCLK0", "MCLK1", "MCLK3",
	    "CCI_D0", "CCI_C0", "CCI_D1", "CCI_C1", "STBY1", "RESET1",
	    "RESET0", "VAF", "RESET3" };
	uint32_t ctl, io;
	unsigned i;

	cam_announce("read the camera TLMM pins (read only)");
	printf("SWEET CAM: tlmm south tile @%08x\n", CAM_TLMM_SOUTH_PA);
	for (i = 0; i < CAM_NITEMS(pins); i++) {
		ctl = cam_rd(tlmm, pins[i] * 0x1000u);
		io = cam_rd(tlmm, pins[i] * 0x1000u + 4u);
		printf("SWEET CAM: gpio%u %s ctl %08x io %08x (func %u, out "
		    "%u, drv %u, pull %u)\n", pins[i], names[i], ctl, io,
		    (ctl >> 2) & 0x7u, (ctl >> 9) & 1u, (ctl >> 6) & 0x7u,
		    ctl & 0x3u);
	}
}

static void
cam_smmu(void)
{
	uint32_t cbcr, scr0, idr0, idr1, s2cr0;

	cbcr = cam_rd(mmcc, CAM_MMCC_BIMC_SMMU_AHB_CBCR);
	if (cbcr & CAM_CBCR_CLK_OFF) {
		printf("SWEET CAM: mmss smmu: bimc_smmu_ahb is off (cbcr "
		    "%08x); SMMU reads skipped\n", cbcr);
		return;
	}
	cam_announce("read the MMSS SMMU identity (read only)");
	scr0 = cam_rd(smmu_mmss, CAM_SMMU_SCR0);
	idr0 = cam_rd(smmu_mmss, CAM_SMMU_IDR0);
	idr1 = cam_rd(smmu_mmss, CAM_SMMU_IDR1);
	s2cr0 = cam_rd(smmu_mmss, CAM_SMMU_S2CR0);
	/* sCR0 bit 0 CLIENTPD: 1 = the SMMU is not translating. IDR0: S1TS
	 * bit 30, S2TS 29, NTS 28, NUMSIDB 12:9, NUMSMRG 7:0; IDR1: NUMCB
	 * 7:0, NUMS2CB 23:16 (arm-smmu.h). */
	printf("SWEET CAM: mmss smmu scr0 %08x (clientpd %u) idr0 %08x "
	    "(s1ts %u, s2ts %u, nts %u, smr %u) idr1 %08x (numcb %u, "
	    "nums2cb %u) s2cr0 %08x\n", scr0, scr0 & 1u, idr0,
	    (idr0 >> 30) & 1u, (idr0 >> 29) & 1u, (idr0 >> 28) & 1u,
	    idr0 & 0xffu, idr1, idr1 & 0xffu, (idr1 >> 16) & 0xffu, s2cr0);
}

/*
 * 1034: RPM GLINK client for the MMSSNOC_AXI_CLK vote. The VFE's NoC AXI
 * clock is an RPM voter clock (rpmcc id 60, QCOM_SMD_RPM_MMAXI_CLK) and
 * nothing votes it in this port, so the VFE AXI write ends in bus_err
 * before reaching the SMMU. Transport: qcom,glink-rpm-native-xprt msgram
 * at 0x778000 (0x7000), TOC in the last 256 bytes, 8-byte aligned 32-bit
 * word FIFOs, edge interrupt written to 0x17911008 (mask 1). Protocol:
 * GLINK v1 intentless, channel "rpm_requests", RPM SMD V0 request (the
 * DTB rpm-smd node has no reg, so the stock driver uses V0).
 */
#define CAM_RPM_MSGRAM_PA       0x00778000u
#define CAM_RPM_MSGRAM_SIZE     0x00007000u
#define CAM_RPM_IRQREG_PA       0x17911000u
#define CAM_RPM_IRQREG_SIZE     0x00001000u
#define CAM_RPM_IRQREG_OFF      0x008u
#define CAM_RPM_TOC_ID          0x67727430u
#define CAM_RPM_TX_FIFO_ID      0x61703272u
#define CAM_RPM_RX_FIFO_ID      0x72326170u
#define CAM_RPM_TOC_SIZE        256u
#define CAM_RPM_MAX_TOC         20u
#define CAM_RPM_RES_MMAXI       0x69786d6du
#define CAM_RPM_KEY_RATE        0x007a484bu
#define CAM_RPM_RATE_KHZ        2147484u
#define CAM_RPM_LCID            1u
#define CAM_RPM_CHAN_LEN        13u       /* "rpm_requests" + NUL */

struct cam_rpm_state {
	vm_offset_t msgram, irqreg;
	uint32_t tx_off, tx_size, rx_off, rx_size;
	uint32_t remote_version, version_ack, open_acked, rcid;
	uint32_t next_riid, tx_msgs, rx_msgs;
};

static struct cam_rpm_state cam_rpm;

static uint32_t
cam_rpm_rd32(vm_offset_t base, uint32_t off)
{
	uint32_t v = *(volatile uint32_t *)(base + off);

	__asm__ volatile("dsb ld" ::: "memory");
	return v;
}

static void
cam_rpm_wr32(vm_offset_t base, uint32_t off, uint32_t val)
{
	*(volatile uint32_t *)(base + off) = val;
	__asm__ volatile("dsb sy" ::: "memory");
}

static uint32_t
cam_rpm_get32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	    ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void
cam_rpm_put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static uint32_t
cam_rpm_align8(uint32_t n)
{
	return (n + 7u) & ~7u;
}

static uint32_t
cam_rpm_dsc(vm_offset_t msgram, uint32_t desc_off, uint32_t which)
{
	return cam_rpm_rd32(msgram, desc_off + 4u * which);
}

static uint32_t
cam_rpm_rx_avail(void)
{
	uint32_t r, w;

	if (cam_rpm.msgram == 0) {
		return 0;
	}
	r = cam_rpm_dsc(cam_rpm.msgram, cam_rpm.rx_off, 0);
	w = cam_rpm_dsc(cam_rpm.msgram, cam_rpm.rx_off, 1);
	if (r >= cam_rpm.rx_size || w >= cam_rpm.rx_size) {
		return 0;
	}
	return w >= r ? w - r : cam_rpm.rx_size - r + w;
}

static uint32_t
cam_rpm_rx_peek32(uint32_t off)
{
	uint32_t r = cam_rpm_dsc(cam_rpm.msgram, cam_rpm.rx_off, 0);
	uint32_t pos = r + off;

	if (pos >= cam_rpm.rx_size) {
		pos -= cam_rpm.rx_size;
	}
	return cam_rpm_rd32(cam_rpm.msgram, cam_rpm.rx_off + 8u + pos);
}

static void
cam_rpm_rx_skip(uint32_t n)
{
	uint32_t r = cam_rpm_dsc(cam_rpm.msgram, cam_rpm.rx_off, 0);

	r += n;
	if (r >= cam_rpm.rx_size) {
		r -= cam_rpm.rx_size;
	}
	cam_rpm_wr32(cam_rpm.msgram, cam_rpm.rx_off, r);
}

static int
cam_rpm_tx(const uint8_t *pkt, uint32_t n)
{
	uint32_t head, tail, avail, i;
	int tries;

	if (cam_rpm.msgram == 0 || n == 0 || (n & 7u) != 0 ||
	    n > cam_rpm.tx_size) {
		return 0;
	}
	for (tries = 0; tries < 500; tries++) {
		head = cam_rpm_dsc(cam_rpm.msgram, cam_rpm.tx_off, 1);
		tail = cam_rpm_dsc(cam_rpm.msgram, cam_rpm.tx_off, 0);
		if (head >= cam_rpm.tx_size || tail >= cam_rpm.tx_size) {
			printf("SWEET CAM: rpm: tx desc %x/%x out of range "
			    "(size %x)\n", head, tail, cam_rpm.tx_size);
			return 0;
		}
		avail = tail <= head ? cam_rpm.tx_size - head + tail :
		    tail - head;
		if (avail >= n + 16u) {
			break;
		}
		cam_wait(1);
	}
	if (tries == 500) {
		printf("SWEET CAM: rpm: tx fifo full head %x tail %x\n",
		    head, tail);
		return 0;
	}
	for (i = 0; i < n; i += 4u) {
		uint32_t pos = head + i;
		if (pos >= cam_rpm.tx_size) {
			pos -= cam_rpm.tx_size;
		}
		cam_rpm_wr32(cam_rpm.msgram, cam_rpm.tx_off + 8u + pos,
		    cam_rpm_get32(pkt + i));
	}
	head += n;
	if (head >= cam_rpm.tx_size) {
		head -= cam_rpm.tx_size;
	}
	cam_rpm_wr32(cam_rpm.msgram, cam_rpm.tx_off + 4u, head);
	cam_rpm_wr32(cam_rpm.irqreg, CAM_RPM_IRQREG_OFF, 1u);
	cam_rpm.tx_msgs++;
	return 1;
}

static int
cam_rpm_send(uint16_t cmd, uint16_t p1, uint32_t p2, const uint8_t *data,
    uint32_t dlen)
{
	uint8_t buf[128];
	uint32_t total, i;

	total = cam_rpm_align8(8u + dlen);
	if (total > sizeof(buf)) {
		return 0;
	}
	for (i = 0; i < total; i++) {
		buf[i] = 0;
	}
	cam_rpm_put32(buf, (uint32_t)cmd | ((uint32_t)p1 << 16));
	cam_rpm_put32(buf + 4, p2);
	for (i = 0; i < dlen; i++) {
		buf[8u + i] = data[i];
	}
	return cam_rpm_tx(buf, total);
}

static void
cam_rpm_poll(void)
{
	struct cam_rpm_state *r = &cam_rpm;
	uint32_t avail, w0, w1, cmd, p1, p2, total, i, j;
	uint8_t name[32];

	if (r->msgram == 0) {
		return;
	}
	for (i = 0; i < 64u; i++) {
		avail = cam_rpm_rx_avail();
		if (avail < 8u) {
			return;
		}
		w0 = cam_rpm_rx_peek32(0);
		w1 = cam_rpm_rx_peek32(4);
		cmd = w0 & 0xffffu;
		p1 = w0 >> 16;
		p2 = w1;
		switch (cmd) {
		case 0: /* VERSION */
			printf("SWEET CAM: rpm: glink VERSION %u feat %x\n",
			    p1, p2);
			r->remote_version = 1;
			(void)cam_rpm_send(1, 1, p2 & 4u, NULL, 0);
			cam_rpm_rx_skip(8);
			break;
		case 1: /* VERSION_ACK */
			printf("SWEET CAM: rpm: glink VERSION_ACK %u feat %x\n",
			    p1, p2);
			r->version_ack = 1;
			cam_rpm_rx_skip(8);
			break;
		case 4: /* OPEN_ACK */
			printf("SWEET CAM: rpm: glink OPEN_ACK rcid %u\n", p1);
			r->rcid = p1;
			r->open_acked = 1;
			cam_rpm_rx_skip(8);
			break;
		case 2: /* OPEN */
			total = cam_rpm_align8(8u + p2);
			if (avail < total || total > r->rx_size) {
				return;
			}
			for (j = 0; j < 8u && 8u + 4u * j < total; j++) {
				cam_rpm_put32(name + 4u * j,
				    cam_rpm_rx_peek32(8u + 4u * j));
			}
			name[31u] = 0;
			printf("SWEET CAM: rpm: glink OPEN lcid %u len %u "
			    "name %s\n", p1, p2, name);
			(void)cam_rpm_send(4, (uint16_t)p1, 0, NULL, 0);
			cam_rpm_rx_skip(total);
			break;
		case 9: /* TX_DATA */
		case 12: /* TX_DATA_CONT */
			if (avail < 16u) {
				return;
			}
			w0 = cam_rpm_rx_peek32(8);
			w1 = cam_rpm_rx_peek32(12);
			total = 16u + cam_rpm_align8(w0);
			if (total > r->rx_size) {
				printf("SWEET CAM: rpm: rx data size %x too "
				    "big\n", w0);
				return;
			}
			if (avail < total) {
				return;
			}
			printf("SWEET CAM: rpm: glink TX_DATA lcid %u riid %u "
			    "size %u left %u", p1, p2, w0, w1);
			if (w0 >= 16u) {
				printf(" data %08x %08x %08x %08x",
				    cam_rpm_rx_peek32(16),
				    cam_rpm_rx_peek32(20),
				    cam_rpm_rx_peek32(24),
				    cam_rpm_rx_peek32(28));
			}
			printf("\n");
			r->rx_msgs++;
			cam_rpm_rx_skip(total);
			break;
		case 5: /* RX_INTENT */
			total = 8u + 8u * p2;
			if (avail < total || total > r->rx_size) {
				return;
			}
			printf("SWEET CAM: rpm: glink RX_INTENT lcid %u n %u\n",
			    p1, p2);
			cam_rpm_rx_skip(total);
			break;
		case 3: case 6: case 7: case 8: case 11: case 13:
		case 14: case 15:
			printf("SWEET CAM: rpm: glink cmd %u p1 %u p2 %x\n",
			    cmd, p1, p2);
			cam_rpm_rx_skip(8);
			break;
		default:
			printf("SWEET CAM: rpm: glink unknown cmd %u p1 %u "
			    "p2 %x\n", cmd, p1, p2);
			cam_rpm_rx_skip(8);
			break;
		}
	}
}

static void
cam_rpm_build_req(uint8_t *p, uint32_t msg_id, uint32_t set)
{
	cam_rpm_put32(p + 0, 0x00716572u);      /* service_type "req\0" */
	cam_rpm_put32(p + 4, 32u);              /* request_len 20 + 12 */
	cam_rpm_put32(p + 8, msg_id);
	cam_rpm_put32(p + 12, set);             /* 0 active, 1 sleep */
	cam_rpm_put32(p + 16, CAM_RPM_RES_MMAXI);
	cam_rpm_put32(p + 20, 0u);
	cam_rpm_put32(p + 24, 12u);             /* data_len: one KVP */
	cam_rpm_put32(p + 28, CAM_RPM_KEY_RATE);
	cam_rpm_put32(p + 32, 4u);
	cam_rpm_put32(p + 36, CAM_RPM_RATE_KHZ);
}

static void
cam_rpm_vote_mmaxi(void)
{
	static const char chan[CAM_RPM_CHAN_LEN] = "rpm_requests";
	struct cam_rpm_state *r = &cam_rpm;
	uint32_t toc[CAM_RPM_TOC_SIZE / 4u];
	uint32_t i, n, id, off, size;
	uint8_t data[CAM_RPM_CHAN_LEN];
	uint8_t payload[48];
	uint8_t pkt[40];

	printf("SWEET CAM: rpm: asking RPM for the MMSSNOC_AXI_CLK vote\n");
	r->msgram = ml_io_map(CAM_RPM_MSGRAM_PA, CAM_RPM_MSGRAM_SIZE);
	r->irqreg = ml_io_map(CAM_RPM_IRQREG_PA, CAM_RPM_IRQREG_SIZE);
	if (r->msgram == 0 || r->irqreg == 0) {
		printf("SWEET CAM: rpm: map failed (msgram %#lx irqreg %#lx)\n",
		    (unsigned long)r->msgram, (unsigned long)r->irqreg);
		return;
	}
	for (i = 0; i < CAM_RPM_TOC_SIZE / 4u; i++) {
		toc[i] = cam_rpm_rd32(r->msgram,
		    CAM_RPM_MSGRAM_SIZE - CAM_RPM_TOC_SIZE + 4u * i);
	}
	printf("SWEET CAM: rpm: toc id %08x entries %u\n", toc[0], toc[1]);
	if (toc[0] != CAM_RPM_TOC_ID || toc[1] == 0 ||
	    toc[1] > CAM_RPM_MAX_TOC) {
		printf("SWEET CAM: rpm: invalid TOC\n");
		return;
	}
	n = toc[1];
	for (i = 0; i < n; i++) {
		id = toc[2u + 3u * i];
		off = toc[3u + 3u * i];
		size = toc[4u + 3u * i];
		printf("SWEET CAM: rpm: toc[%u] id %08x off %x size %x\n",
		    i, id, off, size);
		if (id == CAM_RPM_TX_FIFO_ID) {
			r->tx_off = off;
			r->tx_size = size;
		} else if (id == CAM_RPM_RX_FIFO_ID) {
			r->rx_off = off;
			r->rx_size = size;
		}
	}
	if (r->tx_size == 0 || r->rx_size == 0 ||
	    r->tx_off + 8u + r->tx_size > CAM_RPM_MSGRAM_SIZE ||
	    r->rx_off + 8u + r->rx_size > CAM_RPM_MSGRAM_SIZE) {
		printf("SWEET CAM: rpm: bad FIFOs (tx %x/%x rx %x/%x)\n",
		    r->tx_off, r->tx_size, r->rx_off, r->rx_size);
		return;
	}
	printf("SWEET CAM: rpm: fifo tx %x/%x rx %x/%x; desc tx %08x/%08x "
	    "rx %08x/%08x\n", r->tx_off, r->tx_size, r->rx_off, r->rx_size,
	    cam_rpm_dsc(r->msgram, r->tx_off, 0),
	    cam_rpm_dsc(r->msgram, r->tx_off, 1),
	    cam_rpm_dsc(r->msgram, r->rx_off, 0),
	    cam_rpm_dsc(r->msgram, r->rx_off, 1));
	/* Same reset the stock glink_rpm_native probe does: local write
	 * index of tx and local read index of rx go to 0. */
	cam_rpm_wr32(r->msgram, r->tx_off + 4u, 0u);
	cam_rpm_wr32(r->msgram, r->rx_off, 0u);

	if (!cam_rpm_send(0, 1, 4, NULL, 0)) {  /* VERSION 1, feat 4 */
		printf("SWEET CAM: rpm: VERSION tx failed\n");
		return;
	}
	for (i = 0; i < 200u; i++) {
		cam_rpm_poll();
		if (r->remote_version && r->version_ack) {
			break;
		}
		cam_wait(1);
	}
	cam_rpm_poll();
	printf("SWEET CAM: rpm: version remote %u ack %u\n",
	    r->remote_version, r->version_ack);

	for (i = 0; i < CAM_RPM_CHAN_LEN; i++) {
		data[i] = (uint8_t)chan[i];
	}
	if (!cam_rpm_send(2, CAM_RPM_LCID, CAM_RPM_CHAN_LEN, data,
	    CAM_RPM_CHAN_LEN)) {
		printf("SWEET CAM: rpm: OPEN tx failed\n");
		return;
	}
	for (i = 0; i < 200u; i++) {
		cam_rpm_poll();
		if (r->open_acked) {
			break;
		}
		cam_wait(1);
	}
	printf("SWEET CAM: rpm: open %u (rcid %u after %u ms)\n",
	    r->open_acked, r->rcid, i);
	if (!r->open_acked) {
		return;
	}

	for (n = 0; n < 2u; n++) {
		cam_rpm_build_req(pkt, 0x1034u + n, n);
		cam_rpm_put32(payload, 40u);    /* frag_size */
		cam_rpm_put32(payload + 4, 0u); /* size_left */
		for (i = 0; i < 40u; i++) {
			payload[8u + i] = pkt[i];
		}
		r->next_riid++;
		printf("SWEET CAM: rpm: tx MMAXI set %u msg %x\n",
		    n, 0x1034u + n);
		if (!cam_rpm_send(9, CAM_RPM_LCID, r->next_riid, payload,
		    48u)) {
			printf("SWEET CAM: rpm: vote tx failed\n");
			break;
		}
		for (i = 0; i < 150u; i++) {
			uint32_t before = r->rx_msgs;

			cam_rpm_poll();
			if (r->rx_msgs != before) {
				break;
			}
			cam_wait(1);
		}
		printf("SWEET CAM: rpm: vote set %u done (rx %u)\n", n,
		    r->rx_msgs);
	}
	printf("SWEET CAM: rpm: done tx %u rx %u\n", r->tx_msgs,
	    r->rx_msgs);
}

/* 1030: 1029 showed this MMSS SMMU refuses S2CR TYPE=BYPASS (writing
 * 1<<16 reads back 2<<16 = FAULT, as the GPU's kgsl SMMU did), so translate
 * instead: pick a context bank whose SCTLR is 0, give it a stage 1 AArch64
 * table mapping the first 6 GB 1:1 (1 GB blocks, normal write-back), enable
 * it, and point the VFE stream IDs 0xc00..0xc03 at it (SMR VALID|sid, S2CR =
 * cbndx, TYPE=TRANS). Layout per the stock arm-smmu: GR1 at +0x1000, CBs at
 * +0x20000, stride 0x1000. */
static uint32_t cam_smmu_cb;

/* 1037: the QCOM MMSS SMMU attach-impl-defs table from the DTB
 * (/soc/arm,smmu-mmss@cd00000). Stock arm-smmu writes these under the
 * SMMU local halt on the first domain attach
 * (arm_smmu_impl_def_programming); they configure the TBU/NoC side of
 * the SMMU, and nothing in this port had written them yet (the only
 * impl-def1 register touched was 0x6000, and 0x2378 is its reset
 * value). */
static const uint32_t cam_smmu_impl_defs_tbl[][2] = {
	{ 0x6000u, 0x2378u }, { 0x6060u, 0x1055u }, { 0x678cu, 0x28u },
	{ 0x6794u, 0xe0u }, { 0x6800u, 0x6u }, { 0x6900u, 0x3ffu },
	{ 0x6924u, 0x204u }, { 0x6928u, 0x11002u }, { 0x6930u, 0x800u },
	{ 0x6960u, 0xffffffffu }, { 0x6964u, 0xffffffffu },
	{ 0x6968u, 0xffffffffu }, { 0x696cu, 0xffffffffu },
	{ 0x6b48u, 0x330330u }, { 0x6b4cu, 0x81u }, { 0x6b50u, 0x3333u },
	{ 0x6b54u, 0x3333u }, { 0x6b64u, 0x1a5555u },
	{ 0x6b68u, 0xbaaa892au }, { 0x6b70u, 0x10100202u },
	{ 0x6b74u, 0x10100202u }, { 0x6b78u, 0x10100000u },
	{ 0x6b80u, 0x20042004u }, { 0x6b84u, 0x20042004u },
};

static void
cam_smmu_impl_defs(void)
{
	static const uint16_t probe[] = {
		0x6060u, 0x678cu, 0x6794u, 0x6800u, 0x6900u, 0x6924u,
		0x6928u, 0x6930u, 0x6b48u, 0x6b4cu, 0x6b50u, 0x6b54u,
		0x6b64u, 0x6b68u, 0x6b70u, 0x6b74u, 0x6b78u, 0x6b80u,
		0x6b84u,
	};
	uint32_t def1, v;
	unsigned i;

	printf("SWEET CAM: smmu: impl-defs before:");
	for (i = 0; i < CAM_NITEMS(probe); i++) {
		printf(" %x=%08x", probe[i], cam_rd(smmu_mmss, probe[i]));
	}
	printf("\n");
	/* arm_smmu_halt(): micro_mmu_ctrl bit2 = local halt request,
	 * bit3 = idle. */
	def1 = cam_rd(smmu_mmss, 0x6000u);
	cam_wr(smmu_mmss, 0x6000u, def1 | (1u << 2));
	for (i = 0; i < 1000u; i++) {
		if (cam_rd(smmu_mmss, 0x6000u) & (1u << 3)) {
			break;
		}
		cam_wait(1);
	}
	printf("SWEET CAM: smmu: impl halt def1 %08x idle after %u ms\n",
	    cam_rd(smmu_mmss, 0x6000u), i);
	for (i = 0; i < CAM_NITEMS(cam_smmu_impl_defs_tbl); i++) {
		cam_wr(smmu_mmss, cam_smmu_impl_defs_tbl[i][0],
		    cam_smmu_impl_defs_tbl[i][1]);
	}
	v = cam_rd(smmu_mmss, 0x6000u);
	cam_wr(smmu_mmss, 0x6000u, v & ~(1u << 2));
	printf("SWEET CAM: smmu: impl-defs after:");
	for (i = 0; i < CAM_NITEMS(probe); i++) {
		printf(" %x=%08x", probe[i], cam_rd(smmu_mmss, probe[i]));
	}
	printf(" def1 %08x\n", cam_rd(smmu_mmss, 0x6000u));
}

static void
cam_smmu_vfe_translate(void)
{
	/* 1146: only map VFE stream IDs 0xc00..0xc03. 0x000 hits SMR0
	 * (80000000/00000000), which is the bootloader's MDP/display stream;
	 * hijacking it or halting the shared MMSS SMMU via 0x6000 bit 2
	 * kills display scanout (leaving only ~2 top rows beside the notch). */
	static const uint32_t sids[] = { 0xc00u, 0xc01u, 0xc02u, 0xc03u };
	uint32_t idr0, idr1, idr2, nsmr, ncb, gfsr, g0, g1, g2, smr;
	uint32_t mask, id, sctl[24], scr0, smr0, s2cr0;
	vm_offset_t ptva = 0, cb;
	uint64_t ptpa = 0;
	ppnum_t pn;
	unsigned i, n, slot, c;
	int found, mdp_live;

	if (cam_smmu_cb != 0) {
		return;
	}
	smr0 = cam_rd(smmu_mmss, CAM_SMMU_SMR(0));
	s2cr0 = cam_rd(smmu_mmss, CAM_SMMU_S2CR(0));
	mdp_live = ((smr0 & 0x80000000u) != 0 && s2cr0 == 0u);
	if (!mdp_live) {
		/* 1037: stock order: device reset state, then the attach-impl-defs,
		 * then the context bank. */
		cam_smmu_impl_defs();
	} else {
		printf("SWEET CAM: smmu: smr0 %08x/%08x active (MDP live), "
		    "skipping impl-defs/halt\n", smr0, s2cr0);
	}
	scr0 = cam_rd(smmu_mmss, CAM_SMMU_SCR0);
	printf("SWEET CAM: smmu: scr0 %08x (clientpd %u usfcfg %u)\n",
	    scr0, scr0 & 1u, (scr0 >> 10) & 1u);
	if (!mdp_live && (scr0 & 0x36u) != 0x36u) {
		cam_wr(smmu_mmss, CAM_SMMU_SCR0, scr0 | 0x36u);
		printf("SWEET CAM: smmu: scr0 after %08x (fault report bits)\n",
		    cam_rd(smmu_mmss, CAM_SMMU_SCR0));
	}
	idr0 = cam_rd(smmu_mmss, CAM_SMMU_IDR0);
	idr1 = cam_rd(smmu_mmss, CAM_SMMU_IDR1);
	idr2 = cam_rd(smmu_mmss, CAM_SMMU_IDR2);
	printf("SWEET CAM: smmu: idr2 %08x (ias %u oas %u ubs %u)\n",
	    idr2, idr2 & 0xfu, (idr2 >> 4) & 0xfu, (idr2 >> 8) & 0xfu);
	nsmr = idr0 & 0xffu;
	ncb = idr1 & 0xffu;
	if (ncb > CAM_NITEMS(sctl)) {
		ncb = CAM_NITEMS(sctl);
	}
	gfsr = cam_rd(smmu_mmss, CAM_SMMU_SGFSR);
	g0 = cam_rd(smmu_mmss, CAM_SMMU_SGFSYNR0);
	g1 = cam_rd(smmu_mmss, CAM_SMMU_SGFSYNR1);
	g2 = cam_rd(smmu_mmss, CAM_SMMU_SGFSYNR2);
	printf("SWEET CAM: smmu: nsmr %u ncb %u smr0 %08x s2cr0 %08x gfsr "
	    "%08x gfsynr %08x %08x %08x\n", nsmr, ncb,
	    cam_rd(smmu_mmss, CAM_SMMU_SMR(0)),
	    cam_rd(smmu_mmss, CAM_SMMU_S2CR(0)), gfsr, g0, g1, g2);
	if (gfsr != 0) {
		cam_wr(smmu_mmss, CAM_SMMU_SGFSR, gfsr);
	}
	/* 1033: list the stream-mapping entries the bootloader left. */
	printf("SWEET CAM: smmu: valid smrs:");
	for (n = 0; n < nsmr; n++) {
		smr = cam_rd(smmu_mmss, CAM_SMMU_SMR(n));
		if (smr & 0x80000000u) {
			printf(" %u:%08x/%08x", n, smr,
			    cam_rd(smmu_mmss, CAM_SMMU_S2CR(n)));
		}
	}
	printf("\n");
	slot = ncb;
	for (c = 0; c < ncb; c++) {
		sctl[c] = cam_rd(smmu_mmss, CAM_SMMU_CB_BASE +
		    CAM_SMMU_CB_STRIDE * c + CAM_SMMU_CB_SCTLR);
		if (sctl[c] == 0 && c != 0 && slot == ncb) {
			slot = c;
		}
	}
	printf("SWEET CAM: smmu: cb sctlr");
	for (c = 0; c < ncb; c++) {
		printf(" %x:%08x", c, sctl[c]);
	}
	printf("\n");
	if (slot == ncb) {
		printf("SWEET CAM: smmu: no free context bank\n");
		return;
	}
	cam_smmu_cb = slot;
	if (kmem_alloc_contig(kernel_map, &ptva, 0x1000u, PAGE_MASK, 0, 0,
	    KMA_DATA | KMA_ZERO | KMA_PERMANENT, VM_KERN_MEMORY_IOKIT) !=
	    KERN_SUCCESS) {
		printf("SWEET CAM: smmu: no page for the table\n");
		return;
	}
	pn = pmap_find_phys(kernel_pmap, (addr64_t)ptva);
	if (pn == 0) {
		printf("SWEET CAM: smmu: no phys for the table\n");
		return;
	}
	ptpa = ptoa_64(pn);
	for (i = 0; i < 6u; i++) {
		/* 1036: stock io-pgtable-arm S1 block descriptor: nG |
		 * AF | SH_OS | AP_RW | AttrIndx 1 (WB) | block. */
		((volatile uint64_t *)ptva)[i] = ((uint64_t)i << 30) |
		    (1ull << 11) | (1ull << 10) | (2ull << 8) |
		    (1ull << 6) | (1ull << 2) | 1ull;
	}
	flush_dcache64((addr64_t)ptva, 0x1000u, 0);
	printf("SWEET CAM: smmu: cb%u table pa %#llx e0 %016llx e2 %016llx\n",
	    slot, (unsigned long long)ptpa,
	    (unsigned long long)((volatile uint64_t *)ptva)[0],
	    (unsigned long long)((volatile uint64_t *)ptva)[2]);
	cb = smmu_mmss + CAM_SMMU_CB_BASE + CAM_SMMU_CB_STRIDE * slot;
	cam_wr(smmu_mmss, CAM_SMMU_CBA2R(slot), 0x1u);
	/* 1034: stock arm-smmu sets QCOM ACTLR ISH|OSH|NSH and VMID =
	 * cbndx + 2 on a stage-1 context bank. */
	cam_wr(smmu_mmss, CAM_SMMU_CBAR(slot),
	    (1u << 16) | (0xfu << 12) | (3u << 8) |
	    ((slot + 2u) & 0xffu));
	cam_wr(cb, CAM_SMMU_CB_ACTLR, 0x70000000u);
	/* 1036: stock S1 context (io-pgtable-arm + arm-smmu):
	 * TTBCR2 = SEP 7 (bits 17:15) | PASIZE (IDR2.IAS);
	 * TTBCR = EPD1 | SH_OS | WBWA | T0SZ 25;
	 * MAIR0 = NC 0x44 @0, WB 0xff @1, DEV 0x04 @2;
	 * TTBR0 = table pa | ASID (cbndx + 1) << 48;
	 * SCTLR = M | TRE | AFE | CFIE | CFRE | S1_ASIDPNE (0x1067). */
	cam_wr(cb, CAM_SMMU_CB_TCR2, (7u << 15) | (idr2 & 0xfu));
	cam_wr(cb, CAM_SMMU_CB_TCR, 0x00802519u);
	cam_wr(cb, CAM_SMMU_CB_MAIR0, 0x0004ff44u);
	cam_wr(cb, CAM_SMMU_CB_TTBR0, (uint32_t)ptpa);
	cam_wr(cb, CAM_SMMU_CB_TTBR0 + 4u,
	    (uint32_t)(((uint64_t)ptpa) >> 32) |
	    (((slot + 1u) & 0xffu) << 16));
	cam_wr(cb, CAM_SMMU_CB_FSR, 0xffffffffu);
	cam_wr(cb, CAM_SMMU_CB_TLBIALL, 0x0u);
	cam_wr(cb, CAM_SMMU_CB_TLBSYNC, 0x0u);
	for (i = 0; i < 1000u && (cam_rd(cb, CAM_SMMU_CB_TLBSTATUS) &
	    1u) != 0; i++) {
		cam_wait(1);
	}
	cam_wr(cb, CAM_SMMU_CB_SCTLR, 0x1067u);
	printf("SWEET CAM: smmu: cb%u cbar %08x cba2r %08x actlr %08x tcr %08x tcr2 "
	    "%08x ttbr0 %08x%08x mair0 %08x sctlr %08x fsr %08x\n", slot,
	    cam_rd(smmu_mmss, CAM_SMMU_CBAR(slot)),
	    cam_rd(smmu_mmss, CAM_SMMU_CBA2R(slot)),
	    cam_rd(cb, CAM_SMMU_CB_ACTLR),
	    cam_rd(cb, CAM_SMMU_CB_TCR), cam_rd(cb, CAM_SMMU_CB_TCR2),
	    cam_rd(cb, CAM_SMMU_CB_TTBR0 + 4u), cam_rd(cb, CAM_SMMU_CB_TTBR0),
	    cam_rd(cb, CAM_SMMU_CB_MAIR0), cam_rd(cb, CAM_SMMU_CB_SCTLR),
	    cam_rd(cb, CAM_SMMU_CB_FSR));
	/* 1036: ATOS under the SMMU local halt (arm_smmu_verify_fault:
	 * IMPL_DEF1 micro_mmu_ctrl at +0x6000, halt req bit2, idle bit3).
	 * 1146: skip when MDP/display is live so we never halt scanout. */
	if (!mdp_live) {
		uint32_t atsr = 0, parlo, parhi, def1, def1b;

		def1 = cam_rd(smmu_mmss, 0x6000u);
		cam_wr(smmu_mmss, 0x6000u, def1 | (1u << 2));
		for (i = 0; i < 1000u; i++) {
			def1b = cam_rd(smmu_mmss, 0x6000u);
			if (def1b & (1u << 3)) {
				break;
			}
			cam_wait(1);
		}
		printf("SWEET CAM: smmu: impl_def1 %08x -> %08x (idle %u "
		    "after %u ms)\n", def1, def1b, (def1b >> 3) & 1u, i);
		cam_wr(cb, CAM_SMMU_CB_FSR, 0xffffffffu);
		*(volatile uint64_t *)(cb + 0x800u) = 0x80000000ull;
		__asm__ volatile("dsb sy" ::: "memory");
		for (i = 0; i < 300u; i++) {
			atsr = cam_rd(cb, 0x8f0u);
			if ((atsr & 1u) == 0) {
				break;
			}
			cam_wait(1);
		}
		parlo = cam_rd(cb, 0x50u);
		parhi = cam_rd(cb, 0x54u);
		cam_wr(smmu_mmss, 0x6000u, def1 & ~(1u << 2));
		printf("SWEET CAM: smmu: cb%u atos 80000000 -> %08x%08x "
		    "atsr %08x fault %u\n", slot, parhi, parlo, atsr,
		    parlo & 1u);
	}
	for (i = 0; i < CAM_NITEMS(sids); i++) {
		id = sids[i];
		found = 0;
		for (n = 0; n < nsmr; n++) {
			smr = cam_rd(smmu_mmss, CAM_SMMU_SMR(n));
			if ((smr & 0x80000000u) == 0) {
				continue;
			}
			mask = (smr >> 16) & 0x7fffu;
			if ((((smr & 0x7fffu) ^ id) & ~mask) != 0) {
				continue;
			}
			if (n == 0 && mdp_live) {
				printf("SWEET CAM: smmu: sid %04x skip smr0 "
				    "(MDP live)\n", id);
				continue;
			}
			cam_wr(smmu_mmss, CAM_SMMU_S2CR(n), slot);
			printf("SWEET CAM: smmu: sid %04x smr%u s2cr %08x\n",
			    id, n, cam_rd(smmu_mmss, CAM_SMMU_S2CR(n)));
			found = 1;
			break;
		}
		if (found) {
			continue;
		}
		for (n = 0; n < nsmr; n++) {
			if ((cam_rd(smmu_mmss, CAM_SMMU_SMR(n)) &
			    0x80000000u) == 0) {
				break;
			}
		}
		if (n == nsmr) {
			printf("SWEET CAM: smmu: sid %04x no free smr\n", id);
			continue;
		}
		cam_wr(smmu_mmss, CAM_SMMU_S2CR(n), slot);
		cam_wr(smmu_mmss, CAM_SMMU_SMR(n), 0x80000000u | id);
		printf("SWEET CAM: smmu: sid %04x -> smr%u %08x s2cr %08x\n",
		    id, n, cam_rd(smmu_mmss, CAM_SMMU_SMR(n)),
		    cam_rd(smmu_mmss, CAM_SMMU_S2CR(n)));
	}
}

/*
 * ---------------------------------------------------------------------------
 * F1 (lvcam=3): the camera@0 rails, its reset and the sensor bus.
 *
 * The rails are not LDOs written through SPMI: in the DTB cam_vana is a fixed
 * 2.8 V regulator switched by TLMM gpio46, cam_vdig is a fixed 1.35 V
 * regulator switched by the PM660L's own GPIO3 (SPMI SID 2, pad 0xc2; the
 * consumer cell is 3, and qpnp-pin numbers pads from 1), and cam_vio is
 * pm660_l11, an RPM-controlled LDO the bootloader already votes (it is shared
 * with other peripherals). The sensor's reset is TLMM gpio48, active low; the
 * DTB's power sequence is reset low, VANA, VDIG, VIO, MCLK, reset high.
 *
 * The sensor bus is driven by hand on the CCI's pins, the way the hakios port
 * does it: gpio36 (SDA) and gpio37 (SCL) of CCI master 0 are taken as plain
 * GPIOs, open drain emulated with the internal pull-up (high = input with
 * pull-up, low = output 0; 5 us per half bit, 100 kHz), clock stretching
 * honoured, and the pins given back exactly as they were found. A bus held
 * down by a sensor that stopped mid-byte is unwedged with nine clocks, as
 * Linux's bit-banged master does. This reads the chip IDs of whatever answers
 * without programming the CCI block.
 *
 * The SPMI protocol (arbiter v2/v3, APID map at core+0x800, observer channels
 * for reads, RW channels for writes, APPS-owned APIDs only) is the one the
 * audio driver verified on this phone; it lives here so the camera probe does
 * not touch that shared file.
 */
#define CAM_SPMI_CORE_PA        0x0800f000u
#define CAM_SPMI_CHNLS_PA       0x08400000u      /* RW channels */
#define CAM_SPMI_OBS_PA         0x09400000u      /* observer (read) channels */
#define CAM_SPMI_CFG_PA         0x0800a000u
#define CAM_SPMI_APID_MAP       0x800u
#define CAM_SPMI_STRIDE         0x8000u
#define CAM_SPMI_NO_APID        0xffffu

/* 1013: never call ml_io_unmap() here. In this port it panics in
 * pmap_remove_options() ("invalid address range") on a mapping that came
 * from ml_io_map(), and no other driver unmaps. The probe runs once per
 * boot, so its few page mappings stay for the life of the system. */

/* PM660L (SID 2) camera@0 VDIG pad, and the qpnp-pin register offsets
 * pinctrl-spmi-gpio.c uses (there is no 0x08 STATUS on this peripheral). */
#define CAM_PM660L_SID          2u
#define CAM_PM660L_DVDD0        0x00c2u          /* pad 3 -> 0xc000 + 2*0x100 */
#define CAM_PMIC_GPIO_TYPE      0x04u
#define CAM_PMIC_GPIO_TYPE_GPIO 0x10u
#define CAM_PMIC_GPIO_TYPE_GPIO_PM660L 0x01u     /* read back on this PM660L */
#define CAM_PMIC_GPIO_SUBTYPE   0x05u
#define CAM_PMIC_GPIO_RT_STS    0x10u            /* bit0: digital input level */
#define CAM_PMIC_GPIO_MODE      0x40u            /* bit0 out, 3:1 fun, 6:4 dir */
#define CAM_PMIC_GPIO_VIN       0x41u
#define CAM_PMIC_GPIO_OUT_SRC   0x44u            /* LV/MV: invert bit7 + source */
#define CAM_PMIC_GPIO_EN        0x46u            /* bit7 master enable */
#define CAM_PMIC_GPIO_EN_BIT    0x80u
#define CAM_PMIC_GPIO_OUT_HIGH  0x11u            /* classic: dir out | value */
/* Subtypes 0x10..0x15 are the LV/MV pads: MODE_CTL only takes the mode
 * (1 = digital output) and the output value goes in DIG_OUT_SOURCE_CTL. */
#define CAM_PMIC_GPIO_SUBTYPE_LV 0x10u
#define CAM_PMIC_GPIO_SUBTYPE_MV 0x11u
#define CAM_PMIC_GPIO_SUBTYPE_LV_VIN2 0x12u
#define CAM_PMIC_GPIO_SUBTYPE_MV_VIN3 0x13u
#define CAM_PMIC_GPIO_SUBTYPE_LV_VIN2_CLK 0x14u
#define CAM_PMIC_GPIO_SUBTYPE_MV_VIN3_CLK 0x15u
#define CAM_PMIC_GPIO_LV_MV_OUT_HIGH 0x80u      /* out value in bit7 */

/* TLMM bit layout of an sdm660 pad (see the top of the file). */
#define CAM_TLMM_OE             (1u << 9)
#define CAM_TLMM_PULL_UP        0x3u
#define CAM_TLMM_OUT_HIGH       0x2u             /* IO bit 1 = output value */

#define CAM_GPIO_RESET0         48u              /* camera@0 reset, low active */
#define CAM_GPIO_AVDD0          46u              /* camera@0 cam_vana, high */
static unsigned cam_cci_sda = 36u;       /* CCI master 0=36, 1=38 */
static unsigned cam_cci_scl = 37u;       /* CCI master 0=37, 1=39 */


struct cam_pad {
	uint8_t type, subtype, rtsts, mode, vin, out_src, en;
};

/* LV/MV pads (the PM660L camera pads are 0x10/0x11) use a different
 * MODE_CTL layout: bits 1:0 are the mode and the output value lives in
 * DIG_OUT_SOURCE_CTL bit 7 (mainline pmic_gpio_set_mux). */
static int
cam_pad_is_lv_mv(const struct cam_pad *pad)
{
	return pad->subtype >= CAM_PMIC_GPIO_SUBTYPE_LV &&
	    pad->subtype <= CAM_PMIC_GPIO_SUBTYPE_MV_VIN3_CLK;
}

/* 0801, sweet_keys.c: shared spin lock for the SPMI arbiter */
extern void sweet_spmi_bus_lock(void);
extern void sweet_spmi_bus_unlock(void);

static vm_offset_t spmi_core;
static int spmi_ready;
static uint32_t cam_avdd_cfg, cam_avdd_io, cam_rst_cfg, cam_rst_io;
static uint32_t cam_sda_cfg, cam_sda_io, cam_scl_cfg, cam_scl_io;
static struct cam_pad cam_dvdd;
static int cam_dvdd_saved;
static int cam_rails_on;
static int cam_no_pmic;

/* A short busy wait: the bit-banged bus needs microseconds, cam_wait() has
 * the thread sleep for whole milliseconds. */
static void
cam_spin_us(uint32_t us)
{
	uint64_t until;

	nanoseconds_to_absolutetime((uint64_t)us * NSEC_PER_USEC, &until);
	until += mach_absolute_time();
	while (mach_absolute_time() < until) {
	}
}

/* 1148: cache SPMI OBS/CHNL/CFG and TLMM GPIO62 mappings so repeated
 * /dev/lvcam captures never exhaust kernel io_submap (kmem_alloc error 3). */
static vm_offset_t spmi_cfg_map;
static vm_offset_t spmi_obs_map[512];
static vm_offset_t spmi_chnl_map[512];
static vm_offset_t g_tlmm_g62;

static inline void
cam_dbg_wait(unsigned ms)
{
	if (!g_lvcam_fast) {
		cam_wait(ms);
	}
}

static int
cam_spmi_init(void)
{
	uint32_t version;

	if (spmi_ready) {
		return 0;
	}
	printf("SWEET CAM: spmi: mapping the core\n");
	cam_dbg_wait(300);
	spmi_core = ml_io_map(CAM_SPMI_CORE_PA, 0x1000);
	if (spmi_core == 0) {
		printf("SWEET CAM: SPMI core map failed\n");
		return EIO;
	}
	printf("SWEET CAM: spmi: core mapped at %#lx\n", (unsigned long)spmi_core);
	cam_dbg_wait(300);
	printf("SWEET CAM: spmi: reading the arbiter version\n");
	version = cam_rd(spmi_core, 0);
	printf("SWEET CAM: spmi: version %#x\n", version);
	if (version < 0x20000000u || version >= 0x50000000u) {
		printf("SWEET CAM: SPMI arbiter %#x unsupported\n", version);
		return EIO;
	}
	spmi_ready = 1;
	printf("SWEET CAM: SPMI arbiter %#x\n", version);
	return 0;
}

/* PPID = (sid << 8) | peripheral, found in the 512-entry APID map. */
static uint16_t
cam_spmi_apid(unsigned sid, unsigned periph)
{
	uint32_t apid;

	for (apid = 0; apid < 512u; apid++) {
		uint32_t map = cam_rd(spmi_core, CAM_SPMI_APID_MAP + 4u * apid);

		if (map != 0 && ((map >> 8) & 0xfffu) ==
		    ((sid << 8) | periph)) {
			return (uint16_t)apid;
		}
	}
	return CAM_SPMI_NO_APID;
}

static int
cam_spmi_read(uint8_t sid, uint16_t addr, uint8_t *out)
{
	uint16_t apid;
	vm_offset_t chan;
	uint32_t cmd, status;
	unsigned i;

	if (cam_spmi_init() != 0) {
		return EIO;
	}
	apid = cam_spmi_apid(sid, addr >> 8);
	if (apid == CAM_SPMI_NO_APID) {
		printf("SWEET CAM: SPMI sid %u periph %#x has no APID\n", sid,
		    addr >> 8);
		return EIO;
	}
	if (spmi_obs_map[apid] == 0) {
		spmi_obs_map[apid] = ml_io_map(CAM_SPMI_OBS_PA + CAM_SPMI_STRIDE * apid, 0x1000);
	}
	chan = spmi_obs_map[apid];
	if (chan == 0) {
		return EIO;
	}
	cmd = (1u << 27) | ((addr & 0xffu) << 4);       /* EXT_READL */
	status = 0;
	sweet_spmi_bus_lock();
	__asm__ volatile("dmb oshst" ::: "memory");
	cam_wr(chan, 0x00, cmd);
	__asm__ volatile("dsb osh" ::: "memory");
	for (i = 0; i < 1000; i++) {
		status = cam_rd(chan, 0x08);
		if (status & 1u) {
			if ((status & 0x0eu) == 0u) {
				*out = (uint8_t)cam_rd(chan, 0x18);
			}
			break;
		}
		delay(1);
	}
	sweet_spmi_bus_unlock();
	if (status & 1u) {
		if (status & 0x0eu) {
			printf("SWEET CAM: SPMI read error %08x addr %#x\n",
			    status, addr);
			return EIO;
		}
		return 0;
	}
	printf("SWEET CAM: SPMI read timeout addr %#x\n", addr);
	return ETIMEDOUT;
}

/* Writes are only allowed where the APID belongs to APPS (EE 0). */
static int
cam_spmi_write(uint8_t sid, uint16_t addr, uint8_t val)
{
	uint16_t apid;
	vm_offset_t cfg, chan;
	uint32_t cmd, status;
	unsigned i;

	if (cam_spmi_init() != 0) {
		return EIO;
	}
	apid = cam_spmi_apid(sid, addr >> 8);
	if (apid == CAM_SPMI_NO_APID) {
		printf("SWEET CAM: SPMI sid %u periph %#x has no APID\n", sid,
		    addr >> 8);
		return EIO;
	}
	if (spmi_cfg_map == 0) {
		spmi_cfg_map = ml_io_map(CAM_SPMI_CFG_PA, 0x1000);
	}
	cfg = spmi_cfg_map;
	if (cfg == 0) {
		return EIO;
	}
	if ((cam_rd(cfg, 0x700u + 4u * apid) & 0x7u) != 0) {
		printf("SWEET CAM: SPMI APID %u is not APPS-owned\n", apid);
		return EACCES;
	}
	if (spmi_chnl_map[apid] == 0) {
		spmi_chnl_map[apid] = ml_io_map(CAM_SPMI_CHNLS_PA + CAM_SPMI_STRIDE * apid, 0x1000);
	}
	chan = spmi_chnl_map[apid];
	if (chan == 0) {
		return EIO;
	}
	cmd = (0u << 27) | ((addr & 0xffu) << 4);       /* EXT_WRITEL */
	status = 0;
	sweet_spmi_bus_lock();
	cam_wr(chan, 0x10, val);                        /* WDATA0 */
	__asm__ volatile("dmb oshst" ::: "memory");
	cam_wr(chan, 0x00, cmd);
	__asm__ volatile("dsb osh" ::: "memory");
	for (i = 0; i < 1000; i++) {
		status = cam_rd(chan, 0x08);
		if (status & 1u) {
			break;
		}
		delay(1);
	}
	sweet_spmi_bus_unlock();
	if (status & 1u) {
		if (status & 0x0eu) {
			printf("SWEET CAM: SPMI write error %08x addr %#x\n",
			    status, addr);
			return EIO;
		}
		return 0;
	}
	printf("SWEET CAM: SPMI write timeout addr %#x\n", addr);
	return ETIMEDOUT;
}

/* One PMIC GPIO register write, read back. */
static int
cam_pad_write(uint8_t sid, uint16_t periph, uint32_t off, uint8_t val,
    const char *what)
{
	uint8_t back = 0;

	printf("SWEET CAM: spmi: pad %#x write reg %02x = %02x (%s)\n", periph,
	    off, val, what);
	if (cam_spmi_write(sid, (uint16_t)((periph << 8) | off), val) != 0) {
		return EIO;
	}
	if (cam_spmi_read(sid, (uint16_t)((periph << 8) | off), &back) == 0 &&
	    back != val) {
		printf("SWEET CAM: pm660l %s wrote %02x read back %02x\n", what,
		    val, back);
		return EIO;
	}
	return 0;
}

static int
cam_pad_save(uint8_t sid, uint16_t periph, struct cam_pad *pad)
{
	uint8_t *p = (uint8_t *)pad;
	static const uint8_t offs[] = { CAM_PMIC_GPIO_TYPE,
	    CAM_PMIC_GPIO_SUBTYPE, CAM_PMIC_GPIO_RT_STS, CAM_PMIC_GPIO_MODE,
	    CAM_PMIC_GPIO_VIN, CAM_PMIC_GPIO_OUT_SRC, CAM_PMIC_GPIO_EN };
	unsigned i;

	for (i = 0; i < CAM_NITEMS(offs); i++) {
		printf("SWEET CAM: spmi: pad %#x read reg %02x\n", periph,
		    offs[i]);
		cam_dbg_wait(300);
		if (cam_spmi_read(sid, (uint16_t)((periph << 8) | offs[i]),
		    &p[i]) != 0) {
			return EIO;
		}
	}
	printf("SWEET CAM: pm660l pad %#x as found: type %02x subtype %02x "
	    "rt_sts %02x mode %02x vin %02x out_src %02x en %02x\n", periph,
	    pad->type, pad->subtype, pad->rtsts, pad->mode, pad->vin,
	    pad->out_src, pad->en);
	/* The mainline spmi-gpio driver wants 0x10 here, but the PM660L pads
	 * read 0x01 (the pad scan shows whether the known-good volume-up pad
	 * 0xc6 reads the same); accept both. */
	if (pad->type != CAM_PMIC_GPIO_TYPE_GPIO &&
	    pad->type != CAM_PMIC_GPIO_TYPE_GPIO_PM660L) {
		printf("SWEET CAM: pm660l pad %#x is not a GPIO (type %02x, "
		    "want %02x or %02x); not touched\n", periph, pad->type,
		    CAM_PMIC_GPIO_TYPE_GPIO, CAM_PMIC_GPIO_TYPE_GPIO_PM660L);
		return EIO;
	}
	return 0;
}

/* 1014: print the GPIO register set of pads 0xc0-0xc7 (pins 1-8). Pin 7
 * (0xc6) is the volume-up pad the keys driver uses, so its values say what a
 * working PM660L GPIO looks like on this phone. */
static void
cam_pad_scan(void)
{
	static const uint8_t offs[] = { 0x04u, 0x05u, 0x40u, 0x41u, 0x44u,
	    0x46u };
	unsigned pad, i;
	uint8_t v;

	printf("SWEET CAM: pad scan 0xc0-0xc7 (type sub mode vin osrc en)\n");
	for (pad = 0xc0u; pad <= 0xc7u; pad++) {
		printf("SWEET CAM: pad %#x:", pad);
		for (i = 0; i < CAM_NITEMS(offs); i++) {
			v = 0xff;
			if (cam_spmi_read(CAM_PM660L_SID,
			    (uint16_t)((pad << 8) | offs[i]), &v) != 0) {
				printf(" %02x=E", offs[i]);
			} else {
				printf(" %02x=%02x", offs[i], v);
			}
		}
		printf("\n");
	}
}

static int
cam_pad_drive(uint8_t sid, uint16_t periph, int high)
{
	uint8_t level = 0;

	if (cam_pad_write(sid, periph, CAM_PMIC_GPIO_VIN, 0x00, "vin") != 0) {
		return EIO;
	}
	if (cam_pad_is_lv_mv(&cam_dvdd)) {
		if (cam_pad_write(sid, periph, CAM_PMIC_GPIO_MODE, 0x01u,
		    "mode lv out") != 0 ||
		    cam_pad_write(sid, periph, CAM_PMIC_GPIO_OUT_SRC,
		    high ? CAM_PMIC_GPIO_LV_MV_OUT_HIGH : 0x00u,
		    "out src") != 0) {
			return EIO;
		}
	} else if (cam_pad_write(sid, periph, CAM_PMIC_GPIO_MODE, high ?
	    CAM_PMIC_GPIO_OUT_HIGH : 0x10u, "mode") != 0) {
		return EIO;
	}
	if (cam_pad_write(sid, periph, CAM_PMIC_GPIO_EN,
	    (uint8_t)(cam_dvdd.en | CAM_PMIC_GPIO_EN_BIT), "en") != 0) {
		return EIO;
	}
	if (cam_spmi_read(sid, (uint16_t)((periph << 8) |
	    CAM_PMIC_GPIO_RT_STS), &level) == 0) {
		printf("SWEET CAM: pm660l pad %#x rt_sts %02x after driving it "
		    "%s\n", periph, level, high ? "high" : "low");
	}
	return 0;
}

static void
cam_pad_restore(uint8_t sid, uint16_t periph, const struct cam_pad *pad)
{
	(void)cam_pad_write(sid, periph, CAM_PMIC_GPIO_VIN, pad->vin, "vin");
	(void)cam_pad_write(sid, periph, CAM_PMIC_GPIO_MODE, pad->mode, "mode");
	if (cam_pad_is_lv_mv(pad)) {
		(void)cam_pad_write(sid, periph, CAM_PMIC_GPIO_OUT_SRC,
		    pad->out_src, "out src");
	}
	(void)cam_pad_write(sid, periph, CAM_PMIC_GPIO_EN, pad->en, "en");
}

/* Drive one TLMM pin as a plain GPIO (function 0, 2 mA, no pull). */
static void
cam_tlmm_drive(uint32_t pin, int high)
{
	cam_wr(tlmm, pin * 0x1000u + 4u,
	    high ? CAM_TLMM_OUT_HIGH : 0u);
	cam_wr(tlmm, pin * 0x1000u, CAM_TLMM_OE);
}

/*
 * 1016: MCLK0 = 24 MHz, the clock the stock power sequence (the sensor's
 * qcom,cam-power-seq-* in the DTB) enables between the rails and the reset.
 * MMPLL10 is 576 MHz (19.2 MHz * L=30); mclk0_src divides it by 24 with the
 * MND divider of the RCG2, exactly the ftbl_mclk0_clk_src 24 MHz entry of
 * mmcc-sdm660.c ("F(24000000, P_MMPLL10, 1, 1, 24)").
 */
#define CAM_MMCC_MMPLL10_L_VAL      0x0194u
#define CAM_MMCC_MMPLL10_USER_CTL   0x01a0u
#define CAM_MMCC_MMPLL10_CONFIG_CTL 0x01a8u
#define CAM_PLL_OUTCTRL         (1u << 0)
#define CAM_PLL_BYPASSNL        (1u << 1)
#define CAM_PLL_RESET_N         (1u << 2)
#define CAM_PLL_USER_MAIN_OUT   (1u << 0)
#define CAM_MMCC_MCLK0_RCG      0x3360u
#define CAM_RCG_M_REG           0x08u
#define CAM_RCG_N_REG           0x0cu
#define CAM_RCG_D_REG           0x10u
#define CAM_MMCC_MCLK0_CBCR     0x3384u
#define CAM_RCG_CFG_MCLK0_24MHZ 0x2301u  /* div 1 | src MMPLL10 (3) | dual */
#define CAM_GPIO_MCLK0          32u      /* TLMM function 1 = cam_mclk */

static int
cam_mclk_on(void)
{
	uint32_t v;
	unsigned i;

	printf("SWEET CAM: mclk: MMPLL10 576 MHz, mclk0 24 MHz\n");
	cam_wr(mmcc, CAM_MMCC_MMPLL10_L_VAL, 0x1eu);
	cam_wr(mmcc, CAM_MMCC_MMPLL10_CONFIG_CTL, 0x00004289u);
	v = cam_rd(mmcc, CAM_MMCC_MMPLL10_USER_CTL);
	cam_wr(mmcc, CAM_MMCC_MMPLL10_USER_CTL, v | CAM_PLL_USER_MAIN_OUT);

	v = cam_rd(mmcc, CAM_MMCC_MMPLL10_MODE);
	cam_wr(mmcc, CAM_MMCC_MMPLL10_MODE, v | CAM_PLL_BYPASSNL);
	cam_spin_us(5);
	v = cam_rd(mmcc, CAM_MMCC_MMPLL10_MODE);
	cam_wr(mmcc, CAM_MMCC_MMPLL10_MODE, v | CAM_PLL_RESET_N);
	for (i = 0; i < 1000; i++) {
		if (cam_rd(mmcc, CAM_MMCC_MMPLL10_MODE) & CAM_PLL_LOCK_DET) {
			break;
		}
		cam_wait(1);
	}
	if (i == 1000) {
		printf("SWEET CAM: mclk: MMPLL10 did not lock (mode %08x)\n",
		    cam_rd(mmcc, CAM_MMCC_MMPLL10_MODE));
		return ETIMEDOUT;
	}
	v = cam_rd(mmcc, CAM_MMCC_MMPLL10_MODE);
	cam_wr(mmcc, CAM_MMCC_MMPLL10_MODE, v | CAM_PLL_OUTCTRL);
	printf("SWEET CAM: mclk: MMPLL10 mode %08x (locked)\n",
	    cam_rd(mmcc, CAM_MMCC_MMPLL10_MODE));

	cam_wr(mmcc, CAM_MMCC_MCLK0_RCG + CAM_RCG_M_REG, 0x00000001u);
	cam_wr(mmcc, CAM_MMCC_MCLK0_RCG + CAM_RCG_N_REG, 0x000000e8u);
	cam_wr(mmcc, CAM_MMCC_MCLK0_RCG + CAM_RCG_D_REG, 0x000000e7u);
	cam_wr(mmcc, CAM_MMCC_MCLK0_RCG + 0x04u, CAM_RCG_CFG_MCLK0_24MHZ);
	v = cam_rd(mmcc, CAM_MMCC_MCLK0_RCG);
	cam_wr(mmcc, CAM_MMCC_MCLK0_RCG, v | CAM_RCG_CMD_UPDATE);
	for (i = 0; i < 500; i++) {
		if (!(cam_rd(mmcc, CAM_MMCC_MCLK0_RCG) &
		    CAM_RCG_CMD_UPDATE)) {
			break;
		}
		cam_spin_us(1);
	}
	v = cam_rd(mmcc, CAM_MMCC_MCLK0_RCG);
	cam_wr(mmcc, CAM_MMCC_MCLK0_RCG,
	    (v | CAM_RCG_CMD_ROOT_EN) & ~CAM_RCG_CMD_ROOT_OFF);
	for (i = 0; i < 1000; i++) {
		if (!(cam_rd(mmcc, CAM_MMCC_MCLK0_RCG) &
		    CAM_RCG_CMD_ROOT_OFF)) {
			break;
		}
		cam_wait(1);
	}
	v = cam_rd(mmcc, CAM_MMCC_MCLK0_CBCR);
	cam_wr(mmcc, CAM_MMCC_MCLK0_CBCR, v | CAM_CBCR_EN);
	for (i = 0; i < 1000; i++) {
		if (!(cam_rd(mmcc, CAM_MMCC_MCLK0_CBCR) & CAM_CBCR_CLK_OFF)) {
			break;
		}
		cam_wait(1);
	}
	cam_wr(tlmm, CAM_GPIO_MCLK0 * 0x1000u + 4u, 0);
	cam_wr(tlmm, CAM_GPIO_MCLK0 * 0x1000u, (1u << 2) | (2u << 6));
	printf("SWEET CAM: mclk: rcg cmd %08x cfg %08x, cbcr %08x, pin %08x\n",
	    cam_rd(mmcc, CAM_MMCC_MCLK0_RCG),
	    cam_rd(mmcc, CAM_MMCC_MCLK0_RCG + 0x04u),
	    cam_rd(mmcc, CAM_MMCC_MCLK0_CBCR),
	    cam_rd(tlmm, CAM_GPIO_MCLK0 * 0x1000u));
	return 0;
}

/*
 * The camera@0 rail sequence of the DTB: reset low while the rails come up,
 * then VANA (TLMM gpio46), VDIG (PM660L pad 3), MCLK0 (24 MHz, 1016) and the
 * reset released 10 ms later.
 */
static int
cam_f1_rails_up(void)
{
	int err;

	if (cam_sel != 0) {
		printf("SWEET CAM: lvcam>=3 drives camera@0 only (lvcamsel=0)\n");
		return EINVAL;
	}
	printf("SWEET CAM: rails step 1: reading the AVDD and reset pins\n");
	cam_dbg_wait(300);
	cam_avdd_cfg = cam_rd(tlmm, CAM_GPIO_AVDD0 * 0x1000u);
	cam_avdd_io = cam_rd(tlmm, CAM_GPIO_AVDD0 * 0x1000u + 4u);
	cam_rst_cfg = cam_rd(tlmm, CAM_GPIO_RESET0 * 0x1000u);
	cam_rst_io = cam_rd(tlmm, CAM_GPIO_RESET0 * 0x1000u + 4u);
	printf("SWEET CAM: gpio%u avdd cfg %08x io %08x, gpio%u reset cfg %08x "
	    "io %08x\n", CAM_GPIO_AVDD0, cam_avdd_cfg, cam_avdd_io,
	    CAM_GPIO_RESET0, cam_rst_cfg, cam_rst_io);

	printf("SWEET CAM: rails step 2: driving reset low\n");
	cam_dbg_wait(300);
	cam_tlmm_drive(CAM_GPIO_RESET0, 0);
	printf("SWEET CAM: rails step 3: reset io now %08x\n",
	    cam_rd(tlmm, CAM_GPIO_RESET0 * 0x1000u + 4u));
	cam_dbg_wait(300);
	cam_tlmm_drive(CAM_GPIO_AVDD0, 1);
	printf("SWEET CAM: rails step 4: VANA io now %08x\n",
	    cam_rd(tlmm, CAM_GPIO_AVDD0 * 0x1000u + 4u));
	if (cam_no_pmic) {
		printf("SWEET CAM: rails: VDIG left alone (lvcamsmoke)\n");
		cam_wait(5);
		cam_tlmm_drive(CAM_GPIO_RESET0, 1);
		cam_wait(10);
		printf("SWEET CAM: rails: reset io now %08x (no VDIG)\n",
		    cam_rd(tlmm, CAM_GPIO_RESET0 * 0x1000u + 4u));
		cam_rails_on = 1;
		printf("SWEET CAM: camera@0 powered without VDIG\n");
		return 0;
	}
	printf("SWEET CAM: rails step 5: reading the PM660L pad\n");
	cam_dbg_wait(300);
	cam_dvdd_saved = cam_pad_save(CAM_PM660L_SID, CAM_PM660L_DVDD0,
	    &cam_dvdd) == 0;
	if (!cam_dvdd_saved) {
		printf("SWEET CAM: pm660l pad read failed; VDIG cannot be "
		    "driven, aborting the rails\n");
		cam_tlmm_drive(CAM_GPIO_AVDD0, 0);
		cam_wr(tlmm, CAM_GPIO_AVDD0 * 0x1000u + 4u, cam_avdd_io);
		cam_wr(tlmm, CAM_GPIO_AVDD0 * 0x1000u, cam_avdd_cfg);
		cam_wr(tlmm, CAM_GPIO_RESET0 * 0x1000u + 4u, cam_rst_io);
		cam_wr(tlmm, CAM_GPIO_RESET0 * 0x1000u, cam_rst_cfg);
		return EIO;
	}
	printf("SWEET CAM: rails step 6: driving VDIG high\n");
	cam_dbg_wait(300);
	err = cam_pad_drive(CAM_PM660L_SID, CAM_PM660L_DVDD0, 1);
	if (err != 0) {
		printf("SWEET CAM: VDIG did not take (%d); powering down\n",
		    err);
		cam_tlmm_drive(CAM_GPIO_RESET0, 0);
		cam_wr(tlmm, CAM_GPIO_AVDD0 * 0x1000u + 4u, cam_avdd_io);
		cam_wr(tlmm, CAM_GPIO_AVDD0 * 0x1000u, cam_avdd_cfg);
		cam_wr(tlmm, CAM_GPIO_RESET0 * 0x1000u + 4u, cam_rst_io);
		cam_wr(tlmm, CAM_GPIO_RESET0 * 0x1000u, cam_rst_cfg);
		cam_pad_restore(CAM_PM660L_SID, CAM_PM660L_DVDD0, &cam_dvdd);
		return err;
	}
	printf("SWEET CAM: rails step 7: enabling MCLK0 (24 MHz)\n");
	cam_dbg_wait(300);
	if (cam_mclk_on() != 0) {
		printf("SWEET CAM: MCLK0 did not come up; releasing the reset "
		    "anyway\n");
	}
	printf("SWEET CAM: rails step 8: releasing the reset\n");
	cam_wait(10);
	cam_tlmm_drive(CAM_GPIO_RESET0, 1);
	cam_wait(10);
	printf("SWEET CAM: rails: reset io now %08x\n",
	    cam_rd(tlmm, CAM_GPIO_RESET0 * 0x1000u + 4u));
	cam_rails_on = 1;
	printf("SWEET CAM: camera@0 powered (reset released)\n");
	return 0;
}

static void
cam_f1_rails_down(void)
{
	if (!cam_rails_on) {
		return;
	}
	printf("SWEET CAM: rails down: reset low, then the rails\n");
	cam_dbg_wait(300);
	cam_tlmm_drive(CAM_GPIO_RESET0, 0);
	cam_wait(1);
	if (cam_dvdd_saved) {
		printf("SWEET CAM: rails down: restoring the PM660L pad\n");
		cam_pad_restore(CAM_PM660L_SID, CAM_PM660L_DVDD0, &cam_dvdd);
	}
	cam_wr(tlmm, CAM_GPIO_AVDD0 * 0x1000u + 4u, cam_avdd_io);
	cam_wr(tlmm, CAM_GPIO_AVDD0 * 0x1000u, cam_avdd_cfg);
	cam_wr(tlmm, CAM_GPIO_RESET0 * 0x1000u + 4u, cam_rst_io);
	cam_wr(tlmm, CAM_GPIO_RESET0 * 0x1000u, cam_rst_cfg);
	cam_rails_on = 0;
	printf("SWEET CAM: rails down done\n");
}

/* Open drain on the CCI pins: high is input with the internal pull-up. */
static void
cam_i2c_line(uint32_t pin, int high)
{
	cam_wr(tlmm, pin * 0x1000u + 4u, 0);
	cam_wr(tlmm, pin * 0x1000u, CAM_TLMM_PULL_UP |
	    (high ? 0u : CAM_TLMM_OE));
}

static int
cam_i2c_level(uint32_t pin)
{
	return (cam_rd(tlmm, pin * 0x1000u + 4u) & 1u) != 0;
}

static void
cam_i2c_half(void)
{
	cam_spin_us(5);
}

static void
cam_i2c_start(void)
{
	cam_i2c_line(cam_cci_sda, 1);
	cam_i2c_line(cam_cci_scl, 1);
	cam_i2c_half();
	cam_i2c_line(cam_cci_sda, 0);
	cam_i2c_half();
	cam_i2c_line(cam_cci_scl, 0);
	cam_i2c_half();
}

static void
cam_i2c_stop(void)
{
	cam_i2c_line(cam_cci_sda, 0);
	cam_i2c_half();
	cam_i2c_line(cam_cci_scl, 1);
	cam_i2c_half();
	cam_i2c_line(cam_cci_sda, 1);
	cam_i2c_half();
}

/* One bit; returns the level the slave put on SDA (ack/read data). */
static int
cam_i2c_bit(int out)
{
	int in;

	cam_i2c_line(cam_cci_sda, out);
	cam_i2c_half();
	cam_i2c_line(cam_cci_scl, 1);
	for (unsigned stretched = 0; !cam_i2c_level(cam_cci_scl) &&
	    stretched < 100; stretched++) {
		cam_i2c_half();
	}
	cam_i2c_half();
	in = cam_i2c_level(cam_cci_sda);
	cam_i2c_line(cam_cci_scl, 0);
	return in;
}

static int
cam_i2c_write(uint8_t byte)
{
	int bit;

	for (bit = 7; bit >= 0; bit--) {
		cam_i2c_bit((byte >> bit) & 1);
	}
	return !cam_i2c_bit(1);
}

static uint8_t
cam_i2c_read(int more)
{
	uint8_t byte = 0;
	int bit;

	for (bit = 7; bit >= 0; bit--) {
		byte = (uint8_t)(byte << 1 | cam_i2c_bit(1));
	}
	cam_i2c_bit(!more);
	return byte;
}

/* Nine clocks free a bus whose data line a sensor is still holding down. */
static int
cam_i2c_unwedge(void)
{
	unsigned clocks;

	for (clocks = 1; clocks <= 9; clocks++) {
		cam_i2c_line(cam_cci_scl, 0);
		cam_i2c_half();
		cam_i2c_line(cam_cci_scl, 1);
		cam_i2c_half();
		if (cam_i2c_level(cam_cci_sda)) {
			cam_i2c_stop();
			printf("SWEET CAM: i2c data line came back after %u "
			    "clock(s)\n", clocks);
			return 0;
		}
	}
	return EIO;
}

static int
cam_i2c_take(void)
{
	cam_sda_cfg = cam_rd(tlmm, cam_cci_sda * 0x1000u);
	cam_sda_io = cam_rd(tlmm, cam_cci_sda * 0x1000u + 4u);
	cam_scl_cfg = cam_rd(tlmm, cam_cci_scl * 0x1000u);
	cam_scl_io = cam_rd(tlmm, cam_cci_scl * 0x1000u + 4u);
	printf("SWEET CAM: i2c take sda gpio%u cfg %08x io %08x, scl gpio%u "
	    "cfg %08x io %08x\n", cam_cci_sda, cam_sda_cfg, cam_sda_io,
	    cam_cci_scl, cam_scl_cfg, cam_scl_io);
	cam_i2c_line(cam_cci_sda, 1);
	cam_i2c_line(cam_cci_scl, 1);
	cam_i2c_half();
	if (cam_i2c_level(cam_cci_sda) &&
	    cam_i2c_level(cam_cci_scl)) {
		return 0;
	}
	if (cam_i2c_level(cam_cci_scl) &&
	    !cam_i2c_level(cam_cci_sda) && cam_i2c_unwedge() == 0 &&
	    cam_i2c_level(cam_cci_scl)) {
		return 0;
	}
	printf("SWEET CAM: i2c bus is not at rest (sda %u scl %u): not "
	    "touched\n", cam_i2c_level(cam_cci_sda),
	    cam_i2c_level(cam_cci_scl));
	return EIO;
}

static void
cam_i2c_give(void)
{
	cam_wr(tlmm, cam_cci_sda * 0x1000u + 4u, cam_sda_io);
	cam_wr(tlmm, cam_cci_scl * 0x1000u + 4u, cam_scl_io);
	cam_wr(tlmm, cam_cci_sda * 0x1000u, cam_sda_cfg);
	cam_wr(tlmm, cam_cci_scl * 0x1000u, cam_scl_cfg);
}

/* Write the out bytes, then read in_count after a repeated start. */
static int
cam_i2c_xfer(uint8_t address, const uint8_t *out, unsigned out_count,
    uint8_t *in, unsigned in_count)
{
	int answered;
	unsigned i;

	cam_i2c_start();
	answered = cam_i2c_write((uint8_t)(address << 1));
	for (i = 0; answered && i < out_count; i++) {
		answered = cam_i2c_write(out[i]);
	}
	if (answered && in_count != 0) {
		cam_i2c_start();
		answered = cam_i2c_write((uint8_t)(address << 1 | 1));
		for (i = 0; answered && i < in_count; i++) {
			in[i] = cam_i2c_read(i + 1 < in_count);
		}
	}
	cam_i2c_stop();
	return answered ? 0 : EIO;
}

static void
cam_f1_scan(void)
{
	uint8_t id[2];
	uint8_t reg[2];
	uint32_t addr;
	unsigned found = 0;

	cam_announce("scan the camera bus by hand on the CCI pins (lvcam>=3)");
	if (cam_i2c_take() != 0) {
		cam_i2c_give();
		return;
	}
	for (addr = 0x08; addr < 0x78; addr++) {
		uint8_t one = 0;

		if (cam_i2c_xfer((uint8_t)addr, NULL, 0, &one, 1) != 0) {
			continue;
		}
		found++;
		printf("SWEET CAM: i2c 0x%02x answers (a read gives %02x)\n",
		    addr, one);
		reg[0] = 0x00;
		reg[1] = 0x00;
		if (cam_i2c_xfer((uint8_t)addr, reg, 2, id, 2) == 0) {
			printf("SWEET CAM:   0x0000 = %02x %02x\n", id[0],
			    id[1]);
		}
		reg[0] = 0x30;
		reg[1] = 0x0a;
		if (cam_i2c_xfer((uint8_t)addr, reg, 2, id, 2) == 0) {
			printf("SWEET CAM:   0x300a = %02x %02x\n", id[0],
			    id[1]);
		}
	}
	cam_i2c_give();
	printf("SWEET CAM: scan done, %u address(es) answered\n", found);
}

static void
cam_f1(void)
{
	cam_pad_scan();
	if (cam_f1_rails_up() != 0) {
		return;
	}
	cam_f1_scan();
	cam_f1_rails_down();
}

/*
 * 1017, F2a: power the VFE0/CSID0/CSI0 clock tree and read the block
 * versions. mmcc-sdm660.c: vfe0_clk_src at 0x3600 (GPLL0/5 = 120 MHz),
 * csi0_clk_src at 0x3090 (GPLL0/3 = 200 MHz), branches vfe0_ahb 0x3668,
 * vfe0 0x36a8, vfe0_stream 0x3720, csi_vfe0 0x3704, csi0 0x30b4,
 * csi0_ahb 0x30bc, csi0pix 0x30e4, csi0rdi 0x30d4. VFE48 HW version is at
 * the VFE base (top nibble 8); CSID v3.5 reports 0x30050000 at csid+0.
 */
#define CAM_MMCC_VFE0_CLK_SRC       0x3600u
#define CAM_MMCC_CSI0_CLK_SRC       0x3090u
#define CAM_CFG_VFE0_120MHZ         0x0609u  /* div 5 (field 9), src GPLL0=6 */
#define CAM_CFG_VFE0_576MHZ         0x0401u  /* div 1 (field 1), src MMPLL10=4 */
#define CAM_CFG_CSI0_200MHZ         0x0505u  /* div 3 (field 5), src GPLL0=5 */
#define CAM_CSID0_OFF               0x00030000u

static int
cam_branch_on(uint32_t off)
{
	uint32_t v = cam_rd(mmcc, off);

	cam_wr(mmcc, off, v | CAM_CBCR_EN);
	return cam_poll(mmcc, off, CAM_CBCR_CLK_OFF, 0, 20);
}

static void
cam_branch_off(uint32_t off)
{
	cam_wr(mmcc, off, cam_rd(mmcc, off) & ~CAM_CBCR_EN);
}

static void
cam_rcg_on(uint32_t off, uint32_t cfg)
{
	uint32_t v;
	unsigned i;

	v = cam_rd(mmcc, off + 4u) & ~0x7fffu;
	cam_wr(mmcc, off + 4u, v | cfg);
	v = cam_rd(mmcc, off);
	cam_wr(mmcc, off, v | CAM_RCG_CMD_UPDATE);
	for (i = 0; i < 500; i++) {
		if (!(cam_rd(mmcc, off) & CAM_RCG_CMD_UPDATE)) {
			break;
		}
		cam_spin_us(1);
	}
	v = cam_rd(mmcc, off);
	cam_wr(mmcc, off, (v | CAM_RCG_CMD_ROOT_EN) & ~CAM_RCG_CMD_ROOT_OFF);
	for (i = 0; i < 1000; i++) {
		if (!(cam_rd(mmcc, off) & CAM_RCG_CMD_ROOT_OFF)) {
			break;
		}
		cam_wait(1);
	}
}

static void
cam_f2a(void)
{
	uint32_t v;
	unsigned errors = 0;

	printf("SWEET CAM: F2a: powering the VFE0/CSID0/CSI0 tree\n");
	if (cam_domain_power_up() != 0) {
		printf("SWEET CAM: F2a: camss_top did not come up\n");
		return;
	}
	cam_ahb_power_up();

	v = cam_rd(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR);
	if ((v & CAM_GDSC_SW_COLLAPSE) != 0 || (v & CAM_GDSC_PWR_ON) == 0) {
		cam_wr(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR,
		    v & ~CAM_GDSC_SW_COLLAPSE);
		if (cam_poll(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR,
		    CAM_GDSC_PWR_ON, CAM_GDSC_PWR_ON, 20) != 0) {
			printf("SWEET CAM: F2a: vfe0 GDSC did not power on\n");
		}
	}
	printf("SWEET CAM: F2a: vfe0 gdscr %08x\n",
	    cam_rd(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR));

	cam_rcg_on(CAM_MMCC_VFE0_CLK_SRC, CAM_CFG_VFE0_120MHZ);
	cam_rcg_on(CAM_MMCC_CSI0_CLK_SRC, CAM_CFG_CSI0_200MHZ);
	printf("SWEET CAM: F2a: vfe0_src cmd %08x cfg %08x, csi0_src cmd %08x "
	    "cfg %08x\n", cam_rd(mmcc, CAM_MMCC_VFE0_CLK_SRC),
	    cam_rd(mmcc, CAM_MMCC_VFE0_CLK_SRC + 4u),
	    cam_rd(mmcc, CAM_MMCC_CSI0_CLK_SRC),
	    cam_rd(mmcc, CAM_MMCC_CSI0_CLK_SRC + 4u));

	errors += cam_branch_on(0x3668u) != 0;   /* vfe0_ahb */
	errors += cam_branch_on(0x36a8u) != 0;   /* vfe0 */
	errors += cam_branch_on(0x3720u) != 0;   /* vfe0_stream */
	errors += cam_branch_on(0x3704u) != 0;   /* csi_vfe0 */
	errors += cam_branch_on(0x30bcu) != 0;   /* csi0_ahb */
	errors += cam_branch_on(0x30b4u) != 0;   /* csi0 */
	errors += cam_branch_on(0x30e4u) != 0;   /* csi0pix */
	errors += cam_branch_on(0x30d4u) != 0;   /* csi0rdi */
	errors += cam_branch_on(0x36b8u) != 0;   /* vfe_vbif_ahb */
	errors += cam_branch_on(0x36bcu) != 0;   /* vfe_vbif_axi */
	errors += cam_branch_on(0x3c3cu) != 0;   /* throttle_camss_axi */
	errors += cam_branch_on(0x5024u) != 0;   /* mnoc_ahb */
	errors += cam_branch_on(0xe004u) != 0;   /* bimc_smmu_ahb */
	errors += cam_branch_on(0xe008u) != 0;   /* bimc_smmu_axi */
	printf("SWEET CAM: F2a: vfe0_ahb %08x vfe0 %08x stream %08x csi_vfe0 "
	    "%08x\n", cam_rd(mmcc, 0x3668u), cam_rd(mmcc, 0x36a8u),
	    cam_rd(mmcc, 0x3720u), cam_rd(mmcc, 0x3704u));
	printf("SWEET CAM: F2a: csi0_ahb %08x csi0 %08x pix %08x rdi %08x "
	    "(%u halted)\n", cam_rd(mmcc, 0x30bcu), cam_rd(mmcc, 0x30b4u),
	    cam_rd(mmcc, 0x30e4u), cam_rd(mmcc, 0x30d4u), errors);

	if (camss == 0) {
		camss = ml_io_map(CAM_CAMSS_PA, CAM_CAMSS_SIZE);
	}
	if (vfe == 0) {
		vfe = ml_io_map(CAM_VFE0_PA, CAM_VFE0_SIZE);
	}
	if (camss != 0) {
		printf("SWEET CAM: F2a: vfe0 hw version %08x (want top nibble 8)\n",
		    vfe != 0 ? cam_rd(vfe, 0x0u) : 0u);
		printf("SWEET CAM: F2a: csid0 hw version %08x (want 30050000)\n",
		    cam_rd(camss, CAM_CSID0_OFF));
	} else {
		printf("SWEET CAM: F2a: CAMSS map failed\n");
	}

	/* Keep BIMC SMMU AHB/AXI clocks (0xe004/0xe008) on between captures so
	 * subsequent sensor switches keep the SMMU CB1 translation intact. */
	cam_branch_off(0x5024u);
	cam_branch_off(0x3c3cu);
	cam_branch_off(0x36bcu);
	cam_branch_off(0x36b8u);
	cam_branch_off(0x30d4u);
	cam_branch_off(0x30e4u);
	cam_branch_off(0x30b4u);
	cam_branch_off(0x30bcu);
	cam_branch_off(0x3704u);
	cam_branch_off(0x3720u);
	cam_branch_off(0x36a8u);
	cam_branch_off(0x3668u);
	v = cam_rd(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR);
	cam_wr(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR, v | CAM_GDSC_SW_COLLAPSE);
	cam_ahb_power_down();
	cam_domain_power_down();
	printf("SWEET CAM: F2a done\n");
}

/* 1021: VFE48 qos/ds settings from the phone's DTB (vfe0 node). */
static const uint32_t cam_vfe_qos[8] = {
    0xaaa5aaa5u, 0xaaa5aaa5u, 0xaaa5aaa5u, 0xaa55aaa5u,
    0xaa55aa55u, 0xaa55aa55u, 0xaa55aa55u, 0x0005aa55u
};
static const uint32_t cam_vfe_ds[17] = {
    0xcccc1111u, 0xcccc1111u, 0xcccc1111u, 0xcccc1111u,
    0xcccc1111u, 0xcccc1111u, 0xcccc1111u, 0xcccc1111u,
    0xcccc1111u, 0xcccc1111u, 0xcccc1111u, 0xcccc1111u,
    0xcccc1111u, 0xcccc1111u, 0xcccc1111u, 0xcccc1111u,
    0x00000110u
};

/* 1035: VFE0 core clock from MMPLL10 at 576 MHz (stock requests 404 MHz
 * in the DTB; at 120 MHz the WM stalls/errors). Same MMPLL10 setup as the
 * MCLK path in F1; then vfe0_clk_src = MMPLL10 / 1 (CFG 0x0401). */
static void
cam_vfe_clk_576(void)
{
	uint32_t v;
	unsigned i;

	printf("SWEET CAM: F2b: MMPLL10 576 MHz -> vfe0_clk_src\n");
	cam_wr(mmcc, CAM_MMCC_MMPLL10_L_VAL, 0x1eu);
	cam_wr(mmcc, CAM_MMCC_MMPLL10_CONFIG_CTL, 0x00004289u);
	v = cam_rd(mmcc, CAM_MMCC_MMPLL10_USER_CTL);
	cam_wr(mmcc, CAM_MMCC_MMPLL10_USER_CTL, v | CAM_PLL_USER_MAIN_OUT);
	v = cam_rd(mmcc, CAM_MMCC_MMPLL10_MODE);
	cam_wr(mmcc, CAM_MMCC_MMPLL10_MODE, v | CAM_PLL_BYPASSNL);
	cam_spin_us(5);
	v = cam_rd(mmcc, CAM_MMCC_MMPLL10_MODE);
	cam_wr(mmcc, CAM_MMCC_MMPLL10_MODE, v | CAM_PLL_RESET_N);
	for (i = 0; i < 1000u; i++) {
		if (cam_rd(mmcc, CAM_MMCC_MMPLL10_MODE) & CAM_PLL_LOCK_DET) {
			break;
		}
		cam_wait(1);
	}
	if (i == 1000u) {
		printf("SWEET CAM: F2b: MMPLL10 did not lock (mode %08x)\n",
		    cam_rd(mmcc, CAM_MMCC_MMPLL10_MODE));
		return;
	}
	v = cam_rd(mmcc, CAM_MMCC_MMPLL10_MODE);
	cam_wr(mmcc, CAM_MMCC_MMPLL10_MODE, v | CAM_PLL_OUTCTRL);
	printf("SWEET CAM: F2b: MMPLL10 mode %08x (locked)\n",
	    cam_rd(mmcc, CAM_MMCC_MMPLL10_MODE));
}

/*
 * 1018, F2b: VFE48 TESTGEN -> WM0 -> DRAM. The stock driver's own test
 * generator feeds the CAMIF/PIX path, so no CSID or sensor is needed to
 * prove VFE -> memory: reset (0x18 = 0x3F7), clear the IRQs, program the
 * testgen (64x48, 8 bpp), one frame-based WM0 with a contiguous buffer in
 * both ping-pong slots, enable the WM (0xCEC), latch the config (0x4AC) and
 * wait for the WM0 frame-done bit (irq0 bit 8, status 0x6C).
 */
#define CAM_VFE_TC_LINES        256u
#define CAM_VFE_TC_PIXELS       64u
#define CAM_VFE_TC_SIZE         0x4000u

static void
cam_f2b(void)
{
	vm_offset_t va = 0, gcc = 0;
	uint64_t pa = 0;
	ppnum_t pn;
	uint32_t v, s0 = 0, s1 = 0, pp0 = 0, pp1 = 0;
	unsigned i, ns = 0, nz = 0, no = 0;

	printf("SWEET CAM: F2b: VFE48 testgen -> WM0 -> DRAM\n");
	cam_rpm_vote_mmaxi();
	if (cam_domain_power_up() != 0) {
		printf("SWEET CAM: F2b: camss_top did not come up\n");
		return;
	}
	cam_ahb_power_up();
	v = cam_rd(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR);
	if ((v & CAM_GDSC_SW_COLLAPSE) != 0 || (v & CAM_GDSC_PWR_ON) == 0) {
		cam_wr(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR,
		    v & ~CAM_GDSC_SW_COLLAPSE);
		(void)cam_poll(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR,
		    CAM_GDSC_PWR_ON, CAM_GDSC_PWR_ON, 20);
	}
	cam_vfe_clk_576();
	cam_rcg_on(CAM_MMCC_VFE0_CLK_SRC, CAM_CFG_VFE0_576MHZ);
	cam_rcg_on(CAM_MMCC_CSI0_CLK_SRC, CAM_CFG_CSI0_200MHZ);
	printf("SWEET CAM: F2b: vfe0_src cmd %08x cfg %08x\n",
	    cam_rd(mmcc, CAM_MMCC_VFE0_CLK_SRC),
	    cam_rd(mmcc, CAM_MMCC_VFE0_CLK_SRC + 4u));
	(void)cam_branch_on(0x3668u);
	(void)cam_branch_on(0x36a8u);
	(void)cam_branch_on(0x3720u);
	(void)cam_branch_on(0x3704u);
	(void)cam_branch_on(0x30bcu);
	(void)cam_branch_on(0x30b4u);
	(void)cam_branch_on(0x30e4u);
	(void)cam_branch_on(0x30d4u);
	(void)cam_branch_on(0x36b8u);
	(void)cam_branch_on(0x36bcu);
	(void)cam_branch_on(0x3c3cu);
	(void)cam_branch_on(0x5024u);
	(void)cam_branch_on(0xe004u);
	(void)cam_branch_on(0xe008u);
	/* 1031: every clock the VFE AXI path depends on, read back after
	 * the branch enables. */
	printf("SWEET CAM: F2b: clk 36b8 %08x 36bc %08x 3c3c %08x 5024 %08x "
	    "e004 %08x e008 %08x vfe 36a8 %08x stream 3720 %08x csi_vfe "
	    "3704 %08x 30b4 %08x 30bc %08x 3668 %08x\n",
	    cam_rd(mmcc, 0x36b8u), cam_rd(mmcc, 0x36bcu),
	    cam_rd(mmcc, 0x3c3cu), cam_rd(mmcc, 0x5024u),
	    cam_rd(mmcc, 0xe004u), cam_rd(mmcc, 0xe008u),
	    cam_rd(mmcc, 0x36a8u), cam_rd(mmcc, 0x3720u),
	    cam_rd(mmcc, 0x3704u), cam_rd(mmcc, 0x30b4u),
	    cam_rd(mmcc, 0x30bcu), cam_rd(mmcc, 0x3668u));
	/* 1033: the MMSS NoC AXI clock gates visible in GCC: 0x9000 is
	 * gcc_mmss_sys_noc_axi_clk, 0x9004 gcc_mmss_noc_cfg_ahb_clk. */
	gcc = ml_io_map(CAM_GCC_PA, CAM_GCC_SIZE);
	if (gcc != 0) {
		printf("SWEET CAM: F2b: gcc 9000 %08x 9004 %08x\n",
		    cam_rd(gcc, 0x9000u), cam_rd(gcc, 0x9004u));
		v = cam_rd(gcc, 0x9000u);
		if ((v & CAM_CBCR_EN) == 0) {
			cam_wr(gcc, 0x9000u, v | CAM_CBCR_EN);
			(void)cam_poll(gcc, 0x9000u, CAM_CBCR_CLK_OFF, 0, 20);
		}
		v = cam_rd(gcc, 0x9004u);
		if ((v & CAM_CBCR_EN) == 0) {
			cam_wr(gcc, 0x9004u, v | CAM_CBCR_EN);
			(void)cam_poll(gcc, 0x9004u, CAM_CBCR_CLK_OFF, 0, 20);
		}
		printf("SWEET CAM: F2b: gcc after 9000 %08x 9004 %08x\n",
		    cam_rd(gcc, 0x9000u), cam_rd(gcc, 0x9004u));
	} else {
		printf("SWEET CAM: F2b: GCC map failed\n");
	}

	if (camss == 0) {
		camss = ml_io_map(CAM_CAMSS_PA, CAM_CAMSS_SIZE);
	}
	if (camss == 0) {
		printf("SWEET CAM: F2b: CAMSS map failed\n");
		return;
	}
	if (vfe == 0) {
		vfe = ml_io_map(CAM_VFE0_PA, CAM_VFE0_SIZE);
	}
	if (vbif == 0) {
		vbif = ml_io_map(CAM_VFE_VBIF_PA, CAM_VFE_VBIF_SIZE);
	}
	if (vfe == 0 || vbif == 0) {
		printf("SWEET CAM: F2b: VFE/VBIF map failed\n");
		return;
	}
	if (smmu_mmss == 0) {
		smmu_mmss = ml_io_map(CAM_SMMU_PA, CAM_SMMU_SIZE);
	}
	if (smmu_mmss == 0) {
		printf("SWEET CAM: F2b: MMSS SMMU map failed\n");
		return;
	}
	cam_smmu_vfe_translate();
	if (kmem_alloc_contig(kernel_map, &va, CAM_VFE_TC_SIZE, PAGE_MASK, 0, 0,
	    KMA_DATA | KMA_ZERO | KMA_PERMANENT, VM_KERN_MEMORY_IOKIT) !=
	    KERN_SUCCESS) {
		printf("SWEET CAM: F2b: contiguous buffer failed\n");
		return;
	}
	pn = pmap_find_phys(kernel_pmap, (addr64_t)va);
	if (pn == 0) {
		printf("SWEET CAM: F2b: no phys for the buffer\n");
		return;
	}
	pa = ptoa_64(pn);
	printf("SWEET CAM: F2b: buffer va %#lx pa %#llx size %u\n",
	    (unsigned long)va, (unsigned long long)pa, CAM_VFE_TC_SIZE);
	/* 1037: fill the buffer with a sentinel and clean+invalidate to DRAM
	 * so the readback tells "no write at all" (all sentinel) from
	 * "wrote zeros" from "wrote data". flush_dcache64 really is
	 * FlushPoC_DcacheRegion on this non-coherent board. */
	for (i = 0; i < CAM_VFE_TC_SIZE; i += 4u) {
		*(volatile uint32_t *)(va + i) = 0xA5A5A5A5u;
	}
	flush_dcache64((addr64_t)va, (unsigned)CAM_VFE_TC_SIZE, 0);

	/* 1039: 1038 showed non-zero testgen data reaches DRAM with xbar 0x300
	 * (CAMIF_RAW: zero 1044 / other 3052, first line looks like the 8-color
	 * bar bayer pattern) and xbar 0x0 (PIX luma: zero 2036 / other 2060),
	 * while bus_err 0xC94 bit0 stays set in every writing variant. Verify
	 * the frame is a clean 64x256 8-bpp frame (every even line equal to
	 * line 0, every odd line equal to line 1: 8-color bars are vertical),
	 * sample when 0xC94 sets, try to clear it (W1C), read violation/CAMIF/
	 * VBIF error registers, and try the stock CAMIF subsample values
	 * (0x490=0xffffffff, 0x494=0x1f1f). Three passes per boot. */
	{
		static const char *const names[] = {
			"camif-raw", "camif-raw-subs", "pix-luma0",
		};
		uint32_t xbarv, mods, cmux, ubv, iofmt, cs490, cs494, wmask;
		uint32_t x, y0, y1, be, be_clr, be2;
		unsigned pass, waited, be_at, l, w, eq0, eq1, eqo;
		int m0, m1;

		for (pass = 0; pass < CAM_NITEMS(names); pass++) {
			xbarv = 0x300u;
			mods = 0u;
			cmux = 0x80u;
			ubv = (576u << 16) | (1184u - 1u);
			iofmt = 0x800u;
			cs490 = 0u;
			cs494 = 0u;
			if (pass == 1u) {
				cs490 = 0xFFFFFFFFu;
				cs494 = 0x1F1Fu;
			} else if (pass == 2u) {
				xbarv = 0x0u;
				mods = 1u;
				cmux = 0x40u;
			}
			wmask = 0x1Fu;
			waited = 0;
			be_at = 0;

			for (i = 0; i < CAM_VFE_TC_SIZE; i += 4u) {
				*(volatile uint32_t *)(va + i) = 0xA5A5A5A5u;
			}
			flush_dcache64((addr64_t)va, (unsigned)CAM_VFE_TC_SIZE, 0);

			cam_wr(vfe, 0x18u, 0x3F7u);
			cam_wait(10);
			cam_wr(vfe, 0x64u, 0xFFFFFFFFu);
			cam_wr(vfe, 0x68u, 0xFFFFFFFFu);
			cam_wr(vfe, 0x58u, 1u);
			cam_wr(vfe, 0x84u, 0x101u);
			cam_wr(vbif, 0x124u, 0x3u);
			cam_wr(vbif, 0xacu, 0x40u);
			cam_wr(vbif, 0xd0u, 0x1010u);
			for (i = 0; i < 8u; i++) {
				cam_wr(vfe, 0x404u + 4u * i, cam_vfe_qos[i]);
			}
			for (i = 0; i < 17u; i++) {
				cam_wr(vfe, 0x424u + 4u * i, cam_vfe_ds[i]);
			}
			cam_wr(vfe, 0x3Cu, 0x80000001u);
			cam_wr(vfe, 0x50u, (1u << 5) | (1u << 22) |
			    (0x20u << 8));
			cam_wr(vfe, 0xC5Cu, 0x0u);
			v = ((CAM_VFE_TC_LINES - 1u) << 16) |
			    (CAM_VFE_TC_PIXELS - 1u);
			cam_wr(vfe, 0xC60u, v);
			cam_wr(vfe, 0x484u, v);
			cam_wr(vfe, 0x488u, CAM_VFE_TC_PIXELS - 1u);
			cam_wr(vfe, 0x48Cu, CAM_VFE_TC_LINES - 1u);
			cam_wr(vfe, 0x490u, cs490);
			cam_wr(vfe, 0x494u, cs494);
			cam_wr(vfe, 0x498u, 0xFFFFFFFFu);
			cam_wr(vfe, 0x49Cu, 0xFFFFFFFFu);
			cam_wr(vfe, 0x4A0u, 0x140000u | (CAM_VFE_TC_LINES - 50u));
			cam_wr(vfe, 0x88u, iofmt);
			cam_wr(vfe, 0x46Cu, cam_rd(vfe, 0x46Cu) | 0x3u);
			cam_wr(vfe, 0xC70u, (1u << 16) | 0x20u);
			cam_wr(vfe, 0xC78u, 0x0u);

			cam_wr(vfe, 0xA0u + 0x04u, (uint32_t)pa);
			cam_wr(vfe, 0xA0u + 0x08u, (uint32_t)(pa + CAM_VFE_TC_SIZE));
			cam_wr(vfe, 0xA0u + 0x0Cu, (uint32_t)pa);
			cam_wr(vfe, 0xA0u + 0x10u, (uint32_t)(pa + CAM_VFE_TC_SIZE));
			cam_wr(vfe, 0xA0u + 0x14u, 0x0u);
			cam_wr(vfe, 0xA0u + 0x1Cu, (1u << 16) |
			    (CAM_VFE_TC_LINES - 1u));
			cam_wr(vfe, 0xA0u + 0x20u, 3u |
			    ((CAM_VFE_TC_LINES - 1u) << 2) | (4u << 16));
			cam_wr(vfe, 0xA0u + 0x24u, 0x1u);
			cam_wr(vfe, 0xA0u + 0x28u, 0xFFFFFFFFu);
			cam_wr(vfe, 0x90u, xbarv);
			for (i = 1u; i < 7u; i++) {
				cam_wr(vfe, 0xA0u + 0x2Cu * i + 0x18u, 0x0u);
			}
			cam_wr(vfe, 0xA0u + 0x18u, ubv);
			v = cam_rd(vfe, 0x40u);
			cam_wr(vfe, 0x40u, mods ? (v | 0xCu) : (v & ~0xCu));
			v = cam_rd(vfe, 0x4Cu);
			cam_wr(vfe, 0x4Cu, mods ? (v | 0x6u) : (v & ~0x6u));
			if (mods) {
				cam_wr(vfe, 0x560u, 0x3u);
				cam_wr(vfe, 0x564u, 0x00800080u);
				cam_wr(vfe, 0x568u, 0x00800080u);
				cam_wr(vfe, 0x574u, 0xc9cau);
				cam_wr(vfe, 0x578u, 0xc9cau);
				cam_wr(vfe, 0x91Cu, 0x3u);
				cam_wr(vfe, 0x920u, 0x003F003Fu);
				cam_wr(vfe, 0x924u, 0x30020000u);
				cam_wr(vfe, 0x934u, 0x00FF00FFu);
				cam_wr(vfe, 0x938u, 0x30020000u);
				cam_wr(vfe, 0x948u, 0x3u);
				cam_wr(vfe, 0x94Cu, 0x001F003Fu);
				cam_wr(vfe, 0x950u, 0x30041084u);
				cam_wr(vfe, 0x960u, 0x00FF00FFu);
				cam_wr(vfe, 0x964u, 0x30020000u);
				cam_wr(vfe, 0x974u, 0x0000003Fu);
				cam_wr(vfe, 0x978u, 0x000000FFu);
				cam_wr(vfe, 0x97Cu, 0x0000001Fu);
				cam_wr(vfe, 0x980u, 0x000000FFu);
				cam_wr(vfe, 0x984u, 0x00FFFFFFu);
				cam_wr(vfe, 0x988u, 0x00000000u);
			}
			v = cam_rd(vfe, 0xCECu);
			cam_wr(vfe, 0xCECu, v | 0x2u);
			cam_wr(vfe, 0x4ACu, 0x1u);
			cam_wr(vfe, 0x80u, 0x1u);
			cam_wr(vfe, 0x5Cu, wmask);
			cam_wr(vfe, 0x60u, 0x91u);
			cam_wr(vfe, 0x58u, 1u);
			v = cam_rd(vfe, 0x47Cu);
			cam_wr(vfe, 0x47Cu, (v & ~0xC0u) | cmux);
			cam_wr(vfe, 0x478u, 0x4u);
			cam_wr(vfe, 0x478u, 0x1u);
			cam_wr(vfe, 0xC58u, 1u);
			cam_wr(vfe, 0x4ACu, 0x1u);

			for (i = 0; i < 300u; i++) {
				s0 = cam_rd(vfe, 0x6Cu);
				s1 = cam_rd(vfe, 0x70u);
				if (be_at == 0 && cam_rd(vfe, 0xC94u) != 0) {
					be_at = i + 1u;
				}
				if (s0 & 0x100u) {
					break;
				}
				cam_wait(1);
			}
			waited = i;
			pp0 = cam_rd(vfe, 0x338u);
			cam_wait(20);
			pp1 = cam_rd(vfe, 0x338u);
			be = cam_rd(vfe, 0xC94u);
			cam_wr(vfe, 0xC94u, be);
			be_clr = cam_rd(vfe, 0xC94u);
			cam_wait(5);
			be2 = cam_rd(vfe, 0xC94u);
			flush_dcache64((addr64_t)va, (unsigned)CAM_VFE_TC_SIZE, 0);
			ns = 0;
			nz = 0;
			no = 0;
			for (i = 0; i < CAM_VFE_TC_SIZE; i += 4u) {
				v = *(volatile uint32_t *)(va + i);
				if (v == 0xA5A5A5A5u) {
					ns++;
				} else if (v == 0u) {
					nz++;
				} else {
					no++;
				}
			}
			/* 1039: line consistency for the 64-byte line (16 words):
			 * compare every line with line 0 and line 1 (even/odd bayer
			 * rows of a vertical 8-color bar). */
			eq0 = 0;
			eq1 = 0;
			eqo = 0;
			for (l = 0; l < CAM_VFE_TC_LINES; l++) {
				m0 = 1;
				m1 = 1;
				for (w = 0; w < 16u; w++) {
					x = *(volatile uint32_t *)(va +
					    l * CAM_VFE_TC_PIXELS + 4u * w);
					y0 = *(volatile uint32_t *)(va + 4u * w);
					y1 = *(volatile uint32_t *)(va +
					    CAM_VFE_TC_PIXELS + 4u * w);
					if (x != y0) {
						m0 = 0;
					}
					if (x != y1) {
						m1 = 0;
					}
				}
				if (m0) {
					eq0++;
				}
				if (m1) {
					eq1++;
				}
				if (!m0 && !m1) {
					eqo++;
				}
			}
			printf("SWEET CAM: F2b[%u] %s: irq0 %08x irq1 %08x wait %u ms "
			    "bus@%u ms\n", pass, names[pass], s0, s1, waited, be_at);
			printf("SWEET CAM: F2b[%u] bus %08x clr %08x +5ms %08x viol "
			    "%08x camif %08x\n", pass, be, be_clr, be2,
			    cam_rd(vfe, 0x7Cu), cam_rd(vfe, 0x4A4u));
			printf("SWEET CAM: F2b[%u] vbif pnd %08x src %08x clkon %08x "
			    "halt %08x pp %08x->%08x\n", pass,
			    cam_rd(vbif, 0x190u), cam_rd(vbif, 0x194u),
			    cam_rd(vbif, 0x4u), cam_rd(vbif, 0x204u), pp0, pp1);
			printf("SWEET CAM: F2b[%u] sentinel %u zero %u other %u; "
			    "lines eq0 %u eq1 %u other %u\n", pass, ns, nz, no,
			    eq0, eq1, eqo);
			printf("SWEET CAM: F2b[%u] L0 %08x %08x %08x %08x L1 %08x "
			    "%08x %08x %08x\n", pass,
			    *(volatile uint32_t *)(va),
			    *(volatile uint32_t *)(va + 4),
			    *(volatile uint32_t *)(va + 8),
			    *(volatile uint32_t *)(va + 12),
			    *(volatile uint32_t *)(va + 64),
			    *(volatile uint32_t *)(va + 68),
			    *(volatile uint32_t *)(va + 72),
			    *(volatile uint32_t *)(va + 76));
			printf("SWEET CAM: F2b[%u] L2 %08x %08x %08x %08x L255 %08x "
			    "%08x %08x %08x\n", pass,
			    *(volatile uint32_t *)(va + 128),
			    *(volatile uint32_t *)(va + 132),
			    *(volatile uint32_t *)(va + 136),
			    *(volatile uint32_t *)(va + 140),
			    *(volatile uint32_t *)(va + 16320),
			    *(volatile uint32_t *)(va + 16324),
			    *(volatile uint32_t *)(va + 16328),
			    *(volatile uint32_t *)(va + 16332));
		}
	}
	printf("SWEET CAM: F2b: post smmu gfsr %08x cbfsr %08x cb0 fsr %08x "
	    "far %08x frsynra %08x\n",
	    cam_rd(smmu_mmss, CAM_SMMU_SGFSR),
	    cam_rd(smmu_mmss + CAM_SMMU_CB_BASE +
	    CAM_SMMU_CB_STRIDE * cam_smmu_cb, CAM_SMMU_CB_FSR),
	    cam_rd(smmu_mmss + CAM_SMMU_CB_BASE, CAM_SMMU_CB_FSR),
	    cam_rd(smmu_mmss + CAM_SMMU_CB_BASE, CAM_SMMU_CB_FAR),
	    cam_rd(smmu_mmss, CAM_SMMU_CBFRSYNRA(0)));

	cam_wr(vfe, 0xC58u, 0x2u);
	cam_wr(vfe, 0x478u, 0x6u);
	(void)cam_poll(vfe, 0x4A4u, 0x80000000u, 0x80000000u, 200);
	cam_wait(20);
	v = cam_rd(vfe, 0xCECu);
	cam_wr(vfe, 0xCECu, v & ~0x2u);
	/* Keep BIMC SMMU AHB/AXI clocks (0xe004/0xe008) on between captures so
	 * subsequent sensor switches keep the SMMU CB1 translation intact. */
	cam_branch_off(0x5024u);
	cam_branch_off(0x3c3cu);
	cam_branch_off(0x36bcu);
	cam_branch_off(0x36b8u);
	cam_branch_off(0x30d4u);
	cam_branch_off(0x30e4u);
	cam_branch_off(0x30b4u);
	cam_branch_off(0x30bcu);
	cam_branch_off(0x3704u);
	cam_branch_off(0x3720u);
	cam_branch_off(0x36a8u);
	cam_branch_off(0x3668u);
	v = cam_rd(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR);
	cam_wr(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR, v | CAM_GDSC_SW_COLLAPSE);
	cam_ahb_power_down();
	cam_domain_power_down();
	printf("SWEET CAM: F2b done\n");
}

/* 1040: F2c — CSID0 internal test generator -> ISPIF RDI0 -> VFE0 RDI0 ->
 * WM0 -> DRAM (the raw path public SDM660 bring-up notes proved
 * byte-exact). CSID0 at camss+0x30000 uses the CSID 3.5 map (HW
 * 0x50000000 = V50); ISPIF at camss+0x31000 (v3.0, VFE0 regs at +0x200,
 * RDI clk mux at camss+0x28). VFE RDI0: RDI_CFG0 0x46C = 0x7 (MIPI_EN |
 * RDI_EN), xbar 0x90 = 0xC00, frame-based WM0 (ADDR_CFG 2, BUFFER_CFG 2,
 * IMAGE_SIZE 0, UB 0/682), reg_update 0x4AC = 2 (RDI0). Start ISPIF
 * INTF_CMD_0 = 0xFFFFFDFF (RDI0 CID0 frame boundary), then CSID TG_CTRL
 * 0xA8 = 0x00A06437. TG: 256 bytes/line x 64 lines = 16 KB, DT 0x2B RAW10,
 * decode 10-bit -> 0x23, payload mode 0, h/v blank 0x3ff/0x7f (mainline
 * TG defaults, slower line rate). */
#define CAM_ISPIF_OFF           0x00031000u
#define CAM_ISPIF_RST_CMD       0x0008u
#define CAM_ISPIF_RST_MASK      0xFE7F1FFFu
#define CAM_ISPIF_IRQ_GCLR      0x001cu
#define CAM_ISPIF_VFE0_CTRL0    0x0200u
#define CAM_ISPIF_VFE0_MASK0    0x0208u
#define CAM_ISPIF_VFE0_MASK1    0x020cu
#define CAM_ISPIF_VFE0_MASK2    0x0210u
#define CAM_ISPIF_VFE0_STAT0    0x021cu
#define CAM_ISPIF_VFE0_STAT1    0x0220u
#define CAM_ISPIF_VFE0_STAT2    0x0224u
#define CAM_ISPIF_VFE0_CLR0     0x0230u
#define CAM_ISPIF_VFE0_INSEL    0x0244u
#define CAM_ISPIF_VFE0_CMD0     0x0248u
#define CAM_ISPIF_VFE0_CMD1     0x024cu
#define CAM_ISPIF_VFE0_PIXCID0  0x0254u
#define CAM_ISPIF_VFE0_RDICID0  0x0264u
#define CAM_ISPIF_VFE0_RDICID1  0x0268u
#define CAM_ISPIF_VFE0_RDICID2  0x026cu
#define CAM_ISPIF_VFE0_PIXCROP0 0x0288u
#define CAM_ISPIF_VFE0_RDISTAT0 0x02d0u
#define CAM_F2C_SIZE            0x4000u

#define CAM_F2C_BUF 0x10000u
#define CAM_F2C_SLOT 0x8000u

static void
cam_f2c(void)
{
	vm_offset_t va = 0, ispif, csid;
	uint64_t pa = 0;
	ppnum_t pn;
	uint32_t v, s0 = 0, s1 = 0, pp0 = 0, pp1 = 0, ns = 0, nz = 0, no = 0;
	uint32_t bpl = 1600u, lines = 10u, ubv, sg;
	unsigned pass, i, waited;

	printf("SWEET CAM: F2c: CSID0 TG -> ISPIF RDI0 -> VFE0 RDI0 -> WM0\n");
	if (cam_domain_power_up() != 0) {
		printf("SWEET CAM: F2c: camss_top did not come up\n");
		return;
	}
	cam_ahb_power_up();
	v = cam_rd(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR);
	if ((v & CAM_GDSC_SW_COLLAPSE) != 0 || (v & CAM_GDSC_PWR_ON) == 0) {
		cam_wr(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR,
		    v & ~CAM_GDSC_SW_COLLAPSE);
		(void)cam_poll(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR,
		    CAM_GDSC_PWR_ON, CAM_GDSC_PWR_ON, 20);
	}
	cam_vfe_clk_576();
	cam_rcg_on(CAM_MMCC_VFE0_CLK_SRC, CAM_CFG_VFE0_576MHZ);
	cam_rcg_on(CAM_MMCC_CSI0_CLK_SRC, CAM_CFG_CSI0_200MHZ);
	(void)cam_branch_on(0x3668u);   /* vfe0_ahb */
	(void)cam_branch_on(0x36a8u);   /* vfe0 */
	(void)cam_branch_on(0x3720u);   /* vfe0_stream */
	(void)cam_branch_on(0x3704u);   /* csi_vfe0 */
	(void)cam_branch_on(0x30bcu);   /* csi0_ahb */
	(void)cam_branch_on(0x30b4u);   /* csi0 */
	(void)cam_branch_on(0x30e4u);   /* csi0_pix */
	(void)cam_branch_on(0x30d4u);   /* csi0_rdi */
	(void)cam_branch_on(0x3730u);   /* cphy_csid0 */
	(void)cam_branch_on(0x36b8u);
	(void)cam_branch_on(0x36bcu);
	(void)cam_branch_on(0x3c3cu);
	(void)cam_branch_on(0x5024u);
	(void)cam_branch_on(0xe004u);
	(void)cam_branch_on(0xe008u);
	if (camss == 0) {
		camss = ml_io_map(CAM_CAMSS_PA, CAM_CAMSS_SIZE);
	}
	if (vfe == 0) {
		vfe = ml_io_map(CAM_VFE0_PA, CAM_VFE0_SIZE);
	}
	if (vbif == 0) {
		vbif = ml_io_map(CAM_VFE_VBIF_PA, CAM_VFE_VBIF_SIZE);
	}
	if (smmu_mmss == 0) {
		smmu_mmss = ml_io_map(CAM_SMMU_PA, CAM_SMMU_SIZE);
	}
	if (camss == 0 || vfe == 0 || vbif == 0 || smmu_mmss == 0) {
		printf("SWEET CAM: F2c: map failed\n");
		return;
	}
	if (cam_smmu_cb == 0) {
		cam_smmu_vfe_translate();
	}
	printf("SWEET CAM: F2c: using SMMU cb %u\n", cam_smmu_cb);
	sg = cam_rd(smmu_mmss, 0x48u);
	printf("SWEET CAM: F2c: pre sgfsr %08x g0-2 %08x %08x %08x scr0 %08x\n",
	    sg, cam_rd(smmu_mmss, 0x50u), cam_rd(smmu_mmss, 0x54u),
	    cam_rd(smmu_mmss, 0x58u), cam_rd(smmu_mmss, 0x0u));
	cam_wait(100);
	if (kmem_alloc_contig(kernel_map, &va, CAM_F2C_BUF, PAGE_MASK, 0, 0,
	    KMA_DATA | KMA_ZERO | KMA_PERMANENT, VM_KERN_MEMORY_IOKIT) !=
	    KERN_SUCCESS) {
		printf("SWEET CAM: F2c: contiguous buffer failed\n");
		return;
	}
	pn = pmap_find_phys(kernel_pmap, (addr64_t)va);
	if (pn == 0) {
		printf("SWEET CAM: F2c: no phys for the buffer\n");
		return;
	}
	pa = ptoa_64(pn);
	printf("SWEET CAM: F2c: buffer pa %#llx size %u\n",
	    (unsigned long long)pa, CAM_F2C_BUF);

	csid = camss + CAM_CSID0_OFF;
	ispif = camss + CAM_ISPIF_OFF;

	/* 1045: A6L's passing fixed mode (a6l_wm=6) allocates TWO distinct
	 * ping/pong buffers of PAGE_ALIGN(2 * frame) bytes each (32 KB for the
	 * 16000-byte frame) and programs max = addr + that full size, NOT
	 * addr + frame. 1045 uses 64 KB: ping pa / max pa+0x8000, pong
	 * pa+0x8000 / max pa+0x10000. Pass 0 UB depth 682 (mainline 0x2aa),
	 * pass 1 UB 192-1 (vendor RDI). */
	for (pass = 0; pass < 2u; pass++) {
		ubv = pass == 0u ? 682u : (192u - 1u);
		for (i = 0; i < CAM_F2C_BUF; i += 4u) {
			*(volatile uint32_t *)(va + i) = 0xA5A5A5A5u;
		}
		flush_dcache64((addr64_t)va, (unsigned)CAM_F2C_BUF, 0);

		cam_wr(csid, 0x10u, 0x7FFFu);
		for (i = 0; i < 200u; i++) {
			if (cam_rd(csid, 0x6Cu) & (1u << 11)) {
				break;
			}
			cam_wait(1);
		}
		cam_wr(csid, 0x68u, 0x0u);
		cam_wr(csid, 0x64u, cam_rd(csid, 0x6Cu));
		cam_wr(csid, 0x04u, 0x32103u);
		cam_wr(csid, 0x08u, 0x9u);
		cam_wr(csid, 0x14u, 0x2Bu);
		cam_wr(csid, 0x24u, 0x23u);
		cam_wr(csid, 0xACu, (0x7Fu << 24) | (0x3FFu << 13));
		cam_wr(csid, 0xB4u, ((bpl & 0x1FFFu) << 16) |
		    (lines & 0x1FFFu));
		cam_wr(csid, 0xB8u, 0x2Bu);
		cam_wr(csid, 0xBCu, 0x0u);

		cam_wr(ispif, CAM_ISPIF_RST_CMD, CAM_ISPIF_RST_MASK);
		for (i = 0; i < 200u; i++) {
			if (cam_rd(ispif, CAM_ISPIF_VFE0_STAT0) & (1u << 27)) {
				break;
			}
			cam_wait(1);
		}
		cam_wr(ispif, CAM_ISPIF_VFE0_CTRL0, 1u << 6);
		cam_wr(ispif, CAM_ISPIF_VFE0_MASK0, 0u);
		cam_wr(ispif, CAM_ISPIF_VFE0_MASK1, 0u);
		cam_wr(ispif, CAM_ISPIF_VFE0_MASK2, 0u);
		cam_wr(ispif, CAM_ISPIF_VFE0_CLR0, 0xFFFFFFFFu);
		cam_wr(ispif, CAM_ISPIF_VFE0_CLR0 + 4u, 0xFFFFFFFFu);
		cam_wr(ispif, CAM_ISPIF_VFE0_CLR0 + 8u, 0xFFFFFFFFu);
		cam_wr(ispif, CAM_ISPIF_VFE0_INSEL, 0u);
		cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xAAAAAAAAu);
		cam_wr(ispif, CAM_ISPIF_VFE0_CMD1, 0xAAAAAAAAu);
		cam_wr(ispif, CAM_ISPIF_VFE0_PIXCID0, 0u);
		cam_wr(ispif, CAM_ISPIF_VFE0_PIXCID0 + 4u, 0u);
		cam_wr(ispif, CAM_ISPIF_VFE0_RDICID0, 0u);
		cam_wr(ispif, CAM_ISPIF_VFE0_RDICID1, 0u);
		cam_wr(ispif, CAM_ISPIF_VFE0_RDICID2, 0u);
		cam_wr(ispif, CAM_ISPIF_VFE0_PIXCROP0, 0u);
		cam_wr(ispif, CAM_ISPIF_VFE0_PIXCROP0 + 4u, 0u);
		cam_wr(ispif, CAM_ISPIF_IRQ_GCLR, 0x1u);
		v = cam_rd(camss, 0x28u);
		cam_wr(camss, 0x28u, v & ~0xFu);
		v = cam_rd(ispif, CAM_ISPIF_VFE0_INSEL);
		cam_wr(ispif, CAM_ISPIF_VFE0_INSEL, v & ~(3u << 4));
		cam_wr(ispif, CAM_ISPIF_VFE0_RDICID0, 1u);
		cam_wr(ispif, CAM_ISPIF_VFE0_MASK0, 0x0A493249u);
		cam_wr(ispif, CAM_ISPIF_VFE0_MASK1, 0x02493249u);
		cam_wr(ispif, CAM_ISPIF_VFE0_MASK2, 0x00001249u);
		cam_wr(ispif, CAM_ISPIF_IRQ_GCLR, 0x1u);

		cam_wr(vfe, 0x18u, 0x3F7u);
		cam_wait(10);
		cam_wr(vfe, 0x64u, 0xFFFFFFFFu);
		cam_wr(vfe, 0x68u, 0xFFFFFFFFu);
		cam_wr(vfe, 0x58u, 1u);
		cam_wr(vfe, 0x84u, 0x101u);
		cam_wr(vfe, 0x400u, 0x0u);
		cam_wr(vbif, 0x124u, 0x3u);
		cam_wr(vbif, 0xacu, 0x40u);
		cam_wr(vbif, 0xd0u, 0x1010u);
		for (i = 0; i < 8u; i++) {
			cam_wr(vfe, 0x404u + 4u * i, cam_vfe_qos[i]);
		}
		for (i = 0; i < 17u; i++) {
			cam_wr(vfe, 0x424u + 4u * i, cam_vfe_ds[i]);
		}
		cam_wr(vfe, 0x3Cu, 0x1u);
		cam_wr(vfe, 0xA0u + 0x04u, (uint32_t)pa);
		cam_wr(vfe, 0xA0u + 0x08u, (uint32_t)(pa + CAM_F2C_SLOT));
		cam_wr(vfe, 0xA0u + 0x0Cu, (uint32_t)(pa + CAM_F2C_SLOT));
		cam_wr(vfe, 0xA0u + 0x10u, (uint32_t)(pa + 2u * CAM_F2C_SLOT));
		cam_wr(vfe, 0xA0u + 0x14u, 0x2u);
		cam_wr(vfe, 0xA0u + 0x1Cu, 0x0u);
		cam_wr(vfe, 0xA0u + 0x20u, 0x2u);
		cam_wr(vfe, 0xA0u + 0x24u, 0x1u);
		cam_wr(vfe, 0xA0u + 0x28u, 0xFFFFFFFFu);
		cam_wr(vfe, 0xA0u + 0x18u, ubv);
		for (i = 1u; i < 7u; i++) {
			cam_wr(vfe, 0xA0u + 0x2Cu * i + 0x18u, 0x0u);
		}
		cam_wr(vfe, 0x90u, 0xC00u);
		cam_wr(vfe, 0x46Cu, 0x7u);
		cam_wr(vfe, 0x5Cu, 0x80000120u);
		cam_wr(vfe, 0x60u, 0x20000380u);
		cam_wr(vfe, 0x58u, 1u);
		v = cam_rd(vfe, 0xCECu);
		cam_wr(vfe, 0xCECu, v | 0x2u);
		cam_wr(vfe, 0x80u, 0x1u);
		cam_wr(vfe, 0x4ACu, 0x2u);

		cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xFFFFFDFFu);
		cam_wr(csid, 0xA8u, 0x00A06437u);

		s0 = 0;
		s1 = 0;
		for (i = 0; i < 200u; i++) {
			s0 = cam_rd(vfe, 0x6Cu);
			s1 = cam_rd(vfe, 0x70u);
			if (s0 & 0x100u) {
				break;
			}
			cam_wait(1);
		}
		waited = i;
		pp0 = cam_rd(vfe, 0x338u);
		cam_wait(20);
		pp1 = cam_rd(vfe, 0x338u);
		flush_dcache64((addr64_t)va, (unsigned)CAM_F2C_BUF, 0);
		ns = 0;
		nz = 0;
		no = 0;
		for (i = 0; i < CAM_F2C_BUF; i += 4u) {
			v = *(volatile uint32_t *)(va + i);
			if (v == 0xA5A5A5A5u) {
				ns++;
			} else if (v == 0u) {
				nz++;
			} else {
				no++;
			}
		}
		printf("SWEET CAM: F2c[%u] ub %u: irq0 %08x irq1 %08x wait %u; "
		    "sentinel %u zero %u other %u (of %u)\n", pass, ubv + 1u,
		    s0, s1, waited, ns, nz, no, CAM_F2C_BUF / 4u);
		printf("SWEET CAM: F2c[%u] ping %08x %08x %08x %08x pong %08x "
		    "%08x %08x %08x\n", pass,
		    *(volatile uint32_t *)(va),
		    *(volatile uint32_t *)(va + 4),
		    *(volatile uint32_t *)(va + 8),
		    *(volatile uint32_t *)(va + 12),
		    *(volatile uint32_t *)(va + CAM_F2C_SLOT),
		    *(volatile uint32_t *)(va + CAM_F2C_SLOT + 4),
		    *(volatile uint32_t *)(va + CAM_F2C_SLOT + 8),
		    *(volatile uint32_t *)(va + CAM_F2C_SLOT + 12));
		printf("SWEET CAM: F2c[%u] bus %08x pp %08x->%08x 338 %08x viol "
		    "%08x\n", pass, cam_rd(vfe, 0xC94u), pp0, pp1,
		    cam_rd(vfe, 0x338u), cam_rd(vfe, 0x7Cu));
		printf("SWEET CAM: F2c[%u] wm a4 %08x a8 %08x ac %08x b0 %08x "
		    "b8 %08x\n", pass, cam_rd(vfe, 0xA4u),
		    cam_rd(vfe, 0xA8u), cam_rd(vfe, 0xACu),
		    cam_rd(vfe, 0xB0u), cam_rd(vfe, 0xB8u));
		printf("SWEET CAM: F2c[%u] smmu sgfsr %08x g0-2 %08x %08x %08x "
		    "scr0 %08x\n", pass, cam_rd(smmu_mmss, 0x48u),
		    cam_rd(smmu_mmss, 0x50u), cam_rd(smmu_mmss, 0x54u),
		    cam_rd(smmu_mmss, 0x58u), cam_rd(smmu_mmss, 0x0u));
		printf("SWEET CAM: F2c[%u] cb1 fsr %08x far %08x fsynr %08x frs0 %08x\n",
		    pass,
		    cam_rd(smmu_mmss + CAM_SMMU_CB_BASE + CAM_SMMU_CB_STRIDE, 0x58u),
		    cam_rd(smmu_mmss + CAM_SMMU_CB_BASE + CAM_SMMU_CB_STRIDE, 0x60u),
		    cam_rd(smmu_mmss + CAM_SMMU_CB_BASE + CAM_SMMU_CB_STRIDE, 0x68u),
		    cam_rd(smmu_mmss, CAM_SMMU_CBFRSYNRA(0)));
		cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xFFFFFCFFu);
		cam_wr(csid, 0xA8u, 0x00A06436u);
		v = cam_rd(vfe, 0xCECu);
		cam_wr(vfe, 0xCECu, v & ~0x2u);
	}

	/* Keep BIMC SMMU AHB/AXI clocks (0xe004/0xe008) on between captures so
	 * subsequent sensor switches keep the SMMU CB1 translation intact. */
	cam_branch_off(0x5024u);
	cam_branch_off(0x3c3cu);
	cam_branch_off(0x36bcu);
	cam_branch_off(0x36b8u);
	cam_branch_off(0x3730u);
	cam_branch_off(0x30d4u);
	cam_branch_off(0x30e4u);
	cam_branch_off(0x30b4u);
	cam_branch_off(0x30bcu);
	cam_branch_off(0x3704u);
	cam_branch_off(0x3720u);
	cam_branch_off(0x36a8u);
	cam_branch_off(0x3668u);
	v = cam_rd(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR);
	cam_wr(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR, v | CAM_GDSC_SW_COLLAPSE);
	cam_ahb_power_down();
	cam_domain_power_down();
	printf("SWEET CAM: F2c done\n");
}

/*
 * 1012: read the SPMI arbiter version from a helper thread at a chosen
 * moment, before the probe touches anything. A stalled read loses only this
 * thread; the rest of the system (and the main camera thread) keeps running.
 */
static void
cam_spmi_vantage_thread(__unused void *arg, __unused wait_result_t wr)
{
	uint32_t at = (uint32_t)(uintptr_t)arg;
	vm_offset_t core;

	printf("SWEET CAM: vantage %u s: started\n", at);
	cam_wait(at * 1000);
	printf("SWEET CAM: vantage %u s: mapping the SPMI core\n", at);
	core = ml_io_map(CAM_SPMI_CORE_PA, 0x1000);
	if (core == 0) {
		printf("SWEET CAM: vantage %u s: map failed\n", at);
		return;
	}
	printf("SWEET CAM: vantage %u s: reading the arbiter\n", at);
	printf("SWEET CAM: vantage %u s: arbiter %#x\n", at, cam_rd(core, 0));
	printf("SWEET CAM: vantage %u s: done\n", at);
}

static void
cam_spmi_vantage_start(const char *name)
{
	uint32_t at = 0;
	thread_t thread;

	if (!PE_parse_boot_argn(name, &at, sizeof(at))) {
		return;
	}
	printf("SWEET CAM: %s=%u s\n", name, at);
	if (kernel_thread_start(cam_spmi_vantage_thread,
	    (void *)(uintptr_t)at, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}


/* 1049: F3a — S5K5E8 (camera@0, 7-bit I2C 0x18) register probe + write
 * test + CSIPHY0 clock/status check while streaming test pattern. */
#define CAM_S5K5E8_ADDR         0x18u
#define CAM_MMCC_CSIPHY_SRC     0x3800u
#define CAM_MMCC_CSIPHY0_TIMER  0x3000u
#define CAM_MMCC_CSIPHY0_CBCR   0x3740u

static int
cam_i2c_rd8(uint8_t addr, uint16_t reg, uint8_t *val)
{
	uint8_t buf[2];

	buf[0] = (uint8_t)(reg >> 8);
	buf[1] = (uint8_t)(reg & 0xffu);
	return cam_i2c_xfer(addr, buf, 2, val, 1);
}

static int
cam_i2c_wr8(uint8_t addr, uint16_t reg, uint8_t val)
{
	uint8_t buf[3];

	buf[0] = (uint8_t)(reg >> 8);
	buf[1] = (uint8_t)(reg & 0xffu);
	buf[2] = val;
	return cam_i2c_xfer(addr, buf, 3, NULL, 0);
}

static void
cam_f3a_dump_range(const char *tag, uint16_t start, unsigned count)
{
	uint8_t v[16];
	unsigned i;

	if (count > 16u) {
		count = 16u;
	}
	printf("SWEET CAM: F3a: %s %04x:", tag, start);
	for (i = 0; i < count; i++) {
		v[i] = 0;
		if (cam_i2c_rd8(CAM_S5K5E8_ADDR, (uint16_t)(start + i),
		    &v[i]) == 0) {
			printf(" %02x", v[i]);
		} else {
			printf(" --");
		}
	}
	printf("\n");
}

static void
cam_f3a(void)
{
	uint8_t id0 = 0, id1 = 0, rev = 0, ms = 0, tp0 = 0, tp1 = 0;
	uint32_t v;

	printf("SWEET CAM: F3a: S5K5E8 probe + CSIPHY0 status\n");
	if (cam_f1_rails_up() != 0) {
		printf("SWEET CAM: F3a: rails_up failed\n");
		return;
	}
	if (cam_i2c_take() != 0) {
		printf("SWEET CAM: F3a: i2c_take failed\n");
		cam_i2c_give();
		cam_f1_rails_down();
		return;
	}
	if (cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x0000u, &id0) != 0 ||
	    cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x0001u, &id1) != 0) {
		printf("SWEET CAM: F3a: S5K5E8 0x18 did not answer\n");
		cam_i2c_give();
		cam_f1_rails_down();
		return;
	}
	(void)cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x0002u, &rev);
	printf("SWEET CAM: F3a: S5K5E8 id %02x%02x rev %02x\n", id0, id1, rev);

	cam_f3a_dump_range("ctrl", 0x0100u, 6);
	cam_f3a_dump_range("fmt ", 0x0112u, 4);
	cam_f3a_dump_range("pll ", 0x0300u, 16);
	cam_f3a_dump_range("size", 0x0340u, 16);
	cam_f3a_dump_range("tp  ", 0x0600u, 4);
	cam_f3a_dump_range("3400", 0x3400u, 4);
	cam_f3a_dump_range("3c10", 0x3c10u, 8);

	/* Test writes: standby, colour-bar TP (0x0601=2), stream on (0x0100=1). */
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0100u, 0x00u);
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0600u, 0x00u);
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0601u, 0x02u);
	(void)cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x0600u, &tp0);
	(void)cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x0601u, &tp1);
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0100u, 0x01u);
	cam_wait(50);
	(void)cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x0100u, &ms);
	printf("SWEET CAM: F3a: wrote tp=%02x%02x stream=%02x\n", tp0, tp1, ms);

	/* Power CAMSS AHB + CSIPHY0 clocks and inspect CSIPHY0 status. */
	if (cam_domain_power_up() == 0) {
		cam_ahb_power_up();
		cam_rcg_on(CAM_MMCC_CSIPHY_SRC, CAM_CFG_CSI0_200MHZ);
		cam_rcg_on(CAM_MMCC_CSIPHY0_TIMER, CAM_CFG_CSI0_200MHZ);
		(void)cam_branch_on(CAM_MMCC_CSIPHY0_CBCR);
		printf("SWEET CAM: F3a: csiphy_src %08x/%08x timer %08x/%08x cbcr %08x\n",
		    cam_rd(mmcc, CAM_MMCC_CSIPHY_SRC),
		    cam_rd(mmcc, CAM_MMCC_CSIPHY_SRC + 4u),
		    cam_rd(mmcc, CAM_MMCC_CSIPHY0_TIMER),
		    cam_rd(mmcc, CAM_MMCC_CSIPHY0_TIMER + 4u),
		    cam_rd(mmcc, CAM_MMCC_CSIPHY0_CBCR));
		if (csiphy == 0) {
			csiphy = ml_io_map(CAM_CSIPHY_PA, CAM_CSIPHY_SIZE);
		}
		if (csiphy != 0) {
			printf("SWEET CAM: F3a: phy0 pre c5 %08x c6 %08x st %08x %08x %08x %08x\n",
			    cam_rd(csiphy, 0x814u), cam_rd(csiphy, 0x818u),
			    cam_rd(csiphy, 0x8b0u), cam_rd(csiphy, 0x8b4u),
			    cam_rd(csiphy, 0x8b8u), cam_rd(csiphy, 0x8bcu));
			/* Unmask IRQ, clear, enable PWRDN_B + clk + data0/1. */
			cam_wr(csiphy, 0x818u, 0x1u);
			cam_wr(csiphy, 0x814u, 0x85u); /* clk(7) | d0(0) | d1(2) */
			cam_wait(20);
			printf("SWEET CAM: F3a: phy0 post c5 %08x c6 %08x st %08x %08x %08x %08x\n",
			    cam_rd(csiphy, 0x814u), cam_rd(csiphy, 0x818u),
			    cam_rd(csiphy, 0x8b0u), cam_rd(csiphy, 0x8b4u),
			    cam_rd(csiphy, 0x8b8u), cam_rd(csiphy, 0x8bcu));
			v = cam_rd(csiphy, 0x818u);
			cam_wr(csiphy, 0x814u, 0x0u);
			cam_wr(csiphy, 0x818u, v & ~0x1u);
		}
		cam_branch_off(0x3748u);
	cam_branch_off(0x3744u);
	cam_branch_off(0x3024u);
	cam_branch_off(CAM_MMCC_CSIPHY0_CBCR);
		cam_ahb_power_down();
		cam_domain_power_down();
	}

	/* Clean stop. */
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0100u, 0x00u);
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0601u, 0x00u);
	cam_i2c_give();
	cam_f1_rails_down();
	printf("SWEET CAM: F3a done\n");
}


/* 1051: F3b — real S5K5E8 -> CSIPHY0 -> CSID0 -> ISPIF RDI0 -> VFE0 RDI0
 * -> WM0 -> SMMU CB1 -> DRAM. Reuses the verified F2c RDI0/WM0 setup with
 * CSID0 in sensor mode (TG off) and CSIPHY0 v3.5 2-lane D-PHY init from
 * msm_csiphy_3_5_hwreg.h (lane0 +0x000, lane1 +0x200, clk +0x700). */
#define CAM_F3B_BUF             0x100000u
#define CAM_F3B_SLOT            0x080000u


static const struct {
	uint16_t reg;
	uint8_t val;
} cam_csiphy_v35_cmn[] = {
	{ 0x188u, 0x7Fu }, { 0x18Cu, 0x7Fu }, { 0x190u, 0x00u },
	{ 0x104u, 0x06u }, { 0x108u, 0x00u }, { 0x10Cu, 0x00u },
	{ 0x114u, 0x20u }, { 0x118u, 0x3Eu }, { 0x11Cu, 0x41u },
	{ 0x120u, 0x41u }, { 0x124u, 0x7Fu }, { 0x128u, 0x00u },
	{ 0x12Cu, 0x00u }, { 0x130u, 0x01u }, { 0x134u, 0x00u },
	{ 0x138u, 0x00u }, { 0x13Cu, 0x10u }, { 0x140u, 0x01u },
	{ 0x144u, 0x32u }, { 0x148u, 0xFEu }, { 0x14Cu, 0x01u },
	{ 0x154u, 0x00u }, { 0x15Cu, 0x23u }, { 0x160u, 0x02u },
	{ 0x164u, 0x50u }, { 0x168u, 0x70u }, { 0x16Cu, 0x17u },
	{ 0x170u, 0x41u }, { 0x174u, 0x41u }, { 0x178u, 0x3Eu },
	{ 0x17Cu, 0x00u }, { 0x180u, 0x00u }, { 0x184u, 0x7Fu },
	{ 0x1CCu, 0x10u },
};

static void
cam_csiphy0_lane_2ph(vm_offset_t p, uint32_t off, uint32_t settle, int is_clk)
{
	cam_wr(p, off + 0x08u, settle & 0xFFu);   /* cfg2: settle_cnt */
	cam_wr(p, off + 0x2Cu, 0x01u);            /* cfg6 */
	cam_wr(p, off + 0x30u, 0x02u);            /* cfg7 */
	cam_wr(p, off + 0x34u, 0x03u);            /* cfg8 */
	cam_wr(p, off + 0x38u, 0x01u);            /* cfg9 */
	cam_wr(p, off + 0x3Cu, 0xB8u);            /* ctrl15: SOT symbol */
	cam_wr(p, off + 0x00u, is_clk ? 0xC0u : 0xD7u);
	cam_wr(p, off + 0x04u, 0x08u);            /* cfg1 */
	cam_wr(p, off + 0x0Cu, 0xA5u);            /* cfg4: T_HS_CLK_MISS_660 */
	cam_wr(p, off + 0x10u, 0x52u);            /* cfg5: HS_REC_EQ */
	cam_wr(p, off + 0x14u, 0x00u);            /* ctrl14 */
	cam_wr(p, off + 0x1Cu, 0x0Au);            /* test_imp */
	cam_wr(p, off + 0x28u, is_clk ? 0x04u : 0x00u);
}

static void
cam_csiphy0_cfg_variant(vm_offset_t p, uint32_t stride, uint32_t ctrl5,
    uint32_t ctrl7, uint32_t settle)
{
	cam_wr(p, 0x800u, 0x1u);
	cam_wait(6);
	cam_wr(p, 0x800u, 0x0u);
	cam_wr(p, 0x814u, 0x0u);
	cam_wr(p, 0x818u, 0x1u);                  /* ctrl6: PWRDN_B */
	cam_wr(p, 0x81Cu, ctrl7);                 /* ctrl7: 0x02 or 0x06 */
	cam_csiphy0_lane_2ph(p, 0x000u, settle, 0);
	cam_csiphy0_lane_2ph(p, stride, settle, 0);
	cam_csiphy0_lane_2ph(p, 0x700u, settle, 1);
	cam_wr(p, 0x814u, ctrl5);
	for (unsigned k = 0; k < 11u; k++) {
		cam_wr(p, 0x858u + 4u * k, 0xFFu);
	}
	cam_wr(p, 0x828u, 0x01u);
	cam_wait(1);
	cam_wr(p, 0x828u, 0x00u);
}

static void
cam_csiphy0_start_2lane(vm_offset_t p, uint32_t settle)
{
	cam_csiphy0_cfg_variant(p, 0x200u, 0x85u, 0x02u, settle);
}

static void
cam_csiphy0_start_4lane(vm_offset_t p, uint32_t settle)
{
	cam_wr(p, 0x800u, 0x1u);
	cam_wait(6);
	cam_wr(p, 0x800u, 0x0u);
	cam_wr(p, 0x814u, 0x0u);
	cam_wr(p, 0x818u, 0x1u);                  /* ctrl6: PWRDN_B */
	cam_wr(p, 0x81Cu, 0x02u);                 /* ctrl7 */
	cam_csiphy0_lane_2ph(p, 0x000u, settle, 0);
	cam_csiphy0_lane_2ph(p, 0x200u, settle, 0);
	cam_csiphy0_lane_2ph(p, 0x400u, settle, 0);
	cam_csiphy0_lane_2ph(p, 0x600u, settle, 0);
	cam_csiphy0_lane_2ph(p, 0x700u, settle, 1);
	cam_wr(p, 0x814u, 0xD5u);                 /* clk + lanes 0..3 */
	for (unsigned k = 0; k < 11u; k++) {
		cam_wr(p, 0x858u + 4u * k, 0xFFu);
	}
	cam_wr(p, 0x828u, 0x01u);
	cam_wait(1);
	cam_wr(p, 0x828u, 0x00u);
}

/* 1054: official register tables extracted from
 * libmmcamera_lavender_s5k5e8_ofilm_i.so (Redmi Note 7 lavender). */
struct cam_s5k_reg {
	uint16_t reg;
	uint8_t val;
	uint8_t delay;
};

static const struct cam_s5k_reg cam_s5k5e8_init[] = {
	{ 0x3906u, 0x7eu, 0u }, { 0x3c01u, 0x0fu, 0u }, { 0x3c14u, 0x00u, 0u },
	{ 0x3235u, 0x08u, 0u }, { 0x3063u, 0x2eu, 0u }, { 0x307au, 0x10u, 0u },
	{ 0x307bu, 0x0eu, 0u }, { 0x3079u, 0x20u, 0u }, { 0x3070u, 0x05u, 0u },
	{ 0x3067u, 0x06u, 0u }, { 0x3071u, 0x62u, 0u }, { 0x3203u, 0x43u, 0u },
	{ 0x3205u, 0x43u, 0u }, { 0x320bu, 0x42u, 0u }, { 0x3007u, 0x00u, 0u },
	{ 0x3008u, 0x14u, 0u }, { 0x3020u, 0x58u, 0u }, { 0x300du, 0x34u, 0u },
	{ 0x300eu, 0x17u, 0u }, { 0x3021u, 0x02u, 0u }, { 0x3010u, 0x59u, 0u },
	{ 0x3002u, 0x01u, 0u }, { 0x3005u, 0x01u, 0u }, { 0x3008u, 0x04u, 0u },
	{ 0x300fu, 0x70u, 0u }, { 0x3010u, 0x69u, 0u }, { 0x3017u, 0x10u, 0u },
	{ 0x3019u, 0x19u, 0u }, { 0x300cu, 0x62u, 0u }, { 0x3064u, 0x10u, 0u },
	{ 0x3c08u, 0x0eu, 0u }, { 0x3c09u, 0x10u, 0u }, { 0x3c31u, 0x0du, 0u },
	{ 0x3c32u, 0xacu, 0u }, { 0x3929u, 0x07u, 0u }, { 0x3931u, 0x02u, 0u },
	{ 0x392fu, 0x01u, 0u }, { 0x3930u, 0x80u, 0u },
};

static const struct cam_s5k_reg cam_ov13855_init[] = {
	{ 0x0103u, 0x01u, 5u },
	{ 0x0300u, 0x02u, 0u },
	{ 0x0301u, 0x00u, 0u },
	{ 0x0302u, 0x5au, 0u },
	{ 0x0303u, 0x00u, 0u },
	{ 0x0304u, 0x00u, 0u },
	{ 0x0305u, 0x01u, 0u },
	{ 0x030bu, 0x06u, 0u },
	{ 0x030cu, 0x02u, 0u },
	{ 0x030du, 0x88u, 0u },
	{ 0x0312u, 0x11u, 0u },
	{ 0x3022u, 0x01u, 0u },
	{ 0x3012u, 0x40u, 0u },
	{ 0x3013u, 0x72u, 0u },
	{ 0x3016u, 0x72u, 0u },
	{ 0x301bu, 0xf0u, 0u },
	{ 0x301fu, 0xd0u, 0u },
	{ 0x3106u, 0x15u, 0u },
	{ 0x3107u, 0x23u, 0u },
	{ 0x3500u, 0x00u, 0u },
	{ 0x3501u, 0x80u, 0u },
	{ 0x3502u, 0x00u, 0u },
	{ 0x3508u, 0x02u, 0u },
	{ 0x3509u, 0x00u, 0u },
	{ 0x350au, 0x00u, 0u },
	{ 0x350eu, 0x00u, 0u },
	{ 0x3510u, 0x00u, 0u },
	{ 0x3511u, 0x02u, 0u },
	{ 0x3512u, 0x00u, 0u },
	{ 0x3600u, 0x2bu, 0u },
	{ 0x3601u, 0x52u, 0u },
	{ 0x3602u, 0x60u, 0u },
	{ 0x3612u, 0x05u, 0u },
	{ 0x3613u, 0xa4u, 0u },
	{ 0x3620u, 0x80u, 0u },
	{ 0x3621u, 0x10u, 0u },
	{ 0x3622u, 0x30u, 0u },
	{ 0x3624u, 0x1cu, 0u },
	{ 0x3640u, 0x10u, 0u },
	{ 0x3641u, 0x50u, 0u },
	{ 0x3660u, 0x04u, 0u },
	{ 0x3661u, 0x80u, 0u },
	{ 0x3662u, 0x12u, 0u },
	{ 0x3664u, 0x73u, 0u },
	{ 0x3665u, 0xa7u, 0u },
	{ 0x366eu, 0xffu, 0u },
	{ 0x366fu, 0xf4u, 0u },
	{ 0x3674u, 0x00u, 0u },
	{ 0x3679u, 0x0cu, 0u },
	{ 0x367fu, 0x01u, 0u },
	{ 0x3680u, 0x0cu, 0u },
	{ 0x3681u, 0x50u, 0u },
	{ 0x3682u, 0x50u, 0u },
	{ 0x3683u, 0xa9u, 0u },
	{ 0x3684u, 0xa9u, 0u },
	{ 0x3706u, 0x40u, 0u },
	{ 0x3709u, 0x5fu, 0u },
	{ 0x3714u, 0x24u, 0u },
	{ 0x371au, 0x3eu, 0u },
	{ 0x3737u, 0x04u, 0u },
	{ 0x3738u, 0xccu, 0u },
	{ 0x3739u, 0x12u, 0u },
	{ 0x373du, 0x26u, 0u },
	{ 0x3764u, 0x20u, 0u },
	{ 0x3765u, 0x20u, 0u },
	{ 0x37a1u, 0x36u, 0u },
	{ 0x37a8u, 0x3bu, 0u },
	{ 0x37abu, 0x31u, 0u },
	{ 0x37c2u, 0x04u, 0u },
	{ 0x37c3u, 0xf1u, 0u },
	{ 0x37c5u, 0x00u, 0u },
	{ 0x37d8u, 0x03u, 0u },
	{ 0x37d9u, 0x0cu, 0u },
	{ 0x37dau, 0xc2u, 0u },
	{ 0x37dcu, 0x02u, 0u },
	{ 0x37e0u, 0x00u, 0u },
	{ 0x37e1u, 0x0au, 0u },
	{ 0x37e2u, 0x14u, 0u },
	{ 0x37e3u, 0x04u, 0u },
	{ 0x37e4u, 0x2au, 0u },
	{ 0x37e5u, 0x03u, 0u },
	{ 0x37e6u, 0x04u, 0u },
	{ 0x3800u, 0x00u, 0u },
	{ 0x3801u, 0x00u, 0u },
	{ 0x3802u, 0x00u, 0u },
	{ 0x3803u, 0x08u, 0u },
	{ 0x3804u, 0x10u, 0u },
	{ 0x3805u, 0x9fu, 0u },
	{ 0x3806u, 0x0cu, 0u },
	{ 0x3807u, 0x57u, 0u },
	{ 0x3808u, 0x10u, 0u },
	{ 0x3809u, 0x80u, 0u },
	{ 0x380au, 0x0cu, 0u },
	{ 0x380bu, 0x40u, 0u },
	{ 0x380cu, 0x04u, 0u },
	{ 0x380du, 0x62u, 0u },
	{ 0x380eu, 0x0cu, 0u },
	{ 0x380fu, 0x8eu, 0u },
	{ 0x3811u, 0x10u, 0u },
	{ 0x3813u, 0x08u, 0u },
	{ 0x3814u, 0x01u, 0u },
	{ 0x3815u, 0x01u, 0u },
	{ 0x3816u, 0x01u, 0u },
	{ 0x3817u, 0x01u, 0u },
	{ 0x3820u, 0xa8u, 0u },
	{ 0x3821u, 0x00u, 0u },
	{ 0x3822u, 0xc2u, 0u },
	{ 0x3823u, 0x18u, 0u },
	{ 0x3826u, 0x11u, 0u },
	{ 0x3827u, 0x1cu, 0u },
	{ 0x3829u, 0x03u, 0u },
	{ 0x3832u, 0x00u, 0u },
	{ 0x3c80u, 0x00u, 0u },
	{ 0x3c87u, 0x01u, 0u },
	{ 0x3c8cu, 0x19u, 0u },
	{ 0x3c8du, 0x1cu, 0u },
	{ 0x3c90u, 0x00u, 0u },
	{ 0x3c91u, 0x00u, 0u },
	{ 0x3c92u, 0x00u, 0u },
	{ 0x3c93u, 0x00u, 0u },
	{ 0x3c94u, 0x40u, 0u },
	{ 0x3c95u, 0x54u, 0u },
	{ 0x3c96u, 0x34u, 0u },
	{ 0x3c97u, 0x04u, 0u },
	{ 0x3c98u, 0x00u, 0u },
	{ 0x3d8cu, 0x73u, 0u },
	{ 0x3d8du, 0xc0u, 0u },
	{ 0x3f00u, 0x0bu, 0u },
	{ 0x3f03u, 0x00u, 0u },
	{ 0x4001u, 0xe0u, 0u },
	{ 0x4008u, 0x00u, 0u },
	{ 0x4009u, 0x0fu, 0u },
	{ 0x4011u, 0xf0u, 0u },
	{ 0x4017u, 0x08u, 0u },
	{ 0x4050u, 0x04u, 0u },
	{ 0x4051u, 0x0bu, 0u },
	{ 0x4052u, 0x00u, 0u },
	{ 0x4053u, 0x80u, 0u },
	{ 0x4054u, 0x00u, 0u },
	{ 0x4055u, 0x80u, 0u },
	{ 0x4056u, 0x00u, 0u },
	{ 0x4057u, 0x80u, 0u },
	{ 0x4058u, 0x00u, 0u },
	{ 0x4059u, 0x80u, 0u },
	{ 0x405eu, 0x00u, 0u },
	{ 0x4500u, 0x07u, 0u },
	{ 0x4503u, 0x00u, 0u },
	{ 0x450au, 0x04u, 0u },
	{ 0x4800u, 0x60u, 0u },
	{ 0x4809u, 0x04u, 0u },
	{ 0x480cu, 0x12u, 0u },
	{ 0x481fu, 0x30u, 0u },
	{ 0x4833u, 0x10u, 0u },
	{ 0x4837u, 0x0eu, 0u },
	{ 0x4902u, 0x01u, 0u },
	{ 0x4d00u, 0x03u, 0u },
	{ 0x4d01u, 0xc9u, 0u },
	{ 0x4d02u, 0xbcu, 0u },
	{ 0x4d03u, 0xd7u, 0u },
	{ 0x4d04u, 0xf0u, 0u },
	{ 0x4d05u, 0xa2u, 0u },
	{ 0x5000u, 0xffu, 0u },
	{ 0x5001u, 0x07u, 0u },
	{ 0x5040u, 0x39u, 0u },
	{ 0x5041u, 0x10u, 0u },
	{ 0x5042u, 0x10u, 0u },
	{ 0x5043u, 0x84u, 0u },
	{ 0x5044u, 0x62u, 0u },
	{ 0x5180u, 0x00u, 0u },
	{ 0x5181u, 0x10u, 0u },
	{ 0x5182u, 0x02u, 0u },
	{ 0x5183u, 0x0fu, 0u },
	{ 0x5200u, 0x1bu, 0u },
	{ 0x520bu, 0x07u, 0u },
	{ 0x520cu, 0x0fu, 0u },
	{ 0x5300u, 0x04u, 0u },
	{ 0x5301u, 0x0cu, 0u },
	{ 0x5302u, 0x0cu, 0u },
	{ 0x5303u, 0x0fu, 0u },
	{ 0x5304u, 0x00u, 0u },
	{ 0x5305u, 0x70u, 0u },
	{ 0x5306u, 0x00u, 0u },
	{ 0x5307u, 0x80u, 0u },
	{ 0x5308u, 0x00u, 0u },
	{ 0x5309u, 0xa5u, 0u },
	{ 0x530au, 0x00u, 0u },
	{ 0x530bu, 0xd3u, 0u },
	{ 0x530cu, 0x00u, 0u },
	{ 0x530du, 0xf0u, 0u },
	{ 0x530eu, 0x01u, 0u },
	{ 0x530fu, 0x10u, 0u },
	{ 0x5310u, 0x01u, 0u },
	{ 0x5311u, 0x20u, 0u },
	{ 0x5312u, 0x01u, 0u },
	{ 0x5313u, 0x20u, 0u },
	{ 0x5314u, 0x01u, 0u },
	{ 0x5315u, 0x20u, 0u },
	{ 0x5316u, 0x08u, 0u },
	{ 0x5317u, 0x08u, 0u },
	{ 0x5318u, 0x10u, 0u },
	{ 0x5319u, 0x88u, 0u },
	{ 0x531au, 0x88u, 0u },
	{ 0x531bu, 0xa9u, 0u },
	{ 0x531cu, 0xaau, 0u },
	{ 0x531du, 0x0au, 0u },
	{ 0x5405u, 0x02u, 0u },
	{ 0x5406u, 0x67u, 0u },
	{ 0x5407u, 0x01u, 0u },
	{ 0x5408u, 0x4au, 0u },
};

static const struct cam_s5k_reg cam_ov13855_res1_2112x1568[] = {
	{ 0x0303u, 0x01u, 0u },
	{ 0x3501u, 0x40u, 0u },
	{ 0x3662u, 0x10u, 0u },
	{ 0x3714u, 0x28u, 0u },
	{ 0x3737u, 0x08u, 0u },
	{ 0x3739u, 0x20u, 0u },
	{ 0x37c2u, 0x14u, 0u },
	{ 0x37d9u, 0x0cu, 0u },
	{ 0x37e3u, 0x08u, 0u },
	{ 0x37e4u, 0x38u, 0u },
	{ 0x37e6u, 0x08u, 0u },
	{ 0x3801u, 0x00u, 0u },
	{ 0x3802u, 0x00u, 0u },
	{ 0x3803u, 0x08u, 0u },
	{ 0x3805u, 0x9fu, 0u },
	{ 0x3806u, 0x0cu, 0u },
	{ 0x3807u, 0x4fu, 0u },
	{ 0x3808u, 0x08u, 0u },
	{ 0x3809u, 0x40u, 0u },
	{ 0x380au, 0x06u, 0u },
	{ 0x380bu, 0x20u, 0u },
	{ 0x380eu, 0x0cu, 0u },
	{ 0x380fu, 0x8eu, 0u },
	{ 0x3811u, 0x08u, 0u },
	{ 0x3813u, 0x02u, 0u },
	{ 0x3814u, 0x03u, 0u },
	{ 0x3816u, 0x03u, 0u },
	{ 0x3820u, 0xabu, 0u },
	{ 0x3826u, 0x04u, 0u },
	{ 0x3827u, 0x90u, 0u },
	{ 0x3829u, 0x07u, 0u },
	{ 0x4009u, 0x0du, 0u },
	{ 0x4050u, 0x04u, 0u },
	{ 0x4051u, 0x0bu, 0u },
	{ 0x4501u, 0x08u, 0u },
	{ 0x4837u, 0x1cu, 0u },
	{ 0x4902u, 0x01u, 0u },
	{ 0x0300u, 0x02u, 0u },
	{ 0x0301u, 0x00u, 0u },
	{ 0x0302u, 0x5cu, 0u },
	{ 0x0307u, 0x00u, 0u },
};

static const struct cam_s5k_reg cam_s5k5e8_res0_2592x1944[] = {
	{ 0x0136u, 0x18u, 0u },
	{ 0x0137u, 0x00u, 0u },
	{ 0x0305u, 0x06u, 0u },
	{ 0x0306u, 0x18u, 0u },
	{ 0x0307u, 0xa8u, 0u },
	{ 0x0308u, 0x34u, 0u },
	{ 0x0309u, 0x42u, 0u },
	{ 0x3c1fu, 0x00u, 0u },
	{ 0x3c17u, 0x00u, 0u },
	{ 0x3c0bu, 0x04u, 0u },
	{ 0x3c1cu, 0x47u, 0u },
	{ 0x3c1du, 0x15u, 0u },
	{ 0x3c14u, 0x04u, 0u },
	{ 0x3c16u, 0x00u, 0u },
	{ 0x0820u, 0x03u, 0u },
	{ 0x0821u, 0x44u, 0u },
	{ 0x0114u, 0x01u, 0u },
	{ 0x0344u, 0x00u, 0u },
	{ 0x0345u, 0x08u, 0u },
	{ 0x0346u, 0x00u, 0u },
	{ 0x0347u, 0x08u, 0u },
	{ 0x0348u, 0x0au, 0u },
	{ 0x0349u, 0x27u, 0u },
	{ 0x034au, 0x07u, 0u },
	{ 0x034bu, 0x9fu, 0u },
	{ 0x034cu, 0x0au, 0u },
	{ 0x034du, 0x20u, 0u },
	{ 0x034eu, 0x07u, 0u },
	{ 0x034fu, 0x98u, 0u },
	{ 0x0900u, 0x00u, 0u },
	{ 0x0901u, 0x00u, 0u },
	{ 0x0381u, 0x01u, 0u },
	{ 0x0383u, 0x01u, 0u },
	{ 0x0385u, 0x01u, 0u },
	{ 0x0387u, 0x01u, 0u },
	{ 0x0340u, 0x07u, 0u },
	{ 0x0341u, 0xb0u, 0u },
	{ 0x0342u, 0x0bu, 0u },
	{ 0x0343u, 0x28u, 0u },
	{ 0x0200u, 0x00u, 0u },
	{ 0x0201u, 0x00u, 0u },
	{ 0x0202u, 0x07u, 0u },
	{ 0x0203u, 0xaau, 0u },
	{ 0x3303u, 0x02u, 0u },
	{ 0x3400u, 0x00u, 0u },
	{ 0x323bu, 0x02u, 0u },
	{ 0x3301u, 0x00u, 0u },
	{ 0x3321u, 0x04u, 0u },
	{ 0x3306u, 0x00u, 0u },
	{ 0x3307u, 0x08u, 0u },
	{ 0x3308u, 0x0au, 0u },
	{ 0x3309u, 0x27u, 0u },
	{ 0x330au, 0x01u, 0u },
	{ 0x330bu, 0x01u, 0u },
	{ 0x330eu, 0x00u, 0u },
	{ 0x330fu, 0x08u, 0u },
	{ 0x3310u, 0x07u, 0u },
	{ 0x3311u, 0x9fu, 0u },
	{ 0x3312u, 0x01u, 0u },
	{ 0x3313u, 0x01u, 0u },
};

static const struct cam_s5k_reg cam_s5k5e8_res1_1296x972[] = {
	{ 0x0136u, 0x18u, 0u },
	{ 0x0137u, 0x00u, 0u },
	{ 0x0305u, 0x06u, 0u },
	{ 0x0306u, 0x18u, 0u },
	{ 0x0307u, 0xa8u, 0u },
	{ 0x0308u, 0x34u, 0u },
	{ 0x0309u, 0x42u, 0u },
	{ 0x3c1fu, 0x00u, 0u },
	{ 0x3c17u, 0x00u, 0u },
	{ 0x3c0bu, 0x04u, 0u },
	{ 0x3c1cu, 0x47u, 0u },
	{ 0x3c1du, 0x15u, 0u },
	{ 0x3c14u, 0x04u, 0u },
	{ 0x3c16u, 0x00u, 0u },
	{ 0x0820u, 0x03u, 0u },
	{ 0x0821u, 0x44u, 0u },
	{ 0x0114u, 0x01u, 0u },
	{ 0x0344u, 0x00u, 0u },
	{ 0x0345u, 0x08u, 0u },
	{ 0x0346u, 0x00u, 0u },
	{ 0x0347u, 0x08u, 0u },
	{ 0x0348u, 0x0au, 0u },
	{ 0x0349u, 0x27u, 0u },
	{ 0x034au, 0x07u, 0u },
	{ 0x034bu, 0x9fu, 0u },
	{ 0x034cu, 0x05u, 0u },
	{ 0x034du, 0x10u, 0u },
	{ 0x034eu, 0x03u, 0u },
	{ 0x034fu, 0xccu, 0u },
	{ 0x0900u, 0x01u, 0u },
	{ 0x0901u, 0x22u, 0u },
	{ 0x0381u, 0x01u, 0u },
	{ 0x0383u, 0x01u, 0u },
	{ 0x0385u, 0x01u, 0u },
	{ 0x0387u, 0x03u, 0u },
	{ 0x0340u, 0x04u, 0u },
	{ 0x0341u, 0x26u, 0u },
	{ 0x0342u, 0x14u, 0u },
	{ 0x0343u, 0x50u, 0u },
	{ 0x0200u, 0x00u, 0u },
	{ 0x0201u, 0x00u, 0u },
	{ 0x0202u, 0x03u, 0u },
	{ 0x0203u, 0xdeu, 0u },
	{ 0x3303u, 0x02u, 0u },
	{ 0x3400u, 0x00u, 0u },
	{ 0x323bu, 0x02u, 0u },
	{ 0x3301u, 0x00u, 0u },
	{ 0x3321u, 0x04u, 0u },
	{ 0x3306u, 0x00u, 0u },
	{ 0x3307u, 0x08u, 0u },
	{ 0x3308u, 0x0au, 0u },
	{ 0x3309u, 0x27u, 0u },
	{ 0x330au, 0x01u, 0u },
	{ 0x330bu, 0x01u, 0u },
	{ 0x330eu, 0x00u, 0u },
	{ 0x330fu, 0x08u, 0u },
	{ 0x3310u, 0x07u, 0u },
	{ 0x3311u, 0x9fu, 0u },
	{ 0x3312u, 0x03u, 0u },
	{ 0x3313u, 0x01u, 0u },
};

static const struct cam_s5k_reg cam_s5k5e8_res3_640x480[] = {
	{ 0x0136u, 0x18u, 0u }, { 0x0137u, 0x00u, 0u }, { 0x0305u, 0x06u, 0u },
	{ 0x0306u, 0x18u, 0u }, { 0x0307u, 0xa8u, 0u }, { 0x0308u, 0x34u, 0u },
	{ 0x0309u, 0x42u, 0u }, { 0x3c1fu, 0x00u, 0u }, { 0x3c17u, 0x00u, 0u },
	{ 0x3c0bu, 0x04u, 0u }, { 0x3c1cu, 0x47u, 0u }, { 0x3c1du, 0x15u, 0u },
	{ 0x3c14u, 0x04u, 0u }, { 0x3c16u, 0x00u, 0u }, { 0x0820u, 0x03u, 0u },
	{ 0x0821u, 0x44u, 0u }, { 0x0114u, 0x01u, 0u }, { 0x0344u, 0x00u, 0u },
	{ 0x0345u, 0x00u, 0u }, { 0x0346u, 0x00u, 0u }, { 0x0347u, 0x00u, 0u },
	{ 0x0348u, 0x09u, 0u }, { 0x0349u, 0xffu, 0u }, { 0x034au, 0x07u, 0u },
	{ 0x034bu, 0x7fu, 0u }, { 0x034cu, 0x02u, 0u }, { 0x034du, 0x80u, 0u },
	{ 0x034eu, 0x01u, 0u }, { 0x034fu, 0xe0u, 0u }, { 0x0900u, 0x01u, 0u },
	{ 0x0901u, 0x42u, 0u }, { 0x0381u, 0x01u, 0u }, { 0x0383u, 0x01u, 0u },
	{ 0x0385u, 0x01u, 0u }, { 0x0387u, 0x07u, 0u }, { 0x0340u, 0x01u, 0u },
	{ 0x0341u, 0xf8u, 0u }, { 0x0342u, 0x0bu, 0u }, { 0x0343u, 0x00u, 0u },
	{ 0x0200u, 0x00u, 0u }, { 0x0201u, 0x00u, 0u }, { 0x0202u, 0x01u, 0u },
	{ 0x0203u, 0x2au, 0u }, { 0x3303u, 0x02u, 0u }, { 0x3400u, 0x00u, 0u },
	{ 0x323bu, 0x02u, 0u }, { 0x3301u, 0x00u, 0u }, { 0x3321u, 0x04u, 0u },
	{ 0x3306u, 0x00u, 0u }, { 0x3307u, 0x00u, 0u }, { 0x3308u, 0x09u, 0u },
	{ 0x3309u, 0xffu, 0u }, { 0x330au, 0x01u, 0u }, { 0x330bu, 0x01u, 0u },
	{ 0x330eu, 0x00u, 0u }, { 0x330fu, 0x00u, 0u }, { 0x3310u, 0x07u, 0u },
	{ 0x3311u, 0x7fu, 0u }, { 0x3312u, 0x07u, 0u }, { 0x3313u, 0x01u, 0u },
};

static const struct cam_s5k_reg cam_s5k5e8_start[] = {
	{ 0x3c16u, 0x00u, 0u },
	{ 0x3c0du, 0x04u, 0u },
	{ 0x0100u, 0x01u, 1u },
	{ 0x3c0du, 0x00u, 0u },
};

static void
cam_s5k_write_table(const struct cam_s5k_reg *t, unsigned n)
{
	unsigned i;

	for (i = 0; i < n; i++) {
		(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, t[i].reg, t[i].val);
		if (t[i].delay != 0u) {
			cam_wait(t[i].delay);
		}
	}
}

static void
cam_f4_dump_bayer(const char *tag, vm_offset_t va, unsigned out_w, unsigned out_h)
{
	static const char hex[] = "0123456789abcdef";
	char line[161];
	unsigned oy, ox, seg, nseg = out_w / 80u, pos, chunk = 0u;
	unsigned xstep = (640u / out_w) * 2u;
	unsigned ystep = (480u / out_h) * 2u;

	printf("SWEET CAM: CAMIMG_BEGIN %s %u %u\n", tag, out_w, out_h);
	for (oy = 0u; oy < out_h; oy++) {
		unsigned sy = (oy >> 1) * ystep + (oy & 1u);
		if (out_h <= 4u) {
			sy = oy;
		}
		for (seg = 0u; seg < nseg; seg++) {
			pos = 0u;
			for (ox = seg * 80u; ox < (seg + 1u) * 80u; ox++) {
				unsigned sx = (ox >> 1) * xstep + (ox & 1u);
				unsigned off = sy * 800u + (sx >> 2) * 5u + (sx & 3u);
				uint8_t b = *(volatile uint8_t *)(va + off);
				line[pos++] = hex[b >> 4];
				line[pos++] = hex[b & 0xFu];
			}
			line[pos] = '\0';
			printf("SWEET CAM: CAMIMG %s %03u %s\n", tag, chunk++, line);
			if ((chunk & 7u) == 0u) {
				cam_wait(20);
			}
		}
	}
	cam_wait(60);
	printf("SWEET CAM: CAMIMG_END %s %u\n", tag, chunk);
}

static unsigned
cam_f4_avg_luma(vm_offset_t va)
{
	uint64_t sum = 0u;
	unsigned sy, sx, cnt = 0u;

	for (sy = 16u; sy < 464u; sy += 8u) {
		for (sx = 16u; sx < 624u; sx += 8u) {
			unsigned off = sy * 800u + (sx >> 2) * 5u + (sx & 3u);
			sum += *(volatile uint8_t *)(va + off);
			cnt++;
		}
	}
	return cnt ? (unsigned)(sum / cnt) : 0u;
}

static void
cam_f4_set_exp_gain(uint16_t fll, uint16_t exp, uint16_t again)
{
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0104u, 0x01u); /* group hold */
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0340u, (uint8_t)(fll >> 8));
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0341u, (uint8_t)(fll & 0xFFu));
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0202u, (uint8_t)(exp >> 8));
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0203u, (uint8_t)(exp & 0xFFu));
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0204u, (uint8_t)(again >> 8));
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0205u, (uint8_t)(again & 0xFFu));
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0104u, 0x00u); /* group release */
}

static void
cam_f3b_dump_stats(const char *tag, vm_offset_t va)
{
	const unsigned fsz = 640u * 480u * 10u / 8u; /* 384000 bytes RAW10 */
	uint8_t seen[256];
	unsigned i, mn = 255u, mx = 0u, nff = 0u, nz = 0u, nsent = 0u, uniq = 0u;
	uint64_t sum = 0u;
	static const unsigned offs[] = {
		0u, 100u, 200u, 300u, 400u, 500u, 600u, 700u, 192000u, 383984u
	};

	for (i = 0u; i < 256u; i++) {
		seen[i] = 0u;
	}
	for (i = 0u; i < fsz; i++) {
		uint8_t b = *(volatile uint8_t *)(va + i);
		if (b < mn) {
			mn = b;
		}
		if (b > mx) {
			mx = b;
		}
		if (b == 0xFFu) {
			nff++;
		}
		if (b == 0u) {
			nz++;
		}
		seen[b] = 1u;
		sum += b;
	}
	for (i = 0u; i < fsz; i += 4u) {
		if (*(volatile uint32_t *)(va + i) == 0xA5A5A5A5u) {
			nsent++;
		}
	}
	for (i = 0u; i < 256u; i++) {
		uniq += seen[i];
	}
	printf("SWEET CAM: F3b[%s] min %u max %u avg %u uniq %u ff %u zero %u sentw %u\n",
	    tag, mn, mx, (unsigned)(sum / fsz), uniq, nff, nz, nsent);
	printf("SWEET CAM: F3b[%s] row %08x %08x %08x %08x %08x %08x %08x %08x mid %08x end %08x\n",
	    tag,
	    *(volatile uint32_t *)(va + offs[0]),
	    *(volatile uint32_t *)(va + offs[1]),
	    *(volatile uint32_t *)(va + offs[2]),
	    *(volatile uint32_t *)(va + offs[3]),
	    *(volatile uint32_t *)(va + offs[4]),
	    *(volatile uint32_t *)(va + offs[5]),
	    *(volatile uint32_t *)(va + offs[6]),
	    *(volatile uint32_t *)(va + offs[7]),
	    *(volatile uint32_t *)(va + offs[8]),
	    *(volatile uint32_t *)(va + offs[9]));
}

static void
cam_f4_dump_bayer_ex(const char *tag, vm_offset_t va, unsigned src_w,
    unsigned src_h, unsigned src_x0, unsigned src_y0,
    unsigned out_w, unsigned out_h, unsigned step_x, unsigned step_y)
{
	static const char hex[] = "0123456789abcdef";
	char line[161];
	unsigned oy, ox, seg, nseg = out_w / 80u, pos, chunk = 0u;
	unsigned bpl = src_w * 5u / 4u;

	(void)src_h;
	printf("SWEET CAM: CAMIMG_BEGIN %s %u %u\n", tag, out_w, out_h);
	for (oy = 0u; oy < out_h; oy++) {
		unsigned sy = src_y0 + (oy >> 1) * step_y + (oy & 1u);
		for (seg = 0u; seg < nseg; seg++) {
			pos = 0u;
			for (ox = seg * 80u; ox < (seg + 1u) * 80u; ox++) {
				unsigned sx = src_x0 + (ox >> 1) * step_x + (ox & 1u);
				unsigned off = sy * bpl + (sx >> 2) * 5u + (sx & 3u);
				uint8_t b = *(volatile uint8_t *)(va + off);
				line[pos++] = hex[b >> 4];
				line[pos++] = hex[b & 0xFu];
			}
			line[pos] = '\0';
			printf("SWEET CAM: CAMIMG %s %03u %s\n", tag, chunk++, line);
			if ((chunk & 7u) == 0u) {
				cam_wait(20);
			}
		}
	}
	cam_wait(60);
	printf("SWEET CAM: CAMIMG_END %s %u\n", tag, chunk);
}

static void
cam_f4c_5mp(void)
{
	const unsigned src_w = 2592u, src_h = 1944u;
	const unsigned fsz = src_w * src_h * 10u / 8u; /* 6298560 bytes */
	const unsigned slot = 6553600u;                /* 6.25 MiB (page aligned) */
	const unsigned buf_sz = 2u * slot;             /* 12.5 MiB */
	uint8_t id0 = 0, id1 = 0, w0 = 0, w1 = 0, h0 = 0, h1 = 0;
	uint8_t fc0 = 0, fc1 = 0, ms = 0;
	uint32_t v, i, s0 = 0, s1 = 0, pp0, pp1;
	uint32_t ns0 = 0, nz0 = 0, no0 = 0, ns1 = 0, nz1 = 0, no1 = 0;
	unsigned luma;
	uint16_t fll = 0x07B0u, exp = 0x07AAu, again = 0x0100u;
	vm_offset_t csid, ispif, va = 0;
	uint64_t pa = 0;
	ppnum_t pn;

	printf("SWEET CAM: F4c: S5K5E8 5MP 2592x1944 RAW10 (fsz=%u slot=%u)\n", fsz, slot);
	cam_f1_rails_up();
	cam_i2c_take();
	if (cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x0000u, &id0) != 0 ||
	    cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x0001u, &id1) != 0) {
		printf("SWEET CAM: F4c: S5K5E8 chip ID read failed\n");
		cam_i2c_give();
		cam_f1_rails_down();
		return;
	}
	printf("SWEET CAM: F4c: S5K5E8 id %02x%02x\n", id0, id1);

	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0100u, 0x00u);
	cam_s5k_write_table(cam_s5k5e8_init,
	    (unsigned)(sizeof(cam_s5k5e8_init) / sizeof(cam_s5k5e8_init[0])));
	cam_s5k_write_table(cam_s5k5e8_res0_2592x1944,
	    (unsigned)(sizeof(cam_s5k5e8_res0_2592x1944) /
	    sizeof(cam_s5k5e8_res0_2592x1944[0])));
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0600u, 0x00u);
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0601u, 0x00u); /* real image */
	if (cam_step == 12u) {
		/* 1071: double line_length_pck (0x0b28 -> 0x1650) to halve average
		 * pixel/AXI write bandwidth during 5MP 2592x1944! */
		(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0342u, 0x16u);
		(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0343u, 0x50u);
		printf("SWEET CAM: F4d: 5MP line_length_pck=0x1650 (~15fps)\n");
	}
	(void)cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x034Cu, &w0);
	(void)cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x034Du, &w1);
	(void)cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x034Eu, &h0);
	(void)cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x034Fu, &h1);
	printf("SWEET CAM: F4c: sensor out %ux%u (RAW10 full 5MP)\n",
	    ((unsigned)w0 << 8) | w1, ((unsigned)h0 << 8) | h1);

	if (cam_domain_power_up() != 0) {
		printf("SWEET CAM: F4c: camss_top did not come up\n");
		cam_i2c_give();
		cam_f1_rails_down();
		return;
	}
	cam_ahb_power_up();
	v = cam_rd(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR);
	if ((v & CAM_GDSC_SW_COLLAPSE) != 0 || (v & CAM_GDSC_PWR_ON) == 0) {
		cam_wr(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR,
		    v & ~CAM_GDSC_SW_COLLAPSE);
		(void)cam_poll(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR,
		    CAM_GDSC_PWR_ON, CAM_GDSC_PWR_ON, 20);
	}
	cam_vfe_clk_576();
	cam_rcg_on(CAM_MMCC_VFE0_CLK_SRC, CAM_CFG_VFE0_576MHZ);
	cam_rcg_on(CAM_MMCC_CSI0_CLK_SRC, CAM_CFG_CSI0_200MHZ);
	cam_rcg_on(CAM_MMCC_CSIPHY_SRC, CAM_CFG_CSI0_200MHZ);
	cam_rcg_on(CAM_MMCC_CSIPHY0_TIMER, CAM_CFG_CSI0_200MHZ);
	(void)cam_branch_on(CAM_MMCC_CSIPHY0_CBCR);
	(void)cam_branch_on(0x3668u);
	(void)cam_branch_on(0x36a8u);
	(void)cam_branch_on(0x3720u);
	(void)cam_branch_on(0x3704u);
	(void)cam_branch_on(0x30bcu);
	(void)cam_branch_on(0x30b4u);
	(void)cam_branch_on(0x30e4u);
	(void)cam_branch_on(0x30d4u);
	(void)cam_branch_on(0x3730u);
	(void)cam_branch_on(0x36b8u);
	(void)cam_branch_on(0x36bcu);
	(void)cam_branch_on(0x3c3cu);
	(void)cam_branch_on(0x5024u);
	(void)cam_branch_on(0xe004u);
	(void)cam_branch_on(0xe008u);
	(void)cam_branch_on(0x3024u);
	(void)cam_branch_on(0x3744u);
	(void)cam_branch_on(0x3748u);

	if (camss == 0) { camss = ml_io_map(CAM_CAMSS_PA, CAM_CAMSS_SIZE); }
	if (vfe == 0) { vfe = ml_io_map(CAM_VFE0_PA, CAM_VFE0_SIZE); }
	if (vbif == 0) { vbif = ml_io_map(CAM_VFE_VBIF_PA, CAM_VFE_VBIF_SIZE); }
	if (smmu_mmss == 0) { smmu_mmss = ml_io_map(CAM_SMMU_PA, CAM_SMMU_SIZE); }
	if (csiphy == 0) { csiphy = ml_io_map(CAM_CSIPHY_PA, CAM_CSIPHY_SIZE); }
	if (camss == 0 || vfe == 0 || vbif == 0 || smmu_mmss == 0 || csiphy == 0) {
		printf("SWEET CAM: F4c: map failed\n");
		cam_i2c_give();
		cam_f1_rails_down();
		return;
	}
	if (cam_smmu_cb == 0) {
		cam_smmu_vfe_translate();
	}
	if (kmem_alloc_contig(kernel_map, &va, buf_sz, PAGE_MASK, 0, 0,
	    KMA_DATA | KMA_ZERO | KMA_PERMANENT, VM_KERN_MEMORY_IOKIT) !=
	    KERN_SUCCESS) {
		printf("SWEET CAM: F4c: contiguous 12.5MB buffer failed\n");
		cam_i2c_give();
		cam_f1_rails_down();
		return;
	}
	pn = pmap_find_phys(kernel_pmap, (addr64_t)va);
	if (pn == 0) {
		printf("SWEET CAM: F4c: no phys for buffer\n");
		cam_i2c_give();
		cam_f1_rails_down();
		return;
	}
	pa = ptoa_64(pn);
	for (i = 0; i < buf_sz; i += 4u) {
		*(volatile uint32_t *)(va + i) = 0xA5A5A5A5u;
	}
	flush_dcache64((addr64_t)va, (unsigned)buf_sz, 0);
	printf("SWEET CAM: F4c: buffer pa %#llx size %u (2x%u)\n",
	    (unsigned long long)pa, buf_sz, slot);

	csid = camss + CAM_CSID0_OFF;
	ispif = camss + CAM_ISPIF_OFF;

	v = cam_rd(camss, 0x120u);
	cam_wr(camss, 0x120u, v & ~0xFu);
	cam_csiphy0_start_2lane(csiphy, 0x14u);

	cam_wr(csid, 0x10u, 0x7FFFu);
	for (i = 0; i < 200u; i++) {
		if (cam_rd(csid, 0x6Cu) & 0x800u) { break; }
		cam_wait(1);
	}
	cam_wr(csid, 0x64u, cam_rd(csid, 0x6Cu));
	cam_wr(csid, 0x04u, 0x32101u);
	cam_wr(csid, 0x08u, 0xFu);
	cam_wr(csid, 0x14u, 0x2Bu);
	cam_wr(csid, 0x24u, 0x23u);

	v = cam_rd(camss, 0x28u);
	cam_wr(camss, 0x28u, v & ~0xFu); /* rdi_clk_mux -> CSID0 BEFORE ISPIF reset! */
	cam_wr(ispif, CAM_ISPIF_RST_CMD, CAM_ISPIF_RST_MASK);
	for (i = 0; i < 200u; i++) {
		if (cam_rd(ispif, CAM_ISPIF_VFE0_STAT0) & (1u << 27)) { break; }
		cam_wait(1);
	}
	cam_wr(ispif, CAM_ISPIF_VFE0_CTRL0, 1u << 6);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK0, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK1, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK2, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CLR0, 0xFFFFFFFFu);
	cam_wr(ispif, CAM_ISPIF_VFE0_CLR0 + 4u, 0xFFFFFFFFu);
	cam_wr(ispif, CAM_ISPIF_VFE0_CLR0 + 8u, 0xFFFFFFFFu);
	cam_wr(ispif, CAM_ISPIF_VFE0_INSEL, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xAAAAAAAAu);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD1, 0xAAAAAAAAu);
	cam_wr(ispif, CAM_ISPIF_VFE0_RDICID0, 1u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK0, 0x0A493249u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK1, 0x02493249u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK2, 0x00001249u);
	cam_wr(ispif, CAM_ISPIF_IRQ_GCLR, 0x1u);

	cam_wr(vfe, 0x18u, 0x3F7u);
	cam_wait(10);
	cam_wr(vfe, 0x64u, 0xFFFFFFFFu);
	cam_wr(vfe, 0x68u, 0xFFFFFFFFu);
	cam_wr(vfe, 0x58u, 1u);
	cam_wr(vfe, 0x84u, 0x101u);
	cam_wr(vfe, 0x400u, 0x0u);
	cam_wr(vbif, 0x124u, 0x3u);
	cam_wr(vbif, 0xacu, 0x40u);
	cam_wr(vbif, 0xd0u, 0x1010u);
	for (i = 0; i < 8u; i++) { cam_wr(vfe, 0x404u + 4u * i, cam_vfe_qos[i]); }
	for (i = 0; i < 17u; i++) { cam_wr(vfe, 0x424u + 4u * i, cam_vfe_ds[i]); }
	cam_wr(vfe, 0x3Cu, 0x1u);
	cam_wr(vfe, 0xA0u + 0x04u, (uint32_t)pa);
	cam_wr(vfe, 0xA0u + 0x08u, (uint32_t)(pa + slot));
	cam_wr(vfe, 0xA0u + 0x0Cu, (uint32_t)(pa + slot));
	cam_wr(vfe, 0xA0u + 0x10u, (uint32_t)(pa + 2u * slot));
	cam_wr(vfe, 0xA0u + 0x14u, 0x2u);
	cam_wr(vfe, 0xA0u + 0x1Cu, 0x0u);
	cam_wr(vfe, 0xA0u + 0x20u, 0x2u);
	cam_wr(vfe, 0xA0u + 0x24u, 0x1u);
	cam_wr(vfe, 0xA0u + 0x28u, 0xFFFFFFFFu);
	cam_wr(vfe, 0xA0u + 0x18u, 0x2AAu); /* 683-block UB FIFO for 5MP */
	for (i = 1u; i < 7u; i++) { cam_wr(vfe, 0xA0u + 0x2Cu * i + 0x18u, 0x0u); }
	cam_wr(vfe, 0x90u, 0xC00u);
	cam_wr(vfe, 0x46Cu, 0x7u);
	cam_wr(vfe, 0x5Cu, 0x80000120u);
	cam_wr(vfe, 0x60u, 0x20000380u);
	cam_wr(vfe, 0x58u, 1u);
	v = cam_rd(vfe, 0xCECu);
	cam_wr(vfe, 0xCECu, v | 0x2u);
	cam_wr(vfe, 0x80u, 0x1u);
	cam_wr(vfe, 0x4ACu, 0x2u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xFFFFFDFFu);

	for (i = 0; i < 11u; i++) { cam_wr(csiphy, 0x858u + 4u * i, 0xFFu); }
	cam_wr(csiphy, 0x828u, 0x01u);
	cam_wait(1);
	cam_wr(csiphy, 0x828u, 0x00u);

	(void)cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x0005u, &fc0);
	cam_s5k_write_table(cam_s5k5e8_start,
	    (unsigned)(sizeof(cam_s5k5e8_start) / sizeof(cam_s5k5e8_start[0])));
	(void)cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x0100u, &ms);
	cam_f4_set_exp_gain(fll, exp, again);
	for (i = 0; i < 400u; i++) {
		s0 = cam_rd(vfe, 0x6Cu);
		s1 = cam_rd(vfe, 0x70u);
		if (s0 & 0x100u) { break; }
		cam_wait(1);
	}
	pp0 = cam_rd(vfe, 0x338u);
	cam_wait(250);
	pp1 = cam_rd(vfe, 0x338u);
	flush_dcache64((addr64_t)va, (unsigned)buf_sz, 0);

	/* 2-step AE using center sample of 2592x1944 frame */
	{
		uint64_t sum = 0u;
		unsigned sy, sx, cnt = 0u, bpl = src_w * 5u / 4u;
		for (sy = 128u; sy < 1816u; sy += 32u) {
			for (sx = 128u; sx < 2464u; sx += 32u) {
				unsigned off = sy * bpl + (sx >> 2) * 5u + (sx & 3u);
				sum += *(volatile uint8_t *)(va + off);
				cnt++;
			}
		}
		luma = cnt ? (unsigned)(sum / cnt) : 0u;
		printf("SWEET CAM: F4c AE1 fll=%u exp=%u again=0x%x luma=%u\n",
		    fll, exp, again, luma);
		if (luma < 55u) {
			again = 0x0200u;
			cam_f4_set_exp_gain(fll, exp, again);
			cam_wait(280);
			flush_dcache64((addr64_t)va, (unsigned)buf_sz, 0);
		} else if (luma > 165u) {
			again = 0x0060u;
			cam_f4_set_exp_gain(fll, exp, again);
			cam_wait(280);
			flush_dcache64((addr64_t)va, (unsigned)buf_sz, 0);
		}
	}
	(void)cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x0005u, &fc1);

	for (i = 0; i < slot; i += 4u) {
		v = *(volatile uint32_t *)(va + i);
		if (v == 0xA5A5A5A5u) { ns0++; } else if (v == 0u) { nz0++; } else { no0++; }
		v = *(volatile uint32_t *)(va + slot + i);
		if (v == 0xA5A5A5A5u) { ns1++; } else if (v == 0u) { nz1++; } else { no1++; }
	}
	printf("SWEET CAM: F4c: stream=%02x fc %u->%u irq0 %08x irq1 %08x bus %08x viol %08x pp %08x->%08x\n",
	    ms, fc0, fc1, s0, s1, cam_rd(vfe, 0xC94u), cam_rd(vfe, 0x7Cu), pp0, pp1);
	printf("SWEET CAM: F4c: csid st %08x tot %08x ecc %08x crc %08x ispif %08x/%08x\n",
	    cam_rd(csid, 0x6Cu), cam_rd(csid, 0x98u), cam_rd(csid, 0x9Cu),
	    cam_rd(csid, 0xA0u), cam_rd(ispif, CAM_ISPIF_VFE0_STAT0),
	    cam_rd(ispif, CAM_ISPIF_VFE0_RDISTAT0));
	printf("SWEET CAM: F4c: p0 sent %u zero %u other %u (want %u) p1 sent %u zero %u other %u\n",
	    ns0, nz0, no0, fsz / 4u, ns1, nz1, no1);
	printf("SWEET CAM: F4c: r0 %08x %08x %08x %08x r1 %08x %08x %08x %08x\n",
	    *(volatile uint32_t *)(va + 0u), *(volatile uint32_t *)(va + 4u),
	    *(volatile uint32_t *)(va + 8u), *(volatile uint32_t *)(va + 12u),
	    *(volatile uint32_t *)(va + 3240u), *(volatile uint32_t *)(va + 3244u),
	    *(volatile uint32_t *)(va + 3248u), *(volatile uint32_t *)(va + 3252u));

	if (cam_step == 12u && no0 < (fsz / 4u)) {
		/* 1071: 5MP overflowed -> try official 1296x972 (1.26MP, 1574640 B). */
		const unsigned w1m = 1296u, h1m = 972u;
		const unsigned fsz1m = w1m * h1m * 10u / 8u; /* 1574640 B */
		const unsigned slot1m = 2097152u;            /* 2 MiB */
		(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0100u, 0x00u);
		cam_wait(40);
		for (i = 0; i < 2u * slot1m; i += 4u) {
			*(volatile uint32_t *)(va + i) = 0xA5A5A5A5u;
		}
		flush_dcache64((addr64_t)va, (unsigned)(2u * slot1m), 0);
		cam_s5k_write_table(cam_s5k5e8_res1_1296x972,
		    (unsigned)(sizeof(cam_s5k5e8_res1_1296x972) /
		    sizeof(cam_s5k5e8_res1_1296x972[0])));
		(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0601u, 0x00u);
		/* Re-arm WM0 with 2 MiB slots and clear VFE IRQs. */
		cam_wr(vfe, 0x64u, 0xFFFFFFFFu);
		cam_wr(vfe, 0x68u, 0xFFFFFFFFu);
		cam_wr(vfe, 0x58u, 1u);
		cam_wr(vfe, 0xA0u + 0x04u, (uint32_t)pa);
		cam_wr(vfe, 0xA0u + 0x08u, (uint32_t)(pa + slot1m));
		cam_wr(vfe, 0xA0u + 0x0Cu, (uint32_t)(pa + slot1m));
		cam_wr(vfe, 0xA0u + 0x10u, (uint32_t)(pa + 2u * slot1m));
		cam_wr(vfe, 0x80u, 0x1u);
		cam_wr(vfe, 0x4ACu, 0x2u);
		cam_s5k_write_table(cam_s5k5e8_start,
		    (unsigned)(sizeof(cam_s5k5e8_start) / sizeof(cam_s5k5e8_start[0])));
		cam_f4_set_exp_gain(0x0426u, 0x041Eu, 0x0200u); /* 1062 lines, 16x */
		cam_wait(320);
		s0 = cam_rd(vfe, 0x6Cu);
		s1 = cam_rd(vfe, 0x70u);
		flush_dcache64((addr64_t)va, (unsigned)(2u * slot1m), 0);
		ns0 = nz0 = no0 = ns1 = nz1 = no1 = 0u;
		for (i = 0; i < slot1m; i += 4u) {
			v = *(volatile uint32_t *)(va + i);
			if (v == 0xA5A5A5A5u) { ns0++; } else if (v == 0u) { nz0++; } else { no0++; }
			v = *(volatile uint32_t *)(va + slot1m + i);
			if (v == 0xA5A5A5A5u) { ns1++; } else if (v == 0u) { nz1++; } else { no1++; }
		}
		printf("SWEET CAM: F4d[1296x972]: irq0 %08x irq1 %08x bus %08x viol %08x ecc %08x crc %08x\n",
		    s0, s1, cam_rd(vfe, 0xC94u), cam_rd(vfe, 0x7Cu),
		    cam_rd(csid, 0x9Cu), cam_rd(csid, 0xA0u));
		printf("SWEET CAM: F4d[1296x972]: p0 sent %u other %u (want %u) p1 sent %u other %u\n",
		    ns0, no0, fsz1m / 4u, ns1, no1);
		if (no0 >= fsz1m / 4u - 100u) {
			cam_f4_dump_bayer_ex("full1m", va, w1m, h1m, 0u, 0u, 320u, 240u, 8u, 8u);
			cam_f4_dump_bayer_ex("crop1m", va, w1m, h1m, 568u, 426u, 160u, 120u, 2u, 2u);
		}
	} else if (no0 >= (fsz / 4u)) {
		/* Full-FOV 320x240 Bayer GRBG (pair step 16: x in [0..2545], y in [0..1905]). */
		cam_f4_dump_bayer_ex("full5m", va, src_w, src_h, 0u, 0u, 320u, 240u, 16u, 16u);
		/* True 1:1 native 5MP center crop 160x120 (zero downsampling!). */
		cam_f4_dump_bayer_ex("crop5m", va, src_w, src_h, 1216u, 912u, 160u, 120u, 2u, 2u);
	}

	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0100u, 0x00u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xFFFFFCFFu);
	v = cam_rd(vfe, 0xCECu);
	cam_wr(vfe, 0xCECu, v & ~0x2u);
	cam_wr(csiphy, 0x814u, 0x0u);
	cam_wr(csiphy, 0x818u, 0x0u);
	cam_branch_off(0x3748u);
	cam_branch_off(0x3744u);
	cam_branch_off(0x3024u);
	cam_branch_off(CAM_MMCC_CSIPHY0_CBCR);
	/* Keep BIMC SMMU AHB/AXI clocks (0xe004/0xe008) on between captures so
	 * subsequent sensor switches keep the SMMU CB1 translation intact. */
	cam_branch_off(0x5024u);
	cam_branch_off(0x3c3cu);
	cam_branch_off(0x36bcu);
	cam_branch_off(0x36b8u);
	cam_branch_off(0x3730u);
	cam_branch_off(0x30d4u);
	cam_branch_off(0x30e4u);
	cam_branch_off(0x30b4u);
	cam_branch_off(0x30bcu);
	cam_branch_off(0x3704u);
	cam_branch_off(0x3720u);
	cam_branch_off(0x36a8u);
	cam_branch_off(0x3668u);
	/* Keep VFE0 GDSCR powered on between /dev/lvcam captures: collapsing it
	 * leaves VFE0/VBIF/TBU dead for subsequent sensor switches. */
	cam_ahb_power_down();
	cam_domain_power_down();
	cam_i2c_give();
	cam_f1_rails_down();
	printf("SWEET CAM: F4c done\n");
}

static void
cam_f3b(void)
{
	vm_offset_t va = 0, csid, ispif;
	uint64_t pa = 0;
	ppnum_t pn;
	uint8_t id0 = 0, id1 = 0, w0 = 0, w1 = 0, h0 = 0, h1 = 0, ms = 0;
	uint8_t fc0 = 0, fc1 = 0;
	static const uint32_t strides[4]  = { 0x200u, 0x200u, 0x200u, 0x200u };
	static const uint32_t ctrl5s[4]   = { 0x85u,  0x85u,  0x85u,  0x85u  };
	static const uint32_t ctrl7s[4]   = { 0x02u,  0x02u,  0x02u,  0x02u  };
	static const uint32_t settles[4]  = { 0x14u,  0x14u,  0x14u,  0x14u  };
	static const uint32_t csid_cc0[4] = { 0x32101u, 0x32101u, 0x32101u, 0x32103u };
	static const uint32_t csid_cc1[4] = { 0x00000Fu, 0x10000Fu, 0x20000Fu, 0x00000Fu };
	unsigned pass;
	uint32_t v, s0 = 0, s1 = 0, pp0 = 0, pp1 = 0;
	uint32_t ns = 0, nz = 0, no = 0;
	unsigned i, waited;

	printf("SWEET CAM: F3b: S5K5E8 -> CSIPHY0 -> CSID0 -> ISPIF -> VFE0 RDI0 -> WM0\n");
	if (cam_f1_rails_up() != 0) {
		printf("SWEET CAM: F3b: rails_up failed\n");
		return;
	}
	if (cam_i2c_take() != 0) {
		printf("SWEET CAM: F3b: i2c_take failed\n");
		cam_i2c_give();
		cam_f1_rails_down();
		return;
	}
	if (cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x0000u, &id0) != 0 ||
	    cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x0001u, &id1) != 0) {
		printf("SWEET CAM: F3b: S5K5E8 0x18 did not answer\n");
		cam_i2c_give();
		cam_f1_rails_down();
		return;
	}
	printf("SWEET CAM: F3b: S5K5E8 id %02x%02x\n", id0, id1);

	/* 1054: official init + res3 (640x480) + colour bars. */
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0100u, 0x00u);
	cam_s5k_write_table(cam_s5k5e8_init,
	    (unsigned)(sizeof(cam_s5k5e8_init) / sizeof(cam_s5k5e8_init[0])));
	cam_s5k_write_table(cam_s5k5e8_res3_640x480,
	    (unsigned)(sizeof(cam_s5k5e8_res3_640x480) /
	    sizeof(cam_s5k5e8_res3_640x480[0])));
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0600u, 0x00u); /* colour bars */
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0601u, 0x02u);
	cam_f3a_dump_range("pll2", 0x0300u, 10);
	(void)cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x034Cu, &w0);
	(void)cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x034Du, &w1);
	(void)cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x034Eu, &h0);
	(void)cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x034Fu, &h1);
	printf("SWEET CAM: F3b: sensor out %ux%u (RAW10 tp=0002)\n",
	    ((unsigned)w0 << 8) | w1, ((unsigned)h0 << 8) | h1);

	/* Bring up CAMSS/VFE0/CSID0/CSI0/CSIPHY0 clocks. */
	if (cam_domain_power_up() != 0) {
		printf("SWEET CAM: F3b: camss_top did not come up\n");
		cam_i2c_give();
		cam_f1_rails_down();
		return;
	}
	cam_ahb_power_up();
	v = cam_rd(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR);
	if ((v & CAM_GDSC_SW_COLLAPSE) != 0 || (v & CAM_GDSC_PWR_ON) == 0) {
		cam_wr(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR,
		    v & ~CAM_GDSC_SW_COLLAPSE);
		(void)cam_poll(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR,
		    CAM_GDSC_PWR_ON, CAM_GDSC_PWR_ON, 20);
	}
	cam_vfe_clk_576();
	cam_rcg_on(CAM_MMCC_VFE0_CLK_SRC, CAM_CFG_VFE0_576MHZ);
	cam_rcg_on(CAM_MMCC_CSI0_CLK_SRC, CAM_CFG_CSI0_200MHZ);
	cam_rcg_on(CAM_MMCC_CSIPHY_SRC, CAM_CFG_CSI0_200MHZ);
	cam_rcg_on(CAM_MMCC_CSIPHY0_TIMER, CAM_CFG_CSI0_200MHZ);
	(void)cam_branch_on(CAM_MMCC_CSIPHY0_CBCR);
	(void)cam_branch_on(0x3668u);
	(void)cam_branch_on(0x36a8u);
	(void)cam_branch_on(0x3720u);
	(void)cam_branch_on(0x3704u);
	(void)cam_branch_on(0x30bcu);
	(void)cam_branch_on(0x30b4u);
	(void)cam_branch_on(0x30e4u);
	(void)cam_branch_on(0x30d4u);
	(void)cam_branch_on(0x3730u);
	(void)cam_branch_on(0x36b8u);
	(void)cam_branch_on(0x36bcu);
	(void)cam_branch_on(0x3c3cu);
	(void)cam_branch_on(0x5024u);
	(void)cam_branch_on(0xe004u);
	(void)cam_branch_on(0xe008u);

	if (camss == 0) {
		camss = ml_io_map(CAM_CAMSS_PA, CAM_CAMSS_SIZE);
	}
	if (vfe == 0) {
		vfe = ml_io_map(CAM_VFE0_PA, CAM_VFE0_SIZE);
	}
	if (vbif == 0) {
		vbif = ml_io_map(CAM_VFE_VBIF_PA, CAM_VFE_VBIF_SIZE);
	}
	if (smmu_mmss == 0) {
		smmu_mmss = ml_io_map(CAM_SMMU_PA, CAM_SMMU_SIZE);
	}
	if (csiphy == 0) {
		csiphy = ml_io_map(CAM_CSIPHY_PA, CAM_CSIPHY_SIZE);
	}
	if (camss == 0 || vfe == 0 || vbif == 0 || smmu_mmss == 0 ||
	    csiphy == 0) {
		printf("SWEET CAM: F3b: map failed\n");
		cam_i2c_give();
		cam_f1_rails_down();
		return;
	}
	if (cam_smmu_cb == 0) {
		cam_smmu_vfe_translate();
	}
	if (kmem_alloc_contig(kernel_map, &va, CAM_F3B_BUF, PAGE_MASK, 0, 0,
	    KMA_DATA | KMA_ZERO | KMA_PERMANENT, VM_KERN_MEMORY_IOKIT) !=
	    KERN_SUCCESS) {
		printf("SWEET CAM: F3b: contiguous buffer failed\n");
		cam_i2c_give();
		cam_f1_rails_down();
		return;
	}
	pn = pmap_find_phys(kernel_pmap, (addr64_t)va);
	if (pn == 0) {
		printf("SWEET CAM: F3b: no phys for buffer\n");
		cam_i2c_give();
		cam_f1_rails_down();
		return;
	}
	pa = ptoa_64(pn);
	for (i = 0; i < CAM_F3B_BUF; i += 4u) {
		*(volatile uint32_t *)(va + i) = 0xA5A5A5A5u;
	}
	flush_dcache64((addr64_t)va, (unsigned)CAM_F3B_BUF, 0);
	printf("SWEET CAM: F3b: buffer pa %#llx size %u (2x%u)\n",
	    (unsigned long long)pa, CAM_F3B_BUF, CAM_F3B_SLOT);

	csid = camss + CAM_CSID0_OFF;
	ispif = camss + CAM_ISPIF_OFF;

	/* 1. CSIPHY0 clk mux -> CSID0 (lavender DTB: 0xca00120 = camss+0x120). */
	v = cam_rd(camss, 0x120u);
	/* 1063: enable camss_csi{0,1,2}phytimer_clk CBCRs (mmcc-sdm660.c:
	 * 0x3024, 0x3054, 0x3084) — never enabled in 1049..1062! */
	(void)cam_branch_on(0x3024u); /* csi0phytimer_clk */
	(void)cam_branch_on(0x3744u); /* csiphy1 */
	(void)cam_branch_on(0x3748u); /* csiphy2 */
	printf("SWEET CAM: F3b: phy_clk src %08x/%08x tmr %08x/%08x tcb0 %08x cb %08x %08x %08x\n",
	    cam_rd(mmcc, CAM_MMCC_CSIPHY_SRC), cam_rd(mmcc, CAM_MMCC_CSIPHY_SRC + 4u),
	    cam_rd(mmcc, CAM_MMCC_CSIPHY0_TIMER), cam_rd(mmcc, CAM_MMCC_CSIPHY0_TIMER + 4u),
	    cam_rd(mmcc, 0x3024u),
	    cam_rd(mmcc, 0x3740u), cam_rd(mmcc, 0x3744u), cam_rd(mmcc, 0x3748u));
	printf("SWEET CAM: F3b: clk_mux 120 %08x 124 %08x 128 %08x -> 120=0\n",
	    v, cam_rd(camss, 0x124u), cam_rd(camss, 0x128u));
	cam_wr(camss, 0x120u, v & ~0xFu);
	cam_csiphy0_start_2lane(csiphy, settles[0]);
	printf("SWEET CAM: F3b: phy0 rb c5 %02x c6 %02x c7 %02x l0 %02x/%02x l1 %02x/%02x ck %02x/%02x\n",
	    cam_rd(csiphy, 0x814u) & 0xFFu, cam_rd(csiphy, 0x818u) & 0xFFu,
	    cam_rd(csiphy, 0x81Cu) & 0xFFu,
	    cam_rd(csiphy, 0x000u) & 0xFFu, cam_rd(csiphy, 0x008u) & 0xFFu,
	    cam_rd(csiphy, 0x200u) & 0xFFu, cam_rd(csiphy, 0x208u) & 0xFFu,
	    cam_rd(csiphy, 0x700u) & 0xFFu, cam_rd(csiphy, 0x708u) & 0xFFu);

	/* 2. CSID0 reset + sensor mode (2-lane = 0x32101, phy_sel=0, NO TG). */
	cam_wr(csid, 0x10u, 0x7FFFu);
	for (i = 0; i < 200u; i++) {
		if (cam_rd(csid, 0x6Cu) & 0x800u) {
			break;
		}
		cam_wait(1);
	}
	cam_wr(csid, 0x64u, cam_rd(csid, 0x6Cu));
	cam_wr(csid, 0x04u, 0x32101u);
	cam_wr(csid, 0x08u, 0xFu);
	cam_wr(csid, 0x14u, 0x2Bu);      /* CID0 = DT 0x2B RAW10 */
	cam_wr(csid, 0x24u, 0x23u);      /* decode 10-bit */
	printf("SWEET CAM: F3b: csid rb v %08x cc0 %08x cc1 %08x lut %08x cid0 %08x\n",
	    cam_rd(csid, 0x00u), cam_rd(csid, 0x04u), cam_rd(csid, 0x08u),
	    cam_rd(csid, 0x14u), cam_rd(csid, 0x24u));

	/* 3. ISPIF reset + route CSID0 -> RDI0 CID0. */
	cam_wr(ispif, CAM_ISPIF_RST_CMD, CAM_ISPIF_RST_MASK);
	for (i = 0; i < 200u; i++) {
		if (cam_rd(ispif, CAM_ISPIF_VFE0_STAT0) & (1u << 27)) {
			break;
		}
		cam_wait(1);
	}
	cam_wr(ispif, CAM_ISPIF_VFE0_CTRL0, 1u << 6);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK0, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK1, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK2, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CLR0, 0xFFFFFFFFu);
	cam_wr(ispif, CAM_ISPIF_VFE0_CLR0 + 4u, 0xFFFFFFFFu);
	cam_wr(ispif, CAM_ISPIF_VFE0_CLR0 + 8u, 0xFFFFFFFFu);
	cam_wr(ispif, CAM_ISPIF_VFE0_INSEL, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xAAAAAAAAu);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD1, 0xAAAAAAAAu);
	cam_wr(ispif, CAM_ISPIF_VFE0_RDICID0, 1u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK0, 0x0A493249u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK1, 0x02493249u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK2, 0x00001249u);
	cam_wr(ispif, CAM_ISPIF_IRQ_GCLR, 0x1u);
	v = cam_rd(camss, 0x28u);
	cam_wr(camss, 0x28u, v & ~0xFu);

	/* 4. VFE0 RDI0 -> WM0 (verified F2c setup). */
	cam_wr(vfe, 0x18u, 0x3F7u);
	cam_wait(10);
	cam_wr(vfe, 0x64u, 0xFFFFFFFFu);
	cam_wr(vfe, 0x68u, 0xFFFFFFFFu);
	cam_wr(vfe, 0x58u, 1u);
	cam_wr(vfe, 0x84u, 0x101u);
	cam_wr(vfe, 0x400u, 0x0u);
	cam_wr(vbif, 0x124u, 0x3u);
	cam_wr(vbif, 0xacu, 0x40u);
	cam_wr(vbif, 0xd0u, 0x1010u);
	for (i = 0; i < 8u; i++) {
		cam_wr(vfe, 0x404u + 4u * i, cam_vfe_qos[i]);
	}
	for (i = 0; i < 17u; i++) {
		cam_wr(vfe, 0x424u + 4u * i, cam_vfe_ds[i]);
	}
	cam_wr(vfe, 0x3Cu, 0x1u);
	cam_wr(vfe, 0xA0u + 0x04u, (uint32_t)pa);
	cam_wr(vfe, 0xA0u + 0x08u, (uint32_t)(pa + CAM_F3B_SLOT));
	cam_wr(vfe, 0xA0u + 0x0Cu, (uint32_t)(pa + CAM_F3B_SLOT));
	cam_wr(vfe, 0xA0u + 0x10u, (uint32_t)(pa + 2u * CAM_F3B_SLOT));
	cam_wr(vfe, 0xA0u + 0x14u, 0x2u);
	cam_wr(vfe, 0xA0u + 0x1Cu, 0x0u);
	cam_wr(vfe, 0xA0u + 0x20u, 0x2u);
	cam_wr(vfe, 0xA0u + 0x24u, 0x1u);
	cam_wr(vfe, 0xA0u + 0x28u, 0xFFFFFFFFu);
	cam_wr(vfe, 0xA0u + 0x18u, 0xBFu);
	for (i = 1u; i < 7u; i++) {
		cam_wr(vfe, 0xA0u + 0x2Cu * i + 0x18u, 0x0u);
	}
	cam_wr(vfe, 0x90u, 0xC00u);
	cam_wr(vfe, 0x46Cu, 0x7u);
	cam_wr(vfe, 0x5Cu, 0x80000120u);
	cam_wr(vfe, 0x60u, 0x20000380u);
	cam_wr(vfe, 0x58u, 1u);
	v = cam_rd(vfe, 0xCECu);
	cam_wr(vfe, 0xCECu, v | 0x2u);
	cam_wr(vfe, 0x80u, 0x1u);
	cam_wr(vfe, 0x4ACu, 0x2u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xFFFFFDFFu);

	/* 5. Start S5K5E8 streaming and sweep settle_cnt if no CSID pkts! */
	(void)cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x0005u, &fc0);
	/* 1062: snapshot CSIPHY0/1/2 status with sensor IN STANDBY (before start). */
	cam_wait(20);
	printf("SWEET CAM: F3b: OFF phy0 st %02x %02x %02x %02x %02x %02x %02x %02x\n",
	    cam_rd(csiphy, 0x8b0u) & 0xFFu, cam_rd(csiphy, 0x8b4u) & 0xFFu,
	    cam_rd(csiphy, 0x8b8u) & 0xFFu, cam_rd(csiphy, 0x8bcu) & 0xFFu,
	    cam_rd(csiphy, 0x8c0u) & 0xFFu, cam_rd(csiphy, 0x8c4u) & 0xFFu,
	    cam_rd(csiphy, 0x8c8u) & 0xFFu, cam_rd(csiphy, 0x8ccu) & 0xFFu);
	printf("SWEET CAM: F3b: OFF phy1 st %02x %02x %02x %02x phy2 st %02x %02x %02x %02x\n",
	    cam_rd(csiphy, 0x18b0u) & 0xFFu, cam_rd(csiphy, 0x18b4u) & 0xFFu,
	    cam_rd(csiphy, 0x18b8u) & 0xFFu, cam_rd(csiphy, 0x18bcu) & 0xFFu,
	    cam_rd(csiphy, 0x28b0u) & 0xFFu, cam_rd(csiphy, 0x28b4u) & 0xFFu,
	    cam_rd(csiphy, 0x28b8u) & 0xFFu, cam_rd(csiphy, 0x28bcu) & 0xFFu);
	/* Clear CSIPHY0 IRQs right before starting sensor. */
	for (unsigned k = 0; k < 11u; k++) {
		cam_wr(csiphy, 0x858u + 4u * k, 0xFFu);
	}
	cam_wr(csiphy, 0x828u, 0x01u);
	cam_wait(1);
	cam_wr(csiphy, 0x828u, 0x00u);
	cam_s5k_write_table(cam_s5k5e8_start,
	    (unsigned)(sizeof(cam_s5k5e8_start) / sizeof(cam_s5k5e8_start[0])));
	(void)cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x0100u, &ms);
	cam_wait(100);
	printf("SWEET CAM: F3b: ON  phy0 st %02x %02x %02x %02x %02x %02x %02x %02x\n",
	    cam_rd(csiphy, 0x8b0u) & 0xFFu, cam_rd(csiphy, 0x8b4u) & 0xFFu,
	    cam_rd(csiphy, 0x8b8u) & 0xFFu, cam_rd(csiphy, 0x8bcu) & 0xFFu,
	    cam_rd(csiphy, 0x8c0u) & 0xFFu, cam_rd(csiphy, 0x8c4u) & 0xFFu,
	    cam_rd(csiphy, 0x8c8u) & 0xFFu, cam_rd(csiphy, 0x8ccu) & 0xFFu);
	printf("SWEET CAM: F3b: ON  phy1 st %02x %02x %02x %02x phy2 st %02x %02x %02x %02x\n",
	    cam_rd(csiphy, 0x18b0u) & 0xFFu, cam_rd(csiphy, 0x18b4u) & 0xFFu,
	    cam_rd(csiphy, 0x18b8u) & 0xFFu, cam_rd(csiphy, 0x18bcu) & 0xFFu,
	    cam_rd(csiphy, 0x28b0u) & 0xFFu, cam_rd(csiphy, 0x28b4u) & 0xFFu,
	    cam_rd(csiphy, 0x28b8u) & 0xFFu, cam_rd(csiphy, 0x28bcu) & 0xFFu);

	s0 = 0;
	s1 = 0;
	waited = 0;
	for (pass = 0; pass < 4u; pass++) {
		if (pass > 0u) {
			cam_csiphy0_cfg_variant(csiphy, strides[pass], ctrl5s[pass],
			    ctrl7s[pass], settles[pass]);
			cam_wr(csid, 0x64u, cam_rd(csid, 0x6Cu));
			cam_wr(csid, 0x04u, csid_cc0[pass]);
			cam_wr(csid, 0x08u, csid_cc1[pass]);
			cam_wr(csid, 0x14u, 0x2Bu);
			cam_wr(csid, 0x24u, 0x23u);
		}
		for (i = 0; i < 200u; i++) {
			s0 = cam_rd(vfe, 0x6Cu);
			s1 = cam_rd(vfe, 0x70u);
			if (s0 & 0x100u) {
				break;
			}
			cam_wait(1);
		}
		waited = i;
		(void)cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x0005u, &fc1);
		printf("SWEET CAM: F3b[p%u cc0=%05x cc1=%06x] fc %u->%u csid sh %08x tot %08x ecc %08x "
		    "st %08x irq0 %08x irq1 %08x\n",
		    pass, csid_cc0[pass], csid_cc1[pass], fc0, fc1,
		    cam_rd(csid, 0x78u), cam_rd(csid, 0x98u), cam_rd(csid, 0x9Cu),
		    cam_rd(csid, 0x6Cu), s0, s1);
		printf("SWEET CAM: F3b[p%u] phy st0-7 %02x %02x %02x %02x %02x %02x "
		    "%02x %02x\n", pass,
		    cam_rd(csiphy, 0x8b0u) & 0xFFu, cam_rd(csiphy, 0x8b4u) & 0xFFu,
		    cam_rd(csiphy, 0x8b8u) & 0xFFu, cam_rd(csiphy, 0x8bcu) & 0xFFu,
		    cam_rd(csiphy, 0x8c0u) & 0xFFu, cam_rd(csiphy, 0x8c4u) & 0xFFu,
		    cam_rd(csiphy, 0x8c8u) & 0xFFu, cam_rd(csiphy, 0x8ccu) & 0xFFu);
		if ((s0 & 0x100u) || cam_rd(csid, 0x98u) != 0u) {
			break;
		}
	}
	pp0 = cam_rd(vfe, 0x338u);
	cam_wait(50);
	pp1 = cam_rd(vfe, 0x338u);
	flush_dcache64((addr64_t)va, (unsigned)CAM_F3B_BUF, 0);

	for (i = 0; i < CAM_F3B_BUF; i += 4u) {
		v = *(volatile uint32_t *)(va + i);
		if (v == 0xA5A5A5A5u) {
			ns++;
		} else if (v == 0u) {
			nz++;
		} else {
			no++;
		}
	}

	printf("SWEET CAM: F3b: stream=%02x wait=%u irq0 %08x irq1 %08x\n",
	    ms, waited, s0, s1);
	printf("SWEET CAM: F3b: phy0 c5 %08x c6 %08x st %08x %08x %08x %08x\n",
	    cam_rd(csiphy, 0x814u), cam_rd(csiphy, 0x818u),
	    cam_rd(csiphy, 0x8b0u), cam_rd(csiphy, 0x8b4u),
	    cam_rd(csiphy, 0x8b8u), cam_rd(csiphy, 0x8bcu));
	printf("SWEET CAM: F3b: csid st %08x lhdr %08x tot %08x ecc %08x crc %08x\n",
	    cam_rd(csid, 0x6Cu), cam_rd(csid, 0x7Cu), cam_rd(csid, 0x98u),
	    cam_rd(csid, 0x9Cu), cam_rd(csid, 0xA0u));
	printf("SWEET CAM: F3b: ispif st0 %08x rdstat %08x\n",
	    cam_rd(ispif, CAM_ISPIF_VFE0_STAT0),
	    cam_rd(ispif, CAM_ISPIF_VFE0_RDISTAT0));
	printf("SWEET CAM: F3b: bus %08x viol %08x pp %08x->%08x; sent %u zero %u other %u\n",
	    cam_rd(vfe, 0xC94u), cam_rd(vfe, 0x7Cu), pp0, pp1, ns, nz, no);
	printf("SWEET CAM: F3b: ping %08x %08x %08x %08x pong %08x %08x %08x %08x\n",
	    *(volatile uint32_t *)(va), *(volatile uint32_t *)(va + 4),
	    *(volatile uint32_t *)(va + 8), *(volatile uint32_t *)(va + 12),
	    *(volatile uint32_t *)(va + CAM_F3B_SLOT),
	    *(volatile uint32_t *)(va + CAM_F3B_SLOT + 4),
	    *(volatile uint32_t *)(va + CAM_F3B_SLOT + 8),
	    *(volatile uint32_t *)(va + CAM_F3B_SLOT + 12));
	cam_f3b_dump_stats("tp2-p0", va);
	cam_f3b_dump_stats("tp2-p1", va + CAM_F3B_SLOT);
	if (cam_step == 10u) {
		cam_f4_dump_bayer("tp2", va, 160u, 4u);
	}

	/* 1065/1067: switch off test pattern, tune exposure/analog gain (AE),
	 * and capture a crisp real sensor frame. */
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0601u, 0x00u);
	(void)cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x0005u, &fc0);
	if (cam_step == 10u) {
		uint16_t fll = 0x03F0u, exp = 0x03E0u, again = 0x0100u; /* 1008 lines, ~65ms, 8x */
		unsigned luma;
		cam_f4_set_exp_gain(fll, exp, again);
		cam_wait(280);
		flush_dcache64((addr64_t)va, (unsigned)CAM_F3B_BUF, 0);
		luma = cam_f4_avg_luma(va);
		printf("SWEET CAM: F4b AE1 fll=%u exp=%u again=0x%x luma=%u\n",
		    fll, exp, again, luma);
		if (luma < 50u) {
			again = 0x0200u; /* 16x */
			cam_f4_set_exp_gain(fll, exp, again);
			cam_wait(280);
			flush_dcache64((addr64_t)va, (unsigned)CAM_F3B_BUF, 0);
			luma = cam_f4_avg_luma(va);
			printf("SWEET CAM: F4b AE2 fll=%u exp=%u again=0x%x luma=%u\n",
			    fll, exp, again, luma);
		} else if (luma > 175u) {
			again = 0x0060u; /* 3x */
			cam_f4_set_exp_gain(fll, exp, again);
			cam_wait(280);
			flush_dcache64((addr64_t)va, (unsigned)CAM_F3B_BUF, 0);
			luma = cam_f4_avg_luma(va);
			printf("SWEET CAM: F4b AE2 fll=%u exp=%u again=0x%x luma=%u\n",
			    fll, exp, again, luma);
		}
	} else {
		cam_wait(200);
		flush_dcache64((addr64_t)va, (unsigned)CAM_F3B_BUF, 0);
	}
	(void)cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x0005u, &fc1);
	printf("SWEET CAM: F3b: real fc %u->%u csid tot %08x ecc %08x crc %08x\n",
	    fc0, fc1, cam_rd(csid, 0x98u), cam_rd(csid, 0x9Cu), cam_rd(csid, 0xA0u));
	cam_f3b_dump_stats("real-p0", va);
	cam_f3b_dump_stats("real-p1", va + CAM_F3B_SLOT);
	if (cam_step == 10u) {
		cam_f4_dump_bayer("real", va, 320u, 240u);
	}

	/* Clean teardown. */
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0100u, 0x00u);
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0601u, 0x00u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xFFFFFCFFu);
	v = cam_rd(vfe, 0xCECu);
	cam_wr(vfe, 0xCECu, v & ~0x2u);
	cam_wr(csiphy, 0x814u, 0x0u);
	cam_wr(csiphy, 0x818u, 0x0u);
	cam_branch_off(0x3748u);
	cam_branch_off(0x3744u);
	cam_branch_off(0x3024u);
	cam_branch_off(CAM_MMCC_CSIPHY0_CBCR);
	/* Keep BIMC SMMU AHB/AXI clocks (0xe004/0xe008) on between captures so
	 * subsequent sensor switches keep the SMMU CB1 translation intact. */
	cam_branch_off(0x5024u);
	cam_branch_off(0x3c3cu);
	cam_branch_off(0x36bcu);
	cam_branch_off(0x36b8u);
	cam_branch_off(0x3730u);
	cam_branch_off(0x30d4u);
	cam_branch_off(0x30e4u);
	cam_branch_off(0x30b4u);
	cam_branch_off(0x30bcu);
	cam_branch_off(0x3704u);
	cam_branch_off(0x3720u);
	cam_branch_off(0x36a8u);
	cam_branch_off(0x3668u);
	/* Keep VFE0 GDSCR powered on between /dev/lvcam captures: collapsing it
	 * leaves VFE0/VBIF/TBU dead for subsequent sensor switches. */
	cam_ahb_power_down();
	cam_domain_power_down();
	cam_i2c_give();
	cam_f1_rails_down();
	printf("SWEET CAM: F3b done\n");
}


/* === F5a: /dev/lvcam char device (userspace camera interface) === */

#define LVCAM_MODE_640x480           0u
#define LVCAM_MODE_1296x972          1u
#define LVCAM_MODE_2592x1944         2u
#define LVCAM_MODE_S5KGM1_1280x720   3u
#define LVCAM_MODE_OV13855_2112x1568 4u

#define LVCAM_FMT_RAW10_GRBG         0u
#define LVCAM_FMT_RAW10_BGGR         1u

#define LVCAM_FLAG_HAS_FRAME (1u << 0)
#define LVCAM_FLAG_OVERFLOW  (1u << 2)

struct lvcam_info {
	uint32_t width;
	uint32_t height;
	uint32_t stride;
	uint32_t frame_bytes;
	uint32_t format;      /* 0 = RAW10 packed GRBG */
	uint32_t mode;        /* LVCAM_MODE_* */
	uint32_t flags;
	uint32_t seq;
	uint32_t csid_ecc;
	uint32_t csid_crc;
	uint32_t vfe_bus;
	uint32_t again;
	uint32_t exp;
	uint32_t luma;
};

struct lvcam_capture_req {
	uint32_t mode;        /* LVCAM_MODE_* */
	uint32_t tp;          /* 0 = real image, 2 = colour bars */
	uint32_t exp;         /* 0 = mode default */
	uint32_t again;       /* 0 = 2-step AE */
};

#define LVCAM_IOC_INFO    _IOR('L', 1, struct lvcam_info)
#define LVCAM_IOC_CAPTURE _IOWR('L', 2, struct lvcam_capture_req)
#define LVCAM_IOC_STOP    _IO('L', 3)
#define LVCAM_IOC_TORCH   _IOW('L', 4, uint32_t)

extern int lavender_flash_set_torch(int on, uint8_t itarget);

#define LVCAM_SLOT_MAX    6553600u          /* 6.25 MiB */
#define LVCAM_BUF_MAX     (2u * LVCAM_SLOT_MAX) /* 12.5 MiB */

static struct lvcam_info g_lvcam_info;
static vm_offset_t g_lvcam_va;
static uint64_t g_lvcam_pa;
static int g_lvcam_cmajor = -1;
static int g_lvcam_busy;

static int
lvcam_ensure_buf(void)
{
	ppnum_t pn;

	if (g_lvcam_va != 0 && g_lvcam_pa != 0) {
		return 0;
	}
	if (kmem_alloc_contig(kernel_map, &g_lvcam_va, LVCAM_BUF_MAX,
	    PAGE_MASK, 0, 0, KMA_DATA | KMA_ZERO | KMA_PERMANENT,
	    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		g_lvcam_va = 0;
		return ENOMEM;
	}
	pn = pmap_find_phys(kernel_pmap, (addr64_t)g_lvcam_va);
	if (pn == 0) {
		g_lvcam_va = 0;
		return ENOMEM;
	}
	g_lvcam_pa = ptoa_64(pn);
	return 0;
}

static unsigned
lvcam_sample_luma(vm_offset_t va, unsigned w, unsigned h, unsigned stride)
{
	uint64_t sum = 0u;
	unsigned sy, sx, cnt = 0u, step_y, step_x;

	step_y = (h >= 960u) ? 32u : 16u;
	step_x = (w >= 1200u) ? 32u : 16u;
	for (sy = h / 12u; sy < (h * 11u) / 12u; sy += step_y) {
		for (sx = w / 12u; sx < (w * 11u) / 12u; sx += step_x) {
			unsigned off = sy * stride + (sx >> 2) * 5u + (sx & 3u);
			sum += *(volatile uint8_t *)(va + off);
			cnt++;
		}
	}
	return cnt ? (unsigned)(sum / cnt) : 0u;
}

static int lvcam_dev_capture_s5kgm1(const struct lvcam_capture_req *req);
static int lvcam_dev_capture_ov13855(const struct lvcam_capture_req *req);

static int
lvcam_dev_capture(const struct lvcam_capture_req *req)
{
	unsigned w, h, stride, fsz, slot;
	const struct cam_s5k_reg *tbl;
	unsigned tbl_n;
	uint16_t fll, exp, again;
	uint32_t v, i, s0 = 0, s1 = 0, bus_err, ecc, crc;
	uint8_t id0 = 0, id1 = 0;
	unsigned luma;
	vm_offset_t csid, ispif;
	int err;

	if (g_lvcam_busy) {
		return EBUSY;
	}
	if (req->mode == LVCAM_MODE_S5KGM1_1280x720) {
		return lvcam_dev_capture_s5kgm1(req);
	}
	if (req->mode == LVCAM_MODE_OV13855_2112x1568) {
		return lvcam_dev_capture_ov13855(req);
	}
	g_lvcam_busy = 1;

	switch (req->mode) {
	case LVCAM_MODE_640x480:
		w = 640u; h = 480u; stride = 800u; fsz = 384000u;
		slot = 524288u;
		tbl = cam_s5k5e8_res3_640x480;
		tbl_n = (unsigned)(sizeof(cam_s5k5e8_res3_640x480) / sizeof(tbl[0]));
		fll = 0x03F0u; exp = 0x03E0u;
		break;
	case LVCAM_MODE_1296x972:
		w = 1296u; h = 972u; stride = 1624u; fsz = 1578528u;
		slot = 2097152u;
		tbl = cam_s5k5e8_res1_1296x972;
		tbl_n = (unsigned)(sizeof(cam_s5k5e8_res1_1296x972) / sizeof(tbl[0]));
		fll = 0x0426u; exp = 0x041Eu;
		break;
	case LVCAM_MODE_2592x1944:
		w = 2592u; h = 1944u; stride = 3240u; fsz = 6298560u;
		slot = LVCAM_SLOT_MAX;
		tbl = cam_s5k5e8_res0_2592x1944;
		tbl_n = (unsigned)(sizeof(cam_s5k5e8_res0_2592x1944) / sizeof(tbl[0]));
		fll = 0x07B0u; exp = 0x07AAu;
		break;
	default:
		g_lvcam_busy = 0;
		return EINVAL;
	}
	if (req->exp != 0u) {
		exp = (uint16_t)req->exp;
		if (exp >= fll) {
			fll = (uint16_t)(exp + 8u);
		}
	}
	again = (req->again != 0u) ? (uint16_t)req->again : 0x0100u;

	if (mmcc == 0) {
		mmcc = ml_io_map(CAM_MMCC_PA, CAM_MMCC_SIZE);
	}
	if (tlmm == 0) {
		tlmm = ml_io_map(CAM_TLMM_SOUTH_PA, CAM_TLMM_SOUTH_SIZE);
	}
	if (mmcc == 0 || tlmm == 0) {
		g_lvcam_busy = 0;
		return ENXIO;
	}
	err = lvcam_ensure_buf();
	if (err != 0) {
		g_lvcam_busy = 0;
		return err;
	}

	cam_f1_rails_up();
	cam_i2c_take();
	if (cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x0000u, &id0) != 0 ||
	    cam_i2c_rd8(CAM_S5K5E8_ADDR, 0x0001u, &id1) != 0 ||
	    ((id0 << 8) | id1) != 0x5E80u) {
		cam_i2c_give();
		cam_f1_rails_down();
		g_lvcam_busy = 0;
		return ENODEV;
	}

	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0100u, 0x00u);
	cam_s5k_write_table(cam_s5k5e8_init,
	    (unsigned)(sizeof(cam_s5k5e8_init) / sizeof(cam_s5k5e8_init[0])));
	cam_s5k_write_table(tbl, tbl_n);
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0600u, 0x00u);
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0601u, (uint8_t)(req->tp ? 2u : 0u));
	if (req->mode == LVCAM_MODE_2592x1944) {
		/* Halve line rate (~15fps) for zero VFE WM0 overflow at 5MP. */
		(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0342u, 0x16u);
		(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0343u, 0x50u);
	}

	if (cam_domain_power_up() != 0) {
		cam_i2c_give();
		cam_f1_rails_down();
		g_lvcam_busy = 0;
		return EIO;
	}
	cam_ahb_power_up();
	v = cam_rd(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR);
	if ((v & CAM_GDSC_SW_COLLAPSE) != 0 || (v & CAM_GDSC_PWR_ON) == 0) {
		cam_wr(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR,
		    v & ~CAM_GDSC_SW_COLLAPSE);
		(void)cam_poll(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR,
		    CAM_GDSC_PWR_ON, CAM_GDSC_PWR_ON, 20);
	}
	cam_vfe_clk_576();
	cam_rcg_on(CAM_MMCC_VFE0_CLK_SRC, CAM_CFG_VFE0_576MHZ);
	cam_rcg_on(CAM_MMCC_CSI0_CLK_SRC, CAM_CFG_CSI0_200MHZ);
	cam_rcg_on(CAM_MMCC_CSIPHY_SRC, CAM_CFG_CSI0_200MHZ);
	cam_rcg_on(CAM_MMCC_CSIPHY0_TIMER, CAM_CFG_CSI0_200MHZ);
	(void)cam_branch_on(CAM_MMCC_CSIPHY0_CBCR);
	(void)cam_branch_on(0x3668u);
	(void)cam_branch_on(0x36a8u);
	(void)cam_branch_on(0x3720u);
	(void)cam_branch_on(0x3704u);
	(void)cam_branch_on(0x30bcu);
	(void)cam_branch_on(0x30b4u);
	(void)cam_branch_on(0x30e4u);
	(void)cam_branch_on(0x30d4u);
	(void)cam_branch_on(0x3730u);
	(void)cam_branch_on(0x36b8u);
	(void)cam_branch_on(0x36bcu);
	(void)cam_branch_on(0x3c3cu);
	(void)cam_branch_on(0x5024u);
	(void)cam_branch_on(0xe004u);
	(void)cam_branch_on(0xe008u);
	(void)cam_branch_on(0x3024u);
	(void)cam_branch_on(0x3744u);
	(void)cam_branch_on(0x3748u);

	if (camss == 0) { camss = ml_io_map(CAM_CAMSS_PA, CAM_CAMSS_SIZE); }
	if (vfe == 0) { vfe = ml_io_map(CAM_VFE0_PA, CAM_VFE0_SIZE); }
	if (vbif == 0) { vbif = ml_io_map(CAM_VFE_VBIF_PA, CAM_VFE_VBIF_SIZE); }
	if (smmu_mmss == 0) { smmu_mmss = ml_io_map(CAM_SMMU_PA, CAM_SMMU_SIZE); }
	if (csiphy == 0) { csiphy = ml_io_map(CAM_CSIPHY_PA, CAM_CSIPHY_SIZE); }
	if (camss == 0 || vfe == 0 || vbif == 0 || smmu_mmss == 0 || csiphy == 0) {
		cam_i2c_give();
		cam_f1_rails_down();
		g_lvcam_busy = 0;
		return ENXIO;
	}
	if (cam_smmu_cb == 0) {
		cam_smmu_vfe_translate();
	}

	for (i = 0; i < 2u * slot; i += 4u) {
		*(volatile uint32_t *)(g_lvcam_va + i) = 0xA5A5A5A5u;
	}
	flush_dcache64((addr64_t)g_lvcam_va, (unsigned)(2u * slot), 0);

	csid = camss + CAM_CSID0_OFF;
	ispif = camss + CAM_ISPIF_OFF;

	v = cam_rd(camss, 0x120u);
	cam_wr(camss, 0x120u, v & ~0xFu);
	cam_csiphy0_start_2lane(csiphy, 0x14u);

	cam_wr(csid, 0x10u, 0x7FFFu);
	for (i = 0; i < 200u; i++) {
		if (cam_rd(csid, 0x6Cu) & 0x800u) { break; }
		cam_wait(1);
	}
	cam_wr(csid, 0x64u, cam_rd(csid, 0x6Cu));
	cam_wr(csid, 0x04u, 0x32101u);
	cam_wr(csid, 0x08u, 0xFu);
	cam_wr(csid, 0x14u, 0x2Bu);
	cam_wr(csid, 0x24u, 0x23u);

	v = cam_rd(camss, 0x28u);
	cam_wr(camss, 0x28u, v & ~0xFu); /* rdi_clk_mux -> CSID0 BEFORE ISPIF reset! */
	cam_wr(ispif, CAM_ISPIF_RST_CMD, CAM_ISPIF_RST_MASK);
	for (i = 0; i < 200u; i++) {
		if (cam_rd(ispif, CAM_ISPIF_VFE0_STAT0) & (1u << 27)) { break; }
		cam_wait(1);
	}
	cam_wr(ispif, CAM_ISPIF_VFE0_CTRL0, 1u << 6);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK0, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK1, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK2, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CLR0, 0xFFFFFFFFu);
	cam_wr(ispif, CAM_ISPIF_VFE0_CLR0 + 4u, 0xFFFFFFFFu);
	cam_wr(ispif, CAM_ISPIF_VFE0_CLR0 + 8u, 0xFFFFFFFFu);
	cam_wr(ispif, CAM_ISPIF_VFE0_INSEL, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xAAAAAAAAu);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD1, 0xAAAAAAAAu);
	cam_wr(ispif, CAM_ISPIF_VFE0_RDICID0, 1u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK0, 0x0A493249u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK1, 0x02493249u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK2, 0x00001249u);
	cam_wr(ispif, CAM_ISPIF_IRQ_GCLR, 0x1u);

	cam_wr(vfe, 0x18u, 0x3F7u);
	cam_wait(10);
	cam_wr(vfe, 0x64u, 0xFFFFFFFFu);
	cam_wr(vfe, 0x68u, 0xFFFFFFFFu);
	cam_wr(vfe, 0x58u, 1u);
	cam_wr(vfe, 0x84u, 0x101u);
	cam_wr(vfe, 0x400u, 0x0u);
	cam_wr(vbif, 0x124u, 0x3u);
	cam_wr(vbif, 0xacu, 0x40u);
	cam_wr(vbif, 0xd0u, 0x1010u);
	for (i = 0; i < 8u; i++) { cam_wr(vfe, 0x404u + 4u * i, cam_vfe_qos[i]); }
	for (i = 0; i < 17u; i++) { cam_wr(vfe, 0x424u + 4u * i, cam_vfe_ds[i]); }
	cam_wr(vfe, 0x3Cu, 0x1u);
	cam_wr(vfe, 0xA0u + 0x04u, (uint32_t)g_lvcam_pa);
	cam_wr(vfe, 0xA0u + 0x08u, (uint32_t)(g_lvcam_pa + slot));
	cam_wr(vfe, 0xA0u + 0x0Cu, (uint32_t)(g_lvcam_pa + slot));
	cam_wr(vfe, 0xA0u + 0x10u, (uint32_t)(g_lvcam_pa + 2u * slot));
	cam_wr(vfe, 0xA0u + 0x14u, 0x2u);
	cam_wr(vfe, 0xA0u + 0x1Cu, 0x0u);
	cam_wr(vfe, 0xA0u + 0x20u, 0x2u);
	cam_wr(vfe, 0xA0u + 0x24u, 0x1u);
	cam_wr(vfe, 0xA0u + 0x28u, 0xFFFFFFFFu);
	cam_wr(vfe, 0xA0u + 0x18u, 0x6DFu); /* 1760-block UB FIFO (2.58x 0x2AA) for 5000 B/line */
	for (i = 1u; i < 7u; i++) { cam_wr(vfe, 0xA0u + 0x2Cu * i + 0x18u, 0x0u); }
	cam_wr(vfe, 0x90u, 0xC00u);
	cam_wr(vfe, 0x46Cu, 0x7u);
	cam_wr(vfe, 0x5Cu, 0x80000120u);
	cam_wr(vfe, 0x60u, 0x20000380u);
	cam_wr(vfe, 0x58u, 1u);
	v = cam_rd(vfe, 0xCECu);
	cam_wr(vfe, 0xCECu, v | 0x2u);
	cam_wr(vfe, 0x80u, 0x1u);
	cam_wr(vfe, 0x4ACu, 0x2u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xFFFFFDFFu);

	for (i = 0; i < 11u; i++) { cam_wr(csiphy, 0x858u + 4u * i, 0xFFu); }
	cam_wr(csiphy, 0x828u, 0x01u);
	cam_wait(1);
	cam_wr(csiphy, 0x828u, 0x00u);

	cam_s5k_write_table(cam_s5k5e8_start,
	    (unsigned)(sizeof(cam_s5k5e8_start) / sizeof(cam_s5k5e8_start[0])));
	cam_f4_set_exp_gain(fll, exp, again);
	for (i = 0; i < 400u; i++) {
		s0 = cam_rd(vfe, 0x6Cu);
		s1 = cam_rd(vfe, 0x70u);
		if (s0 & 0x100u) { break; }
		cam_wait(1);
	}
	cam_wait(250);
	flush_dcache64((addr64_t)g_lvcam_va, (unsigned)(2u * slot), 0);
	luma = lvcam_sample_luma(g_lvcam_va, w, h, stride);
	if (req->tp == 0u && req->again == 0u) {
		if (luma < 50u) {
			again = 0x0200u;
			cam_f4_set_exp_gain(fll, exp, again);
			cam_wait(280);
			flush_dcache64((addr64_t)g_lvcam_va, (unsigned)(2u * slot), 0);
			luma = lvcam_sample_luma(g_lvcam_va, w, h, stride);
		} else if (luma > 165u) {
			again = 0x0060u;
			cam_f4_set_exp_gain(fll, exp, again);
			cam_wait(280);
			flush_dcache64((addr64_t)g_lvcam_va, (unsigned)(2u * slot), 0);
			luma = lvcam_sample_luma(g_lvcam_va, w, h, stride);
		}
	}
	s0 = cam_rd(vfe, 0x6Cu);
	s1 = cam_rd(vfe, 0x70u);
	bus_err = cam_rd(vfe, 0xC94u);
	ecc = cam_rd(csid, 0x9Cu);
	crc = cam_rd(csid, 0xA0u);

	/* Clean teardown so sensor/CAMSS stay cool between captures. */
	(void)cam_i2c_wr8(CAM_S5K5E8_ADDR, 0x0100u, 0x00u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xFFFFFCFFu);
	v = cam_rd(vfe, 0xCECu);
	cam_wr(vfe, 0xCECu, v & ~0x2u);
	cam_wr(csiphy, 0x814u, 0x0u);
	cam_wr(csiphy, 0x818u, 0x0u);
	cam_branch_off(0x3748u);
	cam_branch_off(0x3744u);
	cam_branch_off(0x3024u);
	cam_branch_off(CAM_MMCC_CSIPHY0_CBCR);
	/* Keep BIMC SMMU AHB/AXI clocks (0xe004/0xe008) on between captures so
	 * subsequent sensor switches keep the SMMU CB1 translation intact. */
	cam_branch_off(0x5024u);
	cam_branch_off(0x3c3cu);
	cam_branch_off(0x36bcu);
	cam_branch_off(0x36b8u);
	cam_branch_off(0x3730u);
	cam_branch_off(0x30d4u);
	cam_branch_off(0x30e4u);
	cam_branch_off(0x30b4u);
	cam_branch_off(0x30bcu);
	cam_branch_off(0x3704u);
	cam_branch_off(0x3720u);
	cam_branch_off(0x36a8u);
	cam_branch_off(0x3668u);
	/* Keep VFE0 GDSCR powered on between /dev/lvcam captures: collapsing it
	 * leaves VFE0/VBIF/TBU dead for subsequent sensor switches. */
	cam_ahb_power_down();
	cam_domain_power_down();
	cam_i2c_give();
	cam_f1_rails_down();

	g_lvcam_info.width = w;
	g_lvcam_info.height = h;
	g_lvcam_info.stride = stride;
	g_lvcam_info.frame_bytes = fsz;
	g_lvcam_info.format = 0u;
	g_lvcam_info.mode = req->mode;
	g_lvcam_info.flags = LVCAM_FLAG_HAS_FRAME |
	    ((s1 & 0x200u) ? LVCAM_FLAG_OVERFLOW : 0u);
	g_lvcam_info.seq++;
	g_lvcam_info.csid_ecc = ecc;
	g_lvcam_info.csid_crc = crc;
	g_lvcam_info.vfe_bus = bus_err;
	g_lvcam_info.again = again;
	g_lvcam_info.exp = exp;
	g_lvcam_info.luma = luma;

	printf("SWEET CAM: /dev/lvcam cap #%u mode=%u %ux%u fsz=%u luma=%u again=0x%x "
	    "ecc=%08x crc=%08x irq0=%08x irq1=%08x\n",
	    g_lvcam_info.seq, req->mode, w, h, fsz, luma, again, ecc, crc, s0, s1);
	g_lvcam_busy = 0;
	return 0;
}

static int
lvcam_open(__unused dev_t dev, __unused int flags, __unused int devtype,
    __unused struct proc *p)
{
	return 0;
}

static int
lvcam_close(__unused dev_t dev, __unused int flags, __unused int devtype,
    __unused struct proc *p)
{
	return 0;
}

static int
lvcam_read(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	off_t off;
	user_ssize_t avail, n;

	if ((g_lvcam_info.flags & LVCAM_FLAG_HAS_FRAME) == 0u ||
	    g_lvcam_va == 0) {
		return EAGAIN;
	}
	off = uio_offset(uio);
	if (off < 0) {
		return EINVAL;
	}
	if ((uint64_t)off >= (uint64_t)g_lvcam_info.frame_bytes) {
		return 0;
	}
	avail = (user_ssize_t)((uint64_t)g_lvcam_info.frame_bytes - (uint64_t)off);
	n = uio_resid(uio);
	if (n > avail) {
		n = avail;
	}
	if (n <= 0) {
		return 0;
	}
	return uiomove((caddr_t)(g_lvcam_va + (vm_offset_t)off), (int)n, uio);
}

static int
lvcam_ioctl(__unused dev_t dev, u_long cmd, caddr_t data, __unused int fflag,
    __unused struct proc *p)
{
	switch (cmd) {
	case LVCAM_IOC_INFO:
		*(struct lvcam_info *)data = g_lvcam_info;
		return 0;
	case LVCAM_IOC_CAPTURE: {
		int err;
		g_lvcam_fast = 1;
		err = lvcam_dev_capture((const struct lvcam_capture_req *)data);
		g_lvcam_fast = 0;
		return err;
	}
	case LVCAM_IOC_STOP:
		return 0;
	case LVCAM_IOC_TORCH: {
		uint32_t level = *(const uint32_t *)data;
		if (level == 0u) {
			return lavender_flash_set_torch(0, 0x04u);
		}
		if (level > 0x0fu) {
			level = 0x0fu;
		}
		return lavender_flash_set_torch(1, (uint8_t)level);
	}
	default:
		return ENOTTY;
	}
}

/*
 * 1160: one frame for the in-kernel consumer (LavenderCamIn.cpp).  *raw is the
 * RAW10 capture buffer, valid until the next capture.
 */
int lavcam_kernel_capture(uint32_t mode, const uint8_t **raw, uint32_t *width,
    uint32_t *height, uint32_t *stride, uint32_t *bggr);
int
lavcam_kernel_capture(uint32_t mode, const uint8_t **raw, uint32_t *width,
    uint32_t *height, uint32_t *stride, uint32_t *bggr)
{
	struct lvcam_capture_req req;
	int err;

	bzero(&req, sizeof(req));
	req.mode = mode;
	g_lvcam_fast = 1;
	err = lvcam_dev_capture(&req);
	g_lvcam_fast = 0;
	if (err != 0 || g_lvcam_va == 0) {
		return err != 0 ? err : EAGAIN;
	}
	*raw = (const uint8_t *)g_lvcam_va;
	*width = g_lvcam_info.width;
	*height = g_lvcam_info.height;
	*stride = g_lvcam_info.stride;
	*bggr = mode == LVCAM_MODE_OV13855_2112x1568;
	return 0;
}

static const struct cdevsw lvcam_cdevsw = {
	.d_open       = lvcam_open,
	.d_close      = lvcam_close,
	.d_read       = lvcam_read,
	.d_write      = eno_rdwrt,
	.d_ioctl      = lvcam_ioctl,
	.d_stop       = eno_stop,
	.d_reset      = eno_reset,
	.d_ttys       = NULL,
	.d_select     = eno_select,
	.d_mmap       = eno_mmap,
	.d_strategy   = eno_strat,
	.d_reserved_1 = eno_getc,
	.d_reserved_2 = eno_putc,
	.d_type       = 0,
};

static void
lvcam_dev_register(void)
{
	if (g_lvcam_cmajor >= 0) {
		return;
	}
	g_lvcam_cmajor = cdevsw_add(-1, &lvcam_cdevsw);
	if (g_lvcam_cmajor < 0) {
		printf("SWEET CAM: /dev/lvcam cdevsw_add failed\n");
		return;
	}
	devfs_make_node(makedev(g_lvcam_cmajor, 0), DEVFS_CHAR,
	    UID_ROOT, GID_OPERATOR, 0666, "lvcam");
	printf("SWEET CAM: registered /dev/lvcam (major %d)\n", g_lvcam_cmajor);
}


/* === F6a: probe camera@2 (front) and camera@1 (rear main 48MP) on CCI1 === */

static void
cam_f6_mclk_set(unsigned rcg_off, unsigned cbcr_off, unsigned gpio, int on)
{
	uint32_t v;

	if (!on) {
		cam_branch_off(cbcr_off);
		cam_wr(tlmm, gpio * 0x1000u, 0x01u); /* back to safe input */
		return;
	}
	/* Ensure MMPLL10 is locked at 576 MHz (same as MCLK0). */
	v = cam_rd(mmcc, 0x190u); /* MMPLL10_MODE */
	if ((v & (1u << 31)) == 0u) {
		cam_vfe_clk_576();
	}
	cam_wr(mmcc, rcg_off + CAM_RCG_M_REG, 0x00000001u);
	cam_wr(mmcc, rcg_off + CAM_RCG_N_REG, 0x000000e8u);
	cam_wr(mmcc, rcg_off + CAM_RCG_D_REG, 0x000000e7u);
	cam_wr(mmcc, rcg_off + 0x04u, CAM_RCG_CFG_MCLK0_24MHZ);
	cam_wr(mmcc, rcg_off, 0x1u);
	(void)cam_poll(mmcc, rcg_off, 0x1u, 0u, 20);
	(void)cam_branch_on(cbcr_off);
	/* TLMM func 1 = cam_mclk, 2mA drive, no pull */
	cam_wr(tlmm, gpio * 0x1000u, (1u << 2) | (0u << 6) | 0u);
}

static void
cam_f6_scan_cci1(const char *label)
{
	unsigned addr, found = 0u;
	uint8_t b0, b1, b2;

	printf("SWEET CAM: F6a[%s]: scanning CCI1 (sda=gpio%u scl=gpio%u)\n",
	    label, cam_cci_sda, cam_cci_scl);
	if (cam_i2c_take() != 0) {
		printf("SWEET CAM: F6a[%s]: CCI1 bus take failed\n", label);
		return;
	}
	for (addr = 0x08u; addr <= 0x77u; addr++) {
		/* Probe with a 1-byte read from reg 0x0000 (Samsung/Sony/EEPROM). */
		b0 = b1 = b2 = 0xFFu;
		if (cam_i2c_rd8((uint8_t)addr, 0x0000u, &b0) == 0) {
			(void)cam_i2c_rd8((uint8_t)addr, 0x0001u, &b1);
			printf("SWEET CAM: F6a[%s]: ACK 0x%02x  reg00=%02x%02x",
			    label, addr, b0, b1);
			b0 = b1 = b2 = 0xFFu;
			if (cam_i2c_rd8((uint8_t)addr, 0x300Au, &b0) == 0 &&
			    cam_i2c_rd8((uint8_t)addr, 0x300Bu, &b1) == 0) {
				(void)cam_i2c_rd8((uint8_t)addr, 0x300Cu, &b2);
				printf("  ov300a=%02x%02x%02x", b0, b1, b2);
			}
			printf("\n");
			found++;
		}
	}
	printf("SWEET CAM: F6a[%s]: %u device(s) ACKed\n", label, found);
	cam_i2c_give();
}

static void
cam_f6a_probe_others(void)
{
	struct cam_pad pad_c2, pad_c3;
	int saved_c2 = 0, saved_c3 = 0;
	unsigned orig_sda = cam_cci_sda, orig_scl = cam_cci_scl;

	if (mmcc == 0) { mmcc = ml_io_map(CAM_MMCC_PA, CAM_MMCC_SIZE); }
	if (tlmm == 0) { tlmm = ml_io_map(CAM_TLMM_SOUTH_PA, CAM_TLMM_SOUTH_SIZE); }
	if (mmcc == 0 || tlmm == 0) {
		printf("SWEET CAM: F6a: mmcc/tlmm map failed\n");
		return;
	}
	cam_cci_sda = 38u;
	cam_cci_scl = 39u;

	/* --- 1. camera@2 (front: MCLK1=gpio33, RESET1=gpio47, STBY1=gpio45,
	 *        VANA=gpio46, VDIG=PM660L pad 3 = 0xc2) --- */
	printf("SWEET CAM: F6a: powering camera@2 (front, csiphy2/csid2)\n");
	cam_tlmm_drive(47u, 0); /* RESET1 low */
	cam_tlmm_drive(45u, 0); /* STBY1 low */
	cam_tlmm_drive(46u, 1); /* VANA 2.8V on */
	cam_wait(5);
	saved_c2 = (cam_pad_save(CAM_PM660L_SID, 0xC2u, &pad_c2) == 0);
	if (saved_c2) {
		cam_dvdd = pad_c2;
		(void)cam_pad_drive(CAM_PM660L_SID, 0xC2u, 1);
	}
	cam_wait(5);
	cam_f6_mclk_set(0x3390u, 0x33B4u, 33u, 1); /* MCLK1 24 MHz */
	cam_wait(5);
	cam_tlmm_drive(45u, 1); /* STBY1 high */
	cam_wait(5);
	cam_tlmm_drive(47u, 1); /* RESET1 high */
	cam_wait(20);
	cam_f6_scan_cci1("cam2-front");
	cam_tlmm_drive(47u, 0);
	cam_tlmm_drive(45u, 0);
	cam_f6_mclk_set(0x3390u, 0x33B4u, 33u, 0);
	if (saved_c2) {
		cam_pad_restore(CAM_PM660L_SID, 0xC2u, &pad_c2);
	}
	cam_tlmm_drive(46u, 0);
	printf("SWEET CAM: F6a: cam2 powered down\n");
	cam_wait(300);

	/* --- 2. camera@1 (rear main 48MP: MCLK3=gpio35, RESET3=gpio52,
	 *        VAF=gpio50, VANA=gpio62, VDIG=PM660L pad 4 = 0xc3) --- */
	printf("SWEET CAM: F6a: powering camera@1 (rear main 48MP, csiphy1/csid1)\n");
	cam_tlmm_drive(52u, 0); /* RESET3 low */
	cam_tlmm_drive(50u, 0); /* VAF low */
	{
		vm_offset_t tlmm_c = ml_io_map(0x03500000ull, 0x00400000u);
		if (tlmm_c != 0) {
			cam_wr(tlmm_c, 62u * 0x1000u + 4u, CAM_TLMM_OUT_HIGH);
			cam_wr(tlmm_c, 62u * 0x1000u, CAM_TLMM_OE);
		}
	}
	cam_wait(5);
	saved_c3 = (cam_pad_save(CAM_PM660L_SID, 0xC3u, &pad_c3) == 0);
	if (saved_c3) {
		cam_dvdd = pad_c3;
		(void)cam_pad_drive(CAM_PM660L_SID, 0xC3u, 1);
	}
	cam_wait(5);
	cam_f6_mclk_set(0x33F0u, 0x3414u, 35u, 1); /* MCLK3 24 MHz */
	cam_wait(5);
	cam_tlmm_drive(50u, 1); /* VAF on */
	cam_wait(5);
	cam_tlmm_drive(52u, 1); /* RESET3 high */
	cam_wait(20);
	cam_f6_scan_cci1("cam1-rear48m");
	cam_tlmm_drive(52u, 0);
	cam_tlmm_drive(50u, 0);
	cam_f6_mclk_set(0x33F0u, 0x3414u, 35u, 0);
	if (saved_c3) {
		cam_pad_restore(CAM_PM660L_SID, 0xC3u, &pad_c3);
	}
	{
		vm_offset_t tlmm_c = ml_io_map(0x03500000ull, 0x00400000u);
		if (tlmm_c != 0) {
			cam_wr(tlmm_c, 62u * 0x1000u + 4u, 0u);
			cam_wr(tlmm_c, 62u * 0x1000u, CAM_TLMM_OE);
		}
	}

	cam_cci_sda = orig_sda;
	cam_cci_scl = orig_scl;
	printf("SWEET CAM: F6a done\n");
}


static void
cam_f6b_probe_cam1(void)
{
	struct cam_pad pad_c3;
	int saved_c3 = 0;
	unsigned orig_sda = cam_cci_sda, orig_scl = cam_cci_scl;

	if (mmcc == 0) { mmcc = ml_io_map(CAM_MMCC_PA, CAM_MMCC_SIZE); }
	if (tlmm == 0) { tlmm = ml_io_map(CAM_TLMM_SOUTH_PA, CAM_TLMM_SOUTH_SIZE); }
	if (mmcc == 0 || tlmm == 0) {
		printf("SWEET CAM: F6b: mmcc/tlmm map failed\n");
		return;
	}
	cam_cci_sda = 38u;
	cam_cci_scl = 39u;

	printf("SWEET CAM: F6b step 1: RESET3 gpio52 low\n");
	cam_wait(300);
	cam_tlmm_drive(52u, 0);

	printf("SWEET CAM: F6b step 2: VAF gpio50 low\n");
	cam_wait(300);
	cam_tlmm_drive(50u, 0);

	printf("SWEET CAM: F6b step 3: map TLMM north gpio62 (0x0393e000, 4K)\n");
	cam_wait(300);
	vm_offset_t tlmm_g62 = ml_io_map(0x0393e000ull, 0x1000u);
	if (tlmm_g62 == 0) {
		printf("SWEET CAM: F6b: TLMM north gpio62 map failed\n");
		cam_cci_sda = orig_sda;
		cam_cci_scl = orig_scl;
		return;
	}
	printf("SWEET CAM: F6b step 3b: gpio62 north ctl=%08x io=%08x -> drive high\n",
	    cam_rd(tlmm_g62, 0u), cam_rd(tlmm_g62, 4u));
	cam_wait(300);
	cam_wr(tlmm_g62, 4u, CAM_TLMM_OUT_HIGH);
	cam_wr(tlmm_g62, 0u, CAM_TLMM_OE);

	printf("SWEET CAM: F6b step 4: save PM660L pad 0xc3\n");
	cam_wait(300);
	saved_c3 = (cam_pad_save(CAM_PM660L_SID, 0xC3u, &pad_c3) == 0);
	if (saved_c3) {
		printf("SWEET CAM: F6b step 5: drive PM660L pad 0xc3 high\n");
		cam_wait(300);
		cam_dvdd = pad_c3;
		(void)cam_pad_drive(CAM_PM660L_SID, 0xC3u, 1);
	} else {
		printf("SWEET CAM: F6b: pad 0xc3 save failed\n");
	}

	printf("SWEET CAM: F6b step 6: enable MCLK3 (gpio35, 24 MHz)\n");
	cam_wait(300);
	cam_f6_mclk_set(0x33F0u, 0x3414u, 35u, 1);

	printf("SWEET CAM: F6b step 7: VAF gpio50 high\n");
	cam_wait(300);
	cam_tlmm_drive(50u, 1);

	printf("SWEET CAM: F6b step 8: RESET3 gpio52 high\n");
	cam_wait(300);
	cam_tlmm_drive(52u, 1);

	printf("SWEET CAM: F6b step 9: scan CCI1\n");
	cam_wait(300);
	cam_f6_scan_cci1("cam1-rear48m");

	cam_tlmm_drive(52u, 0);
	cam_tlmm_drive(50u, 0);
	cam_f6_mclk_set(0x33F0u, 0x3414u, 35u, 0);
	if (saved_c3) {
		cam_pad_restore(CAM_PM660L_SID, 0xC3u, &pad_c3);
	}
	cam_wr(tlmm_g62, 4u, 0u);
	cam_wr(tlmm_g62, 0u, CAM_TLMM_OE);

	cam_cci_sda = orig_sda;
	cam_cci_scl = orig_scl;
	printf("SWEET CAM: F6b done\n");
}


static void
cam_ov13855_write_table(const struct cam_s5k_reg *tbl, unsigned n)
{
	unsigned i;

	for (i = 0u; i < n; i++) {
		(void)cam_i2c_wr8(0x36u, tbl[i].reg, tbl[i].val);
		if (tbl[i].delay != 0u) {
			cam_wait(tbl[i].delay);
		}
	}
}

static void
cam_f6c_ov13855(void)
{
	const unsigned w = 2112u, h = 1568u;
	const unsigned fsz = w * h * 10u / 8u; /* 4139520 B (bpl=2640, %8==0) */
	const unsigned slot = 4456448u;        /* 4.25 MiB (page aligned) */
	const unsigned buf_sz = 2u * slot;     /* 8.5 MiB */
	struct cam_pad pad_c2;
	int saved_c2 = 0;
	unsigned orig_sda = cam_cci_sda, orig_scl = cam_cci_scl;
	uint8_t id0 = 0, id1 = 0, id2 = 0;
	uint32_t v, i, s0 = 0, s1 = 0, no0 = 0, no1 = 0, ns0 = 0, ns1 = 0;
	vm_offset_t phy2, csid2, ispif, va = 0;
	uint64_t pa = 0;
	ppnum_t pn;

	if (mmcc == 0) { mmcc = ml_io_map(CAM_MMCC_PA, CAM_MMCC_SIZE); }
	if (tlmm == 0) { tlmm = ml_io_map(CAM_TLMM_SOUTH_PA, CAM_TLMM_SOUTH_SIZE); }
	if (mmcc == 0 || tlmm == 0) {
		printf("SWEET CAM: F6c: mmcc/tlmm map failed\n");
		return;
	}
	printf("SWEET CAM: F6c: OV13855 front 2112x1568 RAW10 (4-lane csiphy2/csid2)\n");
	cam_cci_sda = 38u;
	cam_cci_scl = 39u;

	cam_tlmm_drive(47u, 0); /* RESET1 low */
	cam_tlmm_drive(45u, 0); /* STBY1 low */
	cam_tlmm_drive(46u, 1); /* VANA 2.8V */
	cam_wait(5);
	saved_c2 = (cam_pad_save(CAM_PM660L_SID, 0xC2u, &pad_c2) == 0);
	if (saved_c2) {
		cam_dvdd = pad_c2;
		(void)cam_pad_drive(CAM_PM660L_SID, 0xC2u, 1);
	}
	cam_wait(5);
	cam_f6_mclk_set(0x3390u, 0x33B4u, 33u, 1); /* MCLK1 24 MHz */
	cam_wait(5);
	cam_tlmm_drive(45u, 1); /* STBY1 high */
	cam_wait(5);
	cam_tlmm_drive(47u, 1); /* RESET1 high */
	cam_wait(20);

	if (cam_i2c_take() != 0) {
		printf("SWEET CAM: F6c: CCI1 take failed\n");
		goto out_rails;
	}
	(void)cam_i2c_rd8(0x36u, 0x300Au, &id0);
	(void)cam_i2c_rd8(0x36u, 0x300Bu, &id1);
	(void)cam_i2c_rd8(0x36u, 0x300Cu, &id2);
	printf("SWEET CAM: F6c: OV13855 id %02x%02x%02x\n", id0, id1, id2);
	if (id1 != 0xD8u || id2 != 0x55u) {
		printf("SWEET CAM: F6c: unexpected id\n");
		goto out_i2c;
	}

	cam_ov13855_write_table(cam_ov13855_init,
	    (unsigned)(sizeof(cam_ov13855_init) / sizeof(cam_ov13855_init[0])));
	cam_ov13855_write_table(cam_ov13855_res1_2112x1568,
	    (unsigned)(sizeof(cam_ov13855_res1_2112x1568) /
	    sizeof(cam_ov13855_res1_2112x1568[0])));
	(void)cam_i2c_wr8(0x36u, 0x0100u, 0x00u); /* standby until link ready */
	/* Double HTS (0x380c/0x380d: 0x0462 -> 0x08C4, ~15 fps) to eliminate
	 * WM0 UB overflow (same fix as S5K5E8 5MP in 1071!), plus indoor AE. */
	(void)cam_i2c_wr8(0x36u, 0x380Cu, 0x16u);
	(void)cam_i2c_wr8(0x36u, 0x380Du, 0x50u);
	(void)cam_i2c_wr8(0x36u, 0x3501u, 0xC0u);
	(void)cam_i2c_wr8(0x36u, 0x3508u, 0x04u);
	(void)cam_i2c_wr8(0x36u, 0x3509u, 0x00u);
	printf("SWEET CAM: F6c: OV13855 init+res1 written (2112x1568)\n");

	if (cam_domain_power_up() != 0) {
		printf("SWEET CAM: F6c: camss_top failed\n");
		goto out_i2c;
	}
	cam_ahb_power_up();
	v = cam_rd(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR);
	if ((v & CAM_GDSC_SW_COLLAPSE) != 0 || (v & CAM_GDSC_PWR_ON) == 0) {
		cam_wr(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR, v & ~CAM_GDSC_SW_COLLAPSE);
		(void)cam_poll(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR,
		    CAM_GDSC_PWR_ON, CAM_GDSC_PWR_ON, 20);
	}
	cam_vfe_clk_576();
	cam_rcg_on(CAM_MMCC_VFE0_CLK_SRC, CAM_CFG_VFE0_576MHZ);
	cam_rcg_on(0x3160u, CAM_CFG_CSI0_200MHZ); /* csi2_clk_src */
	cam_rcg_on(CAM_MMCC_CSIPHY_SRC, CAM_CFG_CSI0_200MHZ);
	cam_rcg_on(0x3060u, CAM_CFG_CSI0_200MHZ); /* csi2phytimer_clk_src */
	(void)cam_branch_on(0x3668u);
	(void)cam_branch_on(0x36a8u);
	(void)cam_branch_on(0x3720u);
	(void)cam_branch_on(0x3704u);
	(void)cam_branch_on(0x3188u); /* csi2_ahb */
	(void)cam_branch_on(0x3184u); /* csi2 */
	(void)cam_branch_on(0x31b4u); /* csi2_pix */
	(void)cam_branch_on(0x31a4u); /* csi2_rdi */
	(void)cam_branch_on(0x3738u); /* cphy_csid2 */
	(void)cam_branch_on(0x3084u); /* csi2phytimer */
	(void)cam_branch_on(0x3748u); /* csiphy2 */
	(void)cam_branch_on(0x36b8u);
	(void)cam_branch_on(0x36bcu);
	(void)cam_branch_on(0x3c3cu);
	(void)cam_branch_on(0x5024u);
	(void)cam_branch_on(0xe004u);
	(void)cam_branch_on(0xe008u);

	if (camss == 0) { camss = ml_io_map(CAM_CAMSS_PA, CAM_CAMSS_SIZE); }
	if (vfe == 0) { vfe = ml_io_map(CAM_VFE0_PA, CAM_VFE0_SIZE); }
	if (vbif == 0) { vbif = ml_io_map(CAM_VFE_VBIF_PA, CAM_VFE_VBIF_SIZE); }
	if (smmu_mmss == 0) { smmu_mmss = ml_io_map(CAM_SMMU_PA, CAM_SMMU_SIZE); }
	if (csiphy == 0) { csiphy = ml_io_map(CAM_CSIPHY_PA, CAM_CSIPHY_SIZE); }
	if (camss == 0 || vfe == 0 || vbif == 0 || smmu_mmss == 0 || csiphy == 0) {
		printf("SWEET CAM: F6c: map failed\n");
		goto out_clk;
	}
	if (cam_smmu_cb == 0) {
		cam_smmu_vfe_translate();
	}
	if (kmem_alloc_contig(kernel_map, &va, buf_sz, PAGE_MASK, 0, 0,
	    KMA_DATA | KMA_ZERO | KMA_PERMANENT, VM_KERN_MEMORY_IOKIT) !=
	    KERN_SUCCESS) {
		printf("SWEET CAM: F6c: 8.5 MiB alloc failed\n");
		goto out_clk;
	}
	pn = pmap_find_phys(kernel_pmap, (addr64_t)va);
	if (pn == 0) { goto out_clk; }
	pa = ptoa_64(pn);
	for (i = 0; i < buf_sz; i += 4u) {
		*(volatile uint32_t *)(va + i) = 0xA5A5A5A5u;
	}
	flush_dcache64((addr64_t)va, (unsigned)buf_sz, 0);

	phy2 = csiphy + 0x2000u;     /* 0xc826000 */
	csid2 = camss + 0x30800u;    /* 0xca30800 */
	ispif = camss + CAM_ISPIF_OFF;

	/* CSIPHY2 clk mux -> CSID2 */
	v = cam_rd(camss, 0x128u);
	cam_wr(camss, 0x128u, (v & ~0xFu) | 2u);
	/* Configure CSIPHY2 v3.5 for all 4 data lanes (0x000..0x600) + clk (0x700) */
	cam_csiphy0_start_4lane(phy2, 0x14u);
	printf("SWEET CAM: F6c: mux128 %08x->%08x phy2 c5 %02x c6 %02x c7 %02x l0 %02x l1 %02x l2 %02x l3 %02x ck %02x\n",
	    v, cam_rd(camss, 0x128u),
	    cam_rd(phy2, 0x814u) & 0xFFu, cam_rd(phy2, 0x818u) & 0xFFu,
	    cam_rd(phy2, 0x81Cu) & 0xFFu,
	    cam_rd(phy2, 0x000u) & 0xFFu, cam_rd(phy2, 0x200u) & 0xFFu,
	    cam_rd(phy2, 0x400u) & 0xFFu, cam_rd(phy2, 0x600u) & 0xFFu,
	    cam_rd(phy2, 0x700u) & 0xFFu);

	/* CSID2 reset + 4-lane sensor mode + phy_sel=2 */
	cam_wr(csid2, 0x10u, 0x7FFFu);
	for (i = 0; i < 200u; i++) {
		if (cam_rd(csid2, 0x6Cu) & 0x800u) { break; }
		cam_wait(1);
	}
	cam_wr(csid2, 0x64u, cam_rd(csid2, 0x6Cu));
	cam_wr(csid2, 0x04u, 0x32103u);   /* 4-lane */
	cam_wr(csid2, 0x08u, 0x0004000Fu); /* phy_sel=2 (<< 17) */
	cam_wr(csid2, 0x14u, 0x2Bu);      /* RAW10 */
	cam_wr(csid2, 0x24u, 0x23u);
	printf("SWEET CAM: F6c: csid2 v %08x cc0 %08x cc1 %08x lut %08x cid0 %08x\n",
	    cam_rd(csid2, 0x00u), cam_rd(csid2, 0x04u), cam_rd(csid2, 0x08u),
	    cam_rd(csid2, 0x14u), cam_rd(csid2, 0x24u));

	/* ISPIF RDI0 <- CSID2 */
	cam_wr(ispif, CAM_ISPIF_RST_CMD, CAM_ISPIF_RST_MASK);
	for (i = 0; i < 200u; i++) {
		if (cam_rd(ispif, CAM_ISPIF_VFE0_STAT0) & (1u << 27)) { break; }
		cam_wait(1);
	}
	cam_wr(ispif, CAM_ISPIF_VFE0_CTRL0, 1u << 6);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK0, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK1, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK2, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CLR0, 0xFFFFFFFFu);
	cam_wr(ispif, CAM_ISPIF_VFE0_CLR0 + 4u, 0xFFFFFFFFu);
	cam_wr(ispif, CAM_ISPIF_VFE0_CLR0 + 8u, 0xFFFFFFFFu);
	cam_wr(ispif, CAM_ISPIF_VFE0_INSEL, (2u << 4)); /* RDI0 = CSID2 */
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xAAAAAAAAu);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD1, 0xAAAAAAAAu);
	cam_wr(ispif, CAM_ISPIF_VFE0_RDICID0, 1u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK0, 0x0A493249u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK1, 0x02493249u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK2, 0x00001249u);
	cam_wr(ispif, CAM_ISPIF_IRQ_GCLR, 0x1u);
	v = cam_rd(camss, 0x28u);
	cam_wr(camss, 0x28u, (v & ~0xFu) | 2u); /* rdi_clk_mux = CSID2 */

	/* VFE0 RDI0 -> WM0 (verified setup, UB=0x2AA) */
	cam_wr(vfe, 0x18u, 0x3F7u);
	cam_wait(10);
	cam_wr(vfe, 0x64u, 0xFFFFFFFFu);
	cam_wr(vfe, 0x68u, 0xFFFFFFFFu);
	cam_wr(vfe, 0x58u, 1u);
	cam_wr(vfe, 0x84u, 0x101u);
	cam_wr(vfe, 0x400u, 0x0u);
	cam_wr(vbif, 0x124u, 0x3u);
	cam_wr(vbif, 0xacu, 0x40u);
	cam_wr(vbif, 0xd0u, 0x1010u);
	for (i = 0; i < 8u; i++) { cam_wr(vfe, 0x404u + 4u * i, cam_vfe_qos[i]); }
	for (i = 0; i < 17u; i++) { cam_wr(vfe, 0x424u + 4u * i, cam_vfe_ds[i]); }
	cam_wr(vfe, 0x3Cu, 0x1u);
	cam_wr(vfe, 0xA0u + 0x04u, (uint32_t)pa);
	cam_wr(vfe, 0xA0u + 0x08u, (uint32_t)(pa + slot));
	cam_wr(vfe, 0xA0u + 0x0Cu, (uint32_t)(pa + slot));
	cam_wr(vfe, 0xA0u + 0x10u, (uint32_t)(pa + 2u * slot));
	cam_wr(vfe, 0xA0u + 0x14u, 0x2u);
	cam_wr(vfe, 0xA0u + 0x1Cu, 0x0u);
	cam_wr(vfe, 0xA0u + 0x20u, 0x2u);
	cam_wr(vfe, 0xA0u + 0x24u, 0x1u);
	cam_wr(vfe, 0xA0u + 0x28u, 0xFFFFFFFFu);
	cam_wr(vfe, 0xA0u + 0x18u, 0x6DFu); /* 1760-block UB FIFO (2.58x 0x2AA) for 5000 B/line */
	for (i = 1u; i < 7u; i++) { cam_wr(vfe, 0xA0u + 0x2Cu * i + 0x18u, 0x0u); }
	cam_wr(vfe, 0x90u, 0xC00u);
	cam_wr(vfe, 0x46Cu, 0x7u);
	cam_wr(vfe, 0x5Cu, 0x80000120u);
	cam_wr(vfe, 0x60u, 0x20000380u);
	cam_wr(vfe, 0x58u, 1u);
	v = cam_rd(vfe, 0xCECu);
	cam_wr(vfe, 0xCECu, v | 0x2u);
	cam_wr(vfe, 0x80u, 0x1u);
	cam_wr(vfe, 0x4ACu, 0x2u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xFFFFFDFFu);

	for (i = 0; i < 11u; i++) { cam_wr(phy2, 0x858u + 4u * i, 0xFFu); }
	cam_wr(phy2, 0x828u, 0x01u);
	cam_wait(1);
	cam_wr(phy2, 0x828u, 0x00u);

	cam_wait(20);
	printf("SWEET CAM: F6c: OFF phy2 st %02x %02x %02x %02x %02x %02x %02x %02x\n",
	    cam_rd(phy2, 0x8b0u) & 0xFFu, cam_rd(phy2, 0x8b4u) & 0xFFu,
	    cam_rd(phy2, 0x8b8u) & 0xFFu, cam_rd(phy2, 0x8bcu) & 0xFFu,
	    cam_rd(phy2, 0x8c0u) & 0xFFu, cam_rd(phy2, 0x8c4u) & 0xFFu,
	    cam_rd(phy2, 0x8c8u) & 0xFFu, cam_rd(phy2, 0x8ccu) & 0xFFu);

	printf("SWEET CAM: F6c: clk csi2 %08x ahb %08x pix %08x rdi %08x cphy %08x tmr %08x phy2 %08x\n",
	    cam_rd(mmcc, 0x3184u), cam_rd(mmcc, 0x3188u), cam_rd(mmcc, 0x31b4u),
	    cam_rd(mmcc, 0x31a4u), cam_rd(mmcc, 0x3738u), cam_rd(mmcc, 0x3084u),
	    cam_rd(mmcc, 0x3748u));

	(void)cam_i2c_wr8(0x36u, 0x0100u, 0x01u); /* start OV13855 stream! */
	{
		uint8_t r100 = 0, r4837 = 0, r302 = 0, r303 = 0;
		(void)cam_i2c_rd8(0x36u, 0x0100u, &r100);
		(void)cam_i2c_rd8(0x36u, 0x4837u, &r4837);
		(void)cam_i2c_rd8(0x36u, 0x0302u, &r302);
		(void)cam_i2c_rd8(0x36u, 0x0303u, &r303);
		printf("SWEET CAM: F6c: sensor 0100=%02x 4837=%02x 0302=%02x 0303=%02x\n",
		    r100, r4837, r302, r303);
	}
	/* WE FOUND IT in 1103: CSID CORE_CTRL_1 PHY_SEL is at bits 18:17 (<< 17)!
	 * phy0 = 0x0000000F, phy1 = 0x0002000F (verified S5KGM1 tot=0x2913, 0 ECC/CRC),
	 * phy2 = 0x0004000F (2 << 17 | 0x0F)! */
	cam_wr(camss, 0x128u, 2u);
	cam_csiphy0_start_4lane(phy2, 0x14u);
	cam_wr(csid2, 0x10u, 0x7FFFu);
	for (i = 0; i < 100u; i++) {
		if (cam_rd(csid2, 0x6Cu) & (1u << 11)) { break; }
		cam_wait(1);
	}
	cam_wr(csid2, 0x64u, cam_rd(csid2, 0x6Cu));
	cam_wr(csid2, 0x04u, 0x00032103u); /* 4-lane */
	cam_wr(csid2, 0x08u, 0x0004000Fu); /* phy_sel = 2 (<< 17) */
	cam_wr(csid2, 0x14u, 0x2Bu);       /* RAW10 */
	cam_wr(csid2, 0x24u, 0x23u);
	cam_wr(vfe, 0x64u, 0xFFFFFFFFu);
	cam_wr(vfe, 0x68u, 0xFFFFFFFFu);
	cam_wr(vfe, 0x58u, 1u);
	(void)cam_i2c_wr8(0x36u, 0x0100u, 0x01u); /* start OV13855 stream! */
	for (i = 0; i < 300u; i++) {
		s0 = cam_rd(vfe, 0x6Cu);
		s1 = cam_rd(vfe, 0x70u);
		if ((s0 & 0x100u) != 0u) { break; }
		cam_wait(1);
	}
	cam_wait(500);
	flush_dcache64((addr64_t)va, (unsigned)buf_sz, 0);

	for (i = 0; i < slot; i += 4u) {
		v = *(volatile uint32_t *)(va + i);
		if (v == 0xA5A5A5A5u) { ns0++; } else { no0++; }
		v = *(volatile uint32_t *)(va + slot + i);
		if (v == 0xA5A5A5A5u) { ns1++; } else { no1++; }
	}
	printf("SWEET CAM: F6c: csid2 tot=%08x ecc=%08x crc=%08x st=%08x ispif=%08x/%08x\n",
	    cam_rd(csid2, 0x98u), cam_rd(csid2, 0x9Cu), cam_rd(csid2, 0xA0u),
	    cam_rd(csid2, 0x6Cu), cam_rd(ispif, CAM_ISPIF_VFE0_STAT0),
	    cam_rd(ispif, CAM_ISPIF_VFE0_RDISTAT0));
	printf("SWEET CAM: F6c: irq0 %08x irq1 %08x bus %08x viol %08x p0 %u/%u p1 %u/%u (want %u)\n",
	    s0, s1, cam_rd(vfe, 0xC94u), cam_rd(vfe, 0x7Cu),
	    no0, ns0, no1, ns1, fsz / 4u);

	if (no0 >= 500000u) {
		cam_f4_dump_bayer_ex("ovfront", va, w, h, 0u, 0u, 320u, 240u, 12u, 12u);
	}

	(void)cam_i2c_wr8(0x36u, 0x0100u, 0x00u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xFFFFFCFFu);
	v = cam_rd(vfe, 0xCECu);
	cam_wr(vfe, 0xCECu, v & ~0x2u);
	cam_wr(phy2, 0x814u, 0x0u);
	cam_wr(phy2, 0x818u, 0x0u);
out_clk:
	cam_branch_off(0x3748u);
	cam_branch_off(0x3084u);
	cam_branch_off(0x3738u);
	cam_branch_off(0x31a4u);
	cam_branch_off(0x31b4u);
	cam_branch_off(0x3184u);
	cam_branch_off(0x3188u);
	/* Keep BIMC SMMU AHB/AXI clocks (0xe004/0xe008) on between captures so
	 * subsequent sensor switches keep the SMMU CB1 translation intact. */
	cam_branch_off(0x5024u);
	cam_branch_off(0x3c3cu);
	cam_branch_off(0x36bcu);
	cam_branch_off(0x36b8u);
	cam_branch_off(0x3704u);
	cam_branch_off(0x3720u);
	cam_branch_off(0x36a8u);
	cam_branch_off(0x3668u);
	/* Keep VFE0 GDSCR powered on between /dev/lvcam captures. */
	cam_ahb_power_down();
	cam_domain_power_down();
out_i2c:
	cam_i2c_give();
out_rails:
	cam_tlmm_drive(47u, 0);
	cam_tlmm_drive(45u, 0);
	cam_f6_mclk_set(0x3390u, 0x33B4u, 33u, 0);
	if (saved_c2) {
		cam_pad_restore(CAM_PM660L_SID, 0xC2u, &pad_c2);
	}
	cam_tlmm_drive(46u, 0);
	cam_cci_sda = orig_sda;
	cam_cci_scl = orig_scl;
	printf("SWEET CAM: F6c done\n");
}


struct cam_gm1_reg { uint16_t reg; uint16_t val; uint8_t delay; };
static const struct cam_gm1_reg cam_s5kgm1_init[] = {
	{ 0x6028u, 0x4000u, 0u }, { 0x0000u, 0x0007u, 0u }, { 0x0000u, 0x08d1u, 0u }, { 0x6010u, 0x0001u, 3072u },
	{ 0x6214u, 0x7971u, 0u }, { 0x6218u, 0x7150u, 0u }, { 0x0a02u, 0x0074u, 0u }, { 0x6028u, 0x2000u, 0u },
	{ 0x602au, 0x3f5cu, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x6f12u, 0x0549u, 0u },
	{ 0x6f12u, 0x0448u, 0u }, { 0x6f12u, 0x054au, 0u }, { 0x6f12u, 0xc1f8u, 0u }, { 0x6f12u, 0x5005u, 0u },
	{ 0x6f12u, 0x101au, 0u }, { 0x6f12u, 0xa1f8u, 0u }, { 0x6f12u, 0x5405u, 0u }, { 0x6f12u, 0x00f0u, 0u },
	{ 0x6f12u, 0xf2b8u, 0u }, { 0x6f12u, 0x2000u, 0u }, { 0x6f12u, 0x4230u, 0u }, { 0x6f12u, 0x2000u, 0u },
	{ 0x6f12u, 0x2e30u, 0u }, { 0x6f12u, 0x2000u, 0u }, { 0x6f12u, 0x6e00u, 0u }, { 0x6f12u, 0x2de9u, 0u },
	{ 0x6f12u, 0xff5fu, 0u }, { 0x6f12u, 0x8448u, 0u }, { 0x6f12u, 0x8b46u, 0u }, { 0x6f12u, 0x1746u, 0u },
	{ 0x6f12u, 0x0068u, 0u }, { 0x6f12u, 0x9a46u, 0u }, { 0x6f12u, 0x4feau, 0u }, { 0x6f12u, 0x1049u, 0u },
	{ 0x6f12u, 0x80b2u, 0u }, { 0x6f12u, 0x8046u, 0u }, { 0x6f12u, 0x0146u, 0u }, { 0x6f12u, 0x0022u, 0u },
	{ 0x6f12u, 0x4846u, 0u }, { 0x6f12u, 0x00f0u, 0u }, { 0x6f12u, 0x0ef9u, 0u }, { 0x6f12u, 0x7e4du, 0u },
	{ 0x6f12u, 0x95f8u, 0u }, { 0x6f12u, 0x6d00u, 0u }, { 0x6f12u, 0x0228u, 0u }, { 0x6f12u, 0x35d0u, 0u },
	{ 0x6f12u, 0x0224u, 0u }, { 0x6f12u, 0x7c4eu, 0u }, { 0x6f12u, 0x5346u, 0u }, { 0x6f12u, 0xb6f8u, 0u },
	{ 0x6f12u, 0xb802u, 0u }, { 0x6f12u, 0xb0fbu, 0u }, { 0x6f12u, 0xf4f0u, 0u }, { 0x6f12u, 0xa6f8u, 0u },
	{ 0x6f12u, 0xb802u, 0u }, { 0x6f12u, 0xd5f8u, 0u }, { 0x6f12u, 0x1411u, 0u }, { 0x6f12u, 0x06f5u, 0u },
	{ 0x6f12u, 0x2e76u, 0u }, { 0x6f12u, 0x6143u, 0u }, { 0x6f12u, 0xc5f8u, 0u }, { 0x6f12u, 0x1411u, 0u },
	{ 0x6f12u, 0xb5f8u, 0u }, { 0x6f12u, 0x8c11u, 0u }, { 0x6f12u, 0x411au, 0u }, { 0x6f12u, 0x89b2u, 0u },
	{ 0x6f12u, 0x25f8u, 0u }, { 0x6f12u, 0x981bu, 0u }, { 0x6f12u, 0x35f8u, 0u }, { 0x6f12u, 0x142cu, 0u },
	{ 0x6f12u, 0x6243u, 0u }, { 0x6f12u, 0x521eu, 0u }, { 0x6f12u, 0x00fbu, 0u }, { 0x6f12u, 0x0210u, 0u },
	{ 0x6f12u, 0xb5f8u, 0u }, { 0x6f12u, 0xf210u, 0u }, { 0x6f12u, 0x07fbu, 0u }, { 0x6f12u, 0x04f2u, 0u },
	{ 0x6f12u, 0x0844u, 0u }, { 0x6f12u, 0xc5f8u, 0u }, { 0x6f12u, 0xf800u, 0u }, { 0x6f12u, 0x5946u, 0u },
	{ 0x6f12u, 0x0098u, 0u }, { 0x6f12u, 0x00f0u, 0u }, { 0x6f12u, 0xe7f8u, 0u }, { 0x6f12u, 0x3088u, 0u },
	{ 0x6f12u, 0x4146u, 0u }, { 0x6f12u, 0x6043u, 0u }, { 0x6f12u, 0x3080u, 0u }, { 0x6f12u, 0xe86fu, 0u },
	{ 0x6f12u, 0x0122u, 0u }, { 0x6f12u, 0xb0fbu, 0u }, { 0x6f12u, 0xf4f0u, 0u }, { 0x6f12u, 0xe867u, 0u },
	{ 0x6f12u, 0x04b0u, 0u }, { 0x6f12u, 0x4846u, 0u }, { 0x6f12u, 0xbde8u, 0u }, { 0x6f12u, 0xf05fu, 0u },
	{ 0x6f12u, 0x00f0u, 0u }, { 0x6f12u, 0xd3b8u, 0u }, { 0x6f12u, 0x0124u, 0u }, { 0x6f12u, 0xc8e7u, 0u },
	{ 0x6f12u, 0x2de9u, 0u }, { 0x6f12u, 0xf041u, 0u }, { 0x6f12u, 0x8046u, 0u }, { 0x6f12u, 0x5d48u, 0u },
	{ 0x6f12u, 0x0022u, 0u }, { 0x6f12u, 0x4168u, 0u }, { 0x6f12u, 0x0d0cu, 0u }, { 0x6f12u, 0x8eb2u, 0u },
	{ 0x6f12u, 0x3146u, 0u }, { 0x6f12u, 0x2846u, 0u }, { 0x6f12u, 0x00f0u, 0u }, { 0x6f12u, 0xc5f8u, 0u },
	{ 0x6f12u, 0x5c4cu, 0u }, { 0x6f12u, 0x5a4fu, 0u }, { 0x6f12u, 0x2078u, 0u }, { 0x6f12u, 0x97f8u, 0u },
	{ 0x6f12u, 0x8b12u, 0u }, { 0x6f12u, 0x10fbu, 0u }, { 0x6f12u, 0x01f0u, 0u }, { 0x6f12u, 0x2070u, 0u },
	{ 0x6f12u, 0x4046u, 0u }, { 0x6f12u, 0x00f0u, 0u }, { 0x6f12u, 0xc4f8u, 0u }, { 0x6f12u, 0x2078u, 0u },
	{ 0x6f12u, 0x97f8u, 0u }, { 0x6f12u, 0x8b12u, 0u }, { 0x6f12u, 0x0122u, 0u }, { 0x6f12u, 0xb0fbu, 0u },
	{ 0x6f12u, 0xf1f0u, 0u }, { 0x6f12u, 0x2070u, 0u }, { 0x6f12u, 0x3146u, 0u }, { 0x6f12u, 0x2846u, 0u },
	{ 0x6f12u, 0xbde8u, 0u }, { 0x6f12u, 0xf041u, 0u }, { 0x6f12u, 0x00f0u, 0u }, { 0x6f12u, 0xadb8u, 0u },
	{ 0x6f12u, 0x2de9u, 0u }, { 0x6f12u, 0xff47u, 0u }, { 0x6f12u, 0x8146u, 0u }, { 0x6f12u, 0x4b48u, 0u },
	{ 0x6f12u, 0x1746u, 0u }, { 0x6f12u, 0x8846u, 0u }, { 0x6f12u, 0x8068u, 0u }, { 0x6f12u, 0x1c46u, 0u },
	{ 0x6f12u, 0x85b2u, 0u }, { 0x6f12u, 0x060cu, 0u }, { 0x6f12u, 0x0022u, 0u }, { 0x6f12u, 0x2946u, 0u },
	{ 0x6f12u, 0x3046u, 0u }, { 0x6f12u, 0x00f0u, 0u }, { 0x6f12u, 0x9ef8u, 0u }, { 0x6f12u, 0x2346u, 0u },
	{ 0x6f12u, 0x3a46u, 0u }, { 0x6f12u, 0x4146u, 0u }, { 0x6f12u, 0x4846u, 0u }, { 0x6f12u, 0x00f0u, 0u },
	{ 0x6f12u, 0xa7f8u, 0u }, { 0x6f12u, 0x464au, 0u }, { 0x6f12u, 0x9088u, 0u }, { 0x6f12u, 0xf0b3u, 0u },
	{ 0x6f12u, 0x4348u, 0u }, { 0x6f12u, 0x90f8u, 0u }, { 0x6f12u, 0xba10u, 0u }, { 0x6f12u, 0xd1b3u, 0u },
	{ 0x6f12u, 0xd0f8u, 0u }, { 0x6f12u, 0x2801u, 0u }, { 0x6f12u, 0x1168u, 0u }, { 0x6f12u, 0x8842u, 0u },
	{ 0x6f12u, 0x00d3u, 0u }, { 0x6f12u, 0x0846u, 0u }, { 0x6f12u, 0x010au, 0u }, { 0x6f12u, 0xb1fau, 0u },
	{ 0x6f12u, 0x81f0u, 0u }, { 0x6f12u, 0xc0f1u, 0u }, { 0x6f12u, 0x1700u, 0u }, { 0x6f12u, 0xc140u, 0u },
	{ 0x6f12u, 0x02ebu, 0u }, { 0x6f12u, 0x4000u, 0u }, { 0x6f12u, 0xc9b2u, 0u }, { 0x6f12u, 0x0389u, 0u },
	{ 0x6f12u, 0xc288u, 0u }, { 0x6f12u, 0x9b1au, 0u }, { 0x6f12u, 0x4b43u, 0u }, { 0x6f12u, 0x8033u, 0u },
	{ 0x6f12u, 0x02ebu, 0u }, { 0x6f12u, 0x2322u, 0u }, { 0x6f12u, 0x0092u, 0u }, { 0x6f12u, 0x438au, 0u },
	{ 0x6f12u, 0x028au, 0u }, { 0x6f12u, 0x9b1au, 0u }, { 0x6f12u, 0x4b43u, 0u }, { 0x6f12u, 0x8033u, 0u },
	{ 0x6f12u, 0x02ebu, 0u }, { 0x6f12u, 0x2322u, 0u }, { 0x6f12u, 0x0192u, 0u }, { 0x6f12u, 0x838bu, 0u },
	{ 0x6f12u, 0x428bu, 0u }, { 0x6f12u, 0x9b1au, 0u }, { 0x6f12u, 0x4b43u, 0u }, { 0x6f12u, 0x8033u, 0u },
	{ 0x6f12u, 0x02ebu, 0u }, { 0x6f12u, 0x2322u, 0u }, { 0x6f12u, 0x0292u, 0u }, { 0x6f12u, 0xc28cu, 0u },
	{ 0x6f12u, 0x808cu, 0u }, { 0x6f12u, 0x121au, 0u }, { 0x6f12u, 0x4a43u, 0u }, { 0x6f12u, 0x8032u, 0u },
	{ 0x6f12u, 0x00ebu, 0u }, { 0x6f12u, 0x2220u, 0u }, { 0x6f12u, 0x0390u, 0u }, { 0x6f12u, 0x0022u, 0u },
	{ 0x6f12u, 0x6846u, 0u }, { 0x6f12u, 0x54f8u, 0u }, { 0x6f12u, 0x2210u, 0u }, { 0x6f12u, 0x50f8u, 0u },
	{ 0x6f12u, 0x2230u, 0u }, { 0x6f12u, 0x5943u, 0u }, { 0x6f12u, 0x090bu, 0u }, { 0x6f12u, 0x44f8u, 0u },
	{ 0x6f12u, 0x2210u, 0u }, { 0x6f12u, 0x521cu, 0u }, { 0x6f12u, 0x00e0u, 0u }, { 0x6f12u, 0x01e0u, 0u },
	{ 0x6f12u, 0x042au, 0u }, { 0x6f12u, 0xf2d3u, 0u }, { 0x6f12u, 0x04b0u, 0u }, { 0x6f12u, 0x2946u, 0u },
	{ 0x6f12u, 0x3046u, 0u }, { 0x6f12u, 0xbde8u, 0u }, { 0x6f12u, 0xf047u, 0u }, { 0x6f12u, 0x0122u, 0u },
	{ 0x6f12u, 0x00f0u, 0u }, { 0x6f12u, 0x4bb8u, 0u }, { 0x6f12u, 0x70b5u, 0u }, { 0x6f12u, 0x1d49u, 0u },
	{ 0x6f12u, 0x0446u, 0u }, { 0x6f12u, 0x0020u, 0u }, { 0x6f12u, 0xc1f8u, 0u }, { 0x6f12u, 0x3005u, 0u },
	{ 0x6f12u, 0x1948u, 0u }, { 0x6f12u, 0x0022u, 0u }, { 0x6f12u, 0xc168u, 0u }, { 0x6f12u, 0x0d0cu, 0u },
	{ 0x6f12u, 0x8eb2u, 0u }, { 0x6f12u, 0x3146u, 0u }, { 0x6f12u, 0x2846u, 0u }, { 0x6f12u, 0x00f0u, 0u },
	{ 0x6f12u, 0x3cf8u, 0u }, { 0x6f12u, 0x2046u, 0u }, { 0x6f12u, 0x00f0u, 0u }, { 0x6f12u, 0x4df8u, 0u },
	{ 0x6f12u, 0x3146u, 0u }, { 0x6f12u, 0x2846u, 0u }, { 0x6f12u, 0xbde8u, 0u }, { 0x6f12u, 0x7040u, 0u },
	{ 0x6f12u, 0x0122u, 0u }, { 0x6f12u, 0x00f0u, 0u }, { 0x6f12u, 0x32b8u, 0u }, { 0x6f12u, 0x10b5u, 0u },
	{ 0x6f12u, 0x0022u, 0u }, { 0x6f12u, 0xaff2u, 0u }, { 0x6f12u, 0xdf11u, 0u }, { 0x6f12u, 0x1248u, 0u },
	{ 0x6f12u, 0x00f0u, 0u }, { 0x6f12u, 0x44f8u, 0u }, { 0x6f12u, 0x0c4cu, 0u }, { 0x6f12u, 0x0122u, 0u },
	{ 0x6f12u, 0xaff2u, 0u }, { 0x6f12u, 0x5111u, 0u }, { 0x6f12u, 0x2060u, 0u }, { 0x6f12u, 0x0f48u, 0u },
	{ 0x6f12u, 0x00f0u, 0u }, { 0x6f12u, 0x3cf8u, 0u }, { 0x6f12u, 0x0022u, 0u }, { 0x6f12u, 0xaff2u, 0u },
	{ 0x6f12u, 0x1911u, 0u }, { 0x6f12u, 0x6060u, 0u }, { 0x6f12u, 0x0d48u, 0u }, { 0x6f12u, 0x00f0u, 0u },
	{ 0x6f12u, 0x35f8u, 0u }, { 0x6f12u, 0x0022u, 0u }, { 0x6f12u, 0xaff2u, 0u }, { 0x6f12u, 0x6101u, 0u },
	{ 0x6f12u, 0xa060u, 0u }, { 0x6f12u, 0x0a48u, 0u }, { 0x6f12u, 0x00f0u, 0u }, { 0x6f12u, 0x2ef8u, 0u },
	{ 0x6f12u, 0xe060u, 0u }, { 0x6f12u, 0x10bdu, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x6f12u, 0x2000u, 0u },
	{ 0x6f12u, 0x4220u, 0u }, { 0x6f12u, 0x2000u, 0u }, { 0x6f12u, 0x2c30u, 0u }, { 0x6f12u, 0x2000u, 0u },
	{ 0x6f12u, 0x2e30u, 0u }, { 0x6f12u, 0x2000u, 0u }, { 0x6f12u, 0x2580u, 0u }, { 0x6f12u, 0x2000u, 0u },
	{ 0x6f12u, 0x6000u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x6f12u, 0x24a7u, 0u }, { 0x6f12u, 0x0001u, 0u },
	{ 0x6f12u, 0x1af3u, 0u }, { 0x6f12u, 0x0001u, 0u }, { 0x6f12u, 0x09bdu, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x6f12u, 0xbf8du, 0u }, { 0x6f12u, 0x4af6u, 0u }, { 0x6f12u, 0x293cu, 0u }, { 0x6f12u, 0xc0f2u, 0u },
	{ 0x6f12u, 0x000cu, 0u }, { 0x6f12u, 0x6047u, 0u }, { 0x6f12u, 0x42f2u, 0u }, { 0x6f12u, 0xa74cu, 0u },
	{ 0x6f12u, 0xc0f2u, 0u }, { 0x6f12u, 0x000cu, 0u }, { 0x6f12u, 0x6047u, 0u }, { 0x6f12u, 0x41f6u, 0u },
	{ 0x6f12u, 0xf32cu, 0u }, { 0x6f12u, 0xc0f2u, 0u }, { 0x6f12u, 0x010cu, 0u }, { 0x6f12u, 0x6047u, 0u },
	{ 0x6f12u, 0x40f6u, 0u }, { 0x6f12u, 0xbd1cu, 0u }, { 0x6f12u, 0xc0f2u, 0u }, { 0x6f12u, 0x010cu, 0u },
	{ 0x6f12u, 0x6047u, 0u }, { 0x6f12u, 0x4bf6u, 0u }, { 0x6f12u, 0x8d7cu, 0u }, { 0x6f12u, 0xc0f2u, 0u },
	{ 0x6f12u, 0x000cu, 0u }, { 0x6f12u, 0x6047u, 0u }, { 0x6f12u, 0x4bf2u, 0u }, { 0x6f12u, 0xab4cu, 0u },
	{ 0x6f12u, 0xc0f2u, 0u }, { 0x6f12u, 0x000cu, 0u }, { 0x6f12u, 0x6047u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x6f12u, 0x0000u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x6f12u, 0x08d1u, 0u },
	{ 0x6f12u, 0x0091u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x6f12u, 0x0047u, 0u },
};

static const struct cam_gm1_reg cam_s5kgm1_res_1280x720[] = {
	{ 0x6028u, 0x4000u, 0u }, { 0x6214u, 0x7971u, 0u }, { 0x6218u, 0x7150u, 0u }, { 0x0344u, 0x0058u, 0u },
	{ 0x0346u, 0x01acu, 0u }, { 0x0348u, 0x0f57u, 0u }, { 0x034au, 0x0a1bu, 0u }, { 0x034cu, 0x0500u, 0u },
	{ 0x034eu, 0x02d0u, 0u }, { 0x0350u, 0x0000u, 0u }, { 0x0352u, 0x0000u, 0u }, { 0x0340u, 0x0330u, 0u },
	{ 0x0342u, 0x09d0u, 0u }, { 0x0900u, 0x0123u, 0u }, { 0x0380u, 0x0001u, 0u }, { 0x0382u, 0x0002u, 0u },
	{ 0x0384u, 0x0001u, 0u }, { 0x0386u, 0x0005u, 0u }, { 0x0404u, 0x1000u, 0u }, { 0x0402u, 0x1810u, 0u },
	{ 0x0136u, 0x1800u, 0u }, { 0x0304u, 0x0006u, 0u }, { 0x030cu, 0x0000u, 0u }, { 0x0306u, 0x00f6u, 0u },
	{ 0x0302u, 0x0001u, 0u }, { 0x0300u, 0x0008u, 0u }, { 0x030eu, 0x0003u, 0u }, { 0x0312u, 0x0001u, 0u },
	{ 0x0310u, 0x005bu, 0u }, { 0x6028u, 0x2000u, 0u }, { 0x602au, 0x1492u, 0u }, { 0x6f12u, 0x0078u, 0u },
	{ 0x602au, 0x0e4eu, 0u }, { 0x6f12u, 0xffffu, 0u }, { 0x6028u, 0x4000u, 0u }, { 0x0118u, 0x0004u, 0u },
	{ 0x021eu, 0x0000u, 0u }, { 0x6028u, 0x2000u, 0u }, { 0x602au, 0x2126u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1168u, 0u }, { 0x6f12u, 0x0020u, 0u }, { 0x602au, 0x2db6u, 0u }, { 0x6f12u, 0x0001u, 0u },
	{ 0x602au, 0x1668u, 0u }, { 0x6f12u, 0xf0f0u, 0u }, { 0x602au, 0x166au, 0u }, { 0x6f12u, 0xf0f0u, 0u },
	{ 0x602au, 0x118au, 0u }, { 0x6f12u, 0x0802u, 0u }, { 0x602au, 0x151eu, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x217eu, 0u }, { 0x6f12u, 0x0001u, 0u }, { 0x602au, 0x1520u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x2522u, 0u }, { 0x6f12u, 0x0804u, 0u }, { 0x602au, 0x2524u, 0u }, { 0x6f12u, 0x0400u, 0u },
	{ 0x602au, 0x2568u, 0u }, { 0x6f12u, 0x5500u, 0u }, { 0x602au, 0x2588u, 0u }, { 0x6f12u, 0x1111u, 0u },
	{ 0x602au, 0x258cu, 0u }, { 0x6f12u, 0x1111u, 0u }, { 0x602au, 0x25a6u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x252cu, 0u }, { 0x6f12u, 0x0601u, 0u }, { 0x602au, 0x252eu, 0u }, { 0x6f12u, 0x0605u, 0u },
	{ 0x602au, 0x25a8u, 0u }, { 0x6f12u, 0x1100u, 0u }, { 0x602au, 0x25acu, 0u }, { 0x6f12u, 0x0011u, 0u },
	{ 0x602au, 0x25b0u, 0u }, { 0x6f12u, 0x1100u, 0u }, { 0x602au, 0x25b4u, 0u }, { 0x6f12u, 0x0011u, 0u },
	{ 0x602au, 0x15a4u, 0u }, { 0x6f12u, 0x0141u, 0u }, { 0x602au, 0x15a6u, 0u }, { 0x6f12u, 0x0545u, 0u },
	{ 0x602au, 0x15a8u, 0u }, { 0x6f12u, 0x0649u, 0u }, { 0x602au, 0x15aau, 0u }, { 0x6f12u, 0x024du, 0u },
	{ 0x602au, 0x15acu, 0u }, { 0x6f12u, 0x0151u, 0u }, { 0x602au, 0x15aeu, 0u }, { 0x6f12u, 0x0555u, 0u },
	{ 0x602au, 0x15b0u, 0u }, { 0x6f12u, 0x0659u, 0u }, { 0x602au, 0x15b2u, 0u }, { 0x6f12u, 0x025du, 0u },
	{ 0x602au, 0x15b4u, 0u }, { 0x6f12u, 0x0161u, 0u }, { 0x602au, 0x15b6u, 0u }, { 0x6f12u, 0x0565u, 0u },
	{ 0x602au, 0x15b8u, 0u }, { 0x6f12u, 0x0669u, 0u }, { 0x602au, 0x15bau, 0u }, { 0x6f12u, 0x026du, 0u },
	{ 0x602au, 0x15bcu, 0u }, { 0x6f12u, 0x0171u, 0u }, { 0x602au, 0x15beu, 0u }, { 0x6f12u, 0x0575u, 0u },
	{ 0x602au, 0x15c0u, 0u }, { 0x6f12u, 0x0679u, 0u }, { 0x602au, 0x15c2u, 0u }, { 0x6f12u, 0x027du, 0u },
	{ 0x602au, 0x15c4u, 0u }, { 0x6f12u, 0x0141u, 0u }, { 0x602au, 0x15c6u, 0u }, { 0x6f12u, 0x0545u, 0u },
	{ 0x602au, 0x15c8u, 0u }, { 0x6f12u, 0x0649u, 0u }, { 0x602au, 0x15cau, 0u }, { 0x6f12u, 0x024du, 0u },
	{ 0x602au, 0x15ccu, 0u }, { 0x6f12u, 0x0151u, 0u }, { 0x602au, 0x15ceu, 0u }, { 0x6f12u, 0x0555u, 0u },
	{ 0x602au, 0x15d0u, 0u }, { 0x6f12u, 0x0659u, 0u }, { 0x602au, 0x15d2u, 0u }, { 0x6f12u, 0x025du, 0u },
	{ 0x602au, 0x15d4u, 0u }, { 0x6f12u, 0x0161u, 0u }, { 0x602au, 0x15d6u, 0u }, { 0x6f12u, 0x0565u, 0u },
	{ 0x602au, 0x15d8u, 0u }, { 0x6f12u, 0x0669u, 0u }, { 0x602au, 0x15dau, 0u }, { 0x6f12u, 0x026du, 0u },
	{ 0x602au, 0x15dcu, 0u }, { 0x6f12u, 0x0171u, 0u }, { 0x602au, 0x15deu, 0u }, { 0x6f12u, 0x0575u, 0u },
	{ 0x602au, 0x15e0u, 0u }, { 0x6f12u, 0x0679u, 0u }, { 0x602au, 0x15e2u, 0u }, { 0x6f12u, 0x027du, 0u },
	{ 0x602au, 0x1a50u, 0u }, { 0x6f12u, 0x0001u, 0u }, { 0x602au, 0x1a54u, 0u }, { 0x6f12u, 0x0100u, 0u },
	{ 0x6028u, 0x4000u, 0u }, { 0x0d00u, 0x0100u, 0u }, { 0x0d02u, 0x0001u, 0u }, { 0x0114u, 0x0300u, 0u },
	{ 0xf486u, 0x0000u, 0u }, { 0xf488u, 0x0000u, 0u }, { 0xf48au, 0x0000u, 0u }, { 0xf48cu, 0x0000u, 0u },
	{ 0xf48eu, 0x0000u, 0u }, { 0xf490u, 0x0000u, 0u }, { 0xf492u, 0x0000u, 0u }, { 0xf494u, 0x0000u, 0u },
	{ 0xf496u, 0x0000u, 0u }, { 0xf498u, 0x0000u, 0u }, { 0xf49au, 0x0000u, 0u }, { 0xf49cu, 0x0000u, 0u },
	{ 0xf49eu, 0x0000u, 0u }, { 0xf4a0u, 0x0000u, 0u }, { 0xf4a2u, 0x0000u, 0u }, { 0xf4a4u, 0x0000u, 0u },
	{ 0xf4a6u, 0x0000u, 0u }, { 0xf4a8u, 0x0000u, 0u }, { 0xf4aau, 0x0000u, 0u }, { 0xf4acu, 0x0000u, 0u },
	{ 0xf4aeu, 0x0000u, 0u }, { 0xf4b0u, 0x0000u, 0u }, { 0xf4b2u, 0x0000u, 0u }, { 0xf4b4u, 0x0000u, 0u },
	{ 0xf4b6u, 0x0000u, 0u }, { 0xf4b8u, 0x0000u, 0u }, { 0xf4bau, 0x0000u, 0u }, { 0xf4bcu, 0x0000u, 0u },
	{ 0xf4beu, 0x0000u, 0u }, { 0xf4c0u, 0x0000u, 0u }, { 0xf4c2u, 0x0000u, 0u }, { 0xf4c4u, 0x0000u, 0u },
	{ 0x0202u, 0x0010u, 0u }, { 0x0226u, 0x0010u, 0u }, { 0x0204u, 0x0020u, 0u }, { 0x0b06u, 0x0101u, 0u },
	{ 0x6028u, 0x2000u, 0u }, { 0x602au, 0x107au, 0u }, { 0x6f12u, 0x1d00u, 0u }, { 0x602au, 0x1074u, 0u },
	{ 0x6f12u, 0x1d00u, 0u }, { 0x602au, 0x0e7cu, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1120u, 0u },
	{ 0x6f12u, 0x0200u, 0u }, { 0x602au, 0x1122u, 0u }, { 0x6f12u, 0x0028u, 0u }, { 0x602au, 0x1128u, 0u },
	{ 0x6f12u, 0x0604u, 0u }, { 0x602au, 0x1ac0u, 0u }, { 0x6f12u, 0x0200u, 0u }, { 0x602au, 0x1ac2u, 0u },
	{ 0x6f12u, 0x0002u, 0u }, { 0x602au, 0x1494u, 0u }, { 0x6f12u, 0x3d68u, 0u }, { 0x602au, 0x1498u, 0u },
	{ 0x6f12u, 0xf10du, 0u }, { 0x602au, 0x1488u, 0u }, { 0x6f12u, 0x0f0fu, 0u }, { 0x602au, 0x148au, 0u },
	{ 0x6f12u, 0x170fu, 0u }, { 0x602au, 0x150eu, 0u }, { 0x6f12u, 0x00c2u, 0u }, { 0x602au, 0x1510u, 0u },
	{ 0x6f12u, 0xc0afu, 0u }, { 0x602au, 0x1512u, 0u }, { 0x6f12u, 0x0080u, 0u }, { 0x602au, 0x1486u, 0u },
	{ 0x6f12u, 0x1430u, 0u }, { 0x602au, 0x1490u, 0u }, { 0x6f12u, 0x4d09u, 0u }, { 0x602au, 0x149eu, 0u },
	{ 0x6f12u, 0x01c4u, 0u }, { 0x602au, 0x11ccu, 0u }, { 0x6f12u, 0x0008u, 0u }, { 0x602au, 0x11ceu, 0u },
	{ 0x6f12u, 0x000bu, 0u }, { 0x602au, 0x11d0u, 0u }, { 0x6f12u, 0x0003u, 0u }, { 0x602au, 0x11dau, 0u },
	{ 0x6f12u, 0x0012u, 0u }, { 0x602au, 0x11e6u, 0u }, { 0x6f12u, 0x002au, 0u }, { 0x602au, 0x125eu, 0u },
	{ 0x6f12u, 0x0048u, 0u }, { 0x602au, 0x11f4u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x11f8u, 0u },
	{ 0x6f12u, 0x0016u, 0u }, { 0x6028u, 0x4000u, 0u }, { 0xf444u, 0x05bfu, 0u }, { 0xf44au, 0x0008u, 0u },
	{ 0xf44eu, 0x0012u, 0u }, { 0xf46eu, 0x6cc0u, 0u }, { 0xf470u, 0x7809u, 0u }, { 0x6028u, 0x2000u, 0u },
	{ 0x602au, 0x1caau, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cacu, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1caeu, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cb0u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1cb2u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cb4u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1cb6u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cb8u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1cbau, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cbcu, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1cbeu, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cc0u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1cc2u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cc4u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1cc6u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cc8u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x6000u, 0u }, { 0x6f12u, 0x000fu, 0u }, { 0x602au, 0x6002u, 0u }, { 0x6f12u, 0xffffu, 0u },
	{ 0x602au, 0x6004u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x6006u, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x6008u, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x600au, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x600cu, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x600eu, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x6010u, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x6012u, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x6014u, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x6016u, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x6018u, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x601au, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x601cu, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x601eu, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x6020u, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x6022u, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x6024u, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x6026u, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x6028u, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x602au, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x602cu, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x1144u, 0u }, { 0x6f12u, 0x0100u, 0u },
	{ 0x602au, 0x1146u, 0u }, { 0x6f12u, 0x1b00u, 0u }, { 0x602au, 0x1080u, 0u }, { 0x6f12u, 0x0100u, 0u },
	{ 0x602au, 0x1084u, 0u }, { 0x6f12u, 0x00c0u, 0u }, { 0x602au, 0x108au, 0u }, { 0x6f12u, 0x00c0u, 0u },
	{ 0x602au, 0x1090u, 0u }, { 0x6f12u, 0x0001u, 0u }, { 0x602au, 0x1092u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1094u, 0u }, { 0x6f12u, 0xa32eu, 0u },
};

static const struct cam_gm1_reg cam_s5kgm1_res_4000x3000[] = {
	{ 0x6028u, 0x4000u, 0u }, { 0x6214u, 0x7971u, 0u }, { 0x6218u, 0x7150u, 0u }, { 0x0344u, 0x0008u, 0u },
	{ 0x0346u, 0x0008u, 0u }, { 0x0348u, 0x0fa7u, 0u }, { 0x034au, 0x0bbfu, 0u }, { 0x034cu, 0x0fa0u, 0u },
	{ 0x034eu, 0x0bb8u, 0u }, { 0x0350u, 0x0000u, 0u }, { 0x0352u, 0x0000u, 0u }, { 0x0340u, 0x0c8au, 0u },
	{ 0x0342u, 0x13a0u, 0u }, { 0x0900u, 0x0111u, 0u }, { 0x0380u, 0x0001u, 0u }, { 0x0382u, 0x0001u, 0u },
	{ 0x0384u, 0x0001u, 0u }, { 0x0386u, 0x0001u, 0u }, { 0x0404u, 0x1000u, 0u }, { 0x0402u, 0x1010u, 0u },
	{ 0x0136u, 0x1800u, 0u }, { 0x0304u, 0x0006u, 0u }, { 0x030cu, 0x0000u, 0u }, { 0x0306u, 0x00f1u, 0u },
	{ 0x0302u, 0x0001u, 0u }, { 0x0300u, 0x0008u, 0u }, { 0x030eu, 0x0003u, 0u }, { 0x0312u, 0x0001u, 0u },
	{ 0x0310u, 0x0090u, 0u }, { 0x6028u, 0x2000u, 0u }, { 0x602au, 0x1492u, 0u }, { 0x6f12u, 0x0078u, 0u },
	{ 0x602au, 0x0e4eu, 0u }, { 0x6f12u, 0x007au, 0u }, { 0x6028u, 0x4000u, 0u }, { 0x0118u, 0x0004u, 0u },
	{ 0x021eu, 0x0000u, 0u }, { 0x6028u, 0x2000u, 0u }, { 0x602au, 0x2126u, 0u }, { 0x6f12u, 0x0100u, 0u },
	{ 0x602au, 0x1168u, 0u }, { 0x6f12u, 0x0020u, 0u }, { 0x602au, 0x2db6u, 0u }, { 0x6f12u, 0x0001u, 0u },
	{ 0x602au, 0x1668u, 0u }, { 0x6f12u, 0xf0f0u, 0u }, { 0x602au, 0x166au, 0u }, { 0x6f12u, 0xf0f0u, 0u },
	{ 0x602au, 0x118au, 0u }, { 0x6f12u, 0x0802u, 0u }, { 0x602au, 0x151eu, 0u }, { 0x6f12u, 0x0001u, 0u },
	{ 0x602au, 0x217eu, 0u }, { 0x6f12u, 0x0001u, 0u }, { 0x602au, 0x1520u, 0u }, { 0x6f12u, 0x0008u, 0u },
	{ 0x602au, 0x2522u, 0u }, { 0x6f12u, 0x0804u, 0u }, { 0x602au, 0x2524u, 0u }, { 0x6f12u, 0x0400u, 0u },
	{ 0x602au, 0x2568u, 0u }, { 0x6f12u, 0x5500u, 0u }, { 0x602au, 0x2588u, 0u }, { 0x6f12u, 0x1111u, 0u },
	{ 0x602au, 0x258cu, 0u }, { 0x6f12u, 0x1111u, 0u }, { 0x602au, 0x25a6u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x252cu, 0u }, { 0x6f12u, 0x0601u, 0u }, { 0x602au, 0x252eu, 0u }, { 0x6f12u, 0x0605u, 0u },
	{ 0x602au, 0x25a8u, 0u }, { 0x6f12u, 0x1100u, 0u }, { 0x602au, 0x25acu, 0u }, { 0x6f12u, 0x0011u, 0u },
	{ 0x602au, 0x25b0u, 0u }, { 0x6f12u, 0x1100u, 0u }, { 0x602au, 0x25b4u, 0u }, { 0x6f12u, 0x0011u, 0u },
	{ 0x602au, 0x15a4u, 0u }, { 0x6f12u, 0x0141u, 0u }, { 0x602au, 0x15a6u, 0u }, { 0x6f12u, 0x0545u, 0u },
	{ 0x602au, 0x15a8u, 0u }, { 0x6f12u, 0x0649u, 0u }, { 0x602au, 0x15aau, 0u }, { 0x6f12u, 0x024du, 0u },
	{ 0x602au, 0x15acu, 0u }, { 0x6f12u, 0x0151u, 0u }, { 0x602au, 0x15aeu, 0u }, { 0x6f12u, 0x0555u, 0u },
	{ 0x602au, 0x15b0u, 0u }, { 0x6f12u, 0x0659u, 0u }, { 0x602au, 0x15b2u, 0u }, { 0x6f12u, 0x025du, 0u },
	{ 0x602au, 0x15b4u, 0u }, { 0x6f12u, 0x0161u, 0u }, { 0x602au, 0x15b6u, 0u }, { 0x6f12u, 0x0565u, 0u },
	{ 0x602au, 0x15b8u, 0u }, { 0x6f12u, 0x0669u, 0u }, { 0x602au, 0x15bau, 0u }, { 0x6f12u, 0x026du, 0u },
	{ 0x602au, 0x15bcu, 0u }, { 0x6f12u, 0x0171u, 0u }, { 0x602au, 0x15beu, 0u }, { 0x6f12u, 0x0575u, 0u },
	{ 0x602au, 0x15c0u, 0u }, { 0x6f12u, 0x0679u, 0u }, { 0x602au, 0x15c2u, 0u }, { 0x6f12u, 0x027du, 0u },
	{ 0x602au, 0x15c4u, 0u }, { 0x6f12u, 0x0141u, 0u }, { 0x602au, 0x15c6u, 0u }, { 0x6f12u, 0x0545u, 0u },
	{ 0x602au, 0x15c8u, 0u }, { 0x6f12u, 0x0649u, 0u }, { 0x602au, 0x15cau, 0u }, { 0x6f12u, 0x024du, 0u },
	{ 0x602au, 0x15ccu, 0u }, { 0x6f12u, 0x0151u, 0u }, { 0x602au, 0x15ceu, 0u }, { 0x6f12u, 0x0555u, 0u },
	{ 0x602au, 0x15d0u, 0u }, { 0x6f12u, 0x0659u, 0u }, { 0x602au, 0x15d2u, 0u }, { 0x6f12u, 0x025du, 0u },
	{ 0x602au, 0x15d4u, 0u }, { 0x6f12u, 0x0161u, 0u }, { 0x602au, 0x15d6u, 0u }, { 0x6f12u, 0x0565u, 0u },
	{ 0x602au, 0x15d8u, 0u }, { 0x6f12u, 0x0669u, 0u }, { 0x602au, 0x15dau, 0u }, { 0x6f12u, 0x026du, 0u },
	{ 0x602au, 0x15dcu, 0u }, { 0x6f12u, 0x0171u, 0u }, { 0x602au, 0x15deu, 0u }, { 0x6f12u, 0x0575u, 0u },
	{ 0x602au, 0x15e0u, 0u }, { 0x6f12u, 0x0679u, 0u }, { 0x602au, 0x15e2u, 0u }, { 0x6f12u, 0x027du, 0u },
	{ 0x602au, 0x1a50u, 0u }, { 0x6f12u, 0x0001u, 0u }, { 0x602au, 0x1a54u, 0u }, { 0x6f12u, 0x0100u, 0u },
	{ 0x6028u, 0x4000u, 0u }, { 0x0d00u, 0x0101u, 0u }, { 0x0d02u, 0x0101u, 0u }, { 0x0114u, 0x0301u, 0u },
	{ 0x0202u, 0x0010u, 0u }, { 0x0226u, 0x0010u, 0u }, { 0x0204u, 0x0020u, 0u }, { 0x0b06u, 0x0101u, 0u },
	{ 0x6028u, 0x2000u, 0u }, { 0x602au, 0x107au, 0u }, { 0x6f12u, 0x1d00u, 0u }, { 0x602au, 0x1074u, 0u },
	{ 0x6f12u, 0x1d00u, 0u }, { 0x602au, 0x0e7cu, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1120u, 0u },
	{ 0x6f12u, 0x0200u, 0u }, { 0x602au, 0x1122u, 0u }, { 0x6f12u, 0x0028u, 0u }, { 0x602au, 0x1128u, 0u },
	{ 0x6f12u, 0x0604u, 0u }, { 0x602au, 0x1ac0u, 0u }, { 0x6f12u, 0x0200u, 0u }, { 0x602au, 0x1ac2u, 0u },
	{ 0x6f12u, 0x0002u, 0u }, { 0x602au, 0x1494u, 0u }, { 0x6f12u, 0x3d68u, 0u }, { 0x602au, 0x1498u, 0u },
	{ 0x6f12u, 0xf10du, 0u }, { 0x602au, 0x1488u, 0u }, { 0x6f12u, 0x0f04u, 0u }, { 0x602au, 0x148au, 0u },
	{ 0x6f12u, 0x170bu, 0u }, { 0x602au, 0x150eu, 0u }, { 0x6f12u, 0x00c2u, 0u }, { 0x602au, 0x1510u, 0u },
	{ 0x6f12u, 0xc0afu, 0u }, { 0x602au, 0x1512u, 0u }, { 0x6f12u, 0x00a0u, 0u }, { 0x602au, 0x1486u, 0u },
	{ 0x6f12u, 0x1430u, 0u }, { 0x602au, 0x1490u, 0u }, { 0x6f12u, 0x4d09u, 0u }, { 0x602au, 0x149eu, 0u },
	{ 0x6f12u, 0x01c4u, 0u }, { 0x602au, 0x11ccu, 0u }, { 0x6f12u, 0x0008u, 0u }, { 0x602au, 0x11ceu, 0u },
	{ 0x6f12u, 0x000bu, 0u }, { 0x602au, 0x11d0u, 0u }, { 0x6f12u, 0x0003u, 0u }, { 0x602au, 0x11dau, 0u },
	{ 0x6f12u, 0x0012u, 0u }, { 0x602au, 0x11e6u, 0u }, { 0x6f12u, 0x002au, 0u }, { 0x602au, 0x125eu, 0u },
	{ 0x6f12u, 0x0048u, 0u }, { 0x602au, 0x11f4u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x11f8u, 0u },
	{ 0x6f12u, 0x0016u, 0u }, { 0x6028u, 0x4000u, 0u }, { 0xf444u, 0x05bfu, 0u }, { 0xf44au, 0x0008u, 0u },
	{ 0xf44eu, 0x0012u, 0u }, { 0xf46eu, 0x40c0u, 0u }, { 0xf470u, 0x7809u, 0u }, { 0x6028u, 0x2000u, 0u },
	{ 0x602au, 0x1caau, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cacu, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1caeu, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cb0u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1cb2u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cb4u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1cb6u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cb8u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1cbau, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cbcu, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1cbeu, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cc0u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1cc2u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cc4u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1cc6u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cc8u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x6000u, 0u }, { 0x6f12u, 0x000fu, 0u }, { 0x602au, 0x6002u, 0u }, { 0x6f12u, 0xffffu, 0u },
	{ 0x602au, 0x6004u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x6006u, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x6008u, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x600au, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x600cu, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x600eu, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x6010u, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x6012u, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x6014u, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x6016u, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x6018u, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x601au, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x601cu, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x601eu, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x6020u, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x6022u, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x6024u, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x6026u, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x6028u, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x602au, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x602cu, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x1144u, 0u }, { 0x6f12u, 0x0100u, 0u },
	{ 0x602au, 0x1146u, 0u }, { 0x6f12u, 0x1b00u, 0u }, { 0x602au, 0x1080u, 0u }, { 0x6f12u, 0x0100u, 0u },
	{ 0x602au, 0x1084u, 0u }, { 0x6f12u, 0x00c0u, 0u }, { 0x602au, 0x108au, 0u }, { 0x6f12u, 0x00c0u, 0u },
	{ 0x602au, 0x1090u, 0u }, { 0x6f12u, 0x0001u, 0u }, { 0x602au, 0x1092u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1094u, 0u }, { 0x6f12u, 0xa32eu, 0u },
};

static int
cam_i2c_wr16(uint8_t addr, uint16_t reg, uint16_t val)
{
	uint8_t buf[4];

	buf[0] = (uint8_t)(reg >> 8);
	buf[1] = (uint8_t)(reg & 0xffu);
	buf[2] = (uint8_t)(val >> 8);
	buf[3] = (uint8_t)(val & 0xffu);
	return cam_i2c_xfer(addr, buf, 4, NULL, 0);
}

static void
cam_s5kgm1_write_table(const struct cam_gm1_reg *tbl, unsigned n)
{
	unsigned i;

	for (i = 0u; i < n; i++) {
		(void)cam_i2c_wr16(0x10u, tbl[i].reg, tbl[i].val);
		if (tbl[i].delay != 0u) {
			cam_wait(tbl[i].delay);
		}
	}
}

static const struct cam_gm1_reg cam_s5kgm1_res_2000x1500[] = {
	{ 0x6028u, 0x4000u, 0u }, { 0x6214u, 0x7971u, 0u }, { 0x6218u, 0x7150u, 0u }, { 0x0344u, 0x0008u, 0u },
	{ 0x0346u, 0x0008u, 0u }, { 0x0348u, 0x0fa7u, 0u }, { 0x034au, 0x0bbfu, 0u }, { 0x034cu, 0x07d0u, 0u },
	{ 0x034eu, 0x05dcu, 0u }, { 0x0350u, 0x0000u, 0u }, { 0x0352u, 0x0000u, 0u }, { 0x0340u, 0x0640u, 0u },
	{ 0x0342u, 0x09d0u, 0u }, { 0x0900u, 0x0122u, 0u }, { 0x0380u, 0x0001u, 0u }, { 0x0382u, 0x0003u, 0u },
	{ 0x0384u, 0x0001u, 0u }, { 0x0386u, 0x0003u, 0u }, { 0x0404u, 0x1000u, 0u }, { 0x0402u, 0x1010u, 0u },
	{ 0x0136u, 0x1800u, 0u }, { 0x0304u, 0x0006u, 0u }, { 0x030cu, 0x0000u, 0u }, { 0x0306u, 0x00f1u, 0u },
	{ 0x0302u, 0x0001u, 0u }, { 0x0300u, 0x0008u, 0u }, { 0x030eu, 0x0003u, 0u }, { 0x0312u, 0x0001u, 0u },
	{ 0x0310u, 0x0095u, 0u }, { 0x6028u, 0x2000u, 0u }, { 0x602au, 0x1492u, 0u }, { 0x6f12u, 0x0078u, 0u },
	{ 0x602au, 0x0e4eu, 0u }, { 0x6f12u, 0x0069u, 0u }, { 0x6028u, 0x4000u, 0u }, { 0x0118u, 0x0004u, 0u },
	{ 0x021eu, 0x0000u, 0u }, { 0x6028u, 0x2000u, 0u }, { 0x602au, 0x2126u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1168u, 0u }, { 0x6f12u, 0x0020u, 0u }, { 0x602au, 0x2db6u, 0u }, { 0x6f12u, 0x0001u, 0u },
	{ 0x602au, 0x1668u, 0u }, { 0x6f12u, 0xff00u, 0u }, { 0x602au, 0x166au, 0u }, { 0x6f12u, 0xff00u, 0u },
	{ 0x602au, 0x118au, 0u }, { 0x6f12u, 0x0402u, 0u }, { 0x602au, 0x151eu, 0u }, { 0x6f12u, 0x0002u, 0u },
	{ 0x602au, 0x217eu, 0u }, { 0x6f12u, 0x0001u, 0u }, { 0x602au, 0x1520u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x2522u, 0u }, { 0x6f12u, 0x1004u, 0u }, { 0x602au, 0x2524u, 0u }, { 0x6f12u, 0x0200u, 0u },
	{ 0x602au, 0x2568u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x2588u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x258cu, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x25a6u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x252cu, 0u }, { 0x6f12u, 0x0601u, 0u }, { 0x602au, 0x252eu, 0u }, { 0x6f12u, 0x0605u, 0u },
	{ 0x602au, 0x25a8u, 0u }, { 0x6f12u, 0x1100u, 0u }, { 0x602au, 0x25acu, 0u }, { 0x6f12u, 0x0011u, 0u },
	{ 0x602au, 0x25b0u, 0u }, { 0x6f12u, 0x1100u, 0u }, { 0x602au, 0x25b4u, 0u }, { 0x6f12u, 0x0011u, 0u },
	{ 0x602au, 0x15a4u, 0u }, { 0x6f12u, 0x0641u, 0u }, { 0x602au, 0x15a6u, 0u }, { 0x6f12u, 0x0145u, 0u },
	{ 0x602au, 0x15a8u, 0u }, { 0x6f12u, 0x0149u, 0u }, { 0x602au, 0x15aau, 0u }, { 0x6f12u, 0x064du, 0u },
	{ 0x602au, 0x15acu, 0u }, { 0x6f12u, 0x0651u, 0u }, { 0x602au, 0x15aeu, 0u }, { 0x6f12u, 0x0155u, 0u },
	{ 0x602au, 0x15b0u, 0u }, { 0x6f12u, 0x0159u, 0u }, { 0x602au, 0x15b2u, 0u }, { 0x6f12u, 0x065du, 0u },
	{ 0x602au, 0x15b4u, 0u }, { 0x6f12u, 0x0661u, 0u }, { 0x602au, 0x15b6u, 0u }, { 0x6f12u, 0x0165u, 0u },
	{ 0x602au, 0x15b8u, 0u }, { 0x6f12u, 0x0169u, 0u }, { 0x602au, 0x15bau, 0u }, { 0x6f12u, 0x066du, 0u },
	{ 0x602au, 0x15bcu, 0u }, { 0x6f12u, 0x0671u, 0u }, { 0x602au, 0x15beu, 0u }, { 0x6f12u, 0x0175u, 0u },
	{ 0x602au, 0x15c0u, 0u }, { 0x6f12u, 0x0179u, 0u }, { 0x602au, 0x15c2u, 0u }, { 0x6f12u, 0x067du, 0u },
	{ 0x602au, 0x15c4u, 0u }, { 0x6f12u, 0x0641u, 0u }, { 0x602au, 0x15c6u, 0u }, { 0x6f12u, 0x0145u, 0u },
	{ 0x602au, 0x15c8u, 0u }, { 0x6f12u, 0x0149u, 0u }, { 0x602au, 0x15cau, 0u }, { 0x6f12u, 0x064du, 0u },
	{ 0x602au, 0x15ccu, 0u }, { 0x6f12u, 0x0651u, 0u }, { 0x602au, 0x15ceu, 0u }, { 0x6f12u, 0x0155u, 0u },
	{ 0x602au, 0x15d0u, 0u }, { 0x6f12u, 0x0159u, 0u }, { 0x602au, 0x15d2u, 0u }, { 0x6f12u, 0x065du, 0u },
	{ 0x602au, 0x15d4u, 0u }, { 0x6f12u, 0x0661u, 0u }, { 0x602au, 0x15d6u, 0u }, { 0x6f12u, 0x0165u, 0u },
	{ 0x602au, 0x15d8u, 0u }, { 0x6f12u, 0x0169u, 0u }, { 0x602au, 0x15dau, 0u }, { 0x6f12u, 0x066du, 0u },
	{ 0x602au, 0x15dcu, 0u }, { 0x6f12u, 0x0671u, 0u }, { 0x602au, 0x15deu, 0u }, { 0x6f12u, 0x0175u, 0u },
	{ 0x602au, 0x15e0u, 0u }, { 0x6f12u, 0x0179u, 0u }, { 0x602au, 0x15e2u, 0u }, { 0x6f12u, 0x067du, 0u },
	{ 0x602au, 0x1a50u, 0u }, { 0x6f12u, 0x0001u, 0u }, { 0x602au, 0x1a54u, 0u }, { 0x6f12u, 0x0100u, 0u },
	{ 0x6028u, 0x4000u, 0u }, { 0x0d00u, 0x0101u, 0u }, { 0x0d02u, 0x0101u, 0u }, { 0x0114u, 0x0301u, 0u },
	{ 0x0202u, 0x0010u, 0u }, { 0x0226u, 0x0010u, 0u }, { 0x0204u, 0x0020u, 0u }, { 0x0b06u, 0x0101u, 0u },
	{ 0x6028u, 0x2000u, 0u }, { 0x602au, 0x107au, 0u }, { 0x6f12u, 0x1d00u, 0u }, { 0x602au, 0x1074u, 0u },
	{ 0x6f12u, 0x1d00u, 0u }, { 0x602au, 0x0e7cu, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1120u, 0u },
	{ 0x6f12u, 0x0200u, 0u }, { 0x602au, 0x1122u, 0u }, { 0x6f12u, 0x0028u, 0u }, { 0x602au, 0x1128u, 0u },
	{ 0x6f12u, 0x0604u, 0u }, { 0x602au, 0x1ac0u, 0u }, { 0x6f12u, 0x0200u, 0u }, { 0x602au, 0x1ac2u, 0u },
	{ 0x6f12u, 0x0002u, 0u }, { 0x602au, 0x1494u, 0u }, { 0x6f12u, 0x3d68u, 0u }, { 0x602au, 0x1498u, 0u },
	{ 0x6f12u, 0xf10du, 0u }, { 0x602au, 0x1488u, 0u }, { 0x6f12u, 0x0904u, 0u }, { 0x602au, 0x148au, 0u },
	{ 0x6f12u, 0x170bu, 0u }, { 0x602au, 0x150eu, 0u }, { 0x6f12u, 0x00c2u, 0u }, { 0x602au, 0x1510u, 0u },
	{ 0x6f12u, 0xc0afu, 0u }, { 0x602au, 0x1512u, 0u }, { 0x6f12u, 0x0080u, 0u }, { 0x602au, 0x1486u, 0u },
	{ 0x6f12u, 0x1430u, 0u }, { 0x602au, 0x1490u, 0u }, { 0x6f12u, 0x4d09u, 0u }, { 0x602au, 0x149eu, 0u },
	{ 0x6f12u, 0x01c4u, 0u }, { 0x602au, 0x11ccu, 0u }, { 0x6f12u, 0x0008u, 0u }, { 0x602au, 0x11ceu, 0u },
	{ 0x6f12u, 0x000bu, 0u }, { 0x602au, 0x11d0u, 0u }, { 0x6f12u, 0x0003u, 0u }, { 0x602au, 0x11dau, 0u },
	{ 0x6f12u, 0x0012u, 0u }, { 0x602au, 0x11e6u, 0u }, { 0x6f12u, 0x002au, 0u }, { 0x602au, 0x125eu, 0u },
	{ 0x6f12u, 0x0048u, 0u }, { 0x602au, 0x11f4u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x11f8u, 0u },
	{ 0x6f12u, 0x0016u, 0u }, { 0x6028u, 0x4000u, 0u }, { 0xf444u, 0x05bfu, 0u }, { 0xf44au, 0x0008u, 0u },
	{ 0xf44eu, 0x0012u, 0u }, { 0xf46eu, 0x90c0u, 0u }, { 0xf470u, 0x2809u, 0u }, { 0x6028u, 0x2000u, 0u },
	{ 0x602au, 0x1caau, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cacu, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1caeu, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cb0u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1cb2u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cb4u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1cb6u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cb8u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1cbau, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cbcu, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1cbeu, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cc0u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1cc2u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cc4u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1cc6u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x1cc8u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x6000u, 0u }, { 0x6f12u, 0x000fu, 0u }, { 0x602au, 0x6002u, 0u }, { 0x6f12u, 0xffffu, 0u },
	{ 0x602au, 0x6004u, 0u }, { 0x6f12u, 0x0000u, 0u }, { 0x602au, 0x6006u, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x6008u, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x600au, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x600cu, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x600eu, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x6010u, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x6012u, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x6014u, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x6016u, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x6018u, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x601au, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x601cu, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x601eu, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x6020u, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x6022u, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x6024u, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x6026u, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x6028u, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x602au, 0u }, { 0x6f12u, 0x1000u, 0u },
	{ 0x602au, 0x602cu, 0u }, { 0x6f12u, 0x1000u, 0u }, { 0x602au, 0x1144u, 0u }, { 0x6f12u, 0x0100u, 0u },
	{ 0x602au, 0x1146u, 0u }, { 0x6f12u, 0x1b00u, 0u }, { 0x602au, 0x1080u, 0u }, { 0x6f12u, 0x0100u, 0u },
	{ 0x602au, 0x1084u, 0u }, { 0x6f12u, 0x00c0u, 0u }, { 0x602au, 0x108au, 0u }, { 0x6f12u, 0x00c0u, 0u },
	{ 0x602au, 0x1090u, 0u }, { 0x6f12u, 0x0001u, 0u }, { 0x602au, 0x1092u, 0u }, { 0x6f12u, 0x0000u, 0u },
	{ 0x602au, 0x1094u, 0u }, { 0x6f12u, 0xa32eu, 0u },
};

static void
cam_f6d_s5kgm1(int is_3m)
{
	const unsigned w = is_3m ? 2000u : 4000u, h = is_3m ? 1500u : 3000u;
	const unsigned fsz = w * h * 10u / 8u;
	const unsigned slot = is_3m ? 4194304u : 16777216u;
	const unsigned buf_sz = 2u * slot;
	struct cam_pad pad_c3;
	int saved_c3 = 0;
	unsigned orig_sda = cam_cci_sda, orig_scl = cam_cci_scl;
	uint8_t id0 = 0, id1 = 0;
	uint32_t v, i, s0 = 0, s1 = 0, no0 = 0, no1 = 0, ns0 = 0, ns1 = 0;
	vm_offset_t tlmm_g62, phy1, csid0, ispif, va = 0;
	uint64_t pa = 0;
	ppnum_t pn;

	if (mmcc == 0) { mmcc = ml_io_map(CAM_MMCC_PA, CAM_MMCC_SIZE); }
	if (tlmm == 0) { tlmm = ml_io_map(CAM_TLMM_SOUTH_PA, CAM_TLMM_SOUTH_SIZE); }
	if (mmcc == 0 || tlmm == 0) {
		printf("SWEET CAM: F6d: mmcc/tlmm map failed\n");
		return;
	}
	if (g_tlmm_g62 == 0) { g_tlmm_g62 = ml_io_map(0x0393e000ull, 0x1000u); }
	tlmm_g62 = g_tlmm_g62;
	if (tlmm_g62 == 0) {
		printf("SWEET CAM: F6d: TLMM north gpio62 map failed\n");
		return;
	}
	printf("SWEET CAM: F6d: S5KGM1 rear 48MP %ux%u RAW10 (csiphy1->csid0 phy_sel=1<<17)\n", w, h);
	cam_cci_sda = 38u;
	cam_cci_scl = 39u;

	cam_tlmm_drive(52u, 0); /* RESET3 low */
	cam_tlmm_drive(50u, 0); /* VAF low */
	cam_wr(tlmm_g62, 4u, CAM_TLMM_OUT_HIGH);
	cam_wr(tlmm_g62, 0u, CAM_TLMM_OE);
	cam_wait(5);
	saved_c3 = (cam_pad_save(CAM_PM660L_SID, 0xC3u, &pad_c3) == 0);
	if (saved_c3) {
		cam_dvdd = pad_c3;
		(void)cam_pad_drive(CAM_PM660L_SID, 0xC3u, 1);
	}
	cam_wait(5);
	cam_f6_mclk_set(0x33F0u, 0x3414u, 35u, 1); /* MCLK3 24 MHz */
	cam_wait(5);
	cam_tlmm_drive(50u, 1); /* VAF high */
	cam_wait(5);
	cam_tlmm_drive(52u, 1); /* RESET3 high */
	cam_wait(20);

	if (cam_i2c_take() != 0) {
		printf("SWEET CAM: F6d: CCI1 take failed\n");
		goto out_rails;
	}
	(void)cam_i2c_rd8(0x10u, 0x0000u, &id0);
	(void)cam_i2c_rd8(0x10u, 0x0001u, &id1);
	printf("SWEET CAM: F6d: S5KGM1 id %02x%02x\n", id0, id1);
	if (id0 != 0x08u || id1 != 0xD1u) {
		printf("SWEET CAM: F6d: unexpected id\n");
		goto out_i2c;
	}
	cam_s5kgm1_write_table(cam_s5kgm1_init,
	    (unsigned)(sizeof(cam_s5kgm1_init) / sizeof(cam_s5kgm1_init[0])));
	if (is_3m) {
		cam_s5kgm1_write_table(cam_s5kgm1_res_2000x1500,
		    (unsigned)(sizeof(cam_s5kgm1_res_2000x1500) /
		    sizeof(cam_s5kgm1_res_2000x1500[0])));
		(void)cam_i2c_wr16(0x10u, 0x0100u, 0x0000u);
		(void)cam_i2c_wr16(0x10u, 0x0114u, 0x0300u);
		(void)cam_i2c_wr16(0x10u, 0x0310u, 0x005Bu);
		(void)cam_i2c_wr16(0x10u, 0x0342u, 0x4E80u);
		(void)cam_i2c_wr16(0x10u, 0x0340u, 0x0640u);
		(void)cam_i2c_wr16(0x10u, 0x0202u, 0x0300u);
		(void)cam_i2c_wr16(0x10u, 0x0204u, 0x0100u);
		printf("SWEET CAM: F6d: S5KGM1 init+2000x1500_C (3MP 2x2 op_pll=0x5b llp=0x4e80 bpl=2504) written\n");
	} else {
		cam_s5kgm1_write_table(cam_s5kgm1_res_4000x3000,
		    (unsigned)(sizeof(cam_s5kgm1_res_4000x3000) /
		    sizeof(cam_s5kgm1_res_4000x3000[0])));
		(void)cam_i2c_wr16(0x10u, 0x0100u, 0x0000u);
		(void)cam_i2c_wr16(0x10u, 0x0114u, 0x0300u);
		(void)cam_i2c_wr16(0x10u, 0x0310u, 0x005Bu);
		(void)cam_i2c_wr16(0x10u, 0x0342u, 0x9D00u);
		(void)cam_i2c_wr16(0x10u, 0x0202u, 0x0180u);
		(void)cam_i2c_wr16(0x10u, 0x0204u, 0x0040u);
		printf("SWEET CAM: F6d: S5KGM1 init+4000x3000 (12MP transition dump) written\n");
	}

	if (cam_domain_power_up() != 0) {
		printf("SWEET CAM: F6d: camss_top failed\n");
		goto out_i2c;
	}
	cam_ahb_power_up();
	v = cam_rd(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR);
	if ((v & CAM_GDSC_SW_COLLAPSE) != 0 || (v & CAM_GDSC_PWR_ON) == 0) {
		cam_wr(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR, v & ~CAM_GDSC_SW_COLLAPSE);
		(void)cam_poll(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR,
		    CAM_GDSC_PWR_ON, CAM_GDSC_PWR_ON, 20);
	}
	cam_vfe_clk_576();
	cam_rcg_on(CAM_MMCC_VFE0_CLK_SRC, CAM_CFG_VFE0_576MHZ);
	cam_rcg_on(CAM_MMCC_CSI0_CLK_SRC, 0x0503u); /* 300 MHz (GPLL0/2) for 5000 B/line */
	cam_rcg_on(CAM_MMCC_CSIPHY_SRC, 0x0503u);
	cam_rcg_on(0x3030u, CAM_CFG_CSI0_200MHZ); /* csi1phytimer_clk_src */
	(void)cam_branch_on(0x3668u);
	(void)cam_branch_on(0x36a8u);
	(void)cam_branch_on(0x3720u);
	(void)cam_branch_on(0x3704u);
	(void)cam_branch_on(0x30BCu); /* csi0_ahb */
	(void)cam_branch_on(0x30B4u); /* csi0 */
	(void)cam_branch_on(0x30E4u); /* csi0_pix */
	(void)cam_branch_on(0x30D4u); /* csi0_rdi */
	(void)cam_branch_on(0x3730u); /* cphy_csid0 */
	(void)cam_branch_on(0x3054u); /* csi1phytimer */
	(void)cam_branch_on(0x3744u); /* csiphy1 */
	(void)cam_branch_on(0x36b8u);
	(void)cam_branch_on(0x36bcu);
	(void)cam_branch_on(0x3c3cu);
	(void)cam_branch_on(0x5024u);
	(void)cam_branch_on(0xe004u);
	(void)cam_branch_on(0xe008u);

	if (camss == 0) { camss = ml_io_map(CAM_CAMSS_PA, CAM_CAMSS_SIZE); }
	if (vfe == 0) { vfe = ml_io_map(CAM_VFE0_PA, CAM_VFE0_SIZE); }
	if (vbif == 0) { vbif = ml_io_map(CAM_VFE_VBIF_PA, CAM_VFE_VBIF_SIZE); }
	if (smmu_mmss == 0) { smmu_mmss = ml_io_map(CAM_SMMU_PA, CAM_SMMU_SIZE); }
	if (csiphy == 0) { csiphy = ml_io_map(CAM_CSIPHY_PA, CAM_CSIPHY_SIZE); }
	if (camss == 0 || vfe == 0 || vbif == 0 || smmu_mmss == 0 || csiphy == 0) {
		printf("SWEET CAM: F6d: map failed\n");
		goto out_clk;
	}
	if (cam_smmu_cb == 0) {
		cam_smmu_vfe_translate();
	}
	if (kmem_alloc_contig(kernel_map, &va, buf_sz, PAGE_MASK, 0, 0,
	    KMA_DATA | KMA_ZERO | KMA_PERMANENT, VM_KERN_MEMORY_IOKIT) !=
	    KERN_SUCCESS) {
		printf("SWEET CAM: F6d: 32 MiB alloc failed\n");
		goto out_clk;
	}
	pn = pmap_find_phys(kernel_pmap, (addr64_t)va);
	if (pn == 0) { goto out_clk; }
	pa = ptoa_64(pn);
	for (i = 0; i < buf_sz; i += 4u) {
		*(volatile uint32_t *)(va + i) = 0xA5A5A5A5u;
	}
	flush_dcache64((addr64_t)va, (unsigned)buf_sz, 0);

	phy1 = csiphy + 0x1000u;     /* 0xc825000 */
	csid0 = camss + 0x30000u;    /* 0xca30000 */
	ispif = camss + CAM_ISPIF_OFF;

	cam_wr(camss, 0x124u, 0u);   /* csiphy1_clk_mux -> csid0 */
	cam_csiphy0_start_4lane(phy1, 0x14u);

	cam_wr(csid0, 0x10u, 0x7FFFu);
	for (i = 0; i < 200u; i++) {
		if (cam_rd(csid0, 0x6Cu) & (1u << 11)) { break; }
		cam_wait(1);
	}
	cam_wr(csid0, 0x64u, cam_rd(csid0, 0x6Cu));
	cam_wr(csid0, 0x04u, 0x00032103u); /* 4-lane */
	cam_wr(csid0, 0x08u, 0x0002000Fu); /* phy_sel = 1 (<< 17) */
	cam_wr(csid0, 0x14u, 0x2Bu);       /* RAW10 */
	cam_wr(csid0, 0x24u, 0x23u);

	/* ISPIF RDI0 <- CSID0 */
	cam_wr(ispif, CAM_ISPIF_RST_CMD, CAM_ISPIF_RST_MASK);
	for (i = 0; i < 200u; i++) {
		if (cam_rd(ispif, CAM_ISPIF_VFE0_STAT0) & (1u << 27)) { break; }
		cam_wait(1);
	}
	cam_wr(ispif, CAM_ISPIF_VFE0_CTRL0, 1u << 6);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK0, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK1, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK2, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CLR0, 0xFFFFFFFFu);
	cam_wr(ispif, CAM_ISPIF_VFE0_CLR0 + 4u, 0xFFFFFFFFu);
	cam_wr(ispif, CAM_ISPIF_VFE0_CLR0 + 8u, 0xFFFFFFFFu);
	cam_wr(ispif, CAM_ISPIF_VFE0_INSEL, 0u); /* RDI0 = CSID0 */
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xAAAAAAAAu);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD1, 0xAAAAAAAAu);
	cam_wr(ispif, CAM_ISPIF_VFE0_RDICID0, 1u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK0, 0x0A493249u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK1, 0x02493249u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK2, 0x00001249u);
	cam_wr(ispif, CAM_ISPIF_IRQ_GCLR, 0x1u);
	v = cam_rd(camss, 0x28u);
	cam_wr(camss, 0x28u, v & ~0xFu); /* rdi_clk_mux = CSID0 */

	/* VFE0 RDI0 -> WM0 (UB=0x2AA) */
	cam_wr(vfe, 0x18u, 0x3F7u);
	cam_wait(10);
	cam_wr(vfe, 0x64u, 0xFFFFFFFFu);
	cam_wr(vfe, 0x68u, 0xFFFFFFFFu);
	cam_wr(vfe, 0x58u, 1u);
	cam_wr(vfe, 0x84u, 0x101u);
	cam_wr(vfe, 0x400u, 0x0u);
	cam_wr(vbif, 0x124u, 0x3u);
	cam_wr(vbif, 0xacu, 0x40u);
	cam_wr(vbif, 0xd0u, 0x1010u);
	for (i = 0; i < 8u; i++) { cam_wr(vfe, 0x404u + 4u * i, cam_vfe_qos[i]); }
	for (i = 0; i < 17u; i++) { cam_wr(vfe, 0x424u + 4u * i, cam_vfe_ds[i]); }
	cam_wr(vfe, 0x3Cu, 0x1u);
	cam_wr(vfe, 0xA0u + 0x04u, (uint32_t)pa);
	cam_wr(vfe, 0xA0u + 0x08u, (uint32_t)(pa + slot));
	cam_wr(vfe, 0xA0u + 0x0Cu, (uint32_t)(pa + slot));
	cam_wr(vfe, 0xA0u + 0x10u, (uint32_t)(pa + 2u * slot));
	cam_wr(vfe, 0xA0u + 0x14u, 0x2u);
	cam_wr(vfe, 0xA0u + 0x1Cu, 0x0u);
	cam_wr(vfe, 0xA0u + 0x20u, 0x2u);
	cam_wr(vfe, 0xA0u + 0x24u, 0x1u);
	cam_wr(vfe, 0xA0u + 0x28u, 0xFFFFFFFFu);
	cam_wr(vfe, 0xA0u + 0x18u, 0x6DFu); /* 1760-block UB FIFO (2.58x 0x2AA) for 5000 B/line */
	for (i = 1u; i < 7u; i++) { cam_wr(vfe, 0xA0u + 0x2Cu * i + 0x18u, 0x0u); }
	cam_wr(vfe, 0x90u, 0xC00u);
	cam_wr(vfe, 0x46Cu, 0x7u);
	cam_wr(vfe, 0x5Cu, 0x80000120u);
	cam_wr(vfe, 0x60u, 0x20000380u);
	cam_wr(vfe, 0x58u, 1u);
	v = cam_rd(vfe, 0xCECu);
	cam_wr(vfe, 0xCECu, v | 0x2u);
	cam_wr(vfe, 0x80u, 0x1u);
	cam_wr(vfe, 0x4ACu, 0x2u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xFFFFFDFFu);

	(void)cam_i2c_wr16(0x10u, 0x0100u, 0x0100u); /* start S5KGM1 stream! */
	for (i = 0; i < 300u; i++) {
		s0 = cam_rd(vfe, 0x6Cu);
		s1 = cam_rd(vfe, 0x70u);
		if ((s0 & 0x100u) != 0u) { break; }
		cam_wait(1);
	}
	cam_wait(1200);
	flush_dcache64((addr64_t)va, (unsigned)buf_sz, 0);

	for (i = 0; i < slot; i += 4u) {
		v = *(volatile uint32_t *)(va + i);
		if (v == 0xA5A5A5A5u) { ns0++; } else { no0++; }
		v = *(volatile uint32_t *)(va + slot + i);
		if (v == 0xA5A5A5A5u) { ns1++; } else { no1++; }
	}
	printf("SWEET CAM: F6d: csid0 tot=%08x ecc=%08x crc=%08x st=%08x ispif=%08x/%08x\n",
	    cam_rd(csid0, 0x98u), cam_rd(csid0, 0x9Cu), cam_rd(csid0, 0xA0u),
	    cam_rd(csid0, 0x6Cu), cam_rd(ispif, CAM_ISPIF_VFE0_STAT0),
	    cam_rd(ispif, CAM_ISPIF_VFE0_RDISTAT0));
	printf("SWEET CAM: F6d: irq0 %08x irq1 %08x bus %08x viol %08x p0 %u/%u p1 %u/%u (want %u)\n",
	    s0, s1, cam_rd(vfe, 0xC94u), cam_rd(vfe, 0x7Cu),
	    no0, ns0, no1, ns1, fsz / 4u);

	/* Stop stream + ISPIF + VFE0 BEFORE dumping p0 so next frame cannot tear it! */
	(void)cam_i2c_wr16(0x10u, 0x0100u, 0x0000u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xFFFFFCFFu);
	v = cam_rd(vfe, 0xCECu);
	cam_wr(vfe, 0xCECu, v & ~0x2u);
	cam_wr(phy1, 0x814u, 0x0u);
	cam_wr(phy1, 0x818u, 0x0u);
	cam_wait(20);
	flush_dcache64((addr64_t)va, (unsigned)buf_sz, 0);

	if (is_3m && no0 >= 800000u) {
		/* VFE0 WM0 pads 2000*5/4 = 2500 -> 2504 B/line (8-byte aligned, p0=939008)! */
		static const char hex[] = "0123456789abcdef";
		char line[161];
		unsigned oy, ox, seg, pos, chunk = 0u, bpl = 2504u;
		printf("SWEET CAM: CAMIMG_BEGIN gm1_3m 320 240\n");
		for (oy = 0u; oy < 240u; oy++) {
			unsigned sy = (oy >> 1) * 12u + (oy & 1u);
			for (seg = 0u; seg < 4u; seg++) {
				pos = 0u;
				for (ox = seg * 80u; ox < (seg + 1u) * 80u; ox++) {
					unsigned sx = (ox >> 1) * 12u + (ox & 1u);
					unsigned off = sy * bpl + (sx >> 2) * 5u + (sx & 3u);
					uint8_t b = *(volatile uint8_t *)(va + off);
					line[pos++] = hex[b >> 4];
					line[pos++] = hex[b & 0xFu];
				}
				line[pos] = '\0';
				printf("SWEET CAM: CAMIMG gm1_3m %03u %s\n", chunk++, line);
				if ((chunk & 7u) == 0u) { cam_wait(20); }
			}
		}
		cam_wait(60);
		printf("SWEET CAM: CAMIMG_END gm1_3m %u\n", chunk);
	} else if (!is_3m && no0 >= 3000000u) {
		unsigned base, n, r;
		static const unsigned win[4] = { 2580u, 5220u, 7980u, 12960u };
		for (r = 0u; r < 4u; r++) {
			for (base = win[r]; base < win[r] + 150u; base += 25u) {
				printf("SWEET CAM: F6d: %5u:", base);
				for (n = 0u; n < 25u; n++) {
					printf(" %02x", *(volatile uint8_t *)(va + base + n));
				}
				printf("\n");
			}
		}
	}
out_clk:
	cam_branch_off(0x3744u);
	cam_branch_off(0x3054u);
	cam_branch_off(0x3730u);
	cam_branch_off(0x30D4u);
	cam_branch_off(0x30E4u);
	cam_branch_off(0x30B4u);
	cam_branch_off(0x30BCu);
	/* Keep BIMC SMMU AHB/AXI clocks (0xe004/0xe008) on between captures so
	 * subsequent sensor switches keep the SMMU CB1 translation intact. */
	cam_branch_off(0x5024u);
	cam_branch_off(0x3c3cu);
	cam_branch_off(0x36bcu);
	cam_branch_off(0x36b8u);
	cam_branch_off(0x3704u);
	cam_branch_off(0x3720u);
	cam_branch_off(0x36a8u);
	cam_branch_off(0x3668u);
	/* Keep VFE0 GDSCR powered on between /dev/lvcam captures. */
	cam_ahb_power_down();
	cam_domain_power_down();
out_i2c:
	cam_i2c_give();
out_rails:
	cam_tlmm_drive(52u, 0);
	cam_tlmm_drive(50u, 0);
	cam_f6_mclk_set(0x33F0u, 0x3414u, 35u, 0);
	if (saved_c3) {
		cam_pad_restore(CAM_PM660L_SID, 0xC3u, &pad_c3);
	}
	cam_wr(tlmm_g62, 4u, 0u);
	cam_wr(tlmm_g62, 0u, CAM_TLMM_OE);
	cam_cci_sda = orig_sda;
	cam_cci_scl = orig_scl;
	printf("SWEET CAM: F6d done\n");
}

static int
lvcam_dev_capture_s5kgm1(const struct lvcam_capture_req *req)
{
	const unsigned w = 1280u, h = 720u, stride = 1600u;
	const unsigned fsz = w * h * 10u / 8u; /* 1152000 B */
	const unsigned slot = 2097152u;        /* 2 MiB (fits in LVCAM_SLOT_MAX) */
	struct cam_pad pad_c3;
	int saved_c3 = 0, err = 0;
	unsigned orig_sda = cam_cci_sda, orig_scl = cam_cci_scl;
	uint8_t id0 = 0, id1 = 0;
	uint16_t exp, again;
	uint32_t v, i, s0 = 0, s1 = 0, bus_err = 0, ecc = 0, crc = 0;
	unsigned luma;
	vm_offset_t tlmm_g62, phy1, csid0, ispif;

	g_lvcam_busy = 1;
	if (mmcc == 0) { mmcc = ml_io_map(CAM_MMCC_PA, CAM_MMCC_SIZE); }
	if (tlmm == 0) { tlmm = ml_io_map(CAM_TLMM_SOUTH_PA, CAM_TLMM_SOUTH_SIZE); }
	if (g_tlmm_g62 == 0) { g_tlmm_g62 = ml_io_map(0x0393e000ull, 0x1000u); }
	tlmm_g62 = g_tlmm_g62;
	if (mmcc == 0 || tlmm == 0 || tlmm_g62 == 0) {
		g_lvcam_busy = 0;
		return ENXIO;
	}
	err = lvcam_ensure_buf();
	if (err != 0) {
		g_lvcam_busy = 0;
		return err;
	}

	cam_cci_sda = 38u;
	cam_cci_scl = 39u;
	cam_tlmm_drive(52u, 0);
	cam_tlmm_drive(50u, 0);
	cam_wr(tlmm_g62, 4u, CAM_TLMM_OUT_HIGH);
	cam_wr(tlmm_g62, 0u, CAM_TLMM_OE);
	cam_wait(5);
	saved_c3 = (cam_pad_save(CAM_PM660L_SID, 0xC3u, &pad_c3) == 0);
	if (saved_c3) {
		cam_dvdd = pad_c3;
		(void)cam_pad_drive(CAM_PM660L_SID, 0xC3u, 1);
	}
	cam_wait(5);
	cam_f6_mclk_set(0x33F0u, 0x3414u, 35u, 1);
	cam_wait(5);
	cam_tlmm_drive(50u, 1);
	cam_wait(5);
	cam_tlmm_drive(52u, 1);
	cam_wait(20);

	if (cam_i2c_take() != 0) {
		err = EIO;
		goto out_rails;
	}
	if (cam_i2c_rd8(0x10u, 0x0000u, &id0) != 0 ||
	    cam_i2c_rd8(0x10u, 0x0001u, &id1) != 0 ||
	    id0 != 0x08u || id1 != 0xD1u) {
		err = ENODEV;
		goto out_i2c;
	}
	cam_s5kgm1_write_table(cam_s5kgm1_init,
	    (unsigned)(sizeof(cam_s5kgm1_init) / sizeof(cam_s5kgm1_init[0])));
	cam_s5kgm1_write_table(cam_s5kgm1_res_1280x720,
	    (unsigned)(sizeof(cam_s5kgm1_res_1280x720) /
	    sizeof(cam_s5kgm1_res_1280x720[0])));
	(void)cam_i2c_wr16(0x10u, 0x0100u, 0x0000u);
	(void)cam_i2c_wr16(0x10u, 0x0114u, 0x0300u); /* 4-lane */
	/* Verified spotless 1109 recipe: 4x llp, 2x fll, bus=0. */
	exp = (req->exp != 0u) ? (uint16_t)req->exp : 0x0640u;
	again = (req->again != 0u) ? (uint16_t)req->again : 0x0180u;
	(void)cam_i2c_wr16(0x10u, 0x0342u, 0x2740u);
	(void)cam_i2c_wr16(0x10u, 0x0340u, (exp >= 0x0640u) ? (uint16_t)(exp + 0x20u) : 0x0660u);
	(void)cam_i2c_wr16(0x10u, 0x0202u, exp);
	(void)cam_i2c_wr16(0x10u, 0x0204u, again);

	if (cam_domain_power_up() != 0) {
		err = EIO;
		goto out_i2c;
	}
	cam_ahb_power_up();
	v = cam_rd(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR);
	if ((v & CAM_GDSC_SW_COLLAPSE) != 0 || (v & CAM_GDSC_PWR_ON) == 0) {
		cam_wr(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR, v & ~CAM_GDSC_SW_COLLAPSE);
		(void)cam_poll(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR,
		    CAM_GDSC_PWR_ON, CAM_GDSC_PWR_ON, 20);
	}
	cam_vfe_clk_576();
	cam_rcg_on(CAM_MMCC_VFE0_CLK_SRC, CAM_CFG_VFE0_576MHZ);
	cam_rcg_on(CAM_MMCC_CSI0_CLK_SRC, CAM_CFG_CSI0_200MHZ);
	cam_rcg_on(CAM_MMCC_CSIPHY_SRC, CAM_CFG_CSI0_200MHZ);
	cam_rcg_on(0x3030u, CAM_CFG_CSI0_200MHZ);
	(void)cam_branch_on(0x3668u);
	(void)cam_branch_on(0x36a8u);
	(void)cam_branch_on(0x3720u);
	(void)cam_branch_on(0x3704u);
	(void)cam_branch_on(0x30BCu);
	(void)cam_branch_on(0x30B4u);
	(void)cam_branch_on(0x30E4u);
	(void)cam_branch_on(0x30D4u);
	(void)cam_branch_on(0x3730u);
	(void)cam_branch_on(0x3054u);
	(void)cam_branch_on(0x3744u);
	(void)cam_branch_on(0x36b8u);
	(void)cam_branch_on(0x36bcu);
	(void)cam_branch_on(0x3c3cu);
	(void)cam_branch_on(0x5024u);
	(void)cam_branch_on(0xe004u);
	(void)cam_branch_on(0xe008u);

	if (camss == 0) { camss = ml_io_map(CAM_CAMSS_PA, CAM_CAMSS_SIZE); }
	if (vfe == 0) { vfe = ml_io_map(CAM_VFE0_PA, CAM_VFE0_SIZE); }
	if (vbif == 0) { vbif = ml_io_map(CAM_VFE_VBIF_PA, CAM_VFE_VBIF_SIZE); }
	if (smmu_mmss == 0) { smmu_mmss = ml_io_map(CAM_SMMU_PA, CAM_SMMU_SIZE); }
	if (csiphy == 0) { csiphy = ml_io_map(CAM_CSIPHY_PA, CAM_CSIPHY_SIZE); }
	if (camss == 0 || vfe == 0 || vbif == 0 || smmu_mmss == 0 || csiphy == 0) {
		err = ENXIO;
		goto out_clk;
	}
	if (cam_smmu_cb == 0) {
		cam_smmu_vfe_translate();
	}
	for (i = 0; i < 2u * slot; i += 4u) {
		*(volatile uint32_t *)(g_lvcam_va + i) = 0xA5A5A5A5u;
	}
	flush_dcache64((addr64_t)g_lvcam_va, (unsigned)(2u * slot), 0);

	phy1 = csiphy + 0x1000u;
	csid0 = camss + 0x30000u;
	ispif = camss + CAM_ISPIF_OFF;

	cam_wr(camss, 0x124u, 0u);
	cam_csiphy0_start_4lane(phy1, 0x14u);
	cam_wr(csid0, 0x10u, 0x7FFFu);
	for (i = 0; i < 200u; i++) {
		if (cam_rd(csid0, 0x6Cu) & (1u << 11)) { break; }
		cam_wait(1);
	}
	cam_wr(csid0, 0x64u, cam_rd(csid0, 0x6Cu));
	cam_wr(csid0, 0x04u, 0x00032103u);
	cam_wr(csid0, 0x08u, 0x0002000Fu); /* phy_sel = 1 (<< 17) */
	cam_wr(csid0, 0x14u, 0x2Bu);
	cam_wr(csid0, 0x24u, 0x23u);

	v = cam_rd(camss, 0x28u);
	cam_wr(camss, 0x28u, v & ~0xFu); /* rdi_clk_mux -> CSID0 BEFORE ISPIF reset! */
	cam_wr(ispif, CAM_ISPIF_RST_CMD, CAM_ISPIF_RST_MASK);
	for (i = 0; i < 200u; i++) {
		if (cam_rd(ispif, CAM_ISPIF_VFE0_STAT0) & (1u << 27)) { break; }
		cam_wait(1);
	}
	cam_wr(ispif, CAM_ISPIF_VFE0_CTRL0, 1u << 6);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK0, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK1, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK2, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CLR0, 0xFFFFFFFFu);
	cam_wr(ispif, CAM_ISPIF_VFE0_CLR0 + 4u, 0xFFFFFFFFu);
	cam_wr(ispif, CAM_ISPIF_VFE0_CLR0 + 8u, 0xFFFFFFFFu);
	cam_wr(ispif, CAM_ISPIF_VFE0_INSEL, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xAAAAAAAAu);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD1, 0xAAAAAAAAu);
	cam_wr(ispif, CAM_ISPIF_VFE0_RDICID0, 1u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK0, 0x0A493249u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK1, 0x02493249u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK2, 0x00001249u);
	cam_wr(ispif, CAM_ISPIF_IRQ_GCLR, 0x1u);

	cam_wr(vfe, 0x18u, 0x3F7u);
	cam_wait(10);
	cam_wr(vfe, 0x64u, 0xFFFFFFFFu);
	cam_wr(vfe, 0x68u, 0xFFFFFFFFu);
	cam_wr(vfe, 0x58u, 1u);
	cam_wr(vfe, 0x84u, 0x101u);
	cam_wr(vfe, 0x400u, 0x0u);
	cam_wr(vbif, 0x124u, 0x3u);
	cam_wr(vbif, 0xacu, 0x40u);
	cam_wr(vbif, 0xd0u, 0x1010u);
	for (i = 0; i < 8u; i++) { cam_wr(vfe, 0x404u + 4u * i, cam_vfe_qos[i]); }
	for (i = 0; i < 17u; i++) { cam_wr(vfe, 0x424u + 4u * i, cam_vfe_ds[i]); }
	cam_wr(vfe, 0x3Cu, 0x1u);
	cam_wr(vfe, 0xA0u + 0x04u, (uint32_t)g_lvcam_pa);
	cam_wr(vfe, 0xA0u + 0x08u, (uint32_t)(g_lvcam_pa + slot));
	cam_wr(vfe, 0xA0u + 0x0Cu, (uint32_t)(g_lvcam_pa + slot));
	cam_wr(vfe, 0xA0u + 0x10u, (uint32_t)(g_lvcam_pa + 2u * slot));
	cam_wr(vfe, 0xA0u + 0x14u, 0x2u);
	cam_wr(vfe, 0xA0u + 0x1Cu, 0x0u);
	cam_wr(vfe, 0xA0u + 0x20u, 0x2u);
	cam_wr(vfe, 0xA0u + 0x24u, 0x1u);
	cam_wr(vfe, 0xA0u + 0x28u, 0xFFFFFFFFu);
	cam_wr(vfe, 0xA0u + 0x18u, 0x6DFu);
	for (i = 1u; i < 7u; i++) { cam_wr(vfe, 0xA0u + 0x2Cu * i + 0x18u, 0x0u); }
	cam_wr(vfe, 0x90u, 0xC00u);
	cam_wr(vfe, 0x46Cu, 0x7u);
	cam_wr(vfe, 0x5Cu, 0x80000120u);
	cam_wr(vfe, 0x60u, 0x20000380u);
	cam_wr(vfe, 0x58u, 1u);
	v = cam_rd(vfe, 0xCECu);
	cam_wr(vfe, 0xCECu, v | 0x2u);
	cam_wr(vfe, 0x80u, 0x1u);
	cam_wr(vfe, 0x4ACu, 0x2u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xFFFFFDFFu);

	(void)cam_i2c_wr16(0x10u, 0x0100u, 0x0100u);
	for (i = 0; i < 300u; i++) {
		s0 = cam_rd(vfe, 0x6Cu);
		s1 = cam_rd(vfe, 0x70u);
		if ((s0 & 0x100u) != 0u) { break; }
		cam_wait(1);
	}
	cam_wait(30);
	s0 = cam_rd(vfe, 0x6Cu);
	s1 = cam_rd(vfe, 0x70u);
	bus_err = cam_rd(vfe, 0xC94u);
	ecc = cam_rd(csid0, 0x9Cu);
	crc = cam_rd(csid0, 0xA0u);
	{
		uint32_t ctot = cam_rd(csid0, 0x98u), cst = cam_rd(csid0, 0x6Cu);
		uint32_t is0 = cam_rd(ispif, CAM_ISPIF_VFE0_STAT0);
		uint32_t ir0 = cam_rd(ispif, CAM_ISPIF_VFE0_RDISTAT0);
		uint32_t no0 = 0, ns0 = 0;
		vm_offset_t cb = smmu_mmss + CAM_SMMU_CB_BASE + CAM_SMMU_CB_STRIDE * cam_smmu_cb;
		for (i = 0u; i < slot; i += 4u) {
			if (*(volatile uint32_t *)(g_lvcam_va + i) == 0xA5A5A5A5u) { ns0++; } else { no0++; }
		}
		printf("SWEET CAM: /dev/lvcam S5KGM1 csid0 tot=%08x st=%08x ispif=%08x/%08x p0=%u/%u cb=%u sctlr=%08x fsr=%08x\n",
		    ctot, cst, is0, ir0, no0, ns0, cam_smmu_cb,
		    cam_rd(cb, CAM_SMMU_CB_SCTLR), cam_rd(cb, CAM_SMMU_CB_FSR));
	}

	(void)cam_i2c_wr16(0x10u, 0x0100u, 0x0000u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xFFFFFCFFu);
	v = cam_rd(vfe, 0xCECu);
	cam_wr(vfe, 0xCECu, v & ~0x2u);
	cam_wr(phy1, 0x814u, 0x0u);
	cam_wr(phy1, 0x818u, 0x0u);
	cam_wait(20);
	flush_dcache64((addr64_t)g_lvcam_va, (unsigned)(2u * slot), 0);
	luma = lvcam_sample_luma(g_lvcam_va, w, h, stride);

	g_lvcam_info.width = w;
	g_lvcam_info.height = h;
	g_lvcam_info.stride = stride;
	g_lvcam_info.frame_bytes = fsz;
	g_lvcam_info.format = LVCAM_FMT_RAW10_GRBG;
	g_lvcam_info.mode = req->mode;
	g_lvcam_info.flags = LVCAM_FLAG_HAS_FRAME |
	    ((s1 & 0x200u) ? LVCAM_FLAG_OVERFLOW : 0u);
	g_lvcam_info.seq++;
	g_lvcam_info.csid_ecc = ecc;
	g_lvcam_info.csid_crc = crc;
	g_lvcam_info.vfe_bus = bus_err;
	g_lvcam_info.again = again;
	g_lvcam_info.exp = exp;
	g_lvcam_info.luma = luma;

	printf("SWEET CAM: /dev/lvcam cap #%u S5KGM1 mode=%u %ux%u fsz=%u luma=%u "
	    "ecc=%08x crc=%08x irq0=%08x irq1=%08x bus=%08x\n",
	    g_lvcam_info.seq, req->mode, w, h, fsz, luma, ecc, crc, s0, s1, bus_err);
out_clk:
	cam_branch_off(0x3744u);
	cam_branch_off(0x3054u);
	cam_branch_off(0x3730u);
	cam_branch_off(0x30D4u);
	cam_branch_off(0x30E4u);
	cam_branch_off(0x30B4u);
	cam_branch_off(0x30BCu);
	/* Keep BIMC SMMU AHB/AXI clocks (0xe004/0xe008) on between captures so
	 * subsequent sensor switches keep the SMMU CB1 translation intact. */
	cam_branch_off(0x5024u);
	cam_branch_off(0x3c3cu);
	cam_branch_off(0x36bcu);
	cam_branch_off(0x36b8u);
	cam_branch_off(0x3704u);
	cam_branch_off(0x3720u);
	cam_branch_off(0x36a8u);
	cam_branch_off(0x3668u);
	/* Keep VFE0 GDSCR powered on between /dev/lvcam captures. */
	cam_ahb_power_down();
	cam_domain_power_down();
out_i2c:
	cam_i2c_give();
out_rails:
	cam_tlmm_drive(52u, 0);
	cam_tlmm_drive(50u, 0);
	cam_f6_mclk_set(0x33F0u, 0x3414u, 35u, 0);
	if (saved_c3) {
		cam_pad_restore(CAM_PM660L_SID, 0xC3u, &pad_c3);
	}
	cam_wr(tlmm_g62, 4u, 0u);
	cam_wr(tlmm_g62, 0u, CAM_TLMM_OE);
	cam_cci_sda = orig_sda;
	cam_cci_scl = orig_scl;
	g_lvcam_busy = 0;
	return err;
}

static int
lvcam_dev_capture_ov13855(const struct lvcam_capture_req *req)
{
	const unsigned w = 2112u, h = 1568u, stride = 2640u;
	const unsigned fsz = w * h * 10u / 8u; /* 4139520 B */
	const unsigned slot = LVCAM_SLOT_MAX;  /* 6.25 MiB */
	struct cam_pad pad_c2;
	int saved_c2 = 0, err = 0;
	unsigned orig_sda = cam_cci_sda, orig_scl = cam_cci_scl;
	uint8_t id0 = 0, id1 = 0, id2 = 0;
	uint16_t exp, again;
	uint32_t v, i, s0 = 0, s1 = 0, bus_err = 0, ecc = 0, crc = 0;
	unsigned luma;
	vm_offset_t phy2, csid2, ispif;

	g_lvcam_busy = 1;
	if (mmcc == 0) { mmcc = ml_io_map(CAM_MMCC_PA, CAM_MMCC_SIZE); }
	if (tlmm == 0) { tlmm = ml_io_map(CAM_TLMM_SOUTH_PA, CAM_TLMM_SOUTH_SIZE); }
	if (mmcc == 0 || tlmm == 0) {
		g_lvcam_busy = 0;
		return ENXIO;
	}
	err = lvcam_ensure_buf();
	if (err != 0) {
		g_lvcam_busy = 0;
		return err;
	}

	cam_cci_sda = 38u;
	cam_cci_scl = 39u;
	cam_tlmm_drive(47u, 0);
	cam_tlmm_drive(45u, 0);
	cam_tlmm_drive(46u, 1);
	cam_wait(5);
	saved_c2 = (cam_pad_save(CAM_PM660L_SID, 0xC2u, &pad_c2) == 0);
	if (saved_c2) {
		cam_dvdd = pad_c2;
		(void)cam_pad_drive(CAM_PM660L_SID, 0xC2u, 1);
	}
	cam_wait(5);
	cam_f6_mclk_set(0x3390u, 0x33B4u, 33u, 1);
	cam_wait(5);
	cam_tlmm_drive(45u, 1);
	cam_wait(5);
	cam_tlmm_drive(47u, 1);
	cam_wait(20);

	if (cam_i2c_take() != 0) {
		err = EIO;
		goto out_rails;
	}
	if (cam_i2c_rd8(0x36u, 0x300Au, &id0) != 0 ||
	    cam_i2c_rd8(0x36u, 0x300Bu, &id1) != 0 ||
	    cam_i2c_rd8(0x36u, 0x300Cu, &id2) != 0 ||
	    id1 != 0xD8u || id2 != 0x55u) {
		err = ENODEV;
		goto out_i2c;
	}
	cam_ov13855_write_table(cam_ov13855_init,
	    (unsigned)(sizeof(cam_ov13855_init) / sizeof(cam_ov13855_init[0])));
	cam_ov13855_write_table(cam_ov13855_res1_2112x1568,
	    (unsigned)(sizeof(cam_ov13855_res1_2112x1568) /
	    sizeof(cam_ov13855_res1_2112x1568[0])));
	(void)cam_i2c_wr8(0x36u, 0x0100u, 0x00u);
	/* Verified spotless 1106 recipe: HTS=0x1650 (~6 fps), bus=0. */
	exp = (req->exp != 0u) ? (uint16_t)req->exp : 0x00C0u;
	again = (req->again != 0u) ? (uint16_t)req->again : 0x0004u;
	(void)cam_i2c_wr8(0x36u, 0x380Cu, 0x16u);
	(void)cam_i2c_wr8(0x36u, 0x380Du, 0x50u);
	(void)cam_i2c_wr8(0x36u, 0x3501u, (uint8_t)(exp & 0xFFu));
	(void)cam_i2c_wr8(0x36u, 0x3508u, (uint8_t)(again & 0xFFu));
	(void)cam_i2c_wr8(0x36u, 0x3509u, 0x00u);

	if (cam_domain_power_up() != 0) {
		err = EIO;
		goto out_i2c;
	}
	cam_ahb_power_up();
	v = cam_rd(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR);
	if ((v & CAM_GDSC_SW_COLLAPSE) != 0 || (v & CAM_GDSC_PWR_ON) == 0) {
		cam_wr(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR, v & ~CAM_GDSC_SW_COLLAPSE);
		(void)cam_poll(mmcc, CAM_MMCC_CAMSS_VFE0_GDSCR,
		    CAM_GDSC_PWR_ON, CAM_GDSC_PWR_ON, 20);
	}
	cam_vfe_clk_576();
	cam_rcg_on(CAM_MMCC_VFE0_CLK_SRC, CAM_CFG_VFE0_576MHZ);
	cam_rcg_on(CAM_MMCC_CSI0_CLK_SRC, CAM_CFG_CSI0_200MHZ);
	cam_rcg_on(0x3160u, CAM_CFG_CSI0_200MHZ);
	cam_rcg_on(CAM_MMCC_CSIPHY_SRC, CAM_CFG_CSI0_200MHZ);
	cam_rcg_on(0x3060u, CAM_CFG_CSI0_200MHZ);
	(void)cam_branch_on(0x3668u);
	(void)cam_branch_on(0x36a8u);
	(void)cam_branch_on(0x3720u);
	(void)cam_branch_on(0x3704u);
	/* 1149: also keep CSI0/RDI clocks on so ISPIF accepts VFE0 routing writes
	 * when switching from S5KGM1 to OV13855. */
	(void)cam_branch_on(0x30BCu);
	(void)cam_branch_on(0x30B4u);
	(void)cam_branch_on(0x30E4u);
	(void)cam_branch_on(0x30D4u);
	(void)cam_branch_on(0x3188u);
	(void)cam_branch_on(0x3184u);
	(void)cam_branch_on(0x31b4u);
	(void)cam_branch_on(0x31a4u);
	(void)cam_branch_on(0x3738u);
	(void)cam_branch_on(0x3084u);
	(void)cam_branch_on(0x3748u);
	(void)cam_branch_on(0x36b8u);
	(void)cam_branch_on(0x36bcu);
	(void)cam_branch_on(0x3c3cu);
	(void)cam_branch_on(0x5024u);
	(void)cam_branch_on(0xe004u);
	(void)cam_branch_on(0xe008u);

	if (camss == 0) { camss = ml_io_map(CAM_CAMSS_PA, CAM_CAMSS_SIZE); }
	if (vfe == 0) { vfe = ml_io_map(CAM_VFE0_PA, CAM_VFE0_SIZE); }
	if (vbif == 0) { vbif = ml_io_map(CAM_VFE_VBIF_PA, CAM_VFE_VBIF_SIZE); }
	if (smmu_mmss == 0) { smmu_mmss = ml_io_map(CAM_SMMU_PA, CAM_SMMU_SIZE); }
	if (csiphy == 0) { csiphy = ml_io_map(CAM_CSIPHY_PA, CAM_CSIPHY_SIZE); }
	if (camss == 0 || vfe == 0 || vbif == 0 || smmu_mmss == 0 || csiphy == 0) {
		err = ENXIO;
		goto out_clk;
	}
	if (cam_smmu_cb == 0) {
		cam_smmu_vfe_translate();
	}
	for (i = 0; i < 2u * slot; i += 4u) {
		*(volatile uint32_t *)(g_lvcam_va + i) = 0xA5A5A5A5u;
	}
	flush_dcache64((addr64_t)g_lvcam_va, (unsigned)(2u * slot), 0);

	phy2 = csiphy + 0x2000u;
	csid2 = camss + 0x30800u;
	ispif = camss + CAM_ISPIF_OFF;

	cam_wr(camss, 0x128u, 2u);
	cam_csiphy0_start_4lane(phy2, 0x14u);
	cam_wr(csid2, 0x10u, 0x7FFFu);
	for (i = 0; i < 200u; i++) {
		if (cam_rd(csid2, 0x6Cu) & (1u << 11)) { break; }
		cam_wait(1);
	}
	cam_wr(csid2, 0x64u, cam_rd(csid2, 0x6Cu));
	cam_wr(csid2, 0x04u, 0x00032103u);
	cam_wr(csid2, 0x08u, 0x0004000Fu); /* phy_sel = 2 (<< 17) */
	cam_wr(csid2, 0x14u, 0x2Bu);
	cam_wr(csid2, 0x24u, 0x23u);

	v = cam_rd(camss, 0x28u);
	cam_wr(camss, 0x28u, (v & ~0xFu) | 2u); /* rdi_clk_mux -> CSID2 BEFORE ISPIF reset! */
	cam_wr(ispif, CAM_ISPIF_RST_CMD, CAM_ISPIF_RST_MASK);
	for (i = 0; i < 200u; i++) {
		if (cam_rd(ispif, CAM_ISPIF_VFE0_STAT0) & (1u << 27)) { break; }
		cam_wait(1);
	}
	cam_wr(ispif, CAM_ISPIF_VFE0_CTRL0, 1u << 6);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK0, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK1, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK2, 0u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CLR0, 0xFFFFFFFFu);
	cam_wr(ispif, CAM_ISPIF_VFE0_CLR0 + 4u, 0xFFFFFFFFu);
	cam_wr(ispif, CAM_ISPIF_VFE0_CLR0 + 8u, 0xFFFFFFFFu);
	cam_wr(ispif, CAM_ISPIF_VFE0_INSEL, (2u << 4));
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xAAAAAAAAu);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD1, 0xAAAAAAAAu);
	cam_wr(ispif, CAM_ISPIF_VFE0_RDICID0, 1u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK0, 0x0A493249u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK1, 0x02493249u);
	cam_wr(ispif, CAM_ISPIF_VFE0_MASK2, 0x00001249u);
	cam_wr(ispif, CAM_ISPIF_IRQ_GCLR, 0x1u);

	cam_wr(vfe, 0x18u, 0x3F7u);
	cam_wait(10);
	cam_wr(vfe, 0x64u, 0xFFFFFFFFu);
	cam_wr(vfe, 0x68u, 0xFFFFFFFFu);
	cam_wr(vfe, 0x58u, 1u);
	cam_wr(vfe, 0x84u, 0x101u);
	cam_wr(vfe, 0x400u, 0x0u);
	cam_wr(vbif, 0x124u, 0x3u);
	cam_wr(vbif, 0xacu, 0x40u);
	cam_wr(vbif, 0xd0u, 0x1010u);
	for (i = 0; i < 8u; i++) { cam_wr(vfe, 0x404u + 4u * i, cam_vfe_qos[i]); }
	for (i = 0; i < 17u; i++) { cam_wr(vfe, 0x424u + 4u * i, cam_vfe_ds[i]); }
	cam_wr(vfe, 0x3Cu, 0x1u);
	cam_wr(vfe, 0xA0u + 0x04u, (uint32_t)g_lvcam_pa);
	cam_wr(vfe, 0xA0u + 0x08u, (uint32_t)(g_lvcam_pa + slot));
	cam_wr(vfe, 0xA0u + 0x0Cu, (uint32_t)(g_lvcam_pa + slot));
	cam_wr(vfe, 0xA0u + 0x10u, (uint32_t)(g_lvcam_pa + 2u * slot));
	cam_wr(vfe, 0xA0u + 0x14u, 0x2u);
	cam_wr(vfe, 0xA0u + 0x1Cu, 0x0u);
	cam_wr(vfe, 0xA0u + 0x20u, 0x2u);
	cam_wr(vfe, 0xA0u + 0x24u, 0x1u);
	cam_wr(vfe, 0xA0u + 0x28u, 0xFFFFFFFFu);
	cam_wr(vfe, 0xA0u + 0x18u, 0x6DFu);
	for (i = 1u; i < 7u; i++) { cam_wr(vfe, 0xA0u + 0x2Cu * i + 0x18u, 0x0u); }
	cam_wr(vfe, 0x90u, 0xC00u);
	cam_wr(vfe, 0x46Cu, 0x7u);
	cam_wr(vfe, 0x5Cu, 0x80000120u);
	cam_wr(vfe, 0x60u, 0x20000380u);
	cam_wr(vfe, 0x58u, 1u);
	v = cam_rd(vfe, 0xCECu);
	cam_wr(vfe, 0xCECu, v | 0x2u);
	cam_wr(vfe, 0x80u, 0x1u);
	cam_wr(vfe, 0x4ACu, 0x2u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xFFFFFDFFu);

	(void)cam_i2c_wr8(0x36u, 0x0100u, 0x01u);
	/* Re-lock CSIPHY2/CSID2 after sensor exits standby (matches verified 1106). */
	cam_wr(camss, 0x128u, 2u);
	cam_csiphy0_start_4lane(phy2, 0x14u);
	cam_wr(csid2, 0x10u, 0x7FFFu);
	for (i = 0; i < 100u; i++) {
		if (cam_rd(csid2, 0x6Cu) & (1u << 11)) { break; }
		cam_wait(1);
	}
	cam_wr(csid2, 0x64u, cam_rd(csid2, 0x6Cu));
	cam_wr(csid2, 0x04u, 0x00032103u);
	cam_wr(csid2, 0x08u, 0x0004000Fu);
	cam_wr(csid2, 0x14u, 0x2Bu);
	cam_wr(csid2, 0x24u, 0x23u);
	cam_wr(vfe, 0x64u, 0xFFFFFFFFu);
	cam_wr(vfe, 0x68u, 0xFFFFFFFFu);
	/* Re-write ISPIF VFE0 routing after CSID2 relock: 1126 showed INSEL=0 and
	 * RDICID0=0 even after the earlier setup. */
	cam_wr(ispif, CAM_ISPIF_VFE0_CTRL0, 1u << 6);
	cam_wr(ispif, CAM_ISPIF_VFE0_INSEL, (2u << 4));
	cam_wr(ispif, CAM_ISPIF_VFE0_RDICID0, 1u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xFFFFFDFFu);
	printf("SWEET CAM: /dev/lvcam OV13855 post-wr insel=%08x rdicid0=%08x ctrl0=%08x "
	    "ver=%08x c36a8=%08x c30b4=%08x c31a4=%08x c3738=%08x\n",
	    cam_rd(ispif, CAM_ISPIF_VFE0_INSEL),
	    cam_rd(ispif, CAM_ISPIF_VFE0_RDICID0),
	    cam_rd(ispif, CAM_ISPIF_VFE0_CTRL0),
	    cam_rd(ispif, 0x0000u),
	    cam_rd(mmcc, 0x36a8u),
	    cam_rd(mmcc, 0x30b4u),
	    cam_rd(mmcc, 0x31a4u),
	    cam_rd(mmcc, 0x3738u));
	cam_wr(vfe, 0x58u, 1u);
	for (i = 0; i < 800u; i++) {
		s0 = cam_rd(vfe, 0x6Cu);
		s1 = cam_rd(vfe, 0x70u);
		if ((s0 & 0x100u) != 0u) { break; }
		cam_wait(1);
	}
	cam_wait(20);
	s0 = cam_rd(vfe, 0x6Cu);
	s1 = cam_rd(vfe, 0x70u);
	bus_err = cam_rd(vfe, 0xC94u);
	ecc = cam_rd(csid2, 0x9Cu);
	crc = cam_rd(csid2, 0xA0u);
	{
		uint32_t ctot = cam_rd(csid2, 0x98u), cst = cam_rd(csid2, 0x6Cu);
		uint32_t is0 = cam_rd(ispif, CAM_ISPIF_VFE0_STAT0);
		uint32_t ir0 = cam_rd(ispif, CAM_ISPIF_VFE0_RDISTAT0);
		uint32_t no0 = 0, ns0 = 0;
		for (i = 0u; i < slot; i += 4u) {
			if (*(volatile uint32_t *)(g_lvcam_va + i) == 0xA5A5A5A5u) { ns0++; } else { no0++; }
		}
		printf("SWEET CAM: /dev/lvcam OV13855 csid2 tot=%08x st=%08x ispif=%08x/%08x p0=%u/%u cb=%u\n",
		    ctot, cst, is0, ir0, no0, ns0, cam_smmu_cb);
		printf("SWEET CAM: /dev/lvcam OV13855 mux28=%08x insel=%08x rdicid0=%08x cmd0=%08x cec=%08x r80=%08x\n",
		    cam_rd(camss, 0x28u), cam_rd(ispif, CAM_ISPIF_VFE0_INSEL),
		    cam_rd(ispif, CAM_ISPIF_VFE0_RDICID0), cam_rd(ispif, CAM_ISPIF_VFE0_CMD0),
		    cam_rd(vfe, 0xCECu), cam_rd(vfe, 0x80u));
	}

	(void)cam_i2c_wr8(0x36u, 0x0100u, 0x00u);
	cam_wr(ispif, CAM_ISPIF_VFE0_CMD0, 0xFFFFFCFFu);
	v = cam_rd(vfe, 0xCECu);
	cam_wr(vfe, 0xCECu, v & ~0x2u);
	cam_wr(phy2, 0x814u, 0x0u);
	cam_wr(phy2, 0x818u, 0x0u);
	cam_wait(20);
	flush_dcache64((addr64_t)g_lvcam_va, (unsigned)(2u * slot), 0);
	luma = lvcam_sample_luma(g_lvcam_va, w, h, stride);

	g_lvcam_info.width = w;
	g_lvcam_info.height = h;
	g_lvcam_info.stride = stride;
	g_lvcam_info.frame_bytes = fsz;
	g_lvcam_info.format = LVCAM_FMT_RAW10_BGGR;
	g_lvcam_info.mode = req->mode;
	g_lvcam_info.flags = LVCAM_FLAG_HAS_FRAME |
	    ((s1 & 0x200u) ? LVCAM_FLAG_OVERFLOW : 0u);
	g_lvcam_info.seq++;
	g_lvcam_info.csid_ecc = ecc;
	g_lvcam_info.csid_crc = crc;
	g_lvcam_info.vfe_bus = bus_err;
	g_lvcam_info.again = again;
	g_lvcam_info.exp = exp;
	g_lvcam_info.luma = luma;

	printf("SWEET CAM: /dev/lvcam cap #%u OV13855 mode=%u %ux%u fsz=%u luma=%u "
	    "ecc=%08x crc=%08x irq0=%08x irq1=%08x bus=%08x\n",
	    g_lvcam_info.seq, req->mode, w, h, fsz, luma, ecc, crc, s0, s1, bus_err);
out_clk:
	cam_branch_off(0x3748u);
	cam_branch_off(0x3084u);
	cam_branch_off(0x3738u);
	cam_branch_off(0x31a4u);
	cam_branch_off(0x31b4u);
	cam_branch_off(0x3184u);
	cam_branch_off(0x3188u);
	/* Keep BIMC SMMU AHB/AXI clocks (0xe004/0xe008) on between captures so
	 * subsequent sensor switches keep the SMMU CB1 translation intact. */
	cam_branch_off(0x5024u);
	cam_branch_off(0x3c3cu);
	cam_branch_off(0x36bcu);
	cam_branch_off(0x36b8u);
	cam_branch_off(0x3704u);
	cam_branch_off(0x3720u);
	cam_branch_off(0x36a8u);
	cam_branch_off(0x3668u);
	/* Keep VFE0 GDSCR powered on between /dev/lvcam captures. */
	cam_ahb_power_down();
	cam_domain_power_down();
out_i2c:
	cam_i2c_give();
out_rails:
	cam_tlmm_drive(47u, 0);
	cam_tlmm_drive(45u, 0);
	cam_f6_mclk_set(0x3390u, 0x33B4u, 33u, 0);
	if (saved_c2) {
		cam_pad_restore(CAM_PM660L_SID, 0xC2u, &pad_c2);
	}
	cam_tlmm_drive(46u, 0);
	cam_cci_sda = orig_sda;
	cam_cci_scl = orig_scl;
	g_lvcam_busy = 0;
	return err;
}


/* 1133: PM660L Flash LED v2 (qcom,qpnp-flash-led-v2, SID 3, base 0xD300).
 * Reads identification and control registers, then runs a conservative
 * 3 s torch pulse on led_switch_0 (ch0 + ch1, mask 0x03) with ITARGET=0x04
 * (<= 50 mA at 12.5 mA/step) and cleanly disables afterward. */
#define CAM_PM660L_FLASH_SID    3u
#define CAM_PM660L_FLASH_BASE   0xD300u
#define CAM_PM660L_FLASH_PERIPH 0xD3u

static void
cam_flash_dump_range(const char *tag, uint16_t start, uint16_t end)
{
	uint16_t off;
	char line[128];
	int pos = 0;

	for (off = start; off <= end; off++) {
		uint8_t val = 0;
		int rc = cam_spmi_read(CAM_PM660L_FLASH_SID,
		    (uint16_t)(CAM_PM660L_FLASH_BASE | off), &val);
		if (pos == 0) {
			pos = snprintf(line, sizeof(line),
			    "SWEET CAM: flash %s %02x:", tag, off);
		}
		if (rc == 0) {
			pos += snprintf(line + pos, sizeof(line) - pos,
			    " %02x", val);
		} else {
			pos += snprintf(line + pos, sizeof(line) - pos, " --");
		}
		if (((off - start) & 7u) == 7u || off == end) {
			printf("%s\n", line);
			pos = 0;
		}
	}
}

static void
cam_flash_torch_test(void)
{
	static const uint8_t save_offs[] = {
		0x40u, 0x41u, 0x43u, 0x44u, 0x46u, 0x47u, 0x49u, 0x4au, 0x4cu
	};
	uint8_t saved[9];
	uint8_t type = 0, subtype = 0, rtsts = 0;
	uint16_t apid;
	vm_offset_t cfg;
	uint32_t owner = 0xffffffffu;
	unsigned i;
	int have_saved = 1;

	if (cam_spmi_init() != 0) {
		printf("SWEET CAM: flash: SPMI init failed\n");
		return;
	}
	apid = cam_spmi_apid(CAM_PM660L_FLASH_SID, CAM_PM660L_FLASH_PERIPH);
	printf("SWEET CAM: flash: SID=%u periph=%#x apid=%u\n",
	    CAM_PM660L_FLASH_SID, CAM_PM660L_FLASH_PERIPH, apid);
	if (apid == CAM_SPMI_NO_APID) {
		printf("SWEET CAM: flash: no APID for 0x%x%02x\n",
		    CAM_PM660L_FLASH_SID, CAM_PM660L_FLASH_PERIPH);
		return;
	}
	cfg = ml_io_map(CAM_SPMI_CFG_PA, 0x1000);
	if (cfg != 0) {
		owner = cam_rd(cfg, 0x700u + 4u * apid) & 0x7u;
	}
	printf("SWEET CAM: flash: apid=%u owner_ee=%u no_pmic=%d\n",
	    apid, owner, cam_no_pmic);

	(void)cam_spmi_read(CAM_PM660L_FLASH_SID, CAM_PM660L_FLASH_BASE | 0x04u, &type);
	(void)cam_spmi_read(CAM_PM660L_FLASH_SID, CAM_PM660L_FLASH_BASE | 0x05u, &subtype);
	(void)cam_spmi_read(CAM_PM660L_FLASH_SID, CAM_PM660L_FLASH_BASE | 0x10u, &rtsts);
	printf("SWEET CAM: flash: type=%02x subtype=%02x rt_sts=%02x\n",
	    type, subtype, rtsts);

	cam_flash_dump_range("pre", 0x40u, 0x5fu);
	cam_flash_dump_range("pre", 0x60u, 0x6fu);

	if (cam_no_pmic != 0 || owner != 0u) {
		printf("SWEET CAM: flash: read-only (no_pmic=%d owner=%u)\n",
		    cam_no_pmic, owner);
		return;
	}

	for (i = 0; i < (unsigned)(sizeof(save_offs) / sizeof(save_offs[0])); i++) {
		if (cam_spmi_read(CAM_PM660L_FLASH_SID,
		    (uint16_t)(CAM_PM660L_FLASH_BASE | save_offs[i]),
		    &saved[i]) != 0) {
			have_saved = 0;
		}
	}

	printf("SWEET CAM: flash: torch ON ch0+ch1 ITARGET=0x04 (<=50mA) for 3000ms\n");
	(void)cam_spmi_write(CAM_PM660L_FLASH_SID, CAM_PM660L_FLASH_BASE | 0x40u, 0x00u);
	(void)cam_spmi_write(CAM_PM660L_FLASH_SID, CAM_PM660L_FLASH_BASE | 0x41u, 0x00u);
	(void)cam_spmi_write(CAM_PM660L_FLASH_SID, CAM_PM660L_FLASH_BASE | 0x43u, 0x04u);
	(void)cam_spmi_write(CAM_PM660L_FLASH_SID, CAM_PM660L_FLASH_BASE | 0x44u, 0x04u);
	(void)cam_spmi_write(CAM_PM660L_FLASH_SID, CAM_PM660L_FLASH_BASE | 0x49u, 0x01u);
	(void)cam_spmi_write(CAM_PM660L_FLASH_SID, CAM_PM660L_FLASH_BASE | 0x4au, 0x01u);
	(void)cam_spmi_write(CAM_PM660L_FLASH_SID, CAM_PM660L_FLASH_BASE | 0x4cu, 0x03u);
	(void)cam_spmi_write(CAM_PM660L_FLASH_SID, CAM_PM660L_FLASH_BASE | 0x46u, 0x80u);

	cam_wait(100);
	(void)cam_spmi_read(CAM_PM660L_FLASH_SID, CAM_PM660L_FLASH_BASE | 0x10u, &rtsts);
	printf("SWEET CAM: flash: active rt_sts=%02x\n", rtsts);
	cam_flash_dump_range("on ", 0x40u, 0x4fu);

	cam_wait(2900);

	(void)cam_spmi_write(CAM_PM660L_FLASH_SID, CAM_PM660L_FLASH_BASE | 0x4cu, 0x00u);
	(void)cam_spmi_write(CAM_PM660L_FLASH_SID, CAM_PM660L_FLASH_BASE | 0x46u, 0x00u);
	if (have_saved) {
		for (i = 0; i < (unsigned)(sizeof(save_offs) / sizeof(save_offs[0])); i++) {
			(void)cam_spmi_write(CAM_PM660L_FLASH_SID,
			    (uint16_t)(CAM_PM660L_FLASH_BASE | save_offs[i]),
			    saved[i]);
		}
	}
	printf("SWEET CAM: flash: torch OFF\n");
}

static void
lavender_cam_thread(__unused void *arg, __unused wait_result_t wr)
{
	uint32_t delay_s = 25;
	int powered = 0;

	cam_spmi_vantage_start("lvcamspmi");
	cam_spmi_vantage_start("lvcamspmi2");

	(void)PE_parse_boot_argn("lvcamdelay", &delay_s, sizeof(delay_s));
	if (delay_s > 300) {
		delay_s = 300;
	}
	printf("SWEET CAM: F0 probe (lvcam=%u) in %u s\n", cam_step, delay_s);
	cam_wait(delay_s * 1000);

	if (cam_step == 20) {
		cam_flash_torch_test();
		printf("SWEET CAM: probe done (lvcam=%u)\n", cam_step);
		return;
	}

	cam_dt_facts();

	mmcc = ml_io_map(CAM_MMCC_PA, CAM_MMCC_SIZE);
	if (mmcc == 0) {
		printf("SWEET CAM: MMCC map failed\n");
		return;
	}
	cam_gdsc();
	cam_branches();
	cam_plls_rcg();

	if (cam_step >= 2) {
		powered = cam_domain_power_up() == 0;
		if (powered) {
			cam_ahb_power_up();
		}
	} else {
		cam_ahb_on = cam_domain_on && cam_ahb_running();
	}

	if (cam_ahb_on) {
		camss = ml_io_map(CAM_CAMSS_PA, CAM_CAMSS_SIZE);
		csiphy = ml_io_map(CAM_CSIPHY_PA, CAM_CSIPHY_SIZE);
		if (camss != 0) {
			cam_muxes();
		} else {
			printf("SWEET CAM: CAMSS map failed\n");
		}
		if (csiphy == 0) {
			printf("SWEET CAM: CSIPHY map failed\n");
		} else if (cam_rd(mmcc, cam_ahb[3].off) & CAM_CBCR_CLK_OFF) {
			printf("SWEET CAM: csiphy_ahb2crif is off; CSIPHY "
			    "reads skipped\n");
		} else {
			cam_csiphy();
		}
	} else {
		printf("SWEET CAM: the AHB path to the CAMSS blocks is off; "
		    "block reads need lvcam=2 or a domain left on\n");
	}

	if (powered) {
		cam_ahb_power_down();
		cam_domain_power_down();
	}

	tlmm = ml_io_map(CAM_TLMM_SOUTH_PA, CAM_TLMM_SOUTH_SIZE);
	if (tlmm != 0) {
		cam_gpios();
		if (cam_step == 3 || cam_step == 4) {
			cam_f1();
		}
	} else {
		printf("SWEET CAM: TLMM map failed\n");
	}

	if (cam_step == 8) {
		cam_f3a();
	} else if (cam_step == 9 || cam_step == 10) {
		cam_f3b();
	} else if (cam_step == 11 || cam_step == 12) {
		cam_f4c_5mp();
	} else if (cam_step == 14) {
		cam_f6a_probe_others();
	} else if (cam_step == 15) {
		cam_f6b_probe_cam1();
	} else if (cam_step == 16) {
		cam_f6c_ov13855();
	} else if (cam_step == 17) {
		cam_f6d_s5kgm1(0);
	} else if (cam_step == 19) {
		cam_f6d_s5kgm1(1);
	} else if (cam_step == 13) {
		struct lvcam_capture_req req = { .mode = LVCAM_MODE_640x480, .tp = 0, .exp = 0, .again = 0 };
		int err = lvcam_dev_capture(&req);
		printf("SWEET CAM: lvcam=13 self-test err=%d seq=%u bytes=%u luma=%u\n",
		    err, g_lvcam_info.seq, g_lvcam_info.frame_bytes, g_lvcam_info.luma);
	} else if (cam_step == 18) {
		static const uint32_t modes[3] = {
			LVCAM_MODE_OV13855_2112x1568,
			LVCAM_MODE_S5KGM1_1280x720,
			LVCAM_MODE_2592x1944
		};
		unsigned k;
		for (k = 0u; k < 3u; k++) {
			struct lvcam_capture_req req = { .mode = modes[k], .tp = 0, .exp = 0, .again = 0 };
			int err = lvcam_dev_capture(&req);
			printf("SWEET CAM: lvcam=18[%u] mode=%u err=%d seq=%u %ux%u fmt=%u bytes=%u luma=%u ecc=%u crc=%u bus=%u\n",
			    k, modes[k], err, g_lvcam_info.seq,
			    g_lvcam_info.width, g_lvcam_info.height, g_lvcam_info.format,
			    g_lvcam_info.frame_bytes, g_lvcam_info.luma,
			    g_lvcam_info.csid_ecc, g_lvcam_info.csid_crc, g_lvcam_info.vfe_bus);
		}
	} else {
		if (cam_step >= 5) {
			cam_f2a();
		}
		if (cam_step >= 6) {
			if (cam_step != 7) {
				cam_f2b();
			}
			cam_f2c();
		}
	}

	if (smmu_mmss == 0) {
		smmu_mmss = ml_io_map(CAM_SMMU_PA, CAM_SMMU_SIZE);
	}
	if (smmu_mmss != 0) {
		cam_smmu();
	} else {
		printf("SWEET CAM: MMSS SMMU map failed\n");
	}

	printf("SWEET CAM: probe done (lvcam=%u)\n", cam_step);
}

int
lavender_cam_probe(void)
{
	static int started;
	uint32_t step = 0, sel = 0, smoke = 0;
	thread_t thread;

	lvcam_dev_register();
	/* 1135: pre-allocate the 12.5 MiB contiguous /dev/lvcam buffer early,
	 * before SpringBoard/GPU fragment kernel_map. */
	{
		int berr = lvcam_ensure_buf();
		printf("SWEET CAM: lvcam buf %s pa=%#llx err=%d\n",
		    berr == 0 ? "ready" : "FAILED", (unsigned long long)g_lvcam_pa, berr);
	}
	if (started ||
	    !PE_parse_boot_argn("lvcam", &step, sizeof(step)) || step == 0) {
		return 0;
	}
	started = 1;
	cam_step = step;
	if (!PE_parse_boot_argn("lvcamsel", &sel, sizeof(sel)) || sel > 2) {
		sel = 0;
	}
	cam_sel = sel;
	(void)PE_parse_boot_argn("lvcamsmoke", &smoke, sizeof(smoke));
	if (step == 4 || smoke != 0) {
		cam_no_pmic = 1;
	}
	if (kernel_thread_start(lavender_cam_thread, NULL, &thread) ==
	    KERN_SUCCESS) {
		thread_deallocate(thread);
	}
	return 0;
}

#else /* !ARM64_BOARD_CONFIG_LAVENDER */

int lavender_cam_probe(void);
int
lavender_cam_probe(void)
{
	return 0;
}

#endif
