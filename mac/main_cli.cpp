// Command-line server with the built-in test synth only: network test without audio units, and the Linux test bench.
// usage: aubridge-cli [--delay ms] [--jitter ms] [--loss 0.01] [--loopback] [--state dir] [--seconds N]
#include "builtin_synth.h"
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <unistd.h>

int main(int argc, char** argv)
{
    bridge::ServerOptions o; o.hostName = "AU Bridge CLI"; o.stateDir = "/tmp/aubridge-state"; int seconds = 0;
    for (int i = 1; i < argc; ++i)
    {
        std::string a = argv[i];
        if (a == "--delay" && i + 1 < argc) o.simDelayMs = atoi(argv[++i]);
        else if (a == "--jitter" && i + 1 < argc) o.simJitterMs = atoi(argv[++i]);
        else if (a == "--loss" && i + 1 < argc) o.simLoss = atof(argv[++i]);
        else if (a == "--lossin" && i + 1 < argc) o.simLossIn = atof(argv[++i]);
        else if (a == "--loopback") o.loopbackBeacon = true;
        else if (a == "--state" && i + 1 < argc) o.stateDir = argv[++i];
        else if (a == "--seconds" && i + 1 < argc) seconds = atoi(argv[++i]);
        else if (a == "--autofx" && i + 1 < argc) o.autoLoadFx = argv[++i];
        else if (a == "--port" && i + 1 < argc) o.port = (uint16_t)atoi(argv[++i]);
    }
    o.log = [](const std::string& m) { std::cerr << "[aubridge] " << m << std::endl; };
    bridge::TestHost host; bridge::Server srv(&host, o); std::string err;
    if (!srv.start(err)) { std::cerr << "error: " << err << std::endl; return 1; }
    for (int t = 0; seconds == 0 || t < seconds; ++t)
    {
        sleep(1);
        if (t % 5 == 4) for (auto& s : srv.snapshot()) std::cerr << "[slot " << std::hex << s.session << std::dec << "] " << s.peer << " " << s.au << " chunks=" << s.chunks << " gaps=" << s.gaps << " late=" << s.late << " render avg " << int(s.avgRenderUs) << " us max " << int(s.maxRenderUs) << " us" << std::endl;
    }
    srv.stop(); return 0;
}
