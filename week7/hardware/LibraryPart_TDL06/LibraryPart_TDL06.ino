/*
  ============================================================
  SUNGMUN TDL-06(LG) — 6-Position Rotary Coded Switch (0–5)
  ACCD Library Part · Fall 2026 · Eric
  ============================================================

  WHAT IT DOES
    A tiny rotary switch with 6 fixed positions (0–5), turned with a
    small flat screwdriver. It reports its position as a 3-bit binary
    code: three code pins (1, 2, 4) connect to the common pin (C)
    in different combinations.
      Position: 0   1   2   3     4   5
      Code on:  -   1   2   1+2   4   1+4

  PINOUT (top view, "SUNGMUN TDL-06" text facing you)
      L4      L5      L6        <- back row
    code 1    C     not used
      L1      L2      L3        <- front row (text side)
    code 2  not used  code 4
    Only ONE common pin (L5). L2 and L6 are not connected to anything.
    Note: the similar TSR-06 (knob version) has a DIFFERENT pinout.

  WIRING (UNO R4)
    L5 (C)      -> GND
    L4 (code 1) -> pin 2
    L1 (code 2) -> pin 3
    L3 (code 4) -> pin 4
    L2, L6      -> not connected
    No resistors needed: the sketch uses the board's built-in pull-ups.

  GOOD TO KNOW
    - The legs are too close to straddle the breadboard's centre gap;
      use female jumper wires, or solder it onto a perfboard.
    - Turn it until it clicks into a position. While you are turning it,
      the code passes through in-between values, so the sketch waits
      until the reading is stable for 30 ms before reporting.
    - Output format matches our WebSocket messages: {"dial": 3}
    - Serial Monitor: 9600 baud.
*/

const int CODE1_PIN = 2;   // L4, code pin "1"
const int CODE2_PIN = 3;   // L1, code pin "2"
const int CODE4_PIN = 4;   // L3, code pin "4"

const unsigned long SETTLE_MS = 30;  // reading must stay the same this long

int lastStable = -1;       // last position we reported
int lastRaw = -1;          // last raw reading
unsigned long changedAt = 0;

// Read the 3 code pins and turn them into a number 0–7.
// A pin reads LOW when it is connected to C (GND), so LOW = bit on.
int readPosition() {
  int value = 0;
  if (digitalRead(CODE1_PIN) == LOW) value += 1;
  if (digitalRead(CODE2_PIN) == LOW) value += 2;
  if (digitalRead(CODE4_PIN) == LOW) value += 4;
  return value;
}

void setup() {
  Serial.begin(9600);
  pinMode(CODE1_PIN, INPUT_PULLUP);
  pinMode(CODE2_PIN, INPUT_PULLUP);
  pinMode(CODE4_PIN, INPUT_PULLUP);
  Serial.println("TDL-06 rotary switch ready. Turn it with a screwdriver.");
}

void loop() {
  int raw = readPosition();

  // Restart the timer whenever the reading changes
  if (raw != lastRaw) {
    lastRaw = raw;
    changedAt = millis();
  }

  // Report only once the reading has settled, and only if it is new
  if (millis() - changedAt > SETTLE_MS && raw != lastStable) {
    lastStable = raw;
    if (raw <= 5) {
      Serial.print("{\"dial\": ");
      Serial.print(raw);
      Serial.println("}");
    } else {
      Serial.println("Unexpected code - check the wiring");
    }
  }
}