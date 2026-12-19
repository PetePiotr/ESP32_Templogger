// =============================================================================
//  Tests für ModbusMeters (echte Klasse gegen ein simuliertes Modbus-TCP-Gateway
//  bzw. einen simulierten RS485-Bus für Modbus RTU)
// -----------------------------------------------------------------------------
//  Die Registerinhalte werden wie beim echten Zähler als 16-bit-Wörter abgelegt
//  (sim::ModbusMeterSim). Geprüft wird der Wert als Rohtext, denn genau dieser
//  Text steht im Upload an den Energielogger.
// =============================================================================
#include <unity.h>
#include "sim.h"
#include "modbus_meters.h"

static const IPAddress GW(192, 168, 1, 50);

// Ein Zyklus: read() in eine Senke; "json" enthält je Wert "schlüssel":zahl, also
// genau den Rohtext, der später im Upload an den Energielogger steht.
struct Cycle : public ReadingSink {
  explicit Cycle(const ModbusMeters &m) : src(m) {}
  void add(uint16_t sensor, double value, uint8_t digits) override {
    char num[24];
    formatReadingValue(value, digits, num, sizeof(num));
    json += std::string("\"") + src.sensorInfo(sensor).key + "\":" + num + ",";
  }
  const ModbusMeters &src;
  uint16_t    n = 0;
  std::string json;
};
static Cycle runCycle(ModbusMeters &m) {
  Cycle c(m);
  c.n = m.read(c);
  return c;
}
static bool has(const Cycle &c, const std::string &fragment) {
  return c.json.find(fragment) != std::string::npos;
}
#define ASSERT_JSON_HAS(c, frag) TEST_ASSERT_TRUE_MESSAGE(has(c, frag), (std::string("erwartet: ") + frag + "\nWerte: " + (c).json).c_str())

// Modbus TCP über das Gateway
static ModbusMeters::Config cfgFor(const MeterRegister *regs, size_t n) {
  return {ModbusTransport::TCP_GATEWAY, -1, -1, -1, 0, SERIAL_8N1, GW, 502, 1000, regs, n, "Eastron", "SDM630"};
}
// Modbus RTU über den RS485-Wandler an GPIO 22/23 (wie config.h)
static ModbusMeters::Config rtuFor(const MeterRegister *regs, size_t n, uint32_t baud = 9600,
                                   int8_t tx = 22, int8_t rx = 23, int8_t de = -1) {
  return {ModbusTransport::RTU, tx, rx, de, baud, SERIAL_8N1, IPAddress(), 0, 1000, regs, n, "Eastron", "SDM230"};
}

void setUp() { sim::reset(); }
void tearDown() {}

// -----------------------------------------------------------------------------
// Fall 1: Eastron SDM630 wie in config.h (Input-Register, float32, Big Endian).
static const MeterRegister SDM630[] = {
  {1, "P_ges", "other",    "W",   4, 0x0034, RegType::FLOAT32, WordOrder::HIGH_FIRST, 1.0},
  {1, "E_import", "other", "kWh", 4, 0x0048, RegType::FLOAT32, WordOrder::HIGH_FIRST, 1.0},
  {1, "U_L1", "other",     "V",   4, 0x0000, RegType::FLOAT32, WordOrder::HIGH_FIRST, 1.0},
};

void test_sdm630_float32_big_endian() {
  auto &m = sim::gateway().meters[1];
  m.setFloat(4, 0x0034, 1834.5f);
  m.setFloat(4, 0x0048, 12345.678f);
  m.setFloat(4, 0x0000, 230.1f);
  ModbusMeters mm(cfgFor(SDM630, 3));
  mm.begin();
  TEST_ASSERT_TRUE(sim::gateway().begun);
  TEST_ASSERT_TRUE(sim::gateway().target == GW);
  TEST_ASSERT_EQUAL_UINT16(502, sim::gateway().port);

  Cycle c = runCycle(mm);
  TEST_ASSERT_EQUAL_UINT16(3, c.n);
  ASSERT_JSON_HAS(c, "\"modbus_1.P_ges\":1834.5,");
  ASSERT_JSON_HAS(c, ":12345.68");     // float32: 7 gültige Stellen
  ASSERT_JSON_HAS(c, ":230.1,");
  TEST_ASSERT_EQUAL_UINT32(0, mm.errorCount());
  // Funktionscode und Registeranzahl je Anfrage
  TEST_ASSERT_EQUAL_UINT8(4, sim::gateway().requests[0].fc);
  TEST_ASSERT_EQUAL_UINT16(2, sim::gateway().requests[0].count);
  TEST_MESSAGE(("Beispiel: " + c.json).c_str());
}

// Fall 2: Zähler mit vertauschter Wortreihenfolge ("word swapped").
void test_float32_wortreihenfolge_low_first() {
  static const MeterRegister R[] = {
    {2, "P_ges", "other", "W", 3, 100, RegType::FLOAT32, WordOrder::LOW_FIRST, 1.0}};
  sim::gateway().meters[2].setFloat(3, 100, -4321.25f, sim::Order::LOW_FIRST);
  ModbusMeters mm(cfgFor(R, 1));
  mm.begin();
  Cycle c = runCycle(mm);
  ASSERT_JSON_HAS(c, ":-4321.25");
  TEST_ASSERT_EQUAL_UINT8(3, sim::gateway().requests[0].fc);
}

// Fall 3: Ganzzahlregister ohne Skalierung – Zählerstände müssen exakt bleiben.
void test_ganzzahlregister_exakt() {
  static const MeterRegister R[] = {
    {3, "E_Wh", "other",   "Wh", 3, 0, RegType::UINT32, WordOrder::HIGH_FIRST, 1.0},
    {3, "E_max", "other",  "Wh", 3, 2, RegType::UINT32, WordOrder::LOW_FIRST,  1.0},
    {3, "P_rueck", "other","W",  3, 4, RegType::INT16,  WordOrder::HIGH_FIRST, 1.0},
    {3, "Q", "other",      "var",3, 5, RegType::INT32,  WordOrder::HIGH_FIRST, 1.0},
    {3, "Status", "other", "-",  3, 7, RegType::UINT16, WordOrder::HIGH_FIRST, 1.0}};
  auto &m = sim::gateway().meters[3];
  m.setU32(3, 0, 123456789u);
  m.setU32(3, 2, 4294967295u, sim::Order::LOW_FIRST);
  m.setU16(3, 4, static_cast<uint16_t>(-500));
  m.setU32(3, 5, static_cast<uint32_t>(-123456));
  m.setU16(3, 7, 65535);
  ModbusMeters mm(cfgFor(R, 5));
  mm.begin();
  Cycle c = runCycle(mm);
  TEST_ASSERT_EQUAL_UINT16(5, c.n);
  ASSERT_JSON_HAS(c, ":123456789,");
  ASSERT_JSON_HAS(c, ":4294967295,");
  ASSERT_JSON_HAS(c, ":-500,");
  ASSERT_JSON_HAS(c, ":-123456,");
  ASSERT_JSON_HAS(c, ":65535,");
}

// Fall 4: Typische Skalierungen aus Registertabellen (0,001 kWh/Bit, 0,01 Hz/Bit).
// Erwartung: 123456789 x 0,001 = 123456.789 kWh, 4999 x 0,01 = 49.99 Hz.
void test_skalierte_ganzzahlregister() {
  static const MeterRegister R[] = {
    {4, "E_import", "other", "kWh", 3, 0, RegType::UINT32, WordOrder::HIGH_FIRST, 0.001},
    {4, "f", "other",        "Hz",  3, 2, RegType::UINT16, WordOrder::HIGH_FIRST, 0.01}};
  auto &m = sim::gateway().meters[4];
  m.setU32(3, 0, 123456789u);
  m.setU16(3, 2, 4999);
  ModbusMeters mm(cfgFor(R, 2));
  mm.begin();
  Cycle c = runCycle(mm);
  TEST_ASSERT_EQUAL_UINT16(2, c.n);
  ASSERT_JSON_HAS(c, ":123456.789,");
  ASSERT_JSON_HAS(c, ":49.99,");
}

// Fall 5: Zähler liefert NaN / Unendlich (z. B. Messung noch nicht bereit).
void test_nan_und_unendlich_werden_verworfen() {
  static const MeterRegister R[] = {
    {1, "A", "other", "W", 4, 0, RegType::FLOAT32, WordOrder::HIGH_FIRST, 1.0},
    {1, "B", "other", "W", 4, 2, RegType::FLOAT32, WordOrder::HIGH_FIRST, 1.0},
    {1, "C", "other", "W", 4, 4, RegType::FLOAT32, WordOrder::HIGH_FIRST, 1.0}};
  auto &m = sim::gateway().meters[1];
  m.setU32(4, 0, 0x7FC00000u);   // NaN
  m.setU32(4, 2, 0x7F800000u);   // +Inf
  m.setFloat(4, 4, 12.5f);
  ModbusMeters mm(cfgFor(R, 3));
  mm.begin();
  Cycle c = runCycle(mm);
  TEST_ASSERT_EQUAL_UINT16(1, c.n);
  TEST_ASSERT_EQUAL_UINT32(2, mm.errorCount());
  TEST_ASSERT_FALSE(has(c, "nan") || has(c, "inf") || has(c, "NaN"));
  ASSERT_JSON_HAS(c, "\"modbus_1.C\":");
}

// Drei Zähler mit je drei Registern für die Ausfalltests.
static const MeterRegister THREE[] = {
  {1, "P", "other", "W", 4, 0, RegType::FLOAT32, WordOrder::HIGH_FIRST, 1.0},
  {1, "E", "other", "kWh", 4, 2, RegType::FLOAT32, WordOrder::HIGH_FIRST, 1.0},
  {1, "U", "other", "V", 4, 4, RegType::FLOAT32, WordOrder::HIGH_FIRST, 1.0},
  {2, "P", "other", "W", 4, 0, RegType::FLOAT32, WordOrder::HIGH_FIRST, 1.0},
  {2, "E", "other", "kWh", 4, 2, RegType::FLOAT32, WordOrder::HIGH_FIRST, 1.0},
  {2, "U", "other", "V", 4, 4, RegType::FLOAT32, WordOrder::HIGH_FIRST, 1.0},
  {3, "P", "other", "W", 4, 0, RegType::FLOAT32, WordOrder::HIGH_FIRST, 1.0},
  {3, "E", "other", "kWh", 4, 2, RegType::FLOAT32, WordOrder::HIGH_FIRST, 1.0},
  {3, "U", "other", "V", 4, 4, RegType::FLOAT32, WordOrder::HIGH_FIRST, 1.0}};
static void fillThree() {
  for (uint8_t id = 1; id <= 3; id++)
    for (uint16_t a = 0; a <= 4; a += 2) sim::gateway().meters[id].setFloat(4, a, 100.0f * id + a);
}

// Fall 6: Zähler 2 ist am RS485-Bus abgeklemmt; das Gateway meldet 0x0B.
// Seine übrigen Register werden NICHT mehr angefragt, Zähler 1 und 3 normal.
void test_zaehler_antwortet_nicht_gateway_meldet_0x0B() {
  fillThree();
  sim::gateway().meters[2].responds = false;
  ModbusMeters mm(cfgFor(THREE, 9));
  mm.begin();
  Cycle c = runCycle(mm);
  TEST_ASSERT_EQUAL_UINT16(6, c.n);
  TEST_ASSERT_EQUAL_UINT32(3, mm.errorCount());
  TEST_ASSERT_EQUAL_size_t(7, sim::gateway().requests.size());   // 3 + 1 + 3
  TEST_ASSERT_FALSE(has(c, "\"modbus_2."));
  TEST_ASSERT_TRUE(sim::logContains("Fehler 0B"));
}

// Fall 7: Gateway antwortet gar nicht für Zähler 2 -> Client-Timeout (1 s).
// Es darf nur EIN Timeout Zeit kosten, nicht drei.
void test_timeout_kostet_nur_einmal_zeit() {
  fillThree();
  sim::gateway().meters[2].responds = false;
  sim::gateway().meters[2].silentError = TIMEOUT;
  ModbusMeters mm(cfgFor(THREE, 9));
  mm.begin();
  const uint32_t t0 = millis();
  Cycle c = runCycle(mm);
  const uint32_t dt = millis() - t0;
  TEST_ASSERT_EQUAL_UINT16(6, c.n);
  TEST_ASSERT_UINT32_WITHIN(200, 1000 + 6 * 25, dt);
}

// Fall 8: Gateway selbst ist aus (kein Strom / falsche IP) -> Abbruch nach der
// ersten Anfrage, alle Register zählen als Fehler.
void test_gateway_nicht_erreichbar_bricht_ab() {
  fillThree();
  sim::gateway().reachable = false;
  ModbusMeters mm(cfgFor(THREE, 9));
  mm.begin();
  Cycle c = runCycle(mm);
  TEST_ASSERT_EQUAL_UINT16(0, c.n);
  TEST_ASSERT_TRUE(c.json.empty());
  TEST_ASSERT_EQUAL_size_t(1, sim::gateway().requests.size());
  TEST_ASSERT_EQUAL_UINT32(9, mm.errorCount());
  TEST_ASSERT_TRUE(sim::logContains("Gateway nicht erreichbar"));
}

// Fall 9: Falsche Registeradresse in config.h -> Ausnahme 0x02 nur für dieses
// Register; die übrigen Register desselben Zählers werden weiter gelesen.
void test_falsche_registeradresse_betrifft_nur_ein_register() {
  fillThree();
  sim::gateway().meters[1].regs.erase((4u << 16) | 2);
  sim::gateway().meters[1].regs.erase((4u << 16) | 3);
  ModbusMeters mm(cfgFor(THREE, 3));
  mm.begin();
  Cycle c = runCycle(mm);
  TEST_ASSERT_EQUAL_UINT16(2, c.n);
  ASSERT_JSON_HAS(c, "\"modbus_1.U\":");
  TEST_ASSERT_TRUE(sim::logContains("Fehler 02"));
}

// Fall 10: Gateway liefert eine verstümmelte (zu kurze) Antwort.
void test_zu_kurze_antwort_wird_verworfen() {
  fillThree();
  sim::gateway().meters[1].shortResponse = true;
  ModbusMeters mm(cfgFor(THREE, 3));
  mm.begin();
  Cycle c = runCycle(mm);
  TEST_ASSERT_EQUAL_UINT16(0, c.n);
  TEST_ASSERT_TRUE(sim::logContains("Antwort zu kurz"));
}

// Fall 11: Zähler kommt nach Ausfall zurück -> im nächsten Zyklus wieder dabei.
void test_zaehler_kommt_zurueck() {
  fillThree();
  sim::gateway().meters[3].responds = false;
  ModbusMeters mm(cfgFor(THREE, 9));
  mm.begin();
  TEST_ASSERT_EQUAL_UINT16(6, runCycle(mm).n);
  sim::gateway().meters[3].responds = true;
  TEST_ASSERT_EQUAL_UINT16(9, runCycle(mm).n);
}

// Gateway-IP 0.0.0.0 (Konfigurationsfehler): gar nicht erst abfragen, laut melden,
// jedes Register zählt als Lesefehler.
void test_gateway_ip_null_wird_abgefangen() {
  auto &m = sim::gateway().meters[1];
  m.setFloat(4, 0x0034, 1834.5f);
  m.setFloat(4, 0x0048, 12345.678f);
  m.setFloat(4, 0x0000, 230.1f);
  ModbusMeters::Config cfg = cfgFor(SDM630, 3);
  cfg.gatewayIp = IPAddress(0, 0, 0, 0);
  ModbusMeters mm(cfg);
  mm.begin();
  TEST_ASSERT_TRUE(sim::logContains("Gateway-IP ist 0.0.0.0"));
  TEST_ASSERT_FALSE(sim::gateway().begun);
  TEST_ASSERT_EQUAL_UINT16(0, runCycle(mm).n);
  TEST_ASSERT_EQUAL_UINT32(3, mm.errorCount());
  TEST_ASSERT_TRUE(sim::logContains("Modbus nicht eingerichtet"));
}

// =============================================================================
//  Modbus RTU direkt über den RS485-Wandler (Standard in config.h)
// =============================================================================
// Eastron SDM230 wie in config.h: Input-Register, float32, High-Word zuerst.
static const MeterRegister SDM230[] = {
  {1, "voltage", "voltage", "V",   4, 0x0000, RegType::FLOAT32, WordOrder::HIGH_FIRST, 1.0},
  {1, "current", "current", "A",   4, 0x0006, RegType::FLOAT32, WordOrder::HIGH_FIRST, 1.0},
  {1, "power",   "power",   "W",   4, 0x000C, RegType::FLOAT32, WordOrder::HIGH_FIRST, 1.0},
  {1, "energy",  "energy",  "kWh", 4, 0x0048, RegType::FLOAT32, WordOrder::HIGH_FIRST, 1.0},
};
static void fillSdm230() {
  auto &m = sim::gateway().meters[1];
  m.setFloat(4, 0x0000, 231.4f);
  m.setFloat(4, 0x0006, 2.37f);
  m.setFloat(4, 0x000C, 512.25f);
  m.setFloat(4, 0x0048, 1834.62f);
}

// Fall 13: Normalbetrieb wie in config.h: UART1 an GPIO 22/23, 9600 Baud 8N1.
void test_rtu_sdm230_wie_config() {
  fillSdm230();
  ModbusMeters mm(rtuFor(SDM230, 4));
  mm.begin();
  TEST_ASSERT_TRUE(Serial1.begun);
  TEST_ASSERT_EQUAL_UINT32(9600, Serial1.baud);
  TEST_ASSERT_EQUAL_UINT32(SERIAL_8N1, Serial1.config);
  TEST_ASSERT_EQUAL_INT8(22, Serial1.txPin);
  TEST_ASSERT_EQUAL_INT8(23, Serial1.rxPin);
  TEST_ASSERT_TRUE(sim::rs485().begun);
  TEST_ASSERT_FALSE(sim::gateway().begun);           // kein TCP

  Cycle c = runCycle(mm);
  TEST_ASSERT_EQUAL_UINT16(4, c.n);
  ASSERT_JSON_HAS(c, "\"modbus_1.voltage\":231.4,");
  ASSERT_JSON_HAS(c, "\"modbus_1.current\":2.37,");
  ASSERT_JSON_HAS(c, "\"modbus_1.power\":512.25,");
  ASSERT_JSON_HAS(c, "\"modbus_1.energy\":1834.62,");
  const SensorInfo info = mm.sensorInfo(3);
  TEST_ASSERT_EQUAL_STRING("energy", info.type);
  TEST_ASSERT_EQUAL_STRING("kWh", info.unit);
  TEST_ASSERT_EQUAL_STRING("modbus", info.bus);
  TEST_ASSERT_EQUAL_STRING("1", info.address);
  TEST_ASSERT_EQUAL_STRING("SDM230", info.model);
}

// Fall 14: RS485_BAUD = 0: Baudrate wird beim Start gesucht (Zähler steht auf 2400).
void test_rtu_baudratensuche_findet_2400() {
  fillSdm230();
  sim::rs485().meterBaud = 2400;
  ModbusMeters mm(rtuFor(SDM230, 4, 0));
  mm.begin();
  TEST_ASSERT_TRUE(sim::logContains("2400 Baud: Antwort erhalten"));
  TEST_ASSERT_EQUAL_UINT32(2400, Serial1.baud);
  TEST_ASSERT_EQUAL_UINT16(4, runCycle(mm).n);
}

// Fall 15: Baudratensuche ohne jede Antwort (A/B vertauscht): klarer Hinweis,
// dann mit 9600 Baud weiter. Im Zyklus kostet der stumme Zähler nur EINEN Timeout.
void test_rtu_ohne_antwort_bleibt_bei_9600_und_meldet_es() {
  fillSdm230();
  sim::rs485().wired = false;
  ModbusMeters mm(rtuFor(SDM230, 4, 0));
  mm.begin();
  TEST_ASSERT_TRUE(sim::logContains("bei keiner Baudrate eine Antwort"));
  TEST_ASSERT_EQUAL_UINT32(9600, Serial1.baud);

  const uint32_t t0 = millis();
  Cycle c = runCycle(mm);
  TEST_ASSERT_UINT32_WITHIN(50, 1000, millis() - t0);
  TEST_ASSERT_EQUAL_UINT16(0, c.n);
  TEST_ASSERT_EQUAL_UINT32(4, mm.errorCount());
  TEST_ASSERT_TRUE(sim::logContains("Zähler 1 antwortet nicht (9600 Baud 8N1)"));

  sim::rs485().wired = true;                         // Leitung korrigiert
  TEST_ASSERT_EQUAL_UINT16(4, runCycle(mm).n);
}

// Fall 16: Falsche feste Baudrate in config.h (Zähler steht auf 19200).
void test_rtu_falsche_baudrate_liefert_keine_werte() {
  fillSdm230();
  sim::rs485().meterBaud = 19200;
  ModbusMeters mm(rtuFor(SDM230, 4, 9600));
  mm.begin();
  TEST_ASSERT_EQUAL_UINT16(0, runCycle(mm).n);
  TEST_ASSERT_TRUE(sim::logContains("Baudrate prüfen"));
}

// Fall 17: RS485 auf GPIO 37/38 gelegt: das ist der Serielle Monitor. Abfrage aus,
// UART1 wird gar nicht erst gestartet, jedes Register zählt als Fehler.
void test_rtu_pins_des_seriellen_monitors_werden_abgelehnt() {
  fillSdm230();
  ModbusMeters mm(rtuFor(SDM230, 4, 9600, 37, 38));
  mm.begin();
  TEST_ASSERT_TRUE(sim::logContains("GPIO 37/38 sind der Serielle Monitor"));
  TEST_ASSERT_FALSE(Serial1.begun);
  TEST_ASSERT_EQUAL_UINT16(0, runCycle(mm).n);
  TEST_ASSERT_EQUAL_UINT32(4, mm.errorCount());
}

// Fall 18: Wandler mit DE/RE-Pin (MAX485): der Pin geht an den RTU-Client.
void test_rtu_de_pin_wird_uebergeben() {
  fillSdm230();
  ModbusMeters mm(rtuFor(SDM230, 4, 9600, 22, 23, 5));
  mm.begin();
  TEST_ASSERT_EQUAL_INT8(5, sim::rs485().rtsPin);
  TEST_ASSERT_TRUE(sim::logContains("DE/RE 5"));
  TEST_ASSERT_EQUAL_UINT16(4, runCycle(mm).n);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_sdm630_float32_big_endian);
  RUN_TEST(test_float32_wortreihenfolge_low_first);
  RUN_TEST(test_ganzzahlregister_exakt);
  RUN_TEST(test_skalierte_ganzzahlregister);
  RUN_TEST(test_nan_und_unendlich_werden_verworfen);
  RUN_TEST(test_zaehler_antwortet_nicht_gateway_meldet_0x0B);
  RUN_TEST(test_timeout_kostet_nur_einmal_zeit);
  RUN_TEST(test_gateway_nicht_erreichbar_bricht_ab);
  RUN_TEST(test_falsche_registeradresse_betrifft_nur_ein_register);
  RUN_TEST(test_zu_kurze_antwort_wird_verworfen);
  RUN_TEST(test_zaehler_kommt_zurueck);
  RUN_TEST(test_gateway_ip_null_wird_abgefangen);
  RUN_TEST(test_rtu_sdm230_wie_config);
  RUN_TEST(test_rtu_baudratensuche_findet_2400);
  RUN_TEST(test_rtu_ohne_antwort_bleibt_bei_9600_und_meldet_es);
  RUN_TEST(test_rtu_falsche_baudrate_liefert_keine_werte);
  RUN_TEST(test_rtu_pins_des_seriellen_monitors_werden_abgelehnt);
  RUN_TEST(test_rtu_de_pin_wird_uebergeben);
  return UNITY_END();
}
