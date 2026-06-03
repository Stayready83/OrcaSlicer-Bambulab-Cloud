// ============================================================
// RESIN PUMP SYSTEM — display_ui.h
// OLED 128×64 user interface (SH1106 via I2C).
//
// Screen layout (pixel coordinates):
//   y =  0–9   : Status bar (temp, heater, direction)
//   y = 10–33  : Content area (sensor readings, settings)
//   y = 34–47  : Primary button row (4 × 32×14 px buttons)
//   y = 48–63  : Secondary button row / navigation tabs
//
// Button touch zones are sized 32×14 px minimum to allow
// reliable touch with a resistive panel and a fingertip.
// ============================================================
#pragma once
#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SH110X.h>    // SH1106 1.3" OLED
#include "config.h"
#include "storage_manager.h"
#include "pump_control.h"
#include "heater_control.h"
#include "temperature_sensor.h"
#include "flow_sensor.h"
#include "current_sensor.h"
#include "safety_manager.h"
#include "calibration.h"
#include "touch_input.h"

// ============================================================
// Layout constants — change here if porting to another display
// ============================================================
#define BTN_W       32
#define BTN_H       14
#define BTN_ROW1_Y  34
#define BTN_ROW2_Y  50
#define CONTENT_Y   10

// Column X positions for 4 equal buttons across 128 px
#define COL0_X   0
#define COL1_X  32
#define COL2_X  64
#define COL3_X  96

class DisplayUI {
public:
    static ScreenID currentScreen;
    static ScreenID prevScreen;
    static uint32_t lastActivityMs;

    // Dispense screen state
    static DispenseMode dispenseMode;
    static uint32_t     dispenseTimeSec;
    static float        dispenseVolMl;

    // Heater settings edit state
    static float   editSetpoint;
    static float   editHysteresis;
    static float   editOverheat;

    // Auto-reverse edit state
    static bool     editAutoRevEnabled;
    static uint16_t editAutoRevTimeMs;
    static uint8_t  editAutoRevSpeed;

    // --------------------------------------------------------
    // Initialisation
    // --------------------------------------------------------
    static void begin() {
        _display.begin(OLED_I2C_ADDR, true /*reset*/);
        _display.setContrast(128);
        _display.clearDisplay();
        _display.setTextColor(SH110X_WHITE);
        _display.setTextSize(1);
        _display.display();

        currentScreen   = SCREEN_HOME;
        prevScreen      = SCREEN_HOME;
        lastActivityMs  = millis();

        // Initialise editable shadow values
        editSetpoint        = StorageManager::settings.temp_setpoint;
        editHysteresis      = StorageManager::settings.temp_hysteresis;
        editOverheat        = StorageManager::settings.overheat_temp;
        editAutoRevEnabled  = StorageManager::settings.auto_rev_enabled;
        editAutoRevTimeMs   = StorageManager::settings.auto_rev_time_ms;
        editAutoRevSpeed    = StorageManager::settings.auto_rev_speed;
        dispenseMode        = DISPENSE_TIMED;
        dispenseTimeSec     = 10;
        dispenseVolMl       = 10.0f;
    }

    // Call every loop iteration. Redraws at DISPLAY_REFRESH_MS rate.
    static void update() {
        if (millis() - _lastDrawMs < DISPLAY_REFRESH_MS) return;
        _lastDrawMs = millis();

        _display.clearDisplay();

        // Fault screen takes priority regardless of currentScreen.
        if (SafetyManager::isFaulted()) {
            _drawFaultScreen();
            _display.display();
            return;
        }

        // Auto-return to home after idle timeout (except calibration).
        if (currentScreen != SCREEN_CALIBRATE &&
            currentScreen != SCREEN_FAULT     &&
            (millis() - lastActivityMs) > SCREEN_TIMEOUT_MS) {
            currentScreen = SCREEN_HOME;
        }

        _drawStatusBar();

        switch (currentScreen) {
            case SCREEN_HOME:      _drawHomeScreen();       break;
            case SCREEN_DISPENSE:  _drawDispenseScreen();   break;
            case SCREEN_HEATER:    _drawHeaterScreen();     break;
            case SCREEN_AUTO_REV:  _drawAutoRevScreen();    break;
            case SCREEN_CALIBRATE: _drawCalibrateScreen();  break;
            case SCREEN_DIAG:      _drawDiagScreen();       break;
            default:               _drawHomeScreen();       break;
        }

        _display.display();
    }

    // --------------------------------------------------------
    // Touch event processing
    // Returns true if a touch was consumed.
    // --------------------------------------------------------
    static bool processTouches() {
        if (!TouchInput::update()) return false;
        lastActivityMs = millis();

        if (SafetyManager::isFaulted()) {
            // Any touch on fault screen → reset
            if (TouchInput::hitTest(0, 0, OLED_WIDTH, OLED_HEIGHT)) {
                SafetyManager::resetFault();
                currentScreen = SCREEN_HOME;
                return true;
            }
        }

        switch (currentScreen) {
            case SCREEN_HOME:      return _touchHome();
            case SCREEN_DISPENSE:  return _touchDispense();
            case SCREEN_HEATER:    return _touchHeater();
            case SCREEN_AUTO_REV:  return _touchAutoRev();
            case SCREEN_CALIBRATE: return _touchCalibrate();
            case SCREEN_DIAG:      return _touchDiag();
            default: return false;
        }
    }

    // Navigate to a screen and update activity timestamp.
    static void goTo(ScreenID screen) {
        prevScreen     = currentScreen;
        currentScreen  = screen;
        lastActivityMs = millis();
    }

private:
    static Adafruit_SH1106G _display;
    static uint32_t         _lastDrawMs;

    // --------------------------------------------------------
    // Status bar (y = 0–9)
    // --------------------------------------------------------
    static void _drawStatusBar() {
        char buf[24];
        _display.setCursor(0, 0);

        // Temperature
        if (TemperatureSensor::hasError()) {
            _display.print("T:ERR ");
        } else {
            snprintf(buf, sizeof(buf), "%.0f\xB0""C ", TemperatureSensor::getTemperature());
            _display.print(buf);
        }

        // Heater state indicator
        _display.print(HeaterControl::isHeaterOn() ? "\x01" : "-");  // filled/empty circle
        _display.print(" ");

        // Pump direction
        _display.print(PumpControl::getDirectionStr());
        _display.print(" ");

        // Speed %
        if (PumpControl::isRunning()) {
            snprintf(buf, sizeof(buf), "%3d%%", PumpControl::getSpeedPercent());
            _display.print(buf);
        }

        // Horizontal separator
        _display.drawLine(0, 9, OLED_WIDTH - 1, 9, SH110X_WHITE);
    }

    // --------------------------------------------------------
    // HOME SCREEN
    // --------------------------------------------------------
    static void _drawHomeScreen() {
        char buf[24];

        // Flow rate and volume
        _display.setCursor(0, CONTENT_Y);
        snprintf(buf, sizeof(buf), "Flow:%.2fml/s", FlowSensor::getFlowRateMlSec());
        _display.print(buf);

        _display.setCursor(0, CONTENT_Y + 8);
        snprintf(buf, sizeof(buf), "Vol: %.1fml", FlowSensor::getVolumeDispensedMl());
        _display.print(buf);

        _display.setCursor(0, CONTENT_Y + 16);
        snprintf(buf, sizeof(buf), "Cur:%.2fA", CurrentSensor::getCurrent());
        _display.print(buf);

        // Row 1 buttons: START | STOP | FWD | REV
        _drawBtn(COL0_X, BTN_ROW1_Y, BTN_W, BTN_H, "START",
                 PumpControl::isRunning() && PumpControl::getDirection() == PUMP_FORWARD);
        _drawBtn(COL1_X, BTN_ROW1_Y, BTN_W, BTN_H, "STOP",
                 !PumpControl::isRunning());
        _drawBtn(COL2_X, BTN_ROW1_Y, BTN_W, BTN_H, "FWD",
                 PumpControl::getDirection() == PUMP_FORWARD);
        _drawBtn(COL3_X, BTN_ROW1_Y, BTN_W, BTN_H, "REV",
                 PumpControl::getDirection() == PUMP_REVERSE);

        // Row 2 buttons: LOW | MED | HIGH | HEAT
        uint8_t spd = PumpControl::getSpeed();
        _drawBtn(COL0_X, BTN_ROW2_Y, BTN_W, BTN_H, "LOW",
                 spd == StorageManager::settings.speed_low);
        _drawBtn(COL1_X, BTN_ROW2_Y, BTN_W, BTN_H, "MED",
                 spd == StorageManager::settings.speed_medium);
        _drawBtn(COL2_X, BTN_ROW2_Y, BTN_W, BTN_H, "HIGH",
                 spd == StorageManager::settings.speed_high);
        _drawBtn(COL3_X, BTN_ROW2_Y, BTN_W, BTN_H, "HEAT",
                 HeaterControl::isEnabled());

        // Screen navigation hint
        _display.setCursor(OLED_WIDTH - 12, 0);
        _display.print(">");
    }

    // --------------------------------------------------------
    // DISPENSE SCREEN
    // --------------------------------------------------------
    static void _drawDispenseScreen() {
        char buf[24];
        _display.setCursor(0, CONTENT_Y);
        _display.print("DISPENSE");

        // Mode toggle buttons
        _drawBtn(COL0_X, CONTENT_Y + 10, BTN_W * 2, BTN_H, "TIMED",
                 dispenseMode == DISPENSE_TIMED);
        _drawBtn(COL2_X, CONTENT_Y + 10, BTN_W * 2, BTN_H, "VOLUME",
                 dispenseMode == DISPENSE_VOLUME);

        if (dispenseMode == DISPENSE_TIMED) {
            snprintf(buf, sizeof(buf), "Time: %lus", dispenseTimeSec);
            _display.setCursor(0, CONTENT_Y + 26);
            _display.print(buf);
        } else {
            snprintf(buf, sizeof(buf), "Vol: %.1fml", dispenseVolMl);
            _display.setCursor(0, CONTENT_Y + 26);
            _display.print(buf);
        }

        _drawBtn(COL0_X, BTN_ROW1_Y, BTN_W, BTN_H, "-",   false);
        _drawBtn(COL1_X, BTN_ROW1_Y, BTN_W, BTN_H, "+",   false);
        _drawBtn(COL2_X, BTN_ROW1_Y, BTN_W * 2, BTN_H, "GO", false);

        _drawNavBar("HOME", "DISP");
    }

    // --------------------------------------------------------
    // HEATER SCREEN
    // --------------------------------------------------------
    static void _drawHeaterScreen() {
        char buf[24];

        _display.setCursor(0, CONTENT_Y);
        snprintf(buf, sizeof(buf), "SP: %.1f\xB0""C", editSetpoint);
        _display.print(buf);

        _display.setCursor(0, CONTENT_Y + 8);
        snprintf(buf, sizeof(buf), "OH: %.1f\xB0""C", editOverheat);
        _display.print(buf);

        _display.setCursor(0, CONTENT_Y + 16);
        snprintf(buf, sizeof(buf), "Now:%.1f\xB0""C %s",
                 TemperatureSensor::getTemperature(), HeaterControl::getStateStr());
        _display.print(buf);

        // Setpoint +/-
        _drawBtn(COL0_X, BTN_ROW1_Y, BTN_W, BTN_H, "SP-", false);
        _drawBtn(COL1_X, BTN_ROW1_Y, BTN_W, BTN_H, "SP+", false);
        // Overheat +/-
        _drawBtn(COL2_X, BTN_ROW1_Y, BTN_W, BTN_H, "OH-", false);
        _drawBtn(COL3_X, BTN_ROW1_Y, BTN_W, BTN_H, "OH+", false);

        _drawBtn(COL0_X, BTN_ROW2_Y, BTN_W * 2, BTN_H, "HEAT ON/OFF",
                 HeaterControl::isEnabled());
        _drawBtn(COL2_X, BTN_ROW2_Y, BTN_W * 2, BTN_H, "SAVE", false);

        _drawNavBar("HOME", "HEAT");
    }

    // --------------------------------------------------------
    // AUTO-REVERSE SCREEN
    // --------------------------------------------------------
    static void _drawAutoRevScreen() {
        char buf[24];

        _display.setCursor(0, CONTENT_Y);
        snprintf(buf, sizeof(buf), "Auto-Reverse: %s",
                 editAutoRevEnabled ? "ON" : "OFF");
        _display.print(buf);

        _display.setCursor(0, CONTENT_Y + 8);
        snprintf(buf, sizeof(buf), "Time: %dms", editAutoRevTimeMs);
        _display.print(buf);

        _display.setCursor(0, CONTENT_Y + 16);
        snprintf(buf, sizeof(buf), "Speed: %d%%",
                 (int)((editAutoRevSpeed * 100UL) / PWM_MAX));
        _display.print(buf);

        _drawBtn(COL0_X, BTN_ROW1_Y, BTN_W, BTN_H, "T-",  false);
        _drawBtn(COL1_X, BTN_ROW1_Y, BTN_W, BTN_H, "T+",  false);
        _drawBtn(COL2_X, BTN_ROW1_Y, BTN_W, BTN_H, "S-",  false);
        _drawBtn(COL3_X, BTN_ROW1_Y, BTN_W, BTN_H, "S+",  false);

        _drawBtn(COL0_X, BTN_ROW2_Y, BTN_W * 2, BTN_H, "TOGGLE", false);
        _drawBtn(COL2_X, BTN_ROW2_Y, BTN_W * 2, BTN_H, "SAVE",   false);

        _drawNavBar("HOME", "A-REV");
    }

    // --------------------------------------------------------
    // CALIBRATION SCREEN
    // --------------------------------------------------------
    static void _drawCalibrateScreen() {
        char buf[24];
        CalibState cs = CalibrationManager::getState();

        _display.setCursor(0, CONTENT_Y);
        _display.print("CALIBRATION");

        if (cs == CAL_IDLE || cs == CAL_COMPLETE) {
            snprintf(buf, sizeof(buf), "%.3f ml/s",
                     StorageManager::settings.cal_ml_per_sec);
            _display.setCursor(0, CONTENT_Y + 8);
            _display.print(buf);
            if (cs == CAL_COMPLETE) {
                _display.setCursor(0, CONTENT_Y + 16);
                _display.print("Saved!");
            }
            _drawBtn(COL0_X, BTN_ROW1_Y, BTN_W * 4, BTN_H, "START CAL", false);

        } else if (cs == CAL_RUNNING) {
            uint8_t pct = (uint8_t)(CalibrationManager::getProgress() * 100.0f);
            snprintf(buf, sizeof(buf), "Running... %d%%", pct);
            _display.setCursor(0, CONTENT_Y + 8);
            _display.print(buf);
            // Progress bar
            uint8_t barW = (uint8_t)(CalibrationManager::getProgress() * (OLED_WIDTH - 2));
            _display.drawRect(0, CONTENT_Y + 18, OLED_WIDTH - 2, 8, SH110X_WHITE);
            _display.fillRect(1, CONTENT_Y + 19, barW, 6, SH110X_WHITE);
            _drawBtn(COL0_X, BTN_ROW1_Y, BTN_W * 4, BTN_H, "CANCEL", false);

        } else if (cs == CAL_WAITING) {
            _display.setCursor(0, CONTENT_Y + 8);
            _display.print("Enter volume:");
            snprintf(buf, sizeof(buf), "%.1fml", CalibrationManager::getMeasuredMl());
            _display.setCursor(40, CONTENT_Y + 16);
            _display.print(buf);
            _drawBtn(COL0_X, BTN_ROW1_Y, BTN_W, BTN_H, "-", false);
            _drawBtn(COL1_X, BTN_ROW1_Y, BTN_W, BTN_H, "+", false);
            _drawBtn(COL2_X, BTN_ROW1_Y, BTN_W * 2, BTN_H, "SAVE", false);
        }

        _drawNavBar("HOME", "CAL");
    }

    // --------------------------------------------------------
    // DIAGNOSTICS SCREEN
    // --------------------------------------------------------
    static void _drawDiagScreen() {
        char buf[24];
        int y = CONTENT_Y;

        snprintf(buf, sizeof(buf), "I:%.2fA Ipk:%.2fA",
                 CurrentSensor::getCurrent(), CurrentSensor::getPeakCurrent());
        _display.setCursor(0, y); _display.print(buf); y += 8;

        snprintf(buf, sizeof(buf), "Flw:%.2f V:%.1f",
                 FlowSensor::getFlowRateMlSec(), FlowSensor::getVolumeDispensedMl());
        _display.setCursor(0, y); _display.print(buf); y += 8;

        snprintf(buf, sizeof(buf), "T:%.1f H:%s",
                 TemperatureSensor::getTemperature(), HeaterControl::getStateStr());
        _display.setCursor(0, y); _display.print(buf);

        _drawBtn(COL0_X, BTN_ROW1_Y, BTN_W * 2, BTN_H, "CLRPK", false);
        _drawBtn(COL2_X, BTN_ROW1_Y, BTN_W * 2, BTN_H, "HOME",  false);

        _drawNavBar("HOME", "DIAG");
    }

    // --------------------------------------------------------
    // FAULT SCREEN
    // --------------------------------------------------------
    static void _drawFaultScreen() {
        _display.setTextColor(SH110X_WHITE);

        // Invert header bar
        _display.fillRect(0, 0, OLED_WIDTH, 10, SH110X_WHITE);
        _display.setTextColor(SH110X_BLACK);
        _display.setCursor(2, 1);
        _display.print("!! FAULT !!");
        _display.setTextColor(SH110X_WHITE);

        _display.setCursor(0, 12);
        _display.print(SafetyManager::getFaultMessage());

        _display.setCursor(0, 22);
        _display.print(SafetyManager::getFaultDetail());

        _display.setCursor(0, 34);
        _display.print("Touch anywhere to");
        _display.setCursor(0, 42);
        _display.print("RESET fault.");

        // Blink border
        if ((millis() / 500) % 2 == 0) {
            _display.drawRect(0, 0, OLED_WIDTH, OLED_HEIGHT, SH110X_WHITE);
        }
    }

    // --------------------------------------------------------
    // Button drawing helper
    // active = true → inverted (filled) button
    // --------------------------------------------------------
    static void _drawBtn(int16_t x, int16_t y, int16_t w, int16_t h,
                         const char* label, bool active) {
        if (active) {
            _display.fillRect(x, y, w, h, SH110X_WHITE);
            _display.setTextColor(SH110X_BLACK);
        } else {
            _display.drawRect(x, y, w, h, SH110X_WHITE);
            _display.setTextColor(SH110X_WHITE);
        }
        // Centre label text
        int16_t tx = x + (w - (int16_t)(strlen(label) * 6)) / 2;
        int16_t ty = y + (h - 8) / 2;
        _display.setCursor(max((int16_t)(x + 1), tx), ty);
        _display.print(label);
        _display.setTextColor(SH110X_WHITE);
    }

    // Navigation bar at bottom: "< BACK" on left, screen name on right
    static void _drawNavBar(const char* backLabel, const char* thisLabel) {
        _display.drawLine(0, BTN_ROW2_Y - 1, OLED_WIDTH - 1, BTN_ROW2_Y - 1, SH110X_WHITE);
        _display.setCursor(0, BTN_ROW2_Y + 3);
        _display.print("< ");
        _display.print(backLabel);
        _display.setCursor(OLED_WIDTH - strlen(thisLabel) * 6, BTN_ROW2_Y + 3);
        _display.print(thisLabel);
    }

    // --------------------------------------------------------
    // Touch handlers (return true when touch consumed)
    // --------------------------------------------------------
    static bool _touchHome() {
        // Row 1: START | STOP | FWD | REV
        if (TouchInput::hitTest(COL0_X, BTN_ROW1_Y, BTN_W, BTN_H)) {
            PumpControl::forward(PumpControl::getSpeed() > 0
                                     ? PumpControl::getSpeed()
                                     : StorageManager::settings.last_speed);
            return true;
        }
        if (TouchInput::hitTest(COL1_X, BTN_ROW1_Y, BTN_W, BTN_H)) {
            PumpControl::stop();
            return true;
        }
        if (TouchInput::hitTest(COL2_X, BTN_ROW1_Y, BTN_W, BTN_H)) {
            PumpControl::forward(PumpControl::getSpeed() > 0
                                     ? PumpControl::getSpeed()
                                     : StorageManager::settings.last_speed);
            return true;
        }
        if (TouchInput::hitTest(COL3_X, BTN_ROW1_Y, BTN_W, BTN_H)) {
            PumpControl::reverse(StorageManager::settings.auto_rev_speed);
            return true;
        }
        // Row 2: LOW | MED | HIGH | HEAT
        if (TouchInput::hitTest(COL0_X, BTN_ROW2_Y, BTN_W, BTN_H)) {
            PumpControl::applyPreset("low");    return true;
        }
        if (TouchInput::hitTest(COL1_X, BTN_ROW2_Y, BTN_W, BTN_H)) {
            PumpControl::applyPreset("medium"); return true;
        }
        if (TouchInput::hitTest(COL2_X, BTN_ROW2_Y, BTN_W, BTN_H)) {
            PumpControl::applyPreset("high");   return true;
        }
        if (TouchInput::hitTest(COL3_X, BTN_ROW2_Y, BTN_W, BTN_H)) {
            HeaterControl::toggle(); return true;
        }
        // Screen navigation (top-right arrow area)
        if (TouchInput::hitTest(OLED_WIDTH - 12, 0, 12, 10)) {
            goTo(SCREEN_DISPENSE); return true;
        }
        return false;
    }

    static bool _touchDispense() {
        if (TouchInput::hitTest(COL0_X, CONTENT_Y + 10, BTN_W * 2, BTN_H)) {
            dispenseMode = DISPENSE_TIMED; return true;
        }
        if (TouchInput::hitTest(COL2_X, CONTENT_Y + 10, BTN_W * 2, BTN_H)) {
            dispenseMode = DISPENSE_VOLUME; return true;
        }
        // Decrement
        if (TouchInput::hitTest(COL0_X, BTN_ROW1_Y, BTN_W, BTN_H)) {
            if (dispenseMode == DISPENSE_TIMED && dispenseTimeSec > 1)
                dispenseTimeSec -= (dispenseTimeSec > 10 ? 10 : 1);
            else if (dispenseMode == DISPENSE_VOLUME && dispenseVolMl > 0.5f)
                dispenseVolMl -= 0.5f;
            return true;
        }
        // Increment
        if (TouchInput::hitTest(COL1_X, BTN_ROW1_Y, BTN_W, BTN_H)) {
            if (dispenseMode == DISPENSE_TIMED && dispenseTimeSec < DISPENSE_MAX_TIME_SEC)
                dispenseTimeSec += (dispenseTimeSec >= 10 ? 10 : 1);
            else if (dispenseMode == DISPENSE_VOLUME && dispenseVolMl < DISPENSE_MAX_VOL_ML)
                dispenseVolMl += 0.5f;
            return true;
        }
        // GO — signal main loop via a flag (handled in ResinPump.ino)
        if (TouchInput::hitTest(COL2_X, BTN_ROW1_Y, BTN_W * 2, BTN_H)) {
            _dispenseGo = true; return true;
        }
        if (TouchInput::hitTest(0, BTN_ROW2_Y, BTN_W * 2, BTN_H)) {
            goTo(SCREEN_HOME); return true;
        }
        return false;
    }

    static bool _touchHeater() {
        float spStep = 0.5f;
        if (TouchInput::hitTest(COL0_X, BTN_ROW1_Y, BTN_W, BTN_H)) {
            editSetpoint = constrain(editSetpoint - spStep, TEMP_MIN_ALLOWED, editOverheat - 1.0f);
            return true;
        }
        if (TouchInput::hitTest(COL1_X, BTN_ROW1_Y, BTN_W, BTN_H)) {
            editSetpoint = constrain(editSetpoint + spStep, TEMP_MIN_ALLOWED, editOverheat - 1.0f);
            return true;
        }
        if (TouchInput::hitTest(COL2_X, BTN_ROW1_Y, BTN_W, BTN_H)) {
            editOverheat = constrain(editOverheat - 1.0f, editSetpoint + 1.0f, TEMP_MAX_ALLOWED);
            return true;
        }
        if (TouchInput::hitTest(COL3_X, BTN_ROW1_Y, BTN_W, BTN_H)) {
            editOverheat = constrain(editOverheat + 1.0f, editSetpoint + 1.0f, TEMP_MAX_ALLOWED);
            return true;
        }
        if (TouchInput::hitTest(COL0_X, BTN_ROW2_Y, BTN_W * 2, BTN_H)) {
            HeaterControl::toggle(); return true;
        }
        if (TouchInput::hitTest(COL2_X, BTN_ROW2_Y, BTN_W * 2, BTN_H)) {
            StorageManager::saveTemperatureSettings(editSetpoint, editHysteresis, editOverheat);
            return true;
        }
        if (TouchInput::hitTest(0, 0, BTN_W, 10)) {
            goTo(SCREEN_HOME); return true;
        }
        return false;
    }

    static bool _touchAutoRev() {
        if (TouchInput::hitTest(COL0_X, BTN_ROW1_Y, BTN_W, BTN_H)) {
            if (editAutoRevTimeMs > 200) editAutoRevTimeMs -= 200;
            return true;
        }
        if (TouchInput::hitTest(COL1_X, BTN_ROW1_Y, BTN_W, BTN_H)) {
            if (editAutoRevTimeMs < 10000) editAutoRevTimeMs += 200;
            return true;
        }
        if (TouchInput::hitTest(COL2_X, BTN_ROW1_Y, BTN_W, BTN_H)) {
            if (editAutoRevSpeed > 20) editAutoRevSpeed -= 13;
            return true;
        }
        if (TouchInput::hitTest(COL3_X, BTN_ROW1_Y, BTN_W, BTN_H)) {
            if (editAutoRevSpeed < 245) editAutoRevSpeed += 13;
            return true;
        }
        if (TouchInput::hitTest(COL0_X, BTN_ROW2_Y, BTN_W * 2, BTN_H)) {
            editAutoRevEnabled = !editAutoRevEnabled; return true;
        }
        if (TouchInput::hitTest(COL2_X, BTN_ROW2_Y, BTN_W * 2, BTN_H)) {
            StorageManager::saveAutoReverseSettings(editAutoRevEnabled,
                                                    editAutoRevTimeMs, editAutoRevSpeed);
            return true;
        }
        if (TouchInput::hitTest(0, 0, BTN_W, 10)) {
            goTo(SCREEN_HOME); return true;
        }
        return false;
    }

    static bool _touchCalibrate() {
        CalibState cs = CalibrationManager::getState();
        if (cs == CAL_IDLE || cs == CAL_COMPLETE) {
            if (TouchInput::hitTest(COL0_X, BTN_ROW1_Y, BTN_W * 4, BTN_H)) {
                CalibrationManager::startCalibration(); return true;
            }
        } else if (cs == CAL_RUNNING) {
            if (TouchInput::hitTest(COL0_X, BTN_ROW1_Y, BTN_W * 4, BTN_H)) {
                CalibrationManager::cancel(); return true;
            }
        } else if (cs == CAL_WAITING) {
            if (TouchInput::hitTest(COL0_X, BTN_ROW1_Y, BTN_W, BTN_H)) {
                CalibrationManager::decrementMl(0.5f); return true;
            }
            if (TouchInput::hitTest(COL1_X, BTN_ROW1_Y, BTN_W, BTN_H)) {
                CalibrationManager::incrementMl(0.5f); return true;
            }
            if (TouchInput::hitTest(COL2_X, BTN_ROW1_Y, BTN_W * 2, BTN_H)) {
                CalibrationManager::saveCalibration(CalibrationManager::getMeasuredMl());
                return true;
            }
        }
        if (TouchInput::hitTest(0, BTN_ROW2_Y, BTN_W * 2, BTN_H)) {
            goTo(SCREEN_HOME); return true;
        }
        return false;
    }

    static bool _touchDiag() {
        if (TouchInput::hitTest(COL0_X, BTN_ROW1_Y, BTN_W * 2, BTN_H)) {
            CurrentSensor::resetPeak(); return true;
        }
        if (TouchInput::hitTest(COL2_X, BTN_ROW1_Y, BTN_W * 2, BTN_H)) {
            goTo(SCREEN_HOME); return true;
        }
        return false;
    }

public:
    // Polled by main loop to trigger a dispense operation.
    static bool _dispenseGo;
};

// --------------------------------------------------------
// Static member definitions
// --------------------------------------------------------
#ifndef DISPLAY_UI_IMPL
#define DISPLAY_UI_IMPL
Adafruit_SH1106G DisplayUI::_display(OLED_WIDTH, OLED_HEIGHT, &Wire, -1);
uint32_t         DisplayUI::_lastDrawMs        = 0;
ScreenID         DisplayUI::currentScreen      = SCREEN_HOME;
ScreenID         DisplayUI::prevScreen         = SCREEN_HOME;
uint32_t         DisplayUI::lastActivityMs     = 0;
DispenseMode     DisplayUI::dispenseMode       = DISPENSE_TIMED;
uint32_t         DisplayUI::dispenseTimeSec    = 10;
float            DisplayUI::dispenseVolMl      = 10.0f;
float            DisplayUI::editSetpoint       = TEMP_SETPOINT_DEFAULT;
float            DisplayUI::editHysteresis     = TEMP_HYSTERESIS_DEFAULT;
float            DisplayUI::editOverheat       = TEMP_OVERHEAT_DEFAULT;
bool             DisplayUI::editAutoRevEnabled = true;
uint16_t         DisplayUI::editAutoRevTimeMs  = 1000;
uint8_t          DisplayUI::editAutoRevSpeed   = 128;
bool             DisplayUI::_dispenseGo        = false;
#endif
