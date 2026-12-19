// Ersatz für esp_timer.h: Mikrosekunden seit dem (simulierten) Start.
#pragma once
#include "Arduino.h"

int64_t esp_timer_get_time();
