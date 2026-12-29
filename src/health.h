// Health-driven DualSense lightbar for the single-player COD4R image.
#pragma once
#include <windows.h>

class DualSense;

class HealthLight {
public:
    // Called from the input pump, roughly every few milliseconds.
    void Tick(ULONGLONG nowMs, DualSense* pad);

private:
    enum class Mode { Off = 0, Full = 1, Green = 2, Yellow = 3, Orange = 4, Red = 5 };
    struct Sample {
        bool valid = false;
        int hp = 0;
        int maxHp = 0;
    };

    Sample ReadSample();
    void ApplySample(const Sample& sample, ULONGLONG nowMs);
    void Animate(ULONGLONG nowMs, DualSense* pad);

    ULONGLONG nextSampleMs_ = 0;
    ULONGLONG nextAnimMs_ = 0;
    ULONGLONG lastAnimMs_ = 0;
    ULONGLONG breathStartMs_ = 0;
    ULONGLONG redStartMs_ = 0;
    Mode mode_ = Mode::Off;
    bool sampleValid_ = false;
    bool first_ = true;
    float curR_ = 0.0f, curG_ = 0.0f, curB_ = 0.0f;
    int lastR_ = -1, lastG_ = -1, lastB_ = -1;
};
