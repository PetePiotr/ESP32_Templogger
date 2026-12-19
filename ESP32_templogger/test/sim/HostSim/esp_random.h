// Ersatz für esp_random.h: reproduzierbare Pseudozufallszahlen (sim::reset() setzt sie zurück).
#pragma once
#include "Arduino.h"

uint32_t esp_random();
