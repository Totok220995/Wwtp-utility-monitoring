#include <WiFi.h>
#include <WebServer.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <Preferences.h>
#include <BluetoothSerial.h>

Preferences prefs;
BluetoothSerial SerialBT;

const char* BT_DEVICE_NAME = "ESP32_UTL_0001";
const char* DEFAULT_SSID   = "REALME TURBO";
const char* DEFAULT_PASS   = "08082012";

String gSsid = "";
String gPass = "";

const uint16_t TCP_PORT = 8081;
WiFiServer server(TCP_PORT);
WiFiClient client;

// Web server HTTP (port 80) untuk dashboard HTML -> http://IP/data
WebServer web(80);
bool webStarted = false;

const uint8_t LCD_ADDR = 0x27;
const int PIN_SDA = 21;
const int PIN_SCL = 22;
LiquidCrystal_I2C lcd(LCD_ADDR, 20, 4);

const unsigned long WIFI_RETRY_MS   = 5000;
const unsigned long SEND_INTERVAL_MS = 2000;
unsigned long lastWiFiRetryMs = 0;
unsigned long lastSendMs      = 0;

// Contoh variabel data sensor / utility
float sensorVal1 = 0.0;
int sensorVal2   = 0;

void readAllSensors() {
  // Sesuaikan pembacaan sensor atau data utility Anda di sini
  sensorVal1 = analogRead(34) * (3.3 / 4095.0);
  sensorVal2++;
}

String buildUtilityPayload() {
  // Pastikan fungsi ini selalu mengembalikan String
  String payload = "{\"v1\":" + String(sensorVal1, 2) +
                   ",\"cnt\":" + String(sensorVal2) + "}\n";
  return payload;
}

void handleRoot() {
  String html = "<!DOCTYPE html><html><head><meta charset='utf-8'>"
                "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                "<title>ESP32 Utility</title></head><body>"
                "<h2>ESP32 Utility Dashboard</h2>"
                "<p>IP: " + WiFi.localIP().toString() + "</p>"
                "<p>TCP Port: " + String(TCP_PORT) + "</p>"
                "<p><a href='/data'>Lihat Data (/data)</a></p>"
                "</body></html>";
  web.send(200, "text/html", html);
}

void handleData() {
  String json = buildUtilityPayload();
  web.send(200, "application/json", json);
}

void startServersIfConnected() {
  if (WiFi.status() == WL_CONNECTED && !webStarted) {
    server.begin();
    web.on("/", handleRoot);
    web.on("/data", handleData);
    web.begin();
    webStarted = true;

    Serial.print("WiFi terhubung. IP: ");
    Serial.println(WiFi.localIP());

    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("IP: " + WiFi.localIP().toString());
    lcd.setCursor(0, 1);
    lcd.print("TCP :" + String(TCP_PORT) + " HTTP:80");
  }
}

void connectWiFiInitial() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(gSsid.c_str(), gPass.c_str());

  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("WiFi: ");
  lcd.print(gSsid);
  lcd.setCursor(0, 1);
  lcd.print("Menghubungkan...");

  unsigned long startAttempt = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - startAttempt < 15000) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();
  startServersIfConnected();
}

void setup() {
  Serial.begin(115200);
  Wire.begin(PIN_SDA, PIN_SCL);

  lcd.init();
  lcd.backlight();
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("ESP32 Utility Init");

  prefs.begin("esp32util", false);
  gSsid = prefs.getString("ssid", DEFAULT_SSID);
  gPass = prefs.getString("pass", DEFAULT_PASS);

  SerialBT.begin(BT_DEVICE_NAME);
  Serial.println("Bluetooth siap: " + String(BT_DEVICE_NAME));

  connectWiFiInitial();
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    webStarted = false;
    if (millis() - lastWiFiRetryMs >= WIFI_RETRY_MS) {
      lastWiFiRetryMs = millis();
      WiFi.reconnect();
    }
    delay(50);
    return;
  }

  startServersIfConnected();
  web.handleClient();

  WiFiClient newClient = server.available();
  if (newClient) {
    if (client && client.connected()) {
      client.stop();
    }
    client = newClient;
    Serial.println("Client VB6 terhubung ke UTILITY");
  }

  if (millis() - lastSendMs >= SEND_INTERVAL_MS) {
    lastSendMs = millis();
    readAllSensors();

    if (client && client.connected()) {
      String data = buildUtilityPayload();
      client.print(data);
      Serial.print("Kirim UTL: " + data);
    }
  }
}
