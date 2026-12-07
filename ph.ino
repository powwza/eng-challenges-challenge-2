/*
  pH board - Arduino Nano ESP32

  - Reads the pH probe, smooths it, and holds the pH near the setpoint with pulsed
    acid/base dosing.
  - Receives setpoints from the other Nano as JSON lines, e.g.  {"setpoint": 4.5}
  - Sends telemetry to the other Nano every TELEMETRY_MS as JSON lines, e.g.
      {"pH":{"mean":4.52,"min":4.47,"max":4.58}}

  Link: D1 (TX) -> other board's D0 (RX), D0 (RX) <- other board's D1 (TX), GND <-> GND.
  Serial  = USB to your laptop (debugging)
  Serial0 = D0/D1 link to the other board

  Needs the ArduinoJson library (Library Manager -> "ArduinoJson" by Benoit Blanchon).
*/

#include <ArduinoJson.h>

// ---------- Calibration (two-line, from your buffer readings) ----------
const float ADC_PH4 = 125, ADC_PH7 = 645, ADC_PH10 = 1081;
const float SLOPE_ACID  = 3.0 / (ADC_PH7 - ADC_PH4);
const float OFFSET_ACID = 7.0 - SLOPE_ACID * ADC_PH7;
const float SLOPE_ALK   = 3.0 / (ADC_PH10 - ADC_PH7);
const float OFFSET_ALK  = 7.0 - SLOPE_ALK * ADC_PH7;

float adcToPH(float adc) {
  return (adc < ADC_PH7) ? SLOPE_ACID * adc + OFFSET_ACID
                         : SLOPE_ALK  * adc + OFFSET_ALK;
}

// ---------- Sampling + smoothing ----------
const int PH_PIN = A0;
const unsigned long SAMPLE_MS = 20;      // raw reading every 20 ms
const int BUF_LEN = 40;                  // smoothing window = 0.8 s
int buf[BUF_LEN];
int bufIndex = 0, bufCount = 0;

float smoothedADC() {                    // average with highest and lowest dropped
  long sum = 0;
  int lo = buf[0], hi = buf[0];
  for (int i = 0; i < bufCount; i++) {
    sum += buf[i];
    if (buf[i] < lo) lo = buf[i];
    if (buf[i] > hi) hi = buf[i];
  }
  return (float)(sum - lo - hi) / (bufCount - 2);
}

// ---------- Setpoint ----------
float setpoint = 8.0;                    // default until the other board sends one
const float SETPOINT_MIN = 3.0;          // reject setpoints outside this range
const float SETPOINT_MAX = 7.0;

// ---------- Link: receive setpoints ----------
String rxLine;

void handleMessage(const String &line) {
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, line);
  if (err) {
    Serial.printf("Bad JSON (%s): %s\n", err.c_str(), line.c_str());
    return;
  }
  if (!doc["setpoint"].is<float>()) {
    Serial.printf("No numeric 'setpoint' in: %s\n", line.c_str());
    return;
  }

  float sp = doc["setpoint"];
  if (sp < SETPOINT_MIN || sp > SETPOINT_MAX) {
    Serial.printf("Setpoint out of range: %.2f\n", sp);
    return;
  }
  if (sp != setpoint) {
    setpoint = sp;
    Serial.printf("New setpoint: %.2f\n", setpoint);
  }
}

void readLink() {
  while (Serial0.available()) {
    char c = Serial0.read();
    if (c == '\n') {
      if (rxLine.length() > 0) handleMessage(rxLine);
      rxLine = "";
    } else if (c != '\r') {
      if (rxLine.length() < 200) rxLine += c;
      else rxLine = "";                  // too long - discard
    }
  }
}

// ---------- Telemetry stats ----------
const unsigned long TELEMETRY_MS = 3000; // how often to send - set to what your spec needs
float statMin, statMax;
double statSum = 0;
unsigned long statCount = 0;

float currentPH = NAN;                   // latest smoothed pH - used for control too

void addToStats(float pH) {
  if (statCount == 0) {
    statMin = statMax = pH;
  } else {
    if (pH < statMin) statMin = pH;
    if (pH > statMax) statMax = pH;
  }
  statSum += pH;
  statCount++;
}

void sendTelemetry() {
  if (statCount == 0) return;            // nothing collected yet (e.g. just started)

  float avg = statSum / statCount;

  JsonDocument doc;
  doc["pH"]["mean"] = round(avg * 100) / 100.0;
  doc["pH"]["min"]  = round(statMin * 100) / 100.0;
  doc["pH"]["max"]  = round(statMax * 100) / 100.0;

  serializeJson(doc, Serial0);           // to the other board
  Serial0.println();                     // newline marks the end of the message

  serializeJson(doc, Serial);            // copy to Serial Monitor for debugging
  Serial.println();

  statCount = 0;                         // start a fresh period
  statSum = 0;
}

// ---------- Pumps ----------
const int ACID_PUMP_PIN = D8;
const int BASE_PUMP_PIN = D9;

// ---------- Control settings (tune these) ----------
const float DEADBAND             = 0.04; // act once |error| exceeds this (must be < 0.1)
const unsigned long MIN_PULSE_MS = 100;
const unsigned long MAX_PULSE_MS = 1000;
const float PULSE_MS_PER_PH      = 2000; // extra pulse time per pH unit of error
const unsigned long SETTLE_MS    = 8000; // wait after each pulse for mixing + probe lag

// ---------- State machine ----------
enum ControlState { IDLE, DOSING, SETTLING };
ControlState ctrlState = IDLE;
int activePump = -1;
unsigned long stateStart = 0;
unsigned long pulseLength = 0;

void stopPumps() {
  digitalWrite(ACID_PUMP_PIN, LOW);
  digitalWrite(BASE_PUMP_PIN, LOW);
}

void controlStep(float pH, unsigned long now) {
  if (isnan(pH)) {                       // no valid reading yet
    stopPumps();
    ctrlState = IDLE;
    return;
  }
  switch (ctrlState) {
    case IDLE: {
      float error = pH - setpoint;       // positive = too alkaline
      if (fabs(error) <= DEADBAND) return;

      activePump = (error > 0) ? ACID_PUMP_PIN : BASE_PUMP_PIN;

      pulseLength = MIN_PULSE_MS + (unsigned long)(PULSE_MS_PER_PH * fabs(error));
      if (pulseLength > MAX_PULSE_MS) pulseLength = MAX_PULSE_MS;

      stopPumps();                       // make sure the other pump is off
      digitalWrite(activePump, HIGH);
      stateStart = now;
      ctrlState = DOSING;
      break;
    }

    case DOSING:
      if (now - stateStart >= pulseLength) {
        stopPumps();
        stateStart = now;
        ctrlState = SETTLING;
      }
      break;

    case SETTLING:
      if (now - stateStart >= SETTLE_MS) ctrlState = IDLE;
      break;
  }
}

// ---------- Arduino ----------
void setup() {
  // Pumps off before anything else
  digitalWrite(ACID_PUMP_PIN, LOW);
  digitalWrite(BASE_PUMP_PIN, LOW);
  pinMode(ACID_PUMP_PIN, OUTPUT);
  pinMode(BASE_PUMP_PIN, OUTPUT);
  stopPumps();

  Serial.begin(115200);                  // USB - debugging
  Serial0.begin(115200);                 // D0/D1 - link to the other board
  analogReadResolution(12);              // must match how calibration counts were taken
}

void loop() {
  static unsigned long lastSample = 0, lastTelemetry = 0;
  unsigned long now = millis();

  readLink();                            // check for a new setpoint

  if (now - lastSample >= SAMPLE_MS) {
    lastSample = now;
    buf[bufIndex] = analogRead(PH_PIN);
    bufIndex = (bufIndex + 1) % BUF_LEN;
    if (bufCount < BUF_LEN) bufCount++;

    if (bufCount == BUF_LEN) {           // only once the window is full
      currentPH = adcToPH(smoothedADC());
      addToStats(currentPH);
    }
  }

  controlStep(currentPH, millis());

  if (now - lastTelemetry >= TELEMETRY_MS) {
    lastTelemetry = now;
    sendTelemetry();
  }
}
