/*
 * Shared UAPI for /dev/lvcam (Redmi Note 7 / SDM660 camera, S5K5E8).
 * Matches the ioctl ABI implemented in drivers/camera/lavender_cam.c (1074+).
 */
#ifndef LAVENDER_LVCAM_UAPI_H
#define LAVENDER_LVCAM_UAPI_H

#include <stdint.h>
#include <sys/ioccom.h>

#define LVCAM_MODE_640x480           0u /* S5K5E8 rear aux  (GRBG) */
#define LVCAM_MODE_1296x972          1u /* S5K5E8 rear aux  (GRBG) */
#define LVCAM_MODE_2592x1944         2u /* S5K5E8 rear aux  (GRBG) */
#define LVCAM_MODE_S5KGM1_1280x720   3u /* S5KGM1 rear main (GRBG) */
#define LVCAM_MODE_OV13855_2112x1568 4u /* OV13855 front    (BGGR) */

#define LVCAM_FLAG_HAS_FRAME (1u << 0)
#define LVCAM_FLAG_OVERFLOW  (1u << 2)

#define LVCAM_FMT_RAW10_GRBG 0u
#define LVCAM_FMT_RAW10_BGGR 1u

struct lvcam_info {
	uint32_t width;
	uint32_t height;
	uint32_t stride;
	uint32_t frame_bytes;
	uint32_t format;      /* LVCAM_FMT_* */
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
#define LVCAM_IOC_TORCH   _IOW('L', 4, uint32_t) /* 0=off, 1..15=on (itarget) */

/* Binary stream header sent by tools/lvcam_pull.c before the raw frame. */
#define LVCAM_WIRE_MAGIC "LVC1"

struct lvcam_wire_hdr {
	char     magic[4];    /* "LVC1" */
	uint32_t width;
	uint32_t height;
	uint32_t stride;
	uint32_t frame_bytes;
	uint32_t format;
	uint32_t seq;
};

#endif /* LAVENDER_LVCAM_UAPI_H */
