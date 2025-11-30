// --- Part 1: Includes, Globals, Enums ---

#include <LiquidCrystal.h>
#include <avr/sleep.h>
#include <avr/wdt.h>
#include <avr/interrupt.h>
#include <avr/power.h

// LCD pins
const int rs = 12, en = 11, d4 = 7, d5 = 8, d6 = A2, d7 = 10;
LiquidCrystal lcd(rs, en, d4, d5, d6, d7);

// Lock pins
const int lockPins[3] = {4, 5, 6};

// Buttons
const int btnRight = A0;
const int btnLeft  = A1;
const int btnUp    = 3;  // INT1
const int btnDown  = 2;  // INT0

// LCD VCC driven from pin A3
const int lcdVccPin = A3;
unsigned long lastButtonPress = 0;

// State machine
enum MenuState { LOCK_SELECT, SET_TIME, RUNNING, CANCEL_PROMPT, SET_CLOCK, CALIBRATION };
MenuState menuState = LOCK_SELECT;
MenuState lastState = LOCK_SELECT;

// Watchdog flags
volatile bool watchdogTick = false;
volatile bool wokeFromButton = false;
volatile bool wokeFromWDT = false;

// Countdown timers
volatile uint32_t countdown[3] = {0,0,0};
bool lockActive[3] = {false,false,false};
unsigned long lockPulseStart[3] = {0,0,0};

// Pulse control
bool pulseActive = false;
unsigned long pulseStart = 0;

int currentLock = 0;
int fieldIndex = 0;
bool cancelChoice = false;

int setHours[3]   = {0,0,0};
int setMinutes[3] = {0,0,0};
int setSeconds[3] = {0,0,0};

// Store original starting values for each lock
uint32_t startHours[3]   = {0,0,0};
uint32_t startMinutes[3] = {0,0,0};
uint32_t startSeconds[3] = {0,0,0};
uint32_t startCountdown[3] = {0,0,0}; // ms value

bool displayActive = true; // track if LCD is active
bool lcdReady = true;      // guard to ensure LCD is initialized

// Message display state
bool showingMessage = false;
unsigned long lastMessageStart = 0;

    // Global clock state
uint32_t clockMillis = 0;   // total ms since midnight
int clockHours = 0;
int clockMinutes = 0;
int clockSeconds = 0;
// temp time for clock set
int tempHours = 0;
int tempMinutes = 0;
int tempSeconds = 0;

// Alternate display toggle for LOCK_SELECT
static bool showVoltage = true;
static unsigned long lastAlt = 0;

// Extra flag
bool globalResetPrompt = false;

// --- Watchdog calibration variables ---
uint32_t tickMicrosAvg = 8250000UL;     // default ~8.000s per watchdog tick (in microseconds)
const unsigned long calibrationPeriod = 3600000UL; // 60 minutes
const unsigned long firstCalibrationDelay = 0UL; // optional delay for loop stability
uint32_t lastTickMicros = 0;
uint32_t calibSum = 0;
uint8_t  calibCount = 0;
const uint8_t calibSamplesTarget = 8;
bool calibrating = false;               // don’t start calibration immediately
uint32_t lastCalibrationClock = 0;
bool firstCalibrationDone = false;
uint32_t caltime_elapsed = 0;

uint16_t clockDivide = 1;  // default ÷1 for CLKPR scale adjustment

// --- Part 2: Setup, Sleep Helpers, Watchdog ---

ISR(WDT_vect) { 
  wokeFromWDT = true; 
  watchdogTick = true; 
}

void wakeISR() {
  wokeFromButton = true;
  lastButtonPress = millis();
}

void setupWatchdog8s() {
  MCUSR = 0;
  WDTCSR |= (1 << WDCE) | (1 << WDE);
  WDTCSR = (1 << WDIE) | (1 << WDP3) | (1 << WDP0); // 8s tick
}

void updateClockDivide() {
  // Mask out prescaler bits (CLKPS3..0)
  uint8_t prescaleBits = CLKPR & 0x0F;

  // Lookup table for divide factors
  static const uint16_t prescaleTable[9] = {
    1,    // 0x00 → ÷1
    2,    // 0x01 → ÷2
    4,    // 0x02 → ÷4
    8,    // 0x03 → ÷8
    16,   // 0x04 → ÷16
    32,   // 0x05 → ÷32
    64,   // 0x06 → ÷64
    128,  // 0x07 → ÷128
    256   // 0x08 → ÷256
  };

  if (prescaleBits <= 8) {
    clockDivide = prescaleTable[prescaleBits];
  } else {
    clockDivide = 1; // fallback
  }
}

void setup() {
  //Set locks low on startup
  for (int i=0;i<3;i++) {
    pinMode(lockPins[i], OUTPUT);
    digitalWrite(lockPins[i], LOW);
  }
  // Power LCD on at startup
  pinMode(13, OUTPUT);      
  digitalWrite(13, LOW);    
  pinMode(lcdVccPin, OUTPUT);
  digitalWrite(lcdVccPin, HIGH);

  delay(50); // allow LCD power to stabilize

  lcd.begin(16,2);
  lcd.print("Lock Timer");

  delay(2000);
  // Set relative clock 
  CLKPR = 0x80;
  CLKPR = 0x00;
  // Update variable
  updateClockDivide();
  tickMicrosAvg = tickMicrosAvg / clockDivide;

  pinMode(btnLeft, INPUT_PULLUP);
  pinMode(btnRight, INPUT_PULLUP);
  pinMode(btnUp, INPUT_PULLUP);
  pinMode(btnDown, INPUT_PULLUP);

  lastButtonPress = millis();

  attachInterrupt(digitalPinToInterrupt(btnUp), wakeISR, LOW);
  attachInterrupt(digitalPinToInterrupt(btnDown), wakeISR, LOW);

  setupWatchdog8s();
  sei();

  lastCalibrationClock = clockMillis;   // reference point
  calibrating = false;    
  refreshLCD();
}

// --- Sleep helpers ---
void preparePinsForSleep() {
  cli(); // block interrupts during pin change

  // Put LCD signal pins high-Z
  pinMode(rs, INPUT);
  pinMode(en, INPUT);
  pinMode(d4, INPUT);
  pinMode(d5, INPUT);
  pinMode(d6, INPUT);
  pinMode(d7, INPUT);

  // Cut LCD VCC
  pinMode(lcdVccPin, INPUT);
  digitalWrite(lcdVccPin, LOW);

  // Lock pins low
  for (int i=0;i<3;i++) {
    pinMode(lockPins[i], OUTPUT);
    digitalWrite(lockPins[i], LOW);
  }

  // Keep wake buttons active
  pinMode(btnUp, INPUT_PULLUP);
  pinMode(btnDown, INPUT_PULLUP);

  displayActive = false;
  lcdReady = false;

  // turn off peripherals
  ADCSRA &= ~_BV(ADEN);     // ADC off
  ACSR |= _BV(ACD);         // comparator off
  PRR |= _BV(PRADC) | _BV(PRSPI) | _BV(PRTWI) | _BV(PRTIM1) | _BV(PRTIM2);

  sei(); // re-enable interrupts
  delay(20); // let hardware settle before sleep
}

void stagedRestoreAfterButtonWake() {
  wokeFromButton = false;
  cli(); // pause interrupts during reconfig

  // Re-enable peripherals after wake
  PRR &= ~(_BV(PRADC) | _BV(PRSPI) | _BV(PRTWI) | _BV(PRTIM1) | _BV(PRTIM2));
  ACSR &= ~_BV(ACD);        
  ADCSRA |= _BV(ADEN);      

  // Power LCD back on first
  pinMode(lcdVccPin, OUTPUT);
  digitalWrite(lcdVccPin, HIGH);

  sei();
  delay(50); // allow LCD VCC to stabilize

  // Restore LCD signal pins
  pinMode(rs, OUTPUT);
  pinMode(en, OUTPUT);
  pinMode(d4, OUTPUT);
  pinMode(d5, OUTPUT);
  pinMode(d6, OUTPUT);
  pinMode(d7, OUTPUT);

  // Restore lock pins
  for (int i=0;i<3;i++) {
    pinMode(lockPins[i], OUTPUT);
    digitalWrite(lockPins[i], LOW);
  }

  // Restore buttons
  pinMode(btnLeft, INPUT_PULLUP);
  pinMode(btnRight, INPUT_PULLUP);
  pinMode(btnUp, INPUT_PULLUP);
  pinMode(btnDown, INPUT_PULLUP);

  delay(30); // extra settle time

  lcd.begin(16,2);
  delay(150); // let LCD controller initialize
    
  lcdReady = true;
  displayActive = true;
  refreshLCD();
  lastButtonPress = millis();
}

// --- Part 3: Main Loop, Watchdog Tick, Locks ---

void loop() {
  if (watchdogTick) {
    watchdogTick = false;

    // --- Watchdog calibration ---
    uint32_t nowMicros = micros();
    uint32_t delta = nowMicros - lastTickMicros;
    lastTickMicros = nowMicros;


    if (calibrating) {
      if (menuState != CALIBRATION) {
        menuState = CALIBRATION;
        refreshLCD();
      }
      calibCount++;
      if (calibCount >= 3) {
        calibSum += delta;
        if (calibCount >= (calibSamplesTarget + 3)) {
          tickMicrosAvg = calibSum / (calibCount - 2);
          calibrating = false;
          calibSum = 0;
          calibCount = 0;
          lastCalibrationClock = clockMillis;   // mark when calibration finished
          menuState = LOCK_SELECT;
          lastAlt = millis();   // reset alternation
          refreshLCD();
        }
      }
    }

    const uint32_t tickMillis = (tickMicrosAvg / 1000UL + 6UL) * clockDivide;

    // --- Countdown update ---
    for (int i=0; i<3; i++) {
      if (countdown[i] > 0) {
        if (countdown[i] > tickMillis) {
          countdown[i] -= tickMillis;
        } else {
          countdown[i] = 0;
          triggerLock(i);
        }
      }
    }

    // --- Software clock update ---
    clockMillis += tickMillis;
    uint32_t totalSeconds = clockMillis / 1000;
    clockSeconds = totalSeconds % 60;
    clockMinutes = (totalSeconds / 60) % 60;
    clockHours   = (totalSeconds / 3600) % 24;

    if (displayActive && lcdReady && menuState == RUNNING) {
      refreshLCD();
    }
  }

  // --- Calibration scheduling ---
  if (!calibrating) {
    caltime_elapsed = clockMillis - lastCalibrationClock;

    // First calibration after warm-up delay
    if (!firstCalibrationDone && caltime_elapsed >= firstCalibrationDelay) {
      calibrating = true;
      calibSum = 0;
      calibCount = 0;
      lastCalibrationClock = clockMillis;
      firstCalibrationDone = true;
    } else if (firstCalibrationDone && caltime_elapsed >= calibrationPeriod) {
      calibrating = true;
      calibSum = 0;
      calibCount = 0;
      lastCalibrationClock = clockMillis;
    }
  }

  // --- Button checks ---
  checkButton(btnDown, 0, handleDown);
  checkButton(btnUp,   1, handleUp);
  checkButton(btnLeft, 2, handleLeft);
  checkButton(btnRight,3, handleRight);

  // --- Combo check: Up + Down together enters SET_CLOCK ---
  if (!calibrating && digitalRead(btnUp)==LOW && digitalRead(btnDown)==LOW) {
    menuState = SET_CLOCK;
    fieldIndex = 0;
    tempHours   = clockHours % 24;
    tempMinutes = clockMinutes % 60;
    tempSeconds = clockSeconds % 60;
    if (displayActive && lcdReady) refreshLCD();
  }

  if (menuState != lastState) {
    if (displayActive && lcdReady) refreshLCD();
    lastState = menuState;
  }

  updateLocks();
  updateDisplaySeconds();

  if (showingMessage && millis() - lastMessageStart >= 3000) {
    showingMessage = false;
    menuState = LOCK_SELECT;
    refreshLCD();
  }

  // --- Periodic refresh for LOCK_SELECT top row ---
  static unsigned long lastRefresh = 0;
  if ((menuState == LOCK_SELECT || menuState == CALIBRATION) && displayActive && lcdReady) {
    if (millis() - lastRefresh >= 1000) {
      refreshLCD();
      lastRefresh = millis();
    }
  }

  // --- Sleep logic ---
  if (pulseActive) {
    set_sleep_mode(SLEEP_MODE_IDLE);
    sleep_enable();
    sleep_cpu();
    sleep_disable();
  } else if (calibrating) {
    // stay in light idle sleep during calibration
    set_sleep_mode(SLEEP_MODE_IDLE);
    sleep_enable();
    sleep_cpu();
    sleep_disable();
      // NEW: handle button wake while calibrating
    if (wokeFromButton) {
      wokeFromButton = false;
      stagedRestoreAfterButtonWake();
    }
  } else if (millis() - lastButtonPress >= 20000) {
    // only allow deep sleep if calibration is finished
    preparePinsForSleep();
    set_sleep_mode(SLEEP_MODE_PWR_DOWN);
    sleep_enable();
    cli();
    sleep_bod_disable();
    sei();
    sleep_cpu();
    sleep_disable();

    if (wokeFromButton) {
      wokeFromButton = false;
      stagedRestoreAfterButtonWake();
    } else if (wokeFromWDT) {
      wokeFromWDT = false;
      // countdown handled above, no LCD activity
    }
  } else {
    set_sleep_mode(SLEEP_MODE_IDLE);
    sleep_enable();
    sleep_cpu();
    sleep_disable();
  }
}


// --- Lock pulse update ---
void updateLocks() {
  unsigned long now = millis();
  if (pulseActive && (now - pulseStart >= 500)) {
    for (int i=0;i<3;i++) {
      if (lockActive[i]) {
        digitalWrite(lockPins[i], LOW);
        lockActive[i] = false;
      }
    }
    pulseActive = false;
  }
}

// --- Residual 1s display updates ---
unsigned long lastSecondUpdate = 0;
void updateDisplaySeconds() {
  if (!displayActive || !lcdReady) return;
  if (menuState == RUNNING && countdown[currentLock] > 0) {
    unsigned long now = millis();
    if (now - lastSecondUpdate >= 1000) {
      lastSecondUpdate = now;
      uint32_t secs = countdown[currentLock] / 1000;
      lcd.setCursor(0,1);
      printTime(secs/3600, (secs%3600)/60, secs%60);
    }
  }
}

// --- Part 4a: Button Debounce & Repeat Logic ---

// Debounce + repeat state
unsigned long lastPressTime[4] = {0,0,0,0};
const unsigned long debounceMs = 150;

unsigned long pressStartTime[4] = {0,0,0,0};
unsigned long nextRepeatTime[4] = {0,0,0,0};
bool buttonHeld[4] = {false,false,false,false};

// Tunables
const unsigned long initialRepeatDelay = 400;  // ms before first auto-repeat
const unsigned long repeatPeriodSlow   = 150;  // ms for 0.4–1.5 s
const unsigned long repeatPeriodFast   = 60;   // ms after 1.5 s held
const unsigned long accelerateAt       = 1500; // ms threshold for fast repeat

// --- Button check helper ---
void checkButton(int pin, int index, void (*handler)()) {
  unsigned long now = millis();
  bool pressed = (digitalRead(pin) == LOW);

  if (pressed) {
    if (!buttonHeld[index]) {
      // First press
      if (now - lastPressTime[index] > debounceMs) {
        buttonHeld[index] = true;
        pressStartTime[index] = now;
        nextRepeatTime[index] = now + initialRepeatDelay;

        handler();
        if (displayActive && lcdReady) refreshLCD();

        lastPressTime[index] = now;
        lastButtonPress = now;

        // Disable further interrupts while held
        detachInterrupt(digitalPinToInterrupt(btnUp));
        detachInterrupt(digitalPinToInterrupt(btnDown));
      }
    } else {
      // Held: auto-repeat
      unsigned long heldMs = now - pressStartTime[index];
      unsigned long period = (heldMs >= accelerateAt) ? repeatPeriodFast : repeatPeriodSlow;

      if (now >= nextRepeatTime[index]) {
        handler();
        if (displayActive && lcdReady) refreshLCD();

        nextRepeatTime[index] += period;
        lastButtonPress = now;
      }
    }
  } else {
    // Released: clear hold state and re-enable interrupts
    if (buttonHeld[index]) {
      buttonHeld[index] = false;
      attachInterrupt(digitalPinToInterrupt(btnUp), wakeISR, LOW);
      attachInterrupt(digitalPinToInterrupt(btnDown), wakeISR, LOW);
    }
  }
}

// --- Part 4b: Button Handlers & Helpers ---

void handleUp() {
  if (calibrating) return;
  switch(menuState) {
    case LOCK_SELECT:
      currentLock = (currentLock+1)%3;
      break;
    case SET_TIME:
      if (fieldIndex==0) setHours[currentLock] = (setHours[currentLock]+1)%1000;
      else if (fieldIndex==1) setMinutes[currentLock] = (setMinutes[currentLock]+1)%60;
      else if (fieldIndex==2) setSeconds[currentLock] = (setSeconds[currentLock]+1)%60;
      else if (fieldIndex==3) {
        countdown[currentLock] = ((uint32_t)setHours[currentLock]*3600UL +
                                 (uint32_t)setMinutes[currentLock]*60UL +
                                 (uint32_t)setSeconds[currentLock]) * 1000UL;
        startHours[currentLock]   = setHours[currentLock];
        startMinutes[currentLock] = setMinutes[currentLock];
        startSeconds[currentLock] = setSeconds[currentLock];
        startCountdown[currentLock] = countdown[currentLock];
        menuState = RUNNING;
      }
      break;
    case CANCEL_PROMPT:
      cancelChoice = !cancelChoice;
      break;
    case SET_CLOCK:
      if (fieldIndex==0) tempHours = (tempHours+1) % 24;
      else if (fieldIndex==1) tempMinutes = (tempMinutes+1) % 60;
      else if (fieldIndex==2) tempSeconds = (tempSeconds+1) % 60;
      break;
  }
}

void handleDown() {
  if (calibrating) return;
  switch(menuState) {
    case LOCK_SELECT:
      currentLock = (currentLock+2)%3;
      break;
    case SET_TIME:
      if (fieldIndex==0) setHours[currentLock] = (setHours[currentLock]+999)%1000;
      else if (fieldIndex==1) setMinutes[currentLock] = (setMinutes[currentLock]+59)%60;
      else if (fieldIndex==2) setSeconds[currentLock] = (setSeconds[currentLock]+59)%60;
      else if (fieldIndex==3) {
        countdown[currentLock] = ((uint32_t)setHours[currentLock]*3600UL +
                                 (uint32_t)setMinutes[currentLock]*60UL +
                                 (uint32_t)setSeconds[currentLock]) * 1000UL;
        startHours[currentLock]   = setHours[currentLock];
        startMinutes[currentLock] = setMinutes[currentLock];
        startSeconds[currentLock] = setSeconds[currentLock];
        startCountdown[currentLock] = countdown[currentLock];
        menuState = RUNNING;
      }
      break;
    case CANCEL_PROMPT:
      cancelChoice = !cancelChoice;
      break;
    case SET_CLOCK:
      if (fieldIndex==0) tempHours = (tempHours+23) % 24;
      else if (fieldIndex==1) tempMinutes = (tempMinutes+59) % 60;
      else if (fieldIndex==2) tempSeconds = (tempSeconds+59) % 60;
      break;
  }
}

void handleRight() {
  if (calibrating) return;
  switch(menuState) {
    case LOCK_SELECT:
      if (countdown[currentLock] > 0) menuState = RUNNING;
      else { setHours[currentLock]   = startHours[currentLock];
        setMinutes[currentLock] = startMinutes[currentLock];
        setSeconds[currentLock] = startSeconds[currentLock];
        countdown[currentLock]  = 0;
        menuState = SET_TIME; fieldIndex = 0; }
      break;
    case SET_TIME:
      if (fieldIndex < 3) fieldIndex++;
      break;
    case RUNNING:
      menuState = CANCEL_PROMPT;
      showingMessage = false; cancelChoice = false; globalResetPrompt = false;
      if (displayActive && lcdReady) refreshLCD();
      break;
    case CANCEL_PROMPT:
      if (globalResetPrompt) {
        if (cancelChoice) {
          // Restore all timers to their starting values
          for (int i=0;i<3;i++) {
            setHours[i]   = 0;
            setMinutes[i] = 0;
            setSeconds[i] = 0;
            countdown[i]  = 0;
            startHours[currentLock]   = 0;
            startMinutes[currentLock] = 0;
            startSeconds[currentLock] = 0;
            startCountdown[currentLock] = 0;
          }
        }
        menuState = LOCK_SELECT;
      } else {
        if (cancelChoice) {
          // Restore just the current lock
          setHours[currentLock]   = startHours[currentLock];
          setMinutes[currentLock] = startMinutes[currentLock];
          setSeconds[currentLock] = startSeconds[currentLock];
          countdown[currentLock]  = 0;
          menuState = LOCK_SELECT;
        } else {
          menuState = RUNNING;
        }
      }
      break;
    case SET_CLOCK: {
      if (fieldIndex < 2) {
        fieldIndex++;
      } else {
        // Finished editing: apply staged values to clockMillis
        clockMillis = ((uint32_t)tempHours * 3600UL +
                       (uint32_t)tempMinutes * 60UL +
                       (uint32_t)tempSeconds) * 1000UL;
        lastCalibrationClock = clockMillis - caltime_elapsed;
        menuState = LOCK_SELECT;
      }
      break;
    }
    case CALIBRATION:
      menuState = CANCEL_PROMPT;
      showingMessage = false;
      cancelChoice = false;
      globalResetPrompt = true;
      if (displayActive && lcdReady) refreshLCD();
      break;
  }
}

void handleLeft() {
  if (calibrating) return;
  switch(menuState) {
    case LOCK_SELECT: {
      // Enter Reset All prompt
      menuState = CANCEL_PROMPT;
      showingMessage = false;
      cancelChoice = false;
      globalResetPrompt = true;
      if (displayActive && lcdReady) refreshLCD();
      break;
    }

    case SET_TIME: {
      if (fieldIndex > 0) {
        fieldIndex--;
      } else {
        menuState = LOCK_SELECT;
      }
      if (displayActive && lcdReady) refreshLCD();
      break;
    }

    case RUNNING: {
      // Back out to Lock Select
      menuState = LOCK_SELECT;
      showingMessage = false;
      if (displayActive && lcdReady) refreshLCD();
      break;
    }

    case CANCEL_PROMPT: {
      if (globalResetPrompt) {
        // Enter Calibration screen from Reset All
        menuState = CALIBRATION;
        showingMessage = false;
        if (displayActive && lcdReady) refreshLCD();
      }
      break;
    }

    case SET_CLOCK: {
      if (fieldIndex > 0) {
        fieldIndex--;
      } else {
        menuState = LOCK_SELECT;
      }
      if (displayActive && lcdReady) refreshLCD();
      break;
    }

    case CALIBRATION: {
      // Exit Calibration back to Lock Select
      menuState = LOCK_SELECT;
      showingMessage = false;
      if (displayActive && lcdReady) refreshLCD();
      break;
    }
  }
}

// --- Helpers ---
void printTime(int hh,int mm,int ss) {
  char buf[11]; // enough for 999:59:59
  sprintf(buf, "%03d:%02d:%02d", hh, mm, ss);
  lcd.print(buf);
}

// Helper: minutes until next calibration
int minutesUntilNextCalibration() {
  uint32_t elapsed = clockMillis - lastCalibrationClock;
  if (elapsed >= calibrationPeriod) return 0;
  return (calibrationPeriod - elapsed) / 60000UL;
}


long readVcc() {
  ADMUX = _BV(REFS0) | _BV(MUX3) | _BV(MUX2) | _BV(MUX1);
  delay(2);
  ADCSRA |= _BV(ADSC);
  while (bit_is_set(ADCSRA, ADSC));
  uint16_t result = ADC;
  long vcc = 1125300L / result;
  return vcc;
}

void triggerLock(int i) {
  if (!displayActive || !lcdReady) stagedRestoreAfterButtonWake();
  lcd.clear();
  lcd.setCursor(0,0); lcd.print("Lock "); lcd.print(i+1);
  lcd.setCursor(0,1); lcd.print("Triggered!");
  lastMessageStart = millis(); showingMessage = true;
  digitalWrite(lockPins[i], HIGH);
  lockActive[i] = true; pulseActive = true; pulseStart = millis();
}

// --- Part 5: LCD Refresh with Battery/Clock Alternation and SET_CLOCK Menu (hold both up and down)---

void refreshLCD() {
  if (!displayActive || !lcdReady) return;
  if (showingMessage) return;  // keep current message until timeout

  lcd.clear();
  lcd.noCursor();

  switch(menuState) {
    case LOCK_SELECT: {
      // Top row alternates between battery and clock
      if (millis() - lastAlt >= 3000) {
        showVoltage = !showVoltage;
        lastAlt = millis();
      }
      lcd.setCursor(0,0);
      if (showVoltage) {
        lcd.print("Battery ");
        long vcc = readVcc();
        lcd.print(vcc/1000.0, 2);
        lcd.print(" V");
      } else {
        lcd.print("Time ");
        char buf[9];
        sprintf(buf, "%02d:%02d:%02d", clockHours, clockMinutes, clockSeconds);
        lcd.print(buf);
      }

      // Bottom row shows lock selection
      lcd.setCursor(0,1); 
      lcd.print("Select Lock-> L");
      lcd.print(currentLock+1);
      break;
    }

    case SET_TIME: {
      lcd.setCursor(0,0); lcd.print("Set Timer for L"); lcd.print(currentLock+1);
      lcd.setCursor(0,1);
      printTime(setHours[currentLock], setMinutes[currentLock], setSeconds[currentLock]);
      lcd.setCursor(11,1); lcd.print("Start");
      if (fieldIndex==0) lcd.setCursor(0,1);
      if (fieldIndex==1) lcd.setCursor(4,1);
      if (fieldIndex==2) lcd.setCursor(7,1);
      if (fieldIndex==3) lcd.setCursor(11,1);
      lcd.cursor();
      break;
    }

    case RUNNING: {
      lcd.setCursor(0,0); lcd.print("Running L"); lcd.print(currentLock+1);
      lcd.setCursor(0,1);
      uint32_t secs = countdown[currentLock] / 1000;
      printTime(secs/3600, (secs%3600)/60, secs%60);
      break;
    }

    case CANCEL_PROMPT: {
      lcd.setCursor(0,0);
      if (globalResetPrompt) lcd.print("Clear All Timers?"); 
      else lcd.print("Cancel Timer?");
      lcd.setCursor(0,1);
      lcd.print(cancelChoice ? "Yes" : "No");
      break;
    }

    case SET_CLOCK: {
      lcd.setCursor(0,0); lcd.print("Adjust Clock");
      lcd.setCursor(0,1);
      {
        char buf[9];
        sprintf(buf, "%02d:%02d:%02d", tempHours, tempMinutes, tempSeconds);
        lcd.print(buf);
      }
      if (fieldIndex==0) lcd.setCursor(0,1);   // hours
      if (fieldIndex==1) lcd.setCursor(3,1);   // minutes
      if (fieldIndex==2) lcd.setCursor(6,1);   // seconds
      lcd.cursor();
      break;
    }

    case CALIBRATION: {
      lcd.setCursor(0,0);
      if (calibrating) {
        lcd.print("Calibrating...");
      } else {
        lcd.print("Calibration OK");
      }

      lcd.setCursor(0,1);
      if (calibrating) {
        // Show the most recent tick time while calibration is running
        uint32_t ms = (lastTickMicros > 0) ? (micros() - lastTickMicros) / 1000UL : 0;
        lcd.print(ms); lcd.print(" ms");
      } else if (tickMicrosAvg > 0) {
        // Show the averaged tick length and minutes until next calibration
        uint32_t ms = tickMicrosAvg / 1000UL;
        lcd.print(ms); lcd.print(" ms ");
        lcd.print(minutesUntilNextCalibration()); lcd.print("m left");
      } else {
        lcd.print("Waiting ticks...");
      }
      break;
    }

  }
}
