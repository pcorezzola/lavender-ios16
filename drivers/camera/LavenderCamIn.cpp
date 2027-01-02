/*
 * AppleH10CamIn for lavender: answers Apple's unmodified H10ISP capture
 * component with the Redmi Note 7 cameras behind it.
 *
 * The protocol was worked out with tools/fake-isp-probe.m (the same answers,
 * given from user space); docs/CAMERA-NATIVE.md has the table.  Frames come
 * from the RAW10 capture path of lavender_cam.c, are converted to NV12 in the
 * IOSurface the component sent with selector 6, and are announced with the
 * async completion that ends in H10ISPFrameReceiver::FrameDone.
 *
 * Started only with the lavcamin boot-arg (SweetCPU.cpp).
 */
#include <pexpert/arm64/board_config.h>

#if defined(SWEET)
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <libkern/c++/OSData.h>
#include <kern/thread.h>
#include "SweetSurface.h"

#if defined(ARM64_BOARD_CONFIG_LAVENDER)
/* 1133: PM660L flash LED in torch mode; the helper caps the current */
extern "C" int lavender_flash_set_torch(int on, uint8_t itarget);
static void *camin_torch_client;        /* the user client that lit the LED */

extern "C" int lavcam_kernel_capture(uint32_t mode, const uint8_t **raw,
    uint32_t *width, uint32_t *height, uint32_t *stride, uint32_t *bggr);
extern "C" void sweet_dcache_clean(vm_offset_t addr, unsigned length);
#endif

#define CAMIN_CHANNELS          3u      /* rear, absent tele, front */
#define CAMIN_MODES             16u
#define CAMIN_QUEUE             64u
#define CAMIN_CMD_MAX           1024u
#define CAMIN_DEVICE_INFO_SIZE  1688u
#define CAMIN_MAX_ARGS          16u

/* lavender_cam.c modes: S5KGM1 1280x720 (rear), OV13855 2112x1568 (front) */
#define CAMIN_SENSOR_REAR       3u
#define CAMIN_SENSOR_FRONT      4u

static const uint32_t camin_sensor_id[CAMIN_CHANNELS] = { 0x372, 0x354, 0x314 };
static const uint8_t camin_present[CAMIN_CHANNELS] = { 1, 0, 1 };

/*
 * Sensor modes reported to the component.  iOS keeps a format only if size and
 * maximum frame rate match AVCaptureSession.plist, so these are the iPhone's,
 * not those of the sensors behind them.
 */
static const uint16_t camin_size[2][CAMIN_MODES][2] = {
	{ {4224, 3024}, {4032, 3024}, {4224, 2376}, {2112, 1188}, {2112, 1188}, {2112, 2376},
	  {4224, 3024}, {4224, 2384}, {2112, 1512}, {1280, 720}, {1280, 720}, {1280, 720},
	  {1280, 720}, {1280, 720}, {1280, 720}, {1280, 720} },
	{ {3840, 2324}, {3098, 2324}, {3840, 2160}, {3088, 2320}, {3120, 1170}, {1280, 720},
	  {1280, 720}, {1280, 720}, {1280, 720}, {1280, 720}, {1280, 720}, {1280, 720},
	  {1280, 720}, {1280, 720}, {1280, 720}, {1280, 720} },
};
static const uint16_t camin_rate[2][CAMIN_MODES] = {
	{ 30, 30, 60, 240, 120, 240, 30, 60, 60, 30, 30, 30, 30, 30, 30, 30 },
	{ 30, 30, 30, 60, 60, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30 },
};

struct camin_buffer {
	mach_vm_address_t callback;     /* FrameDone in the client */
	mach_vm_address_t refcon;       /* its frame receiver */
	uint32_t          surface;      /* IOSurface id */
	uint32_t          width;        /* 1 for metadata buffers */
	uint32_t          height;
};

struct camin_queue {
	struct camin_buffer item[CAMIN_QUEUE];
	uint32_t head, count;
};

/* One camera block, so one state; all of it under camin_lock. */
static IOLock *camin_lock;
static IOUserClient *camin_owner;       /* the client that sent buffers */
static OSAsyncReference64 camin_async;
static bool camin_have_async;
static struct camin_queue camin_video, camin_meta;
static bool camin_streaming;
static uint32_t camin_channel;
static uint32_t camin_frame;
static uint32_t camin_logs;

#define CAMIN_LOG(...) do { \
	if (camin_logs < 400u) { camin_logs++; IOLog("SWEET CAMIN: " __VA_ARGS__); } \
} while (0)

static uint32_t
rd32(const uint8_t *p, uint32_t off)
{
	uint32_t v;
	memcpy(&v, p + off, 4);
	return v;
}

static void
wr32(uint8_t *p, uint32_t off, uint32_t v)
{
	memcpy(p + off, &v, 4);
}

static void
wr16(uint8_t *p, uint32_t off, uint16_t v)
{
	memcpy(p + off, &v, 2);
}

/* Lock held. */
static void
camin_push(struct camin_queue *q, const struct camin_buffer *b)
{
	if (q->count == CAMIN_QUEUE) {
		q->head = (q->head + 1u) % CAMIN_QUEUE;
		q->count--;
	}
	q->item[(q->head + q->count) % CAMIN_QUEUE] = *b;
	q->count++;
}

/* Lock held. */
static bool
camin_pop(struct camin_queue *q, struct camin_buffer *b)
{
	if (q->count == 0) {
		return false;
	}
	*b = q->item[q->head];
	q->head = (q->head + 1u) % CAMIN_QUEUE;
	q->count--;
	return true;
}

/* Lock held. */
static void
camin_reset_locked(void)
{
	camin_streaming = false;
	camin_video.head = camin_video.count = 0;
	camin_meta.head = camin_meta.count = 0;
	camin_frame = 0;
	if (camin_have_async) {
		IOUserClient::releaseAsyncReference64(camin_async);
		camin_have_async = false;
	}
	camin_owner = NULL;
}

/*
 * Lock held.  The component starts the camera (selector 58) before it sends the
 * first buffers (selector 6), so whichever comes first takes ownership; only a
 * change of client resets the state.
 */
static void
camin_claim_locked(IOUserClient *uc)
{
	if (camin_owner != uc) {
		camin_reset_locked();
		camin_owner = uc;
	}
}

class AppleH10CamInUserClient : public IOUserClient {
	OSDeclareDefaultStructors(AppleH10CamInUserClient)
public:
	IOReturn clientClose(void) override;
	IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args,
	    IOExternalMethodDispatch *dispatch, OSObject *target, void *reference) override;
	/* the async calls are protected members of IOUserClient */
	static IOReturn
	complete(OSAsyncReference64 ref, mach_vm_address_t callback, mach_vm_address_t refcon,
	    io_user_reference_t *args, uint32_t count)
	{
		setAsyncReference64(ref, (mach_port_t)ref[0], callback, refcon);
		return sendAsyncResult64(ref, kIOReturnSuccess, args, count);
	}
private:
	IOReturn sendBuffers(IOExternalMethodArguments *args);
};

#if defined(ARM64_BOARD_CONFIG_LAVENDER)
static uint8_t camin_tone[1024];        /* RAW8 -> display value */

static uint32_t
camin_isqrt(uint32_t v)
{
	uint32_t r = 0;
	while ((r + 1u) * (r + 1u) <= v) {
		r++;
	}
	return r;
}

/*
 * RAW10 Bayer (the high 8 bits of each sample) to NV12, centre-cropped to the
 * output's aspect: one Bayer quad per output pixel, grey-world white balance
 * from the previous frame and a square-root tone curve.
 */
static void
camin_convert(const uint8_t *raw, uint32_t sw, uint32_t sh, uint32_t stride,
    uint32_t bggr, uint8_t *yp, uint32_t ypitch, uint8_t *cp, uint32_t cpitch,
    uint32_t dw, uint32_t dh, bool full_range, bool flip)
{
	static uint32_t gain_r = 384, gain_b = 384;     /* 256 = 1.0 */
	uint64_t sum_r = 0, sum_g = 0, sum_b = 0;
	uint32_t cw = sw, ch = sh, x0, y0, x, y;

	if ((uint64_t)sw * dh > (uint64_t)sh * dw) {
		cw = (uint32_t)((uint64_t)sh * dw / dh);
	} else {
		ch = (uint32_t)((uint64_t)sw * dh / dw);
	}
	x0 = (sw - cw) / 2u;
	y0 = (sh - ch) / 2u;

	for (y = 0; y < dh; y++) {
		uint32_t sy = (y0 + (uint32_t)((uint64_t)(flip ? dh - 1u - y : y) * ch / dh)) & ~1u;
		if (sy + 1u >= sh) {
			sy = sh - 2u;
		}
		const uint8_t *r0 = raw + (size_t)sy * stride;
		const uint8_t *r1 = r0 + stride;
		uint8_t *out = yp + (size_t)y * ypitch;

		for (x = 0; x < dw; x++) {
			uint32_t sx = (x0 + (uint32_t)((uint64_t)(flip ? dw - 1u - x : x) * cw / dw)) & ~1u;
			if (sx + 1u >= sw) {
				sx = sw - 2u;
			}
			/* sx is even, so both samples are in one 5-byte group */
			uint32_t o = (sx >> 2) * 5u + (sx & 3u);
			uint32_t a = r0[o], b = r0[o + 1u], c = r1[o], d = r1[o + 1u];
			uint32_t R, G, B;
			if (bggr) {
				B = a; G = (b + c) / 2u; R = d;
			} else {        /* GRBG */
				R = b; G = (a + d) / 2u; B = c;
			}
			sum_r += R; sum_g += G; sum_b += B;
			R = (R * gain_r) >> 8;
			B = (B * gain_b) >> 8;
			R = camin_tone[R > 1023u ? 1023u : R];
			G = camin_tone[G];
			B = camin_tone[B > 1023u ? 1023u : B];

			uint32_t lum = (77u * R + 150u * G + 29u * B) >> 8;
			out[x] = full_range ? (uint8_t)lum : (uint8_t)(16u + lum * 219u / 255u);
			if ((x & 1u) == 0 && (y & 1u) == 0) {
				int cb = 128 + ((-43 * (int)R - 85 * (int)G + 128 * (int)B) >> 8);
				int cr = 128 + ((128 * (int)R - 107 * (int)G - 21 * (int)B) >> 8);
				uint8_t *uv = cp + (size_t)(y / 2u) * cpitch + x;
				uv[0] = (uint8_t)(cb < 0 ? 0 : cb > 255 ? 255 : cb);
				uv[1] = (uint8_t)(cr < 0 ? 0 : cr > 255 ? 255 : cr);
			}
		}
	}
	if (sum_r > 0 && sum_b > 0) {
		uint64_t gr = sum_g * 256u / sum_r, gb = sum_g * 256u / sum_b;
		gain_r = gr < 128u ? 128u : gr > 768u ? 768u : (uint32_t)gr;
		gain_b = gb < 128u ? 128u : gb > 768u ? 768u : (uint32_t)gb;
	}
}

/* Put the newest camera frame into the NV12 surface with this id. */
static bool
camin_fill(uint32_t surface_id, const uint8_t *raw, uint32_t sw, uint32_t sh,
    uint32_t stride, uint32_t bggr, bool flip)
{
	SweetSurface *s = sweet_surface_copy(surface_id);
	bool done = false;

	if (s == NULL) {
		return false;
	}
	uintptr_t base = s->kernelAddress();
	const struct sweet_surface_plane *y = &s->planes[0], *c = &s->planes[1];
	if (camin_frame < 2u) {
		CAMIN_LOG("surface %u %ux%u fmt %#x planes %u y %u@%u c %u@%u alloc %u\n",
		    surface_id, s->width, s->height, s->pixelFormat, s->planeCount,
		    y->bytesPerRow, y->offset, c->bytesPerRow, c->offset, s->allocSize);
	}
	if (base != 0 && s->planeCount >= 2u && y->width >= 2u && y->height >= 2u &&
	    y->bytesPerRow >= y->width && c->bytesPerRow >= y->width &&
	    (uint64_t)y->offset + (uint64_t)y->bytesPerRow * y->height <= s->allocSize &&
	    (uint64_t)c->offset + (uint64_t)c->bytesPerRow * (y->height / 2u) <= s->allocSize) {
		camin_convert(raw, sw, sh, stride, bggr,
		    (uint8_t *)(base + y->offset), y->bytesPerRow,
		    (uint8_t *)(base + c->offset), c->bytesPerRow,
		    y->width & ~1u, y->height & ~1u, s->pixelFormat == 0x34323066u /* 420f */, flip);
		/* the GPU reads physical memory without snooping the CPU caches */
		sweet_dcache_clean((vm_offset_t)base, s->allocSize);
		done = true;
	}
	s->release();
	return done;
}

/*
 * While streaming: capture, fill one buffer of every video size the component
 * gave us, and complete them together with one metadata buffer.
 */
static void
camin_thread(void *, wait_result_t)
{
	for (;;) {
		IOLockLock(camin_lock);
		while (!camin_streaming) {
			IOLockSleep(camin_lock, &camin_streaming, THREAD_UNINT);
		}
		bool ready = camin_have_async && camin_video.count > 0 && camin_meta.count > 0;
		uint32_t channel = camin_channel;
		IOLockUnlock(camin_lock);
		if (!ready) {
			IOSleep(10);
			continue;
		}

		const uint8_t *raw = NULL;
		uint32_t sw = 0, sh = 0, stride = 0, bggr = 0;
		int err = lavcam_kernel_capture(channel >= 2u ? CAMIN_SENSOR_FRONT : CAMIN_SENSOR_REAR,
		    &raw, &sw, &sh, &stride, &bggr);
		if (err != 0 || raw == NULL || sw < 2u || sh < 2u) {
			CAMIN_LOG("capture on channel %u failed: %d\n", channel, err);
			IOSleep(200);
			continue;
		}

		/* take the buffers: one per video size, plus one for metadata */
		struct camin_buffer use[CAMIN_MAX_ARGS - 3u], meta;
		uint32_t nuse = 0;
		IOLockLock(camin_lock);
		if (!camin_streaming || camin_channel != channel || camin_meta.count == 0) {
			IOLockUnlock(camin_lock);
			continue;
		}
		for (uint32_t left = camin_video.count; left > 0; left--) {
			struct camin_buffer b;
			bool seen = false;
			(void)camin_pop(&camin_video, &b);
			for (uint32_t i = 0; i < nuse; i++) {
				seen = seen || (use[i].width == b.width && use[i].height == b.height);
			}
			if (!seen && nuse < sizeof(use) / sizeof(use[0])) {
				use[nuse++] = b;
			} else {
				camin_push(&camin_video, &b);
			}
		}
		if (nuse == 0 || !camin_pop(&camin_meta, &meta)) {
			IOLockUnlock(camin_lock);
			continue;
		}
		IOLockUnlock(camin_lock);

		for (uint32_t i = 0; i < nuse; i++) {
			/* only the front sensor is upside down for the iPhone X userland */
			if (!camin_fill(use[i].surface, raw, sw, sh, stride, bggr, channel >= 2u)) {
				CAMIN_LOG("surface %u (%ux%u) could not be filled\n",
				    use[i].surface, use[i].width, use[i].height);
			}
		}

		IOLockLock(camin_lock);
		if (camin_streaming && camin_have_async) {
			io_user_reference_t args[CAMIN_MAX_ARGS];
			uint32_t n = 0;
			args[n++] = 0;
			args[n++] = camin_frame;
			for (uint32_t i = 0; i < nuse; i++) {
				args[n++] = use[i].surface;
			}
			args[n++] = meta.surface;
			IOReturn kr = AppleH10CamInUserClient::complete(camin_async,
			    meta.callback, meta.refcon, args, n);
			if (camin_frame < 5u || kr != kIOReturnSuccess) {
				CAMIN_LOG("frame %u channel %u: %u video buffers, send %#x\n",
				    camin_frame, channel, nuse, kr);
			}
			camin_frame++;
		}
		IOLockUnlock(camin_lock);
		IOSleep(5);
	}
}
#endif /* ARM64_BOARD_CONFIG_LAVENDER */

static uint32_t camin_other_logs;      /* commands and selectors not handled */

/*
 * Commands 0x612 (two LEDs: channel, levels 0..127 in bytes 1 and 3), 0x603
 * (one LED: channel, level 1..255) and 0x602 (off: channel).  The
 * LED stays lit until told otherwise, so it also goes off with its client.
 */
static void
camin_torch(void *client, uint32_t level)
{
#if defined(ARM64_BOARD_CONFIG_LAVENDER)
	uint32_t itarget = 2u + (level > 255u ? 255u : level) * 6u / 255u;

	camin_torch_client = level != 0 ? client : NULL;
	(void)lavender_flash_set_torch(level != 0, (uint8_t)itarget);
	IOLog("SWEET CAMIN: torch level %u\n", level);
#endif
}

/*
 * Selector 10: a firmware command in client memory, answered in place.
 * Commands not listed succeed unchanged.
 */
static void
camin_command(void *client, user_addr_t uaddr, uint32_t size)
{
	uint8_t b[CAMIN_CMD_MAX];
	uint16_t cmd;
	uint32_t ch;

	if (uaddr == 0 || size < 8u || size > sizeof(b) || copyin(uaddr, b, size) != 0) {
		return;
	}
	memcpy(&cmd, b + 4, sizeof(cmd));
	ch = size >= 12u ? rd32(b, 8) & 3u : 0u;
	if (ch >= CAMIN_CHANNELS) {
		ch = CAMIN_CHANNELS - 1u;
	}
	if (cmd == 0x3 && size >= 16u) {                /* configuration */
		wr32(b, 8, 24000000u);
		wr32(b, 12, CAMIN_CHANNELS);
	} else if (cmd == 0x106 && size >= 176u) {      /* one sensor mode */
		uint32_t idx = rd32(b, 12) % CAMIN_MODES;
		uint32_t cam = ch >= 2u ? 1u : 0u;
		const uint16_t *m = camin_size[cam][idx];
		uint8_t *c = b + 16;
		bzero(c, 0xa0);
		wr16(c, 0, m[0]);
		wr16(c, 2, m[1]);
		wr16(c, 4, m[0]);
		wr16(c, 6, m[1]);
		wr16(c, 12, (uint16_t)(camin_rate[cam][idx] << 8));
		wr16(c, 14, 1u << 8);
		wr32(c, 0x10, 1u);                      /* video pool id; metadata is 0 */
		wr32(c, 0x44, 1u);
		wr32(c, 0x60, 60u);                     /* integration time limits */
		wr32(c, 0x64, 100000u);
		wr32(c, 0x68, 25u);                     /* ISO */
		wr16(c, 0x6c, 16u << 8);                /* analogue gain limit */
		wr32(c, 0x84, m[0]);
		wr32(c, 0x88, m[1]);
	} else if (cmd == 0x10d && size >= 0x64u) {     /* channel information */
		wr32(b, 0x20, camin_sensor_id[ch]);
		/* torch present: without it iOS refuses the torch property */
		wr32(b, 0x3c, ch < 2u ? 1u : 0u);
		wr32(b, 0x60, CAMIN_MODES);
		if (size >= 0xfcu) {                    /* crop alignment */
			wr32(b, 0xf0, 2u);
			wr32(b, 0xf4, 2u);
			wr32(b, 0xf8, 2u);
		}
	} else if (cmd == 0x612 && size >= 16u && ch < 2u) {
		uint32_t v = rd32(b, 12), a = (v >> 8) & 0xffu, c = v >> 24;
		camin_torch(client, 2u * (a > c ? a : c));
	} else if (cmd == 0x603 && size >= 16u && ch < 2u) {
		camin_torch(client, rd32(b, 12));
	} else if (cmd == 0x602 && ch < 2u) {
		camin_torch(client, 0);
	}
	else if (camin_other_logs < 300u) {
		camin_other_logs++;
		IOLog("SWEET CAMIN: command %#x size %u words %08x %08x %08x %08x %08x %08x\n",
		    cmd, size, size >= 12u ? rd32(b, 8) : 0u, size >= 16u ? rd32(b, 12) : 0u,
		    size >= 20u ? rd32(b, 16) : 0u, size >= 24u ? rd32(b, 20) : 0u,
		    size >= 28u ? rd32(b, 24) : 0u, size >= 32u ? rd32(b, 28) : 0u);
	}
	(void)copyout(b, uaddr, size);
}

class AppleH10CamIn : public IOService {
	OSDeclareDefaultStructors(AppleH10CamIn)
public:
	bool start(IOService *provider) override;
	IOReturn newUserClient(task_t owningTask, void *securityID, UInt32 type,
	    OSDictionary *properties, IOUserClient **handler) override;
};

OSDefineMetaClassAndStructors(AppleH10CamInUserClient, IOUserClient)
OSDefineMetaClassAndStructors(AppleH10CamIn, IOService)

IOReturn
AppleH10CamInUserClient::clientClose(void)
{
	if (camin_torch_client == this) {
		camin_torch(this, 0);
	}
	IOLockLock(camin_lock);
	if (camin_owner == this) {
		camin_reset_locked();
	}
	IOLockUnlock(camin_lock);
	terminate();
	return kIOReturnSuccess;
}

/*
 * Selector 6: entries of 0x38 bytes: FrameDone, its refcon, the IOSurface id
 * with the width above it, then the height.
 */
IOReturn
AppleH10CamInUserClient::sendBuffers(IOExternalMethodArguments *args)
{
	uint8_t in[16u * 0x38u];
	uint32_t size = 0;

	if (args->structureInput != NULL) {
		size = args->structureInputSize;
		if (size > sizeof(in)) {
			return kIOReturnBadArgument;
		}
		memcpy(in, args->structureInput, size);
	} else if (args->structureInputDescriptor != NULL) {
		uint64_t length = args->structureInputDescriptor->getLength();
		if (length > sizeof(in)) {
			return kIOReturnBadArgument;
		}
		size = (uint32_t)length;
		if (args->structureInputDescriptor->readBytes(0, in, size) != size) {
			return kIOReturnVMError;
		}
	}

	IOLockLock(camin_lock);
	camin_claim_locked(this);
	if (args->asyncWakePort != MACH_PORT_NULL && args->asyncReference != NULL) {
		if (camin_have_async) {
			IOUserClient::releaseAsyncReference64(camin_async);
		}
		bzero(camin_async, sizeof(camin_async));
		uint32_t n = args->asyncReferenceCount;
		if (n > kOSAsyncRef64Count) {
			n = kOSAsyncRef64Count;
		}
		memcpy(camin_async, args->asyncReference, n * sizeof(camin_async[0]));
		camin_have_async = true;
	}
	for (uint32_t off = 0; off + 0x38u <= size; off += 0x38u) {
		struct camin_buffer b;
		uint64_t q[4];
		memcpy(q, in + off, sizeof(q));
		b.callback = q[0];
		b.refcon = q[1];
		b.surface = (uint32_t)q[2];
		b.width = (uint32_t)(q[2] >> 32);
		b.height = (uint32_t)q[3];
		if (b.surface == 0 || b.callback == 0) {
			continue;
		}
		camin_push(b.width <= 1u ? &camin_meta : &camin_video, &b);
	}
	CAMIN_LOG("buffers: %u bytes, queued %u video %u meta, async %d\n",
	    size, camin_video.count, camin_meta.count, camin_have_async);
	IOLockUnlock(camin_lock);
	return kIOReturnSuccess;
}

IOReturn
AppleH10CamInUserClient::externalMethod(uint32_t selector,
    IOExternalMethodArguments *args,
    IOExternalMethodDispatch * /* dispatch */,
    OSObject * /* target */, void * /* reference */)
{
	if (args == NULL) {
		return kIOReturnBadArgument;
	}
	if (args->scalarOutput != NULL) {
		bzero(args->scalarOutput, args->scalarOutputCount * sizeof(uint64_t));
	}
	if (args->structureOutput != NULL) {
		bzero(args->structureOutput, args->structureOutputSize);
	}

	switch (selector) {
	case 6:
		return sendBuffers(args);
	case 10:                /* command in client memory */
		if (args->scalarInputCount >= 2u) {
			camin_command(this, (user_addr_t)args->scalarInput[0], (uint32_t)args->scalarInput[1]);
		}
		break;
	case 13:                /* camera time: host time, camera clock, spare */
		/*
		 * A frame's time is host - (camera clock - metadata stamp) scaled.
		 * With the clock and the stamp both 0 it is the host time asked at
		 * frame completion; all zeros made every frame after the first stale.
		 */
		if (args->structureOutput != NULL && args->structureOutputSize >= 24u) {
			*(uint64_t *)args->structureOutput = mach_absolute_time();
		}
		break;
	case 14: {              /* device information: byte 4 = module present */
		uint32_t ch = args->scalarInputCount > 0 ? (uint32_t)args->scalarInput[0] & 3u : 0u;
		uint8_t present = ch < CAMIN_CHANNELS ? camin_present[ch] : 0;
		if (args->structureOutput != NULL && args->structureOutputSize >= CAMIN_DEVICE_INFO_SIZE) {
			((uint8_t *)args->structureOutput)[4] = present;
		} else if (args->structureOutputDescriptor != NULL &&
		    args->structureOutputDescriptor->getLength() >= CAMIN_DEVICE_INFO_SIZE) {
			uint8_t *info = (uint8_t *)IOMallocData(CAMIN_DEVICE_INFO_SIZE);
			if (info == NULL) {
				return kIOReturnNoMemory;
			}
			bzero(info, CAMIN_DEVICE_INFO_SIZE);
			info[4] = present;
			args->structureOutputDescriptor->writeBytes(0, info, CAMIN_DEVICE_INFO_SIZE);
			args->structureOutputDescriptorSize = CAMIN_DEVICE_INFO_SIZE;
			IOFreeData(info, CAMIN_DEVICE_INFO_SIZE);
		}
		break;
	}
	case 39:                /* number of channels */
		if (args->scalarOutput != NULL && args->scalarOutputCount > 0) {
			args->scalarOutput[0] = CAMIN_CHANNELS;
		}
		break;
	case 58:                /* start camera */
		IOLockLock(camin_lock);
		camin_claim_locked(this);
		/* the buffers of this run arrive after the start */
		camin_video.head = camin_video.count = 0;
		camin_meta.head = camin_meta.count = 0;
		camin_channel = args->scalarInputCount > 0 ? (uint32_t)args->scalarInput[0] : 0u;
		camin_streaming = true;
		camin_frame = 0;
		IOLockWakeup(camin_lock, &camin_streaming, false);
		IOLockUnlock(camin_lock);
		CAMIN_LOG("start camera %u\n", camin_channel);
		break;
	case 59:                /* stop camera */
		IOLockLock(camin_lock);
		camin_streaming = false;
		IOLockUnlock(camin_lock);
		CAMIN_LOG("stop camera after %u frames\n", camin_frame);
		break;
	default:
		if (camin_other_logs < 300u) {
			camin_other_logs++;
			IOLog("SWEET CAMIN: selector %u scalars %u first %#llx %#llx struct %u\n",
			    selector, args->scalarInputCount,
			    args->scalarInputCount > 0 ? args->scalarInput[0] : 0ULL,
			    args->scalarInputCount > 1 ? args->scalarInput[1] : 0ULL,
			    args->structureInputSize);
		}
		break;
	}
	return kIOReturnSuccess;
}

bool
AppleH10CamIn::start(IOService *provider)
{
	if (!IOService::start(provider)) {
		return false;
	}
	const uint32_t type = 0xa2;
	OSData *data = OSData::withBytes(&type, sizeof(type));
	if (data != NULL) {
		setProperty("sensor-type", data);
		data->release();
	}
	registerService();
	IOLog("SWEET CAMIN: AppleH10CamIn registered\n");
	return true;
}

IOReturn
AppleH10CamIn::newUserClient(task_t owningTask, void *securityID,
    UInt32 type, OSDictionary * /* properties */, IOUserClient **handler)
{
	AppleH10CamInUserClient *uc = OSTypeAlloc(AppleH10CamInUserClient);
	if (uc == NULL || !uc->initWithTask(owningTask, securityID, type) ||
	    !uc->attach(this)) {
		OSSafeReleaseNULL(uc);
		return kIOReturnError;
	}
	if (!uc->start(this)) {
		uc->detach(this);
		uc->release();
		return kIOReturnError;
	}
	*handler = uc;
	return kIOReturnSuccess;
}

void
LavCamInStart(void)
{
	camin_lock = IOLockAlloc();
	if (camin_lock == NULL) {
		return;
	}
#if defined(ARM64_BOARD_CONFIG_LAVENDER)
	for (uint32_t i = 0; i < 1024u; i++) {
		uint32_t v = i > 16u ? i - 16u : 0u;            /* black level */
		uint32_t t = camin_isqrt(v * 272u);
		camin_tone[i] = (uint8_t)(t > 255u ? 255u : t);
	}
	thread_t thread;
	if (kernel_thread_start(camin_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
#endif
	IOService *root = IOService::getPlatform();
	AppleH10CamIn *svc = OSTypeAlloc(AppleH10CamIn);
	if (!root || !svc || !svc->init() || !svc->attach(root) || !svc->start(root)) {
		OSSafeReleaseNULL(svc);
		IOLog("SWEET CAMIN: failed to start AppleH10CamIn\n");
	}
}
#endif /* SWEET */
