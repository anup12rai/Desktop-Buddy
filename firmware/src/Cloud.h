#pragma once
#include <ArduinoJson.h>
#include <vector>
#include "Https.h"
#include "config.h"

struct Msg { String id, text; };
struct UpdateInfo { uint32_t version = 0; String state = "none"; String message; };
struct CloudConfig {
  bool present = false, hasSsid = false, hasPass = false, hasKey = false;
  uint32_t version = 0;
  String ssid, pass, key;
};
struct SyncResult {
  bool ok = false;
  String error;
  CloudConfig cfg;
  std::vector<Msg> msgs;
};

// Talks to the backend. The device always connects OUT, so no port forwarding is needed.
class Cloud {
 public:
  SyncResult sync(const JsonDocument& report) {
    SyncResult out;
    String body;
    serializeJson(report, body);
    HttpResult r = httpsRequest(String(SERVER_URL) + "/api/device/sync", HTTP_METHOD_POST, body, headers());
    if (r.status != 200) { out.error = r.status < 0 ? r.error : "HTTP " + String(r.status); return out; }
    JsonDocument doc;
    if (deserializeJson(doc, r.body)) { out.error = "bad JSON from server"; return out; }
    JsonObject c = doc["config"].as<JsonObject>();
    if (!c.isNull()) {
      out.cfg.present = true;
      out.cfg.version = c["version"].as<uint32_t>();
      if (c["ssid"].is<const char*>()) { out.cfg.hasSsid = true; out.cfg.ssid = c["ssid"].as<String>(); }
      if (c["password"].is<const char*>()) { out.cfg.hasPass = true; out.cfg.pass = c["password"].as<String>(); }
      if (c["api_key"].is<const char*>()) { out.cfg.hasKey = true; out.cfg.key = c["api_key"].as<String>(); }
    }
    for (JsonObject m : doc["messages"].as<JsonArray>()) {
      out.msgs.push_back({m["id"].as<String>(), m["text"].as<String>()});
    }
    out.ok = true;
    return out;
  }

  bool reply(const String& id, const String& text, const String& error) {
    JsonDocument d;
    d["id"] = id;
    d["text"] = text;
    d["error"] = error.substring(0, 400);
    String body;
    serializeJson(d, body);
    HttpResult r = httpsRequest(String(SERVER_URL) + "/api/device/reply", HTTP_METHOD_POST, body, headers());
    return r.status == 200;
  }

 private:
  static std::vector<std::pair<String, String>> headers() {
    return {{"X-Device-Token", DEVICE_TOKEN}, {"Content-Type", "application/json"}};
  }
};
