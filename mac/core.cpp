#include "core.h"
#include <arpa/inet.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fcntl.h>
#include <ifaddrs.h>
#include <map>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <random>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <dirent.h>
#include <algorithm>
#include <unordered_map>

namespace bridge {

using Clock = std::chrono::steady_clock;
static double nowSec() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }

struct Server::Queued { Request req; sockaddr_in src; };

struct Server::Slot
{
    uint32_t session = 0;
    std::string token, auId, auName, auMaker, peerIp, status = "connected"; bool fx = false;   // fx: session of the AU Bridge FX plugin
    double sr = 44100;
    int ctrlFd = -1;
    std::mutex sendMu;
    std::mutex backMu; std::shared_ptr<IBackend> backend;
    std::mutex renderMu;                       // held while rendering and while the control thread changes the sound
    std::vector<ParamMeta> meta; std::vector<std::string> presetNames; size_t nativeCount = 0; std::vector<std::string> userNames;
    std::mutex qMu; std::condition_variable qCv; std::deque<Queued> q; bool stopRender = false;
    std::thread renderThr;
    uint64_t expected = 0; bool haveExpected = false; uint16_t lastId = 0;
    std::atomic<uint64_t> chunks{0}, gaps{0}, late{0};
    std::atomic<double> avgRender{0}, maxRender{0}, load{0};
    std::atomic<bool> alive{true}, muted{false}, slot1Off{false};
    struct Extra { std::shared_ptr<IBackend> b; std::string auId, name, maker; bool on = true; };
    std::mutex exMu; std::shared_ptr<Extra> extras[3];      // effect slots 2 to 4 (FX sessions)
};

#ifdef __APPLE__
#include <pthread.h>
#endif
static std::vector<std::string> split(const std::string& s, char sep = '\t')
{
    std::vector<std::string> out; std::string cur;
    for (char c : s) { if (c == sep) { out.push_back(cur); cur.clear(); } else cur += c; }
    out.push_back(cur); return out;
}
static std::string fnum(double v) { char b[64]; std::snprintf(b, sizeof b, "%.9g", v); return b; }
static void setNonBlocking(int fd) { int f = fcntl(fd, F_GETFL, 0); fcntl(fd, F_SETFL, f | O_NONBLOCK); }
static bool fileExists(const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0; }

Server::Server(IHost* host, const ServerOptions& o) : host_(host), o_(o) { signal(SIGPIPE, SIG_IGN); }
Server::~Server() { stop(); }

bool Server::start(std::string& err)
{
    if (!o_.stateDir.empty()) { std::string cmd = "mkdir -p '" + o_.stateDir + "'"; if (system(cmd.c_str()) != 0) {} loadFavs(); loadPresetCc(); }
    tcpFd_ = socket(AF_INET, SOCK_STREAM, 0);
    udpFd_ = socket(AF_INET, SOCK_DGRAM, 0);
    beaconFd_ = socket(AF_INET, SOCK_DGRAM, 0);
    if (tcpFd_ < 0 || udpFd_ < 0 || beaconFd_ < 0) { err = "socket() failed"; return false; }
    int one = 1;
    setsockopt(tcpFd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    setsockopt(udpFd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    setsockopt(beaconFd_, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
    { int tos = 0xB8; setsockopt(udpFd_, IPPROTO_IP, IP_TOS, &tos, sizeof tos); }   // DSCP EF (WMM voice)
#if defined(SO_TRAFFIC_CLASS) && defined(SO_TC_VO)
    { int tc = SO_TC_VO; setsockopt(udpFd_, SOL_SOCKET, SO_TRAFFIC_CLASS, &tc, sizeof tc); }
#endif
    int big = 1 << 20; setsockopt(udpFd_, SOL_SOCKET, SO_RCVBUF, &big, sizeof big); setsockopt(udpFd_, SOL_SOCKET, SO_SNDBUF, &big, sizeof big);
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_ANY); a.sin_port = htons(o_.port);
    if (bind(tcpFd_, (sockaddr*)&a, sizeof a) < 0) { err = "port TCP " + std::to_string(o_.port) + " already in use (is AU Bridge already running?)"; return false; }
    if (bind(udpFd_, (sockaddr*)&a, sizeof a) < 0) { err = "port UDP " + std::to_string(o_.port) + " already in use"; return false; }
    if (listen(tcpFd_, 8) < 0) { err = "listen() failed"; return false; }
    run_ = true;
    threads_.emplace_back(&Server::beaconLoop, this);
    threads_.emplace_back(&Server::acceptLoop, this);
    threads_.emplace_back(&Server::udpLoop, this);
    if (o_.simDelayMs > 0 || o_.simJitterMs > 0 || o_.simLoss > 0) delayThread_ = std::thread(&Server::delayLoop, this);
    log("listening on port " + std::to_string(o_.port) + " (TCP control + UDP audio), beacon on " + std::to_string(kPortBeacon));
    return true;
}

void Server::stop()
{
    if (!run_.exchange(false)) return;
    for (auto& t : threads_) if (t.joinable()) t.join();
    threads_.clear();
    if (delayThread_.joinable()) delayThread_.join();
    std::vector<std::shared_ptr<Slot>> v; { std::lock_guard<std::mutex> l(slotsMu_); v = slots_; }
    for (auto& s : v) { if (s->ctrlFd >= 0) shutdown(s->ctrlFd, SHUT_RDWR); }
    for (int i = 0; i < 100; ++i) { { std::lock_guard<std::mutex> l(slotsMu_); if (slots_.empty()) break; } usleep(50000); }
    if (tcpFd_ >= 0) close(tcpFd_); if (udpFd_ >= 0) close(udpFd_); if (beaconFd_ >= 0) close(beaconFd_);
    tcpFd_ = udpFd_ = beaconFd_ = -1;
}

// ------------------------------------------------------------------------------------------------ beacon
void Server::beaconLoop()
{
    std::string msg = std::string(kBeaconTag) + "\t" + std::to_string(o_.port) + "\t" + std::to_string(o_.port) + "\t" + clean(o_.hostName);
    while (run_)
    {
        // (broadcast address, interface index): each beacon is sent out of its own interface (169.254.x.x networks exist on several ones, e.g. Wi-Fi and USB network)
        std::vector<std::pair<in_addr_t, unsigned>> dests;
        dests.push_back({htonl(INADDR_BROADCAST), 0});
        ifaddrs* ifs = nullptr;
        if (getifaddrs(&ifs) == 0)
        {
            for (ifaddrs* i = ifs; i; i = i->ifa_next)
            {
                if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
                if (!(i->ifa_flags & IFF_UP) || !(i->ifa_flags & IFF_BROADCAST) || (i->ifa_flags & IFF_LOOPBACK)) continue;
                if (!i->ifa_broadaddr) continue;
                dests.push_back({((sockaddr_in*)i->ifa_broadaddr)->sin_addr.s_addr, if_nametoindex(i->ifa_name)});
            }
            freeifaddrs(ifs);
        }
        if (o_.loopbackBeacon) dests.push_back({htonl(INADDR_LOOPBACK), 0});
        for (auto& d : dests)
        {
#if defined(__APPLE__) && defined(IP_BOUND_IF)
            { int idx = (int)d.second; setsockopt(beaconFd_, IPPROTO_IP, IP_BOUND_IF, &idx, sizeof idx); }
#endif
            sockaddr_in to{}; to.sin_family = AF_INET; to.sin_addr.s_addr = d.first; to.sin_port = htons(kPortBeacon);
            sendto(beaconFd_, msg.data(), msg.size(), 0, (sockaddr*)&to, sizeof to);
        }
        for (int i = 0; i < 10 && run_; ++i) usleep(100000);
    }
}

// ------------------------------------------------------------------------------------------------ TCP
void Server::acceptLoop()
{
    while (run_)
    {
        pollfd p{tcpFd_, POLLIN, 0};
        if (poll(&p, 1, 200) <= 0) continue;
        sockaddr_in from{}; socklen_t fl = sizeof from;
        int fd = accept(tcpFd_, (sockaddr*)&from, &fl);
        if (fd < 0) continue;
        int one = 1; setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        auto s = std::make_shared<Slot>();
        s->ctrlFd = fd; char ip[64]; inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip); s->peerIp = ip;
        { std::lock_guard<std::mutex> l(slotsMu_); slots_.push_back(s); }
        std::thread(&Server::clientLoop, this, s, fd).detach();
    }
}

void Server::sendLine(Slot& s, const std::string& line)
{
    std::string m = line + "\n";
    std::lock_guard<std::mutex> l(s.sendMu);
    size_t off = 0;
    while (off < m.size())
    {
        ssize_t k = send(s.ctrlFd, m.data() + off, m.size() - off, 0);
        if (k <= 0) { if (errno == EINTR) continue; return; }
        off += size_t(k);
    }
}

void Server::sendAuList(Slot& s)
{
    std::vector<AuInfo> v = host_->listAUs();
    { std::lock_guard<std::mutex> fl(favMu_); for (auto& a : v) if (a.fx == s.fx) sendLine(s, "AU\t" + clean(a.id) + "\t" + clean(a.name) + "\t" + clean(a.maker) + "\t" + (favAu_.count(a.id) ? "1" : "0")); }
    sendLine(s, "AUEND");
}

// ---- user presets: full instrument states saved by the person, kept on the Mac in <Application Support>/AU Bridge/Presets/<instrument>/<name>.plist
static std::string cleanName(std::string n)
{
    for (char& ch : n) if (!(isalnum((unsigned char)ch) || ch == ' ' || ch == '-' || ch == '_' || ch == '.' || (unsigned char)ch >= 0x80)) ch = '_';
    while (!n.empty() && (n.front() == ' ' || n.front() == '.')) n.erase(n.begin());
    while (!n.empty() && n.back() == ' ') n.pop_back();
    if (n.size() > 40) n.resize(40);
    return n;
}
std::string Server::presetDir(const std::string& auId) const
{
    std::string base = o_.stateDir; size_t p = base.rfind('/'); if (p != std::string::npos) base.resize(p);
    std::string id = auId; for (char& ch : id) if (!isalnum((unsigned char)ch)) ch = '_';
    return base + "/Presets/" + id;
}
std::vector<std::string> Server::userPresets(const std::string& auId)
{
    std::vector<std::string> v; DIR* d = opendir(presetDir(auId).c_str()); if (!d) return v;
    while (dirent* e = readdir(d)) { std::string n = e->d_name; if (n.size() > 6 && n.compare(n.size() - 6, 6, ".plist") == 0) v.push_back(n.substr(0, n.size() - 6)); }
    closedir(d); std::sort(v.begin(), v.end()); return v;
}
bool Server::saveUserPreset(uint32_t session, const std::string& rawName)
{
    std::shared_ptr<Slot> t; { std::lock_guard<std::mutex> l(slotsMu_); for (auto& s : slots_) if (s->session == session && s->alive) t = s; }
    if (!t) return false; const std::string name = cleanName(rawName); if (name.empty()) return false;
    std::shared_ptr<IBackend> b; { std::lock_guard<std::mutex> l(t->backMu); b = t->backend; } if (!b || t->auId.empty()) return false;
    const std::string dir = presetDir(t->auId); { std::string cmd = "mkdir -p '" + dir + "'"; if (system(cmd.c_str()) != 0) return false; }
    bool ok; { std::lock_guard<std::mutex> rl(t->renderMu); ok = b->saveState(dir + "/" + name + ".plist"); }
    log(std::string("user preset '") + name + "' " + (ok ? "saved" : "NOT saved"));
    if (ok) { sendPresetsAndParams(*t, false); }
    return ok;
}
bool Server::deleteUserPreset(const std::string& auId, const std::string& name) { return remove((presetDir(auId) + "/" + cleanName(name) + ".plist").c_str()) == 0; }

void Server::sendPresetsAndParams(Slot& s, bool valuesOnly)
{
    std::shared_ptr<IBackend> b; { std::lock_guard<std::mutex> l(s.backMu); b = s.backend; }
    if (!b) return;
    std::lock_guard<std::mutex> rl(s.renderMu);
    if (valuesOnly)
    {
        for (size_t i = 0; i < s.meta.size(); ++i) sendLine(s, "PV\t" + std::to_string(i) + "\t" + fnum(b->getParam(int(i))));
        sendLine(s, "PVEND");
        return;
    }
    std::vector<std::string> pr = b->presets();
    s.userNames = userPresets(s.auId); s.nativeCount = s.userNames.size();       // nativeCount = how many user presets come first
    { std::vector<std::string> all; for (auto& u : s.userNames) all.push_back("* " + u); all.insert(all.end(), pr.begin(), pr.end()); pr.swap(all); }   // the person's own presets are listed first, marked "* "
    sendLine(s, "PRESETS\t" + std::to_string(pr.size()));
    s.presetNames = pr;
    { std::lock_guard<std::mutex> fl(favMu_); for (size_t i = 0; i < pr.size() && i < 4096; ++i) sendLine(s, "PN\t" + std::to_string(i) + "\t" + clean(pr[i]) + "\t" + (favPre_.count(s.auId + "\t" + pr[i]) ? "1" : "0")); }
    { int cp = b->currentPreset(); sendLine(s, "PEND\t" + std::to_string(cp >= 0 ? cp + (int)s.userNames.size() : cp)); }
    s.meta = b->params(); if ((int)s.meta.size() > kMaxSlots) s.meta.resize(kMaxSlots);
    sendLine(s, "PARAMS\t" + std::to_string(s.meta.size()));
    for (size_t i = 0; i < s.meta.size(); ++i)
    {
        ParamMeta& m = s.meta[i]; m.value = b->getParam(int(i));
        sendLine(s, "PM\t" + std::to_string(i) + "\t" + clean(m.name) + "\t" + fnum(m.minV) + "\t" + fnum(m.maxV) + "\t" + fnum(m.value) + "\t" + clean(m.unit) + "\t" +
                    (m.logScale ? "1" : "0") + "\t" + clean(m.choices));
    }
    sendLine(s, "PMEND");
}

bool Server::loadAu(Slot& s, const std::string& auId, bool restore)
{
    sendLine(s, "LOADING\t" + auId);
    { std::shared_ptr<IBackend> old; { std::lock_guard<std::mutex> l(s.backMu); old = s.backend; s.backend.reset(); } if (old) { old->closeUI(); } }
    std::string err; std::unique_ptr<IBackend> b = host_->create(auId, err);
    if (b && !b->prepare(s.sr, err)) b.reset();
    if (!b) { sendLine(s, "LOADED\t0\t" + clean(err.empty() ? "cannot load" : err)); s.status = "load failed: " + err; log("load failed: " + err); return false; }
    std::string idFile = statePath(s.token) + ".id";
    if (restore && !s.token.empty() && fileExists(statePath(s.token)))
    {
        FILE* f = fopen(idFile.c_str(), "r"); char buf[512] = {0}; if (f) { if (!fgets(buf, sizeof buf, f)) buf[0] = 0; fclose(f); }
        std::string saved = buf; while (!saved.empty() && (saved.back() == '\n' || saved.back() == '\r')) saved.pop_back();
        if (saved == auId) { bool ok = b->loadState(statePath(s.token)); log(std::string("state ") + (ok ? "restored" : "NOT restored") + " for " + s.token); }
    }
    s.auId = auId; s.auName = b->name(); s.auMaker.clear(); if (host_) for (auto& a : host_->listAUs()) if (a.id == auId) { s.auMaker = a.maker; break; }
    { std::lock_guard<std::mutex> l(s.backMu); s.backend = std::shared_ptr<IBackend>(b.release()); }
    s.expected = 0; s.haveExpected = false;
    sendLine(s, "LOADED\t1\t" + clean(s.auName) + "\t" + clean(auId));
    sendPresetsAndParams(s, false);
    { PresetCc pc; sendLine(s, std::string("PCC\t") + (getPresetCc(auId, pc) ? "1" : "0")); }
    s.status = "playing " + s.auName;
    log("session " + std::to_string(s.session) + ": loaded " + s.auName);
    if (autoOpenWindow.load()) { std::shared_ptr<IBackend> bb; { std::lock_guard<std::mutex> l(s.backMu); bb = s.backend; } if (bb) bb->showUI(); }
    return true;
}

void Server::handleLine(const std::shared_ptr<Slot>& sp, const std::string& line)
{
    Slot& s = *sp;
    std::vector<std::string> f = split(line);
    if (f.empty()) return;
    const std::string& c = f[0];
    if (c == "HELLO" && f.size() >= 5)
    {
        s.fx = f.size() >= 6 && f[5] == "fx";
        s.session = (uint32_t)strtoul(f[1].c_str(), nullptr, 16); s.token = f[2]; s.sr = atof(f[3].c_str()); if (s.sr < 8000) s.sr = 44100;
        for (char& ch : s.token) if (!isalnum((unsigned char)ch)) ch = '_';
        if (s.token.size() > 32) s.token.resize(32);
        { std::lock_guard<std::mutex> l(slotsMu_); for (auto& o : slots_) if (o.get() != &s && o->session == s.session && o->alive) { o->alive = false; if (o->ctrlFd >= 0) shutdown(o->ctrlFd, SHUT_RDWR); } }
        sendLine(s, "WELCOME\t" + clean(o_.hostName) + "\t1");
        sendAuList(s);
        if (f[4] != "-" && !f[4].empty()) loadAu(s, f[4], true);
        else if (s.fx && !o_.autoLoadFx.empty()) loadAu(s, o_.autoLoadFx, false);
    }
    else if (c == "LOAD" && f.size() >= 2) { loadAu(s, f[1], false); }
    else if (c == "UNLOAD") { std::shared_ptr<IBackend> old; { std::lock_guard<std::mutex> l(s.backMu); old = s.backend; s.backend.reset(); } if (old) old->closeUI(); s.status = "no instrument"; sendLine(s, "LOADED\t0\t"); }
    else if (c == "RESCAN") { sendAuList(s); }
    else if (c == "FAV" && f.size() >= 3) { std::lock_guard<std::mutex> fl(favMu_); if (f[2] == "1") favAu_.insert(f[1]); else favAu_.erase(f[1]); saveFavsLocked(); }
    else if (c == "PFAV" && f.size() >= 3)
    {
        const size_t k = (size_t)atoi(f[1].c_str());
        if (k < s.presetNames.size()) { std::lock_guard<std::mutex> fl(favMu_); const std::string key = s.auId + "\t" + s.presetNames[k]; if (f[2] == "1") favPre_.insert(key); else favPre_.erase(key); saveFavsLocked(); }
    }
    else if (c == "PSTEP" && f.size() >= 2)
    {
        PresetCc pc; if (!getPresetCc(s.auId, pc)) return;
        std::shared_ptr<IBackend> b; { std::lock_guard<std::mutex> l(s.backMu); b = s.backend; }
        if (b) { const uint8_t st = (uint8_t)(0xB0 | (pc.ch & 15)), cc = (uint8_t)((atoi(f[1].c_str()) > 0 ? pc.next : pc.prev) & 127);
                 b->midi(st, cc, 127, 0);
                 std::thread([this, sp, b, st, cc, pc] { if (pc.pulse) { usleep(30000); b->midi(st, cc, 0, 0); } usleep(250000); if (sp->alive) sendPresetsAndParams(*sp, true); }).detach(); }
    }
    else if (c == "PRESET" && f.size() >= 2)
    {
        std::shared_ptr<IBackend> b; { std::lock_guard<std::mutex> l(s.backMu); b = s.backend; }
        if (b) { bool ok; const size_t k = (size_t)atoi(f[1].c_str());
                 if (k < s.userNames.size()) { std::lock_guard<std::mutex> rl(s.renderMu); ok = b->loadState(presetDir(s.auId) + "/" + s.userNames[k] + ".plist"); }
                 else { std::lock_guard<std::mutex> rl(s.renderMu); ok = b->selectPreset((int)(k - s.userNames.size())); }
                 sendLine(s, std::string("PSEL\t") + (ok ? "1" : "0") + "\t" + f[1]);
                 sendPresetsAndParams(s, false);
                 if (!s.token.empty()) { std::lock_guard<std::mutex> rl(s.renderMu); if (b->saveState(statePath(s.token))) { FILE* fo = fopen((statePath(s.token) + ".id").c_str(), "w"); if (fo) { fputs(s.auId.c_str(), fo); fclose(fo); } } } }
    }
    else if (c == "USERSAVE" && f.size() >= 2) { saveUserPreset(s.session, f[1]); }
    else if (c == "REFRESH") { sendPresetsAndParams(sp.operator*(), true); }
    else if (c == "SAVE")
    {
        std::shared_ptr<IBackend> b; { std::lock_guard<std::mutex> l(s.backMu); b = s.backend; }
        if (b && !s.token.empty())
        {
            std::lock_guard<std::mutex> rl(s.renderMu);
            bool ok = b->saveState(statePath(s.token));
            if (ok) { FILE* fo = fopen((statePath(s.token) + ".id").c_str(), "w"); if (fo) { fputs(s.auId.c_str(), fo); fclose(fo); } }
            sendLine(s, std::string("SAVED\t") + (ok ? "1" : "0"));
        }
    }
    else if (c == "SHOWUI") { std::shared_ptr<IBackend> b; { std::lock_guard<std::mutex> l(s.backMu); b = s.backend; } if (b) b->showUI(); }
    else if (c == "PING") { sendLine(s, "PONG"); }
}

void Server::clientLoop(std::shared_ptr<Slot> s, int fd)
{
    s->renderThr = std::thread(&Server::renderLoop, this, s);
    std::string buf; char tmp[4096];
    while (run_ && s->alive)
    {
        pollfd p{fd, POLLIN, 0};
        int r = poll(&p, 1, 300);
        if (r < 0 && errno != EINTR) break;
        if (r <= 0) continue;
        ssize_t k = recv(fd, tmp, sizeof tmp, 0);
        if (k <= 0) break;
        buf.append(tmp, size_t(k));
        size_t nl;
        while ((nl = buf.find('\n')) != std::string::npos)
        {
            std::string line = buf.substr(0, nl); buf.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty()) handleLine(s, line);
        }
        if (buf.size() > 1 << 20) break;
    }
    log("session " + std::to_string(s->session) + " disconnected (" + s->peerIp + ")");
    s->alive = false;
    { std::lock_guard<std::mutex> l(s->qMu); s->stopRender = true; } s->qCv.notify_all();
    if (s->renderThr.joinable()) s->renderThr.join();
    std::shared_ptr<IBackend> b; { std::lock_guard<std::mutex> l(s->backMu); b = s->backend; s->backend.reset(); }
    if (b) { if (!s->token.empty()) { std::lock_guard<std::mutex> rl(s->renderMu); if (b->saveState(statePath(s->token))) { FILE* fo = fopen((statePath(s->token) + ".id").c_str(), "w"); if (fo) { fputs(s->auId.c_str(), fo); fclose(fo); } } } b->closeUI(); b.reset(); }
    close(fd);
    { std::lock_guard<std::mutex> l(slotsMu_); for (size_t i = 0; i < slots_.size(); ++i) if (slots_[i] == s) { slots_.erase(slots_.begin() + long(i)); break; } }
}

// ------------------------------------------------------------------------------------------------ UDP
void Server::udpLoop()
{
#ifdef __APPLE__
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
    std::vector<uint8_t> buf(4096); std::mt19937 rngIn(777);
    while (run_)
    {
        pollfd p{udpFd_, POLLIN, 0};
        if (poll(&p, 1, 100) <= 0) continue;
        for (int burst = 0; burst < 64; ++burst)
        {
            sockaddr_in src{}; socklen_t sl = sizeof src;
            ssize_t n = recvfrom(udpFd_, buf.data(), buf.size(), MSG_DONTWAIT, (sockaddr*)&src, &sl);
            if (n <= 0) break;
            Queued q; if (!decodeRequest(buf.data(), size_t(n), q.req)) continue;
            if (o_.simLossIn > 0 && std::uniform_real_distribution<double>(0, 1)(rngIn) < o_.simLossIn) continue;
            q.src = src; reqCount_++;
            std::shared_ptr<Slot> target;
            { std::lock_guard<std::mutex> l(slotsMu_); for (auto& s : slots_) if (s->session == q.req.session && s->alive) { target = s; break; } }
            if (!target) continue;
            { std::lock_guard<std::mutex> l(target->qMu); if (target->q.size() < 512) target->q.push_back(std::move(q)); }
            target->qCv.notify_one();
        }
    }
}

void Server::sendUdp(Slot& s, const uint8_t* data, size_t len)
{
    (void)s; (void)data; (void)len;
}

void Server::renderLoop(std::shared_ptr<Slot> sp)
{
#ifdef __APPLE__
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
    Slot& s = *sp;
    std::vector<float> L(kMaxChunk), R(kMaxChunk), inter(kMaxChunk * 2), inL(kMaxChunk, 0.f), inR(kMaxChunk, 0.f), zeros(kMaxChunk, 0.f), L2(kMaxChunk), R2(kMaxChunk);
    std::vector<uint8_t> out(kMaxResponseBytes);
    std::mt19937 rng(12345);
    while (true)
    {
        Queued q;
        {
            std::unique_lock<std::mutex> l(s.qMu);
            s.qCv.wait(l, [&] { return s.stopRender || !s.q.empty(); });
            if (s.stopRender) return;
            q = std::move(s.q.front()); s.q.pop_front();
        }
        std::shared_ptr<IBackend> b; { std::lock_guard<std::mutex> l(s.backMu); b = s.backend; }
        if (!b) continue;
        const Request& r = q.req;
        std::lock_guard<std::mutex> rl(s.renderMu);
        const double t0 = nowSec();
        if (!s.haveExpected) { s.expected = r.startFrame; s.haveExpected = true; }
        if (r.startFrame < s.expected) { s.late++; continue; }               // duplicate or reordered: already rendered
        if (r.startFrame > s.expected)
        {
            uint64_t gap = r.startFrame - s.expected;
            s.gaps++;
            if (gap <= 16384) { while (s.expected < r.startFrame) { int n = (int)std::min<uint64_t>(kMaxChunk, r.startFrame - s.expected); b->renderFx(zeros.data(), zeros.data(), L.data(), R.data(), n, s.expected, r.tempo); s.expected += (uint64_t)n; } }
            else s.expected = r.startFrame;
        }
        for (int i = 0; i < r.nEvents; ++i)
        {
            const Event& e = r.ev[i];
            if ((int16_t)(uint16_t)(e.id - s.lastId) <= 0) continue;
            s.lastId = e.id;
            if (e.kind == kEvMidi) b->midi(e.b0, e.b1, e.b2, std::min<int>(e.offset, r.nFrames > 0 ? r.nFrames - 1 : 0));
            else if (e.kind == kEvParam)
            {
                int slot = e.b0;
                if (slot >= 0 && slot < (int)s.meta.size()) b->setParam(slot, normToValue(s.meta[(size_t)slot], e.value));
            }
        }
        if (s.fx)
        {
            if (r.hasAudio) for (int i = 0; i < r.nFrames; ++i) { inL[(size_t)i] = r.in[size_t(i) * 2]; inR[(size_t)i] = r.in[size_t(i) * 2 + 1]; }
            else { std::fill(inL.begin(), inL.end(), 0.f); std::fill(inR.begin(), inR.end(), 0.f); }
            if (s.slot1Off.load(std::memory_order_relaxed)) { for (int i = 0; i < r.nFrames; ++i) { L[(size_t)i] = inL[(size_t)i]; R[(size_t)i] = inR[(size_t)i]; } }      // slot 1 off: bypass
            else b->renderFx(inL.data(), inR.data(), L.data(), R.data(), r.nFrames, r.startFrame, r.tempo);
        }
        else if (s.slot1Off.load(std::memory_order_relaxed)) { std::fill(L.begin(), L.begin() + r.nFrames, 0.f); std::fill(R.begin(), R.begin() + r.nFrames, 0.f); }
        else b->render(L.data(), R.data(), r.nFrames, r.startFrame, r.tempo);
        s.expected = r.startFrame + r.nFrames;
        if (s.fx)
        {
            std::shared_ptr<Slot::Extra> ex[3]; { std::lock_guard<std::mutex> el(s.exMu); for (int k = 0; k < 3; ++k) ex[k] = s.extras[k]; }
            for (int k = 0; k < 3; ++k)
                if (ex[k] && ex[k]->on && ex[k]->b)
                {
                    ex[k]->b->renderFx(L.data(), R.data(), L2.data(), R2.data(), r.nFrames, r.startFrame, r.tempo);
                    std::copy(L2.begin(), L2.begin() + r.nFrames, L.begin()); std::copy(R2.begin(), R2.begin() + r.nFrames, R.begin());
                }
        }
        if (s.muted.load(std::memory_order_relaxed))
        {
            if (s.fx) { for (int i = 0; i < r.nFrames; ++i) { L[(size_t)i] = inL[(size_t)i]; R[(size_t)i] = inR[(size_t)i]; } }      // bypass
            else { std::fill(L.begin(), L.begin() + r.nFrames, 0.f); std::fill(R.begin(), R.begin() + r.nFrames, 0.f); }
        }
        for (int i = 0; i < r.nFrames; ++i) { inter[size_t(i) * 2] = L[(size_t)i]; inter[size_t(i) * 2 + 1] = R[(size_t)i]; }
        const double us = (nowSec() - t0) * 1e6;
        const double budget = double(r.nFrames) / s.sr * 1e6;
        ResponseHeader h; h.session = r.session; h.chunkId = r.chunkId; h.startFrame = r.startFrame; h.nFrames = r.nFrames; h.echoUs = r.sendUs; h.renderUs = (uint32_t)us;
        if (us > budget) h.flags |= kRespOverload;
        size_t len = encodeResponse(h, inter.data(), out.data(), out.size());
        s.chunks++;
        s.avgRender = s.avgRender * 0.99 + us * 0.01; if (us > s.maxRender) s.maxRender = us; s.load = s.load * 0.99 + (us / budget) * 0.01;
        if (len == 0) continue;
        if (o_.simLoss > 0 && std::uniform_real_distribution<double>(0, 1)(rng) < o_.simLoss) continue;
        if (o_.simDelayMs > 0 || o_.simJitterMs > 0)
        {
            Delayed d; d.due = nowSec() + (o_.simDelayMs + (o_.simJitterMs > 0 ? std::uniform_real_distribution<double>(0, o_.simJitterMs)(rng) : 0)) / 1000.0;
            d.fd = udpFd_; d.data.assign(out.begin(), out.begin() + long(len)); std::memcpy(d.addr, &q.src, sizeof q.src); d.alen = sizeof q.src;
            std::lock_guard<std::mutex> l(dMu_); delayed_.push_back(std::move(d));
        }
        else sendto(udpFd_, out.data(), len, 0, (sockaddr*)&q.src, sizeof q.src);
    }
}

void Server::delayLoop()
{
    while (run_)
    {
        usleep(500);
        std::vector<Delayed> ready;
        {
            std::lock_guard<std::mutex> l(dMu_); double t = nowSec();
            for (size_t i = 0; i < delayed_.size();) { if (delayed_[i].due <= t) { ready.push_back(std::move(delayed_[i])); delayed_.erase(delayed_.begin() + long(i)); } else ++i; }
        }
        for (auto& d : ready) sendto(d.fd, d.data.data(), d.data.size(), 0, (sockaddr*)d.addr, (socklen_t)d.alen);
    }
}

std::vector<SlotInfo> Server::snapshot()
{
    std::vector<SlotInfo> v; std::lock_guard<std::mutex> l(slotsMu_);
    for (auto& s : slots_)
    {
        SlotInfo i; i.session = s->session; i.fx = s->fx; i.peer = s->peerIp; i.au = s->auName; i.auId = s->auId; i.status = s->status; i.chunks = s->chunks; i.gaps = s->gaps; i.late = s->late;
        i.muted = s->muted; i.slot1Off = s->slot1Off; i.token = s->token;
        { std::lock_guard<std::mutex> el(s->exMu); for (int k = 0; k < 3; ++k) { auto& e = s->extras[k]; i.exNames.push_back(e ? e->name : ""); i.exMakers.push_back(e ? e->maker : ""); i.exIds.push_back(e ? e->auId : ""); i.exOn.push_back(e && e->on ? 1 : 0); } }
        i.auMaker = s->auMaker; i.avgRenderUs = s->avgRender; i.maxRenderUs = s->maxRender; i.load = s->load; i.sampleRate = s->sr; v.push_back(i);
    }
    return v;
}

Server::PresetView Server::sessionPresets(uint32_t session)
{
    PresetView v; std::shared_ptr<Slot> t; { std::lock_guard<std::mutex> l(slotsMu_); for (auto& s : slots_) if (s->session == session && s->alive) t = s; }
    if (!t) return v;
    std::shared_ptr<IBackend> b; { std::lock_guard<std::mutex> l(t->backMu); b = t->backend; }
    if (!b) return v;
    std::lock_guard<std::mutex> rl(t->renderMu);
    const std::vector<std::string> pr = b->presets(); std::vector<std::string> users = userPresets(t->auId);
    for (auto& u : users) v.names.push_back("* " + u);
    v.names.insert(v.names.end(), pr.begin(), pr.end());
    const int cp = b->currentPreset(); v.current = cp >= 0 ? cp + (int)users.size() : -1;
    return v;
}
void Server::selectSessionPreset(uint32_t session, int index)
{
    std::shared_ptr<Slot> t; { std::lock_guard<std::mutex> l(slotsMu_); for (auto& s : slots_) if (s->session == session && s->alive) t = s; }
    if (!t || index < 0) return;
    std::thread([this, t, index] { handleLine(t, "PRESET\t" + std::to_string(index)); }).detach();      // same path as a choice made on the MPC
}
static std::shared_ptr<Server::Slot> findSlot(std::mutex& mu, std::vector<std::shared_ptr<Server::Slot>>& v, uint32_t session)
{ std::lock_guard<std::mutex> l(mu); for (auto& s : v) if (s->session == session && s->alive) return s; return nullptr; }
void Server::loadExtra(uint32_t session, int slot, const std::string& auId)
{
    std::shared_ptr<Slot> t = findSlot(slotsMu_, slots_, session); if (!t || !t->fx || slot < 1 || slot > 3 || auId.empty()) return;
    std::thread([this, t, slot, auId] {
        std::string err; std::unique_ptr<IBackend> b = host_->create(auId, err);
        if (b && !b->prepare(t->sr, err)) b.reset();
        if (!b) { log("effect slot " + std::to_string(slot + 1) + ": cannot load: " + err); return; }
        auto ex = std::make_shared<Slot::Extra>(); ex->name = b->name(); ex->auId = auId;
        for (auto& a : host_->listAUs()) if (a.id == auId) { ex->maker = a.maker; break; }
        ex->b = std::shared_ptr<IBackend>(b.release());
        std::shared_ptr<Slot::Extra> old; { std::lock_guard<std::mutex> el(t->exMu); old = t->extras[slot - 1]; t->extras[slot - 1] = ex; }
        if (old && old->b) old->b->closeUI();
        log("session " + std::to_string(t->session) + ": slot " + std::to_string(slot + 1) + " = " + ex->name);
        if (autoOpenWindow.load()) ex->b->showUI();
    }).detach();
}
void Server::clearExtra(uint32_t session, int slot)
{
    std::shared_ptr<Slot> t = findSlot(slotsMu_, slots_, session); if (!t || slot < 1 || slot > 3) return;
    std::shared_ptr<Slot::Extra> old; { std::lock_guard<std::mutex> el(t->exMu); old = t->extras[slot - 1]; t->extras[slot - 1].reset(); }
    if (old && old->b) old->b->closeUI();
}
void Server::setExtraOn(uint32_t session, int slot, bool on)
{
    std::shared_ptr<Slot> t = findSlot(slotsMu_, slots_, session); if (!t || slot < 1 || slot > 3) return;
    std::lock_guard<std::mutex> el(t->exMu); if (t->extras[slot - 1]) t->extras[slot - 1]->on = on;
}
void Server::showExtraUI(uint32_t session, int slot)
{
    std::shared_ptr<Slot> t = findSlot(slotsMu_, slots_, session); if (!t || slot < 1 || slot > 3) return;
    std::shared_ptr<Slot::Extra> e; { std::lock_guard<std::mutex> el(t->exMu); e = t->extras[slot - 1]; }
    if (e && e->b) e->b->showUI();
}
Server::PresetView Server::slotPresets(uint32_t session, int slot)
{
    if (slot <= 0) return sessionPresets(session);
    PresetView v; std::shared_ptr<Slot> t = findSlot(slotsMu_, slots_, session); if (!t || slot > 3) return v;
    std::shared_ptr<Slot::Extra> e; { std::lock_guard<std::mutex> el(t->exMu); e = t->extras[slot - 1]; }
    if (!e || !e->b) return v;
    v.names = e->b->presets(); v.current = e->b->currentPreset(); return v;
}
void Server::selectSlotPreset(uint32_t session, int slot, int index)
{
    if (slot <= 0) { selectSessionPreset(session, index); return; }
    std::shared_ptr<Slot> t = findSlot(slotsMu_, slots_, session); if (!t || slot > 3 || index < 0) return;
    std::shared_ptr<Slot::Extra> e; { std::lock_guard<std::mutex> el(t->exMu); e = t->extras[slot - 1]; }
    if (e && e->b) { std::lock_guard<std::mutex> rl(t->renderMu); e->b->selectPreset(index); }
}

void Server::setSlot1On(uint32_t session, bool on)
{
    std::lock_guard<std::mutex> l(slotsMu_); for (auto& s : slots_) if (s->session == session) s->slot1Off = !on;
}
void Server::setMuted(uint32_t session, bool muted)
{
    std::lock_guard<std::mutex> l(slotsMu_); for (auto& s : slots_) if (s->session == session) s->muted = muted;
}

void Server::showUI(uint32_t session)
{
    std::shared_ptr<Slot> t; { std::lock_guard<std::mutex> l(slotsMu_); for (auto& s : slots_) if (s->session == session) t = s; }
    if (!t) return; std::shared_ptr<IBackend> b; { std::lock_guard<std::mutex> l(t->backMu); b = t->backend; } if (b) b->showUI();
}


void Server::loadOnSession(uint32_t session, const std::string& auId)
{
    std::shared_ptr<Slot> t; { std::lock_guard<std::mutex> l(slotsMu_); for (auto& s : slots_) if (s->session == session && s->alive) t = s; }
    if (!t || auId.empty()) return;
    std::thread([this, t, auId] { loadAu(*t, auId, false); }).detach();
}
bool Server::isFav(const std::string& auId) { std::lock_guard<std::mutex> l(favMu_); return favAu_.count(auId) != 0; }
void Server::setFav(const std::string& auId, bool on)
{
    { std::lock_guard<std::mutex> l(favMu_); if (on) favAu_.insert(auId); else favAu_.erase(auId); saveFavsLocked(); }
    std::vector<std::shared_ptr<Slot>> v; { std::lock_guard<std::mutex> l(slotsMu_); for (auto& s : slots_) if (s->alive) v.push_back(s); }
    for (auto& s : v) sendAuList(*s);     // the plugin shows the new star at once
}

void Server::loadFavs()
{
    std::lock_guard<std::mutex> l(favMu_); favAu_.clear(); favPre_.clear();
    FILE* f = fopen((o_.stateDir + "/favorites.txt").c_str(), "r"); if (!f) return;
    char buf[1024];
    while (fgets(buf, sizeof buf, f))
    {
        std::string ln = buf; while (!ln.empty() && (ln.back() == '\n' || ln.back() == '\r')) ln.pop_back();
        if (ln.size() > 2 && ln[0] == 'A' && ln[1] == '\t') favAu_.insert(ln.substr(2));
        else if (ln.size() > 2 && ln[0] == 'P' && ln[1] == '\t') favPre_.insert(ln.substr(2));
    }
    fclose(f);
}

void Server::saveFavsLocked()
{
    if (o_.stateDir.empty()) return;
    const std::string path = o_.stateDir + "/favorites.txt", tmp = path + ".new";
    FILE* f = fopen(tmp.c_str(), "w"); if (!f) return;
    for (auto& a : favAu_) fprintf(f, "A\t%s\n", a.c_str());
    for (auto& p : favPre_) fprintf(f, "P\t%s\n", p.c_str());
    fclose(f); rename(tmp.c_str(), path.c_str());
}


bool Server::getPresetCc(const std::string& auId, PresetCc& out)
{
    std::lock_guard<std::mutex> l(favMu_); auto it = presetCc_.find(auId); if (it == presetCc_.end()) return false; out = it->second; return true;
}
void Server::setPresetCc(const std::string& auId, bool on, const PresetCc& c)
{
    { std::lock_guard<std::mutex> l(favMu_); if (on) presetCc_[auId] = c; else presetCc_.erase(auId); savePresetCcLocked(); }
    std::vector<std::shared_ptr<Slot>> v; { std::lock_guard<std::mutex> l(slotsMu_); for (auto& s : slots_) if (s->alive && s->auId == auId) v.push_back(s); }
    for (auto& s : v) sendLine(*s, std::string("PCC\t") + (on ? "1" : "0"));
}
void Server::sendCc(uint32_t session, int cc, int value, int ch)
{
    std::shared_ptr<Slot> t; { std::lock_guard<std::mutex> l(slotsMu_); for (auto& s : slots_) if (s->session == session && s->alive) t = s; }
    if (!t) return;
    std::shared_ptr<IBackend> b; { std::lock_guard<std::mutex> l(t->backMu); b = t->backend; }
    if (b) b->midi((uint8_t)(0xB0 | (ch & 15)), (uint8_t)(cc & 127), (uint8_t)(value & 127), 0);
}
void Server::loadPresetCc()
{
    std::lock_guard<std::mutex> l(favMu_); presetCc_.clear();
    FILE* f = fopen((o_.stateDir + "/presetcc.txt").c_str(), "r"); if (!f) return;
    char buf[1024];
    while (fgets(buf, sizeof buf, f))
    {
        std::string ln = buf; while (!ln.empty() && (ln.back() == '\n' || ln.back() == '\r')) ln.pop_back();
        const size_t a = ln.find('\t'); if (a == std::string::npos) continue;
        PresetCc c; { c.pulse = 1; const int n = sscanf(ln.c_str() + a + 1, "%d\t%d\t%d\t%d", &c.next, &c.prev, &c.ch, &c.pulse); if (n >= 3) presetCc_[ln.substr(0, a)] = c; }
    }
    fclose(f);
}
void Server::savePresetCcLocked()
{
    FILE* f = fopen((o_.stateDir + "/presetcc.txt").c_str(), "w"); if (!f) return;
    for (auto& kv : presetCc_) fprintf(f, "%s\t%d\t%d\t%d\t%d\n", kv.first.c_str(), kv.second.next, kv.second.prev, kv.second.ch, kv.second.pulse);
    fclose(f);
}

} // namespace bridge
