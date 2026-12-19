// Ersatz für esp_mac.h: Basis-MAC aus dem eFuse, in der Simulation über sim::device().mac.
#pragma once
#include "Arduino.h"

typedef int esp_err_t;
esp_err_t esp_efuse_mac_get_default(uint8_t *mac);
