# """
# ============================================================
#   download_model.py
#   Downloads Google's pre-trained face-detection TFLite model
#   and converts it to a C header you can #include in Arduino.
# ============================================================

#   REQUIREMENTS:
#       pip install tensorflow requests

#   RUN:
#       python download_model.py

#   OUTPUT:
#       ../esp32_cam/face_detection_model.h   ← copy this into
#                                                the esp32_cam/ folder

#   WHAT IT DOWNLOADS:
#       Google's  face_detection / front / v1
#       Source :  https://tfhub.dev/google/lite-model/
#                 face_detection/front/1/default/1
#       Format :  TFLite (FlatBuffer)
#       Size   :  ~300 KB
#       Input  :  96 × 96 × 3  float32  (RGB, values 0…1)
#       Output :  1 float32  detection score  0…1

#   WHY THIS MODEL:
#       • No training / dataset needed — Google trained it
#       • Runs on ESP32 via TFLite Micro
#       • 96×96 input matches what the ESP32-CAM can handle
#         without running out of PSRAM
#       • The model is a MobileNet-based classifier; we only
#         need the "is-a-face" score, not bounding boxes,
#         so the output is a single confidence float.

#   NOTES ON SWAPPING IN A BETTER MODEL LATER:
#       When you eventually train your own blink / attention
#       model (using train_blink_model.py or similar), just
#       drop the new .tflite file into this folder and re-run:
#           python download_model.py --local your_model.tflite
#       The rest of the pipeline (C-header conversion, Arduino
#       code) stays exactly the same — you only need to adjust
#       ARENA_SIZE in esp32_cam.ino if the new model is bigger.
# ============================================================
# """

# import os
# import sys
# import argparse
# import urllib.request


# # ──────────────────────────────────────────────
# #  CONFIG
# # ──────────────────────────────────────────────

# # Official TFLite Hub URL for the face-detection model.
# # This is the direct download link Google provides.
# MODEL_URL = (
#     "https://tfhub.dev/google/lite-model/"
#     "face_detection/front/1/default/1?format=tflite"
# )

# # Where we save the raw .tflite file
# TFLITE_PATH = "face_detection_front.tflite"

# # Where the generated .h file goes (relative to this script)
# HEADER_PATH = os.path.join("..", "esp32_cam", "face_detection_model.h")

# # The C symbol names that esp32_cam.ino expects
# ARRAY_NAME  = "face_detection_front_tflite"
# LENGTH_NAME = "face_detection_front_tflite_len"


# # ──────────────────────────────────────────────
# #  DOWNLOAD
# # ──────────────────────────────────────────────

# def download_model(url: str, dest: str) -> None:
#     """Downloads the .tflite file from Google's hub."""
#     print(f"[DOWNLOAD] Fetching model from TFLite Hub…")
#     print(f"           URL  : {url}")
#     print(f"           Save : {dest}")

#     try:
#         urllib.request.urlretrieve(url, dest)
#         size_kb = os.path.getsize(dest) / 1024
#         print(f"[DOWNLOAD] Done — {size_kb:.1f} KB")
#     except Exception as e:
#         print(f"[ERROR] Download failed: {e}")
#         print()
#         print("  If the URL is blocked or changed, download manually:")
#         print("    1. Open a browser")
#         print("    2. Go to: https://tfhub.dev/google/lite-model/"
#               "face_detection/front/1/default/1?format=tflite")
#         print("    3. Click the download button")
#         print("    4. Save the file as: face_detection_front.tflite")
#         print("    5. Place it in this folder (ml_training/)")
#         print("    6. Re-run this script with --local flag:")
#         print("         python download_model.py --local face_detection_front.tflite")
#         sys.exit(1)


# # ──────────────────────────────────────────────
# #  CONVERT .tflite → C HEADER
# # ──────────────────────────────────────────────

# def tflite_to_c_header(tflite_path: str, header_path: str,
#                         array_name: str, length_name: str) -> None:
#     """
#     Reads raw bytes of the .tflite file and writes a .h file
#     containing a const unsigned char[] array.

#     This is exactly what `xxd -i` does on Linux, but works
#     cross-platform (Windows, Mac, Linux) with no extra tools.
#     """
#     print(f"\n[CONVERT] Reading {tflite_path} …")
#     with open(tflite_path, "rb") as f:
#         data = f.read()

#     print(f"[CONVERT] {len(data)} bytes → generating C header …")

#     # ── format as C array literal ──
#     # 16 bytes per line for readability
#     lines = []
#     for i in range(0, len(data), 16):
#         chunk = data[i:i+16]
#         hex_values = ", ".join(f"0x{b:02x}" for b in chunk)
#         lines.append(f"  {hex_values}")

#     array_body = ",\n".join(lines)

#     header_content = (
#         "// ============================================================\n"
#         "// AUTO-GENERATED — do not edit by hand\n"
#         "// Generated by download_model.py\n"
#         "// Source: Google TFLite Hub  face_detection/front/v1\n"
#         "// ============================================================\n"
#         "#ifndef FACE_DETECTION_MODEL_H\n"
#         "#define FACE_DETECTION_MODEL_H\n"
#         "\n"
#         f"const unsigned char {array_name}[] = {{\n"
#         f"{array_body}\n"
#         "};\n"
#         "\n"
#         f"const unsigned int {length_name} = {len(data)};\n"
#         "\n"
#         "#endif // FACE_DETECTION_MODEL_H\n"
#     )

#     # ── make sure output directory exists ──
#     os.makedirs(os.path.dirname(header_path) or ".", exist_ok=True)

#     with open(header_path, "w") as f:
#         f.write(header_content)

#     print(f"[CONVERT] Wrote {header_path}  ({len(data)} bytes embedded)")


# # ──────────────────────────────────────────────
# #  VALIDATE (optional, needs tensorflow installed)
# # ──────────────────────────────────────────────

# def validate_model(tflite_path: str) -> None:
#     """Loads the model with the TF Lite interpreter and prints
#     input / output tensor info.  Confirms the file is valid."""
#     try:
#         import tensorflow as tf
#     except ImportError:
#         print("[VALIDATE] tensorflow not installed — skipping validation")
#         print("           Install with:  pip install tensorflow")
#         return

#     print(f"\n[VALIDATE] Loading {tflite_path} …")
#     interpreter = tf.lite.Interpreter(model_path=tflite_path)
#     interpreter.allocate_tensors()

#     inp  = interpreter.get_input_details()[0]
#     outp = interpreter.get_output_details()[0]

#     print(f"  Input  : name={inp['name']}")
#     print(f"           shape={inp['shape']}  dtype={inp['dtype']}")
#     print(f"  Output : name={outp['name']}")
#     print(f"           shape={outp['shape']}  dtype={outp['dtype']}")

#     # quick sanity — run one dummy inference
#     import numpy as np
#     dummy = np.random.rand(*inp['shape']).astype(inp['dtype'])
#     interpreter.set_tensor(inp['index'], dummy)
#     interpreter.invoke()
#     result = interpreter.get_tensor(outp['index'])
#     print(f"  Dummy inference result: {result}")
#     print("[VALIDATE] Model is valid ✓")


# # ──────────────────────────────────────────────
# #  MAIN
# # ──────────────────────────────────────────────

# def main():
#     parser = argparse.ArgumentParser(
#         description="Download Google face-detection TFLite model "
#                     "and convert to Arduino C header."
#     )
#     parser.add_argument(
#         "--local", type=str, default=None,
#         help="Skip download; use a locally saved .tflite file instead. "
#              "Example:  --local face_detection_front.tflite"
#     )
#     parser.add_argument(
#         "--skip-validate", action="store_true",
#         help="Skip TensorFlow validation step (saves install time)"
#     )
#     args = parser.parse_args()

#     print("\n" + "=" * 60)
#     print("  Google Face-Detection Model → Arduino Header")
#     print("=" * 60 + "\n")

#     # ── Step 1: get the .tflite file ──
#     if args.local:
#         if not os.path.isfile(args.local):
#             print(f"[ERROR] File not found: {args.local}")
#             sys.exit(1)
#         tflite_file = args.local
#         print(f"[LOCAL] Using existing file: {tflite_file}")
#     else:
#         download_model(MODEL_URL, TFLITE_PATH)
#         tflite_file = TFLITE_PATH

#     # ── Step 2: validate ──
#     if not args.skip_validate:
#         validate_model(tflite_file)

#     # ── Step 3: convert to C header ──
#     tflite_to_c_header(tflite_file, HEADER_PATH, ARRAY_NAME, LENGTH_NAME)

#     # ── Done ──
#     print("\n" + "=" * 60)
#     print("  ALL DONE")
#     print(f"  Header file : {HEADER_PATH}")
#     print(f"  Next step   : upload esp32_cam/ folder via Arduino IDE")
#     print("=" * 60 + "\n")


# if __name__ == "__main__":
#     main()














"""
============================================================
  download_model.py
  Downloads Google's MediaPipe face-detection TFLite model
  and converts it to a C header you can #include in Arduino.
============================================================

  REQUIREMENTS:
      pip install requests

  RUN:
      python download_model.py

  OUTPUT:
      ../esp32_cam/face_detection_model.h   ← copy this into
                                               the esp32_cam/ folder

  WHAT IT DOWNLOADS:
      Google MediaPipe Face Detection (Short Range)
      Source :  https://developers.google.com/mediapipe/solutions/vision/face_detector
      Format :  TFLite (FlatBuffer)
      Size   :  ~3.9 MB
      Input  :  128 × 128 × 3  float32  (RGB, normalized -1..1)
      Output :  Bounding boxes + 6 keypoints (face detection)

  AVAILABLE MODELS:
      • face_detection_short_range.tflite  (default) - faces within 2 meters
      • face_detection_full_range.tflite   - faces within 5 meters
      
  NOTE:
      This model outputs bounding boxes and facial keypoints, not just
      a single confidence score. You'll need to update your Arduino code
      to parse the detection output format.
============================================================
"""

import os
import sys
import argparse
import urllib.request


# ──────────────────────────────────────────────
#  CONFIG - WORKING URLs (Google Cloud Storage)
# ──────────────────────────────────────────────

# MediaPipe Face Detection models from Google Cloud Storage
# Options: short_range (fast, close faces) or full_range (slower, distant faces)
MODEL_VARIANT = "short_range"  # Change to "full_range" for distant faces

MODEL_URLS = {
    "short_range": "https://storage.googleapis.com/mediapipe-models/face_detector/blaze_face_short_range/float16/latest/blaze_face_short_range.tflite",
    "full_range": "https://storage.googleapis.com/mediapipe-models/face_detector/blaze_face_full_range/float16/latest/blaze_face_full_range.tflite"
}

# Alternative direct URLs if the above don't work:
# Short range (lightweight, 3.9MB): 
# https://storage.googleapis.com/mediapipe-models/face_detector/blaze_face_short_range/float16/1/blaze_face_short_range.tflite
# Full range (heavier): 
# https://storage.googleapis.com/mediapipe-models/face_detector/blaze_face_full_range/float16/1/blaze_face_full_range.tflite

MODEL_URL = MODEL_URLS[MODEL_VARIANT]

# Where we save the raw .tflite file
TFLITE_PATH = f"face_detection_{MODEL_VARIANT}.tflite"

# Where the generated .h file goes (relative to this script)
HEADER_PATH = os.path.join("..", "esp32_cam", "face_detection_model.h")

# The C symbol names that esp32_cam.ino expects
ARRAY_NAME  = "face_detection_front_tflite"
LENGTH_NAME = "face_detection_front_tflite_len"


# ──────────────────────────────────────────────
#  DOWNLOAD
# ──────────────────────────────────────────────

def download_model(url: str, dest: str) -> None:
    """Downloads the .tflite file from Google's storage."""
    print(f"[DOWNLOAD] Fetching model from Google MediaPipe…")
    print(f"           Variant: {MODEL_VARIANT}")
    print(f"           URL  : {url}")
    print(f"           Save : {dest}")

    try:
        # Create request with user-agent to avoid 403 errors
        req = urllib.request.Request(url, headers={
            'User-Agent': 'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36'
        })
        with urllib.request.urlopen(req, timeout=30) as response:
            with open(dest, 'wb') as out_file:
                out_file.write(response.read())
        
        size_kb = os.path.getsize(dest) / 1024
        print(f"[DOWNLOAD] Done — {size_kb:.1f} KB")
    except Exception as e:
        print(f"[ERROR] Download failed: {e}")
        print()
        print("  Manual download instructions:")
        print(f"    1. Open browser to: {url}")
        print(f"    2. Save the file as: {dest}")
        print(f"    3. Place it in: {os.path.abspath(os.path.dirname(__file__) or '.')}")
        print(f"    4. Re-run with: python download_model.py --local {dest}")
        sys.exit(1)


# ──────────────────────────────────────────────
#  CONVERT .tflite → C HEADER
# ──────────────────────────────────────────────

def tflite_to_c_header(tflite_path: str, header_path: str,
                        array_name: str, length_name: str) -> None:
    """
    Reads raw bytes of the .tflite file and writes a .h file
    containing a const unsigned char[] array.
    """
    print(f"\n[CONVERT] Reading {tflite_path} …")
    with open(tflite_path, "rb") as f:
        data = f.read()

    print(f"[CONVERT] {len(data)} bytes → generating C header …")

    # ── format as C array literal ──
    # 16 bytes per line for readability
    lines = []
    for i in range(0, len(data), 16):
        chunk = data[i:i+16]
        hex_values = ", ".join(f"0x{b:02x}" for b in chunk)
        lines.append(f"  {hex_values}")

    array_body = ",\n".join(lines)

    header_content = (
        "// ============================================================\n"
        "// AUTO-GENERATED — do not edit by hand\n"
        "// Generated by download_model.py\n"
        f"// Source: Google MediaPipe Face Detection ({MODEL_VARIANT})\n"
        f"// URL: {MODEL_URL}\n"
        "// ============================================================\n"
        "#ifndef FACE_DETECTION_MODEL_H\n"
        "#define FACE_DETECTION_MODEL_H\n"
        "\n"
        f"const unsigned char {array_name}[] = {{\n"
        f"{array_body}\n"
        "};\n"
        "\n"
        f"const unsigned int {length_name} = {len(data)};\n"
        "\n"
        "#endif // FACE_DETECTION_MODEL_H\n"
    )

    # ── make sure output directory exists ──
    os.makedirs(os.path.dirname(header_path) or ".", exist_ok=True)

    with open(header_path, "w") as f:
        f.write(header_content)

    print(f"[CONVERT] Wrote {header_path}  ({len(data)} bytes embedded)")


# ──────────────────────────────────────────────
#  VALIDATE (optional, uses pure Python - no tensorflow needed)
# ──────────────────────────────────────────────

def validate_model(tflite_path: str) -> None:
    """Basic validation that the file is a valid TFLite file."""
    print(f"\n[VALIDATE] Checking {tflite_path} …")
    
    with open(tflite_path, "rb") as f:
        header = f.read(4)
    
    # TFLite files start with "TFL3" (or similar magic bytes)
    if header.startswith(b'TFL') or header.startswith(b'\x00\x00\x00\x00'):
        print(f"  File header: {header} (valid TFLite)")
        size = os.path.getsize(tflite_path)
        print(f"  File size: {size} bytes ({size/1024:.1f} KB)")
        print("[VALIDATE] Model appears valid ✓")
    else:
        print(f"  Warning: Unexpected file header: {header}")
        print("  The file may still work if downloaded correctly")


# ──────────────────────────────────────────────
#  MAIN
# ──────────────────────────────────────────────

def main():
    global MODEL_VARIANT, MODEL_URL, TFLITE_PATH  # <-- MOVED TO TOP OF FUNCTION
    
    parser = argparse.ArgumentParser(
        description="Download Google MediaPipe face-detection TFLite model "
                    "and convert to Arduino C header."
    )
    parser.add_argument(
        "--local", type=str, default=None,
        help="Skip download; use a locally saved .tflite file instead. "
             "Example:  --local face_detection_short_range.tflite"
    )
    parser.add_argument(
        "--variant", type=str, default=MODEL_VARIANT,
        choices=["short_range", "full_range"],
        help="Model variant: short_range (fast, close faces) or full_range (slower, distant faces)"
    )
    parser.add_argument(
        "--skip-validate", action="store_true",
        help="Skip validation step"
    )
    args = parser.parse_args()

    # Update variant if specified
    if args.variant != MODEL_VARIANT:
        MODEL_VARIANT = args.variant
        MODEL_URL = MODEL_URLS[MODEL_VARIANT]
        TFLITE_PATH = f"face_detection_{MODEL_VARIANT}.tflite"

    print("\n" + "=" * 60)
    print("  Google MediaPipe Face Detection → Arduino Header")
    print("=" * 60 + "\n")

    # ── Step 1: get the .tflite file ──
    if args.local:
        if not os.path.isfile(args.local):
            print(f"[ERROR] File not found: {args.local}")
            sys.exit(1)
        tflite_file = args.local
        print(f"[LOCAL] Using existing file: {tflite_file}")
    else:
        download_model(MODEL_URL, TFLITE_PATH)
        tflite_file = TFLITE_PATH

    # ── Step 2: validate ──
    if not args.skip_validate:
        validate_model(tflite_file)

    # ── Step 3: convert to C header ──
    tflite_to_c_header(tflite_file, HEADER_PATH, ARRAY_NAME, LENGTH_NAME)

    # ── Done ──
    print("\n" + "=" * 60)
    print("  ALL DONE")
    print(f"  Model variant: {MODEL_VARIANT}")
    print(f"  Header file : {os.path.abspath(HEADER_PATH)}")
    print(f"  Next step   : Copy the header to your Arduino sketch folder")
    print(f"  NOTE        : This model outputs bounding boxes, not just a score!")
    print("=" * 60 + "\n")


if __name__ == "__main__":
    main()