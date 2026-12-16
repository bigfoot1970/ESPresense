#pragma once
// Touch pad decisions that need no hardware, kept apart from Touch.cpp so they can be tested on
// the host. Timings mirror ESPHome's esp32_touch binary_sensor with delayed_on/delayed_off filters
// and on_multi_click, so a board moved from ESPHome behaves the same.
#include <cstdint>

// ESP32 (classic) touch channel for a GPIO, or -1 if the pin has none.
inline int8_t touchChannelForPin(int pin) {
    switch (pin) {
        case 4: return 0;
        case 0: return 1;
        case 2: return 2;
        case 15: return 3;
        case 13: return 4;
        case 12: return 5;
        case 14: return 6;
        case 27: return 7;
        case 33: return 8;
        case 32: return 9;
        default: return -1;
    }
}

// ESP32 classic: a finger adds capacitance, so the count drops. Touched below the threshold.
// 0 means no measurement yet (or a failed read), never a touch.
inline bool touchIsTouched(uint16_t raw, uint16_t threshold) { return raw != 0 && raw < threshold; }

// delayed_on / delayed_off: ON once the pad has read touched for onMs without a break, OFF once
// it has read untouched for offMs.
struct TouchDebounce {
    uint32_t onMs = 100, offMs = 50;
    bool state = false;

    // True when state changed.
    bool update(bool touched, uint32_t now) {
        if (!started || touched != raw) {
            raw = touched;
            since = now;
            started = true;
        }
        uint32_t held = now - since;
        if (raw && !state && held >= onMs) {
            state = true;
            return true;
        }
        if (!raw && state && held >= offMs) {
            state = false;
            return true;
        }
        return false;
    }

   private:
    bool started = false, raw = false;
    uint32_t since = 0;
};

enum : uint8_t { TOUCH_CLICK_NONE = 0, TOUCH_CLICK_SHORT = 1, TOUCH_CLICK_LONG = 2 };

// Short and long touch from the debounced state, as two independent ESPHome on_multi_click
// entries:
//   short: ON for at most shortMaxMs, then OFF for at least gapMs (fires gapMs after release)
//   long:  ON for at least longMs (fires while still held, once per press)
// A sequence that breaks its timing (a press between shortMaxMs and longMs, a second tap inside
// gapMs) fires nothing, and that entry ignores input for cooldownMs (ESPHome's invalid_cooldown).
// A new sequence starts only on a press (rising edge).
struct TouchClicks {
    uint32_t shortMaxMs = 400, gapMs = 200, longMs = 500, cooldownMs = 1000;

    // Feed every loop; returns TOUCH_CLICK_* bits for what fired now.
    uint8_t update(bool on, uint32_t now) {
        bool rising = on && !prev, falling = !on && prev;
        prev = on;
        uint8_t fired = 0;

        switch (s.step) {
            case Idle:
                if (rising) s.to(Pressed, now);
                break;
            case Pressed:
                if (falling)
                    s.to(now - s.t <= shortMaxMs ? Released : Invalid, now);
                else if (now - s.t > shortMaxMs)
                    s.to(Invalid, now);
                break;
            case Released:
                if (rising)
                    s.to(Invalid, now);
                else if (now - s.t >= gapMs) {
                    fired |= TOUCH_CLICK_SHORT;
                    s.to(Idle, now);
                }
                break;
            case Invalid:
                if (now - s.t >= cooldownMs) s.to(Idle, now);
                break;
        }

        switch (l.step) {
            case Idle:
                if (rising) l.to(Pressed, now);
                break;
            case Pressed:
                if (falling && now - l.t < longMs)
                    l.to(Invalid, now);
                else if (now - l.t >= longMs) {
                    fired |= TOUCH_CLICK_LONG;
                    l.to(Idle, now);
                }
                break;
            case Released:  // unused for long
                l.to(Idle, now);
                break;
            case Invalid:
                if (now - l.t >= cooldownMs) l.to(Idle, now);
                break;
        }
        return fired;
    }

   private:
    enum Step : uint8_t { Idle, Pressed, Released, Invalid };
    struct Matcher {
        Step step = Idle;
        uint32_t t = 0;
        void to(Step s, uint32_t now) {
            step = s;
            t = now;
        }
    };
    Matcher s, l;
    bool prev = false;
};
