/*
 * lavender: QMI clients for GPS and SIM over the modem's QRTR link.
 *
 *   lavgps=1   serve the modem's shared memory (memshare, the GPS engine asks
 *              for it) and run a standalone GNSS session (QMI LOC)
 *   lavsim=1   read the SIM card status and the modem's mode (sends nothing
 *              over the air)
 *   lavsim=2   also set the modem online and follow the network registration
 *
 * Needs sweetmodem=3 sweetwlan=3 (modem boot and GLINK/QRTR). With either
 * argument the Wi-Fi protection domain is not started: the WCN3990 has no
 * power yet and the modem's loader stops there.
 *
 * Privacy: coordinates never go to the log, only to the root-only sysctl
 * debug.lav_gps. ICCID, IMSI and phone number are never requested.
 *
 * All entry points run on the modem thread; the sysctls copy under a mutex.
 * Message layouts: libqmi data/qmi-service-{loc,uim,dms,nas}.json and
 * heap_mem_ext_v01.c (Linux downstream), read as references.
 */
#ifdef LAV_QMI_HOST_TEST
#include "qmi_host.h"
#else
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/errno.h>
#include <sys/sysctl.h>
#include <sys/kauth.h>
#include <kern/clock.h>
#include <kern/locks.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#endif

#if defined(ARM64_BOARD_CONFIG_LAVENDER) || defined(LAV_QMI_HOST_TEST)

extern int lavender_wlan_qrtr_data(uint32_t src_port, uint32_t node,
    uint32_t port, const void *data, uint32_t len);
extern int lavender_modem_share_alloc(uint32_t size, uint64_t *pa);

int lavender_qmi_on(void);
int lavender_qmi_memshare_port(uint32_t *port);
void lavender_qmi_service(uint32_t svc, uint32_t inst, uint32_t node,
    uint32_t port);
int lavender_qmi_rx(uint32_t node, uint32_t port, uint32_t dst_port,
    const uint8_t *d, uint32_t len);
void lavender_qmi_tick(void);

#define PORT_MEMSHARE   0x4010u
#define PORT_CLIENT     0x4011u         /* + client index */

#define QMI_T_REQ       0
#define QMI_T_RESP      2
#define QMI_T_IND       4
#define QMI_HDR         7u

#define MS_ALLOC        0x20
#define MS_FREE         0x21
#define MS_ALLOC_GEN    0x22
#define MS_FREE_GEN     0x23
#define MS_QUERY        0x24
#define QMI_ERR_NO_MEMORY 2

#define LOC_REG_EVENTS  0x21
#define LOC_START       0x22
#define LOC_POSITION    0x24
#define LOC_SV_INFO     0x25
#define LOC_ENGINE      0x2b
#define LOC_SET_LOCK    0x3a
#define LOC_SET_MODE    0x4a
#define LOC_EV_POSITION (1u << 0)
#define LOC_EV_SV       (1u << 1)
#define LOC_EV_ENGINE   (1u << 7)

#define UIM_REG_EVENTS  0x2e
#define UIM_CARD_STATUS 0x2f
#define UIM_CHANGE_SESSION 0x38
#define UIM_CARD_IND    0x32
#define DMS_GET_MODE    0x2d
#define DMS_SET_MODE    0x2e
#define NAS_SERVING     0x24
#define NAS_SIGNAL      0x4f

#define REPLY_MS        5000u
#define MAX_TRIES       3u

enum { C_LOC, C_UIM, C_DMS, C_NAS, C_COUNT };

struct qmi_client {
	const char *name;
	uint32_t svc, node, port;
	int up;
	uint16_t txn, pending;
	unsigned step, tries;
	uint64_t sent, next;
	uint8_t req[48];
	uint32_t req_len;
};

static struct qmi_client q_c[C_COUNT] = {
	[C_LOC] = { .name = "loc", .svc = 0x10 },
	[C_UIM] = { .name = "uim", .svc = 0x0b },
	[C_DMS] = { .name = "dms", .svc = 0x02 },
	[C_NAS] = { .name = "nas", .svc = 0x03 },
};

/* qcom,memshare in the phone's DTB; the 15 MiB diag client is not served. */
static struct {
	uint32_t client, max;
	uint64_t pa;
	uint32_t size;
} q_share[] = {
	{ 0, 0x200000, 0, 0 },          /* GPS */
	{ 2, 0x300000, 0, 0 },
};

struct gps_state {
	int have_fix;
	int32_t status;                 /* QMI LOC session status, -1 none */
	int64_t lat_e7, lon_e7, acc_cm, alt_cm;
	uint64_t utc_ms;
	unsigned used, seen, best_snr, reports;
	uint32_t engine;
};
static struct gps_state g_gps = { .status = -1 };

struct sim_state {
	int known;
	uint8_t card, error, app_type, app_state, pin1, pin1_left;
	uint8_t slots, slot_card[2], slot_error[2], slot_apps[2];
	int mode, reg;
	uint16_t mcc, mnc;
	uint8_t rat;                            /* 4 GSM, 5 UMTS, 8 LTE */
	int dbm;                                /* LTE RSRP, else RSSI; 0 none */
	char name[24];                          /* operator, as the network says */
	uint8_t aid_slot, aid_len, aid[16];     /* first application; not logged */
};
static struct sim_state g_sim = { .mode = -1, .reg = -1 };

static uint32_t q_gps, q_simlvl;
static int q_activated;
static int q_args;

static LCK_GRP_DECLARE(q_lck_grp, "lavender_qmi");
static LCK_MTX_DECLARE(q_lck, &q_lck_grp);

/* --- helpers -------------------------------------------------------------- */

static uint64_t
q_now_ms(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000000u;
}

static const uint8_t *
q_find(const uint8_t *d, uint32_t len, uint8_t type, uint32_t need)
{
	uint32_t o = QMI_HDR;

	while (o + 3 <= len) {
		uint32_t l = d[o + 1] | ((uint32_t)d[o + 2] << 8);

		if (l > len - o - 3) {
			break;
		}
		if (d[o] == type) {
			return l >= need ? d + o + 3 : NULL;
		}
		o += 3 + l;
	}
	return NULL;
}

static uint32_t
q_tlv_len(const uint8_t *v)
{
	return v[-2] | ((uint32_t)v[-1] << 8);
}

static uint32_t
q_u32(const uint8_t *d, uint32_t len, uint8_t type, uint32_t dflt)
{
	const uint8_t *v = q_find(d, len, type, 4);
	uint32_t x = dflt;

	if (v != NULL) {
		memcpy(&x, v, 4);
	}
	return x;
}

static void
q_put(uint8_t *b, uint32_t max, uint32_t *n, uint8_t type, const void *v,
    uint16_t len)
{
	if (*n + 3u + len > max) {
		return;
	}
	b[*n] = type;
	memcpy(b + *n + 1, &len, 2);
	memcpy(b + *n + 3, v, len);
	*n += 3u + len;
}

static void
q_head(uint8_t *b, uint32_t n, uint8_t type, uint16_t txn, uint16_t msg)
{
	uint16_t body = (uint16_t)(n - QMI_HDR);

	b[0] = type;
	memcpy(b + 1, &txn, 2);
	memcpy(b + 3, &msg, 2);
	memcpy(b + 5, &body, 2);
}

/*
 * value * scale from IEEE 754 bits, without FP registers (the kernel must not
 * use them). NaN, infinity and results over 2^62 give 0.
 */
static int64_t
q_fp(uint64_t bits, unsigned mbits, unsigned ebits, uint64_t scale)
{
	uint64_t frac = bits & ((1ull << mbits) - 1);
	uint32_t emax = (1u << ebits) - 1;
	uint32_t e = (uint32_t)(bits >> mbits) & emax;
	int neg = (int)((bits >> (mbits + ebits)) & 1);
	int shift = (int)e - (int)(emax >> 1) - (int)mbits;
	unsigned __int128 v;

	if (e == 0 || e == emax) {
		return 0;
	}
	v = (unsigned __int128)(frac | (1ull << mbits)) * scale;
	if (shift < 0) {
		if (shift < -120) {
			return 0;
		}
		v += (unsigned __int128)1 << (-shift - 1);
		v >>= -shift;
	} else {
		if (shift > 62 || (v >> (62 - shift)) != 0) {
			return 0;
		}
		v <<= shift;
	}
	if ((v >> 62) != 0) {
		return 0;
	}
	return neg ? -(int64_t)v : (int64_t)v;
}

static int
q_double_e7(const uint8_t *d, uint32_t len, uint8_t type, int64_t *out)
{
	const uint8_t *v = q_find(d, len, type, 8);
	uint64_t b;

	if (v == NULL) {
		return 0;
	}
	memcpy(&b, v, 8);
	*out = q_fp(b, 52, 11, 10000000u);
	return 1;
}

static int64_t
q_float_x100(const uint8_t *p)
{
	uint32_t b;

	memcpy(&b, p, 4);
	return q_fp(b, 23, 8, 100u);
}

/* --- memshare: the modem asks the AP for memory --------------------------- */

static void
ms_reply(uint32_t node, uint32_t port, uint16_t txn, uint16_t msg, uint8_t *b,
    uint32_t n)
{
	q_head(b, n, QMI_T_RESP, txn, msg);
	(void)lavender_wlan_qrtr_data(PORT_MEMSHARE, node, port, b, n);
}

static uint32_t
ms_alloc(uint32_t client, uint32_t bytes, uint64_t *pa)
{
	for (unsigned i = 0; i < sizeof(q_share) / sizeof(q_share[0]); i++) {
		if (q_share[i].client != client) {
			continue;
		}
		if (bytes == 0 || bytes > q_share[i].max) {
			break;
		}
		if (q_share[i].size == 0) {
			if (lavender_modem_share_alloc(q_share[i].max,
			    &q_share[i].pa) != 0) {
				break;
			}
			q_share[i].size = q_share[i].max;
		}
		*pa = q_share[i].pa;
		return bytes;
	}
	return 0;
}

static void
ms_rx(uint32_t node, uint32_t port, const uint8_t *d, uint32_t len)
{
	uint16_t txn, msg, res[2] = { 0, 0 };
	uint8_t b[48];
	uint32_t n = QMI_HDR, client, bytes, got;
	uint64_t pa = 0;

	if (len < QMI_HDR || d[0] != QMI_T_REQ) {
		return;
	}
	memcpy(&txn, d + 1, 2);
	memcpy(&msg, d + 3, 2);
	switch (msg) {
	case MS_QUERY:
		client = q_u32(d, len, 0x01, ~0u);
		bytes = 0;
		for (unsigned i = 0; i < sizeof(q_share) / sizeof(q_share[0]);
		    i++) {
			if (q_share[i].client == client) {
				bytes = q_share[i].max;
			}
		}
		q_put(b, sizeof(b), &n, 0x02, res, 4);
		q_put(b, sizeof(b), &n, 0x10, &bytes, 4);
		printf("SWEET QMI: memshare query client %u -> %x\n", client,
		    bytes);
		break;
	case MS_ALLOC_GEN: {
		uint32_t seq = q_u32(d, len, 0x04, 0);
		uint8_t list[13] = { 1 };

		bytes = q_u32(d, len, 0x01, 0);
		client = q_u32(d, len, 0x02, ~0u);
		got = ms_alloc(client, bytes, &pa);
		if (got == 0) {
			res[0] = 1;
			res[1] = QMI_ERR_NO_MEMORY;
		}
		q_put(b, sizeof(b), &n, 0x02, res, 4);
		q_put(b, sizeof(b), &n, 0x10, &seq, 4);
		if (got != 0) {
			memcpy(list + 1, &pa, 8);
			memcpy(list + 9, &got, 4);
			q_put(b, sizeof(b), &n, 0x11, list, sizeof(list));
		}
		printf("SWEET QMI: memshare alloc client %u %x bytes -> %s\n",
		    client, bytes, got != 0 ? "ok" : "refused");
		break;
	}
	case MS_ALLOC:                  /* old form: GPS only, u16 result */
		bytes = q_u32(d, len, 0x01, 0);
		got = ms_alloc(0, bytes, &pa);
		res[0] = got != 0 ? 0 : 1;
		q_put(b, sizeof(b), &n, 0x01, res, 2);
		if (got != 0) {
			q_put(b, sizeof(b), &n, 0x10, &pa, 8);
			q_put(b, sizeof(b), &n, 0x11, &got, 4);
		}
		printf("SWEET QMI: memshare old alloc %x bytes -> %s\n", bytes,
		    got != 0 ? "ok" : "refused");
		break;
	case MS_FREE:                   /* kept: the next request reuses it */
		q_put(b, sizeof(b), &n, 0x01, res, 2);
		break;
	case MS_FREE_GEN:
		q_put(b, sizeof(b), &n, 0x02, res, 4);
		break;
	default:
		printf("SWEET QMI: memshare message %x not supported\n", msg);
		return;
	}
	ms_reply(node, port, txn, msg, b, n);
}

/* --- requests ------------------------------------------------------------- */

static void
c_send(struct qmi_client *c, uint64_t now)
{
	(void)lavender_wlan_qrtr_data(PORT_CLIENT + (uint32_t)(c - q_c),
	    c->node, c->port, c->req, c->req_len);
	c->sent = now;
}

static void
c_request(struct qmi_client *c, uint16_t msg, uint32_t n, uint64_t now)
{
	if (++c->txn == 0) {
		c->txn = 1;
	}
	q_head(c->req, n, QMI_T_REQ, c->txn, msg);
	c->req_len = n;
	c->pending = msg;
	c->tries = 1;
	c_send(c, now);
}

static void
loc_next(struct qmi_client *c, uint64_t now)
{
	uint32_t n = QMI_HDR, v;
	uint8_t session = 1;

	switch (c->step) {
	case 0: {
		uint64_t mask = LOC_EV_POSITION | LOC_EV_SV | LOC_EV_ENGINE;

		q_put(c->req, sizeof(c->req), &n, 0x01, &mask, 8);
		c_request(c, LOC_REG_EVENTS, n, now);
		break;
	}
	case 1:
		v = 4;                          /* standalone, no network */
		q_put(c->req, sizeof(c->req), &n, 0x01, &v, 4);
		c_request(c, LOC_SET_MODE, n, now);
		break;
	case 2:
		v = 1;                          /* no lock */
		q_put(c->req, sizeof(c->req), &n, 0x01, &v, 4);
		c_request(c, LOC_SET_LOCK, n, now);
		break;
	case 3:
		q_put(c->req, sizeof(c->req), &n, 0x01, &session, 1);
		v = 1;                          /* periodic */
		q_put(c->req, sizeof(c->req), &n, 0x10, &v, 4);
		v = 1;                          /* intermediate reports on */
		q_put(c->req, sizeof(c->req), &n, 0x12, &v, 4);
		v = 1000;                       /* ms */
		q_put(c->req, sizeof(c->req), &n, 0x13, &v, 4);
		c_request(c, LOC_START, n, now);
		break;
	default:
		c->next = ~0ull;
		break;
	}
}

static void
uim_next(struct qmi_client *c, uint64_t now)
{
	uint32_t n = QMI_HDR, mask = 1;

	if (c->step == 0) {
		q_put(c->req, sizeof(c->req), &n, 0x01, &mask, 4);
		c_request(c, UIM_REG_EVENTS, n, now);
	} else if (q_simlvl >= 2 && !q_activated && g_sim.mode == 0 &&
	    g_sim.app_state == 1 && (g_sim.app_type == 1 ||
	    g_sim.app_type == 2) && g_sim.aid_len != 0) {
		/*
		 * The application stays "detected" until somebody starts the
		 * primary provisioning session (Android's RIL does). Once.
		 */
		uint8_t session[2] = { 0, 1 }, app[2 + sizeof(g_sim.aid)];

		app[0] = g_sim.aid_slot;
		app[1] = g_sim.aid_len;
		memcpy(app + 2, g_sim.aid, g_sim.aid_len);
		q_put(c->req, sizeof(c->req), &n, 0x01, session, 2);
		q_put(c->req, sizeof(c->req), &n, 0x10, app,
		    (uint16_t)(2 + g_sim.aid_len));
		q_activated = 1;
		printf("SWEET SIM: activating the application in slot %u\n",
		    g_sim.aid_slot);
		c_request(c, UIM_CHANGE_SESSION, n, now);
	} else {
		c_request(c, UIM_CARD_STATUS, n, now);
	}
}

static void
dms_next(struct qmi_client *c, uint64_t now)
{
	uint32_t n = QMI_HDR;
	uint8_t online = 0;

	if (c->step == 1 && q_simlvl >= 2 && g_sim.mode != 0) {
		printf("SWEET SIM: setting the modem online\n");
		q_put(c->req, sizeof(c->req), &n, 0x01, &online, 1);
		c_request(c, DMS_SET_MODE, n, now);
		return;
	}
	c_request(c, DMS_GET_MODE, n, now);
}

static void
c_next(struct qmi_client *c, uint64_t now)
{
	switch (c - q_c) {
	case C_LOC: loc_next(c, now); break;
	case C_UIM: uim_next(c, now); break;
	case C_DMS: dms_next(c, now); break;
	case C_NAS:
		c_request(c, (c->step & 1) ? NAS_SIGNAL : NAS_SERVING, QMI_HDR,
		    now);
		break;
	default: break;
	}
}

/* After a reply (or giving up): which step comes next, and when. */
static void
c_advance(struct qmi_client *c, uint64_t now)
{
	c->pending = 0;
	c->step++;
	switch (c - q_c) {
	case C_LOC: c->next = now; break;
	case C_UIM: c->next = c->step == 1 ? now : now + 15000; break;
	case C_DMS: c->next = c->step <= 2 ? now + 1000 : now + 5000; break;
	default:    c->next = now + 5000; break;
	}
}

/* --- GPS ------------------------------------------------------------------ */

static void
loc_position(const uint8_t *d, uint32_t len)
{
	struct gps_state g;
	const uint8_t *v;
	int64_t lat = 0, lon = 0;
	int32_t status = (int32_t)q_u32(d, len, 0x01, ~0u);
	int changed;

	lck_mtx_lock(&q_lck);
	changed = status != g_gps.status;
	g_gps.status = status;
	g_gps.reports++;
	if (q_double_e7(d, len, 0x10, &lat) && q_double_e7(d, len, 0x11, &lon) &&
	    (status == 0 || status == 1)) {
		changed |= !g_gps.have_fix;
		g_gps.have_fix = 1;
		g_gps.lat_e7 = lat;
		g_gps.lon_e7 = lon;
		v = q_find(d, len, 0x12, 4);
		g_gps.acc_cm = v != NULL ? q_float_x100(v) : -1;
		v = q_find(d, len, 0x1b, 4);
		g_gps.alt_cm = v != NULL ? q_float_x100(v) : 0;
	} else {
		changed |= g_gps.have_fix;
		g_gps.have_fix = 0;
	}
	v = q_find(d, len, 0x25, 8);
	if (v != NULL) {
		memcpy(&g_gps.utc_ms, v, 8);
	}
	v = q_find(d, len, 0x2c, 1);
	g_gps.used = v != NULL ? v[0] : 0;
	g = g_gps;
	lck_mtx_unlock(&q_lck);

	if (changed || g.reports <= 3 || (g.reports % 30) == 0) {
		printf("SWEET GPS: report %u status %d %s, accuracy %lld m, "
		    "%u satellites used, utc %s\n", g.reports, g.status,
		    g.have_fix ? "POSITION" : "no position",
		    g.have_fix ? (long long)(g.acc_cm / 100) : -1ll, g.used,
		    g.utc_ms != 0 ? "yes" : "no");
	}
}

#define SV_SIZE 28u

static void
loc_satellites(const uint8_t *d, uint32_t len)
{
	const uint8_t *v = q_find(d, len, 0x10, 1);
	unsigned cnt, seen = 0, best = 0;
	static unsigned last_seen = ~0u, n_msgs;

	if (v == NULL) {
		return;
	}
	cnt = MIN((uint32_t)v[0], (q_tlv_len(v) - 1) / SV_SIZE);
	for (unsigned i = 0; i < cnt; i++) {
		int64_t snr = q_float_x100(v + 1 + i * SV_SIZE + 24) / 100;

		if (snr > 0 && snr < 100) {
			seen++;
			best = MAX(best, (unsigned)snr);
		}
	}
	lck_mtx_lock(&q_lck);
	g_gps.seen = seen;
	g_gps.best_snr = best;
	lck_mtx_unlock(&q_lck);
	if (seen != last_seen || (++n_msgs % 30) == 0) {
		last_seen = seen;
		printf("SWEET GPS: %u satellites heard (best %u dB-Hz, %u "
		    "listed)\n", seen, best, cnt);
	}
}

/* --- SIM ------------------------------------------------------------------ */

static const char *
sim_app_state(uint8_t s)
{
	static const char *n[] = { "unknown", "detected", "PIN required",
		"PUK required", "personalization", "PIN blocked", "illegal",
		"READY" };

	return s < sizeof(n) / sizeof(n[0]) ? n[s] : "?";
}

/*
 * The first application of the first present card. Layout: 4 x u16 indexes,
 * u8 cards; card: 5 x u8, u8 apps; app: 6 x u8, u8 AID length, AID, 7 x u8.
 */
static int
sim_parse(const uint8_t *v, uint32_t len, struct sim_state *s)
{
	uint32_t o = 9;
	unsigned cards;

	if (len < o) {
		return 0;
	}
	cards = v[8];
	s->card = 0;
	s->error = s->app_type = s->app_state = s->pin1 = s->pin1_left = 0;
	s->slots = (uint8_t)cards;
	s->aid_slot = s->aid_len = 0;
	memset(s->slot_card, 0, sizeof(s->slot_card));
	memset(s->slot_error, 0, sizeof(s->slot_error));
	memset(s->slot_apps, 0, sizeof(s->slot_apps));
	for (unsigned c = 0; c < cards; c++) {
		unsigned apps;
		uint8_t card;

		if (len - o < 6) {
			return 0;
		}
		card = v[o];
		apps = v[o + 5];
		if (c < 2) {
			s->slot_card[c] = card;
			s->slot_error[c] = v[o + 4];
			s->slot_apps[c] = (uint8_t)apps;
		}
		if (s->card != 1) {
			s->card = card;
			s->error = v[o + 4];
		}
		o += 6;
		for (unsigned a = 0; a < apps; a++) {
			uint32_t aid;

			if (len - o < 7) {
				return 0;
			}
			aid = v[o + 6];
			if (len - o < 7 + aid + 7) {
				return 0;
			}
			if (card == 1 && s->app_type == 0) {
				s->app_type = v[o];
				s->app_state = v[o + 1];
				s->pin1 = v[o + 7 + aid + 1];
				s->pin1_left = v[o + 7 + aid + 2];
				if (aid != 0 && aid <= sizeof(s->aid)) {
					s->aid_slot = (uint8_t)(c + 1);
					s->aid_len = (uint8_t)aid;
					memcpy(s->aid, v + o + 7, aid);
				}
			}
			o += 7 + aid + 7;
		}
	}
	s->known = 1;
	return 1;
}

static void
sim_status(const uint8_t *d, uint32_t len)
{
	const uint8_t *v = q_find(d, len, 0x10, 9);
	struct sim_state s = g_sim;

	if (v == NULL || !sim_parse(v, q_tlv_len(v), &s)) {
		printf("SWEET SIM: card status not understood (%u bytes)\n",
		    len);
		return;
	}
	if (g_sim.known && s.card == g_sim.card && s.error == g_sim.error &&
	    s.app_type == g_sim.app_type && s.app_state == g_sim.app_state &&
	    s.slots == g_sim.slots &&
	    memcmp(s.slot_card, g_sim.slot_card, sizeof(s.slot_card)) == 0 &&
	    memcmp(s.slot_error, g_sim.slot_error, sizeof(s.slot_error)) == 0) {
		return;
	}
	lck_mtx_lock(&q_lck);
	g_sim = s;
	lck_mtx_unlock(&q_lck);
	for (unsigned i = 0; i < s.slots && i < 2; i++) {
		printf("SWEET SIM: slot %u of %u: card state %u, error %u, "
		    "%u applications\n", i + 1, s.slots, s.slot_card[i],
		    s.slot_error[i], s.slot_apps[i]);
	}
	printf("SWEET SIM: card %s (error %u), application type %u %s, PIN "
	    "state %u, %u tries left\n", s.card == 1 ? "PRESENT" :
	    s.card == 0 ? "absent" : "error", s.error, s.app_type,
	    sim_app_state(s.app_state), s.pin1, s.pin1_left);
}

static void
sim_mode(const uint8_t *d, uint32_t len)
{
	const uint8_t *v = q_find(d, len, 0x01, 1);

	if (v != NULL && g_sim.mode != v[0]) {
		g_sim.mode = v[0];
		printf("SWEET SIM: modem mode %u%s\n", v[0],
		    v[0] == 0 ? " (online)" : v[0] == 1 ? " (low power)" :
		    v[0] == 3 ? " (offline)" : v[0] == 4 ? " (resetting)" :
		    v[0] == 5 ? " (shutting down)" : "");
	}
}

static void
sim_network(const uint8_t *d, uint32_t len)
{
	const uint8_t *v = q_find(d, len, 0x01, 1);
	uint16_t plmn[2] = { 0, 0 };
	int reg;

	if (v == NULL) {
		return;
	}
	reg = v[0];
	/* registration, CS, PS, network, then the list of radios */
	if (q_tlv_len(v) >= 6 && v[4] != 0) {
		g_sim.rat = v[5];
	}
	v = q_find(d, len, 0x12, 5);
	if (v != NULL) {
		unsigned k = 0, l = v[4];

		if (l > (unsigned)q_tlv_len(v) - 5) {
			l = q_tlv_len(v) - 5;
		}
		lck_mtx_lock(&q_lck);
		for (unsigned i = 0; i < l && k + 1 < sizeof(g_sim.name); i++) {
			if (v[5 + i] >= 0x20 && v[5 + i] < 0x7f) {
				g_sim.name[k++] = (char)v[5 + i];
			}
		}
		g_sim.name[k] = '\0';
		lck_mtx_unlock(&q_lck);
	}
	v = q_find(d, len, 0x12, 4);
	if (v != NULL) {
		memcpy(plmn, v, 4);
	}
	if (reg == g_sim.reg && plmn[0] == g_sim.mcc && plmn[1] == g_sim.mnc) {
		return;
	}
	lck_mtx_lock(&q_lck);
	g_sim.reg = reg;
	g_sim.mcc = plmn[0];
	g_sim.mnc = plmn[1];
	lck_mtx_unlock(&q_lck);
	printf("SWEET SIM: network %s, operator %u-%u\n", reg == 1 ?
	    "REGISTERED" : reg == 2 ? "searching" : reg == 3 ? "denied" :
	    "not registered", plmn[0], plmn[1]);
}

static void
sim_signal(const uint8_t *d, uint32_t len)
{
	const uint8_t *v;
	int dbm = 0;

	if ((v = q_find(d, len, 0x14, 6)) != NULL) {            /* LTE */
		dbm = (int16_t)(v[2] | (v[3] << 8));
	} else if ((v = q_find(d, len, 0x13, 3)) != NULL) {     /* WCDMA */
		dbm = (int8_t)v[0];
	} else if ((v = q_find(d, len, 0x12, 1)) != NULL) {     /* GSM */
		dbm = (int8_t)v[0];
	}
	lck_mtx_lock(&q_lck);
	g_sim.dbm = dbm < 0 && dbm > -150 ? dbm : 0;
	lck_mtx_unlock(&q_lck);
}

/* --- entry points --------------------------------------------------------- */

int
lavender_qmi_on(void)
{
	if (!q_args) {
		(void)PE_parse_boot_argn("lavgps", &q_gps, sizeof(q_gps));
		(void)PE_parse_boot_argn("lavsim", &q_simlvl,
		    sizeof(q_simlvl));
		q_args = 1;
	}
	return q_gps != 0 || q_simlvl != 0;
}

int
lavender_qmi_memshare_port(uint32_t *port)
{
	*port = PORT_MEMSHARE;
	return lavender_qmi_on() && q_gps != 0;
}

void
lavender_qmi_service(uint32_t svc, uint32_t inst, uint32_t node, uint32_t port)
{
	if (!lavender_qmi_on()) {
		return;
	}
	for (unsigned i = 0; i < C_COUNT; i++) {
		struct qmi_client *c = &q_c[i];

		if (c->svc != svc || (i == C_LOC && q_gps == 0) ||
		    (i != C_LOC && i != C_DMS && q_simlvl == 0) ||
		    (i == C_NAS && q_simlvl < 2) ||
		    (c->up && c->node == node && c->port == port)) {
			continue;
		}
		c->node = node;
		c->port = port;
		c->up = 1;
		c->step = 0;
		c->pending = 0;
		c->next = q_now_ms() + 500;
		printf("SWEET QMI: %s service up (instance %x)\n", c->name,
		    inst);
	}
}

int
lavender_qmi_rx(uint32_t node, uint32_t port, uint32_t dst_port,
    const uint8_t *d, uint32_t len)
{
	struct qmi_client *c;
	uint16_t txn, msg;

	if (dst_port == PORT_MEMSHARE) {
		ms_rx(node, port, d, len);
		return 1;
	}
	if (dst_port < PORT_CLIENT || dst_port >= PORT_CLIENT + C_COUNT) {
		return 0;
	}
	c = &q_c[dst_port - PORT_CLIENT];
	if (!c->up || node != c->node || port != c->port || len < QMI_HDR) {
		return 1;
	}
	memcpy(&txn, d + 1, 2);
	memcpy(&msg, d + 3, 2);
	if (d[0] == QMI_T_IND) {
		if (c == &q_c[C_LOC]) {
			if (msg == LOC_POSITION) {
				loc_position(d, len);
			} else if (msg == LOC_SV_INFO) {
				loc_satellites(d, len);
			} else if (msg == LOC_ENGINE) {
				g_gps.engine = q_u32(d, len, 0x01, 0);
				printf("SWEET GPS: engine %s\n",
				    g_gps.engine == 1 ? "ON" : "off");
			} else {
				printf("SWEET GPS: indication %x status %u\n",
				    msg, q_u32(d, len, 0x01, ~0u));
			}
		} else if (c == &q_c[C_UIM] && msg == UIM_CARD_IND) {
			sim_status(d, len);
		}
		return 1;
	}
	if (d[0] != QMI_T_RESP || msg != c->pending || txn != c->txn) {
		return 1;
	}
	{
		uint16_t r[2] = { 1, 0 };
		const uint8_t *v = q_find(d, len, 0x02, 4);

		if (v != NULL) {
			memcpy(r, v, 4);
		}
		if (r[0] != 0) {
			printf("SWEET QMI: %s request %x failed, error %u\n",
			    c->name, msg, r[1]);
		} else if (c == &q_c[C_LOC]) {
			printf("SWEET GPS: request %x accepted%s\n", msg,
			    msg == LOC_START ? ", session STARTED" : "");
		} else if (c == &q_c[C_UIM] && msg == UIM_CARD_STATUS) {
			sim_status(d, len);
		} else if (c == &q_c[C_UIM] && msg == UIM_CHANGE_SESSION) {
			printf("SWEET SIM: activation accepted\n");
		} else if (c == &q_c[C_DMS] && msg == DMS_GET_MODE) {
			sim_mode(d, len);
		} else if (c == &q_c[C_NAS] && msg == NAS_SIGNAL) {
			sim_signal(d, len);
		} else if (c == &q_c[C_NAS]) {
			sim_network(d, len);
		}
	}
	c_advance(c, q_now_ms());
	return 1;
}

void
lavender_qmi_tick(void)
{
	uint64_t now;

	if (!lavender_qmi_on()) {
		return;
	}
	now = q_now_ms();
	for (unsigned i = 0; i < C_COUNT; i++) {
		struct qmi_client *c = &q_c[i];

		if (!c->up) {
			continue;
		}
		if (c->pending != 0) {
			if (now - c->sent < REPLY_MS) {
				continue;
			}
			if (c->tries < MAX_TRIES) {
				c->tries++;
				c_send(c, now);
				continue;
			}
			printf("SWEET QMI: %s request %x got no answer\n",
			    c->name, c->pending);
			c_advance(c, now);
		} else if (now >= c->next) {
			c_next(c, now);
		}
	}
}

/* --- sysctls -------------------------------------------------------------- */

static void
q_e7(char *b, size_t n, int64_t v)
{
	uint64_t a = v < 0 ? (uint64_t)-v : (uint64_t)v;

	(void)snprintf(b, n, "%s%llu.%07llu", v < 0 ? "-" : "",
	    (unsigned long long)(a / 10000000u),
	    (unsigned long long)(a % 10000000u));
}

static int
q_gps_text(char *b, size_t n)
{
	struct gps_state g;
	char lat[24], lon[24];

	lck_mtx_lock(&q_lck);
	g = g_gps;
	lck_mtx_unlock(&q_lck);
	q_e7(lat, sizeof(lat), g.lat_e7);
	q_e7(lon, sizeof(lon), g.lon_e7);
	return snprintf(b, n, "fix=%d status=%d lat=%s lon=%s acc_cm=%lld "
	    "alt_cm=%lld utc_ms=%llu used=%u seen=%u snr=%u reports=%u",
	    g.have_fix, g.status, g.have_fix ? lat : "0", g.have_fix ? lon :
	    "0", (long long)g.acc_cm, (long long)g.alt_cm,
	    (unsigned long long)g.utc_ms, g.used, g.seen, g.best_snr,
	    g.reports);
}

static int
q_sim_text(char *b, size_t n)
{
	struct sim_state s;

	lck_mtx_lock(&q_lck);
	s = g_sim;
	lck_mtx_unlock(&q_lck);
	return snprintf(b, n, "known=%d card=%u error=%u app=%u state=%u "
	    "pin1=%u pin1_left=%u mode=%d reg=%d mcc=%u mnc=%u rat=%u "
	    "dbm=%d name=%s", s.known,
	    s.card, s.error, s.app_type, s.app_state, s.pin1, s.pin1_left,
	    s.mode, s.reg, s.mcc, s.mnc, s.rat, s.dbm, s.name);
}

#ifndef LAV_QMI_HOST_TEST
static int
q_sysctl SYSCTL_HANDLER_ARGS
{
	char b[256];

	(void)oidp;
	(void)arg1;
	if (kauth_cred_issuser(kauth_cred_get()) == 0) {
		return EPERM;
	}
	if (arg2 == 0) {
		(void)q_gps_text(b, sizeof(b));
	} else {
		(void)q_sim_text(b, sizeof(b));
	}
	return SYSCTL_OUT(req, b, strlen(b) + 1);
}

SYSCTL_PROC(_debug, OID_AUTO, lav_gps, CTLTYPE_STRING | CTLFLAG_RD |
    CTLFLAG_LOCKED, 0, 0, q_sysctl, "A", "lavender GPS state (root only)");
SYSCTL_PROC(_debug, OID_AUTO, lav_sim, CTLTYPE_STRING | CTLFLAG_RD |
    CTLFLAG_LOCKED, 0, 1, q_sysctl, "A", "lavender SIM state (root only)");
#endif

#endif /* ARM64_BOARD_CONFIG_LAVENDER */
