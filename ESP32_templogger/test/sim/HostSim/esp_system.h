// Ersatz für esp_system.h: Reset-Grund (Arduino.h) und Heap-Angaben für die Diagnose.
#pragma once
#include "Arduino.h"

inline uint32_t esp_get_free_heap_size() { return 300000; }
inline uint32_t esp_get_minimum_free_heap_size() { return 250000; }
