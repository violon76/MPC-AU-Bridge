// Built-in test synthesiser: lets the network link be measured without any audio unit, and drives the Linux test bench.
#pragma once
#include "core.h"
#include <cmath>
#include <cstdio>

namespace bridge {

class TestSynth : public IBackend
{
public:
    std::string name() override { return "Test Synth (network test)"; }
    bool prepare(double sr, std::string&) override { sr_ = sr; return true; }
    void midi(uint8_t b0, uint8_t b1, uint8_t b2, int offset) override { pending_.push_back({b0, b1, b2, offset}); }
    void render(float* L, float* R, int n, uint64_t, double) override
    {
        for (int i = 0; i < n; ++i) { L[i] = R[i] = 0; }
        int cur = 0;
        std::vector<Msg> evs; evs.swap(pending_);
        auto run = [&](int upTo) { for (int i = cur; i < upTo; ++i) { float s = voices(); L[i] = s; R[i] = s; } cur = upTo; };
        for (const Msg& m : evs)
        {
            run(std::min(m.off, n));
            const uint8_t st = m.b0 & 0xF0;
            if (st == 0x90 && m.b2) noteOn(m.b1, m.b2); else if (st == 0x80 || (st == 0x90 && !m.b2)) noteOff(m.b1);
            else if (st == 0xB0 && (m.b1 == 123 || m.b1 == 120)) for (auto& v : v_) if (v.on) v.rel = true;
        }
        run(n);
    }
    std::vector<ParamMeta> params() override
    {
        std::vector<ParamMeta> v; ParamMeta m;
        m = {}; m.name = "Level"; m.minV = 0; m.maxV = 1; m.value = p_[0]; v.push_back(m);
        m = {}; m.name = "Wave"; m.minV = 0; m.maxV = 2; m.value = p_[1]; m.numChoices = 3; m.choices = "Sine|Saw|Square"; v.push_back(m);
        m = {}; m.name = "Attack"; m.unit = "ms"; m.minV = 1; m.maxV = 2000; m.value = p_[2]; m.logScale = true; v.push_back(m);
        m = {}; m.name = "Release"; m.unit = "ms"; m.minV = 5; m.maxV = 5000; m.value = p_[3]; m.logScale = true; v.push_back(m);
        m = {}; m.name = "Cutoff"; m.unit = "Hz"; m.minV = 100; m.maxV = 12000; m.value = p_[4]; m.logScale = true; v.push_back(m);
        return v;
    }
    void setParam(int s, float v) override { if (s >= 0 && s < 5) p_[s] = v; }
    float getParam(int s) override { return s >= 0 && s < 5 ? p_[s] : 0; }
    std::vector<std::string> presets() override { return {"Sine pad", "Saw pluck", "Square lead", "Soft saw"}; }
    int currentPreset() override { return preset_; }
    bool selectPreset(int i) override
    {
        static const float tab[4][5] = {{0.5f, 0, 300, 600, 8000}, {0.5f, 1, 2, 250, 2500}, {0.4f, 2, 5, 120, 5000}, {0.5f, 1, 80, 900, 1200}};
        if (i < 0 || i > 3) return false; for (int k = 0; k < 5; ++k) p_[k] = tab[i][k]; preset_ = i; return true;
    }
    bool saveState(const std::string& path) override { FILE* f = fopen(path.c_str(), "w"); if (!f) return false; for (int k = 0; k < 5; ++k) fprintf(f, "%.9g\n", p_[k]); fprintf(f, "%d\n", preset_); fclose(f); return true; }
    bool loadState(const std::string& path) override { FILE* f = fopen(path.c_str(), "r"); if (!f) return false; for (int k = 0; k < 5; ++k) if (fscanf(f, "%f", &p_[k]) != 1) { fclose(f); return false; } if (fscanf(f, "%d", &preset_) != 1) preset_ = -1; fclose(f); return true; }
private:
    struct Msg { uint8_t b0, b1, b2; int off; };
    struct Voice { bool on = false, rel = false; int note = 0; float vel = 0, env = 0, ph = 0, inc = 0, lp = 0; };
    void noteOn(int n, int vel)
    {
        Voice* t = nullptr; for (auto& v : v_) if (!v.on) { t = &v; break; } if (!t) t = &v_[0];
        t->on = true; t->rel = false; t->note = n; t->vel = vel / 127.f; t->env = 0; t->ph = 0; t->inc = float(440.0 * std::pow(2.0, (n - 69) / 12.0) / sr_);
    }
    void noteOff(int n) { for (auto& v : v_) if (v.on && !v.rel && v.note == n) v.rel = true; }
    float voices()
    {
        float sum = 0;
        const float atk = 1.f / (std::max(1.f, p_[2]) * 0.001f * float(sr_)), rel = 1.f / (std::max(5.f, p_[3]) * 0.001f * float(sr_));
        const float a = std::min(0.99f, 2.f * 3.14159265f * p_[4] / float(sr_));
        for (auto& v : v_)
        {
            if (!v.on) continue;
            if (v.rel) { v.env -= rel; if (v.env <= 0) { v.on = false; continue; } } else if (v.env < 1) v.env = std::min(1.f, v.env + atk);
            v.ph += v.inc; if (v.ph >= 1) v.ph -= 1;
            const int w = int(p_[1] + 0.5f);
            float s = w == 0 ? std::sin(6.2831853f * v.ph) : w == 1 ? 2 * v.ph - 1 : (v.ph < 0.5f ? 1.f : -1.f);
            v.lp += a * (s - v.lp);
            sum += (w == 0 ? s : v.lp) * v.env * v.vel * 0.25f;
        }
        return sum * p_[0];
    }
    double sr_ = 44100; Voice v_[16]; std::vector<Msg> pending_; float p_[5] = {0.5f, 0, 300, 600, 8000}; int preset_ = 0;
};


// Built-in test effect (AU Bridge FX): gain, then a one-pole low-pass. Lets the FX path be measured without any audio unit.
class TestFx : public IBackend
{
public:
    std::string name() override { return "Test FX (network test)"; }
    bool prepare(double sr, std::string&) override { sr_ = sr; return true; }
    void midi(uint8_t, uint8_t, uint8_t, int) override {}
    void render(float* L, float* R, int n, uint64_t, double) override { for (int i = 0; i < n; ++i) L[i] = R[i] = 0; }
    void renderFx(const float* inL, const float* inR, float* L, float* R, int n, uint64_t, double) override
    {
        const float a = std::min(1.0f, 2.f * 3.14159265f * p_[1] / float(sr_));
        for (int i = 0; i < n; ++i) { lpL_ += a * (inL[i] - lpL_); lpR_ += a * (inR[i] - lpR_); L[i] = lpL_ * p_[0]; R[i] = lpR_ * p_[0]; }
    }
    std::vector<ParamMeta> params() override
    {
        std::vector<ParamMeta> v; ParamMeta m;
        m = {}; m.name = "Gain"; m.minV = 0; m.maxV = 2; m.value = p_[0]; v.push_back(m);
        m = {}; m.name = "Cutoff"; m.unit = "Hz"; m.minV = 200; m.maxV = 20000; m.value = p_[1]; m.logScale = true; v.push_back(m);
        return v;
    }
    void setParam(int s, float v) override { if (s >= 0 && s < 2) p_[s] = v; }
    float getParam(int s) override { return s >= 0 && s < 2 ? p_[s] : 0; }
    std::vector<std::string> presets() override { return {"Flat", "Dark"}; }
    int currentPreset() override { return preset_; }
    bool selectPreset(int i) override { if (i == 0) { p_[0] = 1; p_[1] = 20000; } else if (i == 1) { p_[0] = 1; p_[1] = 1500; } else return false; preset_ = i; return true; }
private:
    double sr_ = 44100; float p_[2] = {1.0f, 20000.0f}; float lpL_ = 0, lpR_ = 0; int preset_ = 0;
};

class TestHost : public IHost
{
public:
    std::vector<AuInfo> listAUs() override { { AuInfo a{"builtin:test", "Test Synth (network test)", "AU Bridge"}, b{"builtin:testfx", "Test FX (network test)", "AU Bridge"}; b.fx = true; return {a, b}; } }
    std::unique_ptr<IBackend> create(const std::string& id, std::string& err) override
    {
        if (id == "builtin:test") return std::unique_ptr<IBackend>(new TestSynth());
        if (id == "builtin:testfx") return std::unique_ptr<IBackend>(new TestFx());
        err = "unknown instrument " + id; return nullptr;
    }
};

} // namespace bridge
