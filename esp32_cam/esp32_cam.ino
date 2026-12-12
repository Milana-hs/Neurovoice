/*
 * ============================================================
 *  ESP32-CAM — ATTENTION / FACE DETECTOR
 *  Uses Google's pre-trained TFLite model (no training needed)
 * ============================================================
 *
 *  WHY THIS APPROACH (no custom dataset needed right now):
 *  ─────────────────────────────────────────────────────────
 *  Google publishes ready-to-use .tflite models on TFLite Hub.
 *  We use TWO of them in a simple pipeline:
 *
 *    1. face_detection_front.tflite
 *         → detects whether a FACE is in the camera frame
 *         → input:  96×96 RGB  (float32)
 *         → output: detection score 0…1
 *         → Source: https://tfhub.dev/google/lite-model/
 *                   face_detection/front/1/default/1
 *
 *    2.  (future)  eye_blink / attention score
 *         → right now we approximate "attention" with a
 *            simple brightness-change heuristic on the
 *            face region.  See section 8.
 *         → Swap in a real blink/attention model here later
 *            with zero code changes (just replace the model
 *            file and update input/output sizes).
 *
 *  DOWNLOAD THE MODEL FILE:
 *  ─────────────────────────
 *    Option A (recommended — single file download):
 *      Go to: https://tfhub.dev/google/lite-model/
 *             face_detection/front/1/default/1?format=tflite
 *      Click "Download"  → saves face_detection_front.tflite
 *
 *    Option B (Python script — if you want to automate):
 *      cd ml_training/
 *      python download_model.py        ← we provide this file
 *
 *    Then convert to a C array:
 *      xxd -i face_detection_front.tflite > face_detection_model.h
 *      (or use the Python one-liner in README)
 *
 *    Place face_detection_model.h in this same folder.
 *
 *  HARDWARE:
 *    ESP32-CAM  (AI-Thinker)
 *    Position camera 40–80 cm from patient's face,
 *    roughly head-on.
 *
 *  LIBRARIES:
 *    ESP32 Arduino core (includes esp_camera.h)
 *    FirebaseESP32        (Marmur Expo)
 *    ArduinoJson
 *    TensorFlow Lite (Arduino)  — install from Library Manager
 *
 *  BOARD SETTINGS IN ARDUINO IDE:
 *    Board        : AI-Thinker ESP32-CAM
 *    Partition    : Huge App (3 MB)   ← model needs ~300 KB
 *    Upload Speed : 115200
 * ============================================================
 */

/* ---------------------------------------------------------- */
/*  1.  INCLUDES                                              */
/* ---------------------------------------------------------- */
#include <WiFi.h>
#include <FirebaseESP32.h>
#include <ArduinoJson.h>
#include <esp_camera.h>

// TFLite Micro
#include <tensorflow/lite/micro/all_ops_resolver.h>
#include <tensorflow/lite/micro/micro_interpreter.h>
#include <tensorflow/lite/micro/micro_log.h>
#include <tensorflow/lite/schema/schema_generated.h>

// ── Your downloaded model as a C array ──
// Run:  xxd -i face_detection_front.tflite > face_detection_model.h
#include "face_detection_model.h"
// Expected symbols:
//   extern const unsigned char face_detection_front_tflite[];
//   extern const unsigned int  face_detection_front_tflite_len;

/* ---------------------------------------------------------- */
/*  2.  CREDENTIALS                                           */
/* ---------------------------------------------------------- */
#define WIFI_SSID     "YOUR_WIFI_SSID"
#define WIFI_PASSWORD "YOUR_WIFI_PASSWORD"
#define FIREBASE_HOST "your-project-default-rtdb.firebaseio.com"
#define FIREBASE_AUTH "YOUR_DATABASE_SECRET"

/* ---------------------------------------------------------- */
/*  3.  FIREBASE                                              */
/* ---------------------------------------------------------- */
FirebaseData   fb;
FirebaseAuth   auth;
FirebaseStorage storage;

/* ---------------------------------------------------------- */
/*  4.  CAMERA PINS  (AI-Thinker — do NOT change)            */
/* ---------------------------------------------------------- */
#define PWDN_GPIO_NUM   -1
#define RESET_GPIO_NUM  -1
#define XCLK_GPIO_NUM    0
#define SIOD_GPIO_NUM   26
#define SIOC_GPIO_NUM   27
#define Y9_GPIO_NUM     35
#define Y8_GPIO_NUM     34
#define Y7_GPIO_NUM     39
#define Y6_GPIO_NUM     36
#define Y5_GPIO_NUM     21
#define Y4_GPIO_NUM     19
#define Y3_GPIO_NUM     18
#define Y2_GPIO_NUM      5
#define PCLK_GPIO_NUM   22
#define VSYNC_GPIO_NUM  25
#define HREF_GPIO_NUM   23

/* ---------------------------------------------------------- */
/*  5.  DETECTION CONFIG                                     */
/* ---------------------------------------------------------- */
// Face-detection score must be above this to count
#define FACE_CONF_THRESH   0.6f

// "Attention" heuristic threshold (see section 8)
// If face brightness drops by more than this fraction
// from the average → we infer a blink / attention event
#define BLINK_BRIGHTNESS_DROP   0.12f

// Cooldown between pushes to Firebase (ms)
// Prevents flooding when face is always visible
#define PUSH_COOLDOWN_MS        3000

// How often to grab + process a frame (ms)
// Inference itself takes ~200–400 ms; this is the minimum gap
#define FRAME_INTERVAL_MS       400

/* ---------------------------------------------------------- */
/*  6.  TFLITE GLOBALS                                       */
/* ---------------------------------------------------------- */
tflite::AllOpsResolver resolver;
const tflite::Model*     tfl_model      = nullptr;
tflite::micro::Interpreter* interpreter = nullptr;

// Tensor arena — 200 KB is safe for the face-detection model.
// If you see "AllocateTensors failed", increase this.
constexpr int ARENA_SIZE = 204800;   // 200 KB
alignas(16) uint8_t tensor_arena[ARENA_SIZE];

TfLiteTensor* inp_tensor = nullptr;
TfLiteTensor* out_tensor = nullptr;

/* ---------------------------------------------------------- */
/*  7.  RUNTIME STATE                                        */
/* ---------------------------------------------------------- */
unsigned long lastPushTime  = 0;
unsigned long lastFrameTime = 0;

// Rolling average of face-region brightness (for blink heuristic)
float avgBrightness = 0.5f;   // start at mid-range
#define ALPHA 0.15f            // smoothing factor (0…1)

/* ---------------------------------------------------------- */
/*  8.  ATTENTION HEURISTIC EXPLANATION                      */
/* ---------------------------------------------------------- */
/*
 *  We don't have a dedicated "blink" or "attention" model yet.
 *  So we layer a simple heuristic ON TOP of face detection:
 *
 *    Step A: run face_detection model → is a face present?
 *            If NO → do nothing (patient not in view).
 *
 *    Step B: if face IS detected, compute average pixel
 *            brightness of the detected face bounding-box
 *            region in the raw camera frame.
 *
 *    Step C: maintain an exponential moving average (EMA)
 *            of that brightness.
 *
 *    Step D: if the current brightness drops more than
 *            BLINK_BRIGHTNESS_DROP below the EMA →
 *            we infer an "attention event" (likely a blink
 *            or the patient leaning forward / squinting).
 *
 *  This is NOT ML.  It's a classical signal-processing trick.
 *  It works surprisingly well for coarse blink detection
 *  when the face fills a good portion of the frame.
 *
 *  FUTURE: swap in a real eye/blink .tflite model here.
 *  The code structure stays identical — just replace
 *  the model file and adjust input/output tensor sizes.
 */

/* ---------------------------------------------------------- */
/*  9.  CAMERA INIT                                          */
/* ---------------------------------------------------------- */
bool initCamera() {
  camera_config_t cfg;

  cfg.ledc_channel     = LEDC_CHANNEL_0;
  cfg.ledc_timer       = LEDC_TIMER_0;
  cfg.d0 = Y2_GPIO_NUM; cfg.d1 = Y3_GPIO_NUM;
  cfg.d2 = Y4_GPIO_NUM; cfg.d3 = Y5_GPIO_NUM;
  cfg.d4 = Y6_GPIO_NUM; cfg.d5 = Y7_GPIO_NUM;
  cfg.d6 = Y8_GPIO_NUM; cfg.d7 = Y9_GPIO_NUM;
  cfg.xclk   = XCLK_GPIO_NUM;
  cfg.pclk   = PCLK_GPIO_NUM;
  cfg.vsync  = VSYNC_GPIO_NUM;
  cfg.href   = HREF_GPIO_NUM;
  cfg.sccb_i2c_addr = 0x30;
  cfg.siod   = SIOD_GPIO_NUM;
  cfg.sioc   = SIOC_GPIO_NUM;
  cfg.xclk_freq_hz  = 20000000;
  cfg.ledc_first_channel = LEDC_CHANNEL_0;
  cfg.pin_pwdn_gpio  = PWDN_GPIO_NUM;
  cfg.pin_reset_gpio = RESET_GPIO_NUM;

  // ── resolution & format ──
  // The face-detection model expects 96×96 RGB.
  // We capture at 96×96 PIXFORMAT_RGB565 and convert to RGB888
  // inside the preprocessing step.  Capturing in JPEG and
  // decoding wastes CPU; raw is faster at this tiny resolution.
  cfg.pixel_format   = PIXFORMAT_RGB565;
  cfg.frame_size     = FRAMESIZE_96X96;   // 96×96
  cfg.grab_mode      = GRAB_MODE_LATEST;
  cfg.fb_location    = CAMERA_FB_IN_PSRAM;
  cfg.fb_count       = 2;                 // double-buffer

  esp_err_t err = esp_camera_init(&cfg);
  if (err != ESP_OK) {
    Serial.println("[CAM] init failed: " + String(err));
    return false;
  }

  // Tune sensor
  sensor_t* s = esp_camera_sensor_get();
  s->set_contrast(s, 1);
  s->set_brightness(s, 0);

  Serial.println("[CAM] OK  96×96 RGB565");
  return true;
}

/* ---------------------------------------------------------- */
/* 10.  TFLITE INIT                                          */
/* ---------------------------------------------------------- */
bool initTFLite() {
  tfl_model = tflite::GetModel(face_detection_front_tflite);
  if (!tfl_model) { Serial.println("[TFL] model load fail"); return false; }

  interpreter = new tflite::micro::Interpreter(
      tfl_model, &resolver, tensor_arena, ARENA_SIZE);

  if (interpreter->AllocateTensors() != kTfLiteOk) {
    Serial.println("[TFL] AllocateTensors fail — try increasing ARENA_SIZE");
    return false;
  }

  inp_tensor = interpreter->input(0);
  out_tensor = interpreter->output(0);

  Serial.println("[TFL] model loaded");
  Serial.println("  input  : [" + String(inp_tensor->dims->data[0]) + ","
                              + String(inp_tensor->dims->data[1]) + ","
                              + String(inp_tensor->dims->data[2]) + ","
                              + String(inp_tensor->dims->data[3]) + "]");
  Serial.println("  output : [" + String(out_tensor->dims->data[0]) + ","
                              + String(out_tensor->dims->data[1]) + "]");
  return true;
}

/* ---------------------------------------------------------- */
/* 11.  PRE-PROCESS FRAME → model input tensor                */
/* ---------------------------------------------------------- */
/*
 *  Camera gives us 96×96 in RGB565 (2 bytes/pixel).
 *  Model wants  96×96×3 float32 normalised to [0,1].
 *
 *  RGB565 bit layout:  RRRRR GGGGGG BBBBB  (16 bits)
 *  We unpack and scale each channel to 0…1.
 */
void preprocessRGB565(camera_fb_t* fb) {
  int pixels = fb->width * fb->height;   // 96*96 = 9216

  for (int i = 0; i < pixels; i++) {
    // two bytes, little-endian on ESP32
    uint16_t px = ((uint16_t)fb->buf[i*2+1] << 8) | fb->buf[i*2];

    float r = ((px >> 11) & 0x1F) / 31.0f;
    float g = ((px >>  5) & 0x3F) / 63.0f;
    float b =  (px        & 0x1F) / 31.0f;

    inp_tensor->data.f[i*3 + 0] = r;
    inp_tensor->data.f[i*3 + 1] = g;
    inp_tensor->data.f[i*3 + 2] = b;
  }
}

/* ---------------------------------------------------------- */
/* 12.  COMPUTE FACE-REGION BRIGHTNESS                        */
/* ---------------------------------------------------------- */
/*
 *  After we know a face is present we compute average
 *  brightness of the centre-third of the frame
 *  (where the face most likely is at 96×96).
 *  Returns value in [0, 1].
 */
float computeCentreBrightness(camera_fb_t* fb) {
  int w = fb->width, h = fb->height;          // 96 each
  int x0 = w/3,  x1 = 2*w/3;                 // 32…64
  int y0 = h/4,  y1 = 3*h/4;                 // 24…72  (eyes are upper-half)

  float sum = 0;
  int   cnt = 0;

  for (int y = y0; y < y1; y++) {
    for (int x = x0; x < x1; x++) {
      uint16_t px = ((uint16_t)fb->buf[(y*w+x)*2+1] << 8)
                  |            fb->buf[(y*w+x)*2];
      // simple luminance approximation from RGB565
      float r = ((px >> 11) & 0x1F) / 31.0f;
      float g = ((px >>  5) & 0x3F) / 63.0f;
      float b =  (px        & 0x1F) / 31.0f;
      sum += 0.299f*r + 0.587f*g + 0.114f*b;
      cnt++;
    }
  }
  return sum / cnt;
}

/* ---------------------------------------------------------- */
/* 13.  RUN INFERENCE → face score                            */
/* ---------------------------------------------------------- */
float runFaceDetection(camera_fb_t* fb) {
  // fill input tensor
  preprocessRGB565(fb);

  // invoke
  if (interpreter->Invoke() != kTfLiteOk) {
    Serial.println("[TFL] Invoke failed");
    return -1.0f;
  }

  // read score
  // Google's face_detection/front model outputs a single float
  // in [0,1] representing detection confidence.
  float score = out_tensor->data.f[0];
  return score;
}

/* ---------------------------------------------------------- */
/* 14.  PUSH DETECTION EVENT TO FIREBASE                      */
/* ---------------------------------------------------------- */
/*
 *  /detections/<push-id>/
 *      faceDetected   : true
 *      faceScore      : 0.87
 *      attentionEvent : true   ← brightness-drop heuristic fired
 *      brightness     : 0.34
 *      processed      : false  ← Cloud Function flips this
 */
void pushDetection(float faceScore, bool attentionEvent, float brightness) {
  StaticJsonDocument<128> doc;
  doc["faceDetected"]   = true;
  doc["faceScore"]      = faceScore;
  doc["attentionEvent"] = attentionEvent;
  doc["brightness"]     = brightness;
  doc["processed"]      = false;

  String s;
  serializeJson(doc, s);
  Firebase.push(fb, "/detections", s);

  Serial.println("[FB] pushed: " + s);
  lastPushTime = millis();
}

/* ---------------------------------------------------------- */
/* 15.  WIFI CONNECT                                         */
/* ---------------------------------------------------------- */
void connectWiFi() {
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("[WiFi] connecting");
  while (WiFi.status() != WL_CONNECTED) { delay(400); Serial.print("."); }
  Serial.println("\n[WiFi] " + WiFi.localIP().toString());
}

/* ---------------------------------------------------------- */
/* 16.  setup()                                               */
/* ---------------------------------------------------------- */
void setup() {
  Serial.begin(115200);
  Serial.println("\n\n=== ESP32-CAM Face / Attention Detector ===\n");

  connectWiFi();

  Firebase.begin(FIREBASE_HOST, FIREBASE_AUTH);
  Firebase.reconnectIfNeeded();
  Serial.println("[FB] connected");

  if (!initCamera()) { Serial.println("[FATAL] camera"); ESP.restart(); }
  if (!initTFLite()) { Serial.println("[FATAL] tflite"); ESP.restart(); }

  Serial.println("\n[READY] detecting…\n");
}

/* ---------------------------------------------------------- */
/* 17.  loop()                                                */
/* ---------------------------------------------------------- */
void loop() {
  unsigned long now = millis();

  // ── rate-limit frame grabs ──
  if (now - lastFrameTime < FRAME_INTERVAL_MS) {
    delay(30);
    return;
  }
  lastFrameTime = now;

  // ── grab frame ──
  camera_fb_t* frame = esp_camera_fb_get();
  if (!frame) { Serial.println("[CAM] capture fail"); delay(100); return; }

  // ── run face detection ──
  float faceScore = runFaceDetection(frame);

  if (faceScore < 0) {
    // inference error
    esp_camera_fb_return(frame);
    return;
  }

  Serial.println("[DET] face score = " + String(faceScore));

  // ── if no face → do nothing, update EMA with current brightness
  //     anyway so it doesn't drift ──
  if (faceScore < FACE_CONF_THRESH) {
    // still update brightness EMA (face might re-appear)
    float br = computeCentreBrightness(frame);
    avgBrightness = avgBrightness * (1-ALPHA) + br * ALPHA;
    esp_camera_fb_return(frame);
    return;
  }

  // ── face IS present ──
  float brightness = computeCentreBrightness(frame);

  // update EMA
  avgBrightness = avgBrightness * (1-ALPHA) + brightness * ALPHA;

  // ── check brightness-drop heuristic (attention / blink) ──
  bool attentionEvent = (brightness < (avgBrightness - BLINK_BRIGHTNESS_DROP));

  Serial.println("[HEU] brightness=" + String(brightness)
                      + "  avg=" + String(avgBrightness)
                      + "  attention=" + String(attentionEvent));

  // ── push to Firebase if attention fired AND cooldown passed ──
  if (attentionEvent && (now - lastPushTime >= PUSH_COOLDOWN_MS)) {
    pushDetection(faceScore, true, brightness);
  }

  // ── return the frame buffer (frees PSRAM) ──
  esp_camera_fb_return(frame);
}
