// ESP32 Utility : status pompa lewat Bluetooth + WiFi
// Board: ESP32 Dev Module (ESP32 klasik). Jika "Sketch too big": Tools > Partition Scheme > Huge APP.
#include <WiFi.h>
#include <WebServer.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <Preferences.h>
#include <BluetoothSerial.h>

const char* BT_DEVICE_NAME = "ESP32_UTL_0001";
const char* DEFAULT_SSID   = "REALME TURBO";
const char* DEFAULT_PASS   = "08082012";
const char* PREF_NS        = "esp32util";
const uint16_t TCP_PORT    = 8081;

// Urutan pompa: SUM1, SUM2, SUM3, SUM4, DIS1, DIS2, UV1, UV2
const int N = 8;
const char* PUMP_KEYS[N] = {"SUM1", "SUM2", "SUM3", "SUM4", "DIS1", "DIS2", "UV1", "UV2"};
const int PIN_RUN[N]     = {13, 14, 16, 17, 18, 19, 23, 4};
const int PIN_TRP[N]     = {25, 26, 27, 32, 33, 34, 35, 15};
// Pin 34 dan 35 tidak punya pull-up internal: wajib resistor 10k ke 3V3.

const bool ACTIVE_LOW_RUN  = true;
const bool ACTIVE_LOW_TRIP = true;

const int PIN_SDA = 21;
const int PIN_SCL = 22;
LiquidCrystal_I2C lcd(0x27, 20, 4);

Preferences prefs;
BluetoothSerial SerialBT;
WiFiServer server(TCP_PORT);
WiFiClient client;
WebServer web(80);

String gSsid, gPass, btLineBuf;
int mRun[N] = {0};
int mTrp[N] = {0};
unsigned long lastSendMs = 0;
unsigned long lastWiFiRetryMs = 0;
const unsigned long SEND_INTERVAL_MS = 1000;
const unsigned long WIFI_RETRY_MS = 15000;

String pad20(String s) {
  if (s.length() > 20) return s.substring(0, 20);
  while (s.length() < 20) s += " ";
  return s;
}

void lcdLine(int row, const String& text) {
  lcd.setCursor(0, row);
  lcd.print(pad20(text));
}

int readStatusPin(int pin, bool activeLow) {
  int val = digitalRead(pin);
  return (val == (activeLow ? LOW : HIGH)) ? 1 : 0;
}

void readAllSensors() {
  for (int i = 0; i < N; i++) {
    mRun[i] = readStatusPin(PIN_RUN[i], ACTIVE_LOW_RUN);
    mTrp[i] = readStatusPin(PIN_TRP[i], ACTIVE_LOW_TRIP);
  }
}

// Format satu baris: KUNCI:run:trip|KUNCI:run:trip|...
String buildPayload() {
  String payload = "";
  for (int i = 0; i < N; i++) {
    payload += String(PUMP_KEYS[i]) + ":" + String(mRun[i]) + ":" + String(mTrp[i]);
    if (i < N - 1) payload += "|";
  }
  payload += "\n";
  return payload;
}

void updateLcd() {
  lcdLine(0, WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString()
                                           : String("WIFI OFF - BT AKTIF"));
  String line3 = "", line4 = "";
  int trips = 0;
  for (int i = 0; i < N; i++) {
    if (!mTrp[i]) continue;
    String &target = (trips < 4) ? line3 : line4;
    if (target.length() > 0) target += ",";
    target += PUMP_KEYS[i];
    trips++;
  }
  lcdLine(1, trips ? "STATUS POMPA : TRIP" : "STATUS POMPA : AMAN");
  lcdLine(2, line3);
  lcdLine(3, line4);
}

// ----- Laporan WiFi & IP ke Serial Monitor dan Serial Bluetooth -----
void kirimInfoWiFi() {
  String info;
  if (WiFi.status() == WL_CONNECTED) {
    info = "OK WIFI TERHUBUNG | SSID: " + gSsid + " | IP: " + WiFi.localIP().toString();
  } else {
    info = "WIFI BELUM TERHUBUNG | SSID: " + gSsid;
  }
  Serial.println(info);
  if (SerialBT.hasClient()) SerialBT.println(info);
}

// ----- WiFi (tidak menahan program, Bluetooth tetap jalan) -----
void startWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(gSsid.c_str(), gPass.c_str());
}

// ----- Perintah lewat Bluetooth -----
void handleBtCommand(String cmd) {
  cmd.trim();
  if (cmd.length() == 0) return;
  if (cmd.startsWith("WIFI:")) {
    String body = cmd.substring(5);
    int sep = body.indexOf('|');
    if (sep <= 0) { SerialBT.println("FORMAT: WIFI:SSID|PASSWORD"); return; }
    gSsid = body.substring(0, sep);
    gPass = body.substring(sep + 1);
    gSsid.trim();
    gPass.trim();
    prefs.begin(PREF_NS, false);
    prefs.putString("ssid", gSsid);
    prefs.putString("pass", gPass);
    prefs.end();
    SerialBT.println("TERSIMPAN -> SSID: " + gSsid);
    WiFi.disconnect();
    startWiFi();
  } else if (cmd.equalsIgnoreCase("GETWIFI")) {
    kirimInfoWiFi();
    SerialBT.println("PORT TCP: " + String(TCP_PORT));
  } else if (cmd.equalsIgnoreCase("RECONNECT")) {
    SerialBT.println("MENCOBA KONEK ULANG...");
    WiFi.reconnect();
  } else {
    SerialBT.println("PERINTAH: WIFI:SSID|PASS | GETWIFI | RECONNECT");
  }
}

void pollBluetooth() {
  while (SerialBT.available()) {
    char c = (char)SerialBT.read();
    if (c == '\n') {
      handleBtCommand(btLineBuf);
      btLineBuf = "";
    } else if (c != '\r' && btLineBuf.length() < 120) {
      btLineBuf += c;
    }
  }
}

// ----- HTTP (mode WiFi): http://IP/data -----
void sendCors() {
  web.sendHeader("Access-Control-Allow-Origin", "*");
  web.sendHeader("Access-Control-Allow-Methods", "GET, OPTIONS");
  web.sendHeader("Access-Control-Allow-Headers", "*");
  web.sendHeader("Access-Control-Allow-Private-Network", "true");
  web.sendHeader("Cache-Control", "no-store");
}

void handleData() {
  readAllSensors();
  String json = "{\"pumps\":[";
  for (int i = 0; i < N; i++) {
    json += "{\"k\":\"" + String(PUMP_KEYS[i]) + "\",\"run\":" + String(mRun[i]) + ",\"trip\":" + String(mTrp[i]) + "}";
    if (i < N - 1) json += ",";
  }
  json += "]}";
  sendCors();
  web.send(200, "application/json", json);
}

void handleRoot() {
  sendCors();
  web.send(200, "text/plain", "ESP32 Utility OK. Data: /data");
}

void handleNotFound() {
  sendCors();
  if (web.method() == HTTP_OPTIONS) web.send(204);
  else web.send(404, "text/plain", "Not found");
}

void setup() {
  Serial.begin(115200);
  for (int i = 0; i < N; i++) {
    pinMode(PIN_RUN[i], (PIN_RUN[i] >= 34 || !ACTIVE_LOW_RUN) ? INPUT : INPUT_PULLUP);
    pinMode(PIN_TRP[i], (PIN_TRP[i] >= 34 || !ACTIVE_LOW_TRIP) ? INPUT : INPUT_PULLUP);
  }

  Wire.begin(PIN_SDA, PIN_SCL);
  lcd.init();
  lcd.backlight();
  lcdLine(0, "MEMULAI...");
  lcdLine(1, BT_DEVICE_NAME);

  prefs.begin(PREF_NS, false);
  gSsid = prefs.getString("ssid", DEFAULT_SSID);
  gPass = prefs.getString("pass", DEFAULT_PASS);
  prefs.end();

  SerialBT.begin(BT_DEVICE_NAME);
  startWiFi();

  web.on("/", handleRoot);
  web.on("/data", handleData);
  web.onNotFound(handleNotFound);
  web.begin();
  server.begin();
}

void loop() {
  pollBluetooth();
  bool wifiOk = WiFi.status() == WL_CONNECTED;

  // kirim IP saat WiFi baru tersambung, dan saat Bluetooth baru tersambung
  static bool wifiDulu = false, btDulu = false;
  static unsigned long btSejak = 0;
  bool btOk = SerialBT.hasClient();
  if (wifiOk != wifiDulu) { wifiDulu = wifiOk; kirimInfoWiFi(); }
  if (btOk && !btDulu) btSejak = millis() | 1;
  btDulu = btOk;
  if (btSejak && millis() - btSejak >= 1500) { btSejak = 0; kirimInfoWiFi(); }

  if (wifiOk) {
    web.handleClient();
    WiFiClient newClient = server.available();
    if (newClient) {
      if (client && client.connected()) client.stop();
      client = newClient;
      Serial.println("Client VB6 terhubung");
    }
  } else if (millis() - lastWiFiRetryMs >= WIFI_RETRY_MS) {
    lastWiFiRetryMs = millis();
    WiFi.reconnect();
  }

  if (millis() - lastSendMs >= SEND_INTERVAL_MS) {
    lastSendMs = millis();
    readAllSensors();
    String data = buildPayload();
    if (SerialBT.hasClient()) SerialBT.print(data);      // Bluetooth
    if (client && client.connected()) client.print(data); // TCP (VB6)
    Serial.print(data);
    updateLcd();
  }
  delay(5);
}
