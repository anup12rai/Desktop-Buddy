#pragma once
// ---- Edit these once, then flash. Wi-Fi and the API key are NOT here: set them in the web UI. ----
#define SERVER_URL    "https://your-app.onrender.com"   // must be https://, no trailing slash
#define DEVICE_TOKEN  "paste-DEVICE_TOKEN-from-the-server"

// ---- Optional tuning ----
#define GROQ_MODEL            "llama-3.3-70b-versatile"  // any chat model your key can use
#define SYSTEM_PROMPT         "You are MEEK, a friendly assistant on an ESP32-S3. Keep answers short."
#define FIRMWARE_VERSION      "1.0.0"
#define SYNC_INTERVAL_MS      3000UL
#define WIFI_TIMEOUT_MS       20000UL
#define RECONNECT_INTERVAL_MS 15000UL
#define PORTAL_FALLBACK_MS    60000UL    // offline this long => open the setup hotspot too
#define KEY_RETRY_MS          60000UL    // re-test a failed key this often
#define KEY_RECHECK_MS        600000UL   // re-test a working key this often
#define AP_PASSWORD           "meek-setup"  // hotspot password, at least 8 characters
