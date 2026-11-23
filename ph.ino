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

// ---------- Telemetry stats ----------
const unsigned long TELEMETRY_MS = 5000; // how often to send - set to what your spec needs
float statMin, statMax;
double statSum = 0;
unsigned long statCount = 0;

float currentPH = NAN;                   // latest smoothed pH - use this for control too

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

  // Replace with however your boards talk (ESP-NOW, UART, Wi-Fi...)
  Serial.printf("\"pH\": {\"mean\": avg=%.2f, \"min\": min=%.2f, \"max\": max=%.2f}", statMin, statMax, avg);

  statCount = 0;                         // start a fresh period
  statSum = 0;
}

// ---------- Arduino ----------
void setup() {
  Serial.begin(115200);
  analogReadResolution(12);              // must match how calibration counts were taken
}

void loop() {
  static unsigned long lastSample = 0, lastTelemetry = 0;
  unsigned long now = millis();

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

  if (now - lastTelemetry >= TELEMETRY_MS) {
    lastTelemetry = now;
    sendTelemetry();
  }

  // Bang-bang control goes here, using currentPH (skip while it's NAN)
}