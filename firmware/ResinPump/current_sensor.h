// ============================================================
// RESIN PUMP SYSTEM — current_sensor.h
// ACS712 Hall-effect current sensor for pump load monitoring.
//
// ACS712 output: Vout = (Vcc/2) + (Sensitivity * I)
// With Vcc = 3.3 V:  Vout_zero = 1.65 V → ADC midpoint ≈ 2048
//
// NOTE: If your ACS712 module is powered from 5 V, the zero-
// current output will be ~2.5 V (above the ESP32 ADC range).
// In that case add a 2:3 resistor divider on the ACS712 output.
// See WIRING.md for details.
//
// Stall detection: current > CURRENT_STALL_AMPS for a single sample.
// Jam detection:   current > CURRENT_STALL_AMPS sustained for
//                  CURRENT_JAM_HOLD_MS → triggers FAULT_PUMP_JAM.
// ============================================================
#pragma once
#include <Arduino.h>
#include "config.h"

class CurrentSensor {
public:
    static void begin() {
        // ADC is configured by TemperatureSensor::begin() (shared settings).
        _currentAmps       = 0.0f;
        _peakAmps          = 0.0f;
        _overcurrentStartMs = 0;
        _jamFaultActive    = false;
        _lastReadMs        = 0;
    }

    // Non-blocking update. Returns true when a new reading is ready.
    static bool update() {
        if (millis() - _lastReadMs < SENSOR_POLL_MS) return false;
        _lastReadMs = millis();

        // Average multiple reads to reduce ADC noise.
        uint32_t sum = 0;
        for (uint8_t i = 0; i < CURRENT_AVG_SAMPLES; i++) {
            sum += analogRead(CURRENT_SENSOR_PIN);
            delayMicroseconds(50);
        }
        float raw = (float)(sum / CURRENT_AVG_SAMPLES);

        // Convert ADC count to current in Amps.
        // Vout = (raw / ADC_RESOLUTION) * Vcc
        // I = (Vout - Vcc/2) / Sensitivity
        float vout  = (raw / (float)ADC_RESOLUTION) * ACS712_VCC;
        float vzero = ACS712_VCC / 2.0f;
        float amps  = (vout - vzero) / ACS712_SENSITIVITY;

        // Absolute value — we care about magnitude not direction.
        _currentAmps = fabsf(amps);
        if (_currentAmps > _peakAmps) _peakAmps = _currentAmps;

        // Jam/stall detection state machine
        uint32_t now = millis();
        if (_currentAmps >= CURRENT_STALL_AMPS) {
            if (_overcurrentStartMs == 0) _overcurrentStartMs = now;
            if ((now - _overcurrentStartMs) >= CURRENT_JAM_HOLD_MS) {
                _jamFaultActive = true;
            }
        } else {
            _overcurrentStartMs = 0;
            // Jam fault stays latched until cleared by SafetyManager.
        }

        return true;
    }

    // --------------------------------------------------------
    // Accessors
    // --------------------------------------------------------
    static float getCurrent()          { return _currentAmps; }
    static float getPeakCurrent()      { return _peakAmps; }
    static bool  isJamFaultActive()    { return _jamFaultActive; }
    static bool  isOvercurrent()       { return _currentAmps >= CURRENT_STALL_AMPS; }

    static void  clearJamFault()       { _jamFaultActive = false; _overcurrentStartMs = 0; }
    static void  resetPeak()           { _peakAmps = 0.0f; }

    // Estimate pump voltage from supply rail (simple approximation).
    // Actual measurement would require a separate voltage divider.
    static float getEstimatedVoltage() { return 24.0f; }

private:
    static float    _currentAmps;
    static float    _peakAmps;
    static uint32_t _overcurrentStartMs;
    static bool     _jamFaultActive;
    static uint32_t _lastReadMs;
};

#ifndef CURRENT_SENSOR_IMPL
#define CURRENT_SENSOR_IMPL
float    CurrentSensor::_currentAmps        = 0.0f;
float    CurrentSensor::_peakAmps           = 0.0f;
uint32_t CurrentSensor::_overcurrentStartMs = 0;
bool     CurrentSensor::_jamFaultActive     = false;
uint32_t CurrentSensor::_lastReadMs         = 0;
#endif
