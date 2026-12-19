// Ersatz für WiFi.h: Verhalten über sim::wifi() einstellbar.
#pragma once
#include "Network.h"

typedef enum { WL_CONNECT_FAILED = 4, WL_DISCONNECTED = 6 } wl_status_t;

class STAClass {
public:
  static const char *disconnectReasonName(wifi_err_reason_t reason);
};

class WiFiClass {
public:
  STAClass    STA;
  static bool setPins(int8_t clk, int8_t cmd, int8_t d0, int8_t d1, int8_t d2, int8_t d3, int8_t rst);
  void        persistent(bool) {}
  static bool setHostname(const char *name);
  wl_status_t begin(const char *ssid, const char *password);
  bool        disconnect();
  IPAddress   localIP();
  int8_t      RSSI();   // zählt die Abfragen (sim::wifi().rssiCalls)
};
extern WiFiClass WiFi;

// ESP-Hosted: Firmware-Stand des Cores (Host) und des ESP32-C6 (Slave)
void hostedGetHostVersion(uint32_t *major, uint32_t *minor, uint32_t *patch);
void hostedGetSlaveVersion(uint32_t *major, uint32_t *minor, uint32_t *patch);
