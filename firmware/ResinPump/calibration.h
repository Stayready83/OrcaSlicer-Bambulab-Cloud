// ============================================================
// RESIN PUMP SYSTEM — calibration.h
// Volume-to-runtime calibration using a graduated container.
//
// Procedure:
//   1. User places a graduated container under the output tube.
//   2. User taps START CALIBRATION on the Calibration screen.
//   3. Pump runs forward at SPEED_MEDIUM for CAL_RUN_TIME_MS.
//   4. Pump stops. User reads the volume dispensed (ml).
//   5. User enters the measured volume via the +/- UI buttons.
//   6. User taps SAVE. Firmware calculates ml/sec and saves
//      the result to NVS (StorageManager::saveCalibration).
//   7. FlowSensor K-factor (pulsesPerMl) is also derived from
//      the pulse count captured during the run.
// ============================================================
#pragma once
#include <Arduino.h>
#include "config.h"
#include "pump_control.h"
#include "flow_sensor.h"
#include "storage_manager.h"

class CalibrationManager {
public:
    static void begin() {
        _state         = CAL_IDLE;
        _measuredMlUI  = 0.0f;
        _runStartMs    = 0;
        _capturedPulses = 0;
    }

    // --------------------------------------------------------
    // State machine — call every loop iteration.
    // --------------------------------------------------------
    static void update() {
        switch (_state) {
            case CAL_IDLE:
                break;

            case CAL_RUNNING:
                if (millis() - _runStartMs >= CAL_RUN_TIME_MS) {
                    // Stop pump and capture sensor readings.
                    PumpControl::stop();
                    _capturedPulses = FlowSensor::getTotalRawPulses();
                    _state = CAL_WAITING;
                    Serial.printf("[CAL] Run complete. Pulses: %lu\n", _capturedPulses);
                }
                break;

            case CAL_WAITING:
            case CAL_COMPLETE:
                break;
        }
    }

    // Called by UI when user presses START CALIBRATION.
    static void startCalibration() {
        if (_state == CAL_RUNNING) return;
        FlowSensor::resetVolume();
        _measuredMlUI = 0.0f;
        _capturedPulses = 0;
        _runStartMs   = millis();

        // Run at medium speed for repeatable results.
        PumpControl::forward(SPEED_MEDIUM);
        _state = CAL_RUNNING;
        Serial.println("[CAL] Calibration started");
    }

    // Called by UI when user presses SAVE after entering volume.
    // measuredMl: the volume the user read from the graduated container.
    static bool saveCalibration(float measuredMl) {
        if (_state != CAL_WAITING || measuredMl <= 0.0f) return false;

        float runSeconds = (float)CAL_RUN_TIME_MS / 1000.0f;
        float mlPerSec   = measuredMl / runSeconds;
        StorageManager::saveCalibration(mlPerSec);

        // Update flow sensor K-factor if pulses were captured.
        if (_capturedPulses > 0) {
            float ppm = (float)_capturedPulses / measuredMl;
            FlowSensor::setPulsesPerMl(ppm);
            Serial.printf("[CAL] K-factor = %.1f pulses/ml\n", ppm);
        }

        Serial.printf("[CAL] Saved: %.3f ml/sec\n", mlPerSec);
        _state = CAL_COMPLETE;
        return true;
    }

    // Cancel a running calibration and return to idle.
    static void cancel() {
        if (_state == CAL_RUNNING) PumpControl::stop();
        _state = CAL_IDLE;
    }

    // --------------------------------------------------------
    // UI volume entry helpers (+ / - buttons)
    // --------------------------------------------------------
    static void incrementMl(float step = 0.5f) {
        _measuredMlUI = constrain(_measuredMlUI + step, 0.0f, 999.0f);
    }
    static void decrementMl(float step = 0.5f) {
        _measuredMlUI = constrain(_measuredMlUI - step, 0.0f, 999.0f);
    }
    static void setMeasuredMl(float ml) { _measuredMlUI = constrain(ml, 0.0f, 999.0f); }
    static float getMeasuredMl()        { return _measuredMlUI; }

    // --------------------------------------------------------
    // State accessors
    // --------------------------------------------------------
    static CalibState getState()  { return _state; }
    static bool isRunning()       { return _state == CAL_RUNNING; }
    static bool isWaiting()       { return _state == CAL_WAITING; }
    static bool isComplete()      { return _state == CAL_COMPLETE; }

    // Progress 0.0 – 1.0 during calibration run.
    static float getProgress() {
        if (_state != CAL_RUNNING) return 0.0f;
        return constrain((float)(millis() - _runStartMs) / (float)CAL_RUN_TIME_MS,
                         0.0f, 1.0f);
    }

    static uint32_t getTimeRemainingMs() {
        if (_state != CAL_RUNNING) return 0;
        uint32_t elapsed = millis() - _runStartMs;
        return (elapsed < CAL_RUN_TIME_MS) ? (CAL_RUN_TIME_MS - elapsed) : 0;
    }

private:
    static CalibState _state;
    static float      _measuredMlUI;
    static uint32_t   _runStartMs;
    static uint32_t   _capturedPulses;
};

#ifndef CALIBRATION_IMPL
#define CALIBRATION_IMPL
CalibState CalibrationManager::_state           = CAL_IDLE;
float      CalibrationManager::_measuredMlUI    = 0.0f;
uint32_t   CalibrationManager::_runStartMs      = 0;
uint32_t   CalibrationManager::_capturedPulses  = 0;
#endif
