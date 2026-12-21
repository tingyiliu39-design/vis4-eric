/*
  Vibration motor test — ESP32-S3-Touch-LCD-3.49
  Motor module: IN -> IO44, VCC -> 3V3, GND -> G.

  The motor should buzz 1 s, stop 1 s, again and again.
  Serial Monitor (115200 baud, "Both NL & CR") shows ON / OFF.
  To try another pin, type its number and press Enter (e.g. 40 or 41).
  The screen stays dark: this sketch only drives the motor pin.
*/
int vibPin = 44;

void usePin(int pin) {
  digitalWrite(vibPin, LOW);
  vibPin = pin;
  pinMode(vibPin, OUTPUT);
  digitalWrite(vibPin, LOW);
  Serial.printf("Testing the motor on IO%d\n", vibPin);
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  usePin(vibPin);
}

void loop() {
  digitalWrite(vibPin, HIGH);
  Serial.printf("IO%d ON  (pin reads %d)\n", vibPin, digitalRead(vibPin));
  delay(1000);
  digitalWrite(vibPin, LOW);
  Serial.printf("IO%d OFF (pin reads %d)\n", vibPin, digitalRead(vibPin));
  delay(1000);

  if (Serial.available()) {
    int pin = Serial.parseInt();
    while (Serial.available()) Serial.read();
    if (pin == 40 || pin == 41 || pin == 43 || pin == 44) usePin(pin);
    else Serial.println("Use 40, 41, 43 or 44 (the free header pins)");
  }
}
