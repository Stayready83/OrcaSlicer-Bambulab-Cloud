// ============================================================
// RESIN PUMP SYSTEM — temperature_sensor.h
// Waterproof 10K NTC thermistor temperature reading.
//
// Circuit: 3.3V → R_series (10 kΩ) → ADC_PIN → NTC → GND
//
// Uses the simplified B-parameter Steinhart-Hart equation:
//   1/T = 1/T0 + (1/B) * ln(R / R0)
// ============================================================
#pragma once
#include <Arduino.h>
#include "config.h"

class TemperatureSensor {
public:
    // Call once in setup(). Configures ADC attenuation for 0–3.3 V range.
    static void begin() {
        analogSetAttenuation(ADC_11db);   // Full 0–3.3 V range on all channels
        analogSetWidth(12);               // 12-bit resolution (0–4095)
        _temperature = NTC_NOMINAL_TEMP_C;
        _errorFlag   = false;
        _lastReadMs  = 0;
    }

    // Non-blocking update. Sample the thermistor and update temperature.
    // Returns true if a new reading was taken.
    static bool update() {
        if (millis() - _lastReadMs < SENSOR_POLL_MS) return false;
        _lastReadMs = millis();

        // Average multiple samples to reduce ADC noise.
        uint32_t sum = 0;
        for (uint8_t i = 0; i < _OVERSAMPLE; i++) {
            sum += analogRead(THERMISTOR_PIN);
            delayMicroseconds(100);
        }
        uint16_t raw = (uint16_t)(sum / _OVERSAMPLE);

        // Guard against rail-to-rail readings (open or shorted sensor).
        if (raw < 10 || raw > (ADC_RESOLUTION - 10)) {
            _errorFlag = true;
            return true;
        }
        _errorFlag = false;

        // Convert ADC counts → resistance.
        // R_ntc = R_series * Vout / (Vcc - Vout)
        //       = R_series * raw / (ADC_MAX - raw)
        float resistance = (float)NTC_SERIES_OHMS * (float)raw
                           / (float)(ADC_RESOLUTION - raw);

        // Steinhart-Hart B-parameter equation → temperature in °C.
        float steinhart = resistance / (float)NTC_NOMINAL_OHMS;   // R/R0
        steinhart = log(steinhart);                                // ln(R/R0)
        steinhart /= (float)NTC_BETA;                             // 1/B * ln(R/R0)
        steinhart += 1.0f / (NTC_NOMINAL_TEMP_C + 273.15f);       // + 1/T0
        steinhart  = 1.0f / steinhart;                            // T [K]
        steinhart -= 273.15f;                                      // → °C

        // Simple exponential low-pass filter (α ≈ 0.2) to smooth noise.
        _temperature = _temperature * 0.80f + steinhart * 0.20f;
        return true;
    }

    static float    getTemperature() { return _temperature; }
    static bool     hasError()       { return _errorFlag; }

    // Human-readable string, e.g. "24.5C"
    static void getTemperatureStr(char* buf, size_t len) {
        if (_errorFlag) snprintf(buf, len, "ERR");
        else            snprintf(buf, len, "%.1f\xB0""C", _temperature);
    }

private:
    static float    _temperature;
    static bool     _errorFlag;
    static uint32_t _lastReadMs;
    static const uint8_t _OVERSAMPLE = 8;
};

#ifndef TEMP_SENSOR_IMPL
#define TEMP_SENSOR_IMPL
float    TemperatureSensor::_temperature = NTC_NOMINAL_TEMP_C;
bool     TemperatureSensor::_errorFlag   = false;
uint32_t TemperatureSensor::_lastReadMs  = 0;
#endif
