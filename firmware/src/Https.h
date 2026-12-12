#pragma once
#include <Arduino.h>
#include <esp_http_client.h>
#include <esp_crt_bundle.h>
#include <utility>
#include <vector>

struct HttpResult {
  int status = -1;
  String body;
  String error;
};

static esp_err_t _httpEvent(esp_http_client_event_t* e) {
  if (e->event_id == HTTP_EVENT_ON_DATA && e->user_data) {
    String* s = (String*)e->user_data;
    if (s->length() + e->data_len < 24 * 1024) s->concat((const char*)e->data, e->data_len);
  }
  return ESP_OK;
}

// HTTPS only, certificate verified against the built-in Mozilla root bundle (needs correct clock).
inline HttpResult httpsRequest(const String& url, esp_http_client_method_t method, const String& body,
                               const std::vector<std::pair<String, String>>& headers, int timeoutMs = 15000) {
  HttpResult r;
  if (!url.startsWith("https://")) { r.error = "URL must start with https://"; return r; }
  esp_http_client_config_t cfg = {};
  cfg.url = url.c_str();
  cfg.method = method;
  cfg.timeout_ms = timeoutMs;
  cfg.event_handler = _httpEvent;
  cfg.user_data = &r.body;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  if (!c) { r.error = "http init failed"; return r; }
  for (auto& h : headers) esp_http_client_set_header(c, h.first.c_str(), h.second.c_str());
  if (body.length()) esp_http_client_set_post_field(c, body.c_str(), body.length());
  esp_err_t err = esp_http_client_perform(c);
  if (err == ESP_OK) r.status = esp_http_client_get_status_code(c);
  else r.error = esp_err_to_name(err);
  esp_http_client_cleanup(c);
  return r;
}
