/*
  ============================================================
  SewMate Screen — ESP32-S3-Touch-LCD-3.49 (Waveshare, V2)
  Week 8 · Eric
  ============================================================

  The black frame of the SewMate design on the ESP32 touchscreen:
  stitch preview, status badge (stitch name / blinking warnings) and battery.
  It runs the same machine rules as the React interface (machine.c is a port
  of week7/Project/src/machine.js).

  HARDWARE (see week8/SewMate_Hardware_Wiring_v2.png)
    POWER button   one leg -> IO39, diagonal leg -> GND (SD card pin: leave the SD slot empty)
                   short press = machine on, hold 1 s = machine off.
                   While the machine is off, nothing else reacts: START, dial,
                   slider and touch are ignored (dial and slider are read at power-on).
    START button   one leg -> IO3, diagonal leg -> GND
                   hold = sewing (vibration motor on), release = pause
    Pattern dial   SRRM 9-position rotary switch, one leg per position:
                   C (leg L8) -> GND
                   position 9 (leg L7) -> IO5   = button
                   position 1 (leg L6) -> IO2   = zigzag (hemming)   <- centre
                   position 2 (leg L1) -> IO38  = straight
                   the other positions are not wired: the pattern stays as it was
    Speed slider   slide potentiometer: ends -> 3V3 and GND, wiper -> IO1
                   bottom 3 % = slowest speed (never stopped), up to full speed at the top
    Vibration      motor module (IN / VCC / GND): IN -> IO44, VCC -> 3V3, GND -> GND
                   (3V3, not 5V: on the 5V header pin the module got no power)
                   buzzes at full power the whole time the machine is sewing
                   (replaces the old screen shake). IO44 = U0RXD, free because Serial runs over USB.
    The BOOT button on the board still works as a second START button (hold to sew).
    PWR button     (on the board) battery only: hold PWR ~1 s to power the board on,
                   hold it 2 s again to power the board off. The machine itself
                   stays off until the POWER button is pressed.

  TOUCH
    Pinch on the stitch preview (top of the screen) = stitch size.
    One finger also works: drag away from the badge = bigger, towards it = smaller.

  BOTH DIRECTIONS (WiFi, see sewmate_link.h)
    The device connects to the WebSocket server on the laptop (week7/WSServer)
    and the React interface (week8/Project) connects to the same server:
    - inputs on the device (START, dial, slider, pinch) change the React screen
    - controls on the React screen change the device
    Fill in arduino_secrets.h first: WiFi name, password, and the IP that
    `node server.js` prints. Without WiFi, the device still works on its own.

  SERIAL MONITOR (115200 baud, "Both NL & CR") for testing:
    p  power   s  start/pause   1 2 3  pattern   v40  speed 40 %   z1.4  size   ?  state
    Every change of state is printed.

  Arduino IDE: board "ESP32S3 Dev Module", esp32 core 3.3.0, Tools settings as
  in the Waveshare guide (USB CDC On Boot Enabled, Flash 16MB, QIO 80MHz,
  Partition "16M Flash (3MB APP/9.9MB FATFS)", PSRAM "OPI PSRAM").
  Libraries: lvgl 9.3.0 (+ lv_conf.h) from the Waveshare example package.
*/

#include "user_config.h"
#include "lvgl_port.h"
#include "esp_err.h"
#include "i2c_bsp.h"
#include "src/lcd_bl_bsp/lcd_bl_pwm_bsp.h"
#include "sewing_ui.h"
#include "sewmate_link.h"
#include "driver/ledc.h"

// ---------- pins ----------
const int START_BUTTON_PIN = 3;    // START: LOW when pressed
const int BOOT_BUTTON_PIN  = 0;    // BOOT button on the board: a second START
const int DIAL_BUTTON_PIN   = 5;   // position 9, leg L7
const int DIAL_ZIGZAG_PIN   = 2;   // position 1, leg L6 (centre)
const int DIAL_STRAIGHT_PIN = 38;  // position 2, leg L1 (SD card CS: leave the SD slot empty)
const int SPEED_POT_PIN    = 1;    // slide potentiometer wiper (ADC)
const int PWR_BUTTON_PIN   = 16;   // board PWR button (SYS_OUT): LOW when pressed
const int POWER_BUTTON_PIN = 39;   // POWER button (machine on / off): LOW when pressed
const int VIBRATION_PIN    = 44;   // vibration motor module IN (U0RXD: free, Serial uses USB CDC)
                                   // not 19/20 (USB), 42 (backlight), 43 (TX: boot log would buzz the motor)

// ---------- speed slider settings ----------
const bool  SPEED_REVERSED = false;  // true if pushing the slider up makes it slower
const float SPEED_ZERO_ZONE = 0.03f; // the bottom 3 % of travel = slowest (never stopped)
const float SPEED_FULL_ZONE = 0.97f; // the top 3 % = full speed

// ============================================================
// POWER button: short press = machine on, hold 1 s = machine off
// ============================================================
const unsigned long POWER_OFF_HOLD_MS = 1000;   // hold POWER this long to turn the machine off
bool powerDown = false;
bool powerHandled = false;      // this press already turned the machine on or off
unsigned long powerPressedAt = 0;

void handlePowerKey() {
  bool down = digitalRead(POWER_BUTTON_PIN) == LOW;
  unsigned long now = millis();

  if (down && !powerDown) {                      // pressed
    powerDown = true;
    powerPressedAt = now;
    powerHandled = false;
    machine_t m;
    sewing_get_state(&m);
    if (!m.is_on) {                              // off: turn on straight away
      sewing_power();
      powerHandled = true;                       // holding on does not turn it off again
    }
  } else if (down && !powerHandled && now - powerPressedAt >= POWER_OFF_HOLD_MS) {
    machine_t m;
    sewing_get_state(&m);
    if (m.is_on) sewing_power();                 // held 1 s while on: off
    powerHandled = true;
  } else if (!down) {
    powerDown = false;
  }
}

// ============================================================
// START button (and BOOT): hold = sewing, release = pause
// ============================================================
bool startDown = false;          // settled state
bool startRaw = false;           // last raw reading
unsigned long startChangedAt = 0;

void handleStartButton() {
  bool raw = digitalRead(START_BUTTON_PIN) == LOW || digitalRead(BOOT_BUTTON_PIN) == LOW;
  unsigned long now = millis();
  if (raw != startRaw) {                         // ignore contact bounce: wait 20 ms
    startRaw = raw;
    startChangedAt = now;
    return;
  }
  if (raw == startDown || now - startChangedAt < 20) return;
  startDown = raw;

  machine_t m;
  sewing_get_state(&m);
  if (!m.is_on) return;                          // machine off: START does nothing
  if (startDown && m.mode != RUN_RUNNING) sewing_start_pause();    // pressed: sew
  if (!startDown && m.mode == RUN_RUNNING) sewing_start_pause();   // released: pause
}

// ============================================================
// PWR button (battery power): hold 2 s = power the board off
// ============================================================
const unsigned long PWR_OFF_HOLD_MS = 2000;
bool pwrArmed = false;          // only after PWR was released once (it is still held at power-on)
unsigned long pwrPressedAt = 0;
bool pwrDown = false;

void handleBoardPwr() {
  bool down = digitalRead(PWR_BUTTON_PIN) == LOW;
  unsigned long now = millis();
  if (!down) {
    pwrArmed = true;
    pwrDown = false;
    return;
  }
  if (!pwrArmed) return;
  if (!pwrDown) {
    pwrDown = true;
    pwrPressedAt = now;
  } else if (now - pwrPressedAt >= PWR_OFF_HOLD_MS) {
    Serial.println("PWR held: powering off (battery). On USB the board stays on.");
    Serial.flush();
    board_power_hold(false);     // cuts the battery; on USB nothing happens
    pwrArmed = false;            // on USB: wait for a release before trying again
  }
}

// ============================================================
// Pattern dial: SRRM 9-position rotary switch, positions 9 / 1 / 2
// ============================================================
pattern_t dialPattern = PATTERN_STRAIGHT;   // what the dial points at
int dialRaw = -1;                           // last raw reading
unsigned long dialChangedAt = 0;
int dialStable = -1;                        // last settled reading
volatile bool dialPending = false;          // turned while sewing: apply after the pause

// Raw reading: 1 = straight, 2 = zigzag, 3 = button,
// 0 = none (between two clicks, or a position that is not wired),
// -1 = more than one (wiring problem)
pattern_t readDialPattern(int *rawOut) {
  // a position pin reads LOW when it is connected to C (GND)
  bool straight = digitalRead(DIAL_STRAIGHT_PIN) == LOW;   // position 2
  bool zigzag   = digitalRead(DIAL_ZIGZAG_PIN) == LOW;     // position 1
  bool button   = digitalRead(DIAL_BUTTON_PIN) == LOW;     // position 9
  int count = (straight ? 1 : 0) + (zigzag ? 1 : 0) + (button ? 1 : 0);
  int raw = count > 1 ? -1 : (straight ? 1 : (zigzag ? 2 : (button ? 3 : 0)));
  if (rawOut) *rawOut = raw;
  if (raw == 2) return PATTERN_ZIGZAG;
  if (raw == 3) return PATTERN_BUTTON;
  return PATTERN_STRAIGHT;
}

void handleDial() {
  int raw;
  pattern_t p = readDialPattern(&raw);
  unsigned long now = millis();

  // while the dial turns, the code passes through other positions:
  // wait until the reading has been the same for 40 ms
  if (raw != dialRaw) {
    dialRaw = raw;
    dialChangedAt = now;
    return;
  }
  if (raw == dialStable || now - dialChangedAt < 40) return;

  dialStable = raw;
  if (raw <= 0) return;    // not on 9 / 1 / 2: keep the current pattern
  dialPattern = p;

  machine_t now_m;
  sewing_get_state(&now_m);
  if (!now_m.is_on) return;   // off: nothing reacts; the dial is read when the machine turns on
  sewing_set_pattern(p);   // refused while sewing: applied after the pause

  machine_t m;
  sewing_get_state(&m);
  dialPending = (m.pattern != p);   // refused: try again once sewing pauses
}

// The dial was turned while sewing, so the machine kept the old pattern.
// As soon as the machine is no longer sewing, it takes the dial's pattern.
void applyPendingDial(const machine_t &m) {
  if (dialPending && m.mode != RUN_RUNNING) {
    dialPending = false;
    sewing_set_pattern(dialPattern);
  }
}

// The React screen chose a pattern: that is now the latest choice,
// so a waiting dial change is dropped (last change wins).
void network_on_remote_pattern() {
  dialPending = false;
}

// ============================================================
// Speed slider (slide potentiometer)
// ============================================================
float speedSmooth = -1;     // smoothed reading 0..1
int speedSent = -1;         // last speed sent, in whole percent
bool machineOn = false;     // the machine's power, updated 50 times a second in loop()

void handleSpeed() {
  float reading = analogRead(SPEED_POT_PIN) / 4095.0f;   // 12-bit ADC, 0..3.3 V
  if (SPEED_REVERSED) reading = 1.0f - reading;

  // smooth out ADC noise
  speedSmooth = (speedSmooth < 0) ? reading : speedSmooth + 0.2f * (reading - speedSmooth);

  // bottom of the travel = slowest, top = full speed, stepless in between
  // (0 here becomes MIN_SPEED in machine.c: the machine always has a speed)
  float speed;
  if (speedSmooth <= SPEED_ZERO_ZONE) speed = 0.0f;
  else if (speedSmooth >= SPEED_FULL_ZONE) speed = 1.0f;
  else speed = (speedSmooth - SPEED_ZERO_ZONE) / (SPEED_FULL_ZONE - SPEED_ZERO_ZONE);

  int percent = (int)(speed * 100.0f + 0.5f);
  if (!machineOn) return;      // off: nothing reacts; the slider is read when the machine turns on
  // send only real changes: 2 % or more, or reaching exactly 0 / 100
  bool edge = (percent == 0 || percent == 100) && percent != speedSent;
  if (speedSent < 0 || abs(percent - speedSent) >= 2 || edge) {
    speedSent = percent;
    sewing_set_speed(percent / 100.0f);
  }
}

// ============================================================
// The machine just turned on: take the dial and slider where they are now
// ============================================================
void syncControlsAtPowerOn() {
  if (dialStable > 0) sewing_set_pattern(dialPattern);   // only if it sits on 9 / 1 / 2
  dialPending = false;
  speedSent = -1;                                       // send the slider position again
  handleSpeed();
}

// ============================================================
// Vibration motor: buzzes while sewing (replaces the screen shake)
// ============================================================
// Plain on / off on a digital pin (no PWM): the motor only ever runs at full power,
// and this cannot clash with the backlight's LEDC timer.
bool vibOn = false;

void setVibration(bool on) {
  if (on == vibOn) return;
  vibOn = on;
  digitalWrite(VIBRATION_PIN, on ? HIGH : LOW);
}

void vibrationInit() {
  pinMode(VIBRATION_PIN, OUTPUT);
  digitalWrite(VIBRATION_PIN, LOW);            // off at boot
  vibOn = false;
}

void handleVibration(const machine_t &m) {
  // on and sewing (START held): buzz, otherwise off
  setVibration(machine_is_sewing(&m));
}

// ============================================================
// Serial Monitor commands (for testing)
// ============================================================
String line = "";

void runCommand(String cmd) {
  cmd.trim();
  if (cmd.length() == 0) return;
  char c = cmd.charAt(0);

  if (c == 'p') sewing_power();
  else if (c == 's') sewing_start_pause();
  else if (c == '1') sewing_set_pattern(PATTERN_STRAIGHT);
  else if (c == '2') sewing_set_pattern(PATTERN_ZIGZAG);
  else if (c == '3') sewing_set_pattern(PATTERN_BUTTON);
  else if (c == 'v') sewing_set_speed(cmd.substring(1).toFloat() / 100.0f);
  else if (c == 'z') sewing_set_size(cmd.substring(1).toFloat());
  else if (c == '?') printState();
  else Serial.println("Commands: p  s  1 2 3  v0..v100  z0.6..z1.8  ?");
}

void handleSerial() {
  while (Serial.available()) {
    char ch = Serial.read();
    if (ch == '\n' || ch == '\r') {
      runCommand(line);
      line = "";
    } else {
      line += ch;
    }
  }
}

// ============================================================
// Print the state whenever it changes
// ============================================================
const char *modeName(run_mode_t mode) {
  return mode == RUN_RUNNING ? "running" : (mode == RUN_PAUSED ? "paused" : "idle");
}

const char *warningName(warning_t w) {
  return w == WARNING_SELECT_SPEED ? "selectSpeed" : (w == WARNING_BATTERY_EMPTY ? "batteryEmpty" : "none");
}

void printState() {
  machine_t m;
  sewing_get_state(&m);
  Serial.printf("power:%s  mode:%s  pattern:%s  speed:%d%%  size:%.2f  battery:%d%%  warning:%s  (dial:%s, screen link:%s, motor IO%d:%s)\n",
                m.is_on ? "on" : "off", modeName(m.mode), machine_pattern_name(m.pattern),
                (int)(m.speed * 100 + 0.5f), m.stitch_size, m.battery, warningName(m.warning),
                machine_pattern_name(dialPattern), network_connected() ? "yes" : "no",
                VIBRATION_PIN, digitalRead(VIBRATION_PIN) ? "on" : "off");
}

machine_t lastPrinted;
bool printedOnce = false;

void printChanges(const machine_t &m) {
  bool changed = !printedOnce || m.is_on != lastPrinted.is_on || m.mode != lastPrinted.mode ||
                 m.pattern != lastPrinted.pattern || m.warning != lastPrinted.warning ||
                 m.battery != lastPrinted.battery || fabsf(m.speed - lastPrinted.speed) > 0.01f ||
                 fabsf(m.stitch_size - lastPrinted.stitch_size) > 0.05f;
  if (changed) {
    lastPrinted = m;
    printedOnce = true;
    printState();
  }
}

// ============================================================
void setup() {
  vibrationInit();                                    // vibration motor off as early as possible
  i2c_master_Init();
  board_power_hold(true);                             // battery: keep the power on after PWR is released
  pinMode(PWR_BUTTON_PIN, INPUT_PULLUP);
  Serial.begin(115200);

  pinMode(START_BUTTON_PIN, INPUT_PULLUP);
  pinMode(BOOT_BUTTON_PIN, INPUT_PULLUP);
  pinMode(DIAL_BUTTON_PIN, INPUT_PULLUP);
  pinMode(DIAL_ZIGZAG_PIN, INPUT_PULLUP);
  pinMode(DIAL_STRAIGHT_PIN, INPUT_PULLUP);
  analogReadResolution(12);                           // 0..4095 over 0..3.3 V

  lvgl_port_init();                                   // display, touch, and the SewMate screen
  lcd_bl_pwm_bsp_init(LCD_PWM_MODE_255);              // backlight full

  pinMode(POWER_BUTTON_PIN, INPUT_PULLUP);

  // remember where the dial and slider are; the machine takes them when it turns on
  dialPattern = readDialPattern(&dialStable);
  dialRaw = dialStable;
  handleSpeed();

  network_start();                                    // WiFi + WebSocket, in the background

  Serial.println("SewMate screen ready. Press POWER to turn on.");
  Serial.println("Commands: p  s  1 2 3  v0..v100  z0.6..z1.8  ?");
}

unsigned long lastSlowCheck = 0;

void loop() {
  handlePowerKey();          // POWER: machine on / off
  handleStartButton();       // START: hold to sew (ignored while off)
  handleBoardPwr();          // board PWR key: battery power off
  handleDial();
  handleSerial();

  if (millis() - lastSlowCheck > 20) {     // 50 times a second
    lastSlowCheck = millis();
    machine_t m;
    sewing_get_state(&m);
    if (m.is_on && !machineOn) {           // just turned on (POWER, or the React screen)
      machineOn = true;
      syncControlsAtPowerOn();
      sewing_get_state(&m);
    }
    machineOn = m.is_on;
    handleSpeed();
    applyPendingDial(m);
    handleVibration(m);
    printChanges(m);
  }
  delay(2);
}
