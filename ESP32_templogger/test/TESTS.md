# Host-Tests (Simulation auf dem PC)

Stand: Firmware 0.5.0 (Energielogger-Schnittstelle Version 1, Modbus RTU).

Start: PlatformIO-Seitenleiste → **native → Advanced → Test**, oder

```
pio test -e native
```

## Aufbau

| Teil | echt | simuliert (`test/sim/HostSim`) |
| --- | --- | --- |
| Firmware-Klassen aus `src/` (ohne `main.cpp`) | ✔ | |
| DallasTemperature, ArduinoJson | ✔ | |
| DS18B20 am 1-Wire-Bus (Suche, Scratchpad, CRC, Wandlungszeit, Einschaltwert) | | ✔ Byte-Ebene |
| Stromzähler über Modbus RTU (Serial1, Baudrate/Format, Timeouts) und über ein Modbus-TCP-Gateway | | ✔ |
| Ethernet- und WLAN-Ereignisse (inkl. Trennungsgründe, ESP-Hosted-Version), NTP, Task-Watchdog, `millis()` | | ✔ |
| HTTPS-Client (GET/POST, Header, User-Agent, CA-Paket), NVS-Flash (`Preferences`), MAC, `esp_random` | | ✔ |
| HMAC-SHA256 (`mbedtls_md_hmac`) | | ✔ eigene Implementierung, geprüft gegen RFC 4231 |
| Energielogger-Server (`el_server.h`): Anmeldung, Einrichtung im Portal, signierter Upload | | ✔ |

Die Uhr ist simuliert: der 6-h-Dauertest läuft in Sekundenbruchteilen.

Der simulierte Server prüft jede Anfrage nach Anhang A der Schnittstelle
(`energielogger-pastler/README.md`): HTTPS mit Zertifikatsprüfung, User-Agent,
`X-Gateway-Id`, `X-Timestamp` (±300 s), `X-Nonce` (Format, nur einmal gültig),
`X-Signature` (HMAC-SHA256 über Zeitstempel, Nonce und Body), Format von
`readings`/`sensors`/`diagnostics`, höchstens 500 Werte je Upload und das Rate-Limit
(30 Uploads in 10 Minuten). Jeder Verstoß lässt den Test scheitern. Außerdem darf
das Secret oder das `claim_token` nie im Log stehen.

## Testfälle

- `test_temperature_sensors` (17): 12 Fühler an 2 Bussen, 9→12-bit-Umstellung,
  Wandlungszeit (beide Busse wandeln gleichzeitig), Einschaltwert 85 °C (Original/Nachbau),
  echte 85 °C, Leitungsbruch, Bitfehler, Kurzschluss (verlängert die Messung nicht),
  keine Fühler, unplausible Werte, > 16 Fühler,
  Suchfehler beim Start (vorübergehend / in der Mitte / dauerhaft, wie bei OneWireNg als Abbruch)
- `test_modbus_meters` (18): TCP-Gateway: float32, Wortreihenfolge, Ganzzahlregister,
  Skalierung, NaN/Inf, Zähler stumm (0x0B / Timeout), Gateway aus, falsche Adresse,
  verstümmelte Antwort, Wiederkehr, Gateway-IP 0.0.0.0.
  RTU: SDM230 wie in `config.h`, Baudratensuche, keine Antwort (A/B vertauscht),
  falsche Baudrate, Pins des Seriellen Monitors, DE/RE-Pin
- `test_esphome_core` (9): Fachlogik der ESPHome-Variante (`esphome/components/daq_push/daq_core`):
  Plausibilität/85-°C-Regel, Hex-Rohregister, alle Registertypen und Skalierung (double),
  NaN/Inf, Request gegen API v0.3, leere Listen
- `test_network` (13): WLAN-Fallback: aus, Ethernet rechtzeitig da, Start ohne Ethernet,
  Ausfall im Betrieb, Rückkehr von Ethernet, Access Point fehlt, WLAN-Abbruch, ESP32-C6
  startet nicht, leere SSID, veraltete / nicht abfragbare C6-Firmware, falsches Passwort,
  WLAN-Signal höchstens alle 10 s abgefragt
- `test_system` (17): `DaqLogger` mit `config.h` gegen den simulierten Energielogger:
  Erststart mit Anmeldung und Einrichtung im Portal, Neustart, 6 h Dauerbetrieb,
  2 h Serverausfall ohne Datenverlust (Wiederholabstände, Abbau des Rückstaus),
  Secret erneuert (3 × 401 → neu anmelden), `clock_skew`, endgültige Ablehnung (422),
  im Portal ignoriert (410), unerwartete Antwort beim Abfragen (→ neu anmelden),
  WLAN-Fallback im Betrieb, Zähler aus, `millis()`-Überlauf, sehr langsames Netz,
  nicht übernommener Sensor, Signaturfehler, Mock-Modus, HMAC gegen RFC 4231

## Grenzen

Nicht abgedeckt (nur am Board prüfbar): 1-Wire-Timing, Leitungslänge, Pull-up, OneWireNg
auf dem ESP32-P4; echte eModbus-Tasks, UART-Timing und Registertabellen der echten Zähler;
echtes WLAN und ESP-Hosted mit dem ESP32-C6, Routing bei Netzwechsel;
TLS-Handshake und echtes CA-Paket, echte Netzlatenz, der echte Energielogger-Server;
Heap/Stack/Flash, NVS-Verschleiß; FreeRTOS-Nebenläufigkeit (Ereignisse kommen in der
Simulation synchron); der Compilerlauf für den P4.
