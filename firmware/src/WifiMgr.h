#pragma once
#include <WiFi.h>
#include "Storage.h"
#include "config.h"

class WifiMgr {
 public:
  void begin() {
    WiFi.persistent(false);       // we keep credentials ourselves
    WiFi.setAutoReconnect(true);
    WiFi.setSleep(false);
    WiFi.mode(WIFI_STA);
  }

  // Blocking connect; used at boot and when applying a new network.
  bool connect(const String& ssid, const String& pass, uint32_t timeoutMs) {
    if (!ssid.length()) return false;
    WiFi.disconnect(false, false);
    delay(100);
    WiFi.begin(ssid.c_str(), pass.length() ? pass.c_str() : nullptr);
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < timeoutMs) delay(250);
    return WiFi.status() == WL_CONNECTED;
  }

  // Non-blocking retry while the link is down.
  void maintain(const Creds& c) {
    if (WiFi.status() == WL_CONNECTED || !c.ssid.length()) return;
    if (millis() - lastTry < RECONNECT_INTERVAL_MS) return;
    lastTry = millis();
    Serial.println("[wifi] reconnecting...");
    WiFi.disconnect(false, false);
    WiFi.begin(c.ssid.c_str(), c.pass.length() ? c.pass.c_str() : nullptr);
  }

 private:
  uint32_t lastTry = 0;
};
