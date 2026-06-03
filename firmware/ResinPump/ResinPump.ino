// ============================================================
// RESIN PUMP SYSTEM — ResinPump.ino
// ============================================================
//
// UV Resin Dispensing System
// Hardware: ESP32-WROOM-32 + BTS7960B + PTC Heater + SSR
//           SH1106 1.3" OLED + XPT2046 Touch + ACS712 + NTC
//
// Architecture: Cooperative multitasking via millis() timers.
//   NO delay() calls in the main loop.  All subsystems are
//   non-blocking. Safety checks run every 50 ms.
//
// Boot sequence:
//   1. Load NVS settings (or defaults on first boot).
//   2. Initialise all hardware.
//   3. Verify sensor health.
//   4. Enter main loop — all outputs OFF.
//
// Dispense state machine:
//   IDLE → DISPENSING → [AUTO_REVERSE] → IDLE
//
// ============================================================

#include <Wire.h>
#include <SPI.h>
#include <esp_task_wdt.h>          // Hardware watchdog

// Include order matters — lower layers first.
#include "config.h"
#include "storage_manager.h"
#include "temperature_sensor.h"   // No dependencies
#include "flow_sensor.h"           // No dependencies
#include "current_sensor.h"        // No dependencies
#include "pump_control.h"          // Depends on storage_manager
#include "heater_control.h"        // Depends on temperature_sensor, storage_manager
#include "safety_manager.h"        // Depends on all sensors + pump/heater
#include "calibration.h"           // Depends on pump_control, flow_sensor
#include "touch_input.h"           // Depends on SPI
#include "display_ui.h"            // Depends on everything above

// ============================================================
// DISPENSE STATE MACHINE
// ============================================================
enum DispenseState : uint8_t {
    DS_IDLE         = 0,
    DS_DISPENSING   = 1,
    DS_AUTO_REVERSE = 2,
    DS_COMPLETE     = 3
};

static DispenseState g_dispenseState   = DS_IDLE;
static uint32_t      g_dispenseStartMs = 0;
static float         g_targetVolume    = 0.0f;
static uint32_t      g_targetTimeMs    = 0;

// ============================================================
// FORWARD DECLARATIONS
// ============================================================
static void initHardware();
static void initWatchdog();
static void updateDispenseMachine();
static void startDispense(DispenseMode mode, uint32_t timeSec, float volMl);
static void stopDispense();
static void runAutoReverse();
static void printBanner();

// ============================================================
// SETUP
// ============================================================
void setup() {
    Serial.begin(115200);
    delay(200);
    printBanner();

    // ---- 1. Load persistent settings -----------------------
    if (StorageManager::load()) {
        Serial.println("[NVS] Settings loaded from flash.");
    } else {
        Serial.println("[NVS] Flash empty — using defaults.");
        StorageManager::save();
    }

    // ---- 2. Initialise I2C & SPI buses ---------------------
    Wire.begin(OLED_SDA_PIN, OLED_SCL_PIN);
    Wire.setClock(400000);             // 400 kHz fast mode

    SPI.begin(SPI_CLK_PIN, SPI_MISO_PIN, SPI_MOSI_PIN);

    // ---- 3. Initialise all subsystems ----------------------
    initHardware();

    // ---- 4. Load calibration into flow sensor ---------------
    FlowSensor::setPulsesPerMl(StorageManager::settings.cal_ml_per_sec > 0
                               ? StorageManager::settings.cal_ml_per_sec * FLOW_PULSES_PER_ML_DEF
                               : FLOW_PULSES_PER_ML_DEF);

    // ---- 5. Start hardware watchdog (8 second timeout) ------
    initWatchdog();

    Serial.println("[BOOT] System ready.");
}

// ============================================================
// MAIN LOOP
// ============================================================
void loop() {
    esp_task_wdt_reset();   // Keep watchdog happy every iteration

    // --- 1. Read all sensors (non-blocking) -----------------
    TemperatureSensor::update();
    FlowSensor::update();
    CurrentSensor::update();

    // --- 2. Safety arbitration (must run before actuators) --
    bool pumpRunning = PumpControl::isRunning() &&
                       PumpControl::getDirection() == PUMP_FORWARD;
    SafetyManager::update(pumpRunning);

    // If faulted, nothing below should run — safety already stopped outputs.
    if (SafetyManager::isFaulted()) {
        DisplayUI::update();
        DisplayUI::processTouches();
        PumpControl::update();       // Still needs to service direction-change timer
        return;
    }

    // --- 3. Actuator updates --------------------------------
    PumpControl::update();           // Direction-change dead-time
    HeaterControl::update();         // Hysteresis temperature control

    // --- 4. Calibration state machine -----------------------
    CalibrationManager::update();

    // --- 5. Dispense state machine --------------------------
    updateDispenseMachine();

    // --- 6. Check if UI triggered a dispense ----------------
    if (DisplayUI::_dispenseGo) {
        DisplayUI::_dispenseGo = false;
        startDispense(DisplayUI::dispenseMode,
                      DisplayUI::dispenseTimeSec,
                      DisplayUI::dispenseVolMl);
    }

    // --- 7. Display + touch ---------------------------------
    DisplayUI::update();
    DisplayUI::processTouches();
}

// ============================================================
// HARDWARE INITIALISATION
// ============================================================
static void initHardware() {
    TemperatureSensor::begin();
    FlowSensor::begin();
    CurrentSensor::begin();
    PumpControl::begin();       // All pump outputs set LOW
    HeaterControl::begin();     // SSR output set LOW
    SafetyManager::begin();
    CalibrationManager::begin();
    TouchInput::begin();
    DisplayUI::begin();

    // Sync display shadow values with loaded settings
    DisplayUI::editSetpoint       = StorageManager::settings.temp_setpoint;
    DisplayUI::editHysteresis     = StorageManager::settings.temp_hysteresis;
    DisplayUI::editOverheat       = StorageManager::settings.overheat_temp;
    DisplayUI::editAutoRevEnabled = StorageManager::settings.auto_rev_enabled;
    DisplayUI::editAutoRevTimeMs  = StorageManager::settings.auto_rev_time_ms;
    DisplayUI::editAutoRevSpeed   = StorageManager::settings.auto_rev_speed;

    Serial.println("[INIT] All subsystems initialised.");
}

// ============================================================
// HARDWARE WATCHDOG (8 s timeout)
// ============================================================
static void initWatchdog() {
    esp_task_wdt_init(8, true);    // 8 second timeout, panic on expire
    esp_task_wdt_add(NULL);        // Subscribe the main (loop) task
    Serial.println("[WDT] Watchdog initialised (8 s).");
}

// ============================================================
// DISPENSE STATE MACHINE
// ============================================================
static void updateDispenseMachine() {
    uint32_t now = millis();

    switch (g_dispenseState) {

        case DS_IDLE:
            break;

        // ---- Dispensing (timed or volume mode) ---------------
        case DS_DISPENSING: {
            bool done = false;
            if (DisplayUI::dispenseMode == DISPENSE_TIMED) {
                done = (now - g_dispenseStartMs) >= g_targetTimeMs;
            } else {
                done = FlowSensor::getVolumeDispensedMl() >= g_targetVolume;
            }

            if (done) {
                PumpControl::stop();
                if (StorageManager::settings.auto_rev_enabled) {
                    g_dispenseState = DS_AUTO_REVERSE;
                    g_dispenseStartMs = now;
                    runAutoReverse();
                } else {
                    g_dispenseState = DS_COMPLETE;
                }
            }
            break;
        }

        // ---- Auto-reverse (retract resin to prevent drip) ---
        case DS_AUTO_REVERSE:
            if ((now - g_dispenseStartMs) >= StorageManager::settings.auto_rev_time_ms) {
                PumpControl::stop();
                g_dispenseState = DS_COMPLETE;
                Serial.println("[DISPENSE] Complete with auto-reverse.");
            }
            break;

        // ---- Complete — one-shot notification then back to idle
        case DS_COMPLETE:
            g_dispenseState = DS_IDLE;
            FlowSensor::resetVolume();
            Serial.println("[DISPENSE] Idle.");
            break;
    }
}

static void startDispense(DispenseMode mode, uint32_t timeSec, float volMl) {
    if (SafetyManager::isFaulted()) return;
    if (g_dispenseState != DS_IDLE) return;

    FlowSensor::resetVolume();
    g_targetTimeMs    = timeSec * 1000UL;
    g_targetVolume    = volMl;
    g_dispenseStartMs = millis();
    g_dispenseState   = DS_DISPENSING;

    uint8_t speed = StorageManager::settings.last_speed;
    if (speed < SPEED_MIN) speed = SPEED_MEDIUM;
    PumpControl::forward(speed);

    Serial.printf("[DISPENSE] Start — mode:%d time:%lus vol:%.1fml\n",
                  (int)mode, timeSec, volMl);
}

static void stopDispense() {
    PumpControl::stop();
    g_dispenseState = DS_IDLE;
    FlowSensor::resetVolume();
    Serial.println("[DISPENSE] Manually stopped.");
}

static void runAutoReverse() {
    PumpControl::reverse(StorageManager::settings.auto_rev_speed);
    Serial.printf("[DISPENSE] Auto-reverse %dms @ %d%%\n",
                  StorageManager::settings.auto_rev_time_ms,
                  (StorageManager::settings.auto_rev_speed * 100) / PWM_MAX);
}

// ============================================================
// STARTUP BANNER
// ============================================================
static void printBanner() {
    Serial.println("\n================================================");
    Serial.println(" RESIN PUMP SYSTEM  v1.0.0");
    Serial.println(" ESP32-WROOM-32  |  Arduino Core");
    Serial.println("================================================");
    Serial.printf(" Chip: %s  Rev: %d\n",
                  ESP.getChipModel(), ESP.getChipRevision());
    Serial.printf(" Flash: %d MB  PSRAM: %d KB\n",
                  ESP.getFlashChipSize() / (1024 * 1024),
                  ESP.getPsramSize() / 1024);
    Serial.printf(" Free heap: %d bytes\n", ESP.getFreeHeap());
    Serial.println("================================================\n");
}
