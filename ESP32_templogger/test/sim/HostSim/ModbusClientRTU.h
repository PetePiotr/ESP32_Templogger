// Ersatz für eModbus ModbusClientRTU: Anfragen gehen über Serial1 an den simulierten
// RS485-Bus (sim::rs485()). Antwort nur, wenn Baudrate und Format zum Zähler passen.
#pragma once
#include "ModbusClient.h"

class ModbusClientRTU : public ModbusClient {
public:
  explicit ModbusClientRTU(int8_t rtsPin = -1, uint16_t queueLimit = 100) : rtsPin_(rtsPin) { (void)queueLimit; }
  void setTimeout(uint32_t timeout) { timeoutMs_ = timeout; }
  void begin(HardwareSerial &serial, int coreID = -1, uint32_t interval = 0);
  ModbusMessage syncRequest(uint32_t token, uint8_t serverID, FunctionCode fc,
                            uint16_t addr, uint16_t count) override;

private:
  int8_t          rtsPin_;
  uint32_t        timeoutMs_ = 2000;
  HardwareSerial *serial_ = nullptr;
};

struct RTUutils {
  static void prepareHardwareSerial(HardwareSerial &, uint16_t = 260, uint16_t = 260) {}
};
