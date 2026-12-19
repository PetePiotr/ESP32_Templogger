// Ersatz für Network.h (Arduino-ESP32-Core 3.x): nur die Ereignis-Schnittstelle.
#pragma once
#include "Arduino.h"
#include "IPAddress.h"

typedef enum {
  ARDUINO_EVENT_ETH_START,
  ARDUINO_EVENT_ETH_STOP,
  ARDUINO_EVENT_ETH_CONNECTED,
  ARDUINO_EVENT_ETH_DISCONNECTED,
  ARDUINO_EVENT_ETH_GOT_IP,
  ARDUINO_EVENT_ETH_LOST_IP,
  ARDUINO_EVENT_WIFI_STA_CONNECTED,
  ARDUINO_EVENT_WIFI_STA_DISCONNECTED,
  ARDUINO_EVENT_WIFI_STA_GOT_IP,
  ARDUINO_EVENT_WIFI_STA_LOST_IP,
  ARDUINO_EVENT_MAX
} arduino_event_id_t;

// Nur der von der Firmware gelesene Teil der Ereignisdaten.
typedef struct {
  struct { uint8_t reason; } wifi_sta_disconnected;
} arduino_event_info_t;

typedef std::function<void(arduino_event_id_t, arduino_event_info_t)> NetworkEventFuncCb;

// Trennungsgründe wie im ESP-IDF (esp_wifi_types.h)
typedef enum {
  WIFI_REASON_ASSOC_LEAVE                       = 8,
  WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT            = 15,
  WIFI_REASON_BEACON_TIMEOUT                    = 200,
  WIFI_REASON_NO_AP_FOUND                       = 201,
  WIFI_REASON_AUTH_FAIL                         = 202,
  WIFI_REASON_HANDSHAKE_TIMEOUT                 = 204,
  WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY = 210,
  WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD = 211,
  WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD     = 212,
} wifi_err_reason_t;

class NetworkManager {
public:
  int onEvent(NetworkEventFuncCb cb, arduino_event_id_t = ARDUINO_EVENT_MAX);
};
extern NetworkManager Network;
