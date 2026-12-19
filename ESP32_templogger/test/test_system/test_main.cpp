// =============================================================================
//  Systemtests: DaqLogger mit den Einstellungen aus config.h gegen einen
//  simulierten Energielogger-Server (test/sim/HostSim/el_server.h)
// -----------------------------------------------------------------------------
//  Läuft wie main.cpp: begin(), dann loop() + delay(10) – nur mit simulierter
//  Uhr. Der Server prüft jede Anfrage nach Anhang A der Schnittstelle (TLS,
//  Signatur, Nonce, Zeitstempel, Format) und merkt sich jeden angenommenen Wert.
//  Nach JEDEM Test gilt: kein Verstoß gegen die Schnittstelle, Watchdog nie
//  abgelaufen, Secret und claim_token nie im Log.
// =============================================================================
#include <unity.h>
#include <ArduinoJson.h>
#include <algorithm>
#include "daq_logger.h"
#include "el_server.h"
#include "sim.h"

static const char *DEVICE_NAME = "pastler-daq-d65a0e";   // DEVICE_ID + letzte 3 MAC-Bytes (sim)
static const uint32_t CYCLE_MS = 60000;                   // CYCLE_INTERVAL_MS in config.h
static const size_t   SENSORS  = 12 + 4;                  // 12 Fühler + 4 SDM230-Register

static std::unique_ptr<DaqLogger> logger;
static elsim::Server *srv = nullptr;

// Anlage wie geplant: 12 Fühler (7 + 5) an GPIO 20/21, ein SDM230 (Adresse 1) an RS485.
static void buildPlant() {
  for (int i = 0; i < 7; i++) sim::addSensor(20, 0x100 + i, 40.0 + i * 3.1);
  for (int i = 0; i < 5; i++) sim::addSensor(21, 0x200 + i, 20.0 + i * 2.7);
  auto &m = sim::gateway().meters[1];
  m.setFloat(4, 0x0000, 231.4f);     // Spannung
  m.setFloat(4, 0x0006, 2.37f);      // Strom
  m.setFloat(4, 0x000C, 512.25f);    // Leistung
  m.setFloat(4, 0x0048, 1834.62f);   // Energie (Zählerstand)
}

// Wie main.cpp: setup()
static void boot(bool mock = false) {
  logger.reset(mock ? new DaqLogger(true) : new DaqLogger());
  logger->begin();
}
// Neustart: RAM (und damit die Warteschlange) weg, Flash bleibt.
static void reboot() {
  logger.reset();
  sim::reboot();
  boot();
}
// Wie main.cpp: loop() mit delay(10), für die angegebene (simulierte) Zeit
static void runFor(uint32_t ms) {
  const uint32_t start = millis();
  while (millis() - start < ms) {
    logger->loop();
    delay(10);
  }
}

static size_t countInLog(const char *text) {
  size_t n = 0;
  const std::string &log = sim::serialLog();
  for (size_t p = log.find(text); p != std::string::npos; p = log.find(text, p + 1)) n++;
  return n;
}
static size_t cycles() { return countInLog("[SYS] Messung:"); }

static std::vector<uint32_t> timesOf(const std::string &key) {
  std::vector<uint32_t> t;
  for (const auto &r : srv->readings) if (r.meterId == key) t.push_back(r.measuredAt);
  std::sort(t.begin(), t.end());
  return t;
}
// Messzeitpunkte eines Sensors: lückenlos im 60-s-Raster, ohne Drift.
static void assertMinuteGrid(const std::string &key) {
  const auto t = timesOf(key);
  TEST_ASSERT_TRUE_MESSAGE(t.size() >= 2, key.c_str());
  for (size_t i = 1; i < t.size(); i++) TEST_ASSERT_EQUAL_UINT32_MESSAGE(t[i - 1] + 60, t[i], key.c_str());
}
// Jeder gemessene Wert ist genau einmal beim Server angekommen (doppelte nimmt der
// Server nicht an). Ein Upload umfasst höchstens 300 Werte, das ist kein Vielfaches
// von 16 Sensoren: Am Ende eines Tests dürfen die Sensoren deshalb um einen Wert
// auseinanderliegen; die übrigen stehen noch in der Warteschlange.
static void assertNothingLost(size_t expectedPerSensor) {
  TEST_ASSERT_EQUAL_size_t(SENSORS, srv->sensorUnits.size());
  for (const auto &s : srv->sensorUnits) {
    const size_t n = srv->count(s.first);
    TEST_ASSERT_TRUE_MESSAGE(n == expectedPerSensor || n + 1 == expectedPerSensor, s.first.c_str());
  }
}
// Wie assertMinuteGrid, aber ein Upload darf eine Messung verzögern (blockierender POST).
static void assertMinuteGridLoose(const std::string &key, uint32_t slackS) {
  const auto t = timesOf(key);
  TEST_ASSERT_TRUE_MESSAGE(t.size() >= 2, key.c_str());
  for (size_t i = 1; i < t.size(); i++) TEST_ASSERT_UINT32_WITHIN_MESSAGE(slackS, 60, t[i] - t[i - 1], key.c_str());
  TEST_ASSERT_UINT32_WITHIN_MESSAGE(slackS, 60 * (t.size() - 1), t.back() - t.front(), key.c_str());
}
// Gemessen = angekommen + verworfen + noch offen (seit dem letzten Upload, <= 15 min).
static void assertDeliveredExcept(size_t discarded) {
  const size_t measured = cycles() * SENSORS;
  const size_t done = srv->readings.size() + discarded;
  TEST_ASSERT_TRUE_MESSAGE(done <= measured, "mehr Werte angekommen als gemessen");
  TEST_ASSERT_TRUE_MESSAGE(measured - done <= 16 * SENSORS, "Werte verloren");
}
static size_t maxCount() {
  size_t m = 0;
  for (const auto &s : srv->sensorUnits) m = std::max(m, srv->count(s.first));
  return m;
}
static std::string firstTempKey() {
  for (const auto &s : srv->sensorUnits) if (s.first.rfind("temp_", 0) == 0) return s.first;
  return "";
}

void setUp() {
  sim::reset();
  srv = new elsim::Server();
  sim::httpHandler() = srv->handler();
}
void tearDown() {
  TEST_ASSERT_FALSE_MESSAGE(sim::wdt().fired, "Task-Watchdog wäre abgelaufen (Neustart)");
  std::string all;
  for (const auto &v : srv->violations) all += v + "\n";
  TEST_ASSERT_TRUE_MESSAGE(srv->violations.empty(), ("Verstöße gegen die Schnittstelle:\n" + all).c_str());
  TEST_ASSERT_FALSE_MESSAGE(sim::logContains(srv->secret.c_str()), "Secret im Log");
  if (!srv->claimToken.empty()) TEST_ASSERT_FALSE_MESSAGE(sim::logContains(srv->claimToken.c_str()), "claim_token im Log");
  logger.reset();
  sim::httpHandler() = nullptr;
  delete srv;
  srv = nullptr;
}

// -----------------------------------------------------------------------------
// Fall 1: Erster Start: anmelden, auf die Einrichtung im Portal warten, dann senden.
// Was vor der Einrichtung gemessen wurde, geht nicht verloren.
void test_erststart_anmeldung_und_erster_upload() {
  buildPlant();
  boot();
  TEST_ASSERT_TRUE(sim::eth().begun);
  TEST_ASSERT_EQUAL_STRING("pastler-daq", sim::eth().hostname.c_str());   // DEVICE_ID
  TEST_ASSERT_EQUAL_UINT32(60000, sim::wdt().timeoutMs);
  TEST_ASSERT_TRUE(sim::wdt().taskAdded);

  sim::ethLinkUp();
  runFor(5000);
  TEST_ASSERT_EQUAL_INT(1, srv->discoveryPosts);
  TEST_ASSERT_EQUAL_STRING(DEVICE_NAME, srv->deviceId.c_str());
  TEST_ASSERT_EQUAL_STRING("30:ED:A0:D6:5A:0E", srv->mac.c_str());
  TEST_ASSERT_EQUAL_STRING("0.5.0", srv->firmware.c_str());
  TEST_ASSERT_EQUAL_size_t(SENSORS, srv->sensorUnits.size());
  TEST_ASSERT_EQUAL_STRING("energy", srv->sensorTypes["modbus_1.energy"].c_str());
  TEST_ASSERT_EQUAL_STRING("kWh", srv->sensorUnits["modbus_1.energy"].c_str());
  TEST_ASSERT_TRUE(sim::logContains("Wartet auf Einrichtung im Portal"));
  // claim_token und Gerätezustand liegen im Flash
  TEST_ASSERT_EQUAL_STRING(srv->claimToken.c_str(), sim::nvs()["energielogger"]["token"].c_str());

  runFor(180000);                                  // 3 Minuten "Neue Geräte"
  TEST_ASSERT_TRUE(srv->discoveryPolls >= 5);      // alle 30 s (retry_after)
  TEST_ASSERT_EQUAL_size_t(0, srv->uploads.size());
  for (const auto &r : sim::httpRequests())
    if (r.method == "GET") TEST_ASSERT_EQUAL_STRING(srv->claimToken.c_str(), r.header("X-Claim-Token").c_str());

  srv->approve();                                  // im Portal eingerichtet
  runFor(35000);
  TEST_ASSERT_TRUE(sim::logContains("Im Portal eingerichtet als heizraum-pastler, Upload alle 900 s"));
  TEST_ASSERT_EQUAL_STRING(srv->secret.c_str(), sim::nvs()["energielogger"]["secret"].c_str());
  TEST_ASSERT_EQUAL_size_t(1, srv->uploads.size());
  TEST_ASSERT_EQUAL_INT(200, srv->uploads[0].code);
  assertNothingLost(cycles());                     // auch die Werte aus der Wartezeit
  TEST_ASSERT_TRUE(cycles() >= 3);

  const sim::HttpRequest &up = sim::httpRequests().back();
  TEST_ASSERT_EQUAL_STRING("https://portal.energielogger.de/api/ingest", up.url.c_str());
  TEST_ASSERT_EQUAL_STRING("pastler-daq/0.5.0", up.userAgent.c_str());
  TEST_ASSERT_TRUE(up.tls && up.caBundle && !up.insecure);
  TEST_ASSERT_TRUE(sim::logContains("[EL] Upload: 48 Werte, HTTP 200"));
}

// Fall 2: Neustart nach der Einrichtung: keine neue Anmeldung, direkt senden.
void test_neustart_behaelt_die_anmeldung() {
  buildPlant();
  srv->approve();
  boot();
  sim::ethLinkUp();
  runFor(5000);
  TEST_ASSERT_EQUAL_INT(1, srv->discoveryPosts);   // approved schon auf den POST
  const std::string token = srv->claimToken;
  runFor(20 * 60000);
  const size_t uploadsBefore = srv->uploads.size();
  TEST_ASSERT_TRUE(uploadsBefore >= 2);

  reboot();
  sim::ethLinkUp();
  runFor(20 * 60000);
  TEST_ASSERT_EQUAL_INT(1, srv->discoveryPosts);
  TEST_ASSERT_EQUAL_INT(0, srv->discoveryPolls);
  TEST_ASSERT_TRUE(srv->uploads.size() > uploadsBefore);
  TEST_ASSERT_EQUAL_STRING(token.c_str(), sim::nvs()["energielogger"]["token"].c_str());
  TEST_ASSERT_TRUE(sim::logContains("im Portal eingerichtet"));
}

// Fall 3: Dauerbetrieb 6 Stunden: Upload alle 15 Minuten, jeder Wert genau einmal,
// Messzeitpunkte ohne Drift im 60-s-Raster, Diagnose vollständig.
void test_dauerbetrieb_sechs_stunden() {
  buildPlant();
  srv->approve();
  boot();
  sim::ethLinkUp();
  runFor(6 * 3600000UL);

  const auto &up = srv->uploads;
  TEST_ASSERT_UINT32_WITHIN(2, 24, up.size());
  for (size_t i = 2; i < up.size(); i++) {
    TEST_ASSERT_EQUAL_INT(200, up[i].code);
    TEST_ASSERT_UINT32_WITHIN(2000, 900000, up[i].atMs - up[i - 1].atMs);
  }
  TEST_ASSERT_TRUE(up.back().readings <= 300);
  // Alles bis auf die Werte seit dem letzten Upload (höchstens 15 Minuten) ist angekommen.
  assertNothingLost(maxCount());
  assertDeliveredExcept(0);
  for (const auto &s : srv->sensorUnits) assertMinuteGrid(s.first);

  JsonDocument &d = srv->lastDiagnostics;
  TEST_ASSERT_EQUAL_STRING("0.5.0", d["firmware"]);
  TEST_ASSERT_EQUAL_STRING("power_on", d["reset_reason"]);
  TEST_ASSERT_EQUAL_UINT32(up.size() - 1, d["uploads_ok"].as<uint32_t>());
  TEST_ASSERT_EQUAL_UINT32(0, d["uploads_failed"].as<uint32_t>());
  TEST_ASSERT_EQUAL_UINT32(0, d["dropped"].as<uint32_t>());
  TEST_ASSERT_TRUE(d["wifi_rssi"].isNull());          // über Ethernet kein WLAN-Signal
  TEST_ASSERT_TRUE(d["uptime_s"].as<uint32_t>() > 5 * 3600);
  TEST_ASSERT_LESS_THAN_UINT32(60000, sim::wdt().maxGapMs);
  TEST_ASSERT_EQUAL_UINT32(0, sim::wifi().rssiCalls);
}

// Fall 4: Server 2 Stunden nicht erreichbar (503). Werte bleiben in der Warteschlange,
// die Abstände wachsen (1, 2, 4, 8, dann 15 Minuten), danach wird der Rückstau in
// Paketen zu 300 Werten im 30-s-Abstand abgebaut, ohne das Rate-Limit zu reißen.
void test_serverausfall_zwei_stunden_ohne_datenverlust() {
  buildPlant();
  srv->approve();
  boot();
  sim::ethLinkUp();
  runFor(20 * 60000);
  bool down = true;
  srv->override = [&](const sim::HttpRequest &, std::string &body) {
    body = "<html>503 Service Unavailable</html>";
    return down ? 503 : 0;
  };
  const size_t before = srv->uploads.size();
  runFor(2 * 3600000UL);
  // Wiederholungen: 60, 120, 240, 480, 900, 900, ... s
  const auto &up = srv->uploads;
  const uint32_t steps[] = {60000, 120000, 240000, 480000, 900000, 900000};
  for (size_t i = 0; i < 6 && before + i + 1 < up.size(); i++)
    TEST_ASSERT_UINT32_WITHIN(2000, steps[i], up[before + i + 1].atMs - up[before + i].atMs);
  TEST_ASSERT_TRUE(sim::logContains("HTTP 503: <html>503 Service Unavailable</html> – Werte bleiben erhalten"));

  down = false;
  const size_t recovered = up.size();
  runFor(60 * 60000);
  size_t batches = 0;
  for (size_t i = recovered; i < up.size(); i++) {
    if (up[i].readings == 300) batches++;
    // Blieben nach dem vorigen Paket noch >= 300 Werte offen (Diagnose "queue" zählt
    // vor dem Löschen), folgt das nächste nach 30 s statt nach 15 Minuten.
    if (i > recovered) {
      JsonDocument prev;
      deserializeJson(prev, up[i - 1].body);
      const uint32_t left = prev["diagnostics"]["queue"].as<uint32_t>() - up[i - 1].readings;
      TEST_ASSERT_UINT32_WITHIN(1000, left >= 300 ? 30000 : 900000, up[i].atMs - up[i - 1].atMs);
    }
  }
  TEST_ASSERT_TRUE(batches >= 5);
  assertNothingLost(maxCount());
  for (const auto &s : srv->sensorUnits) assertMinuteGrid(s.first);
  TEST_ASSERT_TRUE(srv->lastDiagnostics["uploads_failed"].as<uint32_t>() >= 8);
}

// Fall 5: Secret im Portal erneuert: drei Mal 401 "unauthorized", dann vergisst das
// Gerät das Secret, meldet sich mit demselben claim_token neu an und sendet weiter.
void test_secret_ungueltig_meldet_neu_an_ohne_datenverlust() {
  buildPlant();
  srv->approve();
  boot();
  sim::ethLinkUp();
  runFor(20 * 60000);
  const std::string token = srv->claimToken;
  srv->secret = "neues-Secret-nach-Erneuerung-0123456789";
  runFor(40 * 60000);
  TEST_ASSERT_TRUE(sim::logContains("Secret ungültig (3 x 401)"));
  TEST_ASSERT_EQUAL_INT(2, srv->discoveryPosts);
  TEST_ASSERT_EQUAL_STRING(token.c_str(), srv->claimToken.c_str());
  TEST_ASSERT_EQUAL_STRING(srv->secret.c_str(), sim::nvs()["energielogger"]["secret"].c_str());
  TEST_ASSERT_EQUAL_INT(200, srv->uploads.back().code);
  assertNothingLost(maxCount());
  for (const auto &s : srv->sensorUnits) assertMinuteGrid(s.first);
}

// Fall 6: 401 "clock_skew": Hinweis auf NTP, Werte bleiben, nächster Versuch klappt.
void test_clock_skew_behaelt_die_werte() {
  buildPlant();
  srv->approve();
  boot();
  sim::ethLinkUp();
  int calls = 0;
  srv->override = [&](const sim::HttpRequest &r, std::string &body) {
    if (r.url != srv->ingestUrl || ++calls != 2) return 0;
    body = "{\"status\":\"error\",\"error\":\"clock_skew\"}";
    return 401;
  };
  runFor(40 * 60000);
  TEST_ASSERT_TRUE(sim::logContains("Uhr weicht mehr als 300 s ab"));
  assertNothingLost(maxCount());
  for (const auto &s : srv->sensorUnits) assertMinuteGrid(s.first);
}

// Fall 7: Endgültige Ablehnung (422): Dieser Batch wird verworfen, damit er die
// Warteschlange nicht dauerhaft blockiert; die folgenden Werte kommen an.
void test_endgueltige_ablehnung_verwirft_nur_diesen_batch() {
  buildPlant();
  srv->approve();
  boot();
  sim::ethLinkUp();
  int calls = 0;
  srv->override = [&](const sim::HttpRequest &r, std::string &body) {
    if (r.url != srv->ingestUrl || ++calls != 2) return 0;
    body = "{\"status\":\"error\",\"error\":\"invalid_payload\"}";
    return 422;
  };
  runFor(50 * 60000);
  TEST_ASSERT_TRUE(sim::logContains("Upload verworfen, HTTP 422"));
  TEST_ASSERT_EQUAL_UINT32(1, srv->lastDiagnostics["uploads_rejected"].as<uint32_t>());
  TEST_ASSERT_EQUAL_INT(200, srv->uploads.back().code);
  JsonDocument dropped;
  deserializeJson(dropped, srv->uploads[1].body);
  const size_t lost = dropped["readings"].size();   // genau dieser Batch fehlt
  TEST_ASSERT_TRUE(lost > 0);
  assertDeliveredExcept(lost);
}

// Fall 8: Im Portal ignoriert: 410 "rejected" -> 25 Stunden keine neue Anmeldung.
void test_im_portal_ignoriert_wartet_25_stunden() {
  buildPlant();
  srv->rejected = true;
  boot();
  sim::ethLinkUp();
  runFor(3 * 3600000UL);
  TEST_ASSERT_EQUAL_INT(1, srv->discoveryPosts);
  TEST_ASSERT_EQUAL_INT(0, srv->discoveryPolls);
  TEST_ASSERT_TRUE(sim::logContains("Im Portal ignoriert – neue Anmeldung in 25 Stunden"));
}

// Fall 9: Anmeldung abgelaufen (410 "unknown") bzw. eine nicht vorgesehene Antwort
// wie 404 beim Abfragen: Das Gerät meldet sich neu per POST an, statt endlos zu fragen.
void test_unerwartete_antwort_beim_abfragen_fuehrt_zur_neuanmeldung() {
  buildPlant();
  boot();
  sim::ethLinkUp();
  runFor(5000);
  TEST_ASSERT_EQUAL_INT(1, srv->discoveryPosts);
  srv->override = [&](const sim::HttpRequest &r, std::string &body) {
    if (r.method != "GET") return 0;
    body = "<html>404 Not Found</html>";
    return 404;
  };
  runFor(5 * 60000);
  TEST_ASSERT_TRUE(sim::logContains("unerwartet HTTP 404 beim Abfragen – melde neu an"));
  TEST_ASSERT_TRUE(srv->discoveryPosts >= 3);
  srv->override = nullptr;

  srv->forgotten = true;                     // 410 unknown: ebenfalls neu anmelden
  const int posts = srv->discoveryPosts;
  runFor(5 * 60000);
  TEST_ASSERT_TRUE(srv->discoveryPosts > posts);

  srv->approve();
  runFor(16 * 60000);
  TEST_ASSERT_TRUE(srv->uploads.size() >= 1);
  assertNothingLost(maxCount());
}

// Fall 10: Ethernet fällt im Betrieb aus: WLAN-Fallback übernimmt, das WLAN-Signal
// steht in der Diagnose. Es wird selten abgefragt (je Abfrage ein SDIO-Aufruf zum C6).
void test_wlan_fallback_im_betrieb() {
  buildPlant();
  srv->approve();
  boot();
  sim::ethLinkUp();
  runFor(20 * 60000);
  sim::ethLinkDown();
  runFor(40 * 60000);
  TEST_ASSERT_EQUAL_INT(1, sim::wifi().beginCalls);
  TEST_ASSERT_EQUAL_INT(-60, srv->lastDiagnostics["wifi_rssi"].as<int>());
  TEST_ASSERT_TRUE(sim::wifi().rssiCalls <= 40 * 6 + 2);   // höchstens alle 10 s, nicht je loop()

  sim::ethLinkUp();
  runFor(20 * 60000);
  TEST_ASSERT_FALSE(sim::wifi().connected);
  TEST_ASSERT_TRUE(srv->lastDiagnostics["wifi_rssi"].isNull());
  assertNothingLost(maxCount());
}

// Fall 11: Stromzähler antwortet nicht (z. B. 230 V aus): Temperaturen laufen weiter,
// jeder Zyklus kostet nur einen Modbus-Timeout.
void test_zaehler_aus_temperaturen_laufen_weiter() {
  buildPlant();
  sim::gateway().meters[1].responds = false;
  srv->approve();
  boot();
  sim::ethLinkUp();
  runFor(33 * 60000);
  TEST_ASSERT_EQUAL_size_t(0, srv->count("modbus_1.energy"));
  TEST_ASSERT_TRUE(srv->count(firstTempKey()) >= 30);
  TEST_ASSERT_EQUAL_size_t(cycles(), sim::gateway().requests.size());   // je Zyklus 1 Anfrage
  TEST_ASSERT_TRUE(sim::logContains("Zähler 1 antwortet nicht"));
}

// Fall 12: millis()-Überlauf nach 49,7 Tagen Laufzeit.
void test_millis_ueberlauf_nach_49_tagen() {
  sim::reset(0xFFFFFFFFu - 30 * 60000);           // Überlauf 30 Minuten nach dem Start
  sim::httpHandler() = srv->handler();            // reset() hat den Server abgehängt
  buildPlant();
  srv->approve();
  boot();
  sim::ethLinkUp();
  runFor(2 * 3600000UL);
  TEST_ASSERT_TRUE(srv->uploads.size() >= 7);
  for (const auto &s : srv->sensorUnits) assertMinuteGrid(s.first);
  assertNothingLost(maxCount());
}

// Fall 13: Sehr langsames Netz (Verbindung und Antwort je 9,9 s): kein Watchdog,
// das Messraster bleibt exakt.
void test_sehr_langsames_netz() {
  buildPlant();
  srv->approve();
  boot();
  sim::ethLinkUp();
  sim::httpHandler() = [](const sim::HttpRequest &r) {
    sim::HttpResponse resp = srv->handle(r);
    resp.connectMs = 9900;
    resp.latencyMs = 9900;
    return resp;
  };
  runFor(2 * 3600000UL);
  TEST_ASSERT_TRUE(srv->uploads.size() >= 7);
  TEST_ASSERT_TRUE(srv->lastDiagnostics["last_post_ms"].as<uint32_t>() >= 19800);
  // Der POST blockiert ~20 s; eine fällige Messung kann sich so lange verschieben,
  // der Takt danach holt das wieder ein (kein Aufsummieren).
  for (const auto &s : srv->sensorUnits) assertMinuteGridLoose(s.first, 21);
  assertNothingLost(maxCount());
}

// Fall 14: Sensor im Portal noch nicht übernommen: Server lehnt dessen Werte mit
// "sensor_unassigned" ab, das Gerät gibt einen Hinweis, die übrigen Werte kommen an.
void test_nicht_uebernommener_sensor() {
  buildPlant();
  srv->approve();
  srv->unassigned.insert("modbus_1.voltage");
  boot();
  sim::ethLinkUp();
  runFor(33 * 60000);
  TEST_ASSERT_TRUE(sim::logContains("neue Sensoren im Portal am Gateway übernehmen"));
  TEST_ASSERT_EQUAL_size_t(0, srv->count("modbus_1.voltage"));
  TEST_ASSERT_TRUE(srv->count("modbus_1.energy") >= 30);
  TEST_ASSERT_EQUAL_UINT32(0, srv->lastDiagnostics["queue"].as<uint32_t>() / 300);   // nichts staut sich
}

// Fall 15: Signatur lässt sich nicht berechnen (mbedtls-Fehler): nichts Unsigniertes
// senden, später erneut versuchen.
void test_signaturfehler_sendet_nichts() {
  buildPlant();
  srv->approve();
  boot();
  sim::ethLinkUp();
  runFor(5000);
  sim::device().hmacFails = true;
  runFor(20 * 60000);
  TEST_ASSERT_EQUAL_size_t(0, srv->uploads.size());
  TEST_ASSERT_TRUE(sim::logContains("Signatur konnte nicht berechnet werden"));
  sim::device().hmacFails = false;
  runFor(20 * 60000);
  TEST_ASSERT_TRUE(srv->uploads.size() >= 1);
  assertNothingLost(maxCount());
}

// Fall 16: Mock-Modus ohne jede Hardware: Testwerte, klar erkennbar und veränderlich.
void test_mock_modus_sendet_testwerte_ohne_hardware() {
  srv->approve();
  boot(true);
  TEST_ASSERT_TRUE(sim::logContains("MOCK-MODUS"));
  TEST_ASSERT_FALSE(Serial1.begun);               // Modbus wird gar nicht gestartet
  sim::ethLinkUp();
  runFor(33 * 60000);
  TEST_ASSERT_EQUAL_STRING("0.5.0-mock", srv->firmware.c_str());
  TEST_ASSERT_EQUAL_size_t(5, srv->sensorUnits.size());
  TEST_ASSERT_TRUE(srv->count("temp_mock_1") >= 30);
  TEST_ASSERT_TRUE(srv->count("modbus_247.energy") >= 30);
  double lastEnergy = 0.0, firstTemp = 0.0, lastTemp = 0.0;
  for (const auto &r : srv->readings) {
    if (r.meterId == "modbus_247.energy") { TEST_ASSERT_TRUE(r.value >= lastEnergy); lastEnergy = r.value; }
    if (r.meterId == "temp_mock_1") { if (firstTemp == 0.0) firstTemp = r.value; lastTemp = r.value; }
  }
  TEST_ASSERT_TRUE(lastTemp != firstTemp);
}

// HMAC-SHA256 der Simulation gegen RFC 4231, Testfall 2 (sonst prüfte der simulierte
// Server die Signatur nur gegen sich selbst).
void test_hmac_sha256_rfc4231() {
  TEST_ASSERT_EQUAL_STRING("5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843",
                           sim::hmacSha256Hex("Jefe", "what do ya want for nothing?").c_str());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_hmac_sha256_rfc4231);
  RUN_TEST(test_erststart_anmeldung_und_erster_upload);
  RUN_TEST(test_neustart_behaelt_die_anmeldung);
  RUN_TEST(test_dauerbetrieb_sechs_stunden);
  RUN_TEST(test_serverausfall_zwei_stunden_ohne_datenverlust);
  RUN_TEST(test_secret_ungueltig_meldet_neu_an_ohne_datenverlust);
  RUN_TEST(test_clock_skew_behaelt_die_werte);
  RUN_TEST(test_endgueltige_ablehnung_verwirft_nur_diesen_batch);
  RUN_TEST(test_im_portal_ignoriert_wartet_25_stunden);
  RUN_TEST(test_unerwartete_antwort_beim_abfragen_fuehrt_zur_neuanmeldung);
  RUN_TEST(test_wlan_fallback_im_betrieb);
  RUN_TEST(test_zaehler_aus_temperaturen_laufen_weiter);
  RUN_TEST(test_millis_ueberlauf_nach_49_tagen);
  RUN_TEST(test_sehr_langsames_netz);
  RUN_TEST(test_nicht_uebernommener_sensor);
  RUN_TEST(test_signaturfehler_sendet_nichts);
  RUN_TEST(test_mock_modus_sendet_testwerte_ohne_hardware);
  return UNITY_END();
}
