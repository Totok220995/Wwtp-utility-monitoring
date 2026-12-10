#include <WiFi.h>
#include <WebServer.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <Preferences.h>
#include <BluetoothSerial.h>

Preferences prefs;
BluetoothSerial SerialBT;

const char* BT_DEVICE_NAME = "ESP32_WWT_8080";
const char* DEFAULT_SSID   = "REALME TURBO";
const char* DEFAULT_PASS   = "08082012";

String gSsid = "";
String gPass = "";

const uint16_t TCP_PORT = 8080;
WiFiServer server(TCP_PORT);
WiFiClient client;

// Web server HTTP (port 80) untuk dashboard HTML -> http://IP/data
WebServer web(80);
bool webStarted = false;

const uint8_t LCD_ADDR = 0x27;
const int PIN_SDA = 21;
const int PIN_SCL = 22;
LiquidCrystal_I2C lcd(LCD_ADDR, 20, 4);

// Urutan pompa WWT: INF1, INF2, PIT1, PIT2, SEC1, SEC2
const int PIN_RUN[6] = {13, 14, 16, 17, 18, 19};
const int PIN_TRP[6] = {25, 26, 27, 32, 33, 34};
const char* PUMP_KEYS[6] = {"INF1", "INF2", "PIT1", "PIT2", "SEC1", "SEC2"};

const bool ACTIVE_LOW_RUN  = true;
const bool ACTIVE_LOW_TRIP = true;

unsigned long lastSendMs = 0;
unsigned long lastWiFiRetryMs = 0;
const unsigned long SEND_INTERVAL_MS = 1000;
const unsigned long WIFI_RETRY_MS = 5000;

int mRun[6] = {0};
int mTrp[6] = {0};
String btLineBuf = "";

String pad20(const String& s) {
  String out = s;
  if (out.length() > 20) {
    return out.substring(0, 20);
  }
  while (out.length() < 20) {
    out += " ";
  }
  return out;
}

void loadWiFiConfig() {
  prefs.begin("wifi_cfg", true);
  gSsid = prefs.getString("ssid", DEFAULT_SSID);
  gPass = prefs.getString("pass", DEFAULT_PASS);
  prefs.end();
}

void saveWiFiConfig(const String& newSsid, const String& newPass) {
  prefs.begin("wifi_cfg", false);
  prefs.putString("ssid", newSsid);
  prefs.putString("pass", newPass);
  prefs.end();
  gSsid = newSsid;
  gPass = newPass;
}

void connectWiFiNow() {
  if (client && client.connected()) {
    client.stop();
  }
  WiFi.disconnect(true);
  delay(200);
  WiFi.mode(WIFI_AP_STA);
  WiFi.begin(gSsid.c_str(), gPass.c_str());

  lcd.setCursor(0, 0);
  lcd.print(pad20("KONEK WIFI..."));
  lcd.setCursor(0, 2);
  lcd.print(pad20("SSID:" + gSsid));

  unsigned long startMs = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - startMs < 10000)) {
    delay(300);
    if (SerialBT.available()) break;
  }

  if (WiFi.status() == WL_CONNECTED) {
    server.begin();
    if (!webStarted) {
      web.begin();
      webStarted = true;
    }
    Serial.println("\nWiFi Terhubung! IP: " + WiFi.localIP().toString());
    SerialBT.println("OK WIFI TERHUBUNG | IP: " + WiFi.localIP().toString());
  } else {
    Serial.println("\nGagal konek WiFi ke: " + gSsid);
    SerialBT.println("GAGAL KONEK WIFI KE: " + gSsid);
  }
}

void handleBtCommand(String cmd) {
  cmd.trim();
  if (cmd.length() == 0) return;

  if (cmd.startsWith("WIFI:")) {
    String body = cmd.substring(5);
    int sep = body.indexOf('|');
    if (sep > 0) {
      String newSsid = body.substring(0, sep);
      String newPass = body.substring(sep + 1);
      newSsid.trim();
      newPass.trim();

      if (newSsid.length() > 0) {
        saveWiFiConfig(newSsid, newPass);
        SerialBT.println("TERSIMPAN -> SSID: " + gSsid);
        connectWiFiNow();
      } else {
        SerialBT.println("ERROR: SSID KOSONG");
      }
    } else {
      SerialBT.println("FORMAT: WIFI:SSID|PASSWORD");
    }
  } else if (cmd.equalsIgnoreCase("GETWIFI")) {
    SerialBT.println("SSID: " + gSsid + " | PORT: " + String(TCP_PORT));
  } else if (cmd.equalsIgnoreCase("RECONNECT")) {
    SerialBT.println("MENCOBA KONEK ULANG...");
    connectWiFiNow();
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
    } else if (c != '\r') {
      btLineBuf += c;
    }
  }
}

int readStatusPin(int pin, bool activeLow) {
  int val = digitalRead(pin);
  if (activeLow) {
    return (val == LOW) ? 1 : 0;
  }
  return (val == HIGH) ? 1 : 0;
}

void readAllSensors() {
  for (int i = 0; i < 6; i++) {
    mRun[i] = readStatusPin(PIN_RUN[i], ACTIVE_LOW_RUN);
    mTrp[i] = readStatusPin(PIN_TRP[i], ACTIVE_LOW_TRIP);
  }
}

String buildWwtpPayload() {
  String payload = "";
  for (int i = 0; i < 6; i++) {
    payload += String(PUMP_KEYS[i]) + ":" + String(mRun[i]) + ":" + String(mTrp[i]);
    if (i < 5) {
      payload += "|";
    }
  }
  payload += "\n";
  return payload;
}

void updateLcdWwtp() {
  String ipStr = (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString() : "0.0.0.0";

  // Baris 1: IP saja (isi ke dashboard HTML tanpa port)
  lcd.setCursor(0, 0);
  lcd.print(pad20(ipStr));

  String line3 = "";
  String line4 = "";
  int tripCount = 0;

  for (int i = 0; i < 6; i++) {
    if (mTrp[i] == 1) {
      String item = String(PUMP_KEYS[i]);
      if (tripCount < 3) {
        if (line3.length() > 0) line3 += ",";
        line3 += item;
      } else {
        if (line4.length() > 0) line4 += ",";
        line4 += item;
      }
      tripCount++;
    }
  }

  // Baris 2: STATUS POMPA : AMAN / TRIP
  lcd.setCursor(0, 1);
  if (tripCount == 0) {
    lcd.print(pad20("STATUS POMPA : AMAN"));
    lcd.setCursor(0, 2);
    lcd.print(pad20(""));
    lcd.setCursor(0, 3);
    lcd.print(pad20(""));
  } else {
    lcd.print(pad20("STATUS POMPA : TRIP"));
    lcd.setCursor(0, 2);
    lcd.print(pad20(line3));
    lcd.setCursor(0, 3);
    lcd.print(pad20(line4));
  }
}

// ===== HTTP untuk dashboard HTML =====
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
  for (int i = 0; i < 6; i++) {
    json += "{\"k\":\"" + String(PUMP_KEYS[i]) + "\",\"run\":" + String(mRun[i]) + ",\"trip\":" + String(mTrp[i]) + "}";
    if (i < 6 - 1) json += ",";
  }
  json += "]}";
  sendCors();
  web.send(200, "application/json", json);
}

void handleRoot() {
  sendCors();
  web.send(200, "text/plain", "ESP32 WWT OK. Data: /data");
}

void handleNotFound() {
  sendCors();
  if (web.method() == HTTP_OPTIONS) {
    web.send(204);
  } else {
    web.send(404, "text/plain", "Not found");
  }
}

void setupWeb() {
  web.on("/", handleRoot);
  web.on("/data", handleData);
  web.onNotFound(handleNotFound);
}

void setupPins() {
  for (int i = 0; i < 6; i++) {
    if (PIN_RUN[i] >= 34) {
      pinMode(PIN_RUN[i], INPUT);
    } else {
      pinMode(PIN_RUN[i], ACTIVE_LOW_RUN ? INPUT_PULLUP : INPUT);
    }

    if (PIN_TRP[i] >= 34) {
      pinMode(PIN_TRP[i], INPUT);
    } else {
      pinMode(PIN_TRP[i], ACTIVE_LOW_TRIP ? INPUT_PULLUP : INPUT);
    }
  }
}

void setup() {
  Serial.begin(115200);
  setupPins();

  Wire.begin(PIN_SDA, PIN_SCL);
  lcd.init();
  lcd.backlight();
  lcd.setCursor(0, 0);
  lcd.print(pad20("0.0.0.0:8080"));
  lcd.setCursor(0, 1);
  lcd.print(pad20("STATUS POMPA : AMAN"));
  lcd.setCursor(0, 2);
  lcd.print(pad20("BT: " + String(BT_DEVICE_NAME)));
  lcd.setCursor(0, 3);
  lcd.print(pad20(""));

  loadWiFiConfig();
  setupWeb();

  SerialBT.begin(BT_DEVICE_NAME);
  Serial.println("Bluetooth aktif: " + String(BT_DEVICE_NAME));

  connectWiFiNow();
}

void loop() {
  pollBluetooth();

  if (WiFi.status() != WL_CONNECTED) {
    lcd.setCursor(0, 0);
    lcd.print(pad20("NO WIFI:8080"));
    if (millis() - lastWiFiRetryMs >= WIFI_RETRY_MS) {
      lastWiFiRetryMs = millis();
      WiFi.reconnect();
    }
    delay(50);
    return;
  }

  web.handleClient();

  WiFiClient newClient = server.available();
  if (newClient) {
    if (client && client.connected()) {
      client.stop();
    }
    client = newClient;
    Serial.println("Client VB6 terhubung ke WWT");
  }

  if (millis() - lastSendMs >= SEND_INTERVAL_MS) {
    lastSendMs = millis();
    readAllSensors();

    if (client && client.connected()) {
      String data = buildWwtpPayload();
      client.print(data);
      Serial.print("Kirim WWT: " + data);
    }

    updateLcdWwtp();
  }
}