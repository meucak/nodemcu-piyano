/*
 * NodeMCU (ESP8266) — NodeMCU Lab (S25 Piyano Edition)
 * - Tasarim: S25 Piyano (Mat antrasit sasi, sicak kehribar LED #E59A24, kizil keceli ayirac #7D2222, fildisi/abanoz tuslar)
 * - Kural: Mavi dahili LED (GPIO2, active-LOW) ACILISTA VE VARSAYILAN OLARAK KAPALIDIR.
 *   Yalnizca webden acilirsa, 2x test, Mors LED veya kullanicinin actigi LED Senk ile yanar; is bitince KESINLIKLE kapanir.
 * - Demolar: 2-Oktav Web Audio Piyano (+ ortak melodi kaydi), Non-blocking Mors LED vericisi,
 *   Refleks mini oyunu (+ ortak rekor + fiziksel FLASH tusu), Wi-Fi tarayici, Internet testi, Telemetri & Seri Kopru.
 * - mDNS: http://nodemcu.local | Baud: 115200
 */

#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <ESP8266mDNS.h>
#include <WiFiClient.h>
#include "index_html_gz.h"

// ===== Wi-Fi Yapilandirmasi (secrets.example.h dosyasini secrets.h olarak kopyalayin) =====
#include "secrets.h"

#ifndef LED_BUILTIN
  #define LED_BUILTIN 2
#endif

static const uint8_t PIN_LED   = LED_BUILTIN;  // active-LOW: HIGH=KAPALI, LOW=ACIK
static const uint8_t PIN_FLASH = 0;            // GPIO0, active-LOW

ESP8266WebServer server(80);

// ===== Temel Durum =====
static bool ledOn = false;
static bool lastBtnPressed = false;
static uint32_t btnPressSeq = 0;       // Refleks oyununda fiziksel FLASH tusunu yakalamak icin
static unsigned long btnLastMs = 0;

// 2x test pulse durumu
static bool pulseActive = false;
static unsigned long pulseEndMs = 0;
static uint8_t pulseStepsLeft = 0;

// ===== Non-Blocking Mors Motoru =====
struct MorseEntry { char ch; char code[7]; };
static const MorseEntry MORSE_TABLE[] PROGMEM = {
  {'A', ".-"},   {'B', "-..."}, {'C', "-.-."}, {'D', "-.."},  {'E', "."},
  {'F', "..-."}, {'G', "--."},  {'H', "...."}, {'I', ".."},   {'J', ".---"},
  {'K', "-.-"},  {'L', ".-.."}, {'M', "--"},   {'N', "-."},   {'O', "---"},
  {'P', ".--."}, {'Q', "--.-"}, {'R', ".-."},  {'S', "..."},  {'T', "-"},
  {'U', "..-"},  {'V', "...-"}, {'W', ".--"},  {'X', "-..-"}, {'Y', "-.--"},
  {'Z', "--.."},
  {'0', "-----"},{'1', ".----"},{'2', "..---"},{'3', "...--"},{'4', "....-"},
  {'5', "....."},{'6', "-...."},{'7', "--..."},{'8', "---.."},{'9', "----."},
  {'.', ".-.-.-"},{',', "--..--"},{'?', "..--.."},{'!', "-.-.--"},{'/', "-..-."}
};
static const uint8_t MORSE_LEN = sizeof(MORSE_TABLE) / sizeof(MORSE_TABLE[0]);

static bool morseActive = false;
static char morseText[49];
static uint8_t morseTextLen = 0;
static uint8_t morseIdx = 0;
static uint8_t morseSymIdx = 0;
static uint16_t morseDotMs = 100;
static unsigned long morseNextMs = 0;
static bool morseLedPhase = false;
static char morseCodeBuf[8];
static uint8_t morseCodeLen = 0;

// ===== Refleks Rekoru & Ortak Piyano Melodisi (sabit RAM) =====
static uint32_t bestReactionMs = 0;
static uint16_t reactionGames = 0;

struct NoteEv {
  uint8_t midi;
  uint16_t t;  // baslangic ms (max 65535)
  uint16_t d;  // sure ms
};
static const uint8_t MELODY_CAP = 32;
static NoteEv melodyBuf[MELODY_CAP];
static uint8_t melodyLen = 0;
static uint32_t melodyRev = 0;

// ===== Internet Testi Ozeti =====
static String lastInetStatus = "Henuz test edilmedi";
static int lastInetMs = -1;
static String lastPublicIp = "-";

// ===== Mini Olay Gunlugu (ring buffer) =====
static const uint8_t LOG_CAP = 8;
static String logBuf[LOG_CAP];
static unsigned long logSec[LOG_CAP];
static uint8_t logHead = 0;
static uint8_t logCount = 0;

static void addLog(const String& msg) {
  logBuf[logHead] = msg;
  logSec[logHead] = millis() / 1000UL;
  logHead = (logHead + 1) % LOG_CAP;
  if (logCount < LOG_CAP) logCount++;
  Serial.print(F("[LOG "));
  Serial.print(millis() / 1000UL);
  Serial.print(F("s] "));
  Serial.println(msg);
}

static void applyLed(bool on) {
  ledOn = on;
  digitalWrite(PIN_LED, on ? LOW : HIGH);
}

static void stopMorse(bool quiet) {
  if (morseActive) {
    morseActive = false;
    morseLedPhase = false;
    applyLed(false);
    if (!quiet) addLog("Mors durduruldu");
  }
}

static bool lookupMorse(char c, char* out, size_t outSize) {
  if (c >= 'a' && c <= 'z') c -= 32;
  for (uint8_t i = 0; i < MORSE_LEN; i++) {
    char tc = (char)pgm_read_byte(&MORSE_TABLE[i].ch);
    if (tc == c) {
      strncpy_P(out, MORSE_TABLE[i].code, outSize - 1);
      out[outSize - 1] = '\0';
      return true;
    }
  }
  return false;
}

static void startMorseChar() {
  while (morseIdx < morseTextLen) {
    char c = morseText[morseIdx];
    if (c == ' ') {
      applyLed(false);
      morseLedPhase = false;
      morseCodeLen = 0;
      morseIdx++;
      morseNextMs = millis() + (uint32_t)morseDotMs * 4UL;
      return;
    }
    if (lookupMorse(c, morseCodeBuf, sizeof(morseCodeBuf))) {
      morseCodeLen = strlen(morseCodeBuf);
      morseSymIdx = 0;
      char sym = morseCodeBuf[0];
      morseLedPhase = true;
      applyLed(true);
      morseNextMs = millis() + (sym == '-' ? (uint32_t)morseDotMs * 3UL : (uint32_t)morseDotMs);
      return;
    }
    morseIdx++;
  }
  // Bitti: LED'i kesinlikle kapat!
  morseActive = false;
  morseLedPhase = false;
  applyLed(false);
  addLog("Mors tamamlandi");
}

static void tickMorse() {
  if (!morseActive || (long)(millis() - morseNextMs) < 0) return;

  if (morseCodeLen == 0) {
    startMorseChar();
    return;
  }

  if (morseLedPhase) {
    // Sembol bitti -> kapat ve ara ver
    morseLedPhase = false;
    applyLed(false);
    morseSymIdx++;
    if (morseSymIdx < morseCodeLen) {
      morseNextMs = millis() + (uint32_t)morseDotMs;  // semboller arasi 1 birim
    } else {
      morseIdx++;
      morseCodeLen = 0;
      morseNextMs = millis() + (uint32_t)morseDotMs * 3UL;  // harfler arasi 3 birim
    }
  } else {
    // Ara bitti -> sonraki sembol
    if (morseSymIdx < morseCodeLen) {
      char sym = morseCodeBuf[morseSymIdx];
      morseLedPhase = true;
      applyLed(true);
      morseNextMs = millis() + (sym == '-' ? (uint32_t)morseDotMs * 3UL : (uint32_t)morseDotMs);
    } else {
      startMorseChar();
    }
  }
}

static String jsonEscape(const String& s) {
  String out;
  out.reserve(s.length() + 4);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '\\') out += F("\\\\");
    else if (c == '"') out += F("\\\"");
    else if (c == '\n') out += F("\\n");
    else if (c == '\r') continue;
    else if (c == '\t') out += ' ';
    else if ((uint8_t)c >= 0x20) out += c;
  }
  return out;
}

static String normalizeAsciiTR(const String& s) {
  String out;
  out.reserve(s.length());
  for (size_t i = 0; i < s.length(); i++) {
    uint8_t c = (uint8_t)s[i];
    if (c == 0xC3 && i + 1 < s.length()) {
      uint8_t n = (uint8_t)s[++i];
      if (n == 0x87 || n == 0xA7) out += 'C';
      else if (n == 0x96 || n == 0xB6) out += 'O';
      else if (n == 0x9C || n == 0xBC) out += 'U';
      continue;
    }
    if (c == 0xC4 && i + 1 < s.length()) {
      uint8_t n = (uint8_t)s[++i];
      if (n == 0x9E || n == 0x9F) out += 'G';
      else if (n == 0xB0 || n == 0xB1) out += 'I';
      continue;
    }
    if (c == 0xC5 && i + 1 < s.length()) {
      uint8_t n = (uint8_t)s[++i];
      if (n == 0x9E || n == 0x9F) out += 'S';
      continue;
    }
    if (c >= 'a' && c <= 'z') out += (char)(c - 32);
    else if (c >= 0x20 && c <= 0x7E) out += (char)c;
  }
  return out;
}

// ===== S25 Piyano Arayuzu (gzip PROGMEM: index_html_gz.h) =====

// ===== API Handlers =====
static void sendStatusJson() {
  String j;
  j.reserve(960);
  j += F("{\"chipId\":\"0x");
  j += String(ESP.getChipId(), HEX);
  j += F("\",\"mac\":\"");
  j += WiFi.macAddress();
  j += F("\",\"ssid\":\"");
  j += jsonEscape(WiFi.SSID());
  j += F("\",\"ip\":\"");
  j += WiFi.localIP().toString();
  j += F("\",\"gw\":\"");
  j += WiFi.gatewayIP().toString();
  j += F("\",\"dns\":\"");
  j += WiFi.dnsIP().toString();
  j += F("\",\"rssi\":");
  j += WiFi.RSSI();
  j += F(",\"ch\":");
  j += WiFi.channel();
  j += F(",\"uptime\":");
  j += millis() / 1000UL;
  j += F(",\"heap\":");
  j += ESP.getFreeHeap();
  j += F(",\"frag\":");
  j += ESP.getHeapFragmentation();
  j += F(",\"maxBlk\":");
  j += ESP.getMaxFreeBlockSize();
  j += F(",\"cpuMHz\":");
  j += ESP.getCpuFreqMHz();
  j += F(",\"flashKB\":");
  j += ESP.getFlashChipRealSize() / 1024;
  j += F(",\"ledOn\":");
  j += ledOn ? F("true") : F("false");
  j += F(",\"btnDown\":");
  j += (digitalRead(PIN_FLASH) == LOW) ? F("true") : F("false");
  j += F(",\"btnSeq\":");
  j += btnPressSeq;
  j += F(",\"morseActive\":");
  j += morseActive ? F("true") : F("false");
  j += F(",\"bestMs\":");
  j += bestReactionMs;
  j += F(",\"games\":");
  j += reactionGames;
  j += F(",\"melLen\":");
  j += melodyLen;
  j += F(",\"melRev\":");
  j += melodyRev;
  j += F(",\"rst\":\"");
  j += jsonEscape(ESP.getResetReason());
  j += F("\",\"inet\":\"");
  j += jsonEscape(lastInetStatus);
  j += F("\",\"inetMs\":");
  j += lastInetMs;
  j += F(",\"pubIp\":\"");
  j += jsonEscape(lastPublicIp);
  j += F("\",\"logs\":[");
  for (uint8_t i = 0; i < logCount; i++) {
    uint8_t idx = (logHead + LOG_CAP - 1 - i) % LOG_CAP;
    if (i > 0) j += ',';
    j += F("{\"t\":");
    j += logSec[idx];
    j += F(",\"m\":\"");
    j += jsonEscape(logBuf[idx]);
    j += F("\"}");
  }
  j += F("]}");
  server.send(200, "application/json; charset=utf-8", j);
}

static void handleLed() {
  String st = server.arg("state");
  st.toLowerCase();
  pulseActive = false;
  stopMorse(true);
  if (st == "on" || st == "1") {
    applyLed(true);
    addLog("LED -> ACIK");
  } else if (st == "off" || st == "0") {
    applyLed(false);
    addLog("LED -> KAPALI");
  } else if (st == "toggle") {
    applyLed(!ledOn);
    addLog(ledOn ? "LED -> ACIK (toggle)" : "LED -> KAPALI (toggle)");
  } else if (st == "pulse") {
    pulseActive = true;
    pulseStepsLeft = 4;  // 2x ac-kapa (bitince kapali!)
    pulseEndMs = millis() + 90;
    applyLed(true);
  } else {
    server.send(400, "application/json", "{\"ok\":false,\"err\":\"state\"}");
    return;
  }
  server.send(200, "application/json", ledOn ? "{\"ok\":true,\"ledOn\":true}" : "{\"ok\":true,\"ledOn\":false}");
}

static void handleMorse() {
  if (server.hasArg("stop")) {
    stopMorse(false);
    server.send(200, "application/json", "{\"ok\":true,\"active\":false}");
    return;
  }
  String raw = server.arg("text");
  raw.trim();
  String clean = normalizeAsciiTR(raw);
  if (clean.length() > 48) clean = clean.substring(0, 48);
  if (clean.length() == 0) {
    server.send(400, "application/json", "{\"ok\":false,\"err\":\"text\"}");
    return;
  }
  int wpm = server.arg("wpm").toInt();
  if (wpm < 6 || wpm > 24) wpm = 12;

  pulseActive = false;
  stopMorse(true);
  morseDotMs = (uint16_t)(1200 / wpm);
  strncpy(morseText, clean.c_str(), sizeof(morseText) - 1);
  morseText[sizeof(morseText) - 1] = '\0';
  morseTextLen = strlen(morseText);
  morseIdx = 0;
  morseSymIdx = 0;
  morseCodeLen = 0;
  morseActive = true;
  addLog("Mors: " + clean + " (" + String(wpm) + " WPM)");
  startMorseChar();
  server.send(200, "application/json", "{\"ok\":true,\"active\":true}");
}

static void handleScore() {
  if (server.hasArg("reset")) {
    bestReactionMs = 0;
    reactionGames = 0;
    addLog("Refleks rekoru sifirlandi");
    server.send(200, "application/json", "{\"ok\":true,\"best\":0,\"games\":0}");
    return;
  }
  if (server.hasArg("ms")) {
    long ms = server.arg("ms").toInt();
    if (ms >= 50 && ms <= 10000) {
      reactionGames++;
      if (bestReactionMs == 0 || (uint32_t)ms < bestReactionMs) {
        bestReactionMs = (uint32_t)ms;
        addLog("Yeni refleks rekoru: " + String(bestReactionMs) + " ms");
      }
    }
  }
  String out = "{\"ok\":true,\"best\":" + String(bestReactionMs) + ",\"games\":" + String(reactionGames) + "}";
  server.send(200, "application/json", out);
}

static void handleMelodyGet() {
  String out;
  out.reserve(64 + melodyLen * 28);
  out += F("{\"ok\":true,\"rev\":");
  out += melodyRev;
  out += F(",\"notes\":[");
  for (uint8_t i = 0; i < melodyLen; i++) {
    if (i > 0) out += ',';
    out += F("{\"midi\":");
    out += melodyBuf[i].midi;
    out += F(",\"t\":");
    out += melodyBuf[i].t;
    out += F(",\"d\":");
    out += melodyBuf[i].d;
    out += '}';
  }
  out += F("]}");
  server.send(200, "application/json", out);
}

static void handleMelodyPost() {
  String data = server.arg("data");
  data.trim();
  if (data.length() == 0) {
    melodyLen = 0;
    melodyRev++;
    server.send(200, "application/json", "{\"ok\":true,\"len\":0}");
    return;
  }
  uint8_t n = 0;
  int pos = 0;
  while (pos < (int)data.length() && n < MELODY_CAP) {
    int comma = data.indexOf(',', pos);
    if (comma < 0) comma = data.length();
    String tok = data.substring(pos, comma);
    int c1 = tok.indexOf(':');
    int c2 = tok.indexOf(':', c1 + 1);
    if (c1 > 0 && c2 > c1 + 1) {
      int midi = tok.substring(0, c1).toInt();
      long t = tok.substring(c1 + 1, c2).toInt();
      long d = tok.substring(c2 + 1).toInt();
      if (midi >= 24 && midi <= 108 && t >= 0 && t <= 65000 && d >= 40 && d <= 8000) {
        melodyBuf[n].midi = (uint8_t)midi;
        melodyBuf[n].t = (uint16_t)t;
        melodyBuf[n].d = (uint16_t)d;
        n++;
      }
    }
    pos = comma + 1;
  }
  melodyLen = n;
  melodyRev++;
  addLog("Melodi kaydedildi: " + String(melodyLen) + " nota");
  server.send(200, "application/json", "{\"ok\":true,\"len\":" + String(melodyLen) + "}");
}

static void handleScan() {
  int n = WiFi.scanNetworks(false, true);
  if (n < 0) n = 0;
  // Basit siralamayla en guclu en fazla 12 agi dondur
  int cap = n > 12 ? 12 : n;
  int idx[12];
  bool used[48];
  int maxN = n > 48 ? 48 : n;
  for (int i = 0; i < maxN; i++) used[i] = false;
  for (int k = 0; k < cap; k++) {
    int best = -1;
    int bestRssi = -999;
    for (int i = 0; i < maxN; i++) {
      if (!used[i] && WiFi.RSSI(i) > bestRssi) {
        bestRssi = WiFi.RSSI(i);
        best = i;
      }
    }
    if (best < 0) { cap = k; break; }
    used[best] = true;
    idx[k] = best;
  }
  String out;
  out.reserve(128 + cap * 72);
  out += F("{\"ok\":true,\"nets\":[");
  for (int k = 0; k < cap; k++) {
    int i = idx[k];
    if (k > 0) out += ',';
    out += F("{\"ssid\":\"");
    out += jsonEscape(WiFi.SSID(i));
    out += F("\",\"rssi\":");
    out += WiFi.RSSI(i);
    out += F(",\"ch\":");
    out += WiFi.channel(i);
    out += F(",\"enc\":");
    out += (WiFi.encryptionType(i) == ENC_TYPE_NONE) ? F("false") : F("true");
    out += '}';
  }
  out += F("]}");
  WiFi.scanDelete();
  addLog("Wi-Fi tarama: " + String(n) + " ag");
  server.send(200, "application/json; charset=utf-8", out);
}

static void handleInetTest() {
  WiFiClient client;
  client.setTimeout(3500);
  unsigned long t0 = millis();
  if (!client.connect("api.ipify.org", 80)) {
    lastInetMs = (int)(millis() - t0);
    lastInetStatus = "Baglanti basarisiz";
    lastPublicIp = "-";
    addLog("Internet testi BASARISIZ");
    server.send(502, "application/json", "{\"ok\":false,\"err\":\"connect\"}");
    return;
  }
  client.print(F("GET / HTTP/1.0\r\nHost: api.ipify.org\r\nConnection: close\r\n\r\n"));
  String resp;
  resp.reserve(320);
  unsigned long deadline = millis() + 4000;
  while (millis() < deadline && (client.connected() || client.available())) {
    while (client.available()) {
      char c = (char)client.read();
      if (resp.length() < 512) resp += c;
    }
    yield();
  }
  client.stop();
  lastInetMs = (int)(millis() - t0);

  int hdrEnd = resp.indexOf("\r\n\r\n");
  String body = (hdrEnd >= 0) ? resp.substring(hdrEnd + 4) : "";
  body.trim();
  if (resp.startsWith("HTTP/1.1 200") || resp.startsWith("HTTP/1.0 200")) {
    lastInetStatus = "HTTP 200 OK";
    lastPublicIp = body.length() > 0 && body.length() <= 45 ? body : "?";
    addLog("Internet OK (" + String(lastInetMs) + "ms) " + lastPublicIp);
    String out = "{\"ok\":true,\"status\":\"HTTP 200 OK\",\"ms\":" + String(lastInetMs) + ",\"publicIp\":\"" + jsonEscape(lastPublicIp) + "\"}";
    server.send(200, "application/json", out);
  } else {
    lastInetStatus = "HTTP hata";
    lastPublicIp = "-";
    addLog("Internet HTTP hata (" + String(lastInetMs) + "ms)");
    server.send(502, "application/json", "{\"ok\":false,\"err\":\"http\"}");
  }
}

static void handleNote() {
  String msg = server.arg("msg");
  msg.trim();
  if (msg.length() > 64) msg = msg.substring(0, 64);
  if (msg.length() == 0) {
    server.send(400, "application/json", "{\"ok\":false}");
    return;
  }
  addLog("NOTE: " + msg);
  server.send(200, "application/json", "{\"ok\":true}");
}

static void handleRestart() {
  addLog("Web uzerinden restart...");
  server.send(200, "application/json", "{\"ok\":true}");
  delay(250);
  ESP.restart();
}

void setup() {
  // ILK IS: mavi LED'i hemen kapat!
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, HIGH);
  ledOn = false;

  pinMode(PIN_FLASH, INPUT_PULLUP);
  Serial.begin(115200);
  delay(150);

  Serial.println();
  Serial.println(F("=== NodeMCU Piyano (S25) Basliyor (LED=KAPALI) ==="));

  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.hostname(HOSTNAME);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  Serial.print(F("Wi-Fi baglaniyor: "));
  Serial.println(WIFI_SSID);
  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) {
    delay(250);
    Serial.print('.');
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.print(F("WIFI_CONNECTED IP="));
    Serial.print(WiFi.localIP());
    Serial.print(F(" RSSI="));
    Serial.print(WiFi.RSSI());
    Serial.print(F(" CH="));
    Serial.println(WiFi.channel());
    if (MDNS.begin(HOSTNAME)) {
      MDNS.addService("http", "tcp", 80);
      Serial.println(F("MDNS=http://nodemcu.local"));
    }
    addLog("Wi-Fi baglandi: " + WiFi.localIP().toString());
  } else {
    Serial.print(F("WIFI_FAIL status="));
    Serial.println((int)WiFi.status());
    addLog("Wi-Fi baglanti hatasi: " + String((int)WiFi.status()));
  }

  server.on("/", HTTP_GET, []() {
    server.sendHeader("Content-Encoding", "gzip");
    server.sendHeader("Cache-Control", "no-cache");
    server.send_P(200, "text/html; charset=utf-8", (PGM_P)INDEX_HTML_GZ, INDEX_HTML_GZ_LEN);
  });
  server.on("/api/status", HTTP_GET, sendStatusJson);
  server.on("/api/led", HTTP_ANY, handleLed);
  server.on("/api/morse", HTTP_ANY, handleMorse);
  server.on("/api/score", HTTP_ANY, handleScore);
  server.on("/api/melody", HTTP_GET, handleMelodyGet);
  server.on("/api/melody", HTTP_POST, handleMelodyPost);
  server.on("/api/scan", HTTP_GET, handleScan);
  server.on("/api/inet", HTTP_GET, handleInetTest);
  server.on("/api/note", HTTP_ANY, handleNote);
  server.on("/api/restart", HTTP_POST, handleRestart);
  server.onNotFound([]() {
    server.send(404, "application/json", "{\"err\":\"not found\"}");
  });
  server.begin();
  Serial.println(F("HTTP_READY port=80"));
}

void loop() {
  server.handleClient();
  MDNS.update();
  tickMorse();

  // Tek seferlik 2x test pulse (bitince LED kesinlikle kapali!)
  if (pulseActive && (long)(millis() - pulseEndMs) >= 0) {
    pulseStepsLeft--;
    if (pulseStepsLeft == 0) {
      applyLed(false);
      pulseActive = false;
    } else {
      applyLed(!ledOn);
      pulseEndMs = millis() + 90;
    }
  }

  // FLASH (GPIO0) tusunu debounce ile yakala (Refleks oyunu + log)
  bool btn = (digitalRead(PIN_FLASH) == LOW);
  if (btn != lastBtnPressed && millis() - btnLastMs > 30) {
    btnLastMs = millis();
    lastBtnPressed = btn;
    if (btn) {
      btnPressSeq++;
      addLog("FLASH (GPIO0) basildi");
    }
  }

  while (Serial.available() > 0) {
    char c = Serial.read();
    if (c == 'i' || c == 'I') {
      Serial.print(F("IP="));
      Serial.print(WiFi.localIP());
      Serial.print(F(" STATUS="));
      Serial.print((int)WiFi.status());
      Serial.print(F(" RSSI="));
      Serial.print(WiFi.RSSI());
      Serial.print(F(" HEAP="));
      Serial.print(ESP.getFreeHeap());
      Serial.print(F(" LED="));
      Serial.println(ledOn ? F("ON") : F("OFF"));
    } else if (c == '0') {
      pulseActive = false;
      stopMorse(true);
      applyLed(false);
      addLog("LED -> KAPALI (serial)");
    } else if (c == '1') {
      pulseActive = false;
      stopMorse(true);
      applyLed(true);
      addLog("LED -> ACIK (serial)");
    }
  }
}
