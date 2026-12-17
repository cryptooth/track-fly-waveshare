// WiFi (setup portal + home network), web UI, firmware update, mDNS, clock.
#include <esp_wifi.h>
#include <nvs_flash.h>
#include "web_html.h"

extern Settings cfg;
extern Preferences prefs;
extern WebServer server;
extern DNSServer dnsServer;

#define AP_PASS "trackfly"
#define CONNECT_TIMEOUT_MS 20000

enum NetMode { NET_IDLE, NET_CONNECTING, NET_STA, NET_AP };
static NetMode netMode = NET_IDLE;
static char apSsid[24];
static bool apTrying = false;    // a short retry of the saved network from the setup portal
static String savedSsid, savedPass;
static uint32_t connectStart = 0, showMainAt = 0, lastRetry = 0;
// The access point we were on before deep sleep: joining it directly (channel + BSSID)
// skips the scan and saves a couple of seconds after a wake.
RTC_DATA_ATTR static uint8_t rtcBssid[6];
RTC_DATA_ATTR static int32_t rtcChannel = 0;
static bool fastJoin = false;

bool wifiReady() { return netMode == NET_STA && WiFi.status() == WL_CONNECTED; }

static String sanitizeHost(String s) {
  s.toLowerCase();
  String o;
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') o += c;
  }
  while (o.startsWith("-")) o.remove(0, 1);
  while (o.endsWith("-")) o.remove(o.length() - 1);
  if (!o.length()) o = "track-fly-" + macSuffix();
  return o.substring(0, 31);
}

// A region's POSIX TZ string (daylight saving switches by itself), else the fixed offset.
static void applyClock() {
  if (cfg.tzp.length()) configTzTime(cfg.tzp.c_str(), "pool.ntp.org", "time.google.com");
  else configTime(cfg.tz, 0, "pool.ntp.org", "time.google.com");
}

// POSIX TZ from the web page: letters, digits, <>+-,./: only, at most 64 characters.
static String cleanTz(String p) {
  p.trim();
  if (p.length() > 64) return "";
  for (size_t i = 0; i < p.length(); i++)
    if (!isalnum((unsigned char)p[i]) && !strchr("<>+-,./:", p[i])) return "";
  return p;
}

static void startMdns() {
  MDNS.end();
  if (MDNS.begin(cfg.name.c_str())) MDNS.addService("http", "tcp", 80);
}

// ---------------- Modes ----------------
static void beginConnect() {
  netMode = NET_CONNECTING;
  connectStart = millis();
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(cfg.name.c_str());
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  fastJoin = sleepWake && rtcChannel > 0;
  if (fastJoin) WiFi.begin(savedSsid.c_str(), savedPass.c_str(), rtcChannel, rtcBssid);
  else WiFi.begin(savedSsid.c_str(), savedPass.c_str());
  if (!sleepWake) uiShowMessage("Connecting", savedSsid.c_str());
}

static void onConnected() {
  netMode = NET_STA;
  apTrying = false;
  WiFi.setAutoReconnect(true);
  dnsServer.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  startMdns();
  applyClock();
  rtcChannel = WiFi.channel();
  memcpy(rtcBssid, WiFi.BSSID(), 6);
  if (sleepWake) {
    showMainAt = 0;              // already on the main screen
  } else {
    String line = cfg.name + ".local\n" + WiFi.localIP().toString();
    uiShowMessage("Connected", line.c_str());
    showMainAt = millis() + 4000;
  }
  feedKick();
  bleConnected();                  // set up over Bluetooth: tell the Mac, then restart without it
  Serial.println("WiFi OK " + WiFi.localIP().toString());
}

void startSetupPortal(const char *why) {
  netMode = NET_AP;
  // Stop looking for the saved network. With auto-reconnect on, the radio keeps hopping
  // channels to find it, and the setup network then drops out or never shows on a phone.
  WiFi.setAutoReconnect(false);
  WiFi.disconnect(false);          // drop the home network while the portal is open
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(apSsid, AP_PASS);
  dnsServer.start(53, "*", WiFi.softAPIP());
  lastRetry = millis();
  String line = String("Join ") + apSsid + "  \xC2\xB7  password " AP_PASS "  \xC2\xB7  then open 192.168.4.1"
                "\nOr let Track Fly on your Mac set it up.";
  String qr = String("WIFI:T:WPA;S:") + apSsid + ";P:" AP_PASS ";;";
  uiShowMessage(why, line.c_str(), qr.c_str());
  bleSetupPortal(why);             // and the same over Bluetooth, for Track Fly on a Mac
  Serial.printf("Setup portal %s\n", apSsid);
}

// ---------------- Web handlers ----------------
static bool requireAuth() {
  if (netMode == NET_AP || cfg.webPass.length() == 0) return true;
  if (server.authenticate("admin", cfg.webPass.c_str())) return true;
  server.requestAuthentication();
  return false;
}

static void handleRoot() {
  Serial.println("GET /");
  if (!requireAuth()) return;
  String page = FPSTR(netMode == NET_AP ? SETUP_HTML : CONTROL_HTML);
  page.replace("__FW__", FW_VERSION);
  page.replace("__FEED__", feedSaved());
  server.send(200, "text/html; charset=utf-8", page);
}

static void handleScan() {
  Serial.println("GET /scan");
  int n = WiFi.scanNetworks(false, false);
  for (int t = 0; n <= 0 && t < 2; t++) { WiFi.scanDelete(); delay(300); n = WiFi.scanNetworks(false, false); }
  JsonDocument doc;
  JsonArray arr = doc.to<JsonArray>();
  for (int i = 0; i < n; i++) {
    JsonObject o = arr.add<JsonObject>();
    o["ssid"] = WiFi.SSID(i);
    o["rssi"] = WiFi.RSSI(i);
    o["lock"] = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
  }
  WiFi.scanDelete();
  String out; serializeJson(doc, out);
  server.send(200, "application/json", out);
}

void netSaveWifi(const String &ssid, const String &pass) {
  Serial.printf("Saving WiFi '%s'\n", ssid.c_str());
  prefs.begin("wifi", false);
  prefs.putString("ssid", ssid);
  prefs.putString("pass", pass);
  prefs.end();
  savedSsid = ssid; savedPass = pass;
  dnsServer.stop();
  WiFi.softAPdisconnect(true);
  beginConnect();
}

static void handleWifiSave() {
  String ssid = server.arg("ssid");
  Serial.printf("POST /wifi ssid='%s'\n", ssid.c_str());
  if (!ssid.length()) { server.send(400, "text/plain", "network name is empty"); return; }
  if (server.hasArg("feed") && server.arg("feed").length()) { feedChosen(server.arg("feed"), "", false); settingsSave(); }
  server.send(200, "text/plain", "OK");
  delay(300);
  netSaveWifi(ssid, server.arg("pass"));
}

static void handleState() {
  if (!requireAuth()) return;
  NowPlaying n; uint32_t rev;
  feedTake(n, rev);
  Target tg[12]; int tc = feedTargets(tg, 12);
  JsonDocument doc;
  doc["fw"] = FW_VERSION;
  doc["name"] = cfg.name;
  doc["mac"] = WiFi.macAddress();
  doc["ip"] = WiFi.localIP().toString();
  doc["ssid"] = WiFi.SSID();
  doc["rssi"] = WiFi.RSSI();
  doc["bat"] = batteryPct;
  doc["volts"] = batteryVolts;
  doc["charging"] = batteryCharging;
  doc["usb"] = usbPower;
  // diagnostics: memory left for WiFi + Bluetooth, why it last restarted
  doc["uptime"] = millis() / 1000;
  doc["reset"] = (int)esp_reset_reason();
  doc["heapInt"] = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  doc["heapIntMax"] = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  doc["heapIntMin"] = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
  doc["ble"] = bleActive();
  doc["feed"] = feedSaved();            // the primary's address
  doc["active"] = feedBase();           // the one read now (a backup while the primary is away)
  doc["primary"] = cfg.primary;
  doc["backup"] = feedBackupName();
  doc["searching"] = feedSearching();
  {
    TfFound fl[6]; int fc = feedFound(fl, 6);
    JsonArray fa = doc["found"].to<JsonArray>();   // Track Fly instances seen by the last search
    for (int k = 0; k < fc; k++) { JsonObject f = fa.add<JsonObject>(); f["name"] = fl[k].name; f["url"] = fl[k].base; }
  }
  doc["zone"] = cfg.zone;
  doc["source"] = cfg.source;
  doc["bright"] = cfg.bright;
  doc["rotate"] = cfg.rotate;
  doc["night"] = cfg.night;
  doc["nightFrom"] = cfg.nightFrom;
  doc["nightTo"] = cfg.nightTo;
  doc["nightMode"] = cfg.nightMode;
  doc["sleep"] = cfg.sleep;
  doc["sleepMin"] = cfg.sleepMin;
  doc["vu"] = cfg.vu;
  doc["bootSound"] = cfg.bootSnd;
  doc["oled"] = cfg.oled;
  doc["batStyle"] = cfg.batStyle;
  doc["art"] = cfg.art;
  doc["artTint"] = cfg.artTint;
  doc["vuActive"] = vuActive();          // microphone running right now
  doc["vuLevel"] = vuLevel();
  doc["tz"] = cfg.tz;
  doc["tzp"] = cfg.tzp;
  doc["speed"] = cfg.speed;
  doc["newsOn"] = cfg.newsOn;
  doc["newsUrl"] = cfg.newsUrl;
  doc["newsN"] = cfg.newsN;
  doc["newsStatus"] = newsStatus();
  doc["show"] = cfg.show;
  doc["hasPass"] = cfg.webPass.length() > 0;
  JsonArray s = doc["targets"].to<JsonArray>();   // the "Follow" menu, same list as on the device
  for (int i = 0; i < tc; i++) {
    if (!tg[i].source.length() && !tg[i].zone.length()) continue;   // "Auto" is added by the page
    JsonObject t = s.add<JsonObject>();
    t["label"] = tg[i].zone.length() ? "Roon \xC2\xB7 " + tg[i].zone : tg[i].label;
    t["source"] = tg[i].zone.length() ? String("") : tg[i].source;
    t["zone"] = tg[i].zone;
  }
  JsonObject o = doc["now"].to<JsonObject>();
  o["reachable"] = n.reachable;
  o["state"] = n.state;
  o["title"] = n.title;
  o["artist"] = n.artist;
  o["text"] = n.text;
  o["source"] = n.source;
  o["zone"] = n.zone;
  String out; serializeJson(doc, out);
  server.send(200, "application/json", out);
}

static void handleSettings() {
  if (!requireAuth()) return;
  if (server.hasArg("search")) { feedSearch(); server.send(200, "text/plain", "OK"); return; }
  if (server.hasArg("feed"))   feedChosen(server.arg("feed"), server.arg("primary"), server.hasArg("primary"));
  if (server.hasArg("zone"))   { cfg.zone = server.arg("zone"); cfg.zone.trim(); }
  if (server.hasArg("source")) cfg.source = server.arg("source");
  if (server.hasArg("bright")) { cfg.bright = constrain(server.arg("bright").toInt(), 0, 3); backlightApply(); }
  if (server.hasArg("rotate")) {
    cfg.rotate = constrain(server.arg("rotate").toInt(), 0, 2);
    bool f = cfg.rotate == 1;
    if (cfg.rotate != 2 && f != cfg.flip) { cfg.flip = f; hwApplyRotation(); }
  }
  if (server.hasArg("night"))     cfg.night = server.arg("night") == "1";
  if (server.hasArg("nightFrom")) cfg.nightFrom = constrain(server.arg("nightFrom").toInt(), 0, 1439);
  if (server.hasArg("nightTo"))   cfg.nightTo = constrain(server.arg("nightTo").toInt(), 0, 1439);
  if (server.hasArg("bltest")) { backlightTest(); server.send(200, "text/plain", "OK"); return; }
  if (server.hasArg("portal")) {   // open the setup portal like BOOT held 3 s (keeps the saved network)
    server.send(200, "text/plain", "OK"); delay(200); startSetupPortal("Setup mode"); return;
  }
  if (server.hasArg("sleep"))     cfg.sleep = server.arg("sleep") == "1";
  if (server.hasArg("sleepMin"))  cfg.sleepMin = constrain(server.arg("sleepMin").toInt(), 1, 120);
  if (server.hasArg("vu"))        cfg.vu = server.arg("vu") == "1";
  if (server.hasArg("bootSound")) cfg.bootSnd = server.arg("bootSound") == "1";
  if (server.hasArg("chime"))     { bootChime(); server.send(200, "text/plain", "OK"); return; }
  if (server.hasArg("oled"))      { cfg.oled = constrain(server.arg("oled").toInt(), 0, 3); uiApplyTheme(); }
  if (server.hasArg("batStyle"))  cfg.batStyle = constrain(server.arg("batStyle").toInt(), 0, 1);
  if (server.hasArg("art"))       { cfg.art = server.arg("art") == "1"; feedKick(); }
  if (server.hasArg("artTint"))   { cfg.artTint = server.arg("artTint") == "1"; artRetint(); }
  if (server.hasArg("nightMode")) cfg.nightMode = constrain(server.arg("nightMode").toInt(), 0, 1);
  if (server.hasArg("tz"))  cfg.tz = constrain(server.arg("tz").toInt(), -43200, 50400);
  if (server.hasArg("tzp")) cfg.tzp = cleanTz(server.arg("tzp"));   // empty: the fixed offset tz
  if (server.hasArg("tz") || server.hasArg("tzp")) applyClock();
  if (server.hasArg("name")) {
    String nm = sanitizeHost(server.arg("name"));
    if (nm != cfg.name) { cfg.name = nm; startMdns(); }
  }
  if (server.hasArg("newsUrl")) {
    String u = server.arg("newsUrl"); u.trim();
    if (u.length() && !u.startsWith("http://") && !u.startsWith("https://")) u = "https://" + u;
    cfg.newsUrl = u.substring(0, 300);
  }
  if (server.hasArg("newsOn")) cfg.newsOn = server.arg("newsOn") == "1" && cfg.newsUrl.length();
  if (server.hasArg("newsN"))  cfg.newsN = constrain(server.arg("newsN").toInt(), 1, 30);
  if (server.hasArg("newsOn") || server.hasArg("newsUrl")) newsRefresh();
  if (server.hasArg("speed")) cfg.speed = constrain(server.arg("speed").toInt(), 0, 3);
  if (server.hasArg("show"))  cfg.show = (uint16_t)server.arg("show").toInt();
  uiApplySettings();
  if (server.hasArg("wpass") && server.arg("wpass").length()) cfg.webPass = server.arg("wpass");
  if (server.hasArg("nopass")) cfg.webPass = "";
  settingsSave();
  feedKick();
  server.send(200, "text/plain", "OK");
}

static void handleForget() {
  if (!requireAuth()) return;
  prefs.begin("wifi", false); prefs.clear(); prefs.end();
  server.send(200, "text/plain", "OK");
  delay(400);
  ESP.restart();
}

static void handleFactory() {
  if (!requireAuth()) return;
  server.send(200, "text/plain", "OK");
  delay(400);
  // Everything, like "erase" in the browser installer: our settings, the saved network
  // and what the WiFi driver remembers on its own (it would join the old network again).
  WiFi.disconnect(true, true);
  nvs_flash_erase();
  ESP.restart();
}

// Firmware upload (multipart field "fw")
static bool fwAuth = false;
static String fwErr;
static uint32_t fwLastData = 0;   // last piece of an update that arrived; 0 = no update running
static int fwShownPct = -1;

// The upload stopped (Mac asleep, WiFi dropped): back to the normal screen, the running
// version stays. Without this the screen kept "Updating" until someone pulled the power.
static void fwGiveUp(const char *why) {
  if (Update.isRunning()) Update.abort();
  fwErr = why; fwLastData = 0; fwShownPct = -1;
  uiShowMain();
  uiToast("Update stopped, try again", 6000);
}

static void handleUpdateUpload() {
  HTTPUpload &up = server.upload();
  if (up.status == UPLOAD_FILE_START) {
    fwErr = "";
    fwAuth = netMode == NET_AP || cfg.webPass.length() == 0 || server.authenticate("admin", cfg.webPass.c_str());
    if (!fwAuth) { fwErr = "not authorized"; return; }
    uiShowMessage("Updating", "Do not switch off");
    lv_refr_now(NULL);
    fwLastData = millis(); fwShownPct = -1;
    if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) fwErr = Update.errorString();
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (!fwAuth || fwErr.length()) return;
    if (up.totalSize == 0 && up.currentSize > 0 && up.buf[0] != 0xE9) {
      fwErr = "not an ESP32 firmware file"; Update.abort(); return;
    }
    if (Update.write(up.buf, up.currentSize) != up.currentSize) fwErr = Update.errorString();
    fwLastData = millis();
    size_t total = server.clientContentLength();
    int pct = total > 0 ? (int)((up.totalSize + up.currentSize) * 100 / total) : -1;
    if (pct >= 0 && pct / 5 != fwShownPct / 5) {      // a step every 5 %
      fwShownPct = pct;
      String line = "Do not switch off  \xC2\xB7  " + String(min(pct, 100)) + "%";
      uiShowMessage("Updating", line.c_str());
      lv_refr_now(NULL);
    }
  } else if (up.status == UPLOAD_FILE_END) {
    if (!fwAuth || fwErr.length()) return;
    if (!Update.end(true)) fwErr = Update.errorString();
    fwLastData = 0;
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    fwGiveUp("upload aborted");
  }
}

static void handleUpdateDone() {
  if (!fwAuth) { server.requestAuthentication(); return; }
  if (fwErr.length() || !Update.isFinished()) {
    server.send(500, "text/plain", fwErr.length() ? fwErr : String("incomplete"));
    if (fwLastData) fwGiveUp("incomplete"); else uiShowMain();
    return;
  }
  server.send(200, "text/plain", "OK");
  uiShowMessage("Updated", "Restarting");
  lv_refr_now(NULL);
  delay(600);
  ESP.restart();
}

static void handleNotFound() {
  if (netMode == NET_AP) {   // captive portal: send everything to the setup page
    server.sendHeader("Location", "http://192.168.4.1/", true);
    server.send(302, "text/plain", "");
  } else {
    server.send(404, "text/plain", "not found");
  }
}

// ---------------- Public ----------------
void netBegin() {
  String sfx = macSuffix(); sfx.toUpperCase();
  snprintf(apSsid, sizeof(apSsid), "TRACK-FLY-%s", sfx.c_str());   // same 4 digits as the .local name
  prefs.begin("wifi", true);
  savedSsid = prefs.getString("ssid", "");
  savedPass = prefs.getString("pass", "");
  prefs.end();

  WiFi.mode(WIFI_STA);   // starts the network stack; the web server needs it
  if (!savedSsid.length()) {
    // Nothing saved by us yet: reuse the network the ESP32 itself remembers
    // (e.g. from an earlier firmware on this device).
    wifi_config_t wc;
    if (esp_wifi_get_config(WIFI_IF_STA, &wc) == ESP_OK && wc.sta.ssid[0]) {
      savedSsid = String((const char *)wc.sta.ssid);
      savedPass = String((const char *)wc.sta.password);
      Serial.println("Using stored WiFi " + savedSsid);
    }
  }
  server.on("/", HTTP_GET, handleRoot);
  server.on("/scan", HTTP_GET, handleScan);
  server.on("/wifi", HTTP_POST, handleWifiSave);
  server.on("/api/state", HTTP_GET, handleState);
  server.on("/api/settings", HTTP_POST, handleSettings);
  server.on("/forget", HTTP_POST, handleForget);
  server.on("/factory", HTTP_POST, handleFactory);
  server.on("/update", HTTP_POST, handleUpdateDone, handleUpdateUpload);
  server.onNotFound(handleNotFound);
  server.begin();

  if (savedSsid.length()) beginConnect();
  else startSetupPortal("Setup");
}

void netLoop() {
  server.handleClient();
  if (fwLastData && millis() - fwLastData > 20000) fwGiveUp("no data for 20 s");
  bleLoop();
  switch (netMode) {
    case NET_CONNECTING:
      if (WiFi.status() == WL_CONNECTED) onConnected();
      else if (fastJoin && millis() - connectStart > 6000) {
        fastJoin = false;            // the router moved channel: join the normal way
        rtcChannel = 0;
        WiFi.disconnect();
        WiFi.begin(savedSsid.c_str(), savedPass.c_str());
      }
      else if (millis() - connectStart > CONNECT_TIMEOUT_MS) {
        String why = bleJoinProblem(savedSsid);
        startSetupPortal(why.c_str());
      }
      break;
    case NET_AP:
      dnsServer.processNextRequest();
      // Saved network may come back (router restart): retry while nobody uses the portal.
      // One short try every 3 minutes, then the radio goes back to the setup channel.
      if (savedSsid.length() && millis() - lastRetry > 180000) {
        lastRetry = millis();
        if (WiFi.softAPgetStationNum() == 0) {
          WiFi.begin(savedSsid.c_str(), savedPass.c_str());
          connectStart = millis();
          apTrying = true;
        }
      }
      if (apTrying && WiFi.status() != WL_CONNECTED && millis() - connectStart > 12000) {
        apTrying = false;
        WiFi.disconnect(false);
      }
      if (savedSsid.length() && WiFi.status() == WL_CONNECTED) onConnected();
      break;
    case NET_STA: {
      if (showMainAt && millis() > showMainAt) { showMainAt = 0; uiShowMain(); }
      feedApplyDiscovery();   // a search found the primary elsewhere, or a backup
    }
      break;
    default: break;
  }
}
