/*
 * Auto Bin 4x — WitBlox AI Vision + Two-Plate Analog Metal Telemetry Firmware
 * Compatible with Arduino Uno + Web Serial Live Dashboard (9600 baud)
 *
 * Architecture:
 * 1. HC-SR04 Ultrasonic Sensor (D6 TRIG, D7 ECHO):
 *    - Detects object arrival within 4..12 cm (ignores 0..3 cm near-field ringing).
 *    - Uses 3-ping median filtering + 3 consecutive confirmations before starting a cycle.
 * 2. WitBlox AI Vision Blox (Phone -> WitBlox Blox -> Arduino D4/D5):
 *    - Trained with two labels: DRY and WET.
 *    - D4 (AI_DRY_PIN) = DRY signal, D5 (AI_WET_PIN) = WET signal.
 *    - IMPORTANT: Verify your exact WitBlox Blox hardware revision's output voltage
 *      (must be 5V-safe / compatible with Uno logic) and polarity before wiring!
 *    - Requires multiple consistent samples; rejects both-active (CONFLICT) and
 *      neither-active timeout (UNKNOWN) safely without defaulting to DRY.
 * 3. Two-Plate Conductive Metal Sensor (Analog A1):
 *    - Protected circuit: 5V -> 1 kOhm resistor -> Plate A | Plate B -> A1 | 10 kOhm A1 -> GND.
 *    - Default threshold: METAL_ADC_THRESHOLD = 60 (calibrated via dashboard or sketch).
 *    - Uses 5-sample median filtering + debounce + cycle latch (detect once -> METAL).
 * 4. Three-Servo Interlocked Sorting Mechanism:
 *    - Servo 1 (Pin D9, Main Wet/Dry):   30 deg = Wet | 90 deg = Home | 140 deg = Dry Pass
 *    - Servo 2 (Pin D10, Metal/Dry):     40 deg = Dry | 90 deg = Home | 140 deg = Metal
 *    - Servo 3 (Pin D11, Wet Diverter):  90 deg = Home | 150 deg = Wet Side
 *    - Safety interlock: Servo 2 (D10) and Servo 3 (D11) ONLY move when Servo 1 (D9) is at Home (90 deg).
 *    - Sequential single-servo drive (DETACH_IDLE_SERVOS = true) prevents multi-servo 5V brownouts.
 *    - Power all servos from an external 5V-6V (2A-3A) supply with common GND.
 */

#include <Servo.h>

// ============================================================================
// 1. PIN DEFINITIONS
// ============================================================================
const int AI_DRY_PIN        = 4;   // WitBlox AI Vision Output 1 (DRY) — verify electrical compatibility
const int AI_WET_PIN        = 5;   // WitBlox AI Vision Output 2 (WET) — verify electrical compatibility
const int TRIG_PIN          = 6;   // HC-SR04 Trig
const int ECHO_PIN          = 7;   // HC-SR04 Echo
const int SERVO_WET_DRY_PIN = 9;   // Servo 1: Main Wet / Dry Pass diverter (PWM D9)
const int SERVO_METAL_PIN   = 10;  // Servo 2: Stage 2 Dry / Metal diverter (PWM D10)
const int SERVO_WET_AUX_PIN = 11;  // Servo 3: Wet-side diverter (moved to PWM D11 for reliable drive)
const int SANITARY_PIN      = 12;  // Optional 4th chamber input (disabled by default)
const int METAL_ANALOG_PIN  = A1;  // Two-plate metal contact sensing input

// Optional 4th chamber switch (kept off by default so it never interferes with 3-way flow)
const bool ENABLE_4WAY_SANITARY = false;
const int SANITARY_ACTIVE_STATE = LOW;

// ============================================================================
// 2. SIGNAL POLARITY & CALIBRATION CONSTANTS
// ============================================================================
// Configurable WitBlox active states (starting assumption: HIGH; flip to LOW if inverted)
const int AI_DRY_ACTIVE_STATE = HIGH;
const int AI_WET_ACTIVE_STATE = HIGH;

// Two-plate metal sensing defaults (calibrate with your physical plates & resistors)
const int METAL_ADC_THRESHOLD = 60;   // Default trigger threshold (0..1023)
const int METAL_SAMPLE_COUNT  = 5;    // Median filter sample count per reading

// ============================================================================
// 3. TIMING & FILTERING CONSTANTS
// ============================================================================
const int MIN_DISTANCE_CM                        = 4;     // Ignore 0-3 cm near-field ringing
const int TARGET_DISTANCE_CM                     = 12;    // Detection range: 4..12 cm
const int REQUIRED_CONFIRMATIONS                 = 3;     // Ultrasonic cycles in a row to start
const int CLEAR_CONFIRMATIONS_REQUIRED           = 3;     // Cycles clear before re-arming

const unsigned long ULTRASONIC_TRIGGER_DELAY_MS  = 6000;  // 6s delay after ultrasonic trigger before sampling AI
const unsigned long AI_SAMPLE_INTERVAL_MS        = 35;    // Interval between AI pin samples
const int AI_REQUIRED_STABLE_SAMPLES             = 4;     // Consecutive matching AI samples required
const unsigned long AI_CLASSIFICATION_TIMEOUT_MS = 2500;  // Timeout -> UNKNOWN / CONFLICT

const unsigned long S1_PASS_HOLD_MS              = 2000;  // Hold Servo 1 at Wet or Dry Pass (~2s) before homing
const unsigned long S1_HOME_SETTLE_MS            = 1000;  // Wait 1s at 90 deg Home before turning next servo (3s total wait)

const unsigned long METAL_WAIT_MS                = 1200;  // Extra window to monitor plates at Stage 2
const unsigned long METAL_DEBOUNCE_MS            = 15;    // Debounce hold to confirm real bridge
const unsigned long METAL_POST_LATCH_HOLD_MS     = 250;   // Brief settle after metal latch
const unsigned long MOVE_HOLD_MS                 = 1500;  // Hold active servo in target chute position
const unsigned long COOLDOWN_MS                  = 1100;  // Post-home cooldown
const unsigned long TELEMETRY_HEARTBEAT_MS       = 400;   // Live calibration/sensor stream interval

// ============================================================================
// 4. SERVO CALIBRATION ANGLES
// ============================================================================
const int S1_HOME     = 90;
const int S1_WET      = 30;   // Wet chute throw
const int S1_SANITARY = 55;   // Optional 4-way Sanitary throw
const int S1_DRY_PASS = 140;  // Dry Pass throw

const int S2_HOME     = 90;
const int S2_DRY      = 40;   // Servo 2 (D10) Dry side
const int S2_METAL    = 140;  // Servo 2 (D10) Metal side

const int S3_HOME     = 90;
const int S3_WET      = 150;  // Servo 3 (D11) Wet side throw (change to 30 if mirrored)

// ============================================================================
// 5. STATE MACHINE & RUNTIME VARIABLES
// ============================================================================
enum SystemState {
  STATE_IDLE,
  STATE_SETTLE_AI,
  STATE_CHECK_AI,
  STATE_PASS_WET,
  STATE_HOME_MAIN_BEFORE_WET,
  STATE_PASS_TO_STAGE2,
  STATE_HOME_MAIN_BEFORE_S2,
  STATE_CHECK_METAL,
  STATE_HOLD_SORT,
  STATE_COOLDOWN,
  STATE_WAIT_CLEAR
};

enum AiClass {
  AI_CLASS_NONE,
  AI_CLASS_DRY,
  AI_CLASS_WET,
  AI_CLASS_UNKNOWN,
  AI_CLASS_CONFLICT
};

Servo wetDryServo;
Servo metalServo;
Servo wetAuxServo;

SystemState currentState = STATE_IDLE;
unsigned long stateStartMs = 0;
unsigned long lastSampleMs = 0;
unsigned long lastHeartbeatMs = 0;
unsigned long lastDemoTickMs = 0;

const bool DETACH_IDLE_SERVOS = true; // Detach servos at Home so only 1 servo draws current at a time

int activeMetalThreshold = METAL_ADC_THRESHOLD;
int activeMinDistanceCm = MIN_DISTANCE_CM;
int activeTargetDistanceCm = TARGET_DISTANCE_CM;

int activeS1Home = S1_HOME;
int activeS1Wet = S1_WET;
int activeS1Sanitary = S1_SANITARY;
int activeS1DryPass = S1_DRY_PASS;

int activeS2Home = S2_HOME;
int activeS2Dry = S2_DRY;
int activeS2Metal = S2_METAL;

int activeS3Home = S3_HOME;
int activeS3Wet = S3_WET;

int currentS1Angle = S1_HOME;
int currentS2Angle = S2_HOME;
int currentS3Angle = S3_HOME;
int confirmCount = 0;
int clearCount = 0;
int activeDistanceCm = -1;
bool cooldownServosDetached = false;

// AI classification tracking for active cycle
AiClass lastAiCandidate = AI_CLASS_NONE;
int aiStableCount = 0;
int lastReportedDry = -1;
int lastReportedWet = -1;

// Metal plate tracking for active cycle
bool metalLatched = false;
bool metalDebouncing = false;
unsigned long metalDebounceStartMs = 0;
int peakMetalAdc = 0;
int lastReportedMetalContact = -1;

// Optional serial demo mode
bool serialDemoMode = false;
int demoStep = 0;

// ============================================================================
// 6. SENSOR FILTERING HELPERS
// ============================================================================
int readSinglePingCm() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);

  long duration = pulseIn(ECHO_PIN, HIGH, 25000);
  if (duration == 0) {
    return -1;
  }
  int cm = (int)((duration * 0.0343) / 2.0);
  if (cm < activeMinDistanceCm || cm > 200) {
    return -1;
  }
  return cm;
}

int readFilteredDistanceCm() {
  int readings[3];
  int validCount = 0;

  for (int i = 0; i < 3; i++) {
    int d = readSinglePingCm();
    if (d > 0) {
      readings[validCount++] = d;
    }
    delay(15);
  }

  if (validCount < 2) {
    return -1;
  }
  if (validCount == 2) {
    return (readings[0] + readings[1]) / 2;
  }

  for (int i = 0; i < 2; i++) {
    for (int j = i + 1; j < 3; j++) {
      if (readings[j] < readings[i]) {
        int tmp = readings[i];
        readings[i] = readings[j];
        readings[j] = tmp;
      }
    }
  }
  return readings[1];
}

int readFilteredMetalAdc() {
  int samples[METAL_SAMPLE_COUNT];
  for (int i = 0; i < METAL_SAMPLE_COUNT; i++) {
    samples[i] = analogRead(METAL_ANALOG_PIN);
    delayMicroseconds(200);
  }

  for (int i = 0; i < METAL_SAMPLE_COUNT - 1; i++) {
    for (int j = i + 1; j < METAL_SAMPLE_COUNT; j++) {
      if (samples[j] < samples[i]) {
        int tmp = samples[i];
        samples[i] = samples[j];
        samples[j] = tmp;
      }
    }
  }
  return samples[METAL_SAMPLE_COUNT / 2];
}

void readAiInputs(bool &dryActive, bool &wetActive) {
  dryActive = (digitalRead(AI_DRY_PIN) == AI_DRY_ACTIVE_STATE);
  wetActive = (digitalRead(AI_WET_PIN) == AI_WET_ACTIVE_STATE);
}

AiClass evaluateAiPins(bool dryActive, bool wetActive) {
  if (dryActive && !wetActive) return AI_CLASS_DRY;
  if (wetActive && !dryActive) return AI_CLASS_WET;
  if (dryActive && wetActive) return AI_CLASS_CONFLICT;
  return AI_CLASS_UNKNOWN;
}

const char* aiClassToString(AiClass cls) {
  switch (cls) {
    case AI_CLASS_DRY:      return "DRY";
    case AI_CLASS_WET:      return "WET";
    case AI_CLASS_CONFLICT: return "CONFLICT";
    case AI_CLASS_UNKNOWN:  return "UNKNOWN";
    default:                return "NONE";
  }
}

const char* aiClassValidity(AiClass cls) {
  switch (cls) {
    case AI_CLASS_DRY:
    case AI_CLASS_WET:      return "VALID";
    case AI_CLASS_CONFLICT: return "CONFLICT";
    case AI_CLASS_UNKNOWN:  return "UNKNOWN";
    default:                return "IDLE";
  }
}

// ============================================================================
// 7. SERVO INTERLOCK & TELEMETRY HELPERS
// ============================================================================
void driveServo(Servo &srv, int pin, int angle) {
  if (!srv.attached()) {
    srv.attach(pin);
  }
  srv.write(angle);
}

void detachIdleServos() {
  if (!DETACH_IDLE_SERVOS) return;
  if (wetDryServo.attached() && currentS1Angle == activeS1Home) {
    wetDryServo.detach();
  }
  if (metalServo.attached() && currentS2Angle == activeS2Home) {
    metalServo.detach();
  }
  if (wetAuxServo.attached() && currentS3Angle == activeS3Home) {
    wetAuxServo.detach();
  }
}

void writeServosSafe(int s1Target, int s2Target, int s3Target) {
  // Interlock: Servo 2 (D10) and Servo 3 (D11) can only move away from Home when Servo 1 (D9) is Homed
  int safeS2 = (s1Target == activeS1Home) ? s2Target : activeS2Home;
  int safeS3 = (s1Target == activeS1Home) ? s3Target : activeS3Home;

  int prevS1 = currentS1Angle;
  int prevS2 = currentS2Angle;
  int prevS3 = currentS3Angle;

  currentS1Angle = s1Target;
  currentS2Angle = safeS2;
  currentS3Angle = safeS3;

  bool detachedAny = false;
  if (DETACH_IDLE_SERVOS) {
    if (currentS1Angle == activeS1Home && prevS1 == activeS1Home && wetDryServo.attached()) {
      wetDryServo.detach();
      detachedAny = true;
    }
    if (currentS2Angle == activeS2Home && prevS2 == activeS2Home && metalServo.attached()) {
      metalServo.detach();
      detachedAny = true;
    }
    if (currentS3Angle == activeS3Home && prevS3 == activeS3Home && wetAuxServo.attached()) {
      wetAuxServo.detach();
      detachedAny = true;
    }
  }
  if (detachedAny) {
    delay(25);
  }

  if (currentS1Angle != activeS1Home || prevS1 != activeS1Home || !DETACH_IDLE_SERVOS) {
    driveServo(wetDryServo, SERVO_WET_DRY_PIN, currentS1Angle);
  }
  if (currentS2Angle != activeS2Home || prevS2 != activeS2Home || !DETACH_IDLE_SERVOS) {
    driveServo(metalServo, SERVO_METAL_PIN, currentS2Angle);
  }
  if (currentS3Angle != activeS3Home || prevS3 != activeS3Home || !DETACH_IDLE_SERVOS) {
    driveServo(wetAuxServo, SERVO_WET_AUX_PIN, currentS3Angle);
  }
}

void emitServoPositions() {
  Serial.print(F("SERVO:S1="));
  Serial.print(currentS1Angle);
  Serial.print(F("|S2="));
  Serial.print(currentS2Angle);
  Serial.print(F("|S3="));
  Serial.println(currentS3Angle);
}

void returnServosHome() {
  writeServosSafe(activeS1Home, activeS2Home, activeS3Home);
  Serial.print(F("SERVO:HOME:S1="));
  Serial.print(activeS1Home);
  Serial.print(F("|S2="));
  Serial.print(activeS2Home);
  Serial.print(F("|S3="));
  Serial.println(activeS3Home);
}

void returnAllServosHomeForce() {
  currentS1Angle = activeS1Home;
  currentS2Angle = activeS2Home;
  currentS3Angle = activeS3Home;
  driveServo(wetDryServo, SERVO_WET_DRY_PIN, activeS1Home);
  delay(200);
  driveServo(metalServo, SERVO_METAL_PIN, activeS2Home);
  delay(200);
  driveServo(wetAuxServo, SERVO_WET_AUX_PIN, activeS3Home);
  delay(350);
  detachIdleServos();
  Serial.print(F("SERVO:HOME:S1="));
  Serial.print(activeS1Home);
  Serial.print(F("|S2="));
  Serial.print(activeS2Home);
  Serial.print(F("|S3="));
  Serial.println(activeS3Home);
}

void emitAiTelemetry(bool dryActive, bool wetActive, AiClass cls) {
  Serial.print(F("AI:DRY="));
  Serial.print(dryActive ? 1 : 0);
  Serial.print(F("|WET="));
  Serial.print(wetActive ? 1 : 0);
  Serial.print(F("|CLASS="));
  Serial.print(aiClassToString(cls));
  Serial.print(F("|VALID="));
  Serial.println(aiClassValidity(cls));
}

void emitMetalTelemetry(int adcVal, bool contactNow, bool latchedNow) {
  Serial.print(F("METAL:ADC="));
  Serial.print(adcVal);
  Serial.print(F("|THR="));
  Serial.print(activeMetalThreshold);
  Serial.print(F("|CONTACT="));
  Serial.print(contactNow ? 1 : 0);
  Serial.print(F("|LATCHED="));
  Serial.println(latchedNow ? 1 : 0);
}

void sampleAndLatchMetal(unsigned long now, bool emitPeriodic) {
  int adcVal = readFilteredMetalAdc();
  if (adcVal > peakMetalAdc) {
    peakMetalAdc = adcVal;
  }

  bool contactNow = (adcVal >= activeMetalThreshold);

  if (contactNow) {
    if (!metalDebouncing) {
      metalDebouncing = true;
      metalDebounceStartMs = now;
    } else if (!metalLatched && (now - metalDebounceStartMs >= METAL_DEBOUNCE_MS)) {
      metalLatched = true;
      emitMetalTelemetry(adcVal, true, true);
    }
  } else {
    metalDebouncing = false;
  }

  if (emitPeriodic && ((now - lastSampleMs >= 120) || ((contactNow ? 1 : 0) != lastReportedMetalContact))) {
    lastSampleMs = now;
    lastReportedMetalContact = contactNow ? 1 : 0;
    emitMetalTelemetry(adcVal, contactNow, metalLatched);
  }
}

void emitIdleCalibrationHeartbeat() {
  bool dryActive = false;
  bool wetActive = false;
  readAiInputs(dryActive, wetActive);
  int adcVal = readFilteredMetalAdc();
  bool contactNow = (adcVal >= activeMetalThreshold);

  Serial.print(F("CAL:ADC="));
  Serial.print(adcVal);
  Serial.print(F("|THR="));
  Serial.print(activeMetalThreshold);
  Serial.print(F("|CONTACT="));
  Serial.print(contactNow ? 1 : 0);
  Serial.print(F("|LATCHED="));
  Serial.print(metalLatched ? 1 : 0);
  Serial.print(F("|AI_DRY="));
  Serial.print(dryActive ? 1 : 0);
  Serial.print(F("|AI_WET="));
  Serial.println(wetActive ? 1 : 0);
}

void emitSortEvent(
  const char* eventKey,
  int s1Target,
  int s2Target,
  int s3Target,
  int distCm,
  const char* aiLabel,
  const char* validLabel,
  int metalAdc,
  bool isMetal,
  bool isTestCommand,
  const char* errorReason
) {
  Serial.print(F("EVENT:"));
  Serial.print(eventKey);
  if (errorReason != nullptr) {
    Serial.print(F("|REASON:"));
    Serial.print(errorReason);
  }
  Serial.print(F("|DIST:"));
  Serial.print(distCm);
  Serial.print(F("|AI:"));
  Serial.print(aiLabel);
  Serial.print(F("|VALID:"));
  Serial.print(validLabel);
  Serial.print(F("|METAL_ADC:"));
  Serial.print(metalAdc);
  Serial.print(F("|METAL:"));
  Serial.print(isMetal ? 1 : 0);
  Serial.print(F("|S1:"));
  Serial.print(s1Target);
  Serial.print(F("|S2:"));
  Serial.print(s2Target);
  Serial.print(F("|S3:"));
  Serial.print(s3Target);
  if (isTestCommand) {
    Serial.print(F("|SOURCE:TEST"));
  }
  Serial.println();
}

void resetCycleData() {
  metalLatched = false;
  metalDebouncing = false;
  peakMetalAdc = 0;
  lastReportedMetalContact = -1;
  lastAiCandidate = AI_CLASS_NONE;
  aiStableCount = 0;
  lastReportedDry = -1;
  lastReportedWet = -1;
}

void enterState(SystemState next) {
  currentState = next;
  stateStartMs = millis();
  lastSampleMs = 0;
  cooldownServosDetached = false;
}

void actuateAndHold(const char* eventKey, int s1Target, int s2Target, int s3Target, int distCm, const char* aiLabel, const char* validLabel, int metalAdc, bool isMetal, bool isTest) {
  writeServosSafe(s1Target, s2Target, s3Target);
  emitSortEvent(eventKey, currentS1Angle, currentS2Angle, currentS3Angle, distCm, aiLabel, validLabel, metalAdc, isMetal, isTest, nullptr);
  enterState(STATE_HOLD_SORT);
}

// ============================================================================
// 8. SERIAL COMMAND HANDLER
// ============================================================================
void emitConfigTelemetry() {
  Serial.print(F("CFG:DIST="));
  Serial.print(activeMinDistanceCm);
  Serial.print(',');
  Serial.print(activeTargetDistanceCm);
  Serial.print(F("|S1="));
  Serial.print(activeS1Wet);
  Serial.print(',');
  Serial.print(activeS1Home);
  Serial.print(',');
  Serial.print(activeS1DryPass);
  Serial.print(',');
  Serial.print(activeS1Sanitary);
  Serial.print(F("|S2="));
  Serial.print(activeS2Dry);
  Serial.print(',');
  Serial.print(activeS2Home);
  Serial.print(',');
  Serial.print(activeS2Metal);
  Serial.print(F("|S3="));
  Serial.print(activeS3Home);
  Serial.print(',');
  Serial.println(activeS3Wet);
}

bool parseCsvInts(const String &csv, int *out, int expectedCount) {
  int start = 0;
  for (int i = 0; i < expectedCount; i++) {
    int comma = csv.indexOf(',', start);
    String token;
    if (i < expectedCount - 1) {
      if (comma == -1) return false;
      token = csv.substring(start, comma);
      start = comma + 1;
    } else {
      token = (comma == -1) ? csv.substring(start) : csv.substring(start, comma);
    }
    token.trim();
    if (token.length() == 0) return false;
    out[i] = token.toInt();
  }
  return true;
}

void checkSerialCommands() {
  if (!Serial.available()) return;

  String cmd = Serial.readStringUntil('\n');
  cmd.trim();
  if (cmd.length() == 0) return;

  String upper = cmd;
  upper.toUpperCase();

  if (upper == "PING") {
    Serial.println(F("ACK:PONG|AUTO_BIN_4X_WITBLOX_A1"));
  } else if (upper == "GET_CONFIG") {
    emitConfigTelemetry();
  } else if (upper == "HOME") {
    returnAllServosHomeForce();
    resetCycleData();
    enterState(STATE_IDLE);
  } else if (upper == "READ_SENSORS") {
    bool dryActive = false;
    bool wetActive = false;
    readAiInputs(dryActive, wetActive);
    emitAiTelemetry(dryActive, wetActive, evaluateAiPins(dryActive, wetActive));
    int adcVal = readFilteredMetalAdc();
    emitMetalTelemetry(adcVal, adcVal >= activeMetalThreshold, metalLatched);
  } else if (upper.startsWith("SET_METAL_THRESHOLD:")) {
    int parsed = cmd.substring(20).toInt();
    if (parsed >= 10 && parsed <= 1000) {
      activeMetalThreshold = parsed;
      Serial.print(F("ACK:THRESHOLD="));
      Serial.println(activeMetalThreshold);
      int adcVal = readFilteredMetalAdc();
      emitMetalTelemetry(adcVal, adcVal >= activeMetalThreshold, metalLatched);
    } else {
      Serial.println(F("ERR:INVALID_THRESHOLD_RANGE_10_1000"));
    }
  } else if (upper.startsWith("SET_DIST_RANGE:")) {
    int vals[2];
    if (parseCsvInts(cmd.substring(15), vals, 2)) {
      int minD = constrain(vals[0], 2, 150);
      int maxD = constrain(vals[1], minD, 200);
      activeMinDistanceCm = minD;
      activeTargetDistanceCm = maxD;
      Serial.print(F("ACK:DIST_RANGE="));
      Serial.print(activeMinDistanceCm);
      Serial.print(',');
      Serial.println(activeTargetDistanceCm);
    } else {
      Serial.println(F("ERR:INVALID_DIST_RANGE"));
    }
  } else if (upper.startsWith("SET_S1_ANGLES:")) {
    int vals[4];
    String payload = cmd.substring(14);
    bool has4 = parseCsvInts(payload, vals, 4);
    if (has4 || parseCsvInts(payload, vals, 3)) {
      activeS1Wet = constrain(vals[0], 0, 180);
      activeS1Home = constrain(vals[1], 0, 180);
      activeS1DryPass = constrain(vals[2], 0, 180);
      if (has4) {
        activeS1Sanitary = constrain(vals[3], 0, 180);
      }
      if (currentState == STATE_IDLE) {
        returnAllServosHomeForce();
      }
      Serial.print(F("ACK:S1_ANGLES="));
      Serial.print(activeS1Wet);
      Serial.print(',');
      Serial.print(activeS1Home);
      Serial.print(',');
      Serial.print(activeS1DryPass);
      Serial.print(',');
      Serial.println(activeS1Sanitary);
    } else {
      Serial.println(F("ERR:INVALID_S1_ANGLES"));
    }
  } else if (upper.startsWith("SET_S2_ANGLES:")) {
    int vals[3];
    if (parseCsvInts(cmd.substring(14), vals, 3)) {
      activeS2Dry = constrain(vals[0], 0, 180);
      activeS2Home = constrain(vals[1], 0, 180);
      activeS2Metal = constrain(vals[2], 0, 180);
      if (currentState == STATE_IDLE) {
        returnAllServosHomeForce();
      }
      Serial.print(F("ACK:S2_ANGLES="));
      Serial.print(activeS2Dry);
      Serial.print(',');
      Serial.print(activeS2Home);
      Serial.print(',');
      Serial.println(activeS2Metal);
    } else {
      Serial.println(F("ERR:INVALID_S2_ANGLES"));
    }
  } else if (upper.startsWith("SET_S3_ANGLES:")) {
    int vals[2];
    if (parseCsvInts(cmd.substring(14), vals, 2)) {
      activeS3Home = constrain(vals[0], 0, 180);
      activeS3Wet = constrain(vals[1], 0, 180);
      if (currentState == STATE_IDLE) {
        returnAllServosHomeForce();
      }
      Serial.print(F("ACK:S3_ANGLES="));
      Serial.print(activeS3Home);
      Serial.print(',');
      Serial.println(activeS3Wet);
    } else {
      Serial.println(F("ERR:INVALID_S3_ANGLES"));
    }
  } else if (upper == "TEST_S1") {
    writeServosSafe(activeS1Wet, activeS2Home, activeS3Home);
    emitServoPositions();
    delay(700);
    writeServosSafe(activeS1DryPass, activeS2Home, activeS3Home);
    emitServoPositions();
    delay(800);
    returnServosHome();
    delay(S1_HOME_SETTLE_MS);
    detachIdleServos();
  } else if (upper == "TEST_S2") {
    if (currentS1Angle != activeS1Home) {
      writeServosSafe(activeS1Home, activeS2Home, activeS3Home);
      delay(S1_HOME_SETTLE_MS);
    }
    writeServosSafe(activeS1Home, activeS2Dry, activeS3Home);
    emitServoPositions();
    delay(700);
    writeServosSafe(activeS1Home, activeS2Metal, activeS3Home);
    emitServoPositions();
    delay(800);
    returnServosHome();
    delay(500);
    detachIdleServos();
  } else if (upper == "TEST_S3") {
    if (currentS1Angle != activeS1Home) {
      writeServosSafe(activeS1Home, activeS2Home, activeS3Home);
      delay(S1_HOME_SETTLE_MS);
    }
    detachIdleServos();
    delay(25);
    writeServosSafe(activeS1Home, activeS2Home, activeS3Wet);
    emitServoPositions();
    delay(1100);
    returnServosHome();
    delay(750);
    detachIdleServos();
  } else if (upper == "TEST_WET") {
    writeServosSafe(activeS1Wet, activeS2Home, activeS3Home);
    emitServoPositions();
    delay(S1_PASS_HOLD_MS);
    writeServosSafe(activeS1Home, activeS2Home, activeS3Home);
    emitServoPositions();
    delay(S1_HOME_SETTLE_MS);
    detachIdleServos();
    delay(25);
    actuateAndHold("WET", activeS1Home, activeS2Home, activeS3Wet, 6, "WET", "VALID", readFilteredMetalAdc(), false, true);
  } else if (upper == "TEST_DRY") {
    writeServosSafe(activeS1DryPass, activeS2Home, activeS3Home);
    emitServoPositions();
    delay(S1_PASS_HOLD_MS);
    writeServosSafe(activeS1Home, activeS2Home, activeS3Home);
    emitServoPositions();
    delay(S1_HOME_SETTLE_MS);
    actuateAndHold("DRY", activeS1Home, activeS2Dry, activeS3Home, 7, "DRY", "VALID", 20, false, true);
  } else if (upper == "TEST_METAL") {
    writeServosSafe(activeS1DryPass, activeS2Home, activeS3Home);
    emitServoPositions();
    delay(S1_PASS_HOLD_MS);
    writeServosSafe(activeS1Home, activeS2Home, activeS3Home);
    emitServoPositions();
    delay(S1_HOME_SETTLE_MS);
    actuateAndHold("METAL", activeS1Home, activeS2Metal, activeS3Home, 6, "DRY", "VALID", 850, true, true);
  } else if (upper == "TEST_SANITARY") {
    actuateAndHold("SANITARY", activeS1Sanitary, activeS2Home, activeS3Home, 6, "SANITARY", "VALID", readFilteredMetalAdc(), false, true);
  } else if (upper == "DEMO_ON") {
    serialDemoMode = true;
    lastDemoTickMs = millis();
    Serial.println(F("INFO:DEMO_ON"));
  } else if (upper == "DEMO_OFF") {
    serialDemoMode = false;
    Serial.println(F("INFO:DEMO_OFF"));
  } else if (upper == "RESET") {
    resetCycleData();
    confirmCount = 0;
    clearCount = 0;
    returnAllServosHomeForce();
    enterState(STATE_IDLE);
    Serial.println(F("ACK:RESET"));
  }
}

void runSerialDemoTick() {
  if (!serialDemoMode || currentState != STATE_IDLE) return;
  if (millis() - lastDemoTickMs < 4000) return;
  lastDemoTickMs = millis();

  if (demoStep == 0) {
    actuateAndHold("METAL", activeS1Home, activeS2Metal, activeS3Home, 6, "DRY", "VALID", 840, true, false);
  } else if (demoStep == 1) {
    actuateAndHold("DRY", activeS1Home, activeS2Dry, activeS3Home, 7, "DRY", "VALID", 18, false, false);
  } else {
    actuateAndHold("WET", activeS1Home, activeS2Home, activeS3Wet, 5, "WET", "VALID", 15, false, false);
  }
  demoStep = (demoStep + 1) % 3;
}

// ============================================================================
// 9. SETUP & MAIN NON-BLOCKING STATE MACHINE LOOP
// ============================================================================
void setup() {
  Serial.begin(9600);
  Serial.setTimeout(50);

  pinMode(AI_DRY_PIN, INPUT);
  pinMode(AI_WET_PIN, INPUT);
  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);
  pinMode(METAL_ANALOG_PIN, INPUT);
  if (ENABLE_4WAY_SANITARY) {
    pinMode(SANITARY_PIN, INPUT_PULLUP);
  }

  returnAllServosHomeForce();
  delay(150);

  Serial.print(F("INFO:BOOT|AI_DRY_PIN=D"));
  Serial.print(AI_DRY_PIN);
  Serial.print(F("|AI_WET_PIN=D"));
  Serial.print(AI_WET_PIN);
  Serial.print(F("|S1_PIN=D"));
  Serial.print(SERVO_WET_DRY_PIN);
  Serial.print(F("|S2_PIN=D"));
  Serial.print(SERVO_METAL_PIN);
  Serial.print(F("|S3_PIN=D"));
  Serial.print(SERVO_WET_AUX_PIN);
  Serial.print(F("|METAL_PIN=A1|THR="));
  Serial.println(activeMetalThreshold);
  emitConfigTelemetry();
  emitIdleCalibrationHeartbeat();
  Serial.println(F("STAGE:IDLE"));
  Serial.println(F("Auto Bin 4x ready (WitBlox AI + Two-Plate Metal)."));
}

void loop() {
  checkSerialCommands();
  runSerialDemoTick();

  unsigned long now = millis();

  switch (currentState) {
    case STATE_IDLE: {
      if (now - lastHeartbeatMs >= TELEMETRY_HEARTBEAT_MS) {
        lastHeartbeatMs = now;
        emitIdleCalibrationHeartbeat();
      }

      int dist = readFilteredDistanceCm();
      if (dist >= activeMinDistanceCm && dist <= activeTargetDistanceCm) {
        confirmCount++;
      } else {
        confirmCount = 0;
      }

      if (confirmCount >= REQUIRED_CONFIRMATIONS) {
        confirmCount = 0;
        activeDistanceCm = dist;
        resetCycleData();

        Serial.print(F("SENSOR:DIST="));
        Serial.println(activeDistanceCm);
        Serial.println(F("STAGE:CHECKING_AI"));

        if (ENABLE_4WAY_SANITARY && digitalRead(SANITARY_PIN) == SANITARY_ACTIVE_STATE) {
          actuateAndHold("SANITARY", activeS1Sanitary, activeS2Home, activeS3Home, activeDistanceCm, "SANITARY", "VALID", readFilteredMetalAdc(), false, false);
        } else {
          enterState(STATE_SETTLE_AI);
        }
      }
      delay(20);
      break;
    }

    case STATE_SETTLE_AI: {
      if (now - lastSampleMs >= TELEMETRY_HEARTBEAT_MS) {
        lastSampleMs = now;
        emitIdleCalibrationHeartbeat();
      }
      if (now - stateStartMs >= ULTRASONIC_TRIGGER_DELAY_MS) {
        enterState(STATE_CHECK_AI);
      }
      break;
    }

    case STATE_CHECK_AI: {
      if (now - lastSampleMs >= AI_SAMPLE_INTERVAL_MS) {
        lastSampleMs = now;

        bool dryActive = false;
        bool wetActive = false;
        readAiInputs(dryActive, wetActive);
        AiClass candidate = evaluateAiPins(dryActive, wetActive);

        if ((dryActive ? 1 : 0) != lastReportedDry || (wetActive ? 1 : 0) != lastReportedWet) {
          lastReportedDry = dryActive ? 1 : 0;
          lastReportedWet = wetActive ? 1 : 0;
          emitAiTelemetry(dryActive, wetActive, candidate);
        }

        if ((candidate == AI_CLASS_DRY || candidate == AI_CLASS_WET) && candidate == lastAiCandidate) {
          aiStableCount++;
        } else {
          lastAiCandidate = candidate;
          aiStableCount = (candidate == AI_CLASS_DRY || candidate == AI_CLASS_WET) ? 1 : 0;
        }

        // Valid stable classification achieved
        if (aiStableCount >= AI_REQUIRED_STABLE_SAMPLES) {
          emitAiTelemetry(dryActive, wetActive, candidate);

          if (candidate == AI_CLASS_WET) {
            // WET path: move Servo 1 (D9) to activeS1Wet while D10 & D11 stay Homed, then home D9 before moving D11
            writeServosSafe(activeS1Wet, activeS2Home, activeS3Home);
            emitServoPositions();
            enterState(STATE_PASS_WET);
            break;
          }

          if (candidate == AI_CLASS_DRY) {
            // DRY path: move Servo 1 (D9) to activeS1DryPass while D10 & D11 stay at Home
            writeServosSafe(activeS1DryPass, activeS2Home, activeS3Home);
            emitServoPositions();
            enterState(STATE_PASS_TO_STAGE2);
            break;
          }
        }
      }

      // Classification timeout -> UNKNOWN or CONFLICT (NEVER default to DRY)
      if (now - stateStartMs >= AI_CLASSIFICATION_TIMEOUT_MS) {
        bool dryActive = false;
        bool wetActive = false;
        readAiInputs(dryActive, wetActive);
        AiClass finalFail = (dryActive && wetActive) ? AI_CLASS_CONFLICT : AI_CLASS_UNKNOWN;

        emitAiTelemetry(dryActive, wetActive, finalFail);
        Serial.println(F("STAGE:AI_ERROR"));
        emitSortEvent(
          "ERROR",
          activeS1Home,
          activeS2Home,
          activeS3Home,
          activeDistanceCm,
          aiClassToString(finalFail),
          aiClassValidity(finalFail),
          readFilteredMetalAdc(),
          false,
          false,
          finalFail == AI_CLASS_CONFLICT ? "AI_CONFLICT" : "AI_UNKNOWN"
        );
        returnServosHome();
        resetCycleData();
        enterState(STATE_COOLDOWN);
      }
      break;
    }

    case STATE_PASS_WET: {
      if (now - stateStartMs >= S1_PASS_HOLD_MS) {
        // Return main Servo 1 (D9) to Home BEFORE moving Wet Servo 3 (D11)
        writeServosSafe(activeS1Home, activeS2Home, activeS3Home);
        emitServoPositions();
        enterState(STATE_HOME_MAIN_BEFORE_WET);
      }
      break;
    }

    case STATE_HOME_MAIN_BEFORE_WET: {
      if (!cooldownServosDetached && (now - stateStartMs >= 650)) {
        detachIdleServos();
        cooldownServosDetached = true;
      }
      if (now - stateStartMs >= S1_HOME_SETTLE_MS) {
        // Main Servo 1 (D9) is verified Homed & detached; now move Servo 3 (D11) to Wet side
        detachIdleServos();
        actuateAndHold("WET", activeS1Home, activeS2Home, activeS3Wet, activeDistanceCm, "WET", "VALID", readFilteredMetalAdc(), false, false);
      }
      break;
    }

    case STATE_PASS_TO_STAGE2: {
      // Keep polling metal plates during drop, while D10 & D11 stay strictly at Home
      sampleAndLatchMetal(now, false);
      if (now - stateStartMs >= S1_PASS_HOLD_MS) {
        // Return main Servo 1 (D9) to Home BEFORE allowing Servo 2 (D10) to move
        writeServosSafe(activeS1Home, activeS2Home, activeS3Home);
        emitServoPositions();
        enterState(STATE_HOME_MAIN_BEFORE_S2);
      }
      break;
    }

    case STATE_HOME_MAIN_BEFORE_S2: {
      sampleAndLatchMetal(now, false);
      if (now - stateStartMs >= S1_HOME_SETTLE_MS) {
        detachIdleServos();
        Serial.println(F("STAGE:CHECKING_METAL"));
        enterState(STATE_CHECK_METAL);
      }
      break;
    }

    case STATE_CHECK_METAL: {
      sampleAndLatchMetal(now, true);

      bool metalWindowDone = (now - stateStartMs >= METAL_WAIT_MS);
      bool latchedSettled = metalLatched && (now - metalDebounceStartMs >= METAL_POST_LATCH_HOLD_MS);

      if (latchedSettled || metalWindowDone) {
        // Main Servo 1 (D9) is verified Homed; now Servo 2 (D10) moves to Metal or Dry
        if (metalLatched) {
          actuateAndHold("METAL", activeS1Home, activeS2Metal, activeS3Home, activeDistanceCm, "DRY", "VALID", peakMetalAdc, true, false);
        } else {
          actuateAndHold("DRY", activeS1Home, activeS2Dry, activeS3Home, activeDistanceCm, "DRY", "VALID", peakMetalAdc, false, false);
        }
      }
      break;
    }

    case STATE_HOLD_SORT: {
      if (now - stateStartMs >= MOVE_HOLD_MS) {
        returnServosHome();
        resetCycleData();
        enterState(STATE_COOLDOWN);
      }
      break;
    }

    case STATE_COOLDOWN: {
      if (!cooldownServosDetached && (now - stateStartMs >= 800)) {
        detachIdleServos();
        cooldownServosDetached = true;
      }
      if (now - stateStartMs >= COOLDOWN_MS) {
        clearCount = 0;
        enterState(STATE_WAIT_CLEAR);
      }
      break;
    }

    case STATE_WAIT_CLEAR: {
      int dist = readFilteredDistanceCm();
      if (dist < activeMinDistanceCm || dist > activeTargetDistanceCm) {
        clearCount++;
      } else {
        clearCount = 0;
        if (now - lastHeartbeatMs >= 800) {
          lastHeartbeatMs = now;
          emitIdleCalibrationHeartbeat();
        }
      }

      if (clearCount >= CLEAR_CONFIRMATIONS_REQUIRED) {
        clearCount = 0;
        activeDistanceCm = -1;
        Serial.println(F("STAGE:IDLE"));
        Serial.println(F("Ready for next object..."));
        enterState(STATE_IDLE);
      } else {
        delay(20);
      }
      break;
    }
  }
}
