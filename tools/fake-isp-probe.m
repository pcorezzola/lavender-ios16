/* In-process emulator of AppleH10CamIn: redirects the H10ISP plug-in's IOKit call stubs to this code. */
#include <sys/ucontext.h>
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <mach/mach.h>
#include <libkern/OSCacheControl.h>
typedef unsigned int io_t;
extern int IOObjectGetClass(io_t, char *);
static int (*rOpen)(io_t, task_port_t, uint32_t, io_t *);
static int (*rScalar)(io_t, uint32_t, const uint64_t *, uint32_t, uint64_t *, uint32_t *);
static int (*rStruct)(io_t, uint32_t, const void *, size_t, void *, size_t *);
static int (*rMethod)(io_t, uint32_t, const uint64_t *, uint32_t, const void *, size_t, uint64_t *, uint32_t *, void *, size_t *);
static int (*rAsync)(io_t, uint32_t, mach_port_t, uint64_t *, uint32_t, const uint64_t *, uint32_t, const void *, size_t, uint64_t *, uint32_t *, void *, size_t *);
static io_t cam[16]; static int ncam, nlines;
static int nchan = 3;
static uint32_t sid[4] = {0x372, 0x354, 0x314, 0x314};
static const uint16_t modes[2][16][2] = {{{4224,3024},{4032,3024},{4224,2376},{2112,1188},{2112,1188},{2112,2376},{4224,3024},{4224,2384},{2112,1512},{1280,720},{1280,720},{1280,720},{1280,720},{1280,720},{1280,720},{1280,720}},{{3840,2324},{3098,2324},{3840,2160},{3088,2320},{3120,1170},{1280,720},{1280,720},{1280,720},{1280,720},{1280,720},{1280,720},{1280,720},{1280,720},{1280,720},{1280,720},{1280,720}}};
static int present[4] = {1, 0, 1, 0};
static int isCam(io_t c) { for (int i = 0; i < ncam; i++) if (cam[i] == c) return 1; return 0; }
static void hex(const char *tag, const void *p, size_t n) {
    const uint32_t *w = p; printf("    %s[%zu]", tag, n);
    for (size_t i = 0; i < n / 4 && i < 48; i++) printf(" %08x", w[i]);
    printf("\n");
}
static CFTypeRef (*rSearch)(io_t, const char *, CFStringRef, CFAllocatorRef, uint32_t);
static CFTypeRef hSearch(io_t e, const char *plane, CFStringRef key, CFAllocatorRef al, uint32_t opt) {
    if (CFEqual(key, CFSTR("sensor-type"))) { uint32_t v = 0xa2; return CFDataCreate(al, (const UInt8 *)&v, 4); }
    return rSearch(e, plane, key, al, opt);
}
static int hOpen(io_t s, task_port_t t, uint32_t type, io_t *c) {
    char cls[128] = {0}; IOObjectGetClass(s, cls);
    int kr = rOpen(s, t, type, c);
    printf("open %s type %u kr 0x%x conn %u\n", cls, type, kr, c ? *c : 0);
    if (!kr && !strcmp(cls, "AppleH10CamIn") && ncam < 16) cam[ncam++] = *c;
    return kr;
}
static int emulate(uint32_t sel, const uint64_t *in, uint32_t nin, const void *si, size_t sin, uint64_t *out, uint32_t *nout, void *so, size_t *son) {
    if (++nlines < 600) {
        printf("sel %u in", sel); for (uint32_t i = 0; i < nin && i < 6; i++) printf(" 0x%llx", in[i]);
        printf(" (sin %zu nout %u sout %zu)\n", sin, nout ? *nout : 0, son ? *son : 0);
        if (si && sin) hex("si", si, sin);
    }
    if (out && nout) for (uint32_t i = 0; i < *nout; i++) out[i] = 0;
    if (so && son) memset(so, 0, *son);
    if (sel == 39 && out) out[0] = nchan;
    if (sel == 14 && so && son && *son >= 1688) ((uint8_t *)so)[4] = nin ? present[in[0] & 3] : 0;
    if (sel == 10 && nin >= 2 && in[0] && in[1] >= 8 && in[1] < 0x10000) {
        uint8_t *b = (uint8_t *)in[0]; uint16_t cmd = *(uint16_t *)(b + 4);
        if (cmd == 3 && in[1] >= 16) { *(uint32_t *)(b + 8) = 24000000; *(uint32_t *)(b + 12) = nchan; }
        uint32_t ch = in[1] >= 12 ? *(uint32_t *)(b + 8) & 3 : 0;
        if (cmd == 0x106 && in[1] >= 176) { uint32_t idx = *(uint32_t *)(b + 0xc); uint8_t *c = b + 0x10; memset(c, 0, 0xa0);
            const uint16_t *m = modes[ch >= 2][idx % 16]; uint16_t *h = (uint16_t *)c;
            h[0] = m[0]; h[1] = m[1]; h[2] = m[0]; h[3] = m[1]; static const uint16_t rate[2][16] = {{30,30,60,240,120,240,30,60,60,30,30,30,30,30,30,30},{30,30,30,60,60,30,30,30,30,30,30,30,30,30,30,30}}; h[6] = rate[ch >= 2][idx % 16] << 8; h[7] = 1 << 8;
            *(uint32_t *)(c + 0x44) = 1; *(uint32_t *)(c + 0x10) = 1; *(uint32_t *)(c + 0x84) = m[0]; *(uint32_t *)(c + 0x88) = m[1]; *(uint32_t *)(c + 0x60) = 60; *(uint32_t *)(c + 0x64) = 100000; *(uint32_t *)(c + 0x68) = 25; *(uint16_t *)(c + 0x6c) = 16 << 8; }
        if (cmd == 0x10d && in[1] >= 0x64) { *(uint32_t *)(b + 0x20) = sid[ch]; *(uint32_t *)(b + 0x60) = 16; if (in[1] >= 0xfc) { *(uint32_t *)(b + 0xf0) = 2; *(uint32_t *)(b + 0xf4) = 2; *(uint32_t *)(b + 0xf8) = 2; } }
        if (nlines < 600) { printf("  CMD 0x%x len %llu\n", cmd, in[1]); hex("cmd", b, in[1]); }
    }
    return 0;
}
static int hScalar(io_t c, uint32_t sel, const uint64_t *in, uint32_t nin, uint64_t *out, uint32_t *nout) {
    if (!isCam(c)) return rScalar(c, sel, in, nin, out, nout);
    return emulate(sel, in, nin, NULL, 0, out, nout, NULL, NULL);
}
static int hStruct(io_t c, uint32_t sel, const void *si, size_t sin, void *so, size_t *son) {
    if (!isCam(c)) return rStruct(c, sel, si, sin, so, son);
    return emulate(sel, NULL, 0, si, sin, NULL, NULL, so, son);
}
static int hMethod(io_t c, uint32_t sel, const uint64_t *in, uint32_t nin, const void *si, size_t sin, uint64_t *out, uint32_t *nout, void *so, size_t *son) {
    if (!isCam(c)) return rMethod(c, sel, in, nin, si, sin, out, nout, so, son);
    return emulate(sel, in, nin, si, sin, out, nout, so, son);
}
static uint64_t bufs[64][3]; static int nbufs;
static int hAsync(io_t c, uint32_t sel, mach_port_t port, uint64_t *ref, uint32_t nref, const uint64_t *in, uint32_t nin, const void *si, size_t sin, uint64_t *out, uint32_t *nout, void *so, size_t *son) {
    if (!isCam(c)) return rAsync(c, sel, port, ref, nref, in, nin, si, sin, out, nout, so, son);
    printf("async port %u nref %u ref", port, nref); for (uint32_t i = 0; i < nref && i < 8; i++) printf(" %llx", ref[i]); printf("\n");
    if (sel == 6) for (size_t e = 0; e + 0x38 <= sin; e += 0x38) { const uint64_t *q = (const uint64_t *)((const uint8_t *)si + e); if (nbufs < 64) { bufs[nbufs][0] = q[0]; bufs[nbufs][1] = q[1]; bufs[nbufs][2] = q[2]; nbufs++; }
        printf("BUF %zu: %llx %llx %llx %llx %llx %llx %llx\n", e / 0x38, q[0], q[1], q[2], q[3], q[4], q[5], q[6]); }
    return emulate(sel, in, nin, si, sin, out, nout, so, son);
}
static void mark(uintptr_t at, int code) { vm_address_t pg = at & ~0x3fffUL;
    int k = vm_protect(mach_task_self(), pg, 0x4000, FALSE, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY); if (k) { printf("mark fail %d\n", k); return; }
    *(uint32_t *)at = 0x12800000 | ((uint32_t)code << 5) | 23; vm_protect(mach_task_self(), pg, 0x4000, FALSE, VM_PROT_READ | VM_PROT_EXECUTE); sys_icache_invalidate((void *)at, 4); }
static int hCrop(void *dev, uint32_t ch, uint64_t a, uint64_t b) { printf("CROP ch %u %llu,%llu %llux%llu connect %u\n", ch, a & 0xffffffff, a >> 32, b & 0xffffffff, b >> 32, *(uint32_t *)((uint8_t *)dev + 0x68)); return 0; }
static int hCmd(void *dev, uint8_t *buf, uint32_t len) { uint32_t conn = *(uint32_t *)((uint8_t *)dev + 0x68); uint64_t in[4] = { (uint64_t)buf, len, 0, 0xffffffff };
    if (!conn) { printf("CMD-noconn 0x%x\n", *(uint16_t *)(buf + 4)); return 0; }
    return emulate(10, in, 4, NULL, 0, NULL, NULL, NULL, NULL); }
static int hCfg(uint8_t *dev, uint32_t ch, uint32_t idx, uint8_t *cfg, uint8_t *info) {
    uint8_t *t = *(uint8_t **)(dev + 0x1a0); printf("GETCFG powered %u ch %u/%u idx %u/%u\n", dev[0x17c], ch, *(uint32_t *)(dev + 0x1a8), idx, t && ch < 4 ? *(uint32_t *)(t + 0x118 * ch) : 0);
    if (!t || ch >= *(uint32_t *)(dev + 0x1a8) || idx >= *(uint32_t *)(t + 0x118 * ch)) return 0xe00002c2;
    memcpy(cfg, *(uint8_t **)(t + 0x118 * ch + 8) + 0xa0 * idx, 0xa0); memcpy(info, t + 0x118 * ch + 0x18, 0xfc); return 0; }
static int logon;
static int hEnabled(void *log, uint8_t type) { return logon; }
static void hLog(void *dso, void *log, uint8_t type, const char *fmt, const uint8_t *buf, uint32_t size) {
    printf("LOG %s |", fmt); size_t p = 2; for (int i = 0; buf && size >= 2 && i < buf[1] && p + 2 <= size; i++) { uint8_t d = buf[p], n = buf[p + 1]; uint64_t v = 0; memcpy(&v, buf + p + 2, n > 8 ? 8 : n); p += 2 + n;
        if ((d >> 4) == 2 && v) printf(" '%.60s'", (const char *)(uintptr_t)v); else printf(" %llx", v); } printf("\n"); }
static uintptr_t bpa[64]; static uint32_t bpo[64]; static int nbp; static uintptr_t gslide;
static void poke(uintptr_t at, uint32_t v) { vm_address_t pg = at & ~0x3fffUL; vm_protect(mach_task_self(), pg, 0x4000, FALSE, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY); *(uint32_t *)at = v; vm_protect(mach_task_self(), pg, 0x4000, FALSE, VM_PROT_READ | VM_PROT_EXECUTE); sys_icache_invalidate((void *)at, 4); }
static void onbrk(int sig, siginfo_t *si, void *uc) { _STRUCT_ARM_THREAD_STATE64 *t = &((ucontext_t *)uc)->uc_mcontext->__ss; uintptr_t pc = arm_thread_state64_get_pc(*t);
    for (int i = 0; i < nbp; i++) if (bpa[i] == pc) { printf("BP %lx x0 %llx x1 %llx x2 %llx x3 %llx x8 %llx w22 %llx w28 %llx\n", pc - gslide, t->__x[0], t->__x[1], t->__x[2], t->__x[3], t->__x[8], t->__x[22], t->__x[28]); if (pc - gslide == 0x1f113deec) { uint32_t *p = *(uint32_t **)t->__x[12]; printf("BPPOOL x14 %llx:", t->__x[14]); for (int k = 0; k < 24; k++) printf(" %x", p[k]); printf("\n"); } poke(pc, bpo[i]); return; }
    printf("BP unknown %lx\n", pc - gslide); _exit(3); }
static void breakpoints(const char *list) { struct sigaction sa = {0}; sa.sa_sigaction = onbrk; sa.sa_flags = SA_SIGINFO; sigaction(SIGTRAP, &sa, NULL);
    for (const char *p = list; p && *p && nbp < 64; ) { uintptr_t a = strtoull(p, (char **)&p, 16) + gslide; bpa[nbp] = a; bpo[nbp] = *(uint32_t *)a; nbp++; poke(a, 0xd4200000); if (*p == ',') p++; } }
static int hPB(CFAllocatorRef al, void *pool, CFDictionaryRef aux, void **out) {
    int (*f)(CFAllocatorRef, void *, CFDictionaryRef, void **) = dlsym(RTLD_DEFAULT, "CVPixelBufferPoolCreatePixelBufferWithAuxAttributes");
    CFDictionaryRef (*pa)(void *) = dlsym(RTLD_DEFAULT, "CVPixelBufferPoolGetPixelBufferAttributes");
    int r = f(al, pool, aux, out); static int n; if (r) { static int once; if (!once++) { int (*mk)(CFAllocatorRef, size_t, size_t, uint32_t, CFDictionaryRef, void **) = dlsym(RTLD_DEFAULT, "CVPixelBufferCreate");
        int sz[][2] = {{640,480},{1920,1440},{4224,3024}};
        for (int i = 0; i < 3; i++) { void *a = 0, *b = 0; int r1 = mk(NULL, sz[i][0], sz[i][1], 875704438, NULL, &a); int r2 = mk(NULL, sz[i][0], sz[i][1], 875704438, (__bridge CFDictionaryRef)@{@"IOSurfaceProperties": @{}}, &b); printf("TRY %dx%d plain %d iosurface %d\n", sz[i][0], sz[i][1], r1, r2); } } }
    if (n++ < 2 || r) printf("PB %d out %p aux %s attrs %s\n", r, *out, aux ? [[(__bridge id)aux description] UTF8String] : "-", pool ? [[(__bridge id)pa(pool) description] UTF8String] : "-"); return r; }
static int patch(uintptr_t stub, void *hook) {
    vm_address_t tr = 0;
    for (uintptr_t a = (stub & ~0x3fffUL) + 0x8000000; a < stub + 0xf0000000UL; a += 0x1000000) {
        tr = a; if (vm_allocate(mach_task_self(), &tr, 0x4000, VM_FLAGS_FIXED) == KERN_SUCCESS) break; tr = 0;
    }
    if (!tr) return printf("no trampoline\n"), 0;
    ((uint32_t *)tr)[0] = 0x58000050; ((uint32_t *)tr)[1] = 0xd61f0200; *(void **)(tr + 8) = hook;
    int kr = vm_protect(mach_task_self(), tr, 0x4000, FALSE, VM_PROT_READ | VM_PROT_EXECUTE);
    sys_icache_invalidate((void *)tr, 16);
    vm_address_t pg = stub & ~0x3fffUL;
    int kr2 = vm_protect(mach_task_self(), pg, 0x8000, FALSE, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY);
    if (kr || kr2) return printf("protect failed %d %d\n", kr, kr2), 0;
    int64_t pages = (int64_t)(tr >> 12) - (int64_t)(stub >> 12);
    uint32_t *s = (uint32_t *)stub;
    s[0] = 0x90000010 | ((uint32_t)(pages & 3) << 29) | ((uint32_t)((pages >> 2) & 0x7ffff) << 5); /* adrp x16 */
    s[1] = 0x91000210 | ((uint32_t)(tr & 0xfff) << 10);
    s[2] = 0xd61f0200;
    kr = vm_protect(mach_task_self(), pg, 0x8000, FALSE, VM_PROT_READ | VM_PROT_EXECUTE);
    sys_icache_invalidate(s, 12);
    return !kr;
}
extern const void *_dyld_get_shared_cache_range(size_t *);
#include <execinfo.h>
#include <pthread.h>
static pthread_t mainth;
static void onstuck(int sig) {
    size_t len; uintptr_t slide = (uintptr_t)_dyld_get_shared_cache_range(&len) - 0x180000000UL;
    void *bt[40]; int n = backtrace(bt, 40);
    printf("STUCK sig %d, lines %d\nBT", sig, nlines);
    for (int i = 0; i < n; i++) printf(" 0x%lx", (uintptr_t)bt[i] - slide);
    printf("\n"); _exit(5);
}
static void *watch(void *a) { sleep(25); pthread_kill(mainth, SIGUSR1); return NULL; }
#include <objc/runtime.h>
#include <objc/message.h>
static uint8_t *laststorage;
static void dump(void *stream) {
    extern const void *_dyld_get_shared_cache_range(size_t *);
    void *fg = dlopen("/System/Library/PrivateFrameworks/CMCapture.framework/CMCapture", RTLD_NOW);
    void *(*base)(void *) = dlsym(fg, "FigCaptureStreamGetFigBaseObject");
    void *(*st)(void *) = dlsym(RTLD_DEFAULT, "CMBaseObjectGetDerivedStorage");
    printf("DUMP base %p st %p\n", base, st); if (!base || !st) return;
    uint64_t *s = st(base(stream)); laststorage = (uint8_t *)s; uint64_t *d = st((void *)s[1]);
    CFDictionaryRef dict = (CFDictionaryRef)d[16];
    printf("DUMP stream %p storage %p dev %p dict %p count %ld ch %u w54 %u val %p\n", stream, s, (void *)s[1], dict, dict ? CFDictionaryGetCount(dict) : -1,
        ((uint32_t *)s)[0x50 / 4], ((uint32_t *)s)[0x54 / 4], dict ? CFDictionaryGetValue(dict, CFSTR("SupportedPropertiesDictionary")) : NULL);
    { size_t len; uintptr_t slide = (uintptr_t)_dyld_get_shared_cache_range(&len) - 0x180000000UL; int n = -1;
      CFNumberRef num = CFDictionaryGetValue(dict, CFSTR("SupportedPropertiesDictionary")); CFNumberGetValue(num, kCFNumberIntType, &n);
      uint64_t *e = (uint64_t *)(0x214bfb468 + slide + 0x30 * (uint64_t)n);
      printf("DUMP prop index %d entry %llx %llx %llx %llx %llx %llx\n", n, e[0]-slide, e[1]-slide, e[2]-slide, e[3]-slide, e[4]-slide, e[5]-slide); }
    CFArrayRef fa = (CFArrayRef)s[8];
    { const uint8_t *t = (const uint8_t *)s[14]; int nf = fa ? (int)CFArrayGetCount(fa) : 0;
      for (int i = 0; t && i < nf / 2; i++) { const uint32_t *w = (const uint32_t *)(t + 0x5c * i); printf("ENT %d", i); for (int k = 0; k < 23; k++) printf(" %x", w[k]); printf("\n"); } } printf("FORMATS stored %ld\n", fa ? CFArrayGetCount(fa) : -1);
    if (fa && CFArrayGetCount(fa)) printf("%s\n", [[(__bridge id)CFArrayGetValueAtIndex(fa, 0) description] UTF8String]);
    for (int i = 0; i < 0; i += 4) printf("  +%02x %016llx %016llx %016llx %016llx\n", i * 8, s[i], s[i+1], s[i+2], s[i+3]);
}
#import <CoreMedia/CoreMedia.h>
static NSString *summary(NSArray *f) {
    NSMutableString *m = [NSMutableString string]; int i = 0;
    for (NSDictionary *d in f) { CMVideoDimensions dm = CMVideoFormatDescriptionGetDimensions((__bridge CMVideoFormatDescriptionRef)d[@"FormatDescription"]);
        NSDictionary *c = d[@"VideoCropRect"];
        [m appendFormat:@"F%d %dx%d %08x sw %@x%@ fps %@-%@ crop %@x%@ bin %@ max %@x%@\n", i++, dm.width, dm.height, (unsigned)CMFormatDescriptionGetMediaSubType((__bridge CMFormatDescriptionRef)d[@"FormatDescription"]),
            d[@"SensorWidth"], d[@"SensorHeight"], d[@"VideoMinFrameRate"], d[@"VideoMaxFrameRate"], c[@"Width"], c[@"Height"], d[@"VideoIsBinned"], d[@"VideoMaxWidth"], d[@"VideoMaxHeight"]]; }
    if (f.count) [m appendFormat:@"KEYSF %@", [[[f[0] allKeys] sortedArrayUsingSelector:@selector(compare:)] componentsJoinedByString:@" "]];
    return m;
}
static void trace(const char *cls) {
    Class c = objc_getClass(cls);
    SEL sel = NSSelectorFromString(@"copyProperty:error:");
    Method m = class_getInstanceMethod(c, sel);
    if (m) { id (*o)(id, SEL, id, int *) = (void *)method_getImplementation(m);
        method_setImplementation(m, imp_implementationWithBlock(^id(id self, id key, int *err) {
            int e = 0; id r = o(self, sel, key, &e); if (err) *err = e;
            printf("PROP %s %p %s err %d\n", cls, (__bridge void *)self, [[key description] UTF8String], e);
            return r; })); }
    SEL i = NSSelectorFromString([[NSString stringWithUTF8String:cls] hasSuffix:@"Stream"] ? @"initWithFigCaptureStream:" : @"initWithFigCaptureDevice:");
    Method mi = class_getInstanceMethod(c, i);
    if (mi) { id (*o)(id, SEL, void *) = (void *)method_getImplementation(mi);
        method_setImplementation(mi, imp_implementationWithBlock(^id(__unsafe_unretained id self, void *a) {
            
            id r = o(self, i, a); printf("INIT %s -> %p\n", cls, (__bridge void *)r);
            if (r && [[NSString stringWithUTF8String:cls] hasSuffix:@"Stream"]) dump(a);
            static int shown; if (r && !shown && [[NSString stringWithUTF8String:cls] hasSuffix:@"Stream"]) { shown = 1; int e = 0;
                uint8_t old = laststorage[1]; laststorage[1] = 1;
                id f = ((id (*)(id, SEL, id, int *))objc_msgSend)(r, NSSelectorFromString(@"copyProperty:error:"), @"SupportedFormatsArray", &e);
                laststorage[1] = old; printf("FORMATS err %d count %lu\n%s\n", e, (unsigned long)[f count], [summary(f) UTF8String]); }
            return r; })); }
}
static void trace3(void) {
    Class c = objc_getClass("BWFigCaptureStream"); SEL sel = NSSelectorFromString(@"getProperty:error:");
    Method m = class_getInstanceMethod(c, sel); printf("getProperty method %p\n", m); if (!m) return;
    id (*o)(id, SEL, id, int *) = (void *)method_getImplementation(m);
    method_setImplementation(m, imp_implementationWithBlock(^id(id self, id name, int *err) { int e = 0; id r = o(self, sel, name, &e);
        printf("GETPROP %s err %d%s\n", [[name description] UTF8String], e, r ? "" : " (nil)"); if (err) *err = e; if (r && [[name description] isEqual:@"SupportedFormatsArray"]) printf("REAL\n%s\n", [summary(r) UTF8String]); return r; }));
}
static void trace2(void) {
    Method m = class_getInstanceMethod(objc_getClass("BWFigCaptureStream"), NSSelectorFromString(@"supportedFormats"));
    printf("supportedFormats method %p\n", m); if (!m) return;
    id (*o)(id, SEL) = (void *)method_getImplementation(m);
    method_setImplementation(m, imp_implementationWithBlock(^id(id self) { id r = o(self, NSSelectorFromString(@"supportedFormats"));
        printf("SUPPORTED %p -> %lu\n", (__bridge void *)self, (unsigned long)[r count]); return r; }));
}
static void runStream(CFTypeRef dev, int which) {
    size_t len; uintptr_t slide = (uintptr_t)_dyld_get_shared_cache_range(&len) - 0x180000000UL;
    id bw = [[NSClassFromString(@"BWFigCaptureDevice") alloc] performSelector:NSSelectorFromString(@"initWithFigCaptureDevice:") withObject:(__bridge id)dev];
    NSArray *streams = [bw performSelector:NSSelectorFromString(@"streams")];
    printf("RUN streams %lu\n", (unsigned long)streams.count);
    for (id s in streams) printf("RUN stream %s\n", [[[s performSelector:NSSelectorFromString(@"portType")] description] UTF8String]);
    if ((NSUInteger)which >= streams.count) return;
    id st = streams[which];
    NSDictionary *sp = [st performSelector:NSSelectorFromString(@"supportedProperties")];
    printf("RUN props %s\n", [[[sp.allKeys sortedArrayUsingSelector:@selector(compare:)] componentsJoinedByString:@" "] UTF8String]);
    int (*call1)(id, SEL, id) = (void *)objc_msgSend; int (*call0)(id, SEL) = (void *)objc_msgSend;
    int (*set)(id, SEL, id, id) = (void *)objc_msgSend;
    printf("RUN control %d\n", call1(bw, NSSelectorFromString(@"requestControlOfStreams:"), @[st]));
    for (NSString *p in @[@"VideoOutputConfigurations", @"VideoOutputHandlers", @"VideoOutputsEnabled", @"FormatIndex", @"MaximumNumberOfVideoOutputs", @"MultipleOutputSupportEnabled", @"BufferQueue"]) {
        int e = 0; id v = ((id (*)(id, SEL, id, int *))objc_msgSend)(st, NSSelectorFromString(@"copyProperty:error:"), p, &e);
        printf("RUN prop %s err %d = %s\n", p.UTF8String, e, [[[v description] stringByReplacingOccurrencesOfString:@"\n" withString:@" "] UTF8String]); }
    NSString *(^K)(const char *) = ^NSString *(const char *n) { CFStringRef *p = dlsym(RTLD_DEFAULT, n); return p ? (__bridge NSString *)*p : nil; };
    NSString *out = K("kFigCaptureStreamVideoOutputID_PrimaryScaler"), *ph = K("kFigCaptureStreamVideoOutputHandlerKey_PixelBufferHandler"), *eh = K("kFigCaptureStreamVideoOutputHandlerKey_EventHandler");
    logon = 1; gslide = slide; breakpoints(getenv("BP")); printf("RUN keys %s %s %s\n", out.UTF8String, ph.UTF8String, eh.UTF8String);
    if (out && ph && eh) {
        id pix = [^(void *a, void *b, void *c, void *d) { printf("FRAME handler %p %p %p %p\n", a, b, c, d); if (a) { CFStringRef t = CFCopyDescription(a); printf("FRAME obj %.200s\n", [(__bridge NSString *)t UTF8String]); } } copy];
        id ev = [^(void *a, void *b, void *c, void *d) { printf("EVENT handler %p %p %p %p\n", a, b, c, d); if (a) { CFStringRef t = CFCopyDescription(a); printf("EVENT obj %.200s\n", [(__bridge NSString *)t UTF8String]); } } copy];
        { int e = 0; NSDictionary *cur = ((id (*)(id, SEL, id, int *))objc_msgSend)(st, NSSelectorFromString(@"copyProperty:error:"), @"VideoOutputConfigurations", &e);
          NSMutableDictionary *c = [cur[out] mutableCopy];
          NSMutableDictionary *small = [NSMutableDictionary dictionary]; for (NSString *k in @[@"Width", @"Height", @"PixelFormat"]) small[k] = c[k];
          NSMutableDictionary *hd = [small mutableCopy]; hd[@"Width"] = @([(getenv("VW") ? @(atoi(getenv("VW"))) : @640) intValue]); hd[@"Height"] = @([(getenv("VW") ? @(atoi(getenv("VW")) * 3 / 4) : @480) intValue]); hd[@"RetainedBufferCount"] = @3; hd[@"ConfigurationID"] = @0;
          hd[@"CropRect"] = @{ @"X" : @0, @"Y" : @0, @"Width" : @([hd[@"Width"] intValue] * 4), @"Height" : @([hd[@"Height"] intValue] * 4) };
          printf("RUN croprect %s\n", [[c[@"CropRect"] description] UTF8String]); NSDictionary *vars[5] = { @{ out : hd }, cur, @{ out : small }, @{ out : c }, @{ out : @{ @"Width" : @1440, @"Height" : @1080 } } };
          for (int i = 0; i < 5; i++) { int r = set(st, NSSelectorFromString(@"setProperty:value:"), @"VideoOutputConfigurations", vars[i]); printf("RUN set config %d -> %d\n", i, r); if (!r) break; } }
        printf("RUN set handlers %d\n", set(st, NSSelectorFromString(@"setProperty:value:"), @"VideoOutputHandlers", @{ out : @{ ph : pix, eh : ev } }));
        printf("RUN set enabled %d\n", set(st, NSSelectorFromString(@"setProperty:value:"), @"VideoOutputsEnabled", @{ out : @YES }));
    }
    static uint8_t *(^storage)(id);
    storage = ^uint8_t *(id o) { void *fg = dlopen("/System/Library/PrivateFrameworks/CMCapture.framework/CMCapture", RTLD_NOW); void *(*base)(void *) = dlsym(fg, "FigCaptureStreamGetFigBaseObject"); void *(*gd)(void *) = dlsym(RTLD_DEFAULT, "CMBaseObjectGetDerivedStorage");
        return gd(base((__bridge void *)[o performSelector:NSSelectorFromString(@"figCaptureStream")])); };
    uint8_t *ss = storage(st); printf("RUN ss %p en270 %u flag267 %u rcv58 %p pool300 %p\n", ss, ss[0x270], ss[0x267], *(void **)(ss + 0x58), *(void **)(ss + 0x300));
    printf("RUN start %d\n", call0(st, NSSelectorFromString(@"start")));
    sleep(1);
    printf("RUN after en270 %u rcv58 %p pool300 %p\n", ss[0x270], *(void **)(ss + 0x58), *(void **)(ss + 0x300));
    if (nbufs) { const uint8_t *r = (const uint8_t *)(uintptr_t)bufs[0][1]; void ***map = *(void ****)(r + 0x210); size_t start = *(size_t *)(r + 0x228), n = *(size_t *)(r + 0x230);
        printf("RUN pools %zu\n", n);
        for (size_t i = 0; i < n && i < 16; i++) { const uint32_t *p = map[(start + i) >> 9][(start + i) & 0x1ff]; printf("RUN pool type %u", p[2]); for (int k = 0; k < 40; k++) printf(" %x", p[k]); printf("\n"); } }
    int vid[64], meta[64], nv = 0, nm = 0, n0 = nbufs;
    for (int i = 0; i < n0; i++) { if ((bufs[i][2] >> 32) == 1) meta[nm++] = i; else vid[nv++] = i; }
    printf("RUN have %d video %d meta\n", nv, nm);
    for (int k = 0; k < 3 && k < nv && k < nm; k++) {
        void *args[4] = { (void *)0, (void *)(uintptr_t)k, (void *)(uintptr_t)(uint32_t)bufs[vid[k]][2], (void *)(uintptr_t)(uint32_t)bufs[meta[k]][2] };
        printf("RUN frame done %d video %x meta %x\n", k, (uint32_t)bufs[vid[k]][2], (uint32_t)bufs[meta[k]][2]);
        ((void (*)(void *, int, void **, uint32_t))(uintptr_t)bufs[meta[k]][0])((void *)(uintptr_t)bufs[meta[k]][1], 0, args, 4);
        printf("RUN frame done returned, bufs %d\n", nbufs);
        usleep(300000);
    }
    sleep(1);
    printf("RUN stop %d\n", call0(st, NSSelectorFromString(@"stop")));
}
int main(int argc, char **argv) { /* FRONTSID */ if (argc > 3 && strtoul(argv[3], 0, 16)) sid[2] = sid[3] = (uint32_t)strtoul(argv[3], 0, 16);
    @autoreleasepool {
        setvbuf(stdout, NULL, _IONBF, 0); alarm(60);
        mainth = pthread_self(); signal(SIGUSR1, onstuck); signal(SIGSEGV, onstuck); signal(SIGBUS, onstuck); signal(SIGABRT, onstuck); signal(SIGTRAP, onstuck);
        pthread_t wt; pthread_create(&wt, NULL, watch, NULL);
        if (argc > 1) nchan = atoi(argv[1]);
        void *h = dlopen("/System/Library/PrivateFrameworks/CMCapture.framework/CMCapture", RTLD_NOW);
        void *(*get)(void) = (void *(*)(void))dlsym(h, "FigCaptureGetCaptureDeviceCreateFunction");
        int (*create)(CFAllocatorRef, void *, CFTypeRef *) = get();
        void *io = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_NOW);
        rOpen = dlsym(io, "IOServiceOpen"); rScalar = dlsym(io, "IOConnectCallScalarMethod"); rStruct = dlsym(io, "IOConnectCallStructMethod");
        rMethod = dlsym(io, "IOConnectCallMethod"); rAsync = dlsym(io, "IOConnectCallAsyncMethod");
        size_t len; uintptr_t slide = (uintptr_t)_dyld_get_shared_cache_range(&len) - 0x180000000UL;
        printf("slide 0x%lx create %p\n", slide, create);
        int ok = patch(0x1f2f8ef2c + slide, hOpen) & patch(0x1f2f8ee48 + slide, hScalar) & patch(0x1f2f8ee54 + slide, hStruct)
               & patch(0x1f2f8ee3c + slide, hMethod) & patch(0x1f2f8ee30 + slide, hAsync);
        rSearch = dlsym(io, "IORegistryEntrySearchCFProperty");
        ok &= patch(0x1f2f8eecc + slide, hSearch);
        printf("patched %d\n", ok);
        mark(0x1f10a20e8 + slide, 1000); mark(0x1f10a9c70 + slide, 1001); ok &= patch(0x1f1131d34 + slide, hCrop); ok &= patch(0x1f1095cac + slide, hCmd); ok &= patch(0x1f10b2a38 + slide, hCfg); ok &= patch(0x1f2f8fb2c + slide, hEnabled); ok &= patch(0x1f2f8f4a8 + slide, hLog); ok &= patch(0x1f2f8ed1c + slide, hPB); printf("patched2 %d\n", ok); mark(0x1f10aa178 + slide, 1002); mark(0x1f10aa24c + slide, 1003); mark(0x1f10aa3a8 + slide, 1004); mark(0x1f10aab9c + slide, 1005); mark(0x1f10a2148 + slide, 1006); mark(0x1f10a66e4 + slide, 1007);
        trace("BWFigCaptureDevice"); trace("BWFigCaptureStream"); trace2(); trace3();
        if (argc > 2 && !strcmp(argv[2], "list")) {
            id bk = [NSClassFromString(@"FigCaptureSourceBackings") performSelector:NSSelectorFromString(@"sharedCaptureSourceBackings")];
            NSArray *src = [bk performSelector:NSSelectorFromString(@"sourceInfoDictionaries")];
            printf("SOURCES %lu\n", (unsigned long)src.count);
            for (NSDictionary *d in src) { NSDictionary *a = d[@"Attributes"];
                if ([[d[@"MediaType"] description] isEqual:@"vide"]) printf("KEYS %s\n", [[[a.allKeys sortedArrayUsingSelector:@selector(compare:)] componentsJoinedByString:@" "] UTF8String]);
                printf("TOPKEYS %s formats %lu\n", [[d.allKeys componentsJoinedByString:@" "] UTF8String], (unsigned long)[d[@"Formats"] count]);
                for (id f in d[@"Formats"]) printf("FMTLIST %s\n", [[[f description] stringByReplacingOccurrencesOfString:@"\n" withString:@" "] UTF8String]);
                if ([d[@"Formats"] count]) printf("FIRSTFORMAT %s\n", [[[d[@"Formats"] firstObject] description] UTF8String]);
                printf("SOURCE media %s type %s pos %s formats %lu id %s\n", [[d[@"MediaType"] description] UTF8String], [[a[@"DeviceType"] description] UTF8String],
                    [[a[@"Position"] description] UTF8String], (unsigned long)[a[@"Formats"] count], [[a[@"UniqueID"] description] UTF8String]); }
            return 0;
        }
        CFTypeRef dev = NULL;
        int err = create(kCFAllocatorDefault, NULL, &dev);
        printf("create err %d dev %p lines %d\n", err, dev, nlines);
        if (argc > 2 && !err) runStream(dev, atoi(argv[2] + 3));
    }
    return 0;
}
