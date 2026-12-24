// Comprehensive macOS 27.3 desktop animation audit on OPD2404 (caihong) v229.
// Measures exact per-frame DPU latch timeline, DPU detach/pacing counters, GPU clock/busy/phases,
// CacheMaint, BO allocs, and covers both CVDisplayLink-driven and system shell animations.
#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#import <CoreVideo/CoreVideo.h>
#import <IOKit/IOKitLib.h>
#include <mach/mach_time.h>
#include <sys/sysctl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <unistd.h>

typedef struct {
    uint64_t latches, uptimeNs, nextRefresh, beforeFenceQuery, untilFenceReady, beforeProgramOnly, nextQueuedAtLatch;
    uint64_t timedJobs, busyMs, jobsOver8, jobsOver16, jobsOver33, curMHz, curLevel;
    uint64_t busMBps, ifpcCount, earlyRaises, hintRaises;
    uint64_t maintBatches, maintBytes, maintNs;
    uint64_t boAllocs, viewNew, viewCached;
    uint64_t cpSpanOverFrame, subToStartOverFrame, endToRetireOverFrame;
    uint64_t detachFull, detach1, detachTwo, detachRej;
} FullSample;

static io_service_t gDisplaySvc = IO_OBJECT_NULL;
static io_service_t gGpuSvc = IO_OBJECT_NULL;
static mach_timebase_info_data_t gTb;

static uint64_t nowNs(void) {
    return mach_absolute_time() * gTb.numer / gTb.denom;
}

static NSDictionary *copyPropDict(io_service_t svc, CFStringRef key) {
    if (svc == IO_OBJECT_NULL) return nil;
    CFTypeRef p = IORegistryEntryCreateCFProperty(svc, key, kCFAllocatorDefault, 0);
    if (!p || CFGetTypeID(p) != CFDictionaryGetTypeID()) {
        if (p) CFRelease(p);
        return nil;
    }
    return CFBridgingRelease(p);
}

static void readDetachSysctl(FullSample *o) {
    char buf[512];
    size_t len = sizeof(buf) - 1;
    if (sysctlbyname("hw.opd2404_dpu_detach", buf, &len, NULL, 0) == 0) {
        buf[len] = '\0';
        unsigned long long full = 0, d1 = 0, two = 0, rej = 0;
        const char *p = strstr(buf, "accept(full=");
        if (p) sscanf(p, "accept(full=%llu detach1=%llu two_layer=%llu)", &full, &d1, &two);
        const char *r = strstr(buf, "reject(total=");
        if (r) sscanf(r, "reject(total=%llu", &rej);
        o->detachFull = full;
        o->detach1 = d1;
        o->detachTwo = two;
        o->detachRej = rej;
    }
}

static void readFullSample(FullSample *o) {
    memset(o, 0, sizeof(*o));
    NSDictionary *sc = copyPropDict(gDisplaySvc, CFSTR("CaihongScanout"));
    if (sc) {
        o->latches = [sc[@"DirectLatches"] unsignedLongLongValue];
        o->uptimeNs = [sc[@"UptimeNS"] unsignedLongLongValue];
        o->nextRefresh = [sc[@"NextRefresh"] unsignedLongLongValue];
        o->beforeFenceQuery = [sc[@"BeforeFenceQuery"] unsignedLongLongValue];
        o->untilFenceReady = [sc[@"UntilFenceReady"] unsignedLongLongValue];
        o->beforeProgramOnly = [sc[@"BeforeProgramOnly"] unsignedLongLongValue];
    }
    NSDictionary *sq = copyPropDict(gDisplaySvc, CFSTR("CaihongSwapQueue"));
    if (sq) o->nextQueuedAtLatch = [sq[@"NextQueuedAtLatch"] unsignedLongLongValue];

    NSDictionary *gt = copyPropDict(gGpuSvc, CFSTR("CaihongGpuTiming"));
    if (gt) {
        o->timedJobs = [gt[@"TimedJobs"] unsignedLongLongValue];
        o->busyMs = [gt[@"BusyMS"] unsignedLongLongValue];
        o->jobsOver8 = [gt[@"JobsOver8MS"] unsignedLongLongValue];
        o->jobsOver16 = [gt[@"JobsOver16MS"] unsignedLongLongValue];
        o->jobsOver33 = [gt[@"JobsOver33MS"] unsignedLongLongValue];
        o->curMHz = [gt[@"CurrentMHz"] unsignedLongLongValue];
        o->curLevel = [gt[@"CurrentLevel"] unsignedLongLongValue];
    }
    NSDictionary *gg = copyPropDict(gGpuSvc, CFSTR("CaihongGpuGovernor"));
    if (gg) {
        o->busMBps = [gg[@"BusAppliedMBps"] unsignedLongLongValue];
        o->ifpcCount = [gg[@"IfpcCount"] unsignedLongLongValue];
        o->earlyRaises = [gg[@"EarlyRaises"] unsignedLongLongValue];
        o->hintRaises = [gg[@"HintRaises"] unsignedLongLongValue];
    }
    NSDictionary *cm = copyPropDict(gGpuSvc, CFSTR("CaihongCacheMaint"));
    if (cm) {
        o->maintBatches = [cm[@"MaintBatches"] unsignedLongLongValue];
        o->maintBytes = [cm[@"MaintBytes"] unsignedLongLongValue];
        o->maintNs = [cm[@"MaintNS"] unsignedLongLongValue];
    }
    NSDictionary *gm = copyPropDict(gGpuSvc, CFSTR("CaihongGpuMemory"));
    if (gm) {
        o->boAllocs = [gm[@"BoAllocCount"] unsignedLongLongValue];
        o->viewNew = [gm[@"ViewNew"] unsignedLongLongValue];
        o->viewCached = [gm[@"ViewCached"] unsignedLongLongValue];
    }
    NSDictionary *gp = copyPropDict(gGpuSvc, CFSTR("CaihongGpuJobPhases"));
    if (gp) {
        o->cpSpanOverFrame = [gp[@"CPSpanOverFrame"] unsignedLongLongValue];
        o->subToStartOverFrame = [gp[@"SubmitToStartOverFrame"] unsignedLongLongValue];
        o->endToRetireOverFrame = [gp[@"EndToRetireOverFrame"] unsignedLongLongValue];
    }
    readDetachSysctl(o);
}

static bool readFastScanout(uint64_t *latches, uint64_t *uptimeNs) {
    NSDictionary *sc = copyPropDict(gDisplaySvc, CFSTR("CaihongScanout"));
    if (!sc) return false;
    *latches = [sc[@"DirectLatches"] unsignedLongLongValue];
    *uptimeNs = [sc[@"UptimeNS"] unsignedLongLongValue];
    return true;
}

typedef struct {
    volatile int running;
    uint64_t *ts;
    int count;
    int cap;
    FullSample first, last;
    uint64_t minMHz, maxMHz, sumMHz, mhzN;
    uint64_t mhzTrace[12];
    int mhzTraceN;
    uint64_t minBus, maxBus;
} Sampler;

static void *samplerThread(void *arg) {
    Sampler *s = (Sampler *)arg;
    readFullSample(&s->first);
    s->last = s->first;
    s->minMHz = s->maxMHz = s->sumMHz = s->first.curMHz;
    s->mhzN = 1;
    s->mhzTrace[0] = s->first.curMHz;
    s->mhzTraceN = 1;
    s->minBus = s->maxBus = s->first.busMBps;
    uint64_t prevL = s->first.latches;
    int iter = 0;
    while (s->running) {
        usleep(1000);
        uint64_t l = 0, u = 0;
        if (readFastScanout(&l, &u)) {
            if (l > prevL) {
                uint64_t t = u ? u : nowNs();
                for (uint64_t k = 0; k < (l - prevL) && s->count < s->cap; ++k) s->ts[s->count++] = t;
                prevL = l;
            }
        }
        if ((++iter % 15) == 0) {
            NSDictionary *gt = copyPropDict(gGpuSvc, CFSTR("CaihongGpuTiming"));
            if (gt) {
                uint64_t mhz = [gt[@"CurrentMHz"] unsignedLongLongValue];
                if (mhz < s->minMHz) s->minMHz = mhz;
                if (mhz > s->maxMHz) s->maxMHz = mhz;
                s->sumMHz += mhz;
                s->mhzN++;
                if (s->mhzTraceN < 12) s->mhzTrace[s->mhzTraceN++] = mhz;
            }
            NSDictionary *gg = copyPropDict(gGpuSvc, CFSTR("CaihongGpuGovernor"));
            if (gg) {
                uint64_t b = [gg[@"BusAppliedMBps"] unsignedLongLongValue];
                if (b < s->minBus) s->minBus = b;
                if (b > s->maxBus) s->maxBus = b;
            }
        }
    }
    readFullSample(&s->last);
    return NULL;
}

static int cmpDouble(const void *a, const void *b) {
    double da = *(const double *)a, db = *(const double *)b;
    return (da < db) ? -1 : (da > db) ? 1 : 0;
}

static void startSampler(Sampler *s, pthread_t *th) {
    memset(s, 0, sizeof(*s));
    s->cap = 8192;
    s->ts = (uint64_t *)malloc(sizeof(uint64_t) * s->cap);
    s->running = 1;
    pthread_create(th, NULL, samplerThread, s);
    usleep(20000);
}

static void stopAndPrint(const char *name, Sampler *s, pthread_t th) {
    s->running = 0;
    pthread_join(th, NULL);

    int bestS = 0, bestE = 0, curS = 0;
    for (int i = 1; i < s->count; ++i) {
        double gap = (double)(s->ts[i] - s->ts[i - 1]) / 1e6;
        if (gap > 90.0) {
            if ((i - 1 - curS) > (bestE - bestS)) { bestS = curS; bestE = i - 1; }
            curS = i;
        }
    }
    if (s->count > 0 && (s->count - 1 - curS) > (bestE - bestS)) { bestS = curS; bestE = s->count - 1; }
    int n = (s->count > 0) ? (bestE - bestS + 1) : 0;
    double activeMs = (n >= 2) ? ((double)(s->ts[bestE] - s->ts[bestS]) / 1e6) : 0.0;
    double avgFps = (activeMs > 1.0) ? ((double)(n - 1) * 1000.0 / activeMs) : 0.0;
    double p50 = 0, p90 = 0, p95 = 0, p99 = 0, maxDt = 0;
    int c10 = 0, c18 = 0, c28 = 0;
    double *rawDt = NULL;
    int nd = (n >= 2) ? (n - 1) : 0;
    if (nd > 0) {
        rawDt = (double *)malloc(sizeof(double) * nd);
        double *dt = (double *)malloc(sizeof(double) * nd);
        for (int i = 0; i < nd; ++i) {
            double d = (double)(s->ts[bestS + i + 1] - s->ts[bestS + i]) / 1e6;
            rawDt[i] = d;
            dt[i] = d;
            if (d > 10.5) c10++;
            if (d > 18.5) c18++;
            if (d > 28.0) c28++;
        }
        qsort(dt, nd, sizeof(double), cmpDouble);
        p50 = dt[nd / 2];
        p90 = dt[(int)(nd * 0.90) >= nd ? nd - 1 : (int)(nd * 0.90)];
        p95 = dt[(int)(nd * 0.95) >= nd ? nd - 1 : (int)(nd * 0.95)];
        p99 = dt[(int)(nd * 0.99) >= nd ? nd - 1 : (int)(nd * 0.99)];
        maxDt = dt[nd - 1];
        free(dt);
    }

    uint64_t dLatches = s->last.latches - s->first.latches;
    uint64_t dNextRef = s->last.nextRefresh - s->first.nextRefresh;
    uint64_t dBefFQ   = s->last.beforeFenceQuery - s->first.beforeFenceQuery;
    uint64_t dUntilFR = s->last.untilFenceReady - s->first.untilFenceReady;
    uint64_t dQueued  = s->last.nextQueuedAtLatch - s->first.nextQueuedAtLatch;
    uint64_t dJobs    = s->last.timedJobs - s->first.timedJobs;
    uint64_t dBusyMs  = s->last.busyMs - s->first.busyMs;
    uint64_t dOver8   = s->last.jobsOver8 - s->first.jobsOver8;
    uint64_t dOver16  = s->last.jobsOver16 - s->first.jobsOver16;
    uint64_t dOver33  = s->last.jobsOver33 - s->first.jobsOver33;
    uint64_t dIfpc    = s->last.ifpcCount - s->first.ifpcCount;
    uint64_t dEarly   = s->last.earlyRaises - s->first.earlyRaises;
    uint64_t dHint    = s->last.hintRaises - s->first.hintRaises;
    uint64_t dMaintB  = s->last.maintBatches - s->first.maintBatches;
    double dMaintMs   = (double)(s->last.maintNs - s->first.maintNs) / 1e6;
    uint64_t dBoAlloc = s->last.boAllocs - s->first.boAllocs;
    uint64_t dViewNew = s->last.viewNew - s->first.viewNew;
    uint64_t dCpOver  = s->last.cpSpanOverFrame - s->first.cpSpanOverFrame;
    uint64_t dSubOver = s->last.subToStartOverFrame - s->first.subToStartOverFrame;
    uint64_t dDetFull = s->last.detachFull - s->first.detachFull;
    uint64_t dDetTwo  = s->last.detachTwo - s->first.detachTwo;
    uint64_t dDetRej  = s->last.detachRej - s->first.detachRej;
    double denom = dLatches > 0 ? (double)dLatches : 1.0;

    printf("\n=== %s ===\n", name);
    printf("  FPS   : avg=%5.1f fps | frames=%d (latch=%llu) active=%.1fms | p50=%.2f p90=%.2f p95=%.2f p99=%.2f max=%.2fms | >10.5=%d >18.5=%d >28=%d\n",
           avgFps, n, (unsigned long long)dLatches, activeMs, p50, p90, p95, p99, maxDt, c10, c18, c28);
    printf("  DPU   : nextRef=%llu (BefFQ[CPU]=%llu, UntilFR[GPU]=%llu) | Queued=%llu | detach(full=%llu two=%llu rej=%llu)\n",
           (unsigned long long)dNextRef, (unsigned long long)dBefFQ, (unsigned long long)dUntilFR,
           (unsigned long long)dQueued, (unsigned long long)dDetFull, (unsigned long long)dDetTwo, (unsigned long long)dDetRej);
    printf("  GPU   : clk=%llu/%llu/%llu MHz | bus=%llu..%llu MB/s | jobs=%llu (%.1f/f) busy=%llums (%.2fms/f) | >8=%llu >16=%llu >33=%llu | phases(cp=%llu sub=%llu)\n",
           (unsigned long long)s->minMHz, (unsigned long long)(s->sumMHz / (s->mhzN ? s->mhzN : 1)), (unsigned long long)s->maxMHz,
           (unsigned long long)s->minBus, (unsigned long long)s->maxBus,
           (unsigned long long)dJobs, (double)dJobs / denom, (unsigned long long)dBusyMs, (double)dBusyMs / denom,
           (unsigned long long)dOver8, (unsigned long long)dOver16, (unsigned long long)dOver33,
           (unsigned long long)dCpOver, (unsigned long long)dSubOver);
    printf("  MEM   : CacheMaint=%llu (%.2fms, %.1fMB) | BoAllocs=%llu ViewNew=%llu | IFPC=%llu earlyR=%llu hintR=%llu | clkTrace=",
           (unsigned long long)dMaintB, dMaintMs, (double)(s->last.maintBytes - s->first.maintBytes) / (1024.0 * 1024.0),
           (unsigned long long)dBoAlloc, (unsigned long long)dViewNew,
           (unsigned long long)dIfpc, (unsigned long long)dEarly, (unsigned long long)dHint);
    for (int i = 0; i < s->mhzTraceN; ++i) printf("%s%llu", i ? "->" : "", (unsigned long long)s->mhzTrace[i]);
    printf("\n");
    if (nd > 0) {
        printf("  DT[0..11]:");
        int lim = nd < 12 ? nd : 12;
        for (int i = 0; i < lim; ++i) printf(" %.1f", rawDt[i]);
        printf("\n  OUTLIERS(>12.5ms):");
        int shown = 0;
        for (int i = 0; i < nd; ++i) {
            if (rawDt[i] > 12.5) {
                if (shown < 20) printf(" f%d=%.1f", i, rawDt[i]);
                shown++;
            }
        }
        if (shown == 0) printf(" none");
        else if (shown > 20) printf(" ... (+%d more)", shown - 20);
        printf("\n");
    }
    fflush(stdout);
    free(rawDt);
    free(s->ts);
    s->ts = NULL;
}

static void pumpRunLoop(double seconds) {
    NSDate *end = [NSDate dateWithTimeIntervalSinceNow:seconds];
    while ([end timeIntervalSinceNow] > 0) {
        [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.004]];
    }
}

static void runCmd(const char *cmd) { int rc = system(cmd); (void)rc; }

typedef void (^TickBlock)(double elapsedSec);

typedef struct {
    volatile int active;
    uint64_t t0;
    double duration;
    __unsafe_unretained TickBlock block;
} DLState;

static CVReturn dlCallback(CVDisplayLinkRef dl, const CVTimeStamp *inNow, const CVTimeStamp *inOut,
                           CVOptionFlags flagsIn, CVOptionFlags *flagsOut, void *ctx) {
    (void)dl; (void)inNow; (void)inOut; (void)flagsIn; (void)flagsOut;
    DLState *st = (DLState *)ctx;
    if (!st->active) return kCVReturnSuccess;
    double sec = (double)(nowNs() - st->t0) / 1e9;
    if (sec >= st->duration) {
        st->active = 0;
        return kCVReturnSuccess;
    }
    TickBlock blk = st->block;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (st->active) blk(sec);
    });
    return kCVReturnSuccess;
}

static void runWithDisplayLink(double durationSec, TickBlock blk) {
    CVDisplayLinkRef dl = NULL;
    CVDisplayLinkCreateWithActiveCGDisplays(&dl);
    DLState st = { 1, nowNs(), durationSec, blk };
    CVDisplayLinkSetOutputCallback(dl, dlCallback, &st);
    CVDisplayLinkStart(dl);
    while (st.active) {
        [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.004]];
    }
    CVDisplayLinkStop(dl);
    CVDisplayLinkRelease(dl);
    pumpRunLoop(0.15);
}

static void sendMouseMove(CGFloat x, CGFloat y) {
    CGEventRef ev = CGEventCreateMouseEvent(NULL, kCGEventMouseMoved, CGPointMake(x, y), kCGMouseButtonLeft);
    if (ev) { CGEventPost(kCGHIDEventTap, ev); CFRelease(ev); }
}

static void sendCmdSpace(void) {
    CGEventRef dn = CGEventCreateKeyboardEvent(NULL, 49, true);
    CGEventRef up = CGEventCreateKeyboardEvent(NULL, 49, false);
    if (dn && up) {
        CGEventSetFlags(dn, kCGEventFlagMaskCommand);
        CGEventSetFlags(up, kCGEventFlagMaskCommand);
        CGEventPost(kCGHIDEventTap, dn);
        usleep(20000);
        CGEventPost(kCGHIDEventTap, up);
    }
    if (dn) CFRelease(dn);
    if (up) CFRelease(up);
}

static void sendScrollPixels(int32_t dy) {
    CGEventRef ev = CGEventCreateScrollWheelEvent(NULL, kCGScrollEventUnitPixel, 1, dy);
    if (ev) { CGEventPost(kCGHIDEventTap, ev); CFRelease(ev); }
}

@interface AuditApp : NSObject <NSApplicationDelegate>
@end

@implementation AuditApp
- (void)applicationDidFinishLaunching:(NSNotification *)n {
    (void)n;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.3 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        [self runAll];
        [NSApp terminate:nil];
    });
}

- (NSWindow *)makeGlassWin:(NSRect)r title:(NSString *)t blur:(BOOL)blur {
    NSWindow *w = [[NSWindow alloc] initWithContentRect:r
                                              styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                         NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                                                backing:NSBackingStoreBuffered
                                                  defer:NO];
    w.title = t;
    w.collectionBehavior = NSWindowCollectionBehaviorFullScreenPrimary;
    if (blur) {
        NSVisualEffectView *vev = [[NSVisualEffectView alloc] initWithFrame:NSMakeRect(0, 0, r.size.width, r.size.height)];
        vev.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        vev.blendingMode = NSVisualEffectBlendingModeBehindWindow;
        vev.material = NSVisualEffectMaterialSidebar;
        vev.state = NSVisualEffectStateActive;
        w.contentView = vev;
    } else {
        NSView *v = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, r.size.width, r.size.height)];
        v.wantsLayer = YES;
        v.layer.backgroundColor = [NSColor colorWithCalibratedRed:0.15 green:0.20 blue:0.30 alpha:1.0].CGColor;
        w.contentView = v;
    }
    return w;
}

- (void)runAll {
    Sampler s;
    pthread_t th;

    // Prepare realistic desktop (Finder + Safari visible)
    runCmd("open -a Finder && osascript -e 'tell application \"Finder\" to set bounds of front window to {180, 180, 1020, 740}' >/dev/null 2>&1 || true");
    pumpRunLoop(0.6);

    // S1: Cold-start Mission Control after 1.5s idle
    pumpRunLoop(1.5);
    startSampler(&s, &th);
    runCmd("open -a \"Mission Control\"");
    pumpRunLoop(0.95);
    stopAndPrint("S1_MissionControl_Enter_Cold", &s, th);
    pumpRunLoop(0.35);

    startSampler(&s, &th);
    runCmd("open -a \"Mission Control\"");
    pumpRunLoop(0.95);
    stopAndPrint("S1b_MissionControl_Exit_Warm", &s, th);
    pumpRunLoop(0.4);

    // S2: Warm Mission Control Enter/Exit
    startSampler(&s, &th);
    runCmd("open -a \"Mission Control\"");
    pumpRunLoop(0.95);
    stopAndPrint("S2_MissionControl_Enter_Warm", &s, th);
    pumpRunLoop(0.35);

    startSampler(&s, &th);
    runCmd("open -a \"Mission Control\"");
    pumpRunLoop(0.95);
    stopAndPrint("S2b_MissionControl_Exit_Warm", &s, th);
    pumpRunLoop(0.4);

    // S3: Finder Genie Minimize / Unminimize
    startSampler(&s, &th);
    runCmd("osascript -e 'tell application \"Finder\" to set collapsed of front window to true' >/dev/null");
    pumpRunLoop(0.85);
    stopAndPrint("S3_Finder_Minimize_Genie", &s, th);
    pumpRunLoop(0.35);

    startSampler(&s, &th);
    runCmd("osascript -e 'tell application \"Finder\" to set collapsed of window 1 to false' >/dev/null");
    pumpRunLoop(0.85);
    stopAndPrint("S3b_Finder_Unminimize_Genie", &s, th);
    pumpRunLoop(0.4);

    // S4: Dock Hover Sweep (mouse smoothly across bottom Dock at 120Hz)
    {
        sendMouseMove(250, 1020);
        pumpRunLoop(0.3);
        startSampler(&s, &th);
        runWithDisplayLink(1.4, ^(double sec) {
            CGFloat x = 220.0 + 1060.0 * (0.5 - 0.5 * cos(sec * M_PI / 0.7));
            sendMouseMove(x, 1020.0);
        });
        stopAndPrint("S4_Dock_Hover_Sweep_120Hz", &s, th);
        sendMouseMove(600, 400);
        pumpRunLoop(0.3);
    }

    // S5: Spotlight Open & Close (Cmd+Space)
    {
        startSampler(&s, &th);
        sendCmdSpace();
        pumpRunLoop(0.75);
        stopAndPrint("S5_Spotlight_Open", &s, th);
        pumpRunLoop(0.25);
        startSampler(&s, &th);
        sendCmdSpace();
        pumpRunLoop(0.65);
        stopAndPrint("S5b_Spotlight_Close", &s, th);
        pumpRunLoop(0.3);
    }

    // S6: Apps.app Overlay Open & Close
    {
        startSampler(&s, &th);
        runCmd("open -a Apps");
        pumpRunLoop(1.0);
        stopAndPrint("S6_Apps_Overlay_Open", &s, th);
        pumpRunLoop(0.4);
        startSampler(&s, &th);
        runCmd("osascript -e 'tell application \"Apps\" to quit' 2>/dev/null || killall Apps 2>/dev/null || true");
        pumpRunLoop(0.9);
        stopAndPrint("S6b_Apps_Overlay_Close", &s, th);
        pumpRunLoop(0.4);
    }

    [NSApp activateIgnoringOtherApps:YES];

    // S7: Opaque Window Move via CVDisplayLink (120Hz)
    NSWindow *opaqueW = [self makeGlassWin:NSMakeRect(200, 200, 880, 560) title:@"Opaque CVDisplayLink" blur:NO];
    [opaqueW makeKeyAndOrderFront:nil];
    pumpRunLoop(0.35);
    {
        startSampler(&s, &th);
        runWithDisplayLink(1.5, ^(double sec) {
            CGFloat x = 200.0 + 360.0 * (0.5 - 0.5 * cos(sec * 2.0 * M_PI));
            CGFloat y = 180.0 + 180.0 * sin(sec * 2.0 * M_PI);
            [opaqueW setFrameOrigin:NSMakePoint(x, y)];
        });
        stopAndPrint("S7_WindowMove_Opaque_CVDL_120Hz", &s, th);
    }
    [opaqueW orderOut:nil];
    pumpRunLoop(0.3);

    // S8: Glass Window Move 880x560 via CVDisplayLink (120Hz)
    NSWindow *glassW = [self makeGlassWin:NSMakeRect(200, 200, 880, 560) title:@"Glass 880x560" blur:YES];
    [glassW makeKeyAndOrderFront:nil];
    pumpRunLoop(0.35);
    {
        startSampler(&s, &th);
        runWithDisplayLink(1.5, ^(double sec) {
            CGFloat x = 200.0 + 360.0 * (0.5 - 0.5 * cos(sec * 2.0 * M_PI));
            CGFloat y = 180.0 + 180.0 * sin(sec * 2.0 * M_PI);
            [glassW setFrameOrigin:NSMakePoint(x, y)];
        });
        stopAndPrint("S8_WindowMove_Glass_880x560_CVDL", &s, th);
    }
    pumpRunLoop(0.3);

    // S9: Large Glass Window Move 1200x760 via CVDisplayLink (120Hz)
    [glassW setFrame:NSMakeRect(120, 120, 1200, 760) display:YES];
    pumpRunLoop(0.35);
    {
        startSampler(&s, &th);
        runWithDisplayLink(1.5, ^(double sec) {
            CGFloat x = 80.0 + 180.0 * (0.5 - 0.5 * cos(sec * 2.0 * M_PI));
            CGFloat y = 100.0 + 120.0 * sin(sec * 2.0 * M_PI);
            [glassW setFrameOrigin:NSMakePoint(x, y)];
        });
        stopAndPrint("S9_WindowMove_Glass_1200x760_CVDL", &s, th);
    }
    pumpRunLoop(0.3);

    // S10: Two Overlapping Glass Windows Drag (120Hz)
    [glassW setFrame:NSMakeRect(200, 180, 880, 560) display:YES];
    NSWindow *glassW2 = [self makeGlassWin:NSMakeRect(340, 240, 780, 500) title:@"Glass Top Overlap" blur:YES];
    [glassW2 makeKeyAndOrderFront:nil];
    pumpRunLoop(0.35);
    {
        startSampler(&s, &th);
        runWithDisplayLink(1.5, ^(double sec) {
            CGFloat x = 220.0 + 360.0 * (0.5 - 0.5 * cos(sec * 2.0 * M_PI));
            CGFloat y = 180.0 + 180.0 * sin(sec * 2.0 * M_PI);
            [glassW2 setFrameOrigin:NSMakePoint(x, y)];
        });
        stopAndPrint("S10_TwoOverlappingGlass_Drag_CVDL", &s, th);
    }
    [glassW2 orderOut:nil];
    pumpRunLoop(0.3);

    // S11: Glass Window Live Resize via CVDisplayLink (120Hz)
    {
        startSampler(&s, &th);
        runWithDisplayLink(1.5, ^(double sec) {
            double wave = 0.5 - 0.5 * cos(sec * 2.0 * M_PI);
            NSRect r = NSMakeRect(200, 160, 620 + 480 * wave, 420 + 300 * wave);
            [glassW setFrame:r display:YES];
        });
        stopAndPrint("S11_WindowResize_Glass_CVDL", &s, th);
    }
    [glassW setFrame:NSMakeRect(200, 180, 880, 560) display:YES];
    pumpRunLoop(0.3);

    // S12: Cold-Wake CoreAnimation 24 Layers after 1.5s idle
    {
        NSView *caHost = [[NSView alloc] initWithFrame:glassW.contentView.bounds];
        caHost.wantsLayer = YES;
        [glassW.contentView addSubview:caHost];
        for (int i = 0; i < 24; ++i) {
            CALayer *l = [CALayer layer];
            l.bounds = CGRectMake(0, 0, 110, 110);
            l.position = CGPointMake(100 + (i % 6) * 135, 95 + (i / 6) * 130);
            l.cornerRadius = 22;
            l.backgroundColor = [NSColor colorWithCalibratedHue:(i / 24.0) saturation:0.75 brightness:0.95 alpha:0.85].CGColor;
            l.shadowOpacity = 0.35;
            l.shadowRadius = 10;
            [caHost.layer addSublayer:l];
        }
        pumpRunLoop(1.5); // Let GPU settle to 231 MHz + IFPC
        startSampler(&s, &th);
        for (CALayer *l in caHost.layer.sublayers) {
            CABasicAnimation *rot = [CABasicAnimation animationWithKeyPath:@"transform.rotation.z"];
            rot.fromValue = @0; rot.toValue = @(2.0 * M_PI); rot.duration = 1.6; rot.repeatCount = HUGE_VALF;
            [l addAnimation:rot forKey:@"rot"];
        }
        pumpRunLoop(1.2);
        stopAndPrint("S12_ColdWake_CoreAnim_24Layers", &s, th);
        [caHost removeFromSuperview];
        pumpRunLoop(0.3);
    }

    // S13: FullScreen Enter & Exit
    {
        startSampler(&s, &th);
        [glassW toggleFullScreen:nil];
        pumpRunLoop(1.5);
        stopAndPrint("S13_FullScreen_Enter", &s, th);
        pumpRunLoop(0.5);

        startSampler(&s, &th);
        [glassW toggleFullScreen:nil];
        pumpRunLoop(1.5);
        stopAndPrint("S13b_FullScreen_Exit", &s, th);
        pumpRunLoop(0.3);
    }

    // S14: Finder Real Smooth Scroll (120Hz pixel wheel events)
    {
        [glassW orderOut:nil];
        runCmd("open -a Finder && osascript -e 'tell application \"Finder\" to open folder \"Applications\" of startup disk' >/dev/null 2>&1 || true");
        pumpRunLoop(0.7);
        sendMouseMove(600, 450);
        pumpRunLoop(0.2);
        startSampler(&s, &th);
        runWithDisplayLink(1.4, ^(double sec) {
            int32_t dy = (sec < 0.7) ? -14 : 14;
            sendScrollPixels(dy);
        });
        stopAndPrint("S14_Finder_SmoothScroll_120Hz", &s, th);
        pumpRunLoop(0.3);
    }
}
@end

int main(void) {
    @autoreleasepool {
        mach_timebase_info(&gTb);
        gDisplaySvc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("NativeLegacyDisplay"));
        gGpuSvc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("IOAccelerator"));
        printf("Audit init: display=%u gpu=%u\n", (unsigned)gDisplaySvc, (unsigned)gGpuSvc);
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        AuditApp *delegate = [[AuditApp alloc] init];
        app.delegate = delegate;
        [app run];
        if (gDisplaySvc) IOObjectRelease(gDisplaySvc);
        if (gGpuSvc) IOObjectRelease(gGpuSvc);
        return 0;
    }
}
