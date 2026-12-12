#include <Arduino.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <time.h>

#include "Cloud.h"
#include "Groq.h"
#include "Portal.h"
#include "Storage.h"
#include "WifiMgr.h"
#include "config.h"

static Storage store;
static Creds creds;
static Groq groq;
static Cloud cloud;
static WifiMgr wifiMgr;
static Portal portal;

static KeyStatus keyStatus = KeyStatus::UNKNOWN;
static String keyDetail;            // human-readable reason from the AI API
static bool chatbotRunning = false;
static UpdateInfo lastUpdate;       // result of the most recent remote update, reported to the dashboard
static String syncError;

static bool wasUp = false, ntpStarted = false, needKeyCheck = true;
static uint32_t lastSync = 0, lastKeyCheck = 0, wifiUpSince = 0, wifiDownSince = 0;
static String serialBuf;

static bool timeOk() { return time(nullptr) > 1700000000; }  // TLS needs a valid clock
static bool wifiUp() { return WiFi.status() == WL_CONNECTED; }

static String keyHint() {
  return creds.apiKey.length() >= 4 ? creds.apiKey.substring(creds.apiKey.length() - 4) : String("");
}

static String keyStatusName() {
  if (!creds.apiKey.length()) return "none";
  return keyStatusStr(keyStatus);
}

// Why the chatbot is (not) running, shown on the dashboard.
static String reason() {
  if (!wifiUp()) return "Wi-Fi disconnected";
  if (!timeOk()) return "Waiting for network time";
  if (!creds.apiKey.length()) return "No API key set";
  switch (keyStatus) {
    case KeyStatus::OK: return "";
    case KeyStatus::INVALID: return "API key rejected: " + keyDetail;
    case KeyStatus::LIMIT: return "API limit reached: " + keyDetail;
    case KeyStatus::NETWORK: return "Cannot reach the AI API: " + keyDetail;
    default: return "Checking API key";
  }
}

static void checkKey() {
  lastKeyCheck = millis();
  needKeyCheck = false;
  if (!creds.apiKey.length()) { keyStatus = KeyStatus::UNKNOWN; keyDetail = ""; return; }
  keyStatus = groq.verify(keyDetail);
  Serial.printf("[key] status=%s %s\n", keyStatusStr(keyStatus), keyDetail.c_str());
}

static String apName() {
  uint64_t mac = ESP.getEfuseMac();
  char buf[24];
  snprintf(buf, sizeof(buf), "MEEK-Setup-%04X", (uint16_t)(mac >> 32));
  return String(buf);
}

// ---- apply a config pushed from the web UI (with rollback so a typo can't strand the device) ----
static void applyConfig(const CloudConfig& c) {
  Creds next = creds;
  if (c.hasSsid) next.ssid = c.ssid;
  if (c.hasPass) next.pass = c.pass;
  if (c.hasKey) next.apiKey = c.key;
  bool wifiChanged = next.ssid != creds.ssid || next.pass != creds.pass;
  bool keyChanged = next.apiKey != creds.apiKey;
  lastUpdate.version = c.version;
  Serial.printf("[update] v%u wifiChanged=%d keyChanged=%d\n", (unsigned)c.version, wifiChanged, keyChanged);

  if (wifiChanged && !wifiMgr.connect(next.ssid, next.pass, WIFI_TIMEOUT_MS)) {
    wifiMgr.connect(creds.ssid, creds.pass, WIFI_TIMEOUT_MS);  // roll back
    lastUpdate.state = "failed";
    lastUpdate.message = "Could not join '" + next.ssid + "'. Check the name and password. Rolled back to the previous Wi-Fi.";
    creds.cfgVersion = c.version;  // handled; don't retry the same bad config forever
    store.save(creds);
    Serial.println("[update] failed, rolled back");
    return;
  }

  next.cfgVersion = c.version;
  creds = next;
  store.save(creds);
  lastUpdate.state = "applied";
  lastUpdate.message = "Configuration applied.";
  if (keyChanged) {
    groq.setKey(creds.apiKey);
    keyStatus = KeyStatus::UNKNOWN;
    if (wifiUp() && timeOk()) checkKey(); else needKeyCheck = true;
    if (keyStatus != KeyStatus::OK && creds.apiKey.length() && wifiUp()) {
      lastUpdate.state = "warning";
      lastUpdate.message = "Saved, but the API key check failed: " + keyDetail;
    }
  }
}

static void handleChat(const Msg& m) {
  if (!chatbotRunning) { cloud.reply(m.id, "", "Chatbot is not running: " + reason()); return; }
  String reply, err;
  KeyStatus s = groq.chat(m.text, reply, err);
  if (s == KeyStatus::OK) { cloud.reply(m.id, reply, ""); return; }
  if (s != KeyStatus::NETWORK) { keyStatus = s; keyDetail = err; lastKeyCheck = millis(); }
  cloud.reply(m.id, "", err);
}

static void doSync() {
  lastSync = millis();
  JsonDocument d;
  d["fw"] = FIRMWARE_VERSION;
  d["applied_version"] = creds.cfgVersion;
  JsonObject w = d["wifi"].to<JsonObject>();
  w["connected"] = wifiUp();
  w["ssid"] = WiFi.SSID();
  w["rssi"] = WiFi.RSSI();
  w["ip"] = WiFi.localIP().toString();
  d["key_status"] = keyStatusName();
  d["key_hint"] = keyHint();
  d["chatbot_running"] = chatbotRunning;
  d["error"] = reason().substring(0, 300);
  JsonObject u = d["update"].to<JsonObject>();
  u["version"] = lastUpdate.version;
  u["state"] = lastUpdate.state;
  u["message"] = lastUpdate.message.substring(0, 400);

  SyncResult res = cloud.sync(d);
  if (!res.ok) {
    if (res.error != syncError) Serial.printf("[cloud] sync failed: %s\n", res.error.c_str());
    syncError = res.error;
    return;
  }
  syncError = "";
  if (res.cfg.present) applyConfig(res.cfg);
  for (auto& m : res.msgs) handleChat(m);
}

// Setup hotspot form: test the network first, only keep it if it works.
static bool onPortalSave(const String& ssid, const String& pass, const String& key, String& msg) {
  Creds next = creds;
  next.ssid = ssid;
  next.pass = pass;
  if (key.length()) next.apiKey = key;
  if (!wifiMgr.connect(next.ssid, next.pass, WIFI_TIMEOUT_MS)) {
    wifiMgr.connect(creds.ssid, creds.pass, 8000);
    msg = "Could not connect to '" + ssid + "'. Check the name and password and try again.";
    return false;
  }
  bool keyChanged = next.apiKey != creds.apiKey;
  creds = next;
  store.save(creds);
  if (keyChanged) { groq.setKey(creds.apiKey); keyStatus = KeyStatus::UNKNOWN; needKeyCheck = true; }
  msg = "Connected! The device is online. You can now manage it from the web UI.";
  return true;
}

static void serialLine(const String& line) {
  if (line == "/portal") { portal.start(apName()); return; }
  if (line == "/wipe") { store.wipe(); Serial.println("Credentials erased. Restarting."); delay(300); ESP.restart(); }
  if (!chatbotRunning) { Serial.println("Chatbot not running: " + reason()); return; }
  String reply, err;
  KeyStatus s = groq.chat(line, reply, err);
  if (s == KeyStatus::OK) Serial.println("MEEK> " + reply);
  else {
    Serial.println("Error: " + err);
    if (s != KeyStatus::NETWORK) { keyStatus = s; keyDetail = err; lastKeyCheck = millis(); }
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.printf("\nMEEK firmware %s\n", FIRMWARE_VERSION);
  creds = store.load();
  groq.setKey(creds.apiKey);
  wifiMgr.begin();
  portal.begin(onPortalSave);
  wifiDownSince = millis();
  if (creds.ssid.length()) {
    Serial.printf("[wifi] connecting to '%s'...\n", creds.ssid.c_str());
    if (wifiMgr.connect(creds.ssid, creds.pass, WIFI_TIMEOUT_MS)) Serial.println("[wifi] connected");
    else Serial.println("[wifi] failed, will keep retrying");
  }
}

void loop() {
  uint32_t now = millis();
  bool up = wifiUp();

  // --- Wi-Fi state tracking + automatic reconnection ---
  if (up && !wasUp) {
    Serial.printf("[wifi] up: %s  %s\n", WiFi.SSID().c_str(), WiFi.localIP().toString().c_str());
    wifiUpSince = now;
    needKeyCheck = true;
    if (!ntpStarted) { configTime(0, 0, "pool.ntp.org", "time.google.com", "time.cloudflare.com"); ntpStarted = true; }
  }
  if (!up && wasUp) { Serial.println("[wifi] lost"); wifiDownSince = now; }
  wasUp = up;
  wifiMgr.maintain(creds);

  // --- setup hotspot: opens when unconfigured or offline for a while, closes once online ---
  if (!portal.active() && !up && (!creds.ssid.length() || now - wifiDownSince > PORTAL_FALLBACK_MS)) portal.start(apName());
  if (portal.active()) {
    portal.loop();
    if (up && creds.ssid.length() && now - wifiUpSince > 60000) portal.stop();
  }

  // --- API key verification and chatbot gating ---
  if (up && timeOk() && creds.apiKey.length()) {
    bool due = needKeyCheck ||
               (keyStatus != KeyStatus::OK && now - lastKeyCheck > KEY_RETRY_MS) ||
               (keyStatus == KeyStatus::OK && now - lastKeyCheck > KEY_RECHECK_MS);
    if (due) checkKey();
  }
  bool running = up && timeOk() && creds.apiKey.length() && keyStatus == KeyStatus::OK;
  if (running != chatbotRunning) {
    chatbotRunning = running;
    Serial.println(running ? String("[bot] chatbot started. Type a message here or use the web UI.")
                           : String("[bot] chatbot stopped: ") + reason());
  }

  // --- talk to the server ---
  if (up && timeOk() && now - lastSync >= SYNC_INTERVAL_MS) doSync();

  // --- Serial chat ---
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      serialBuf.trim();
      if (serialBuf.length()) serialLine(serialBuf);
      serialBuf = "";
    } else if (serialBuf.length() < 500) serialBuf += c;
  }
  delay(10);
}
