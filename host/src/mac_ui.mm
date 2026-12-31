#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>
#import <AVFoundation/AVFoundation.h>
#import <QuartzCore/QuartzCore.h>
#include "mac_ui.h"
#include <algorithm>
#include <filesystem>

namespace {

NSString* ns(const std::string& s) {
    NSString* r = [NSString stringWithUTF8String:s.c_str()];
    return r ? r : @"";
}

// Limits a string to `max` characters (grapheme clusters), like Android's LengthFilter.
NSString* limit(NSString* s, int max) {
    if(max <= 0)
        return s;
    __block NSUInteger count = 0, end = 0;
    [s enumerateSubstringsInRange:NSMakeRange(0, s.length)
                          options:NSStringEnumerationByComposedCharacterSequences
                       usingBlock:^(NSString*, NSRange r, NSRange, BOOL* stop) {
                         if(count == (NSUInteger)max) {
                             *stop = YES;
                             return;
                         }
                         count++;
                         end = NSMaxRange(r);
                       }];
    return [s substringToIndex:end];
}

}  // namespace

// Keeps a text field within the game's character limit as the player types.
@interface ThumbsonsLimitFormatter : NSFormatter
@property(nonatomic) int maxChars;
@property(nonatomic) BOOL numeric;
@end

@implementation ThumbsonsLimitFormatter
- (NSString*)stringForObjectValue:(id)obj {
    return [obj isKindOfClass:[NSString class]] ? obj : @"";
}
- (BOOL)getObjectValue:(id*)obj forString:(NSString*)string errorDescription:(NSString**)error {
    *obj = string;
    return YES;
}
- (BOOL)isPartialStringValid:(NSString*)partial newEditingString:(NSString**)newString errorDescription:(NSString**)error {
    if(self.numeric) {
        NSCharacterSet* bad = [[NSCharacterSet decimalDigitCharacterSet] invertedSet];
        if([partial rangeOfCharacterFromSet:bad].location != NSNotFound)
            return NO;
    }
    NSString* cut = limit(partial, self.maxChars);
    if(cut.length != partial.length) {
        *newString = cut;
        return NO;
    }
    return YES;
}
@end

int MacUI::alert(const std::string& title, const std::string& message, const std::vector<std::string>& buttons) {
    @autoreleasepool {
        NSAlert* a = [[NSAlert alloc] init];
        a.messageText = ns(title);
        a.informativeText = ns(message);
        for(auto& b : buttons)
            [a addButtonWithTitle:ns(b)];
        if(buttons.empty())
            [a addButtonWithTitle:@"OK"];
        NSModalResponse r = [a runModal];
        long idx = (long)r - (long)NSAlertFirstButtonReturn;
        if(idx < 0 || (size_t)idx >= std::max<size_t>(buttons.size(), 1))
            idx = 0;
        return (int)idx;
    }
}

bool MacUI::askText(const std::string& title, const std::string& initial, const std::string& hint, int maxChars, bool numeric,
                    std::string& out) {
    @autoreleasepool {
        NSAlert* a = [[NSAlert alloc] init];
        a.messageText = ns(title.empty() ? "Enter text" : title);
        [a addButtonWithTitle:@"OK"];
        [a addButtonWithTitle:@"Cancel"];
        NSTextField* f = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 300, 24)];
        ThumbsonsLimitFormatter* fmt = [[ThumbsonsLimitFormatter alloc] init];
        fmt.maxChars = maxChars;
        fmt.numeric = numeric;
        f.formatter = fmt;
        f.stringValue = limit(ns(initial), maxChars);
        f.placeholderString = ns(hint);
        a.accessoryView = f;
        [a layout];
        a.window.initialFirstResponder = f;
        if([a runModal] != NSAlertFirstButtonReturn)
            return false;
        NSString* s = limit(f.stringValue ? f.stringValue : @"", maxChars);
        out = s.UTF8String ? s.UTF8String : "";
        return true;
    }
}

int MacUI::pick(const std::string& title, const std::vector<std::string>& choices, int initial) {
    @autoreleasepool {
        if(choices.empty())
            return 0;
        if(initial < 0 || (size_t)initial >= choices.size())
            initial = 0;
        NSAlert* a = [[NSAlert alloc] init];
        a.messageText = ns(title);
        [a addButtonWithTitle:@"OK"];
        NSPopUpButton* p = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(0, 0, 240, 28) pullsDown:NO];
        // Add through the menu so equal titles stay separate items (addItemWithTitle: merges duplicates).
        for(auto& c : choices)
            [p.menu addItemWithTitle:ns(c) action:nil keyEquivalent:@""];
        [p selectItemAtIndex:initial];
        a.accessoryView = p;
        [a layout];
        a.window.initialFirstResponder = p;
        [a runModal];
        long idx = (long)p.indexOfSelectedItem;
        return idx < 0 ? initial : (int)idx;
    }
}

namespace {
float g_magnify = 0;  // main thread only: local event monitors run while SDL pumps events
id g_magnifyMonitor = nil;
}  // namespace

void MacUI::installMagnifyMonitor() {
    if(g_magnifyMonitor)
        return;
    g_magnifyMonitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskMagnify
                                                             handler:^NSEvent*(NSEvent* e) {
                                                               g_magnify += (float)e.magnification;
                                                               return e;
                                                             }];
}

float MacUI::takeMagnify() {
    float m = g_magnify;
    g_magnify = 0;
    return m;
}

void MacUI::addMagnify(float m) {
    g_magnify += m;
}

// ---------------------------------------------------------------------------------------------------------------
// Web pages

bool MacUI::offerLink(const std::string& url) {
    @autoreleasepool {
        NSURLComponents* c = [NSURLComponents componentsWithString:ns(url)];
        NSString* scheme = c.scheme.lowercaseString;
        if(!c || !c.host.length || !([scheme isEqualToString:@"http"] || [scheme isEqualToString:@"https"]))
            return false;
        // The query and fragment can carry the device's IDs and EA tokens: the page opens without them.
        c.query = nil;
        c.fragment = nil;
        c.user = nil;
        c.password = nil;
        NSURL* clean = c.URL;
        if(!clean)
            return false;
        NSAlert* a = [[NSAlert alloc] init];
        a.messageText = @"Open this page in your browser?";
        a.informativeText = [NSString stringWithFormat:@"The game wants to show a page from %@.\n\nThe Thumbsons plays "
                                                        @"offline, and EA has closed the game's online services, so "
                                                        @"the page may no longer be there.",
                                                       c.host];
        [a addButtonWithTitle:@"Open in Browser"];
        [a addButtonWithTitle:@"Cancel"];
        if([a runModal] != NSAlertFirstButtonReturn)
            return false;
        return [[NSWorkspace sharedWorkspace] openURL:clean];
    }
}

// Shows a page that ships with the game. It may follow links inside itself (anchors); a click on any other link
// closes the page and is handed back, and nothing else may load into it.
@interface ThumbsonsPage : NSObject <WKNavigationDelegate, NSWindowDelegate>
@property(nonatomic, copy) NSString* clicked;
@property(nonatomic) BOOL loaded;
@property(nonatomic) BOOL modal;
@end

@implementation ThumbsonsPage
- (void)webView:(WKWebView*)web
    decidePolicyForNavigationAction:(WKNavigationAction*)action
                    decisionHandler:(void (^)(WKNavigationActionPolicy))decision {
    NSURL* u = action.request.URL;
    BOOL samePage = [u.scheme.lowercaseString isEqualToString:@"about"];
    if(action.navigationType == WKNavigationTypeLinkActivated && !samePage) {
        self.clicked = u.absoluteString;
        decision(WKNavigationActionPolicyCancel);
        [self close:nil];
        return;
    }
    // The page itself was loaded from a string (about:blank); nothing else is allowed in the frame.
    decision(samePage ? WKNavigationActionPolicyAllow : WKNavigationActionPolicyCancel);
}
- (void)webView:(WKWebView*)web didFinishNavigation:(WKNavigation*)nav {
    self.loaded = YES;
    if(web.title.length && web.window)
        web.window.title = web.title;
}
- (void)webView:(WKWebView*)web didFailNavigation:(WKNavigation*)nav withError:(NSError*)error {
    self.loaded = YES;
}
- (void)close:(id)sender {
    if(self.modal) {
        self.modal = NO;
        [NSApp stopModal];
    }
}
- (void)windowWillClose:(NSNotification*)n {
    [self close:nil];
}
@end

namespace {

void spinUntil(BOOL (^done)(void), double seconds) {
    NSDate* until = [NSDate dateWithTimeIntervalSinceNow:seconds];
    while(!done() && until.timeIntervalSinceNow > 0)
        [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
}

// Content rules that block every load from the network (images, styles, scripts, frames), compiled once.
WKContentRuleList* offlineRules() {
    static WKContentRuleList* rules = nil;
    static bool tried = false;
    if(tried)
        return rules;
    tried = true;
    NSString* path = [NSTemporaryDirectory() stringByAppendingPathComponent:@"thumbsons-webkit"];
    [[NSFileManager defaultManager] createDirectoryAtPath:path withIntermediateDirectories:YES attributes:nil error:nil];
    WKContentRuleListStore* store = [WKContentRuleListStore storeWithURL:[NSURL fileURLWithPath:path isDirectory:YES]];
    __block BOOL done = NO;
    // url-filter has no alternation: one rule per scheme.
    NSString* json = @"["
                     @"{\"trigger\":{\"url-filter\":\"^https?:\"},\"action\":{\"type\":\"block\"}},"
                     @"{\"trigger\":{\"url-filter\":\"^wss?:\"},\"action\":{\"type\":\"block\"}},"
                     @"{\"trigger\":{\"url-filter\":\"^ftp:\"},\"action\":{\"type\":\"block\"}}"
                     @"]";
    [store compileContentRuleListForIdentifier:@"thumbsons-offline"
                        encodedContentRuleList:json
                             completionHandler:^(WKContentRuleList* list, NSError* error) {
                               rules = list;
                               if(error)
                                   NSLog(@"The Thumbsons: offline page rules failed: %@", error);
                               done = YES;
                             }];
    spinUntil(^BOOL { return done; }, 10);
    return rules;
}

WKWebView* makePageView(ThumbsonsPage* page, NSRect frame, const std::string& html) {
    WKWebViewConfiguration* cfg = [[WKWebViewConfiguration alloc] init];
    cfg.websiteDataStore = [WKWebsiteDataStore nonPersistentDataStore];  // no cookies or cache kept
    if(WKContentRuleList* rules = offlineRules())
        [cfg.userContentController addContentRuleList:rules];
    WKWebView* web = [[WKWebView alloc] initWithFrame:frame configuration:cfg];
    web.navigationDelegate = page;
    [web loadHTMLString:ns(html) baseURL:nil];
    return web;
}

}  // namespace

std::string MacUI::showPage(const std::string& html, const std::string& closeLabel) {
    @autoreleasepool {
        const CGFloat W = 640, H = 480, bar = 52;
        ThumbsonsPage* page = [[ThumbsonsPage alloc] init];
        NSWindow* win = [[NSWindow alloc]
            initWithContentRect:NSMakeRect(0, 0, W, H)
                      styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable
                        backing:NSBackingStoreBuffered
                          defer:NO];
        win.releasedWhenClosed = NO;
        win.title = @"The Thumbsons";
        win.delegate = page;
        win.minSize = NSMakeSize(360, 260);
        WKWebView* web = makePageView(page, NSMakeRect(0, bar, W, H - bar), html);
        web.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        NSButton* close = [NSButton buttonWithTitle:ns(closeLabel.empty() ? "Close" : closeLabel)
                                             target:page
                                             action:@selector(close:)];
        close.keyEquivalent = @"\r";
        [close sizeToFit];
        NSRect f = close.frame;
        f.size.width = std::max<CGFloat>(f.size.width + 16, 96);
        f.origin = NSMakePoint(W - f.size.width - 16, (bar - f.size.height) / 2);
        close.frame = f;
        close.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
        // Esc closes it too.
        NSButton* esc = [NSButton buttonWithTitle:@"" target:page action:@selector(close:)];
        esc.keyEquivalent = @"\e";
        esc.frame = NSMakeRect(0, 0, 0, 0);
        [win.contentView addSubview:web];
        [win.contentView addSubview:close];
        [win.contentView addSubview:esc];
        [win center];
        page.modal = YES;
        [NSApp runModalForWindow:win];
        page.modal = NO;
        [win orderOut:nil];
        web.navigationDelegate = nil;
        return page.clicked.UTF8String ? page.clicked.UTF8String : "";
    }
}

bool MacUI::snapshotPage(const std::string& html, const std::string& pngPath) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        ThumbsonsPage* page = [[ThumbsonsPage alloc] init];
        NSWindow* win = [[NSWindow alloc] initWithContentRect:NSMakeRect(-5000, -5000, 640, 428)
                                                    styleMask:NSWindowStyleMaskBorderless
                                                      backing:NSBackingStoreBuffered
                                                        defer:NO];
        win.releasedWhenClosed = NO;
        WKWebView* web = makePageView(page, NSMakeRect(0, 0, 640, 428), html);
        [win.contentView addSubview:web];
        [win orderFront:nil];
        spinUntil(^BOOL { return page.loaded; }, 15);
        if(!page.loaded)
            return false;
        __block NSImage* image = nil;
        __block BOOL done = NO;
        [web takeSnapshotWithConfiguration:nil
                         completionHandler:^(NSImage* img, NSError* error) {
                           image = img;
                           done = YES;
                         }];
        spinUntil(^BOOL { return done; }, 15);
        [win orderOut:nil];
        if(!image)
            return false;
        CGImageRef cg = [image CGImageForProposedRect:nil context:nil hints:nil];
        if(!cg)
            return false;
        NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithCGImage:cg];
        NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        return [png writeToFile:ns(pngPath) atomically:YES];
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Videos

// The video's view: the player layer itself (layer-hosting), so it always fills the window. Clicks skip.
@interface ThumbsonsVideoView : NSView
@end

namespace {

struct Video {
    NSWindow* parent = nil;
    NSWindow* window = nil;  // borderless child window over the game window's content
    AVPlayer* player = nil;
    AVPlayerItem* item = nil;
    AVPlayerLayer* layer = nil;
    id endObserver = nil;
    id failObserver = nil;
    bool skippable = false;
    bool headless = false;           // test runs: muted, window never shown
    double started = 0;              // CACurrentMediaTime at start
    const char* endReason = nullptr;  // set once it's over: by its notifications, a skip, or a failure
};
Video g_video;
std::string g_lastVideoEnd;
bool g_videoMuted = false;  // tests only

NSRect contentRectOf(NSWindow* w) {
    return [w contentRectForFrameRect:w.frame];
}

void endVideo(const char* why) {
    if(!g_video.window)
        return;
    char where[64] = "";
    if(g_video.item.status == AVPlayerItemStatusReadyToPlay && CMTIME_IS_NUMERIC(g_video.item.duration))
        snprintf(where, sizeof(where), " at %.1f of %.1f s", CMTimeGetSeconds(g_video.player.currentTime),
                 CMTimeGetSeconds(g_video.item.duration));
    g_lastVideoEnd = std::string(why) + where;
    [g_video.player pause];
    if(g_video.endObserver)
        [[NSNotificationCenter defaultCenter] removeObserver:g_video.endObserver];
    if(g_video.failObserver)
        [[NSNotificationCenter defaultCenter] removeObserver:g_video.failObserver];
    if(!g_video.headless)
        [g_video.parent removeChildWindow:g_video.window];
    [g_video.window orderOut:nil];
    g_video = Video{};
}

}  // namespace

@implementation ThumbsonsVideoView
- (BOOL)acceptsFirstMouse:(NSEvent*)e {
    return YES;
}
- (void)mouseDown:(NSEvent*)e {
    MacUI::skipVideo();  // Android: a touch skips a skippable video
}
@end

bool MacUI::startVideo(void* window, const std::string& path, bool skippable, bool headless) {
    @autoreleasepool {
        NSWindow* parent = (__bridge NSWindow*)window;
        NSString* file = ns(path);
        if(!parent || g_video.window || ![[NSFileManager defaultManager] isReadableFileAtPath:file])
            return false;
        AVPlayerItem* item = [AVPlayerItem playerItemWithURL:[NSURL fileURLWithPath:file]];
        AVPlayer* player = [AVPlayer playerWithPlayerItem:item];
        player.muted = g_videoMuted || headless;
        player.actionAtItemEnd = AVPlayerActionAtItemEndPause;
        player.preventsDisplaySleepDuringVideoPlayback = YES;

        NSRect r = contentRectOf(parent);
        NSWindow* w = [[NSWindow alloc] initWithContentRect:r
                                                  styleMask:NSWindowStyleMaskBorderless
                                                    backing:NSBackingStoreBuffered
                                                      defer:NO];
        w.releasedWhenClosed = NO;
        w.opaque = YES;
        w.hasShadow = NO;
        w.backgroundColor = NSColor.blackColor;
        w.collectionBehavior = NSWindowCollectionBehaviorFullScreenAuxiliary;  // stays with a full-screen game
        AVPlayerLayer* layer = [AVPlayerLayer playerLayerWithPlayer:player];
        layer.videoGravity = AVLayerVideoGravityResizeAspect;
        layer.backgroundColor = NSColor.blackColor.CGColor;
        ThumbsonsVideoView* v = [[ThumbsonsVideoView alloc] initWithFrame:NSMakeRect(0, 0, r.size.width, r.size.height)];
        v.layer = layer;  // layer-hosting: set the layer first, then ask for one
        v.wantsLayer = YES;
        w.contentView = v;
        if(!headless)
            [parent addChildWindow:w ordered:NSWindowAbove];

        g_video.parent = parent;
        g_video.window = w;
        g_video.player = player;
        g_video.item = item;
        g_video.layer = layer;
        g_video.skippable = skippable;
        g_video.headless = headless;
        g_video.started = CACurrentMediaTime();
        g_video.endReason = nullptr;
        NSNotificationCenter* nc = [NSNotificationCenter defaultCenter];
        // Only for this video: a late notice from an earlier one must not end the next.
        g_video.endObserver = [nc addObserverForName:AVPlayerItemDidPlayToEndTimeNotification
                                              object:item
                                               queue:[NSOperationQueue mainQueue]
                                          usingBlock:^(NSNotification*) {
                                            if(g_video.item == item && !g_video.endReason)
                                                g_video.endReason = "played to the end";
                                          }];
        g_video.failObserver = [nc addObserverForName:AVPlayerItemFailedToPlayToEndTimeNotification
                                               object:item
                                                queue:[NSOperationQueue mainQueue]
                                           usingBlock:^(NSNotification*) {
                                             if(g_video.item == item && !g_video.endReason)
                                                 g_video.endReason = "stopped by an error";
                                           }];
        [player play];
        return true;
    }
}

bool MacUI::videoPlaying() {
    if(!g_video.window)
        return false;
    @autoreleasepool {
        AVPlayerItem* item = g_video.item;
        const char* end = g_video.endReason;
        if(!end && item.status == AVPlayerItemStatusFailed)
            end = "could not be played";
        if(!end && item.status == AVPlayerItemStatusUnknown && CACurrentMediaTime() - g_video.started > 10)
            end = "never started";  // nothing to wait for: the game would sit behind a black window
        if(!end && item.status == AVPlayerItemStatusReadyToPlay && CMTIME_IS_NUMERIC(item.duration) && g_video.player.rate == 0) {
            double d = CMTimeGetSeconds(item.duration), t = CMTimeGetSeconds(g_video.player.currentTime);
            if(d > 0 && t >= d - 0.05)
                end = "played to the end";  // in case the end notification was missed
        }
        if(end) {
            endVideo(end);
            return false;
        }
        // Follow the game window (moved windows carry their children along; resizes and full screen don't).
        NSRect r = contentRectOf(g_video.parent);
        if(!g_video.headless && !NSEqualRects(r, g_video.window.frame))
            [g_video.window setFrame:r display:YES];
        return true;
    }
}

void MacUI::skipVideo() {
    if(g_video.window && g_video.skippable && !g_video.endReason)
        g_video.endReason = "skipped";
}

void MacUI::pauseVideo(bool pause) {
    if(!g_video.player)
        return;
    if(pause)
        [g_video.player pause];
    else
        [g_video.player play];
}

void MacUI::stopVideo() {
    endVideo("stopped by the game");
}

std::string MacUI::lastVideoEnd() {
    return g_lastVideoEnd;
}

bool MacUI::testVideo(const std::string& path, const std::string& pngPath) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        // Borderless, so macOS doesn't pull it onto the screen the way it keeps title bars visible.
        NSWindow* parent = [[NSWindow alloc] initWithContentRect:NSMakeRect(-6000, -6000, 960, 540)
                                                       styleMask:NSWindowStyleMaskBorderless
                                                         backing:NSBackingStoreBuffered
                                                           defer:NO];
        parent.releasedWhenClosed = NO;
        [parent orderFront:nil];
        g_videoMuted = true;
        bool ok = true;
        auto report = [&](bool good, NSString* what) {
            NSLog(@"Video test: %@ %@", good ? @"ok  " : @"FAIL", what);
            ok = ok && good;
        };

        // 1. It plays: ready, shown by the layer, time advancing, one frame decoded.
        if(!startVideo((__bridge void*)parent, path, true)) {
            report(false, @"could not start");
            return false;
        }
        AVPlayerItemVideoOutput* out = [[AVPlayerItemVideoOutput alloc]
            initWithPixelBufferAttributes:@{(id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA)}];
        [g_video.item addOutput:out];
        spinUntil(^BOOL { return g_video.item.status != AVPlayerItemStatusUnknown && g_video.layer.readyForDisplay; }, 8);
        report(g_video.item.status == AVPlayerItemStatusReadyToPlay, @"ready to play");
        report(g_video.layer.readyForDisplay, @"layer has a frame to show");
        NSSize size = g_video.item.presentationSize;
        double duration = CMTimeGetSeconds(g_video.item.duration);
        report(size.width > 0 && duration > 0, [NSString stringWithFormat:@"%.0fx%.0f, %.1f s", size.width, size.height, duration]);
        report(NSEqualRects(g_video.window.frame, contentRectOf(parent)), @"covers the game window");
        // Resized (or full screen): the window and the picture's layer must follow.
        [parent setFrame:NSMakeRect(-6000, -6000, 1280, 800) display:NO];
        videoPlaying();
        spinUntil(^BOOL { return NO; }, 0.3);
        NSSize want = contentRectOf(parent).size, got = g_video.layer.bounds.size;
        report(NSEqualRects(g_video.window.frame, contentRectOf(parent)) && NSEqualSizes(got, want),
               [NSString stringWithFormat:@"follows a resize (picture %.0fx%.0f)", got.width, got.height]);
        spinUntil(^BOOL { return CMTimeGetSeconds(g_video.player.currentTime) > 1.5; }, 8);
        double t = CMTimeGetSeconds(g_video.player.currentTime);
        report(t > 1.5, [NSString stringWithFormat:@"playing (at %.1f s)", t]);
        __block CVPixelBufferRef pb = nil;
        spinUntil(^BOOL {
          CMTime now = [out itemTimeForHostTime:CACurrentMediaTime()];
          if([out hasNewPixelBufferForItemTime:now])
              pb = [out copyPixelBufferForItemTime:now itemTimeForDisplay:nil];
          return pb != nil;
        }, 5);
        report(pb != nil, @"decoded a frame");
        if(pb) {
            CVPixelBufferLockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
            CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
            CGContextRef ctx = CGBitmapContextCreate(CVPixelBufferGetBaseAddress(pb), CVPixelBufferGetWidth(pb),
                                                     CVPixelBufferGetHeight(pb), 8, CVPixelBufferGetBytesPerRow(pb), cs,
                                                     kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little);
            CGImageRef img = ctx ? CGBitmapContextCreateImage(ctx) : nil;
            if(img) {
                NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithCGImage:img];
                [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:ns(pngPath) atomically:YES];
                CGImageRelease(img);
            }
            if(ctx)
                CGContextRelease(ctx);
            CGColorSpaceRelease(cs);
            CVPixelBufferUnlockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
            CVPixelBufferRelease(pb);
        }

        // 2. Pausing holds it; carrying on moves it again.
        pauseVideo(true);
        double held = CMTimeGetSeconds(g_video.player.currentTime);
        spinUntil(^BOOL { return NO; }, 1.0);
        report(fabs(CMTimeGetSeconds(g_video.player.currentTime) - held) < 0.05 && videoPlaying(), @"pauses");
        pauseVideo(false);

        // 3. The end is noticed: jump near it and wait.
        [g_video.player seekToTime:CMTimeMakeWithSeconds(std::max(0.0, duration - 1.0), 600)];
        spinUntil(^BOOL { return !videoPlaying(); }, 8);
        report(!g_video.window, @"end reported");

        report(g_lastVideoEnd.rfind("played to the end", 0) == 0, ns("ended: " + g_lastVideoEnd));

        // 4. A skippable video skips on a click (through the window, as a real click arrives) or a key (the host
        //    calls skipVideo for those); one that isn't skippable does neither.
        auto click = [] {
            NSView* v = g_video.window.contentView;
            NSEvent* e = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
                                            location:NSMakePoint(NSMidX(v.bounds), NSMidY(v.bounds))
                                       modifierFlags:0
                                           timestamp:0
                                        windowNumber:g_video.window.windowNumber
                                             context:nil
                                         eventNumber:0
                                          clickCount:1
                                            pressure:1];
            [g_video.window sendEvent:e];
        };
        if(startVideo((__bridge void*)parent, path, false)) {
            click();
            skipVideo();
            report(videoPlaying(), @"not skippable: clicks and keys don't skip it");
            stopVideo();
        }
        if(startVideo((__bridge void*)parent, path, true)) {
            click();
            report(!videoPlaying() && g_lastVideoEnd.rfind("skipped", 0) == 0, @"skippable: a click skips it");
        }
        if(startVideo((__bridge void*)parent, path, true)) {
            skipVideo();
            report(!videoPlaying(), @"skippable: a key skips it");
        }
        stopVideo();
        [parent orderOut:nil];
        g_videoMuted = false;
        return ok;
    }
}

namespace {
void collectTexts(NSView* v, NSMutableArray<NSString*>* out) {
    if([v isKindOfClass:[NSTextField class]] && [[(NSTextField*)v stringValue] length])
        [out addObject:[(NSTextField*)v stringValue]];
    else if([v isKindOfClass:[NSTextView class]] && [[(NSTextView*)v string] length])
        [out addObject:[(NSTextView*)v string]];
    for(NSView* s in [v subviews])
        collectTexts(s, out);
}
}  // namespace

std::string MacUI::checkAboutWindow() {
    @autoreleasepool {
        NSMutableSet* before = [NSMutableSet set];
        for(NSWindow* w in [NSApp windows])
            if([w isVisible])
                [before addObject:[NSValue valueWithNonretainedObject:w]];
        NSString* item = @"(no About item)";
        if([[NSApp mainMenu] numberOfItems] > 0)
            for(NSMenuItem* it in [[[[NSApp mainMenu] itemAtIndex:0] submenu] itemArray])
                if([it action] == @selector(orderFrontStandardAboutPanel:))
                    item = [it title];
        [NSApp orderFrontStandardAboutPanel:nil];
        std::string out = std::string("menu item \"") + [item UTF8String] + "\"";
        for(NSWindow* w in [NSApp windows]) {
            if(![w isVisible] || [before containsObject:[NSValue valueWithNonretainedObject:w]])
                continue;
            NSMutableArray<NSString*>* texts = [NSMutableArray array];
            collectTexts([w contentView], texts);
            out += std::string("; window ") + [NSStringFromClass([w class]) UTF8String] + ":";
            for(NSString* t in texts) {
                NSString* one = [[t componentsSeparatedByCharactersInSet:[NSCharacterSet newlineCharacterSet]]
                    componentsJoinedByString:@" "];
                out += std::string(" [") + [one UTF8String] + "]";
            }
            [w close];
        }
        return out;
    }
}

// ---------------------------------------------------------------------------------------------------------------
// The launcher and Manage The Thumbsons windows (pages in ui_pages.h)

#include "host_paths.h"
#include <log.h>
#include "language.h"
#include "manage.h"
#include "saves.h"
#include "settings.h"
#include "setup/setup.h"
#include "ui_pages.h"
#include "updater.h"
#include <nlohmann/json.hpp>
#include <atomic>
#include <fstream>

namespace {
NSArray<NSString*>* droppedPaths(id<NSDraggingInfo> info) {
    NSArray<NSURL*>* urls = [info.draggingPasteboard readObjectsForClasses:@[ NSURL.class ]
                                                                    options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
    NSMutableArray<NSString*>* out = [NSMutableArray array];
    for(NSURL* u in urls)
        if(u.path)
            [out addObject:u.path];
    return out;
}
}  // namespace

namespace {
// The arguments of a page function, as a JSON array. (A braced list of one JSON object would be that object.)
template <class... T>
nlohmann::json A(T&&... v) {
    nlohmann::json a = nlohmann::json::array();
    (a.push_back(nlohmann::json(std::forward<T>(v))), ...);
    return a;
}
}  // namespace

// A web view that hands dropped files to the window instead of opening them.
@interface ThumbsonsDropView : WKWebView
@property(nonatomic, copy) void (^onDrop)(NSArray<NSString*>* paths);
@property(nonatomic, copy) void (^onHover)(BOOL over);
@end

@implementation ThumbsonsDropView
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)info {
    BOOL ok = self.onDrop && droppedPaths(info).count > 0;
    if(self.onHover)
        self.onHover(ok);
    return ok ? NSDragOperationCopy : NSDragOperationNone;
}
- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)info {
    return self.onDrop && droppedPaths(info).count > 0 ? NSDragOperationCopy : NSDragOperationNone;
}
- (void)draggingExited:(id<NSDraggingInfo>)info {
    if(self.onHover)
        self.onHover(NO);
}
- (BOOL)prepareForDragOperation:(id<NSDraggingInfo>)info {
    return self.onDrop != nil;
}
- (BOOL)performDragOperation:(id<NSDraggingInfo>)info {
    if(self.onHover)
        self.onHover(NO);
    NSArray<NSString*>* paths = droppedPaths(info);
    if(!self.onDrop || paths.count == 0)
        return NO;
    self.onDrop(paths);
    return YES;
}
- (void)concludeDragOperation:(id<NSDraggingInfo>)info {
}
@end

// Testing: what a drag of files carries, for handing a test's file to a window the way a drag does.
@interface ThumbsonsTestDrag : NSObject
@property(nonatomic, strong) NSPasteboard* draggingPasteboard;
@end
@implementation ThumbsonsTestDrag
@end

// The top strip of a window whose page runs under its see-through title bar: dragging there moves the window, as a
// title bar would, and files dropped there go to the page like anywhere else.
@interface ThumbsonsDragBand : NSView
@property(nonatomic, weak) ThumbsonsDropView* page;
@end

@implementation ThumbsonsDragBand
- (void)mouseDown:(NSEvent*)event {
    [self.window performWindowDragWithEvent:event];
}
- (BOOL)acceptsFirstMouse:(NSEvent*)event {
    return YES;
}
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)info {
    return [self.page draggingEntered:info];
}
- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)info {
    return [self.page draggingUpdated:info];
}
- (void)draggingExited:(id<NSDraggingInfo>)info {
    [self.page draggingExited:info];
}
- (BOOL)prepareForDragOperation:(id<NSDraggingInfo>)info {
    return [self.page prepareForDragOperation:info];
}
- (BOOL)performDragOperation:(id<NSDraggingInfo>)info {
    return [self.page performDragOperation:info];
}
@end

// One window holding one of our pages. Messages from the page go to onMessage; call:args: runs a page function.
@interface ThumbsonsPanel : NSObject <WKScriptMessageHandler, WKNavigationDelegate, NSWindowDelegate>
@property(nonatomic, strong) NSWindow* window;
@property(nonatomic, strong) ThumbsonsDropView* web;
@property(nonatomic, weak) ThumbsonsDragBand* band;  // the strip under the title bar; none off screen
@property(nonatomic) BOOL loaded;
@property(nonatomic) BOOL modal;
@property(nonatomic) BOOL busy;
@property(nonatomic) NSInteger result;
@property(nonatomic) int outcome;  // the last setup: 0 none yet (or running), 1 ready, 2 failed
@property(nonatomic, copy) void (^onMessage)(NSDictionary* message);
@property(nonatomic, copy) void (^onLoaded)(void);
@end

@implementation ThumbsonsPanel
- (void)userContentController:(WKUserContentController*)ucc didReceiveScriptMessage:(WKScriptMessage*)message {
    if([message.body isKindOfClass:[NSDictionary class]] && self.onMessage)
        self.onMessage((NSDictionary*)message.body);
}
- (void)webView:(WKWebView*)web
    decidePolicyForNavigationAction:(WKNavigationAction*)action
                    decisionHandler:(void (^)(WKNavigationActionPolicy))decision {
    // Only the page itself, loaded from a string (about:blank).
    decision([action.request.URL.scheme.lowercaseString isEqualToString:@"about"] ? WKNavigationActionPolicyAllow
                                                                                   : WKNavigationActionPolicyCancel);
}
- (void)webView:(WKWebView*)web didFinishNavigation:(WKNavigation*)nav {
    self.loaded = YES;
    if(self.onLoaded)
        self.onLoaded();
}
- (void)call:(NSString*)function args:(const nlohmann::json&)args {
    std::string js = std::string(function.UTF8String) + "(";
    for(size_t i = 0; i < args.size(); i++)
        js += (i ? "," : "") + args[i].dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    js += ")";
    [self.web evaluateJavaScript:ns(js) completionHandler:nil];
}
- (void)finish:(NSInteger)result {
    self.result = result;
    if(self.modal) {
        self.modal = NO;
        [NSApp stopModal];
    }
}
- (void)quitFromMenu:(id)sender {
    [self finish:0];
}
- (void)windowWillClose:(NSNotification*)n {
    [self finish:0];
}
@end

namespace {

std::string str(id v) {
    return [v isKindOfClass:[NSString class]] ? std::string([(NSString*)v UTF8String] ?: "") : "";
}

std::string shortPath(std::string p) {
    if(const char* home = getenv("HOME"); home && *home && p.rfind(home, 0) == 0)
        p = "~" + p.substr(strlen(home));
    if(p.size() > 1 && p.back() == '/')
        p.pop_back();
    return p;
}

ThumbsonsPanel* makePanel(const char* title, const char* body, NSSize size, bool offscreen) {
    ThumbsonsPanel* p = [[ThumbsonsPanel alloc] init];
    WKWebViewConfiguration* cfg = [[WKWebViewConfiguration alloc] init];
    cfg.websiteDataStore = [WKWebsiteDataStore nonPersistentDataStore];
    if(WKContentRuleList* rules = offlineRules())
        [cfg.userContentController addContentRuleList:rules];
    [cfg.userContentController addScriptMessageHandler:p name:@"thumbsons"];
    NSRect frame = NSMakeRect(offscreen ? -7000 : 0, offscreen ? -7000 : 0, size.width, size.height);
    // Launcher-style: the page fills the whole window, under a see-through title bar that keeps only its buttons.
    NSWindow* win = [[NSWindow alloc]
        initWithContentRect:frame
                  styleMask:offscreen ? NSWindowStyleMaskBorderless
                                      : NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                            NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskFullSizeContentView
                    backing:NSBackingStoreBuffered
                      defer:NO];
    win.releasedWhenClosed = NO;
    win.title = @(title);
    win.delegate = p;
    win.titlebarAppearsTransparent = YES;
    win.titleVisibility = NSWindowTitleHidden;
    win.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    NSColor* night = [NSColor colorWithSRGBRed:0.043 green:0.063 blue:0.125 alpha:1];
    win.backgroundColor = night;
    NSView* root = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, size.width, size.height)];
    ThumbsonsDropView* web = [[ThumbsonsDropView alloc] initWithFrame:root.bounds configuration:cfg];
    web.navigationDelegate = p;
    web.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    web.underPageBackgroundColor = night;
    [root addSubview:web];
    if(!offscreen) {
        const CGFloat band = 40;  // the pages keep their top 40 points free of controls
        ThumbsonsDragBand* top = [[ThumbsonsDragBand alloc]
            initWithFrame:NSMakeRect(0, size.height - band, size.width, band)];
        top.page = web;
        top.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
        [top registerForDraggedTypes:@[ NSPasteboardTypeFileURL ]];
        [root addSubview:top];
        p.band = top;
    }
    win.contentView = root;
    p.window = win;
    p.web = web;
    std::string html = std::string("<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\"><title>") + title +
                       "</title><style>" + UiPages::kStyle + "</style><script>" + UiPages::kCommon +
                       "</script>" +
                       // Off screen (tests), WebKit holds transitions and animations at their start: show their end.
                       (offscreen ? "<style>*{transition:none!important;animation:none!important}</style>" : "") +
                       "</head><body>" + body + "</body></html>";
    [web loadHTMLString:ns(html) baseURL:nil];
    return p;
}

// Runs the panel as a modal window until it finishes. The app menu's Quit item ends it too (during the setup
// window, nothing else is there to quit).
NSInteger runPanel(ThumbsonsPanel* p) {
    NSMenuItem* quit = nil;
    id oldTarget = nil;
    SEL oldAction = nil;
    if([[NSApp mainMenu] numberOfItems] > 0)
        for(NSMenuItem* it in [[[[NSApp mainMenu] itemAtIndex:0] submenu] itemArray])
            if(it.action == @selector(terminate:))
                quit = it;
    if(quit) {
        oldTarget = quit.target;
        oldAction = quit.action;
        quit.target = p;
        quit.action = @selector(quitFromMenu:);
    }
    [p.window center];
    [NSApp activateIgnoringOtherApps:YES];
    [p.window makeKeyAndOrderFront:nil];
    p.modal = YES;
    [NSApp runModalForWindow:p.window];
    p.modal = NO;
    if(quit) {
        quit.target = oldTarget;
        quit.action = oldAction;
    }
    [p.window orderOut:nil];
    [p.web.configuration.userContentController removeScriptMessageHandlerForName:@"thumbsons"];
    p.web.navigationDelegate = nil;
    return p.result;
}

bool snapshotTo(ThumbsonsPanel* p, const std::string& png) {
    __block NSImage* image = nil;
    __block BOOL done = NO;
    [p.web takeSnapshotWithConfiguration:nil
                       completionHandler:^(NSImage* img, NSError*) {
                         image = img;
                         done = YES;
                       }];
    spinUntil(^BOOL { return done; }, 15);
    CGImageRef cg = image ? [image CGImageForProposedRect:nil context:nil hints:nil] : nil;
    if(!cg)
        return false;
    NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithCGImage:cg];
    return [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:ns(png) atomically:YES];
}

std::string pageText(ThumbsonsPanel* p) {
    __block std::string text;
    __block BOOL done = NO;
    [p.web evaluateJavaScript:@"[...document.querySelectorAll('main > section')].filter(s => !s.hidden).map(s => s.innerText).join('\\n')"
            completionHandler:^(id v, NSError*) {
              text = str(v);
              done = YES;
            }];
    spinUntil(^BOOL { return done; }, 10);
    return text;
}

bool g_autoConfirm = false;  // testing: confirm() answers yes by itself (MacUI::testLauncherDelete)
std::string g_trashedGameFolder;  // where the launcher's last Delete put its folder in the Trash, for tests

bool confirm(NSWindow* over, const std::string& title, const std::string& message, const std::string& yes) {
    if(g_autoConfirm) {
        Log::info("Thumbsons", "Test: answered \"%s\" to \"%s\"", yes.c_str(), title.c_str());
        return true;
    }
    NSAlert* a = [[NSAlert alloc] init];
    a.messageText = ns(title);
    a.informativeText = ns(message);
    [a addButtonWithTitle:ns(yes)];
    [a addButtonWithTitle:@"Cancel"];
    return [a runModal] == NSAlertFirstButtonReturn;
}

// --- Set up

// The ready page's facts: what's already in the content folder, and where downloads would come from.
nlohmann::json contentFacts() {
    Manage::Content c = Manage::content();
    std::string origin, error, host;
    if(Setup::contentOrigin(HostPaths::apkPath(), origin, error)) {
        host = origin.substr(origin.find("//") + 2);
        host = host.substr(0, host.find('/'));
    }
    return {{"packages", c.packages}, {"bytes", c.bytes}, {"host", host}};
}

void startSetup(ThumbsonsPanel* p, std::vector<std::string> paths) {
    if(p.busy)
        return;
    p.busy = YES;
    p.outcome = 0;
    [p call:@"working" args:nlohmann::json::array()];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      std::string error;
      bool ok = Setup::run(
          paths,
          [p](const std::string& line) {
              std::string copy = line;
              Log::info("Thumbsons", "Setup: %s", copy.c_str());
              dispatch_async(dispatch_get_main_queue(), ^{
                [p call:@"line" args:A(copy)];
              });
          },
          error);
      nlohmann::json facts = ok ? contentFacts() : nlohmann::json();
      if(ok)
          HostPaths::ensure();  // point the new engine at the built-in server now
      dispatch_async(dispatch_get_main_queue(), ^{
        p.busy = NO;
        p.outcome = ok ? 1 : 2;
        if(ok)
            [p call:@"ready" args:A(facts)];
        else
            [p call:@"failed" args:A(error)];
      });
    });
}

std::vector<std::string> toPaths(NSArray<NSString*>* list) {
    std::vector<std::string> out;
    for(NSString* s in list)
        out.push_back(s.UTF8String);
    return out;
}

// Once set up, the launcher's Delete: after asking, the game and its content go to the Trash, and the window turns into
// the one a new player sees, ready for a copy of the game. The town and its backups stay.
void deleteGameFromLauncher(ThumbsonsPanel* p) {
    std::string size = [NSByteCountFormatter stringFromByteCount:Manage::gameFile().bytes
                                                       countStyle:NSByteCountFormatterCountStyleFile]
                           .UTF8String;
    if(!confirm(p.window, "Delete the game?", "The game and its content (" + size + ") go to the Trash. Your town stays.",
                "Move to Trash"))
        return;
    std::string trashed, error;
    if(!MacUI::deleteGameFile(trashed, error)) {
        Log::error("Thumbsons", "Launcher: the game wasn't deleted: %s", error.c_str());
        if(!g_autoConfirm)  // tests read the log
            MacUI::alert("The game wasn't deleted", error, {"OK"});
        return;
    }
    Log::info("Thumbsons", "Launcher: moved the game and its content (%s) to the Trash", size.c_str());
    g_trashedGameFolder = trashed;
    // From here it's the launcher a new player sees: a copy of the game dropped on it, or chosen with Install, sets it
    // up again.
    __weak ThumbsonsPanel* weak = p;
    p.web.onDrop = ^(NSArray<NSString*>* paths) {
      startSetup(weak, toPaths(paths));
    };
    [p call:@"fresh" args:nlohmann::json::array()];
}

nlohmann::json manageState();

bool g_manageFromLauncher = false;  // Manage is open over the launcher, not over the game: its changes happen at once

// Importing a town (Manage::findTown, importTown), from the launcher or Manage. `now`: nothing is running, so it
// happens at once; otherwise the app quits first (Manage::Pending::IMPORT_TOWN). Returns 1 imported, 2 waiting for
// the quit, 0 not (refused, cancelled or failed; the log says which).
int importTownAnswer(NSWindow* over, const std::string& path, bool now);
int g_lastImport = -1;  // for tests: what the last import came to
int importTownAsk(NSWindow* over, const std::string& path, bool now) {
    return g_lastImport = importTownAnswer(over, path, now);
}
std::string withCommas(long long n) {
    std::string d = std::to_string(n < 0 ? -n : n), out;
    for(size_t i = 0; i < d.size(); i++) {
        if(i && (d.size() - i) % 3 == 0)
            out += ',';
        out += d[i];
    }
    return (n < 0 ? "-" : "") + out;
}

// Several towns in what the player chose (a backup folder holds friends' towns too): which one. -1: none.
int chooseTown(NSWindow* over, const Manage::TownFile& town) {
    auto line = [](const Manage::TownFile::Choice& c) {
        std::string s = c.name + "  ·  level " + std::to_string(c.level) + ", " + withCommas(c.buildings) + " buildings";
        if(c.savedAt > 0) {
            char day[32];
            time_t t = (time_t)c.savedAt;
            struct tm tmv;
            localtime_r(&t, &tmv);
            strftime(day, sizeof(day), "%-d %b %Y", &tmv);
            s += ", saved " + std::string(day);
        }
        return s;
    };
    if(g_autoConfirm) {
        const char* want = getenv("THUMBSONS_TEST_TOWN_CHOICE");
        for(size_t i = 0; i < town.choices.size(); i++)
            if(want && town.choices[i].name == want) {
                Log::info("Thumbsons", "Test: chose the town %s", line(town.choices[i]).c_str());
                return (int)i;
            }
        Log::info("Thumbsons", "Test: chose no town of %zu", town.choices.size());
        return -1;
    }
    NSAlert* a = [[NSAlert alloc] init];
    a.messageText = ns("There are " + std::to_string(town.choices.size()) + " towns in " +
                       str(ns(town.from).lastPathComponent));
    a.informativeText = @"Choose the one to import.";
    NSPopUpButton* list = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(0, 0, 460, 26) pullsDown:NO];
    for(auto& c : town.choices)
        [list addItemWithTitle:ns(line(c))];
    a.accessoryView = list;
    [a addButtonWithTitle:@"Choose"];
    [a addButtonWithTitle:@"Cancel"];
    (void)over;
    if([a runModal] != NSAlertFirstButtonReturn)
        return -1;
    return (int)list.indexOfSelectedItem;
}

int importTownAnswer(NSWindow* over, const std::string& path, bool now) {
    Manage::TownFile town;
    std::string error;
    if(!Manage::findTown(path, town, error)) {
        int pick = town.choices.empty() ? -1 : chooseTown(over, town);
        if(pick < 0 && !town.choices.empty())
            return 0;
        std::string chosen = pick < 0 ? "" : town.choices[pick].name;  // a copy: findTown starts by clearing `town`
        if(pick < 0 || !Manage::findTown(path, town, error, chosen)) {
            Log::info("Thumbsons", "Import: not a town: %s", error.c_str());
            if(!g_autoConfirm)
                MacUI::alert("This isn't a town", error, {"OK"});
            return 0;
        }
    }
    std::string title = "Import this town (level " + std::to_string(town.level) + ", " + withCommas(town.buildings) +
                        " buildings" + (town.savedOn.empty() ? "" : ", saved " + town.savedOn) + ")?";
    std::string kept = std::string("It brings its own money and level") +
                       (town.donuts < 0 ? "; your donuts stay as they are" : "") +
                       ". Your town as it is now is kept as a backup.";
    std::string message = now ? kept : "The Thumbsons quits, then puts it in place of your town. " + kept;
    std::string yes = now ? "Import" : "Quit and Import";
    bool donuts = town.donuts >= 0;
    if(g_autoConfirm) {
        const char* d = getenv("THUMBSONS_TEST_IMPORT_DONUTS");
        donuts = donuts && !(d && std::string(d) == "0");
        Log::info("Thumbsons", "Test: answered \"%s\" to \"%s\"%s", yes.c_str(), title.c_str(),
                  town.donuts < 0 ? "" : donuts ? " (with its donuts)" : " (without its donuts)");
    } else {
        NSAlert* a = [[NSAlert alloc] init];
        a.messageText = ns(title);
        a.informativeText = ns(message);
        [a addButtonWithTitle:ns(yes)];
        [a addButtonWithTitle:@"Cancel"];
        if(town.donuts >= 0) {
            a.showsSuppressionButton = YES;
            a.suppressionButton.title = ns("Also bring its " + withCommas(town.donuts) + " donuts");
            a.suppressionButton.state = NSControlStateValueOn;
        }
        (void)over;
        if([a runModal] != NSAlertFirstButtonReturn) {
            Manage::forgetTown();
            return 0;
        }
        donuts = town.donuts >= 0 && a.suppressionButton.state == NSControlStateValueOn;
    }
    if(!donuts)
        Manage::forgetDonuts();
    if(!now) {
        Manage::request({Manage::Pending::IMPORT_TOWN, ""});
        return 2;
    }
    bool waiting = false;
    if(!Manage::importTown(waiting, error)) {
        Log::error("Thumbsons", "Import: %s", error.c_str());
        if(!g_autoConfirm)
            MacUI::alert("The town wasn't imported", error, {"OK"});
        return 0;
    }
    Log::info("Thumbsons", "Import: imported %s (level %d, %d buildings, %s)%s%s", town.name.c_str(), town.level,
              town.buildings, town.format.c_str(), donuts ? ", with its donuts" : "",
              waiting ? "; it becomes the town on the first session" : "");
    return 1;
}

// The launcher's Settings: Manage The Thumbsons over the launcher, the window the app menu opens once the game is up.
// A restore or Set Up Again chosen there runs right away, since nothing is running yet; then the launcher shows what's
// true now.
// --- New versions (updater.h)

Updater::Release g_offer;    // the version the launcher's card offers
bool g_offerFits = true;     // it runs on this Mac's macOS
bool g_goBack = false;       // Settings, over the launcher: go back to the version before
std::string g_updateStep;    // for tests: what the update is doing...
std::string g_updateFailed;  // ...and why it didn't go in

void offerUpdate(ThumbsonsPanel* p, const Updater::Check& c) {
    if(!c.ok || !c.newer)
        return;
    g_offer = c.release;
    g_offerFits = c.fits;
    [p call:@"offer" args:A(nlohmann::json({{"version", c.release.version}, {"notes", c.release.notes}, {"fits", c.fits},
                                            {"minMacOS", c.release.minMacOS}}))];
}

// The launcher's page is up: what came of an update, then whether there's a newer version.
void lookForUpdates(ThumbsonsPanel* p) {
    if(std::string news = Updater::launcherUp(); !news.empty())
        [p call:@"news" args:A(nlohmann::json::parse(news))];
    if(!Updater::available() || !Settings::updateChecks())
        return;
    __weak ThumbsonsPanel* weak = p;
    Updater::check(false, [weak](const Updater::Check& c) { offerUpdate(weak, c); });
}

void runUpdate(ThumbsonsPanel* p, bool back) {
    if(p.busy || (!back && (g_offer.version.empty() || !g_offerFits)))
        return;
    p.busy = YES;
    std::string to = back ? Updater::previousVersion() : g_offer.version;
    g_updateFailed.clear();
    auto progress = [p](const std::string& step, double fraction, bool canCancel) {
        g_updateStep = step;
        [p call:@"progress" args:A(step, fraction, canCancel)];
    };
    auto done = [p, back, to](const Updater::Outcome& o) {
        p.busy = NO;
        g_updateStep.clear();
        if(o.ok) {
            [p finish:3];  // the host opens the new version (Updater::reopenAndWatch)
            return;
        }
        g_updateFailed = o.cancelled ? "cancelled" : o.why;
        [p call:@"notUpdated" args:A(nlohmann::json({{"version", to}, {"back", back}, {"why", o.why}, {"opened", o.opened},
                                                     {"cancelled", o.cancelled}}))];
    };
    if(back)
        Updater::goBack(progress, done);
    else
        Updater::install(g_offer, progress, done);
}

int g_settingsRuns = 0;  // for tests: how many times the launcher's Settings came back
void settingsFromLauncher(ThumbsonsPanel* p) {
    g_manageFromLauncher = true;
    std::string shown = MacUI::showManage();
    g_manageFromLauncher = false;
    if(!shown.empty())
        Log::info("Thumbsons", "Manage window showed: %s", shown.c_str());
    std::string failed, why;
    if(std::string done = Manage::runRequested(failed, why); !done.empty())
        Log::info("Thumbsons", "Launcher: %s", done.c_str());
    if(!failed.empty())
        MacUI::alert(failed, why, {"OK"});
    g_settingsRuns++;
    if(Setup::missing().empty()) {
        [p call:@"refresh" args:A(manageState())];
        if(!g_offer.version.empty() && !g_goBack)  // Check Now may have found it
            [p call:@"offer" args:A(nlohmann::json({{"version", g_offer.version}, {"notes", g_offer.notes}, {"fits", g_offerFits},
                                                    {"minMacOS", g_offer.minMacOS}}))];
        if(std::exchange(g_goBack, false))
            runUpdate(p, true);
        return;
    }
    __weak ThumbsonsPanel* weak = p;
    p.web.onDrop = ^(NSArray<NSString*>* paths) {
      startSetup(weak, toPaths(paths));
    };
    [p call:@"fresh" args:nlohmann::json::array()];
}

// The launcher, on every start a player makes. Before setup it takes their copy of the game (dropped on it or chosen
// with Install); once set up, it welcomes them back with the town's latest backup and the content. Either way, Play at
// the bottom right starts the game.
ThumbsonsPanel* launcherPanel(bool offscreen, bool setUp) {
    std::string body = UiPages::kSetupBody;
    if(setUp) {
        // Part of the page from the start, so it never shows the setup steps first.
        std::string state = manageState().dump();
        for(size_t at = 0; (at = state.find("</", at)) != std::string::npos; at += 3)
            state.replace(at, 2, "<\\/");
        body += "<script>welcome(" + state + ")</script>";
    }
    ThumbsonsPanel* p = makePanel("The Thumbsons", body.c_str(), NSMakeSize(1000, 640), offscreen);
    __weak ThumbsonsPanel* weak = p;
    p.web.onHover = ^(BOOL over) {
      [weak call:@"hover" args:A((bool)over)];
    };
    if(!setUp)
        p.web.onDrop = ^(NSArray<NSString*>* paths) {
          NSString* ext = paths.count == 1 ? paths[0].pathExtension.lowercaseString : @"";
          if([ext isEqualToString:@"land"] || [ext isEqualToString:@"pb"]) {
              [weak call:@"failed" args:A("That's a town. Add your game first, then drop your town here.")];
              return;
          }
          startSetup(weak, toPaths(paths));
        };
    else  // once set up, a town dropped on it is imported
        p.web.onDrop = ^(NSArray<NSString*>* paths) {
          ThumbsonsPanel* panel = weak;
          if(!panel || panel.busy || paths.count != 1)
              return;
          if(importTownAsk(panel.window, str(paths[0]), true) == 1)
              [panel call:@"imported" args:A(manageState())];
        };
    p.onMessage = ^(NSDictionary* m) {
      ThumbsonsPanel* panel = weak;
      std::string what = str(m[@"do"]);
      if(what == "choose" && !panel.busy) {
          NSOpenPanel* open = [NSOpenPanel openPanel];
          open.canChooseFiles = YES;
          open.canChooseDirectories = YES;
          open.allowsMultipleSelection = YES;
          open.message = @"Choose your game: APK, split APKs, .apks or .xapk";
          open.prompt = @"Install";
          [open beginSheetModalForWindow:panel.window
                       completionHandler:^(NSModalResponse r) {
                         if(r != NSModalResponseOK)
                             return;
                         NSMutableArray<NSString*>* paths = [NSMutableArray array];
                         for(NSURL* u in open.URLs)
                             if(u.path)
                                 [paths addObject:u.path];
                         startSetup(panel, toPaths(paths));
                       }];
      } else if(what == "play") {
          // Play right after setting up carries the content choice; Play on a later start leaves the settings alone.
          if([m[@"downloads"] respondsToSelector:@selector(boolValue)]) {
              bool downloads = [m[@"downloads"] boolValue];
              std::string error;
              if(!downloads)
                  Settings::setContentDownloads(false, error);
              else if(Manage::content().packages == 0)
                  Settings::setContentDownloadsForFirstSession(error);
              else
                  Settings::setContentDownloads(true, error);
          }
          [panel finish:1];
      } else if(what == "deletegame" && !panel.busy) {
          deleteGameFromLauncher(panel);
      } else if(what == "settings" && !panel.busy) {
          settingsFromLauncher(panel);
      } else if(what == "update") {
          runUpdate(panel, false);
      } else if(what == "cancelupdate") {
          Updater::cancel();
      } else if(what == "downloadpage" && !Updater::page().empty()) {
          [[NSWorkspace sharedWorkspace] openURL:[NSURL URLWithString:ns(Updater::page())]];
      } else if(what == "mods" && !panel.busy) {
          MacUI::showMods(false);
          [panel call:@"refresh" args:A(manageState())];
      }
    };
    return p;
}

// --- Manage

std::string setupSummary() {
    std::ifstream f(HostPaths::root() + "game/setup.json");
    nlohmann::json j = f ? nlohmann::json::parse(f, nullptr, false) : nlohmann::json();
    if(!j.is_object())
        return "Set up by hand, before The Thumbsons could set itself up.";
    std::string from = j.value("from", "a copy"), when = j.value("setUp", "");
    std::string text = "Set up from " + std::string(from == "APK" ? "an APK" : from);
    // setUp is UTC; the day shown is this Mac's, written in English like the rest of the text (not "21 dic 2026").
    if(NSDate* d = [[[NSISO8601DateFormatter alloc] init] dateFromString:ns(when)]) {
        NSDateFormatter* f = [[NSDateFormatter alloc] init];
        f.locale = [NSLocale localeWithLocaleIdentifier:@"en_GB"];
        f.dateFormat = @"d MMM yyyy";
        text += std::string(" on ") + [f stringFromDate:d].UTF8String;
    }
    text += ".";
    if(j.value("exactTestedFile", false))
        text += " It's exactly the file The Thumbsons was tested with.";
    return text;
}

// Welcome back's Event line: what the next start plays, and how it was chosen ("Christmas 2023 · Automatic").
std::string eventLine() {
    std::string json, error;
    if(!Manage::eventsToday(json, error))
        return "";
    nlohmann::json t = nlohmann::json::parse(json, nullptr, false);
    std::string mode = t.value("mode", std::string("auto"));
    std::string how = mode == "off" ? "Off" : mode == "pinned" ? (t.value("repeat", false) ? "Repeating" : "Chosen")
                    : mode == "date" ? "Your date" : "Automatic";
    if(mode == "off")
        return "Off";
    return (t["event"].is_object() ? t["event"].value("name", std::string("An event")) : std::string("None today")) +
           " · " + how;
}

nlohmann::json manageState() {
    nlohmann::json backups = nlohmann::json::array();
    for(auto& b : Manage::backups())
        backups.push_back({{"name", b.name}, {"bytes", b.bytes}});
    Manage::Content c = Manage::content();
    Manage::OtherTown other;
    nlohmann::json otherTown;
    if(Manage::otherTown(other))
        otherTown = {{"level", other.level}, {"buildings", other.buildings}, {"savedOn", other.savedOn}};
    nlohmann::json languages = nlohmann::json::array();
    std::string macs = Language::macs(), macsName;
    for(auto& e : Language::all()) {
        languages.push_back({{"code", e.code}, {"name", e.name}});
        if(macs == e.code)
            macsName = e.name;
    }
    return {{"backups", backups},
            {"otherTown", otherTown},
            {"language", {{"choice", Language::choice()}, {"macs", macsName}, {"all", languages}}},
            {"content",
             {{"folder", shortPath(c.folder)}, {"packages", c.packages}, {"bytes", c.bytes},
              {"downloads", Settings::contentDownloads()}, {"firstSession", Settings::contentDownloadsForFirstSession()}}},
            {"setup", setupSummary()},
            {"gameFile", {{"bytes", Manage::gameFile().bytes}}},
            {"updates",
             {{"version", Updater::available() ? Updater::version() : ""}, {"checks", Settings::updateChecks()},
              {"previous", Updater::previousVersion()}, {"here", g_manageFromLauncher}}},
            {"event", eventLine()}};
}

std::string backupWhen(const std::string& name) {
    // 2026-12-11_14-05-20 -> 2026-12-11 14:05:20
    std::string s = name.substr(0, 19);
    if(s.size() == 19)
        s[10] = ' ', s[13] = ':', s[16] = ':';
    return s;
}

ThumbsonsPanel* managePanel(bool offscreen) {
    ThumbsonsPanel* p = makePanel("Manage The Thumbsons", UiPages::kManageBody, NSMakeSize(1000, 640), offscreen);
    __weak ThumbsonsPanel* weak = p;
    p.onMessage = ^(NSDictionary* m) {
      ThumbsonsPanel* panel = weak;
      std::string what = str(m[@"do"]), error;
      if(what == "backup") {
          size_t before = Manage::backups().size();
          std::string newest = before ? Manage::backups()[0].name : "";
          std::string problem;
          bool ok = Saves::backup("from Manage The Thumbsons", problem);
          auto now = Manage::backups();
          bool made = !now.empty() && now[0].name != newest;
          [panel call:@"render" args:A(manageState())];
          [panel call:@"noted" args:A("backupNote", !ok    ? "Couldn't back up: " + problem + "."
                                                    : made ? std::string("Backed up.")
                                                           : std::string("Nothing changed since the last backup."))];
      } else if(what == "restore") {
          std::string name = str(m[@"name"]);
          bool known = false;
          for(auto& b : Manage::backups())
              known = known || b.name == name;
          bool now = g_manageFromLauncher;
          if(known && confirm(panel.window, "Restore the town from " + backupWhen(name) + "?",
                              now ? "That backup becomes your town. Your town as it is now is kept as another backup."
                                  : "The Thumbsons quits, then puts that backup back as your town. Your town as it is "
                                    "now is kept as another backup. Open The Thumbsons again to play the restored town.",
                              now ? "Restore" : "Quit and Restore")) {
              Manage::request({Manage::Pending::RESTORE, name});
              [panel finish:2];
          }
      } else if(what == "switch") {
          bool now = g_manageFromLauncher;
          if(confirm(panel.window, "Switch to your other town?",
                     std::string(now ? "" : "The Thumbsons quits, then switches. ") +
                         "The two towns change places, with their donuts, so you can switch back here. Your town as it is "
                         "now is also kept as a backup.",
                     now ? "Switch" : "Quit and Switch")) {
              Manage::request({Manage::Pending::SWITCH_TOWN, ""});
              [panel finish:2];
          }
      } else if(what == "import") {
          NSOpenPanel* open = [NSOpenPanel openPanel];
          open.canChooseFiles = YES;
          open.canChooseDirectories = YES;
          open.allowsMultipleSelection = NO;
          open.message = @"Choose a town: its file (.land, .pb, or a backup's town file), or a zip, 7z or folder with it";
          open.prompt = @"Import";
          [open beginSheetModalForWindow:panel.window
                       completionHandler:^(NSModalResponse r) {
                         if(r != NSModalResponseOK || !open.URL.path)
                             return;
                         int done = importTownAsk(panel.window, str(open.URL.path), g_manageFromLauncher);
                         if(done == 2) {
                             [panel finish:2];
                         } else if(done == 1) {
                             [panel call:@"render" args:A(manageState())];
                             [panel call:@"noted" args:A("backupNote", "Imported. Your town as it was is in the list.")];
                         }
                       }];
      } else if(what == "downloads") {
          bool on = [m[@"on"] respondsToSelector:@selector(boolValue)] && [m[@"on"] boolValue];
          Settings::setContentDownloads(on, error);
          [panel call:@"render" args:A(manageState())];
      } else if(what == "updatechecks") {
          Settings::setUpdateChecks([m[@"on"] respondsToSelector:@selector(boolValue)] && [m[@"on"] boolValue], error);
          [panel call:@"render" args:A(manageState())];
      } else if(what == "checkupdate" && g_manageFromLauncher) {
          Updater::check(true, [weak](const Updater::Check& c) {
              if(c.ok && c.newer && c.fits)
                  g_offer = c.release, g_offerFits = true;
              [weak call:@"checked" args:A(!c.ok      ? "Couldn't check: " + c.why
                                           : !c.newer ? "You have the latest version, " + Updater::version()
                                           : c.fits   ? c.release.version + " is out: press Done, then Update"
                                                      : c.release.version + " is out, for macOS " + c.release.minMacOS + " and later")];
          });
      } else if(what == "goback" && g_manageFromLauncher) {
          std::string to = Updater::previousVersion();
          if(!to.empty() && confirm(panel.window, "Go back to " + to + "?",
                                    "The version you had before takes this one's place, and The Thumbsons opens again. Your town "
                                    "stays, and is backed up first. You can update again afterwards.",
                                    "Go Back")) {
              g_goBack = true;
              [panel finish:0];
          }
      } else if(what == "language") {
          Language::choose(str(m[@"code"]), error);
          [panel call:@"render" args:A(manageState())];
      } else if(what == "check") {
          dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            std::vector<std::string> lines;
            Setup::verify(lines);
            nlohmann::json j = lines;
            dispatch_async(dispatch_get_main_queue(), ^{
              [panel call:@"report" args:A(j)];
            });
          });
      } else if(what == "folder") {
          [[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:ns(HostPaths::root()) isDirectory:YES]];
      } else if(what == "log") {
          NSSavePanel* save = [NSSavePanel savePanel];
          save.nameFieldStringValue = @"The Thumbsons log.txt";
          save.directoryURL = [NSURL fileURLWithPath:[NSHomeDirectory() stringByAppendingPathComponent:@"Desktop"]];
          [save beginSheetModalForWindow:panel.window
                       completionHandler:^(NSModalResponse r) {
                         if(r != NSModalResponseOK || !save.URL.path)
                             return;
                         std::string text = Manage::cleanLog();
                         std::ofstream out(save.URL.path.UTF8String, std::ios::binary | std::ios::trunc);
                         out << text;
                         out.close();
                         [panel call:@"noted"
                                args:A("logNote", out ? "Saved " + std::string(save.URL.lastPathComponent.UTF8String) +
                                                           ", with keys, tokens and device IDs taken out."
                                                     : std::string("Couldn't save the log there."))];
                       }];
      } else if(what == "setupagain") {
          if(confirm(panel.window, "Set The Thumbsons up again?",
                     "The Thumbsons quits and moves your game file, and what was made from it, into the data folder's "
                     "previous-setup folder. The next time it opens, it asks for a copy of the game. Your town and the "
                     "game's content stay.",
                     "Quit and Set Up Again")) {
              Manage::request({Manage::Pending::SET_UP_AGAIN, ""});
              [panel finish:2];
          }
      } else if(what == "close") {
          [panel finish:0];
      }
    };
    return p;
}

// --- Mods

// An object from the page (an NSDictionary of numbers and strings) as JSON.
nlohmann::json jsonOf(id v) {
    if(!v || ![NSJSONSerialization isValidJSONObject:@[ v ]])
        return nlohmann::json();
    NSData* d = [NSJSONSerialization dataWithJSONObject:@[ v ] options:0 error:nil];
    nlohmann::json arr = nlohmann::json::parse(std::string((const char*)d.bytes, d.length), nullptr, false);
    return arr.is_array() && !arr.empty() ? arr[0] : nlohmann::json();
}

nlohmann::json modsState(bool inGame) {
    nlohmann::json s = {{"inGame", inGame}};
    std::string json, error;
    if(Manage::eventsList(json, error))
        s["calendar"] = nlohmann::json::parse(json, nullptr, false);
    if(Manage::eventsToday(json, error))
        s["today"] = nlohmann::json::parse(json, nullptr, false);
    Settings::Events ev = Settings::events();
    s["events"] = {{"mode", ev.mode}, {"pinned", ev.pinned}, {"repeat", ev.repeat}, {"date", ev.date},
                   {"seasonsOff", ev.seasonsOff}, {"story", ev.story}};
    // Read only: while the game runs these are the town as last saved.
    if(Manage::readMods(json, error)) {
        nlohmann::json r = nlohmann::json::parse(json, nullptr, false);
        if(r.is_object())
            s["players"] = r["players"];
    }
    s["undo"] = Manage::undoableMod();
    return s;
}

// Mods. `inGame`: over the running game, so changes are gathered and Apply and Restart quits to make them
// (Manage::Pending::MODS); from the launcher, nothing is running and they happen at once.
ThumbsonsPanel* modsPanel(bool offscreen, bool inGame) {
    ThumbsonsPanel* p = makePanel("Mods", UiPages::kModsBody, NSMakeSize(1000, 666), offscreen);
    __weak ThumbsonsPanel* weak = p;
    p.onMessage = ^(NSDictionary* m) {
      ThumbsonsPanel* panel = weak;
      std::string what = str(m[@"do"]), summary, error;
      auto answer = [&](bool ok) {
          Log::info("Thumbsons", "Mods: %s", ok ? summary.c_str() : error.c_str());
          [panel call:@"render" args:A(modsState(inGame))];
          [panel call:@"result" args:A(ok ? summary : error, ok)];
      };
      if(what == "event") {
          answer(Manage::setEvent(str(m[@"choice"]), summary, error));
      } else if(what == "season") {
          bool on = [m[@"on"] respondsToSelector:@selector(boolValue)] && [m[@"on"] boolValue];
          answer(Manage::setEventSeason(str(m[@"name"]), on, summary, error));
      } else if(what == "apply" && !inGame) {
          Manage::ModBatch b;
          b.player = str(m[@"player"]);
          nlohmann::json mods = jsonOf(m[@"mods"]);
          b.changes = mods.is_object() ? mods.dump() : "";
          answer(Manage::applyMods(b, summary, error));
      } else if(what == "skip" && !inGame) {
          Manage::ModBatch b;
          b.player = str(m[@"player"]);
          b.skipHours = [m[@"hours"] respondsToSelector:@selector(intValue)] ? [m[@"hours"] intValue] : 0;
          if(b.skipHours < 1) {
              error = "Skip ahead takes 1 to 720 hours.";
              answer(false);
          } else {
              answer(Manage::applyMods(b, summary, error));
          }
      } else if(what == "clear" && !inGame) {
          Manage::ModBatch b;
          b.player = str(m[@"player"]);
          b.clearJunk = true;
          answer(Manage::applyMods(b, summary, error));
      } else if(what == "undo" && !inGame) {
          answer(Manage::undoMod(summary, error));
      } else if(what == "restart" && inGame) {
          nlohmann::json q = jsonOf(m[@"queue"]);
          if(!q.is_object())
              q = nlohmann::json::object();
          // Event settings first (they're read at the next start): the choice, Repeat, Automatic's switches.
          bool ok = !(q.contains("event") && q["event"].is_string()) || Manage::setEvent(q["event"].get<std::string>(), summary, error);
          if(ok && q.contains("repeat") && q["repeat"].is_boolean())
              ok = Manage::setEvent(q["repeat"].get<bool>() ? "repeat:on" : "repeat:off", summary, error);
          if(ok && q.contains("seasons") && q["seasons"].is_object())
              for(auto& [k, v] : q["seasons"].items())
                  if(ok && v.is_boolean())
                      ok = Manage::setEventSeason(k, v.get<bool>(), summary, error);
          if(!ok) {
              answer(false);
              return;
          }
          Manage::Pending pending;
          pending.kind = Manage::Pending::MODS;
          pending.reopen = true;
          if(q.contains("mods") && q["mods"].is_object())
              pending.mods = q["mods"].dump();
          if(q.contains("clear") && q["clear"].is_boolean())
              pending.clearJunk = q["clear"].get<bool>();
          if(q.contains("skip") && q["skip"].is_number_integer())
              pending.skipHours = std::clamp(q["skip"].get<int>(), 0, 24 * 30);
          if(q.contains("undo") && q["undo"].is_boolean())
              pending.undo = q["undo"].get<bool>();
          if(q.contains("player") && q["player"].is_string())
              pending.player = q["player"].get<std::string>();
          Manage::request(pending);
          Log::info("Thumbsons", "Mods: apply and restart (%s)", q.dump().c_str());
          [panel finish:2];
      } else if(what == "close") {
          [panel finish:0];
      }
    };
    return p;
}

std::atomic<bool> g_modsRequested{false};
std::string g_modsTest;  // a test script chose Mods…: "close", or the changes (JSON) to gather before Apply and Restart
std::atomic<bool> g_manageRequested{false};
std::atomic<bool> g_manageForTest{false};  // a test script chose the menu item: the window closes by itself

}  // namespace

@interface ThumbsonsMenuTarget : NSObject
@end
@implementation ThumbsonsMenuTarget
- (void)manage:(id)sender {
    g_manageRequested = true;
}
- (void)mods:(id)sender {
    g_modsRequested = true;
}
@end

namespace {
// Testing: checks that the strip under the title bar, not the page, gets the mouse there (so it moves the window), and
// that the page gets it below; then drops FILE on the strip, which should hand it to setup like a drop on the page.
bool testDrop(ThumbsonsPanel* p, NSString* file) {
    NSView* root = p.window.contentView;
    ThumbsonsDragBand* band = p.band;
    if(!band) {
        Log::error("Thumbsons", "Setup window test: the window has no strip under its title bar");
        return false;
    }
    // Between the bottom of the title bar and the bottom of the strip; and the window's middle.
    NSPoint inStrip = NSMakePoint(NSMidX(root.bounds), (NSMaxY(p.window.contentLayoutRect) + NSMinY(band.frame)) / 2);
    NSPoint middle = NSMakePoint(NSMidX(root.bounds), NSMidY(root.bounds));
    NSView* stripHit = [root.superview hitTest:[root convertPoint:inStrip toView:root.superview]];
    NSView* middleHit = [root.superview hitTest:[root convertPoint:middle toView:root.superview]];
    bool stripOk = stripHit == band, middleOk = [middleHit isDescendantOf:p.web];
    NSPasteboard* pb = [NSPasteboard pasteboardWithUniqueName];
    [pb clearContents];
    [pb writeObjects:@[ [NSURL fileURLWithPath:file] ]];
    ThumbsonsTestDrag* drag = [[ThumbsonsTestDrag alloc] init];
    drag.draggingPasteboard = pb;
    id<NSDraggingInfo> info = (id<NSDraggingInfo>)drag;
    NSDragOperation entered = [band draggingEntered:info];
    BOOL dropped = entered == NSDragOperationCopy && [band prepareForDragOperation:info] && [band performDragOperation:info];
    [pb releaseGlobally];
    Log::info("Thumbsons", "Setup window test: the strip under the title bar %s, the page %s; a file dropped on the strip was %s",
              stripOk ? "gets the mouse there" : "does NOT get the mouse there",
              middleOk ? "gets it below" : "does NOT get it below", dropped && p.busy ? "handed to setup" : "NOT handed to setup");
    return stripOk && middleOk && dropped && p.busy;
}
}  // namespace

namespace {
// Testing (host/tests/update.sh): the launcher with its window kept off the screen. It closes once it's up and an update's
// leftovers are cleared away; or presses its Update button as a player does, with pictures and notes of what it shows.
bool g_quitWhenOpen = false;
std::string g_updatePng;

NSTimer* driveUnseen(ThumbsonsPanel* p) {
    p.window.alphaValue = 0;
    p.window.ignoresMouseEvents = YES;
    __block int stage = 0, ticks = 0;
    __block bool working = false;
    std::string prefix = g_updatePng;
    std::string want = getenv("THUMBSONS_TEST_UPDATE_DO") ? getenv("THUMBSONS_TEST_UPDATE_DO") : "";
    auto note = [p, prefix](const char* name) {
        snapshotTo(p, prefix + "-" + name + ".png");
        __block std::string text;
        __block BOOL done = NO;
        [p.web evaluateJavaScript:@"($('notice').hidden ? '(no card)' : $('notice').innerText.replace(/\\s*\\n\\s*/g, ' | ')) + ' || ' + $('status').textContent + ' || ' + $('main').textContent + ($('main').disabled ? ' (off)' : '')"
                completionHandler:^(id v, NSError*) {
                  text = str(v);
                  done = YES;
                }];
        spinUntil(^BOOL { return done; }, 5);
        std::ofstream(prefix + ".txt", std::ios::app) << name << ": " << text << "\n";
    };
    NSTimer* t = [NSTimer timerWithTimeInterval:0.05
                                        repeats:YES
                                          block:^(NSTimer* timer) {
                                            if(working || !p.loaded)
                                                return;
                                            working = true;
                                            ticks++;
                                            if(prefix.empty()) {
                                                if(ticks > 5 && !Updater::tidying()) {
                                                    // What a player would read now: the log has it, for the tests.
                                                    snapshotTo(p, HostPaths::logsDir() + "launcher.png");
                                                    __block BOOL read = NO;
                                                    [p.web evaluateJavaScript:@"$('notice').hidden ? '(no card)' : $('notice').innerText.replace(/\\s*\\n\\s*/g, ' | ')"
                                                            completionHandler:^(id v, NSError*) {
                                                              Log::info("UI", "The launcher's card: %s", str(v).c_str());
                                                              read = YES;
                                                            }];
                                                    spinUntil(^BOOL { return read; }, 5);
                                                    [p finish:0];
                                                }
                                            } else if(stage == 0 && (!g_offer.version.empty() || ticks > 400)) {
                                                spinUntil(^BOOL { return NO; }, 0.3);
                                                note("offer");
                                                stage = 1;
                                                if(g_offer.version.empty())
                                                    [p finish:0];
                                                else
                                                    [p.web evaluateJavaScript:want == "twice" ? @"$('update').click(); $('update').click()" : @"$('update').click()"
                                                            completionHandler:nil];
                                            } else if(stage == 1 && g_updateStep.rfind("Downloading", 0) == 0) {
                                                stage = 2;
                                                note("downloading");
                                                if(want == "cancel")
                                                    [p.web evaluateJavaScript:@"$('cancelUpdate').click()" completionHandler:nil];
                                                if(want == "close")
                                                    [p.window close];
                                            } else if(stage >= 1 && !g_updateFailed.empty()) {
                                                spinUntil(^BOOL { return NO; }, 0.2);
                                                note("failed");
                                                [p finish:0];
                                            }
                                            working = false;
                                          }];
    [[NSRunLoop mainRunLoop] addTimer:t forMode:NSRunLoopCommonModes];
    return t;
}
}  // namespace

void MacUI::testLauncherUnseen(bool quitWhenOpen, const std::string& updatePng) {
    g_quitWhenOpen = quitWhenOpen;
    g_updatePng = updatePng;
}

bool MacUI::newerTown() {
    std::string page = Updater::page();
    Manage::Backup backup;
    bool have = Manage::newestReadable(backup);
    std::vector<std::string> buttons;
    if(!page.empty())
        buttons.push_back("Open the Download Page");
    if(have)
        buttons.push_back("Restore the Backup");
    buttons.push_back("Quit");
    int i = alert("Your town is from a newer version",
                  "A newer version of The Thumbsons saved your town, and this one can't read it. Nothing has been changed: the "
                  "newer version still opens it." +
                      (have ? "\n\nOr this version can go back to the backup from " + backupWhen(backup.name) +
                                  ". Your town as it is now is kept as another backup, for the newer version."
                            : std::string()),
                  buttons);
    std::string chose = i >= 0 && i < (int)buttons.size() ? buttons[i] : "Quit";
    if(chose == "Open the Download Page")
        [[NSWorkspace sharedWorkspace] openURL:[NSURL URLWithString:ns(page)]];
    if(chose != "Restore the Backup")
        return false;
    std::string error;
    if(Manage::restore(backup.name, error))
        return true;
    alert("The town wasn't restored", error, {"OK"});
    return false;
}

bool MacUI::runLauncher(bool setUp) {
    @autoreleasepool {
        ThumbsonsPanel* p = launcherPanel(false, setUp);
        // Testing: THUMBSONS_TEST_SETUP_DROP names a copy of the game. Once the page is up, it's dropped on the strip
        // under the title bar (the drag itself is made up; what it carries and the window's handling of it are real),
        // and Play is pressed when the copy checks out: the same window and steps a player goes through.
        NSTimer* drive = nil;
        const char* drop = getenv("THUMBSONS_TEST_SETUP_DROP");
        const char* press = getenv("THUMBSONS_TEST_LAUNCHER");
        if(setUp && ((drop && *drop) || (press && *press))) {
            // Testing, once set up: log what the launcher shows (its heading, status and button), then press Play.
            __block bool pressed = false;
            drive = [NSTimer timerWithTimeInterval:0.25
                                           repeats:YES
                                             block:^(NSTimer* t) {
                                               if(pressed || !p.loaded)
                                                   return;
                                               pressed = true;
                                               [t invalidate];
                                               [p.web evaluateJavaScript:@"[...document.querySelectorAll('main > "
                                                                         @"section:not([hidden]) h1, #status, #main')]"
                                                                         @".map(e => e.textContent).join(' / ')"
                                                       completionHandler:^(id v, NSError*) {
                                                         Log::info("Thumbsons", "Launcher showed: %s", str(v).c_str());
                                                         [p.web evaluateJavaScript:@"mainButton()" completionHandler:nil];
                                                       }];
                                             }];
            [[NSRunLoop mainRunLoop] addTimer:drive forMode:NSRunLoopCommonModes];
        } else if(!setUp && drop && *drop) {
            NSString* file = ns(drop);
            __block bool dropped = false;
            drive = [NSTimer timerWithTimeInterval:0.25
                                           repeats:YES
                                             block:^(NSTimer* t) {
                                               if(!dropped && p.loaded) {
                                                   dropped = true;
                                                   if(!testDrop(p, file)) {
                                                       [t invalidate];
                                                       [p finish:0];
                                                   }
                                               } else if(dropped && p.outcome == 1) {
                                                   [t invalidate];
                                                   [p.web evaluateJavaScript:@"play()" completionHandler:nil];
                                               } else if(dropped && p.outcome == 2) {
                                                   [t invalidate];
                                                   [p finish:0];
                                               }
                                             }];
            [[NSRunLoop mainRunLoop] addTimer:drive forMode:NSRunLoopCommonModes];
        }
        __weak ThumbsonsPanel* weak = p;
        p.onLoaded = ^{
          lookForUpdates(weak);
        };
        NSTimer* unseen = g_quitWhenOpen || !g_updatePng.empty() ? driveUnseen(p) : nil;
        bool ok = runPanel(p) == 1;
        [drive invalidate];
        [unseen invalidate];
        p.onLoaded = nil;
        // Closed during an update: it stops where it can, and isn't left running behind a game or a closed window.
        Updater::cancel();
        spinUntil(^BOOL { return !p.busy; }, 120);
        return ok && !Updater::swapped();
    }
}

void MacUI::installManageMenuItem() {
    static ThumbsonsMenuTarget* target = [[ThumbsonsMenuTarget alloc] init];
    NSMenu* app = [[NSApp mainMenu] numberOfItems] > 0 ? [[[NSApp mainMenu] itemAtIndex:0] submenu] : nil;
    if(!app)
        return;
    // SDL's app menu has a Preferences item that does nothing, on Cmd+, (where Mac apps keep their settings): Manage
    // The Thumbsons takes it over.
    // Mods…, on Cmd+Shift+M, right after Manage.
    auto addMods = [&](NSInteger at) {
        NSMenuItem* mods = [[NSMenuItem alloc] initWithTitle:@"Mods…" action:@selector(mods:) keyEquivalent:@"m"];
        mods.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagShift;
        mods.target = target;
        [app insertItem:mods atIndex:at];
    };
    for(NSInteger i = 0; i < app.numberOfItems; i++) {
        NSMenuItem* it = [app itemAtIndex:i];
        if(it.action == nil && [it.keyEquivalent isEqualToString:@","]) {
            it.title = @"Manage The Thumbsons…";
            it.action = @selector(manage:);
            it.target = target;
            addMods(i + 1);
            return;
        }
    }
    NSInteger at = 0;
    for(NSInteger i = 0; i < app.numberOfItems; i++)
        if([app itemAtIndex:i].action == @selector(orderFrontStandardAboutPanel:))
            at = i + 1;
    [app insertItem:[NSMenuItem separatorItem] atIndex:at];
    NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:@"Manage The Thumbsons…" action:@selector(manage:) keyEquivalent:@","];
    item.target = target;
    [app insertItem:item atIndex:at + 1];
    addMods(at + 2);
}

void MacUI::requestMods() {
    g_modsRequested = true;
}

bool MacUI::takeModsRequest() {
    return g_modsRequested.exchange(false);
}

std::string MacUI::showMods(bool inGame) {
    @autoreleasepool {
        ThumbsonsPanel* p = modsPanel(false, inGame);
        spinUntil(^BOOL { return p.loaded; }, 10);
        [p call:@"render" args:A(modsState(inGame))];
        __block std::string shown;
        NSTimer* close = nil;
        const char* t = getenv("THUMBSONS_TEST_MODS");
        std::string test = std::exchange(g_modsTest, std::string());
        if((t && *t) || !test.empty()) {
            // Testing: note what the window shows (and save a picture of it with THUMBSONS_TEST_MODS=PNG), then close
            // it; or, from a test script, gather the changes it gave and press Apply and Restart.
            std::string png = t ? t : "";
            NSString* then = test.empty() || test == "close"
                                 ? @"post({do:'close'})"
                                 : [NSString stringWithFormat:@"queue = %@; showQueue(); done()", ns(test)];
            close = [NSTimer timerWithTimeInterval:1.5
                                           repeats:NO
                                             block:^(NSTimer*) {
                                               if(!png.empty())
                                                   snapshotTo(p, png);
                                               [p.web evaluateJavaScript:@"[$('today').innerText, [...document.querySelectorAll('#seasons button')].map(b => b.innerText).join(', '), 'donuts ' + $('donuts').value + ', money ' + $('money').value + ', level ' + $('level').value, $('done').innerText].join(' / ')"
                                                       completionHandler:^(id v, NSError*) {
                                                         shown = str(v);
                                                         [p.web evaluateJavaScript:then completionHandler:nil];
                                                       }];
                                             }];
            [[NSRunLoop mainRunLoop] addTimer:close forMode:NSRunLoopCommonModes];
        }
        runPanel(p);
        [close invalidate];
        return shown;
    }
}

bool MacUI::takeManageRequest() {
    return g_manageRequested.exchange(false);
}

std::string MacUI::showManage() {
    @autoreleasepool {
        ThumbsonsPanel* p = managePanel(false);
        spinUntil(^BOOL { return p.loaded; }, 10);
        [p call:@"render" args:A(manageState())];
        __block std::string shown;
        NSTimer* close = nil;
        if(g_manageForTest.exchange(false)) {
            // A test script chose the menu item: note what the window shows, then press its Done button.
            close = [NSTimer
                timerWithTimeInterval:1.0
                              repeats:NO
                                block:^(NSTimer*) {
                                  [p.web evaluateJavaScript:@"[...document.querySelectorAll('h1, h2')].map(h => h.innerText)"
                                                            @".join(' / ') + ' / ' + document.querySelectorAll("
                                                            @"'#backups button').length + ' backups listed'"
                                          completionHandler:^(id v, NSError*) {
                                            shown = str(v);
                                            [p.web evaluateJavaScript:@"document.getElementById('done').click()"
                                                    completionHandler:nil];
                                          }];
                                }];
            [[NSRunLoop mainRunLoop] addTimer:close forMode:NSRunLoopCommonModes];
        }
        runPanel(p);
        [close invalidate];
        return shown;
    }
}

std::string MacUI::chooseModsFromMenu(const std::string& then) {
    NSMenu* app = [[NSApp mainMenu] numberOfItems] > 0 ? [[[NSApp mainMenu] itemAtIndex:0] submenu] : nil;
    for(NSMenuItem* it in app.itemArray)
        if(it.action == @selector(mods:)) {
            g_modsTest = then.empty() ? "close" : then;
            [NSApp sendAction:it.action to:it.target from:it];
            bool shift = it.keyEquivalentModifierMask & NSEventModifierFlagShift;
            return std::string("chose \"") + it.title.UTF8String + "\" (Cmd+" + (shift ? "Shift+" : "") +
                   it.keyEquivalent.uppercaseString.UTF8String + ")";
        }
    return "no Mods item in the app menu";
}

std::string MacUI::chooseManageFromMenu() {
    NSMenu* app = [[NSApp mainMenu] numberOfItems] > 0 ? [[[NSApp mainMenu] itemAtIndex:0] submenu] : nil;
    for(NSMenuItem* it in app.itemArray)
        if(it.action == @selector(manage:)) {
            g_manageForTest = true;
            [NSApp sendAction:it.action to:it.target from:it];
            return std::string("chose \"") + it.title.UTF8String + "\" (Cmd+" + it.keyEquivalent.UTF8String + ")";
        }
    return "no Manage The Thumbsons item in the app menu";
}

bool MacUI::testSetupWindow(const std::vector<std::string>& inputs, const std::string& pngPrefix, std::string& text) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        ThumbsonsPanel* p = launcherPanel(true, false);
        [p.window orderFront:nil];
        spinUntil(^BOOL { return p.loaded; }, 15);
        snapshotTo(p, pngPrefix + "-start.png");
        // How a file dragged over the window and a setup under way look, staged with the page's own functions: a real
        // setup is usually over too quickly to catch. The setup below starts the page afresh.
        [p.web evaluateJavaScript:@"hover(true)" completionHandler:nil];
        spinUntil(^BOOL { return NO; }, 0.4);
        snapshotTo(p, pngPrefix + "-drop.png");
        [p.web evaluateJavaScript:@"hover(false); working(); line('Reading the copy'); line('Checking it')"
                completionHandler:nil];
        spinUntil(^BOOL { return NO; }, 0.4);
        snapshotTo(p, pngPrefix + "-working.png");
        startSetup(p, inputs);
        spinUntil(^BOOL { return p.busy; }, 2);
        spinUntil(^BOOL { return !p.busy; }, 120);
        spinUntil(^BOOL { return NO; }, 0.3);  // the last page update
        snapshotTo(p, pngPrefix + "-done.png");
        text = pageText(p);
        bool ready = text.find("Ready to play") != std::string::npos;
        if(ready) {
            // Press Play with the page's own choice.
            [p.web evaluateJavaScript:@"play()" completionHandler:nil];
            spinUntil(^BOOL { return p.result == 1; }, 5);
        }
        [p.web.configuration.userContentController removeScriptMessageHandlerForName:@"thumbsons"];
        [p.window orderOut:nil];
        return ready && p.result == 1;
    }
}

std::string MacUI::testLauncherWindow(const std::string& pngPrefix) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        ThumbsonsPanel* p = launcherPanel(true, true);
        [p.window orderFront:nil];
        spinUntil(^BOOL { return p.loaded; }, 15);
        spinUntil(^BOOL { return NO; }, 0.3);
        snapshotTo(p, pngPrefix + "-welcome.png");
        std::string text = pageText(p);
        // Settings, pressed as a player presses it: Manage opens over the launcher, and (as for a test script's menu
        // choice) presses its own Done; then the launcher is back.
        int before = g_settingsRuns;
        g_manageForTest = true;
        [p.web evaluateJavaScript:@"document.getElementById('settings').click()" completionHandler:nil];
        spinUntil(^BOOL { return g_settingsRuns > before; }, 20);
        g_manageForTest = false;
        text += g_settingsRuns > before ? "\nSettings: Manage opened over the launcher, and the launcher came back\n"
                                        : "\nSettings: Manage did NOT open and come back\n";
        // THUMBSONS_TEST_TOWN: a town dropped on the launcher, the question answered yes by itself.
        if(const char* town = getenv("THUMBSONS_TEST_TOWN"); town && *town && p.web.onDrop) {
            g_autoConfirm = true;
            g_lastImport = -1;
            p.web.onDrop(@[ ns(town) ]);
            spinUntil(^BOOL { return NO; }, 0.5);
            g_autoConfirm = false;
            snapshotTo(p, pngPrefix + "-imported.png");
            text += std::string("Town dropped: ") +
                    (g_lastImport == 1 ? "imported" : g_lastImport == 0 ? "not imported" : "nothing happened") + "\n" +
                    pageText(p);
        }
        [p.web.configuration.userContentController removeScriptMessageHandlerForName:@"thumbsons"];
        [p.window orderOut:nil];
        return text;
    }
}

std::string MacUI::testManageWindow(const std::string& pngPrefix) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        g_manageFromLauncher = true;  // with what it offers there
        ThumbsonsPanel* p = managePanel(true);
        [p.window orderFront:nil];
        spinUntil(^BOOL { return p.loaded; }, 15);
        [p call:@"render" args:A(manageState())];
        spinUntil(^BOOL { return NO; }, 0.3);
        snapshotTo(p, pngPrefix + "-start.png");
        [p.web evaluateJavaScript:@"check()" completionHandler:nil];
        __block std::string text;
        spinUntil(^BOOL {
          text = pageText(p);
          return text.find("Startup settings") != std::string::npos || text.find("game file kept") != std::string::npos ||
                 text.find("can't") != std::string::npos;
        },
                  60);
        snapshotTo(p, pngPrefix + "-checked.png");
        __block BOOL answered = NO;
        [p.web evaluateJavaScript:@"'\\nGame language: ' + $('language').selectedOptions[0].textContent + '\\n' + ($('updates').hidden ? 'No updates' : $('updates').innerText.replace(/\\n+/g, ' | '))"
                completionHandler:^(id v, NSError*) {
                  text += str(v);
                  answered = YES;
                }];
        spinUntil(^BOOL { return answered; }, 5);
        [p.web.configuration.userContentController removeScriptMessageHandlerForName:@"thumbsons"];
        [p.window orderOut:nil];
        return text;
    }
}

std::string MacUI::testModsWindow(const std::string& pngPrefix) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        std::string out;
        auto js = [](ThumbsonsPanel* p, NSString* code) {
            __block std::string v;
            __block BOOL done = NO;
            [p.web evaluateJavaScript:code
                    completionHandler:^(id r, NSError* e) {
                      v = e ? std::string("error: ") + e.localizedDescription.UTF8String : str(r);
                      done = YES;
                    }];
            spinUntil(^BOOL { return done; }, 30);
            return v;
        };
        // What doesn't fit: a card, a tab's pane, the currencies' note, today or coming up cut off (lists may scroll).
        NSString* clipped = @"[...document.querySelectorAll('.card, .pane:not([hidden]), .today, .coming')]"
                            @".concat([...document.querySelectorAll('.currencies')].filter((c) => !c.querySelector('.fields')))"
                            @".filter((x) => x.scrollHeight > x.clientHeight + 1 || x.scrollWidth > x.clientWidth + 1)"
                            @".map((x) => (x.id || x.className) + ' ' + x.scrollHeight + '>' + x.clientHeight).join(', ') || 'none'";
        NSString* shows = @"[$('today').innerText, [...document.querySelectorAll('#seasons .season')].length + ' seasons', "
                          @"'donuts ' + $('donuts').value + ', money ' + $('money').value + ', level ' + $('level').value + ', XP ' + $('xp').value, "
                          @"$('status').innerText, $('note').innerText, $('undo').hidden ? '' : $('undo').innerText, "
                          @"$('done').innerText].filter(x => x).join(' / ')";
        // Over the launcher: every change happens at once.
        ThumbsonsPanel* p = modsPanel(true, false);
        [p.window orderFront:nil];
        spinUntil(^BOOL { return p.loaded; }, 15);
        [p call:@"render" args:A(modsState(false))];
        spinUntil(^BOOL { return NO; }, 0.3);
        snapshotTo(p, pngPrefix + "-launcher.png");
        out += "launcher: " + js(p, shows) + "\n";
        out += "clipped (launcher): " + js(p, clipped) + "\n";
        auto step = [&](const char* name, NSString* action) {
            js(p, [NSString stringWithFormat:@"$('status').innerText = ''; %@", action]);
            spinUntil(^BOOL { return !js(p, @"$('status').innerText").empty(); }, 60);
            out += std::string(name) + ": " + js(p, shows) + "\n";
        };
        step("set donuts", @"$('donuts').value = 4321; setTown()");
        step("pin Halloween", @"pick('thohxxxiv')");
        snapshotTo(p, pngPrefix + "-pinned.png");
        out += "clipped (pinned): " + js(p, clipped) + "\n";
        js(p, @"tab('pick'); 'ok'");
        snapshotTo(p, pngPrefix + "-pick.png");
        out += "clipped (pick): " + js(p, clipped) + "\n";
        js(p, @"tab('off'); 'ok'");
        out += "clipped (off): " + js(p, clipped) + "\n";
        step("undo", @"undo()");
        step("automatic", @"pick('auto')");
        step("date", @"tab('date'); $('date').value = '2019-10-20'; chooseDate()");
        snapshotTo(p, pngPrefix + "-date.png");
        out += "clipped (date): " + js(p, clipped) + "\n";
        out += "date tab: " + js(p, @"[...document.querySelectorAll('.tabs button')].map((b) => b.innerText + (b.classList.contains('on') ? '*' : '') + (b.classList.contains('view') ? '^' : '')).join(' ')") + "\n";
        step("leave out Christmas", @"tab('auto'); season('christmas', false)");
        out += "switches: " + js(p, @"[...document.querySelectorAll('#switches input')].map((c) => c.dataset.key + (c.checked ? '+' : '-')).join(' ')") + "\n";
        step("Christmas again", @"season('christmas', true)");
        step("automatic again", @"pick('auto')");
        step("finish", @"skip(168)");
        step("undo finish", @"undo()");
        NSString* junk = @"$('junk').innerText + ($('junk').disabled ? ' (off)' : '') + ' / ' + $('junkNote').innerText";
        out += "junk: " + js(p, junk) + "\n";
        step("clear junk", @"clearJunk()");
        out += "junk after: " + js(p, junk) + "\n";
        out += "clipped (junk): " + js(p, clipped) + "\n";
        step("undo clear junk", @"undo()");
        out += "junk back: " + js(p, junk) + "\n";
        out += "unpackaged: " +
               js(p, @"const e = S.calendar.events.find((x) => x.packaged === false); $('find').value = e.name; findEvents(); "
                     @"const r = [...document.querySelectorAll('#found .row')].find((x) => x.innerText.includes(e.name)); "
                     @"[r && r.classList.contains('off') ? 'greyed' : 'shown', r && r.querySelector('button') ? 'with Play' : 'no Play', "
                     @"r ? r.querySelector('.size').innerText : '', "
                     @"S.calendar.events.filter((x) => x.packaged === false).some((x) => [...document.querySelectorAll('#seasons option')].some((o) => o.value === x.id)) ? 'in a season' : 'in no season'].join(', ')") +
               "\n";
        step("skip an hour", @"skip(1)");  // leaves an Undo for the window over the game
        [p.web.configuration.userContentController removeScriptMessageHandlerForName:@"thumbsons"];
        [p.window orderOut:nil];
        // Over the game: changes are gathered, and Apply and Restart asks for them to be made at the quit.
        ThumbsonsPanel* g = modsPanel(true, true);
        [g.window orderFront:nil];
        spinUntil(^BOOL { return g.loaded; }, 15);
        [g call:@"render" args:A(modsState(true))];
        spinUntil(^BOOL { return NO; }, 0.3);
        out += "in game: " + js(g, shows) + "\n";
        js(g, @"tab('pick'); pick('xmas2022'); $('donuts').value = 5000; setTown(); skip(8); 'ok'");
        snapshotTo(g, pngPrefix + "-game.png");
        out += "clipped (game): " + js(g, clipped) + "\n";
        js(g, @"tab('auto'); 'ok'");
        snapshotTo(g, pngPrefix + "-game-auto.png");
        out += "clipped (game, Automatic): " + js(g, clipped) + "\n";
        out += "gathered: " + js(g, shows) + "\n";
        // A value past its limit; a second Set; and the old value typed back.
        js(g, @"window.was = $('money').value; $('level').value = 1000; setTown(); 'ok'");
        out += "too much: " + js(g, @"$('townNote').innerText + ' note: ' + $('note').innerText") + "\n";
        js(g, @"$('level').value = 50; setTown(); setTown(); 'ok'");
        out += "set twice: " + js(g, shows) + "\n";
        js(g, @"$('level').value = player().level; setTown(); 'ok'");
        out += "typed back: " + js(g, shows) + "\n";
        js(g, @"undo(); season('halloween', false); tab('pick'); $('repeat').checked = true; repeatChanged(); 'ok'");
        out += "with undo: " + js(g, shows) + "\n";
        js(g, @"clearJunk(); 'ok'");
        out += "with junk: " + js(g, junk) + " / " + js(g, @"$('note').innerText") + "\n";
        snapshotTo(g, pngPrefix + "-game-junk.png");
        out += "clipped (game, junk): " + js(g, clipped) + "\n";
        js(g, @"done(); 'ok'");
        spinUntil(^BOOL { return g.outcome == 2; }, 10);
        Manage::Pending pending = Manage::requested();
        out += std::string("after Apply and Restart: ") +
               (pending.kind == Manage::Pending::MODS ? "mods requested: " + pending.mods + ", skip " +
                                                            std::to_string(pending.skipHours) + " h" +
                                                            (pending.reopen ? ", then open again" : "") +
                                                            (pending.undo ? ", undo first" : "") +
                                                            (pending.player.empty() ? "" : ", player " + pending.player) +
                                                            (pending.clearJunk ? ", clear all junk" : "")
                                                      : "nothing requested") +
               "; events now " + Settings::eventsJson();
        Manage::request({});  // a test: nothing quits
        [g.web.configuration.userContentController removeScriptMessageHandlerForName:@"thumbsons"];
        [g.window orderOut:nil];
        return out;
    }
}

bool MacUI::deleteGameFile(std::string& trashed, std::string& error) {
    @autoreleasepool {
        namespace fs = std::filesystem;
        Manage::GameFile g = Manage::gameFile();
        if(g.parts.empty()) {
            error = "There's no game here.";
            return false;
        }
        // One folder holds it all, so the Trash shows one item, and that folder, dropped on the launcher, sets the game
        // up again. Inside the data folder's disk the moves are renames: nothing is copied.
        std::error_code ec;
        fs::path root = HostPaths::root(), folder = root / "The Thumbsons game";
        for(int i = 2; fs::exists(fs::symlink_status(folder, ec)); i++)
            folder = root / ("The Thumbsons game " + std::to_string(i));
        std::vector<std::pair<fs::path, fs::path>> moved;  // from, to
        // After an error: every part back where it was. Only empty folders are removed, so nothing is ever lost.
        auto putBack = [&] {
            std::error_code e;
            for(auto it = moved.rbegin(); it != moved.rend(); ++it) {
                fs::create_directories(it->first.parent_path(), e);
                fs::rename(it->second, it->first, e);
            }
            fs::remove(folder / "game's content", e);
            fs::remove(folder, e);
        };
        fs::create_directories(folder, ec);
        if(ec) {
            error = "Can't make a folder in " + shortPath(root.string()) + ": " + ec.message();
            return false;
        }
        for(const auto& part : g.parts) {
            fs::path from = part.path, to = folder / part.as;
            fs::create_directories(to.parent_path(), ec);
            if(!ec)
                fs::rename(from, to, ec);
            if(ec) {
                error = "Can't move " + shortPath(from.string()) + ": " + ec.message();
                putBack();
                return false;
            }
            moved.push_back({from, to});
        }
        NSURL* at = nil;
        NSError* e = nil;
        if(![[NSFileManager defaultManager] trashItemAtURL:[NSURL fileURLWithPath:ns(folder.string())]
                                          resultingItemURL:&at
                                                     error:&e]) {
            error = "Can't move it to the Trash: " +
                    (e ? std::string(e.localizedDescription.UTF8String) : std::string("no reason given"));
            putBack();
            return false;
        }
        trashed = at.path ? std::string(at.path.UTF8String) : folder.string();
        fs::remove(root / "apk", ec);  // empty now (anything else in it stays)
        return true;
    }
}

std::string MacUI::testLauncherDelete(const std::string& pngPrefix, const std::vector<std::string>& inputs, bool& ok) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        ThumbsonsPanel* p = launcherPanel(true, true);
        [p.window orderFront:nil];
        spinUntil(^BOOL { return p.loaded; }, 15);
        spinUntil(^BOOL { return NO; }, 0.3);
        snapshotTo(p, pngPrefix + "-welcome.png");
        std::string text = "== The launcher, set up\n" + pageText(p) + "\n";
        // Drags of a file over the window, made up the way testDrop's is (what they carry and the page's handling of
        // them are real). Set up, the page refuses them.
        NSMutableArray<NSPasteboard*>* boards = [NSMutableArray array];
        auto dragOf = [boards](const std::string& path) {
            ThumbsonsTestDrag* d = [[ThumbsonsTestDrag alloc] init];
            d.draggingPasteboard = [NSPasteboard pasteboardWithUniqueName];
            [d.draggingPasteboard clearContents];
            [d.draggingPasteboard writeObjects:@[ [NSURL fileURLWithPath:ns(path)] ]];
            [boards addObject:d.draggingPasteboard];
            return (id<NSDraggingInfo>)d;
        };
        id<NSDraggingInfo> before = dragOf(inputs.empty() ? HostPaths::apkPath() : inputs[0]);
        bool tookBefore = [p.web draggingEntered:before] == NSDragOperationCopy;
        [p.web draggingExited:before];
        // Delete, pressed as a player presses it; its question answers yes by itself.
        g_autoConfirm = true;
        [p.web evaluateJavaScript:@"document.getElementById('deleteGame').click()" completionHandler:nil];
        __block std::string now;
        spinUntil(^BOOL {
          now = pageText(p);
          return now.find("Add your game") != std::string::npos;
        },
                  30);
        g_autoConfirm = false;
        spinUntil(^BOOL { return NO; }, 0.3);
        snapshotTo(p, pngPrefix + "-deleted.png");
        text += "== After Delete\n" + now + "\n";
        ok = !tookBefore && now.find("Add your game") != std::string::npos;
        // Then a copy of the game dropped on it, as a new player adds theirs: `inputs[0]`, or else the folder Delete put
        // in the Trash.
        std::string file = inputs.empty() ? g_trashedGameFolder : inputs[0];
        if(file.empty()) {
            text += "Nothing to drop: Delete put nothing in the Trash.\n";
            ok = false;
        } else {
            id<NSDraggingInfo> info = dragOf(file);
            bool took = [p.web draggingEntered:info] == NSDragOperationCopy && [p.web prepareForDragOperation:info] &&
                        [p.web performDragOperation:info];
            spinUntil(^BOOL { return p.busy; }, 2);
            spinUntil(^BOOL { return !p.busy; }, 120);
            spinUntil(^BOOL { return NO; }, 0.3);  // the last page update
            snapshotTo(p, pngPrefix + "-setup.png");
            std::string after = pageText(p);
            text += "== After dropping " + std::string(ns(file).lastPathComponent.UTF8String) + " on it\n" + after + "\n";
            text += std::string("A dropped file was ") + (tookBefore ? "taken" : "refused") +
                    " before Delete, and " + (took ? "taken" : "refused") + " after it.\n";
            ok = ok && took && after.find("Ready to play") != std::string::npos;
        }
        for(NSPasteboard* b in boards)
            [b releaseGlobally];
        [p.web.configuration.userContentController removeScriptMessageHandlerForName:@"thumbsons"];
        [p.window orderOut:nil];
        return text;
    }
}
