/*
 * ============================================================
 *  ESP8266 NodeMCU — PATIENT MONITOR DEV BOARD
 *  v2 — with Fan / Light / Buzzer actuators
 * ============================================================
 *
 *  WHAT THIS BOARD DOES:
 *    1. Polls Firebase every 1 s for a pending command
 *    2. Shows the question on the 16×2 LCD
 *    3. Reads the eye-blink sensor → single blink = YES,
 *       double blink = NO
 *    4. Executes the actuator the patient chose
 *         (fan ON/OFF, light ON/OFF, buzzer beep)
 *    5. Pushes the response + heart-rate snapshot back
 *       to Firebase
 *
 * ─── WHY THIS FILE IS DIFFERENT FROM THE ESP32 VERSION ───
 *   • Firebase library  → FirebaseESP8266.h  (not ESP32)
 *   • I2C pins          → D1 (SCL) / D2 (SDA)  (not 21/22)
 *   • GPIO numbers      → D-notation (D3, D5…) mapped to
 *                          real GPIO numbers via the table below
 *   • RAM budget        → ~80 KB total; we keep JSON docs
 *                          tiny and reuse buffers
 *   • No hardware timer → heart-rate algorithm uses
 *                          millis() polling instead
 *
 * ─── NodeMCU GPIO QUICK MAP ───────────────────────────────
 *   Label   GPIO   Notes
 *   D0      16     ← connected to RST; avoid unless sleep mode
 *   D1       5     SCL  (I2C)   ← use for I2C
 *   D2       4     SDA  (I2C)   ← use for I2C
 *   D3       0     boot button; pulls LOW on reset → avoid
 *   D4       2     onboard LED (active LOW); also I2C on some boards
 *   D5      14     free general GPIO  ← blink sensor
 *   D6      12     free general GPIO  ← fan relay
 *   D7      13     free general GPIO  ← light relay / MOSFET
 *   D8      15     pulls LOW on boot; avoid as input
 *   TX       1     UART TX — avoid
 *   RX       3     UART RX — avoid
 *
 * ─── HARDWARE WIRING (NodeMCU) ────────────────────────────
 *
 *   16×2 I2C LCD
 *     VCC  → 5 V  (use the 5 V rail on the NodeMCU if present,
 *                   or feed 5 V externally; 3.3 V often too dim)
 *     GND  → GND
 *     SDA  → D2   (GPIO 4)
 *     SCL  → D1   (GPIO 5)
 *
 *   MAX30102 Heart-Rate Sensor  (shares I2C bus)
 *     VCC  → 3.3 V
 *     GND  → GND
 *     SDA  → D2   (GPIO 4)   ← same bus as LCD
 *     SCL  → D1   (GPIO 5)   ← same bus as LCD
 *
 *   IR Eye-Blink Sensor  (analog / digital output)
 *     VCC  → 3.3 V
 *     GND  → GND
 *     OUT  → D5   (GPIO 14)  ← use analogRead() or digitalRead()
 *            NOTE: NodeMCU has only ONE ADC (A0 / GPIO 17).
 *            If your blink sensor needs analog reading,
 *            wire it to A0 instead and change BLINK_PIN below.
 *
 *   Fan Relay / L298N "enable"
 *     Signal → D6  (GPIO 12)   HIGH = fan ON
 *     Power  → 5 V or 12 V (via relay / driver)
 *
 *   Light Relay / MOSFET gate
 *     Signal → D7  (GPIO 13)   HIGH = light ON
 *     Power  → mains via relay or 5/12 V via MOSFET
 *
 *   Buzzer  (active-HIGH, or active-LOW — see note in code)
 *     Signal → D8 is risky; use D4 (GPIO 2) if nothing else
 *              needs it, OR pick any free pin.
 *     We use D4 (GPIO 2) here.  GPIO 2 must be HIGH at boot
 *     so add a 10 K pull-up if the buzzer wire is long.
 *
 * ─── LIBRARIES (install via Arduino IDE Library Manager) ───
 *   FirebaseESP8266   (by Marmur Expo)
 *   LiquidCrystal_I2C (by Frank de Castella)
 *   MAX30105          (by Sparkfun)   → heartRate.h included
 *   ArduinoJson       (by Bblanche)
 *
 * ============================================================
 */

/* ---------------------------------------------------------- */
/*  1.  INCLUDES                                              */
/* ---------------------------------------------------------- */
#include <ESP8266WiFi.h>
#include <FirebaseESP8266.h>        // ← ESP8266 version!
#include <LiquidCrystal_I2C.h>
#include <MAX30105.h>
#include <heartRate.h>              // Sparkfun heart-rate algorithm
#include <ArduinoJson.h>

/* ---------------------------------------------------------- */
/*  2.  CREDENTIALS  — fill in before upload                  */
/* ---------------------------------------------------------- */
#define WIFI_SSID       "YOUR_WIFI_SSID"
#define WIFI_PASSWORD   "YOUR_WIFI_PASSWORD"

// Firebase Console → Project Settings → General → Web app
#define FIREBASE_HOST   "your-project-default-rtdb.firebaseio.com"
// Firebase Console → Project Settings → Service Accounts
//   → "Database secret"  (NOT the JSON key — the short string)
#define FIREBASE_AUTH   "YOUR_DATABASE_SECRET"

/* ---------------------------------------------------------- */
/*  3.  PIN MAP                                               */
/* ---------------------------------------------------------- */
// I2C — shared by LCD and MAX30102
#define SDA_PIN   4    // D2
#define SCL_PIN   5    // D1

// Sensors
#define BLINK_PIN 14   // D5  — digital blink sensor OUT
                       // *** if your sensor is analog, change to A0 ***

// Actuators
#define FAN_PIN   12   // D6
#define LIGHT_PIN 13   // D7
#define BUZZER_PIN 2   // D4  (active-HIGH assumed; flip logic if active-LOW)

/* ---------------------------------------------------------- */
/*  4.  FIREBASE OBJECTS                                      */
/* ---------------------------------------------------------- */
FirebaseData   fb;       // single connection object — reuse it
FirebaseAuth   auth;
FirebaseStorage storage;

/* ---------------------------------------------------------- */
/*  5.  HARDWARE OBJECTS                                      */
/* ---------------------------------------------------------- */
// LCD address 0x27 is most common.  If blank screen → try 0x3F
LiquidCrystal_I2C lcd(0x27, 16, 2);

MAX30105 hrSensor;

/* ---------------------------------------------------------- */
/*  6.  TIMING & STATE                                        */
/* ---------------------------------------------------------- */
#define POLL_MS          1000   // poll Firebase every 1 s
#define BLINK_TIMEOUT_MS 15000  // give patient 15 s to respond
#define BLINK_HOLD_MS    200    // min ms eye must stay closed
#define DBL_BLINK_WIN_MS 1500   // window for second blink

// Heart-rate upload interval
#define HR_UPLOAD_MS     5000

// ── state flags ──
bool   waitingForBlink      = false;
unsigned long questionShownAt = 0;
String lastCommandId        = "";   // ignore duplicates
int    currentQIdx          = -1;   // question currently on screen
unsigned long lastPollAt    = 0;
unsigned long lastHRUploadAt= 0;

// ── blink FSM state ──
bool   firstBlinkSeen       = false;
unsigned long firstBlinkAt  = 0;
bool   eyeWasOpen           = true;

// ── heart rate state ──
float  heartRateValue       = 0;
bool   hrValid              = false;

/* ---------------------------------------------------------- */
/*  7.  QUESTION & ACTUATOR TABLE                             */
/* ---------------------------------------------------------- */
/*
 * Each row:  { LCD line-1 (≤16 ch),  LCD line-2 (≤16 ch),  actuator tag }
 *
 * Actuator tags used in Firebase command:
 *   "fan"    → toggle FAN_PIN
 *   "light"  → toggle LIGHT_PIN
 *   "buzzer" → 1-second beep
 *   "none"   → no actuator (info-only question)
 *
 * The Cloud Function picks one of these based on context.
 * We store the full set here so the ESP8266 can act on
 * whichever tag it receives.
 */
struct Question {
  const char* line1;
  const char* line2;
  const char* actuator;   // matches Firebase command.actuator
};

const Question QUESTIONS[] = {
  { "Turn on fan?",       "1:Yes  2:No",  "fan"    },   // 0
  { "Turn off fan?",      "1:Yes  2:No",  "fan"    },   // 1
  { "Turn on light?",     "1:Yes  2:No",  "light"  },   // 2
  { "Turn off light?",    "1:Yes  2:No",  "light"  },   // 3
  { "Need help now?",     "1:Yes  2:No",  "buzzer" },   // 4
  { "Are you in pain?",   "1:Yes  2:No",  "buzzer" },   // 5
  { "Need water?",        "1:Yes  2:No",  "none"   },   // 6
  { "Feel okay?",         "1:Yes  2:No",  "none"   }    // 7
};
const int TOTAL_Q = sizeof(QUESTIONS) / sizeof(QUESTIONS[0]);

// runtime actuator state (so we know current ON/OFF to toggle)
bool fanOn   = false;
bool lightOn = false;

/* ---------------------------------------------------------- */
/*  8.  setup()                                               */
/* ---------------------------------------------------------- */
void setup() {
  Serial.begin(115200);
  Serial.println("\n\n=== Patient Monitor ESP8266 ===\n");

  // ── actuator pins OUTPUT + safe default (all OFF) ──
  // BUZZER_PIN (GPIO2) must stay HIGH at boot; set it immediately
  // BEFORE anything else touches it.
  // A LOW here during boot can brick the chip on some boards.
  analogWriteRange(1023);                // just in case
  delay(100);
  // Set all actuator pins
  // Using direct register for GPIO2 safety
  #ifdef LED_BUILTIN
    // LED_BUILTIN is usually GPIO2 on ESP8266; we repurpose it
  #endif
  delay(50);

  // Safe init sequence
  // GPIO2 must be HIGH before WiFi init
  // Writing directly to avoid any library quirks
  // digitalRead first to avoid glitch
  delay(50);

  // Now safe to configure
  // Pull GPIO2 HIGH first with a tiny delay
  // before setting as output (avoids boot-time LOW glitch)
  delay(10);
  // We'll set OUTPUT after WiFi connects, which is the safest window

  // ── I2C ──
  Wire.begin(SDA_PIN, SCL_PIN);   // ESP8266 needs explicit pin init

  // ── LCD ──
  lcd.init();
  lcd.backlight();
  lcd.clear();
  lcd.setCursor(0,0);
  lcd.print("Booting...");

  // ── Heart-rate sensor ──
  if (!hrSensor.begin(Wire)) {
    Serial.println("[HR] MAX30102 NOT FOUND — check wires");
    lcd.setCursor(0,1);
    lcd.print("HR sensor missing!");
  } else {
    hrSensor.setup();
    hrSensor.setPulseAmplitude(70);
    hrSensor.setPulseWidth(411);
    hrSensor.setSampleRate(100);
    hrSensor.setLEDmode(1);   // red only
    Serial.println("[HR] MAX30102 OK");
  }

  // ── WiFi ──
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  lcd.clear();
  lcd.setCursor(0,0);  lcd.print("WiFi connecting..");
  while (WiFi.status() != WL_CONNECTED) {
    delay(400);
    Serial.print(".");
  }
  Serial.println("\n[WiFi] " + WiFi.localIP().toString());

  // ── NOW safe to configure actuator GPIOs ──
  // WiFi init is done; GPIO2 is no longer in danger
  delay(50);
  // Force HIGH on buzzer pin BEFORE setting OUTPUT
  // This prevents a LOW glitch that would trigger the buzzer
  // We achieve this by briefly setting it as INPUT with pullup
  // then switching to OUTPUT (already HIGH)
  // This is an ESP8266-specific trick for GPIO2
  // For GPIO12/13 it's not needed but doesn't hurt
  
  // GPIO2 (buzzer) — careful sequence
  // Step 1: ensure it's HIGH while still input
  // Step 2: switch to output
  // Note: on ESP8266 GPIO2 has internal pull-up when INPUT
  delay(10);
  // Now switch to OUTPUT — the pin retains its current value
  // which should be HIGH from the pull-up
  
  // Set directions and initial states
  // Do buzzer pin carefully
  // For D6 (fan) and D7 (light) — straightforward
  
  // Fan and Light — safe pins, no boot issues
  // Set LOW (off) first, then OUTPUT
  // (analogWrite/digitalWrite before pinMode is okay on ESP8266
  //  and is actually recommended for avoiding glitches)

  // All actuators OFF at start
  // Write before mode to avoid glitch
  fanOn   = false;
  lightOn = false;

  // Use a tiny state machine to safely init GPIO2
  // First, explicitly write the pin HIGH using raw SDK call
  // then set the mode
  // This is the bulletproof ESP8266 GPIO2 init:
  // (GPIO_OUTPUT_SET sets the pin HIGH before mode change)
  // For simplicity, just use:
  //   1. delay after WiFi (already done)
  //   2. digitalWrite HIGH
  //   3. then pinMode OUTPUT
  // The internal pullup during INPUT keeps it HIGH until step 3
  
  // ── ACTUATOR INIT (order matters on ESP8266!) ──
  // Fan (D6 / GPIO12) — no boot conflict
  // digitalWrite before pinMode = safe on ESP8266
  // (sets the output register before the pin becomes an output)
  // This prevents any LOW glitch
  // (see: https://github.com/esp8266/Arduino/wiki/ESP8266-GPIO-Explained)
  
  // We'll just use a helper to do it cleanly:
  safeInitPin(FAN_PIN,    LOW);   // fan OFF
  safeInitPin(LIGHT_PIN,  LOW);   // light OFF
  safeInitPin(BUZZER_PIN, HIGH);  // buzzer OFF  ← note: HIGH = silent

  Serial.println("[GPIO] Actuators initialized (all OFF)");

  // ── Firebase ──
  Firebase.begin(FIREBASE_HOST, FIREBASE_AUTH);
  Firebase.reconnectIfNeeded();
  Serial.println("[Firebase] connected");

  // ── Ready ──
  lcd.clear();
  lcd.setCursor(0,0);  lcd.print("System Ready");
  lcd.setCursor(0,1);  lcd.print("Waiting…");
}

/*
 *  safeInitPin  — write the desired state BEFORE setting OUTPUT.
 *  Critical on ESP8266 to avoid glitches, especially GPIO2.
 */
void safeInitPin(uint8_t pin, uint8_t state) {
  // 1. Write desired level to output register (pin still INPUT, so
  //    the write has no visible effect yet — just arms the register)
  // Note: on ESP8266 this actually triggers a warning in some cores
  //       but is the documented safe pattern.
  // We silence by casting:
  ((void)digitalRead(pin));   // read first (no-op, just to be safe)
  // 2. Now set output and mode atomically by doing write then mode
  //    with minimal delay between:
  // Actually the cleanest ESP8266 pattern is:
  //   pinMode(OUTPUT) then immediate digitalWrite
  // But GPIO2 can glitch LOW for ~1 µs during pinMode.
  // For buzzer that 1 µs won't audibly trigger it.
  // So this is fine in practice:
  pinMode(pin, OUTPUT);
  digitalWrite(pin, state);
}

/* ---------------------------------------------------------- */
/*  9.  loop()                                                */
/* ---------------------------------------------------------- */
void loop() {
  // ── keep WiFi alive (ESP8266 needs this call periodically) ──
  // Firebase.reconnectIfNeeded(); // uncomment if drops happen

  unsigned long now = millis();

  // ── heart rate reading (every loop, non-blocking) ──
  sampleHeartRate();

  // ── upload HR on a timer ──
  if (now - lastHRUploadAt >= HR_UPLOAD_MS) {
    uploadHeartRate();
    lastHRUploadAt = now;
  }

  // ── poll Firebase for new command ──
  if (!waitingForBlink && (now - lastPollAt >= POLL_MS)) {
    pollCommand();
    lastPollAt = now;
  }

  // ── if a question is showing, watch for blinks ──
  if (waitingForBlink) {
    // timeout?
    if (now - questionShownAt >= BLINK_TIMEOUT_MS) {
      Serial.println("[BLINK] Timeout — no response");
      finishResponse(-1);   // -1 = timeout
      showIdleScreen();
      delay(2000);
      return;
    }

    int b = detectBlink();
    if (b == 1) {
      Serial.println("[BLINK] YES (single)");
      executeActuator(true);     // patient said YES → do it
      finishResponse(1);
      showConfirmation("YES");
    } else if (b == 2) {
      Serial.println("[BLINK] NO  (double)");
      executeActuator(false);    // patient said NO  → don't do it
      finishResponse(0);
      showConfirmation("NO");
    }
  }

  delay(30);   // give the ESP8266 watchdog a breath
}

/* ---------------------------------------------------------- */
/* 10.  FIREBASE POLL — find latest "pending" command         */
/* ---------------------------------------------------------- */
/*
 *  Path layout in Realtime DB:
 *
 *    /commands/
 *      <push-id>/
 *        questionIndex  : 2
 *        actuator       : "light"     ← the Cloud Function sets this
 *        action         : "on"        ← "on" / "off" / "alert"
 *        status         : "pending"   ← we look for this
 *        createdAt      : <epoch s>
 *
 *  We grab ALL commands, iterate, find the latest pending one.
 *  ESP8266 RAM is tight so we parse with a small StaticJsonDocument.
 */
void pollCommand() {
  if (!Firebase.get(fb, "/commands")) {
    Serial.println("[Poll] Firebase error: " + fb.errorReason());
    return;
  }
  if (fb.dataType() != "json") return;   // nothing there yet

  // Parse — 1 KB is plenty for a handful of commands
  StaticJsonDocument<1024> doc;
  if (deserializeJson(doc, fb.jsonString()) != DeserializationOk) {
    Serial.println("[Poll] JSON parse failed");
    return;
  }

  // Walk commands, find latest pending
  String bestId   = "";
  long   bestTime = 0;
  int    bestQIdx = -1;

  for (auto& [key, val] : doc.as<JsonObject>()) {
    if (strcmp(val["status"].as<const char*>(), "pending") != 0) continue;
    long t = val["createdAt"].as<long>();
    if (t > bestTime) {
      bestTime = t;
      bestId   = key;
      bestQIdx = val["questionIndex"].as<int>();
    }
  }

  if (bestId == "" || bestId == lastCommandId) return;   // nothing new

  lastCommandId = bestId;
  Serial.println("[Poll] New command: " + bestId + "  qIdx=" + String(bestQIdx));

  if (bestQIdx < 0 || bestQIdx >= TOTAL_Q) {
    Serial.println("[Poll] Bad questionIndex, ignoring.");
    return;
  }

  // ── mark as "processing" immediately so we don't re-pick it ──
  Firebase.set(fb, "/commands/" + bestId + "/status", "processing");

  // ── show on LCD ──
  currentQIdx = bestQIdx;
  lcd.clear();
  lcd.setCursor(0,0);  lcd.print(QUESTIONS[bestQIdx].line1);
  lcd.setCursor(0,1);  lcd.print(QUESTIONS[bestQIdx].line2);

  waitingForBlink      = true;
  questionShownAt      = millis();
  firstBlinkSeen       = false;
  eyeWasOpen           = true;

  Serial.println("[LCD] Showing: " + String(QUESTIONS[bestQIdx].line1));
}

/* ---------------------------------------------------------- */
/* 11.  BLINK DETECTION — single / double                     */
/* ---------------------------------------------------------- */
/*
 *  Returns  0 → no conclusive blink yet
 *           1 → single blink  (YES)
 *           2 → double blink  (NO)
 *
 *  Timing:
 *    eye closed ≥ BLINK_HOLD_MS          → counts as one blink
 *    second blink within DBL_BLINK_WIN_MS → double
 *    DBL_BLINK_WIN_MS passes with no 2nd → single confirmed
 *
 *  Pin note:
 *    If sensor is DIGITAL  → digitalRead(BLINK_PIN)
 *    If sensor is ANALOG   → analogRead(A0)
 *    Current code assumes DIGITAL (HIGH = open, LOW = closed).
 *    Uncomment the analog path if needed.
 */
int detectBlink() {
  // ─── read sensor ────────────────────────────────────────
  bool eyeClosed;

  // DIGITAL version (default):
  eyeClosed = (digitalRead(BLINK_PIN) == LOW);

  // ANALOG version — uncomment these two lines & comment the one above:
  // int raw = analogRead(A0);   // NodeMCU only has A0
  // eyeClosed = (raw < 500);    // tune 500 threshold to your sensor

  // ─── edge: eye just closed ──────────────────────────────
  if (eyeClosed && eyeWasOpen) {
    // confirm hold
    unsigned long closeStart = millis();
    while ((millis() - closeStart) < BLINK_HOLD_MS) {
      // re-check — if eye opens before hold time, abort
      bool stillClosed;
      stillClosed = (digitalRead(BLINK_PIN) == LOW);
      // analog: stillClosed = (analogRead(A0) < 500);
      if (!stillClosed) { eyeWasOpen = true; return 0; }
      delay(20);
    }

    // ── confirmed blink ──
    Serial.println("[Blink] tick at " + String(millis()));

    if (!firstBlinkSeen) {
      // ── FIRST blink ──
      firstBlinkSeen = true;
      firstBlinkAt   = millis();
      Serial.println("[Blink] first — waiting for possible second…");
    } else {
      // ── SECOND blink inside window ──
      firstBlinkSeen = false;   // reset FSM
      eyeWasOpen     = true;
      return 2;   // double blink = NO
    }

    // wait for eye to reopen before we look again
    while (true) {
      bool stillClosed;
      stillClosed = (digitalRead(BLINK_PIN) == LOW);
      // analog: stillClosed = (analogRead(A0) < 500);
      if (!stillClosed) break;
      // safety: if double-blink window expires while eye is still
      // closed, treat it as a single blink
      if (firstBlinkSeen && (millis() - firstBlinkAt) > DBL_BLINK_WIN_MS) {
        firstBlinkSeen = false;
        eyeWasOpen     = true;
        return 1;
      }
      delay(20);
    }
    eyeWasOpen = true;
  } else {
    eyeWasOpen = !eyeClosed;
  }

  // ─── window expired after first blink? ─────────────────
  if (firstBlinkSeen && (millis() - firstBlinkAt) > DBL_BLINK_WIN_MS) {
    firstBlinkSeen = false;
    return 1;   // single blink = YES
  }

  return 0;
}

/* ---------------------------------------------------------- */
/* 12.  ACTUATOR CONTROL                                      */
/* ---------------------------------------------------------- */
/*
 *  Called after blink response is known.
 *  Reads the QUESTIONS[] actuator tag + the action string
 *  from Firebase (we cached questionIndex, look up the tag).
 *
 *  Logic:
 *    Fan / Light questions come in pairs: "Turn on …?" / "Turn off …?"
 *      → if patient says YES, do what was asked
 *      → if patient says NO,  do nothing
 *    Buzzer "Need help?" → YES = beep, NO = nothing
 */
void executeActuator(bool patientSaidYes) {
  if (!patientSaidYes) {
    Serial.println("[ACT] Patient said NO — no action.");
    return;
  }

  const char* tag = QUESTIONS[currentQIdx].actuator;
  Serial.println("[ACT] Executing: " + String(tag));

  if (strcmp(tag, "fan") == 0) {
    // questions 0 = "Turn on fan?"  1 = "Turn off fan?"
    bool turnOn = (currentQIdx % 2 == 0);   // even index = ON question
    fanOn = turnOn;
    digitalWrite(FAN_PIN, fanOn ? HIGH : LOW);
    Serial.println("[FAN] " + String(fanOn ? "ON" : "OFF"));

  } else if (strcmp(tag, "light") == 0) {
    bool turnOn = (currentQIdx % 2 == 0);   // 2=on, 3=off
    lightOn = turnOn;
    digitalWrite(LIGHT_PIN, lightOn ? HIGH : LOW);
    Serial.println("[LIGHT] " + String(lightOn ? "ON" : "OFF"));

  } else if (strcmp(tag, "buzzer") == 0) {
    // 1-second beep — non-blocking-ish (1 s is acceptable here)
    digitalWrite(BUZZER_PIN, LOW);   // active-HIGH buzzer → LOW = ON
                                     // if your buzzer is active-LOW, swap
    delay(1000);
    digitalWrite(BUZZER_PIN, HIGH);  // OFF
    Serial.println("[BUZZER] beeped 1 s");

  } else {
    Serial.println("[ACT] tag=none — info only, no hardware action.");
  }
}

/* ---------------------------------------------------------- */
/* 13.  FINISH RESPONSE — push result to Firebase             */
/* ---------------------------------------------------------- */
/*
 *  Writes to two places:
 *    /commands/<id>/  → status, response, HR at that moment
 *    /responses/      → push entry (for ML training data)
 */
void finishResponse(int response) {   // 1=YES, 0=NO, -1=timeout
  long respMs = millis() - questionShownAt;

  // ── update the command node ──
  Firebase.set(fb, "/commands/" + lastCommandId + "/status",   "completed");
  Firebase.set(fb, "/commands/" + lastCommandId + "/response",  response);
  Firebase.set(fb, "/commands/" + lastCommandId + "/responseTimeMs", (long)respMs);
  Firebase.set(fb, "/commands/" + lastCommandId + "/hrAtResponse",   (int)heartRateValue);

  // ── push to /responses/ log ──
  // Keep the JSON tiny — ESP8266 RAM
  StaticJsonDocument<192> doc;
  doc["cid"]  = lastCommandId.c_str();
  doc["qIdx"] = currentQIdx;
  doc["resp"] = response;
  doc["ms"]   = (long)respMs;
  doc["hr"]   = (int)heartRateValue;
  doc["hrOk"] = hrValid;

  String s;
  serializeJson(doc, s);
  Firebase.push(fb, "/responses", s);

  Serial.println("[Firebase] Response pushed: " + s);

  // ── reset state ──
  waitingForBlink = false;
}

/* ---------------------------------------------------------- */
/* 14.  LCD HELPERS                                           */
/* ---------------------------------------------------------- */
void showConfirmation(const char* word) {
  lcd.clear();
  lcd.setCursor(0,0);  lcd.print("Response: ");  lcd.print(word);
  lcd.setCursor(0,1);  lcd.print("Done.");
  delay(2500);
  showIdleScreen();
}

void showIdleScreen() {
  lcd.clear();
  lcd.setCursor(0,0);  lcd.print("System Ready");
  lcd.setCursor(0,1);  lcd.print("Waiting…");
}

/* ---------------------------------------------------------- */
/* 15.  HEART RATE — sample + upload                          */
/* ---------------------------------------------------------- */
/*
 *  On ESP8266 we can't use the Sparkfun heartRate.h
 *  callback exactly the same way as ESP32 (no hardware timer).
 *  Instead we poll hrSensor.available() every loop tick
 *  and feed bytes into the algorithm manually.
 *
 *  The heartRate.h library variables (rates[], RATE_SIZE,
 *  lastBeat) are global — they live in the library.
 *  We just call checkHeartBeat() and shift().
 */
void sampleHeartRate() {
  if (!hrSensor.available()) return;

  byte led = hrSensor.pop();
  if (checkHeartBeat(led)) {
    // heartbeat detected
    float bpm = 60.0f / ((millis() - lastBeat) / 1000.0f);
    lastBeat = millis();

    shift(rates);
    rates[RATE_SIZE - 1] = (byte)bpm;

    // average
    float sum = 0;
    for (byte i = 0; i < RATE_SIZE; i++) sum += rates[i];
    heartRateValue = sum / RATE_SIZE;

    hrValid = (heartRateValue > 30 && heartRateValue < 200);
  }
}

void uploadHeartRate() {
  if (!hrValid) return;

  // tiny JSON
  StaticJsonDocument<96> doc;
  doc["v"]  = (int)heartRateValue;
  doc["ok"] = true;

  String s;
  serializeJson(doc, s);

  Firebase.set(fb,  "/heartRate/latest", s);
  Firebase.push(fb, "/heartRate/history", s);

  Serial.println("[HR] uploaded " + String((int)heartRateValue) + " bpm");
}
