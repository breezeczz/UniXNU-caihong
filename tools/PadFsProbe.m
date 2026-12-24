#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <QuartzCore/QuartzCore.h>
#import <WebKit/WebKit.h>
#import <sys/sysctl.h>
#import <stdio.h>
#import <stdlib.h>
#import <string.h>

static int set_hz(int targetHz) {
    CGDirectDisplayID did = CGMainDisplayID();
    CGDisplayModeRef cur = CGDisplayCopyDisplayMode(did);
    if (!cur) return -1;
    size_t cw = CGDisplayModeGetWidth(cur), ch = CGDisplayModeGetHeight(cur);
    size_t cpw = CGDisplayModeGetPixelWidth(cur), cph = CGDisplayModeGetPixelHeight(cur);
    double chz = CGDisplayModeGetRefreshRate(cur);
    CGDisplayModeRelease(cur);
    if ((int)(chz + 0.5) == targetHz) return 0;

    CFArrayRef modes = CGDisplayCopyAllDisplayModes(did, NULL);
    if (!modes) return -2;
    CFIndex n = CFArrayGetCount(modes);
    int rc = -3;
    for (CFIndex i = 0; i < n; i++) {
        CGDisplayModeRef m = (CGDisplayModeRef)CFArrayGetValueAtIndex(modes, i);
        if (CGDisplayModeGetWidth(m) == cw && CGDisplayModeGetHeight(m) == ch &&
            CGDisplayModeGetPixelWidth(m) == cpw && CGDisplayModeGetPixelHeight(m) == cph &&
            (int)(CGDisplayModeGetRefreshRate(m) + 0.5) == targetHz) {
            rc = (int)CGDisplaySetDisplayMode(did, m, NULL);
            break;
        }
    }
    CFRelease(modes);
    return rc;
}

static void print_pacing(const char *tag) {
    char buf[2048] = {};
    size_t sz = sizeof(buf) - 1;
    if (sysctlbyname("hw.opd2404_display_pacing", buf, &sz, NULL, 0) == 0) {
        buf[sz] = 0;
        for (size_t i = 0; i < sz; i++) if (buf[i] == '\n') buf[i] = ' ';
        printf("%s PACING: %s\n", tag, buf);
    }
    int hz = 0; sz = sizeof(hz);
    if (sysctlbyname("hw.opd2404_panel_hz", &hz, &sz, NULL, 0) == 0) {
        printf("%s PANEL_HZ=%d\n", tag, hz);
    }
    fflush(stdout);
}

@interface FSProbe : NSObject <NSWindowDelegate>
@property (strong) NSWindow *win;
@property (assign) double tStart;
@property (assign) int roundsLeft;
@property (assign) BOOL inFs;
@property (assign) BOOL heavy;
@end

@implementation FSProbe
- (void)windowWillEnterFullScreen:(NSNotification *)n {
    self.tStart = CACurrentMediaTime();
    printf("EVENT willEnter t=%.4f\n", self.tStart);
    print_pacing("PRE_ENTER");
}
- (void)windowDidEnterFullScreen:(NSNotification *)n {
    double now = CACurrentMediaTime();
    printf("EVENT didEnter t=%.4f dur=%.1fms\n", now, (now - self.tStart) * 1000.0);
    print_pacing("POST_ENTER");
    self.inFs = YES;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(1.0 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        [self.win toggleFullScreen:nil];
    });
}
- (void)windowWillExitFullScreen:(NSNotification *)n {
    self.tStart = CACurrentMediaTime();
    printf("EVENT willExit t=%.4f\n", self.tStart);
    print_pacing("PRE_EXIT");
}
- (void)windowDidExitFullScreen:(NSNotification *)n {
    double now = CACurrentMediaTime();
    printf("EVENT didExit t=%.4f dur=%.1fms\n", now, (now - self.tStart) * 1000.0);
    print_pacing("POST_EXIT");
    self.inFs = NO;
    self.roundsLeft--;
    if (self.roundsLeft > 0) {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.8 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
            [self.win toggleFullScreen:nil];
        });
    } else {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.3 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
            [NSApp terminate:nil];
        });
    }
}
@end

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc >= 3 && strcmp(argv[1], "--set-hz") == 0) {
            int hz = atoi(argv[2]);
            int rc = set_hz(hz);
            printf("set_hz(%d) -> %d\n", hz, rc);
            return rc == 0 ? 0 : 1;
        }
        BOOL heavy = (argc >= 2 && strcmp(argv[1], "--heavy") == 0);
        int rounds = (argc >= 3) ? atoi(argv[2]) : 1;

        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];

        NSRect rect = NSMakeRect(160, 120, 1180, 820);
        NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                  NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable |
                                  NSWindowStyleMaskFullSizeContentView;
        NSWindow *win = [[NSWindow alloc] initWithContentRect:rect
                                                    styleMask:style
                                                      backing:NSBackingStoreBuffered
                                                        defer:NO];
        win.title = heavy ? @"Heavy Fullscreen Probe" : @"Light Fullscreen Probe";
        win.collectionBehavior = NSWindowCollectionBehaviorFullScreenPrimary;

        NSSplitView *split = [[NSSplitView alloc] initWithFrame:NSMakeRect(0, 0, 1180, 820)];
        split.vertical = YES;
        split.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;

        NSVisualEffectView *vev = [[NSVisualEffectView alloc] initWithFrame:NSMakeRect(0, 0, 260, 820)];
        vev.blendingMode = NSVisualEffectBlendingModeBehindWindow;
        vev.material = NSVisualEffectMaterialSidebar;
        vev.state = NSVisualEffectStateActive;
        [split addSubview:vev];

        if (heavy) {
            WKWebView *web = [[WKWebView alloc] initWithFrame:NSMakeRect(260, 0, 920, 820)];
            NSMutableString *html = [NSMutableString stringWithString:
                @"<html><body style='margin:0;font-family:-apple-system;background:linear-gradient(135deg,#1e3c72,#2a5298);color:white;padding:30px'>"
                 "<h1>Heavy Fullscreen Resize Test</h1><div style='display:grid;grid-template-columns:repeat(4,1fr);gap:16px'>"];
            for (int i = 0; i < 64; i++) {
                [html appendFormat:@"<div style='background:rgba(255,255,255,0.16);backdrop-filter:blur(12px);border-radius:16px;padding:18px;box-shadow:0 8px 24px rgba(0,0,0,0.25)'>Card #%d<br><small>Liquid Glass Grid</small></div>", i];
            }
            [html appendString:@"</div></body></html>"];
            [web loadHTMLString:html baseURL:[NSURL URLWithString:@"about:blank"]];
            [split addSubview:web];
        } else {
            NSVisualEffectView *right = [[NSVisualEffectView alloc] initWithFrame:NSMakeRect(260, 0, 920, 820)];
            right.material = NSVisualEffectMaterialWindowBackground;
            right.state = NSVisualEffectStateActive;
            [split addSubview:right];
        }
        win.contentView = split;

        FSProbe *probe = [[FSProbe alloc] init];
        probe.win = win;
        probe.roundsLeft = rounds;
        probe.heavy = heavy;
        win.delegate = probe;

        [win makeKeyAndOrderFront:nil];
        [app activateIgnoringOtherApps:YES];

        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(1.2 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
            [win toggleFullScreen:nil];
        });
        [app run];
    }
    return 0;
}
