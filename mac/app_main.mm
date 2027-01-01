// AU Bridge (Mac app): window, status, log. The network core and the audio unit hosting are in core.cpp / au_backend.mm.
#import <Cocoa/Cocoa.h>
#include "au_backend.h"
#include "core.h"
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <unistd.h>
#include <algorithm>

using namespace bridge;

static std::vector<std::string> localAddresses()
{
    std::vector<std::string> v; ifaddrs* ifs = nullptr;
    if (getifaddrs(&ifs) == 0)
    {
        for (ifaddrs* i = ifs; i; i = i->ifa_next)
        {
            if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || (i->ifa_flags & IFF_LOOPBACK) || !(i->ifa_flags & IFF_UP)) continue;
            char b[64]; inet_ntop(AF_INET, &((sockaddr_in*)i->ifa_addr)->sin_addr, b, sizeof b); v.push_back(std::string(i->ifa_name) + " " + b);
        }
        freeifaddrs(ifs);
    }
    return v;
}

static NSColor* C(int r, int g, int b) { return [NSColor colorWithSRGBRed:r / 255.0 green:g / 255.0 blue:b / 255.0 alpha:1]; }
static NSColor *kBg, *kPanel, *kText, *kDim, *kAccent;

@interface AppDelegate : NSObject <NSApplicationDelegate, NSTableViewDataSource, NSTableViewDelegate, NSTextFieldDelegate, NSSearchFieldDelegate>
{
    NSButton* auto_; NSTextField *ccNext_, *ccPrev_, *ccCh_; NSButton *ccPulse_, *ccOn_; NSPanel* ccPanel_; NSString* ccAuId_; uint32_t ccSes_; NSPopUpButton* zoom_; NSArray* zoomVals_;
    NSWindow* win_; NSTextField* chip_; NSTextField* sessionLbl_; NSTextView* log_; NSTableView* table_; NSPopUpButton* pick_;
    NSSearchField* search_; NSPopUpButton* sort_; NSButton* favOnly_; NSTextField* count_; NSButton* loadBtn_;
    Server* server_; IHost* host_; NSTimer* timer_; id activity_; std::vector<uint32_t> ids_; std::vector<bool> fxs_; bool viewFx_;
    std::vector<AuInfo> all_; std::vector<size_t> view_; std::string loadedId_;
    NSScrollView* stripScroll_; NSTableView* preTable_; NSTextField* preTitle_; std::vector<std::string> preNames_; int preCur_; std::string stripSig_; NSMutableArray<NSTextField*>* stripStats_; int preTick_; std::vector<SlotInfo> lastSnap_;
}
@end

@implementation AppDelegate
- (NSTextField*)label:(NSString*)t frame:(NSRect)f size:(CGFloat)sz color:(NSColor*)c bold:(BOOL)b
{
    NSTextField* l = [NSTextField labelWithString:t]; l.frame = f; l.textColor = c; l.font = b ? [NSFont boldSystemFontOfSize:sz] : [NSFont systemFontOfSize:sz]; return l;
}
- (void)appendLog:(NSString*)s
{
    NSString* line = [s stringByAppendingString:@"\n"];
    NSAttributedString* a = [[NSAttributedString alloc] initWithString:line attributes:@{NSFontAttributeName: [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular], NSForegroundColorAttributeName: kDim}];
    [log_.textStorage appendAttributedString:a];
    [log_ scrollRangeToVisible:NSMakeRange(log_.string.length, 0)];
}
- (void)applicationDidFinishLaunching:(NSNotification*)n
{
    kBg = C(12, 14, 18); kPanel = C(22, 25, 32); kText = C(235, 238, 244); kDim = C(140, 148, 165); kAccent = C(56, 198, 244);
    activity_ = [[NSProcessInfo processInfo] beginActivityWithOptions:(NSActivityUserInitiated | NSActivityLatencyCritical | NSActivityIdleSystemSleepDisabled) reason:@"AU Bridge audio streaming"];
    NSMenu* bar = [[NSMenu alloc] init]; NSMenuItem* app = [[NSMenuItem alloc] init]; [bar addItem:app];
    NSMenu* m = [[NSMenu alloc] init]; [m addItemWithTitle:@"Quit AU Bridge" action:@selector(terminate:) keyEquivalent:@"q"]; app.submenu = m; NSApp.mainMenu = bar;

    const CGFloat W = 860, H = 760;
    win_ = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, W, H) styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                                         backing:NSBackingStoreBuffered defer:NO];
    win_.title = @"AU Bridge 0.6.0 (FX test)"; [win_ center]; win_.releasedWhenClosed = NO; win_.minSize = NSMakeSize(700, 600);
    win_.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua]; win_.backgroundColor = kBg;
    NSView* v = win_.contentView; v.wantsLayer = YES; v.layer.backgroundColor = kBg.CGColor;
    const NSAutoresizingMaskOptions top = NSViewMinYMargin, topW = NSViewWidthSizable | NSViewMinYMargin;

    // header: title, link chip
    NSTextField* t = [self label:@"AU Bridge" frame:NSMakeRect(20, H - 52, 300, 34) size:26 color:kText bold:YES]; t.autoresizingMask = top; [v addSubview:t];
    chip_ = [self label:@"" frame:NSMakeRect(W - 380, H - 46, 360, 24) size:13 color:kAccent bold:YES]; chip_.alignment = NSTextAlignmentRight; chip_.autoresizingMask = NSViewMinXMargin | NSViewMinYMargin; [v addSubview:chip_];

    // session card
    NSView* card = [[NSView alloc] initWithFrame:NSMakeRect(20, H - 142, W - 40, 80)]; card.wantsLayer = YES; card.layer.backgroundColor = kPanel.CGColor; card.layer.cornerRadius = 8; card.autoresizingMask = topW; [v addSubview:card];
    sessionLbl_ = [NSTextField wrappingLabelWithString:@""]; sessionLbl_.frame = NSMakeRect(14, 8, card.frame.size.width - 28, 64); sessionLbl_.textColor = kText; sessionLbl_.font = [NSFont monospacedSystemFontOfSize:12 weight:NSFontWeightRegular]; sessionLbl_.autoresizingMask = NSViewWidthSizable; [card addSubview:sessionLbl_];
    sessionLbl_.hidden = YES;      // the strips below replace this text (it still carries the error message when the server cannot start)
    stripScroll_ = [[NSScrollView alloc] initWithFrame:NSMakeRect(8, 4, card.frame.size.width - 16, 72)]; stripScroll_.hasHorizontalScroller = YES; stripScroll_.drawsBackground = NO; stripScroll_.borderType = NSNoBorder; stripScroll_.autoresizingMask = NSViewWidthSizable; stripScroll_.scrollerStyle = NSScrollerStyleOverlay;
    stripScroll_.documentView = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 10, 66)]; [card addSubview:stripScroll_]; stripStats_ = [NSMutableArray array];

    // toolbar: MPC picker, search, sort, favourites, rescan
    pick_ = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(20, H - 182, 300, 26) pullsDown:NO]; pick_.autoresizingMask = top; [v addSubview:pick_];
    loadBtn_ = [NSButton buttonWithTitle:@"Load on this MPC" target:self action:@selector(loadSelected:)]; loadBtn_.frame = NSMakeRect(330, H - 182, 150, 26); loadBtn_.autoresizingMask = top; loadBtn_.bezelColor = kAccent; [v addSubview:loadBtn_];
    NSButton* ub = [NSButton buttonWithTitle:@"Show window" target:self action:@selector(showUI:)]; ub.frame = NSMakeRect(488, H - 182, 110, 26); ub.autoresizingMask = top; [v addSubview:ub];
    NSButton* sp = [NSButton buttonWithTitle:@"Save preset..." target:self action:@selector(savePreset:)]; sp.frame = NSMakeRect(606, H - 182, 120, 26); sp.autoresizingMask = top; [v addSubview:sp];
    NSButton* pf = [NSButton buttonWithTitle:@"Presets folder" target:self action:@selector(openPresets:)]; pf.frame = NSMakeRect(732, H - 182, 108, 26); pf.autoresizingMask = top; [v addSubview:pf];
    search_ = [[NSSearchField alloc] initWithFrame:NSMakeRect(20, H - 220, 330, 28)]; search_.placeholderString = @"Search name or maker"; search_.delegate = self; search_.autoresizingMask = top; [v addSubview:search_];
    sort_ = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(360, H - 220, 150, 28) pullsDown:NO]; [sort_ addItemsWithTitles:@[@"Sort: name", @"Sort: maker", @"Sort: favourites first"]]; sort_.target = self; sort_.action = @selector(refilter:); sort_.autoresizingMask = top; [v addSubview:sort_];
    favOnly_ = [NSButton checkboxWithTitle:@"Favourites only" target:self action:@selector(refilter:)]; favOnly_.frame = NSMakeRect(520, H - 219, 140, 26); favOnly_.autoresizingMask = top; [v addSubview:favOnly_];
    NSButton* rb = [NSButton buttonWithTitle:@"Rescan" target:self action:@selector(rescan:)]; rb.frame = NSMakeRect(W - 120, H - 220, 100, 28); rb.autoresizingMask = NSViewMinXMargin | NSViewMinYMargin; [v addSubview:rb];

    // instrument table
    NSScrollView* sc = [[NSScrollView alloc] initWithFrame:NSMakeRect(20, 250, W - 40 - 290, H - 250 - 232)]; sc.hasVerticalScroller = YES; sc.drawsBackground = YES; sc.backgroundColor = kPanel; sc.borderType = NSNoBorder; sc.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    table_ = [[NSTableView alloc] initWithFrame:sc.bounds]; table_.backgroundColor = kPanel; table_.rowHeight = 28; table_.usesAlternatingRowBackgroundColors = NO; table_.gridStyleMask = NSTableViewSolidHorizontalGridLineMask; table_.gridColor = C(36, 40, 50);
    NSTableColumn* c0 = [[NSTableColumn alloc] initWithIdentifier:@"fav"]; c0.width = 36; c0.title = @""; [table_ addTableColumn:c0];
    NSTableColumn* c1 = [[NSTableColumn alloc] initWithIdentifier:@"name"]; c1.width = 300; c1.title = @"Instrument"; [table_ addTableColumn:c1];
    NSTableColumn* c2 = [[NSTableColumn alloc] initWithIdentifier:@"maker"]; c2.width = 150; c2.title = @"Maker"; [table_ addTableColumn:c2];
    table_.dataSource = self; table_.delegate = self; table_.target = self; table_.action = @selector(tableClick:); table_.doubleAction = @selector(loadSelected:);
    sc.documentView = table_; [v addSubview:sc];
    {   // presets of the loaded plug-in of the selected MPC strip
        NSScrollView* ps = [[NSScrollView alloc] initWithFrame:NSMakeRect(W - 20 - 280, 250, 280, H - 250 - 232)]; ps.hasVerticalScroller = YES; ps.drawsBackground = YES; ps.backgroundColor = kPanel; ps.borderType = NSNoBorder; ps.autoresizingMask = NSViewMinXMargin | NSViewHeightSizable;
        preTable_ = [[NSTableView alloc] initWithFrame:ps.bounds]; preTable_.backgroundColor = kPanel; preTable_.rowHeight = 26; preTable_.gridStyleMask = NSTableViewSolidHorizontalGridLineMask; preTable_.gridColor = C(36, 40, 50);
        NSTableColumn* pc = [[NSTableColumn alloc] initWithIdentifier:@"preset"]; pc.width = 260; pc.title = @"Presets of the loaded plug-in"; [preTable_ addTableColumn:pc];
        preTable_.dataSource = self; preTable_.delegate = self; preTable_.target = self; preTable_.doubleAction = @selector(loadPreset:); preCur_ = -1; preTick_ = 0;
        ps.documentView = preTable_; [v addSubview:ps];
    }
    count_ = [self label:@"" frame:NSMakeRect(20, 224, 600, 18) size:12 color:kDim bold:NO]; count_.autoresizingMask = NSViewMaxYMargin; [v addSubview:count_];

    // options
    NSUserDefaults* ud = [NSUserDefaults standardUserDefaults]; [ud registerDefaults:@{@"AutoOpenWindow": @YES, @"WindowZoom": @0}];
    auto_ = [NSButton checkboxWithTitle:@"Open the instrument's window automatically" target:self action:@selector(optionsChanged:)]; auto_.frame = NSMakeRect(20, 192, 340, 24); auto_.autoresizingMask = NSViewMaxYMargin;
    auto_.state = [ud boolForKey:@"AutoOpenWindow"] ? NSControlStateValueOn : NSControlStateValueOff; [v addSubview:auto_];
    NSTextField* zl = [self label:@"Window size:" frame:NSMakeRect(380, 195, 90, 18) size:12 color:kDim bold:NO]; zl.autoresizingMask = NSViewMaxYMargin; [v addSubview:zl];
    zoom_ = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(470, 192, 180, 26) pullsDown:NO]; zoom_.autoresizingMask = NSViewMaxYMargin;
    [zoom_ addItemsWithTitles:@[@"Fit the screen", @"150 %", @"125 %", @"100 %", @"75 %", @"50 %"]]; zoomVals_ = @[@0, @1.5, @1.25, @1.0, @0.75, @0.5];
    { double cur = [ud doubleForKey:@"WindowZoom"]; NSInteger ix = 0; for (NSInteger k = 0; k < (NSInteger)zoomVals_.count; ++k) if (fabs([zoomVals_[(NSUInteger)k] doubleValue] - cur) < 0.001) ix = k; [zoom_ selectItemAtIndex:ix]; }
    zoom_.target = self; zoom_.action = @selector(optionsChanged:); [v addSubview:zoom_];
    NSButton* pcc = [NSButton buttonWithTitle:@"Presets by MIDI CC..." target:self action:@selector(presetCc:)]; pcc.frame = NSMakeRect(670, 192, 180, 26); pcc.autoresizingMask = NSViewMaxYMargin; [v addSubview:pcc];

    // log
    NSScrollView* s2 = [[NSScrollView alloc] initWithFrame:NSMakeRect(20, 20, W - 40, 160)]; s2.hasVerticalScroller = YES; s2.drawsBackground = YES; s2.backgroundColor = kPanel; s2.autoresizingMask = NSViewWidthSizable | NSViewMaxYMargin;
    log_ = [[NSTextView alloc] initWithFrame:s2.bounds]; log_.editable = NO; log_.backgroundColor = kPanel; log_.autoresizingMask = NSViewWidthSizable; s2.documentView = log_; [v addSubview:s2];

    NSString* dir = [NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES).firstObject stringByAppendingPathComponent:@"AU Bridge/slots"];
    ServerOptions o; o.hostName = [[[NSHost currentHost] localizedName] UTF8String]; o.stateDir = [dir UTF8String];
    __weak AppDelegate* weak = self;
    o.log = [weak](const std::string& msg) { NSString* s = [NSString stringWithUTF8String:msg.c_str()]; dispatch_async(dispatch_get_main_queue(), ^{ [weak appendLog:s]; }); };
    host_ = makeAuHost(); server_ = new Server(host_, o); server_->autoOpenWindow = [[NSUserDefaults standardUserDefaults] boolForKey:@"AutoOpenWindow"]; std::string err;
    if (!server_->start(err))
    {
        sessionLbl_.stringValue = [NSString stringWithFormat:@"Cannot start: %s. Is another copy of AU Bridge already running?", err.c_str()];
        delete server_; server_ = nullptr;
    }
    else timer_ = [NSTimer scheduledTimerWithTimeInterval:0.5 target:self selector:@selector(tick:) userInfo:nil repeats:YES];
    [win_ makeKeyAndOrderFront:nil]; [NSApp activateIgnoringOtherApps:YES];
    [self rescan:nil];
}
- (void)rescan:(id)sender
{
    count_.stringValue = @"Scanning audio units...";
    IHost* h = host_; __weak AppDelegate* weak = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        std::vector<AuInfo> v = h->listAUs();
        dispatch_async(dispatch_get_main_queue(), ^{ AppDelegate* me = weak; if (!me) return; me->all_ = v; [me refilter:nil]; [me appendLog:[NSString stringWithFormat:@"Scan: %lu instruments found", (unsigned long)v.size()]]; });
    });
}
static std::string lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }
- (void)refilter:(id)sender
{
    std::vector<std::string> words; { std::string q = lower([search_.stringValue UTF8String] ?: ""), w; for (char c : q) { if (c == ' ') { if (!w.empty()) words.push_back(w); w.clear(); } else w += c; } if (!w.empty()) words.push_back(w); }
    const bool fo = favOnly_.state == NSControlStateValueOn; view_.clear();
    for (size_t i = 0; i < all_.size(); ++i)
    {
        if (all_[i].fx != viewFx_) continue;     // instruments for an AU Bridge plug-in, effects for an AU Bridge FX plug-in
        if (fo && !(server_ && server_->isFav(all_[i].id))) continue;
        const std::string hay = lower(all_[i].name + " " + all_[i].maker); bool ok = true;
        for (auto& w : words) if (hay.find(w) == std::string::npos) { ok = false; break; }
        if (ok) view_.push_back(i);
    }
    const NSInteger mode = sort_.indexOfSelectedItem; Server* srv = server_; auto& A = all_;
    std::stable_sort(view_.begin(), view_.end(), [&](size_t a, size_t b) {
        if (mode == 2) { bool fa = srv && srv->isFav(A[a].id), fb = srv && srv->isFav(A[b].id); if (fa != fb) return fa; }
        if (mode == 1) { std::string ma = lower(A[a].maker), mb = lower(A[b].maker); if (ma != mb) return ma < mb; }
        return lower(A[a].name) < lower(A[b].name); });
    count_.stringValue = [NSString stringWithFormat:@"%lu of %lu instruments   -   double-click a row to load it on the selected MPC; click a star to make it a favourite", (unsigned long)view_.size(), (unsigned long)all_.size()];
    [table_ reloadData];
}
- (void)controlTextDidChange:(NSNotification*)n { [self refilter:nil]; }
- (NSInteger)numberOfRowsInTableView:(NSTableView*)tv { return tv == preTable_ ? (NSInteger)preNames_.size() : (NSInteger)view_.size(); }
- (NSView*)tableView:(NSTableView*)tv viewForTableColumn:(NSTableColumn*)col row:(NSInteger)row
{
    NSTextField* tf = [tv makeViewWithIdentifier:col.identifier owner:self];
    if (!tf) { tf = [NSTextField labelWithString:@""]; tf.identifier = col.identifier; tf.lineBreakMode = NSLineBreakByTruncatingTail; }
    if (tv == preTable_)
    {
        const std::string& pn = preNames_[(size_t)row]; const bool cur = (int)row == preCur_, own = pn.rfind("* ", 0) == 0;
        tf.stringValue = [NSString stringWithUTF8String:pn.c_str()] ?: @""; tf.textColor = cur ? (viewFx_ ? C(255, 200, 60) : kAccent) : (own ? C(255, 200, 60) : kText); tf.font = cur ? [NSFont boldSystemFontOfSize:13] : [NSFont systemFontOfSize:13];
        return tf;
    }
    const AuInfo& a = all_[view_[(size_t)row]]; const bool fav = server_ && server_->isFav(a.id), loaded = a.id == loadedId_;
    if ([col.identifier isEqualToString:@"fav"]) { tf.stringValue = fav ? @"\u2605" : @"\u2606"; tf.textColor = fav ? C(255, 200, 60) : kDim; tf.font = [NSFont systemFontOfSize:17]; tf.alignment = NSTextAlignmentCenter; }
    else if ([col.identifier isEqualToString:@"name"]) { tf.stringValue = [NSString stringWithUTF8String:a.name.c_str()] ?: @""; tf.textColor = loaded ? kAccent : kText; tf.font = [NSFont systemFontOfSize:14 weight:loaded ? NSFontWeightBold : NSFontWeightMedium]; }
    else { tf.stringValue = [NSString stringWithUTF8String:a.maker.c_str()] ?: @""; tf.textColor = kDim; tf.font = [NSFont systemFontOfSize:12]; }
    return tf;
}
- (void)tableClick:(id)sender
{
    NSInteger r = table_.clickedRow, c = table_.clickedColumn; if (r < 0 || c != 0 || !server_) return;
    const std::string id = all_[view_[(size_t)r]].id; server_->setFav(id, !server_->isFav(id));
    if (sort_.indexOfSelectedItem == 2 || favOnly_.state == NSControlStateValueOn) [self refilter:nil]; else [table_ reloadDataForRowIndexes:[NSIndexSet indexSetWithIndex:(NSUInteger)r] columnIndexes:[NSIndexSet indexSetWithIndex:0]];
}
- (void)loadPreset:(id)sender
{
    NSInteger r = preTable_.clickedRow, i = pick_.indexOfSelectedItem;
    if (!server_ || r < 0 || r >= (NSInteger)preNames_.size() || i < 0 || i >= (NSInteger)ids_.size()) return;
    server_->selectSessionPreset(ids_[(size_t)i], (int)r); preTick_ = -3;      // refresh the list a little later
}
- (void)selectStrip:(NSClickGestureRecognizer*)g
{
    const NSInteger k = g.view.identifier.integerValue; if (k < 0 || k >= pick_.numberOfItems) return;
    [pick_ selectItemAtIndex:k]; stripSig_.clear(); preTick_ = 0; [self tick:nil];
}
- (void)muteToggled:(NSButton*)b
{
    if (!server_) return; server_->setMuted((uint32_t)b.tag, b.state == NSControlStateValueOn); stripSig_.clear();
}
- (void)stripRenamed:(NSTextField*)f
{
    NSString* key = f.identifier; if (!key.length) return;
    NSString* v = [f.stringValue stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    NSUserDefaults* ud = [NSUserDefaults standardUserDefaults]; if (v.length) [ud setObject:v forKey:key]; else [ud removeObjectForKey:key];
    stripSig_.clear();
}
- (void)rebuildStrips:(const std::vector<SlotInfo>&)snap selected:(NSInteger)sel
{
    NSView* doc = stripScroll_.documentView; for (NSView* sv in [doc.subviews copy]) [sv removeFromSuperview]; [stripStats_ removeAllObjects];
    const CGFloat sw = 214, gap = 8; CGFloat x = 0; NSUserDefaults* ud = [NSUserDefaults standardUserDefaults];
    for (size_t i = 0; i < snap.size(); ++i)
    {
        const SlotInfo& x0 = snap[i]; NSColor* col = x0.fx ? C(255, 200, 60) : kAccent; const BOOL on = (NSInteger)i == sel;
        NSView* st = [[NSView alloc] initWithFrame:NSMakeRect(x, 0, sw, 66)]; st.wantsLayer = YES; st.layer.backgroundColor = C(30, 34, 44).CGColor; st.layer.cornerRadius = 8;
        st.layer.borderWidth = on ? 2 : 1; st.layer.borderColor = (on ? col : C(52, 58, 72)).CGColor; st.identifier = [NSString stringWithFormat:@"%lu", (unsigned long)i];
        NSClickGestureRecognizer* g = [[NSClickGestureRecognizer alloc] initWithTarget:self action:@selector(selectStrip:)]; [st addGestureRecognizer:g];
        NSTextField* badge = [self label:x0.fx ? @"FX" : @"INSTR" frame:NSMakeRect(10, 44, 46, 16) size:10 color:col bold:YES]; [st addSubview:badge];
        NSString* key = [NSString stringWithFormat:@"StripName.%s", x0.token.empty() ? x0.peer.c_str() : x0.token.c_str()];
        NSString* nm = [ud stringForKey:key];
        NSTextField* name = [NSTextField textFieldWithString:nm.length ? nm : [NSString stringWithUTF8String:x0.peer.c_str()]]; name.frame = NSMakeRect(52, 42, 152, 20); name.font = [NSFont boldSystemFontOfSize:13]; name.textColor = kText;
        name.bordered = NO; name.drawsBackground = NO; name.focusRingType = NSFocusRingTypeNone; name.editable = YES; name.placeholderString = @"name this track"; name.identifier = key; name.target = self; name.action = @selector(stripRenamed:);
        name.toolTip = @"Click to name this strip (for example the MPC track it belongs to)"; [st addSubview:name];
        NSTextField* au = [self label:[NSString stringWithUTF8String:x0.au.empty() ? (x0.fx ? "no effect loaded" : "no instrument loaded") : x0.au.c_str()] ?: @"?" frame:NSMakeRect(10, 24, sw - 20, 16) size:12 color:kDim bold:NO]; au.lineBreakMode = NSLineBreakByTruncatingTail; [st addSubview:au];
        NSTextField* stat = [self label:@"" frame:NSMakeRect(10, 6, 130, 14) size:11 color:kDim bold:NO]; [st addSubview:stat]; [stripStats_ addObject:stat];
        NSButton* mb = [NSButton buttonWithTitle:x0.fx ? @"BYPASS" : @"MUTE" target:self action:@selector(muteToggled:)]; mb.frame = NSMakeRect(sw - 76, 4, 68, 20); mb.tag = (NSInteger)x0.session; mb.controlSize = NSControlSizeSmall; mb.font = [NSFont systemFontOfSize:10];
        [mb setButtonType:NSButtonTypePushOnPushOff]; mb.state = x0.muted ? NSControlStateValueOn : NSControlStateValueOff; [st addSubview:mb];
        [doc addSubview:st]; x += sw + gap;
    }
    [doc setFrameSize:NSMakeSize(fmax(x, 10), 66)];
}
- (void)loadSelected:(id)sender
{
    NSInteger r = table_.selectedRow, i = pick_.indexOfSelectedItem;
    if (!server_ || r < 0 || r >= (NSInteger)view_.size()) { [self appendLog:@"Select an instrument in the list first."]; return; }
    if (i < 0 || i >= (NSInteger)ids_.size()) { [self appendLog:@"No MPC connected: add the AU Bridge plugin on an MPC track."]; return; }
    const AuInfo& a = all_[view_[(size_t)r]]; server_->loadOnSession(ids_[(size_t)i], a.id); [self appendLog:[NSString stringWithFormat:@"Loading %s on the MPC...", a.name.c_str()]];
}
- (void)tick:(NSTimer*)t
{
    if (!server_) return;
    auto snap = server_->snapshot(); NSMutableString* s = [NSMutableString string]; NSInteger sel = pick_.indexOfSelectedItem; [pick_ removeAllItems]; ids_.clear(); fxs_.clear();
    if (snap.empty()) [s appendString:@"No MPC connected."];
    bool wired = false; std::string newLoaded;
    for (auto& x : snap)
    {
        [s appendFormat:@"%-15s  %-26s  %llu chunks   gaps %llu   late %llu   render %4.0f us (max %5.0f)   load %3.0f %%\n", x.peer.c_str(), x.au.empty() ? "(no instrument)" : x.au.c_str(),
            (unsigned long long)x.chunks, (unsigned long long)x.gaps, (unsigned long long)x.late, x.avgRenderUs, x.maxRenderUs, x.load * 100.0];
        if (x.peer.rfind("169.254.", 0) == 0 || x.peer.rfind("10.77.", 0) == 0 || x.peer.rfind("192.168.155.", 0) == 0) wired = true;
        [pick_ addItemWithTitle:[NSString stringWithFormat:@"%s%s  (%s)", x.fx ? "FX  " : "", x.peer.c_str(), x.au.empty() ? (x.fx ? "no effect" : "no instrument") : x.au.c_str()]]; ids_.push_back(x.session); fxs_.push_back(x.fx);
        if (newLoaded.empty()) newLoaded = x.auId;
    }
    if (sel >= 0 && sel < pick_.numberOfItems) [pick_ selectItemAtIndex:sel];
    {
        const NSInteger cs = pick_.indexOfSelectedItem; std::string sig = std::to_string(cs);
        for (auto& x : snap) sig += "|" + std::to_string(x.session) + (x.fx ? "f" : "i") + x.au + (x.muted ? "m" : "-") + x.token;
        NSUserDefaults* ud0 = [NSUserDefaults standardUserDefaults]; for (auto& x : snap) { NSString* v = [ud0 stringForKey:[NSString stringWithFormat:@"StripName.%s", x.token.empty() ? x.peer.c_str() : x.token.c_str()]]; if (v) sig += std::string("#") + v.UTF8String; }
        const bool changed = sig != stripSig_; if (changed) { stripSig_ = sig; [self rebuildStrips:snap selected:cs]; preTick_ = 0; }
        for (size_t k = 0; k < snap.size() && k < stripStats_.count; ++k) stripStats_[k].stringValue = [NSString stringWithFormat:@"load %.0f %%   gaps %llu", snap[k].load * 100.0, (unsigned long long)snap[k].gaps];
        if (preTick_ % 8 == 0 || preTick_ == -1)
        {
            if (cs >= 0 && cs < (NSInteger)ids_.size()) { auto pv = server_->sessionPresets(ids_[(size_t)cs]); if (pv.names != preNames_ || pv.current != preCur_) { preNames_ = pv.names; preCur_ = pv.current; [preTable_ reloadData]; if (preCur_ >= 0) [preTable_ scrollRowToVisible:preCur_]; } }
            else if (!preNames_.empty()) { preNames_.clear(); preCur_ = -1; [preTable_ reloadData]; }
        }
        preTick_ = preTick_ < 0 ? preTick_ + 1 : (preTick_ + 1) % 8;
    }
    if (![sessionLbl_.stringValue isEqualToString:s]) sessionLbl_.stringValue = s;
    chip_.stringValue = snap.empty() ? @"WAITING FOR AN MPC" : (wired ? @"USB LINK  -  LOW LATENCY" : @"WI-FI  -  PLUG THE USB-C CABLE");
    chip_.textColor = snap.empty() ? kDim : (wired ? kAccent : C(255, 106, 19));
    if (newLoaded != loadedId_) { loadedId_ = newLoaded; [table_ reloadData]; }
    { NSInteger si = pick_.indexOfSelectedItem; const bool nf = (si >= 0 && si < (NSInteger)fxs_.size()) ? fxs_[(size_t)si] : false; if (nf != viewFx_) { viewFx_ = nf; [self refilter:nil]; } }
}
- (void)optionsChanged:(id)sender
{
    NSUserDefaults* ud = [NSUserDefaults standardUserDefaults];
    const BOOL on = auto_.state == NSControlStateValueOn; [ud setBool:on forKey:@"AutoOpenWindow"];
    NSInteger ix = zoom_.indexOfSelectedItem; if (ix >= 0 && ix < (NSInteger)zoomVals_.count) [ud setDouble:[zoomVals_[(NSUInteger)ix] doubleValue] forKey:@"WindowZoom"];
    if (server_) server_->autoOpenWindow = on;
}
- (NSTextField*)ccField:(NSView*)acc x:(CGFloat)x y:(CGFloat)y value:(int)val
{
    NSTextField* f = [[NSTextField alloc] initWithFrame:NSMakeRect(x, y, 50, 22)]; f.stringValue = [NSString stringWithFormat:@"%d", val]; [acc addSubview:f]; return f;
}
- (void)ccTest:(NSButton*)b
{
    if (!server_) return;
    [self ccApply:nil];
    NSTextField* f = b.tag == 1 ? ccNext_ : ccPrev_;
    const int cc = MAX(0, MIN(127, f.intValue)), ch = MAX(1, MIN(16, ccCh_.intValue)) - 1; const uint32_t ses = ccSes_; Server* srv = server_;
    srv->sendCc(ses, cc, 127, ch);
    if (ccPulse_.state == NSControlStateValueOn) dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 30 * NSEC_PER_MSEC), dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ srv->sendCc(ses, cc, 0, ch); });
}
- (void)ccApply:(id)sender
{
    if (!server_ || !ccPanel_ || ccAuId_.length == 0) return;
    bridge::Server::PresetCc c; c.next = MAX(0, MIN(127, ccNext_.intValue)); c.prev = MAX(0, MIN(127, ccPrev_.intValue));
    c.ch = MAX(1, MIN(16, ccCh_.intValue)) - 1; c.pulse = ccPulse_.state == NSControlStateValueOn ? 1 : 0;
    server_->setPresetCc(std::string(ccAuId_.UTF8String), ccOn_.state == NSControlStateValueOn, c);
}
- (void)ccClose:(id)sender { [self ccApply:nil]; [ccPanel_ orderOut:nil]; }
- (void)presetCc:(id)sender
{
    NSInteger i = pick_.indexOfSelectedItem;
    if (!server_ || i < 0 || i >= (NSInteger)ids_.size()) return;
    ccSes_ = ids_[(size_t)i]; std::string auId, auName;
    for (auto& x : server_->snapshot()) if (x.session == ccSes_) { auId = x.auId; auName = x.au; }
    if (auId.empty()) { NSAlert* a = [[NSAlert alloc] init]; a.messageText = @"Load an instrument on this MPC first."; [a runModal]; return; }
    bridge::Server::PresetCc c; const bool on = server_->getPresetCc(auId, c);
    ccAuId_ = [NSString stringWithUTF8String:auId.c_str()];
    if (ccPanel_) [ccPanel_ orderOut:nil];
    // a floating panel, not a modal dialog: the instrument's own window stays usable while this one is open (MIDI Learn needs both)
    ccPanel_ = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 460, 262) styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskUtilityWindow) backing:NSBackingStoreBuffered defer:NO];
    ccPanel_.title = [NSString stringWithFormat:@"Presets by MIDI CC: %s", auName.c_str()]; ccPanel_.floatingPanel = YES; ccPanel_.hidesOnDeactivate = NO; ccPanel_.releasedWhenClosed = NO;
    NSView* acc = ccPanel_.contentView;
    const CGFloat X = 16;
    ccOn_ = [NSButton checkboxWithTitle:@"Change presets with MIDI CC (MPC wheel and Q-Link 13 = next / previous)" target:self action:@selector(ccApply:)]; ccOn_.frame = NSMakeRect(X, 232, 430, 22); ccOn_.state = on ? NSControlStateValueOn : NSControlStateValueOff; [acc addSubview:ccOn_];
    NSTextField* l1 = [self label:@"Next preset: CC" frame:NSMakeRect(X, 198, 120, 18) size:12 color:[NSColor labelColor] bold:NO]; [acc addSubview:l1];
    ccNext_ = [self ccField:acc x:X + 124 y:196 value:c.next];
    NSButton* t1 = [NSButton buttonWithTitle:@"Send test" target:self action:@selector(ccTest:)]; t1.tag = 1; t1.frame = NSMakeRect(X + 184, 193, 100, 26); [acc addSubview:t1];
    NSTextField* l2 = [self label:@"Previous preset: CC" frame:NSMakeRect(X, 164, 124, 18) size:12 color:[NSColor labelColor] bold:NO]; [acc addSubview:l2];
    ccPrev_ = [self ccField:acc x:X + 124 y:162 value:c.prev];
    NSButton* t2 = [NSButton buttonWithTitle:@"Send test" target:self action:@selector(ccTest:)]; t2.tag = 2; t2.frame = NSMakeRect(X + 184, 159, 100, 26); [acc addSubview:t2];
    NSTextField* l3 = [self label:@"MIDI channel (1-16)" frame:NSMakeRect(X, 130, 124, 18) size:12 color:[NSColor labelColor] bold:NO]; [acc addSubview:l3];
    ccCh_ = [self ccField:acc x:X + 124 y:128 value:c.ch + 1];
    ccPulse_ = [NSButton checkboxWithTitle:@"Send 0 after 127 (for a button that needs a release)" target:self action:@selector(ccApply:)]; ccPulse_.frame = NSMakeRect(X, 100, 430, 22); ccPulse_.state = c.pulse ? NSControlStateValueOn : NSControlStateValueOff; [acc addSubview:ccPulse_];
    for (NSTextField* f in @[ccNext_, ccPrev_, ccCh_]) { f.target = self; f.action = @selector(ccApply:); }
    NSTextField* hint = [NSTextField wrappingLabelWithString:@"To teach the instrument: in its own window turn on MIDI Learn, click its Next (or Previous) preset arrow, then press Send test here. You can keep this panel open and keep using the instrument window. Changes are saved at once. Not every instrument supports this."]; hint.frame = NSMakeRect(X, 40, 430, 54); hint.font = [NSFont systemFontOfSize:11]; [acc addSubview:hint];
    NSButton* done = [NSButton buttonWithTitle:@"Close" target:self action:@selector(ccClose:)]; done.frame = NSMakeRect(460 - X - 90, 8, 90, 28); done.keyEquivalent = @"\r"; [acc addSubview:done];
    [ccPanel_ center]; [ccPanel_ makeKeyAndOrderFront:nil];
}
- (void)savePreset:(id)sender
{
    NSInteger i = pick_.indexOfSelectedItem;
    if (!server_ || i < 0 || i >= (NSInteger)ids_.size()) { [self appendLog:@"No MPC connected."]; return; }
    NSAlert* al = [[NSAlert alloc] init]; al.messageText = @"Save the current sound as a preset"; al.informativeText = @"It is kept on this Mac and appears in the PRESETS list of the instrument, here and on the MPC, marked with \"* \".";
    NSTextField* tf = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 300, 24)]; tf.placeholderString = @"Preset name"; al.accessoryView = tf;
    [al addButtonWithTitle:@"Save"]; [al addButtonWithTitle:@"Cancel"]; al.window.initialFirstResponder = tf;
    if ([al runModal] != NSAlertFirstButtonReturn) return;
    NSString* name = [tf.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet]; if (name.length == 0) return;
    const bool ok = server_->saveUserPreset(ids_[(size_t)i], [name UTF8String]); [self appendLog:[NSString stringWithFormat:@"Preset \"%@\" %@", name, ok ? @"saved" : @"NOT saved (is an instrument loaded?)"]];
}
- (void)openPresets:(id)sender
{
    NSString* dir = [NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES).firstObject stringByAppendingPathComponent:@"AU Bridge/Presets"];
    [[NSFileManager defaultManager] createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil]; [[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:dir]];
}
- (void)showUI:(id)sender { NSInteger i = pick_.indexOfSelectedItem; if (server_ && i >= 0 && i < (NSInteger)ids_.size()) server_->showUI(ids_[(size_t)i]); }
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)a { return NO; }
- (BOOL)applicationShouldHandleReopen:(NSApplication*)a hasVisibleWindows:(BOOL)f { [win_ makeKeyAndOrderFront:nil]; return YES; }
- (void)applicationWillTerminate:(NSNotification*)n
{
    if (!server_) return;
    Server* srv = server_; server_ = nullptr; __block bool done = false;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ srv->stop(); done = true; });
    NSDate* limit = [NSDate dateWithTimeIntervalSinceNow:10];
    while (!done && [limit timeIntervalSinceNow] > 0) [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
    if (done) delete srv;
}
@end

int main(int argc, const char** argv)
{
    @autoreleasepool {
        NSApplication* app = [NSApplication sharedApplication]; app.activationPolicy = NSApplicationActivationPolicyRegular;
        AppDelegate* d = [[AppDelegate alloc] init]; app.delegate = d; [app run];
    }
    return 0;
}
