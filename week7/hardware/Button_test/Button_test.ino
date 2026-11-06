// Tactile button test: one leg to pin 2, diagonal leg to GND (built-in pull-up)
const int buttonPin = 2;
int lastState = HIGH;

void setup() {
  Serial.begin(9600);
  pinMode(buttonPin, INPUT_PULLUP);   // HIGH = released, LOW = pressed
}

void loop() {
  int state = digitalRead(buttonPin);
  if (state != lastState) {
    Serial.println(state == LOW ? "Button: pressed" : "Button: released");
    lastState = state;
    delay(50);                         // debounce
  }
}