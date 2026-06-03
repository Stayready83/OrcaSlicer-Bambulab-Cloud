// ============================================================
// RESIN PUMP SYSTEM — safety_manager.h
// Central safety arbitration. Aggregates fault signals from
// all sensors and takes protective action (stop pump, disable
// heater, latch fault code, sound alarm).
//
// Priority order (highest → lowest):
//   1. Thermal cutoff switch (hardware)
//   2. Over-temperature (thermistor)
//   3. Pump jam (sustained overcurrent)
//   4. No-flow detected
//   5. Sensor error (thermistor open/short)
//   6. Maximum continuous run-time exceeded
//
// The system stays faulted until the user presses RESET on the
// fault screen, which clears the latch and re-enables outputs.
// ============================================================
#pragma once
#include <Arduino.h>
#include "config.h"
#include "pump_control.h"
#include "heater_control.h"
#include "flow_sensor.h"
#include "current_sensor.h"
#include "temperature_sensor.h"

class SafetyManager {
public:
    static void begin() {
        pinMode(THERMAL_CUTOFF_PIN, INPUT_PULLUP);
        if (BUZZER_PIN >= 0) {
            pinMode(BUZZER_PIN, OUTPUT);
            digitalWrite(BUZZER_PIN, LOW);
        }
        _activeFault    = FAULT_NONE;
        _faultLatched   = false;
        _runStartMs     = 0;
        _alarmActive    = false;
        _lastCheckMs    = 0;
    }

    // Call every loop iteration BEFORE running pump/heater updates.
    // Returns the current fault code (FAULT_NONE = healthy).
    static FaultCode update(bool pumpRunning) {
        uint32_t now = millis();
        if (now - _lastCheckMs < SENSOR_POLL_MS) return _activeFault;
        _lastCheckMs = now;

        if (_faultLatched) {
            _driveAlarm();
            return _activeFault;   // Stay faulted until user reset
        }

        // --- Check 1: Hardware thermal cutoff (active-LOW = cutoff tripped) ---
        if (digitalRead(THERMAL_CUTOFF_PIN) == LOW) {
            _triggerFault(FAULT_THERMAL_CUTOFF);
            return _activeFault;
        }

        // --- Check 2: Over-temperature ---
        if (!TemperatureSensor::hasError() &&
            TemperatureSensor::getTemperature() >= StorageManager::settings.overheat_temp) {
            _triggerFault(FAULT_OVER_TEMP);
            return _activeFault;
        }

        // --- Check 3: Sensor error (thermistor) ---
        if (TemperatureSensor::hasError()) {
            _triggerFault(FAULT_SENSOR_ERROR);
            return _activeFault;
        }

        // --- Check 4: Pump jam (sustained overcurrent) ---
        if (CurrentSensor::isJamFaultActive()) {
            _triggerFault(FAULT_PUMP_JAM);
            return _activeFault;
        }

        // --- Check 5: No-flow (only when pump is commanded forward) ---
        if (FlowSensor::checkNoFlow(pumpRunning &&
                                    PumpControl::getDirection() == PUMP_FORWARD)) {
            _triggerFault(FAULT_NO_FLOW);
            return _activeFault;
        }

        // --- Check 6: Maximum continuous run-time ---
        if (pumpRunning) {
            if (_runStartMs == 0) _runStartMs = now;
            uint32_t maxMs = (uint32_t)MAX_CONTINUOUS_RUN_MIN * 60UL * 1000UL;
            if ((now - _runStartMs) >= maxMs) {
                _triggerFault(FAULT_OVERCURRENT);   // Reuse code for "run limit"
            }
        } else {
            _runStartMs = 0;
        }

        _silenceAlarm();
        return FAULT_NONE;
    }

    // User-initiated fault reset from UI.
    static void resetFault() {
        _activeFault  = FAULT_NONE;
        _faultLatched = false;
        _runStartMs   = 0;
        CurrentSensor::clearJamFault();
        HeaterControl::resetFault();
        _silenceAlarm();
    }

    static FaultCode getActiveFault()  { return _activeFault; }
    static bool      isFaulted()       { return _faultLatched; }

    static const char* getFaultMessage() {
        switch (_activeFault) {
            case FAULT_NO_FLOW:        return "NO FLOW DETECTED";
            case FAULT_PUMP_JAM:       return "PUMP JAM DETECTED";
            case FAULT_OVER_TEMP:      return "OVER TEMPERATURE";
            case FAULT_THERMAL_CUTOFF: return "THERMAL CUTOFF";
            case FAULT_OVERCURRENT:    return "MAX RUN TIME";
            case FAULT_SENSOR_ERROR:   return "SENSOR ERROR";
            default:                   return "SYSTEM FAULT";
        }
    }

    static const char* getFaultDetail() {
        switch (_activeFault) {
            case FAULT_NO_FLOW:        return "Check tube / priming";
            case FAULT_PUMP_JAM:       return "Check pump & tubing";
            case FAULT_OVER_TEMP:      return "Allow system to cool";
            case FAULT_THERMAL_CUTOFF: return "Inspect heater wiring";
            case FAULT_SENSOR_ERROR:   return "Check thermistor";
            default:                   return "Press RESET to clear";
        }
    }

private:
    static FaultCode _activeFault;
    static bool      _faultLatched;
    static uint32_t  _runStartMs;
    static bool      _alarmActive;
    static uint32_t  _lastCheckMs;

    static void _triggerFault(FaultCode code) {
        if (_faultLatched) return;   // Already faulted
        _activeFault  = code;
        _faultLatched = true;

        // Emergency shutdown sequence
        PumpControl::stop();
        HeaterControl::disable();
        _driveAlarm();

        Serial.printf("[FAULT] %s\n", getFaultMessage());
    }

    static void _driveAlarm() {
        if (BUZZER_PIN < 0) return;
        // 250 ms on / 250 ms off pattern driven from millis().
        bool beep = ((millis() / 250) % 2) == 0;
        digitalWrite(BUZZER_PIN, beep ? HIGH : LOW);
        _alarmActive = beep;
    }

    static void _silenceAlarm() {
        if (BUZZER_PIN >= 0) digitalWrite(BUZZER_PIN, LOW);
        _alarmActive = false;
    }
};

#ifndef SAFETY_MANAGER_IMPL
#define SAFETY_MANAGER_IMPL
FaultCode SafetyManager::_activeFault  = FAULT_NONE;
bool      SafetyManager::_faultLatched = false;
uint32_t  SafetyManager::_runStartMs   = 0;
bool      SafetyManager::_alarmActive  = false;
uint32_t  SafetyManager::_lastCheckMs  = 0;
#endif
