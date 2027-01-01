// AU Bridge, Mac side: portable network core (builds on macOS and Linux). The audio unit hosting itself is behind IBackend
// (au_backend.mm on the Mac, builtin_synth.h for the network test and the Linux test bench).
#pragma once
#include "../proto/bridge_proto.h"
#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <map>
#include <string>
#include <thread>
#include <vector>

namespace bridge {

struct AuInfo { std::string id, name, maker; bool fx = false; };   // fx: an effect unit (AU Bridge FX plugin) instead of an instrument

class IBackend
{
public:
    virtual ~IBackend() {}
    virtual std::string name() = 0;
    virtual bool prepare(double sampleRate, std::string& err) = 0;
    // frames <= kMaxChunk. MIDI is scheduled for the next render() call (offset = frame inside it).
    virtual void midi(uint8_t b0, uint8_t b1, uint8_t b2, int offset) = 0;
    virtual void render(float* left, float* right, int frames, uint64_t sampleTime, double tempo) = 0;
    // FX version: same, with the input audio of the chunk. Instruments ignore the input.
    virtual void renderFx(const float* inL, const float* inR, float* left, float* right, int frames, uint64_t sampleTime, double tempo)
    { (void)inL; (void)inR; render(left, right, frames, sampleTime, tempo); }
    virtual std::vector<ParamMeta> params() = 0;                 // at most kMaxSlots, in slot order
    virtual void setParam(int slot, float auValue) = 0;
    virtual float getParam(int slot) = 0;
    virtual std::vector<std::string> presets() = 0;
    virtual int  currentPreset() { return -1; }
    virtual bool selectPreset(int index) = 0;
    virtual bool saveState(const std::string& path) { (void)path; return false; }
    virtual bool loadState(const std::string& path) { (void)path; return false; }
    virtual void showUI() {}
    virtual void closeUI() {}
};

class IHost
{
public:
    virtual ~IHost() {}
    virtual std::vector<AuInfo> listAUs() = 0;
    virtual std::unique_ptr<IBackend> create(const std::string& id, std::string& err) = 0;   // may block for seconds
};

struct SlotInfo
{
    uint32_t session = 0; bool fx = false; bool muted = false; std::string token, auMaker; std::vector<std::string> exNames, exMakers, exIds; std::vector<char> exOn; bool slot1Off = false;   // exNames: effect slots 2 to 4 of an FX strip ("" = empty)
    std::string peer, au, auId, status; uint64_t chunks = 0, gaps = 0, late = 0; double avgRenderUs = 0, maxRenderUs = 0, load = 0;
    double sampleRate = 0;
};

struct ServerOptions
{
    std::string hostName = "Mac";
    std::string stateDir;           // where <token>.plist states are kept
    bool loopbackBeacon = false;    // also announce on 127.0.0.1 (tests)
    int  simDelayMs = 0, simJitterMs = 0; double simLoss = 0, simLossIn = 0;   // network impairment: responses / requests (test bench only)
    uint16_t port = kPortControl;
    std::string autoLoadFx;         // test bench: effect loaded at once for an FX session that has none (e.g. builtin:testfx)
    std::function<void(const std::string&)> log;
};

class Server
{
public:
    Server(IHost* host, const ServerOptions& o);
    ~Server();
    bool start(std::string& err);
    void stop();
    std::vector<SlotInfo> snapshot();
    void showUI(uint32_t session);
    struct PresetView { std::vector<std::string> names; int current = -1; };       // the session's presets as the MPC lists them (own presets first, marked "* ")
    PresetView sessionPresets(uint32_t session);
    void selectSessionPreset(uint32_t session, int index);
    // effect slots 2 to 4 of an FX session (slot index 1..3; 0 is the plug-in the MPC controls). They run in series after slot 1, on the Mac only.
    void loadExtra(uint32_t session, int slot, const std::string& auId);
    void clearExtra(uint32_t session, int slot);
    void setExtraOn(uint32_t session, int slot, bool on);
    void showExtraUI(uint32_t session, int slot);
    PresetView slotPresets(uint32_t session, int slot);                 // slot 0 = sessionPresets
    void selectSlotPreset(uint32_t session, int slot, int index);
    void setSlot1On(uint32_t session, bool on);        // slot 1 switched off: an effect is bypassed, an instrument is silent
    void setMuted(uint32_t session, bool muted);        // instrument: silence. effect: bypass (the input goes through unchanged)
    void loadOnSession(uint32_t session, const std::string& auId);      // asks the MPC plugin's session to load this instrument (runs on its own thread)
    bool saveUserPreset(uint32_t session, const std::string& name);          // saves the current state of the session's instrument under that name
    std::vector<std::string> userPresets(const std::string& auId);
    bool deleteUserPreset(const std::string& auId, const std::string& name);
    std::string presetDir(const std::string& auId) const;
    bool isFav(const std::string& auId); void setFav(const std::string& auId, bool on);
    struct PresetCc { int next = 100, prev = 101, ch = 0, pulse = 1; };   // pulse: send 127 then 0 (a button that needs a release)                    // ch is 0-based
    bool getPresetCc(const std::string& auId, PresetCc& out);                    // true when the instrument changes presets by MIDI CC
    void setPresetCc(const std::string& auId, bool on, const PresetCc& c);       // saved in <stateDir>/presetcc.txt, told to the plugins at once
    void sendCc(uint32_t session, int cc, int value, int ch);                    // sends one control change to the session's instrument
    uint64_t totalRequests() const { return reqCount_.load(); }
    std::atomic<bool> autoOpenWindow{true};     // open the instrument's own window when an instrument is loaded
    struct Slot;        // opaque, public only so that file-local helpers can name it
private:
    struct Queued;
    void beaconLoop();
    void acceptLoop();
    void udpLoop();
    void clientLoop(std::shared_ptr<Slot> s, int fd);
    void renderLoop(std::shared_ptr<Slot> s);
    void sendLine(Slot& s, const std::string& line);
    void sendAuList(Slot& s);
    void sendPresetsAndParams(Slot& s, bool valuesOnly);
    bool loadAu(Slot& s, const std::string& auId, bool restore);
    void handleLine(const std::shared_ptr<Slot>& s, const std::string& line);
    void sendUdp(Slot& s, const uint8_t* data, size_t len);
    void delayLoop();
    void log(const std::string& m) { if (o_.log) o_.log(m); }
    std::string statePath(const std::string& token) const { return o_.stateDir + "/" + token + ".plist"; }

    IHost* host_; ServerOptions o_;
    std::atomic<bool> run_{false};
    int tcpFd_ = -1, udpFd_ = -1, beaconFd_ = -1;
    std::vector<std::thread> threads_;
    std::mutex slotsMu_; std::vector<std::shared_ptr<Slot>> slots_;
    std::atomic<uint64_t> reqCount_{0};
    // favourites (instruments and presets), kept in <stateDir>/favorites.txt
    std::mutex favMu_; std::set<std::string> favAu_, favPre_;     // favPre_ key: auId + TAB + preset name
    void loadFavs(); void saveFavsLocked();
    std::map<std::string, PresetCc> presetCc_;         // guarded by favMu_
    void loadPresetCc(); void savePresetCcLocked();
    // delayed sending (simulation only)
    struct Delayed { double due; int fd; std::vector<uint8_t> data; uint8_t addr[32]; int alen; };
    std::mutex dMu_; std::vector<Delayed> delayed_; std::thread delayThread_;
};

} // namespace bridge
