// ============================================================
// RESIN PUMP SYSTEM — config.h
// Pin definitions, constants, and system-wide enumerations.
//
// Target: ESP32-WROOM-32  |  Arduino IDE ≥ 2.0
// Author: Resin Pump Firmware v1.0.0
// ============================================================
#pragma once

// ============================================================
// PIN DEFINITIONS
// ============================================================

// --- I2C Display (SH1106 / SSD1306  1.3" OLED) --------------
#define OLED_SDA_PIN        21
#define OLED_SCL_PIN        22
#define OLED_I2C_ADDR       0x3C    // Alt: 0x3D if ADDR pin pulled high
#define OLED_WIDTH          128
#define OLED_HEIGHT         64

// --- Touchscreen (XPT2046 Resistive — SPI bus) --------------
//     SPI MOSI/MISO/CLK are shared with any other SPI devices
#define TOUCH_CS_PIN        5
#define TOUCH_IRQ_PIN       4
#define SPI_MOSI_PIN        23
#define SPI_MISO_PIN        19
#define SPI_CLK_PIN         18

// --- BTS7960B Motor Driver ----------------------------------
//     RPWM → forward  |  LPWM → reverse
//     NEVER set both R_EN and L_EN HIGH at the same time.
#define PUMP_RPWM_PIN       25    // Forward PWM output
#define PUMP_LPWM_PIN       26    // Reverse PWM output
#define PUMP_R_EN_PIN       27    // Forward enable (active HIGH)
#define PUMP_L_EN_PIN       14    // Reverse enable (active HIGH)

// --- Solid-State Relay (24V PTC Heater) ---------------------
#define HEATER_SSR_PIN      32    // Digital output, active HIGH

// --- Temperature — Waterproof 10K NTC Thermistor ------------
//     Wiring: 3.3V → 10K resistor → ADC_PIN → NTC → GND
#define THERMISTOR_PIN      34    // ADC1_CH6 (input-only GPIO)

// --- Hall-Effect Flow Sensor --------------------------------
#define FLOW_SENSOR_PIN     35    // Interrupt-capable input

// --- Current Sensor — ACS712 --------------------------------
//     Power ACS712 from 3.3V to keep Vout within ADC range.
//     If powered from 5V, add 2:3 voltage divider on output.
#define CURRENT_SENSOR_PIN  36    // ADC1_CH0 / VP (input-only)

// --- Safety -------------------------------------------------
#define THERMAL_CUTOFF_PIN  39    // Normally-closed switch, input-only GPIO
                                  // Active LOW when cutoff opens
#define BUZZER_PIN          33    // Optional piezo buzzer, active HIGH

// ============================================================
// PWM / LEDC CONFIGURATION
// ============================================================
#define PWM_FREQUENCY       20000   // 20 kHz — inaudible switching
#define PWM_RESOLUTION_BITS 8       // 0–255 duty range
#define PWM_CHANNEL_FWD     0       // LEDC channel for RPWM
#define PWM_CHANNEL_REV     1       // LEDC channel for LPWM
#define PWM_MAX             255

// ============================================================
// PUMP SPEED PRESETS  (0–255)
// ============================================================
#define SPEED_LOW           64      // ~25 %
#define SPEED_MEDIUM        128     // ~50 %
#define SPEED_HIGH          204     // ~80 %
#define SPEED_MIN           30      // Minimum speed to overcome stall
#define SPEED_DEFAULT       SPEED_MEDIUM

// Direction-change dead-time to protect the BTS7960B
#define DIR_CHANGE_DELAY_MS 500

// ============================================================
// HEATER / TEMPERATURE
// ============================================================
#define TEMP_SETPOINT_DEFAULT   35.0f   // °C
#define TEMP_HYSTERESIS_DEFAULT  1.0f   // ±°C around setpoint
#define TEMP_OVERHEAT_DEFAULT   50.0f   // °C — emergency shutoff
#define TEMP_MAX_ALLOWED        55.0f   // Hard ceiling for setpoint UI
#define TEMP_MIN_ALLOWED         0.0f   // Hard floor  for setpoint UI

// NTC thermistor parameters (standard 10K NTC, B3950)
#define NTC_NOMINAL_OHMS        10000   // Resistance at T_nominal
#define NTC_NOMINAL_TEMP_C      25.0f   // °C
#define NTC_BETA                3950    // Beta coefficient
#define NTC_SERIES_OHMS         10000   // Series resistor value
#define ADC_RESOLUTION          4095    // 12-bit ADC (ESP32)

// ============================================================
// ACS712 CURRENT SENSOR
// ============================================================
// Choose sensitivity matching your module version:
//   05A module → 0.185 V/A
//   20A module → 0.100 V/A
//   30A module → 0.066 V/A
#define ACS712_SENSITIVITY      0.100f  // V/A  — 20A module default
#define ACS712_VCC              3.3f    // Sensor supply voltage
#define ACS712_ZERO_OFFSET      (ADC_RESOLUTION / 2)  // Mid-scale at 0 A
#define CURRENT_AVG_SAMPLES     16      // ADC samples to average
#define CURRENT_STALL_AMPS      4.5f    // Threshold for stall/jam fault
#define CURRENT_JAM_HOLD_MS     2000    // Sustained overcurrent → jam fault

// ============================================================
// FLOW SENSOR
// ============================================================
// Typical YF-S201: ~7.5 pulses/sec per L/min ≈ 450 pulses/ml at low flow.
// Real calibration overrides this via the Calibration screen.
#define FLOW_PULSES_PER_ML_DEF  450
#define FLOW_RATE_WINDOW_MS     1000    // Sliding window for flow-rate calc
#define NO_FLOW_FAULT_MS        5000    // Pump-on with no flow → fault

// ============================================================
// CALIBRATION
// ============================================================
#define CAL_RUN_TIME_MS         10000   // Pump runs 10 s during calibration
#define CAL_DEFAULT_ML_PER_SEC  0.50f   // Until user calibrates

// ============================================================
// DISPENSE LIMITS
// ============================================================
#define DISPENSE_MAX_TIME_SEC   3600    // 1 hour max timed dispense
#define DISPENSE_MAX_VOL_ML     9999.0f
#define MAX_CONTINUOUS_RUN_MIN  60      // Watchdog hard stop

// ============================================================
// DISPLAY / UI TIMING
// ============================================================
#define DISPLAY_REFRESH_MS      100     // 10 Hz display update
#define SENSOR_POLL_MS          50      // 20 Hz sensor read
#define TOUCH_DEBOUNCE_MS       200     // Minimum ms between touch events
#define SCREEN_TIMEOUT_MS       30000   // Auto-return to home after idle

// ============================================================
// NVS (Non-Volatile Storage) KEYS
// ============================================================
#define NVS_NAMESPACE           "rpump"
#define NVS_CAL_ML_PER_SEC      "cal_mps"
#define NVS_TEMP_SETPOINT       "tmp_sp"
#define NVS_TEMP_HYST           "tmp_hy"
#define NVS_OVERHEAT_TEMP       "tmp_oh"
#define NVS_AUTO_REV_EN         "ar_en"
#define NVS_AUTO_REV_TIME_MS    "ar_tms"
#define NVS_AUTO_REV_SPEED      "ar_spd"
#define NVS_SPEED_LOW           "sp_lo"
#define NVS_SPEED_MED           "sp_md"
#define NVS_SPEED_HIGH          "sp_hi"
#define NVS_LAST_SPEED          "sp_last"

// ============================================================
// ENUMERATIONS
// ============================================================

enum ScreenID : uint8_t {
    SCREEN_HOME       = 0,
    SCREEN_DISPENSE   = 1,
    SCREEN_HEATER     = 2,
    SCREEN_AUTO_REV   = 3,
    SCREEN_CALIBRATE  = 4,
    SCREEN_DIAG       = 5,
    SCREEN_FAULT      = 6,
    SCREEN_COUNT      = 7
};

enum FaultCode : uint8_t {
    FAULT_NONE            = 0,
    FAULT_NO_FLOW         = 1,
    FAULT_PUMP_JAM        = 2,
    FAULT_OVER_TEMP       = 3,
    FAULT_THERMAL_CUTOFF  = 4,
    FAULT_OVERCURRENT     = 5,
    FAULT_SENSOR_ERROR    = 6
};

enum PumpDirection : uint8_t {
    PUMP_STOPPED  = 0,
    PUMP_FORWARD  = 1,
    PUMP_REVERSE  = 2
};

enum DispenseMode : uint8_t {
    DISPENSE_MANUAL  = 0,
    DISPENSE_TIMED   = 1,
    DISPENSE_VOLUME  = 2
};

enum CalibState : uint8_t {
    CAL_IDLE      = 0,
    CAL_RUNNING   = 1,
    CAL_WAITING   = 2,   // Waiting for user to enter measured volume
    CAL_COMPLETE  = 3
};
