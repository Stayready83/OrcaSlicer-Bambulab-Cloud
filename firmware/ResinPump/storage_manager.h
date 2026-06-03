// ============================================================
// RESIN PUMP SYSTEM — storage_manager.h
// Non-volatile storage via ESP32 Preferences (NVS flash).
// All user settings survive power loss.
// ============================================================
#pragma once
#include <Preferences.h>
#include "config.h"

// All user-configurable values in one flat struct.
struct SystemSettings {
    // Calibration
    float    cal_ml_per_sec;

    // Heater
    float    temp_setpoint;
    float    temp_hysteresis;
    float    overheat_temp;

    // Auto-reverse
    bool     auto_rev_enabled;
    uint16_t auto_rev_time_ms;
    uint8_t  auto_rev_speed;

    // Speed presets
    uint8_t  speed_low;
    uint8_t  speed_medium;
    uint8_t  speed_high;
    uint8_t  last_speed;
};

// ============================================================
// StorageManager — static helper class (no instances needed)
// ============================================================
class StorageManager {
public:
    static SystemSettings settings;

    // Fill settings with safe factory defaults (no NVS required).
    static void loadDefaults() {
        settings.cal_ml_per_sec   = CAL_DEFAULT_ML_PER_SEC;
        settings.temp_setpoint    = TEMP_SETPOINT_DEFAULT;
        settings.temp_hysteresis  = TEMP_HYSTERESIS_DEFAULT;
        settings.overheat_temp    = TEMP_OVERHEAT_DEFAULT;
        settings.auto_rev_enabled = true;
        settings.auto_rev_time_ms = 1000;        // 1 s retraction
        settings.auto_rev_speed   = 128;         // 50 %
        settings.speed_low        = SPEED_LOW;
        settings.speed_medium     = SPEED_MEDIUM;
        settings.speed_high       = SPEED_HIGH;
        settings.last_speed       = SPEED_MEDIUM;
    }

    // Load all settings from NVS. Returns false and loads defaults on error.
    static bool load() {
        Preferences prefs;
        if (!prefs.begin(NVS_NAMESPACE, true /*read-only*/)) {
            loadDefaults();
            return false;
        }
        settings.cal_ml_per_sec   = prefs.getFloat(  NVS_CAL_ML_PER_SEC,    CAL_DEFAULT_ML_PER_SEC);
        settings.temp_setpoint    = prefs.getFloat(  NVS_TEMP_SETPOINT,      TEMP_SETPOINT_DEFAULT);
        settings.temp_hysteresis  = prefs.getFloat(  NVS_TEMP_HYST,          TEMP_HYSTERESIS_DEFAULT);
        settings.overheat_temp    = prefs.getFloat(  NVS_OVERHEAT_TEMP,      TEMP_OVERHEAT_DEFAULT);
        settings.auto_rev_enabled = prefs.getBool(   NVS_AUTO_REV_EN,        true);
        settings.auto_rev_time_ms = prefs.getUShort( NVS_AUTO_REV_TIME_MS,   1000);
        settings.auto_rev_speed   = prefs.getUChar(  NVS_AUTO_REV_SPEED,     128);
        settings.speed_low        = prefs.getUChar(  NVS_SPEED_LOW,          SPEED_LOW);
        settings.speed_medium     = prefs.getUChar(  NVS_SPEED_MED,          SPEED_MEDIUM);
        settings.speed_high       = prefs.getUChar(  NVS_SPEED_HIGH,         SPEED_HIGH);
        settings.last_speed       = prefs.getUChar(  NVS_LAST_SPEED,         SPEED_MEDIUM);
        prefs.end();

        // Clamp loaded values to safe ranges (guard against flash corruption).
        settings.temp_setpoint   = constrain(settings.temp_setpoint,  TEMP_MIN_ALLOWED, TEMP_MAX_ALLOWED);
        settings.overheat_temp   = constrain(settings.overheat_temp,  TEMP_MIN_ALLOWED, TEMP_MAX_ALLOWED);
        settings.temp_hysteresis = constrain(settings.temp_hysteresis, 0.5f, 5.0f);
        settings.cal_ml_per_sec  = constrain(settings.cal_ml_per_sec,  0.01f, 50.0f);
        return true;
    }

    // Persist all settings to NVS. Returns false on error.
    static bool save() {
        Preferences prefs;
        if (!prefs.begin(NVS_NAMESPACE, false /*read-write*/)) {
            return false;
        }
        prefs.putFloat(  NVS_CAL_ML_PER_SEC,    settings.cal_ml_per_sec);
        prefs.putFloat(  NVS_TEMP_SETPOINT,      settings.temp_setpoint);
        prefs.putFloat(  NVS_TEMP_HYST,          settings.temp_hysteresis);
        prefs.putFloat(  NVS_OVERHEAT_TEMP,      settings.overheat_temp);
        prefs.putBool(   NVS_AUTO_REV_EN,        settings.auto_rev_enabled);
        prefs.putUShort( NVS_AUTO_REV_TIME_MS,   settings.auto_rev_time_ms);
        prefs.putUChar(  NVS_AUTO_REV_SPEED,     settings.auto_rev_speed);
        prefs.putUChar(  NVS_SPEED_LOW,          settings.speed_low);
        prefs.putUChar(  NVS_SPEED_MED,          settings.speed_medium);
        prefs.putUChar(  NVS_SPEED_HIGH,         settings.speed_high);
        prefs.putUChar(  NVS_LAST_SPEED,         settings.last_speed);
        prefs.end();
        return true;
    }

    // Quick single-value write helpers (avoids re-writing all settings).
    static void saveCalibration(float ml_per_sec) {
        settings.cal_ml_per_sec = ml_per_sec;
        _writeFloat(NVS_CAL_ML_PER_SEC, ml_per_sec);
    }

    static void saveLastSpeed(uint8_t speed) {
        settings.last_speed = speed;
        _writeUChar(NVS_LAST_SPEED, speed);
    }

    static void saveTemperatureSettings(float setpoint, float hysteresis, float overheat) {
        settings.temp_setpoint   = setpoint;
        settings.temp_hysteresis = hysteresis;
        settings.overheat_temp   = overheat;
        Preferences prefs;
        if (prefs.begin(NVS_NAMESPACE, false)) {
            prefs.putFloat(NVS_TEMP_SETPOINT, setpoint);
            prefs.putFloat(NVS_TEMP_HYST,     hysteresis);
            prefs.putFloat(NVS_OVERHEAT_TEMP, overheat);
            prefs.end();
        }
    }

    static void saveAutoReverseSettings(bool enabled, uint16_t timeMs, uint8_t speed) {
        settings.auto_rev_enabled = enabled;
        settings.auto_rev_time_ms = timeMs;
        settings.auto_rev_speed   = speed;
        Preferences prefs;
        if (prefs.begin(NVS_NAMESPACE, false)) {
            prefs.putBool(  NVS_AUTO_REV_EN,      enabled);
            prefs.putUShort(NVS_AUTO_REV_TIME_MS, timeMs);
            prefs.putUChar( NVS_AUTO_REV_SPEED,   speed);
            prefs.end();
        }
    }

private:
    static void _writeFloat(const char* key, float val) {
        Preferences prefs;
        if (prefs.begin(NVS_NAMESPACE, false)) { prefs.putFloat(key, val); prefs.end(); }
    }
    static void _writeUChar(const char* key, uint8_t val) {
        Preferences prefs;
        if (prefs.begin(NVS_NAMESPACE, false)) { prefs.putUChar(key, val); prefs.end(); }
    }
};

// Static member definition — included once from the .ino file.
#ifndef STORAGE_MANAGER_IMPL
#define STORAGE_MANAGER_IMPL
SystemSettings StorageManager::settings;
#endif
