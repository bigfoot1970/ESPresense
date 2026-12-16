// CSI motion pipeline (CsiMotionEngine.h on top of ESPectre's core) fed with synthetic HT20 CSI
// at 100 pps: a still room calibrates and reads idle, a moving body (per-subcarrier amplitude
// swinging at ~1.5 Hz) reads motion within the hit filter's delay, and stillness clears it.
#include <cmath>
#include <cstdint>

#include <unity.h>

#include "../../main/CsiMotionEngine.h"

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Feed {
    CsiMotion::Engine engine;
    uint32_t rxTs = 1000000;
    uint32_t pps = 100;
    uint32_t seed = 12345;
    uint32_t evaluations = 0;
    bool sawMotion = false;
    uint32_t holeEvery = 0, n = 0;  // drop 2 of every holeEvery frames (5 -> 60% slot fill)
    CsiMotion::Engine::CalResult lastCal = CsiMotion::Engine::CalResult::None;

    int noise() {  // -1..1
        seed = seed * 1103515245u + 12345u;
        return (int)((seed >> 16) % 3) - 1;
    }

    // One frame: 64 bins of I/Q. moving: each bin's amplitude swings with its own phase.
    void frame(bool moving, bool reset = false) {
        if (holeEvery && (n++ % holeEvery) < 2) {  // reply lost: the slot stays empty
            rxTs += 1000000 / pps;
            return;
        }
        int8_t csi[espectre::HT20_CSI_LEN];
        const double t = rxTs / 1e6;
        for (int k = 0; k < 64; k++) {
            double a = 20.0 + 8.0 * std::sin(k * 0.37);
            if (moving) a *= 1.0 + 0.45 * std::sin(2 * kPi * 1.5 * t + k * 0.9);
            const double th = k * 0.61;
            csi[2 * k] = (int8_t)std::lround(a * std::sin(th) + noise());
            csi[2 * k + 1] = (int8_t)std::lround(a * std::cos(th) + noise());
        }
        if (engine.processFrame(csi, rxTs, rxTs + 300, -50, reset)) evaluations++;
        const auto r = engine.takeCalResult();
        if (r != CsiMotion::Engine::CalResult::None) lastCal = r;
        if (engine.motion()) sawMotion = true;
        rxTs += 1000000 / pps;
    }

    void run(double seconds, bool moving) {
        sawMotion = false;
        for (uint32_t i = 0; i < (uint32_t)(seconds * pps); i++) frame(moving);
    }
};

void test_calibrates_then_detects_motion_and_clears(void) {
    static Feed f;
    TEST_ASSERT_TRUE(f.engine.configure(100));
    f.engine.applyThreshold(0);
    TEST_ASSERT_TRUE(f.engine.calibrating());

    f.run(20, false);  // still room
    TEST_ASSERT_EQUAL_INT((int)CsiMotion::Engine::CalResult::Ok, (int)f.lastCal);
    TEST_ASSERT_FALSE(f.engine.calibrating());
    TEST_ASSERT_TRUE(f.engine.ready());
    TEST_ASSERT_TRUE(f.engine.threshold() > 0);
    TEST_ASSERT_TRUE(f.evaluations >= 70);  // 4/s over 20 s, minus warm-up
    TEST_ASSERT_EQUAL_UINT32(100, f.engine.occupancy());  // every slot filled at 100 pps

    f.run(10, false);
    TEST_ASSERT_FALSE(f.sawMotion);

    f.run(10, true);  // someone moving
    TEST_ASSERT_TRUE(f.sawMotion);
    TEST_ASSERT_TRUE(f.engine.motion());
    TEST_ASSERT_TRUE(f.engine.score() > f.engine.threshold());

    f.run(10, false);  // still again
    TEST_ASSERT_FALSE(f.engine.motion());
}

void test_fixed_threshold_skips_calibration(void) {
    static Feed f;
    TEST_ASSERT_TRUE(f.engine.configure(100));
    f.engine.applyThreshold(0.5f);
    TEST_ASSERT_FALSE(f.engine.calibrating());
    TEST_ASSERT_FLOAT_WITHIN(1e-6, 0.5f, f.engine.threshold());
    f.run(5, false);
    TEST_ASSERT_TRUE(f.engine.ready());
    TEST_ASSERT_FALSE(f.sawMotion);
    TEST_ASSERT_EQUAL_INT((int)CsiMotion::Engine::CalResult::None, (int)f.lastCal);
}

void test_motion_during_calibration_does_not_finish_it(void) {
    static Feed f;
    TEST_ASSERT_TRUE(f.engine.configure(100));
    f.engine.applyThreshold(0);
    f.run(8, true);
    TEST_ASSERT_FALSE(f.engine.motion());  // no motion reported while calibrating
    TEST_ASSERT_TRUE(f.lastCal != CsiMotion::Engine::CalResult::Ok);
}

void test_reset_clears_motion(void) {
    static Feed f;
    TEST_ASSERT_TRUE(f.engine.configure(100));
    f.engine.applyThreshold(0);
    f.run(20, false);
    f.run(10, true);
    TEST_ASSERT_TRUE(f.engine.motion());
    f.frame(true, true);  // format/channel change seen by the capture side
    TEST_ASSERT_FALSE(f.engine.motion());
}

void test_low_rate_configures(void) {
    static Feed f;
    f.pps = 10;
    TEST_ASSERT_TRUE(f.engine.configure(10));
    TEST_ASSERT_EQUAL_UINT32(10, f.engine.windowSlots());
    f.engine.applyThreshold(0.5f);
    f.run(10, false);
    TEST_ASSERT_TRUE(f.engine.ready());
    TEST_ASSERT_EQUAL_UINT32(10, f.engine.occupancy());
}

}  // namespace


void test_low_fill_blocks_default_floor(void) {
    static Feed f;
    f.holeEvery = 5;  // 60% of slots, as seen on Robert's Bedroom
    f.pps = 50;
    TEST_ASSERT_TRUE(f.engine.configure(50));
    f.engine.applyThreshold(0);
    f.run(30, false);
    TEST_ASSERT_TRUE(f.engine.calibrating());
    TEST_ASSERT_FALSE(f.engine.ready());
}

void test_lower_floor_calibrates_at_low_fill(void) {
    static Feed f;
    f.holeEvery = 5;
    f.pps = 50;
    TEST_ASSERT_TRUE(f.engine.configure(50, 50));
    TEST_ASSERT_EQUAL_UINT32(25, f.engine.minValidSlots());
    f.engine.applyThreshold(0);
    f.run(30, false);
    TEST_ASSERT_EQUAL_INT((int)CsiMotion::Engine::CalResult::Ok, (int)f.lastCal);
    TEST_ASSERT_TRUE(f.engine.ready());
    f.run(10, true);
    TEST_ASSERT_TRUE(f.sawMotion);
    f.run(10, false);
    TEST_ASSERT_FALSE(f.engine.motion());
}

void test_hold_keeps_motion_on_then_clears(void) {
    static Feed f;
    TEST_ASSERT_TRUE(f.engine.configure(100));
    f.engine.applyThreshold(0);
    f.run(20, false);
    TEST_ASSERT_EQUAL_INT((int)CsiMotion::Engine::CalResult::Ok, (int)f.lastCal);
    f.engine.setHold(5);
    f.run(4, true);
    TEST_ASSERT_TRUE(f.engine.motion());
    f.run(3, false);  // raw output has cleared by now; the hold keeps it on
    TEST_ASSERT_TRUE(f.engine.motion());
    f.run(5, false);
    TEST_ASSERT_FALSE(f.engine.motion());
    f.engine.setHold(0);
    f.run(4, true);
    f.run(3, false);  // no hold: cleared
    TEST_ASSERT_FALSE(f.engine.motion());
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_calibrates_then_detects_motion_and_clears);
    RUN_TEST(test_fixed_threshold_skips_calibration);
    RUN_TEST(test_motion_during_calibration_does_not_finish_it);
    RUN_TEST(test_reset_clears_motion);
    RUN_TEST(test_low_rate_configures);
    RUN_TEST(test_low_fill_blocks_default_floor);
    RUN_TEST(test_lower_floor_calibrates_at_low_fill);
    RUN_TEST(test_hold_keeps_motion_on_then_clears);
    return UNITY_END();
}
