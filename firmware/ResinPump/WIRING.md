# Wiring Diagram — Resin Pump System

## Power Distribution

```
24V DC Power Supply (5A)
  ├── → 24V Rail → BTS7960B VM (motor power)
  ├── → 24V Rail → SSR Input+ (heater power, switched by SSR output)
  └── → LM2596 Buck Converter Input
          └── LM2596 Output (3.3V / 5V)
                ├── 5V  → ESP32 VIN (or USB)
                └── 3.3V → Logic rail for sensors

WARNING: 24V → ESP32 pins = instant chip destruction.
         All sensor signals must be 0–3.3V.
```

---

## ESP32 Pin Assignments

```
ESP32-WROOM-32
┌─────────────────────────────────────────────┐
│ GPIO Pin  │ Function          │ Connected To │
├───────────┼───────────────────┼──────────────┤
│  21 (SDA) │ I2C Data          │ OLED SDA     │
│  22 (SCL) │ I2C Clock         │ OLED SCL     │
│  23 (MOSI)│ SPI Data Out      │ Touch MOSI   │
│  19 (MISO)│ SPI Data In       │ Touch MISO   │
│  18 (CLK) │ SPI Clock         │ Touch CLK    │
│   5       │ Touch CS          │ XPT2046 CS   │
│   4       │ Touch IRQ         │ XPT2046 IRQ  │
│  25       │ PUMP_RPWM (PWM)   │ BTS7960 RPWM │
│  26       │ PUMP_LPWM (PWM)   │ BTS7960 LPWM │
│  27       │ PUMP_R_EN         │ BTS7960 R_EN │
│  14       │ PUMP_L_EN         │ BTS7960 L_EN │
│  32       │ HEATER_SSR        │ SSR Control+ │
│  34       │ THERMISTOR_ADC    │ Voltage div  │
│  35       │ FLOW_SENSOR       │ Hall sensor  │
│  36 (VP)  │ CURRENT_SENSOR    │ ACS712 Vout  │
│  39 (VN)  │ THERMAL_CUTOFF    │ TC Switch    │
│  33       │ BUZZER (optional) │ Piezo +      │
└───────────┴───────────────────┴──────────────┘
```

---

## BTS7960B Motor Driver

```
BTS7960B Module        ESP32
────────────           ─────
RPWM       ────────→   GPIO25  (Forward PWM — 20kHz)
LPWM       ────────→   GPIO26  (Reverse PWM — 20kHz)
R_EN       ────────→   GPIO27  (Forward enable)
L_EN       ────────→   GPIO14  (Reverse enable)
VCC (5V)   ────────→   5V rail
GND        ────────→   Common GND

B+  (motor+) ──────→   24V rail
B-  (motor-) ──────→   GND (through internal driver)
M+  ────────────────→  Pump terminal A
M-  ────────────────→  Pump terminal B

SAFETY: NEVER apply 24V to R_EN / L_EN / RPWM / LPWM.
        These are 5V logic signals. The BTS7960B is logic-level
        compatible; no level shifter needed for 3.3V ESP32.
```

---

## Solid-State Relay (Heater)

```
DC-DC SSR Module
────────────────
Control +  ────→  GPIO32 (via 330Ω resistor — protects ESP32)
Control −  ────→  GND

Load +  ───────→  24V rail
Load −  ───────→  PTC Heater terminal A

PTC Heater terminal B  ────→  GND (24V return)
```

---

## NTC Thermistor (Temperature)

```
3.3V
 │
 ├── 10kΩ resistor (1%)
 │
 ├────────────────────────→  GPIO34 (ADC)
 │
 └── NTC 10kΩ (waterproof probe)
 │
GND

Note: GPIO34 is input-only (no internal pullup).
      The external resistor divider provides the bias.
```

---

## ACS712 Current Sensor

```
ACS712 Module          ESP32
─────────────          ─────
VCC (3.3V) ──────────→ 3.3V rail
GND        ──────────→ GND
VOUT       ──────────→ GPIO36 (ADC — input only)

IP+  ──────────────────→ 24V supply to BTS7960B VM
IP-  ──────────────────→ BTS7960B VM pin
(Current flows from IP+ through IP-)

⚠  If powering ACS712 from 5V:
   VOUT swings 0–5V which EXCEEDS the ESP32 3.3V ADC max.
   Add voltage divider on VOUT:
     VOUT → 10kΩ → GPIO36
                 → 22kΩ → GND
   (Scales 5V → 3.3V)
```

---

## Hall-Effect Flow Sensor

```
Flow Sensor            ESP32
───────────            ─────
VCC (5V)  ───────────→ 5V rail
GND       ───────────→ GND
Signal    ──→ 10kΩ →   GPIO35 (input-only, also connect 10kΩ to 3.3V)

Level shift: If sensor signal is 5V, voltage divider or
             level shifter required (3.3V max on ESP32 ADC pins).
```

---

## Thermal Cutoff Switch (Optional)

```
Normally-closed thermal fuse / cutoff switch

3.3V ──── 10kΩ ──┬──→ GPIO39 (input-only)
                  │
           [N.C. switch]
                  │
                 GND

When the switch OPENS (thermal fault), GPIO39 goes LOW → fault triggered.
Install in thermal contact with the heater or output tubing.
```

---

## OLED Display (SH1106 1.3" I2C)

```
OLED Module            ESP32
───────────            ─────
VCC (3.3V) ──────────→ 3.3V
GND        ──────────→ GND
SDA        ──────────→ GPIO21 (with 4.7kΩ pull-up to 3.3V)
SCL        ──────────→ GPIO22 (with 4.7kΩ pull-up to 3.3V)
```

---

## Touchscreen (XPT2046 Resistive)

```
XPT2046 Module         ESP32
──────────────         ─────
VCC (3.3V) ──────────→ 3.3V
GND        ──────────→ GND
MOSI       ──────────→ GPIO23
MISO       ──────────→ GPIO19
CLK        ──────────→ GPIO18
CS         ──────────→ GPIO5
IRQ        ──────────→ GPIO4
```

---

## Grounding & EMI Notes

- Use a **star ground** topology — all grounds meet at one point near the power supply.
- Add **100nF ceramic caps** across each sensor supply (VCC to GND, close to the sensor).
- Add **10µF electrolytic** across the 3.3V rail.
- Route pump motor wiring away from sensor signal wires to reduce noise.
- Ferrite bead on the ACS712 VOUT line helps reduce switching noise.
