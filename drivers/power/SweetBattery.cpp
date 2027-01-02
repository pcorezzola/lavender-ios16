/*
 * Built-in iOS battery bring-up service. Default: 100%, AC, not charging.
 * sweetbattery=1: read-only PM6150 polling every 30 seconds; voltage-derived
 * SOC is an UNCALIBRATED estimate, not a replacement for the Linux QG algo.
 * See report.md for binary evidence, register provenance and integration.
 */
#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <device/device_types.h> /* io_buf_ptr_t for private OSKext headers */
#include <IOKit/IOLib.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/pwr_mgt/IOPMPowerSource.h>
#include <libkern/c++/OSCollectionIterator.h>
#include <pexpert/pexpert.h>
/* bsd/dev/sweet_spmi.c */
extern "C" int sweet_spmi_init(void);
extern "C" int sweet_spmi_read(unsigned sid, unsigned addr, uint8_t *out);
#if defined(ARM64_BOARD_CONFIG_LAVENDER)
extern "C" int sweet_spmi_lavender_read(unsigned sid, unsigned addr, uint8_t *out);
extern "C" int sweet_spmi_lavender_write(unsigned sid, unsigned addr, uint8_t val);
#endif
/* bsd/dev/sweet_i2c1.c: topaz battery bus (QUP0 SE1) */
extern "C" int sweet_i2c1_init(void);
extern "C" int sweet_cpufreq_max(void);    /* bsd/dev/sweet_cpufreq.c */
extern "C" int sweet_i2c1_read(uint8_t addr, uint8_t reg, uint8_t *buf, unsigned len);

class SweetBattery : public IOPMPowerSource {
	OSDeclareDefaultStructors(SweetBattery);
public:
	bool init(OSDictionary *dictionary = NULL) APPLE_KEXT_OVERRIDE;
	bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	void stop(IOService *provider) APPLE_KEXT_OVERRIDE;
	void free(void) APPLE_KEXT_OVERRIDE;
private:
	IOWorkLoop *fLoop;
	IOTimerEventSource *fTimer;
	bool fTimerAdded, fRunning, fReal;
	int fLastMode;
	void putNumber(const char *key, UInt32 value);
	void putBool(const char *key, bool value);
	void publish(unsigned percent, unsigned mv, int ma, bool external,
	    bool capable, bool charging, bool full, bool measured, bool currentValid);
	void poll(void);
	bool pollTopaz(void);
#if defined(ARM64_BOARD_CONFIG_LAVENDER)
	bool pollLavender(void);
#endif
	static void timerFired(OSObject *owner, IOTimerEventSource *sender);
	static IOReturn stopPolling(OSObject *owner, void *, void *, void *, void *);
	static bool readWord(unsigned address, uint16_t *value, unsigned sid = 0);
	static unsigned estimatePercent(unsigned mv);
};
OSDefineMetaClassAndStructors(SweetBattery, IOPMPowerSource);

bool
SweetBattery::init(OSDictionary *dictionary)
{
	/* IOCatalogue calls init(dictionary). This XNU's IOPMPowerSource only
	 * overrides init(void): explicitly run it to allocate its PS dictionary
	 * and symbols, then copy the matching personality into the registry. */
	if (!IOPMPowerSource::init()) {
		return false;
	}
	fLoop = NULL;
	fTimer = NULL;
	fTimerAdded = fRunning = fReal = false;
	if (dictionary) {
		OSCollectionIterator *it = OSCollectionIterator::withCollection(dictionary);
		if (!it) {
			return false;
		}
		OSObject *object;
		bool ok = true;
		while ((object = it->getNextObject())) {
			const OSSymbol *key = OSDynamicCast(OSSymbol, object);
			if (!key || !setProperty(key, dictionary->getObject(key))) {
				ok = false;
				break;
			}
		}
		it->release();
		if (!ok) {
			return false;
		}
	}
	fLastMode = -1;
	return true;
}

void
SweetBattery::putNumber(const char *key, UInt32 value)
{
	const OSSymbol *symbol = OSSymbol::withCString(key);
	OSNumber *number = OSNumber::withNumber(value, 32);
	if (symbol && number) {
		setPSProperty(symbol, number);
	}
	OSSafeReleaseNULL(number);
	OSSafeReleaseNULL(symbol);
}

void
SweetBattery::putBool(const char *key, bool value)
{
	const OSSymbol *symbol = OSSymbol::withCString(key);
	if (symbol) {
		setPSProperty(symbol, value ? kOSBooleanTrue : kOSBooleanFalse);
		symbol->release();
	}
}

void
SweetBattery::publish(unsigned percent, unsigned mv, int ma, bool external,
    bool capable, bool charging, bool full, bool measured, bool currentValid)
{
	/* Use consistent mAh units (lavender DT=4000, topaz DT=5020). powerd computes C*100/M. */
#if defined(ARM64_BOARD_CONFIG_LAVENDER)
	const unsigned designCapacity = 4000u;
#else
	const unsigned designCapacity = 5020u;
#endif
	const unsigned capacity = (designCapacity * percent + 50u) / 100u;
	setBatteryInstalled(true);
	setCurrentCapacity(capacity);
	setMaxCapacity(designCapacity);
	setExternalConnected(external);
	setExternalChargeCapable(capable);
	setIsCharging(charging);
	setAtWarnLevel(false);
	/* An uncalibrated voltage curve must not assert a critical shutdown. */
	setAtCriticalLevel(false);
	setVoltage(mv);
	setAmperage(ma);
	setTimeRemaining(-1); /* Unknown; never publish zero minutes on error. */
	setCycleCount(0);     /* Placeholder: cycle learning is not implemented. */
	putBool("FullyCharged", full);
	putBool("AppleRawExternalConnected", external);
	putNumber("AppleRawCurrentCapacity", capacity);
	putNumber("AppleRawMaxCapacity", designCapacity);
	putNumber("DesignCapacity", designCapacity);
	putNumber("InstantAmperage", (UInt32)ma);
	/* iOS battery convention: centidegrees C; fixed 25 C, NOT measured. */
	putNumber("Temperature", 2500);
	putBool("SweetBatteryHardwareSampleValid", measured);
	putBool("SweetBatteryCurrentValid", currentValid);
#if defined(ARM64_BOARD_CONFIG_LAVENDER)
	putBool("SweetBatterySOCEstimated", false);
#else
	putBool("SweetBatterySOCEstimated", measured);
#endif
	putBool("SweetBatteryTemperatureEstimated", true);
	putBool("SweetBatteryFallback", !measured);
	putNumber("SweetBatteryPercent", percent);

	/* IOPMCopyBatteryInfo's per-source compatibility dictionary. */
	OSDictionary *legacy = OSDictionary::withCapacity(7);
	if (legacy) {
		const char *keys[] = {kIOBatteryCurrentChargeKey, kIOBatteryCapacityKey,
		    kIOBatteryVoltageKey, kIOBatteryAmperageKey, kIOBatteryCycleCountKey,
		    kIOBatteryFlagsKey};
		UInt32 values[] = {capacity, designCapacity, mv, (UInt32)ma, 0,
		    (UInt32)(kIOBatteryInstalled | (external ? kIOBatteryChargerConnect : 0) |
		    (charging ? kIOBatteryCharge : 0))};
		for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); ++i) {
			OSNumber *number = OSNumber::withNumber(values[i], 32);
			if (number) {
				legacy->setObject(keys[i], number);
				number->release();
			}
		}
		setLegacyIOBatteryInfo(legacy);
		legacy->release();
	}
	updateStatus(); /* Flush PS properties and send 0xe0024100 on change. */
	int mode = measured ? 1 : 0;
	if (mode != fLastMode) {
		IOLog("SWEET BATTERY: %s, %u%% %umV external=%d charging=%d\n",
#if defined(ARM64_BOARD_CONFIG_LAVENDER)
		    measured ? "PM660 FG SOC" : "static fallback",
#else
		    measured ? "PM6150 / estimated SOC" : "static fallback",
#endif
		    percent, mv, external, charging);
		fLastMode = mode;
	}
}

/* Keep the proven single-byte observer command. Read two matching whole
 * words to reject most torn ADC samples without writing the QG HOLD bit.
 * This is a bounded consistency check, not a hardware snapshot guarantee. */
bool
SweetBattery::readWord(unsigned address, uint16_t *value, unsigned sid)
{
	uint16_t previous = 0;
	for (unsigned attempt = 0; attempt < 4; ++attempt) {
		uint8_t lo, hi;
#if defined(ARM64_BOARD_CONFIG_LAVENDER)
		int rlo = sweet_spmi_lavender_read(sid, address, &lo);
		int rhi = rlo ? rlo : sweet_spmi_lavender_read(sid, address + 1, &hi);
#else
		int rlo = sweet_spmi_read(sid, address, &lo);
		int rhi = rlo ? rlo : sweet_spmi_read(sid, address + 1, &hi);
#endif
		if (rlo || rhi) {
			return false;
		}
		uint16_t next = (uint16_t)((unsigned)lo | ((unsigned)hi << 8));
		if (attempt && next == previous) {
			*value = next;
			return true;
		}
		previous = next;
	}
	return false;
}

unsigned
SweetBattery::estimatePercent(unsigned mv)
{
	/* Generic single-cell curve, intentionally NOT advertised as QG SOC.
	 * Load sag, temperature, aging and charging introduce large errors. */
	static const unsigned volts[] = {3400, 3500, 3600, 3700, 3800, 3900,
	    4000, 4100, 4200, 4350};
	static const unsigned soc[] = {1, 5, 10, 20, 40, 60, 75, 85, 93, 100};
	if (mv <= volts[0]) {
		return soc[0];
	}
	for (unsigned i = 1; i < sizeof(volts) / sizeof(volts[0]); ++i) {
		if (mv < volts[i]) {
			return soc[i - 1] + (mv - volts[i - 1]) * (soc[i] - soc[i - 1]) /
			       (volts[i] - volts[i - 1]);
		}
	}
	return 100;
}

/*
 * topaz (MakrSas/topaz-woa TopazBattery gauge.c): SM5602 fuel gauge at 0x71
 * (16-bit little-endian words) and the bq25890-map charger at 0x6a, REG0B.
 * Read-only: nothing is written to either chip; charging runs in hardware.
 */
bool
SweetBattery::pollTopaz(void)
{
	uint8_t w[2], st = 0;
	uint16_t soc, volt, cur, full;
	if (sweet_i2c1_read(0x71, 0x05, w, 2)) {
		return false;
	}
	soc = (uint16_t)(w[0] | w[1] << 8);
	if (sweet_i2c1_read(0x71, 0x07, w, 2)) {
		return false;
	}
	volt = (uint16_t)(w[0] | w[1] << 8);
	if (sweet_i2c1_read(0x71, 0x08, w, 2)) {
		return false;
	}
	cur = (uint16_t)(w[0] | w[1] << 8);
	bool fullOk = sweet_i2c1_read(0x71, 0x62, w, 2) == 0;
	full = fullOk ? (uint16_t)(w[0] | w[1] << 8) : 0;
	bool chgOk = sweet_i2c1_read(0x6a, 0x0b, &st, 1) == 0;

	unsigned percent = (soc & 0x8000u) ? 0 : ((soc >> 8) & 0x7fu);
	unsigned mv = 1800u * (volt & 0x7fffu) / 19622u + 2700u;
	int ma = (int)((cur & 0x7fffu) * 1000u / 4088u * 2u);
	if (cur & 0x8000u) {
		ma = -ma;               /* bit 15: discharging */
	}
	unsigned fullMah = (full & 0x7fffu) * 1000u / 2048u;
	if (percent > 100 || mv < 2800 || mv > 4600) {
		return false;
	}
	unsigned vbus = (st >> 5) & 7u, chrg = (st >> 3) & 3u;
	bool external = chgOk && vbus >= 1 && vbus <= 6 && (st & 4u);
	bool charging = external && (chrg == 1 || chrg == 2);
	bool done = external && chrg == 3;
	publish(done ? 100 : percent, mv, ma, external, external, charging, done, true, true);
	static unsigned logs;
	if (logs++ % 20 == 0) {
		IOLog("SWEET BATTERY: topaz %u%% %umV %dmA full=%umAh chg=%#x external=%d charging=%d\n",
		    percent, mv, ma, fullMah, st, external, charging);
	}
	return true;
}

#if defined(ARM64_BOARD_CONFIG_LAVENDER)
/*
 * lavender (SDM660): PM660 (SID 0) FG Gen3 + SMB2 charger, read-only over
 * the existing SPMI arbiter v3 observer path (sweet_spmi_lavender_read).
 * Register map matches Linux qpnp-fg-gen3.c / smb-reg.h and lavender_dtb.bin:
 *   0x4009: BATT_SOC_FG_MONOTONIC_SOC (0..255)
 *   0x41a0: BATT_INFO_VBATT_LSB/MSB (122.070 uV/bit)
 *   0x41a2: BATT_INFO_IBATT_LSB/MSB (488.281 uA/bit, signed; + = discharging)
 *   0x1310: USBIN_INT_RT_STS_REG (bit 4 = USBIN_PLUGIN_RT_STS)
 *   0x1006: BATTERY_CHARGER_STATUS_1_REG (bits 2:0: 1..4 charging, 5 full)
 */
bool
SweetBattery::pollLavender(void)
{
	const unsigned sid = 0;
	uint8_t msoc = 0, msoc2 = 1, usb = 0, charger = 0;
	uint16_t rawVoltage = 0, rawCurrent = 0;
	static unsigned logs, lastPct = 999;
	static int lastExt = -1, lastChg = -1, lastFull = -1;
	int rMsoc = -1, rVolt = -1, rUsb = -1, rChgr = -1;

	/* Two matching reads of monotonic SOC, as fg_get_msoc_raw(). */
	for (unsigned i = 0; i < 5; ++i) {
		rMsoc = sweet_spmi_lavender_read(sid, 0x4009, &msoc);
		if (rMsoc) {
			break;
		}
		rMsoc = sweet_spmi_lavender_read(sid, 0x4009, &msoc2);
		if (rMsoc || msoc == msoc2) {
			break;
		}
	}
	bool ok = (rMsoc == 0 && msoc == msoc2);
	if (ok) {
		rVolt = readWord(0x41a0, &rawVoltage, sid) ? 0 : -1;
		ok = (rVolt == 0);
	}
	if (ok) {
		rUsb = sweet_spmi_lavender_read(sid, 0x1310, &usb);
		ok = (rUsb == 0);
	}
	if (ok) {
		rChgr = sweet_spmi_lavender_read(sid, 0x1006, &charger);
		ok = (rChgr == 0);
	}
	unsigned mv = ok ? (unsigned)(((uint64_t)rawVoltage * 122070u) / 1000000u) : 0;
	if (!ok || mv < 2800 || mv > 4600) {
		if (logs++ % 6 == 0) {
			IOLog("SWEET BATTERY: lavender read fail rMsoc=%d rVolt=%d rUsb=%d rChgr=%d "
			    "msoc=%u/%u rawV=0x%04x(%umV) usb=0x%02x chgr=0x%02x\n",
			    rMsoc, rVolt, rUsb, rChgr, msoc, msoc2, rawVoltage, mv, usb, charger);
		}
		return false;
	}
	unsigned percent = msoc == 255 ? 100 : msoc == 0 ? 0 :
	    ((unsigned)(msoc - 1) * 98u + 252u) / 253u + 1u;
	bool external = (usb & 0x10u) != 0;
	unsigned state = charger & 7u;
	bool charging = external && state >= 1 && state <= 4;
	bool full = external && state == 5;
	int ma = 0;
	bool currentValid = readWord(0x41a2, &rawCurrent, sid);
	if (currentValid) {
		int signedRaw = (rawCurrent & 0x8000u) ? (int)rawCurrent - 65536 : (int)rawCurrent;
		/* FG: positive = discharging; IOPMPowerSource: positive = charging, mA. */
		ma = (int)(-((int64_t)signedRaw * 488281) / 1000000);
	}
	unsigned pubPct = full ? 100 : percent;
	publish(pubPct, mv, ma, external, external, charging, full, true, currentValid);
	if (logs++ % 6 == 0 || pubPct != lastPct ||
	    (int)external != lastExt || (int)charging != lastChg || (int)full != lastFull) {
		IOLog("SWEET BATTERY: lavender %u%% %umV %dmA ext=%d chg=%d full=%d "
		    "(msoc=%u rawV=0x%04x rawI=0x%04x usb=0x%02x chgr=0x%02x)\n",
		    pubPct, mv, ma, external, charging, full,
		    msoc, rawVoltage, rawCurrent, usb, charger);
		lastPct = pubPct;
		lastExt = (int)external;
		lastChg = (int)charging;
		lastFull = (int)full;
	}
	return true;
}
#endif

#if defined(ARM64_BOARD_CONFIG_LAVENDER)
/*
 * 1310: input current limit of the PM660 charger (SMB2), from Linux smb-lib.c / smb-reg.h.
 * sweeticl=0 (default): nothing is read or written. sweeticl=1: only the state goes to the log.
 * sweeticl=N (500..1500): N mA. A plain USB port (SDP, or one not recognised) never gets more than 900 mA,
 * what USB 3 allows; only a port that says it is a charging port (CDP, DCP, OCP) gets up to 1500 mA.
 * The voltage stays at 5 V, and the charge current and the temperature limits of the battery are not touched.
 * The charger's own AICL still lowers the input if the port cannot hold 5 V.
 */
static uint8_t
chargerRead(unsigned addr)
{
	uint8_t v = 0;
	return sweet_spmi_lavender_read(0, addr, &v) == 0 ? v : 0;
}

static bool
chargerMask(unsigned addr, uint8_t mask, uint8_t val)
{
	uint8_t v = 0;
	if (sweet_spmi_lavender_read(0, addr, &v) != 0) {
		return false;
	}
	uint8_t next = (uint8_t)((v & ~mask) | (val & mask));
	return next == v || sweet_spmi_lavender_write(0, addr, next) == 0;
}

static void
pollCharger(void)
{
	static int want = -1;
	static unsigned polls, tries, lastLimit = ~0u, lastApsd = ~0u;

	if (want < 0) {
		want = 0;
		(void)PE_parse_boot_argn("sweeticl", &want, sizeof(want));
	}
	if (want <= 0) {
		return;
	}
	uint8_t plug = chargerRead(0x1310), apsd = chargerRead(0x1308);
	unsigned limit = 25u * chargerRead(0x1607);     /* ICL_STATUS, 25 mA steps */
	if (!(plug & 0x10u)) {
		tries = 0;                              /* unplugged: start again with the next port */
	}
	if (polls++ % 6 == 0 || limit != lastLimit || apsd != lastApsd) {
		IOLog("SWEET CHARGER: input limit %u mA, port %s (apsd 0x%02x/0x%02x), type-c 0x%02x/0x%02x, "
		    "options 0x%02x load 0x%02x cfg %u mA, aicl 0x%02x/0x%02x, path 0x%02x, battery %u mA\n",
		    limit, (apsd & 0x04u) ? "CDP" : (apsd & 0x08u) ? "DCP" : (apsd & 0x02u) ? "OCP" :
		    (apsd & 0x01u) ? "SDP" : (apsd & 0x10u) ? "float" : "unknown",
		    chargerRead(0x1307), apsd, chargerRead(0x130b), chargerRead(0x130e),
		    chargerRead(0x1366), chargerRead(0x1365), 25u * chargerRead(0x1370),
		    chargerRead(0x160a), chargerRead(0x1380), chargerRead(0x160b), 25u * chargerRead(0x1061));
		lastLimit = limit;
		lastApsd = apsd;
	}
	if (want < 500 || !(plug & 0x10u) || tries >= 4) {
		return;
	}
	unsigned cap = (apsd & 0x0eu) ? 1500u : 900u;
	unsigned target = (unsigned)want < cap ? (unsigned)want : cap;
	if (limit >= target) {
		return;
	}
	bool ok;
	if (!(apsd & 0x0eu) && target == 900u && tries < 2) {
		/* as set_sdp_current(): USB 3.0, 900 mA */
		ok = !(apsd & 0x10u) || chargerMask(0x1363, 0x01u, 0x01u);      /* FORCE_FLOAT_SDP_CFG */
		ok = ok && chargerMask(0x1366, 0x07u, 0x06u);
	} else {
		/* as smblib_set_icl_current() with override: the limit register rules */
		ok = chargerMask(0x1370, 0xffu, (uint8_t)(target / 25u)) &&
		    chargerMask(0x1366, 0x01u, 0x01u) &&
		    chargerMask(0x1365, 0x10u, 0x10u) &&
		    chargerMask(0x1341, 0x02u, 0x02u);
	}
	tries++;
	IOLog("SWEET CHARGER: asked for %u mA, try %u: %s, the limit was %u mA and is %u mA\n",
	    target, tries, ok ? "written" : "NOT written", limit, 25u * chargerRead(0x1607));
}
#endif

void
SweetBattery::poll(void)
{
#if defined(ARM64_BOARD_CONFIG_LAVENDER)
	if (fReal) {
		pollCharger();
	}
	if (fReal && pollLavender()) {
		return;
	}
	if (fReal) {
		publish(100, 4200, 0, true, true, false, true, false, false);
		return;
	}
#endif
	if (fReal && pollTopaz()) {
		return;
	}
	if (fReal) {
		publish(100, 4200, 0, true, true, false, true, false, false);
		return;
	}
	uint8_t type, present, usb, path, charger, error, temperature;
	uint16_t rawVoltage;
	bool valid = fReal &&
	    !sweet_spmi_read(0, 0x4804, &type) && type == 0x0d &&
	    !sweet_spmi_read(0, 0x4808, &present) && (present & 1u) &&
	    readWord(0x48c0, &rawVoltage) && rawVoltage != 0x8000 &&
	    !sweet_spmi_read(0, 0x1310, &usb) &&
	    !sweet_spmi_read(0, 0x110b, &path) &&
	    !sweet_spmi_read(0, 0x1006, &charger) &&
	    !sweet_spmi_read(0, 0x1007, &error) &&
	    !sweet_spmi_read(0, 0x100d, &temperature);
	unsigned mv = valid ? (unsigned)(((uint64_t)rawVoltage * 194637u) / 1000000u) : 0;
	/* Zero, reset, floating, or implausible data cannot become 0% battery. */
	valid = valid && mv >= 2800 && mv <= 4600;
	if (!valid) {
		publish(100, 4200, 0, true, true, false, true, false, false);
		return;
	}
	bool external = (usb & 0x10u) != 0;
	bool capable = external && (path & 0x10u) && (path & 1u) && !(path & 0x40u);
	unsigned state = charger & 7u;
	bool charging = capable && state >= 1 && state <= 4 &&
	    !(error & 2u) && !(temperature & 0x0cu);
	/* Inhibit (0) does not by itself establish full capacity. */
	bool full = external && state == 5 && !(error & 2u);
	int ma = 0;
	uint8_t subtype;
	uint16_t rawCurrent;
	bool currentValid = !sweet_spmi_read(0, 0x4805, &subtype) &&
	    (subtype == 3 || subtype == 4) && readWord(0x48c2, &rawCurrent) &&
	    rawCurrent != 0x8000;
	if (currentValid) {
		int signedRaw = (rawCurrent & 0x8000u) ? (int)rawCurrent - 65536 : (int)rawCurrent;
		/* Linux: negative=charging; IOPMPowerSource: positive=charging, mA. */
		ma = (int)(-((int64_t)signedRaw * (subtype == 3 ? 152588 : 305176)) / 1000000);
	}
	publish(full ? 100 : estimatePercent(mv), mv, ma, external, capable,
	    charging, full, true, currentValid);
}

void
SweetBattery::timerFired(OSObject *owner, IOTimerEventSource *sender)
{
	SweetBattery *self = OSDynamicCast(SweetBattery, owner);
	if (self && self->fRunning) {
		self->poll();
		sender->setTimeoutMS(10000);
	}
}

bool
SweetBattery::start(IOService *provider)
{
	if (!IOPMPowerSource::start(provider)) {
		return false;
	}
	/*
	 * santoni (MSM8937): this board has neither the SM6225 cpufreq-hw
	 * block (0xf523000) nor the topaz QUP0 SE1 battery bus (0x4a84000),
	 * so sweet_cpufreq_max() and sweet_i2c1_init() are inert here (see
	 * bsd/dev/sweet_cpufreq.c and bsd/dev/sweet_i2c1.c). The gauge then
	 * fails to initialise and the battery stays on the static fallback
	 * until a real MSM8937 fuel-gauge driver exists.
	 */
	(void)sweet_cpufreq_max();
	int real = 1;   /* real gauge by default; sweetbattery=0 for the static fallback */
	(void)PE_parse_boot_argn("sweetbattery", &real, sizeof(real));
#if defined(ARM64_BOARD_CONFIG_LAVENDER)
	fReal = (real == 1);
#else
	fReal = real == 1 && sweet_i2c1_init() == 0;
#endif
	/* Publish a complete source BEFORE registerService wakes powerd. */
	poll();
	if (fReal) {
		fLoop = IOWorkLoop::workLoop();
		fTimer = IOTimerEventSource::timerEventSource(this, &SweetBattery::timerFired);
		if (fLoop && fTimer && fLoop->addEventSource(fTimer) == kIOReturnSuccess) {
			fTimerAdded = true;
			fRunning = true;
			fTimer->setTimeoutMS(10000);
		} else {
			fReal = false;
			poll();
			IOLog("SWEET BATTERY: timer unavailable; static fallback\n");
		}
	}
	registerService();
	return true;
}

void
SweetBattery::stop(IOService *provider)
{
	if (fLoop && fTimerAdded) {
		/* Serialize against a running timer callback, including rearming. */
		(void)fLoop->runAction(&SweetBattery::stopPolling, this);
		fLoop->removeEventSource(fTimer);
		fTimerAdded = false;
	}
	IOPMPowerSource::stop(provider);
}

IOReturn
SweetBattery::stopPolling(OSObject *owner, void *, void *, void *, void *)
{
	SweetBattery *self = OSDynamicCast(SweetBattery, owner);
	if (!self) {
		return kIOReturnBadArgument;
	}
	self->fRunning = false;
	self->fTimer->cancelTimeout();
	self->fTimer->disable();
	return kIOReturnSuccess;
}

void
SweetBattery::free(void)
{
	OSSafeReleaseNULL(fTimer);
	OSSafeReleaseNULL(fLoop);
	IOPMPowerSource::free();
}
#endif /* ARM64_BOARD_CONFIG_SWEET */
