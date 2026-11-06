// TSR-06 6-position rotary coded switch (0-5), current wiring:
// legs on pins 5 and 8 = common (C), pin 4 = code 4, pins 6/7 = code 1/2, pin 9 unused
const int commonPins[2] = {5, 8};
const int bit1Pin = 6;
const int bit2Pin = 7;
const int bit4Pin = 4;
int lastPosition = -1;

void setup() {
  Serial.begin(9600);
  for (int i = 0; i < 2; i++) {
    pinMode(commonPins[i], OUTPUT);
    digitalWrite(commonPins[i], LOW);   // common acts as GND
  }
  pinMode(bit1Pin, INPUT_PULLUP);
  pinMode(bit2Pin, INPUT_PULLUP);
  pinMode(bit4Pin, INPUT_PULLUP);
}

void loop() {
  // LOW = connected to common = this bit is on
  int position = (digitalRead(bit1Pin) == LOW ? 1 : 0)
               + (digitalRead(bit2Pin) == LOW ? 2 : 0)
               + (digitalRead(bit4Pin) == LOW ? 4 : 0);
  if (position != lastPosition) {
    Serial.print("Dial: ");
    Serial.println(position);
    lastPosition = position;
  }
  delay(20);
}