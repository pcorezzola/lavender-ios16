#!/bin/bash
# Builds liblvcam.dylib and lvcam_test on a Mac with Xcode: ./build.sh [out]
set -euo pipefail
cd "$(dirname "$0")"
OUT="${1:-out}"
mkdir -p "$OUT"
SDK="$(xcrun --sdk iphoneos --show-sdk-path)"
CAM_INC="../../drivers/camera"

xcrun --sdk iphoneos clang -arch arm64 -isysroot "$SDK" -miphoneos-version-min=16.0 \
    -O2 -Wall -Wextra -fobjc-arc -dynamiclib \
    -I"$CAM_INC" \
    -framework Foundation -framework CoreFoundation -framework CoreMedia -framework CoreVideo \
    -install_name /usr/local/lib/liblvcam.dylib \
    lvcam_bridge.m -o "$OUT/liblvcam.dylib"
codesign -f -s - "$OUT/liblvcam.dylib"

xcrun --sdk iphoneos clang -arch arm64 -isysroot "$SDK" -miphoneos-version-min=16.0 \
    -O2 -Wall -Wextra \
    -I"$CAM_INC" \
    -x c - -o "$OUT/lvcam_test" <<'EOF'
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "lvcam.h"
#include "lvcam_raw.h"

int main(int argc, char **argv) {
	int fd = open("/dev/lvcam", O_RDWR);
	if (fd < 0) {
		perror("open /dev/lvcam");
		return 1;
	}
	uint32_t mode = (argc > 1) ? (uint32_t)strtoul(argv[1], NULL, 0)
	                           : LVCAM_MODE_S5KGM1_1280x720;
	struct lvcam_capture_req req;
	memset(&req, 0, sizeof(req));
	req.mode = mode;
	if (ioctl(fd, LVCAM_IOC_CAPTURE, &req) < 0) {
		perror("LVCAM_IOC_CAPTURE");
		close(fd);
		return 2;
	}
	struct lvcam_info info;
	memset(&info, 0, sizeof(info));
	if (ioctl(fd, LVCAM_IOC_INFO, &info) < 0) {
		perror("LVCAM_IOC_INFO");
		close(fd);
		return 3;
	}
	uint8_t *raw = malloc(info.frame_bytes);
	if (!raw) {
		close(fd);
		return 4;
	}
	ssize_t got = 0;
	while ((size_t)got < info.frame_bytes) {
		ssize_t r = pread(fd, raw + got, info.frame_bytes - (size_t)got, got);
		if (r <= 0) {
			perror("pread /dev/lvcam");
			free(raw);
			close(fd);
			return 5;
		}
		got += r;
	}
	uint32_t out_w = info.width / 2u;
	uint32_t out_h = info.height / 2u;
	uint8_t *bgra = malloc((size_t)out_w * out_h * 4u);
	if (!bgra) {
		free(raw);
		close(fd);
		return 6;
	}
	lvcam_raw10_to_bgra_half(raw, info.width, info.height, info.stride, info.format, bgra);
	uint64_t sr = 0, sg = 0, sb = 0;
	size_t npix = (size_t)out_w * out_h;
	for (size_t i = 0; i < npix; i++) {
		sb += bgra[i * 4 + 0];
		sg += bgra[i * 4 + 1];
		sr += bgra[i * 4 + 2];
	}
	printf("mode=%u seq=%u %ux%u->%ux%u fmt=%u bytes=%u read=%zd luma=%u ecc=%u crc=%u bus=%u avgRGB=(%u,%u,%u)\n",
	    info.mode, info.seq, info.width, info.height, out_w, out_h,
	    info.format, info.frame_bytes, got, info.luma, info.csid_ecc,
	    info.csid_crc, info.vfe_bus,
	    (unsigned)(sr / npix), (unsigned)(sg / npix), (unsigned)(sb / npix));
	free(bgra);
	free(raw);
	close(fd);
	return 0;
}
EOF
codesign -f -s - "$OUT/lvcam_test"
ls -lh "$OUT/liblvcam.dylib" "$OUT/lvcam_test"
