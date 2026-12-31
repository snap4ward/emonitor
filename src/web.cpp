#include "web.h"

#include <Arduino.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_http_server.h>
#include <sys/time.h>

#include <mutex>

#include "logger.h"
#include "ui.h"

extern const uint8_t pageStart[] asm("_binary_src_index_html_start");
extern const uint8_t pageEnd[] asm("_binary_src_index_html_end");

namespace {
constexpr uint32_t JOIN_TIMEOUT_MS = 30000;   // then offer the setup network
constexpr uint32_t REJOIN_EVERY_MS = 60000;
constexpr uint32_t AP_LINGER_MS = 60000;      // time to read the new address
constexpr uint32_t MAX_CHART_POINTS = 600;

httpd_handle_t server = nullptr;
DNSServer dns;
Preferences prefs;
String ssid, pass, apPass;
bool apOn = false, wasConnected = false, joining = false;
uint32_t joinStarted = 0, lostAt = 0, connectedAt = 0;

// Shared between the Wi-Fi task, the web server's task and the screen.
struct Shared {
  bool setup = false, connected = false, joining = false;
  String ssid, ip;
  bool change = false;  // the web page asked to join another network
  String newSsid, newPass;
};
std::mutex sharedMux;
Shared shared;
Shared snapshot() {
  std::lock_guard<std::mutex> l(sharedMux);
  return shared;
}

// ---------- Wi-Fi ----------

bool connected() { return WiFi.status() == WL_CONNECTED; }

void join() {
  if (ssid.isEmpty()) return;
  WiFi.disconnect();
  WiFi.begin(ssid.c_str(), pass.c_str());
  joining = true;
  joinStarted = millis();
}

void startAp() {
  if (apOn) return;
  WiFi.setAutoReconnect(false);  // constant retries would drop setup clients
  WiFi.mode(WIFI_AP_STA);
  bool ok = WiFi.softAP(SETUP_AP_NAME, apPass.c_str());
  Serial.printf("setup network %s: %s\n", SETUP_AP_NAME, ok ? "on" : "FAILED");
  dns.start(53, "*", WiFi.softAPIP());
  apOn = true;
}

void stopAp() {
  dns.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  apOn = false;
}

void applyChange() {
  {
    std::lock_guard<std::mutex> l(sharedMux);
    if (!shared.change) return;
    shared.change = false;
    ssid = shared.newSsid;
    pass = shared.newPass;
  }
  prefs.putString("ssid", ssid);
  prefs.putString("pass", pass);
  delay(300);  // let the reply out before the radio changes channel
  startAp();   // stay reachable while trying the new network
  wasConnected = false;
  join();
}

void wifiLoop() {
  applyChange();
  uint32_t now = millis();
  bool up = connected();
  if (up && !wasConnected) {
    joining = false;
    connectedAt = now;
    configTime(0, 0, "pool.ntp.org", "time.google.com");
    MDNS.end();
    if (MDNS.begin(HOSTNAME)) MDNS.addService("http", "tcp", 80);
  }
  if (!up && wasConnected) lostAt = now;
  wasConnected = up;

  if (joining && now - joinStarted > JOIN_TIMEOUT_MS) {
    joining = false;
    lostAt = now;
    if (apOn) WiFi.disconnect();  // stop hunting so the setup network is steady
  }
  if (up) {
    if (apOn && now - connectedAt > AP_LINGER_MS) stopAp();
  } else if (!joining) {
    if (!apOn && (ssid.isEmpty() || now - lostAt > JOIN_TIMEOUT_MS || !connectedAt)) startAp();
    if (now - lostAt > REJOIN_EVERY_MS && WiFi.softAPgetStationNum() == 0) join();
  }
  if (apOn) dns.processNextRequest();

  std::lock_guard<std::mutex> l(sharedMux);
  shared.setup = apOn;
  shared.connected = up;
  shared.joining = joining;
  shared.ssid = ssid;
  shared.ip = up ? WiFi.localIP().toString() : String();
}

// ---------- Requests ----------

String jsonString(const String& s) {
  String o = "\"";
  for (char c : s) {
    if (c == '"' || c == '\\') { o += '\\'; o += c; }
    else if (uint8_t(c) < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
    else o += c;
  }
  return o + "\"";
}

String tenths(int v) { char b[12]; formatTenths(b, sizeof b, v); return b; }

// One request at a time: esp_http_server runs every handler in its own task.
// (Arduino's WebServer is not used because the spare connections that browsers
// open make it stall for seconds.)
httpd_req_t* req = nullptr;
String args;  // query string, or the body of a POST

int hexValue(char c) { return isdigit(c) ? c - '0' : (c | 32) - 'a' + 10; }

String arg(const char* name) {
  String key = String(name) + "=";
  int at = args.startsWith(key) ? 0 : args.indexOf("&" + key) + 1;
  if (!at && !args.startsWith(key)) return String();
  String v;
  for (size_t i = at + key.length(); i < args.length() && args[i] != '&'; i++) {
    char c = args[i];
    if (c == '+') c = ' ';
    else if (c == '%' && i + 2 < args.length() && isxdigit(args[i + 1]) && isxdigit(args[i + 2])) {
      c = hexValue(args[i + 1]) << 4 | hexValue(args[i + 2]);
      i += 2;
    }
    v += c;
  }
  return v;
}

void sendJson(const String& body, const char* status = "200 OK") {
  httpd_resp_set_status(req, status);
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  httpd_resp_send(req, body.c_str(), body.length());
}

void fail(const char* status, const char* msg) {
  sendJson(String("{\"error\":") + jsonString(msg) + "}", status);
}

// Sends a long reply in pieces and gives up if the browser goes away.
class Stream {
 public:
  void begin(const char* type) {
    httpd_resp_set_type(req, type);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    len_ = 0;
    ok_ = true;
  }
  void add(const char* s, size_t n) {
    if (len_ + n > sizeof buf_) flush();
    memcpy(buf_ + len_, s, n);
    len_ += n;
  }
  bool alive() const { return ok_; }
  void end() {
    flush();
    if (ok_) httpd_resp_send_chunk(req, nullptr, 0);
  }

 private:
  void flush() {
    if (len_ && ok_) ok_ = httpd_resp_send_chunk(req, buf_, len_) == ESP_OK;
    len_ = 0;
  }
  char buf_[1400];
  size_t len_ = 0;
  bool ok_ = true;
};
Stream out;

// Calls fn(record) for each good record until it returns false.
template <typename F>
void eachRecord(uint32_t id, uint32_t limit, F fn) {
  File f = logger::openRun(id);
  if (!f) return;
  Record buf[64];
  while (limit) {
    size_t got = f.read((uint8_t*)buf, std::min<size_t>(sizeof buf, limit * sizeof(Record)));
    size_t n = got / sizeof(Record);
    if (!n) break;
    for (size_t i = 0; i < n; i++)
      if (buf[i].valid() && !fn(buf[i])) return;
    limit -= n;
  }
}

void handleStatus() {
  LoggerState s = logger::state();
  Shared w = snapshot();
  String j = "{\"temp\":";
  j += hasTemp(s.reading.status) ? tenths(s.reading.tenths) : String("null");
  j += ",\"status\":\"" + String(statusName(s.reading.status)) + "\"";
  j += ",\"min\":" + String(MIN_TEMP_C) + ",\"max\":" + String(MAX_TEMP_C);
  j += ",\"interval\":" + String(LOG_INTERVAL_S);
  j += ",\"logging\":" + String(s.logging ? "true" : "false");
  j += ",\"run\":" + String(s.runId) + ",\"count\":" + String(s.count);
  j += ",\"elapsed\":" + String(s.elapsed);
  Calibration cal = logger::calibration();
  j += ",\"cal\":[";
  for (uint32_t i = 0; i < cal.count; i++)
    j += String(i ? "," : "") + "[" + String(cal.p[i].raw, 1) + "," + String(cal.p[i].actual, 1) + "]";
  j += "]";
  j += ",\"clock\":" + String(logger::clockValid() ? "true" : "false");
  j += ",\"storage\":{\"used\":" + String(s.usedBytes) + ",\"total\":" + String(s.totalBytes);
  j += ",\"full\":" + String(s.storageFull ? "true" : "false");
  j += ",\"error\":" + String(s.storageError ? "true" : "false") + "}";
  j += ",\"wifi\":{\"connected\":" + String(w.connected ? "true" : "false");
  j += ",\"joining\":" + String(w.joining ? "true" : "false");
  j += ",\"setup\":" + String(w.setup ? "true" : "false");
  j += ",\"ssid\":" + jsonString(w.ssid);
  j += ",\"ip\":\"" + w.ip + "\"}}";
  sendJson(j);
}

void handleRuns() {
  String j = "[";
  for (auto& r : logger::runs()) {
    if (j.length() > 1) j += ",";
    j += "{\"id\":" + String(r.id) + ",\"start\":" + String(r.startEpoch);
    j += ",\"count\":" + String(r.count) + ",\"active\":" + (r.active ? "true" : "false") + "}";
  }
  sendJson(j + "]");
}

bool findRun(RunInfo& r) {
  if (logger::runInfo(arg("run").toInt(), r)) return true;
  fail("404 Not Found", "no such run");
  return false;
}

// {"points":[[seconds, low, high, average], ...]}; the last three are null in a gap.
void handleData() {
  RunInfo r;
  if (!findRun(r)) return;
  out.begin("application/json");
  char b[80];
  int n = snprintf(b, sizeof b, "{\"id\":%lu,\"start\":%lu,\"count\":%lu,\"points\":[",
                   (unsigned long)r.id, (unsigned long)r.startEpoch, (unsigned long)r.count);
  out.add(b, n);
  Downsampler d(r.count, MAX_CHART_POINTS);
  bool first = true;
  auto emit = [&] {
    int k = d.gap ? snprintf(b, sizeof b, "%s[%lu,null,null,null]", first ? "" : ",", (unsigned long)d.t)
                  : snprintf(b, sizeof b, "%s[%lu,%s,%s,%s]", first ? "" : ",", (unsigned long)d.t,
                             tenths(d.lo).c_str(), tenths(d.hi).c_str(), tenths(d.avg).c_str());
    first = false;
    out.add(b, k);
  };
  eachRecord(r.id, r.count, [&](const Record& rec) {
    if (d.add(rec)) emit();
    return out.alive();
  });
  if (d.finish()) emit();
  out.add("]}", 2);
  out.end();
}

void handleCsv() {
  RunInfo r;
  if (!findRun(r)) return;
  int tz = constrain(arg("tz").toInt(), -14 * 60, 14 * 60);
  char b[128], name[96], stamp[24] = "";
  if (r.startEpoch) formatTime(stamp, sizeof stamp, int64_t(r.startEpoch) + tz * 60, "-%Y%m%d-%H%M");
  snprintf(name, sizeof name, "attachment; filename=\"temperature-run%lu%s.csv\"", (unsigned long)r.id, stamp);
  out.begin("text/csv");
  httpd_resp_set_hdr(req, "Content-Disposition", name);
  out.add(CSV_HEADER, strlen(CSV_HEADER));
  eachRecord(r.id, r.count, [&](const Record& rec) {
    out.add(b, formatCsv(b, sizeof b, rec, r.startEpoch, tz));
    return out.alive();
  });
  out.end();
}

void handleLogging() {
  if (arg("on") == "1") {
    if (!logger::start()) return fail("507 Insufficient Storage", "Storage is full or not working. Delete old runs first.");
  } else {
    logger::stop();
  }
  handleStatus();
}

void handleCalibrate() {
  if (arg("clear") == "1") {
    logger::clearCalibration();
  } else {
    char* end;
    String a = arg("actual");
    float t = strtof(a.c_str(), &end);
    if (a.isEmpty() || *end || !isfinite(t)) return fail("400 Bad Request", "Enter the temperature as a number.");
    if (const char* e = logger::calibrate(t)) return fail("409 Conflict", e);
  }
  handleStatus();
}

void handleDelete() {
  if (!logger::removeRun(arg("run").toInt()))
    return fail("409 Conflict", "That run is missing or still recording.");
  sendJson("{}");
}

// Lets the browser set the clock when there is no internet time.
void handleTime() {
  long t = arg("epoch").toInt();
  if (!logger::clockValid() && t > 1700000000) {
    timeval tv{t, 0};
    settimeofday(&tv, nullptr);
  }
  sendJson("{}");
}

void handleScan() {
  int n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING) return sendJson("{\"scanning\":true}");
  if (n < 0) {
    WiFi.scanNetworks(true);
    return sendJson("{\"scanning\":true}");
  }
  String j = "{\"networks\":[";
  for (int i = 0; i < n; i++) {
    if (i) j += ",";
    j += jsonString(WiFi.SSID(i));
  }
  WiFi.scanDelete();
  sendJson(j + "]}");
}

void handleWifi() {
  String s = arg("ssid"), p = arg("pass");
  if (s.isEmpty() || s.length() > 32 || p.length() > 63 || (p.length() && p.length() < 8))
    return fail("400 Bad Request", "Enter a network name, and a password of 8 to 63 characters.");
  {
    std::lock_guard<std::mutex> l(sharedMux);
    shared.newSsid = s;
    shared.newPass = p;
    shared.change = true;
  }
  sendJson("{}");
}

void handlePage() {
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
  httpd_resp_send(req, (const char*)pageStart, pageEnd - pageStart - 1);
}

using Handler = void (*)();

esp_err_t dispatch(httpd_req_t* r) {
  req = r;
  args = "";
  if (r->method == HTTP_POST) {
    // Browsers won't let another website send this header, so a page elsewhere
    // can't start, stop or delete anything.
    if (!httpd_req_get_hdr_value_len(r, "X-Logger")) {
      fail("403 Forbidden", "missing X-Logger header");
      return ESP_OK;
    }
    if (r->content_len > 512) return ESP_FAIL;
    char body[513];
    size_t got = 0;
    while (got < r->content_len) {
      int n = httpd_req_recv(r, body + got, r->content_len - got);
      if (n <= 0) return ESP_FAIL;
      got += n;
    }
    body[got] = 0;
    args = body;
  } else {
    char q[128];
    if (httpd_req_get_url_query_str(r, q, sizeof q) == ESP_OK) args = q;
  }
  reinterpret_cast<Handler>(r->user_ctx)();
  return ESP_OK;
}

// Phones probe a known address after joining; the redirect opens our page.
esp_err_t handleOther(httpd_req_t* r, httpd_err_code_t) {
  if (snapshot().setup) {
    httpd_resp_set_status(r, "302 Found");
    httpd_resp_set_hdr(r, "Location", "http://192.168.4.1/");
    httpd_resp_send(r, nullptr, 0);
  } else {
    httpd_resp_set_status(r, "404 Not Found");
    httpd_resp_sendstr(r, "not found");
  }
  return ESP_OK;
}

void startServer() {
  httpd_config_t c = HTTPD_DEFAULT_CONFIG();
  c.stack_size = 10240;
  c.max_uri_handlers = 16;
  c.lru_purge_enable = true;  // drop the oldest idle connection when full
  if (httpd_start(&server, &c) != ESP_OK) return;
  auto on = [](const char* path, httpd_method_t method, Handler h) {
    httpd_uri_t u = {};
    u.uri = path;
    u.method = method;
    u.handler = dispatch;
    u.user_ctx = reinterpret_cast<void*>(h);
    httpd_register_uri_handler(server, &u);
  };
  on("/", HTTP_GET, handlePage);
  on("/api/status", HTTP_GET, handleStatus);
  on("/api/runs", HTTP_GET, handleRuns);
  on("/api/data", HTTP_GET, handleData);
  on("/api/csv", HTTP_GET, handleCsv);
  on("/api/scan", HTTP_GET, handleScan);
  on("/api/logging", HTTP_POST, handleLogging);
  on("/api/calibrate", HTTP_POST, handleCalibrate);
  on("/api/delete", HTTP_POST, handleDelete);
  on("/api/time", HTTP_POST, handleTime);
  on("/api/wifi", HTTP_POST, handleWifi);
  httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, handleOther);
}

void task(void*) {
  WiFi.persistent(false);
  WiFi.setHostname(HOSTNAME);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  join();

  startServer();
  for (;;) {
    wifiLoop();
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}
}  // namespace

namespace web {
void begin() {
  prefs.begin("wifi");
  ssid = prefs.getString("ssid", "");
  pass = prefs.getString("pass", "");
  apPass = prefs.getString("apPass", "");
  if (apPass.length() != 8) {
    apPass = String(10000000 + esp_random() % 90000000);
    prefs.putString("apPass", apPass);
  }
  shared.ssid = ssid;
  shared.setup = ssid.isEmpty();
  xTaskCreatePinnedToCore(task, "wifi", 6144, nullptr, 1, nullptr, 0);
}

void fillUi(UiState& s) {
  Shared w = snapshot();
  s.setupMode = w.setup;
  s.wifiConnected = w.connected;
  strlcpy(s.ssid, w.ssid.c_str(), sizeof s.ssid);
  strlcpy(s.ip, w.ip.c_str(), sizeof s.ip);
  strlcpy(s.apPass, apPass.c_str(), sizeof s.apPass);
}
}  // namespace web
