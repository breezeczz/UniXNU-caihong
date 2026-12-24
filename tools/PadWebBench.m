// Native macOS WebKit (Safari engine + WebKit.GPU Metal) runner for Speedometer 3.1 and MotionMark 1.3.
// Usage:
//   PadWebBench speedometer [out.json]
//   PadWebBench motionmark [out.json]
//   PadWebBench set-hz <120|144>
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <WebKit/WebKit.h>
#import <stdio.h>
#import <stdlib.h>
#import <string.h>

static int set_panel_hz(int targetHz) {
    CGDirectDisplayID did = CGMainDisplayID();
    CGDisplayModeRef cur = CGDisplayCopyDisplayMode(did);
    if (!cur) return -1;
    size_t cw = CGDisplayModeGetWidth(cur), ch = CGDisplayModeGetHeight(cur);
    size_t cpw = CGDisplayModeGetPixelWidth(cur), cph = CGDisplayModeGetPixelHeight(cur);
    double chz = CGDisplayModeGetRefreshRate(cur);
    CGDisplayModeRelease(cur);
    if ((int)(chz + 0.5) == targetHz) {
        printf("Display already at %d Hz\n", targetHz);
        return 0;
    }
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
    printf("CGDisplaySetDisplayMode(%d Hz) rc=%d\n", targetHz, rc);
    return rc;
}

@interface WebBenchDelegate : NSObject <NSApplicationDelegate, WKNavigationDelegate>
@property (strong) NSWindow *win;
@property (strong) WKWebView *web;
@property (copy) NSString *suite;
@property (copy) NSString *outPath;
@property (strong) NSTimer *timer;
@property (assign) CFAbsoluteTime startT;
@property (assign) int ticks;
@property (assign) BOOL started;
@end

@implementation WebBenchDelegate

- (void)finishWithJSON:(NSString *)jsonText exitCode:(int)code {
    [self.timer invalidate];
    self.timer = nil;
    if (jsonText.length > 0) {
        printf("%s\n", jsonText.UTF8String);
        fflush(stdout);
        if (self.outPath.length > 0) {
            [jsonText writeToFile:self.outPath atomically:YES encoding:NSUTF8StringEncoding error:nil];
        }
    }
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.5 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        exit(code);
    });
}

- (void)pollTick:(NSTimer *)t {
    (void)t;
    self.ticks++;
    if (self.ticks > 420) {
        fprintf(stderr, "TIMEOUT after %d s\n", self.ticks);
        [self finishWithJSON:@"" exitCode:2];
        return;
    }
    if ([self.suite isEqualToString:@"speedometer"]) {
        NSString *js =
            @"(function(){"
             "var sc=document.querySelector('#result-number');"
             "var s=sc?sc.textContent.trim():'';"
             "var cf=document.querySelector('#confidence-number');"
             "var c=cf?cf.textContent.trim():'';"
             "var p=document.querySelector('#info-label');"
             "var pt=p?p.textContent.trim():'';"
             "var done=(s.length>0 && (location.hash==='#summary' || s.length>0));"
             "if(!done){"
             "  if(location.hash==='' && pt==='' && document.readyState==='complete' && window.benchmarkClient && typeof window.benchmarkClient.start==='function'){"
             "    window.benchmarkClient.start();"
             "    return JSON.stringify({done:false,action:'started'});"
             "  }"
             "  return JSON.stringify({done:false,hash:location.hash,prog:pt});"
             "}"
             "return JSON.stringify({done:true,suite:'Speedometer3.1-WebKit',score:s,confidence:c});"
             "})();";
        [self.web evaluateJavaScript:js completionHandler:^(id res, NSError *err) {
            if (err || ![res isKindOfClass:[NSString class]]) return;
            NSData *d = [(NSString *)res dataUsingEncoding:NSUTF8StringEncoding];
            NSDictionary *o = [NSJSONSerialization JSONObjectWithData:d options:0 error:nil];
            if ([o[@"done"] boolValue]) {
                double el = CFAbsoluteTimeGetCurrent() - self.startT;
                NSMutableDictionary *out = [o mutableCopy];
                out[@"elapsedSec"] = @(round(el * 10.0) / 10.0);
                NSData *jd = [NSJSONSerialization dataWithJSONObject:out options:NSJSONWritingPrettyPrinted error:nil];
                NSString *jsOut = [[NSString alloc] initWithData:jd encoding:NSUTF8StringEncoding];
                fprintf(stderr, "Speedometer 3.1 (WebKit) DONE in %.1fs: %s %s\n",
                        el, [o[@"score"] UTF8String], [o[@"confidence"] UTF8String]);
                [self finishWithJSON:jsOut exitCode:0];
            } else if (self.ticks % 10 == 0) {
                fprintf(stderr, "  [t=%ds] hash=%s prog=%s\n", self.ticks,
                        [o[@"hash"] UTF8String] ?: "", [o[@"prog"] UTF8String] ?: "");
                fflush(stderr);
            }
        }];
    } else {
        NSString *js =
            @"(function(){"
             "var r=document.querySelector('#results');"
             "var sc=document.querySelector('#results .score');"
             "var s=sc?sc.textContent.trim():'';"
             "var done=(r && r.classList.contains('selected') && s.length>0);"
             "if(!done){"
             "  var sb=document.querySelector('#start-button');"
             "  var fl=(document.querySelector('#frame-rate-label')?document.querySelector('#frame-rate-label').textContent:'').replace(/\\u00a0/g,'').trim();"
             "  if(!window.__padStarted && sb && !sb.disabled && fl.length>0 && typeof window.benchmarkController!=='undefined'){"
             "    window.__padStarted=true;"
             "    sb.click();"
             "    return JSON.stringify({done:false,action:'started'});"
             "  }"
             "  return JSON.stringify({done:false,cls:document.querySelector('#running')?document.querySelector('#running').className:''});"
             "}"
             "var cf=document.querySelector('#results .confidence');"
             "var rows=[];"
             "var trs=document.querySelectorAll('#results-score tr');"
             "for(var i=0;i<trs.length;i++){"
             "  var cells=[]; var tds=trs[i].querySelectorAll('td,th');"
             "  for(var j=0;j<tds.length;j++) cells.push(tds[j].textContent.trim());"
             "  if(cells.length>=2) rows.push(cells);"
             "}"
             "return JSON.stringify({done:true,suite:'MotionMark1.3-WebKit',score:s,confidence:cf?cf.textContent.trim():'',rows:rows});"
             "})();";
        [self.web evaluateJavaScript:js completionHandler:^(id res, NSError *err) {
            if (err || ![res isKindOfClass:[NSString class]]) return;
            NSData *d = [(NSString *)res dataUsingEncoding:NSUTF8StringEncoding];
            NSDictionary *o = [NSJSONSerialization JSONObjectWithData:d options:0 error:nil];
            if ([o[@"done"] boolValue]) {
                double el = CFAbsoluteTimeGetCurrent() - self.startT;
                NSMutableDictionary *out = [o mutableCopy];
                out[@"elapsedSec"] = @(round(el * 10.0) / 10.0);
                NSData *jd = [NSJSONSerialization dataWithJSONObject:out options:NSJSONWritingPrettyPrinted error:nil];
                NSString *jsOut = [[NSString alloc] initWithData:jd encoding:NSUTF8StringEncoding];
                fprintf(stderr, "MotionMark 1.3 (WebKit) DONE in %.1fs: %s %s\n",
                        el, [o[@"score"] UTF8String], [o[@"confidence"] UTF8String]);
                [self finishWithJSON:jsOut exitCode:0];
            } else if (self.ticks % 15 == 0) {
                fprintf(stderr, "  [t=%ds] running (%s)\n", self.ticks,
                        [o[@"action"] UTF8String] ?: ([o[@"cls"] UTF8String] ?: ""));
                fflush(stderr);
            }
        }];
    }
}

- (void)applicationDidFinishLaunching:(NSNotification *)n {
    (void)n;
    NSRect frame = NSMakeRect(40, 60, 1400, 900);
    self.win = [[NSWindow alloc] initWithContentRect:frame
                                           styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable)
                                             backing:NSBackingStoreBuffered
                                               defer:NO];
    self.win.title = [NSString stringWithFormat:@"PadWebBench (%@)", self.suite];
    WKWebViewConfiguration *cfg = [[WKWebViewConfiguration alloc] init];
    self.web = [[WKWebView alloc] initWithFrame:NSMakeRect(0, 0, 1400, 900) configuration:cfg];
    self.web.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.web.navigationDelegate = self;
    self.win.contentView = self.web;
    [self.win makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];

    NSString *urlStr = [self.suite isEqualToString:@"speedometer"]
        ? @"https://browserbench.org/Speedometer3.1/?startAutomatically"
        : @"https://browserbench.org/MotionMark1.3/";
    self.startT = CFAbsoluteTimeGetCurrent();
    [self.web loadRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:urlStr]]];
    self.timer = [NSTimer scheduledTimerWithTimeInterval:1.0 target:self selector:@selector(pollTick:) userInfo:nil repeats:YES];
}

@end

int main(int argc, const char **argv) {
    @autoreleasepool {
        if (argc < 2) {
            fprintf(stderr, "usage: %s <speedometer|motionmark|set-hz> [arg]\n", argv[0]);
            return 2;
        }
        if (strcmp(argv[1], "set-hz") == 0) {
            int hz = (argc >= 3) ? atoi(argv[2]) : 120;
            return set_panel_hz(hz);
        }
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        WebBenchDelegate *del = [[WebBenchDelegate alloc] init];
        del.suite = [NSString stringWithUTF8String:argv[1]];
        if (argc >= 3) del.outPath = [NSString stringWithUTF8String:argv[2]];
        app.delegate = del;
        [app run];
    }
    return 0;
}
