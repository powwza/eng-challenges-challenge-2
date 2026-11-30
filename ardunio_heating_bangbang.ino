// pins
const int THERM_PIN = A0;
const int HEATER_PIN = D9;

// thermistor
const float R_FIXED = 10000.0;   // divider resistor (ohms), NTC is on the GND side
const float R0      = 10000.0;   // NTC resistance at 25 C
const float T0_K    = 298.15;    // 25 C in kelvin
const float BETA    = 3977.0;    // approx. B25/85 for this part
const float VCC_MV  = 3300.0;    // divider supply (mV), from the 3.3 V pin
float tempOffset    = 0.0;       // calibration offset (C), set after comparing with a reference thermometer

// control settings
const float T_SET_MIN = 25.0;    // allowed target range
const float T_SET_MAX = 35.0;
float tSet            = 30.0;    // target (C); change via serial for now, web app later
const float DEADBAND  = 0.5;     // +/- around target
float earlyOff        = 0.0;     // switch off this many C early (= measured overshoot), tune after logging tests
const float T_CUTOFF  = 40.0;    // hard over-temperature cutoff (C)
const int   MAX_DUTY  = 160;     // 160/255 ~ 62.5% -> ~30 W from 48 W (12 V across 3 ohm)
const unsigned long LOOP_MS = 1000;

bool heaterOn = false;
bool fault = false;
unsigned long lastLoop = 0;

// Returns temperature in C, or NAN if the sensor looks open/shorted.
float readTempC() {
  uint32_t sum = 0;
  for (int i = 0; i < 32; i++) {
    sum += analogReadMilliVolts(THERM_PIN);
    delayMicroseconds(200);
  }
  float v = sum / 32.0;                       // mV at A0
  if (v < 50.0 || v > VCC_MV - 50.0) return NAN;   // sensor fault

  float r = R_FIXED * v / (VCC_MV - v);       // NTC resistance
  float tK = 1.0 / ((1.0 / T0_K) + log(r / R0) / BETA);   // beta equation
  // To use Steinhart-Hart instead: tK = 1.0 / (A + B*log(r) + C*log(r)*log(r)*log(r));
  return tK - 273.15 + tempOffset;
}

void setHeater(bool on) {
  heaterOn = on;
  analogWrite(HEATER_PIN, on ? MAX_DUTY : 0);
}

// Type a number (e.g. 32.5) in the serial monitor to change the target.
void handleSerial() {
  if (Serial.available()) {
    float v = Serial.readStringUntil('\n').toFloat();
    if (v > 0) {
      tSet = constrain(v, T_SET_MIN, T_SET_MAX);
      Serial.print("# target set to ");
      Serial.println(tSet);
    }
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(HEATER_PIN, OUTPUT);
  setHeater(false);                           // heater starts OFF
  analogReadResolution(12);
  Serial.println("ms,temp_C,target_C,heater,fault");
}

void loop() {
  handleSerial();

  unsigned long now = millis();
  if (now - lastLoop >= LOOP_MS) {
    lastLoop = now;

    float t = readTempC();

    if (isnan(t) || t >= T_CUTOFF) {
      fault = true;                           // safety: sensor fault or over-temperature
      setHeater(false);
    } else {
      fault = false;
      float lower = tSet - DEADBAND;
      float upper = max(tSet + DEADBAND - earlyOff, lower + 0.1);  // keep a valid gap
      if (t < lower)      setHeater(true);
      else if (t > upper) setHeater(false);
      // otherwise: keep the previous state (deadband)
    }

    Serial.print(now);          Serial.print(',');
    Serial.print(t, 2);         Serial.print(',');
    Serial.print(tSet, 1);      Serial.print(',');
    Serial.print(heaterOn);     Serial.print(',');
    Serial.println(fault);
  }
}
