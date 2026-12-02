#pragma once

#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <esp_mac.h>
#include <esp_random.h>

#include "companion_proto.h"

#if __has_include("companion_web_gz.h")
#include "companion_web_gz.h"
#else
static constexpr uint32_t COMPANION_WEB_GZ_LEN = 0;
static const uint8_t COMPANION_WEB_GZ[1] PROGMEM = {0};
#endif

class WifiPortal {
public:
  WifiPortal() = default;
  WifiPortal(const WifiPortal&) = delete;
  WifiPortal& operator=(const WifiPortal&) = delete;

  bool begin(CompanionProto* proto) {
    if (active()) return proto == proto_;
    if (!proto || WiFi.getMode() != WIFI_OFF) return false;
    uint8_t mac[6];
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) return false;
    std::snprintf(ssid_, sizeof(ssid_), "WordPet-%02X%02X",
                  static_cast<unsigned>(mac[4]), static_cast<unsigned>(mac[5]));

    const IPAddress ip(192, 168, 4, 1);
    const IPAddress mask(255, 255, 255, 0);
    if (!WiFi.mode(WIFI_AP)) {
      stopRadio();
      return false;
    }
    std::snprintf(apPassword_, sizeof(apPassword_), "%08lu",
                  static_cast<unsigned long>(esp_random() % 100000000u));
    if (!WiFi.softAPConfig(ip, ip, mask) ||
        !WiFi.softAP(ssid_, apPassword_) || !dns_.start(53, "*", ip)) {
      dns_.stop();
      stopRadio();
      return false;
    }
    proto_ = proto;
    if (!routesRegistered_) registerRoutes();
    server_.begin();
    return true;
  }

  void loop() {
    if (!active()) return;
    dns_.processNextRequest();
    server_.handleClient();
  }

  void stop() {
    if (!active()) return;
    server_.stop();
    dns_.stop();
    proto_ = nullptr;
    stopRadio();
  }

  const char* ssid() const { return ssid_; }
  const char* password() const { return apPassword_; }
  int clientCount() const { return active() ? WiFi.softAPgetStationNum() : 0; }
  bool active() const { return proto_ != nullptr; }

private:
  class ResponsePrint : public Print {
  public:
    explicit ResponsePrint(WebServer& server) : server_(server) {}

    size_t write(uint8_t byte) override { return write(&byte, 1); }

    size_t write(const uint8_t* data, size_t size) override {
      size_t remaining = size;
      while (remaining) {
        const size_t count = std::min(remaining, sizeof(buffer_) - used_);
        std::memcpy(buffer_ + used_, data, count);
        used_ += count;
        data += count;
        remaining -= count;
        if (used_ == sizeof(buffer_)) finish();
      }
      return size;
    }

    void finish() {
      if (!used_) return;
      server_.sendContent(buffer_, used_);
      used_ = 0;
    }

  private:
    WebServer& server_;
    char buffer_[512];
    size_t used_ = 0;
  };

  class ParamJson : public Print {
  public:
    size_t write(uint8_t byte) override {
      if (size == sizeof(data)) {
        overflow = true;
        return 0;
      }
      data[size++] = static_cast<char>(byte);
      return 1;
    }

    char data[CompanionProto::LINE_BYTES];
    size_t size = 0;
    bool overflow = false;
  };

  CompanionProto* proto_ = nullptr;
  WebServer server_{80};
  DNSServer dns_;
  char ssid_[sizeof("WordPet-XXXX")] = {};
  char apPassword_[9] = {};
  bool routesRegistered_ = false;

  void stopRadio() {
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);
    ssid_[0] = '\0';
    apPassword_[0] = '\0';
  }

  void registerRoutes() {
    server_.on("/", HTTP_GET, [this]() { servePage(); });
    server_.on("/generate_204", HTTP_GET, [this]() { servePage(); });
    server_.on("/hotspot-detect.html", HTTP_GET, [this]() { servePage(); });
    server_.onNotFound([this]() { servePage(); });
    server_.on("/api/info", HTTP_GET, [this]() {
      static constexpr char request[] = "{\"cmd\":\"INFO\"}";
      sendCommand(request, sizeof(request) - 1);
    });
    server_.on("/api/profile", HTTP_GET, [this]() {
      static constexpr char request[] = "{\"cmd\":\"PROFILE\"}";
      sendCommand(request, sizeof(request) - 1);
    });
    server_.on("/api/cmd", HTTP_POST, [this]() { handlePost(); });
    server_.on("/api/export.csv", HTTP_GET, [this]() { serveCsv(); });
    server_.on("/api/backup.wpb", HTTP_GET, [this]() { serveBackup(); });
    routesRegistered_ = true;
  }

  void servePage() {
    const char* type = "text/html; charset=utf-8";
    if (COMPANION_WEB_GZ_LEN) {
      server_.sendHeader("Content-Encoding", "gzip");
      server_.send_P(200, type, reinterpret_cast<PGM_P>(COMPANION_WEB_GZ), COMPANION_WEB_GZ_LEN);
      return;
    }
    server_.send_P(200, type, PSTR(
        "<!doctype html><html lang=\"en\"><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>WordPet Parent Mode</title><body><h1>WordPet Parent Mode</h1>"
        "<p>The handheld is connected. This firmware has no companion web page.</p>"
        "<ul><li><a href=\"/api/info\">Study status</a></li>"
        "<li><a href=\"/api/export.csv\">Download vocabulary CSV</a></li></ul></body></html>"));
  }

  void startResponse(const char* type) {
    server_.sendHeader("Cache-Control", "no-store");
    // WebServer chunks HTTP/1.1 responses and closes HTTP/1.0 responses at EOF.
    server_.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server_.send(200, type, "");
  }

  void sendCommand(const char* json, size_t length) {
    startResponse(CompanionProto::isCsvCommand(json, length) ? "text/csv" : "application/json");
    ResponsePrint out(server_);
    proto_->handleCommandJson(json, length, out);
    out.finish();
  }

  void handlePost() {
    if (server_.hasArg("plain")) {
      const String body = server_.arg("plain");
      sendCommand(body.c_str(), body.length());
      return;
    }

    using wp_companion_detail::writeString;
    ParamJson json;
    json.write('{');
    for (int i = 0; i < server_.args() && !json.overflow; ++i) {
      const String key = server_.argName(i);
      const String value = server_.arg(i);
      if (key.length() > CompanionProto::LINE_BYTES || value.length() > CompanionProto::LINE_BYTES ||
          std::strlen(key.c_str()) != key.length() || std::strlen(value.c_str()) != value.length()) {
        json.overflow = true;
        break;
      }
      if (i) json.write(',');
      writeString(json, key.c_str(), key.length());
      json.write(':');
      writeString(json, value.c_str(), value.length());
    }
    json.write('}');
    sendCommand(json.overflow ? nullptr : json.data, json.size);
  }

  void serveCsv() {
    server_.sendHeader("Content-Disposition", "attachment; filename=\"wordpet-vocab.csv\"");
    startResponse("text/csv");
    ResponsePrint out(server_);
    proto_->writeCsv(out, server_.hasArg("ipa") && server_.arg("ipa") == "1");
    out.finish();
  }

  void serveBackup() {
    server_.sendHeader("Content-Disposition", "attachment; filename=\"wordpet-backup.wpb\"");
    startResponse("application/octet-stream");
    ResponsePrint out(server_);
    proto_->writeBackupRaw(out);
    out.finish();
  }
};
