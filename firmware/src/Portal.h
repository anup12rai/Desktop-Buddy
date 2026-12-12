#pragma once
#include <DNSServer.h>
#include <WebServer.h>
#include <WiFi.h>
#include <functional>
#include "config.h"

// First-time / fallback setup: a WPA2 hotspot with a tiny captive-portal form.
class Portal {
 public:
  using SaveFn = std::function<bool(const String& ssid, const String& pass, const String& key, String& msg)>;

  void begin(SaveFn fn) {
    onSave = fn;
    server.on("/", HTTP_GET, [this] { page("", true); });
    server.on("/save", HTTP_POST, [this] { handleSave(); });
    server.onNotFound([this] {
      server.sendHeader("Location", "http://192.168.4.1/", true);
      server.send(302, "text/plain", "");
    });
  }

  void start(const String& apName) {
    if (_active) return;
    WiFi.mode(WIFI_AP_STA);
    WiFi.softAP(apName.c_str(), AP_PASSWORD);
    dns.start(53, "*", WiFi.softAPIP());
    server.begin();
    _active = true;
    Serial.printf("[portal] hotspot '%s' (password %s) -> http://192.168.4.1\n", apName.c_str(), AP_PASSWORD);
  }

  void stop() {
    if (!_active) return;
    server.stop();
    dns.stop();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_STA);
    _active = false;
    Serial.println("[portal] stopped");
  }

  void loop() {
    if (!_active) return;
    dns.processNextRequest();
    server.handleClient();
  }

  bool active() const { return _active; }

 private:
  WebServer server{80};
  DNSServer dns;
  SaveFn onSave;
  bool _active = false;

  static String esc(const String& s) {
    String o;
    for (size_t i = 0; i < s.length(); i++) {
      char c = s[i];
      if (c == '&') o += "&amp;"; else if (c == '<') o += "&lt;"; else if (c == '>') o += "&gt;";
      else if (c == '"') o += "&quot;"; else o += c;
    }
    return o;
  }

  void page(const String& msg, bool ok) {
    String networks;
    int n = WiFi.scanNetworks();
    for (int i = 0; i < n && i < 20; i++) networks += "<option value=\"" + esc(WiFi.SSID(i)) + "\">";
    WiFi.scanDelete();
    String h = F("<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
                 "<title>MEEK setup</title><style>body{font:16px system-ui;margin:0;padding:1rem;max-width:420px;margin:auto}"
                 "input,button{width:100%;padding:.7rem;margin:.3rem 0 .8rem;font:inherit;box-sizing:border-box}"
                 "button{background:#0b5cad;color:#fff;border:0;border-radius:6px}.m{padding:.6rem;border-radius:6px}"
                 ".ok{background:#dff5ea}.er{background:#fde4e1}</style></head><body><h2>MEEK setup</h2>");
    if (msg.length()) h += "<p class='m " + String(ok ? "ok" : "er") + "'>" + esc(msg) + "</p>";
    h += "<form method=post action=/save><label>Wi-Fi name</label><input name=ssid list=nets maxlength=32 required>"
         "<datalist id=nets>" + networks + "</datalist>"
         "<label>Wi-Fi password</label><input name=password type=password maxlength=63>"
         "<label>AI API key (optional here, can be set later from the web UI)</label>"
         "<input name=apikey type=password maxlength=300 autocomplete=off>"
         "<button>Save and connect</button></form></body></html>";
    server.send(200, "text/html", h);
  }

  void handleSave() {
    String ssid = server.arg("ssid"), pass = server.arg("password"), key = server.arg("apikey");
    key.trim();
    if (!ssid.length()) { page("Enter the Wi-Fi name.", false); return; }
    String msg;
    bool ok = onSave ? onSave(ssid, pass, key, msg) : false;
    page(msg, ok);
  }
};
