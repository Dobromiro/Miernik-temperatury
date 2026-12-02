#include <ESP8266WiFi.h>
#include <DHT.h>

// --- Konfiguracja Wi-Fi ---
const char* WIFI_SSID     = "";
const char* WIFI_PASSWORD = "";

// --- Konfiguracja Zabbix ---
const char* ZABBIX_SERVER = "";
const uint16_t ZABBIX_PORT  = 10051;
const char* ZABBIX_HOST   = "esp8266-am2301"; // Musi dokładnie odpowiadać "Host name" w Zabbixie

// --- Konfiguracja AM2301 (~D4 = GPIO2) ---
#define DHTPIN  2
#define DHTTYPE DHT21 // AM2301 jest kompatybilny z DHT21

const unsigned long SEND_INTERVAL_MS = 30000; // Wysyłka co 30 s

DHT dht(DHTPIN, DHTTYPE);
unsigned long lastSendTime = 0;

void connectWiFi() {
  if (WiFi.status() == WL_CONNECTED) {
    return;
  }

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  Serial.print("Laczenie z Wi-Fi");
  uint8_t attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 40) {
    delay(500);
    Serial.print(".");
    attempts++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("\nPolaczono! IP: %s\n", WiFi.localIP().toString().c_str());
  } else {
    Serial.println("\nBlad polaczenia Wi-Fi.");
  }
}

bool sendZabbixMetric(const char* key, float value) {
  WiFiClient client;
  client.setTimeout(5000);

  if (!client.connect(ZABBIX_SERVER, ZABBIX_PORT)) {
    Serial.printf("Blad polaczenia z Zabbix %s:%u\n", ZABBIX_SERVER, ZABBIX_PORT);
    return false;
  }

  // Payload JSON zgodny z protokołem Zabbix sender / trapper
  char jsonPayload[256];
  int jsonLen = snprintf(
    jsonPayload,
    sizeof(jsonPayload),
    "{\"request\":\"sender data\",\"data\":[{\"host\":\"%s\",\"key\":\"%s\",\"value\":\"%.2f\"}]}",
    ZABBIX_HOST,
    key,
    value
  );

  if (jsonLen <= 0 || jsonLen >= (int)sizeof(jsonPayload)) {
    Serial.println("Blad budowania JSON-a");
    client.stop();
    return false;
  }

  // Nagłówek protokołu Zabbix: "ZBXD\x01" + 8-bajtowa długość payloadu (little-endian)
  uint8_t header[13];
  header[0] = 'Z';
  header[1] = 'B';
  header[2] = 'X';
  header[3] = 'D';
  header[4] = 0x01;

  uint64_t len64 = (uint64_t)jsonLen;
  for (int i = 0; i < 8; i++) {
    header[5 + i] = (uint8_t)((len64 >> (i * 8)) & 0xFF);
  }

  client.write(header, sizeof(header));
  client.write((const uint8_t*)jsonPayload, jsonLen);
  client.flush();

  // Odczyt odpowiedzi serwera Zabbix
  String response = "";
  unsigned long startWait = millis();
  while (millis() - startWait < 3000) {
    while (client.available()) {
      char c = client.read();
      if (isPrintable(c) || c == '{' || c == '}' || c == '"' || c == ':' || c == ',') {
        response += c;
      }
    }
    if (response.indexOf("processed") >= 0 || response.indexOf("failed") >= 0) {
      break;
    }
    delay(10);
  }

  client.stop();
  Serial.printf("Zabbix [%s = %.2f] -> odpowiedz: %s\n", key, value, response.c_str());
  return response.indexOf("\"failed\":0") >= 0;
}

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("\nStart ESP8266 + AM2301 + Zabbix");

  dht.begin();
  connectWiFi();
}

void loop() {
  connectWiFi();

  unsigned long now = millis();
  if (now - lastSendTime >= SEND_INTERVAL_MS || lastSendTime == 0) {
    lastSendTime = now;

    // AM2301 wymaga co najmniej ~2 s między odczytami
    float humidity = dht.readHumidity();
    float temperature = dht.readTemperature();

    if (isnan(humidity) || isnan(temperature)) {
      Serial.println("Blad odczytu z AM2301 (sprawdz polaczenia GND, +3V, D4/GPIO2)");
      return;
    }

    Serial.printf("Odczyt AM2301 -> Temp: %.2f C | Wilgotnosc: %.2f %%\n", temperature, humidity);

    if (WiFi.status() == WL_CONNECTED) {
      sendZabbixMetric("am2301.temp", temperature);
      delay(150);
      sendZabbixMetric("am2301.humidity", humidity);
    }
  }
}