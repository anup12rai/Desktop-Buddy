#pragma once
#include <Arduino.h>
#include <Preferences.h>

// Credentials live in NVS flash. For protection against someone physically reading the chip,
// enable ESP32 flash encryption + NVS encryption (see README).
struct Creds {
  String ssid, pass, apiKey;
  uint32_t cfgVersion = 0;  // last server config version handled (applied or failed)
};

class Storage {
 public:
  Creds load() {
    Preferences p; Creds c;
    p.begin("meek", true);
    c.ssid = p.getString("ssid", "");
    c.pass = p.getString("pass", "");
    c.apiKey = p.getString("key", "");
    c.cfgVersion = p.getUInt("ver", 0);
    p.end();
    return c;
  }
  void save(const Creds& c) {
    Preferences p;
    p.begin("meek", false);
    p.putString("ssid", c.ssid);
    p.putString("pass", c.pass);
    p.putString("key", c.apiKey);
    p.putUInt("ver", c.cfgVersion);
    p.end();
  }
  void wipe() { Preferences p; p.begin("meek", false); p.clear(); p.end(); }
};
