// Slide potentiometer test: end pins to 5V and GND, wiper to A0
const int potPin = A0;
int lastValue = -1;

void setup() {
  Serial.begin(9600);
}

void loop() {
  int value = analogRead(potPin);          // 0-1023
  if (abs(value - lastValue) > 4) {        // ignore tiny noise
    int percent = map(value, 0, 1023, 0, 100);
    Serial.print("Slider: ");
    Serial.print(value);
    Serial.print("  (");
    Serial.print(percent);
    Serial.println("%)");
    lastValue = value;
  }
  delay(20);
}