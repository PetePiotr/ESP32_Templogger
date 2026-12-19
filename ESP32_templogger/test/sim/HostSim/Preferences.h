// Ersatz für Preferences (NVS im Flash). Der Inhalt liegt in sim::nvs() und übersteht
// damit einen simulierten Neustart (neuer DaqLogger); sim::reset() löscht ihn.
#pragma once
#include "Arduino.h"

class Preferences {
public:
  bool     begin(const char *ns, bool readOnly = false);
  void     end() { ns_.clear(); }
  String   getString(const char *key, const String &def = String());
  size_t   putString(const char *key, const char *value);
  uint32_t getUInt(const char *key, uint32_t def = 0);
  size_t   putUInt(const char *key, uint32_t value);

private:
  std::string ns_;
  bool        readOnly_ = false;
};
