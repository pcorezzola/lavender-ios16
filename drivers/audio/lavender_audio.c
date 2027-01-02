/*
 * lavender: audio platform probe, A0..A6. Boot-arg gated.
 *
 * Device log (0505 kernel, lavaud=3): the LPASS ADSP GDSC is collapsed
 * (`0x00000001`) and voting the SMMU branch first leaves `80000001` (EN, OFF);
 * 0507 fixes the order: GDSC first, then the SMMU branch. The same log exposed
 * two loader bugs fixed here (A6): the MDT hash segment is identified by
 * p_flags (phdr+24, bits 26:24 == 2), not by p_type and not by phdr+28, and a
 * PAS call can return success in x0 with a non-zero SCM status in x1. The
 * phone's hash table is the vendor 40-byte header plus 32-byte digests (opaque
 * to the AP) and the MDT is header+phdrs+hash even though the hash phdr's
 * p_offset says otherwise, so INIT_IMAGE gets that block assembled explicitly.
 * The image also ends in a pure-BSS phdr (filesz 0, memsz 0x23a000) that the
 * old walk skipped; it is now loaded (zeroed) and included in MEM_SETUP.
 * Device log (0508 kernel, lavaud=4): INIT_IMAGE and MEM_SETUP both returned
 * 0, B02/B03 copied, and then the thread wedged writing B04 at the 0x92a20000
 * boundary while the rest of the system stayed up. The audio handoff warns
 * that only byte stores are safe on this carve-out, so the copy now uses
 * byte stores; lavaudprobe=1 also reads the carve-out first and prints the
 * read/copy point every 256 KiB, and lavaudcopy=0 skips the copy entirely to
 * test whether the bootloader/TZ left the firmware preloaded.
 * Device log (0508b kernel, lavaud=5 with lavaudcopy=0): AUTH_AND_RESET
 * returned 0/0 and the ADSP started (Q6SS out of reset, SMP2P 443 and GLINK
 * 478/480 published). The next boot (lavaud=6, lavaudforce=1, copy still off)
 * got `AUTH_AND_RESET ret 0xffffffc3`: the running ADSP had modified the
 * carve-out (0x1df0000 changed from 00000000 to ffffffff) and TrustZone
 * refused the stale image. A copy is therefore required on every boot after
 * the first, but the copy path then wedged in flush_dcache64() after B22;
 * 0508c drops that flush (the carve-out is Device/VM_WIMG_IO and the byte
 * stores bypass the cache).
 *
 *   lavaud=1        run the read-only probe (A0)
 *   lavaud=2        also power up the LPASS ADSP domain if the bootloader
 *                   left it off, then read the Q6SS (A1)
 *   lavaud=3        also read adsp.mdt from the modem partition's FAT16,
 *                   parse its ELF/hash table and check every segment blob
 *                   against the ADSP carve-out (A2, read only)
 *   lavaud=4        also load the firmware through TrustZone PAS (A3):
 *                   INIT_IMAGE, MEM_SETUP, copy the segments, AUTH_AND_RESET
 *   lavaud=5        also wait for the ADSP and inventory its SMEM/SMP2P items
 *                   and the GLINK fifo candidates (A4, read only)
 *   lavaud=6        also create the AP SMP2P item 429, kick the ADSP and wait
 *                   for item 443's slave-kernel READY (A5, first SMEM write)
 *   lavaud=7        also bring up GLINK lpass (descriptor 478, TX 479, RX 480),
 *                   open the apr_audio_svc channel and send the APR core query
 *   lavaud=8        also read the PM660L analog codec over SPMI (SID 3,
 *                   peripheral 0xf0) read-only
 *   lavaud=9        also test the guarded SPMI write path on the PM660L DIG
 *                   spare register 0xf070 (write/read-back/restore)
 *   lavaud=10       also configure and start the AFE INT0_MI2S_RX port 0x102E
 *                   over APR (I2S 48 kHz/16-bit/SD0, then DEVICE_START)
 *   lavaud=11       also open an ADM playback device path (COPP) to 0x102E
 *   lavaud=12       also open the ASM stream, route it to the COPP, set the
 *                   media format and run it
 *   lavaud=13       also map a 16 KiB tone buffer and write it with ASM
 *   lavaud=14       also enable the PM660L speaker PA/boost path
 *   lavaud=15       read the PM660L clock/PA state and the LPASS MCLK (no writes)
 *   lavaudchime=1   play a ~1 s 1 kHz tone at the end of the bring-up (0584;
 *                   default off: the device comes up silently)
 *   lavaudforce=1   A3: load even if SMEM shows an ADSP from an earlier run
 *   lavaudcopy=0    A3: skip the segment copy (test a preloaded carve-out)
 *   lavaudprobe=1   A3: read the carve-out and print copy progress every 256K
 *   lavauddelay=S   seconds to wait after boot before it (default 25), so the
 *                   console ring flusher and the USB live log are up
 *
 * 0563-0583, confirmed by ear on the phone (0582): the speaker amplifier is a
 * MAX98937 (I2C6 0x3a) fed by Primary MI2S RX (0x1000), not the PM660L codec.
 * lavaud=14 brings it up and creates /dev/lavender-audio (raw 48 kHz stereo
 * S16LE). Traps: read only SMR[0..15] of the LPASS SMMU, never CB14; the PCM
 * buffer is IOVA 0x10000000 through SID 1 (high=1, pool 3, AP=01 in the PTEs).
 *
 * The phone does NOT have a WCD9335: the live DTBO disables the SLIMbus audio
 * controller ("slim_aud") and the enabled sound card is qcom,sdm660-asoc-snd
 * with the PM660L analog codec (SPMI 0xf000) plus the LPASS digital codec
 * (0x152c0000) and its SoundWire master (0x152c1000). The DSP owns the data
 * path; before writing any of it this probe answers the questions the ladder
 * needs (work/briefs/audio-sdm660-brief.md):
 *
 *   - did the bootloader leave the LPASS ADSP power domain and the SMMU vote
 *     on (GCC 0x7d034 / 0x7d014)?
 *   - if the domain is on: what does the ADSP Q6SS (LPASS 0x15700000) say?
 *     reset, clock mux, power and BHS state (the DSP may already be running)
 *   - what does the LPASS Q6 SMMU (0x05100000) have mapped?
 *   - what do the LPASS digital codec, AVTIMER, MCLK and LPI pinctrl show?
 *   - is the SMEM TOC intact and does the apps<->ADSP partition still hold an
 *     item from an earlier run? The vendor smem.h for lavender fixes the
 *     SMP2P ids (apps->adsp 429, adsp->apps 443) and GLINK 478/479/480; the
 *     dump confirms them and shows the v1 packed header layout.
 *   - what does the APCS IPC register (0x17911008) show for the ADSP bits?
 *
 * lavlow=1, lavlowmv=N: screen off, and wait for the battery first (0587).
 *
 * It READS ONLY at lavaud=1 and lavaud=3. A clock-gated LPASS block is not
 * touched: if the ADSP domain is off, the Q6SS, codec and SMMU sections are
 * skipped instead of risking a bus hang. lavaud=2 clears the LPASS ADSP GDSC's
 * SW_COLLAPSE (after voting the LPASS SMMU clock) and re-reads the Q6SS; if the
 * domain does not come on it is put back and the rest is skipped. lavaud=3
 * adds the ADSP firmware dry run from the modem FAT16: the MDT is parsed and
 * every segment is checked against the carve-out, but nothing is written and
 * TrustZone is not called. Every access is announced 2 s in advance so the log
 * leaves the machine even if the access kills it.
 *
 * Register meanings: Linux gcc-sdm660.c, subsys-pil-tz.c and pil-q6v5.c, the
 * SDM660 DTB and the SMEM partition layout already used by the topaz port,
 * read as behaviour references (values only, no code copied).
 */
#if defined(ARM64_BOARD_CONFIG_LAVENDER)

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/errno.h>
#include <sys/ioccom.h>
#include <sys/conf.h>
#include <sys/uio.h>
#include <miscfs/devfs/devfs.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <kern/sched_prim.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <libkern/libkern.h>
#include <vm/memory_types.h>
#include <vm/pmap.h>
#include <vm/vm_kern.h>
#include <arm/caches_internal.h>

extern vm_offset_t ml_io_map(vm_offset_t, vm_size_t);
/* osfmk/arm/machine_routines.h, not exported to the BSD layer: 0177 already
 * uses it for the framebuffer, because io_submap is only 8 MiB. */
extern vm_offset_t ml_io_map_unmappable(vm_offset_t, vm_size_t, uint32_t);
extern int santoni_emmc_read(uint64_t lba, uint32_t count, void *buf);
/* SPMI observer read path shared with SweetBattery (extended to SID 3). */
extern int sweet_spmi_init(void);
extern int sweet_spmi_read(unsigned sid, unsigned addr, uint8_t *out);
/* 0510: lavender arbiter v3 path (SID 3 = PM660L analog codec). */
extern int sweet_spmi_lavender_read(unsigned sid, unsigned addr,
    uint8_t *out);
extern int sweet_spmi_lavender_write(unsigned sid, unsigned addr,
    uint8_t val);
extern ppnum_t pmap_find_phys(pmap_t pmap, addr64_t va);
/* 0584: osfmk/kern/thread.h and sched.h are not visible from bsd/dev */
extern kern_return_t kernel_thread_start_priority(thread_continue_t, void *,
    integer_t, thread_t *);
#define AUDIO_THREAD_PRI    47      /* BASEPRI_FOREGROUND: at 31 the firmware copy took 150 s */

#define GCC_PA              0x00100000u
#define GCC_SIZE            0x94000u
#define RPM_MSG_RAM_PA      0x00778000u
#define RPM_MSG_RAM_SIZE    0x00007000u
#define RPM_TOC_MAGIC       0x67727430u
#define RPM_TX_FIFO_ID      0x61703272u
#define RPM_RX_FIFO_ID      0x72326170u
#define RPM_IRQ_BIT         0u
#define RPM_LCID            1u
#define RPM_SVC_REQUEST     0x00716572u
#define RPM_MSG_ID_TYPE     0x2367736du
#define RPM_MSG_ERR_TYPE    0x00727265u
#define RPM_TYPE_SMPA       0x61706d73u
#define RPM_KEY_SWEN        0x6e657773u
#define RPM_KEY_UV          0x00007675u
#define RPM_KEY_MA          0x0000616du
#ifndef VM_WIMG_POSTED
#define VM_WIMG_POSTED      0x27u
#endif
#define Q6SS_PA             0x15700000u
#define Q6SS_SIZE           0x00001000u
#define LPASS_SMMU_PA       0x05100000u
#define LPASS_SMMU_SIZE     0x00040000u
#define LPASS_CODEC_PA      0x152c0000u
#define LPASS_CODEC_SIZE    0x00002000u
#define LPASS_PINCTRL_PA    0x15070000u
#define LPASS_PINCTRL_SIZE  0x00020000u
#define TLMM_I2C_PA         0x03516000u  /* gpio22/23 CENTER */
#define TLMM_I2C_SIZE       0x00002000u
#define TLMM_MI2S_PA        0x0390c000u  /* gpio12-15 NORTH */
#define TLMM_MI2S_SIZE      0x00004000u
#define TLMM_SPK_PA         0x03949000u  /* gpio73/77 NORTH */
#define TLMM_SPK_SIZE       0x00005000u
#define LPASS_MCLK_PA       0x15020000u
#define LPASS_MCLK_SIZE     0x00001000u
#define LPASS_AVTIMER_PA    0x150f7000u
#define LPASS_AVTIMER_SIZE  0x00001000u
#define SMEM_PA             0x86000000u
#define SMEM_SIZE           0x00200000u
#define APCS_IPC_PA         0x17911000u
#define APCS_IPC_SIZE       0x00001000u

/* The phone's modem partition is FAT16 at GPT LBA 786432 (same layout the
 * modem driver validates: 512 B sectors, 32 sectors/cluster, 1 reserved,
 * 2 FATs, 512 root entries, 49 FAT sectors). */
#define MODEM_LBA           786432ull
#define FAT_SECTOR          512u
#define FAT_SPC             32u
#define FAT_ROOT_ENTRIES    512u
#define FAT_SIZE_SECTORS    49u
#define FAT_CLUSTER_BYTES   (FAT_SPC * FAT_SECTOR)
#define FAT_ROOT_LBA        (MODEM_LBA + 1 + 2 * FAT_SIZE_SECTORS)
#define FAT_DATA_LBA        (FAT_ROOT_LBA + \
    (FAT_ROOT_ENTRIES * 32 / FAT_SECTOR))
#define FAT_MAX_CLUSTER     0xfff8u
#define ADSP_CARVE_PA       0x92a00000u
#define ADSP_CARVE_SIZE     0x01e00000u
#define ADSP_MDT_MAX        (256u << 10)
#define ADSP_HASH_MAX       (32u << 10)

/* ELF32 program header fields the MDT shares with a normal ELF (vendor
 * peripheral-loader.c: segment_is_hash()/segment_is_loadable()). */
#define ELF_PT_LOAD         1u
#define MDT_TYPE_MASK       (7u << 24)
#define MDT_TYPE_HASH       (2u << 24)
#define MDT_RELOCATABLE     (1u << 27)

/* TrustZone PAS (same command numbers as the GPU zap path, 0241). */
#define SCM_FN(svc, cmd)    (0x42000000u | ((uint32_t)(svc) << 8) | \
    (uint32_t)(cmd))
#define SCM_SVC_PIL         0x02u
#define PIL_INIT_IMAGE      0x01u
#define PIL_MEM_SETUP       0x02u
#define PIL_AUTH_RESET      0x05u
#define SCM_ARG_RW          2u
#define PAS_ID_ADSP         1u

struct elf32_phdr {
	uint32_t p_type, p_offset, p_vaddr, p_paddr;
	uint32_t p_filesz, p_memsz, p_flags, p_align;
} __attribute__((packed));

/* GCC byte offsets from GCC_PA (gcc-sdm660.c) */
#define GCC_LPASS_SMMU_CBCR     0x7d014u  /* hlos1_vote_lpass_adsp_smmu_clk */
#define GCC_LPASS_ADSP_GDSCR    0x7d034u  /* hlos1_vote_lpass_adsp_gdsc */
#define CBCR_EN                 (1u << 0)
#define CBCR_OFF                (1u << 31)
#define GDSC_PWR_ON             (1u << 31)
#define GDSC_SW_COLLAPSE        (1u << 0)

/* QDSP6SS byte offsets from Q6SS_PA (pil-q6v5.c) */
#define Q6SS_RESET              0x014u
#define Q6SS_GFMUX_CTL          0x020u
#define Q6SS_PWR_CTL            0x030u
#define Q6SS_MEM_PWR_CTL        0x034u
#define Q6SS_XO_CBCR            0x038u
#define Q6SS_SLEEP              0x03cu
#define Q6SS_BHS_STATUS         0x078u
#define Q6SS_MEM_PWR_CTL2       0x0b0u
#define Q6V62_BHS_STATUS        0x0c4u

/* SMMUv2 GR0 offsets (arm-smmu.c) */
#define SMMU_SCR0               0x0000u
#define SMMU_SACR               0x0010u
#define SMMU_IDR0               0x0020u
#define SMMU_IDR1               0x0024u
#define SMMU_IDR7               0x003cu
#define SMMU_SGFAR              0x0040u
#define SMMU_SGFSR              0x0048u
#define SMMU_SMR(n)             (0x0800u + ((n) << 2))
#define SMMU_S2CR(n)            (0x0c00u + ((n) << 2))
#define SMMU_SMR_VALID          (1u << 31)
#define SMMU_MAX_SMRS           128

/* SMEM v12 layout, as already used by the topaz port (TopazModem.cpp). */
#define SMEM_TOC_OFF            (SMEM_SIZE - 0x1000u)
#define SMEM_TOC_ENTRIES        64u
#define SMEM_ADSP_PID           2u
#define SMEM_APPS_HOST          0u
#define SMEM_GLOBAL_HOST        0xfffeu
#define SMEM_ITEM_CANARY        0xa5a5u
#define SMP2P_MAGIC             0x504d5324u     /* "$SMP" */
#define SMP2P_MAX_ENTRY         16u

struct smem_toc_entry {
	uint32_t offset, size, flags;
	uint16_t host0, host1;
	uint32_t cacheline, rsvd[7];
} __attribute__((packed));

struct smem_toc {
	uint8_t  magic[4];
	uint32_t version, num_entries, rsvd[5];
} __attribute__((packed));

struct smem_part {
	uint8_t  magic[4];
	uint16_t host0, host1;
	uint32_t size, free_uncached, free_cached, rsvd[3];
} __attribute__((packed));

struct smem_item {
	uint16_t canary, item;
	uint32_t size;
	uint16_t pad_data, pad_hdr;
	uint32_t rsvd;
} __attribute__((packed));

/*
 * SDM660 SMP2P v1 item header (vendor smp2p_private.h). Note that this is NOT
 * the SM6225/AudioReach layout topaz uses: the three fields after the magic are
 * packed bitfields, not separate u16s. The next fields are 16 entries of
 * { char name[16]; u32 value; }.
 */
struct smp2p_hdr {
	uint32_t magic;
	uint32_t feature_version;   /* version(7:0) | features(31:8) */
	uint32_t rem_loc_proc_id;   /* remote(31:16) | local(15:0) */
	uint32_t valid_total_ent;   /* valid(31:16) | total(15:0) */
	uint32_t flags;
} __attribute__((packed));

struct smp2p_entry {
	char     name[16];
	uint32_t value;
} __attribute__((packed));

/* Vendor smem.h (lavender-q-oss) fixed ids for this SoC. */
#define SMEM_SMP2P_APPS_BASE    427u
#define SMEM_SMP2P_AUDIO_BASE   443u
#define SMEM_ITEM_SMP2P_OUT     (SMEM_SMP2P_APPS_BASE + SMEM_ADSP_PID) /* 429 */
#define SMEM_ITEM_SMP2P_IN      (SMEM_SMP2P_AUDIO_BASE + SMEM_APPS_HOST) /* 443 */
#define SMEM_ITEM_GLINK_DESC    478u
#define SMEM_ITEM_GLINK_FIFO0   479u
#define SMEM_ITEM_GLINK_FIFO1   480u

/* --- GLINK lpass (SMEM native) + APR, F3 ------------------------------- */
#define GLINK_TX_SIZE       0x4000u
#define GLINK_RX_MAX        0x4000u
#define GLINK_IRQ_BIT       9
#define GLINK_FEATURES      1u
#define GLINK_CHAN_NAME     "apr_audio_svc"
#define GLINK_LCID          1u
#define GLINK_OUR_INTENTS   8u
#define GLINK_MAX_INTENTS   8u
#define GLINK_INTENT_SIZE   0x1000u
#define GLINK_DATA_MAX      512u

#define GCMD_VERSION           0
#define GCMD_VERSION_ACK       1
#define GCMD_OPEN              2
#define GCMD_CLOSE             3
#define GCMD_OPEN_ACK          4
#define GCMD_INTENT            5
#define GCMD_RX_DONE           6
#define GCMD_RX_INTENT_REQ     7
#define GCMD_RX_INTENT_REQ_ACK 8
#define GCMD_TX_DATA           9
#define GCMD_CLOSE_ACK         11
#define GCMD_TX_DATA_CONT      12
#define GCMD_READ_NOTIF        13
#define GCMD_RX_DONE_W_REUSE   14
#define GCMD_SIGNALS           15

/* APR core service query: GET_FWK_VERSION (apr_audio-v2.h). */
#define APR_SVC_ADSP_CORE      0x3u
#define APR_DOMAIN_APPS        0x5u
#define APR_DOMAIN_ADSP        0x4u
#define APR_CMD_GET_FWK_VERSION    0x0001292Cu
#define APR_RSP_GET_FWK_VERSION    0x0001292Du

/* AFE service, F5: INT4 MI2S RX on the SDM660 sound card. */
#define APR_SVC_AFE                    4u
#define AFE_PORT_CMD_SET_PARAM_V2      0x000100EFu
#define AFE_PORT_CMD_DEVICE_START      0x000100E5u
#define AFE_SVC_CMD_SET_PARAM          0x000100F3u
#define AFE_MODULE_AUDIO_DEV_INTERFACE 0x0001020Cu
#define AFE_PARAM_ID_I2S_CONFIG        0x0001020Du
#define AFE_MODULE_CLOCK_SET           0x0001028Fu
#define AFE_PARAM_ID_CLOCK_SET         0x00010290u
#define AFE_CLK_INT0_MI2S_IBIT         0x0000010Fu
#define AFE_CLK_PRI_MI2S_IBIT          0x00000100u
#define AFE_CLK_INT_MCLK_0             0x00000305u
#define AFE_CLK_INT_MCLK_1             0x00000306u
#define AFE_CLK_SWR_NPL                0x00000307u
#define AFE_CLK_MCLK_1                 0x00000300u
#define AFE_PARAM_ID_LPASS_CORE_SHARED_CLOCK 0x0001028Cu
#define AFE_PORT_INT0_MI2S_RX          0x102Eu
#define AFE_PORT_PRIMARY_MI2S_RX       0x1000u

/* ADM, F6: the playback device path (COPP) to the AFE port. */
#define APR_SVC_ASM                    7u
#define APR_SVC_ADM                    8u
#define ADM_CMD_DEVICE_OPEN_V5         0x00010326u
#define ADM_CMDRSP_DEVICE_OPEN_V5      0x00010329u
#define ADM_PATH_PLAYBACK              1u
#define ADM_TOPOLOGY_NONE              0x00010312u
#define ADM_CMD_MATRIX_MAP_ROUTINGS_V5 0x00010325u
#define ADM_MATRIX_AUDIO_RX            0u
#define ASM_STREAM_CMD_OPEN_WRITE_V3   0x00010DB3u
#define ASM_DATA_CMD_MEDIA_FMT_UPDATE_V2 0x00010D98u
#define ASM_SESSION_CMD_RUN_V2         0x00010DAAu
#define ASM_TOPOLOGY_NONE              0x00010C68u
#define ASM_MEDIA_FMT_MULTI_CHANNEL_PCM_V2 0x00010DA5u
#define STREAM_PORT                    0x0101u
#define ASM_CMD_SHARED_MEM_MAP_REGIONS 0x00010D92u
#define ASM_CMDRSP_SHARED_MEM_MAP_REGIONS 0x00010D93u
#define ASM_DATA_CMD_WRITE_V2          0x00010DABu
/* 0585: capture */
#define AFE_PORT_CMD_DEVICE_STOP       0x000100E6u
#define AFE_CLK_INT3_MI2S_IBIT         0x00000112u
#define AFE_PORT_INT3_MI2S_TX          0x1035u
#define ADM_PATH_LIVE_REC              2u
#define ADM_MATRIX_AUDIO_TX            1u
#define ADM_CMD_DEVICE_CLOSE_V5        0x00010327u
#define ASM_STREAM_CMD_OPEN_READ_V3    0x00010DB4u
#define ASM_STREAM_CMD_SET_ENCDEC_PARAM 0x00010C10u
#define ASM_PARAM_ENC_CFG_BLK_V2       0x00010DA3u
#define ASM_DATA_CMD_READ_V2           0x00010DACu
#define ASM_DATA_EVENT_READ_DONE_V2    0x00010D9Au
#define ASM_SESSION_CMD_PAUSE          0x00010BD3u
#define ASM_STREAM_CMD_CLOSE           0x00010BCDu
#define MIC_STREAM_PORT                0x0201u  /* ASM session 2, stream 1 */

struct glink_msg {
	uint16_t cmd, p1;
	uint32_t p2;
} __attribute__((packed));

struct glink_data_hdr {
	struct glink_msg m;
	uint32_t chunk, left;
} __attribute__((packed));

struct glink_intent {
	uint32_t id, size;
	int used;
};

struct apr_hdr {
	uint16_t hdr_field, pkt_size;
	uint8_t src_svc, src_domain;
	uint16_t src_port;
	uint8_t dest_svc, dest_domain;
	uint16_t dest_port;
	uint32_t token, opcode;
} __attribute__((packed));

/* AFE_PARAM_ID_I2S_CONFIG payload (apr_audio-v2.h). */
struct afe_i2s_cfg {
	uint32_t version;
	uint16_t bit_width, channel_mode, mono_stereo, ws_src;
	uint32_t sample_rate;
	uint16_t data_format, reserved;
} __attribute__((packed));

/* AFE_PARAM_ID_CLOCK_SET payload. */
struct afe_clock_set {
	uint32_t version;
	uint32_t id;
	uint32_t hz;
	uint16_t attribute, root;
	uint32_t enable;
} __attribute__((packed));

/* SMEM's remote spinlock: TCSR mutex, lock 3 (vendor smem.c/hwspinlock). */
#define TCSR_MUTEX_PA           0x01f40000u
#define TCSR_MUTEX_SIZE         0x00004000u
#define SMEM_HWLOCK             3u
#define HWLOCK_APPS_ID          1u

static vm_offset_t gcc, q6ss, smmu, codec, pinctrl, mclk, avtimer, smem, apcs;
static uint32_t smmu_saved_slot = 0xffffffffu;
static uint32_t smmu_saved_smr, smmu_saved_s2cr, smmu_saved_gfsr, smmu_saved_gfar;
static uint32_t smmu_saved_valid;
static vm_offset_t tone_va_early;
static uint64_t tone_pa_early;
#define AUDIO_IOVA_BASE 0x10000000u
/* 0584: the DSP is given up to four buffers ahead, so that it never runs dry between two writes */
#define AUDIO_SLOTS     4u
#define AUDIO_SLOT_SIZE 16384u
#define AUDIO_BUF_SIZE  (AUDIO_SLOTS * AUDIO_SLOT_SIZE)
/* how many buffers it takes ahead (a kernel without this ioctl: one) */
#define LAVENDER_AUDIO_GET_SLOTS _IOR('L', 1, uint32_t)
static vm_offset_t tlmm_i2c, tlmm_mi2s, tlmm_spk;
static vm_offset_t tcsr;
static int lpass_on;
static uint32_t audio_step;
static int audio_chan;
static uint8_t *fat_fat, *fat_root, *fat_image, *fat_bounce, *adsp_mdt;
static uint8_t *adsp_hash;
static uint32_t fat_image_len;
static int fat_ready;
static int audio_force;
static int audio_copy = 1;
static int audio_probe;
static int audio_chime;
/* The ADSP's item 443 is cached before the 429 kick; after the kick the
 * partition scan can stall, and the item does not move once allocated. */
static uint8_t *smp2p_in;
static uint32_t smp2p_in_len;
static uint8_t *glink_desc, *glink_tx, *glink_rx;
static uint32_t glink_rx_len;
static uint16_t glink_rcid;
static int glink_ver_acked, glink_open_sent, glink_open_acked;
static int glink_intents_sent;
static uint32_t glink_next_intent = 1;
static struct glink_intent glink_ri[GLINK_MAX_INTENTS];
static unsigned glink_ri_count;
static unsigned glink_tx_msgs, glink_rx_msgs;
static unsigned glink_intent_log;
static uint32_t adm_status, adm_copp;
static uint32_t asm_map_handle, asm_map_status;
static volatile uint32_t asm_write_done;
static uint32_t asm_write_status;
static volatile uint32_t asm_done_count;      /* WRITE_DONEs ever */
static uint32_t audio_sent_count;             /* buffers given through /dev/lavender-audio */
static uint32_t audio_next_slot;
static volatile int audio_dev_ready;
static volatile int audio_dev_busy;
static uint32_t audio_dev_token = 100;
static int audio_cmajor = -1;
/* 0585: the message channel, now shared by the speaker's writer and the microphones' reader */
static volatile int audio_glink_busy;

/*
 * 0585: capture (boot-arg lavmic: bit 0 = /dev/lavender-mic, bit 1 = also a self-test at boot).
 * The DSP fills MIC_SLOTS buffers in turn, 48 kHz S16LE, left = main microphone, right = secondary.
 */
#define MIC_SLOTS       8u
#define MIC_SLOT_SIZE   4096u           /* 1024 frames, 21 ms */
#define MIC_BUF_SIZE    (MIC_SLOTS * MIC_SLOT_SIZE)
#define MIC_IOVA        (AUDIO_IOVA_BASE + AUDIO_BUF_SIZE)
#define MIC_TOKEN       0x0c000000u     /* the tokens of the capture's messages */
#define MIC_IS_TOKEN(t) (((t) & 0xff000000u) == MIC_TOKEN)
static uint32_t audio_mic;
static vm_offset_t mic_va;
static uint64_t mic_pa;
static uint32_t mic_token = MIC_TOKEN;
static volatile uint32_t mic_rsp_token, mic_rsp_op, mic_rsp_w0, mic_rsp_w1;
static uint32_t mic_map_handle, mic_copp;
static volatile uint32_t mic_done;      /* buffers the DSP has filled since the start */
static uint32_t mic_taken;              /* and those read */
static uint32_t mic_off;                /* bytes read of the present one */
static struct {
	uint32_t status, size, offset;
} mic_slot[MIC_SLOTS];
static volatile int mic_busy;           /* start, stop and read, one at a time */
static int mic_running, mic_verbose = 1;
static uint32_t mic_errors;
static uint32_t afe_vote_handle;
static volatile uint32_t afe_vote_seen;
static uint32_t afe_vote_status;

static inline uint32_t
audio_rd(vm_offset_t base, uint32_t off)
{
	uint32_t v = *(volatile uint32_t *)(base + off);

	__asm__ volatile("dsb ld" ::: "memory");
	return v;
}

static void
audio_wr(vm_offset_t base, uint32_t off, uint32_t val)
{
	*(volatile uint32_t *)(base + off) = val;
	__asm__ volatile("dsb sy" ::: "memory");
}

/* The LPASS digital codec registers are 8-bit. */
static uint8_t
audio_rd8(vm_offset_t base, uint32_t off)
{
	uint8_t v = *(volatile uint8_t *)(base + off);

	__asm__ volatile("dsb ld" ::: "memory");
	return v;
}

static void
audio_wr8(vm_offset_t base, uint32_t off, uint8_t val)
{
	*(volatile uint8_t *)(base + off) = val;
	__asm__ volatile("dsb sy" ::: "memory");
}

/*
 * The carve-out mapping is Device-nGnRnE. XNU's memset/memcpy store engine
 * emits STNP pairs, which are not safe on Device memory (the modem's 0247
 * lesson). The audio handoff also warns that only byte stores are safe on
 * this carve-out: the 64-bit version wedged the thread at the 0x92a20000
 * boundary (B02/B03 copied, B04 did not). Copy and zero one byte at a time.
 */
static void
audio_io_zero(vm_offset_t dst, uint32_t n)
{
	uint32_t i;

	for (i = 0; i < n; i++) {
		*(volatile uint8_t *)(dst + i) = 0;
	}
	__asm__ volatile("dsb sy" ::: "memory");
}

static void
audio_io_copy(vm_offset_t dst, const void *src, uint32_t n)
{
	const uint8_t *s = src;
	uint32_t i;

	for (i = 0; i < n; i++) {
		*(volatile uint8_t *)(dst + i) = s[i];
	}
	__asm__ volatile("dsb sy" ::: "memory");
}

static void
audio_wait(unsigned ms)
{
	uint64_t deadline;

	clock_interval_to_deadline(ms, NSEC_PER_MSEC, &deadline);
	(void)assert_wait_deadline(&audio_chan, THREAD_UNINT, deadline);
	thread_block(THREAD_CONTINUE_NULL);
}

/* Announce, then give the log 2 s to leave the machine. */
static void
audio_announce(const char *what)
{
	printf("SWEET AUDIO: about to %s\n", what);
	audio_wait(2000);
}

static void
audio_gcc(void)
{
	uint32_t cbcr, gdscr;

	audio_announce("read the GCC LPASS ADSP vote and power domain (read only)");
	cbcr = audio_rd(gcc, GCC_LPASS_SMMU_CBCR);
	gdscr = audio_rd(gcc, GCC_LPASS_ADSP_GDSCR);
	lpass_on = ((gdscr & GDSC_PWR_ON) != 0) && ((gdscr & GDSC_SW_COLLAPSE) == 0);
	printf("SWEET AUDIO: gcc lpass_smmu_cbcr %08x (en %u, %s)\n", cbcr,
	    cbcr & CBCR_EN, (cbcr & CBCR_OFF) ? "OFF" : "on");
	printf("SWEET AUDIO: gcc lpass_adsp_gdscr %08x (pwr_on %u, collapse %u)\n",
	    gdscr, (gdscr & GDSC_PWR_ON) != 0, (gdscr & GDSC_SW_COLLAPSE) != 0);
	printf("SWEET AUDIO: LPASS ADSP domain is %s\n", lpass_on ? "ON" : "OFF");
}

static int
audio_poll(vm_offset_t base, uint32_t off, uint32_t mask, uint32_t want,
    unsigned ms)
{
	for (unsigned i = 0; i < ms; i++) {
		if ((audio_rd(base, off) & mask) == want) {
			return 0;
		}
		audio_wait(1);
	}
	return ETIMEDOUT;
}

/*
 * A1: the LPASS ADSP power domain. The bootloader leaves it collapsed on some
 * boots; the GCC GDSC is the only LPASS power control the AP owns (the LPASS
 * internal clocks belong to the DSP). The SMMU vote clock is taken first
 * because the LPASS register window is not usable without it. If the GDSC
 * never reports PWR_ON, the collapse bit is put back and the caller skips
 * every read of the block.
 */
static int
audio_power_up(void)
{
	uint32_t v, gdscr;

	if (lpass_on) {
		printf("SWEET AUDIO: LPASS ADSP already on; nothing to write\n");
		return 0;
	}
	audio_announce("power up the LPASS ADSP domain (lavaud>=2)");

	/*
	 * Device result (0505 kernel): voting the SMMU branch first leaves it
	 * at 80000001 (EN set, OFF still set) because its GDSC is collapsed.
	 * Power the GDSC first, then vote the branch clock.
	 */
	gdscr = audio_rd(gcc, GCC_LPASS_ADSP_GDSCR);
	printf("SWEET AUDIO: adsp gdscr before %08x\n", gdscr);
	if (!(gdscr & GDSC_PWR_ON) || (gdscr & GDSC_SW_COLLAPSE)) {
		audio_wr(gcc, GCC_LPASS_ADSP_GDSCR, gdscr & ~GDSC_SW_COLLAPSE);
		if (audio_poll(gcc, GCC_LPASS_ADSP_GDSCR, GDSC_PWR_ON,
		    GDSC_PWR_ON, 200)) {
			gdscr = audio_rd(gcc, GCC_LPASS_ADSP_GDSCR);
			printf("SWEET AUDIO: adsp gdscr after %08x (STILL OFF; "
			    "CX rail or a voter is missing), putting the "
			    "collapse back\n", gdscr);
			audio_wr(gcc, GCC_LPASS_ADSP_GDSCR,
			    gdscr | GDSC_SW_COLLAPSE);
			return EIO;
		}
	}
	gdscr = audio_rd(gcc, GCC_LPASS_ADSP_GDSCR);
	printf("SWEET AUDIO: adsp gdscr after %08x (%s)\n", gdscr,
	    (gdscr & GDSC_PWR_ON) ? "on" : "still off");

	v = audio_rd(gcc, GCC_LPASS_SMMU_CBCR);
	printf("SWEET AUDIO: smmu cbcr before %08x\n", v);
	if (v & CBCR_OFF) {
		audio_wr(gcc, GCC_LPASS_SMMU_CBCR, v | CBCR_EN);
		if (audio_poll(gcc, GCC_LPASS_SMMU_CBCR, CBCR_OFF, 0, 100)) {
			v = audio_rd(gcc, GCC_LPASS_SMMU_CBCR);
			printf("SWEET AUDIO: smmu cbcr still off %08x\n", v);
		} else {
			printf("SWEET AUDIO: smmu cbcr after %08x (on)\n",
			    audio_rd(gcc, GCC_LPASS_SMMU_CBCR));
		}
	}
	gdscr = audio_rd(gcc, GCC_LPASS_ADSP_GDSCR);
	lpass_on = ((gdscr & GDSC_PWR_ON) != 0) &&
	    ((gdscr & GDSC_SW_COLLAPSE) == 0);
	return lpass_on ? 0 : EIO;
}

/* --- A2: adsp.mdt and the segment blobs in the modem FAT16 ---------------- */

static inline uint16_t
audio_le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

static inline uint32_t
audio_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	    ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* The eMMC is shared with the root and the console flusher; retry like the
 * modem driver does instead of hammering the controller. */
static int
audio_emmc_read(uint64_t lba, uint32_t count, void *buf)
{
	int err = EIO;

	for (int attempt = 0; attempt < 5; attempt++) {
		err = santoni_emmc_read(lba, count, buf);
		if (err == 0) {
			return 0;
		}
		printf("SWEET AUDIO: eMMC read 0x%llx+%u failed %d (attempt "
		    "%d/5)\n", (unsigned long long)lba, count, err,
		    attempt + 1);
		audio_wait(100);
	}
	return err;
}

/* Build the 8.3 name of a FAT directory entry, without the trailing dot. */
static void
audio_fat_name(const uint8_t *e, char *out, size_t outlen)
{
	size_t n = 0;

	for (int i = 0; i < 8 && e[i] != ' '; i++) {
		if (n + 1 < outlen) {
			out[n++] = (char)e[i];
		}
	}
	if (e[8] != ' ' && n + 1 < outlen) {
		out[n++] = '.';
		for (int i = 8; i < 11 && e[i] != ' '; i++) {
			if (n + 1 < outlen) {
				out[n++] = (char)e[i];
			}
		}
	}
	out[n] = '\0';
}

static uint32_t
audio_fat_next(uint32_t cluster)
{
	if (cluster * 2 + 2 > 32u * 1024u) {
		return FAT_MAX_CLUSTER;
	}
	return audio_le16(fat_fat + cluster * 2);
}

static int
audio_fat_open(void)
{
	const uint8_t *b;
	uint32_t fat_bytes, cluster, off;
	int err;

	if (fat_ready) {
		return 0;
	}
	if (fat_fat == NULL) {
		if (kmem_alloc(kernel_map, (vm_offset_t *)&fat_fat,
		    32u * 1024u, KMA_DATA | KMA_ZERO,
		    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS ||
		    kmem_alloc(kernel_map, (vm_offset_t *)&fat_root,
		    FAT_CLUSTER_BYTES, KMA_DATA | KMA_ZERO,
		    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS ||
		    kmem_alloc(kernel_map, (vm_offset_t *)&fat_image,
		    FAT_CLUSTER_BYTES, KMA_DATA | KMA_ZERO,
		    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS ||
		    kmem_alloc(kernel_map, (vm_offset_t *)&fat_bounce,
		    FAT_CLUSTER_BYTES, KMA_DATA | KMA_ZERO,
		    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
			printf("SWEET AUDIO: no memory for the FAT cache\n");
			return ENOMEM;
		}
	}
	audio_announce("read the modem FAT16 and its IMAGE/ directory");
	err = audio_emmc_read(MODEM_LBA, 1, fat_bounce);
	if (err) {
		return err;
	}
	b = fat_bounce;
	if (audio_le16(b + 0x0b) != FAT_SECTOR || b[0x0d] != FAT_SPC ||
	    audio_le16(b + 0x0e) != 1 || b[0x10] != 2 ||
	    audio_le16(b + 0x11) != FAT_ROOT_ENTRIES ||
	    audio_le16(b + 0x16) != FAT_SIZE_SECTORS) {
		printf("SWEET AUDIO: unexpected modem BPB (%u/%u/%u/%u/%u/%u)\n",
		    audio_le16(b + 0x0b), b[0x0d], audio_le16(b + 0x0e),
		    b[0x10], audio_le16(b + 0x11), audio_le16(b + 0x16));
		return EINVAL;
	}

	fat_bytes = FAT_SIZE_SECTORS * FAT_SECTOR;
	if (fat_bytes > 32u * 1024u) {
		return EINVAL;
	}
	err = audio_emmc_read(MODEM_LBA + 1, FAT_SIZE_SECTORS, fat_fat);
	if (err) {
		return err;
	}
	err = audio_emmc_read(FAT_ROOT_LBA, FAT_ROOT_ENTRIES * 32 / FAT_SECTOR,
	    fat_root);
	if (err) {
		return err;
	}

	cluster = 0;
	for (uint32_t i = 0; i < FAT_ROOT_ENTRIES; i++) {
		const uint8_t *e = fat_root + i * 32;
		char name[13];

		if (e[0] == 0x00) {
			break;
		}
		if (e[0] == 0xe5 || e[0x0b] == 0x0f) {
			continue;
		}
		audio_fat_name(e, name, sizeof(name));
		if (strcasecmp(name, "IMAGE") == 0 && (e[0x0b] & 0x10)) {
			cluster = audio_le16(e + 0x1a) |
			    (audio_le16(e + 0x14) << 16);
			break;
		}
	}
	if (cluster < 2 || cluster >= FAT_MAX_CLUSTER) {
		printf("SWEET AUDIO: IMAGE/ not found in the modem FAT\n");
		return ENOENT;
	}
	off = FAT_DATA_LBA + (cluster - 2) * FAT_SPC;
	err = audio_emmc_read(off, FAT_SPC, fat_image);
	if (err) {
		return err;
	}
	fat_image_len = FAT_CLUSTER_BYTES;
	fat_ready = 1;
	printf("SWEET AUDIO: modem FAT16 open, IMAGE/ cluster %u, %u bytes "
	    "cached\n", cluster, fat_image_len);
	return 0;
}

static int
audio_fat_lookup(const char *name, uint32_t *cluster, uint32_t *size)
{
	if (!fat_ready) {
		return ENOENT;
	}
	for (uint32_t i = 0; i < fat_image_len / 32; i++) {
		const uint8_t *e = fat_image + i * 32;
		char entry[13];

		if (e[0] == 0x00) {
			break;
		}
		if (e[0] == 0xe5 || e[0x0b] == 0x0f || (e[0x0b] & 0x10)) {
			continue;
		}
		audio_fat_name(e, entry, sizeof(entry));
		if (strcasecmp(entry, name) == 0) {
			*cluster = audio_le16(e + 0x1a) |
			    (audio_le16(e + 0x14) << 16);
			*size = audio_le32(e + 0x1c);
			return 0;
		}
	}
	return ENOENT;
}

static int
audio_fat_read(const char *name, void *dst, uint32_t max, uint32_t *out)
{
	uint32_t cluster, size, off = 0;
	int err;

	err = audio_fat_lookup(name, &cluster, &size);
	if (err) {
		printf("SWEET AUDIO: %s not found in IMAGE/\n", name);
		return err;
	}
	if (size > max) {
		printf("SWEET AUDIO: %s is %u bytes, max %u\n", name, size, max);
		return EINVAL;
	}
	while (off < size) {
		uint32_t n = MIN(size - off, FAT_CLUSTER_BYTES);

		err = audio_emmc_read(FAT_DATA_LBA + (cluster - 2) * FAT_SPC,
		    FAT_SPC, fat_bounce);
		if (err) {
			printf("SWEET AUDIO: %s read failed %d at %u\n", name,
			    err, off);
			return err;
		}
		memcpy((uint8_t *)dst + off, fat_bounce, n);
		off += n;
		if (off < size) {
			cluster = audio_fat_next(cluster);
			if (cluster < 2 || cluster >= FAT_MAX_CLUSTER) {
				printf("SWEET AUDIO: %s chain ends at %u/%u\n",
				    name, off, size);
				return EIO;
			}
		}
	}
	if (out != NULL) {
		*out = size;
	}
	return 0;
}

/* Read only the first n bytes of a blob: enough to prove the chain reads. */
static int
audio_fat_peek(const char *name, void *dst, uint32_t n, uint32_t *size)
{
	uint32_t cluster, fsize, off;
	int err;

	err = audio_fat_lookup(name, &cluster, &fsize);
	if (err) {
		printf("SWEET AUDIO: %s not found in IMAGE/\n", name);
		return err;
	}
	if (size != NULL) {
		*size = fsize;
	}
	if (fsize < n || n > FAT_CLUSTER_BYTES) {
		return EINVAL;
	}
	off = FAT_DATA_LBA + (cluster - 2) * FAT_SPC;
	err = audio_emmc_read(off, FAT_SPC, fat_bounce);
	if (err || !fat_ready) {
		return err ? err : EIO;
	}
	memcpy(dst, fat_bounce, n);
	return 0;
}

static int
audio_check_segment(const char *name, uint32_t paddr, uint32_t filesz,
    uint32_t memsz, unsigned *bad)
{
	uint8_t peek[8] = { 0 };
	uint32_t fat_size = 0;
	int err;

	if ((uint64_t)paddr < ADSP_CARVE_PA ||
	    (uint64_t)paddr + memsz > ADSP_CARVE_PA + ADSP_CARVE_SIZE ||
	    memsz < filesz) {
		printf("SWEET AUDIO: %s outside the carve-out: %08x+%08x "
		    "(file %u)\n", name, paddr, memsz, filesz);
		(*bad)++;
		return EINVAL;
	}
	if (filesz == 0) {
		printf("SWEET AUDIO: %-11s %08x memsz %06x bss (no blob)\n",
		    name, paddr, memsz);
		return 0;
	}
	err = audio_fat_peek(name, peek, sizeof(peek), &fat_size);
	if (err) {
		printf("SWEET AUDIO: %s: no readable blob (%d)\n", name, err);
		(*bad)++;
		return err;
	}
	printf("SWEET AUDIO: %-11s %08x memsz %06x file %06x fat %06x "
	    "first %08x\n", name, paddr, memsz, filesz, fat_size,
	    audio_le32(peek));
	if (fat_size != filesz) {
		printf("SWEET AUDIO: %s FAT size %u != filesz %u\n", name,
		    fat_size, filesz);
		(*bad)++;
		return EINVAL;
	}
	return 0;
}

/*
 * The MDT hash segment is a normal program header whose p_flags bits 26:24
 * are 2 (vendor peripheral-loader.c: segment_is_hash()). It is usually
 * PT_NULL, so looking only at p_type misses it; its p_flags live at phdr+24,
 * not phdr+28 (p_align). When p_offset escapes the MDT (the phone's
 * ADSP.MDT does this: the hash is a separate ADSP.Bnn blob), INIT_IMAGE
 * still needs the table physically after the program headers.
 */
struct audio_mdt_hash {
	uint32_t index;         /* program header index of the hash segment */
	uint32_t phoff;         /* ELF e_phoff */
	uint32_t phnum;         /* ELF e_phnum */
	uint32_t phdr_off;      /* hash phdr offset in the MDT */
	uint32_t table_off;     /* phoff + phnum*32: hash data when inline */
	uint32_t offset;        /* hash phdr p_offset (vendor, not trusted) */
	uint32_t length;        /* hash data length */
	int      external;      /* table is not the MDT tail */
};

static int
audio_mdt_hash(const uint8_t *mdt, uint32_t mdt_len,
    struct audio_mdt_hash *out)
{
	uint32_t phoff, phent, phnum, i;

	if (mdt_len < 0x34 || memcmp(mdt, "\177ELF", 4) != 0) {
		return EINVAL;
	}
	phoff = audio_le32(mdt + 28);
	phent = audio_le16(mdt + 42);
	phnum = audio_le16(mdt + 44);
	if (phent != 32 || phoff > mdt_len || phnum == 0 ||
	    phoff + (uint64_t)phnum * 32 > mdt_len) {
		return EINVAL;
	}
	for (i = 0; i < phnum; i++) {
		const uint8_t *ph = mdt + phoff + i * 32;

		if ((audio_le32(ph + 24) & MDT_TYPE_MASK) != MDT_TYPE_HASH) {
			continue;
		}
		out->index = i;
		out->phoff = phoff;
		out->phnum = phnum;
		out->phdr_off = phoff + i * 32;
		out->table_off = phoff + phnum * 32;
		out->offset = audio_le32(ph + 4);
		out->length = audio_le32(ph + 16);
		/* The vendor MDT is header+phdrs+hash even when the hash phdr's
		 * p_offset points somewhere else (p_offset is not trusted). */
		out->external = (uint64_t)out->table_off + out->length >
		    mdt_len;
		return 0;
	}
	return ENOENT;
}

static int
audio_mdt_hash_data(const uint8_t *mdt, uint32_t mdt_len,
    const struct audio_mdt_hash *h, const uint8_t **data)
{
	char name[16];
	uint32_t size = 0;
	int err;

	(void)mdt_len;
	if (!h->external) {
		*data = mdt + h->table_off;
		return 0;
	}
	if (h->length == 0 || h->length > ADSP_HASH_MAX) {
		printf("SWEET AUDIO: hash segment B%02u is %u bytes (max %u)\n",
		    h->index, h->length, ADSP_HASH_MAX);
		return EINVAL;
	}
	if (adsp_hash == NULL &&
	    kmem_alloc(kernel_map, (vm_offset_t *)&adsp_hash, ADSP_HASH_MAX,
	    KMA_DATA | KMA_ZERO, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		printf("SWEET AUDIO: no memory for the ADSP hash table\n");
		return ENOMEM;
	}
	snprintf(name, sizeof(name), "ADSP.B%02u", h->index);
	err = audio_fat_read(name, adsp_hash, ADSP_HASH_MAX, &size);
	if (err) {
		return err;
	}
	if (size != h->length) {
		printf("SWEET AUDIO: %s hash blob is %u bytes, phdr says %u\n",
		    name, size, h->length);
		return EINVAL;
	}
	*data = adsp_hash;
	return 0;
}

static int
audio_phdr_loadable(const uint8_t *ph)
{
	uint32_t flags = audio_le32(ph + 24);

	return audio_le32(ph) == ELF_PT_LOAD &&
	    (flags & MDT_TYPE_MASK) != MDT_TYPE_HASH &&
	    audio_le32(ph + 20) != 0;
}

/*
 * A2: read the ADSP metadata from the modem partition and validate it against
 * the reserved region. Nothing is written to the carve-out and TrustZone is
 * not called; this is the loader's dry run. The hash segment is only located
 * and validated here; its contents are opaque to the AP (the vendor table is
 * not the topaz 8+40*N format), and the blobs are named by phdr index, as
 * Linux does.
 */
static void
audio_firmware(void)
{
	const uint8_t *mdt, *hash = NULL;
	struct audio_mdt_hash mh;
	uint32_t mdt_len = 0, phoff, phnum, phent, i;
	uint32_t bad = 0, found = 0, reloc = 0;
	uint64_t total = 0;
	int err;

	memset(&mh, 0, sizeof(mh));
	if (audio_fat_open() != 0) {
		return;
	}
	if (adsp_mdt == NULL &&
	    kmem_alloc(kernel_map, (vm_offset_t *)&adsp_mdt, ADSP_MDT_MAX,
	    KMA_DATA | KMA_ZERO, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		printf("SWEET AUDIO: no memory for the ADSP MDT\n");
		return;
	}
	audio_announce("read ADSP.MDT from the modem FAT16");
	err = audio_fat_read("ADSP.MDT", adsp_mdt, ADSP_MDT_MAX, &mdt_len);
	if (err) {
		return;
	}
	mdt = adsp_mdt;
	if (mdt_len < 0x34 || memcmp(mdt, "\177ELF", 4) != 0) {
		printf("SWEET AUDIO: ADSP.MDT is not the expected ELF\n");
		return;
	}
	phoff = audio_le32(mdt + 28);
	phent = audio_le16(mdt + 42);
	phnum = audio_le16(mdt + 44);
	printf("SWEET AUDIO: ADSP.MDT %u bytes, entry %08x phoff %u phnum %u "
	    "phent %u\n", mdt_len, audio_le32(mdt + 24), phoff, phnum, phent);
	if (phent != 32 || phoff > mdt_len || phnum == 0 ||
	    phoff + (uint64_t)phnum * 32 > mdt_len) {
		printf("SWEET AUDIO: ADSP.MDT program headers are invalid\n");
		return;
	}
	if (audio_mdt_hash(mdt, mdt_len, &mh) == 0) {
		printf("SWEET AUDIO: ADSP.MDT hash phdr %u off %u len %u "
		    "memsz %u (%s)\n", mh.index, mh.offset, mh.length,
		    audio_le32(mdt + mh.phdr_off + 20),
		    mh.external ? "external" : "inline");
		err = audio_mdt_hash_data(mdt, mdt_len, &mh, &hash);
		if (err == 0 && mh.length >= 16) {
			printf("SWEET AUDIO: hash data %08x %08x %08x %08x "
			    "(vendor table, opaque to the AP)\n",
			    audio_le32(hash), audio_le32(hash + 4),
			    audio_le32(hash + 8), audio_le32(hash + 12));
		}
	} else {
		printf("SWEET AUDIO: ADSP.MDT has no hash segment\n");
	}
	for (i = 0; i < phnum; i++) {
		const uint8_t *ph = mdt + phoff + i * 32;
		char name[16];
		uint32_t flags, paddr, filesz, memsz;

		if (!audio_phdr_loadable(ph)) {
			continue;
		}
		flags = audio_le32(ph + 24);
		paddr = audio_le32(ph + 12);
		filesz = audio_le32(ph + 16);
		memsz = audio_le32(ph + 20);
		snprintf(name, sizeof(name), "ADSP.B%02u", i);
		if (flags & MDT_RELOCATABLE) {
			reloc++;
		}
		found++;
		total += memsz;
		(void)audio_check_segment(name, paddr, filesz, memsz, &bad);
	}
	printf("SWEET AUDIO: ADSP firmware dry run: %u segments, %llu bytes, "
	    "%u bad, %u relocatable\n", found, (unsigned long long)total, bad,
	    reloc);
	if (bad != 0) {
		printf("SWEET AUDIO: NOT loading ADSP (validation failed)\n");
	}
}

/* --- A3: TrustZone PAS load ---------------------------------------------- */

static uint64_t
audio_scm(uint32_t fn, uint64_t arginfo, uint64_t a, uint64_t b, uint64_t c,
    uint64_t *res1)
{
	register uint64_t x0 __asm__("x0") = fn, x1 __asm__("x1") = arginfo,
	    x2 __asm__("x2") = a, x3 __asm__("x3") = b, x4 __asm__("x4") = c,
	    x5 __asm__("x5") = 0, x6 __asm__("x6") = 0, x7 __asm__("x7") = 0;

	for (int n = 0; n < 1000; n++) {
		__asm__ volatile ("smc #0"
		    : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4),
		      "+r"(x5), "+r"(x6), "+r"(x7)
		    :
		    : "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15",
		      "x16", "x17", "memory");
		if (x0 != 1) {
			break;
		}
		x0 = 1;
		x1 = arginfo;
		x2 = a;
		x3 = b;
		x4 = c;
		x5 = 0;
		x7 = 0;
	}
	if (res1 != NULL) {
		*res1 = x1;
	}
	return x0;
}

static int
audio_contig(vm_size_t size, vm_offset_t *va, uint64_t *pa)
{
	ppnum_t pn;

	/*
	 * 0584: below 4 GB, as 0350 does for the eMMC, USB and GPU buffers. With
	 * SWEET_MEM_SIZE the kernel RAM crosses 4 GB, and TrustZone, the LPASS
	 * SMMU tables and the ADSP were only ever tested with low addresses.
	 */
	if (kmem_alloc_contig(kernel_map, va, size, PAGE_MASK,
	    (ppnum_t)((0x100000000ull >> PAGE_SHIFT) - 1), 0,
	    KMA_DATA | KMA_ZERO, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		return ENOMEM;
	}
	pn = pmap_find_phys(kernel_pmap, (addr64_t)*va);
	if (pn == 0) {
		return EIO;
	}
	*pa = ptoa_64(pn);
	return 0;
}

/* Stream one segment blob into the uncached carve-out mapping. */
static int
audio_fat_blob_to_va(const char *name, vm_offset_t dst, uint32_t want)
{
	uint32_t cluster, size, off = 0;
	int err;

	err = audio_fat_lookup(name, &cluster, &size);
	if (err) {
		printf("SWEET AUDIO: %s not found in IMAGE/\n", name);
		return err;
	}
	if (size != want) {
		printf("SWEET AUDIO: %s is %u bytes, expected %u\n", name, size,
		    want);
		return EINVAL;
	}
	while (off < size) {
		uint32_t n = MIN(size - off, FAT_CLUSTER_BYTES);

		if (audio_probe && (off & 0x3ffff) == 0) {
			printf("SWEET AUDIO: %s %u/%u read cluster %u\n", name,
			    off, size, cluster);
			audio_wait(100);
		}
		err = audio_emmc_read(FAT_DATA_LBA + (cluster - 2) * FAT_SPC,
		    FAT_SPC, fat_bounce);
		if (err) {
			printf("SWEET AUDIO: %s read failed %d at %u\n", name,
			    err, off);
			return err;
		}
		if (audio_probe && (off & 0x3ffff) == 0) {
			printf("SWEET AUDIO: %s %u/%u copy to %08x\n", name,
			    off, size, (uint32_t)(dst + off));
			audio_wait(100);
		}
		audio_io_copy(dst + off, fat_bounce, n);
		off += n;
		if (off < size) {
			cluster = audio_fat_next(cluster);
			if (cluster < 2 || cluster >= FAT_MAX_CLUSTER) {
				printf("SWEET AUDIO: %s chain ends at %u/%u\n",
				    name, off, size);
				return EIO;
			}
		}
	}
	return 0;
}

/*
 * The ADSP/Windows lesson: never start the DSP over SMEM state from an earlier
 * run. If the apps<->ADSP partition already holds a $SMP item, refuse unless
 * lavaudforce=1 (the item is printed so the operator can decide).
 */
static int
audio_adsp_stale(void)
{
	const struct smem_toc *toc = (const struct smem_toc *)
	    (smem + SMEM_TOC_OFF);
	const struct smem_toc_entry *te = (const struct smem_toc_entry *)
	    (toc + 1);

	if (memcmp(toc->magic, "$TOC", 4) != 0 || toc->num_entries >
	    SMEM_TOC_ENTRIES) {
		return 0;
	}
	for (uint32_t i = 0; i < toc->num_entries; i++) {
		const struct smem_part *p;
		uint8_t *e, *end;

		if (te[i].offset == 0 || te[i].host0 != SMEM_APPS_HOST ||
		    te[i].host1 != SMEM_ADSP_PID) {
			continue;
		}
		p = (const struct smem_part *)(smem + te[i].offset);
		if (memcmp(p->magic, "$PRT", 4) != 0 ||
		    p->free_uncached > p->size) {
			return 0;
		}
		e = (uint8_t *)p + sizeof(*p);
		end = (uint8_t *)p + p->free_uncached;
		while (e + sizeof(struct smem_item) <= end) {
			const struct smem_item *h = (const struct smem_item *)e;
			uint32_t magic;

			if (h->canary != SMEM_ITEM_CANARY) {
				break;
			}
			if (h->pad_data <= h->size && h->size != 0) {
				memcpy(&magic, e + sizeof(*h) + h->pad_hdr, 4);
				if (magic == SMP2P_MAGIC) {
					printf("SWEET AUDIO: ADSP SMEM item %u "
					    "from an earlier run\n",
					    (unsigned)h->item);
					return 1;
				}
			}
			e += sizeof(*h) + h->pad_hdr + h->size;
		}
	}
	return 0;
}

/* Walk the MDT entries once, calling cb for every loadable segment. The hash
 * segment is opaque to the AP; Linux loads every PT_LOAD phdr that is not the
 * hash and names the blob after the phdr index. */
typedef int (*audio_mdt_seg_cb)(const char *name, uint32_t paddr,
    uint32_t filesz, uint32_t memsz, void *arg);

static int
audio_mdt_walk(const uint8_t *mdt, uint32_t mdt_len, audio_mdt_seg_cb cb,
    void *arg)
{
	uint32_t phoff, phnum, phent, i;
	int err;

	if (mdt_len < 0x34 || memcmp(mdt, "\177ELF", 4) != 0) {
		return EINVAL;
	}
	phoff = audio_le32(mdt + 28);
	phent = audio_le16(mdt + 42);
	phnum = audio_le16(mdt + 44);
	if (phent != 32 || phoff > mdt_len || phnum == 0 ||
	    phoff + (uint64_t)phnum * 32 > mdt_len) {
		return EINVAL;
	}
	for (i = 0; i < phnum; i++) {
		const uint8_t *ph = mdt + phoff + i * 32;
		char name[16];
		uint32_t paddr, filesz, memsz;

		if (!audio_phdr_loadable(ph)) {
			continue;
		}
		paddr = audio_le32(ph + 12);
		filesz = audio_le32(ph + 16);
		memsz = audio_le32(ph + 20);
		snprintf(name, sizeof(name), "ADSP.B%02u", i);
		err = cb(name, paddr, filesz, memsz, arg);
		if (err) {
			return err;
		}
	}
	return 0;
}

struct pas_range {
	uint32_t start, end;
	uint32_t bad;
	uint32_t entry;
	int entry_ok;
};

static int
audio_range_cb(const char *name, uint32_t paddr, uint32_t filesz,
    uint32_t memsz, void *arg)
{
	struct pas_range *r = arg;

	(void)name;
	if ((uint64_t)paddr < ADSP_CARVE_PA ||
	    (uint64_t)paddr + memsz > ADSP_CARVE_PA + ADSP_CARVE_SIZE ||
	    memsz < filesz) {
		r->bad++;
		return EINVAL;
	}
	if (paddr < r->start) {
		r->start = paddr;
	}
	if (paddr + memsz > r->end) {
		r->end = paddr + memsz;
	}
	if (r->entry >= paddr && r->entry < paddr + memsz) {
		r->entry_ok = 1;
	}
	return 0;
}

struct pas_copy {
	vm_offset_t region;
	uint32_t start;
	uint32_t bad;
};

static int
audio_copy_cb(const char *name, uint32_t paddr, uint32_t filesz,
    uint32_t memsz, void *arg)
{
	struct pas_copy *c = arg;
	int err;

	if (filesz != 0) {
		err = audio_fat_blob_to_va(name,
		    c->region + (paddr - c->start), filesz);
		if (err) {
			c->bad++;
			return err;
		}
	}
	if (memsz > filesz) {
		audio_io_zero(c->region + (paddr - c->start) + filesz,
		    memsz - filesz);
	}
	printf("SWEET AUDIO: loaded %-11s %08x filesz %06x memsz %06x\n",
	    name, paddr, filesz, memsz);
	return 0;
}

/*
 * A3: copy the metadata and the segments into the ADSP carve-out and let
 * TrustZone authenticate and start the DSP. Every SCM call is announced and
 * the sequence stops at the first non-zero return; nothing is touched after
 * AUTH_AND_RESET (the region belongs to the secure side then).
 */
/*
 * Read-only probe of the carve-out mapping, gated by lavaudprobe=1. If a
 * read wedges, the preceding line names the address; if the bootloader or
 * TZ left the firmware preloaded, these words show the blob headers. The
 * audio handoff says the ADSP firmware may already be mapped from the
 * carve-out, so this decides whether the copy is needed at all.
 */
static void
audio_carve_probe(vm_offset_t region)
{
	static const uint32_t offs[] = {
		0x000000, 0x010000, 0x01f000, 0x020000, 0x021000,
		0x030000, 0x800000, 0x1000000, 0x1df0000,
	};

	audio_announce("read the ADSP carve-out at nine offsets "
	    "(lavaudprobe=1)");
	for (uint32_t i = 0; i < sizeof(offs) / sizeof(offs[0]); i++) {
		printf("SWEET AUDIO: carve %08x about to read\n", offs[i]);
		audio_wait(100);
		printf("SWEET AUDIO: carve %08x = %08x\n", offs[i],
		    audio_rd(region, offs[i]));
	}
}


static void
audio_pas_load(void)
{
	struct pas_range range = { 0xffffffffu, 0, 0, 0, 0 };
	struct audio_mdt_hash mh;
	const uint8_t *hash = NULL;
	struct pas_copy copy;
	vm_offset_t meta_va = 0, region_va = 0;
	uint64_t meta_pa = 0, res = 0, ret;
	uint32_t mdt_len = 0, hsz = 0, meta_size = 0;
	int err;

	memset(&mh, 0, sizeof(mh));
	if (audio_step < 4) {
		return;
	}
	if (smem == 0) {
		printf("SWEET AUDIO: no SMEM mapping; refusing PAS\n");
		return;
	}
	if (audio_adsp_stale()) {
		if (!audio_force) {
			printf("SWEET AUDIO: refusing to start the ADSP over an "
			    "earlier run (lavaudforce=1 overrides)\n");
			return;
		}
		printf("SWEET AUDIO: lavaudforce=1, continuing over stale "
		    "SMEM\n");
	}
	if (audio_fat_open() != 0) {
		return;
	}
	if (adsp_mdt == NULL &&
	    kmem_alloc(kernel_map, (vm_offset_t *)&adsp_mdt, ADSP_MDT_MAX,
	    KMA_DATA | KMA_ZERO, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		printf("SWEET AUDIO: no memory for the ADSP MDT\n");
		return;
	}
	audio_announce("read ADSP.MDT for the PAS load");
	if (audio_fat_read("ADSP.MDT", adsp_mdt, ADSP_MDT_MAX, &mdt_len)) {
		return;
	}
	if (audio_mdt_hash(adsp_mdt, mdt_len, &mh) != 0) {
		printf("SWEET AUDIO: ADSP.MDT has no hash segment; refusing "
		    "PAS\n");
		return;
	}
	err = audio_mdt_hash_data(adsp_mdt, mdt_len, &mh, &hash);
	if (err) {
		printf("SWEET AUDIO: ADSP hash table is not readable (%d); "
		    "refusing PAS\n", err);
		return;
	}
	hsz = mh.table_off;
	/* The vendor metadata block is ELF header + program headers + hash
	 * table; the MDT is exactly that concatenation on this firmware even
	 * though the hash phdr's p_offset says otherwise. */
	meta_size = hsz + mh.length;
	if (mh.length == 0 || (uint64_t)hsz + mh.length > ADSP_MDT_MAX) {
		printf("SWEET AUDIO: ADSP metadata %u+%u does not fit; "
		    "refusing PAS\n", hsz, mh.length);
		return;
	}
	printf("SWEET AUDIO: ADSP metadata %u bytes (phdrs %u + hash B%02u "
	    "%u, %s)\n", meta_size, hsz, mh.index, mh.length,
	    mh.external ? "external" : "inline");
	range.entry = audio_le32(adsp_mdt + 24);
	if (audio_mdt_walk(adsp_mdt, mdt_len, audio_range_cb, &range) ||
	    range.bad != 0) {
		printf("SWEET AUDIO: segment ranges are not usable; refusing "
		    "PAS\n");
		return;
	}
	if (range.end <= range.start) {
		printf("SWEET AUDIO: empty ADSP image; refusing PAS\n");
		return;
	}
	range.start &= ~0xfffu;
	range.end = (range.end + 0xfffu) & ~0xfffu;
	printf("SWEET AUDIO: ADSP image %08x..%08x (%u bytes), entry %08x "
	    "%s\n", range.start, range.end, range.end - range.start,
	    range.entry, range.entry_ok ? "in range" : "OUTSIDE");
	if (!range.entry_ok) {
		printf("SWEET AUDIO: entry is outside every segment; refusing "
		    "PAS\n");
		return;
	}

	if (audio_contig((meta_size + 0xfffu) & ~0xfffu, &meta_va, &meta_pa)) {
		printf("SWEET AUDIO: no contiguous MDT buffer\n");
		return;
	}
	/* INIT_IMAGE wants the ELF header + program headers + hash table as
	 * one contiguous block (vendor pil_init_image_trusted). */
	memcpy((void *)meta_va, adsp_mdt, hsz);
	memcpy((void *)(meta_va + hsz), hash, mh.length);
	flush_dcache64((addr64_t)meta_pa, meta_size, TRUE);

	region_va = ml_io_map_unmappable(range.start, range.end - range.start,
	    VM_WIMG_IO);
	if (region_va == 0) {
		printf("SWEET AUDIO: ADSP carve-out map failed\n");
		return;
	}

	audio_announce("SCM PIL INIT_IMAGE (ADSP metadata)");
	ret = audio_scm(SCM_FN(SCM_SVC_PIL, PIL_INIT_IMAGE),
	    2 | (SCM_ARG_RW << 6), PAS_ID_ADSP, meta_pa, 0, &res);
	printf("SWEET AUDIO: PAS init_image: ret %llx res %llx\n",
	    (unsigned long long)ret, (unsigned long long)res);
	if (ret != 0 || res != 0) {
		return;
	}
	audio_announce("SCM PIL MEM_SETUP (ADSP carve-out)");
	ret = audio_scm(SCM_FN(SCM_SVC_PIL, PIL_MEM_SETUP), 3, PAS_ID_ADSP,
	    range.start, range.end - range.start, &res);
	printf("SWEET AUDIO: PAS mem_setup: ret %llx res %llx\n",
	    (unsigned long long)ret, (unsigned long long)res);
	if (ret != 0 || res != 0) {
		return;
	}

	audio_carve_probe(region_va);
	if (!audio_copy) {
		printf("SWEET AUDIO: skipping the segment copy (lavaudcopy=0); "
		    "trusting the carve-out as-is\n");
	} else {
		copy.region = region_va;
		copy.start = range.start;
		copy.bad = 0;
		audio_announce("copy every ADSP segment into the carve-out");
		err = audio_mdt_walk(adsp_mdt, mdt_len, audio_copy_cb, &copy);
		if (err || copy.bad != 0) {
			printf("SWEET AUDIO: segment copy failed (%d, %u bad); "
			    "not authenticating\n", err, copy.bad);
			return;
		}
		/*
		 * The carve-out is mapped Device-nGnRnE (VM_WIMG_IO); the byte
		 * stores bypass the cache, so no cache maintenance is needed.
		 * Do NOT flush_dcache64() this range: it is no-map, so
		 * phystokv_range() can return a zero-length run and spin (the
		 * lavaud=4 copy boot wedged here after loading B22).
		 */
	}

	audio_announce("SCM PIL AUTH_AND_RESET (start the ADSP)");
	ret = audio_scm(SCM_FN(SCM_SVC_PIL, PIL_AUTH_RESET), 1, PAS_ID_ADSP,
	    0, 0, &res);
	printf("SWEET AUDIO: PAS auth_and_reset: ret %llx res %llx\n",
	    (unsigned long long)ret, (unsigned long long)res);
	if (ret != 0 || res != 0) {
		printf("SWEET AUDIO: TrustZone refused the ADSP image\n");
		return;
	}
	audio_wait(100);
	if (q6ss != 0 && lpass_on) {
		printf("SWEET AUDIO: after auth: q6 reset %08x pwr %08x "
		    "bhs62 %08x\n", audio_rd(q6ss, Q6SS_RESET),
		    audio_rd(q6ss, Q6SS_PWR_CTL),
		    audio_rd(q6ss, Q6V62_BHS_STATUS));
	} else {
		printf("SWEET AUDIO: not reading the Q6SS after auth (LPASS "
		    "domain reported off)\n");
	}
	printf("SWEET AUDIO: ADSP started; next step is SMP2P/GLINK\n");
}

/* --- A4: read-only inventory of what the ADSP published after PAS --------- */

static void audio_smem_part(const char *tag,
    const struct smem_toc_entry *te);

static int
audio_adsp_smp2p_present(void)
{
	const struct smem_toc *toc = (const struct smem_toc *)
	    (smem + SMEM_TOC_OFF);
	const struct smem_toc_entry *te = (const struct smem_toc_entry *)
	    (toc + 1);

	if (smem == 0 || memcmp(toc->magic, "$TOC", 4) != 0 ||
	    toc->num_entries > SMEM_TOC_ENTRIES) {
		return 0;
	}
	for (uint32_t i = 0; i < toc->num_entries; i++) {
		const struct smem_part *p;
		uint8_t *e, *end;

		if (te[i].offset == 0 || te[i].host0 != SMEM_APPS_HOST ||
		    te[i].host1 != SMEM_ADSP_PID) {
			continue;
		}
		p = (const struct smem_part *)(smem + te[i].offset);
		if (memcmp(p->magic, "$PRT", 4) != 0 ||
		    p->free_uncached > p->size) {
			return 0;
		}
		e = (uint8_t *)p + sizeof(*p);
		end = (uint8_t *)p + p->free_uncached;
		while (e + sizeof(struct smem_item) <= end) {
			const struct smem_item *h = (const struct smem_item *)e;
			uint32_t magic;

			if (h->canary != SMEM_ITEM_CANARY) {
				break;
			}
			if (h->pad_data <= h->size && h->size != 0) {
				memcpy(&magic, e + sizeof(*h) + h->pad_hdr, 4);
				if (magic == SMP2P_MAGIC) {
					return 1;
				}
			}
			e += sizeof(*h) + h->pad_hdr + h->size;
		}
	}
	return 0;
}

/*
 * A4: after AUTH_AND_RESET the ADSP creates its own SMP2P item and, once the
 * AP side exists, marks slave-kernel ready. This step only reads: it waits up
 * to 3 s for the item, then dumps the whole apps<->ADSP partition (item ids,
 * sizes, $SMP headers and entry values) and the GLINK candidates. The vendor
 * smem.h for this phone gives the ids: AP 429, ADSP 443, GLINK 478/479/480;
 * the dump confirms them and shows the slave-kernel state.
 */
static int
audio_item_present(uint16_t want)
{
	const struct smem_toc *toc = (const struct smem_toc *)
	    (smem + SMEM_TOC_OFF);
	const struct smem_toc_entry *te = (const struct smem_toc_entry *)
	    (toc + 1);

	if (smem == 0 || memcmp(toc->magic, "$TOC", 4) != 0 ||
	    toc->num_entries > SMEM_TOC_ENTRIES) {
		return 0;
	}
	for (uint32_t i = 0; i < toc->num_entries; i++) {
		const struct smem_part *p;
		uint8_t *e, *end;

		if (te[i].offset == 0 || te[i].host0 != SMEM_APPS_HOST ||
		    te[i].host1 != SMEM_ADSP_PID) {
			continue;
		}
		p = (const struct smem_part *)(smem + te[i].offset);
		if (memcmp(p->magic, "$PRT", 4) != 0 ||
		    p->free_uncached > p->size) {
			return 0;
		}
		e = (uint8_t *)p + sizeof(*p);
		end = (uint8_t *)p + p->free_uncached;
		while (e + sizeof(struct smem_item) <= end) {
			const struct smem_item *h = (const struct smem_item *)e;

			if (h->canary != SMEM_ITEM_CANARY) {
				break;
			}
			if (h->item == want) {
				return 1;
			}
			e += sizeof(*h) + h->pad_hdr + h->size;
		}
	}
	return 0;
}

static void
audio_adsp_inventory(void)
{
	const struct smem_toc *toc = (const struct smem_toc *)
	    (smem + SMEM_TOC_OFF);
	const struct smem_toc_entry *te = (const struct smem_toc_entry *)
	    (toc + 1);
	uint32_t found = 0;
	int present = 0;

	if (audio_step < 5) {
		return;
	}
	if (smem == 0) {
		printf("SWEET AUDIO: no SMEM mapping; no ADSP inventory\n");
		return;
	}
	audio_announce("wait for the ADSP SMP2P item after PAS (read only)");
	for (int i = 0; i < 30; i++) {
		if (audio_adsp_smp2p_present()) {
			present = 1;
			break;
		}
		audio_wait(100);
	}
	printf("SWEET AUDIO: ADSP SMP2P item %s after 3 s\n",
	    present ? "present" : "absent");
	if (memcmp(toc->magic, "$TOC", 4) != 0 ||
	    toc->num_entries > SMEM_TOC_ENTRIES) {
		printf("SWEET AUDIO: no SMEM TOC; no inventory\n");
		return;
	}
	for (uint32_t i = 0; i < toc->num_entries; i++) {
		if (te[i].offset == 0 || te[i].host0 != SMEM_APPS_HOST ||
		    te[i].host1 != SMEM_ADSP_PID) {
			continue;
		}
		audio_smem_part("adsp-after-start", &te[i]);
		found++;
	}
	printf("SWEET AUDIO: ADSP inventory: %u partition(s)\n", found);
	printf("SWEET AUDIO: ids: out %u %s, in %u %s, glink %u/%u/%u %u/%u/%u\n",
	    SMEM_ITEM_SMP2P_OUT,
	    audio_item_present(SMEM_ITEM_SMP2P_OUT) ? "yes" : "no",
	    SMEM_ITEM_SMP2P_IN,
	    audio_item_present(SMEM_ITEM_SMP2P_IN) ? "yes" : "no",
	    SMEM_ITEM_GLINK_DESC, SMEM_ITEM_GLINK_FIFO0,
	    SMEM_ITEM_GLINK_FIFO1,
	    audio_item_present(SMEM_ITEM_GLINK_DESC),
	    audio_item_present(SMEM_ITEM_GLINK_FIFO0),
	    audio_item_present(SMEM_ITEM_GLINK_FIFO1));
	if (q6ss != 0 && lpass_on) {
		printf("SWEET AUDIO: q6 after start: reset %08x pwr %08x "
		    "bhs62 %08x\n", audio_rd(q6ss, Q6SS_RESET),
		    audio_rd(q6ss, Q6SS_PWR_CTL),
		    audio_rd(q6ss, Q6V62_BHS_STATUS));
	}
	if (!present) {
		printf("SWEET AUDIO: the ADSP did not publish SMP2P; A5 must "
		    "create the AP-side item and kick\n");
	}
}

/* --- A5: SMP2P out 429 + kick + slave-kernel ------------------------------ */

static struct smem_part *
audio_smem_find_part(void)
{
	const struct smem_toc *toc = (const struct smem_toc *)
	    (smem + SMEM_TOC_OFF);
	const struct smem_toc_entry *te = (const struct smem_toc_entry *)
	    (toc + 1);

	if (smem == 0 || memcmp(toc->magic, "$TOC", 4) != 0 ||
	    toc->num_entries > SMEM_TOC_ENTRIES) {
		return NULL;
	}
	for (uint32_t i = 0; i < toc->num_entries; i++) {
		struct smem_part *p;

		if (te[i].offset == 0 || te[i].host0 != SMEM_APPS_HOST ||
		    te[i].host1 != SMEM_ADSP_PID) {
			continue;
		}
		p = (struct smem_part *)(smem + te[i].offset);
		if (memcmp(p->magic, "$PRT", 4) == 0 &&
		    p->free_uncached <= p->size) {
			return p;
		}
	}
	return NULL;
}

static void *
audio_smem_get_item(uint16_t want, uint32_t *payload)
{
	struct smem_part *p = audio_smem_find_part();
	uint8_t *e, *end;
	uint32_t n = 0;

	if (p == NULL) {
		return NULL;
	}
	e = (uint8_t *)p + sizeof(*p);
	end = (uint8_t *)p + p->free_uncached;
	while (e + sizeof(struct smem_item) <= end) {
		const struct smem_item *h = (const struct smem_item *)e;

		if (++n > 64) {
			printf("SWEET AUDIO: SMEM item scan did not terminate\n");
			break;
		}
		if (h->canary != SMEM_ITEM_CANARY) {
			break;
		}
		if (h->item == want) {
			if (payload != NULL) {
				*payload = h->size - h->pad_data;
			}
			return e + sizeof(*h) + h->pad_hdr;
		}
		e += sizeof(*h) + h->pad_hdr + h->size;
	}
	return NULL;
}

static int
audio_smem_lock(void)
{
	if (tcsr == 0) {
		return 0;
	}
	for (int i = 0; i < 1000; i++) {
		audio_wr(tcsr, SMEM_HWLOCK * 0x1000, HWLOCK_APPS_ID);
		if ((audio_rd(tcsr, SMEM_HWLOCK * 0x1000) & 0xffffu) ==
		    HWLOCK_APPS_ID) {
			return 1;
		}
		audio_wait(1);
	}
	printf("SWEET AUDIO: SMEM hwlock busy (owner %08x)\n",
	    audio_rd(tcsr, SMEM_HWLOCK * 0x1000));
	return 0;
}

static void
audio_smem_unlock(void)
{
	if (tcsr != 0) {
		audio_wr(tcsr, SMEM_HWLOCK * 0x1000, 0);
	}
}

/*
 * qcom_smem_alloc_private(): append a private entry at offset_free_uncached,
 * under the SMEM hwlock. The item must not exist yet; existing items are
 * returned as-is.
 */
static void *
audio_smem_alloc_item(uint16_t item, uint32_t size)
{
	struct smem_part *p = audio_smem_find_part();
	struct smem_item *h;
	uint32_t aligned, need;
	uint8_t *data = NULL;

	if (p == NULL) {
		printf("SWEET AUDIO: no apps<->adsp SMEM partition\n");
		return NULL;
	}
	aligned = (size + 7u) & ~7u;
	need = sizeof(*h) + aligned;
	if (!audio_smem_lock()) {
		return NULL;
	}
	/* re-check under the lock; another host may have allocated it */
	data = audio_smem_get_item(item, NULL);
	if (data != NULL) {
		audio_smem_unlock();
		printf("SWEET AUDIO: SMEM item %u already exists, reusing\n",
		    (unsigned)item);
		return data;
	}
	if (p->free_uncached + need >= p->free_cached) {
		audio_smem_unlock();
		printf("SWEET AUDIO: SMEM partition full (%05x + %x >= %05x)\n",
		    p->free_uncached, need, p->free_cached);
		return NULL;
	}
	h = (struct smem_item *)((uint8_t *)p + p->free_uncached);
	h->canary = SMEM_ITEM_CANARY;
	h->item = item;
	h->size = aligned;
	h->pad_data = (uint16_t)(aligned - size);
	h->pad_hdr = 0;
	h->rsvd = 0;
	data = (uint8_t *)h + sizeof(*h);
	audio_io_zero((vm_offset_t)data, aligned);
	__asm__ volatile("dsb sy" ::: "memory");
	p->free_uncached += need;
	__asm__ volatile("dsb sy" ::: "memory");
	audio_smem_unlock();
	printf("SWEET AUDIO: SMEM item %u allocated (%u bytes at %05x)\n",
	    (unsigned)item, size, (uint32_t)((uint8_t *)h - (uint8_t *)p));
	return data;
}

static void
audio_smp2p_out_init(void)
{
	struct smp2p_hdr h;
	struct smp2p_entry e;
	void *data;
	uint32_t payload = 0;

	if (audio_step < 6) {
		return;
	}
	if (smem == 0) {
		printf("SWEET AUDIO: no SMEM mapping; no SMP2P out\n");
		return;
	}
	if (tcsr == 0) {
		tcsr = ml_io_map(TCSR_MUTEX_PA, TCSR_MUTEX_SIZE);
		if (tcsr == 0) {
			printf("SWEET AUDIO: TCSR mutex map failed; no SMP2P "
			    "out\n");
			return;
		}
	}
	audio_announce("create the AP SMP2P item 429 (first SMEM write)");
	data = audio_smem_alloc_item(SMEM_ITEM_SMP2P_OUT,
	    sizeof(struct smp2p_hdr) +
	    SMP2P_MAX_ENTRY * sizeof(struct smp2p_entry));
	if (data == NULL) {
		return;
	}
	(void)payload;
	memset(&h, 0, sizeof(h));
	h.magic = SMP2P_MAGIC;
	h.feature_version = 1;                  /* version 1, no features */
	h.rem_loc_proc_id = (uint32_t)SMEM_ADSP_PID << 16;  /* local 0 */
	h.valid_total_ent = (2u << 16) | 16u;   /* 2 valid of 16 */
	h.flags = 0;
	audio_io_copy((vm_offset_t)data, &h, sizeof(h));
	memset(&e, 0, sizeof(e));
	strlcpy(e.name, "master-kernel", sizeof(e.name));
	e.value = 0;
	audio_io_copy((vm_offset_t)data + sizeof(h), &e, sizeof(e));
	memset(&e, 0, sizeof(e));
	strlcpy(e.name, "sleepstate", sizeof(e.name));
	e.value = 1;
	audio_io_copy((vm_offset_t)data + sizeof(h) + sizeof(e), &e,
	    sizeof(e));

	smp2p_in = audio_smem_get_item(SMEM_ITEM_SMP2P_IN, &smp2p_in_len);
	printf("SWEET AUDIO: cached ADSP item 443: %s payload %u magic %08x\n",
	    smp2p_in != NULL ? "yes" : "no", smp2p_in_len,
	    smp2p_in != NULL ? audio_le32(smp2p_in) : 0);
	printf("SWEET AUDIO: smp2p out item %u ready; kicking APCS bit 10\n",
	    SMEM_ITEM_SMP2P_OUT);
	audio_wr(apcs, 0x008, 0x400u);
}

static uint32_t
audio_smp2p_in_value(const char *name, int *found)
{
	const uint8_t *data = smp2p_in;
	const struct smp2p_hdr *h;
	uint32_t fv, rl, vt, valid;

	if (found != NULL) {
		*found = 0;
	}
	if (data == NULL || smp2p_in_len < sizeof(*h)) {
		/* Fallback for a boot that did not cache it yet. */
		data = audio_smem_get_item(SMEM_ITEM_SMP2P_IN, NULL);
	}
	if (data == NULL) {
		return 0;
	}
	h = (const struct smp2p_hdr *)data;
	if (h->magic != SMP2P_MAGIC) {
		return 0;
	}
	fv = h->feature_version;
	rl = h->rem_loc_proc_id;
	vt = h->valid_total_ent;
	(void)fv;
	(void)rl;
	valid = vt >> 16;
	for (uint32_t i = 0; i < valid && i < SMP2P_MAX_ENTRY; i++) {
		const struct smp2p_entry *e = (const struct smp2p_entry *)
		    (data + sizeof(*h) + i * sizeof(*e));
		char entry[sizeof(e->name) + 1];

		memcpy(entry, e->name, sizeof(e->name));
		entry[sizeof(e->name)] = '\0';
		if (strcmp(entry, name) == 0) {
			if (found != NULL) {
				*found = 1;
			}
			return e->value;
		}
	}
	return 0;
}

static void audio_smp2p_item(const uint8_t *data, uint32_t len);

static void
audio_smp2p_wait_ready(void)
{
	uint32_t last = 0xffffffffu;
	int found = 0;

	if (audio_step < 6) {
		return;
	}
	audio_announce("wait for ADSP item 443 and slave-kernel READY");
	if (smp2p_in != NULL) {
		const struct smp2p_hdr *h = (const struct smp2p_hdr *)smp2p_in;

		printf("SWEET AUDIO: cached 443 hdr magic %08x fv %08x rl %08x "
		    "vt %08x\n", h->magic, h->feature_version,
		    h->rem_loc_proc_id, h->valid_total_ent);
		printf("SWEET AUDIO: 443 entries before the wait:\n");
		audio_smp2p_item(smp2p_in, smp2p_in_len);
		printf("SWEET AUDIO: 443 entry dump done\n");
	}
	/* The ADSP only fills the 443 entries after it has seen the AP's 429. */
	audio_wait(3000);
	printf("SWEET AUDIO: 443 wait loop start\n");
	for (int i = 0; i < 50; i++) {
		uint32_t v;

		if (i < 2) {
			printf("SWEET AUDIO: 443 value call %d\n", i);
		}
		v = audio_smp2p_in_value("slave-kernel", &found);

		if (audio_probe && (i % 5) == 0) {
			printf("SWEET AUDIO: 443 wait t=%d found %d v %08x\n",
			    i, found, v);
		}
		if (found && v != last) {
			last = v;
			printf("SWEET AUDIO: smp2p in 443 slave-kernel %08x "
			    "(t=%d00 ms)\n", v, i);
		}
		if (found && (v & 1u)) {
			printf("SWEET AUDIO: ADSP READY (slave-kernel %08x)\n",
			    v);
			return;
		}
		audio_wait(100);
	}
	if (found) {
		printf("SWEET AUDIO: ADSP item 443 present, slave-kernel %08x "
		    "never READY\n", last);
	} else {
		printf("SWEET AUDIO: ADSP item 443 never appeared\n");
	}
}

/* --- F3: GLINK lpass (SMEM native) and the APR channel ------------------- */

static void
glink_mb(void)
{
	__asm__ volatile("dsb sy" ::: "memory");
}

static uint32_t
glink_desc_rd(uint32_t i)
{
	return audio_rd((vm_offset_t)glink_desc, i * 4);
}

static void
glink_desc_wr(uint32_t i, uint32_t v)
{
	audio_wr((vm_offset_t)glink_desc, i * 4, v);
}

static uint32_t
glink_rx_avail(void)
{
	uint32_t h, t;

	if (glink_rx == NULL) {
		return 0;
	}
	h = glink_desc_rd(3);
	t = glink_desc_rd(2);
	return h >= t ? h - t : glink_rx_len - t + h;
}

static void
glink_rx_peek(uint32_t off, void *dst, uint32_t n)
{
	uint8_t *d = dst;
	uint32_t t = glink_desc_rd(2) + off;
	uint32_t i;

	if (t >= glink_rx_len) {
		t -= glink_rx_len;
	}
	for (i = 0; i < n; i++) {
		d[i] = glink_rx[t];
		if (++t == glink_rx_len) {
			t = 0;
		}
	}
}

static void
glink_rx_advance(uint32_t n)
{
	uint32_t t = glink_desc_rd(2) + n;

	if (t >= glink_rx_len) {
		t -= glink_rx_len;
	}
	glink_mb();
	glink_desc_wr(2, t);
}

static uint32_t
glink_tx_put(uint32_t head, const void *src, uint32_t n)
{
	const uint8_t *s = src;
	uint32_t n1 = MIN(n, GLINK_TX_SIZE - head);

	audio_io_copy((vm_offset_t)(glink_tx + head), s, n1);
	if (n > n1) {
		audio_io_copy((vm_offset_t)glink_tx, s + n1, n - n1);
	}
	head += n;
	return head >= GLINK_TX_SIZE ? head - GLINK_TX_SIZE : head;
}

static int
glink_tx_write(const void *hdr, uint32_t hlen, const void *data,
    uint32_t dlen)
{
	uint32_t head = 0, tail = 0, avail = 0, need;
	int n;

	if (glink_desc == NULL || glink_tx == NULL || apcs == 0) {
		return 0;
	}
	need = (hlen + dlen + 7) & ~7u;
	for (n = 0; n < 1000; n++) {
		head = glink_desc_rd(1);
		tail = glink_desc_rd(0);
		avail = tail <= head ? GLINK_TX_SIZE - head + tail :
		    tail - head;
		avail = avail < 8 ? 0 : avail - 8;
		if (avail >= need) {
			break;
		}
		audio_wait(1);
	}
	if (n == 1000) {
		printf("SWEET AUDIO: glink TX full (head %x tail %x)\n", head,
		    tail);
		return 0;
	}
	head = glink_tx_put(head, hdr, hlen);
	if (dlen != 0) {
		head = glink_tx_put(head, data, dlen);
	}
	head = (head + 7) & ~7u;
	if (head >= GLINK_TX_SIZE) {
		head -= GLINK_TX_SIZE;
	}	glink_mb();
	glink_desc_wr(1, head);
	glink_mb();
	audio_wr(apcs, 0x008, 1u << GLINK_IRQ_BIT);
	glink_mb();
	glink_tx_msgs++;
	return 1;
}

static void
glink_cmd(uint16_t cmd, uint16_t p1, uint32_t p2)
{
	struct glink_msg m = { cmd, p1, p2 };

	(void)glink_tx_write(&m, sizeof(m), NULL, 0);
}

static void
glink_open(void)
{
	struct {
		struct glink_msg m;
		char name[16];
	} __attribute__((packed)) req;

	memset(&req, 0, sizeof(req));
	req.m.cmd = GCMD_OPEN;
	req.m.p1 = GLINK_LCID;
	req.m.p2 = sizeof(GLINK_CHAN_NAME);
	memcpy(req.name, GLINK_CHAN_NAME, sizeof(GLINK_CHAN_NAME));
	(void)glink_tx_write(&req, sizeof(struct glink_msg) +
	    sizeof(GLINK_CHAN_NAME), NULL, 0);
	glink_open_sent = 1;
}

static void
glink_intents(uint32_t count, uint32_t size)
{
	struct {
		struct glink_msg m;
		uint32_t pair[2 * GLINK_OUR_INTENTS];
	} __attribute__((packed)) m;

	memset(&m, 0, sizeof(m));
	m.m.cmd = GCMD_INTENT;
	m.m.p1 = GLINK_LCID;
	m.m.p2 = count;
	for (uint32_t i = 0; i < count && i < GLINK_OUR_INTENTS; i++) {
		m.pair[2 * i] = size;
		m.pair[2 * i + 1] = glink_next_intent++;
	}
	(void)glink_tx_write(&m, sizeof(struct glink_msg) + 8 * count, NULL,
	    0);
}

static int
glink_send_apr_pkt(uint8_t dest_svc, uint16_t src_port, uint16_t dest_port,
    uint32_t opcode,
    const void *payload, uint32_t payload_len, uint32_t token)
{
	struct apr_hdr a;
	struct glink_data_hdr h;
	uint8_t buf[GLINK_DATA_MAX];
	unsigned i;

	if (sizeof(a) + payload_len > sizeof(buf)) {
		return 0;
	}
	memset(&a, 0, sizeof(a));
	a.hdr_field = (uint16_t)((2u << 8) | (5u << 4) | 0u);
	a.pkt_size = (uint16_t)(sizeof(a) + payload_len);
	a.src_svc = dest_svc;
	a.src_domain = APR_DOMAIN_APPS;
	a.src_port = src_port;
	a.dest_svc = dest_svc;
	a.dest_domain = APR_DOMAIN_ADSP;
	a.dest_port = dest_port;
	a.token = token;
	a.opcode = opcode;
	memcpy(buf, &a, sizeof(a));
	if (payload_len != 0) {
		memcpy(buf + sizeof(a), payload, payload_len);
	}

	for (i = 0; i < glink_ri_count; i++) {
		if (!glink_ri[i].used &&
		    glink_ri[i].size >= sizeof(a) + payload_len) {
			break;
		}
	}
	if (i == glink_ri_count) {
		if (!audio_dev_ready) {
			printf("SWEET AUDIO: no remote GLINK intent for APR svc %u "
			    "opcode %08x (%u)\n", dest_svc, opcode, glink_ri_count);
		}
		return 0;
	}
	h.m.cmd = GCMD_TX_DATA;
	h.m.p1 = GLINK_LCID;
	h.m.p2 = glink_ri[i].id;
	h.chunk = (uint32_t)(sizeof(a) + payload_len);
	h.left = 0;
	glink_ri[i].used = 1;
	if (!glink_tx_write(&h, sizeof(h), buf, h.chunk)) {
		glink_ri[i].used = 0;
		return 0;
	}
	if (!audio_dev_ready) {
		printf("SWEET AUDIO: APR -> svc %u opcode %08x len %u "
		    "intent %u\n", dest_svc, opcode, h.chunk, glink_ri[i].id);
	}
	return 1;
}

static int
glink_send_apr(void)
{
	return glink_send_apr_pkt(APR_SVC_ADSP_CORE, 1, 0, APR_CMD_GET_FWK_VERSION,
	    NULL, 0, 1);
}

/* 0585: one message of the capture stream, its map or its device path */
static void
mic_rx(uint32_t opcode, uint32_t token, const uint8_t *p, uint32_t len)
{
	if (opcode == ASM_DATA_EVENT_READ_DONE_V2) {
		/* status, address low, high, map handle, size, offset, ... */
		uint32_t i;

		if (len < 24) {
			return;
		}
		i = (audio_le32(p + 4) - MIC_IOVA) / MIC_SLOT_SIZE;
		if (i != mic_done % MIC_SLOTS) {
			mic_errors++;
			return;
		}
		mic_slot[i].status = audio_le32(p);
		mic_slot[i].size = audio_le32(p + 16);
		mic_slot[i].offset = audio_le32(p + 20);
		mic_done++;
		return;
	}
	mic_rsp_op = opcode;
	mic_rsp_w0 = len >= 4 ? audio_le32(p) : 0;
	mic_rsp_w1 = len >= 8 ? audio_le32(p + 4) : 0;
	mic_rsp_token = token;
}

static int
glink_rx_one(void)
{
	struct glink_msg m;
	uint32_t avail = glink_rx_avail();
	uint32_t len;

	if (avail < sizeof(m)) {
		return 0;
	}
	glink_rx_peek(0, &m, sizeof(m));
	switch (m.cmd) {
	case GCMD_VERSION:
		printf("SWEET AUDIO: glink VERSION %u features %x\n", m.p1,
		    m.p2);
		glink_cmd(GCMD_VERSION_ACK, 1, GLINK_FEATURES);
		glink_rx_advance(8);
		break;
	case GCMD_VERSION_ACK:
		printf("SWEET AUDIO: glink VERSION_ACK %u features %x\n", m.p1,
		    m.p2);
		glink_ver_acked = 1;
		glink_rx_advance(8);
		break;
	case GCMD_OPEN_ACK:
		printf("SWEET AUDIO: glink OPEN_ACK \"%s\" rcid %u\n",
		    GLINK_CHAN_NAME, m.p1);
		glink_rcid = (uint16_t)m.p1;
		glink_open_acked = 1;
		glink_rx_advance(8);
		break;
	case GCMD_OPEN:
		glink_cmd(GCMD_OPEN_ACK, (uint16_t)m.p1, 0);
		glink_rx_advance(8);
		break;
	case GCMD_CLOSE:
		printf("SWEET AUDIO: glink CLOSE from ADSP\n");
		glink_cmd(GCMD_CLOSE_ACK, (uint16_t)m.p1, 0);
		glink_open_acked = 0;
		glink_rx_advance(8);
		break;
	case GCMD_INTENT:
		len = (8 + 8 * m.p2 + 7) & ~7u;
		if (avail < len) {
			return 0;
		}
		if (!audio_dev_ready && glink_intent_log < 6) {
			uint8_t raw[16];

			glink_rx_peek(0, raw, sizeof(raw));
			printf("SWEET AUDIO: glink INTENT p1 %u p2 %u raw %08x "
			    "%08x %08x %08x\n", m.p1, m.p2,
			    audio_le32(raw), audio_le32(raw + 4),
			    audio_le32(raw + 8), audio_le32(raw + 12));
			glink_intent_log++;
		}
		for (uint32_t i = 0; i < m.p2; i++) {
			uint32_t pair[2];

			glink_rx_peek(8 + 8 * i, pair, sizeof(pair));
			if (glink_ri_count < GLINK_MAX_INTENTS) {
				glink_ri[glink_ri_count].size = pair[0];
				glink_ri[glink_ri_count].id = pair[1];
				glink_ri[glink_ri_count].used = 0;
				glink_ri_count++;
			}
		}
		if (!audio_dev_ready && glink_ri_count < GLINK_MAX_INTENTS) {
			printf("SWEET AUDIO: glink got %u remote intents\n",
			    glink_ri_count);
		}
		glink_rx_advance(len);
		break;
	case GCMD_RX_INTENT_REQ:
		glink_intents(1, (m.p2 > GLINK_INTENT_SIZE ? m.p2 : GLINK_INTENT_SIZE));
		glink_cmd(GCMD_RX_INTENT_REQ_ACK, GLINK_LCID, 1);
		glink_rx_advance(8);
		break;
	case GCMD_RX_INTENT_REQ_ACK:
		glink_rx_advance(8);
		break;
	case GCMD_TX_DATA:
	case GCMD_TX_DATA_CONT: {
		struct glink_data_hdr h;
		uint8_t buf[GLINK_DATA_MAX];

		if (avail < sizeof(h)) {
			return 0;
		}
		glink_rx_peek(0, &h, sizeof(h));
		len = h.chunk;
		if (len > sizeof(buf)) {
			len = sizeof(buf);
		}
		if (avail < sizeof(h) + h.chunk) {
			return 0;
		}
		glink_rx_peek(sizeof(h), buf, len);
		if (len >= sizeof(struct apr_hdr)) {
			const struct apr_hdr *a =
			    (const struct apr_hdr *)(const void *)buf;

			if (a->opcode == 0x00010D99u) {
				asm_write_status = (len >= 4) ?
				    audio_le32(buf + len - 4) : 0xffffffffu;
				asm_write_done = 1;
				asm_done_count++;
			}
			/* 0585: the capture's answers never touch the playback's state */
			if (MIC_IS_TOKEN(a->token)) {
				uint32_t hb = ((a->hdr_field >> 4) & 0x0fu) * 4u;

				mic_rx(a->opcode, a->token, buf + hb,
				    len > hb ? len - hb : 0);
				glink_cmd(GCMD_RX_DONE, GLINK_LCID, m.p2);
				glink_rx_advance((sizeof(h) + h.chunk + 7) & ~7u);
				glink_rx_msgs++;
				break;
			}
			/* 0584: quiet while /dev/lavender-audio is playing */
			if (!audio_dev_ready) {
				printf("SWEET AUDIO: APR rx src %u/%u dst %u/%u "
				    "opcode %08x token %u len %u\n", a->src_svc,
				    a->src_domain, a->dest_svc, a->dest_domain,
				    a->opcode, a->token, len);
			}
			{
				uint32_t hdr_bytes =
				    ((a->hdr_field >> 4) & 0x0fu) * 4u;

				if ((a->opcode == 0x000110E8u ||
				    a->opcode == ADM_CMDRSP_DEVICE_OPEN_V5 ||
				    a->opcode ==
				    ASM_CMDRSP_SHARED_MEM_MAP_REGIONS) &&
				    len >= hdr_bytes + 4) {
					const uint8_t *p = buf + hdr_bytes;

					printf("SWEET AUDIO: APR rsp %08x "
					    "payload %08x %08x\n", a->opcode,
					    audio_le32(p), audio_le32(p + 4));
					if (a->opcode ==
					    ADM_CMDRSP_DEVICE_OPEN_V5) {
						adm_status = audio_le32(p);
						adm_copp = audio_le32(p + 4) &
						    0xffffu;
						printf("SWEET AUDIO: ADM "
						    "status %u copp %x\n",
						    adm_status, adm_copp);
					}
					if (a->opcode ==
					    ASM_CMDRSP_SHARED_MEM_MAP_REGIONS) {
						asm_map_handle =
						    audio_le32(p);
						asm_map_status =
						    (len >= hdr_bytes + 8) ?
						    audio_le32(p + 4) : 0;
						printf("SWEET AUDIO: ASM map "
						    "handle %x status %u\n",
						    asm_map_handle,
						    asm_map_status);
					}
					if (a->opcode == 0x000110E8u &&
					    audio_le32(p) == 0x000100F4u) {
						afe_vote_status =
						    audio_le32(p + 4);
					}
				}
				if (a->opcode == 0x000100F5u &&
				    len >= hdr_bytes + 4) {
					afe_vote_handle =
					    audio_le32(buf + hdr_bytes);
					afe_vote_seen = 1;
					printf("SWEET AUDIO: AFE vote "
					    "handle %x\n", afe_vote_handle);
				}
				if (audio_probe) {
					printf("SWEET AUDIO: APR raw len %u "
					    "pkt %u hdr %04x chunk %u:", len,
					    a->pkt_size, a->hdr_field, h.chunk);
					for (uint32_t bi = 0;
					    bi < len && bi < 48; bi++) {
						printf(" %02x", buf[bi]);
					}
					printf("\n");
				}
			}
		} else {
			printf("SWEET AUDIO: glink rx data len %u (no APR)\n",
			    len);
		}
		glink_cmd(GCMD_RX_DONE, GLINK_LCID, m.p2);
		glink_rx_advance((sizeof(h) + h.chunk + 7) & ~7u);
		glink_rx_msgs++;
		break;
	}
	case GCMD_RX_DONE:
	case GCMD_RX_DONE_W_REUSE:
		for (uint32_t i = 0; i < glink_ri_count; i++) {
			if (glink_ri[i].id == m.p2) {
				glink_ri[i].used = 0;
				break;
			}
		}
		glink_rx_advance(8);
		break;
	case GCMD_CLOSE_ACK:
	case GCMD_SIGNALS:
	case GCMD_READ_NOTIF:
	default:
		glink_rx_advance(8);
		break;
	}
	return 1;
}

static void
audio_glink_apr(void)
{
	uint32_t len = 0, ms;

	if (audio_step < 7) {
		return;
	}
	if (smem == 0 || apcs == 0 || tcsr == 0) {
		printf("SWEET AUDIO: GLINK needs SMEM/APCS/TCSR; skipping\n");
		return;
	}
	audio_announce("map the ADSP GLINK descriptor and FIFOs (F3)");
	glink_desc = audio_smem_get_item(SMEM_ITEM_GLINK_DESC, &len);
	if (glink_desc == NULL || len < 32) {
		printf("SWEET AUDIO: no GLINK descriptor item 478\n");
		return;
	}
	glink_rx = audio_smem_get_item(SMEM_ITEM_GLINK_FIFO1, &glink_rx_len);
	if (glink_rx == NULL || glink_rx_len < 64) {
		printf("SWEET AUDIO: no GLINK RX FIFO item 480\n");
		return;
	}
	glink_tx = audio_smem_alloc_item(SMEM_ITEM_GLINK_FIFO0, GLINK_TX_SIZE);
	if (glink_tx == NULL) {
		printf("SWEET AUDIO: no GLINK TX FIFO item 479\n");
		return;
	}
	audio_io_zero((vm_offset_t)glink_tx, GLINK_TX_SIZE);
	printf("SWEET AUDIO: glink desc %08x %08x %08x %08x rx %u\n",
	    glink_desc_rd(0), glink_desc_rd(1), glink_desc_rd(2),
	    glink_desc_rd(3), glink_rx_len);
	glink_desc_wr(1, 0);            /* tx head, ours */
	glink_desc_wr(2, 0);            /* rx tail, ours */
	glink_mb();

	printf("SWEET AUDIO: glink VERSION (features %x), APCS bit %u\n",
	    GLINK_FEATURES, GLINK_IRQ_BIT);
	glink_cmd(GCMD_VERSION, 1, GLINK_FEATURES);
	for (ms = 0; ms < 2000 && !glink_ver_acked; ms += 10) {
		while (glink_rx_one()) {
		}
		audio_wait(10);
	}
	printf("SWEET AUDIO: glink version %s after %u ms\n",
	    glink_ver_acked ? "acked" : "NOT acked", ms);
	if (!glink_ver_acked) {
		return;
	}

	glink_open();
	for (ms = 0; ms < 2000 && !glink_open_acked; ms += 10) {
		while (glink_rx_one()) {
		}
		audio_wait(10);
	}
	printf("SWEET AUDIO: glink %s open %s after %u ms (rcid %u)\n",
	    GLINK_CHAN_NAME, glink_open_acked ? "acked" : "NOT acked", ms,
	    glink_rcid);
	if (!glink_open_acked) {
		return;
	}

	glink_intents(GLINK_OUR_INTENTS, GLINK_INTENT_SIZE);
	glink_intents_sent = 1;
	printf("SWEET AUDIO: glink %u intents of %u sent\n",
	    GLINK_OUR_INTENTS, GLINK_INTENT_SIZE);
	for (ms = 0; ms < 1000 && glink_ri_count == 0; ms += 10) {
		while (glink_rx_one()) {
		}
		audio_wait(10);
	}
	printf("SWEET AUDIO: glink remote intents %u after %u ms\n",
	    glink_ri_count, ms);
	if (glink_ri_count == 0) {
		printf("SWEET AUDIO: requesting one remote intent of %u\n",
		    (unsigned)sizeof(struct apr_hdr));
		glink_cmd(GCMD_RX_INTENT_REQ, GLINK_LCID,
		    sizeof(struct apr_hdr));
		for (ms = 0; ms < 1000 && glink_ri_count == 0; ms += 10) {
			while (glink_rx_one()) {
			}
			audio_wait(10);
		}
		printf("SWEET AUDIO: glink remote intents %u after the "
		    "request (%u ms)\n", glink_ri_count, ms);
	}
	if (glink_ri_count == 0) {
		return;
	}
	if (!glink_send_apr()) {
		return;
	}
	for (ms = 0; ms < 2000; ms += 10) {
		while (glink_rx_one()) {
		}
		audio_wait(10);
	}
	printf("SWEET AUDIO: glink apr probe done: tx %u rx %u\n",
	    glink_tx_msgs, glink_rx_msgs);
}

static void audio_dig_early_init(void);

/*
 * SmartPA probe: the speaker on lavender is driven by an external I2S
 * SmartPA (TAS2557 / MAX98927 / TFA98xx) on BLSP2 QUP2 (I2C6 at
 * 0xc1b6000): SDA gpio22, SCL gpio23 (CENTER TLMM tile 0x00500000),
 * reset gpio77 (NORTH tile 0x00900000, active low).  Bit-bang a slow
 * 500 Hz open-drain I2C on the TLMM GPIO mode so we can see which chip
 * answers without depending on the QUP clocks.
 */
#define TLMM_GPIO12_OFF   0x0000u
#define TLMM_GPIO13_OFF   0x1000u
#define TLMM_GPIO14_OFF   0x2000u
#define TLMM_GPIO15_OFF   0x3000u
#define TLMM_GPIO22_OFF   0x0000u
#define TLMM_GPIO23_OFF   0x1000u
#define TLMM_GPIO73_OFF   0x0000u
#define TLMM_GPIO77_OFF   0x4000u

static void
tlmm_cfg(vm_offset_t base, uint32_t off, uint32_t pull, uint32_t drv,
    uint32_t oe)
{
	audio_wr(base, off, (pull & 3u) | ((drv & 7u) << 6) |
	    ((oe & 1u) << 9));
}

static void
tlmm_out(vm_offset_t base, uint32_t off, int val)
{
	uint32_t v = audio_rd(base, off + 4);

	v &= ~2u;
	if (val) {
		v |= 2u;
	}
	audio_wr(base, off + 4, v);
}

static void
tlmm_oe(vm_offset_t base, uint32_t off, int oe)
{
	uint32_t v = audio_rd(base, off);

	v &= ~(1u << 9);
	if (oe) {
		v |= (1u << 9);
	}
	audio_wr(base, off, v);
}

static int
tlmm_in(vm_offset_t base, uint32_t off)
{
	return (int)(audio_rd(base, off + 4) & 1u);
}

static void
bb_cfg(uint32_t off, uint32_t pull, uint32_t drv, uint32_t oe)
{
	tlmm_cfg(tlmm_i2c, off, pull, drv, oe);
}

static void
bb_out(uint32_t off, int val)
{
	tlmm_out(tlmm_i2c, off, val);
}

static void
bb_oe(uint32_t off, int oe)
{
	tlmm_oe(tlmm_i2c, off, oe);
}

static int
bb_in(uint32_t off)
{
	return tlmm_in(tlmm_i2c, off);
}

static void
bb_sda(int high)
{
	if (high) {
		bb_oe(TLMM_GPIO22_OFF, 0);
	} else {
		bb_out(TLMM_GPIO22_OFF, 0);
		bb_oe(TLMM_GPIO22_OFF, 1);
	}
}

static void
bb_scl(int high)
{
	if (high) {
		bb_oe(TLMM_GPIO23_OFF, 0);
	} else {
		bb_out(TLMM_GPIO23_OFF, 0);
		bb_oe(TLMM_GPIO23_OFF, 1);
	}
}

static void
bb_start(void)
{
	bb_sda(1);
	bb_scl(1);
	delay(1);
	bb_sda(0);
	delay(1);
	bb_scl(0);
	delay(1);
}

static void
bb_stop(void)
{
	bb_sda(0);
	delay(1);
	bb_scl(1);
	delay(1);
	bb_sda(1);
	delay(1);
}

static int
bb_wr(uint8_t b)
{
	int i, ack;

	for (i = 7; i >= 0; i--) {
		bb_sda((b >> i) & 1);
		delay(1);
		bb_scl(1);
		delay(1);
		bb_scl(0);
		delay(1);
	}
	bb_sda(1);
	delay(1);
	bb_scl(1);
	delay(1);
	ack = !bb_in(TLMM_GPIO22_OFF);
	bb_scl(0);
	delay(1);
	return ack;
}

static uint8_t
bb_rd(int send_ack)
{
	uint8_t b = 0;
	int i;

	bb_sda(1);
	for (i = 7; i >= 0; i--) {
		delay(1);
		bb_scl(1);
		delay(1);
		b = (uint8_t)((b << 1) | (bb_in(TLMM_GPIO22_OFF) ? 1 : 0));
		bb_scl(0);
		delay(1);
	}
	bb_sda(send_ack ? 0 : 1);
	delay(1);
	bb_scl(1);
	delay(1);
	bb_scl(0);
	delay(1);
	bb_sda(1);
	return b;
}

static int
bb_probe_addr(uint8_t addr)
{
	int ack;

	bb_start();
	ack = bb_wr((uint8_t)(addr << 1));
	bb_stop();
	return ack;
}

static int
bb_read8(uint8_t addr, uint8_t reg, uint8_t *buf, int len)
{
	int i;

	bb_start();
	if (!bb_wr((uint8_t)(addr << 1))) {
		bb_stop();
		return -1;
	}
	if (!bb_wr(reg)) {
		bb_stop();
		return -2;
	}
	bb_start();
	if (!bb_wr((uint8_t)((addr << 1) | 1))) {
		bb_stop();
		return -3;
	}
	for (i = 0; i < len; i++) {
		buf[i] = bb_rd(i < len - 1);
	}
	bb_stop();
	return 0;
}

static int
bb_read16(uint8_t addr, uint16_t reg, uint8_t *buf, int len)
{
	int i;

	bb_start();
	if (!bb_wr((uint8_t)(addr << 1))) {
		bb_stop();
		return -1;
	}
	if (!bb_wr((uint8_t)(reg >> 8)) || !bb_wr((uint8_t)(reg & 0xff))) {
		bb_stop();
		return -2;
	}
	bb_start();
	if (!bb_wr((uint8_t)((addr << 1) | 1))) {
		bb_stop();
		return -3;
	}
	for (i = 0; i < len; i++) {
		buf[i] = bb_rd(i < len - 1);
	}
	bb_stop();
	return 0;
}

static int
bb_write16(uint8_t addr, uint16_t reg, uint8_t val)
{
	bb_start();
	if (!bb_wr((uint8_t)(addr << 1))) {
		bb_stop();
		return -1;
	}
	if (!bb_wr((uint8_t)(reg >> 8)) || !bb_wr((uint8_t)(reg & 0xff)) ||
	    !bb_wr(val)) {
		bb_stop();
		return -2;
	}
	bb_stop();
	return 0;
}

static void audio_max989xx_init(void);
static void audio_max98927_enable(void);
static int max989xx_type; /* 0 = none, 1 = MAX98927, 2 = MAX98937 */

static void
audio_smartpa_probe(void)
{
	static const struct {
		uint8_t addr;
		const char *name;
	} amps[] = {
		{ 0x34, "TFA98xx" },
		{ 0x3a, "MAX989xx" },
		{ 0x4c, "TAS2557" },
	};
	uint32_t i;
	int ack, err;

	if (tlmm_i2c == 0 || tlmm_spk == 0) {
		printf("SWEET AUDIO: TLMM not mapped; SmartPA probe skipped\n");
		return;
	}
	audio_announce("SmartPA I2C6 bit-bang probe (SDA gpio22, SCL gpio23)");
	bb_cfg(TLMM_GPIO22_OFF, 3, 1, 0);
	bb_cfg(TLMM_GPIO23_OFF, 3, 1, 0);
	bb_out(TLMM_GPIO22_OFF, 0);
	bb_out(TLMM_GPIO23_OFF, 0);
	tlmm_cfg(tlmm_spk, TLMM_GPIO77_OFF, 0, 1, 0);
	tlmm_out(tlmm_spk, TLMM_GPIO77_OFF, 0);
	tlmm_oe(tlmm_spk, TLMM_GPIO77_OFF, 1);
	delay(5);
	tlmm_out(tlmm_spk, TLMM_GPIO77_OFF, 1);
	delay(10);
	bb_sda(1);
	bb_scl(1);
	delay(5);
	printf("SWEET AUDIO: SPK i2c idle sda=%d scl=%d\n",
	    bb_in(TLMM_GPIO22_OFF), bb_in(TLMM_GPIO23_OFF));
	for (i = 0; i < 9 && !bb_in(TLMM_GPIO22_OFF); i++) {
		bb_scl(0);
		delay(1);
		bb_scl(1);
		delay(1);
	}
	bb_sda(1);
	bb_scl(1);
	delay(2);
	printf("SWEET AUDIO: SPK i2c recovered sda=%d scl=%d\n",
	    bb_in(TLMM_GPIO22_OFF), bb_in(TLMM_GPIO23_OFF));
	for (i = 0; i < sizeof(amps) / sizeof(amps[0]); i++) {
		ack = bb_probe_addr(amps[i].addr);
		printf("SWEET AUDIO: SPK i2c %02x %s ack=%d\n", amps[i].addr,
		    amps[i].name, ack);
		if (!ack) {
			continue;
		}
		if (amps[i].addr == 0x3a) {
			uint8_t rev27 = 0, rev37 = 0;

			err = bb_read16(0x3a, 0x01ff, &rev27, 1);
			printf("SWEET AUDIO: MAX98927 REV_ID 01ff=%02x err=%d\n",
			    rev27, err);
			err = bb_read16(0x3a, 0x0600, &rev37, 1);
			printf("SWEET AUDIO: MAX98937 REV_ID 0600=%02x err=%d\n",
			    rev37, err);
			if ((rev27 & 0x40) != 0) {
				max989xx_type = 1;
			} else if ((rev37 & 0x40) != 0) {
				max989xx_type = 2;
			}
		} else {
			uint8_t rid[4];

			memset(rid, 0, sizeof(rid));
			err = bb_read8(amps[i].addr, 0x00, rid, 4);
			printf("SWEET AUDIO: SPK i2c %s reg00 err=%d id=%02x "
			    "%02x %02x %02x\n", amps[i].name, err, rid[0],
			    rid[1], rid[2], rid[3]);
		}
	}
	if (max989xx_type != 0) {
		audio_max989xx_init();
	} else {
		printf("SWEET AUDIO: MAX98927/MAX98937 not detected; no init\n");
	}
	printf("SWEET AUDIO: SmartPA probe done\n");
}

/*
 * MAX98927/MAX98937 on BLSP2 QUP2 (I2C6 0x3a), from the stock max98937.c
 * driver (lavender-perf_defconfig, mono_stereo_mode=0 -> mono channel map):
 * probe writes the channel map, then the common map.  For playback the
 * DAI is an I2S slave at 48 kHz / 16-bit with a 32-bit BCLK/LRCLK ratio.
 */
static const struct {
	uint16_t reg;
	uint8_t val;
} max98927_chan_mono[] = {
	{ 0x0041, 0x01 },  /* Boost_Control_3 */
	{ 0x001e, 0x01 },  /* PCM_Tx_Channel_Sources_A */
	{ 0x0018, 0x03 },  /* PCM_Rx_Enables_A */
	{ 0x001a, 0x03 },  /* PCM_Tx_Enables_A */
	{ 0x001c, 0xfc },  /* PCM_Tx_HiZ_Control_A */
	{ 0x0025, 0x80 },  /* PCM_to_speaker_monomix_A */
	{ 0x0026, 0x01 },  /* PCM_to_speaker_monomix_B */
};

static const struct {
	uint16_t reg;
	uint8_t val;
} max98927_common[] = {
	{ 0x0053, 0x00 }, { 0x0055, 0x00 },
	{ 0x0072, 0x14 }, { 0x0073, 0x00 }, { 0x0074, 0x0c },
	{ 0x0075, 0x00 }, { 0x0076, 0x10 }, { 0x0077, 0x00 },
	{ 0x0078, 0x0c }, { 0x0079, 0x00 }, { 0x007a, 0x0c },
	{ 0x007b, 0x06 }, { 0x007c, 0x18 }, { 0x007d, 0x0c },
	{ 0x007e, 0x08 }, { 0x007f, 0x0e }, { 0x0080, 0x80 },
	{ 0x0081, 0x00 }, { 0x005e, 0x00 }, { 0x005f, 0x00 },
	{ 0x0060, 0x00 }, { 0x0061, 0x00 }, { 0x0043, 0x07 },
	{ 0x0014, 0x78 }, { 0x0015, 0xff }, { 0x0017, 0x55 },
	{ 0x003f, 0xf7 }, { 0x001b, 0x00 }, { 0x0019, 0x00 },
	{ 0x001f, 0x00 }, { 0x001d, 0xff }, { 0x003e, 0x00 },
	{ 0x0035, 0x00 }, { 0x0036, 0x38 }, { 0x0037, 0x33 },
	{ 0x0039, 0x01 }, { 0x003c, 0x05 }, { 0x003d, 0x85 },
	{ 0x0040, 0x1c }, { 0x0042, 0x3e }, { 0x0044, 0x00 },
	{ 0x0045, 0x00 }, { 0x0016, 0x00 }, { 0x0082, 0x0c },
	{ 0x0086, 0x01 }, { 0x0052, 0x00 },
};

static const struct {
	uint16_t reg;
	uint8_t val;
} max98937_chan_mono[] = {
	{ 0x0040, 0x01 },  /* Boost_Control_3 */
	{ 0x001e, 0x01 },  /* PCM_Tx_DOUT_Control_1 */
	{ 0x0018, 0x03 },  /* PCM_Rx_Enables_A */
	{ 0x001a, 0x03 },  /* PCM_Tx_Enables_A */
	{ 0x001c, 0xfc },  /* PCM_Tx_HiZ_Control_A */
	{ 0x0028, 0x80 },  /* PCM_to_speaker_monomix_A */
	{ 0x0029, 0x01 },  /* PCM_to_speaker_monomix_B */
};

static const struct {
	uint16_t reg;
	uint8_t val;
} max98937_common[] = {
	{ 0x0011, 0x03 },  /* Clock_monitor_enable */
	{ 0x0053, 0x00 }, { 0x0055, 0x00 },
	{ 0x005e, 0x16 }, { 0x005f, 0x00 }, { 0x0060, 0x0c }, { 0x0061, 0x0c },
	{ 0x0062, 0x12 }, { 0x0063, 0x00 }, { 0x0064, 0x0c }, { 0x0065, 0x0c },
	{ 0x0066, 0x0e }, { 0x0067, 0x03 }, { 0x0068, 0x18 }, { 0x0069, 0x18 },
	{ 0x006a, 0x0a }, { 0x006b, 0x00 }, { 0x006c, 0x80 }, { 0x006d, 0x00 },
	{ 0x005a, 0x00 }, { 0x005b, 0x00 }, { 0x005c, 0x1f }, { 0x005d, 0x00 },
	{ 0x0042, 0x07 }, { 0x0014, 0x75 }, { 0x0015, 0x8c }, { 0x0017, 0x55 },
	{ 0x003e, 0xf7 }, { 0x0023, 0x40 }, { 0x003a, 0x00 }, { 0x001b, 0x00 },
	{ 0x0019, 0x00 }, { 0x001f, 0x03 }, { 0x001d, 0xff }, { 0x003d, 0x03 },
	{ 0x0035, 0x00 }, { 0x0036, 0x38 }, { 0x0037, 0x0f }, { 0x003b, 0x55 },
	{ 0x003c, 0x85 }, { 0x003f, 0x1c }, { 0x0041, 0x40 }, { 0x0043, 0x00 },
	{ 0x0044, 0xff }, { 0x0016, 0x08 }, { 0x0073, 0x0f }, { 0x0077, 0x01 },
	{ 0x0052, 0x02 }, { 0x0020, 0x00 }, { 0x0021, 0x00 }, { 0x0022, 0x00 },
	{ 0x004e, 0x10 }, { 0x0079, 0x45 }, { 0x007a, 0x2b }, { 0x007b, 0x04 },
};

static void
audio_max989xx_init(void)
{
	const int is37 = (max989xx_type == 2);
	const uint16_t pcm_mode = is37 ? 0x0023 : 0x0020;
	const uint16_t pcm_mstr = is37 ? 0x0024 : 0x0021;
	const uint16_t pcm_clk = is37 ? 0x0025 : 0x0022;
	const uint16_t pcm_sr1 = is37 ? 0x0026 : 0x0023;
	const uint16_t pcm_sr2 = is37 ? 0x0027 : 0x0024;
	const uint16_t spk_gain = is37 ? 0x003b : 0x003c;
	const uint16_t amp_en = is37 ? 0x0039 : 0x003a;
	const uint16_t glob_en = is37 ? 0x0500 : 0x00ff;
	const uint16_t read_regs[] = {
		pcm_mode, pcm_mstr, pcm_clk, pcm_sr1, pcm_sr2,
		0x0036, spk_gain, amp_en, glob_en,
	};
	uint32_t i;
	uint8_t v;
	int err;

	if (max989xx_type == 0) {
		return;
	}
	audio_announce(is37 ? "MAX98937 init (mono channel map + common map)" :
	    "MAX98927 init (mono channel map + common map)");
	if (is37) {
		for (i = 0; i < sizeof(max98937_chan_mono) /
		    sizeof(max98937_chan_mono[0]); i++) {
			err = bb_write16(0x3a, max98937_chan_mono[i].reg,
			    max98937_chan_mono[i].val);
			if (err) {
				printf("SWEET AUDIO: MAX37 ch %04x write err %d\n",
				    max98937_chan_mono[i].reg, err);
			}
		}
		for (i = 0; i < sizeof(max98937_common) /
		    sizeof(max98937_common[0]); i++) {
			err = bb_write16(0x3a, max98937_common[i].reg,
			    max98937_common[i].val);
			if (err) {
				printf("SWEET AUDIO: MAX37 common %04x write err %d\n",
				    max98937_common[i].reg, err);
			}
		}
	} else {
		for (i = 0; i < sizeof(max98927_chan_mono) /
		    sizeof(max98927_chan_mono[0]); i++) {
			err = bb_write16(0x3a, max98927_chan_mono[i].reg,
			    max98927_chan_mono[i].val);
			if (err) {
				printf("SWEET AUDIO: MAX27 ch %04x write err %d\n",
				    max98927_chan_mono[i].reg, err);
			}
		}
		for (i = 0; i < sizeof(max98927_common) /
		    sizeof(max98927_common[0]); i++) {
			err = bb_write16(0x3a, max98927_common[i].reg,
			    max98927_common[i].val);
			if (err) {
				printf("SWEET AUDIO: MAX27 common %04x write err %d\n",
				    max98927_common[i].reg, err);
			}
		}
	}
	/* I2S slave, 48 kHz, 16-bit, BCLK=32*fs. */
	(void)bb_write16(0x3a, pcm_mode, 0x40);   /* PCM_Mode_Config */
	(void)bb_write16(0x3a, pcm_mstr, 0x00);   /* PCM_Master_Mode slave */
	(void)bb_write16(0x3a, pcm_clk, 0x02);    /* PCM_Clock_setup BSEL=2 */
	(void)bb_write16(0x3a, pcm_sr1, 0x08);    /* DIG_IF_SR 48k */
	(void)bb_write16(0x3a, pcm_sr2, 0x88);    /* SPK/IVADC SR 48k */
	delay(5);
	printf("SWEET AUDIO: %s regs after init:",
	    is37 ? "MAX98937" : "MAX98927");
	for (i = 0; i < sizeof(read_regs) / sizeof(read_regs[0]); i++) {
		v = 0;
		err = bb_read16(0x3a, read_regs[i], &v, 1);
		printf(" %04x=%02x/%d", read_regs[i], v, err);
	}
	printf("\n");
}

static void
audio_pri_mi2s_sample(const char *when)
{
	uint32_t i, e[4] = { 0, 0, 0, 0 }, hi[4] = { 0, 0, 0, 0 };
	uint32_t prev[4], cur[4];
	static const uint32_t offs[4] = {
		TLMM_GPIO12_OFF, TLMM_GPIO13_OFF,
		TLMM_GPIO14_OFF, TLMM_GPIO15_OFF,
	};

	if (tlmm_mi2s == 0) {
		return;
	}
	for (i = 0; i < 4; i++) {
		prev[i] = audio_rd(tlmm_mi2s, offs[i] + 4) & 1u;
		hi[i] += prev[i];
	}
	for (uint32_t s = 0; s < 20000; s++) {
		for (i = 0; i < 4; i++) {
			cur[i] = audio_rd(tlmm_mi2s, offs[i] + 4) & 1u;
			if (cur[i] != prev[i]) {
				e[i]++;
				prev[i] = cur[i];
			}
			hi[i] += cur[i];
		}
	}
	printf("SWEET AUDIO: PRI MI2S %s edges 12=%u 13=%u 14=%u 15=%u "
	    "hi 12=%u 13=%u 14=%u 15=%u\n", when,
	    e[0], e[1], e[2], e[3], hi[0], hi[1], hi[2], hi[3]);
}

static void
audio_max98937_dump(const char *when)
{
	uint8_t irq[9];
	uint8_t regs[6];
	uint8_t more[10];
	static const uint16_t rlist[6] = {
		0x0039, 0x0500, 0x0036, 0x003b, 0x003a, 0x0011,
	};
	static const uint16_t mlist[10] = {
		0x0018, 0x001a, 0x001c, 0x0023, 0x0024,
		0x0025, 0x0028, 0x0029, 0x003f, 0x0041,
	};
	uint32_t i;

	if (max989xx_type != 2) {
		return;
	}
	for (i = 0; i < 9; i++) {
		irq[i] = 0;
		(void)bb_read16(0x3a, (uint16_t)(0x0001 + i), &irq[i], 1);
	}
	for (i = 0; i < 6; i++) {
		regs[i] = 0;
		(void)bb_read16(0x3a, rlist[i], &regs[i], 1);
	}
	for (i = 0; i < 10; i++) {
		more[i] = 0;
		(void)bb_read16(0x3a, mlist[i], &more[i], 1);
	}
	printf("SWEET AUDIO: MAX98937 %s raw=%02x %02x %02x state=%02x %02x "
	    "%02x flag=%02x %02x %02x\n", when,
	    irq[0], irq[1], irq[2], irq[3], irq[4], irq[5],
	    irq[6], irq[7], irq[8]);
	printf("SWEET AUDIO: MAX98937 %s regs 0039=%02x 0500=%02x 0036=%02x "
	    "003b=%02x 003a=%02x 0011=%02x\n", when,
	    regs[0], regs[1], regs[2], regs[3], regs[4], regs[5]);
	printf("SWEET AUDIO: MAX98937 %s cfg 18=%02x 1a=%02x 1c=%02x "
	    "23=%02x 24=%02x 25=%02x 28=%02x 29=%02x 3f=%02x 41=%02x\n", when,
	    more[0], more[1], more[2], more[3], more[4],
	    more[5], more[6], more[7], more[8], more[9]);
	audio_pri_mi2s_sample(when);
}

static void
audio_max98927_enable(void)
{
	const int is37 = (max989xx_type == 2);
	const uint16_t amp_en = is37 ? 0x0039 : 0x003a;
	const uint16_t glob_en = is37 ? 0x0500 : 0x00ff;
	uint8_t amp = 0, glob = 0;

	if (max989xx_type == 0) {
		return;
	}
	audio_announce(is37 ? "MAX98937 enable (AMP_enables + Global_Enable)" :
	    "MAX98927 enable (AMP_enables + Global_Enable)");
	(void)bb_read16(0x3a, amp_en, &amp, 1);
	amp |= 0x01;
	(void)bb_write16(0x3a, amp_en, amp);
	(void)bb_read16(0x3a, glob_en, &glob, 1);
	glob |= 0x01;
	(void)bb_write16(0x3a, glob_en, glob);
	delay(100);
	amp = 0;
	glob = 0;
	(void)bb_read16(0x3a, amp_en, &amp, 1);
	(void)bb_read16(0x3a, glob_en, &glob, 1);
	printf("SWEET AUDIO: %s enabled (%04x=%02x %04x=%02x)\n",
	    is37 ? "MAX98937" : "MAX98927", amp_en, amp, glob_en, glob);
	if (is37) {
		audio_max98937_dump("pre-tone");
	}
}

/*
 * Primary MI2S pins (TLMM NORTH tile) for the SmartPA:
 * gpio12 SCK: function pri_mi2s (index 2), 8 mA, output-high -> 0x2c8.
 * gpio13 WS: function pri_mi2s_ws (index 3), 8 mA, output-high -> 0x2cc.
 * gpio14 SD0 / gpio15 SD1: function pri_mi2s (index 3), 8 mA -> 0x0cc.
 */
static void
audio_pri_mi2s_pins(void)
{
	if (tlmm_mi2s == 0) {
		printf("SWEET AUDIO: TLMM MI2S window not mapped\n");
		return;
	}
	audio_announce("Primary MI2S pinmux (gpio12-15)");
	printf("SWEET AUDIO: PRI MI2S before 12=%08x 13=%08x 14=%08x "
	    "15=%08x\n", audio_rd(tlmm_mi2s, TLMM_GPIO12_OFF),
	    audio_rd(tlmm_mi2s, TLMM_GPIO13_OFF),
	    audio_rd(tlmm_mi2s, TLMM_GPIO14_OFF),
	    audio_rd(tlmm_mi2s, TLMM_GPIO15_OFF));
	audio_wr(tlmm_mi2s, TLMM_GPIO12_OFF, 0x2c8);
	audio_wr(tlmm_mi2s, TLMM_GPIO13_OFF, 0x2cc);
	audio_wr(tlmm_mi2s, TLMM_GPIO14_OFF, 0x0cc);
	audio_wr(tlmm_mi2s, TLMM_GPIO15_OFF, 0x0cc);
	tlmm_out(tlmm_mi2s, TLMM_GPIO12_OFF, 1);
	tlmm_out(tlmm_mi2s, TLMM_GPIO13_OFF, 1);
	audio_wait(2);
	printf("SWEET AUDIO: PRI MI2S after 12=%08x 13=%08x 14=%08x "
	    "15=%08x\n", audio_rd(tlmm_mi2s, TLMM_GPIO12_OFF),
	    audio_rd(tlmm_mi2s, TLMM_GPIO13_OFF),
	    audio_rd(tlmm_mi2s, TLMM_GPIO14_OFF),
	    audio_rd(tlmm_mi2s, TLMM_GPIO15_OFF));
}

/*
 * F6: LPASS LPI TLMM pinmux for the digital codec PDM interface.
 * Stock DTB states cdc_pdm_gpios_active (gpio18/19/21/23/25: function
 * func1, drive-strength 8, output-high) and cdc_pdm_2_gpios_active
 * (gpio20: func1, drive-strength 8). Vendor pinctrl-lpi.c selects the
 * mux by the index of func1 in the per-pin function list (1, bits
 * [5:2]), encodes drive-strength 8 as 8/2-1 = 3 (bits [8:6]), and
 * output-high as OE bit9 in CFG plus value bit1 in +0x04.
 */
static void
audio_lpi_pdm_pins(const char *when)
{
	static const struct {
		uint32_t gpio, off, cfg, val;
		uint8_t setval;
	} pins[] = {
		{ 18, 0x8000, 0x2c4, 0x2, 1 },  /* pdm_clk */
		{ 19, 0x8010, 0x2c4, 0x2, 1 },  /* pdm_sync */
		{ 20, 0x8020, 0x0c4, 0x0, 0 },  /* pdm_tx */
		{ 21, 0x8030, 0x2c4, 0x2, 1 },  /* pdm_rx */
		{ 23, 0x8050, 0x2c4, 0x2, 1 },  /* pdm_rx */
		{ 25, 0x8070, 0x2c4, 0x2, 1 },  /* pdm_rx */
	};
	uint32_t i;

	if (pinctrl == 0) {
		printf("SWEET AUDIO: LPI pinctrl not mapped\n");
		return;
	}
	printf("SWEET AUDIO: LPI %s in 18=%08x/%08x 20=%08x/%08x "
	    "21=%08x/%08x\n", when, audio_rd(pinctrl, 0x8000),
	    audio_rd(pinctrl, 0x8004), audio_rd(pinctrl, 0x8020),
	    audio_rd(pinctrl, 0x8024), audio_rd(pinctrl, 0x8030),
	    audio_rd(pinctrl, 0x8034));
	for (i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
		if (pins[i].setval) {
			audio_wr(pinctrl, pins[i].off + 0x04, pins[i].val);
		}
		audio_wr(pinctrl, pins[i].off, pins[i].cfg);
		audio_wait(2);
	}
	printf("SWEET AUDIO: LPI %s out 18=%08x/%08x 19=%08x/%08x "
	    "20=%08x/%08x 21=%08x/%08x 23=%08x/%08x 25=%08x/%08x\n",
	    when, audio_rd(pinctrl, 0x8000), audio_rd(pinctrl, 0x8004),
	    audio_rd(pinctrl, 0x8010), audio_rd(pinctrl, 0x8014),
	    audio_rd(pinctrl, 0x8020), audio_rd(pinctrl, 0x8024),
	    audio_rd(pinctrl, 0x8030), audio_rd(pinctrl, 0x8034),
	    audio_rd(pinctrl, 0x8050), audio_rd(pinctrl, 0x8054),
	    audio_rd(pinctrl, 0x8070), audio_rd(pinctrl, 0x8074));
}

/*
 * F5: AFE INT0_MI2S_RX (0x102E, internal codec). SET_PARAM_V2 carries the I2S configuration (48 kHz,
 * 16-bit, SD0, stereo, internal WS), then DEVICE_START starts the port.
 */
static void
audio_afe_port(void)
{
	struct {
		uint32_t payload_size;
		uint32_t mem[3];
		uint32_t module, param;
		uint16_t size, reserved;
		struct afe_clock_set clk;
	} __attribute__((packed)) clk_pkt;
	struct {
		uint16_t port_id, payload_size;
		uint32_t mem[3];
		uint32_t module, param;
		uint16_t size, reserved;
		struct afe_i2s_cfg cfg;
	} __attribute__((packed)) pkt;
	struct {
		uint16_t port_id, reserved;
	} __attribute__((packed)) start = { AFE_PORT_PRIMARY_MI2S_RX, 0 };
	struct {
		uint16_t port_id, payload_size;
		uint32_t mem[3];
		uint32_t module, param;
		uint16_t size, reserved;
		uint32_t minor, enable;
	} __attribute__((packed)) sc;
	struct {
		uint16_t port_id, payload_size;
		uint32_t mem[3];
		uint32_t module, param;
		uint16_t size, reserved;
		uint32_t minor, clk_val;
		uint16_t clk_root, dc_res;
	} __attribute__((packed)) dc;
	uint32_t ms;

	if (audio_step < 10) {
		return;
	}
	audio_announce("AFE PRIMARY_MI2S_RX (0x1000) clock, I2S config and start");

	/* The MI2S bit clock: 48 kHz * 16 bits * 2 channels = 1.536 MHz. */
	memset(&clk_pkt, 0, sizeof(clk_pkt));
	clk_pkt.payload_size = 12 + sizeof(clk_pkt.clk);
	clk_pkt.module = AFE_MODULE_CLOCK_SET;
	clk_pkt.param = AFE_PARAM_ID_CLOCK_SET;
	clk_pkt.size = sizeof(clk_pkt.clk);
	clk_pkt.clk.version = 1;
	clk_pkt.clk.id = AFE_CLK_PRI_MI2S_IBIT;
	clk_pkt.clk.hz = 48000 * 16 * 2;
	clk_pkt.clk.attribute = 1;      /* COUPLE_NO */
	clk_pkt.clk.root = 0;
	clk_pkt.clk.enable = 1;
	(void)glink_send_apr_pkt(APR_SVC_AFE, 1, 0, AFE_SVC_CMD_SET_PARAM, &clk_pkt,
	    sizeof(clk_pkt), 2);
	for (ms = 0; ms < 1000; ms += 10) {
		while (glink_rx_one()) {
		}
		audio_wait(10);
	}
	printf("SWEET AUDIO: AFE PRI MI2S clock 0x100 at %u Hz sent\n", 1536000u);

	memset(&pkt, 0, sizeof(pkt));
	pkt.port_id = AFE_PORT_PRIMARY_MI2S_RX;
	pkt.module = AFE_MODULE_AUDIO_DEV_INTERFACE;
	pkt.param = AFE_PARAM_ID_I2S_CONFIG;
	pkt.size = sizeof(pkt.cfg);
	pkt.payload_size = 12 + sizeof(pkt.cfg);
	pkt.cfg.version = 1;
	pkt.cfg.bit_width = 16;
	pkt.cfg.channel_mode = 1;       /* AFE_PORT_I2S_SD0 */
	pkt.cfg.mono_stereo = 1;        /* AFE_PORT_I2S_STEREO */
	pkt.cfg.ws_src = 1;             /* internal */
	pkt.cfg.sample_rate = 48000;

	if (!glink_send_apr_pkt(APR_SVC_AFE, 1, 0, AFE_PORT_CMD_SET_PARAM_V2,
	    &pkt, sizeof(pkt), 3)) {
		printf("SWEET AUDIO: AFE config not sent\n");
		return;
	}
	for (ms = 0; ms < 1000; ms += 10) {
		while (glink_rx_one()) {
		}
		audio_wait(10);
	}
	printf("SWEET AUDIO: AFE 0x1000 I2S config sent (16-bit 48k SD0 stereo)\n");

	if (!glink_send_apr_pkt(APR_SVC_AFE, 1, 0, AFE_PORT_CMD_DEVICE_START,
	    &start, sizeof(start), 4)) {
		printf("SWEET AUDIO: AFE start not sent\n");
		return;
	}
	for (ms = 0; ms < 2000; ms += 10) {
		while (glink_rx_one()) {
		}
		audio_wait(10);
	}
	printf("SWEET AUDIO: AFE 0x1000 start sent (tx %u rx %u)\n",
	    glink_tx_msgs, glink_rx_msgs);

	/*
	 * SoundWire codec clocks: the vendor msm_sdw driver enables these two
	 * AFE clocks when the INT4 DAI starts.  SWR_NPL_CLK is the SoundWire
	 * node-port-link clock (153.6 MHz) and INT_MCLK_1 the codec core MCLK
	 * (9.6 MHz).  Without them the SWR master block is unclocked and an AP
	 * read stalls.
	 */
	static const struct {
		uint16_t id;
		uint32_t hz;
	} sdw_clks[] = {
		{ AFE_CLK_SWR_NPL, 153600000u },
		{ AFE_CLK_INT_MCLK_1, 9600000u },
		{ AFE_CLK_INT_MCLK_0, 9600000u },
		{ AFE_CLK_MCLK_1, 11289600u },
	};

	for (uint32_t ci = 0; ci < 4; ci++) {
		uint32_t id = sdw_clks[ci].id;
		uint32_t hz = sdw_clks[ci].hz;

		memset(&clk_pkt, 0, sizeof(clk_pkt));
		clk_pkt.payload_size = 12 + sizeof(clk_pkt.clk);
		clk_pkt.module = AFE_MODULE_CLOCK_SET;
		clk_pkt.param = AFE_PARAM_ID_CLOCK_SET;
		clk_pkt.size = sizeof(clk_pkt.clk);
		clk_pkt.clk.version = 1;
		clk_pkt.clk.id = id;
		clk_pkt.clk.hz = hz;
		clk_pkt.clk.attribute = 1;   /* COUPLE_NO */
		clk_pkt.clk.root = 0;
		clk_pkt.clk.enable = 1;
		(void)glink_send_apr_pkt(APR_SVC_AFE, 1, 0,
		    AFE_SVC_CMD_SET_PARAM, &clk_pkt, sizeof(clk_pkt),
		    40 + ci);
		for (ms = 0; ms < 500; ms += 10) {
			while (glink_rx_one()) {
			}
			audio_wait(10);
		}
		printf("SWEET AUDIO: AFE SDW clock 0x%x at %u Hz sent\n",
		    id, hz);
	}

	/* Stock afe_enable_lpass_core_shared_clock: unlocks the LPASS core
	 * clock that the SWR master / digital codec need, in-band on the port. */
	memset(&sc, 0, sizeof(sc));
	sc.port_id = AFE_PORT_INT0_MI2S_RX;
	sc.payload_size = 12 + 8;
	sc.module = AFE_MODULE_AUDIO_DEV_INTERFACE;
	sc.param = AFE_PARAM_ID_LPASS_CORE_SHARED_CLOCK;
	sc.size = 8;
	sc.minor = 1;   /* AFE_API_VERSION_LPASS_CORE_SHARED_CLK_CONFIG */
	sc.enable = 1;
	(void)glink_send_apr_pkt(APR_SVC_AFE, 1, 0, AFE_PORT_CMD_SET_PARAM_V2,
	    &sc, sizeof(sc), 50);
	for (ms = 0; ms < 500; ms += 10) {
		while (glink_rx_one()) {
		}
		audio_wait(10);
	}
	printf("SWEET AUDIO: LPASS core shared clock sent\n");

	/* Stock afe_set_lpass_internal_digital_codec_clock: the digital codec
	 * root clock (11.2896 MHz, DIGT_CDC_ROOT). */
	memset(&dc, 0, sizeof(dc));
	dc.port_id = AFE_PORT_INT0_MI2S_RX;
	dc.payload_size = 12 + 12;
	dc.module = AFE_MODULE_AUDIO_DEV_INTERFACE;
	dc.param = 0x00010239u;   /* AFE_PARAM_ID_INTERNAL_DIGIATL_CDC_CLK */
	dc.size = 12;
	dc.minor = 1;             /* AFE_API_VERSION_I2S_CONFIG */
	dc.clk_val = 0xAC4400u;   /* 11.2896 MHz */
	dc.clk_root = 5;          /* DIGT_CDC_ROOT */
	dc.dc_res = 0;
	(void)glink_send_apr_pkt(APR_SVC_AFE, 1, 0, AFE_PORT_CMD_SET_PARAM_V2,
	    &dc, sizeof(dc), 51);
	for (ms = 0; ms < 500; ms += 10) {
		while (glink_rx_one()) {
		}
		audio_wait(10);
	}
	printf("SWEET AUDIO: internal digital codec clock sent\n");
}

/*
 * F6 control plane, step 1: ask ADM for a playback device path (COPP) to the
 * AFE port. The response is ADM_CMDRSP_DEVICE_OPEN_V5 and carries the COPP in
 * its first word (the raw dump below shows the payload).
 */
static void
audio_adm_open(void)
{
	struct {
		uint16_t flags, mode, endpoint1, endpoint2;
		uint32_t topology;
		uint16_t channels, bits;
		uint32_t rate;
		uint8_t map[8];
	} __attribute__((packed)) open;
	uint32_t ms;

	if (audio_step < 11) {
		return;
	}
	audio_announce("ADM device open (COPP) for PRIMARY_MI2S_RX 0x1000");
	memset(&open, 0, sizeof(open));
	open.mode = ADM_PATH_PLAYBACK;
	open.endpoint1 = AFE_PORT_PRIMARY_MI2S_RX;
	open.endpoint2 = 0xffff;
	open.topology = ADM_TOPOLOGY_NONE;
	open.channels = 2;
	open.bits = 16;
	open.rate = 48000;
	open.map[0] = 1;                /* PCM_CHANNEL_FL */
	open.map[1] = 2;                /* PCM_CHANNEL_FR */
	if (!glink_send_apr_pkt(APR_SVC_ADM, 0, 0, ADM_CMD_DEVICE_OPEN_V5,
	    &open, sizeof(open), 5)) {
		printf("SWEET AUDIO: ADM open not sent\n");
		return;
	}
	for (ms = 0; ms < 1500; ms += 10) {
		while (glink_rx_one()) {
		}
		audio_wait(10);
	}
	printf("SWEET AUDIO: ADM open for 0x1000 sent (tx %u rx %u)\n",
	    glink_tx_msgs, glink_rx_msgs);
}

/*
 * F6 control plane, step 2: open the ASM write stream, route session 1 to the
 * ADM COPP, set the 16-bit 48 kHz stereo format and run it. No buffer yet.
 */
static void
audio_asm_route(void)
{
	struct {
		uint32_t flags;
		uint16_t sink, bits;
		uint32_t topology, format;
	} __attribute__((packed)) open = {
		0, 0, 16, ASM_TOPOLOGY_NONE,
		ASM_MEDIA_FMT_MULTI_CHANNEL_PCM_V2
	};
	struct {
		uint32_t matrix, sessions;
		uint16_t session, copps;
		uint16_t copp[2];
	} __attribute__((packed)) route = {
		ADM_MATRIX_AUDIO_RX, 1, 1, 1, { 0, 0 }
	};
	struct {
		uint32_t size;
		uint16_t channels, bits;
		uint32_t rate;
		uint16_t is_signed, reserved;
		uint8_t map[8];
	} __attribute__((packed)) fmt = {
		20, 2, 16, 48000, 1, 0, { 1, 2 }
	};
	uint32_t run[3] = { 0, 0, 0 };
	uint32_t ms;

	if (audio_step < 12) {
		return;
	}
	audio_announce("ASM stream open, ADM route, media format and run");
	route.copp[0] = (uint16_t)adm_copp;
	(void)glink_send_apr_pkt(APR_SVC_ASM, STREAM_PORT, STREAM_PORT,
	    ASM_STREAM_CMD_OPEN_WRITE_V3, &open, sizeof(open), 6);
	for (ms = 0; ms < 300; ms += 10) {
		while (glink_rx_one()) {
		}
		audio_wait(10);
	}
	(void)glink_send_apr_pkt(APR_SVC_ADM, 0, 0,
	    ADM_CMD_MATRIX_MAP_ROUTINGS_V5, &route, sizeof(route), 7);
	for (ms = 0; ms < 300; ms += 10) {
		while (glink_rx_one()) {
		}
		audio_wait(10);
	}
	(void)glink_send_apr_pkt(APR_SVC_ASM, STREAM_PORT, STREAM_PORT,
	    ASM_DATA_CMD_MEDIA_FMT_UPDATE_V2, &fmt, sizeof(fmt), 8);
	for (ms = 0; ms < 300; ms += 10) {
		while (glink_rx_one()) {
		}
		audio_wait(10);
	}
	(void)glink_send_apr_pkt(APR_SVC_ASM, STREAM_PORT, STREAM_PORT,
	    ASM_SESSION_CMD_RUN_V2, run, sizeof(run), 9);
	for (ms = 0; ms < 1000; ms += 10) {
		while (glink_rx_one()) {
		}
		audio_wait(10);
	}
	printf("SWEET AUDIO: ASM/ADM route done (copp %x, tx %u rx %u)\n",
	    adm_copp, glink_tx_msgs, glink_rx_msgs);
}

/* 1 kHz at 48 kHz */
static const int16_t audio_tone48[48] = {
	0, 428, 848, 1254, 1638, 1995, 2317, 2600,
	2838, 3028, 3165, 3249, 3277, 3249, 3165, 3028,
	2838, 2600, 2317, 1995, 1638, 1254, 848, 428,
	0, -428, -848, -1254, -1638, -1995, -2317, -2600,
	-2838, -3028, -3165, -3249, -3277, -3249, -3165, -3028,
	-2838, -2600, -2317, -1995, -1638, -1254, -848, -428,
};

/*
 * F6 data plane: a contiguous 16 KiB buffer with a 1 kHz stereo tone, mapped
 * for ASM with ASM_CMD_SHARED_MEM_MAP_REGIONS and written with
 * ASM_DATA_CMD_WRITE_V2. The address is the physical page (the DSP's view).
 */
static void
audio_asm_tone(void)
{
	struct {
		uint16_t pool, regions;
		uint32_t property;
		uint32_t low, high, size;
	} __attribute__((packed)) map = {
		3, 1, 0, 0, 0, 16384
	};
	uint32_t wr[8];
	uint32_t ms;
	vm_offset_t buf;
	uint64_t pa;
	int err;

	if (audio_step < 13 || audio_step > 14) {
		return;
	}
	audio_announce("ASM tone buffer (16 KiB) and 1 kHz write");
	if (tone_va_early != 0 && tone_pa_early != 0) {
		buf = tone_va_early;
		pa = tone_pa_early;
		err = 0;
	} else {
		err = audio_contig(AUDIO_BUF_SIZE, &buf, &pa);
	}
	if (err != 0) {
		printf("SWEET AUDIO: tone buffer allocation failed %d\n", err);
		return;
	}
	int16_t *s = (int16_t *)buf;
	for (uint32_t i = 0; i < 4096; i++) {
		/* 0584: without lavaudchime=1 the first write is silence */
		int16_t v = audio_chime ? (int16_t)(audio_tone48[i % 48] * 8) : 0;

		s[2 * i] = v;
		s[2 * i + 1] = v;
	}
	flush_dcache64(pa, 16384, TRUE);
	printf("SWEET AUDIO: tone buffer pa %llx iova %08x (va %lx)\n",
	    (unsigned long long)pa, AUDIO_IOVA_BASE, (unsigned long)buf);

	/* 0583: use proven winning path pool=3, IOVA 0x10000000, high=1 (SID 1). */
	uint32_t win_valid = 0;

	if (smmu != 0) {
		printf("SWEET AUDIO: SMMU pre-write sGFSR=%08x sGFAR=%08x "
		    "SMR0=%08x S2CR0=%08x CB0_FSR=%08x CB0_FAR=%08x:%08x\n",
		    audio_rd(smmu, SMMU_SGFSR),
		    audio_rd(smmu, SMMU_SGFAR),
		    audio_rd(smmu, SMMU_SMR(0)),
		    audio_rd(smmu, SMMU_S2CR(0)),
		    audio_rd(smmu, 0x20058u),
		    audio_rd(smmu, 0x20064u),
		    audio_rd(smmu, 0x20060u));
	}
	asm_map_handle = 0;
	asm_map_status = 0xffffffffu;
	map.pool = 3;
	map.regions = 1;
	map.property = 0;
	map.low = AUDIO_IOVA_BASE;
	map.high = 1u;
	map.size = AUDIO_BUF_SIZE;
	(void)glink_send_apr_pkt(APR_SVC_ASM, 0, 0,
	    ASM_CMD_SHARED_MEM_MAP_REGIONS, &map, sizeof(map), 60);
	for (ms = 0; ms < 500 && asm_map_handle == 0 &&
	    asm_map_status == 0xffffffffu; ms += 10) {
		while (glink_rx_one()) {
		}
		audio_wait(10);
	}
	printf("SWEET AUDIO: ASM map iova=%08x handle=%x status=%u\n",
	    AUDIO_IOVA_BASE, asm_map_handle, asm_map_status);
	if (asm_map_handle != 0 && asm_map_status == 0) {
		memset(wr, 0, sizeof(wr));
		wr[0] = AUDIO_IOVA_BASE;
		wr[1] = 1u;
		wr[2] = asm_map_handle;
		wr[3] = 16384;
		asm_write_done = 0;
		asm_write_status = 0xffffffffu;
		(void)glink_send_apr_pkt(APR_SVC_ASM, STREAM_PORT,
		    STREAM_PORT, ASM_DATA_CMD_WRITE_V2, wr,
		    sizeof(wr), 61);
		for (ms = 0; ms < 1000 && !asm_write_done; ms += 10) {
			while (glink_rx_one()) {
			}
			audio_wait(10);
		}
		printf("SWEET AUDIO: boot chime first done=%u status=%08x\n",
		    asm_write_done, asm_write_status);
		if (smmu != 0) {
			printf("SWEET AUDIO: SMMU post-write sGFSR=%08x "
			    "CB0_FSR=%08x CB0_FSYNR0=%08x CB0_FAR=%08x:%08x\n",
			    audio_rd(smmu, SMMU_SGFSR),
			    audio_rd(smmu, 0x20058u),
			    audio_rd(smmu, 0x20068u),
			    audio_rd(smmu, 0x20064u),
			    audio_rd(smmu, 0x20060u));
		}
		if (asm_write_done && asm_write_status == 0) {
			win_valid = 1;
		}
	}
	uint32_t reps = 0;
	if (!win_valid) {
		printf("SWEET AUDIO: ASM map/write failed, skipping boot chime\n");
	}
	/* 0583: short ~1 s boot chime (12 x 16 KiB @ 48 kHz S16LE stereo). */
	for (uint32_t rep = 0; win_valid && audio_chime && rep < 12; rep++) {
		asm_write_done = 0;
		(void)glink_send_apr_pkt(APR_SVC_ASM, STREAM_PORT,
		    STREAM_PORT, ASM_DATA_CMD_WRITE_V2, wr, sizeof(wr),
		    11 + rep);
		for (ms = 0; ms < 1000 && !asm_write_done; ms += 10) {
			while (glink_rx_one()) {
			}
			audio_wait(10);
		}
		if (!asm_write_done) {
			printf("SWEET AUDIO: tone write %u no WRITE_DONE, "
			    "stopping\n", rep);
			break;
		}
		if (rep == 5) {
			audio_pri_mi2s_sample("mid-tone");
		}
		reps++;
	}
	printf("SWEET AUDIO: ASM 16 KiB tone x%u (tx %u rx %u)\n", reps,
	    glink_tx_msgs, glink_rx_msgs);
	if (win_valid) {
		audio_sent_count = asm_done_count;
		audio_dev_ready = 1;
	}
}

/*
 * 0583: /dev/lavender-audio — raw 48 kHz stereo S16LE PCM playback device.
 * A write is given to the DSP in buffers of up to 16 KiB and returns at once while
 * the DSP has fewer than AUDIO_SLOTS of them; WRITE_DONE (00010d99) frees one.
 */
/* 0585: minor 1, /dev/lavender-mic */
static int audio_mic_open(void);
static void audio_mic_close(void);
static int audio_mic_read(struct uio *uio);

static int
lavender_audio_dev_open(dev_t dev, __unused int flags,
    __unused int devtype, __unused struct proc *p)
{
	if (minor(dev) == 1) {
		return audio_mic_open();
	}
	return audio_dev_ready ? 0 : ENXIO;
}

static int
lavender_audio_dev_close(dev_t dev, __unused int flags,
    __unused int devtype, __unused struct proc *p)
{
	if (minor(dev) == 1) {
		audio_mic_close();
	}
	return 0;
}

static int
lavender_audio_dev_read(dev_t dev, struct uio *uio,
    __unused int ioflag)
{
	return minor(dev) == 1 ? audio_mic_read(uio) : ENOTSUP;
}

static int
lavender_audio_dev_ioctl(__unused dev_t dev, u_long cmd, caddr_t data,
    __unused int fflag, __unused struct proc *p)
{
	if (cmd == LAVENDER_AUDIO_GET_SLOTS) {
		*(uint32_t *)(void *)data = AUDIO_SLOTS;
		return 0;
	}
	return ENOTTY;
}

/*
 * 0585: receiving and sending, one thread at a time. The writer waits for a free buffer with
 * audio_dev_busy held for as long as sound plays, so the reader cannot use that one.
 */
static void
audio_glink_lock(void)
{
	while (__sync_lock_test_and_set(&audio_glink_busy, 1) != 0) {
		audio_wait(1);
	}
}

static void
audio_glink_unlock(void)
{
	__sync_lock_release(&audio_glink_busy);
}

static void
audio_pump(void)
{
	audio_glink_lock();
	while (glink_rx_one()) {
	}
	audio_glink_unlock();
}

static int
audio_send(uint8_t svc, uint16_t src, uint16_t dst, uint32_t opcode, const void *payload, uint32_t len, uint32_t token)
{
	int ok;

	audio_glink_lock();
	ok = glink_send_apr_pkt(svc, src, dst, opcode, payload, len, token);
	audio_glink_unlock();
	return ok;
}

/* Buffers the DSP still has. With audio_dev_busy held. */
static uint32_t
audio_in_flight(void)
{
	audio_pump();
	if ((int32_t)(audio_sent_count - asm_done_count) < 0) {
		audio_sent_count = asm_done_count;      /* late answers after a timeout */
	}
	return audio_sent_count - asm_done_count;
}

static int
lavender_audio_dev_write(dev_t dev, struct uio *uio,
    __unused int ioflag)
{
	uint32_t wr[8];
	int err = 0;

	if (minor(dev) != 0 || !audio_dev_ready || tone_va_early == 0 ||
	    tone_pa_early == 0 || asm_map_handle == 0) {
		return ENXIO;
	}
	while (__sync_lock_test_and_set(&audio_dev_busy, 1) != 0) {
		audio_wait(5);
	}
	while (uio_resid(uio) > 0) {
		int64_t rem = uio_resid(uio);
		uint32_t chunk = (rem > AUDIO_SLOT_SIZE) ? AUDIO_SLOT_SIZE :
		    (uint32_t)rem;
		uint32_t off = audio_next_slot * AUDIO_SLOT_SIZE;
		uint32_t ms;

		/* Align to 4-byte stereo S16 frame boundary. */
		chunk &= ~3u;
		if (chunk == 0) {
			break;
		}
		/*
		 * The DSP plays the buffers in order: with fewer than
		 * AUDIO_SLOTS in flight the next one is free.
		 */
		for (ms = 0; audio_in_flight() >= AUDIO_SLOTS; ms += 5) {
			if (ms >= 1000) {
				break;
			}
			audio_wait(5);
		}
		if (ms >= 1000) {
			audio_sent_count = asm_done_count;
			err = EIO;
			break;
		}
		err = uiomove((caddr_t)(tone_va_early + off), (int)chunk, uio);
		if (err != 0) {
			break;
		}
		flush_dcache64(tone_pa_early + off, chunk, TRUE);
		memset(wr, 0, sizeof(wr));
		wr[0] = AUDIO_IOVA_BASE + off;
		wr[1] = 1u; /* SID 1 */
		wr[2] = asm_map_handle;
		wr[3] = chunk;
		/* a send can fail while the DSP has given back no intent */
		for (ms = 0; ms < 500; ms += 5) {
			if (audio_send(APR_SVC_ASM, STREAM_PORT,
			    STREAM_PORT, ASM_DATA_CMD_WRITE_V2, wr,
			    sizeof(wr), audio_dev_token)) {
				break;
			}
			audio_wait(5);
			(void)audio_in_flight();
		}
		if (ms >= 500) {
			err = EIO;
			break;
		}
		audio_dev_token++;
		audio_sent_count++;
		audio_next_slot = (audio_next_slot + 1) % AUDIO_SLOTS;
	}
	__sync_lock_release(&audio_dev_busy);
	return err;
}

static const struct cdevsw lavender_audio_cdevsw = {
	.d_open       = lavender_audio_dev_open,
	.d_close      = lavender_audio_dev_close,
	.d_read       = lavender_audio_dev_read,
	.d_write      = lavender_audio_dev_write,
	.d_ioctl      = lavender_audio_dev_ioctl,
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
lavender_audio_dev_register(void)
{
	if (!audio_dev_ready || audio_cmajor >= 0) {
		return;
	}
	audio_cmajor = cdevsw_add(-1, &lavender_audio_cdevsw);
	if (audio_cmajor < 0) {
		printf("SWEET AUDIO: cdevsw_add failed\n");
		return;
	}
	devfs_make_node(makedev(audio_cmajor, 0), DEVFS_CHAR,
	    UID_ROOT, GID_WHEEL, 0666, "lavender-audio");
	printf("SWEET AUDIO: registered /dev/lavender-audio (major %d, "
	    "48kHz S16LE stereo)\n", audio_cmajor);
}

/*
 * 0585: the microphones.
 *
 * Path (DTB, stock mixer_paths and msm-analog-cdc.c / msm-digital-cdc.c): both are analog, on the PM660L codec.
 * Main: AMIC1 -> ADC1 (TX_1). Secondary: AMIC3 -> ADC3 (TX_3), which goes out on the second TX line. Both take their
 * bias from MICB_1. The PM660L sends them as PDM over the LPI pins to the LPASS digital codec (decimators 1 and 2), and
 * that one as I2S to the AFE port INT3_MI2S_TX, then ADM (COPP) and an ASM read stream.
 * Everything here is off until /dev/lavender-mic is opened, and off again when it is closed. The speaker uses none of it.
 */
extern int sweet_spmi_lavender_mic_write(unsigned addr, uint8_t val);

static void
mic_an(uint16_t reg, uint8_t mask, uint8_t val)
{
	uint8_t v = 0, now = 0;
	int err = 0;

	if (mask != 0xff) {
		err = sweet_spmi_lavender_read(3, 0xf000u + reg, &v);
	}
	if (err == 0) {
		v = (uint8_t)((v & ~mask) | (val & mask));
		err = sweet_spmi_lavender_mic_write(0xf000u + reg, v);
	}
	if (err != 0) {
		mic_errors++;
	}
	if (mic_verbose || err != 0) {
		(void)sweet_spmi_lavender_read(3, 0xf000u + reg, &now);
		printf("SWEET AUDIO: MIC pm660l %04x <- %02x reads %02x (%d)\n", reg, v, now, err);
	}
}

static void
mic_dig(uint32_t reg, uint8_t mask, uint8_t val)
{
	uint8_t v = (uint8_t)((audio_rd8(codec, reg) & ~mask) | (val & mask));

	audio_wr8(codec, reg, v);
	if (mic_verbose) {
		printf("SWEET AUDIO: MIC codec %03x <- %02x reads %02x\n", reg, v, audio_rd8(codec, reg));
	}
}

/* One command and its answer: the DSP's status, or -1. */
static int
mic_cmd(uint8_t svc, uint16_t src, uint16_t dst, uint32_t opcode, const void *payload, uint32_t len, const char *what)
{
	uint32_t token = MIC_TOKEN | (++mic_token & 0xffffffu), ms;
	int status = -1;

	for (ms = 0; ms < 500 && !audio_send(svc, src, dst, opcode, payload, len, token); ms += 5) {
		audio_wait(5);
		audio_pump();
	}
	for (ms = 0; ms < 1500; ms += 2) {
		audio_pump();
		if (mic_rsp_token == token) {
			status = mic_rsp_op == 0x000110E8u ? (int)mic_rsp_w1 :
			    mic_rsp_op == ADM_CMDRSP_DEVICE_OPEN_V5 ? (int)mic_rsp_w0 : 0;
			break;
		}
		audio_wait(2);
	}
	if (mic_verbose || status != 0) {
		printf("SWEET AUDIO: MIC %s: status %d (%x: %x %x)\n", what, status, mic_rsp_op, mic_rsp_w0, mic_rsp_w1);
	}
	return status;
}

static int
mic_clock(int on)
{
	struct {
		uint32_t payload_size;
		uint32_t mem[3];
		uint32_t module, param;
		uint16_t size, reserved;
		struct afe_clock_set clk;
	} __attribute__((packed)) p;

	memset(&p, 0, sizeof(p));
	p.payload_size = 12 + sizeof(p.clk);
	p.module = AFE_MODULE_CLOCK_SET;
	p.param = AFE_PARAM_ID_CLOCK_SET;
	p.size = sizeof(p.clk);
	p.clk.version = 1;
	p.clk.id = AFE_CLK_INT3_MI2S_IBIT;
	p.clk.hz = on ? 48000 * 16 * 2 : 0;
	p.clk.attribute = 1;            /* COUPLE_NO */
	p.clk.enable = on ? 1 : 0;
	return mic_cmd(APR_SVC_AFE, 1, 0, AFE_SVC_CMD_SET_PARAM, &p, sizeof(p), on ? "bit clock on" : "bit clock off");
}

static void
mic_codec_on(void)
{
	/* PM660L: out of reset (each needs its key first), clock block (stock's cajon2p0 defaults, capture part only) */
	mic_an(0x00d0, 0xff, 0xa5);     /* DIGITAL_SEC_ACCESS */
	mic_an(0x00da, 0xff, 0x0f);     /* DIGITAL_PERPH_RESET_CTL3 */
	mic_an(0x01d0, 0xff, 0xa5);     /* ANALOG_SEC_ACCESS */
	mic_an(0x01da, 0xff, 0x0f);     /* ANALOG_PERPH_RESET_CTL3 */
	mic_an(0x0165, 0xff, 0x4c);     /* TX_1_2_OPAMP_BIAS */
	mic_an(0x0146, 0x30, 0x30);     /* MASTER_BIAS_CTL */
	/* LPASS digital codec clocks. Without its master clock (0584 turns it on) an access stops the machine: say so first. */
	if (mic_verbose) {
		printf("SWEET AUDIO: MIC about to touch the LPASS digital codec\n");
		audio_wait(1000);
	}
	mic_dig(0x028, 0x03, 0x03);     /* CLK_PDM_CTL */
	mic_dig(0x0a4, 0x01, 0x01);     /* TOP_CTL: MCLK is 9.6 MHz */
	mic_dig(0x024, 0x01, 0x01);     /* CLK_MCLK_CTL */
	mic_dig(0x01c, 0x04, 0x04);     /* CLK_OTHR_CTL: CDC_CONN */
	mic_an(0x0046, 0x80, 0x80);     /* CDC_RST_CTL */
	mic_an(0x0048, 0x0c, 0x0c);     /* CDC_TOP_CLK_CTL */
	/* bias 1, "External": 2.6 V, capacitor outside (this board's defaults) */
	mic_an(0x0141, 0xf8, 0xa0);     /* MICB_1_VAL */
	mic_an(0x0145, 0x02, 0x02);     /* TX_1_2_ATEST_CTL_2 */
	mic_an(0x0140, 0x40, 0x00);     /* MICB_1_EN: external bypass capacitor */
	mic_an(0x0140, 0x80, 0x80);
	audio_wait(50);
	/* ADC1 and ADC3, gain 6 as the stock mixer paths */
	mic_an(0x0166, 0xff, 0x42);     /* TXFE_CLKDIV */
	mic_an(0x0049, 0x20, 0x20);     /* ANA_CLK_CTL */
	mic_an(0x004a, 0x10, 0x10);     /* DIG_CLK_CTL */
	audio_wait(10);
	mic_an(0x0163, 0x30, 0x30);     /* TX_1_2_TEST_CTL_2: init */
	mic_an(0x0050, 0x03, 0x00);     /* CONN_TX1_CTL */
	mic_an(0x0051, 0x03, 0x00);     /* CONN_TX2_CTL */
	audio_wait(2);
	mic_an(0x0160, 0xf8, 0x80 | (6 << 3));  /* TX_1_EN */
	mic_an(0x0167, 0xf8, 0x80 | (6 << 3));  /* TX_3_EN */
	audio_wait(12);
	mic_an(0x0163, 0x30, 0x00);
	audio_wait(2);
	/* decimators: 1 = ADC1, 2 = the second line, muted while they settle */
	mic_dig(0x288, 0x01, 0x01);     /* TX1_VOL_CTL_CFG */
	mic_dig(0x2a8, 0x01, 0x01);     /* TX2_VOL_CTL_CFG */
	mic_dig(0x1a0, 0x3f, 0x11);     /* CONN_TX_B1_CTL */
	mic_dig(0x28c, 0x31, 0x10);     /* TX1_MUX_CTL: ADC, 150 Hz high-pass */
	mic_dig(0x2ac, 0x31, 0x10);
	mic_dig(0x010, 0x1f, 0x13);     /* CLK_TX_I2S_CTL: on, 48 kHz */
	mic_dig(0x018, 0x03, 0x03);     /* CLK_TX_CLK_EN_B1_CTL */
	mic_dig(0x28c, 0x08, 0x00);     /* high-pass on */
	mic_dig(0x2ac, 0x08, 0x00);
	mic_dig(0x284, 0xff, 0x00);     /* TX1_VOL_CTL_GAIN: 0 dB, written after the decimator is on */
	mic_dig(0x2a4, 0xff, 0x00);
	audio_wait(40);
	mic_dig(0x288, 0x01, 0x00);
	mic_dig(0x2a8, 0x01, 0x00);
}

static void
mic_codec_off(void)
{
	mic_dig(0x288, 0x01, 0x01);
	mic_dig(0x2a8, 0x01, 0x01);
	mic_dig(0x018, 0x03, 0x00);
	mic_dig(0x004, 0x03, 0x03);     /* CLK_TX_RESET_B1_CTL */
	mic_dig(0x004, 0x03, 0x00);
	mic_dig(0x010, 0x10, 0x00);
	mic_an(0x0160, 0x80, 0x00);
	mic_an(0x0167, 0x80, 0x00);
	mic_an(0x0050, 0x03, 0x02);
	mic_an(0x0051, 0x03, 0x02);
	mic_an(0x004a, 0x10, 0x00);
	mic_an(0x0049, 0x20, 0x00);
	mic_an(0x0140, 0x80, 0x00);
	mic_an(0x0145, 0x02, 0x00);
	mic_an(0x0048, 0x0c, 0x00);
	mic_an(0x0146, 0x30, 0x00);
	mic_dig(0x01c, 0x04, 0x00);
	mic_dig(0x024, 0x01, 0x00);
	mic_dig(0x028, 0x03, 0x00);
}

/* Give the DSP an empty buffer. */
static int
mic_queue(uint32_t slot)
{
	uint32_t rd[5] = { MIC_IOVA + slot * MIC_SLOT_SIZE, 1u, mic_map_handle, MIC_SLOT_SIZE, slot };

	/* the DSP writes past the CPU's caches: nothing of it may stay in them */
	flush_dcache64(mic_pa + slot * MIC_SLOT_SIZE, MIC_SLOT_SIZE, TRUE);
	for (uint32_t ms = 0; ms < 200; ms += 2) {
		if (audio_send(APR_SVC_ASM, MIC_STREAM_PORT, MIC_STREAM_PORT, ASM_DATA_CMD_READ_V2, rd, sizeof(rd),
		    MIC_TOKEN)) {
			return 0;
		}
		audio_wait(2);
		audio_pump();
	}
	return EIO;
}

/* How far mic_start() got, for mic_stop() to undo. */
#define MIC_CLOCK       1u
#define MIC_CODEC       2u
#define MIC_AFE         4u
#define MIC_ADM         8u
#define MIC_ASM         16u
static uint32_t mic_up;

/* With mic_busy held, as mic_start(). */
static void
mic_stop(void)
{
	mic_running = 0;
	if (mic_up & MIC_ASM) {
		(void)mic_cmd(APR_SVC_ASM, MIC_STREAM_PORT, MIC_STREAM_PORT, ASM_SESSION_CMD_PAUSE, NULL, 0, "pause");
		(void)mic_cmd(APR_SVC_ASM, MIC_STREAM_PORT, MIC_STREAM_PORT, ASM_STREAM_CMD_CLOSE, NULL, 0, "close");
	}
	if (mic_up & MIC_ADM) {
		(void)mic_cmd(APR_SVC_ADM, 0, (uint16_t)mic_copp, ADM_CMD_DEVICE_CLOSE_V5, NULL, 0, "device path close");
	}
	if (mic_up & MIC_AFE) {
		uint16_t stop[2] = { AFE_PORT_INT3_MI2S_TX, 0 };

		(void)mic_cmd(APR_SVC_AFE, 1, 0, AFE_PORT_CMD_DEVICE_STOP, stop, sizeof(stop), "port stop");
	}
	if (mic_up & MIC_CODEC) {
		mic_codec_off();
	}
	if (mic_up & MIC_CLOCK) {
		(void)mic_clock(0);
	}
	mic_up = 0;
	mic_verbose = 0;                /* the first start and stop are logged step by step */
}

static int
mic_start(void)
{
	struct {
		uint16_t port_id, payload_size;
		uint32_t mem[3];
		uint32_t module, param;
		uint16_t size, reserved;
		struct afe_i2s_cfg cfg;
	} __attribute__((packed)) port;
	struct {
		uint16_t flags, mode, endpoint1, endpoint2;
		uint32_t topology;
		uint16_t channels, bits;
		uint32_t rate;
		uint8_t map[8];
	} __attribute__((packed)) path;
	struct {
		uint32_t flags, source, topology, format;
		uint16_t bits, reserved;
	} __attribute__((packed)) open = { 0, 0, ASM_TOPOLOGY_NONE, ASM_MEDIA_FMT_MULTI_CHANNEL_PCM_V2, 16, 0 };
	struct {
		uint32_t matrix, sessions;
		uint16_t session, copps;
		uint16_t copp[2];
	} __attribute__((packed)) route = { ADM_MATRIX_AUDIO_TX, 1, MIC_STREAM_PORT >> 8, 1, { 0, 0 } };
	struct {
		uint32_t param, param_size;
		uint32_t frames_per_buf, block_size;
		uint16_t channels, bits;
		uint32_t rate;
		uint16_t is_signed, reserved;
		uint8_t map[8];
	} __attribute__((packed)) enc = { ASM_PARAM_ENC_CFG_BLK_V2, 28, 0, 20, 2, 16, 48000, 1, 0, { 1, 2 } };
	uint16_t start[2] = { AFE_PORT_INT3_MI2S_TX, 0 };
	uint32_t run[3] = { 0, 0, 0 };

	mic_up = MIC_CLOCK;
	if (mic_clock(1) != 0) {
		goto fail;
	}
	mic_up |= MIC_CODEC;
	mic_codec_on();

	memset(&port, 0, sizeof(port));
	port.port_id = AFE_PORT_INT3_MI2S_TX;
	port.module = AFE_MODULE_AUDIO_DEV_INTERFACE;
	port.param = AFE_PARAM_ID_I2S_CONFIG;
	port.size = sizeof(port.cfg);
	port.payload_size = 12 + sizeof(port.cfg);
	port.cfg.version = 1;
	port.cfg.bit_width = 16;
	port.cfg.channel_mode = 1;      /* SD0 */
	port.cfg.mono_stereo = 1;       /* stereo */
	port.cfg.ws_src = 1;            /* internal */
	port.cfg.sample_rate = 48000;
	if (mic_cmd(APR_SVC_AFE, 1, 0, AFE_PORT_CMD_SET_PARAM_V2, &port, sizeof(port), "port config") != 0) {
		goto fail;
	}
	mic_up |= MIC_AFE;
	if (mic_cmd(APR_SVC_AFE, 1, 0, AFE_PORT_CMD_DEVICE_START, start, sizeof(start), "port start") != 0) {
		goto fail;
	}

	memset(&path, 0, sizeof(path));
	path.mode = ADM_PATH_LIVE_REC;
	path.endpoint1 = AFE_PORT_INT3_MI2S_TX;
	path.endpoint2 = 0xffff;
	path.topology = ADM_TOPOLOGY_NONE;
	path.channels = 2;
	path.bits = 16;
	path.rate = 48000;
	path.map[0] = 1;
	path.map[1] = 2;
	if (mic_cmd(APR_SVC_ADM, 0, 0, ADM_CMD_DEVICE_OPEN_V5, &path, sizeof(path), "device path open") != 0 ||
	    mic_rsp_op != ADM_CMDRSP_DEVICE_OPEN_V5) {
		goto fail;
	}
	mic_copp = mic_rsp_w1 & 0xffffu;
	mic_up |= MIC_ADM;

	if (mic_cmd(APR_SVC_ASM, MIC_STREAM_PORT, MIC_STREAM_PORT, ASM_STREAM_CMD_OPEN_READ_V3, &open, sizeof(open),
	    "stream open") != 0) {
		goto fail;
	}
	mic_up |= MIC_ASM;
	route.copp[0] = (uint16_t)mic_copp;
	if (mic_cmd(APR_SVC_ADM, 0, 0, ADM_CMD_MATRIX_MAP_ROUTINGS_V5, &route, sizeof(route), "route") != 0 ||
	    mic_cmd(APR_SVC_ASM, MIC_STREAM_PORT, MIC_STREAM_PORT, ASM_STREAM_CMD_SET_ENCDEC_PARAM, &enc, sizeof(enc),
	    "format") != 0 ||
	    mic_cmd(APR_SVC_ASM, MIC_STREAM_PORT, MIC_STREAM_PORT, ASM_SESSION_CMD_RUN_V2, run, sizeof(run),
	    "run") != 0) {
		goto fail;
	}
	mic_done = mic_taken = mic_off = 0;
	for (uint32_t i = 0; i < MIC_SLOTS; i++) {
		if (mic_queue(i) != 0) {
			goto fail;
		}
	}
	mic_running = 1;
	return 0;
fail:
	printf("SWEET AUDIO: MIC start failed (got to %x)\n", mic_up);
	mic_stop();
	return EIO;
}

/* The present buffer with sound in it, waiting for it up to half a second. */
static int
mic_wait(const uint8_t **data, uint32_t *size)
{
	uint32_t i = mic_taken % MIC_SLOTS, ms;

	for (ms = 0;; ms += 3) {
		audio_pump();
		if (mic_taken != mic_done) {
			break;
		}
		if (ms >= 500) {
			return EIO;
		}
		audio_wait(3);
	}
	if (mic_off == 0) {
		flush_dcache64(mic_pa + i * MIC_SLOT_SIZE, MIC_SLOT_SIZE, TRUE);
	}
	*size = 0;
	if (mic_slot[i].status == 0 && mic_slot[i].size <= MIC_SLOT_SIZE &&
	    mic_slot[i].offset <= MIC_SLOT_SIZE - mic_slot[i].size) {
		*size = mic_slot[i].size & ~3u;
	} else {
		mic_errors++;
	}
	*data = (const uint8_t *)mic_va + i * MIC_SLOT_SIZE + (*size != 0 ? mic_slot[i].offset : 0);
	return 0;
}

static int
mic_next(void)
{
	uint32_t i = mic_taken % MIC_SLOTS;

	mic_taken++;
	mic_off = 0;
	return mic_queue(i);
}

static void
mic_lock(void)
{
	while (__sync_lock_test_and_set(&mic_busy, 1) != 0) {
		audio_wait(5);
	}
}

static void
mic_unlock(void)
{
	__sync_lock_release(&mic_busy);
}

static int
audio_mic_open(void)
{
	int err = 0;

	if (mic_map_handle == 0) {
		return ENXIO;
	}
	mic_lock();
	if (!mic_running) {
		err = mic_start();
	}
	mic_unlock();
	return err;
}

static void
audio_mic_close(void)
{
	mic_lock();
	if (mic_up != 0) {
		mic_stop();
	}
	mic_unlock();
}

/* What there is, at least one buffer's worth or what was asked for. */
static int
audio_mic_read(struct uio *uio)
{
	int err = 0, some = 0;

	mic_lock();
	while (err == 0 && uio_resid(uio) >= 4) {
		const uint8_t *data;
		uint32_t size;
		int64_t n;

		if (!mic_running) {
			err = EIO;
			break;
		}
		if (some) {
			audio_pump();
			if (mic_taken == mic_done) {
				break;
			}
		}
		err = mic_wait(&data, &size);
		if (err != 0) {
			break;
		}
		n = (int64_t)size - mic_off;
		if (n > uio_resid(uio)) {
			n = uio_resid(uio) & ~3ll;
		}
		if (n > 0) {
			err = uiomove((const char *)data + mic_off, (int)n, uio);
			mic_off += (uint32_t)n;
			some = 1;
		}
		if (err == 0 && mic_off >= size && mic_next() != 0) {
			mic_stop();
			err = some ? 0 : EIO;
			break;
		}
	}
	mic_unlock();
	return err;
}

static uint32_t
mic_isqrt(uint64_t v)
{
	uint64_t r = 0, bit = 1ull << 62;

	while (bit > v) {
		bit >>= 2;
	}
	for (; bit != 0; bit >>= 2) {
		if (v >= r + bit) {
			v -= r + bit;
			r = (r >> 1) + bit;
		} else {
			r >>= 1;
		}
	}
	return (uint32_t)r;
}

/* Keep two buffers of a 1 kHz tone in the speaker's queue; leave it alone while iOS plays. */
static void
mic_test_tone(void)
{
	const uint32_t frames = 3840;   /* 80 whole periods */

	if (__sync_lock_test_and_set(&audio_dev_busy, 1) != 0) {
		return;
	}
	while (audio_in_flight() < 2) {
		uint32_t off = audio_next_slot * AUDIO_SLOT_SIZE;
		uint32_t wr[8] = { AUDIO_IOVA_BASE + off, 1u, asm_map_handle, frames * 4 };
		int16_t *s = (int16_t *)(tone_va_early + off);

		for (uint32_t i = 0; i < frames; i++) {
			s[2 * i] = s[2 * i + 1] = (int16_t)(audio_tone48[i % 48] * 3);
		}
		flush_dcache64(tone_pa_early + off, frames * 4, TRUE);
		if (!audio_send(APR_SVC_ASM, STREAM_PORT, STREAM_PORT, ASM_DATA_CMD_WRITE_V2, wr, sizeof(wr),
		    audio_dev_token)) {
			break;
		}
		audio_dev_token++;
		audio_sent_count++;
		audio_next_slot = (audio_next_slot + 1) % AUDIO_SLOTS;
	}
	__sync_lock_release(&audio_dev_busy);
}

/*
 * 24 seconds of levels, never of sound: peak, RMS (without the mean) and how much 1 kHz there is, of each microphone.
 * From second 8 to 13 the speaker plays 1 kHz, so the capture proves itself with nobody around.
 */
static void
audio_mic_selftest(void)
{
	uint64_t quiet[2] = { 0, 0 }, loud[2] = { 0, 0 };
	uint32_t sec, k;
	int err;

	if ((err = audio_mic_open()) != 0) {
		printf("SWEET AUDIO: MIC_TEST_FAIL no capture (%d)\n", err);
		return;
	}
	mic_lock();
	for (sec = 0; sec < 24 && err == 0; sec++) {
		bool tone = sec >= 8 && sec < 14;
		int64_t sum[2] = { 0, 0 }, sq[2] = { 0, 0 }, ci[2] = { 0, 0 }, cq[2] = { 0, 0 };
		uint32_t n = 0, buffers = 0, empty = 0, peak[2] = { 0, 0 }, rms[2], one[2];

		while (n < 48000) {
			const uint8_t *data;
			uint32_t size;

			if (tone) {
				mic_test_tone();
			}
			if ((err = mic_wait(&data, &size)) != 0) {
				break;
			}
			for (uint32_t i = 0; i < size / 4; i++, n++) {
				for (k = 0; k < 2; k++) {
					int32_t v = ((const int16_t *)(const void *)data)[2 * i + k];
					uint32_t a = (uint32_t)(v < 0 ? -v : v);

					peak[k] = a > peak[k] ? a : peak[k];
					sum[k] += v;
					sq[k] += (int64_t)v * v;
					ci[k] += (int64_t)v * audio_tone48[n % 48];
					cq[k] += (int64_t)v * audio_tone48[(n + 12) % 48];
				}
			}
			empty += size == 0;
			buffers++;
			if ((err = mic_next()) != 0 || buffers > 200) {
				break;
			}
		}
		if (n == 0) {
			err = EIO;
			break;
		}
		for (k = 0; k < 2; k++) {
			int64_t mean = sum[k] / (int64_t)n, i = ci[k] / (int64_t)n, q = cq[k] / (int64_t)n;

			sq[k] = sq[k] / (int64_t)n - mean * mean;
			rms[k] = mic_isqrt(sq[k] > 0 ? (uint64_t)sq[k] : 0);
			sum[k] = mean;
			/* the amplitude of the 1 kHz, times ten: 3277 is the table's */
			one[k] = mic_isqrt((uint64_t)(i * i + q * q)) * 20 / 3277;
			if (sec >= 2 && sec < 8) {
				quiet[k] += one[k];
			} else if (sec >= 9 && sec < 13) {
				loud[k] += one[k];
			}
		}
		printf("SWEET AUDIO: MIC s%02u %s main peak %u rms %u dc %d 1k %u.%u | second peak %u rms %u dc %d 1k %u.%u "
		    "(%u buffers, %u empty)\n", sec, tone ? "TONE " : "quiet", peak[0], rms[0], (int)sum[0], one[0] / 10,
		    one[0] % 10, peak[1], rms[1], (int)sum[1], one[1] / 10, one[1] % 10, buffers, empty);
	}
	mic_unlock();
	audio_mic_close();
	if (err != 0) {
		printf("SWEET AUDIO: MIC_TEST_FAIL no more sound at second %u (%d), %u buffers, %u errors\n", sec, err, mic_done,
		    mic_errors);
		return;
	}
	/* six quiet seconds against four with the tone */
	for (k = 0; k < 2; k++) {
		quiet[k] /= 6;
		loud[k] /= 4;
	}
	printf("SWEET AUDIO: MIC_TEST_END 1 kHz x10: main quiet %llu tone %llu, second quiet %llu tone %llu: %s (%u errors)\n",
	    quiet[0], loud[0], quiet[1], loud[1],
	    loud[0] > 4 * quiet[0] + 50 ? "the main microphone hears the speaker" :
	    loud[1] > 4 * quiet[1] + 50 ? "only the second microphone hears the speaker" : "no microphone hears the speaker",
	    mic_errors);
}

/* Once the speaker is ready. */
static void
audio_mic_setup(void)
{
	struct {
		uint16_t pool, regions;
		uint32_t property;
		uint32_t low, high, size;
	} __attribute__((packed)) map = { 3, 1, 0, MIC_IOVA, 1, MIC_BUF_SIZE };
	static const uint16_t rail[] = { 0x4608, 0x4640, 0x4641, 0x4645, 0x4646 };
	uint8_t v[5] = { 0 };

	if (mic_va == 0 || codec == 0 || pinctrl == 0) {
		printf("SWEET AUDIO: MIC_TEST_FAIL no buffer or no codec\n");
		return;
	}
	/* PM660L L7 feeds the bias; it also feeds the USB PHY, so it should be on. Only read: the RPM owns it. */
	for (uint32_t i = 0; i < 5; i++) {
		(void)sweet_spmi_lavender_read(3, rail[i], &v[i]);
	}
	printf("SWEET AUDIO: MIC rail L7 status %02x set %02x%02x mode %02x enable %02x\n", v[0], v[2], v[1], v[3], v[4]);
	audio_lpi_pdm_pins("mic");
	if (mic_cmd(APR_SVC_ASM, 0, 0, ASM_CMD_SHARED_MEM_MAP_REGIONS, &map, sizeof(map), "buffer map") != 0 ||
	    mic_rsp_op != ASM_CMDRSP_SHARED_MEM_MAP_REGIONS || mic_rsp_w0 == 0) {
		printf("SWEET AUDIO: MIC_TEST_FAIL the DSP did not take the buffer\n");
		return;
	}
	mic_map_handle = mic_rsp_w0;
	/* only root and mobile (mediaserverd): it is a microphone */
	devfs_make_node(makedev(audio_cmajor, 1), DEVFS_CHAR, 501, 501, 0600, "lavender-mic");
	printf("SWEET AUDIO: registered /dev/lavender-mic (48kHz S16LE, left main, right second)\n");
	if (audio_mic & 2u) {
		audio_mic_selftest();
	}
}

/* Read-modify-write one PM660L analog register (the SPMI helper whitelists
 * only the speaker path). */
static int
pm660l_update(uint16_t reg, uint8_t mask, uint8_t val)
{
	uint8_t v = 0;

	if (sweet_spmi_lavender_read(3, 0xf000u + reg, &v) != 0) {
		return -1;
	}
	v = (uint8_t)((v & ~mask) | (val & mask));
	return sweet_spmi_lavender_write(3, 0xf000u + reg, v);
}

/*
 * F4: the vendor PM660L speaker PA sequence (PRE/POST_PMU of the SPK PA
 * widget): analog clock on, VBAT LDO/power stage, RX_EAR enable, then the
 * SPKR_DRV_CTL power-up and the PA enable bit.
 */
/* Write a PM660L register, then read it back and log the result. */
static void
pm660l_wr(uint16_t reg, uint8_t mask, uint8_t val, const char *what)
{
	uint8_t v = 0;
	int e = pm660l_update(reg, mask, val);

	(void)sweet_spmi_lavender_read(3, 0xf000u + reg, &v);
	printf("SWEET AUDIO: PM660L w %04x m %02x v %02x -> %02x (%d) %s\n",
	    reg, mask, val, v, e, what);
}

/*
 * F4: vendor PM660L speaker power-up for codec version 2.0 (CAJON_2_0):
 * clock block, msm_anlg_cdc_boost_on (SEC_ACCESS, PERPH_RESET_CTL3,
 * CURRENT_LIMIT 0xA2, SPKR_DRV*, SLOPE_COMP, DAC/OCP, BOOST_EN_CTL) and
 * the SPK PA PRE/POST_PMU sequence.
 */
static void
audio_pm660l_speaker(void)
{
	if (audio_step != 14) {
		return;
	}
	audio_announce("PM660L clock block + speaker boost/PA enable (vendor 2.0)");
	audio_wr(mclk, 0x18, 1);
	printf("SWEET AUDIO: LPASS MCLK 0x15020018 -> %08x\n",
	    audio_rd(mclk, 0x18));
	audio_wait(5);
	pm660l_wr(0x0146, 0xff, 0x30, "MASTER_BIAS_CTL=0x30");
	pm660l_wr(0x0046, 0x80, 0x80, "CDC_RST_CTL");
	pm660l_wr(0x0048, 0x0c, 0x0c, "CDC_TOP_CLK_CTL");
	audio_wait(2);
	/* msm_anlg_cdc_boost_on, version >= CAJON_2_0 */
	pm660l_wr(0x00da, 0x0f, 0x0f, "DIGITAL_PERPH_RESET_CTL3");
	pm660l_wr(0x01d0, 0xff, 0xa5, "ANALOG_SEC_ACCESS=0xA5");
	pm660l_wr(0x01da, 0xff, 0x0f, "ANALOG_PERPH_RESET_CTL3");
	pm660l_wr(0x01c0, 0xff, 0xa2, "CURRENT_LIMIT=0xA2");
	pm660l_wr(0x01b2, 0x69, 0x69, "SPKR_DRV_CTL|=0x69");
	pm660l_wr(0x01b7, 0x01, 0x01, "SPKR_DRV_DBG|=0x01");
	pm660l_wr(0x01c4, 0x88, 0x88, "SLOPE_COMP_IP_ZERO|=0x88");
	pm660l_wr(0x01b0, 0x03, 0x03, "SPKR_DAC_CTL|=0x03");
	pm660l_wr(0x01b4, 0xe1, 0xe1, "SPKR_OCP_CTL|=0xE1");
	pm660l_wr(0x01c3, 0x40, 0x00, "BOOST_EN_CTL clear 0x40");
	pm660l_wr(0x004a, 0x84, 0x84, "DIG_CLK_CTL|=0x84 (RX3 CLK)");
	pm660l_wr(0x004a, 0x20, 0x20, "DIG_CLK_CTL|=0x20 (boost clock)");
	pm660l_wr(0x01c3, 0x80, 0x80, "BOOST_EN_CTL|=0x80");
	audio_wait(1);
	pm660l_wr(0x01c3, 0x40, 0x40, "BOOST_EN_CTL|=0x40");
	audio_wait(2);
	printf("SWEET AUDIO: PM660L boost sequence done\n");
	pm660l_wr(0x0193, 0x81, 0x81, "RX_COM_BIAS_DAC|=0x81");
	/* SPK PA PRE_PMU / POST_PMU */
	pm660l_wr(0x0049, 0x10, 0x10, "ANA_CLK_CTL|=0x10");
	pm660l_wr(0x01b5, 0x01, 0x01, "SPKR_PWRSTG_CTL|=0x01");
	audio_wait(2);
	pm660l_wr(0x01b5, 0xe0, 0xe0, "SPKR_PWRSTG_CTL|=0xE0");
	pm660l_wr(0x019e, 0x01, 0x01, "RX_EAR_CTL|=0x01");
	audio_wait(2);
	pm660l_wr(0x01b2, 0xef, 0xef, "SPKR_DRV_CTL|=0xEF");
	pm660l_wr(0x01b2, 0x80, 0x80, "SPK PA enable bit7");
	pm660l_wr(0x01b0, 0x80, 0x80, "SPK DAC enable bit7");
	printf("SWEET AUDIO: PM660L speaker PA writes done\n");
}
/*
 * F4 read-only: the PM660L clock-block and speaker registers plus the LPASS
 * MCLK/pinctrl state, so the next write sequence is based on what is on.
 */
static void
audio_pm660l_state(void)
{
	static const uint16_t regs[] = {
		0x0046, 0x0048, 0x0049, 0x0146, 0x01b0, 0x01b2,
		0x01b5, 0x019e, 0x01c3, 0x01c0, 0x01c1,
	};

	if (audio_step < 15) {
		return;
	}
	audio_announce("PM660L clock/PA state (read only)");
	for (uint32_t i = 0; i < sizeof(regs) / sizeof(regs[0]); i++) {
		uint8_t v = 0;
		int err = sweet_spmi_lavender_read(3, 0xf000u + regs[i],
		    &v);

		printf("SWEET AUDIO: PM660L state[%04x] = %02x (%d)\n",
		    regs[i], v, err);
		audio_wait(10);
	}
	printf("SWEET AUDIO: LPASS mclk 0x15020018 = %08x pinctrl 0x0 "
	    "= %08x\n", audio_rd(mclk, 0x18), audio_rd(pinctrl, 0x0));
}

/*
 * AFE remote LPASS core hardware vote (vendor afe_vote_lpass_core_hw):
 * opcode 0x100f4, payload {u32 hw_block_id, char client_name[8]}, response
 * 0x100f5 with {u32 client_handle}.  Blocks: MACRO=3, DCODEC=4.
 */
static int
audio_afe_vote(uint32_t block, const char *name, uint32_t token,
    uint32_t src_port)
{
	struct {
		uint32_t block;
		char name[8];
	} __attribute__((packed)) vote;
	uint32_t ms;

	memset(&vote, 0, sizeof(vote));
	vote.block = block;
	for (uint32_t i = 0; i < 7 && name[i] != '\0'; i++) {
		vote.name[i] = name[i];
	}
	afe_vote_seen = 0;
	afe_vote_handle = 0;
	afe_vote_status = 0xffffffffu;
	(void)glink_send_apr_pkt(APR_SVC_AFE, src_port, 0, 0x000100F4u,
	    &vote, sizeof(vote), token);
	for (ms = 0; ms < 1000 && !afe_vote_seen; ms += 10) {
		while (glink_rx_one()) {
		}
		audio_wait(10);
	}
	printf("SWEET AUDIO: AFE vote block %u src %u handle %x "
	    "status %u seen %u\n", block, src_port, afe_vote_handle,
	    afe_vote_status, afe_vote_seen);
	return (afe_vote_seen || afe_vote_status == 0) ? 0 : -1;
}

/* Read-only: the LPASS SoundWire master registers (0x152c1000). */
static void
audio_swr_state(void)
{
	if (audio_step < 15) {
		return;
	}
	audio_announce("SWR master state after the LPASS core clock");
	audio_wr(mclk, 0x18, 1);
	printf("SWEET AUDIO: LPASS MCLK 0x15020018 -> %08x\n",
	    audio_rd(mclk, 0x18));
	printf("SWEET AUDIO: GCC GDSC 7d034=%08x 7d038=%08x 7d03c=%08x "
	    "7d040=%08x 7d044=%08x 7d048=%08x 7d04c=%08x\n",
	    audio_rd(gcc, 0x7d034), audio_rd(gcc, 0x7d038),
	    audio_rd(gcc, 0x7d03c), audio_rd(gcc, 0x7d040),
	    audio_rd(gcc, 0x7d044), audio_rd(gcc, 0x7d048),
	    audio_rd(gcc, 0x7d04c));
	printf("SWEET AUDIO: SWR[0000]=%08x [0004]=%08x [0008]=%08x "
	    "[1044]=%08x [1048]=%08x\n",
	    audio_rd(codec, 0x1000), audio_rd(codec, 0x1004),
	    audio_rd(codec, 0x1008), audio_rd(codec, 0x1044),
	    audio_rd(codec, 0x1048));
	audio_announce("SWR master read done");
}
/*
 * Early LPASS digital codec / PDM RX3 init, executed after the LPASS power-up
 * and BEFORE the ADSP firmware starts.  The block is readable then (the 0500
 * probe at ~51 s returned zeros without stalling); once the DSP audio is up an
 * AP access to 0x152c0000 stalls.  The vendor msm-digital-cdc sequence is:
 * PDM clock, MCLK 9.6 MHz selector, RX I2S clock (48 kHz/16-bit), RX3 unmute
 * and RX3 MIX1 INP1 = RX3 (PDM_OUT_RX3).
 */
static void
audio_dig_early_init(void)
{
	if (audio_step < 2) {
		return;
	}
	audio_announce("LPASS digital codec/PDM RX3 init");
	printf("SWEET AUDIO: DIG w 01c (CDC_CONN)\n");
	audio_wr8(codec, 0x01c, 0x04);   /* CLK_OTHR_CTL: CDC_CONN */
	printf("SWEET AUDIO: DIG w 024 (CLK_MCLK)\n");
	audio_wr8(codec, 0x024, 0x01);   /* CLK_MCLK_CTL: MCLK on */
	printf("SWEET AUDIO: DIG w 028 (PDM)\n");
	audio_wr8(codec, 0x028, 0x03);   /* CLK_PDM_CTL: PDM clock on */
	printf("SWEET AUDIO: DIG w 00c (RX I2S)\n");
	audio_wr8(codec, 0x00c, 0x33);   /* 48k, 16-bit, RX I2S clock on */
	printf("SWEET AUDIO: DIG w 0a4 (TOP 9.6)\n");
	audio_wr8(codec, 0x0a4, 0x01);   /* TOP_CTL: 9.6 MHz MCLK */
	printf("SWEET AUDIO: DIG w 094/198=05/09c\n");
	audio_wr8(codec, 0x094, 0x00);   /* RX3_B6_CTL: unmute */
	audio_wr8(codec, 0x198, 0x05);   /* CONN_RX3_B1: INP1 = RX3 (mux idx 5) */
	audio_wr8(codec, 0x09c, 0x00);   /* RX3_VOL: 0 dB */
	printf("SWEET AUDIO: DIG w 020 (CLK_RX_B1 RX3)\n");
	audio_wr8(codec, 0x020, 0x04);   /* CLK_RX_B1_CTL: RX3 interpolator clock */
	audio_wait(2);
	printf("SWEET AUDIO: DIG init 01c=%02x 024=%02x 028=%02x 00c=%02x "
	    "0a4=%02x 094=%02x 198=%02x 09c=%02x 020=%02x\n",
	    audio_rd8(codec, 0x01c), audio_rd8(codec, 0x024),
	    audio_rd8(codec, 0x028), audio_rd8(codec, 0x00c),
	    audio_rd8(codec, 0x0a4), audio_rd8(codec, 0x094),
	    audio_rd8(codec, 0x198), audio_rd8(codec, 0x09c),
	    audio_rd8(codec, 0x020));
}
/* F5 read-only: the LPASS digital codec registers that feed PDM_OUT_RX3. */
static void
audio_dig_state(void)
{
	static const uint16_t regs[] = {
		0x00c, 0x024, 0x028, 0x094, 0x09c, 0x0a4, 0x198,
	};

	if (audio_step < 15) {
		return;
	}
	audio_announce("LPASS digital codec state (read only)");
	for (uint32_t i = 0; i < sizeof(regs) / sizeof(regs[0]); i++) {
		printf("SWEET AUDIO: DIG[%03x] = %02x\n", regs[i],
		    audio_rd(codec, regs[i]) & 0xffu);
		audio_wait(10);
	}
}

/*
 * F4: PM660L analog codec read-only probe. The codec is the SPMI device at
 * SID 3, base 0xf000 (vendor msm-analog-cdc.c); the lavender observer read
 * path is extended for that peripheral in sweet_spmi.c (0510).
 */
static void
audio_pm660l(void)
{
	static const struct {
		uint16_t reg;
		const char *name;
	} regs[] = {
		{ 0x0000, "DIG_REV1" }, { 0x0001, "DIG_REV2" },
		{ 0x0004, "DIG_TYPE" }, { 0x0005, "DIG_SUBTYPE" },
		{ 0x0046, "DIG_RST_CTL" }, { 0x0048, "DIG_TOP_CLK" },
		{ 0x0049, "DIG_ANA_CLK" }, { 0x004A, "DIG_DIG_CLK" },
		{ 0x0100, "ANA_REV1" }, { 0x0101, "ANA_REV2" },
		{ 0x0102, "ANA_REV3" }, { 0x0103, "ANA_REV4" },
		{ 0x0104, "ANA_TYPE" }, { 0x0105, "ANA_SUBTYPE" },
		{ 0x0140, "MICB_1_EN" }, { 0x0144, "MICB_2_EN" },
		{ 0x0193, "RX_BIAS_DAC" }, { 0x0197, "HPH_CNP_EN" },
		{ 0x01B0, "SPKR_DAC_CTL" }, { 0x01B5, "SPKR_PWRSTG" },
		{ 0x01B6, "SPKR_DRV_MISC" }, { 0x01C0, "CURRENT_LIMIT" },
		{ 0x01C1, "OUTPUT_VOLTAGE" }, { 0x01C3, "BOOST_EN_CTL" },
	};

	if (audio_step < 8) {
		return;
	}
	audio_announce("read the PM660L analog codec over SPMI (SID 3, 0xf000)");
	for (uint32_t i = 0; i < sizeof(regs) / sizeof(regs[0]); i++) {
		uint8_t v = 0;
		int err = sweet_spmi_lavender_read(3, 0xf000u + regs[i].reg,
		    &v);

		printf("SWEET AUDIO: PM660L %-14s [%04x] = %02x (%d)\n",
		    regs[i].name, regs[i].reg, v, err);
		audio_wait(20);
	}
}

/*
 * F4 write path test: the PM660L DIG spare registers (0xf070..0xf072, POR 0)
 * are the only writes the guarded SPMI helper allows for now. Write 0x5a,
 * read it back, then restore the old value and read it again.
 */
static void
audio_pm660l_write(void)
{
	uint8_t orig = 0, after = 0, restored = 0;
	int err;

	if (audio_step < 9) {
		return;
	}
	audio_announce("PM660L spare write/read-back/restore (SID 3 0xf070)");
	err = sweet_spmi_lavender_read(3, 0xf070u, &orig);
	printf("SWEET AUDIO: PM660L spare read %02x (%d)\n", orig, err);
	if (err != 0) {
		return;
	}
	err = sweet_spmi_lavender_write(3, 0xf070u, 0x5au);
	printf("SWEET AUDIO: PM660L spare write 5a (%d)\n", err);
	(void)sweet_spmi_lavender_read(3, 0xf070u, &after);
	err = sweet_spmi_lavender_write(3, 0xf070u, orig);
	printf("SWEET AUDIO: PM660L spare restore %02x (%d)\n", orig, err);
	(void)sweet_spmi_lavender_read(3, 0xf070u, &restored);
	printf("SWEET AUDIO: PM660L spare readback %02x restore %02x\n",
	    after, restored);
}

static void
audio_q6ss(void)
{
	if (!lpass_on) {
		printf("SWEET AUDIO: LPASS off; not touching the Q6SS at %08x\n",
		    Q6SS_PA);
		return;
	}
	audio_announce("read the ADSP Q6SS registers (domain is on)");
	printf("SWEET AUDIO: q6 reset %08x gfmux %08x pwr %08x mem_pwr %08x\n",
	    audio_rd(q6ss, Q6SS_RESET), audio_rd(q6ss, Q6SS_GFMUX_CTL),
	    audio_rd(q6ss, Q6SS_PWR_CTL), audio_rd(q6ss, Q6SS_MEM_PWR_CTL));
	printf("SWEET AUDIO: q6 xo_cbcr %08x sleep %08x bhs %08x bhs62 %08x "
	    "mem_pwr2 %08x\n", audio_rd(q6ss, Q6SS_XO_CBCR),
	    audio_rd(q6ss, Q6SS_SLEEP), audio_rd(q6ss, Q6SS_BHS_STATUS),
	    audio_rd(q6ss, Q6V62_BHS_STATUS),
	    audio_rd(q6ss, Q6SS_MEM_PWR_CTL2));
}

static const char *
audio_smmu_type(uint32_t s2cr)
{
	switch ((s2cr >> 16) & 3u) {
	case 0:
		return "translate";
	case 1:
		return "bypass";
	case 2:
		return "fault";
	default:
		return "reserved";
	}
}

static void
audio_lpass_smmu(void)
{
	uint32_t cbcr = audio_rd(gcc, GCC_LPASS_SMMU_CBCR);

	if (cbcr & CBCR_OFF) {
		printf("SWEET AUDIO: LPASS SMMU vote clock is off; not reading "
		    "0x%08x\n", LPASS_SMMU_PA);
		return;
	}
	audio_announce("read the LPASS Q6 SMMU global registers");
	printf("SWEET AUDIO: lpass smmu sCR0 %08x sACR %08x IDR0 %08x IDR1 %08x "
	    "IDR7 %08x\n", audio_rd(smmu, SMMU_SCR0), audio_rd(smmu, SMMU_SACR),
	    audio_rd(smmu, SMMU_IDR0), audio_rd(smmu, SMMU_IDR1),
	    audio_rd(smmu, SMMU_IDR7));
	printf("SWEET AUDIO: lpass smmu sGFAR %08x sGFSR %08x\n",
	    audio_rd(smmu, SMMU_SGFAR), audio_rd(smmu, SMMU_SGFSR));
	uint32_t free_slot = 0xffffffffu, has_sid1 = 0;

	for (uint32_t i = 0; i < 16; i++) {
		uint32_t smr = audio_rd(smmu, SMMU_SMR(i));
		uint32_t s2cr;

		if (!(smr & SMMU_SMR_VALID)) {
			if (free_slot == 0xffffffffu) {
				free_slot = i;
			}
			continue;
		}
		if ((smr & 0x7fffu) == 1u) {
			has_sid1 = 1;
		}
		s2cr = audio_rd(smmu, SMMU_S2CR(i));
		printf("SWEET AUDIO: lpass SMR[%u] %08x sid %04x -> S2CR %08x "
		    "%s cb %u\n", i, smr, smr & 0x7fffu, s2cr,
		    audio_smmu_type(s2cr), s2cr & 0xffu);
	}
	if (!has_sid1 && free_slot != 0xffffffffu) {
		/*
		 * 0572 proved S2CR rejects BYPASS (0x00010000 -> reads back
		 * 0x00020000 FAULT). Install a minimal Stage-1 AArch64 4 KiB
		 * identity table (1 GiB blocks for 0x80000000..0xffffffff,
		 * Normal Non-Cacheable) in a free Context Bank (0..12) and
		 * point SMR[free_slot] (SID 1) -> S2CR TRANSLATE (TYPE=0).
		 */
		uint32_t cb = 0;
		vm_offset_t cb_off;
		vm_offset_t l1_va = 0;
		uint64_t l1_pa = 0;
		uint64_t *l1;

		for (cb = 0; cb < 13; cb++) {
			uint32_t sctlr = audio_rd(smmu,
			    0x20000u + (cb << 12) + 0x00u);
			if ((sctlr & 1u) == 0) {
				break;
			}
		}
		if (cb < 13 && audio_contig(4096, &l1_va, &l1_pa) == 0 &&
		    audio_contig(AUDIO_BUF_SIZE, &tone_va_early, &tone_pa_early) == 0) {
			vm_offset_t l2_va = 0, l3_va = 0;
			uint64_t l2_pa = 0, l3_pa = 0;

			l1 = (uint64_t *)l1_va;
			/* 0582: AP=01 (bit 6, RW EL0+EL1) to fix CB0 PF (0x08). */
			/* L1 1 GiB blocks: [1:0]=01, Attr0(NC)=0, AP=01(RW),
			 * SH=10(OSH), AF=1 -> 0x641. */
			l1[2] = 0x0000000080000641ULL; /* 0x80000000..0xbfffffff */
			l1[3] = 0x00000000c0000641ULL; /* 0xc0000000..0xffffffff */
			/* Map IOVA 0x10000000 (AUDIO_BUF_SIZE) -> tone_pa_early */
			if (audio_contig(4096, &l2_va, &l2_pa) == 0 &&
			    audio_contig(4096, &l3_va, &l3_pa) == 0) {
				uint64_t *l2 = (uint64_t *)l2_va;
				uint64_t *l3 = (uint64_t *)l3_va;

				l1[0] = l2_pa | 0x3ULL;
				l2[0x80] = l3_pa | 0x3ULL; /* 0x10000000 */
				for (uint32_t pg = 0; pg < AUDIO_BUF_SIZE / 4096; pg++) {
					l3[pg] = (tone_pa_early +
					    ((uint64_t)pg << 12)) | 0x643ULL;
				}
				/* 0585: the capture buffer, right after the playback's */
				if (audio_mic != 0 &&
				    audio_contig(MIC_BUF_SIZE, &mic_va, &mic_pa) == 0) {
					for (uint32_t pg = 0; pg < MIC_BUF_SIZE / 4096; pg++) {
						l3[AUDIO_BUF_SIZE / 4096 + pg] = (mic_pa +
						    ((uint64_t)pg << 12)) | 0x643ULL;
					}
				}
				flush_dcache64(l2_pa, 4096, TRUE);
				flush_dcache64(l3_pa, 4096, TRUE);
			}
			flush_dcache64(l1_pa, 4096, TRUE);

			cb_off = 0x20000u + (cb << 12);
			printf("SWEET AUDIO: about to setup SMMU CB%u "
			    "l1_pa=%llx slot=%u\n", cb,
			    (unsigned long long)l1_pa, free_slot);
			audio_wait(10);
			/* GR1: CBAR = S1_TRANS_S2_BYPASS | WB | NSH, CBA2R = 64-bit */
			audio_wr(smmu, 0x1000u + (cb << 2), 0x0001f300u);
			audio_wr(smmu, 0x1800u + (cb << 2), 0x00000001u);
			/* CB registers */
			audio_wr(smmu, cb_off + 0x00u, 0x00000000u); /* SCTLR off */
			audio_wr(smmu, cb_off + 0x10u, 0x00000001u); /* TTBCR2 36b PA */
			audio_wr(smmu, cb_off + 0x20u, (uint32_t)l1_pa);
			audio_wr(smmu, cb_off + 0x24u, (uint32_t)(l1_pa >> 32));
			audio_wr(smmu, cb_off + 0x30u, 0x00802020u); /* EPD1, OSH, T0SZ=32 */
			audio_wr(smmu, cb_off + 0x38u, 0x00000044u); /* MAIR0: Attr0=NC */
			audio_wr(smmu, cb_off + 0x3cu, 0x00000000u); /* MAIR1 */
			audio_wr(smmu, cb_off + 0x58u, 0xffffffffu); /* clear FSR */
			audio_wr(smmu, cb_off + 0x610u, 0x00000000u); /* TLBIASID */
			audio_wr(smmu, cb_off + 0x7f0u, 0x00000000u); /* TLBSYNC */
			audio_wait(2);
			audio_wr(smmu, cb_off + 0x00u, 0x00000001u); /* SCTLR M=1 */
			/* GR0: TRANSLATE (TYPE=0) -> cb, match SID 1 */
			audio_wr(smmu, SMMU_S2CR(free_slot), cb & 0xffu);
			audio_wr(smmu, SMMU_SMR(free_slot), SMMU_SMR_VALID | 1u);
			audio_wait(2);
			smmu_saved_slot = free_slot;
			smmu_saved_smr = audio_rd(smmu, SMMU_SMR(free_slot));
			smmu_saved_s2cr = audio_rd(smmu, SMMU_S2CR(free_slot));
			smmu_saved_gfsr = audio_rd(smmu, cb_off + 0x58u); /* CB_FSR */
			smmu_saved_gfar = audio_rd(smmu, cb_off + 0x00u); /* CB_SCTLR */
			smmu_saved_valid = 1;
			printf("SWEET AUDIO: SMMU CB%u ready SMR[%u]=%08x "
			    "S2CR=%08x SCTLR=%08x FSR=%08x\n", cb, free_slot,
			    smmu_saved_smr, smmu_saved_s2cr,
			    smmu_saved_gfar, smmu_saved_gfsr);
		} else {
			printf("SWEET AUDIO: SMMU no free CB or L1 alloc fail "
			    "(cb=%u)\n", cb);
		}
	}
}

static void
audio_lpass_blocks(void)
{
	if (!lpass_on) {
		printf("SWEET AUDIO: LPASS off; skipping codec/pinctrl/MCLK/"
		    "AVTIMER reads\n");
		return;
	}
	audio_announce("read the LPASS digital codec and SoundWire block");
	printf("SWEET AUDIO: codec %08x %08x %08x %08x swr %08x %08x %08x %08x\n",
	    audio_rd(codec, 0x000), audio_rd(codec, 0x004),
	    audio_rd(codec, 0x008), audio_rd(codec, 0x00c),
	    audio_rd(codec, 0x1000), audio_rd(codec, 0x1004),
	    audio_rd(codec, 0x1008), audio_rd(codec, 0x100c));
	audio_announce("read the LPASS LPI pinctrl, MCLK and AVTIMER registers");
	printf("SWEET AUDIO: lpi pinctrl %08x %08x %08x %08x\n",
	    audio_rd(pinctrl, 0x000), audio_rd(pinctrl, 0x004),
	    audio_rd(pinctrl, 0x008), audio_rd(pinctrl, 0x00c));
	printf("SWEET AUDIO: LPI early 18=%08x/%08x 20=%08x/%08x "
	    "21=%08x/%08x\n", audio_rd(pinctrl, 0x8000),
	    audio_rd(pinctrl, 0x8004), audio_rd(pinctrl, 0x8020),
	    audio_rd(pinctrl, 0x8024), audio_rd(pinctrl, 0x8030),
	    audio_rd(pinctrl, 0x8034));
	printf("SWEET AUDIO: mclk_reg %08x, avtimer %08x %08x\n",
	    audio_rd(mclk, 0x018), audio_rd(avtimer, 0x00c),
	    audio_rd(avtimer, 0x010));
}

static void
audio_smp2p_item(const uint8_t *data, uint32_t len)
{
	const struct smp2p_hdr *h = (const struct smp2p_hdr *)data;
	uint32_t fv, rl, vt, version, features, local, remote, total, valid;

	if (len < sizeof(*h)) {
		return;
	}
	fv = h->feature_version;
	rl = h->rem_loc_proc_id;
	vt = h->valid_total_ent;
	version = fv & 0xffu;
	features = fv >> 8;
	local = rl & 0xffffu;
	remote = rl >> 16;
	total = vt & 0xffffu;
	valid = vt >> 16;
	printf("SWEET AUDIO: smp2p v%u features %06x local %u remote %u total "
	    "%u valid %u flags %08x\n", version, features, local, remote,
	    total, valid, h->flags);
	for (uint32_t i = 0; i < valid && i < SMP2P_MAX_ENTRY &&
	    sizeof(*h) + (i + 1) * sizeof(struct smp2p_entry) <= len; i++) {
		const struct smp2p_entry *e =
		    (const struct smp2p_entry *)(data + sizeof(*h) +
		    i * sizeof(*e));
		char name[sizeof(e->name) + 1];

		memcpy(name, e->name, sizeof(e->name));
		name[sizeof(e->name)] = '\0';
		printf("SWEET AUDIO:   entry %u '%s' = %08x\n", i, name,
		    e->value);
	}
}

static void
audio_smem_part(const char *tag, const struct smem_toc_entry *te)
{
	vm_offset_t base = smem + te->offset;
	const struct smem_part *p = (const struct smem_part *)base;
	uint32_t used = 0, items = 0;

	if (te->size < sizeof(*p) || memcmp(p->magic, "$PRT", 4) != 0) {
		printf("SWEET AUDIO: %s %u/%u @%05x size %05x: no $PRT header\n",
		    tag, (unsigned)te->host0, (unsigned)te->host1, te->offset,
		    te->size);
		return;
	}
	printf("SWEET AUDIO: %s %u/%u @%05x size %05x used %05x cached %05x\n",
	    tag, (unsigned)p->host0, (unsigned)p->host1, te->offset, p->size,
	    p->free_uncached, p->free_cached);
	if (p->free_uncached > p->size || p->free_uncached < sizeof(*p)) {
		printf("SWEET AUDIO: %s: bad free pointer %05x\n", tag,
		    p->free_uncached);
		return;
	}
	while (used + sizeof(struct smem_item) <= p->free_uncached) {
		const struct smem_item *h = (const struct smem_item *)
		    (base + sizeof(*p) + used);
		const uint8_t *data;
		uint32_t payload, step, magic;

		if (h->canary != SMEM_ITEM_CANARY) {
			printf("SWEET AUDIO: %s: bad canary %04x at %05x\n", tag,
			    (unsigned)h->canary, used);
			return;
		}
		if (h->pad_data > h->size || h->size == 0) {
			printf("SWEET AUDIO: %s: bad item %u size %u pad %u\n",
			    tag, (unsigned)h->item, h->size,
			    (unsigned)h->pad_data);
			return;
		}
		payload = h->size - h->pad_data;
		step = sizeof(*h) + h->pad_hdr + h->size;
		data = (const uint8_t *)h + sizeof(*h) + h->pad_hdr;
		{
			const char *what = NULL;

			switch (h->item) {
			case SMEM_ITEM_SMP2P_OUT:
				what = " smp2p apps->adsp";
				break;
			case SMEM_ITEM_SMP2P_IN:
				what = " smp2p adsp->apps";
				break;
			case SMEM_ITEM_GLINK_DESC:
				what = " glink descriptor";
				break;
			case SMEM_ITEM_GLINK_FIFO0:
				what = " glink fifo0";
				break;
			case SMEM_ITEM_GLINK_FIFO1:
				what = " glink fifo1";
				break;
			}
			printf("SWEET AUDIO: %s item %u%s size %u payload %u\n",
			    tag, (unsigned)h->item, what != NULL ? what : "",
			    h->size, payload);
		}
		memcpy(&magic, data, sizeof(magic));
		if (payload >= sizeof(struct smp2p_hdr) &&
		    magic == SMP2P_MAGIC) {
			audio_smp2p_item(data, payload);
		}
		items++;
		used += step;
		if (items >= 32) {
			printf("SWEET AUDIO: %s: stopped after 32 items\n", tag);
			return;
		}
	}
}

static void
audio_smem(void)
{
	const struct smem_toc *toc = (const struct smem_toc *)
	    (smem + SMEM_TOC_OFF);
	const struct smem_toc_entry *te = (const struct smem_toc_entry *)
	    (toc + 1);
	uint32_t found = 0;

	audio_announce("read the SMEM header and partition table (read only)");
	printf("SWEET AUDIO: smem header %08x %08x %08x %08x\n",
	    audio_rd(smem, 0x00), audio_rd(smem, 0x04), audio_rd(smem, 0x08),
	    audio_rd(smem, 0x0c));
	if (memcmp(toc->magic, "$TOC", 4) != 0 || toc->num_entries >
	    SMEM_TOC_ENTRIES) {
		printf("SWEET AUDIO: no SMEM $TOC at %08x (magic %c%c%c%c, "
		    "entries %u)\n", SMEM_PA + SMEM_TOC_OFF, toc->magic[0],
		    toc->magic[1], toc->magic[2], toc->magic[3],
		    toc->num_entries);
		return;
	}
	printf("SWEET AUDIO: smem TOC v%u, %u entries\n", toc->version,
	    toc->num_entries);
	for (uint32_t i = 0; i < toc->num_entries; i++) {
		const struct smem_toc_entry *e = &te[i];

		if (e->offset == 0 || e->size == 0 || e->offset >= SMEM_SIZE) {
			continue;
		}
		found++;
		if (e->host0 == SMEM_APPS_HOST && e->host1 == SMEM_ADSP_PID) {
			audio_smem_part("apps<->adsp", e);
		} else {
			printf("SWEET AUDIO: smem part %u/%u @%05x size %05x\n",
			    (unsigned)e->host0, (unsigned)e->host1, e->offset,
			    e->size);
		}
	}
	printf("SWEET AUDIO: smem TOC holds %u partitions\n", found);
}

static void
audio_apcs(void)
{
	audio_announce("read the APCS IPC register for the ADSP bits");
	printf("SWEET AUDIO: apcs ipc %08x (glink bit9 %u, smp2p bit10 %u)\n",
	    audio_rd(apcs, 0x008), (audio_rd(apcs, 0x008) >> 9) & 1u,
	    (audio_rd(apcs, 0x008) >> 10) & 1u);
}

static void
audio_rpm_probe(void)
{
	vm_offset_t rpm;

	if (audio_step < 1) {
		return;
	}
	audio_announce("read the RPM GLINK TOC at the end of the message RAM (read only)");
	rpm = ml_io_map(RPM_MSG_RAM_PA, RPM_MSG_RAM_SIZE);
	if (rpm == 0) {
		printf("SWEET AUDIO: RPM message RAM map failed\n");
		return;
	}
	{
		uint32_t toc = RPM_MSG_RAM_SIZE - 256u;
		uint32_t magic = audio_rd(rpm, toc);
		uint32_t count = audio_rd(rpm, toc + 4);

		printf("SWEET AUDIO: RPM TOC magic %08x count %u\n", magic, count);
		if (magic != 0x67727430u || count > 20) {
			printf("SWEET AUDIO: RPM TOC invalid\n");
			return;
		}
		for (uint32_t i = 0; i < count; i++) {
			uint32_t e = toc + 8 + i * 12;
			uint32_t id = audio_rd(rpm, e);
			uint32_t off = audio_rd(rpm, e + 4);
			uint32_t size = audio_rd(rpm, e + 8);

			printf("SWEET AUDIO: RPM TOC entry %u id %08x off %x size %x",
			    i, id, off, size);
			if ((id == 0x61703272u || id == 0x72326170u) &&
			    off + 8 <= RPM_MSG_RAM_SIZE) {
				printf(" tail %08x head %08x",
				    audio_rd(rpm, off), audio_rd(rpm, off + 4));
			}
			printf("\n");
		}
	}
	printf("SWEET AUDIO: RPM TOC done\n");
}

/*
 * Read-only scan of the SMEM APPS<->RPM partition (0/1) at offset 0x11b000,
 * looking for the SMD channel headers ($CH/$FIFO) and the rpm_requests name.
 */
static void
audio_rpm_smem_probe(void)
{
	vm_offset_t s;
	uint32_t off, w, i, j;
	uint32_t hits = 0;

	if (audio_step < 1) {
		return;
	}
	s = ml_io_map_unmappable(SMEM_PA, SMEM_SIZE, VM_WIMG_IO);
	if (s == 0) {
		printf("SWEET AUDIO: RPM SMEM map failed\n");
		return;
	}
	audio_announce("scan the SMEM APPS<->RPM partition 0/1 for SMD channels (read only)");
	printf("SWEET AUDIO: RPM SMEM first words");
	for (i = 0; i < 8; i++) {
		printf(" %08x", audio_rd(s, 0x11b000 + i * 4));
	}
	printf("\n");
	for (off = 0; off < 0x94000; off += 4) {
		w = audio_rd(s, 0x11b000 + off);
		if ((w & 0x00ffffffu) == 0x00484324u || w == 0x46494624u ||
		    w == 0x30747267u || (w & 0x00ffffffu) == 0x006d7072u ||
		    w == 0x5f6d7072u) {
			printf("SWEET AUDIO: RPM SMEM hit %05x:", off);
			for (j = 0; j < 8; j++) {
				printf(" %08x", audio_rd(s, 0x11b000 + off + j * 4));
			}
			printf("\n");
			if (++hits >= 24) {
				printf("SWEET AUDIO: RPM SMEM more hits skipped\n");
				break;
			}
		}
	}
	printf("SWEET AUDIO: RPM SMEM scan done (%u hits)\n", hits);
}

/* --- RPM GLINK (ap2r/r2ap) + PM660 S4 vote ----------------------------- */
#define RPM_RI_MAX 8u

struct rpm_s4_state {
	vm_offset_t va;
	vm_offset_t apcs_posted;
	uint32_t tx_off, tx_len, rx_off, rx_len;
	uint32_t tx_head, rx_tail;
	uint32_t ri_id[RPM_RI_MAX], ri_size[RPM_RI_MAX], ri_used[RPM_RI_MAX];
	uint32_t ri_count;
	uint32_t ver_ack, open_ack, rcid;
	uint32_t msg_id;
	uint32_t ack_seen, ack_id, err_seen;
	uint32_t tx_msgs, rx_msgs;
};

static void
rpm_fifo_put(struct rpm_s4_state *s, const uint8_t *p, uint32_t n)
{
	while (n--) {
		audio_wr8(s->va, s->tx_off + 8 + s->tx_head, *p++);
		if (++s->tx_head >= s->tx_len) {
			s->tx_head = 0;
		}
	}
}

static int
rpm_tx_frame(struct rpm_s4_state *s, const void *hdr, uint32_t hlen,
    const void *data, uint32_t dlen)
{
	uint32_t need = (hlen + dlen + 7u) & ~7u;
	uint32_t head = 0, tail = 0, avail = 0;
	int n;

	for (n = 0; n < 500; n++) {
		head = audio_rd(s->va, s->tx_off + 4);
		tail = audio_rd(s->va, s->tx_off);
		avail = tail <= head ? s->tx_len - head + tail : tail - head;
		if (avail >= need + 8u) {
			break;
		}
		audio_wait(1);
	}
	if (n == 500) {
		printf("SWEET AUDIO: RPM TX full (head %x tail %x)\n", head,
		    tail);
		return 0;
	}
	{
		uint8_t frame[512];

		if (hlen + dlen > sizeof(frame)) {
			printf("SWEET AUDIO: RPM tx frame too large %u+%u\n",
			    hlen, dlen);
			return 0;
		}
		memcpy(frame, hdr, hlen);
		if (dlen != 0) {
			memcpy(frame + hlen, data, dlen);
		}
		if (need > hlen + dlen) {
			memset(frame + hlen + dlen, 0, need - (hlen + dlen));
		}
		printf("SWEET AUDIO: RPM tx put32 %u+%u at head %x (tail %x avail %x)\n",
		    hlen, dlen, head, tail, avail);
		for (uint32_t i = 0; i < need; i += 4) {
			uint32_t w;

			memcpy(&w, frame + i, 4);
			audio_wr(s->va, s->tx_off + 8 + s->tx_head, w);
			s->tx_head += 4;
			if (s->tx_head >= s->tx_len) {
				s->tx_head = 0;
			}
		}
		printf("SWEET AUDIO: RPM tx data32 written, head %x\n",
		    s->tx_head);
	}
	__asm__ volatile("dsb sy" ::: "memory");
	printf("SWEET AUDIO: RPM tx head write %x\n", s->tx_head);
	audio_wr(s->va, s->tx_off + 4, s->tx_head);
	printf("SWEET AUDIO: RPM tx head written, kick posted\n");
	if (s->apcs_posted != 0) {
		__asm__ volatile("dmb ishst" ::: "memory");
		*(volatile uint32_t *)(s->apcs_posted + 0x008) =
		    1u << RPM_IRQ_BIT;
		printf("SWEET AUDIO: RPM tx kicked posted\n");
	} else {
		printf("SWEET AUDIO: RPM tx no posted APCS, kick skipped\n");
	}
	s->tx_msgs++;
	return 1;
}

static uint32_t
rpm_rx_avail(struct rpm_s4_state *s)
{
	uint32_t head = audio_rd(s->va, s->rx_off + 4);
	uint32_t tail = s->rx_tail;

	return head >= tail ? head - tail : s->rx_len - tail + head;
}

static void
rpm_rx_peek(struct rpm_s4_state *s, uint32_t off, void *dst, uint32_t n)
{
	uint8_t *d = dst;
	uint32_t p = s->rx_tail + off;
	uint32_t i = 0;

	if (p >= s->rx_len) {
		p -= s->rx_len;
	}
	/* The RPM message RAM only services 32-bit accesses; read words. */
	while (i < n) {
		uint32_t w = audio_rd(s->va, s->rx_off + 8 + p);
		uint32_t take = (n - i) < 4u ? (n - i) : 4u;

		memcpy(d + i, &w, take);
		i += take;
		p += 4;
		if (p >= s->rx_len) {
			p = 0;
		}
	}
}

static void
rpm_rx_advance(struct rpm_s4_state *s, uint32_t n)
{
	s->rx_tail += n;
	while (s->rx_tail >= s->rx_len) {
		s->rx_tail -= s->rx_len;
	}
	__asm__ volatile("dsb sy" ::: "memory");
	audio_wr(s->va, s->rx_off, s->rx_tail);
}

static void
rpm_parse_rsp(struct rpm_s4_state *s, const uint8_t *buf, uint32_t len)
{
	uint32_t p = 8;

	if (len < 8 || audio_le32(buf) != RPM_SVC_REQUEST) {
		printf("SWEET AUDIO: RPM rsp bad hdr len %u\n", len);
		return;
	}
	while (p + 8 <= len) {
		uint32_t type = audio_le32(buf + p);
		uint32_t mlen = audio_le32(buf + p + 4);

		if (type == RPM_MSG_ID_TYPE) {
			s->ack_id = (mlen >= 4) ? audio_le32(buf + p + 8) : 0;
			s->ack_seen++;
			printf("SWEET AUDIO: RPM ACK msg %u\n", s->ack_id);
		} else if (type == RPM_MSG_ERR_TYPE) {
			char msg[32];
			uint32_t n = mlen;

			if (n > sizeof(msg) - 1) {
				n = sizeof(msg) - 1;
			}
			for (uint32_t i = 0; i < n; i++) {
				msg[i] = (char)buf[p + 8 + i];
			}
			msg[n] = '\0';
			s->err_seen++;
			printf("SWEET AUDIO: RPM ERR '%s'\n", msg);
		}
		if (mlen == 0) {
			break;
		}
		p += (8u + mlen + 3u) & ~3u;
	}
}

static void
rpm_rx_poll(struct rpm_s4_state *s)
{
	while (rpm_rx_avail(s) >= 8) {
		struct glink_msg m;
		uint32_t avail = rpm_rx_avail(s);

		rpm_rx_peek(s, 0, &m, sizeof(m));
		switch (m.cmd) {
		case GCMD_VERSION: {
			struct glink_msg a = { GCMD_VERSION_ACK, 1,
			    GLINK_FEATURES };

			(void)rpm_tx_frame(s, &a, sizeof(a), NULL, 0);
			rpm_rx_advance(s, 8);
			break;
		}
		case GCMD_VERSION_ACK:
			printf("SWEET AUDIO: RPM glink VERSION_ACK %u features %x\n",
			    m.p1, m.p2);
			s->ver_ack = 1;
			rpm_rx_advance(s, 8);
			break;
		case GCMD_OPEN_ACK:
			printf("SWEET AUDIO: RPM glink OPEN_ACK rcid %u\n", m.p1);
			s->open_ack = 1;
			s->rcid = m.p1;
			rpm_rx_advance(s, 8);
			break;
		case GCMD_OPEN: {
			struct glink_msg a = { GCMD_OPEN_ACK, m.p1, 0 };

			(void)rpm_tx_frame(s, &a, sizeof(a), NULL, 0);
			rpm_rx_advance(s, 8);
			break;
		}
		case GCMD_INTENT: {
			uint32_t len = (8u + 8u * m.p2 + 7u) & ~7u;

			if (avail < len) {
				return;
			}
			for (uint32_t i = 0; i < m.p2 &&
			    s->ri_count < RPM_RI_MAX; i++) {
				uint32_t pair[2];

				rpm_rx_peek(s, 8 + 8 * i, pair,
				    sizeof(pair));
				s->ri_size[s->ri_count] = pair[0];
				s->ri_id[s->ri_count] = pair[1];
				s->ri_used[s->ri_count] = 0;
				s->ri_count++;
			}
			rpm_rx_advance(s, len);
			break;
		}
		case GCMD_RX_DONE:
		case GCMD_RX_DONE_W_REUSE:
			for (uint32_t i = 0; i < s->ri_count; i++) {
				if (s->ri_id[i] == m.p2) {
					s->ri_used[i] = 0;
				}
			}
			rpm_rx_advance(s, 8);
			break;
		case GCMD_TX_DATA:
		case GCMD_TX_DATA_CONT: {
			struct glink_data_hdr h;
			uint8_t buf[256];

			if (avail < sizeof(h)) {
				return;
			}
			rpm_rx_peek(s, 0, &h, sizeof(h));
			if (avail < sizeof(h) + h.chunk) {
				return;
			}
			uint32_t n = h.chunk;

			if (n > sizeof(buf)) {
				n = sizeof(buf);
			}
			rpm_rx_peek(s, sizeof(h), buf, n);
			s->rx_msgs++;
			rpm_parse_rsp(s, buf, n);
			{
				struct glink_msg a = { GCMD_RX_DONE,
				    (uint16_t)RPM_LCID, m.p2 };

				(void)rpm_tx_frame(s, &a, sizeof(a), NULL, 0);
			}
			rpm_rx_advance(s, (sizeof(h) + h.chunk + 7u) & ~7u);
			break;
		}
		case GCMD_CLOSE:
		case GCMD_CLOSE_ACK:
		case GCMD_SIGNALS:
		case GCMD_READ_NOTIF:
		default:
			rpm_rx_advance(s, 8);
			break;
		}
	}
}

static int
rpm_glink_open(struct rpm_s4_state *s)
{
	uint32_t toc = RPM_MSG_RAM_SIZE - 256u;
	uint32_t magic, count, tx_off = 0, tx_len = 0, rx_off = 0, rx_len = 0;
	uint32_t t;
	struct glink_msg m;

	memset(s, 0, sizeof(*s));
	printf("SWEET AUDIO: RPM map start\n");
	s->va = ml_io_map(RPM_MSG_RAM_PA, RPM_MSG_RAM_SIZE);
	printf("SWEET AUDIO: RPM map done %lx\n", (unsigned long)s->va);
	if (s->va == 0) {
		printf("SWEET AUDIO: RPM GLINK map failed\n");
		return 0;
	}
	s->apcs_posted = ml_io_map_unmappable(APCS_IPC_PA, APCS_IPC_SIZE,
	    VM_WIMG_POSTED);
	printf("SWEET AUDIO: RPM APCS posted map %lx\n",
	    (unsigned long)s->apcs_posted);
	printf("SWEET AUDIO: RPM TOC read start\n");
	magic = audio_rd(s->va, toc);
	count = audio_rd(s->va, toc + 4);
	printf("SWEET AUDIO: RPM TOC read done %08x/%u\n", magic, count);
	if (magic != RPM_TOC_MAGIC || count > 20) {
		printf("SWEET AUDIO: RPM GLINK TOC invalid %08x/%u\n", magic,
		    count);
		return 0;
	}
	for (uint32_t i = 0; i < count; i++) {
		uint32_t e = toc + 8 + i * 12;
		uint32_t id = audio_rd(s->va, e);
		uint32_t off = audio_rd(s->va, e + 4);
		uint32_t size = audio_rd(s->va, e + 8);

		if (id == RPM_TX_FIFO_ID) {
			tx_off = off;
			tx_len = size;
		}
		if (id == RPM_RX_FIFO_ID) {
			rx_off = off;
			rx_len = size;
		}
	}
	if (tx_len == 0 || rx_len == 0) {
		printf("SWEET AUDIO: RPM GLINK TOC has no ap2r/r2ap\n");
		return 0;
	}
	s->tx_off = tx_off;
	s->tx_len = tx_len;
	s->rx_off = rx_off;
	s->rx_len = rx_len;
	s->tx_head = 0;
	s->rx_tail = 0;
	printf("SWEET AUDIO: RPM GLINK fifos tx %x/%x rx %x/%x tx_wi %08x rx_ri %08x\n",
	    tx_off, tx_len, rx_off, rx_len, audio_rd(s->va, tx_off + 4),
	    audio_rd(s->va, rx_off));
	/* FIFOs are already zero (the TOC probe showed head/tail 0); skip the
	 * redundant zero writes and go straight to the VERSION frame. */

	memset(&m, 0, sizeof(m));
	m.cmd = GCMD_VERSION;
	m.p1 = 1;
	m.p2 = GLINK_FEATURES;
	(void)rpm_tx_frame(s, &m, sizeof(m), NULL, 0);
	for (t = 0; t < 2000 && !s->ver_ack; t += 10) {
		rpm_rx_poll(s);
		audio_wait(10);
	}
	printf("SWEET AUDIO: RPM GLINK VERSION %s after %u ms\n",
	    s->ver_ack ? "acked" : "NOT acked", t);
	if (!s->ver_ack) {
		return 0;
	}

	{
		struct {
			struct glink_msg m;
			char name[16];
		} __attribute__((packed)) o;

		memset(&o, 0, sizeof(o));
		o.m.cmd = GCMD_OPEN;
		o.m.p1 = RPM_LCID;
		o.m.p2 = sizeof("rpm_requests");
		memcpy(o.name, "rpm_requests", sizeof("rpm_requests"));
		(void)rpm_tx_frame(s, &o, sizeof(o.m) + sizeof("rpm_requests"),
		    NULL, 0);
	}
	for (t = 0; t < 2000 && !s->open_ack; t += 10) {
		rpm_rx_poll(s);
		audio_wait(10);
	}
	printf("SWEET AUDIO: RPM GLINK OPEN rpm_requests %s after %u ms (rcid %u)\n",
	    s->open_ack ? "acked" : "NOT acked", t, s->rcid);
	if (!s->open_ack) {
		return 0;
	}

	/* The stock glink_rpm_native transport sets einfo->intentless = true:
	 * no INTENT exchange and no RX_INTENT_REQ; TX_DATA uses p2 = 0. */
	printf("SWEET AUDIO: RPM GLINK is intentless (stock intentless=true); skipping intents\n");
	return 1;
}

static int
rpm_reg_write(struct rpm_s4_state *s, uint32_t key, uint32_t value)
{
	uint8_t frame[64];
	struct glink_data_hdr *h = (struct glink_data_hdr *)frame;
	uint32_t *w = (uint32_t *)(frame + sizeof(*h));
	uint32_t id = ++s->msg_id;
	uint32_t prev_ack = s->ack_seen, prev_err = s->err_seen;
	uint32_t t;

	memset(frame, 0, sizeof(frame));
	h->m.cmd = GCMD_TX_DATA;
	h->m.p1 = RPM_LCID;
	h->m.p2 = 0;      /* intentless RPM GLINK: no remote RX intent */
	h->chunk = 40;
	h->left = 0;
	w[0] = RPM_SVC_REQUEST;     /* qcom_rpm_header.service_type */
	w[1] = 32;                  /* qcom_rpm_header.length */
	w[2] = id;                  /* qcom_rpm_request.msg_id */
	w[3] = 0;                   /* flags: ACTIVE */
	w[4] = RPM_TYPE_SMPA;       /* type "smpa" */
	w[5] = 4;                   /* id 4 = S4 */
	w[6] = 12;                  /* data_len */
	w[7] = key;
	w[8] = 4;
	w[9] = value;
	(void)rpm_tx_frame(s, frame, sizeof(*h) + 40, NULL, 0);
	printf("SWEET AUDIO: RPM -> S4 key %08x val %u msg %u (intentless)\n",
	    key, value, id);
	for (t = 0; t < 1500; t += 10) {
		rpm_rx_poll(s);
		if (s->ack_seen > prev_ack || s->err_seen > prev_err) {
			break;
		}
		audio_wait(10);
	}
	printf("SWEET AUDIO: RPM S4 key %08x %s after %u ms\n", key,
	    (s->ack_seen > prev_ack) ? "ACK" :
	    (s->err_seen > prev_err) ? "ERR" : "no ack", t);
	return s->ack_seen > prev_ack;
}

static void
audio_rpm_s4(void)
{
	struct rpm_s4_state st;

	if (audio_step < 1) {
		return;
	}
	audio_announce("RPM GLINK handshake and PM660 S4 vote (single request, paced)");
	if (!rpm_glink_open(&st)) {
		printf("SWEET AUDIO: RPM GLINK open failed\n");
		return;
	}
	printf("SWEET AUDIO: RPM GLINK intentless open OK; pausing 1 s before swen\n");
	audio_wait(1000);
	(void)rpm_reg_write(&st, RPM_KEY_SWEN, 1);
	printf("SWEET AUDIO: RPM S4 swen-only step done (acks %u errs %u tx %u rx %u)\n",
	    st.ack_seen, st.err_seen, st.tx_msgs, st.rx_msgs);
}

/*
 * Read-only SPMI probe of the PM660 S4 SMPS (mainline qcom_spmi-regulator:
 * PM660 SID 0, S4 base 0x1d00; common regs type 0x04, subtype 0x05,
 * voltage range 0x40, voltage set 0x41, mode 0x45, enable 0x46).
 */
static void
audio_pm660_s4_probe(void)
{
	static const uint16_t regs[] = {
		0x01, 0x04, 0x05, 0x40, 0x41, 0x45, 0x46, 0x48, 0x4c, 0x61,
	};

	if (audio_step < 1) {
		return;
	}
	audio_announce("read PM660 S4 SMPS registers over SPMI (SID 0/1, base 0x1d00)");
	for (uint32_t sid = 0; sid <= 1; sid++) {
		for (uint32_t i = 0; i < sizeof(regs) / sizeof(regs[0]); i++) {
			uint8_t v = 0;
			int err = sweet_spmi_lavender_read(sid,
			    0x1d00u + regs[i], &v);

			printf("SWEET AUDIO: PM660 S4 sid %u reg 1d%02x = %02x (%d)\n",
			    sid, regs[i], v, err);
			audio_wait(10);
		}
	}
}

/*
 * 0587: with lavlow=1 (1230: iOS frozen) turn the backlight off, and start the audio only after the battery has held
 * lavlowmv (3800 mV) for a minute. This phone's battery is worn: shim 0586 reset twice, at 55 and 64 s, before the
 * microphone test. Frozen, it charges from the PC. After 40 minutes it goes on anyway.
 */
static void
audio_low_power(void)
{
	extern int sweet_wled_set_level(uint32_t level);
	uint32_t low = 0, want = 3800, t, held = 0;

	(void)PE_parse_boot_argn("lavlow", &low, sizeof(low));
	if (low == 0) {
		return;
	}
	(void)PE_parse_boot_argn("lavlowmv", &want, sizeof(want));
	printf("SWEET LOW: backlight off, rc %d; audio waits for %u mV\n", sweet_wled_set_level(0), want);
	for (t = 0; t < 2400 && held < 60; t += 10) {
		uint8_t v[2] = { 0, 0 }, i[2] = { 0, 0 }, soc = 0;
		uint32_t mv = 0;

		if (sweet_spmi_lavender_read(0, 0x41a0, &v[0]) == 0 && sweet_spmi_lavender_read(0, 0x41a1, &v[1]) == 0) {
			mv = (uint32_t)(((uint64_t)(v[0] | (v[1] << 8)) * 122070u) / 1000000u);
		}
		(void)sweet_spmi_lavender_read(0, 0x41a2, &i[0]);
		(void)sweet_spmi_lavender_read(0, 0x41a3, &i[1]);
		(void)sweet_spmi_lavender_read(0, 0x4009, &soc);
		held = mv >= want ? held + 10 : 0;
		if (t % 30 == 0) {
			/* the gauge counts discharge as positive; here + is charging */
			printf("SWEET LOW: battery %u mV %d mA soc %u/255, held %u of 60 s\n", mv,
			    -(int)(int16_t)(i[0] | (i[1] << 8)) * 488 / 1000, soc, held);
		}
		audio_wait(10000);
	}
	printf("SWEET LOW: audio starts after %u s, the battery %s\n", t, held >= 60 ? "holds" : "did NOT hold");
}

static void
lavender_audio_thread(__unused void *arg, __unused wait_result_t wr)
{
	uint32_t delay_s = 25;

	(void)PE_parse_boot_argn("lavauddelay", &delay_s, sizeof(delay_s));
	if (delay_s > 300) {
		delay_s = 300;
	}
	printf("SWEET AUDIO: A0/A1 probe (lavaud=%u) in %u s\n", audio_step,
	    delay_s);
	audio_wait(delay_s * 1000);
	audio_low_power();

	gcc = ml_io_map(GCC_PA, GCC_SIZE);
	if (gcc == 0) {
		printf("SWEET AUDIO: GCC map failed\n");
		return;
	}
	audio_gcc();
	/*
	 * 0584: the RPM and PM660 S4 probes are not called any more. They were
	 * diagnostics of the internal codec path; the RPM message RAM belongs to
	 * the BIMC vote (0372) and the SPMI arbiter to the keys and the WLED.
	 * audio_rpm_s4() stays disabled: its GLINK handshake wedged the system.
	 */

	if (audio_step >= 2) {
		(void)audio_power_up();
	}

	q6ss = ml_io_map(Q6SS_PA, Q6SS_SIZE);
	if (q6ss != 0) {
		audio_q6ss();
	} else if (lpass_on) {
		printf("SWEET AUDIO: Q6SS map failed\n");
	}

	smmu = ml_io_map_unmappable(LPASS_SMMU_PA, LPASS_SMMU_SIZE,
	    VM_WIMG_IO);
	if (smmu != 0) {
		audio_lpass_smmu();
	} else {
		printf("SWEET AUDIO: LPASS SMMU map failed\n");
	}

	codec = ml_io_map(LPASS_CODEC_PA, LPASS_CODEC_SIZE);
	pinctrl = ml_io_map(LPASS_PINCTRL_PA, LPASS_PINCTRL_SIZE);
	printf("SWEET AUDIO: about to map TLMM i2c/mi2s/spk windows\n");
	tlmm_i2c = ml_io_map(TLMM_I2C_PA, TLMM_I2C_SIZE);
	tlmm_mi2s = ml_io_map(TLMM_MI2S_PA, TLMM_MI2S_SIZE);
	tlmm_spk = ml_io_map(TLMM_SPK_PA, TLMM_SPK_SIZE);
	printf("SWEET AUDIO: TLMM maps i2c=%d mi2s=%d spk=%d\n",
	    tlmm_i2c != 0, tlmm_mi2s != 0, tlmm_spk != 0);
	mclk = ml_io_map(LPASS_MCLK_PA, LPASS_MCLK_SIZE);
	avtimer = ml_io_map(LPASS_AVTIMER_PA, LPASS_AVTIMER_SIZE);
	if (codec != 0 && pinctrl != 0 && mclk != 0 && avtimer != 0) {
		audio_lpass_blocks();
	} else {
		printf("SWEET AUDIO: LPASS block map failed (codec %d pinctrl %d "
		    "mclk %d avtimer %d)\n", codec != 0, pinctrl != 0, mclk != 0,
		    avtimer != 0);
	}

	smem = ml_io_map_unmappable(SMEM_PA, SMEM_SIZE, VM_WIMG_IO);
	if (smem != 0) {
		audio_smem();
	} else {
		printf("SWEET AUDIO: SMEM map failed\n");
	}

	apcs = ml_io_map(APCS_IPC_PA, APCS_IPC_SIZE);
	if (apcs != 0) {
		audio_apcs();
	} else {
		printf("SWEET AUDIO: APCS map failed\n");
	}

	if (audio_step >= 3) {
		audio_firmware();
	}
	if (audio_step >= 4) {
		audio_pas_load();
	}
	if (audio_step >= 5) {
		audio_adsp_inventory();
	}
	if (audio_step >= 6) {
		audio_smp2p_out_init();
	}
	if (audio_step == 6) {
		audio_smp2p_wait_ready();
	}
	if (audio_step >= 7) {
		/* The ADSP only fills 443 after the 429 kick; give it a moment
		 * and go straight to GLINK (the wait loop is diagnostic only). */
		audio_wait(3000);
		audio_glink_apr();
	}
	/* 0583: PM660L/LPI internal-codec path removed (lavender uses external
	 * MAX98937 on I2C6 0x3a + Primary MI2S RX 0x1000). */
	if (audio_step >= 10) {
		audio_smartpa_probe();
		audio_pri_mi2s_pins();
		audio_afe_port();
	}
	if (audio_step >= 11) {
		audio_adm_open();
	}
	if (audio_step >= 12) {
		audio_asm_route();
	}
	if (audio_step >= 13) {
		audio_max98927_enable();
		audio_asm_tone();
		lavender_audio_dev_register();
		audio_max98937_dump("post-tone");
	}
	if (audio_mic != 0 && audio_dev_ready) {
		audio_mic_setup();
	}

	printf("SWEET AUDIO: probe done (lavaud=%u)\n", audio_step);
}

int
lavender_audio_probe(void)
{
	static int started;
	uint32_t step = 0, force = 0, copy = 1, probe = 0, chime = 0;
	thread_t thread;

	if (started ||
	    !PE_parse_boot_argn("lavaud", &step, sizeof(step)) || step == 0) {
		return 0;
	}
	started = 1;
	audio_step = step;
	(void)PE_parse_boot_argn("lavaudforce", &force, sizeof(force));
	audio_force = force != 0;
	(void)PE_parse_boot_argn("lavaudcopy", &copy, sizeof(copy));
	audio_copy = copy != 0;
	(void)PE_parse_boot_argn("lavaudprobe", &probe, sizeof(probe));
	audio_probe = probe != 0;
	(void)PE_parse_boot_argn("lavaudchime", &chime, sizeof(chime));
	audio_chime = chime != 0;
	(void)PE_parse_boot_argn("lavmic", &audio_mic, sizeof(audio_mic));
	/*
	 * 0584: below the user interface. The firmware copy keeps a core busy for
	 * ~20 s while backboardd and SpringBoard start.
	 */
	if (kernel_thread_start_priority(lavender_audio_thread, NULL,
	    AUDIO_THREAD_PRI, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
	return 0;
}

#else /* !ARM64_BOARD_CONFIG_LAVENDER */

int lavender_audio_probe(void);
int
lavender_audio_probe(void)
{
	return 0;
}

#endif
