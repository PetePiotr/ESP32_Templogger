// Ersatz für HTTPClient: Jede Anfrage (GET/POST) wird in sim::httpRequests()
// protokolliert; die Antwort (Statuscode, Body, Verbindungs- und Antwortzeit)
// liefert der Test über sim::httpHandler().
#pragma once
#include "NetworkClient.h"
#include "NetworkClientSecure.h"

#define HTTPC_ERROR_CONNECTION_REFUSED (-1)
#define HTTPC_ERROR_READ_TIMEOUT       (-11)

class HTTPClient {
public:
  bool begin(NetworkClient &client, const char *url);
  bool begin(NetworkClientSecure &client, const char *url);
  void setTimeout(uint32_t ms) { timeoutMs_ = ms; }
  void setConnectTimeout(int32_t ms) { connectTimeoutMs_ = ms; }
  void setReuse(bool reuse) { reuse_ = reuse; }
  void setUserAgent(const String &ua) { userAgent_ = ua.str(); }
  void addHeader(const String &name, const String &value);
  int  GET() { return send("GET", ""); }
  int  POST(const String &payload) { return send("POST", payload.str()); }
  int  POST(uint8_t *payload, size_t size) {
    return send("POST", std::string(reinterpret_cast<const char *>(payload), size));
  }
  String getString() { return String(respBody_); }
  void end() {}
  static String errorToString(int code);

private:
  int send(const char *method, const std::string &body);

  std::string url_;
  bool        tls_ = false;
  bool        insecure_ = false;
  bool        caBundle_ = false;
  bool        reuse_ = true;
  std::string userAgent_ = "ESP32HTTPClient";
  std::map<std::string, std::string> headers_;
  uint32_t    timeoutMs_ = 5000;
  int32_t     connectTimeoutMs_ = 5000;
  std::string respBody_;
};
