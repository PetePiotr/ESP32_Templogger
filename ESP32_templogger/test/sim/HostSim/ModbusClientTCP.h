// Ersatz für eModbus ModbusClientTCP: Anfragen gehen an das simulierte Gateway (sim::gateway()).
#pragma once
#include "ModbusClient.h"

class ModbusClientTCP : public ModbusClient {
public:
  explicit ModbusClientTCP(Client &, uint16_t = 100) {}
  void setTimeout(uint32_t timeout = 2000, uint32_t = 200) { timeoutMs_ = timeout; }
  void begin(int = -1);
  uint8_t closeConnectionOnTimeouts(uint8_t = 3) { return 0; }
  bool setTarget(IPAddress host, uint16_t port, uint32_t = 0, uint32_t = 0);
  ModbusMessage syncRequest(uint32_t token, uint8_t serverID, FunctionCode fc,
                            uint16_t addr, uint16_t count) override;

private:
  uint32_t timeoutMs_ = 2000;
};
