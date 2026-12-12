#pragma once
#include <ArduinoJson.h>
#include <utility>
#include <vector>
#include "Https.h"
#include "config.h"

enum class KeyStatus { UNKNOWN, OK, INVALID, LIMIT, NETWORK };

inline const char* keyStatusStr(KeyStatus s) {
  switch (s) {
    case KeyStatus::OK: return "ok";
    case KeyStatus::INVALID: return "invalid";
    case KeyStatus::LIMIT: return "limit";
    case KeyStatus::NETWORK: return "network";
    default: return "unknown";
  }
}

// OpenAI-compatible chat client (Groq). Change the two URLs to use another provider.
class Groq {
 public:
  void setKey(const String& k) { key = k; history.clear(); }

  KeyStatus verify(String& err) {
    if (!key.length()) { err = "No API key set"; return KeyStatus::INVALID; }
    HttpResult r = httpsRequest("https://api.groq.com/openai/v1/models", HTTP_METHOD_GET, "",
                                {{"Authorization", "Bearer " + key}}, 10000);
    return classify(r, err);
  }

  KeyStatus chat(const String& user, String& reply, String& err) {
    JsonDocument doc;
    doc["model"] = GROQ_MODEL;
    doc["max_tokens"] = 400;
    JsonArray msgs = doc["messages"].to<JsonArray>();
    addMsg(msgs, "system", SYSTEM_PROMPT);
    for (auto& h : history) addMsg(msgs, h.first, h.second);
    addMsg(msgs, "user", user);
    String body;
    serializeJson(doc, body);
    HttpResult r = httpsRequest("https://api.groq.com/openai/v1/chat/completions", HTTP_METHOD_POST, body,
                                {{"Authorization", "Bearer " + key}, {"Content-Type", "application/json"}}, 30000);
    KeyStatus s = classify(r, err);
    if (s != KeyStatus::OK) return s;
    JsonDocument out;
    if (deserializeJson(out, r.body)) { err = "Unreadable AI response"; return KeyStatus::NETWORK; }
    reply = out["choices"][0]["message"]["content"] | "";
    if (!reply.length()) { err = "Empty AI response"; return KeyStatus::NETWORK; }
    history.push_back({"user", user});
    history.push_back({"assistant", reply});
    while (history.size() > 12) history.erase(history.begin());
    return KeyStatus::OK;
  }

 private:
  String key;
  std::vector<std::pair<String, String>> history;

  static void addMsg(JsonArray& a, const String& role, const String& content) {
    JsonObject o = a.add<JsonObject>();
    o["role"] = role;
    o["content"] = content;
  }

  static KeyStatus classify(const HttpResult& r, String& err) {
    if (r.status == 200) { err = ""; return KeyStatus::OK; }
    if (r.status < 0) { err = "Cannot reach the AI API (" + r.error + ")"; return KeyStatus::NETWORK; }
    JsonDocument d;
    String detail = "HTTP " + String(r.status);
    if (!deserializeJson(d, r.body)) {
      const char* m = d["error"]["message"] | (const char*)nullptr;
      if (m) detail = String(m);
    }
    err = detail;
    if (r.status == 401 || r.status == 403) return KeyStatus::INVALID;
    if (r.status == 429) return KeyStatus::LIMIT;
    return KeyStatus::NETWORK;
  }
};
