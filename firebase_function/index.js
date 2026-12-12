/*
 * ============================================================
 *  Firebase Cloud Function  v2
 *  Patient Monitor — Trigger & Command Router
 * ============================================================
 *
 *  WHAT CHANGED FROM v1:
 *    • Detection payload now has faceDetected + attentionEvent
 *    • Command payload now includes "actuator" and "action"
 *      so the ESP8266 knows which device to control
 *    • Question selection is context-aware: if the fan is
 *      already ON we don't ask "turn on fan?" again
 *    • Actuator-state tracking lives in Firebase under
 *      /actuatorState/  and is updated by the ESP8266
 *
 *  PATH LAYOUT:
 *    /detections/<push-id>/
 *        faceDetected   : true
 *        faceScore      : 0.87
 *        attentionEvent : true       ← trigger condition
 *        brightness     : 0.34
 *        processed      : false      ← we set true after handling
 *
 *    /commands/<push-id>/
 *        questionIndex  : 2          ← maps to QUESTIONS[] on ESP8266
 *        actuator       : "light"
 *        action         : "on"       ← "on" | "off" | "alert"
 *        status         : "pending"
 *        createdAt      : <epoch s>
 *        triggeredBy    : <detection push-id>
 *
 *    /actuatorState/
 *        fan            : false      ← updated by ESP8266 after action
 *        light          : false
 *
 *    /responses/<push-id>/           ← written by ESP8266
 *    /heartRate/                     ← written by ESP8266
 *
 *  SETUP (same as v1):
 *    npm install
 *    firebase deploy --only functions
 * ============================================================
 */

const functions = require("firebase-functions");
const admin     = require("firebase-admin");
admin.initializeApp();

/* ---------------------------------------------------------- */
/*  1.  QUESTION REGISTRY                                     */
/* ---------------------------------------------------------- */
/*
 *  Must stay in sync with the QUESTIONS[] array in
 *  esp8266_dev_board.ino.  Index here = index on the LCD.
 *
 *  Each entry also declares which actuator it targets and
 *  what action it requests.  The Cloud Function uses this
 *  table to pick the RIGHT question given current state.
 */
const QUESTIONS = [
  // idx  line1              actuator   action
  { idx: 0, text: "Turn on fan?",      actuator: "fan",    action: "on"    },
  { idx: 1, text: "Turn off fan?",     actuator: "fan",    action: "off"   },
  { idx: 2, text: "Turn on light?",    actuator: "light",  action: "on"    },
  { idx: 3, text: "Turn off light?",   actuator: "light",  action: "off"   },
  { idx: 4, text: "Need help now?",    actuator: "buzzer", action: "alert" },
  { idx: 5, text: "Are you in pain?",  actuator: "buzzer", action: "alert" },
  { idx: 6, text: "Need water?",       actuator: "none",   action: "none"  },
  { idx: 7, text: "Feel okay?",        actuator: "none",   action: "none"  },
];

/* ---------------------------------------------------------- */
/*  2.  CONFIG                                                */
/* ---------------------------------------------------------- */
const MIN_FACE_SCORE   = 0.6;      // ignore low-confidence detections
const COOLDOWN_SECONDS = 12;       // min gap between two commands

/* ---------------------------------------------------------- */
/*  3.  TRIGGER: new detection written by ESP32-CAM           */
/* ---------------------------------------------------------- */
exports.onNewDetection = functions.database
  .ref("/detections/{id}")
  .onCreate(async (snap, ctx) => {

    const id  = ctx.params.id;
    const det = snap.val();
    console.log("[onNewDetection] id=" + id, det);

    // ── guards ──
    if (det.processed)                        return null;   // already done
    if (!det.attentionEvent)                  return null;   // no attention signal
    if (!det.faceScore || det.faceScore < MIN_FACE_SCORE)
      return markProcessed(snap, "low_face_score");

    // ── cooldown: compare to most-recent command ──
    const lastCmd = await admin.database().ref("/commands")
      .orderByChild("createdAt").limitToLast(1).once("value");

    if (lastCmd.val()) {
      const prev = Object.values(lastCmd.val())[0];
      if ((Math.floor(Date.now()/1000) - prev.createdAt) < COOLDOWN_SECONDS) {
        console.log("[onNewDetection] cooldown active, skipping");
        return markProcessed(snap, "cooldown");
      }
    }

    // ── read current actuator state ──
    const stateSnap = await admin.database().ref("/actuatorState").once("value");
    const state = stateSnap.val() || { fan: false, light: false };

    // ── pick the best question ──
    const chosen = pickQuestion(state);
    console.log("[onNewDetection] chosen question idx=" + chosen.idx,
                "actuator=" + chosen.actuator, "action=" + chosen.action);

    // ── write command ──
    const cmd = {
      questionIndex: chosen.idx,
      actuator:      chosen.actuator,
      action:        chosen.action,
      status:        "pending",
      createdAt:     Math.floor(Date.now() / 1000),
      triggeredBy:   id
    };
    const ref = await admin.database().ref("/commands").push(cmd);
    console.log("[onNewDetection] command created: " + ref.key);

    // ── mark detection done ──
    return snap.ref.update({ processed: true, linkedCommand: ref.key });
  });


/* ---------------------------------------------------------- */
/*  4.  QUESTION PICKER — context-aware                       */
/* ---------------------------------------------------------- */
/*
 *  Logic:
 *    • If fan is OFF  → ask "Turn on fan?"   (idx 0)
 *    • If fan is ON   → ask "Turn off fan?"  (idx 1)
 *    • Same for light (idx 2 / 3)
 *    • Occasionally ask help / pain / water / okay
 *      to keep it useful beyond just actuators.
 *
 *  We cycle through actuator questions first, then info
 *  questions, so the patient isn't bombarded with the same
 *  thing.  A simple round-robin counter lives in Firebase
 *  under /meta/lastQuestionIdx.
 */
async function pickQuestion(actuatorState) {
  // read the round-robin counter
  const metaSnap = await admin.database().ref("/meta/lastQuestionIdx").once("value");
  let lastIdx = metaSnap.val() !== null ? metaSnap.val() : -1;

  // build a candidate list in priority order
  const candidates = [];

  // actuator questions (state-aware)
  candidates.push(actuatorState.fan   ? QUESTIONS[1] : QUESTIONS[0]);   // fan on/off
  candidates.push(actuatorState.light ? QUESTIONS[3] : QUESTIONS[2]);   // light on/off
  candidates.push(QUESTIONS[4]);   // help
  candidates.push(QUESTIONS[5]);   // pain
  candidates.push(QUESTIONS[6]);   // water
  candidates.push(QUESTIONS[7]);   // okay

  // pick next in rotation
  let nextPos = 0;
  if (lastIdx >= 0) {
    // find where lastIdx is in candidates, then move one forward
    const pos = candidates.findIndex(q => q.idx === lastIdx);
    nextPos = (pos + 1) % candidates.length;
  }

  const chosen = candidates[nextPos];

  // persist the counter
  await admin.database().ref("/meta/lastQuestionIdx").set(chosen.idx);

  return chosen;
}


/* ---------------------------------------------------------- */
/*  5.  LISTEN for completed responses → update actuator state */
/* ---------------------------------------------------------- */
/*
 *  When the ESP8266 pushes a response with resp=1 (YES)
 *  and the question was a fan/light toggle, we update
 *  /actuatorState/ so the next question picker knows.
 */
exports.onNewResponse = functions.database
  .ref("/responses/{id}")
  .onCreate(async (snap) => {
    const resp = snap.val();
    console.log("[onNewResponse]", resp);

    if (resp.resp !== 1) return null;   // patient said NO or timeout

    // look up the original command to find the actuator + action
    const cmdSnap = await admin.database()
      .ref("/commands/" + resp.cid).once("value");
    const cmd = cmdSnap.val();
    if (!cmd) return null;

    const act = cmd.actuator;
    const on  = (cmd.action === "on");

    if (act === "fan" || act === "light") {
      const update = {};
      update[act] = on;
      await admin.database().ref("/actuatorState").update(update);
      console.log("[onNewResponse] actuatorState." + act + " = " + on);
    }
    // buzzer is momentary — no state to track

    return null;
  });


/* ---------------------------------------------------------- */
/*  6.  CLEANUP — delete old data every 24 h                  */
/* ---------------------------------------------------------- */
exports.cleanupOldData = functions.pubsub
  .schedule("every 24 hours")
  .onSchedule(async () => {
    const cutoff = Math.floor(Date.now()/1000) - 7*24*60*60;   // 7 days

    // commands
    const cmds = await admin.database().ref("/commands")
      .orderByChild("createdAt").endAt(cutoff).once("value");
    if (cmds.val()) {
      const del = {};
      cmds.forEach(c => { if (c.val().status === "completed") del[c.key] = null; });
      if (Object.keys(del).length) {
        await admin.database().ref("/commands").update(del);
        console.log("[cleanup] removed " + Object.keys(del).length + " old commands");
      }
    }

    // detections
    const dets = await admin.database().ref("/detections")
      .orderByChild("timestamp").endAt(cutoff).once("value");
    if (dets.val()) {
      const del = {};
      dets.forEach(d => { del[d.key] = null; });
      await admin.database().ref("/detections").update(del);
      console.log("[cleanup] removed " + Object.keys(del).length + " old detections");
    }

    return null;
  });


/* ---------------------------------------------------------- */
/*  7.  HTTP endpoint — quick status check                    */
/* ---------------------------------------------------------- */
/*
 *  GET https://<project>.cloudfunctions.net/getStatus
 *  Useful during testing to see what's live without opening
 *  the Firebase Console.
 */
exports.getStatus = functions.https.onRequest(async (req, res) => {
  try {
    const [cmds, hr, resps, state] = await Promise.all([
      admin.database().ref("/commands").orderByChild("createdAt").limitToLast(3).once("value"),
      admin.database().ref("/heartRate/latest").once("value"),
      admin.database().ref("/responses").limitToLast(3).once("value"),
      admin.database().ref("/actuatorState").once("value"),
    ]);

    res.status(200).json({
      latestCommands  : cmds.val(),
      heartRate       : hr.val(),
      latestResponses : resps.val(),
      actuatorState   : state.val(),
      timestamp       : new Date().toISOString()
    });
  } catch (e) {
    console.error(e);
    res.status(500).json({ error: "internal" });
  }
});


/* ---------------------------------------------------------- */
/*  HELPER                                                    */
/* ---------------------------------------------------------- */
async function markProcessed(snap, reason) {
  return snap.ref.update({ processed: true, skippedReason: reason });
}