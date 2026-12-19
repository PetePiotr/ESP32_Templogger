// =============================================================================
//  el_server.h  –  Simulierter Energielogger-Server (Schnittstelle Version 1)
// -----------------------------------------------------------------------------
//  Setzt die Serverseite aus Anhang A der Schnittstelle (energielogger-pastler,
//  README.md) so streng nach, wie die Firmware sie braucht:
//    A.4  POST /api/discovery und GET /api/discovery/{device_id}
//    A.5  POST /api/ingest mit Prüfung von X-Gateway-Id, X-Timestamp (±300 s),
//         X-Nonce (Format, nur einmal gültig) und X-Signature (HMAC-SHA256)
//    A.2  HTTPS mit Zertifikatsprüfung, eigener User-Agent
//  Jeder Verstoß der Firmware gegen die Schnittstelle landet in violations();
//  die Systemtests verlangen, dass diese Liste leer bleibt.
//
//  Benutzung:  elsim::Server srv;  sim::httpHandler() = srv.handler();
//              srv.approve();   // "im Portal einrichten"
// =============================================================================
#pragma once
#include <ArduinoJson.h>
#include <regex>
#include <set>
#include "sim.h"

namespace elsim {

static const char *const BASE_URL = "https://portal.energielogger.de";

struct StoredReading {
  std::string meterId, unit, valueText;
  uint32_t    measuredAt = 0;
  double      value = 0.0;
};

struct Upload {
  uint32_t    atMs = 0;
  size_t      readings = 0;
  int         code = 0;
  std::string body;
};

class Server {
public:
  // --- Einstellungen (wie im Portal) ---
  std::string gatewayId = "heizraum-pastler";
  std::string secret    = "Zx81-geheimes-Secret-0123456789abcdef";
  std::string ingestUrl = std::string(BASE_URL) + "/api/ingest";
  uint32_t    intervalS = 900;
  uint32_t    retryAfterS = 30;
  bool        assignAll = true;                  // alle gemeldeten Sensoren übernommen
  std::set<std::string> unassigned;              // diese Schlüssel noch nicht übernommen
  // Ein Test kann einzelne Antworten vorgeben (Code > 0 ersetzt die Antwort).
  std::function<int(const sim::HttpRequest &, std::string &body)> override;

  // --- Zustand und Protokoll ---
  bool        approved = false;
  bool        rejected = false;                  // im Portal ignoriert
  bool        forgotten = false;                 // Anmeldung abgelaufen (GET -> 410 unknown)
  std::string deviceId, mac, claimToken, firmware;
  std::map<std::string, std::string> sensorUnits;   // beschriebene Sensoren: Schlüssel -> Einheit
  std::map<std::string, std::string> sensorTypes;
  std::vector<StoredReading> readings;           // angenommene Werte
  std::vector<Upload>        uploads;            // alle Ingest-Anfragen
  std::vector<std::string>   violations;         // Verstöße gegen die Schnittstelle
  JsonDocument lastDiagnostics;
  int discoveryPosts = 0, discoveryPolls = 0;

  void approve() { approved = true; rejected = false; }

  std::function<sim::HttpResponse(const sim::HttpRequest &)> handler() {
    return [this](const sim::HttpRequest &r) { return handle(r); };
  }

  size_t count(const std::string &meterId) const {
    size_t n = 0;
    for (const auto &r : readings) n += r.meterId == meterId;
    return n;
  }

  sim::HttpResponse handle(const sim::HttpRequest &r) {
    sim::HttpResponse resp;
    checkTransport(r);
    std::string body;
    if (override) {
      const int code = override(r, body);
      if (code != 0) {
        resp.code = code;
        resp.body = body;
        if (r.url == ingestUrl) uploads.push_back({r.atMs, 0, code, r.body});
        return resp;
      }
    }
    if (r.method == "POST" && r.url == std::string(BASE_URL) + "/api/discovery") {
      resp.code = discoveryPost(r, resp.body);
    } else if (r.method == "GET" && r.url.rfind(std::string(BASE_URL) + "/api/discovery/", 0) == 0) {
      resp.code = discoveryGet(r, resp.body);
    } else if (r.method == "POST" && r.url == ingestUrl) {
      resp.code = ingest(r, resp.body);
      uploads.push_back({r.atMs, lastReadingCount_, resp.code, r.body});
    } else {
      violation("unbekannte Anfrage " + r.method + " " + r.url);
      resp.code = 404;
      resp.body = "{\"status\":\"error\",\"error\":\"not_found\"}";
    }
    return resp;
  }

private:
  size_t lastReadingCount_ = 0;
  std::set<std::string> nonces_;
  std::set<std::pair<std::string, uint32_t>> stored_;

  void violation(const std::string &what) { violations.push_back(what); }

  void checkTransport(const sim::HttpRequest &r) {
    if (!r.tls) violation("ohne TLS: " + r.url);
    if (r.tls && (!r.caBundle || r.insecure)) violation("TLS ohne Zertifikatsprüfung: " + r.url);
    if (r.userAgent.rfind("pastler-daq/", 0) != 0) violation("User-Agent fehlt: " + r.userAgent);
    if (r.header("Accept") != "application/json") violation("Accept fehlt");
    if (r.method == "POST" && r.contentType != "application/json") violation("Content-Type fehlt");
  }

  static bool validKey(const char *k) {
    return k && std::regex_match(k, std::regex("^[A-Za-z0-9_.:-]{1,32}$"));
  }

  bool checkSensors(JsonArrayConst list, const char *where) {
    bool ok = true;
    for (JsonObjectConst s : list) {
      const char *key = s["key"], *type = s["type"], *unit = s["unit"];
      if (!validKey(key) || !type || !*type || !unit || !*unit) {
        violation(std::string(where) + ": Sensorbeschreibung unvollständig");
        ok = false;
        continue;
      }
      sensorUnits[key] = unit;
      sensorTypes[key] = type;
    }
    return ok;
  }

  std::string approvedBody() const {
    return "{\"status\":\"approved\",\"gateway_id\":\"" + gatewayId + "\",\"secret\":\"" + secret +
           "\",\"ingest_url\":\"" + ingestUrl + "\",\"interval_s\":" + std::to_string(intervalS) + "}";
  }

  int discoveryPost(const sim::HttpRequest &r, std::string &out) {
    discoveryPosts++;
    JsonDocument d;
    if (deserializeJson(d, r.body)) { violation("discovery: kein JSON"); out = "{\"status\":\"error\",\"error\":\"invalid_json\"}"; return 400; }
    const char *dev = d["device_id"], *m = d["mac"], *tok = d["claim_token"], *fw = d["firmware"];
    if (!dev || !std::regex_match(dev, std::regex("^[a-z0-9-]{1,32}$"))) {
      violation("discovery: device_id ungültig"); out = "{\"status\":\"error\",\"error\":\"invalid_device_id\"}"; return 422;
    }
    if (!m || !std::regex_match(m, std::regex("^([0-9A-F]{2}:){5}[0-9A-F]{2}$"))) violation("discovery: mac ungültig");
    if (!tok || !std::regex_match(tok, std::regex("^[A-Za-z0-9_-]{43}$"))) violation("discovery: claim_token ungültig");
    if (!fw || !*fw) violation("discovery: firmware fehlt");
    if (d["sensors"].size() > 64) violation("discovery: mehr als 64 Sensoren");
    checkSensors(d["sensors"].as<JsonArrayConst>(), "discovery");
    if (rejected) { out = "{\"status\":\"rejected\"}"; return 410; }
    deviceId   = dev;
    mac        = m ? m : "";
    claimToken = tok ? tok : "";
    firmware   = fw ? fw : "";
    forgotten  = false;
    if (approved) { out = approvedBody(); return 200; }
    out = "{\"status\":\"pending\",\"retry_after\":" + std::to_string(retryAfterS) + "}";
    return 202;
  }

  int discoveryGet(const sim::HttpRequest &r, std::string &out) {
    discoveryPolls++;
    const std::string name = r.url.substr(std::string(BASE_URL).size() + strlen("/api/discovery/"));
    if (r.header("X-Claim-Token").empty()) violation("discovery GET ohne X-Claim-Token");
    if (rejected) { out = "{\"status\":\"rejected\"}"; return 410; }
    if (forgotten || name != deviceId || r.header("X-Claim-Token") != claimToken) {
      out = "{\"status\":\"unknown\"}";
      return 410;
    }
    if (approved) { out = approvedBody(); return 200; }
    out = "{\"status\":\"pending\",\"retry_after\":" + std::to_string(retryAfterS) + "}";
    return 202;
  }

  int ingest(const sim::HttpRequest &r, std::string &out) {
    lastReadingCount_ = 0;
    const auto error = [&](int code, const char *err) {
      out = std::string("{\"status\":\"error\",\"error\":\"") + err + "\"}";
      return code;
    };
    // Rate-Limit: höchstens 30 Uploads in 10 Minuten
    size_t recent = 0;
    for (const Upload &u : uploads) recent += r.atMs - u.atMs < 600000;
    if (recent >= 30) { violation("Rate-Limit überschritten (30 Uploads in 10 Minuten)"); return error(429, "rate_limited"); }

    const std::string gw = r.header("X-Gateway-Id"), ts = r.header("X-Timestamp");
    const std::string nonce = r.header("X-Nonce"), sig = r.header("X-Signature");
    if (gw.empty() || ts.empty() || nonce.empty() || sig.empty()) { violation("ingest: Header fehlen"); return error(400, "invalid_headers"); }
    if (!std::regex_match(nonce, std::regex("^[A-Za-z0-9_-]{16,64}$"))) { violation("ingest: Nonce-Format"); return error(400, "invalid_headers"); }
    if (gw != gatewayId || !approved) return error(401, "unauthorized");
    const long long skew = std::stoll(ts) - static_cast<long long>(sim::wallClock());
    if (skew > 300 || skew < -300) return error(401, "clock_skew");
    if (sim::hmacSha256Hex(secret, ts + "\n" + nonce + "\n" + r.body) != sig) return error(401, "unauthorized");
    if (!nonces_.insert(nonce).second) { violation("ingest: Nonce wiederholt"); return error(409, "replay"); }

    JsonDocument d;
    if (deserializeJson(d, r.body)) { violation("ingest: kein JSON"); return error(422, "invalid_json"); }
    if (std::string(d["gateway_id"] | "") != gatewayId) { violation("ingest: gateway_id passt nicht zum Header"); return error(422, "gateway_mismatch"); }
    JsonArrayConst list = d["readings"].as<JsonArrayConst>();
    if (list.isNull() || list.size() == 0) { violation("ingest: readings fehlt/leer"); return error(422, "invalid_payload"); }
    if (list.size() > 500) { violation("ingest: mehr als 500 Werte"); return error(422, "too_many_readings"); }
    if (!d["sensors"].isNull()) checkSensors(d["sensors"].as<JsonArrayConst>(), "ingest");
    if (d["diagnostics"].is<JsonObjectConst>()) lastDiagnostics.set(d["diagnostics"]);
    else violation("ingest: diagnostics fehlt");

    int accepted = 0, duplicates = 0, index = 0;
    std::string rejectedList;
    const uint32_t now = static_cast<uint32_t>(sim::wallClock());
    for (JsonObjectConst v : list) {
      const char *id = v["meter_id"], *unit = v["unit"];
      const uint32_t at = v["measured_at"] | 0u;
      const char *reason = nullptr;
      if (!id || !unit || !v["value"].is<double>() || !v["measured_at"].is<uint32_t>()) {
        violation("ingest: Wert unvollständig");
        reason = "invalid_entry";
      } else if (at < 1577836800u || at > now + 300) {
        violation("ingest: measured_at außerhalb 2020..jetzt+5min");
        reason = "invalid_time";
      } else if (!sensorUnits.count(id)) {
        violation(std::string("ingest: Wert für nie beschriebenen Sensor ") + id);
        reason = "unknown_meter";
      } else if (sensorUnits[id] != unit) {
        violation(std::string("ingest: Einheit passt nicht zu ") + id);
        reason = "unit_mismatch";
      } else if (!assignAll || unassigned.count(id)) {
        reason = "sensor_unassigned";
      }
      if (reason) {
        if (!rejectedList.empty()) rejectedList += ",";
        rejectedList += "{\"index\":" + std::to_string(index) + ",\"meter_id\":\"" + (id ? id : "") +
                        "\",\"reason\":\"" + reason + "\"}";
      } else if (!stored_.insert({id, at}).second) {
        duplicates++;
      } else {
        // Rohtext der Zahl aus dem Body, so wie ihn der Server speichert
        std::string text;
        serializeJson(v["value"], text);
        readings.push_back({id, unit, text, at, v["value"].as<double>()});
        accepted++;
      }
      index++;
    }
    lastReadingCount_ = list.size();
    out = "{\"status\":\"ok\",\"accepted\":" + std::to_string(accepted) + ",\"duplicates\":" +
          std::to_string(duplicates) + ",\"rejected\":[" + rejectedList + "]}";
    return 200;
  }
};

}  // namespace elsim
