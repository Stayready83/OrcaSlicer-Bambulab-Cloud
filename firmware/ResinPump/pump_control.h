// ============================================================
// RESIN PUMP SYSTEM — pump_control.h
// BTS7960B bidirectional motor driver control.
//
// BTS7960B truth table:
//   Forward:  R_EN=H, L_EN=L, RPWM=duty, LPWM=0
//   Reverse:  R_EN=L, L_EN=H, RPWM=0,    LPWM=duty
//   Stop:     R_EN=L, L_EN=L, RPWM=0,    LPWM=0
//
// CRITICAL SAFETY: Both enables must NEVER be HIGH simultaneously.
// A 500 ms dead-time is enforced on every direction change.
// ============================================================
#pragma once
#include <Arduino.h>
#include "config.h"
#include "storage_manager.h"

class PumpControl {
public:
    // Initialise GPIO and LEDC PWM channels. Call once in setup().
    static void begin() {
        // Configure enable pins as digital outputs, default LOW (disabled).
        pinMode(PUMP_R_EN_PIN, OUTPUT);
        pinMode(PUMP_L_EN_PIN, OUTPUT);
        digitalWrite(PUMP_R_EN_PIN, LOW);
        digitalWrite(PUMP_L_EN_PIN, LOW);

        // LEDC channel for forward PWM (RPWM)
        ledcSetup(PWM_CHANNEL_FWD, PWM_FREQUENCY, PWM_RESOLUTION_BITS);
        ledcAttachPin(PUMP_RPWM_PIN, PWM_CHANNEL_FWD);
        ledcWrite(PWM_CHANNEL_FWD, 0);

        // LEDC channel for reverse PWM (LPWM)
        ledcSetup(PWM_CHANNEL_REV, PWM_FREQUENCY, PWM_RESOLUTION_BITS);
        ledcAttachPin(PUMP_LPWM_PIN, PWM_CHANNEL_REV);
        ledcWrite(PWM_CHANNEL_REV, 0);

        _direction  = PUMP_STOPPED;
        _speed      = 0;
        _dirChanging = false;
    }

    // Must be called every loop iteration. Handles direction-change dead-time.
    static void update() {
        if (_dirChanging && (millis() - _dirChangeStart >= DIR_CHANGE_DELAY_MS)) {
            _dirChanging = false;
            _applyOutput();   // Re-apply after dead-time elapsed
        }
    }

    // --------------------------------------------------------
    // Public control API
    // --------------------------------------------------------

    // Start pump in the given direction at the given speed (0–255).
    static void run(PumpDirection dir, uint8_t speed) {
        if (dir == PUMP_STOPPED) { stop(); return; }

        speed = constrain(speed, SPEED_MIN, PWM_MAX);

        // If direction is changing, enforce dead-time.
        if (_direction != PUMP_STOPPED && _direction != dir) {
            _hardStop();                   // Kill outputs immediately
            _dirChangeStart = millis();
            _dirChanging    = true;
            _pendingDir     = dir;
            _pendingSpeed   = speed;
            return;
        }

        _direction = dir;
        _speed     = speed;
        if (!_dirChanging) _applyOutput();
    }

    // Convenience wrappers
    static void forward(uint8_t speed)  { run(PUMP_FORWARD, speed); }
    static void reverse(uint8_t speed)  { run(PUMP_REVERSE, speed); }

    static void stop() {
        _hardStop();
        _direction   = PUMP_STOPPED;
        _speed       = 0;
        _dirChanging = false;
        StorageManager::saveLastSpeed(_speed);
    }

    // Change speed without changing direction. No-op if stopped.
    static void setSpeed(uint8_t speed) {
        if (_direction == PUMP_STOPPED) return;
        _speed = constrain(speed, SPEED_MIN, PWM_MAX);
        if (!_dirChanging) _applyOutput();
        StorageManager::saveLastSpeed(_speed);
    }

    // Apply a named preset speed in the current direction.
    static void applyPreset(const char* preset) {
        uint8_t spd = SPEED_MEDIUM;
        if      (strcmp(preset, "low")    == 0) spd = StorageManager::settings.speed_low;
        else if (strcmp(preset, "medium") == 0) spd = StorageManager::settings.speed_medium;
        else if (strcmp(preset, "high")   == 0) spd = StorageManager::settings.speed_high;
        if (_direction == PUMP_STOPPED) forward(spd);   // Default to forward if not running
        else setSpeed(spd);
    }

    // --------------------------------------------------------
    // State accessors
    // --------------------------------------------------------
    static PumpDirection getDirection()   { return _direction; }
    static uint8_t       getSpeed()       { return _speed; }
    static bool          isRunning()      { return _direction != PUMP_STOPPED; }
    static bool          isChangingDir()  { return _dirChanging; }

    // Speed as 0–100 % integer for display
    static uint8_t getSpeedPercent() {
        return (uint8_t)((_speed * 100UL) / PWM_MAX);
    }

    // Direction string for display
    static const char* getDirectionStr() {
        switch (_direction) {
            case PUMP_FORWARD: return "FWD";
            case PUMP_REVERSE: return "REV";
            default:           return "STOP";
        }
    }

private:
    static PumpDirection _direction;
    static uint8_t       _speed;
    static bool          _dirChanging;
    static uint32_t      _dirChangeStart;
    static PumpDirection _pendingDir;
    static uint8_t       _pendingSpeed;

    // Immediately de-energise all outputs. Does NOT update _direction/_speed.
    static void _hardStop() {
        ledcWrite(PWM_CHANNEL_FWD, 0);
        ledcWrite(PWM_CHANNEL_REV, 0);
        digitalWrite(PUMP_R_EN_PIN, LOW);
        digitalWrite(PUMP_L_EN_PIN, LOW);
    }

    // Apply _direction / _speed to hardware. Pending values take precedence
    // after a direction-change dead-time.
    static void _applyOutput() {
        if (_dirChanging) {
            // Dead-time finished — commit the pending command.
            _direction   = _pendingDir;
            _speed       = _pendingSpeed;
            _dirChanging = false;
        }

        // Guarantee safe state: disable everything before changing direction.
        _hardStop();

        if (_direction == PUMP_FORWARD) {
            ledcWrite(PWM_CHANNEL_FWD, _speed);
            digitalWrite(PUMP_R_EN_PIN, HIGH);   // Forward enable
        } else if (_direction == PUMP_REVERSE) {
            ledcWrite(PWM_CHANNEL_REV, _speed);
            digitalWrite(PUMP_L_EN_PIN, HIGH);   // Reverse enable
        }
    }
};

// Static member definitions
#ifndef PUMP_CONTROL_IMPL
#define PUMP_CONTROL_IMPL
PumpDirection PumpControl::_direction        = PUMP_STOPPED;
uint8_t       PumpControl::_speed            = 0;
bool          PumpControl::_dirChanging      = false;
uint32_t      PumpControl::_dirChangeStart   = 0;
PumpDirection PumpControl::_pendingDir       = PUMP_STOPPED;
uint8_t       PumpControl::_pendingSpeed     = 0;
#endif
