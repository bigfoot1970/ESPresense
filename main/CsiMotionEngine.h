#pragma once
// CSI motion detection pipeline, free of ESP-IDF calls so the host tests can drive it.
// Follows ESPectre's runtime/esp_idf/csi_pipeline.cpp (sampler -> detector -> 250 ms cadence ->
// hit filter) and esp_idf_runtime.cpp (startup threshold calibration).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <new>

#include "csi_format.h"
#include "csi_types.h"
#include "detector_limits.h"
#include "evaluation_cadence.h"
#include "lightweight_detector.h"
#include "temporal_csi_sampler.h"
#include "threshold.h"

namespace CsiMotion {

class Engine {
   public:
    static constexpr uint32_t kWindowMs = 1000;  // ESPectre's default and only validated window
    static constexpr uint8_t kOnHits = 4, kOffHits = 3;  // ESPectre's hit filter, in 250 ms evaluations

    enum class CalResult : uint8_t { None, Ok, Failed, Rejected };

    ~Engine() { delete detector_; }

    // (Re)build for a ping rate. minOccPct: share of a window's slots that must hold a frame
    // before the detector counts as ready (ESPectre: 70). False when out of memory.
    bool configure(uint32_t pps, uint8_t minOccPct = 70) {
        delete detector_;
        detector_ = nullptr;
        if (!sampler_.configure(pps, kWindowMs)) return false;
        detector_ = new (std::nothrow) espectre::LightweightDetector((uint16_t)espectre::temporal_window_slots(pps, kWindowMs));
        if (!detector_ || !detector_->is_valid()) return false;
        // ESPectre runtime defaults: Hampel on (window 7, 5 MAD), low-pass off.
        detector_->configure_lowpass(false);
        detector_->configure_hampel(true);
        const uint32_t slots = sampler_.window_slots();
        const uint32_t pct = std::min<uint32_t>(std::max<uint32_t>(minOccPct, 30U), 100U);
        minValid_ = std::max<uint32_t>(1U, (slots * pct + 99U) / 100U);
        detector_->set_minimum_valid_samples((uint16_t)minValid_);
        cadence_.set_window_size_ms(kWindowMs);
        cadence_.reset();
        havePending_ = calibrating_ = false;
        resetHits();
        return true;
    }

    // threshold > 0: use it; 0: calibrate (the room should be still for ~10 s).
    void applyThreshold(float threshold) {
        if (threshold > 0) {
            if (calibrating_) {
                detector_->on_startup_calibration_abandoned();
                calibrating_ = false;
            }
            detector_->set_threshold(threshold);
        } else {
            startCalibration();
        }
    }

    void startCalibration() {
        uint32_t target = espectre::temporal_window_slots(sampler_.target_pps(), kWindowMs * espectre::CALIBRATION_NUM_WINDOWS);
        if (target > UINT16_MAX) target = UINT16_MAX;
        calibrator_.begin((uint16_t)target, detector_->startup_gate_enabled());
        const float ceiling = detector_->calibration_motion_ceiling();
        if (std::isfinite(ceiling))
            guard_.begin(ceiling, target, target * espectre::CALIBRATION_MOTION_BUDGET_WINDOWS);
        else
            guard_.disable();
        clearHistory();
        detector_->on_startup_calibration_begin();
        calibrating_ = true;
    }

    // One accepted CSI frame (64 centered HT20 bins). rxTs: MAC receive time; nowTs: the same
    // clock when processed (rxTs + queue age); reset: the capture side saw a format/channel change.
    // Returns true when an evaluation ran (every 250 ms of packet time).
    bool processFrame(const int8_t* csi, uint32_t rxTs, uint32_t nowTs, int8_t rssi, bool reset) {
        if (reset) {
            clearHistory();
            if (calibrating_) startCalibration();
        }
        bool evaluated = false;
        const bool emitted = sampler_.admit(rxTs, true, nowTs, true);
        if (emitted && havePending_) evaluated = processCandidate();
        if (sampler_.gap_reset_required()) clearHistory();
        if (sampler_.selected_current()) {
            std::memcpy(pendingCsi_, csi, espectre::HT20_CSI_LEN);
            pendingTs_ = rxTs;
            pendingRssi_ = rssi;
            havePending_ = true;
        }
        return evaluated;
    }

    // Last calibration outcome, cleared on read.
    CalResult takeCalResult() {
        CalResult r = calResult_;
        calResult_ = CalResult::None;
        return r;
    }

    bool calibrating() const { return calibrating_; }
    bool ready() const { return detector_->is_ready(); }
    bool motion() const { return !calibrating_ && (effective_ == espectre::MotionState::MOTION || held_); }
    // Keep motion on until no MOTION evaluation for this long (packet time). 0 = ESPectre's raw output.
    void setHold(uint32_t seconds) {
        holdUs_ = std::min<uint32_t>(seconds, 3600U) * 1000000U;
        if (!holdUs_) held_ = false;
    }
    float score() const { return detector_->get_motion_metric(); }
    float threshold() const { return detector_->get_threshold(); }
    uint32_t occupancy() const { return sampler_.occupancy_slots(); }
    uint32_t windowSlots() const { return sampler_.window_slots(); }
    uint32_t minValidSlots() const { return minValid_; }
    uint32_t pps() const { return sampler_.target_pps(); }
    uint32_t slotsProcessed() const { return slots_; }

   private:
    espectre::LightweightDetector* detector_ = nullptr;
    espectre::TemporalCsiSampler sampler_;
    espectre::EvaluationCadence cadence_;
    espectre::StartupThresholdCalibrator calibrator_;
    espectre::CalibrationMotionGuard guard_;
    bool calibrating_ = false;
    CalResult calResult_ = CalResult::None;
    bool havePending_ = false;
    uint32_t minValid_ = 0;
    uint32_t holdUs_ = 0, lastMotionTs_ = 0;
    bool held_ = false;
    int8_t pendingCsi_[espectre::HT20_CSI_LEN] = {};
    uint32_t pendingTs_ = 0;
    int8_t pendingRssi_ = 0;
    espectre::MotionState effective_ = espectre::MotionState::IDLE, pendingState_ = espectre::MotionState::IDLE;
    uint8_t pendingHits_ = 0;
    uint32_t slots_ = 0;

    void resetHits() {
        effective_ = pendingState_ = espectre::MotionState::IDLE;
        pendingHits_ = 0;
        held_ = false;
    }

    void clearHistory() {
        detector_->clear_buffer();
        cadence_.reset_window();
        resetHits();
    }

    void hitFilter(espectre::MotionState s) {
        if (s == effective_) {
            pendingState_ = effective_;
            pendingHits_ = 0;
            return;
        }
        if (s != pendingState_) {
            pendingState_ = s;
            pendingHits_ = 1;
        } else if (pendingHits_ < UINT8_MAX) {
            pendingHits_++;
        }
        if (pendingHits_ >= (pendingState_ == espectre::MotionState::MOTION ? kOnHits : kOffHits)) {
            effective_ = pendingState_;
            pendingHits_ = 0;
        }
    }

    void finishCalibration(bool success) {
        calibrating_ = false;
        if (success) {
            const float t = calibrator_.threshold_metric() * detector_->get_startup_threshold_factor();
            detector_->on_startup_calibration_complete();
            detector_->set_adaptive_threshold(t);
            calResult_ = CalResult::Ok;
        } else {
            detector_->on_startup_calibration_abandoned();
            calResult_ = guard_.rejected() ? CalResult::Rejected : CalResult::Failed;
        }
        guard_.disable();
        clearHistory();
    }

    // ESPectre's handle_threshold_calibration_packet_().
    void calibrationPacket(bool due, uint32_t packetsInWindow, bool temporalReset) {
        if (temporalReset) {
            calibrator_.begin(calibrator_.base_target_packets(), detector_->startup_gate_enabled());
            detector_->on_startup_calibration_begin();
        }
        detector_->process_packet(pendingCsi_, espectre::HT20_CSI_LEN, espectre::DEFAULT_SUBCARRIERS,
                                  espectre::HT20_SELECTED_BAND_SIZE, pendingRssi_);
        if (!due) return;
        const uint16_t weight = (uint16_t)std::min<uint32_t>(std::max<uint32_t>(packetsInWindow, 1U), UINT16_MAX);
        detector_->update_state();
        if (!detector_->is_ready()) {
            guard_.skip(weight);
            return;
        }
        switch (guard_.observe(detector_->get_motion_metric(), weight)) {
            case espectre::CalibrationMotionGuard::Verdict::RESTART:  // motion: refill, start over
                calibrator_.begin(calibrator_.base_target_packets(), detector_->startup_gate_enabled());
                detector_->clear_buffer();
                detector_->on_startup_calibration_begin();
                return;
            case espectre::CalibrationMotionGuard::Verdict::REJECT:
                finishCalibration(false);
                return;
            case espectre::CalibrationMotionGuard::Verdict::CONTINUE:
                break;
        }
        calibrator_.observe(true, detector_->get_motion_metric(), weight);
        if (calibrator_.is_complete() && calibrator_.extend_if_inconclusive(detector_->startup_calibration_conclusive())) return;
        if (calibrator_.is_complete()) finishCalibration(calibrator_.is_successful());
    }

    // ESPectre's process_admitted_candidate_().
    bool processCandidate() {
        havePending_ = false;
        slots_++;
        detector_->set_packet_timestamp_us(pendingTs_);
        if (sampler_.reset_required()) clearHistory();
        if (sampler_.missing_slots_before() > 0)
            detector_->advance_missing_slots((uint32_t)std::min<uint64_t>(sampler_.missing_slots_before(), sampler_.window_slots()));
        const bool due = cadence_.observe(pendingTs_);
        if (calibrating_) {
            calibrationPacket(due, cadence_.packets_since_evaluation(), sampler_.reset_required());
        } else {
            detector_->process_packet(pendingCsi_, espectre::HT20_CSI_LEN, espectre::DEFAULT_SUBCARRIERS,
                                      espectre::HT20_SELECTED_BAND_SIZE, pendingRssi_);
            if (due) {
                detector_->update_state();
                // Not ready = no evidence: hold the debounced state rather than count an IDLE hit.
                if (detector_->is_ready()) hitFilter(detector_->get_state());
            }
            if (effective_ == espectre::MotionState::MOTION) {
                lastMotionTs_ = pendingTs_;
                held_ = holdUs_ > 0;
            } else if (held_ && pendingTs_ - lastMotionTs_ >= holdUs_) {
                held_ = false;
            }
        }
        if (due) cadence_.after_evaluation();
        return due;
    }
};

}  // namespace CsiMotion
