// AU Bridge, Mac side: hosts Audio Unit instruments (AUAudioUnit) behind bridge::IBackend. macOS 10.15 or later.
// NOT compiled on the Linux machine where this was written: first build on the Mac is the first test of this file.
#import <Cocoa/Cocoa.h>
#import <AVFoundation/AVFoundation.h>
#import <AudioToolbox/AudioToolbox.h>
#import <CoreAudioKit/CoreAudioKit.h>
#include "au_backend.h"
#include "builtin_synth.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>

namespace bridge {

static void onMain(void (^blk)(void)) { if ([NSThread isMainThread]) blk(); else dispatch_sync(dispatch_get_main_queue(), blk); }
static std::string str(NSString* s) { return s ? std::string([s UTF8String]) : std::string(); }

static std::string unitText(AUParameter* p)
{
    if (p.unitName.length) return str(p.unitName);
    switch (p.unit)
    {
        case kAudioUnitParameterUnit_Hertz: return "Hz";
        case kAudioUnitParameterUnit_Decibels: return "dB";
        case kAudioUnitParameterUnit_Percent: return "%";
        case kAudioUnitParameterUnit_Milliseconds: return "ms";
        case kAudioUnitParameterUnit_Seconds: return "s";
        case kAudioUnitParameterUnit_Cents: return "ct";
        case kAudioUnitParameterUnit_RelativeSemiTones: return "st";
        case kAudioUnitParameterUnit_Degrees: return "deg";
        case kAudioUnitParameterUnit_BPM: return "bpm";
        default: return "";
    }
}

class AuBackend : public IBackend
{
public:
    explicit AuBackend(AudioComponentDescription d, std::string name) : desc_(d), name_(name)
    {
        midiAbsolute_ = [[NSUserDefaults standardUserDefaults] boolForKey:@"MidiAbsolute"] || getenv("AUB_MIDI_ABSOLUTE") != nullptr;
    }
    ~AuBackend() override
    {
        closeUI();
        AUAudioUnit* au = au_;
        au_ = nil; renderBlock_ = nil; midiBlock_ = nil;
        if (au)
        {
            // The last reference must not be dropped on the main thread: some AUs (JUCE based, e.g. AudioGridder) wait for the main thread in their destructor.
            const void* raw = CFBridgingRetain(au); au = nil;
            dispatch_async(dispatch_get_main_queue(), ^{
                AUAudioUnit* a = (__bridge AUAudioUnit*)raw;
                a.musicalContextBlock = nil; a.transportStateBlock = nil; if (a.renderResourcesAllocated) [a deallocateRenderResources];
                // Some units crash in their own AudioComponentInstanceDispose (seen with Filter MINI, Delay TAPE-201): by default the unit is kept alive
                // (a few MB each, until the app quits). defaults write io.github.aubridge KeepAudioUnits -bool NO to really destroy them.
                NSUserDefaults* ud = [NSUserDefaults standardUserDefaults];
                if ([ud objectForKey:@"KeepAudioUnits"] && ![ud boolForKey:@"KeepAudioUnits"])
                    CFRelease(raw);   // last reference dropped on the main thread: Qt/JUCE editors (Kontakt) must be destroyed there
            });   // never wait for the main thread here (app quit)
        }
        free(abl_);
    }

    bool instantiate(std::string& err)
    {
        __block AUAudioUnit* got = nil; __block NSError* e = nil;
        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        // Called from the main thread: Qt based units (Kontakt) create their application object during instantiation and crash elsewhere.
        // This thread only waits; the main thread is not blocked, so the unit may still use it.
        AudioComponentDescription dd = desc_;
        dispatch_async(dispatch_get_main_queue(), ^{
            [AUAudioUnit instantiateWithComponentDescription:dd options:kAudioComponentInstantiation_LoadInProcess
                                           completionHandler:^(AUAudioUnit* a, NSError* er) { got = a; e = er; dispatch_semaphore_signal(sem); }];
        });
        if (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 90LL * NSEC_PER_SEC))) { err = "the audio unit did not start within 90 s"; return false; }
        if (!got)      // some units (for example Eventide) refuse to load inside this process: try the out-of-process instantiation
        {
            dispatch_async(dispatch_get_main_queue(), ^{
                [AUAudioUnit instantiateWithComponentDescription:dd options:0
                                               completionHandler:^(AUAudioUnit* a, NSError* er) { got = a; if (!a) e = er; dispatch_semaphore_signal(sem); }];
            });
            if (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 90LL * NSEC_PER_SEC))) { err = "the audio unit did not start within 90 s"; return false; }
        }
        if (!got) { err = e ? str(e.localizedDescription) : "the audio unit could not be created"; return false; }
        au_ = got;
        NSString* n = au_.audioUnitName ? au_.audioUnitName : au_.componentName;
        if (n.length) name_ = str(n);
        return true;
    }

    std::string name() override { return name_; }

    bool prepare(double sr, std::string& err) override
    {
        if (!au_) { if (!instantiate(err)) return false; }
        sr_ = sr;
        __block bool ok = true; __block std::string msg;
        onMain(^{
            NSError* e = nil;
            AVAudioFormat* fmt = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:sr channels:2];
            if (au_.outputBusses.count < 1) { ok = false; msg = "the audio unit has no audio output"; return; }
            if (![au_.outputBusses[0] setFormat:fmt error:&e]) { ok = false; msg = "output format refused: " + str(e.localizedDescription); return; }
            fx_ = desc_.componentType == kAudioUnitType_Effect || desc_.componentType == kAudioUnitType_MusicEffect;
            if (au_.inputBusses.count > 0)      // effects: stereo input in the same format
            {
                if (![au_.inputBusses[0] setFormat:fmt error:&e]) { ok = false; msg = "input format refused: " + str(e.localizedDescription); return; }
                for (AUAudioUnitBus* ib in au_.inputBusses) if (!ib.enabled) ib.enabled = YES;     // the unit then pulls its input
            }
            au_.maximumFramesToRender = 512;
            au_.musicalContextBlock = ^BOOL(double* tempo, double* tsNum, NSInteger* tsDen, double* beat, NSInteger* offToNextBeat, double* downbeat) {
                const double t = tempo_.load(); const double pos = (double)samplePos_.load() / sr_ * t / 60.0;
                if (tempo) *tempo = t; if (tsNum) *tsNum = 4; if (tsDen) *tsDen = 4; if (beat) *beat = pos; if (offToNextBeat) *offToNextBeat = 0; if (downbeat) *downbeat = std::floor(pos / 4.0) * 4.0;
                return YES; };
            au_.transportStateBlock = ^BOOL(AUHostTransportStateFlags* flags, double* samplePos, double* cs, double* ce) {
                if (flags) *flags = AUHostTransportStateMoving; if (samplePos) *samplePos = (double)samplePos_.load(); if (cs) *cs = 0; if (ce) *ce = 0; return YES; };
            if (![au_ allocateRenderResourcesAndReturnError:&e]) { ok = false; msg = "cannot start rendering: " + str(e.localizedDescription); return; }
            renderBlock_ = au_.renderBlock; midiBlock_ = au_.scheduleMIDIEventBlock;
            if (fx_)
            {
                // the unit pulls its input here: the audio that the MPC plug-in sent with this chunk
                pull_ = ^AUAudioUnitStatus(AudioUnitRenderActionFlags*, const AudioTimeStamp*, AUAudioFrameCount n, NSInteger, AudioBufferList* io) {
                    for (UInt32 b = 0; b < io->mNumberBuffers; ++b)
                    {
                        const float* src = (b == 0 || !fxR_) ? fxL_ : fxR_;
                        if (!src) { if (io->mBuffers[b].mData) std::memset(io->mBuffers[b].mData, 0, size_t(n) * 4); continue; }
                        if (io->mBuffers[b].mData) std::memcpy(io->mBuffers[b].mData, src, size_t(n) * 4); else io->mBuffers[b].mData = (void*)src;
                        io->mBuffers[b].mDataByteSize = n * 4;
                    }
                    return noErr; };
            }
        });
        if (!ok) { err = msg; return false; }
        abl_ = (AudioBufferList*)calloc(1, sizeof(AudioBufferList) + sizeof(AudioBuffer));
        collectParams();
        return renderBlock_ != nil;
    }

    void midi(uint8_t b0, uint8_t b1, uint8_t b2, int offset) override
    {
        if (!midiBlock_) return;
        const uint8_t bytes[3] = {b0, b1, b2}; const uint8_t st = b0 & 0xF0; const NSInteger len = (st == 0xC0 || st == 0xD0) ? 2 : 3;
        AUEventSampleTime when = midiAbsolute_ ? (AUEventSampleTime)(nextSampleTime_ + offset) : AUEventSampleTimeImmediate;
        midiBlock_(when, 0, len, bytes);
    }

    void render(float* L, float* R, int frames, uint64_t sampleTime, double tempo) override
    {
        tempo_.store(tempo); samplePos_.store(sampleTime); nextSampleTime_ = sampleTime;
        if (!renderBlock_ || !abl_) { std::memset(L, 0, size_t(frames) * 4); std::memset(R, 0, size_t(frames) * 4); return; }
        abl_->mNumberBuffers = 2;
        float* out[2] = {L, R};
        for (int c = 0; c < 2; ++c) { abl_->mBuffers[c].mNumberChannels = 1; abl_->mBuffers[c].mDataByteSize = (UInt32)frames * 4; abl_->mBuffers[c].mData = out[c]; }
        AudioUnitRenderActionFlags flags = 0; AudioTimeStamp ts; std::memset(&ts, 0, sizeof ts);
        ts.mSampleTime = (Float64)sampleTime; ts.mFlags = kAudioTimeStampSampleTimeValid;
        OSStatus st = renderBlock_(&flags, &ts, (AUAudioFrameCount)frames, 0, abl_, nil);
        if (st != noErr) { std::memset(L, 0, size_t(frames) * 4); std::memset(R, 0, size_t(frames) * 4); return; }
        for (int c = 0; c < 2; ++c) if (abl_->mBuffers[c].mData && abl_->mBuffers[c].mData != out[c]) std::memcpy(out[c], abl_->mBuffers[c].mData, size_t(frames) * 4);
    }

    void renderFx(const float* inL, const float* inR, float* L, float* R, int frames, uint64_t sampleTime, double tempo) override
    {
        if (!fx_) { render(L, R, frames, sampleTime, tempo); return; }
        tempo_.store(tempo); samplePos_.store(sampleTime); nextSampleTime_ = sampleTime;
        if (!renderBlock_ || !abl_) { std::memcpy(L, inL, size_t(frames) * 4); std::memcpy(R, inR, size_t(frames) * 4); return; }   // not ready: pass the input through
        fxL_ = inL; fxR_ = inR;
        abl_->mNumberBuffers = 2;
        float* out[2] = {L, R};
        for (int c = 0; c < 2; ++c) { abl_->mBuffers[c].mNumberChannels = 1; abl_->mBuffers[c].mDataByteSize = (UInt32)frames * 4; abl_->mBuffers[c].mData = out[c]; }
        AudioUnitRenderActionFlags flags = 0; AudioTimeStamp ts; std::memset(&ts, 0, sizeof ts);
        ts.mSampleTime = (Float64)sampleTime; ts.mFlags = kAudioTimeStampSampleTimeValid;
        OSStatus st = renderBlock_(&flags, &ts, (AUAudioFrameCount)frames, 0, abl_, pull_);
        if (st != noErr) { std::memcpy(L, inL, size_t(frames) * 4); std::memcpy(R, inR, size_t(frames) * 4); return; }
        for (int c = 0; c < 2; ++c) if (abl_->mBuffers[c].mData && abl_->mBuffers[c].mData != out[c]) std::memcpy(out[c], abl_->mBuffers[c].mData, size_t(frames) * 4);
    }

    std::vector<ParamMeta> params() override { collectParams(); return meta_; }
    void setParam(int slot, float v) override { if (slot >= 0 && slot < (int)aups_.size()) [aups_[(size_t)slot] setValue:v originator:nil]; }
    float getParam(int slot) override { return (slot >= 0 && slot < (int)aups_.size()) ? aups_[(size_t)slot].value : 0.f; }

    std::vector<std::string> presets() override
    {
        std::vector<std::string> v; NSArray<AUAudioUnitPreset*>* fp = au_.factoryPresets;
        for (AUAudioUnitPreset* p in fp) v.push_back(str(p.name));
        return v;
    }
    int currentPreset() override
    {
        AUAudioUnitPreset* cur = au_.currentPreset; if (!cur) return -1;
        NSArray<AUAudioUnitPreset*>* fp = au_.factoryPresets; NSInteger i = 0;
        for (AUAudioUnitPreset* p in fp) { if (p.number == cur.number) return (int)i; ++i; }
        return -1;
    }
    bool selectPreset(int i) override
    {
        NSArray<AUAudioUnitPreset*>* fp = au_.factoryPresets; if (i < 0 || i >= (int)fp.count) return false;
        AUAudioUnitPreset* p = fp[(NSUInteger)i]; onMain(^{ au_.currentPreset = p; }); return true;
    }

    bool saveState(const std::string& path) override
    {
        __block bool ok = false;
        onMain(^{
            @try {
                NSDictionary* st = au_.fullState; if (!st) return;
                NSError* e = nil;
                NSData* d = [NSPropertyListSerialization dataWithPropertyList:st format:NSPropertyListBinaryFormat_v1_0 options:0 error:&e];
                if (!d) d = [NSKeyedArchiver archivedDataWithRootObject:st requiringSecureCoding:NO error:&e];
                if (d) ok = [d writeToFile:[NSString stringWithUTF8String:path.c_str()] atomically:YES];
            } @catch (NSException*) {}
        });
        return ok;
    }
    bool loadState(const std::string& path) override
    {
        __block bool ok = false;
        onMain(^{
            @try {
                NSData* d = [NSData dataWithContentsOfFile:[NSString stringWithUTF8String:path.c_str()]]; if (!d) return;
                NSError* e = nil;
                id obj = [NSPropertyListSerialization propertyListWithData:d options:NSPropertyListImmutable format:nil error:&e];
                if ([obj isKindOfClass:[NSDictionary class]] && ((NSDictionary*)obj)[@"$archiver"]) obj = [NSKeyedUnarchiver unarchivedObjectOfClasses:[NSSet setWithObjects:[NSDictionary class], [NSArray class], [NSData class], [NSString class], [NSNumber class], [NSDate class], nil] fromData:d error:&e];
                if ([obj isKindOfClass:[NSDictionary class]]) { au_.fullState = (NSDictionary*)obj; ok = true; }
            } @catch (NSException*) {}
        });
        return ok;
    }

    void showUI() override
    {
        AUAudioUnit* au = au_; if (!au) return;
        dispatch_async(dispatch_get_main_queue(), ^{
            if (window_) { [window_ makeKeyAndOrderFront:nil]; [NSApp activateIgnoringOtherApps:YES]; return; }
            [au requestViewControllerWithCompletionHandler:^(NSViewController* vc) {
                dispatch_async(dispatch_get_main_queue(), ^{
                    if (!vc) { NSAlert* a = [[NSAlert alloc] init]; a.messageText = @"This audio unit has no window of its own."; [a runModal]; return; }
                    // Some JUCE audio units crash when their view controller is destroyed (shutdownJuce_GUI): keep it alive for the life of the app.
                    if (![[NSUserDefaults standardUserDefaults] objectForKey:@"KeepViewControllers"] || [[NSUserDefaults standardUserDefaults] boolForKey:@"KeepViewControllers"]) { static NSMutableArray* keep = [NSMutableArray array]; [keep addObject:vc]; }      // on by default (defaults write ... KeepViewControllers -bool NO to turn off)
                    // window size: user default WindowZoom (0 = fit the screen, else a factor such as 0.75); best effort, some audio units lay their view out again themselves
                    {
                        NSView* view = vc.view; NSSize sz = view.frame.size; if (sz.width < 50 || sz.height < 50) sz = vc.preferredContentSize;
                        NSScreen* scr = [NSScreen mainScreen]; NSRect vf = scr ? scr.visibleFrame : NSMakeRect(0, 0, 1440, 900);
                        if (sz.width >= 50 && sz.height >= 50)
                        {
                            const double zpref = [[NSUserDefaults standardUserDefaults] doubleForKey:@"WindowZoom"];
                            double fit = fmin(1.0, fmin(vf.size.width * 0.95 / sz.width, (vf.size.height - 60) * 0.95 / sz.height));
                            double z = zpref > 0 ? zpref : fit; if (z < 0.25) z = 0.25;
                            if (fabs(z - 1.0) > 0.01) { [view setFrameSize:NSMakeSize(sz.width * z, sz.height * z)]; [view setBoundsSize:sz]; }
                        }
                    }
                    NSWindow* w = [NSWindow windowWithContentViewController:vc];
                    w.title = [NSString stringWithUTF8String:name_.c_str()] ?: [[NSString alloc] initWithData:[NSData dataWithBytes:name_.data() length:name_.size()] encoding:NSISOLatin1StringEncoding] ?: @"Audio Unit"; w.releasedWhenClosed = NO;
                    window_ = w; [w makeKeyAndOrderFront:nil]; [NSApp activateIgnoringOtherApps:YES];
                });
            }];
        });
    }
    void closeUI() override { NSWindow* w = window_; window_ = nil; if (w) dispatch_async(dispatch_get_main_queue(), ^{ [w close]; }); }

private:
    void collectParams()
    {
        aups_.clear(); meta_.clear();
        AUParameterTree* tree = au_.parameterTree; if (!tree) return;
        for (AUParameter* p in tree.allParameters)
        {
            if ((int)aups_.size() >= kMaxSlots) break;
            if (!p.displayName.length) continue;
            if (p.flags & kAudioUnitParameterFlag_MeterReadOnly) continue;
            ParamMeta m; m.name = str(p.displayName); m.minV = p.minValue; m.maxV = p.maxValue; m.value = p.value; m.unit = unitText(p);
            m.logScale = (p.flags & kAudioUnitParameterFlag_DisplayLogarithmic) != 0 && p.minValue > 0;
            NSArray<NSString*>* vs = p.valueStrings;
            if (vs.count > 1 && p.maxValue - p.minValue + 1 == (float)vs.count)
            {
                m.numChoices = (int)vs.count; std::string j;
                for (NSUInteger k = 0; k < vs.count && k < 128; ++k) { std::string s = str(vs[k]); for (char& c : s) if (c == '|') c = '/'; if (k) j += "|"; j += s; }
                m.choices = j;
            }
            aups_.push_back(p); meta_.push_back(m);
        }
    }
    AudioComponentDescription desc_; std::string name_; double sr_ = 44100;
    AUAudioUnit* au_ = nil; AURenderBlock renderBlock_ = nil; AUScheduleMIDIEventBlock midiBlock_ = nil;
    AudioBufferList* abl_ = nullptr;
    bool fx_ = false; const float* fxL_ = nullptr; const float* fxR_ = nullptr; AURenderPullInputBlock pull_ = nil;
    std::vector<AUParameter*> aups_; std::vector<ParamMeta> meta_;
    std::atomic<double> tempo_{120.0}; std::atomic<uint64_t> samplePos_{0}; uint64_t nextSampleTime_ = 0; bool midiAbsolute_ = false;
    NSWindow* window_ = nil;
};

class AuHost : public IHost
{
public:
    std::vector<AuInfo> listAUs() override
    {
        std::vector<AuInfo> v;
        AudioComponentDescription d = {kAudioUnitType_MusicDevice, 0, 0, 0, 0};
        NSArray<AVAudioUnitComponent*>* comps = [[AVAudioUnitComponentManager sharedAudioUnitComponentManager] componentsMatchingDescription:d];
        for (AVAudioUnitComponent* c in comps)
        {
            AudioComponentDescription cd = c.audioComponentDescription; char id[64];
            std::snprintf(id, sizeof id, "%08x-%08x-%08x", (unsigned)cd.componentType, (unsigned)cd.componentSubType, (unsigned)cd.componentManufacturer);
            v.push_back({id, str(c.name), str(c.manufacturerName)});
        }
        for (OSType kind : {(OSType)kAudioUnitType_Effect, (OSType)kAudioUnitType_MusicEffect})      // effects, for the AU Bridge FX plug-in
        {
            AudioComponentDescription ed = {kind, 0, 0, 0, 0};
            for (AVAudioUnitComponent* c in [[AVAudioUnitComponentManager sharedAudioUnitComponentManager] componentsMatchingDescription:ed])
            {
                AudioComponentDescription cd = c.audioComponentDescription; char id[64];
                std::snprintf(id, sizeof id, "%08x-%08x-%08x", (unsigned)cd.componentType, (unsigned)cd.componentSubType, (unsigned)cd.componentManufacturer);
                AuInfo ai{id, str(c.name), str(c.manufacturerName)}; ai.fx = true; v.push_back(ai);
            }
        }
        std::sort(v.begin(), v.end(), [](const AuInfo& a, const AuInfo& b) { std::string x = a.name, y = b.name; for (char& c : x) c = (char)tolower(c); for (char& c : y) c = (char)tolower(c); return x < y; });
        v.push_back({"builtin:test", "Test Synth (network test)", "AU Bridge"});
        { AuInfo t{"builtin:testfx", "Test FX (network test)", "AU Bridge"}; t.fx = true; v.push_back(t); }
        return v;
    }
    std::unique_ptr<IBackend> create(const std::string& id, std::string& err) override
    {
        if (id == "builtin:test") return std::unique_ptr<IBackend>(new TestSynth());
        if (id == "builtin:testfx") return std::unique_ptr<IBackend>(new TestFx());
        unsigned t = 0, s = 0, m = 0;
        if (std::sscanf(id.c_str(), "%x-%x-%x", &t, &s, &m) != 3) { err = "bad instrument id"; return nullptr; }
        AudioComponentDescription d = {(OSType)t, (OSType)s, (OSType)m, 0, 0};
        std::string name = id;
        for (auto& a : listAUs()) if (a.id == id) name = a.name;
        std::unique_ptr<AuBackend> b(new AuBackend(d, name));
        if (!b->instantiate(err)) return nullptr;
        return std::unique_ptr<IBackend>(b.release());
    }
};

IHost* makeAuHost() { return new AuHost(); }

} // namespace bridge
