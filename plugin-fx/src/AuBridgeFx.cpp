// AU Bridge FX - MPC insert effect that runs an Audio Unit effect hosted by the "AU Bridge" Mac app.
// Every audio block is cut in chunks of <= 128 frames; each chunk (with its input audio) goes to the Mac in one UDP packet, the Mac
// renders it through the Audio Unit and answers with the processed audio. The plugin is the clock. Output = the processed audio
// that came back "Buffer" ms after it was sent; the dry signal is delayed by the same time, so that Mix stays phase aligned.
// Prototype 0.1.0 (one effect slot). SPDX-License-Identifier: GPL-3.0-or-later
#include "mpc_plugin.h"
#include "bridge_proto.h"
#include "discovery.h"

#include <algorithm>
#include <arpa/inet.h>
#include <chrono>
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
    P_MIX = 0, P_OUTPUT, P_BUFFER, P_LATCOMP,
    P_STATUS, P_LOADED,
    P_DIAG0,                       // 4 text lines
    P_REFRESH = P_DIAG0 + 4, P_RESETSTATS, P_AUTOREF, P_SHOWUI,
    P_K0,                          // 16 knobs = the first 16 parameters of the Audio Unit
    P_COUNT = P_K0 + 16
};

constexpr int kSlots = 16;
constexpr int kRing = 1024, kTxSlots = 256, kStatN = 2048, kOwnEvents = 8, kDryRing = 1 << 15;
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

class AuBridgeFx : public mpc::Plugin
{
public:
    AuBridgeFx() : mpc::Plugin(makeInfo())
    {
        addParam(mpc::floatParam("mix", "Mix", 0.0f, 100.0f, 100.0f, "%", 0));
        addParam(mpc::floatParam("output", "Output", -60.0f, 12.0f, 0.0f, "dB", 1));
        addParam(mpc::choiceParam("buffer", "Buffer", {"6 ms", "10 ms", "16 ms", "24 ms", "32 ms", "48 ms", "64 ms", "96 ms", "128 ms", "192 ms"}, 1));
        addParam(mpc::choiceParam("latcomp", "Report Latency", {"Off", "On"}, 1));
        addParam(mpc::boolParam("status", "Status", false));
        addParam(mpc::boolParam("loaded", "Loaded", false));
        for (int i = 0; i < 4; ++i) { std::string n = "Diag " + std::to_string(i + 1); addParam(mpc::boolParam(("diag" + std::to_string(i)).c_str(), n.c_str(), false)); }
        addParam(mpc::boolParam("refresh", "Refresh", false));
        addParam(mpc::boolParam("resetstats", "Reset Stats", false));
        addParam(mpc::boolParam("autoref", "Auto Refresh", false));
        addParam(mpc::boolParam("showui", "Open on Mac", false));
        for (int i = 0; i < kSlots; ++i) { std::string n = "Knob " + std::to_string(i + 1); addParam(mpc::floatParam(("k" + std::to_string(i)).c_str(), n.c_str(), 0.0f, 1.0f, 0.5f, "", 3)); }

        staticNames_ = std::getenv("AUBRIDGE_STATIC_NAMES") != nullptr;
        std::random_device rd; std::mt19937_64 g(rd() ^ (uint64_t)nowUs());
        session_ = (uint32_t)(g() | 1u);
        char t[32]; std::snprintf(t, sizeof t, "%016llx", (unsigned long long)g()); token_ = t;
        for (int i = 0; i < kSlots; ++i) dirty_[i].store(0);
        diag_.assign(4, ""); diagV_.assign(4, "");
        std::memset(dryL_, 0, sizeof dryL_); std::memset(dryR_, 0, sizeof dryR_);
        setStatus("Searching for the Mac app...", "same Wi-Fi or USB, app running");
        sem_init(&txSem_, 0, 0);
        udpFd_ = socket(AF_INET, SOCK_DGRAM, 0);
        if (udpFd_ >= 0)
        {
            int tos = 0xB8; setsockopt(udpFd_, IPPROTO_IP, IP_TOS, &tos, sizeof tos);
            int big = 1 << 19; setsockopt(udpFd_, SOL_SOCKET, SO_RCVBUF, &big, sizeof big); setsockopt(udpFd_, SOL_SOCKET, SO_SNDBUF, &big, sizeof big);
            sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_ANY); a.sin_port = 0; bind(udpFd_, (sockaddr*)&a, sizeof a);
        }
        Discovery::get().addRef(mpc::contentPath("bridge-host.txt"));
        run_ = true;
        ctrlThr_ = std::thread(&AuBridgeFx::controlLoop, this);
        rxThr_ = std::thread(&AuBridgeFx::rxLoop, this);
        txThr_ = std::thread(&AuBridgeFx::txLoop, this);
    }

    ~AuBridgeFx() override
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
        mpc::PluginInfo i; i.name = "AU Bridge FX"; i.vendor = "Rafi"; i.uniqueId = MPC_FOURCC('A', 'u', 'B', 'F'); i.version = 100;
        i.isInstrument = false; i.numInputs = 2; i.numOutputs = 2; i.wantsMidi = false; return i;
    }

    // ----------------------------------------------------------------------------------------------- host-facing
    void prepare(double sr, int maxBlock) override
    {
        sr_ = sr > 1000 ? sr : 44100.0; (void)maxBlock;
        applyBuffer();
        if (std::fabs(sr_ - connectedRate_.load()) > 0.5 && connectedRate_.load() > 0) reconnect_ = true;
        needResync_ = true;
    }
    void reset() override { needResync_ = true; }

    void saveExtraState(std::vector<uint8_t>& out) override
    {
        std::string id; { std::lock_guard<std::mutex> l(mu_); id = auId_; }
        out.clear(); out.push_back(1);
        auto putS = [&](const std::string& s) { uint16_t n = (uint16_t)std::min<size_t>(s.size(), 400); out.push_back(uint8_t(n)); out.push_back(uint8_t(n >> 8)); out.insert(out.end(), s.begin(), s.begin() + n); };
        putS(token_); putS(id);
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
        auId_ = id; reconnect_ = true;      // reconnect so that HELLO carries the restored effect and token
    }

    void parameterChanged(int i, float v) override
    {
        if (syncing_.load() || staticNames_) return;        // staticNames_: the build's parameter probe must see plain switches
        if (i >= P_K0 && i < P_K0 + kSlots) { dirty_[i - P_K0].store(1); return; }
        if (i == P_BUFFER || i == P_LATCOMP) { applyBuffer(); needResync_ = true; return; }
        if (i == P_REFRESH) { if (v >= 0.5f) { wantDiag_ = true; qSet(i, 0.0f, true); } return; }
        if (i == P_RESETSTATS) { if (v >= 0.5f) { wantReset_ = true; wantDiag_ = true; qSet(i, 0.0f, true); } return; }
        if (i == P_SHOWUI) { if (v >= 0.5f) { post("SHOWUI"); qSet(i, 0.0f, true); } return; }
    }

    bool dynamicName(int i, std::string& out) override
    {
        if (staticNames_) return false;
        std::lock_guard<std::mutex> l(mu_);
        if (i >= P_K0 && i < P_K0 + kSlots) { size_t k = size_t(i - P_K0); out = k < meta_.size() ? meta_[k].name : "-"; if (out.empty()) out = "-"; return true; }
        if (i >= P_DIAG0 && i < P_DIAG0 + 4) { out = diag_[size_t(i - P_DIAG0)]; return true; }
        if (i == P_STATUS) { out = status_; return true; }
        if (i == P_LOADED) { out = auName_.empty() ? "No effect: use the Mac app" : auName_; return true; }
        return false;
    }

    bool formatValue(int i, float plain, std::string& out) override
    {
        if (staticNames_) return false;
        std::lock_guard<std::mutex> l(mu_);
        if (i >= P_K0 && i < P_K0 + kSlots)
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
        if (i == P_STATUS) { out = statusDetail_; return true; }
        if (i >= P_DIAG0 && i < P_DIAG0 + 4) { out = diagV_[size_t(i - P_DIAG0)]; return true; }
        if (i == P_LOADED) { out = ""; return true; }
        return false;
    }

    // ----------------------------------------------------------------------------------------------- audio thread
    void process(mpc::ProcessContext& ctx) override
    {
        const int F = ctx.numFrames;
        if (F <= 0) return;
        float* outL = ctx.outputs[0]; float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];
        const float* inL = ctx.inputs ? ctx.inputs[0] : outL; const float* inR = (ctx.inputs && ctx.numInputs > 1) ? ctx.inputs[1] : inL;
        lastBlock_.store(F, std::memory_order_relaxed);
        playPos_.store(playFrame_, std::memory_order_relaxed);
        if (needResync_.exchange(false)) { rdChunk_ = nextChunk_; }
        // 1. read the whole input first (the host buffers are usually in place), keep it for the dry path and send it
        for (int i = 0; i < F; ++i) { const size_t k = (size_t)((playFrame_ + (uint64_t)i) & (kDryRing - 1)); dryL_[k] = inL[i]; dryR_[k] = inR[i]; }
        const bool stream = streaming_.load(std::memory_order_acquire);
        if (stream)
        {
            const double bpm = ctx.transport.tempoValid ? ctx.transport.bpm : 120.0;
            for (int pos = 0; pos < F; pos += kMaxChunk)
            {
                const int n = std::min(kMaxChunk, F - pos);
                sendChunk(pos, n, (float)bpm);
            }
        }
        else { for (int h = 0; h < kRedundancy; ++h) hist_[h].n = 0; }
        // 2. output = dry delayed by D, mixed with the processed audio that came back for the same time
        const int64_t D = (int64_t)dFrames_.load(std::memory_order_relaxed);
        const float g = std::pow(10.0f, get(P_OUTPUT) / 20.0f);
        const float mix = std::max(0.0f, std::min(1.0f, get(P_MIX) / 100.0f));
        for (int i = 0; i < F; ++i)
        {
            const int64_t tt = (int64_t)playFrame_ + i - D;
            float wl = 0, wr = 0, dl = 0, dr = 0; bool have = false;
            if (tt >= 0) { const size_t k = (size_t)(tt & (kDryRing - 1)); dl = dryL_[k]; dr = dryR_[k]; }
            if (stream)
            {
                for (;;)
                {
                    if (rdChunk_ >= nextChunk_) break;                      // nothing sent yet for that time
                    Chunk& c = ring_[rdChunk_ % kRing];
                    if (c.id.load(std::memory_order_acquire) != rdChunk_) { rdChunk_++; continue; }   // slot overwritten: skip
                    if (tt < (int64_t)c.start) break;
                    if (tt >= (int64_t)c.start + c.n) { passChunk(c); rdChunk_++; continue; }
                    if (c.st.load(std::memory_order_acquire) == 2) { const int k = (int)(tt - (int64_t)c.start); wl = c.data[k * 2]; wr = c.data[k * 2 + 1]; have = true; }
                    break;
                }
                // loss concealment: a missing stretch repeats the last 64 samples with a fade to silence (128 samples), the return fades in over 32
                if (have)
                {
                    if (gapN_ > 0) { fadeIn_ = 0; gapN_ = 0; }
                    if (fadeIn_ < 32) { const float f = (float)(fadeIn_ + 1) / 33.0f; wl = dl + (wl - dl) * f; wr = dr + (wr - dr) * f; ++fadeIn_; }   // fade from dry to wet
                    cH_[0][hp_] = wl; cH_[1][hp_] = wr; hp_ = (hp_ + 1) & 63;
                }
                else if (gapN_ < 128 && rdChunk_ < nextChunk_)
                {
                    const int idx = (hp_ + (gapN_ & 63)) & 63; const float f = 1.0f - (float)gapN_ / 128.0f;
                    wl = dl + (cH_[0][idx] - dl) * f; wr = dr + (cH_[1][idx] - dr) * f; ++gapN_;
                }
                else { wl = dl; wr = dr; if (gapN_ >= 128) ++gapN_; }           // no processed audio: the dry signal goes through
            }
            else { gapN_ = 0; wl = dl; wr = dr; }                                // not connected or no effect loaded: dry, delayed by the same time
            outL[i] = (dl * (1.0f - mix) + wl * mix) * g; outR[i] = (dr * (1.0f - mix) + wr * mix) * g;
        }
        playFrame_ += (uint64_t)F;
    }

private:
    // ----------------------------------------------------------------------------------------------- chunk sending
    struct Hist { Event ev[kOwnEvents]; int n = 0; };
    void sendChunk(int pos, int n, float bpm)
    {
        Request r; r.session = session_; r.chunkId = nextChunk_; r.startFrame = playFrame_ + (uint64_t)pos; r.nFrames = (uint16_t)n; r.tempo = bpm; r.sendUs = nowUs();
        r.hasAudio = true;
        for (int i = 0; i < n; ++i) { const size_t k = (size_t)((r.startFrame + (uint64_t)i) & (kDryRing - 1)); r.in[i * 2] = dryL_[k]; r.in[i * 2 + 1] = dryR_[k]; }
        Hist cur; int ne = 0;
        for (int i = 0; i < kSlots && ne < kOwnEvents; ++i)
            if (dirty_[i].exchange(0))
            { Event& e = cur.ev[ne++]; e.id = ++evId_; e.kind = kEvParam; e.b0 = (uint8_t)i; e.value = getNormalised(P_K0 + i); e.offset = 0; }
        cur.n = ne;
        int k = 0;
        for (int h = 0; h < kRedundancy; ++h) { const Hist& o = hist_[(histPos_ + h) % kRedundancy]; for (int i = 0; i < o.n && k < kFxEvents - kOwnEvents; ++i) { r.ev[k] = o.ev[i]; r.ev[k].offset = 0; ++k; } }
        for (int i = 0; i < ne; ++i) r.ev[k++] = cur.ev[i];
        r.nEvents = (uint16_t)k;
        hist_[histPos_] = cur; histPos_ = (histPos_ + 1) % kRedundancy;
        Chunk& c = ring_[nextChunk_ % kRing];
        c.st.store(0, std::memory_order_relaxed); c.start = r.startFrame; c.n = (uint16_t)n; c.id.store(nextChunk_, std::memory_order_release); c.st.store(1, std::memory_order_release);
        sentTotal_.fetch_add(1, std::memory_order_relaxed);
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
        if (c.st.compare_exchange_strong(exp, 3)) { missed_.fetch_add(1, std::memory_order_relaxed); lastMissed_ = true; }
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
                rxPkts_.fetch_add(1, std::memory_order_relaxed);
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
    void setStatus(const std::string& s, const std::string& detail = "") { std::lock_guard<std::mutex> l(mu_); if (status_ != s || statusDetail_ != detail) { status_ = s; statusDetail_ = detail; uiDirty_ = true; } }

    void controlLoop()
    {
        std::string buf;
        while (run_)
        {
            MacInfo mac;
            if (!Discovery::get().pick(mac)) { setStatus("Searching for the Mac app...", "same Wi-Fi or USB, app running"); flushUi(); usleep(300000); continue; }
            int fd = connectTimeout(mac.ip, mac.tcp, 1500);
            if (fd < 0) { setStatus("Cannot reach the Mac, retrying", mac.ip + " " + mac.name); flushUi(); usleep(800000); continue; }
            sockaddr_in a{}; inet_pton(AF_INET, mac.ip.c_str(), &a.sin_addr);
            macIp_.store(a.sin_addr.s_addr); macPort_.store(mac.udp); { std::lock_guard<std::mutex> l(mu_); macName_ = mac.name; macAddr_ = mac.ip; }
            connectedRate_.store(sr_); reconnect_ = false;
            std::string id, tok; { std::lock_guard<std::mutex> l(mu_); id = auId_; tok = token_; }
            char hs[64]; std::snprintf(hs, sizeof hs, "%08x", session_);
            sendAll(fd, std::string("HELLO\t") + hs + "\t" + tok + "\t" + std::to_string((int)sr_) + "\t" + (id.empty() ? "-" : id) + "\t" + "fx\n");
            setStatus(isWired(mac.ip) ? "USB LINK" : "WI-FI (USB is better)", mac.name + " " + mac.ip); connected_ = true; uiDirty_ = true; buf.clear();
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
                for (auto& c : cmds) { if (c == "SAVE") sendAll(fd, "SAVE\n"); else if (c == "SHOWUI") sendAll(fd, "SHOWUI\n"); }
                flushUi();
            }
            connected_ = false; streaming_ = false; connectedRate_.store(0);
            { std::lock_guard<std::mutex> l(mu_); meta_.clear(); auName_.clear(); uiDirty_ = true; }
            setStatus("Connection lost, searching...", ""); flushUi();
            close(fd); usleep(400000);
        }
    }

    void handleLine(const std::string& line)
    {
        std::vector<std::string> f; std::string cur;
        for (char c : line) { if (c == '\t') { f.push_back(cur); cur.clear(); } else cur += c; } f.push_back(cur);
        const std::string& c = f[0];
        std::lock_guard<std::mutex> l(mu_);
        if (c == "LOADING") { streaming_ = false; status_ = "Loading on the Mac..."; statusDetail_ = ""; uiDirty_ = true; }
        else if (c == "LOADED")
        {
            const bool ok = f.size() > 1 && f[1] == "1";
            if (ok && f.size() > 3 && !f[3].empty()) auId_ = f[3];
            if (ok) { auName_ = f.size() > 2 ? f[2] : ""; status_ = isWired(macAddr_) ? "USB LINK" : "WI-FI (USB is better)"; statusDetail_ = macName_ + " " + macAddr_; needResync_ = true; streaming_ = true; resetStats(); }
            else { auName_.clear(); status_ = "Load failed"; statusDetail_ = f.size() > 2 ? f[2] : std::string("unknown"); streaming_ = false; }
            uiDirty_ = true;
        }
        else if (c == "PARAMS") { meta_.clear(); }
        else if (c == "PM" && f.size() >= 9)
        {
            if ((int)meta_.size() >= kSlots) return;
            ParamMeta m; m.name = f[2]; m.minV = (float)atof(f[3].c_str()); m.maxV = (float)atof(f[4].c_str()); m.value = (float)atof(f[5].c_str());
            m.unit = f[6]; m.logScale = f[7] == "1"; m.choices = f[8];
            if (!m.choices.empty()) { int n = 1; for (char ch : m.choices) if (ch == '|') ++n; m.numChoices = n; }
            meta_.push_back(m);
        }
        else if (c == "PMEND") { for (size_t k = 0; k < meta_.size(); ++k) qSet(P_K0 + (int)k, valueToNorm(meta_[k], meta_[k].value), true); uiDirty_ = true; }
        else if (c == "PV" && f.size() >= 3) { size_t k = (size_t)atoi(f[1].c_str()); if (k < meta_.size()) { meta_[k].value = (float)atof(f[2].c_str()); qSet(P_K0 + (int)k, valueToNorm(meta_[k], meta_[k].value), true); } }
        else if (c == "PVEND") { uiDirty_ = true; }
        else if (c == "ERR" || c == "MSG") { status_ = f.size() > 1 ? f[1] : ""; statusDetail_ = ""; uiDirty_ = true; }
    }

    // a parameter value written by the plugin itself (the host is told later, outside the lock)
    void qSet(int idx, float v, bool normalised = false)
    {
        syncing_.store(true); if (normalised) setNormalised(idx, v); else set(idx, v); syncing_.store(false);
        std::lock_guard<std::mutex> l(nqMu_); nq_.push_back(idx);
    }
    void flushUi()
    {
        std::vector<int> v; { std::lock_guard<std::mutex> l(nqMu_); v.swap(nq_); }
        std::sort(v.begin(), v.end()); v.erase(std::unique(v.begin(), v.end()), v.end());
        for (int i : v) notifyHostParameterChanged(i);
        if (wantReset_.exchange(false)) resetStats();
        const double t = Discovery::now();
        if (wantDiag_.exchange(false)) { buildDiag(); uiDirty_ = true; }
        if (getBool(P_AUTOREF) && t - lastDiag_ > 1.0) { buildDiag(); uiDirty_ = true; }
        if (uiDirty_.load() && t - lastUi_ > 0.08) { lastUi_ = t; uiDirty_ = false; requestDisplayUpdate(); }
    }

    // ---- diagnostics ----
    void resetStats()
    {
        statBase_ = statN_.load(); baseMissed_ = missed_.load(); baseLate_ = late_.load(); baseOver_ = overload_.load();
        macRenderSum_ = 0; macRenderN_ = 0; macRenderMax_ = 0; baseT_ = Discovery::now();
    }
    static float pct(std::vector<float>& v, float p) { if (v.empty()) return 0; std::sort(v.begin(), v.end()); size_t i = (size_t)(p * (float)(v.size() - 1) + 0.5f); return v[i]; }
    void buildDiag()
    {
        const double t = Discovery::now(); lastDiag_ = t;
        const uint32_t total = statN_.load(); const uint32_t cnt = std::min<uint32_t>(std::min<uint32_t>(total - std::min(total, statBase_), kStatN), kStatN);
        std::vector<float> rtt, slack;
        for (uint32_t k = 0; k < cnt; ++k) { uint32_t si = (total - 1 - k) % kStatN; rtt.push_back((float)rtt_[si].load() / 1000.f); slack.push_back(slack_[si].load()); }
        float rAvg = 0; for (float x : rtt) rAvg += x; if (!rtt.empty()) rAvg /= (float)rtt.size();
        float sMin = 1e9f; for (float x : slack) sMin = std::min(sMin, x); if (slack.empty()) sMin = 0;
        std::vector<float> r2 = rtt; const float r95 = pct(r2, 0.95f), rMax = r2.empty() ? 0 : r2.back();
        const uint64_t missed = missed_.load() - baseMissed_, late = late_.load() - baseLate_;
        const uint64_t lost = missed > late ? missed - late : 0;
        const uint64_t nrx = macRenderN_.load(); const double rUs = nrx ? (double)macRenderSum_.load() / (double)nrx : 0;
        const int bufMs = kBufferMs[std::max(0, std::min(9, getInt(P_BUFFER)))];
        const double blockMs = lastBlock_.load() / sr_ * 1000.0;
        char b[120]; std::vector<std::string> d(4), v(4);
        std::snprintf(b, sizeof b, "RTT %.1f/%.1f/%.1f ms", rAvg, r95, rMax); d[0] = b; std::snprintf(b, sizeof b, "avg / p95 / max, %u packets", cnt); v[0] = b;
        std::snprintf(b, sizeof b, "Margin min %.1f ms", sMin); d[1] = b; std::snprintf(b, sizeof b, "late %llu lost %llu", (unsigned long long)late, (unsigned long long)lost); v[1] = b;
        std::snprintf(b, sizeof b, "Mac render %.0f us", rUs); d[2] = b; std::snprintf(b, sizeof b, "max %u us overload %llu", macRenderMax_.load(), (unsigned long long)(overload_.load() - baseOver_)); v[2] = b;
        std::snprintf(b, sizeof b, "Latency %d + %.1f = %.0f ms", bufMs, blockMs, bufMs + blockMs); d[3] = b;
        if (cnt < 100) v[3] = "Play, then REFRESH";
        else if (sMin < 0) { std::snprintf(b, sizeof b, "raise Buffer to %d ms", (int)(r95 + blockMs + 4)); v[3] = b; }
        else v[3] = "Buffer fits this link";
        std::lock_guard<std::mutex> l(mu_); diag_ = d; diagV_ = v;
    }

    // ----------------------------------------------------------------------------------------------- data
    bool staticNames_ = false;
    std::atomic<bool> wantDiag_{false}, wantReset_{false}, run_{false}, connected_{false}, streaming_{false}, needResync_{false}, reconnect_{false}, syncing_{false}, uiDirty_{false};
    std::thread ctrlThr_, rxThr_, txThr_;
    int udpFd_ = -1; sem_t txSem_;
    uint32_t session_ = 0; std::string token_;
    std::mutex mu_, cmdMu_, nqMu_;
    std::vector<std::string> cmdq_, diag_, diagV_; std::vector<int> nq_; std::vector<ParamMeta> meta_;
    std::string auId_, auName_, status_, statusDetail_, macName_, macAddr_;
    double sr_ = 44100.0; std::atomic<double> connectedRate_{0};
    std::atomic<uint32_t> macIp_{0}; std::atomic<uint16_t> macPort_{0};
    double lastUi_ = 0, lastDiag_ = 0;
    // audio-thread state
    float cH_[2][64] = {}; int hp_ = 0, gapN_ = 0, fadeIn_ = 32;
    float dryL_[kDryRing], dryR_[kDryRing];
    Chunk ring_[kRing]; TxPkt tx_[kTxSlots]; std::atomic<uint32_t> txHead_{0}, txTail_{0};
    uint32_t nextChunk_ = 0, rdChunk_ = 0; uint64_t playFrame_ = 0; uint16_t evId_ = 0; Hist hist_[kRedundancy]; int histPos_ = 0; bool lastMissed_ = false;
    std::atomic<uint64_t> playPos_{0}; std::atomic<int> lastBlock_{128}, dFrames_{1411};
    std::atomic<uint8_t> dirty_[kSlots];
    // statistics
    std::atomic<uint32_t> rtt_[kStatN], statN_{0}; std::atomic<float> slack_[kStatN];
    std::atomic<uint64_t> sentTotal_{0}, missed_{0}, late_{0}, txPkts_{0}, rxPkts_{0}, macRenderSum_{0}, macRenderN_{0}, overload_{0};
    std::atomic<uint32_t> macRenderMax_{0};
    uint32_t statBase_ = 0; uint64_t baseMissed_ = 0, baseLate_ = 0, baseOver_ = 0; double baseT_ = Discovery::now();
};

} // namespace

MPC_PLUGIN_ENTRY(AuBridgeFx)
