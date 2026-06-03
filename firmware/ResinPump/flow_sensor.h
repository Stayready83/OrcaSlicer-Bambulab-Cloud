// ============================================================
// RESIN PUMP SYSTEM — flow_sensor.h
// Hall-effect flow sensor — interrupt-driven pulse counting.
//
// Flow rate  = pulses_in_window / window_seconds / pulses_per_ml
// Volume     = cumulative pulses / pulses_per_ml
//
// The pulses_per_ml constant is updated by CalibrationManager
// and saved to NVS. It represents the sensor's K-factor.
// ============================================================
#pragma once
#include <Arduino.h>
#include "config.h"

class FlowSensor {
public:
    static void begin() {
        pinMode(FLOW_SENSOR_PIN, INPUT_PULLUP);

        // Attach interrupt — IRAM_ATTR ISR for reliable ESP32 execution.
        attachInterrupt(digitalPinToInterrupt(FLOW_SENSOR_PIN),
                        _pulseISR, RISING);

        _pulsesPerMl       = FLOW_PULSES_PER_ML_DEF;
        _windowPulses      = 0;
        _totalPulses       = 0;
        _flowRateMlSec     = 0.0f;
        _windowStartMs     = millis();
        _lastPulseMs       = 0;
        _isFlowing         = false;
        _noFlowFaultActive = false;
        _noFlowStartMs     = 0;
        _volumeDispensedMl = 0.0f;
    }

    // Call every loop iteration. Returns true when flow-rate value updated.
    static bool update() {
        uint32_t now = millis();
        uint32_t elapsed = now - _windowStartMs;

        if (elapsed < FLOW_RATE_WINDOW_MS) return false;

        // Snapshot and reset the pulse counter atomically.
        noInterrupts();
        uint32_t pulses = _windowPulseCount;
        _windowPulseCount = 0;
        interrupts();

        float seconds = elapsed / 1000.0f;
        _flowRateMlSec    = (float)pulses / (float)_pulsesPerMl / seconds;
        _volumeDispensedMl += (float)pulses / (float)_pulsesPerMl;
        _totalPulses       += pulses;
        _isFlowing         = (_flowRateMlSec > 0.005f);  // ~0 hysteresis threshold
        _windowStartMs     = now;

        return true;
    }

    // --------------------------------------------------------
    // No-flow detection for safety (call every loop after update())
    // Returns true if a no-flow fault condition has been detected.
    // pumpRunning: pass true when the pump is commanded FORWARD.
    // --------------------------------------------------------
    static bool checkNoFlow(bool pumpRunning) {
        uint32_t now = millis();
        if (!pumpRunning) {
            // Reset fault timer when pump stops.
            _noFlowStartMs    = 0;
            _noFlowFaultActive = false;
            return false;
        }
        if (_isFlowing) {
            // Flow is confirmed — reset fault timer.
            _noFlowStartMs    = now;
            _noFlowFaultActive = false;
            return false;
        }
        // Pump running but no flow.
        if (_noFlowStartMs == 0) _noFlowStartMs = now;
        if ((now - _noFlowStartMs) >= NO_FLOW_FAULT_MS) {
            _noFlowFaultActive = true;
        }
        return _noFlowFaultActive;
    }

    // --------------------------------------------------------
    // Control
    // --------------------------------------------------------
    static void resetVolume()         { _volumeDispensedMl = 0.0f; _totalPulses = 0; }
    static void setPulsesPerMl(float ppm) { _pulsesPerMl = (ppm > 0) ? ppm : FLOW_PULSES_PER_ML_DEF; }

    // --------------------------------------------------------
    // Accessors
    // --------------------------------------------------------
    static float    getFlowRateMlSec()      { return _flowRateMlSec; }
    static float    getVolumeDispensedMl()  { return _volumeDispensedMl; }
    static uint32_t getTotalPulses()        { return _totalPulses; }
    static bool     isFlowing()             { return _isFlowing; }
    static bool     isNoFlowFaultActive()   { return _noFlowFaultActive; }
    static float    getPulsesPerMl()        { return _pulsesPerMl; }

    // Raw pulse count since last window reset (for calibration use).
    static uint32_t getRawWindowPulses() {
        noInterrupts();
        uint32_t p = _windowPulseCount;
        interrupts();
        return p;
    }

    // Total raw pulse count since last resetVolume (for calibration).
    static uint32_t getTotalRawPulses() {
        return _totalPulses;
    }

private:
    static volatile uint32_t _windowPulseCount;  // Written by ISR
    static float    _pulsesPerMl;
    static uint32_t _windowPulses;
    static uint32_t _totalPulses;
    static float    _flowRateMlSec;
    static float    _volumeDispensedMl;
    static uint32_t _windowStartMs;
    static uint32_t _lastPulseMs;
    static bool     _isFlowing;
    static bool     _noFlowFaultActive;
    static uint32_t _noFlowStartMs;

    static void IRAM_ATTR _pulseISR() {
        _windowPulseCount++;
    }
};

#ifndef FLOW_SENSOR_IMPL
#define FLOW_SENSOR_IMPL
volatile uint32_t FlowSensor::_windowPulseCount  = 0;
float    FlowSensor::_pulsesPerMl       = FLOW_PULSES_PER_ML_DEF;
uint32_t FlowSensor::_windowPulses      = 0;
uint32_t FlowSensor::_totalPulses       = 0;
float    FlowSensor::_flowRateMlSec     = 0.0f;
float    FlowSensor::_volumeDispensedMl = 0.0f;
uint32_t FlowSensor::_windowStartMs     = 0;
uint32_t FlowSensor::_lastPulseMs       = 0;
bool     FlowSensor::_isFlowing         = false;
bool     FlowSensor::_noFlowFaultActive = false;
uint32_t FlowSensor::_noFlowStartMs     = 0;
#endif
