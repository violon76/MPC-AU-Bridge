// AU Bridge wire protocol (shared by the MPC plugin and the Mac app). Little-endian everywhere (ARM and x86 Macs/MPCs).
//
//  - Beacon   (UDP broadcast, Mac -> LAN, port 47601, every 1 s): text "MPCAUBRIDGE1\t<tcp port>\t<udp port>\t<host name>"
//  - Control  (TCP, port 47600): text lines, fields separated by TAB, '\n' terminated (see core.cpp / AuBridge.cpp)
//  - Data     (UDP, port 47600 on the Mac): binary packets below, one request per audio chunk (<= 128 frames)
//
// Request  (plugin -> Mac): header, chunkId, startFrame, nFrames, nEvents, nParams, tempo, sendUs, events, params
// Response (Mac -> plugin): header, chunkId, startFrame, nFrames, flags, echoed sendUs, renderUs, float32 L/R interleaved
// MIDI events and parameter changes of the previous kRedundancy chunks are repeated in every request, so that one lost
// packet does not leave a note stuck. Events carry a 16-bit id (wraps); the Mac applies each id once, in order.
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <cmath>
#include <vector>

namespace bridge {

constexpr uint16_t kPortControl = 47600;   // TCP on the Mac
constexpr uint16_t kPortData    = 47600;   // UDP on the Mac
constexpr uint16_t kPortBeacon  = 47601;   // UDP broadcast, received by the plugin
constexpr uint32_t kMagic       = 0x5242414d;   // "MABR"
constexpr int      kMaxChunk    = 128;     // frames per packet (float32 stereo = 1024 bytes: fits one Wi-Fi frame)
constexpr int      kRedundancy  = 3;       // previous chunks repeated in each request
constexpr int      kMaxSlots    = 64;      // knobs exposed to the MPC (4 pages of 16)
constexpr int      kMaxEvents   = 96;      // MIDI events + parameter changes per request
constexpr const char* kBeaconTag = "MPCAUBRIDGE1";

enum PacketType : uint8_t { kRequest = 1, kResponse = 2 };
enum EventKind : uint8_t { kEvMidi = 1, kEvParam = 2 };
enum ResponseFlags : uint16_t { kRespOverload = 1, kRespNoAudio = 2 };

// ---- little-endian writer / reader ------------------------------------------------------------------------------
struct Writer
{
    uint8_t* p; size_t cap, n = 0; bool bad = false;
    Writer(uint8_t* buf, size_t capacity) : p(buf), cap(capacity) {}
    void raw(const void* s, size_t k) { if (n + k > cap) { bad = true; return; } std::memcpy(p + n, s, k); n += k; }
    void u8(uint8_t v) { raw(&v, 1); }
    void u16(uint16_t v) { uint8_t b[2] = {uint8_t(v), uint8_t(v >> 8)}; raw(b, 2); }
    void u32(uint32_t v) { uint8_t b[4] = {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)}; raw(b, 4); }
    void u64(uint64_t v) { u32(uint32_t(v)); u32(uint32_t(v >> 32)); }
    void f32(float v) { uint32_t u; std::memcpy(&u, &v, 4); u32(u); }
};
struct Reader
{
    const uint8_t* p; size_t n, i = 0; bool bad = false;
    Reader(const uint8_t* buf, size_t len) : p(buf), n(len) {}
    bool need(size_t k) { if (i + k > n) { bad = true; return false; } return true; }
    uint8_t u8() { if (!need(1)) return 0; return p[i++]; }
    uint16_t u16() { if (!need(2)) return 0; uint16_t v = uint16_t(p[i] | (p[i + 1] << 8)); i += 2; return v; }
    uint32_t u32() { if (!need(4)) return 0; uint32_t v = uint32_t(p[i]) | (uint32_t(p[i + 1]) << 8) | (uint32_t(p[i + 2]) << 16) | (uint32_t(p[i + 3]) << 24); i += 4; return v; }
    uint64_t u64() { uint64_t lo = u32(); uint64_t hi = u32(); return lo | (hi << 32); }
    float f32() { uint32_t u = u32(); float v; std::memcpy(&v, &u, 4); return v; }
};

struct Event            // one MIDI message or one parameter change inside a request
{
    uint16_t id = 0;    // sequence id (wraps), shared by MIDI and parameter events
    uint8_t  kind = 0;  // EventKind
    uint16_t offset = 0;        // frame inside the chunk it was recorded in
    uint8_t  b0 = 0, b1 = 0, b2 = 0;   // MIDI bytes; for kEvParam b0 = slot
    float    value = 0;         // kEvParam: normalised 0..1
};

struct Request
{
    uint32_t session = 0, chunkId = 0, sendUs = 0;
    uint64_t startFrame = 0;
    uint16_t nFrames = 0;
    float tempo = 120.f;
    uint16_t nEvents = 0;
    Event ev[kMaxEvents];
    bool hasAudio = false;                  // FX version: the input audio of the chunk (interleaved float32 L/R) follows the events
    float in[kMaxChunk * 2];
};

// request layout: magic u32, type u8, ver u8, flags u16 (bit 0: input audio follows the events; FX version), session u32, chunkId u32, startFrame u64, nFrames u16, nEvents u16,
// tempo f32, sendUs u32, then nEvents x (id u16, kind u8, b0 u8, b1 u8, b2 u8, offset u16, value f32) = 12 bytes each,
// then, with flag 1, nFrames x (L f32, R f32)
constexpr size_t kReqHeader = 4 + 1 + 1 + 2 + 4 + 4 + 8 + 2 + 2 + 4 + 4;   // 36
constexpr size_t kEventBytes = 12;
constexpr size_t kMaxRequestBytes = kReqHeader + kMaxEvents * kEventBytes + kMaxChunk * 8;   // the FX plugin sends at most kFxEvents events (fits one UDP frame)
constexpr int    kFxEvents = 16;
constexpr uint16_t kReqFlagAudio = 1;   // in the former pad field of the request header

inline size_t encodeRequest(const Request& r, uint8_t* buf, size_t cap)
{
    Writer w(buf, cap);
    w.u32(kMagic); w.u8(kRequest); w.u8(1); w.u16(r.hasAudio ? kReqFlagAudio : 0); w.u32(r.session); w.u32(r.chunkId); w.u64(r.startFrame);
    w.u16(r.nFrames); w.u16(r.nEvents); w.f32(r.tempo); w.u32(r.sendUs);
    for (int i = 0; i < r.nEvents; ++i)
    {
        const Event& e = r.ev[i];
        w.u16(e.id); w.u8(e.kind); w.u8(e.b0); w.u8(e.b1); w.u8(e.b2); w.u16(e.offset); w.f32(e.value);
    }
    if (r.hasAudio) for (int i = 0; i < r.nFrames * 2; ++i) w.f32(r.in[i]);
    return w.bad ? 0 : w.n;
}
inline bool decodeRequest(const uint8_t* buf, size_t len, Request& r)
{
    Reader rd(buf, len);
    if (rd.u32() != kMagic || rd.u8() != kRequest) return false;
    rd.u8(); const uint16_t flags = rd.u16(); r.hasAudio = (flags & kReqFlagAudio) != 0;
    r.session = rd.u32(); r.chunkId = rd.u32(); r.startFrame = rd.u64(); r.nFrames = rd.u16(); r.nEvents = rd.u16();
    r.tempo = rd.f32(); r.sendUs = rd.u32();
    if (rd.bad || r.nEvents > kMaxEvents || r.nFrames > kMaxChunk) return false;
    for (int i = 0; i < r.nEvents; ++i)
    {
        Event& e = r.ev[i];
        e.id = rd.u16(); e.kind = rd.u8(); e.b0 = rd.u8(); e.b1 = rd.u8(); e.b2 = rd.u8(); e.offset = rd.u16(); e.value = rd.f32();
    }
    if (r.hasAudio) for (int i = 0; i < r.nFrames * 2; ++i) r.in[i] = rd.f32();
    return !rd.bad;
}

// response layout: magic u32, type u8, ver u8, flags u16, session u32, chunkId u32, startFrame u64, nFrames u16, pad u16,
// echoed sendUs u32, renderUs u32, then nFrames x (L f32, R f32)
constexpr size_t kRespHeader = 4 + 1 + 1 + 2 + 4 + 4 + 8 + 2 + 2 + 4 + 4;   // 36
constexpr size_t kMaxResponseBytes = kRespHeader + kMaxChunk * 8;

struct ResponseHeader
{
    uint16_t flags = 0; uint32_t session = 0, chunkId = 0, echoUs = 0, renderUs = 0; uint64_t startFrame = 0; uint16_t nFrames = 0;
};
inline size_t encodeResponse(const ResponseHeader& h, const float* interleaved, uint8_t* buf, size_t cap)
{
    Writer w(buf, cap);
    w.u32(kMagic); w.u8(kResponse); w.u8(1); w.u16(h.flags); w.u32(h.session); w.u32(h.chunkId); w.u64(h.startFrame);
    w.u16(h.nFrames); w.u16(0); w.u32(h.echoUs); w.u32(h.renderUs);
    for (int i = 0; i < h.nFrames * 2; ++i) w.f32(interleaved[i]);
    return w.bad ? 0 : w.n;
}
// decodes the header and copies the audio into out (kMaxChunk*2 floats)
inline bool decodeResponse(const uint8_t* buf, size_t len, ResponseHeader& h, float* out)
{
    Reader rd(buf, len);
    if (rd.u32() != kMagic || rd.u8() != kResponse) return false;
    rd.u8(); h.flags = rd.u16(); h.session = rd.u32(); h.chunkId = rd.u32(); h.startFrame = rd.u64(); h.nFrames = rd.u16(); rd.u16();
    h.echoUs = rd.u32(); h.renderUs = rd.u32();
    if (rd.bad || h.nFrames > kMaxChunk) return false;
    if (len < kRespHeader + size_t(h.nFrames) * 8) return false;
    std::memcpy(out, buf + kRespHeader, size_t(h.nFrames) * 8);   // little-endian floats on both ends
    return true;
}

// ---- parameter mapping shared by both ends (AU value <-> normalised) --------------------------------------------
struct ParamMeta
{
    std::string name, unit;
    float minV = 0, maxV = 1, value = 0;
    bool logScale = false;
    std::string choices;        // '|' separated value strings for indexed parameters (empty = continuous)
    int numChoices = 0;
};
inline float normToValue(const ParamMeta& m, float norm)
{
    if (norm < 0) norm = 0; if (norm > 1) norm = 1;
    if (m.numChoices > 1) return m.minV + float(int(norm * float(m.numChoices - 1) + 0.5f));
    if (m.logScale && m.minV > 0 && m.maxV > m.minV) { float r = m.maxV / m.minV; float e = norm; float v = m.minV; v *= std::pow(r, e); return v; }
    return m.minV + norm * (m.maxV - m.minV);
}
inline float valueToNorm(const ParamMeta& m, float v)
{
    float span = m.maxV - m.minV; if (span == 0) return 0;
    if (m.numChoices > 1) return (v - m.minV) / float(m.numChoices - 1);
    if (m.logScale && m.minV > 0 && m.maxV > m.minV && v > 0) return std::log(v / m.minV) / std::log(m.maxV / m.minV);
    float n = (v - m.minV) / span; return n < 0 ? 0 : (n > 1 ? 1 : n);
}

// ---- text helpers -------------------------------------------------------------------------------------------------
inline std::string clean(std::string s) { for (char& c : s) if (c == '\t' || c == '\n' || c == '\r') c = ' '; return s; }

} // namespace bridge
