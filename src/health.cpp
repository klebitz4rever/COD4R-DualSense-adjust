// Health-driven DualSense lightbar for the single-player COD4R image.
//
// The game is loaded inside the h1-mod process (or, when started directly, is
// the process main image). We only read memory here; the game is never written.
#include "dsh.h"
#include "health.h"
#include <cmath>
#include <cstdint>

namespace {
const double kPi = 3.14159265358979323846;

int ClampInt(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

bool ReadMem(uintptr_t addr, void* out, size_t size) {
    SIZE_T got = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), (LPCVOID)addr, out, size, &got)) return false;
    return got == size;
}

const char* ModeName(int mode) {
    switch (mode) {
        case 1: return "full";
        case 2: return "green";
        case 3: return "yellow";
        case 4: return "orange";
        case 5: return "red";
        default: return "off";
    }
}
}  // namespace

HealthLight::Sample HealthLight::ReadSample() {
    Sample s;
    HMODULE mod = GetModuleHandleW(L"h1_sp64_ship.exe");
    if (!mod) return s;

    const uintptr_t base = (uintptr_t)mod;
    void* player = nullptr;
    if (!ReadMem(base + (uintptr_t)g_cfg.healthGlobalRva, &player, sizeof(player))) return s;

    const uintptr_t p = (uintptr_t)player;
    if (p < 0x10000 || p > 0x00007FFFFFFFFFFFULL) return s;

    int hp = 0;
    int maxHp = 0;
    if (!ReadMem(p + (uintptr_t)g_cfg.healthRva, &hp, sizeof(hp))) return s;
    if (!ReadMem(p + (uintptr_t)g_cfg.healthMaxRva, &maxHp, sizeof(maxHp))) return s;

    // The damage code clamps health to -999 in one path; negative values mean
    // dead/at-death and are mapped to the "off" state by ApplySample.
    if (maxHp < 1 || maxHp > 10000) return s;
    if (hp < -1000 || hp > maxHp + 1000) return s;

    s.valid = true;
    s.hp = hp;
    s.maxHp = maxHp;
    return s;
}

void HealthLight::ApplySample(const Sample& s, ULONGLONG nowMs) {
    Mode newMode = Mode::Off;
    if (s.valid) {
        if (s.hp >= s.maxHp) newMode = Mode::Full;
        else if (s.hp >= g_cfg.healthGreenFrom) newMode = Mode::Green;
        else if (s.hp >= g_cfg.healthYellowFrom) newMode = Mode::Yellow;
        else if (s.hp >= g_cfg.healthOrangeFrom) newMode = Mode::Orange;
        else if (s.hp >= g_cfg.healthRedFrom) newMode = Mode::Red;
    }

    if (first_ || s.valid != sampleValid_ || newMode != mode_) {
        if (s.valid)
            Log("health: hp=%d/%d -> %s", s.hp, s.maxHp, ModeName(static_cast<int>(newMode)));
        else
            Log("health: read failed -> lightbar off");
    }

    if (newMode == Mode::Full && (mode_ != Mode::Full || !sampleValid_))
        breathStartMs_ = nowMs;
    if (newMode == Mode::Red && (mode_ != Mode::Red || !sampleValid_))
        redStartMs_ = nowMs;

    sampleValid_ = s.valid;
    mode_ = newMode;
    first_ = false;
}

void HealthLight::Animate(ULONGLONG nowMs, DualSense* pad) {
    int br = 0, bg = 0, bb = 0;
    bool breathing = false;
    switch (mode_) {
        case Mode::Full:
            br = g_cfg.healthFull.r;
            bg = g_cfg.healthFull.g;
            bb = g_cfg.healthFull.b;
            breathing = true;
            break;
        case Mode::Green:
            br = g_cfg.healthGreen.r;
            bg = g_cfg.healthGreen.g;
            bb = g_cfg.healthGreen.b;
            break;
        case Mode::Yellow:
            br = g_cfg.healthYellow.r;
            bg = g_cfg.healthYellow.g;
            bb = g_cfg.healthYellow.b;
            break;
        case Mode::Orange:
            br = g_cfg.healthOrange.r;
            bg = g_cfg.healthOrange.g;
            bb = g_cfg.healthOrange.b;
            break;
        case Mode::Red:
            br = g_cfg.healthRed.r;
            bg = g_cfg.healthRed.g;
            bb = g_cfg.healthRed.b;
            break;
        case Mode::Off:
        default:
            break;
    }

    float tr = (float)br, tg = (float)bg, tb = (float)bb;
    if (breathing) {
        const int period = ClampInt(g_cfg.healthBreathPeriodMs, 200, 10000);
        const ULONGLONG elapsed = nowMs >= breathStartMs_ ? nowMs - breathStartMs_ : 0;
        const double phase =
            2.0 * kPi * (double)(elapsed % (ULONGLONG)period) / (double)period;
        const double floor = (double)ClampInt(g_cfg.healthBreathMin, 0, 255) / 255.0;
        const double factor = floor + (1.0 - floor) * 0.5 * (1.0 - std::cos(phase));
        tr = (float)(tr * factor);
        tg = (float)(tg * factor);
        tb = (float)(tb * factor);
    }

    // Red state: steady for RedSteadyMs, then RedFlashCount flashes
    // (dark for RedFlashOffMs, red for RedFlashOnMs) and repeat. Pulses are
    // applied without the normal fade so the three flashes stay visible.
    bool redFlash = false;
    if (mode_ == Mode::Red) {
        const int steady = ClampInt(g_cfg.healthRedSteadyMs, 0, 10000);
        const int onMs = ClampInt(g_cfg.healthRedFlashOnMs, 10, 2000);
        const int offMs = ClampInt(g_cfg.healthRedFlashOffMs, 10, 2000);
        const int count = ClampInt(g_cfg.healthRedFlashCount, 0, 20);
        if (count > 0) {
            const ULONGLONG flash = (ULONGLONG)onMs + (ULONGLONG)offMs;
            const ULONGLONG cycle = (ULONGLONG)steady + flash * (ULONGLONG)count;
            const ULONGLONG elapsed = nowMs >= redStartMs_ ? nowMs - redStartMs_ : 0;
            const ULONGLONG t = cycle ? elapsed % cycle : 0;
            if (t >= (ULONGLONG)steady) {
                redFlash = true;
                const ULONGLONG f = t - (ULONGLONG)steady;
                const ULONGLONG phase = f % flash;
                if (phase < (ULONGLONG)offMs) {
                    tr = tg = tb = 0.0f;
                }
            }
        }
    }

    ULONGLONG dt = lastAnimMs_ ? nowMs - lastAnimMs_ : 0;
    if (dt > 2000) dt = 2000;
    lastAnimMs_ = nowMs;

    const int fade = ClampInt(g_cfg.healthFadeMs, 0, 2000);
    const float maxStep =
        (fade <= 0 || redFlash) ? 1.0e9f : 255.0f * (float)dt / (float)fade;
    auto approach = [maxStep](float& cur, float target) {
        const float diff = target - cur;
        if (diff > maxStep) cur += maxStep;
        else if (diff < -maxStep) cur -= maxStep;
        else cur = target;
    };
    approach(curR_, tr);
    approach(curG_, tg);
    approach(curB_, tb);

    const int r = ClampInt((int)(curR_ + 0.5f), 0, 255);
    const int g = ClampInt((int)(curG_ + 0.5f), 0, 255);
    const int b = ClampInt((int)(curB_ + 0.5f), 0, 255);
    if (r != lastR_ || g != lastG_ || b != lastB_) {
        pad->SetLightbar((BYTE)r, (BYTE)g, (BYTE)b);
        lastR_ = r;
        lastG_ = g;
        lastB_ = b;
    }
}

void HealthLight::Tick(ULONGLONG nowMs, DualSense* pad) {
    if (!g_cfg.health || !g_cfg.lightbar || !pad) return;

    const int sampleMs = ClampInt(g_cfg.healthSampleMs, 20, 1000);
    if (nowMs >= nextSampleMs_) {
        if (GetModuleHandleW(L"h1_mp64_ship.exe") != nullptr) {
            // Multiplayer: health offsets are not supported. Do not read the
            // game; just hold the steady green light.
            if (mode_ != Mode::Green || !sampleValid_) {
                Log("health: multiplayer detected -> steady green");
                mode_ = Mode::Green;
                sampleValid_ = true;
                first_ = false;
            }
        } else {
            ApplySample(ReadSample(), nowMs);
        }
        nextSampleMs_ = nowMs + (ULONGLONG)sampleMs;
    }

    const int animMs = ClampInt(g_cfg.healthAnimMs, 10, 250);
    if (nowMs >= nextAnimMs_) {
        Animate(nowMs, pad);
        nextAnimMs_ = nowMs + (ULONGLONG)animMs;
    }
}
