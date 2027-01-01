// AU Bridge - MPC instrument plugin that plays an Audio Unit running in the "AU Bridge" Mac app over Wi-Fi.
// The plugin is the clock: every audio block it sends the MIDI of its track (and knob moves) to the Mac in UDP packets and
// receives the rendered audio back. Output = what came back "Buffer" milliseconds ago, so that network jitter is absorbed.
// Prototype 0.1.0. SPDX-License-Identifier: GPL-3.0-or-later
// Built with -DAUB_FX this is the effect version "AU Bridge FX": same screens, plus a Mix knob; the audio input of the
// effect slot is sent with every chunk and the output is the dry signal (delayed by Buffer) mixed with the processed one.
#include "mpc_plugin.h"
#include "bridge_proto.h"
#include "discovery.h"

#include <algorithm>
#include <cstdarg>
#include <set>
#include <arpa/inet.h>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <fcntl.h>
#include <mutex>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <random>
#include <semaphore.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

using namespace bridge;

namespace {

enum ParamIndex
{
    P_OUTPUT = 0, P_BUFFER, P_LATCOMP, P_AUTOREF,
    P_ROWSEL, P_LOAD, P_PGUP, P_PGDN, P_RESCAN, P_UNLOAD, P_SHOWUI,
    P_ROW0,                                  // 8 rows: "AU Row n" (label source and tap target)
    P_PRE0 = P_ROW0 + 8,                     // 8 rows: "Preset n"
    P_PPGUP = P_PRE0 + 8, P_PPGDN, P_PREV, P_NEXT, P_SYNC,
    P_CURROW,                                // radio: which row of the preset page is the current preset (0 = none)
    P_STATUS, P_LOADED, P_PRESETNAME,
    P_DIAG0,                                 // 10 text lines
    P_REFRESH = P_DIAG0 + 10, P_RESETSTATS,
    P_K0,                                    // 64 knobs
    P_CURSOR = P_K0 + kMaxSlots,             // 0.2.0: data wheel (relative encoder), presets wheel, Q-Link 13 of SOUND / PRESETS
    P_PCURSOR, P_QLSEL, P_QLPRE,
    P_FAVONLY, P_PFAVONLY,                   // favourites filters (toggles)
    P_STAR0,                                 // 8 stars of the AU rows
    P_PSTAR0 = P_STAR0 + 8,                  // 8 stars of the preset rows
    P_SELINFO = P_PSTAR0 + 8, P_PSELINFO,    // "5 / 38"
    P_LINK,                                  // 0.2.1: banner "USB / Wi-Fi" (text only)
    P_TA, P_TB, P_TC, P_TD, P_TINFO,         // 0.2.2: WHEEL TEST page (which control does the data wheel reach?)
    P_KEY0,                                  // 0.3.0: search keyboard: 26 letters, 10 digits, space, delete, clear
    P_KDIG0 = P_KEY0 + 26, P_KSPACE = P_KDIG0 + 10, P_KDEL, P_KCLEAR,
    P_KTARGET, P_SORT, P_PSORT,              // search target (instruments / presets), sort modes
    P_SRCHINFO, P_PSRCHINFO, P_KINFO,        // texts: search readout on SOUND / PRESETS / KEYS
    P_KSAVE,                                 // 0.4.0: save the current sound as a preset, named with the keys
    P_KOPEN, P_OPENA, P_OPENB, P_OPENN, P_KDONE,   // 0.5.0: the keyboard shows on the SOUND / PRESETS pages (loupe, floppy, DONE)
#ifdef AUB_FX
    P_MIX,                                   // FX version only: dry / processed mix (%)
#endif
    P_COUNT
};

constexpr int kCurSteps = 256, kQlSteps = 128;
#ifdef AUB_FX
constexpr int kDryRing = 1 << 15;
const char* const kNoneText = "No effect";
const char* const kHelloKind = "fx";
#else
const char* const kNoneText = "No instrument";
const char* const kHelloKind = "1";
#endif
constexpr int kRing = 1024;
constexpr int kTxSlots = 256;
constexpr int kStatN = 2048;
#ifdef AUB_FX
constexpr int kOwnEvents = 8;      // the request also carries the audio: keep it within one UDP frame
#else
constexpr int kOwnEvents = 24;
#endif
const int kBufferMs[10] = {6, 10, 16, 24, 32, 48, 64, 96, 128, 192};

inline uint32_t nowUs() { return (uint32_t)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

struct Chunk
{
    std::atomic<uint32_t> id{0xffffffffu};
    uint64_t start = 0; uint16_t n = 0;
    std::atomic<uint8_t> st{0};          // 0 empty, 1 sent, 2 received, 3 missed (reader passed it)
    float data[kMaxChunk * 2];
};
struct TxPkt { uint16_t len = 0; uint8_t d[kMaxRequestBytes]; };

class AuBridge : public mpc::Plugin
{
public:
    AuBridge() : mpc::Plugin(makeInfo())
    {
        addParam(mpc::floatParam("output", "Output", -60.0f, 12.0f, 0.0f, "dB", 1));
        addParam(mpc::choiceParam("buffer", "Buffer", {"6 ms", "10 ms", "16 ms", "24 ms", "32 ms", "48 ms", "64 ms", "96 ms", "128 ms", "192 ms"}, 4));
        addParam(mpc::choiceParam("latcomp", "Report Latency", {"Off", "On"}, 0));
        addParam(mpc::boolParam("autoref", "Auto Refresh", false));
        addParam(mpc::choiceParam("rowsel", "Selected Row", {"1", "2", "3", "4", "5", "6", "7", "8"}, 0));
        addParam(mpc::boolParam("load", "Load", false));
        addParam(mpc::boolParam("pgup", "Page Up", false));
        addParam(mpc::boolParam("pgdn", "Page Down", false));
        addParam(mpc::boolParam("rescan", "Rescan", false));
        addParam(mpc::boolParam("unload", "Unload", false));
        addParam(mpc::boolParam("showui", "Open on Mac", false));
        for (int i = 0; i < 8; ++i) { std::string n = "AU Row " + std::to_string(i + 1); addParam(mpc::boolParam(("aurow" + std::to_string(i)).c_str(), n.c_str(), false)); }
        for (int i = 0; i < 8; ++i) { std::string n = "Preset " + std::to_string(i + 1); addParam(mpc::boolParam(("pre" + std::to_string(i)).c_str(), n.c_str(), false)); }
        addParam(mpc::boolParam("ppgup", "Preset Page Up", false));
        addParam(mpc::boolParam("ppgdn", "Preset Page Down", false));
        addParam(mpc::boolParam("prev", "Prev Preset", false));
        addParam(mpc::boolParam("next", "Next Preset", false));
        addParam(mpc::boolParam("sync", "Sync From Mac", false));
        addParam(mpc::choiceParam("currow", "Current Preset Row", {"-", "1", "2", "3", "4", "5", "6", "7", "8"}, 0));
        addParam(mpc::boolParam("status", "Status", false));
        addParam(mpc::boolParam("loaded", "Loaded", false));
        addParam(mpc::boolParam("presetname", "Preset", false));
        for (int i = 0; i < 10; ++i) { std::string n = "Diag " + std::to_string(i + 1); addParam(mpc::boolParam(("diag" + std::to_string(i)).c_str(), n.c_str(), false)); }
        addParam(mpc::boolParam("refresh", "Refresh", false));
        addParam(mpc::boolParam("resetstats", "Reset Stats", false));
        for (int i = 0; i < kMaxSlots; ++i) { std::string n = "Knob " + std::to_string(i + 1); addParam(mpc::floatParam(("k" + std::to_string(i)).c_str(), n.c_str(), 0.0f, 1.0f, 0.5f, "", 3)); }

        { std::vector<std::string> c, q; for (int i = 0; i < kCurSteps; ++i) c.push_back(std::to_string(i + 1)); for (int i = 0; i < kQlSteps; ++i) q.push_back(std::to_string(i + 1));
          addParam(mpc::choiceParam("cursor", "Cursor", c, kCurSteps / 2)); addParam(mpc::choiceParam("pcursor", "Preset Cursor", c, kCurSteps / 2));
          addParam(mpc::choiceParam("qlsel", "QL Selection", q, kQlSteps / 2)); addParam(mpc::choiceParam("qlpre", "QL Preset Selection", q, kQlSteps / 2)); }
        addParam(mpc::boolParam("favonly", "Favs Only", false)); addParam(mpc::boolParam("pfavonly", "Preset Favs Only", false));
        for (int i = 0; i < 8; ++i) { std::string n = "Star " + std::to_string(i + 1); addParam(mpc::boolParam(("star" + std::to_string(i)).c_str(), n.c_str(), false)); }
        for (int i = 0; i < 8; ++i) { std::string n = "Pstar " + std::to_string(i + 1); addParam(mpc::boolParam(("pstar" + std::to_string(i)).c_str(), n.c_str(), false)); }
        addParam(mpc::boolParam("selinfo", "Selection Info", false)); addParam(mpc::boolParam("pselinfo", "Preset Selection Info", false));
        addParam(mpc::boolParam("link", "Link Banner", false));
        addParam(mpc::floatParam("ta", "Test A", 0.0f, 1.0f, 0.5f, "", 3));
        { std::vector<std::string> c16, c256; for (int i = 0; i < 16; ++i) c16.push_back(std::to_string(i + 1)); for (int i = 0; i < kCurSteps; ++i) c256.push_back(std::to_string(i + 1));
          addParam(mpc::choiceParam("tb", "Test B", c16, 8)); addParam(mpc::choiceParam("tc", "Test C", c256, kCurSteps / 2)); addParam(mpc::choiceParam("td", "Test D", c256, kCurSteps / 2)); }
        addParam(mpc::boolParam("tinfo", "Wheel Info", false));
        for (int i = 0; i < 26; ++i) { std::string n = std::string("Key ") + char('A' + i); addParam(mpc::boolParam((std::string("key") + char('a' + i)).c_str(), n.c_str(), false)); }
        for (int i = 0; i < 10; ++i) { std::string n = "Key " + std::to_string(i); addParam(mpc::boolParam(("keyd" + std::to_string(i)).c_str(), n.c_str(), false)); }
        addParam(mpc::boolParam("keyspace", "Key Space", false)); addParam(mpc::boolParam("keydel", "Key Delete", false)); addParam(mpc::boolParam("keyclear", "Key Clear", false));
        addParam(mpc::choiceParam("ktarget", "Search For", {"Instruments", "Presets", "Preset Name"}, 0));
        addParam(mpc::choiceParam("sort", "Sort", {"Name", "Maker", "Favs First"}, 0)); addParam(mpc::choiceParam("psort", "Preset Sort", {"Original", "Name", "Favs First"}, 0));
        addParam(mpc::boolParam("srchinfo", "Search Info", false)); addParam(mpc::boolParam("psrchinfo", "Preset Search Info", false)); addParam(mpc::boolParam("kinfo", "Keys Info", false)); addParam(mpc::boolParam("ksave", "Save Preset", false));
          addParam(mpc::choiceParam("kopen", "Keys Open", {"Off", "On"}, 0)); addParam(mpc::boolParam("opena", "Open Search Inst", false)); addParam(mpc::boolParam("openb", "Open Search Pre", false));
          addParam(mpc::boolParam("openn", "Open Name", false)); addParam(mpc::boolParam("kdone", "Keys Done", false));
#ifdef AUB_FX
        addParam(mpc::floatParam("mix", "Mix", 0.0f, 100.0f, 100.0f, "%", 1));
#endif

        staticNames_ = std::getenv("AUBRIDGE_STATIC_NAMES") != nullptr;
        std::random_device rd; std::mt19937_64 g(rd() ^ (uint64_t)nowUs());
        session_ = (uint32_t)(g() | 1u);
        char t[32]; std::snprintf(t, sizeof t, "%016llx", (unsigned long long)g()); token_ = t;
        for (int i = 0; i < kMaxSlots; ++i) dirty_[i].store(0);
        diag_.assign(10, ""); diagV_.assign(10, "");
        setStatus("Searching for the Mac app...", "same Wi-Fi, app running");
        sem_init(&txSem_, 0, 0);
        udpFd_ = socket(AF_INET, SOCK_DGRAM, 0);
        if (udpFd_ >= 0)
        {
            int tos = 0xB8; setsockopt(udpFd_, IPPROTO_IP, IP_TOS, &tos, sizeof tos);   // DSCP EF: WMM voice queue on access points that support it
            int big = 1 << 19; setsockopt(udpFd_, SOL_SOCKET, SO_RCVBUF, &big, sizeof big); setsockopt(udpFd_, SOL_SOCKET, SO_SNDBUF, &big, sizeof big);
            sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_ANY); a.sin_port = 0; bind(udpFd_, (sockaddr*)&a, sizeof a);
        }
        Discovery::get().addRef(mpc::contentPath("bridge-host.txt"));
        run_ = true;
        ctrlThr_ = std::thread(&AuBridge::controlLoop, this);
        rxThr_ = std::thread(&AuBridge::rxLoop, this);
        txThr_ = std::thread(&AuBridge::txLoop, this);
    }

    ~AuBridge() override
    {
        run_ = false; streaming_ = false; sem_post(&txSem_);
        if (ctrlThr_.joinable()) ctrlThr_.join();
        if (rxThr_.joinable()) rxThr_.join();
        if (txThr_.joinable()) txThr_.join();
        Discovery::get().release();
        if (udpFd_ >= 0) close(udpFd_);
        sem_destroy(&txSem_);
    }

    static mpc::PluginInfo makeInfo()
    {
#ifdef AUB_PROBE
        mpc::PluginInfo i; i.name = "AU Bridge Probe"; i.vendor = "Rafi"; i.uniqueId = MPC_FOURCC('A', 'u', 'B', 'X'); i.version = 1;
        i.isInstrument = false; i.numInputs = 2; i.numOutputs = 2; i.wantsMidi = false; return i;
#elif defined(AUB_FX)
        mpc::PluginInfo i; i.name = "AU Bridge FX"; i.vendor = "Rafi"; i.uniqueId = MPC_FOURCC('A', 'u', 'B', 'F'); i.version = 2000;
        i.isInstrument = false; i.numInputs = 2; i.numOutputs = 2; i.wantsMidi = false; return i;
#else
        mpc::PluginInfo i; i.name = "AU Bridge"; i.vendor = "Rafi"; i.uniqueId = MPC_FOURCC('A', 'u', 'B', 'r'); i.version = 1000;
        i.isInstrument = true; i.numInputs = 0; i.numOutputs = 2; i.wantsMidi = true; return i;
#endif
    }

    // ----------------------------------------------------------------------------------------------- host-facing
#ifdef AUB_PROBE
    // PROBE build (needs patches/sdk-host-probe.patch): writes what the host sends to the plug-in, and the answers of a few harmless host calls, to
    // /tmp/aubridge-probe.log on the MPC. The aim is to find out whether the host tells a plug-in instance the name of its track.
    static void plog(const char* fmt, ...)
    {
        FILE* f = fopen("/tmp/aubridge-probe.log", "a"); if (!f) return;
        struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); fprintf(f, "%ld.%03ld [%p] ", (long)ts.tv_sec, ts.tv_nsec / 1000000, (void*)this_probe());
        va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap); fputc('\n', f); fclose(f);
    }
    static const void* this_probe() { return nullptr; }
    static std::string printable(const void* p, size_t n = 48)
    {
        std::string o; const char* c = (const char*)p; if (!c) return o;
        for (size_t i = 0; i < n && c[i]; ++i) o += (c[i] >= 32 && c[i] < 127) ? c[i] : '?';
        return o;
    }
    void onHostOpcode(int op, int idx, intptr_t val, void* ptr, float opt) override
    {
        static std::mutex pm; static std::set<long> seen; std::lock_guard<std::mutex> l(pm);
        const long key = (long)op * 100000L + idx; if (seen.size() > 600 || !seen.insert(key).second) return;
        std::string str;
        if (op == 4 || op == 27 || op == 51) str = printable(ptr);       // effSetProgramName, effString2Parameter, effCanDo: the pointer is a C string
        plog("host->plugin op %d index %d value %ld ptr %s opt %.3f %s%s%s", op, idx, (long)val, ptr ? "non-null" : "null", opt, str.empty() ? "" : "'", str.c_str(), str.empty() ? "" : "'");
    }
    void runActiveProbe()
    {
        if (probed_.exchange(true)) return;
        plog("---- active probe ----");
        auto str = [&](const char* what, int op) { char b[256] = {0}; const intptr_t r = hostCall(op, 0, 0, b, 0.f); plog("%s -> %ld '%s'", what, (long)r, printable(b, 200).c_str()); };
        str("GetVendorString", 32); str("GetProductString", 33);
        auto num = [&](const char* what, int op) { plog("%s -> %ld", what, (long)hostCall(op, 0, 0, nullptr, 0.f)); };
        num("Version", 1); num("CurrentId", 2); num("GetVendorVersion", 34); num("GetLanguage", 38); num("GetAutomationState", 24); num("GetSampleRate", 16); num("GetBlockSize", 17);
        num("GetInputLatency", 18); num("GetOutputLatency", 19); num("GetCurrentProcessLevel", 23);
        { char b[512] = {0}; const intptr_t r = hostCall(41, 0, 0, b, 0.f); plog("GetDirectory -> %ld '%s'", (long)r, (r > 65536) ? printable((const void*)r, 200).c_str() : printable(b, 200).c_str()); }
        static const char* const cando[] = {"sendVstEvents", "sendVstMidiEvent", "sendVstTimeInfo", "receiveVstEvents", "receiveVstMidiEvent", "reportConnectionChanges", "acceptIOChanges", "sizeWindow",
            "offline", "openFileSelector", "closeFileSelector", "startStopProcess", "shellCategory", "sendVstMidiEventFlagIsRealtime", "supplyIdle", "supportShell", "editFile", "updateDisplay"};
        for (const char* c : cando) plog("CanDo '%s' -> %ld", c, (long)hostCall(37, 0, 0, (void*)c, 0.f));
        plog("---- end of active probe ----");
    }
    std::atomic<bool> probed_{false};
#endif
    void prepare(double sr, int maxBlock) override
    {
        sr_ = sr > 1000 ? sr : 44100.0; (void)maxBlock;
#ifdef AUB_PROBE
        runActiveProbe();
#endif
        applyBuffer();
        if (std::fabs(sr_ - connectedRate_.load()) > 0.5 && connectedRate_.load() > 0) reconnect_ = true;
        needResync_ = true;
    }
    void reset() override { needResync_ = true; }

    void saveExtraState(std::vector<uint8_t>& out) override
    {
        std::string id; int pre; { std::lock_guard<std::mutex> l(mu_); id = auId_; pre = curPreset_; }
        out.clear(); out.push_back(1);
        auto putS = [&](const std::string& s) { uint16_t n = (uint16_t)std::min<size_t>(s.size(), 400); out.push_back(uint8_t(n)); out.push_back(uint8_t(n >> 8)); out.insert(out.end(), s.begin(), s.begin() + n); };
        putS(token_); putS(id); out.push_back(uint8_t(pre & 255)); out.push_back(uint8_t((pre >> 8) & 255));
        post("SAVE");
    }
    void loadExtraState(const uint8_t* d, size_t n) override
    {
        if (n < 5 || d[0] != 1) return;
        size_t i = 1; std::string tok, id;
        auto getS = [&](std::string& s) { if (i + 2 > n) return false; size_t k = d[i] | (d[i + 1] << 8); i += 2; if (i + k > n) return false; s.assign((const char*)d + i, k); i += k; return true; };
        if (!getS(tok) || !getS(id)) return;
        std::lock_guard<std::mutex> l(mu_);
        if (!tok.empty()) token_ = tok;
        auId_ = id; reconnect_ = true;      // reconnect so that HELLO carries the restored instrument and token
    }

    // The wheel and Q-Link 13 are used as relative encoders (as in the Loader): the selection lives in the plugin, the parameter is put back to the centre.
    void cursorEvent(int i)
    {
        const int centre = kCurSteps / 2, d = getInt(i) - centre;
        if (d == 0) return;
        set(i, (float)centre); { std::lock_guard<std::mutex> l(nqMu_); nq_.push_back(i); }
        const int ad = d < 0 ? -d : d, step = (ad <= 3 ? 1 : (ad + 1) / 2) * (d < 0 ? -1 : 1);
        post(std::string(i == P_CURSOR ? "CUR:" : "PCUR:") + std::to_string(step));
    }
    void qlEvent(int i)
    {
        std::atomic<int>& last = i == P_QLSEL ? qlLastS_ : qlLastP_;
        const int raw = getInt(i), centre = kQlSteps / 2, d = raw - last.load();
        last.store(raw);
        if (d == 0) return;
        if (raw < 8 || raw > kQlSteps - 9) { set(i, (float)centre); last.store(centre); std::lock_guard<std::mutex> l(nqMu_); nq_.push_back(i); }
        if (d > 32 || d < -32) return;
        int& acc = i == P_QLSEL ? qlAccS_ : qlAccP_;          // the knob is slower than the wheel: kQlDiv knob steps = one list step
        if ((acc > 0) != (d > 0)) acc = 0;
        acc += d; const int steps = acc / kQlDiv; if (steps == 0) return;
        acc -= steps * kQlDiv;
        post(std::string(i == P_QLSEL ? "CUR:" : "PCUR:") + std::to_string(steps));
    }

    static constexpr int kQlDiv = 3;
    int qlAccS_ = 0, qlAccP_ = 0;
    std::atomic<int> evCnt_[8] = {};
    void parameterChanged(int i, float v) override
    {
        { int k = -1; if (i >= P_TA && i <= P_TD) k = i - P_TA; else if (i == P_CURSOR) k = 4; else if (i == P_PCURSOR) k = 5; else if (i == P_QLSEL) k = 6; else if (i == P_QLPRE) k = 7;
          if (k >= 0) { evCnt_[k].fetch_add(1); uiDirty_ = true; } }
        if (i >= P_TA && i <= P_TINFO) return;
        if (i >= P_SRCHINFO && i <= P_KINFO) return;
        if (i == P_KOPEN) { uiDirty_ = true; return; }
        if (i >= P_OPENA && i <= P_OPENN) { if (v >= 0.5f && !syncing_.load()) post("OPEN:" + std::to_string(i - P_OPENA)); return; }
        if (i == P_KDONE) { if (v >= 0.5f && !syncing_.load()) post("DONE"); return; }
        if (i == P_KSAVE) { if (v >= 0.5f && !syncing_.load()) post("SAVEPRE"); return; }
        if (i == P_KTARGET) { uiDirty_ = true; return; }
        if (i == P_SORT || i == P_PSORT) { if (!syncing_.load()) post("FILT"); return; }
        if (i >= P_KEY0 && i <= P_KCLEAR) { if (v >= 0.5f && !syncing_.load()) post("KEY:" + std::to_string(i)); return; }
        if (i == P_QLSEL || i == P_QLPRE) { qlEvent(i); return; }
        if (i == P_CURSOR || i == P_PCURSOR) { cursorEvent(i); return; }
        if (syncing_.load()) return;
        if ((i >= P_STAR0 && i < P_STAR0 + 16)) { post("STAR:" + std::to_string(i)); return; }          // stars act on any change
        if (i == P_FAVONLY || i == P_PFAVONLY) { post("FILT"); return; }
        if (i == P_SELINFO || i == P_PSELINFO || i == P_LINK) return;
        if (i >= P_K0 && i < P_K0 + kMaxSlots) { dirty_[i - P_K0].store(1); return; }
        if (i == P_BUFFER || i == P_LATCOMP) { applyBuffer(); needResync_ = true; return; }
        if (i == P_AUTOREF) { return; }
        if (i == P_ROWSEL || i == P_CURROW) return;
        if (v < 0.5f) return;                                   // buttons act on the rising edge
        post("BTN:" + std::to_string(i));
    }

    bool dynamicName(int i, std::string& out) override
    {
        if (staticNames_) return false;
        std::lock_guard<std::mutex> l(mu_);
        if (i >= P_K0 && i < P_K0 + kMaxSlots) { size_t k = size_t(i - P_K0); out = k < meta_.size() ? meta_[k].name : "-"; if (out.empty()) out = "-"; return true; }
        if (i >= P_ROW0 && i < P_ROW0 + 8) { size_t k = size_t(auPage_) * 8 + size_t(i - P_ROW0); out = k < auView_.size() ? auList_[(size_t)auView_[k]].name : ""; return true; }
        if (i >= P_PRE0 && i < P_PRE0 + 8) { size_t k = size_t(prePage_) * 8 + size_t(i - P_PRE0); out = k < preView_.size() ? presets_[(size_t)preView_[k]] : ""; return true; }
        if (i == P_SRCHINFO) { out = searchAu_.empty() ? "SEARCH: (KEYS TAB)" : "SEARCH: " + searchAu_ + "_"; return true; }
        if (i == P_PSRCHINFO) { out = searchPre_.empty() ? "SEARCH: (KEYS TAB)" : "SEARCH: " + searchPre_ + "_"; return true; }
        if (i == P_KINFO) { const int tg = getInt(P_KTARGET); out = tg == 2 ? "NAME: " + saveName_ + "_" : (tg == 1 ? searchPre_ : searchAu_) + "_"; return true; }
        if (i == P_TINFO) { char b[48]; std::snprintf(b, sizeof b, "A:%d B:%d C:%d D:%d", evCnt_[0].load(), evCnt_[1].load(), evCnt_[2].load(), evCnt_[3].load()); out = b; return true; }
        if (i == P_LINK) { std::string v; linkTexts(out, v); return true; }
        if (i == P_SELINFO) { const int p = selPos(); out = p >= 0 ? std::to_string(p + 1) + " / " + std::to_string(auView_.size()) : "- / " + std::to_string(auView_.size()); return true; }
        if (i == P_PSELINFO) { if (presetCc_.load()) { const int fl = ccFlash_.load(); out = fl > 0 ? "CC  NEXT" : (fl < 0 ? "CC  PREV" : "MIDI CC"); return true; } const int p = preSelPos(); out = p >= 0 ? std::to_string(p + 1) + " / " + std::to_string(preView_.size()) : "- / " + std::to_string(preView_.size()); return true; }
        if (i == P_QLSEL || i == P_QLPRE) { out = "Select"; return true; }
        if ((i >= P_STAR0 && i < P_STAR0 + 16) || i == P_CURSOR || i == P_PCURSOR || i == P_QLSEL || i == P_QLPRE || i == P_FAVONLY || i == P_PFAVONLY) { out = ""; return true; }
        if (i >= P_DIAG0 && i < P_DIAG0 + 10) { out = diag_[size_t(i - P_DIAG0)]; return true; }
        if (i == P_STATUS) { out = status_; return true; }
        if (i == P_LOADED) { out = auName_.empty() ? kNoneText : auName_; return true; }
        if (i == P_PRESETNAME) { out = (curPreset_ >= 0 && curPreset_ < (int)presets_.size()) ? presets_[(size_t)curPreset_] : (presets_.empty() ? "No presets" : "-"); return true; }
        return false;
    }

    bool formatValue(int i, float plain, std::string& out) override
    {
        if (staticNames_) return false;
        std::lock_guard<std::mutex> l(mu_);
        if (i >= P_K0 && i < P_K0 + kMaxSlots)
        {
            size_t k = size_t(i - P_K0);
            if (k >= meta_.size()) { out = ""; return true; }
            const ParamMeta& m = meta_[k];
            float v = normToValue(m, plain);
            if (m.numChoices > 1)
            {
                size_t idx = size_t(v - m.minV + 0.5f); std::vector<std::string> ch; std::string cur;
                for (char c : m.choices) { if (c == '|') { ch.push_back(cur); cur.clear(); } else cur += c; } ch.push_back(cur);
                out = idx < ch.size() ? ch[idx] : std::to_string(idx); return true;
            }
            char b[48]; float a = std::fabs(v);
            if (a >= 1000) std::snprintf(b, sizeof b, "%.0f", v); else if (a >= 100) std::snprintf(b, sizeof b, "%.1f", v); else if (a >= 1) std::snprintf(b, sizeof b, "%.2f", v); else std::snprintf(b, sizeof b, "%.3f", v);
            out = b; if (!m.unit.empty()) out += " " + m.unit; return true;
        }
        if (i >= P_ROW0 && i < P_ROW0 + 8) { size_t k = size_t(auPage_) * 8 + size_t(i - P_ROW0); out = k < auView_.size() ? auList_[(size_t)auView_[k]].maker : ""; return true; }
        if (i >= P_PRE0 && i < P_PRE0 + 8) { size_t k = size_t(prePage_) * 8 + size_t(i - P_PRE0); out = k < preView_.size() ? std::to_string(preView_[k] + 1) : ""; return true; }
        if (i == P_PGUP || i == P_PGDN) { out = "Page " + std::to_string(auPage_ + 1) + " / " + std::to_string(std::max<size_t>(1, (auView_.size() + 7) / 8)); return true; }
        if (i == P_PPGUP || i == P_PPGDN) { out = "Page " + std::to_string(prePage_ + 1) + " / " + std::to_string(std::max<size_t>(1, (preView_.size() + 7) / 8)); return true; }
        if (i == P_SRCHINFO) { out = std::to_string(auView_.size()) + " of " + std::to_string(auList_.size()); return true; }
        if (i == P_PSRCHINFO) { out = std::to_string(preView_.size()) + " of " + std::to_string(presets_.size()); return true; }
        if (i == P_KINFO) { const bool pr = getInt(P_KTARGET) == 1; if (getInt(P_KTARGET) == 2) { out = "TYPE THE NAME, THEN SAVE PRESET"; return true; } out = (pr ? std::to_string(preView_.size()) + " presets" : std::to_string(auView_.size()) + " instruments") + " found"; return true; }
        if (i == P_TINFO) { char b[48]; std::snprintf(b, sizeof b, "WHEEL:%d PRE:%d QL13:%d QLP:%d", evCnt_[4].load(), evCnt_[5].load(), evCnt_[6].load(), evCnt_[7].load()); out = b; return true; }
        if (i == P_LINK) { std::string n; linkTexts(n, out); return true; }
        if (i == P_SELINFO || i == P_PSELINFO || (i >= P_STAR0 && i < P_STAR0 + 16) || i == P_CURSOR || i == P_PCURSOR || i == P_QLSEL || i == P_QLPRE || i == P_FAVONLY || i == P_PFAVONLY) { out = ""; return true; }
        if (i == P_STATUS) { out = statusDetail_; return true; }
        if (i >= P_DIAG0 && i < P_DIAG0 + 10) { out = diagV_[size_t(i - P_DIAG0)]; return true; }
        if (i == P_LOADED || i == P_PRESETNAME) { out = ""; return true; }
        return false;
    }

    // ----------------------------------------------------------------------------------------------- audio thread
    void process(mpc::ProcessContext& ctx) override
    {
        const int F = ctx.numFrames;
        float* outL = ctx.outputs[0]; float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];
#ifdef AUB_FX
        if (F <= 0) return;
        const float* inL = ctx.inputs ? ctx.inputs[0] : outL; const float* inR = (ctx.inputs && ctx.numInputs > 1) ? ctx.inputs[1] : inL;
        // read the whole input first (the host buffers are usually in place): it is kept for the dry path and sent to the Mac
        for (int i = 0; i < F; ++i) { const size_t k = (size_t)((playFrame_ + (uint64_t)i) & (kDryRing - 1)); dryL_[k] = inL[i]; dryR_[k] = inR[i]; }
        const float mix = std::max(0.0f, std::min(1.0f, get(P_MIX) / 100.0f));
#endif
        lastBlock_.store(F, std::memory_order_relaxed);
        playPos_.store(playFrame_, std::memory_order_relaxed);
        if (needResync_.exchange(false)) { rdChunk_ = nextChunk_; }
        const bool stream = streaming_.load(std::memory_order_acquire);
        if (stream)
        {
            const double bpm = ctx.transport.tempoValid ? ctx.transport.bpm : 120.0;
            int mi = 0;
            for (int pos = 0; pos < F; pos += kMaxChunk)
            {
                const int n = std::min(kMaxChunk, F - pos);
                sendChunk(ctx, pos, n, mi, (float)bpm);
            }
        }
        else { for (int h = 0; h < kRedundancy; ++h) hist_[h].n = 0; }
        // output: audio that came back for the time `buffer` ago
        const int64_t D = (int64_t)dFrames_.load(std::memory_order_relaxed);
        const float g = std::pow(10.0f, get(P_OUTPUT) / 20.0f);
        for (int i = 0; i < F; ++i)
        {
            float l = 0, r = 0; bool have = false;
#ifdef AUB_FX
            float dl = 0, dr = 0; const int64_t tt = (int64_t)playFrame_ + i - D;
            if (tt >= 0) { const size_t k = (size_t)(tt & (kDryRing - 1)); dl = dryL_[k]; dr = dryR_[k]; }
#endif
            if (stream)
            {
#ifndef AUB_FX
                const int64_t tt = (int64_t)playFrame_ + i - D;
#endif
                for (;;)
                {
                    if (rdChunk_ >= nextChunk_) break;                      // nothing sent yet for that time
                    Chunk& c = ring_[rdChunk_ % kRing];
                    if (c.id.load(std::memory_order_acquire) != rdChunk_) { rdChunk_++; continue; }   // slot overwritten: skip
                    if (tt < (int64_t)c.start) break;
                    if (tt >= (int64_t)c.start + c.n) { passChunk(c); rdChunk_++; continue; }
                    if (c.st.load(std::memory_order_acquire) == 2) { const int k = (int)(tt - (int64_t)c.start); l = c.data[k * 2]; r = c.data[k * 2 + 1]; have = true; }
                    break;
                }
                // loss concealment: a missing stretch repeats the last 64 samples with a fade to silence (128 samples), the return fades in over 32
#ifdef AUB_FX
                if (have)
                {
                    if (gapN_ > 0) { fadeIn_ = 0; gapN_ = 0; }
                    if (fadeIn_ < 32) { const float f = (float)(fadeIn_ + 1) / 33.0f; l = dl + (l - dl) * f; r = dr + (r - dr) * f; ++fadeIn_; }   // fade from dry to processed
                    cH_[0][hp_] = l; cH_[1][hp_] = r; hp_ = (hp_ + 1) & 63;
                }
                else if (gapN_ < 128 && rdChunk_ < nextChunk_)
                {
                    const int idx = (hp_ + (gapN_ & 63)) & 63; const float f = 1.0f - (float)gapN_ / 128.0f;
                    l = dl + (cH_[0][idx] - dl) * f; r = dr + (cH_[1][idx] - dr) * f; ++gapN_;
                }
                else { l = dl; r = dr; if (gapN_ >= 128) ++gapN_; }          // no processed audio: the dry signal goes through
            }
            else { gapN_ = 0; l = dl; r = dr; }                             // not connected or no effect loaded: dry, delayed by the same time
            outL[i] = (dl * (1.0f - mix) + l * mix) * g; outR[i] = (dr * (1.0f - mix) + r * mix) * g;
#else
                if (have)
                {
                    if (gapN_ > 0) { fadeIn_ = 0; gapN_ = 0; }
                    if (fadeIn_ < 32) { const float f = (float)(fadeIn_ + 1) / 33.0f; l *= f; r *= f; ++fadeIn_; }
                    cH_[0][hp_] = l; cH_[1][hp_] = r; hp_ = (hp_ + 1) & 63;
                }
                else if (gapN_ < 128 && rdChunk_ < nextChunk_)
                {
                    const int idx = (hp_ + (gapN_ & 63)) & 63; const float f = 1.0f - (float)gapN_ / 128.0f;
                    l = cH_[0][idx] * f; r = cH_[1][idx] * f; ++gapN_;
                }
                else if (gapN_ >= 128) ++gapN_;
            }
            else gapN_ = 0;
            outL[i] = l * g; outR[i] = r * g;
#endif
        }
        playFrame_ += (uint64_t)F;
    }

private:
    // ----------------------------------------------------------------------------------------------- chunk sending
    struct Hist { Event ev[kOwnEvents]; int n = 0; };
    void sendChunk(mpc::ProcessContext& ctx, int pos, int n, int& mi, float bpm)
    {
        Request r; r.session = session_; r.chunkId = nextChunk_; r.startFrame = playFrame_ + (uint64_t)pos; r.nFrames = (uint16_t)n; r.tempo = bpm; r.sendUs = nowUs();
#ifdef AUB_FX
        r.hasAudio = true;
        for (int i = 0; i < n; ++i) { const size_t k = (size_t)((r.startFrame + (uint64_t)i) & (kDryRing - 1)); r.in[i * 2] = dryL_[k]; r.in[i * 2 + 1] = dryR_[k]; }
#endif
        Hist cur; int ne = 0;
        for (int i = 0; i < kMaxSlots && ne < kOwnEvents; ++i)
            if (dirty_[i].exchange(0))
            { Event& e = cur.ev[ne++]; e.id = ++evId_; e.kind = kEvParam; e.b0 = (uint8_t)i; e.value = getNormalised(P_K0 + i); e.offset = 0; }
        for (; mi < ctx.numMidiEvents && ctx.midi[mi].sampleOffset < pos + n; ++mi)
        {
            const mpc::MidiEvent& m = ctx.midi[mi];
            if (ne >= kOwnEvents) continue;
            Event& e = cur.ev[ne++]; e.id = ++evId_; e.kind = kEvMidi; e.b0 = m.data[0]; e.b1 = m.data[1]; e.b2 = m.data[2];
            e.offset = (uint16_t)std::max(0, m.sampleOffset - pos);
        }
        cur.n = ne;
        int k = 0;
        for (int h = 0; h < kRedundancy; ++h) { const Hist& o = hist_[(histPos_ + h) % kRedundancy]; for (int i = 0; i < o.n && k < kMaxEvents - kOwnEvents; ++i) { r.ev[k] = o.ev[i]; r.ev[k].offset = 0; ++k; } }
        for (int i = 0; i < ne; ++i) r.ev[k++] = cur.ev[i];
        r.nEvents = (uint16_t)k;
        hist_[histPos_] = cur; histPos_ = (histPos_ + 1) % kRedundancy;      // oldest slot is overwritten next time
        Chunk& c = ring_[nextChunk_ % kRing];
        c.st.store(0, std::memory_order_relaxed); c.start = r.startFrame; c.n = (uint16_t)n; c.id.store(nextChunk_, std::memory_order_release); c.st.store(1, std::memory_order_release);
        sentTotal_.fetch_add(1, std::memory_order_relaxed);
        // queue for the sender thread
        const uint32_t h = txHead_.load(std::memory_order_relaxed), t = txTail_.load(std::memory_order_acquire);
        if (h - t < (uint32_t)kTxSlots)
        {
            TxPkt& p = tx_[h % kTxSlots]; p.len = (uint16_t)encodeRequest(r, p.d, sizeof p.d);
            txHead_.store(h + 1, std::memory_order_release); sem_post(&txSem_);
        }
        ++nextChunk_;
    }
    void passChunk(Chunk& c)
    {
        uint8_t exp = 1;
        if (c.st.load(std::memory_order_acquire) == 2) { lastMissed_ = false; return; }
        if (c.st.compare_exchange_strong(exp, 3))
        {
            missed_.fetch_add(1, std::memory_order_relaxed);
            if (!lastMissed_) { uint32_t k = dropN_.fetch_add(1, std::memory_order_relaxed); dropAt_[k % 64].store(playFrame_, std::memory_order_relaxed); }
            lastMissed_ = true;
        }
    }
    void applyBuffer()
    {
        int idx = getInt(P_BUFFER); idx = std::max(0, std::min(9, idx));
        const int frames = (int)(kBufferMs[idx] * 0.001 * sr_ + 0.5);
        dFrames_.store(frames);
        setLatency(getInt(P_LATCOMP) ? frames : 0);
    }

    // ----------------------------------------------------------------------------------------------- threads
    void txLoop()
    {
        sched_param sp{}; sp.sched_priority = 20; pthread_setschedparam(pthread_self(), SCHED_RR, &sp);
        while (run_)
        {
            struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); ts.tv_nsec += 100 * 1000 * 1000; if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
            sem_timedwait(&txSem_, &ts);
            while (txTail_.load(std::memory_order_relaxed) != txHead_.load(std::memory_order_acquire))
            {
                const uint32_t t = txTail_.load(std::memory_order_relaxed); TxPkt& p = tx_[t % kTxSlots];
                if (macPort_.load() != 0 && udpFd_ >= 0 && p.len > 0)
                {
                    sockaddr_in to{}; to.sin_family = AF_INET; to.sin_addr.s_addr = macIp_.load(); to.sin_port = htons(macPort_.load());
                    sendto(udpFd_, p.d, p.len, 0, (sockaddr*)&to, sizeof to); txPkts_.fetch_add(1, std::memory_order_relaxed);
                }
                txTail_.store(t + 1, std::memory_order_release);
            }
        }
    }

    void rxLoop()
    {
        sched_param sp{}; sp.sched_priority = 20; pthread_setschedparam(pthread_self(), SCHED_RR, &sp);
        std::vector<uint8_t> buf(2048); float tmp[kMaxChunk * 2];
        while (run_)
        {
            if (udpFd_ < 0) { usleep(100000); continue; }
            pollfd p{udpFd_, POLLIN, 0};
            if (poll(&p, 1, 100) <= 0) continue;
            for (int burst = 0; burst < 64; ++burst)
            {
                ssize_t len = recv(udpFd_, buf.data(), buf.size(), MSG_DONTWAIT);
                if (len <= 0) break;
                ResponseHeader h; if (!decodeResponse(buf.data(), (size_t)len, h, tmp) || h.session != session_) continue;
                rxPkts_.fetch_add(1, std::memory_order_relaxed); rxBytes_.fetch_add((uint64_t)len, std::memory_order_relaxed);
                Chunk& c = ring_[h.chunkId % kRing];
                const uint32_t rtt = nowUs() - h.echoUs;
                const double slackMs = ((double)h.startFrame + (double)dFrames_.load() - (double)playPos_.load(std::memory_order_relaxed)) / sr_ * 1000.0;
                const uint32_t si = statN_.fetch_add(1, std::memory_order_relaxed) % kStatN;
                rtt_[si].store(rtt, std::memory_order_relaxed); slack_[si].store((float)slackMs, std::memory_order_relaxed);
                macRenderSum_.fetch_add(h.renderUs, std::memory_order_relaxed); macRenderN_.fetch_add(1, std::memory_order_relaxed);
                uint32_t mx = macRenderMax_.load(); while (h.renderUs > mx && !macRenderMax_.compare_exchange_weak(mx, h.renderUs)) {}
                if (h.flags & kRespOverload) overload_.fetch_add(1, std::memory_order_relaxed);
                if (c.id.load(std::memory_order_acquire) != h.chunkId || c.start != h.startFrame) continue;
                const uint8_t s = c.st.load(std::memory_order_acquire);
                if (s == 3) { late_.fetch_add(1, std::memory_order_relaxed); continue; }
                if (s != 1) continue;
                std::memcpy(c.data, tmp, (size_t)h.nFrames * 8);
                uint8_t exp = 1; c.st.compare_exchange_strong(exp, 2, std::memory_order_release);
            }
        }
    }

    // ---- control thread (TCP) ----
    static int connectTimeout(const std::string& ip, uint16_t port, int ms)
    {
        int fd = socket(AF_INET, SOCK_STREAM, 0); if (fd < 0) return -1;
        int fl = fcntl(fd, F_GETFL, 0); fcntl(fd, F_SETFL, fl | O_NONBLOCK);
        sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(port); if (inet_pton(AF_INET, ip.c_str(), &a.sin_addr) != 1) { close(fd); return -1; }
        int r = connect(fd, (sockaddr*)&a, sizeof a);
        if (r < 0 && errno == EINPROGRESS)
        {
            pollfd p{fd, POLLOUT, 0};
            if (poll(&p, 1, ms) <= 0) { close(fd); return -1; }
            int err = 0; socklen_t el = sizeof err; getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el);
            if (err) { close(fd); return -1; }
        }
        else if (r < 0) { close(fd); return -1; }
        fcntl(fd, F_SETFL, fl); int one = 1; setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        return fd;
    }
    void sendAll(int fd, const std::string& s) { size_t o = 0; while (o < s.size()) { ssize_t k = send(fd, s.data() + o, s.size() - o, MSG_NOSIGNAL); if (k <= 0) { if (errno == EINTR) continue; return; } o += (size_t)k; } }
    void post(const std::string& c) { std::lock_guard<std::mutex> l(cmdMu_); cmdq_.push_back(c); }
    static bool isWired(const std::string& ip) { return ip.rfind("169.254.", 0) == 0 || ip.rfind("10.77.", 0) == 0 || ip.rfind("192.168.155.", 0) == 0; }
    // text of the link banner (called with mu_ held): name <= 31 chars, value <= 31 chars
    void linkTexts(std::string& n, std::string& v) const
    {
        if (!connected_.load()) { n = "NO MAC APP FOUND"; v = "START AU BRIDGE ON THE MAC"; return; }
        if (isWired(macAddr_)) { n = "USB LINK"; v = "LOW LATENCY, BUFFER 6-16 MS OK"; return; }
        n = "WI-FI: PLUG THE USB-C CABLE"; v = "IT SWITCHES TO USB BY ITSELF";
    }
    void setStatus(const std::string& s, const std::string& detail = "") { std::lock_guard<std::mutex> l(mu_); if (status_ != s || statusDetail_ != detail) { status_ = s; statusDetail_ = detail; uiDirty_ = true; } }

    void controlLoop()
    {
        std::string buf;
        while (run_)
        {
            MacInfo mac;
            if (!Discovery::get().pick(mac)) { setStatus("Searching for the Mac app...", "same Wi-Fi, app running"); flushUi(); drainDiscard(); usleep(300000); continue; }
            int fd = connectTimeout(mac.ip, mac.tcp, 1500);
            if (fd < 0) { setStatus("Cannot reach the Mac, retrying", mac.ip + " " + mac.name); flushUi(); usleep(800000); continue; }
            sockaddr_in a{}; inet_pton(AF_INET, mac.ip.c_str(), &a.sin_addr);
            macIp_.store(a.sin_addr.s_addr); macPort_.store(mac.udp); { std::lock_guard<std::mutex> l(mu_); macName_ = mac.name; macAddr_ = mac.ip; }
            connectedRate_.store(sr_); reconnect_ = false;
            std::string id, tok; { std::lock_guard<std::mutex> l(mu_); id = auId_; tok = token_; }
            char hs[64]; std::snprintf(hs, sizeof hs, "%08x", session_);
            sendAll(fd, std::string("HELLO\t") + hs + "\t" + tok + "\t" + std::to_string((int)sr_) + "\t" + (id.empty() ? "-" : id) + "\t" + kHelloKind + "\n");
            setStatus("Connected", mac.name + " " + mac.ip); connected_ = true; uiDirty_ = true; buf.clear();
            double lastRx = Discovery::now(), lastPing = lastRx, lastWiredCheck = lastRx;
            while (run_ && !reconnect_)
            {
                pollfd p{fd, POLLIN, 0};
                int r = poll(&p, 1, 20);
                if (r < 0 && errno != EINTR) break;
                if (r > 0)
                {
                    char tmp[4096]; ssize_t k = recv(fd, tmp, sizeof tmp, 0);
                    if (k <= 0) break;
                    lastRx = Discovery::now(); buf.append(tmp, (size_t)k);
                    size_t nl;
                    while ((nl = buf.find('\n')) != std::string::npos) { std::string line = buf.substr(0, nl); buf.erase(0, nl + 1); if (!line.empty()) handleLine(line); }
                }
                const double t = Discovery::now();
                if (t - lastPing > 2.0) { sendAll(fd, "PING\n"); lastPing = t; }
                if (t - lastRx > 7.0) break;                               // the Mac stopped answering
                if (t - lastWiredCheck > 1.0)                              // connected over Wi-Fi and a USB beacon shows up: reconnect over USB
                {
                    lastWiredCheck = t;
                    if (!isWired(mac.ip)) { MacInfo w; if (Discovery::get().pick(w) && isWired(w.ip) && w.ip != mac.ip && !w.manual) { setStatus("Switching to USB...", w.ip); flushUi(); break; } }
                }
                std::vector<std::string> cmds; { std::lock_guard<std::mutex> l(cmdMu_); cmds.swap(cmdq_); }
                { std::vector<std::string> m;      // fast turning: consecutive steps of the same kind are added up
                  for (auto& c : cmds)
                  {
                      const bool cur = c.rfind("CUR:", 0) == 0, pcur = c.rfind("PCUR:", 0) == 0;
                      if ((cur || pcur) && !m.empty() && m.back().rfind(cur ? "CUR:" : "PCUR:", 0) == 0)
                      { const size_t o = cur ? 4 : 5; m.back() = std::string(cur ? "CUR:" : "PCUR:") + std::to_string(atoi(m.back().c_str() + o) + atoi(c.c_str() + o)); }
                      else m.push_back(c);
                  }
                  cmds.swap(m); }
                for (auto& c : cmds) { std::string out = command(c); if (!out.empty()) sendAll(fd, out); }
                flushUi();
            }
            connected_ = false; streaming_ = false; auReady_ = false; connectedRate_.store(0);
            { std::lock_guard<std::mutex> l(mu_); auList_.clear(); presets_.clear(); presetFav_.clear(); auView_.clear(); preView_.clear(); meta_.clear(); auName_.clear(); curPreset_ = -1; uiDirty_ = true; }
            setStatus("Connection lost, searching...", ""); flushUi();
            close(fd); usleep(400000);
        }
    }
    void drainDiscard() { std::lock_guard<std::mutex> l(cmdMu_); cmdq_.clear(); }

    // Translate a UI event into a protocol line (runs on the control thread).
    std::string command(const std::string& c)
    {
        if (c == "SAVE") return "SAVE\n";
        if (c.rfind("CUR:", 0) == 0 || c.rfind("PCUR:", 0) == 0 || c == "FILT" || c.rfind("STAR:", 0) == 0 || c.rfind("KEY:", 0) == 0 || c == "SAVEPRE" || c == "DONE" || c.rfind("OPEN:", 0) == 0) return viewCommand(c);
        if (c.rfind("BTN:", 0) != 0) return "";
        const int i = atoi(c.c_str() + 4);
        std::string out;
        auto reset = [&](int k) { resetButton(k); };
        std::lock_guard<std::mutex> l(mu_);
        const int auRows = (int)auList_.size();
        if (i >= P_ROW0 && i < P_ROW0 + 8)
        {
            const int pos = auPage_ * 8 + (i - P_ROW0);
            if (pos < (int)auView_.size()) { selAu_ = auView_[(size_t)pos]; qSet(P_ROWSEL, (float)(i - P_ROW0)); uiDirty_ = true; }
            reset(i);
        }
        else if (i == P_LOAD)
        {
            if (selAu_ >= 0 && selAu_ < auRows)
            {
                auId_ = auList_[(size_t)selAu_].id; auReady_ = false; streaming_ = false;
                status_ = "Loading on the Mac..."; statusDetail_ = auList_[(size_t)selAu_].name; uiDirty_ = true;
                out = "LOAD\t" + auId_ + "\n";
            }
            reset(i);
        }
        else if (i == P_UNLOAD) { auId_.clear(); auReady_ = false; streaming_ = false; auName_.clear(); out = "UNLOAD\n"; uiDirty_ = true; reset(i); }
        else if (i == P_RESCAN) { out = "RESCAN\n"; reset(i); }
        else if (i == P_SHOWUI) { out = "SHOWUI\n"; reset(i); }
        else if (i == P_SYNC) { out = "REFRESH\n"; reset(i); }
        else if (i == P_PGUP) { if (auPage_ > 0) { --auPage_; syncStars(); uiDirty_ = true; } reset(i); }
        else if (i == P_PGDN) { if ((auPage_ + 1) * 8 < (int)auView_.size()) { ++auPage_; syncStars(); uiDirty_ = true; } reset(i); }
        else if (i == P_PPGUP) { if (prePage_ > 0) { --prePage_; updateCurRow(); syncStars(); uiDirty_ = true; } reset(i); }
        else if (i == P_PPGDN) { if ((prePage_ + 1) * 8 < (int)preView_.size()) { ++prePage_; updateCurRow(); syncStars(); uiDirty_ = true; } reset(i); }
        else if (i >= P_PRE0 && i < P_PRE0 + 8)
        {
            const int pos = prePage_ * 8 + (i - P_PRE0);
            if (pos < (int)preView_.size()) { const int k = preView_[(size_t)pos]; curPreset_ = k; updateCurRow(); uiDirty_ = true; out = "PRESET\t" + std::to_string(k) + "\n"; }
            reset(i);
        }
        else if (i == P_PREV || i == P_NEXT)
        {
            const int n = (int)preView_.size();
            if (presetCc_.load()) { ccFlash_ = i == P_NEXT ? 1 : -1; uiDirty_ = true; out = std::string("PSTEP\t") + (i == P_NEXT ? "1" : "-1") + "\n"; }
            else if (n > 0) { const int p0 = preSelPos(); const int p = p0 < 0 ? 0 : (p0 + (i == P_NEXT ? 1 : n - 1)) % n; const int k = preView_[(size_t)p]; curPreset_ = k; prePage_ = p / 8; updateCurRow(); syncStars(); uiDirty_ = true; out = "PRESET\t" + std::to_string(k) + "\n"; }
            reset(i);
        }
        else if (i == P_REFRESH) { wantDiag_ = true; reset(i); }
        else if (i == P_RESETSTATS) { wantReset_ = true; wantDiag_ = true; reset(i); }
        return out;
    }

    void handleLine(const std::string& line)
    {
        std::vector<std::string> f; std::string cur;
        for (char c : line) { if (c == '\t') { f.push_back(cur); cur.clear(); } else cur += c; } f.push_back(cur);
        const std::string& c = f[0];
        std::lock_guard<std::mutex> l(mu_);
        if (c == "WELCOME") { }
        else if (c == "AU" && f.size() >= 4) { if (auBuild_.empty() || !auBuilding_) { auBuild_.clear(); auBuilding_ = true; } auBuild_.push_back({f[1], f[2], f[3], f.size() > 4 && f[4] == "1"}); }
        else if (c == "AUEND") { auList_ = auBuild_; auBuild_.clear(); auBuilding_ = false; selAu_ = -1; for (size_t k = 0; k < auList_.size(); ++k) if (auList_[k].id == auId_) selAu_ = (int)k; rebuildViews(); uiDirty_ = true; }
        else if (c == "PCC") { presetCc_ = f.size() > 1 && f[1] == "1"; ccFlash_ = 0; uiDirty_ = true; }
        else if (c == "LOADING") { presetCc_ = false; auReady_ = false; streaming_ = false; status_ = "Loading on the Mac..."; statusDetail_ = ""; uiDirty_ = true; }
        else if (c == "LOADED")
        {
            const bool ok = f.size() > 1 && f[1] == "1";
            if (ok && f.size() > 3 && !f[3].empty())      // the Mac says which instrument it loaded: show it in the list, as when it is loaded from the MPC
            {
                auId_ = f[3]; selAu_ = -1; for (size_t k = 0; k < auList_.size(); ++k) if (auList_[k].id == auId_) selAu_ = (int)k;
                const int p = selPos(); if (p >= 0) { auPage_ = p / 8; qSet(P_ROWSEL, (float)(p % 8)); syncStars(); }
            }
            if (ok) { auName_ = f.size() > 2 ? f[2] : ""; status_ = "Connected"; statusDetail_ = macName_ + " " + macAddr_; auReady_ = true; needResync_ = true; streaming_ = true; resetStats(); }
            else { auName_.clear(); status_ = "Load failed"; statusDetail_ = f.size() > 2 ? f[2] : std::string("unknown"); auReady_ = false; streaming_ = false; }
            uiDirty_ = true;
        }
        else if (c == "PRESETS") { presets_.clear(); presetFav_.clear(); }
        else if (c == "PN" && f.size() >= 3) { presets_.push_back(f[2]); presetFav_.push_back(f.size() > 3 && f[3] == "1"); }
        else if (c == "PEND") { curPreset_ = f.size() > 1 ? atoi(f[1].c_str()) : -1; rebuildViews(); const int p = preSelPos(); prePage_ = p >= 0 ? p / 8 : 0; updateCurRow(); syncStars(); uiDirty_ = true; }
        else if (c == "PARAMS") { meta_.clear(); }
        else if (c == "PM" && f.size() >= 9)
        {
            ParamMeta m; m.name = f[2]; m.minV = (float)atof(f[3].c_str()); m.maxV = (float)atof(f[4].c_str()); m.value = (float)atof(f[5].c_str());
            m.unit = f[6]; m.logScale = f[7] == "1"; m.choices = f[8];
            if (!m.choices.empty()) { int n = 1; for (char ch : m.choices) if (ch == '|') ++n; m.numChoices = n; }
            meta_.push_back(m);
        }
        else if (c == "PMEND") { for (size_t k = 0; k < meta_.size(); ++k) qSet(P_K0 + (int)k, valueToNorm(meta_[k], meta_[k].value), true); uiDirty_ = true; }
        else if (c == "PV" && f.size() >= 3) { size_t k = (size_t)atoi(f[1].c_str()); if (k < meta_.size()) { meta_[k].value = (float)atof(f[2].c_str()); qSet(P_K0 + (int)k, valueToNorm(meta_[k], meta_[k].value), true); } }
        else if (c == "PVEND") { uiDirty_ = true; }
        else if (c == "PSEL") { if (f.size() > 2 && f[1] == "1") { curPreset_ = atoi(f[2].c_str()); const int p = preSelPos(); if (p >= 0) prePage_ = p / 8; updateCurRow(); syncStars(); } uiDirty_ = true; }
        else if (c == "ERR" || c == "MSG") { status_ = f.size() > 1 ? f[1] : ""; statusDetail_ = ""; uiDirty_ = true; }
    }

    // queue a parameter value written by the plugin itself (the host is told later, outside the lock)
    void qSet(int idx, float v, bool normalised = false)
    {
        syncing_.store(true); if (normalised) setNormalised(idx, v); else set(idx, v); syncing_.store(false);
        std::lock_guard<std::mutex> l(nqMu_); nq_.push_back(idx);
    }
    void updateCurRow() { int row = 0; const int p = preSelPos(); if (p >= prePage_ * 8 && p < prePage_ * 8 + 8) row = p - prePage_ * 8 + 1; qSet(P_CURROW, (float)row); }
    // ---- views (call with mu_ held): the AU / preset lists as shown, all or favourites only
    int selPos() const { for (size_t p = 0; p < auView_.size(); ++p) if (auView_[p] == selAu_) return (int)p; return -1; }
    int preSelPos() const { for (size_t p = 0; p < preView_.size(); ++p) if (preView_[p] == curPreset_) return (int)p; return -1; }
    void syncStars()
    {
        for (int i = 0; i < 8; ++i)
        {
            size_t pos = size_t(auPage_) * 8 + size_t(i);
            bool on = pos < auView_.size() && auList_[(size_t)auView_[pos]].fav;
            if ((getNormalised(P_STAR0 + i) > 0.5f) != on) qSet(P_STAR0 + i, on ? 1.0f : 0.0f, true);
            pos = size_t(prePage_) * 8 + size_t(i);
            on = pos < preView_.size() && presetFav_[(size_t)preView_[pos]];
            if ((getNormalised(P_PSTAR0 + i) > 0.5f) != on) qSet(P_PSTAR0 + i, on ? 1.0f : 0.0f, true);
        }
    }
    void rebuildViews(bool keepPage = false)
    {
        const int oldAuPage = auPage_, oldPrePage = prePage_;
        const bool fo = getBool(P_FAVONLY), pfo = getBool(P_PFAVONLY);
        auto lower = [](std::string x) { for (auto& ch : x) ch = (char)tolower((unsigned char)ch); return x; };
        auto words = [&](const std::string& q) { std::vector<std::string> w; std::string cur; for (char ch : q + " ") { if (ch == ' ') { if (!cur.empty()) w.push_back(cur); cur.clear(); } else cur += ch; } return w; };
        auto matches = [&](const std::vector<std::string>& w, const std::string& hay) { for (auto& x : w) if (hay.find(x) == std::string::npos) return false; return true; };
        const std::vector<std::string> wa = words(lower(searchAu_)), wp = words(lower(searchPre_));
        auView_.clear(); for (size_t k = 0; k < auList_.size(); ++k) if ((!fo || auList_[k].fav) && matches(wa, lower(auList_[k].name + " " + auList_[k].maker))) auView_.push_back((int)k);
        preView_.clear(); for (size_t k = 0; k < presets_.size(); ++k) if ((!pfo || (k < presetFav_.size() && presetFav_[k])) && matches(wp, lower(presets_[k]))) preView_.push_back((int)k);
        { const int sm = getInt(P_SORT);        // 0 name, 1 maker, 2 favourites first
          std::stable_sort(auView_.begin(), auView_.end(), [&](int a, int b) {
              const AuEntry &x = auList_[(size_t)a], &y = auList_[(size_t)b];
              if (sm == 2 && x.fav != y.fav) return x.fav;
              if (sm == 1) { const std::string mx = lower(x.maker), my = lower(y.maker); if (mx != my) return mx < my; }
              return lower(x.name) < lower(y.name); }); }
        { const int sm = getInt(P_PSORT);       // 0 original order, 1 name, 2 favourites first
          if (sm != 0) std::stable_sort(preView_.begin(), preView_.end(), [&](int a, int b) {
              const bool fa = (size_t)a < presetFav_.size() && presetFav_[(size_t)a], fb = (size_t)b < presetFav_.size() && presetFav_[(size_t)b];
              if (sm == 2 && fa != fb) return fa;
              return sm == 1 ? lower(presets_[(size_t)a]) < lower(presets_[(size_t)b]) : a < b; }); }
        if (selPos() < 0 && !auView_.empty()) selAu_ = auView_[0];
        if (auView_.empty()) selAu_ = -1;
        { const int p = selPos(); if (p >= 0) { auPage_ = p / 8; qSet(P_ROWSEL, (float)(p % 8)); } else auPage_ = 0; }
        { const int maxPg = preView_.empty() ? 0 : ((int)preView_.size() - 1) / 8; const int p = preSelPos(); prePage_ = p >= 0 ? p / 8 : std::min(prePage_, maxPg); }
        if (keepPage)    // a star was toggled: stay on the page the user is looking at (the selection may be on another page)
        {
            const int maxA = auView_.empty() ? 0 : ((int)auView_.size() - 1) / 8, maxP = preView_.empty() ? 0 : ((int)preView_.size() - 1) / 8;
            auPage_ = std::max(0, std::min(oldAuPage, maxA)); prePage_ = std::max(0, std::min(oldPrePage, maxP));
        }
        updateCurRow(); syncStars(); uiDirty_ = true;
    }
    // wheel, Q-Link 13, stars and filters (control thread)
    std::string viewCommand(const std::string& c)
    {
        std::lock_guard<std::mutex> l(mu_);
        if (c == "FILT") { rebuildViews(); return ""; }
        if (c.rfind("KEY:", 0) == 0)
        {
            const int i = atoi(c.c_str() + 4); const int tg = getInt(P_KTARGET); std::string& t = tg == 2 ? saveName_ : (tg == 1 ? searchPre_ : searchAu_); const size_t cap = tg == 2 ? 28 : 20;
            if (i >= P_KEY0 && i < P_KEY0 + 26) { if (t.size() < cap) t += char('a' + (i - P_KEY0)); }
            else if (i >= P_KDIG0 && i < P_KDIG0 + 10) { if (t.size() < cap) t += char('0' + (i - P_KDIG0)); }
            else if (i == P_KSPACE) { if (!t.empty() && t.back() != ' ' && t.size() < cap) t += ' '; }
            else if (i == P_KDEL) { if (!t.empty()) t.pop_back(); }
            else if (i == P_KCLEAR) t.clear();
            resetButton(i); rebuildViews(); return "";
        }
        if (c.rfind("OPEN:", 0) == 0)
        {
            const int k = atoi(c.c_str() + 5); resetButton(P_OPENA + k); qSet(P_KTARGET, k == 0 ? 0.0f : (k == 1 ? 0.5f : 1.0f), true); qSet(P_KOPEN, 1.0f, true); uiDirty_ = true; rebuildViews(); return "";
        }
        if (c == "DONE") { resetButton(P_KDONE); qSet(P_KOPEN, 0.0f, true); uiDirty_ = true; return ""; }
        if (c == "SAVEPRE")
        {
            resetButton(P_KSAVE); uiDirty_ = true;
            if (getInt(P_KTARGET) != 2) return "";
            if (saveName_.empty() || !auReady_) return "";
            qSet(P_KOPEN, 0.0f, true);
            std::string nm = saveName_; nm[0] = (char)toupper((unsigned char)nm[0]); saveName_.clear();
            return "USERSAVE\t" + nm + "\n";
        }
        if (c.rfind("CUR:", 0) == 0)
        {
            const int n = atoi(c.c_str() + 4); if (auView_.empty()) return "";
            int p = selPos(); p = p < 0 ? 0 : std::max(0, std::min((int)auView_.size() - 1, p + n));
            selAu_ = auView_[(size_t)p]; auPage_ = p / 8; qSet(P_ROWSEL, (float)(p % 8)); syncStars(); uiDirty_ = true; return "";
        }
        if (c.rfind("PCUR:", 0) == 0)
        {
            const int n = atoi(c.c_str() + 5); if (presetCc_.load() && n != 0) { ccFlash_ = n > 0 ? 1 : -1; uiDirty_ = true; return "PSTEP\t" + std::to_string(n > 0 ? 1 : -1) + "\n"; } if (preView_.empty()) return "";
            int p = preSelPos(); p = p < 0 ? (n > 0 ? 0 : (int)preView_.size() - 1) : std::max(0, std::min((int)preView_.size() - 1, p + n));
            const int k = preView_[(size_t)p]; if (k == curPreset_) return "";
            curPreset_ = k; prePage_ = p / 8; updateCurRow(); syncStars(); uiDirty_ = true; return "PRESET\t" + std::to_string(k) + "\n";
        }
        if (c.rfind("STAR:", 0) == 0)
        {
            const int i = atoi(c.c_str() + 5); std::string out;
            if (i >= P_STAR0 && i < P_STAR0 + 8)
            {
                const size_t pos = size_t(auPage_) * 8 + size_t(i - P_STAR0);
                if (pos < auView_.size()) { AuEntry& e = auList_[(size_t)auView_[pos]]; e.fav = !e.fav; out = "FAV\t" + e.id + "\t" + (e.fav ? "1" : "0") + "\n"; }
            }
            else if (i >= P_PSTAR0 && i < P_PSTAR0 + 8)
            {
                const size_t pos = size_t(prePage_) * 8 + size_t(i - P_PSTAR0);
                if (pos < preView_.size()) { const int k = preView_[pos]; presetFav_[(size_t)k] = !presetFav_[(size_t)k]; out = "PFAV\t" + std::to_string(k) + "\t" + (presetFav_[(size_t)k] ? "1" : "0") + "\n"; }
            }
            rebuildViews(true); return out;
        }
        return "";
    }
    void resetButton(int i) { qSet(i, 0.0f, true); }
    void flushUi()
    {
        std::vector<int> v; { std::lock_guard<std::mutex> l(nqMu_); v.swap(nq_); }
        std::sort(v.begin(), v.end()); v.erase(std::unique(v.begin(), v.end()), v.end());
        for (int i : v) notifyHostParameterChanged(i);
        if (wantReset_.exchange(false)) resetStats();
        const double t = Discovery::now();
        if (wantDiag_.exchange(false)) { buildDiag(); uiDirty_ = true; }
        if (getBool(P_AUTOREF) && t - lastDiag_ > 1.0) { buildDiag(); uiDirty_ = true; }
        if (uiDirty_.load() && t - lastUi_ > 0.08) { lastUi_ = t; lastDiag_ = std::max(lastDiag_, 0.0); uiDirty_ = false; requestDisplayUpdate(); }
    }

    // ---- diagnostics ----
    void resetStats()
    {
        statBase_ = statN_.load(); baseSent_ = sentTotal_.load(); baseMissed_ = missed_.load(); baseLate_ = late_.load(); baseOver_ = overload_.load();
        macRenderSum_ = 0; macRenderN_ = 0; macRenderMax_ = 0; baseDrop_ = dropN_.load(); baseTx_ = txPkts_.load(); baseRx_ = rxPkts_.load(); baseRxBytes_ = rxBytes_.load(); baseT_ = Discovery::now();
    }
    static float pct(std::vector<float>& v, float p) { if (v.empty()) return 0; std::sort(v.begin(), v.end()); size_t i = (size_t)(p * (float)(v.size() - 1) + 0.5f); return v[i]; }
    void buildDiag()
    {
        const double t = Discovery::now(); lastDiag_ = t;
        const uint32_t total = statN_.load(); const uint32_t cnt = std::min<uint32_t>(std::min<uint32_t>(total - std::min(total, statBase_), kStatN), kStatN);
        std::vector<float> rtt, slack;
        for (uint32_t k = 0; k < cnt; ++k) { uint32_t si = (total - 1 - k) % kStatN; rtt.push_back((float)rtt_[si].load() / 1000.f); slack.push_back(slack_[si].load()); }
        float rAvg = 0; for (float x : rtt) rAvg += x; if (!rtt.empty()) rAvg /= (float)rtt.size();
        float sMin = 1e9f, sAvg = 0; for (float x : slack) { sMin = std::min(sMin, x); sAvg += x; } if (!slack.empty()) sAvg /= (float)slack.size(); else sMin = 0;
        std::vector<float> r2 = rtt; const float r95 = pct(r2, 0.95f), r99 = pct(r2, 0.99f), rMax = r2.empty() ? 0 : r2.back();
        const uint64_t missed = missed_.load() - baseMissed_, late = late_.load() - baseLate_;
        const uint64_t lost = missed > late ? missed - late : 0;
        const uint32_t drops = dropN_.load() - baseDrop_;
        int last10 = 0; { const uint32_t dn = dropN_.load(); for (uint32_t k = 0; k < std::min<uint32_t>(dn, 64); ++k) { uint64_t at = dropAt_[(dn - 1 - k) % 64].load(); if (at + (uint64_t)(10 * sr_) >= playFrame_) ++last10; } }
        const double dt = std::max(0.5, t - baseT_);
        const double up = (double)(txPkts_.load() - baseTx_) / dt, dn = (double)(rxPkts_.load() - baseRx_) / dt;
        const uint64_t nrx = macRenderN_.load();
        const double rUs = nrx ? (double)macRenderSum_.load() / (double)nrx : 0;
        const int bufMs = kBufferMs[std::max(0, std::min(9, getInt(P_BUFFER)))];
        const double blockMs = lastBlock_.load() / sr_ * 1000.0;
        char b[120]; std::vector<std::string> d(10), v(10);
        { std::lock_guard<std::mutex> l(mu_);
          d[0] = connected_.load() ? "Connected" : "Searching..."; v[0] = macName_.empty() ? "" : macName_ + " " + macAddr_;
          d[1] = auName_.empty() ? std::string("none") : auName_; }
        std::snprintf(b, sizeof b, "%d Hz  block %d", (int)sr_, lastBlock_.load()); v[1] = b;
        std::snprintf(b, sizeof b, "%.1f / %.1f / %.1f / %.1f", rAvg, r95, r99, rMax); d[2] = b; std::snprintf(b, sizeof b, "%u packets measured", cnt); v[2] = b;
        std::snprintf(b, sizeof b, "%.1f / %.1f", sMin, sAvg); d[3] = b; std::snprintf(b, sizeof b, "buffer %d ms", bufMs); v[3] = b;
        std::snprintf(b, sizeof b, "%u events / %llu chunks", drops, (unsigned long long)missed); d[4] = b; std::snprintf(b, sizeof b, "late %llu lost %llu last10s %d", (unsigned long long)late, (unsigned long long)lost, last10); v[4] = b;
        std::snprintf(b, sizeof b, "%.0f up / %.0f down", up, dn); d[5] = b; std::snprintf(b, sizeof b, "%.2f Mbit/s", (double)(rxBytes_.load() - baseRxBytes_) * 8.0 / 1e6 / dt); v[5] = b;
        std::snprintf(b, sizeof b, "avg %.0f / max %u", rUs, macRenderMax_.load()); d[6] = b; std::snprintf(b, sizeof b, "packet = %.1f ms  overload %llu", kMaxChunk / sr_ * 1000.0, (unsigned long long)(overload_.load() - baseOver_)); v[6] = b;
        std::snprintf(b, sizeof b, "%d + %.1f = %.0f ms", bufMs, blockMs, bufMs + blockMs); d[7] = b; v[7] = "buffer + host block";
        if (cnt < 100) { d[8] = "Play, then REFRESH"; v[8] = ""; }
        else if (sMin < 0) { std::snprintf(b, sizeof b, "Raise Buffer to %d ms", (int)(r99 + blockMs + 4)); d[8] = b; std::snprintf(b, sizeof b, "late packets, p99 %.0f ms", r99); v[8] = b; }
        else if (sMin > bufMs * 0.6 && bufMs > 6) { d[8] = "Buffer can be lowered"; std::snprintf(b, sizeof b, "margin %.0f ms", sMin); v[8] = b; }
        else { d[8] = "Buffer fits this link"; std::snprintf(b, sizeof b, "margin %.0f ms", sMin); v[8] = b; }
        std::snprintf(b, sizeof b, "%08x", session_); d[9] = b; std::snprintf(b, sizeof b, "%llu chunks sent", (unsigned long long)sentTotal_.load()); v[9] = b;
        std::lock_guard<std::mutex> l(mu_); diag_ = d; diagV_ = v;
    }

    // ----------------------------------------------------------------------------------------------- data
    std::string searchAu_, searchPre_, saveName_;
    struct AuEntry { std::string id, name, maker; bool fav = false; };
    bool staticNames_ = false;
    std::atomic<bool> presetCc_{false}; std::atomic<int> ccFlash_{0};
    std::atomic<bool> wantDiag_{false}, wantReset_{false}, run_{false}, connected_{false}, auReady_{false}, streaming_{false}, needResync_{false}, reconnect_{false}, syncing_{false}, uiDirty_{false};
    std::thread ctrlThr_, rxThr_, txThr_;
    int udpFd_ = -1; sem_t txSem_;
    uint32_t session_ = 0; std::string token_;
    std::mutex mu_, cmdMu_, nqMu_;
    std::vector<std::string> cmdq_; std::vector<int> nq_;
    std::vector<AuEntry> auList_, auBuild_; bool auBuilding_ = false; int auPage_ = 0, selAu_ = -1, prePage_ = 0, curPreset_ = -1;
    std::vector<std::string> presets_, diag_, diagV_; std::vector<ParamMeta> meta_;
    std::vector<char> presetFav_; std::vector<int> auView_, preView_;      // views = positions shown (all, or favourites only)
    std::atomic<int> qlLastS_{kQlSteps / 2}, qlLastP_{kQlSteps / 2};
    std::string auId_, auName_, status_, statusDetail_, macName_, macAddr_;
    double sr_ = 44100.0; std::atomic<double> connectedRate_{0};
    std::atomic<uint32_t> macIp_{0}; std::atomic<uint16_t> macPort_{0};
    double lastUi_ = 0, lastDiag_ = 0;
    // audio-thread state
    float cH_[2][64] = {}; int hp_ = 0, gapN_ = 0, fadeIn_ = 32;     // concealment state (audio thread only)
#ifdef AUB_FX
    float dryL_[kDryRing] = {}, dryR_[kDryRing] = {};                  // input history of the effect (dry path and data sent to the Mac)
#endif
    Chunk ring_[kRing]; TxPkt tx_[kTxSlots]; std::atomic<uint32_t> txHead_{0}, txTail_{0};
    uint32_t nextChunk_ = 0, rdChunk_ = 0; uint64_t playFrame_ = 0; uint16_t evId_ = 0; Hist hist_[kRedundancy]; int histPos_ = 0; bool lastMissed_ = false;
    std::atomic<uint64_t> playPos_{0}; std::atomic<int> lastBlock_{128}, dFrames_{1411};
    std::atomic<uint8_t> dirty_[kMaxSlots];
    // statistics
    std::atomic<uint32_t> rtt_[kStatN], statN_{0}; std::atomic<float> slack_[kStatN];
    std::atomic<uint64_t> sentTotal_{0}, missed_{0}, late_{0}, txPkts_{0}, rxPkts_{0}, rxBytes_{0}, macRenderSum_{0}, macRenderN_{0}, overload_{0};
    std::atomic<uint32_t> macRenderMax_{0}, dropN_{0}; std::atomic<uint64_t> dropAt_[64];
    uint32_t statBase_ = 0, baseDrop_ = 0; uint64_t baseSent_ = 0, baseMissed_ = 0, baseLate_ = 0, baseOver_ = 0, baseTx_ = 0, baseRx_ = 0, baseRxBytes_ = 0; double baseT_ = Discovery::now();
};

} // namespace

MPC_PLUGIN_ENTRY(AuBridge)
