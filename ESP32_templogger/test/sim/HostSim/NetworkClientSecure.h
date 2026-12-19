// Ersatz für NetworkClientSecure: merkt sich nur, wie TLS konfiguriert wurde.
#pragma once
#include "NetworkClient.h"

class NetworkClientSecure : public NetworkClient {
public:
  void setCACert(const char *pem) { caCert = pem; insecure = false; }
  void setInsecure() { insecure = true; }
  void useBuiltinCACertBundle() { caBundle = true; insecure = false; }
  const char *caCert   = nullptr;
  bool        caBundle = false;   // Zertifikat gegen das CA-Paket des Cores prüfen
  bool        insecure = false;
};
