// Touch pads: pin map, threshold compare, delayed on/off and short/long touch timing (ESPHome
// esp32_touch + delayed_on/delayed_off + on_multi_click semantics).
#include <unity.h>

#include <vector>

#include "../../main/TouchLogic.h"

// Feed `on` from t0 to t1 every `step` ms; returns the OR of click bits and the first time each fired.
struct Run {
    uint8_t bits = 0;
    uint32_t shortAt = 0, longAt = 0;
    int shorts = 0, longs = 0;
};

static void feed(TouchClicks& c, bool on, uint32_t& t, uint32_t until, Run& r, uint32_t step = 10) {
    for (; t < until; t += step) {
        uint8_t f = c.update(on, t);
        if (f & TOUCH_CLICK_SHORT) {
            if (!r.shorts) r.shortAt = t;
            r.shorts++;
        }
        if (f & TOUCH_CLICK_LONG) {
            if (!r.longs) r.longAt = t;
            r.longs++;
        }
        r.bits |= f;
    }
}

void test_pins(void) {
    TEST_ASSERT_EQUAL_INT(0, touchChannelForPin(4));
    TEST_ASSERT_EQUAL_INT(4, touchChannelForPin(13));
    TEST_ASSERT_EQUAL_INT(5, touchChannelForPin(12));
    TEST_ASSERT_EQUAL_INT(6, touchChannelForPin(14));
    TEST_ASSERT_EQUAL_INT(7, touchChannelForPin(27));
    TEST_ASSERT_EQUAL_INT(8, touchChannelForPin(33));
    TEST_ASSERT_EQUAL_INT(9, touchChannelForPin(32));
    TEST_ASSERT_EQUAL_INT(-1, touchChannelForPin(5));
    TEST_ASSERT_EQUAL_INT(-1, touchChannelForPin(-1));
}

void test_threshold(void) {
    TEST_ASSERT_TRUE(touchIsTouched(700, 950));
    TEST_ASSERT_FALSE(touchIsTouched(950, 950));
    TEST_ASSERT_FALSE(touchIsTouched(1200, 950));
    TEST_ASSERT_FALSE(touchIsTouched(0, 950));  // no reading yet
}

void test_debounce_on_needs_100ms(void) {
    TouchDebounce d;  // 100 / 50
    TEST_ASSERT_FALSE(d.update(true, 0));
    TEST_ASSERT_FALSE(d.update(true, 90));
    TEST_ASSERT_FALSE(d.state);
    TEST_ASSERT_TRUE(d.update(true, 100));
    TEST_ASSERT_TRUE(d.state);
}

void test_debounce_blip_ignored(void) {
    TouchDebounce d;
    d.update(true, 0);
    d.update(false, 60);  // a 60 ms touch: never ON
    d.update(true, 100);
    TEST_ASSERT_FALSE(d.state);
    d.update(true, 190);
    TEST_ASSERT_FALSE(d.state);
    d.update(true, 200);
    TEST_ASSERT_TRUE(d.state);
}

void test_debounce_off_after_50ms(void) {
    TouchDebounce d;
    d.update(true, 0);
    d.update(true, 100);
    TEST_ASSERT_TRUE(d.state);
    d.update(false, 200);
    d.update(false, 240);
    TEST_ASSERT_TRUE(d.state);
    TEST_ASSERT_TRUE(d.update(false, 250));
    TEST_ASSERT_FALSE(d.state);
}

void test_short_fires_200ms_after_release(void) {
    TouchClicks c;
    Run r;
    uint32_t t = 0;
    feed(c, false, t, 100, r);
    feed(c, true, t, 400, r);    // held 300 ms
    feed(c, false, t, 2000, r);  // released at 400
    TEST_ASSERT_EQUAL_INT(1, r.shorts);
    TEST_ASSERT_EQUAL_INT(0, r.longs);
    TEST_ASSERT_EQUAL_UINT32(600, r.shortAt);
}

void test_short_at_exactly_400ms(void) {
    TouchClicks c;
    Run r;
    uint32_t t = 0;
    feed(c, false, t, 100, r);
    feed(c, true, t, 500, r);  // held exactly 400
    feed(c, false, t, 2000, r);
    TEST_ASSERT_EQUAL_INT(1, r.shorts);
    TEST_ASSERT_EQUAL_INT(0, r.longs);
}

void test_long_fires_at_500ms_while_held(void) {
    TouchClicks c;
    Run r;
    uint32_t t = 0;
    feed(c, false, t, 100, r);
    feed(c, true, t, 3000, r);  // held 2.9 s: one long only
    feed(c, false, t, 5000, r);
    TEST_ASSERT_EQUAL_INT(1, r.longs);
    TEST_ASSERT_EQUAL_INT(0, r.shorts);
    TEST_ASSERT_EQUAL_UINT32(600, r.longAt);
}

void test_between_short_and_long_fires_nothing(void) {
    TouchClicks c;
    Run r;
    uint32_t t = 0;
    feed(c, false, t, 100, r);
    feed(c, true, t, 550, r);  // 450 ms
    feed(c, false, t, 3000, r);
    TEST_ASSERT_EQUAL_INT(0, r.bits);
}

void test_double_tap_fires_nothing(void) {
    TouchClicks c;
    Run r;
    uint32_t t = 0;
    feed(c, false, t, 100, r);
    feed(c, true, t, 250, r);
    feed(c, false, t, 350, r);  // 100 ms gap
    feed(c, true, t, 500, r);
    feed(c, false, t, 3000, r);
    TEST_ASSERT_EQUAL_INT(0, r.bits);
}

void test_two_taps_apart_fire_twice(void) {
    TouchClicks c;
    Run r;
    uint32_t t = 0;
    feed(c, false, t, 100, r);
    feed(c, true, t, 300, r);
    feed(c, false, t, 1500, r);  // long matcher's cooldown (from 300) over at 1300
    feed(c, true, t, 1700, r);
    feed(c, false, t, 3000, r);
    TEST_ASSERT_EQUAL_INT(2, r.shorts);
    TEST_ASSERT_EQUAL_INT(0, r.longs);
}

void test_long_right_after_short_waits_for_cooldown(void) {
    // ESPHome: the short tap broke the long entry's timing, so a hold inside its 1 s cooldown
    // fires nothing; the same hold after the cooldown fires long.
    TouchClicks c;
    Run r;
    uint32_t t = 0;
    feed(c, false, t, 100, r);
    feed(c, true, t, 300, r);
    feed(c, false, t, 700, r);   // short fires at 500
    feed(c, true, t, 1500, r);   // pressed at 700, long cooldown ends 1300 but no new press
    feed(c, false, t, 1600, r);
    TEST_ASSERT_EQUAL_INT(1, r.shorts);
    TEST_ASSERT_EQUAL_INT(0, r.longs);
    feed(c, true, t, 2400, r);  // pressed at 1600: long at 2100
    feed(c, false, t, 3000, r);
    TEST_ASSERT_EQUAL_INT(1, r.longs);
    TEST_ASSERT_EQUAL_UINT32(2100, r.longAt);
}

void test_through_debounce(void) {
    // Raw pad at ~85 ms per reading (7 pads), like the board: a 300 ms touch is a short.
    TouchDebounce d;
    TouchClicks c;
    int shorts = 0, longs = 0;
    for (uint32_t t = 0; t < 3000; t += 5) {
        uint32_t sample = (t / 85) * 85;
        bool raw = sample >= 500 && sample < 800;
        d.update(raw, t);
        uint8_t f = c.update(d.state, t);
        shorts += (f & TOUCH_CLICK_SHORT) ? 1 : 0;
        longs += (f & TOUCH_CLICK_LONG) ? 1 : 0;
    }
    TEST_ASSERT_EQUAL_INT(1, shorts);
    TEST_ASSERT_EQUAL_INT(0, longs);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_pins);
    RUN_TEST(test_threshold);
    RUN_TEST(test_debounce_on_needs_100ms);
    RUN_TEST(test_debounce_blip_ignored);
    RUN_TEST(test_debounce_off_after_50ms);
    RUN_TEST(test_short_fires_200ms_after_release);
    RUN_TEST(test_short_at_exactly_400ms);
    RUN_TEST(test_long_fires_at_500ms_while_held);
    RUN_TEST(test_between_short_and_long_fires_nothing);
    RUN_TEST(test_double_tap_fires_nothing);
    RUN_TEST(test_two_taps_apart_fire_twice);
    RUN_TEST(test_long_right_after_short_waits_for_cooldown);
    RUN_TEST(test_through_debounce);
    return UNITY_END();
}
