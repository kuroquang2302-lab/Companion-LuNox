#include "net_ota.h"
#include <Arduino.h>
#include <ArduinoOTA.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "hw_bus.h"
#include "servo_motion.h"

#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef OTA_PASSWORD
#define OTA_PASSWORD ""
#endif

namespace lunox {
namespace {

constexpr const char* NVS_NS = "lunox";
constexpr const char* AP_SSID = "LuNox-Setup";
constexpr const char* OTA_HOSTNAME = "lunox";
constexpr long TZ_OFFSET_SEC = 7L * 3600L;  // Vietnam UTC+7

constexpr uint32_t STA_RETRY_MS = 60000;
constexpr uint32_t USER_CONNECT_TIMEOUT_MS = 12000;
constexpr uint32_t NTP_CHECK_MS = 15000;
constexpr uint32_t PORTAL_TIMEOUT_MS = 180000;  // 3 min auto-close
constexpr uint16_t DNS_PORT = 53;
const IPAddress AP_IP(10, 10, 10, 1);
const IPAddress AP_MASK(255, 255, 255, 0);

constexpr uint8_t NET_EV_QUEUE_CAP = 4;
NetEvent sNetEvQueue[NET_EV_QUEUE_CAP] = {};
uint8_t sNetEvHead = 0;
uint8_t sNetEvTail = 0;

void pushNetEvent(NetEvent ev) {
  if (ev == NetEvent::None) return;
  const uint8_t next = static_cast<uint8_t>((sNetEvHead + 1) % NET_EV_QUEUE_CAP);
  if (next == sNetEvTail) {
    sNetEvTail = static_cast<uint8_t>((sNetEvTail + 1) % NET_EV_QUEUE_CAP);
  }
  sNetEvQueue[sNetEvHead] = ev;
  sNetEvHead = next;
}

Preferences sPrefs;
DNSServer* sDns = nullptr;
WebServer* sWeb = nullptr;

String sWifiSsid;
String sWifiPass;
uint8_t sNoxStartHour = 23;
uint8_t sNoxEndHour = 7;
int sSavedVolPct = 25;
uint8_t sBdayDay = 0;
uint8_t sBdayMonth = 0;

bool sPortalActive = false;
uint32_t sPortalStartedMs = 0;
bool sPortalPageOpened = false;
uint32_t sPortalFirstClientMs = 0;

bool sStaStarted = false;
bool sServicesStarted = false;
bool sNtpSynced = false;
uint32_t sLastStaRetryMs = 0;
uint32_t sLastNtpCheckMs = 0;

bool sPendingStaConnect = false;
uint32_t sPendingSaveMs = 0;
bool sPendingOfflineSkip = false;
uint32_t sPendingOfflineMs = 0;
bool sPendingFactoryReset = false;
uint32_t sPendingResetMs = 0;

bool sVolumeUpdatedFlag = false;
AudioCmdType sPendingWebSong = AudioCmdType::PlayWav;  // Sentinel = none
char sSettingsUrl[36] = "http://10.10.10.1";

bool sOtaStarted = false;
bool sUserSetupConnect = false;
uint32_t sUserConnectStartMs = 0;

int clampVol(int v) {
  if (v < 0) return 0;
  if (v > 40) return 40;
  return v;
}

void loadConfig() {
  sPrefs.begin(NVS_NS, true);
  sWifiSsid = sPrefs.getString("ssid", "");
  sWifiPass = sPrefs.getString("pass", "");
  sNoxStartHour = sPrefs.getUChar("nox_start", 23);
  sNoxEndHour = sPrefs.getUChar("nox_end", 7);
  sSavedVolPct = clampVol(static_cast<int>(sPrefs.getUChar("vol", 25)));
  sBdayDay = sPrefs.getUChar("bday_d", 0);
  sBdayMonth = sPrefs.getUChar("bday_m", 0);
  sPrefs.end();

  if (sNoxStartHour > 23) sNoxStartHour = 23;
  if (sNoxEndHour > 23) sNoxEndHour = 7;
  if (sBdayDay > 31) sBdayDay = 0;
  if (sBdayMonth > 12) sBdayMonth = 0;
}

void saveConfig(const String& ssid,
                const String& pass,
                uint8_t noxStart,
                uint8_t noxEnd,
                int volPct,
                uint8_t bdayDay,
                uint8_t bdayMonth) {
  const int v = clampVol(volPct);
  sPrefs.begin(NVS_NS, false);
  sPrefs.putString("ssid", ssid);
  sPrefs.putString("pass", pass);
  sPrefs.putUChar("nox_start", noxStart);
  sPrefs.putUChar("nox_end", noxEnd);
  sPrefs.putUChar("vol", static_cast<uint8_t>(v));
  sPrefs.putUChar("bday_d", bdayDay);
  sPrefs.putUChar("bday_m", bdayMonth);
  sPrefs.end();

  sWifiSsid = ssid;
  sWifiPass = pass;
  sNoxStartHour = noxStart;
  sNoxEndHour = noxEnd;
  sSavedVolPct = v;
  sBdayDay = bdayDay;
  sBdayMonth = bdayMonth;
}

String htmlEscape(const String& in) {
  String out;
  out.reserve(in.length() + 8);
  for (size_t i = 0; i < in.length(); ++i) {
    const char c = in[i];
    if (c == '&') out += F("&amp;");
    else if (c == '\'') out += F("&#39;");
    else if (c == '"') out += F("&quot;");
    else if (c == '<') out += F("&lt;");
    else if (c == '>') out += F("&gt;");
    else out += c;
  }
  return out;
}

void handleRoot() {
  if (sWeb == nullptr) return;
  if (sPortalActive) {
    sPortalPageOpened = true;
    sPortalStartedMs = millis();
  }
  Serial.println(F("[NET] HTTP GET / served"));
  const bool savedBanner = sWeb->hasArg("saved");

  char bdayBuf[12] = "";
  if (sBdayMonth > 0 && sBdayDay > 0) {
    snprintf(bdayBuf, sizeof(bdayBuf), "2000-%02u-%02u", sBdayMonth, sBdayDay);
  }

  String html;
  html.reserve(8000);
  html += F("<!DOCTYPE html><html lang='en'><head><meta charset='utf-8'>"
            "<meta name='viewport' content='width=device-width,initial-scale=1'>"
            "<title>LuNox Settings</title>"
            "<style>"
            ":root{color-scheme:dark;--bg:#0b0c10;--card:#15171e;--line:rgba(255,255,255,.08);"
            "--fg:#f5f6f8;--muted:#8e95a5;--accent:#38bdf8;--accent-ink:#06131c;--danger:#f87171}"
            "*{box-sizing:border-box}"
            "body{margin:0;padding:24px 16px 40px;font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;"
            "background:var(--bg);color:var(--fg);font-size:15px;line-height:1.45;-webkit-font-smoothing:antialiased}"
            "main{max-width:400px;margin:0 auto;display:grid;gap:16px}"
            "header{padding:4px 2px}"
            "h1{margin:0;font-size:26px;font-weight:650;letter-spacing:-0.03em}"
            ".sub{margin:4px 0 0;color:var(--muted);font-size:13px}"
            ".notice{padding:10px 14px;border-radius:12px;background:#0e2a1f;color:#86efac;font-size:14px;border:1px solid rgba(134,239,172,.2)}"
            "section{background:var(--card);border:1px solid var(--line);border-radius:16px;padding:16px;display:grid;gap:12px}"
            "h2{margin:0;font-size:14px;font-weight:600;color:var(--muted)}"
            "label{display:block;font-size:13px;color:var(--muted);margin-bottom:6px}"
            "input,select{width:100%;height:42px;padding:0 12px;border-radius:10px;border:1px solid var(--line);"
            "background:#0f1116;color:var(--fg);font:inherit;font-size:15px;outline:none}"
            "input:focus,select:focus{border-color:var(--accent)}"
            ".row{display:grid;grid-template-columns:1fr 1fr;gap:10px}"
            ".hint{margin:6px 0 0;color:var(--muted);font-size:13px}"
            "button{width:100%;height:44px;border:none;border-radius:11px;font:inherit;font-size:15px;font-weight:600;cursor:pointer}"
            ".btn-primary{background:var(--accent);color:var(--accent-ink)}"
            ".btn-ghost{background:#1f232d;color:var(--fg);border:1px solid var(--line)}"
            ".btn-danger{background:transparent;color:var(--danger);border:1px solid rgba(248,113,113,.35)}"
            ".songs{display:grid;grid-template-columns:1fr 1fr;gap:10px}"
            ".songs form,.dev form{margin:0}"
            ".dev{display:grid;gap:10px}"
            "</style></head><body><main><header><h1>LuNox</h1><p class='sub'>");
  if (sPortalActive) {
    html += F("Setup mode · 10.10.10.1");
  } else {
    html += htmlEscape(sWifiSsid);
    html += F(" · ");
    html += WiFi.localIP().toString();
  }
  html += F("</p></header>");
  if (savedBanner) {
    html += F("<div class='notice'>Settings saved</div>");
  }

  html += F("<form method='POST' action='/save' style='display:grid;gap:16px'>"
            "<section><h2>Wi-Fi</h2>"
            "<div><label for='ssid'>Network name</label>"
            "<input id='ssid' name='ssid' maxlength='32' autocomplete='off'");
  if (sPortalActive) html += F(" required");
  html += F(" value='");
  html += htmlEscape(sWifiSsid);
  html += F("'></div><div><label for='pass'>Password</label>"
            "<input id='pass' name='pass' type='password' maxlength='64' placeholder='Leave blank to keep current'></div>"
            "</section>");

  html += F("<section><h2>Preferences</h2>"
            "<div><label for='vol'>Default volume</label><select id='vol' name='vol'>");
  for (int v = 0; v <= 40; v += 5) {
    html += F("<option value='");
    html += String(v);
    html += F("'");
    if (v == ((sSavedVolPct + 2) / 5) * 5) html += F(" selected");
    html += F(">");
    if (v == 0) {
      html += F("0% (Mute)");
    } else {
      html += String(v);
      html += '%';
    }
    html += F("</option>");
  }
  html += F("</select></div>"
            "<div><label for='bday'>Birthday</label>"
            "<input id='bday' name='bday' type='date' value='");
  html += bdayBuf;
  html += F("'><p class='hint'>Leave blank to turn off birthday chime</p></div>"
            "<div class='row'><div><label for='ns'>Nox sleep</label><select id='ns' name='ns'>");
  for (int h = 0; h < 24; ++h) {
    char hb[6];
    snprintf(hb, sizeof(hb), "%02d:00", h);
    html += F("<option value='");
    html += String(h);
    html += F("'");
    if (h == sNoxStartHour) html += F(" selected");
    html += F(">");
    html += hb;
    html += F("</option>");
  }
  html += F("</select></div><div><label for='ne'>Nox wake</label><select id='ne' name='ne'>");
  for (int h = 0; h < 24; ++h) {
    char hb[6];
    snprintf(hb, sizeof(hb), "%02d:00", h);
    html += F("<option value='");
    html += String(h);
    html += F("'");
    if (h == sNoxEndHour) html += F(" selected");
    html += F(">");
    html += hb;
    html += F("</option>");
  }
  html += F("</select></div></div></section>"
            "<button class='btn-primary' type='submit'>Save settings</button></form>");

  html += F("<section><h2>Music box preview</h2><div class='songs'>"
            "<form method='POST' action='/play?s=xmas'><button class='btn-ghost' type='submit'>Christmas</button></form>"
            "<form method='POST' action='/play?s=bday'><button class='btn-ghost' type='submit'>Birthday</button></form>"
            "<form method='POST' action='/play?s=tet'><button class='btn-ghost' type='submit'>Tet</button></form>"
            "<form method='POST' action='/play?s=magic'><button class='btn-ghost' type='submit'>Magic</button></form>"
            "</div></section>");

  html += F("<section><h2>Device</h2><div class='dev'>");
  if (sPortalActive) {
    html += F("<form method='POST' action='/offline'>"
              "<button class='btn-ghost' type='submit'>Use offline</button></form>");
  }
  html += F("<form method='GET' action='/reset'>"
            "<button class='btn-danger' type='submit'>Factory reset</button></form>"
            "</div></section>"
            "<footer style='text-align:center;color:#7c8293;font-size:12px;margin-top:18px'>"
            "LuNox v" LUNOX_FW_VERSION "</footer></main></body></html>");
  sWeb->send(200, "text/html", html);
}

void handleCaptiveRedirect() {
  if (sWeb == nullptr) return;
  if (sPortalActive) {
    Serial.println(F("[NET] Captive redirect -> 10.10.10.1"));
    sWeb->sendHeader("Location", "http://10.10.10.1/", true);
    sWeb->send(302, "text/plain", "");
  } else {
    sWeb->send(404, "text/plain", "Not found");
  }
}

void handleSave() {
  if (sWeb == nullptr) return;
  const bool wasPortal = sPortalActive;
  const String oldSsid = sWifiSsid;

  String ssid = sWeb->arg("ssid");
  String pass = sWeb->arg("pass");
  ssid.trim();
  if (ssid.length() > 32) ssid = ssid.substring(0, 32);
  if (pass.length() > 64) pass = pass.substring(0, 64);
  if (ssid.isEmpty()) {
    if (wasPortal) {
      sWeb->send(400, "text/plain", "SSID is required");
      return;
    }
    ssid = sWifiSsid;
  }

  const bool ssidChanged = (ssid != oldSsid);
  const bool passProvided = !pass.isEmpty();
  if (!passProvided && !ssidChanged) {
    pass = sWifiPass;
  }

  int ns = (sWeb->hasArg("ns") && !sWeb->arg("ns").isEmpty()) ? sWeb->arg("ns").toInt() : sNoxStartHour;
  int ne = (sWeb->hasArg("ne") && !sWeb->arg("ne").isEmpty()) ? sWeb->arg("ne").toInt() : sNoxEndHour;
  int vol = (sWeb->hasArg("vol") && !sWeb->arg("vol").isEmpty()) ? sWeb->arg("vol").toInt() : sSavedVolPct;
  int bd = sBdayDay;
  int bm = sBdayMonth;
  if (sWeb->hasArg("bday")) {
    String bday = sWeb->arg("bday");
    bday.trim();
    if (bday.isEmpty()) {
      bd = 0;
      bm = 0;
    } else if (bday.length() >= 10 && bday[4] == '-' && bday[7] == '-') {
      bm = bday.substring(5, 7).toInt();
      bd = bday.substring(8, 10).toInt();
    }
  } else {
    bd = (sWeb->hasArg("bd") && !sWeb->arg("bd").isEmpty()) ? sWeb->arg("bd").toInt() : sBdayDay;
    bm = (sWeb->hasArg("bm") && !sWeb->arg("bm").isEmpty()) ? sWeb->arg("bm").toInt() : sBdayMonth;
  }

  if (ns < 0 || ns > 23) ns = 23;
  if (ne < 0 || ne > 23) ne = 7;
  vol = clampVol(vol);
  if (bd < 0 || bd > 31 || bm < 0 || bm > 12 || bd == 0 || bm == 0) {
    bd = 0;
    bm = 0;
  }

  saveConfig(ssid, pass, static_cast<uint8_t>(ns), static_cast<uint8_t>(ne),
             vol, static_cast<uint8_t>(bd), static_cast<uint8_t>(bm));
  sVolumeUpdatedFlag = true;

  Serial.printf("[NET] Saved SSID='%s' | Vol=%d%% | Bday=%02d/%02d | Nox %02d:00-%02d:00\n",
                ssid.c_str(), vol, bd, bm, ns, ne);

  if (wasPortal) {
    sWeb->sendHeader("Connection", "close");
    sWeb->send(200, "text/html",
               "<!DOCTYPE html><html><meta charset='utf-8'><body style='font-family:sans-serif;background:#111;color:#eee;padding:24px'>"
               "<h3>Saved!</h3><p>LuNox is connecting to Wi-Fi...</p></body></html>");
    sPendingStaConnect = true;
    sPendingSaveMs = millis();
    sUserSetupConnect = true;
    sUserConnectStartMs = sPendingSaveMs;
  } else if (ssidChanged || passProvided) {
    sWeb->sendHeader("Connection", "close");
    sWeb->send(200, "text/html",
               "<!DOCTYPE html><html><meta charset='utf-8'><body style='font-family:sans-serif;background:#111;color:#eee;padding:24px'>"
               "<h3>Saved!</h3><p>Reconnecting to new Wi-Fi...</p></body></html>");
    sPendingStaConnect = true;
    sPendingSaveMs = millis();
    sUserSetupConnect = true;
    sUserConnectStartMs = sPendingSaveMs;
  } else {
    sWeb->sendHeader("Location", "/?saved=1", true);
    sWeb->send(303, "text/plain", "");
  }
}

void handlePlay() {
  if (sWeb == nullptr) return;
  if (sPortalActive) sPortalStartedMs = millis();
  const String s = sWeb->arg("s");
  if (s == "xmas") sPendingWebSong = AudioCmdType::SongChristmas;
  else if (s == "bday") sPendingWebSong = AudioCmdType::SongBirthday;
  else if (s == "tet") sPendingWebSong = AudioCmdType::SongTet;
  else if (s == "magic") sPendingWebSong = AudioCmdType::SongMagic;
  sWeb->sendHeader("Location", "/", true);
  sWeb->send(303, "text/plain", "");
}

void handleOffline() {
  if (sWeb == nullptr) return;
  sWeb->sendHeader("Connection", "close");
  sWeb->send(200, "text/html",
             "<!DOCTYPE html><html><meta charset='utf-8'><body style='font-family:sans-serif;background:#111;color:#eee;padding:24px'>"
             "<h3>Offline Mode</h3><p>You can close this page. Hold SW1 5s anytime to open setup.</p></body></html>");
  sPendingOfflineSkip = true;
  sPendingOfflineMs = millis();
}

void handleResetConfirm() {
  if (sWeb == nullptr) return;
  if (sPortalActive) sPortalStartedMs = millis();
  sWeb->send(200, "text/html",
             "<!DOCTYPE html><html lang='en'><head><meta charset='utf-8'>"
             "<meta name='viewport' content='width=device-width,initial-scale=1'>"
             "<title>Confirm Factory Reset</title>"
             "<style>:root{color-scheme:dark}*{box-sizing:border-box}"
             "body{margin:0;padding:32px 16px;font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;"
             "background:#0b0c10;color:#f5f6f8;font-size:15px;line-height:1.5}"
             "main{max-width:380px;margin:0 auto;background:#15171e;border:1px solid rgba(255,255,255,.08);"
             "border-radius:16px;padding:20px;display:grid;gap:14px}"
             "h1{margin:0;font-size:20px;font-weight:650}p{margin:0;color:#8e95a5;font-size:14px}"
             "input{width:100%;height:42px;padding:0 12px;border-radius:10px;border:1px solid rgba(255,255,255,.12);"
             "background:#0f1116;color:#f5f6f8;font:inherit;font-size:15px;margin-bottom:10px;outline:none}"
             "input:focus{border-color:#f87171}"
             "form{margin:0}button,a{display:flex;align-items:center;justify-content:center;width:100%;height:44px;"
             "border:none;border-radius:11px;font:inherit;font-size:15px;font-weight:600;text-decoration:none;cursor:pointer}"
             ".rst{background:#dc2626;color:#fff}.can{background:#1f232d;color:#f5f6f8;border:1px solid rgba(255,255,255,.08)}"
             "</style></head><body><main>"
             "<h1>Factory reset LuNox?</h1>"
             "<p>This clears Wi-Fi, volume, birthday, and Nox sleep hours, then restarts the device.</p>"
             "<form method='POST' action='/reset'>"
             "<input name='confirm' placeholder='Type RESET to confirm' autocomplete='off' required>"
             "<button class='rst' type='submit'>Yes, reset now</button></form>"
             "<a class='can' href='/'>Cancel</a></main></body></html>");
}

void handleReset() {
  if (sWeb == nullptr) return;
  String confirm = sWeb->arg("confirm");
  confirm.trim();
  if (!confirm.equalsIgnoreCase("RESET")) {
    handleResetConfirm();
    return;
  }
  sWeb->sendHeader("Connection", "close");
  sWeb->send(200, "text/html",
             "<!DOCTYPE html><html><meta charset='utf-8'><body style='font-family:sans-serif;background:#111;color:#eee;padding:24px'>"
             "<h3>Factory Resetting...</h3><p>Clearing settings and rebooting LuNox...</p></body></html>");
  sPendingFactoryReset = true;
  sPendingResetMs = millis();
}

void stopWebServer() {
  if (sWeb != nullptr) {
    sWeb->stop();
    delete sWeb;
    sWeb = nullptr;
  }
}

void startWebServer() {
  stopWebServer();
  sWeb = new WebServer(80);
  sWeb->on("/", HTTP_GET, handleRoot);
  sWeb->on("/save", HTTP_POST, handleSave);
  sWeb->on("/play", HTTP_POST, handlePlay);
  sWeb->on("/offline", HTTP_POST, handleOffline);
  sWeb->on("/reset", HTTP_GET, handleResetConfirm);
  sWeb->on("/reset", HTTP_POST, handleReset);
  sWeb->onNotFound(handleCaptiveRedirect);
  sWeb->begin();
}

void startStaConnect(uint32_t nowMs) {
  if (sWifiSsid.isEmpty()) return;
  stopWebServer();
  WiFi.disconnect(false);
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(OTA_HOSTNAME);
  WiFi.begin(sWifiSsid.c_str(), sWifiPass.c_str());
  sStaStarted = true;
  sLastStaRetryMs = nowMs;
  if (sUserSetupConnect) {
    sUserConnectStartMs = nowMs;
    pushNetEvent(NetEvent::Connecting);
  }
  Serial.printf("[NET] Connecting Wi-Fi '%s'...\n", sWifiSsid.c_str());
}

void startOtaAndNtp() {
  if (sServicesStarted) return;
  sServicesStarted = true;

  snprintf(sSettingsUrl, sizeof(sSettingsUrl), "http://%s", WiFi.localIP().toString().c_str());
  configTime(TZ_OFFSET_SEC, 0, "pool.ntp.org", "time.nist.gov");
  MDNS.end();
  if (MDNS.begin(OTA_HOSTNAME)) {
    MDNS.addService("http", "tcp", 80);
  }
  if (!sOtaStarted) {
    if (strlen(OTA_PASSWORD) > 0) {
      sOtaStarted = true;
      ArduinoOTA.setHostname(OTA_HOSTNAME);
      ArduinoOTA.setPassword(OTA_PASSWORD);
      ArduinoOTA.onStart([]() {
        servoPrepareForOta();
        hwSetBacklight(true);
        Serial.println(F("[OTA] Start wireless update (servos detached)"));
      });
      ArduinoOTA.onEnd([]() {
        Serial.println(F("\n[OTA] Done! Rebooting..."));
      });
      ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
        static uint8_t lastPct = 255;
        const uint8_t pct = (total > 0) ? static_cast<uint8_t>((progress * 100U) / total) : 0;
        if (pct != lastPct && (pct % 20 == 0 || pct == 100)) {
          lastPct = pct;
          Serial.printf("[OTA] %u%%\n", pct);
        }
      });
      ArduinoOTA.onError([](ota_error_t err) {
        Serial.printf("[OTA] Error %u\n", static_cast<unsigned>(err));
      });
      ArduinoOTA.begin();
    } else {
      static bool sOtaWarned = false;
      if (!sOtaWarned) {
        sOtaWarned = true;
        Serial.println(F("[OTA] Disabled (set OTA_PASSWORD in include/secrets.h)"));
      }
    }
  }
  startWebServer();

  Serial.printf("[NET] Connected IP=%s | Web=%s | OTA=%s.local | NTP UTC+7 started\n",
                WiFi.localIP().toString().c_str(), sSettingsUrl, OTA_HOSTNAME);
}

bool readLocalTimeNow(struct tm& out) {
  time_t now = 0;
  time(&now);
  localtime_r(&now, &out);
  return out.tm_year >= (2024 - 1900);
}

void checkNtp(uint32_t nowMs) {
  if (nowMs - sLastNtpCheckMs < NTP_CHECK_MS) return;
  sLastNtpCheckMs = nowMs;

  struct tm ti;
  if (readLocalTimeNow(ti)) {
    if (!sNtpSynced) {
      sNtpSynced = true;
      Serial.printf("[NTP] Synced VN time: %02d:%02d:%02d (%04d-%02d-%02d)\n",
                    ti.tm_hour, ti.tm_min, ti.tm_sec,
                    ti.tm_year + 1900, ti.tm_mon + 1, ti.tm_mday);
    }
  }
}

const char* occasionName(Occasion occ) {
  switch (occ) {
    case Occasion::Christmas: return "XMAS";
    case Occasion::Birthday:  return "BDAY";
    case Occasion::Tet:       return "TET";
    case Occasion::Magic:     return "MAGIC";
    default:                  return "NONE";
  }
}

}  // namespace

void netInit() {
  loadConfig();
  if (!sWifiSsid.isEmpty()) {
    startStaConnect(millis());
  } else {
    WiFi.mode(WIFI_OFF);
    Serial.println(F("[NET] No saved Wi-Fi (first-boot onboarding will start after BootLumos)."));
  }
}

void netStartSetupPortal(uint32_t nowMs) {
  if (sPortalActive) return;

  sServicesStarted = false;
  sPendingStaConnect = false;
  sPendingOfflineSkip = false;
  sUserSetupConnect = false;
  stopWebServer();
  if (sOtaStarted) {
    ArduinoOTA.end();
    sOtaStarted = false;
  }
  MDNS.end();
  WiFi.disconnect(false);
  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, nullptr, 1);
  delay(100);  // one-shot settle before softAPConfig
  WiFi.softAPConfig(AP_IP, AP_IP, AP_MASK);
  WiFi.setSleep(false);
  snprintf(sSettingsUrl, sizeof(sSettingsUrl), "http://10.10.10.1");

  if (sDns == nullptr) sDns = new DNSServer();
  sDns->setErrorReplyCode(DNSReplyCode::NoError);
  sDns->start(DNS_PORT, "*", AP_IP);
  startWebServer();

  sPortalActive = true;
  sPortalStartedMs = nowMs;
  sPortalPageOpened = false;
  sPortalFirstClientMs = 0;
  pushNetEvent(NetEvent::PortalStarted);
  Serial.printf("[NET] Portal AP '%s' started -> http://%s (clients=%u)\n",
                AP_SSID, WiFi.softAPIP().toString().c_str(),
                static_cast<unsigned>(WiFi.softAPgetStationNum()));
}

void netSaveAndConnect(const char* ssid, const char* pass) {
  if (ssid == nullptr || ssid[0] == '\0') return;
  saveConfig(String(ssid), String(pass ? pass : ""),
             sNoxStartHour, sNoxEndHour, sSavedVolPct, sBdayDay, sBdayMonth);
  sUserSetupConnect = true;
  sUserConnectStartMs = millis();
  Serial.printf("[NET] Saved Wi-Fi via Serial: SSID='%s' | Nox %02u:00-%02u:00\n",
                sWifiSsid.c_str(), sNoxStartHour, sNoxEndHour);
  if (sPortalActive) {
    netStopSetupPortal();
  } else {
    sServicesStarted = false;
    startStaConnect(millis());
  }
}

void netStopSetupPortal(bool allowStaReconnect) {
  if (!sPortalActive) return;
  sPortalActive = false;
  sPortalPageOpened = false;
  sPortalFirstClientMs = 0;

  if (sDns != nullptr) {
    sDns->stop();
    delete sDns;
    sDns = nullptr;
  }
  stopWebServer();
  WiFi.softAPdisconnect(true);
  Serial.println(F("[NET] Setup portal closed."));

  if (allowStaReconnect && !sWifiSsid.isEmpty()) {
    startStaConnect(millis());
  } else {
    sStaStarted = false;
    WiFi.mode(WIFI_OFF);
  }
}

bool netIsPortalActive() {
  return sPortalActive;
}

bool netHasSavedWifi() {
  return !sWifiSsid.isEmpty();
}

int netGetSavedVolume() {
  return sSavedVolPct;
}

void netSaveVolume(int pct) {
  sSavedVolPct = clampVol(pct);
  sPrefs.begin(NVS_NS, false);
  sPrefs.putUChar("vol", static_cast<uint8_t>(sSavedVolPct));
  sPrefs.end();
}

bool netConsumeVolumeUpdated(int& outVol) {
  if (!sVolumeUpdatedFlag) return false;
  sVolumeUpdatedFlag = false;
  outVol = sSavedVolPct;
  return true;
}

uint8_t netGetApClientCount() {
  if (!sPortalActive) return 0;
  return static_cast<uint8_t>(WiFi.softAPgetStationNum());
}

bool netHasPortalPageOpened() {
  return sPortalActive && sPortalPageOpened;
}

uint32_t netGetPortalClientJoinedMs() {
  return sPortalActive ? sPortalFirstClientMs : 0;
}

const char* netGetSettingsUrl() {
  return sSettingsUrl;
}

Occasion netGetTodayOccasion() {
  if (!sNtpSynced) return Occasion::None;
  struct tm ti;
  if (!readLocalTimeNow(ti)) return Occasion::None;
  const int year = ti.tm_year + 1900;
  const int mon = ti.tm_mon + 1;
  const int day = ti.tm_mday;

  if (sBdayMonth > 0 && sBdayDay > 0 && mon == sBdayMonth && day == sBdayDay) {
    return Occasion::Birthday;
  }
  if (mon == 12 && (day == 24 || day == 25)) {
    return Occasion::Christmas;
  }
  // Vietnam Lunar New Year (UTC+7): Eve + first 3 days (2026-2030)
  if ((year == 2026 && mon == 2 && day >= 16 && day <= 19) ||
      (year == 2027 && mon == 2 && day >= 5 && day <= 8) ||
      (year == 2028 && mon == 1 && day >= 25 && day <= 28) ||
      (year == 2029 && mon == 2 && day >= 12 && day <= 15) ||
      (year == 2030 && mon == 2 && day >= 1 && day <= 4)) {
    return Occasion::Tet;
  }
  return Occasion::None;
}

AudioCmdType netPollWebSong() {
  const AudioCmdType cmd = sPendingWebSong;
  sPendingWebSong = AudioCmdType::PlayWav;
  return cmd;
}

void netFactoryReset() {
  Serial.println(F("[NET] Factory reset: clearing NVS and Wi-Fi credentials..."));
  if (sDns != nullptr) {
    sDns->stop();
    delete sDns;
    sDns = nullptr;
  }
  stopWebServer();
  if (sOtaStarted) {
    ArduinoOTA.end();
    sOtaStarted = false;
  }
  MDNS.end();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(true, true);
  sPrefs.begin(NVS_NS, false);
  sPrefs.clear();
  sPrefs.end();
  delay(150);  // Pre-restart flush
  ESP.restart();
}

void netUpdate(uint32_t nowMs) {
  if (sPendingFactoryReset && static_cast<int32_t>(nowMs - sPendingResetMs) >= 600) {
    sPendingFactoryReset = false;
    netFactoryReset();
    return;
  }

  if (sPortalActive) {
    if (WiFi.softAPgetStationNum() > 0) {
      if (sPortalFirstClientMs == 0) sPortalFirstClientMs = nowMs;
    } else {
      sPortalFirstClientMs = 0;
      sPortalPageOpened = false;
    }
    if (sDns != nullptr) sDns->processNextRequest();
    if (sWeb != nullptr) sWeb->handleClient();
    if (sPendingOfflineSkip && static_cast<int32_t>(nowMs - sPendingOfflineMs) >= 400) {
      sPendingOfflineSkip = false;
      pushNetEvent(NetEvent::PortalClosedOffline);
      netStopSetupPortal(false);
      return;
    }
    if (sPendingStaConnect && static_cast<int32_t>(nowMs - sPendingSaveMs) >= 400) {
      sPendingStaConnect = false;
      netStopSetupPortal();
      return;
    }
    if (static_cast<int32_t>(nowMs - sPortalStartedMs) >= static_cast<int32_t>(PORTAL_TIMEOUT_MS)) {
      Serial.println(F("[NET] Portal timeout (3 min) -> closing AP"));
      pushNetEvent(NetEvent::PortalTimeout);
      netStopSetupPortal();
    }
    return;
  }

  if (sWifiSsid.isEmpty()) return;

  if (WiFi.status() == WL_CONNECTED) {
    if (!sServicesStarted) {
      startOtaAndNtp();
      if (sUserSetupConnect) {
        sUserSetupConnect = false;
        pushNetEvent(NetEvent::Connected);
      }
    }
    if (sWeb != nullptr) sWeb->handleClient();
    if (sPendingStaConnect && static_cast<int32_t>(nowMs - sPendingSaveMs) >= 400) {
      sPendingStaConnect = false;
      sServicesStarted = false;
      startStaConnect(nowMs);
      return;
    }
    if (sOtaStarted) {
      ArduinoOTA.handle();
    }
    checkNtp(nowMs);
  } else {
    if (sServicesStarted) {
      sServicesStarted = false;
      stopWebServer();
    }
    if (sUserSetupConnect &&
        static_cast<int32_t>(nowMs - sUserConnectStartMs) >= static_cast<int32_t>(USER_CONNECT_TIMEOUT_MS)) {
      sUserSetupConnect = false;
      pushNetEvent(NetEvent::ConnectFailed);
      Serial.println(F("[NET] Setup Wi-Fi connect timed out (background retry remains active)."));
    }
    if (!sStaStarted ||
        static_cast<int32_t>(nowMs - sLastStaRetryMs) >= static_cast<int32_t>(STA_RETRY_MS)) {
      startStaConnect(nowMs);
    }
  }
}

NetEvent netPollEvent() {
  if (sNetEvTail == sNetEvHead) return NetEvent::None;
  const NetEvent ev = sNetEvQueue[sNetEvTail];
  sNetEvTail = static_cast<uint8_t>((sNetEvTail + 1) % NET_EV_QUEUE_CAP);
  return ev;
}

int netGetLocalHour() {
  if (!sNtpSynced) return -1;
  struct tm ti;
  if (!readLocalTimeNow(ti)) return -1;
  return ti.tm_hour;
}

bool netIsConnected() {
  return (!sPortalActive) && (WiFi.status() == WL_CONNECTED);
}

bool netIsNtpSynced() {
  return sNtpSynced;
}

bool netIsInNoxWindow() {
  if (!sNtpSynced) return false;
  struct tm ti;
  if (!readLocalTimeNow(ti)) return false;
  const uint8_t h = static_cast<uint8_t>(ti.tm_hour);
  if (sNoxStartHour == sNoxEndHour) return false;
  return (sNoxStartHour > sNoxEndHour)
             ? (h >= sNoxStartHour || h < sNoxEndHour)
             : (h >= sNoxStartHour && h < sNoxEndHour);
}

void netPrintStatus() {
  if (sPortalActive) {
    Serial.printf("[NET] PORTAL '%s' active @ http://%s (clients=%u) | Vol=%d%%\n",
                  AP_SSID, WiFi.softAPIP().toString().c_str(),
                  static_cast<unsigned>(WiFi.softAPgetStationNum()), sSavedVolPct);
    return;
  }
  struct tm ti;
  char timeBuf[20] = "UNSYNCED";
  if (sNtpSynced && readLocalTimeNow(ti)) {
    snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d:%02d", ti.tm_hour, ti.tm_min, ti.tm_sec);
  }
  Serial.printf("[NET] WiFi=%s | Web=%s | OTA=%s.local | NTP=%s | Nox=%02u:00-%02u:00 (%s) | Vol=%d%% | Bday=%02u/%02u | Occ=%s\n",
                (WiFi.status() == WL_CONNECTED) ? "OK" : (sWifiSsid.isEmpty() ? "NO_CFG" : "DISCONNECTED"),
                (WiFi.status() == WL_CONNECTED) ? sSettingsUrl : "-",
                OTA_HOSTNAME,
                timeBuf,
                sNoxStartHour,
                sNoxEndHour,
                netIsInNoxWindow() ? "ACTIVE" : "DAY",
                sSavedVolPct,
                sBdayDay,
                sBdayMonth,
                occasionName(netGetTodayOccasion()));
}

}  // namespace lunox
