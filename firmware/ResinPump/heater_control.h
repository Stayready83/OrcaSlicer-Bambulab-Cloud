// ============================================================
// RESIN PUMP SYSTEM — heater_control.h
// 24V PTC inline heater via DC Solid-State Relay.
//
// Control algorithm: hysteresis (bang-bang) controller.
//   Heater ON  when temperature < (setpoint - hysteresis)
//   Heater OFF when temperature > (setpoint + hysteresis)
//
// The overheat limit is a hard safety ceiling enforced
// independently of the setpoint. When tripped, the heater
// is disabled and a fault is raised via SafetyManager.
// ============================================================
#pragma once
#include <Arduino.h>
#include "config.h"
#include "storage_manager.h"
#include "temperature_sensor.h"

class HeaterControl {
public:
    static void begin() {
        pinMode(HEATER_SSR_PIN, OUTPUT);
        digitalWrite(HEATER_SSR_PIN, LOW);   // Heater OFF on boot
        _enabled      = false;
        _heaterOn     = false;
        _faultTripped = false;
        _lastUpdateMs = 0;
    }

    // Call every loop iteration. Returns true if heater state changed.
    static bool update() {
        if (millis() - _lastUpdateMs < SENSOR_POLL_MS) return false;
        _lastUpdateMs = millis();

        float temp = TemperatureSensor::getTemperature();

        // Hard overheat trip — disables heater regardless of user enable state.
        if (temp >= StorageManager::settings.overheat_temp) {
            _faultTripped = true;
            _setHeater(false);
            return true;
        }

        // Sensor fault → disable heater for safety.
        if (TemperatureSensor::hasError()) {
            _setHeater(false);
            return true;
        }

        if (!_enabled || _faultTripped) {
            _setHeater(false);
            return false;
        }

        // Hysteresis control
        float sp   = StorageManager::settings.temp_setpoint;
        float hyst = StorageManager::settings.temp_hysteresis;

        bool prevState = _heaterOn;
        if      (temp < sp - hyst) _setHeater(true);
        else if (temp > sp + hyst) _setHeater(false);
        // Between the bands: keep current state (hysteresis prevents chatter)

        return (_heaterOn != prevState);
    }

    // --------------------------------------------------------
    // Public API
    // --------------------------------------------------------
    static void enable()  { _enabled = true;  }
    static void disable() { _enabled = false; _setHeater(false); }
    static void toggle()  { _enabled ? disable() : enable(); }

    // Clear a latched overheat fault. User must press reset on the UI.
    static void resetFault() {
        _faultTripped = false;
    }

    static bool isEnabled()      { return _enabled; }
    static bool isHeaterOn()     { return _heaterOn; }
    static bool isFaultTripped() { return _faultTripped; }

    // Returns temperature margin to overheat limit (negative = over limit).
    static float getOverheatMargin() {
        return StorageManager::settings.overheat_temp - TemperatureSensor::getTemperature();
    }

    static const char* getStateStr() {
        if (_faultTripped) return "FAULT";
        if (!_enabled)     return "OFF";
        return _heaterOn   ? "HEATING" : "STANDBY";
    }

private:
    static bool     _enabled;
    static bool     _heaterOn;
    static bool     _faultTripped;
    static uint32_t _lastUpdateMs;

    static void _setHeater(bool on) {
        _heaterOn = on;
        digitalWrite(HEATER_SSR_PIN, on ? HIGH : LOW);
    }
};

#ifndef HEATER_CONTROL_IMPL
#define HEATER_CONTROL_IMPL
bool     HeaterControl::_enabled      = false;
bool     HeaterControl::_heaterOn     = false;
bool     HeaterControl::_faultTripped = false;
uint32_t HeaterControl::_lastUpdateMs = 0;
#endif
