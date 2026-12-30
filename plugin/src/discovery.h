// Finds the Mac app: listens for its UDP beacon (port 47601) and reads an optional Content/bridge-host.txt (manual address).
// One listener thread is shared by all plugin instances of the process.
#pragma once
#include "bridge_proto.h"
#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <map>
#include <mutex>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace bridge {

struct MacInfo { std::string ip, name; uint16_t tcp = kPortControl, udp = kPortData; double seen = 0; bool manual = false; };

class Discovery
{
public:
    static Discovery& get() { static Discovery d; return d; }
    void addRef(const std::string& manualFile)
    {
        std::lock_guard<std::mutex> l(mu_);
        if (refs_++ == 0) { manualFile_ = manualFile; run_ = true; thr_ = std::thread(&Discovery::loop, this); }
    }
    void release()
    {
        { std::lock_guard<std::mutex> l(mu_); if (--refs_ > 0) return; run_ = false; }
        if (thr_.joinable()) thr_.join();
    }
    bool pick(MacInfo& out)
    {
        std::lock_guard<std::mutex> l(mu_);
        const double t = now(); bool have = false;
        for (auto& kv : macs_)
        {
            const MacInfo& m = kv.second;
            if (m.manual) { out = m; return true; }
            if (t - m.seen >= 30.0) continue;
            // a wired (USB network) address beats Wi-Fi: lower and steadier latency
            const bool wired = m.ip.rfind("169.254.", 0) == 0 || m.ip.rfind("10.77.", 0) == 0 || m.ip.rfind("192.168.155.", 0) == 0;
            const bool outWired = have && (out.ip.rfind("169.254.", 0) == 0 || out.ip.rfind("10.77.", 0) == 0 || out.ip.rfind("192.168.155.", 0) == 0);
            if (!have || (wired && !outWired) || (wired == outWired && m.seen > out.seen)) { out = m; have = true; }
        }
        return have;
    }
    static double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
private:
    void readManual()
    {
        if (manualFile_.empty()) return;
        FILE* f = fopen(manualFile_.c_str(), "r");
        std::lock_guard<std::mutex> l(mu_);
        for (auto it = macs_.begin(); it != macs_.end();) { if (it->second.manual) it = macs_.erase(it); else ++it; }
        if (!f) return;
        char buf[256] = {0}; if (!fgets(buf, sizeof buf, f)) buf[0] = 0; fclose(f);
        std::string s = buf; while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back();
        size_t b = 0; while (b < s.size() && isspace((unsigned char)s[b])) ++b; s = s.substr(b);
        if (s.empty() || s[0] == '#') return;
        MacInfo m; m.manual = true; m.seen = now(); m.name = "manual address";
        size_t c = s.find(':');
        if (c != std::string::npos) { m.ip = s.substr(0, c); int p = atoi(s.c_str() + c + 1); if (p > 0 && p < 65536) m.tcp = m.udp = (uint16_t)p; } else m.ip = s;
        macs_["manual"] = m;
    }
    void loop()
    {
        int fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (fd >= 0)
        {
            int one = 1; setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
#ifdef SO_REUSEPORT
            setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof one);
#endif
            sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_ANY); a.sin_port = htons(kPortBeacon);
            if (bind(fd, (sockaddr*)&a, sizeof a) < 0) { close(fd); fd = -1; }
        }
        double lastManual = -10;
        while (run_)
        {
            if (now() - lastManual > 2.0) { readManual(); lastManual = now(); }
            if (fd < 0) { usleep(200000); continue; }
            pollfd p{fd, POLLIN, 0};
            if (poll(&p, 1, 200) <= 0) continue;
            char buf[512]; sockaddr_in src{}; socklen_t sl = sizeof src;
            ssize_t n = recvfrom(fd, buf, sizeof buf - 1, 0, (sockaddr*)&src, &sl);
            if (n <= 0) continue; buf[n] = 0;
            std::string s = buf; std::vector<std::string> f; std::string cur;
            for (char c : s) { if (c == '\t') { f.push_back(cur); cur.clear(); } else cur += c; } f.push_back(cur);
            if (f.size() < 4 || f[0] != kBeaconTag) continue;
            MacInfo m; char ip[64]; inet_ntop(AF_INET, &src.sin_addr, ip, sizeof ip); m.ip = ip; m.name = f[3];
            m.tcp = (uint16_t)atoi(f[1].c_str()); m.udp = (uint16_t)atoi(f[2].c_str()); m.seen = now();
            std::lock_guard<std::mutex> l(mu_); macs_[m.ip] = m;
        }
        if (fd >= 0) close(fd);
    }
    std::mutex mu_; int refs_ = 0; std::atomic<bool> run_{false}; std::thread thr_; std::map<std::string, MacInfo> macs_; std::string manualFile_;
};

} // namespace bridge
