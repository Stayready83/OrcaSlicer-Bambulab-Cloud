// ============================================================
// RESIN PUMP SYSTEM — touch_input.h
// XPT2046 resistive touchscreen driver.
//
// The XPT2046 reports raw 12-bit values that must be mapped
// to display pixel coordinates. Calibration constants below
// were measured on a common 128×64 resistive overlay panel.
// Run the calibration sketch (touch_calibrate.ino) to get
// accurate values for your specific panel and update here.
// ============================================================
#pragma once
#include <Arduino.h>
#include <SPI.h>
#include <XPT2046_Touchscreen.h>
#include "config.h"

// Raw ADC → pixel coordinate mapping.
// Adjust these after running the touch calibration sketch.
#define TOUCH_X_MIN     200
#define TOUCH_X_MAX     3800
#define TOUCH_Y_MIN     300
#define TOUCH_Y_MAX     3700

// Represents a single debounced touch event.
struct TouchPoint {
    int16_t x;       // Pixel X (0 = left)
    int16_t y;       // Pixel Y (0 = top)
    bool    valid;   // True if a touch was detected this cycle
};

class TouchInput {
public:
    static void begin() {
        _ts.begin();
        _lastEventMs  = 0;
        _touched      = false;
        _lastX        = -1;
        _lastY        = -1;
    }

    // Poll the touchscreen. Returns true on a new debounced touch event.
    // The result is stored in the static TouchPoint returned by getTouch().
    static bool update() {
        uint32_t now = millis();
        if ((now - _lastEventMs) < TOUCH_DEBOUNCE_MS) return false;

        if (!_ts.tirqTouched() || !_ts.touched()) {
            _touched = false;
            _tp = {-1, -1, false};
            return false;
        }

        TS_Point raw = _ts.getPoint();

        // Map raw ADC values to display pixel coordinates.
        int16_t px = map(raw.x, TOUCH_X_MIN, TOUCH_X_MAX, 0, OLED_WIDTH  - 1);
        int16_t py = map(raw.y, TOUCH_Y_MIN, TOUCH_Y_MAX, 0, OLED_HEIGHT - 1);

        px = constrain(px, 0, OLED_WIDTH  - 1);
        py = constrain(py, 0, OLED_HEIGHT - 1);

        // Ignore if touch position hasn't moved (finger still down from last event).
        if (_touched && abs(px - _lastX) < 4 && abs(py - _lastY) < 4) return false;

        _tp        = {px, py, true};
        _touched   = true;
        _lastX     = px;
        _lastY     = py;
        _lastEventMs = now;
        return true;
    }

    // Returns the last recorded touch point.
    static TouchPoint getTouch()         { return _tp; }
    static bool       isTouched()        { return _touched; }

    // Test if a touch point falls within a rectangular button zone.
    static bool hitTest(const TouchPoint& pt, int16_t x, int16_t y,
                        int16_t w, int16_t h) {
        if (!pt.valid) return false;
        return (pt.x >= x) && (pt.x < x + w) &&
               (pt.y >= y) && (pt.y < y + h);
    }

    // Convenience overload using raw coordinates from the last update().
    static bool hitTest(int16_t x, int16_t y, int16_t w, int16_t h) {
        return hitTest(_tp, x, y, w, h);
    }

private:
    static XPT2046_Touchscreen _ts;
    static TouchPoint          _tp;
    static bool                _touched;
    static int16_t             _lastX;
    static int16_t             _lastY;
    static uint32_t            _lastEventMs;
};

#ifndef TOUCH_INPUT_IMPL
#define TOUCH_INPUT_IMPL
XPT2046_Touchscreen TouchInput::_ts(TOUCH_CS_PIN, TOUCH_IRQ_PIN);
TouchPoint          TouchInput::_tp          = {-1, -1, false};
bool                TouchInput::_touched     = false;
int16_t             TouchInput::_lastX       = -1;
int16_t             TouchInput::_lastY       = -1;
uint32_t            TouchInput::_lastEventMs = 0;
#endif
