/*
 * liblvcam.dylib: prototype bridge between /dev/lvcam and iOS 16.7.16
 * AVFCapture / CMCapture (AVCaptureFigVideoDevice).
 *
 * Logs every hook call to /var/tmp/lvcam_bridge.log so we can verify
 * discovery and property access before enabling full frame injection.
 */
#import <Foundation/Foundation.h>
#import <CoreVideo/CoreVideo.h>
#import <objc/runtime.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "lvcam.h"
#include "lvcam_raw.h"

static void
lv_log(const char *fmt, ...)
{
	FILE *f = fopen("/var/tmp/lvcam_bridge.log", "a");
	va_list ap;

	if (!f) {
		return;
	}
	fprintf(f, "[pid %d %s] ", getpid(), getprogname() ? getprogname() : "?");
	va_start(ap, fmt);
	vfprintf(f, fmt, ap);
	va_end(ap);
	fputc('\n', f);
	fclose(f);
}

static int g_lvcam_fd = -1;

static int
lv_open(void)
{
	if (g_lvcam_fd >= 0) {
		return g_lvcam_fd;
	}
	g_lvcam_fd = open("/dev/lvcam", O_RDWR);
	lv_log("open /dev/lvcam -> %d", g_lvcam_fd);
	return g_lvcam_fd;
}

/* Capture one frame from /dev/lvcam into a half-res BGRA CVPixelBuffer. */
CVPixelBufferRef
lvcam_capture_pixel_buffer(uint32_t mode)
{
	int fd = lv_open();
	struct lvcam_capture_req req;
	struct lvcam_info info;
	uint8_t *raw = NULL;
	CVPixelBufferRef pb = NULL;
	ssize_t got = 0;

	if (fd < 0) {
		return NULL;
	}
	memset(&req, 0, sizeof(req));
	req.mode = mode;
	if (ioctl(fd, LVCAM_IOC_CAPTURE, &req) < 0) {
		lv_log("LVCAM_IOC_CAPTURE mode=%u failed", mode);
		return NULL;
	}
	memset(&info, 0, sizeof(info));
	if (ioctl(fd, LVCAM_IOC_INFO, &info) < 0 || info.frame_bytes == 0) {
		lv_log("LVCAM_IOC_INFO mode=%u failed", mode);
		return NULL;
	}
	raw = (uint8_t *)malloc(info.frame_bytes);
	if (!raw) {
		return NULL;
	}
	while ((size_t)got < info.frame_bytes) {
		ssize_t r = pread(fd, raw + got, info.frame_bytes - (size_t)got, got);
		if (r <= 0) {
			free(raw);
			return NULL;
		}
		got += r;
	}
	uint32_t out_w = info.width >> 1;
	uint32_t out_h = info.height >> 1;
	NSDictionary *attrs = @{
		(id)kCVPixelBufferIOSurfacePropertiesKey: @{}
	};
	CVReturn cr = CVPixelBufferCreate(kCFAllocatorDefault, out_w, out_h,
	    kCVPixelFormatType_32BGRA, (__bridge CFDictionaryRef)attrs, &pb);
	if (cr != kCVReturnSuccess || !pb) {
		free(raw);
		return NULL;
	}
	CVPixelBufferLockBaseAddress(pb, 0);
	uint8_t *dst = (uint8_t *)CVPixelBufferGetBaseAddress(pb);
	size_t bpr = CVPixelBufferGetBytesPerRow(pb);
	if (dst && bpr == (size_t)out_w * 4u) {
		lvcam_raw10_to_bgra_half(raw, info.width, info.height,
		    info.stride, info.format, dst);
	} else if (dst) {
		uint8_t *tmp = (uint8_t *)malloc((size_t)out_w * out_h * 4u);
		if (tmp) {
			lvcam_raw10_to_bgra_half(raw, info.width, info.height,
			    info.stride, info.format, tmp);
			for (uint32_t y = 0; y < out_h; y++) {
				memcpy(dst + (size_t)y * bpr,
				    tmp + (size_t)y * out_w * 4u,
				    (size_t)out_w * 4u);
			}
			free(tmp);
		}
	}
	CVPixelBufferUnlockBaseAddress(pb, 0);
	free(raw);
	lv_log("captured mode=%u %ux%u -> %ux%u luma=%u",
	    mode, info.width, info.height, out_w, out_h, info.luma);
	return pb;
}

static id (*orig_newFigCaptureSources)(id, SEL);

static id
hook_newFigCaptureSources(id self, SEL _cmd)
{
	id res = orig_newFigCaptureSources ? orig_newFigCaptureSources(self, _cmd) : nil;
	lv_log("AVCaptureFigVideoDevice +_newFigCaptureSources -> %p count=%lu",
	    res, res ? (unsigned long)[res count] : 0ul);
	return res;
}

__attribute__((constructor))
static void
lvcam_bridge_init(void)
{
	Class cls = objc_getClass("AVCaptureFigVideoDevice");
	if (!cls) {
		lv_log("AVCaptureFigVideoDevice not yet loaded");
		return;
	}
	Class meta = object_getClass(cls);
	Method m = class_getClassMethod(cls, sel_registerName("_newFigCaptureSources"));
	if (!m) {
		lv_log("_newFigCaptureSources not found");
		return;
	}
	orig_newFigCaptureSources = (id (*)(id, SEL))method_getImplementation(m);
	method_setImplementation(m, (IMP)hook_newFigCaptureSources);
	(void)meta;
	lv_log("installed +_newFigCaptureSources hook");
}
