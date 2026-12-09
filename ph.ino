/*
  pH board - Arduino Nano ESP32

  - Reads the pH probe, smooths it, and holds the pH near the setpoint with pulsed
    acid/base dosing.
  - Receives setpoints from the other Nano as JSON lines, e.g.  {"setpoint": 4.5}
    and from ThingsBoard via the "setpH" RPC.
  - Sends telemetry to the other Nano every TELEMETRY_MS as JSON lines, e.g.
      {"pH":{"mean":4.52,"min":4.47,"max":4.58}}
    and only the current pH to ThingsBoard.

  Link: D1 (TX) -> other board's D0 (RX), D0 (RX) <- other board's D1 (TX), GND <-> GND.
  Serial  = USB to your laptop (debugging)
  Serial0 = D0/D1 link to the other board

  Needs the ArduinoJson library (Library Manager -> "ArduinoJson" by Benoit Blanchon)
  and the ThingsBoard library.
*/

#include <ArduinoJson.h>
#include <WiFi.h>
// #include "esp_wpa2.h"   // only needed for the eduroam code below - re-enable with it

#include <Arduino_MQTT_Client.h>
#include <Server_Side_RPC.h>
#include <ThingsBoard.h>

// fill in eduroam connection details if hotspot fails
// #define EAP_IDENTITY "name@ucl.ac.uk"
// #define EAP_PASSWORD "password"
// #define ssid "eduroam"

// Your hotspot details. The SSID must match EXACTLY (case, apostrophes, spaces).
// iPhones usually call it "Paulo's iPhone" (often with a curly ’), with no trailing space.
// Also turn on "Maximise Compatibility" so the hotspot uses 2.4 GHz.
constexpr char WIFI_SSID[] = "Paulos iPhone ";
constexpr char WIFI_PASSWORD[] = "pauloiscool";

// ThingsBoard server.
constexpr char TOKEN[] = "dmz36FEamqMIrC6VdAmj";
constexpr char THINGSBOARD_SERVER[] = "mqtt.eu.thingsboard.cloud";
constexpr uint16_t THINGSBOARD_PORT = 1883;

constexpr uint32_t SERIAL_DEBUG_BAUD = 115200U;
constexpr uint16_t MAX_MESSAGE_SEND_SIZE = 128U;
constexpr uint16_t MAX_MESSAGE_RECEIVE_SIZE = 128U;

// RPC methods.
constexpr const char RPC_TEMPERATURE_METHOD[] = "setTemp";
constexpr const char RPC_TEMPERATURE_KEY[] = "targetTemperature";

constexpr const char RPC_PH_METHOD[] = "setpH";
constexpr const char RPC_PH_KEY[] = "targetpH";

constexpr const char RPC_RPM_METHOD[] = "setRPM";
constexpr const char RPC_RPM_KEY[] = "targetRPM";

constexpr uint8_t MAX_RPC_SUBSCRIPTIONS = 3U;
constexpr uint8_t MAX_RPC_RESPONSE = 5U;

WiFiClient espClient;
Arduino_MQTT_Client mqttClient(espClient);
Server_Side_RPC<MAX_RPC_SUBSCRIPTIONS, MAX_RPC_RESPONSE> rpc;
const std::array<IAPI_Implementation*, 1U> apis = { &rpc };

// FIX: this matches the ThingsBoard library's own examples (v0.14+), where the
// sizes are constructor arguments. "ThingsBoardSized<256>" is the old (v0.9-era)
// form and doesn't compile with Server_Side_RPC / IAPI_Implementation.
ThingsBoard tb(mqttClient, MAX_MESSAGE_RECEIVE_SIZE, MAX_MESSAGE_SEND_SIZE,
               Default_Max_Stack_Size, apis);

bool subscribed = false;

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
const float SETPOINT_MIN = 3.0;          // reject setpoints outside this range
const float SETPOINT_MAX = 7.0;
// FIX: was 8.0, which is outside the allowed 3-7 range, so the board would dose
// base towards pH 8 before any setpoint arrived. 7.0 is a safe in-range default.
float setpoint = 7.0;

// Shared by both setpoint sources (serial link and ThingsBoard RPC).
bool applySetpoint(float sp, const char *source) {
  if (isnan(sp) || sp < SETPOINT_MIN || sp > SETPOINT_MAX) {
    Serial.printf("[%s] Setpoint out of range: %.2f\n", source, sp);
    return false;
  }
  if (sp != setpoint) {
    setpoint = sp;
    Serial.printf("[%s] New setpoint: %.2f\n", source, setpoint);
  }
  return true;
}

// ---------- ThingsBoard RPC: receive setpoints ----------
void processPhChange(const JsonVariantConst &data, JsonDocument &response) {
  Serial.println("Received the setpH RPC");

  // FIX: accept both a bare number (e.g. a knob widget sends 4.5) and an object
  // like {"targetpH": 4.5}. Before, an object silently became 0.
  float pH = NAN;
  if (data.is<float>())                 pH = data.as<float>();
  else if (data[RPC_PH_KEY].is<float>()) pH = data[RPC_PH_KEY].as<float>();

  // FIX: the old code called Serial.println() with a format string (compile error,
  // and a missing semicolon) and then applied the setpoint even when out of range.
  bool ok = applySetpoint(pH, "RPC");
  response["ok"] = ok;
  response["setpoint"] = setpoint;
}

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
  applySetpoint(doc["setpoint"].as<float>(), "link");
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
const unsigned long TELEMETRY_MS = 5000; // how often to send - set to what your spec needs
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

float round2(float x) { return round(x * 100) / 100.0; }

// FIX: this was never called, so the other board got no min/max/mean and the
// stats grew forever. Min/max/mean go to the other board; ThingsBoard gets currentPH.
void sendTelemetry() {
  if (statCount == 0) return;            // nothing collected yet (e.g. just started)

  float avg = statSum / statCount;

  JsonDocument doc;
  doc["pH"]["mean"] = round2(avg);
  doc["pH"]["min"]  = round2(statMin);
  doc["pH"]["max"]  = round2(statMax);

  serializeJson(doc, Serial0);           // to the other board
  Serial0.println();                     // newline marks the end of the message

  serializeJson(doc, Serial);            // copy to Serial Monitor for debugging
  Serial.println();

  // ThingsBoard gets only the latest smoothed pH. statCount > 0 here, so
  // currentPH is a real number (never NaN).
  if (tb.connected()) {
    tb.sendTelemetryData("pH", round2(currentPH));
  }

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

// ---------- Network (non-blocking) ----------
const unsigned long NET_RETRY_MS = 5000;

// FIX: the old loop() called tb.connect() on every pass. That call blocks for
// seconds when it fails, and if a pump was mid-pulse it stayed ON the whole time.
// Now we only try every NET_RETRY_MS, never while dosing, and re-subscribe after
// every reconnect (the old code never re-subscribed after a drop).
void maintainNetwork(unsigned long now) {
  static unsigned long lastAttempt = 0;

  if (tb.connected()) {
    if (!subscribed) {
      Serial.println("Subscribing for RPC...");
      // FIX: array is sized to the callbacks actually given. A size of 3 with one
      // entry left two empty callbacks with no method name.
      const std::array<RPC_Callback, 1U> callbacks = {
        RPC_Callback{ RPC_PH_METHOD, processPhChange },
      };
      if (rpc.RPC_Subscribe(callbacks.cbegin(), callbacks.cend())) {
        Serial.println("Subscribe done");
        subscribed = true;
      } else {
        Serial.println("Failed to subscribe for RPC");
      }
    }
    tb.loop();
    return;
  }

  subscribed = false;                     // lost connection -> must re-subscribe

  if (ctrlState == DOSING) return;        // never block while a pump is on
  if (now - lastAttempt < NET_RETRY_MS) return;
  lastAttempt = now;

  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("WiFi not connected, retrying...");
    WiFi.reconnect();
    return;
  }

  Serial.printf("Connecting to %s\n", THINGSBOARD_SERVER);
  if (!tb.connect(THINGSBOARD_SERVER, TOKEN, THINGSBOARD_PORT)) {
    Serial.println("ThingsBoard connect failed");
  }
}

// ---------- Arduino ----------
void setup() {
  // FIX: pumps off FIRST. Before, this happened after waiting for WiFi, so the
  // pump pins were in an undefined state for as long as the hotspot took.
  pinMode(ACID_PUMP_PIN, OUTPUT);
  pinMode(BASE_PUMP_PIN, OUTPUT);
  stopPumps();

  Serial.begin(SERIAL_DEBUG_BAUD);       // USB - debugging (was begun twice)
  Serial0.begin(115200);                 // D0/D1 - link to the other board
  analogReadResolution(12);              // must match how calibration counts were taken

  // FIX: don't wait for WiFi here. Control and the serial link now work even if
  // the hotspot is down; maintainNetwork() keeps retrying in the background.
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.println("WiFi connecting in background...");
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

  maintainNetwork(millis());
}
