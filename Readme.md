patient_monitor_v2/
├── esp32_cam/
│   └── esp32_cam.ino              ← camera + face detection + attention heuristic
├── esp8266_dev_board/
│   └── esp8266_dev_board.ino      ← LCD + blink sensor + HR + actuators
├── firebase_function/
│   ├── index.js                   ← Cloud Functions (trigger + actuator state)
│   ├── package.json
│   └── database.rules.json        ← Realtime DB rules
├── ml_training/
│   └── download_model.py          ← downloads + converts Google's model
├── mobile_app/                    ← phone app (Expo), from NeuroVoiceHealth
└── README.md                      ← this file