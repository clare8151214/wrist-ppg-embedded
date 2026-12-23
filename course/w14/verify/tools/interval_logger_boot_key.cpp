// interval_logger.cpp - W17 run 1: the board against the stopwatch.
//
// Two methods measure the same quantity: the time between two presses of a button.
//   method A - the board: millis() at each press, debounced          -> interval_ms
//   method B - a stopwatch, started and stopped by the same hand       -> typed in by you
// Ten or more such pairs are a Bland-Altman problem, and no person is measured.
//
// Wiring: a tactile button between GPIO 4 and GND. Internal pull-up, no resistor.
// (GPIO 35/36/37 are wired to the PSRAM on this board and must not be used; 4 is free.)
//
// Serial, 115200. One line per event:
//   press,<seq>,<ms>                   every accepted press (after debounce)
//   interval,<seq>,<interval_ms>       after the 2nd press of a pair
//   pair,<seq>,<interval_ms>,<ref_ms>  after you type the stopwatch reading IN MILLISECONDS
//                                      and press Enter (e.g. 2.51 s on the watch -> type 2510)
// Lines starting with '#' are comments for the log. scripts/log_to_pairs.py reads the pair lines.

#include <Arduino.h>

static const int BTN_PIN = 0;    // CHANGED: on-board BOOT key (GPIO 0), no external button available
static const uint32_t DEBOUNCE_MS = 40;   // longer than any switch bounce, shorter than any human press

static uint32_t seq = 0;            // pair counter
static uint32_t t_first = 0;        // millis() of the first press of the open pair
static bool     open_pair = false;  // first press seen, waiting for the second
static bool     awaiting_ref = false;
static uint32_t last_interval = 0;
static int      last_level = HIGH;
static uint32_t last_edge = 0;

void setup() {
  pinMode(BTN_PIN, INPUT_PULLUP);
  Serial.begin(115200);
  delay(2000);                      // the board re-enumerates after upload; W03's rule
  Serial.println("# interval_logger  button GPIO0 (on-board BOOT key)  debounce 40 ms");
  Serial.println("# press twice, read the stopwatch, type its reading in ms, Enter");
  Serial.println("# seq,ms columns are millis() of this board");
}

static void handleButton() {
  int level = digitalRead(BTN_PIN);
  uint32_t now = millis();
  if (level == last_level) return;
  if (now - last_edge < DEBOUNCE_MS) return;      // bounce: ignore edges inside the window
  last_edge = now;
  last_level = level;
  if (level != LOW) return;                      // act on the falling edge (press) only
  if (awaiting_ref) {
    Serial.println("# a pair is open: type the stopwatch reading first");
    return;
  }
  if (!open_pair) {
    t_first = now;
    open_pair = true;
    Serial.printf("press,%lu,%lu\n", (unsigned long)(seq + 1), (unsigned long)now);
  } else {
    seq++;
    last_interval = now - t_first;
    open_pair = false;
    awaiting_ref = true;
    Serial.printf("press,%lu,%lu\n", (unsigned long)seq, (unsigned long)now);
    Serial.printf("interval,%lu,%lu\n", (unsigned long)seq, (unsigned long)last_interval);
  }
}

static void handleSerial() {
  static char buf[32];
  static size_t len = 0;
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c != '\n') {
      if (len < sizeof(buf) - 1) buf[len++] = c;
      continue;
    }
    buf[len] = 0;
    len = 0;
    if (!awaiting_ref) {
      Serial.println("# nothing to pair: press the button twice first");
      continue;
    }
    char *end = 0;
    long ref = strtol(buf, &end, 10);
    if (end == buf || *end != 0 || ref <= 0) {
      Serial.println("# not a whole number of milliseconds; type e.g. 2510");
      continue;
    }
    Serial.printf("pair,%lu,%lu,%ld\n", (unsigned long)seq, (unsigned long)last_interval, ref);
    awaiting_ref = false;
  }
}

void loop() {
  handleButton();
  handleSerial();
}
