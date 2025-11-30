# Arduino Watchdog Timer Lock Controller

## Overview
This project implements a low‑power watchdog‑based timer system on Arduino hardware to control external devices such as gate unlock solenoids or latch locks.  
The design emphasizes ultra‑low power operation, accurate timekeeping through periodic calibration, and a simple LCD + button interface for configuration.

---

## Features
- Watchdog‑driven timing  
  Uses the AVR watchdog timer (8‑second tick) as the primary time base, with periodic calibration against `micros()` for improved accuracy.
  
- Multiple logical locks  
  Supports up to 3 independent countdown timers

- LCD interface  
  - Displays battery voltage or clock time (alternating every 3 seconds).  
  - Provides menus for lock selection, timer setup, clock adjustment, and calibration status.

- Button controls  
  - Up / Down: Navigate or adjust values  
  - Left / Right: Confirm, cancel, or enter reset/calibration menus  
  - Up + Down together: Enter clock adjustment mode

- Low‑power sleep modes  
  - LCD and peripherals are powered down after inactivity  
  - Wake sources: watchdog tick or button press  
  - Staged restore logic ensures smooth LCD re‑initialization after wake

- Calibration  
  - Initial calibration after a short warm‑up delay  
  - Subsequent recalibration every hour  
  - Results stored in `tickMicrosAvg` and used to refine watchdog tick length

---

## Hardware Connections
- Lock output pin: Digital pin 4 (shared by all locks). Connect to a driver circuit for your solenoid or latch lock.  
- LCD: Standard 16×2 character LCD driven via `LiquidCrystal` library.  
- Buttons:  
  - Right → A0  
  - Left → A1  
  - Up → D3 (INT1)  
  - Down → D2 (INT0)  
- LCD VCC: Driven from A3 for power control  
- Other peripherals: ADC used for battery voltage measurement

---

## Software States
The system runs as a state machine with the following modes:
- LOCK_SELECT – Choose which lock to configure or run  
- SET_TIME – Set countdown hours, minutes, seconds  
- RUNNING – Active countdown, lock triggers when time expires  
- CANCEL_PROMPT – Option to cancel/reset timers  
- SET_CLOCK – Adjust system clock (entered by holding Up + Down)  
- CALIBRATION – Shows calibration progress and results

---

## Lock Trigger Behavior
- When a countdown reaches zero, the lock output pin is pulsed HIGH for 500 ms  
- LCD displays a “Lock Triggered!” message  
- After the pulse, the pin returns LOW

---

## Power Management
- LCD and peripherals are powered down after period of inactivity  
- Wake sources:  
  - Button press → staged restore of LCD and peripherals  
  - Watchdog tick → background countdown update, no LCD activity  
- Sleep modes:  
  - Idle sleep during calibration or active pulse  
  - Power‑down sleep during inactivity

---

## Accuracy
- Watchdog ticks are nominally ~8 seconds  
- Calibration refines tick length to within about 200 ppm (≈17 seconds drift per day)  
- Battery voltage is displayed for monitoring system health

---

## Watchdog Timer Accuracy
The AVR watchdog timer uses an internal RC oscillator that is not crystal‑controlled.  
Typical accuracy is only about ±10%, which corresponds to roughly ±100,000 ppm.  
Without calibration, this can lead to significant time drift daily.

By adding periodic calibration against the main clock (`micros()`), this project improves accuracy to around 200 ppm (≈17 seconds drift per day).  
This makes the watchdog‑based timing practical for long‑running countdowns while still keeping power consumption very low.

---

## Usage
1. Power on the Arduino. LCD shows “Lock Timer”  
2. Select a lock using Up/Down  
3. Press Right to set a timer  
4. Adjust hours/minutes/seconds with Up/Down  
5. Confirm with Right → countdown starts  
6. When time expires, lock output pin pulses HIGH to trigger solenoid/latch  
7. Hold Up + Down to adjust system clock  
8. Use Left/Right to cancel or reset timers

---

## Customization
- Change `lockPin` to match your hardware wiring  
- Adjust pulse duration in `updateLocks()` if your solenoid requires longer activation  
- Modify `calibrationPeriod` for more or less frequent recalibration  
- EEPROM storage can be added to persist calibration values across resets

---

## Notes
- Ensure solenoids are driven via a transistor/MOSFET + flyback diode — do not connect directly to Arduino pins  
- Calibration requires stable power and clock prescaler settings  
- Accuracy is limited by watchdog oscillator stability; expect around 200 ppm after calibration
