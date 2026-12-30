/*
 * lvcam_pull - userspace client for /dev/lvcam (lavender SDM660 camera).
 *
 * Captures a RAW10 GRBG frame via LVCAM_IOC_CAPTURE, reads it from /dev/lvcam,
 * and either writes it to a file (-o) or streams it over TCP to the host
 * receiver (work/cam/lvcam_recv.py) with a 28-byte "LVC1" header.
 *
 * Usage:
 *   lvcam_pull [-m 0|1|2|3|4] [-t 0|2] [-e exp] [-g again] [-o out.raw | -h host -p port]
 *
 * Modes:
 *   0 = S5K5E8  640x480   (rear aux,  GRBG,   384,000 B)
 *   1 = S5K5E8  1296x972  (rear aux,  GRBG, 1,578,528 B, stride 1624)
 *   2 = S5K5E8  2592x1944 (rear aux,  GRBG, 6,298,560 B, 5 MP @ ~15 fps)
 *   3 = S5KGM1  1280x720  (rear main, GRBG, 1,152,000 B, 4-lane phy1->csid0)
 *   4 = OV13855 2112x1568 (front,     BGGR, 4,139,520 B, 4-lane phy2->csid2)
 */

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include "../drivers/camera/lvcam.h"

static int
write_all(int fd, const void *buf, size_t len)
{
	const uint8_t *p = (const uint8_t *)buf;
	size_t done = 0;

	while (done < len) {
		ssize_t n = write(fd, p + done, len - done);
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			return -1;
		}
		if (n == 0) {
			return -1;
		}
		done += (size_t)n;
	}
	return 0;
}

static int
connect_tcp(const char *host, int port)
{
	struct sockaddr_in addr;
	int s = socket(AF_INET, SOCK_STREAM, 0);

	if (s < 0) {
		return -1;
	}
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons((uint16_t)port);
	if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
		close(s);
		errno = EINVAL;
		return -1;
	}
	if (connect(s, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		close(s);
		return -1;
	}
	return s;
}

int
main(int argc, char **argv)
{
	struct lvcam_capture_req req;
	struct lvcam_info info;
	struct lvcam_wire_hdr hdr;
	const char *out_path = NULL;
	const char *host = "192.168.7.1";
	int port = 5141;
	int opt, cam_fd, out_fd;
	uint8_t *buf;
	size_t got = 0;

	memset(&req, 0, sizeof(req));
	req.mode = LVCAM_MODE_2592x1944;

	while ((opt = getopt(argc, argv, "m:t:e:g:o:h:p:")) != -1) {
		switch (opt) {
		case 'm': req.mode = (uint32_t)strtoul(optarg, NULL, 0); break;
		case 't': req.tp = (uint32_t)strtoul(optarg, NULL, 0); break;
		case 'e': req.exp = (uint32_t)strtoul(optarg, NULL, 0); break;
		case 'g': req.again = (uint32_t)strtoul(optarg, NULL, 0); break;
		case 'o': out_path = optarg; break;
		case 'h': host = optarg; break;
		case 'p': port = atoi(optarg); break;
		default:
			fprintf(stderr, "usage: %s [-m 0|1|2|3|4] [-t 0|2] [-e exp] "
			    "[-g again] [-o file.raw | -h host -p port]\n", argv[0]);
			return 2;
		}
	}

	cam_fd = open("/dev/lvcam", O_RDONLY);
	if (cam_fd < 0) {
		perror("open /dev/lvcam");
		return 1;
	}
	if (ioctl(cam_fd, LVCAM_IOC_CAPTURE, &req) < 0) {
		perror("LVCAM_IOC_CAPTURE");
		close(cam_fd);
		return 1;
	}
	if (ioctl(cam_fd, LVCAM_IOC_INFO, &info) < 0) {
		perror("LVCAM_IOC_INFO");
		close(cam_fd);
		return 1;
	}
	fprintf(stderr, "lvcam: seq=%u mode=%u %ux%u fmt=%s stride=%u bytes=%u "
	    "luma=%u again=0x%x ecc=%u crc=%u bus=0x%x flags=0x%x\n",
	    info.seq, info.mode, info.width, info.height,
	    info.format == LVCAM_FMT_RAW10_BGGR ? "BGGR" : "GRBG",
	    info.stride, info.frame_bytes, info.luma, info.again, info.csid_ecc,
	    info.csid_crc, info.vfe_bus, info.flags);

	buf = (uint8_t *)malloc(info.frame_bytes);
	if (buf == NULL) {
		fprintf(stderr, "malloc(%u) failed\n", info.frame_bytes);
		close(cam_fd);
		return 1;
	}
	while (got < info.frame_bytes) {
		ssize_t n = read(cam_fd, buf + got, info.frame_bytes - got);
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			perror("read /dev/lvcam");
			free(buf);
			close(cam_fd);
			return 1;
		}
		if (n == 0) {
			break;
		}
		got += (size_t)n;
	}
	close(cam_fd);
	if (got != info.frame_bytes) {
		fprintf(stderr, "short read: %zu / %u\n", got, info.frame_bytes);
		free(buf);
		return 1;
	}

	if (out_path != NULL) {
		out_fd = open(out_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (out_fd < 0) {
			perror(out_path);
			free(buf);
			return 1;
		}
		if (write_all(out_fd, buf, got) < 0) {
			perror("write output file");
			close(out_fd);
			free(buf);
			return 1;
		}
		close(out_fd);
		fprintf(stderr, "wrote %zu bytes to %s\n", got, out_path);
	} else {
		out_fd = connect_tcp(host, port);
		if (out_fd < 0) {
			perror("connect host");
			free(buf);
			return 1;
		}
		memcpy(hdr.magic, LVCAM_WIRE_MAGIC, 4);
		hdr.width = info.width;
		hdr.height = info.height;
		hdr.stride = info.stride;
		hdr.frame_bytes = info.frame_bytes;
		hdr.format = info.format;
		hdr.seq = info.seq;
		if (write_all(out_fd, &hdr, sizeof(hdr)) < 0 ||
		    write_all(out_fd, buf, got) < 0) {
			perror("send frame");
			close(out_fd);
			free(buf);
			return 1;
		}
		close(out_fd);
		fprintf(stderr, "sent %zu bytes to %s:%d\n", got, host, port);
	}

	free(buf);
	return 0;
}
