// ESP32-S3 pager board bench test (pcb/pager_main, Dec 2026 board).
//
// Checks each output and input on the assembled board, one at a time, from the
// serial monitor (115200, over the module's USB-C). Pins: docs/esp32s3_pager_hardware.md.
//
//   GPIO1  DOCK_SENSE  analog: dock 5 V / 2      GPIO12 BUZ_IO  buzzer PWM (passive, never DC)
//   GPIO2  BAT_SENSE   analog: VBAT / 2          GPIO13 MOT_IO  motor PWM (3 V motor on 3.3 V)
//   GPIO4  TOUCH       touch module output       GPIO5  RING_IO LED ring data (16 x TZ2812)
//
// Commands (type a letter, press Enter):
//   r g b   whole ring red / green / blue (checks the colour order)
//   w       whole ring white (low brightness)
//   c       chase: lights LED1 .. LED16 one at a time, prints which is lit
//   o       ring off
//   t       buzzer tone 2.7 kHz (resonance, loudest) for 0.5 s
//   s       buzzer sweep 1 kHz -> 4 kHz
//   m       motor on for 1 s
//   v       print the readings now
//   p       pause / resume the once-a-second readings
//   a       run everything once in order
//   x       try the next LED colour order (GRB -> RGB -> BRG ...) if r/g/b show the wrong colours
//   h       this help
//
// Libraries: Adafruit NeoPixel 1.12 or newer. Arduino-ESP32 core 3.x.
// Arduino IDE: board "ESP32S3 Dev Module", USB CDC On Boot: Enabled,
// Flash Size: 4MB, PSRAM: QSPI PSRAM. PlatformIO: see platformio.ini.
//
// STATUS: runs on the first board (Dec 2026): GRB colour order confirmed, LED1 at ~2 o'clock, chain
// clockwise, buzzer and motor work. Touch sensor not tested yet.

#include <Adafruit_NeoPixel.h>

// ---- Pins (from pcb/pager_main/design_main.py) ----
#define PIN_DOCK_ADC   1
#define PIN_BATT_ADC   2
#define PIN_TOUCH      4
#define PIN_RING       5
#define PIN_BUZZER    12
#define PIN_MOTOR     13

// ---- Settings ----
#define RING_LEDS        16
#define TEST_BRIGHTNESS  32      // of 255: keep it low on USB power (the charger feeds VBAT)
#define DIVIDER_RATIO    2.0f    // both sense inputs: 100k / 100k
#define BUZZ_FREQ        2700    // MLT-8530 resonance
#define BUZZ_DUTY        128     // 50 % of 8-bit = loudest square wave
#define MOTOR_FREQ       20000   // above hearing
#define MOTOR_DUTY       255     // 100 % = ~3.3 V on the 3 V motor
#define DOCKED_MV        1500    // dock sense above this (at the pin) = docked
#define LED_MIN_VBAT     3.5f    // TZ2812 minimum supply

// Colour orders to try with 'x' (GRB confirmed on the first board)
const neoPixelType ORDERS[] = {NEO_GRB, NEO_RGB, NEO_BRG, NEO_BGR, NEO_RBG, NEO_GBR};
const char* ORDER_NAMES[]  = {"GRB", "RGB", "BRG", "BGR", "RBG", "GBR"};
int orderIdx = 0;

Adafruit_NeoPixel ring(RING_LEDS, PIN_RING, ORDERS[0] + NEO_KHZ800);
bool readingsOn = true;
unsigned long lastReading = 0;

// ---- Safe outputs: buzzer and motor are low before anything else runs ----
void buzzerOff() { ledcWrite(PIN_BUZZER, 0); }
void motorOff()  { ledcWrite(PIN_MOTOR, 0); }

void tone_ms(uint32_t freq, uint32_t ms) {
  ledcChangeFrequency(PIN_BUZZER, freq, 8);
  ledcWrite(PIN_BUZZER, BUZZ_DUTY);
  delay(ms);
  buzzerOff();                       // never leave the coil on (16 ohm: ~260 mA DC at 4.2 V)
}

// ---- Readings ----
uint32_t readMilliVolts(int pin) {
  uint32_t sum = 0;
  for (int i = 0; i < 32; i++) sum += analogReadMilliVolts(pin);
  return sum / 32;
}

float vbat()     { return readMilliVolts(PIN_BATT_ADC) * DIVIDER_RATIO / 1000.0f; }
float vdock()    { return readMilliVolts(PIN_DOCK_ADC) * DIVIDER_RATIO / 1000.0f; }
bool  docked()   { return readMilliVolts(PIN_DOCK_ADC) > DOCKED_MV; }

void printReadings() {
  float vb = vbat(), vd = vdock();
  Serial.printf("VBAT %.2f V | dock %.2f V (%s) | touch %s\n",
                vb, vd, docked() ? "DOCKED" : "not docked",
                digitalRead(PIN_TOUCH) ? "HIGH" : "low");
}

// ---- Ring ----
bool ledSupplyOk() {
  float vb = vbat();
  if (vb < LED_MIN_VBAT) {
    Serial.printf("VBAT is %.2f V, below %.1f V: the LEDs may not work properly. Trying anyway.\n", vb, LED_MIN_VBAT);
    return false;
  }
  return true;
}

void fill(uint8_t r, uint8_t g, uint8_t b, const char* name) {
  ledSupplyOk();
  ring.fill(ring.Color(r, g, b));
  ring.show();
  Serial.printf("Ring %s (colour order %s). If the colour is wrong, type x and try again.\n",
                name, ORDER_NAMES[orderIdx]);
}

void ringOff() { ring.clear(); ring.show(); Serial.println("Ring off"); }

void chase() {
  ledSupplyOk();
  Serial.println("Chase: LED1 is at about 2:20 (top view, module antenna end = 3 o'clock); the chain runs clockwise.");
  for (int i = 0; i < RING_LEDS; i++) {
    ring.clear();
    ring.setPixelColor(i, ring.Color(255, 255, 255));
    ring.show();
    Serial.printf("  LED%d\n", i + 1);
    delay(400);
  }
  ring.clear(); ring.show();
}

void nextOrder() {
  orderIdx = (orderIdx + 1) % 6;
  ring.updateType(ORDERS[orderIdx] + NEO_KHZ800);
  Serial.printf("Colour order now %s. Type r, g or b again.\n", ORDER_NAMES[orderIdx]);
}

// ---- Buzzer / motor ----
void buzzTest() {
  Serial.printf("Buzzer %d Hz for 0.5 s\n", BUZZ_FREQ);
  tone_ms(BUZZ_FREQ, 500);
}

void buzzSweep() {
  Serial.println("Buzzer sweep 1 kHz -> 4 kHz (loudest near 2.7 kHz)");
  for (uint32_t f = 1000; f <= 4000; f += 100) tone_ms(f, 60);
}

void motorTest() {
  Serial.println("Motor on for 1 s");
  ledcWrite(PIN_MOTOR, MOTOR_DUTY);
  delay(1000);
  motorOff();
}

void runAll() {
  Serial.println("--- all tests ---");
  printReadings();
  fill(TEST_BRIGHTNESS, 0, 0, "RED");   delay(1500);
  fill(0, TEST_BRIGHTNESS, 0, "GREEN"); delay(1500);
  fill(0, 0, TEST_BRIGHTNESS, "BLUE");  delay(1500);
  ringOff();
  chase();
  buzzTest(); delay(300);
  motorTest();
  printReadings();
  Serial.println("--- done ---");
}

void help() {
  Serial.println();
  Serial.println("S3 pager bench test. Commands:");
  Serial.println("  r g b  ring red/green/blue   w white   c chase   o off   x next colour order");
  Serial.println("  t buzzer 2.7 kHz   s buzzer sweep   m motor 1 s");
  Serial.println("  v readings now   p pause/resume readings   a run all   h help");
  Serial.println("Touch the sensor to see 'touch HIGH/low' change in the readings.");
}

void setup() {
  // Outputs to a safe state first (R2 / R4 also hold the MOSFETs off until here)
  ledcAttach(PIN_BUZZER, BUZZ_FREQ, 8);  buzzerOff();
  ledcAttach(PIN_MOTOR, MOTOR_FREQ, 8);  motorOff();

  pinMode(PIN_TOUCH, INPUT_PULLDOWN);    // reads low if no sensor is plugged in
  analogSetPinAttenuation(PIN_BATT_ADC, ADC_11db);
  analogSetPinAttenuation(PIN_DOCK_ADC, ADC_11db);

  ring.begin();
  ring.setBrightness(255);               // colours below are already scaled to TEST_BRIGHTNESS
  ring.clear();
  ring.show();

  Serial.begin(115200);
  unsigned long t0 = millis();
  while (!Serial && millis() - t0 < 3000) delay(10);   // wait briefly for the USB serial port
  help();
  printReadings();
}

void loop() {
  if (Serial.available()) {
    char c = Serial.read();
    switch (c) {
      case 'r': fill(TEST_BRIGHTNESS, 0, 0, "RED"); break;
      case 'g': fill(0, TEST_BRIGHTNESS, 0, "GREEN"); break;
      case 'b': fill(0, 0, TEST_BRIGHTNESS, "BLUE"); break;
      case 'w': fill(TEST_BRIGHTNESS, TEST_BRIGHTNESS, TEST_BRIGHTNESS, "WHITE"); break;
      case 'c': chase(); break;
      case 'o': ringOff(); break;
      case 'x': nextOrder(); break;
      case 't': buzzTest(); break;
      case 's': buzzSweep(); break;
      case 'm': motorTest(); break;
      case 'v': printReadings(); break;
      case 'p': readingsOn = !readingsOn; Serial.println(readingsOn ? "Readings on" : "Readings paused"); break;
      case 'a': runAll(); break;
      case 'h': help(); break;
      default: break;                    // ignore Enter / other characters
    }
  }
  if (readingsOn && millis() - lastReading > 1000) {
    lastReading = millis();
    printReadings();
  }
}
