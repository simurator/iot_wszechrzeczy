#include <Arduino.h>
#include <Wire.h>
#include <DHT.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Adafruit_SGP40.h>
#include <WiFi.h>
#include <WebServer.h>
#include <SPIFFS.h>
#include <esp_arduino_version.h>
#include <time.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>

// ==========================================
// KONFIGURACJA
// ==========================================

const char* WIFI_SSID = "Szymon";
const char* WIFI_PASSWORD = "kdyr7005";

const int buzzerPin = 26;
const int dhtPin = 4;

const int i2cSdaPin = 22;
const int i2cSclPin = 21;

const float temperatureLimit = 28.0;

#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
#define OLED_RESET -1
#define OLED_ADDRESS 0x3C
#define DHTTYPE DHT11

const unsigned long DHT_INTERVAL = 2000;
const unsigned long SGP_INTERVAL = 1000;
const unsigned long DISPLAY_INTERVAL = 1000;
const unsigned long WIFI_INTERVAL = 10000;

// Zapis historii: co 2 s (przy każdym odczycie DHT).
// UWAGA: SPIFFS ma ograniczoną liczbę cykli zapisu. 2 s to już dużo.
// Jeśli chcesz dłuższą żywotność pamięci - zwiększ do 5000 lub 10000.
const unsigned long LOG_INTERVAL = 2000;

// Maksymalny rozmiar pliku historii (rotacja).
// 100 KB ≈ ~2000 wpisów ≈ ~66 min przy LOG_INTERVAL = 2 s.
// Zwiększ, jeśli chcesz dłuższą historię (kosztem żywotności SPIFFS).
const size_t MAX_LOG_BYTES = 100UL * 1024UL;

const char* LOG_FILE = "/pomiar.txt";

// ==========================================
// OBIEKTY
// ==========================================

Adafruit_SSD1306 display(
    SCREEN_WIDTH,
    SCREEN_HEIGHT,
    &Wire,
    OLED_RESET
);

DHT dht(dhtPin, DHTTYPE);
Adafruit_SGP40 sgp40;

WebServer server(80);

// ==========================================
// ZMIENNE SYSTEMOWE
// ==========================================

bool oledReady = false;
bool buzzerReady = false;
bool sgpReady = false;
bool sgpValid = false;
bool dhtValid = false;
bool spiffsReady = false;

bool alarmActive = false;
bool buzzerOn = false;

float temperature = NAN;
float humidity = NAN;

int32_t vocIndex = -1;

unsigned long lastDhtRead = 0;
unsigned long lastSgpRead = 0;
unsigned long lastDisplayUpdate = 0;
unsigned long lastLogWrite = 0;
unsigned long lastWiFiCheck = 0;
unsigned long lastTimeCheck = 0;
unsigned long lastAlarmChange = 0;

const int alarmFrequency = 2000;
const unsigned long alarmOnTime = 200;
const unsigned long alarmOffTime = 200;

// ==========================================
// BUZZER - ESP32 2.X / 3.X
// ==========================================

void setBuzzerTone(int frequency) {
    if (!buzzerReady) return;

#if ESP_ARDUINO_VERSION_MAJOR >= 3
    ledcWriteTone(buzzerPin, frequency);
#else
    ledcWriteTone(0, frequency);
#endif
}

void setupBuzzer() {

#if ESP_ARDUINO_VERSION_MAJOR >= 3
    buzzerReady = ledcAttach(buzzerPin, 2000, 8);
#else
    ledcSetup(0, 2000, 8);
    ledcAttachPin(buzzerPin, 0);
    buzzerReady = true;
#endif

    if (buzzerReady) {
        setBuzzerTone(0);
        Serial.println("Buzzer OK");
    } else {
        Serial.println("Blad inicjalizacji buzzera");
    }
}

// ==========================================
// JAKOSC POWIETRZA
// ==========================================

const char* vocQualityText(int32_t index) {

    if (index < 0) return "Brak danych";
    if (index < 50) return "Bardzo dobra";
    if (index < 100) return "Dobra";
    if (index < 150) return "Srednia";
    if (index < 200) return "Zla";

    return "Bardzo zla";
}

int vocQualityLevel(int32_t index) {

    if (index < 0) return 0;
    if (index < 50) return 5;
    if (index < 100) return 4;
    if (index < 150) return 3;
    if (index < 200) return 2;

    return 1;
}

// ==========================================
// CZAS NTP
// ==========================================

bool timeReady() {
    return time(nullptr) > 1700000000;
}

void setupTime() {

    configTime(
        0,
        0,
        "pool.ntp.org",
        "time.google.com",
        "time.nist.gov"
    );

    Serial.print("Synchronizacja czasu");

    unsigned long start = millis();

    while (!timeReady() && millis() - start < 10000) {
        delay(300);
        Serial.print(".");
    }

    Serial.println();

    if (timeReady()) {
        Serial.println("Czas NTP zsynchronizowany");
    } else {
        Serial.println("Brak synchronizacji NTP");
    }
}

// ==========================================
// SPIFFS - PLIK HISTORII + ROTACJA
// ==========================================

void createLogFile() {

    if (!spiffsReady) return;

    if (!SPIFFS.exists(LOG_FILE)) {

        File file = SPIFFS.open(LOG_FILE, FILE_WRITE);

        if (file) {
            file.println(
                "timestamp;temperatura;wilgotnosc;jakosc;voc_index;status"
            );
            file.close();
        }
    }
}

// Rotacja: gdy plik > MAX_LOG_BYTES, przepisujemy go bez
// pierwszych ~30% linii (najstarsze wpisy).
void rotateLogFileIfNeeded() {

    if (!spiffsReady) return;

    File file = SPIFFS.open(LOG_FILE, FILE_READ);

    if (!file) return;

    size_t size = file.size();

    if (size <= MAX_LOG_BYTES) {
        file.close();
        return;
    }

    // Otwieramy plik tymczasowy i przepisujemy ogon.
    // Zachowujemy nagłówek + ostatnie ~70% danych.

    File tmp = SPIFFS.open("/pomiar.tmp", FILE_WRITE);

    if (!tmp) {
        file.close();
        return;
    }

    // Naglowek
    tmp.println(
        "timestamp;temperatura;wilgotnosc;jakosc;voc_index;status"
    );

    // Pomijamy pierwsze ~30% bajtów.
    size_t skipBytes = size * 30 / 100;

    // Przewijamy do pierwszej linii po skipBytes.
    file.seek(skipBytes);
    while (file.available() && file.read() != '\n') {
        // pomijamy do konca linii
    }

    // Przepisujemy resztę.
    uint8_t buf[256];

    while (file.available()) {
        size_t n = file.read(buf, sizeof(buf));
        if (n == 0) break;
        tmp.write(buf, n);
    }

    file.close();
    tmp.close();

    // Zamiana plikow.
    SPIFFS.remove("/pomiar.old");
    SPIFFS.rename(LOG_FILE, "/pomiar.old");
    SPIFFS.rename("/pomiar.tmp", LOG_FILE);
    SPIFFS.remove("/pomiar.old");

    Serial.println("Rotacja pliku historii wykonana");
}

void appendLogLine() {

    if (!spiffsReady || !timeReady()) return;

    File file = SPIFFS.open(LOG_FILE, FILE_APPEND);

    if (!file) {
        Serial.println("Blad otwarcia pliku historii");
        return;
    }

    time_t timestamp = time(nullptr);

    file.print((long)timestamp);
    file.print(";");

    if (dhtValid) {
        file.print(temperature, 1);
        file.print(";");
        file.print(humidity, 1);
    } else {
        file.print("NA;NA");
    }

    file.print(";");

    if (sgpValid) {
        file.print(vocQualityText(vocIndex));
        file.print(";");
        file.print(vocIndex);
    } else {
        file.print("NA;NA");
    }

    file.print(";");
    file.println(alarmActive ? "ALARM" : "OK");

    file.close();

    // Rotacja sprawdzana po zapisie (rzadko - tylko gdy plik duży).
    rotateLogFileIfNeeded();
}

// ==========================================
// OLED
// ==========================================

void updateDisplay() {

    if (!oledReady) return;

    display.clearDisplay();

    display.setTextColor(SSD1306_WHITE);
    display.setTextSize(1);

    display.setCursor(0, 0);
    display.println("MONITOR POWIETRZA");

    display.drawLine(0, 10, 127, 10, SSD1306_WHITE);

    display.setCursor(0, 14);
    display.print("Temperatura: ");

    if (dhtValid) {
        display.print(temperature, 1);
        display.println(" C");
    } else {
        display.println("--.- C");
    }

    display.setCursor(0, 25);
    display.print("Wilgotnosc: ");

    if (dhtValid) {
        display.print(humidity, 0);
        display.println(" %");
    } else {
        display.println("-- %");
    }

    display.setCursor(0, 36);
    display.print("Jakosc: ");

    if (sgpValid) {
        display.println(vocQualityText(vocIndex));
    } else {
        display.println("BRAK DANYCH");
    }

    display.setCursor(0, 47);

    if (alarmActive) {
        display.print("!!! ALARM TEMP !!!");
    } else if (WiFi.status() == WL_CONNECTED) {
        display.print(WiFi.localIP());
    } else {
        display.print("Brak Wi-Fi");
    }

    display.display();
}

// ==========================================
// API - STRONA GLOWNA (HTML jest hostowany przez Python)
// ==========================================

void handleRoot() {
    server.send(
        200,
        "text/plain; charset=utf-8",
        "AIR MONITOR ESP32 - API: /data oraz /health"
    );
}

// ==========================================
// API - AKTUALNE DANE (z timestampem)
// ==========================================

void handleData() {

    String json;
    json.reserve(300);

    json = "{";

    // Timestamp z ESP32 - zsynchronizowany NTP.
    // Dzieki temu JS nie musi uzywac zegara przegladarki.
    json += "\"timestamp\":";
    json += timeReady() ? String((long long)time(nullptr)) : "null";

    json += ",\"temperature\":";
    json += dhtValid ? String(temperature, 1) : "null";

    json += ",\"humidity\":";
    json += dhtValid ? String(humidity, 1) : "null";

    json += ",\"quality\":";

    if (sgpValid) {
        json += "\"";
        json += vocQualityText(vocIndex);
        json += "\"";
    } else {
        json += "null";
    }

    json += ",\"voc\":";
    json += sgpValid ? String(vocIndex) : "null";

    json += ",\"qualityLevel\":";
    json += sgpValid ? String(vocQualityLevel(vocIndex)) : "null";

    json += ",\"alarm\":";
    json += alarmActive ? "true" : "false";

    json += ",\"wifi\":";
    json += WiFi.status() == WL_CONNECTED ? "true" : "false";

    json += "}";

    server.sendHeader("Cache-Control", "no-store, no-cache, must-revalidate");
    server.sendHeader("Access-Control-Allow-Origin", "*");

    server.send(
        200,
        "application/json; charset=utf-8",
        json
    );

    Serial.println("Wyslano dane:");
    Serial.println(json);
}

// ==========================================
// API - SPRAWDZENIE POLACZENIA
// ==========================================

void handleHealth() {

    String json = "{";

    json += "\"status\":\"online\",";
    json += "\"wifi\":";
    json += WiFi.status() == WL_CONNECTED ? "true" : "false";

    json += ",\"ip\":\"";
    json += WiFi.localIP().toString();
    json += "\"";

    json += ",\"timeReady\":";
    json += timeReady() ? "true" : "false";

    json += "}";

    server.sendHeader("Cache-Control", "no-store");

    server.send(
        200,
        "application/json; charset=utf-8",
        json
    );
}

// ==========================================
// WI-FI
// ==========================================

void connectWiFi() {

    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);

    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

    Serial.print("Laczenie z Wi-Fi");

    unsigned long start = millis();

    while (
        WiFi.status() != WL_CONNECTED &&
        millis() - start < 20000
    ) {

        delay(300);
        Serial.print(".");
    }

    Serial.println();

    if (WiFi.status() == WL_CONNECTED) {

        Serial.println("Wi-Fi polaczone");

        Serial.print("Adres IP: ");
        Serial.println(WiFi.localIP());

        Serial.print("Panel: http://");
        Serial.println(WiFi.localIP());

    } else {

        Serial.println("Nie polaczono z Wi-Fi");

    }
}

// ==========================================
// SETUP
// ==========================================

void setup() {

    Serial.begin(115200);

    delay(500);

    Serial.println();
    Serial.println("================================");
    Serial.println("       AIR MONITOR ESP32");
    Serial.println("================================");

    setupBuzzer();

    Wire.begin(i2cSdaPin, i2cSclPin);
    Wire.setClock(100000);

    oledReady = display.begin(
        SSD1306_SWITCHCAPVCC,
        OLED_ADDRESS
    );

    if (oledReady) {

        display.clearDisplay();
        display.setTextColor(SSD1306_WHITE);
        display.setTextSize(1);

        display.setCursor(0, 0);
        display.println("AIR MONITOR");
        display.println();
        display.println("Uruchamianie...");
        display.display();

        Serial.println("OLED OK");

    } else {
        Serial.println("OLED niedostepny");
    }

    dht.begin();
    Serial.println("DHT11 uruchomiony");

    sgpReady = sgp40.begin();

    if (sgpReady) {

        Serial.println("SGP40 OK");

        Serial.print("Numer seryjny: ");
        Serial.print(sgp40.serialnumber[0], HEX);
        Serial.print(sgp40.serialnumber[1], HEX);
        Serial.println(sgp40.serialnumber[2], HEX);

    } else {
        Serial.println("SGP40 niedostepny");
    }

    spiffsReady = SPIFFS.begin(true);

    if (spiffsReady) {
        createLogFile();
        Serial.println("SPIFFS OK");
    } else {
        Serial.println("Blad SPIFFS");
    }

    connectWiFi();

    if (WiFi.status() == WL_CONNECTED) {
        setupTime();
    }

    server.on("/", HTTP_GET, handleRoot); // tylko informacja tekstowa, bez HTML
    server.on("/data", HTTP_GET, handleData);
    server.on("/health", HTTP_GET, handleHealth);

    server.onNotFound([]() {

        server.send(
            404,
            "text/plain; charset=utf-8",
            "404 - Nie znaleziono strony"
        );

    });

    server.begin();

    Serial.println("Serwer WWW uruchomiony");

    if (WiFi.status() == WL_CONNECTED) {

        Serial.println();
        Serial.println("================================");
        Serial.println(" API ESP32 GOTOWE");
        Serial.print(" http://");
        Serial.println(WiFi.localIP());
        Serial.println("================================");

    }

    lastDhtRead = millis() - DHT_INTERVAL;
    lastSgpRead = millis() - SGP_INTERVAL;
    lastLogWrite = millis();
    lastDisplayUpdate = millis();
    lastWiFiCheck = millis();
    lastTimeCheck = millis();
    lastAlarmChange = millis();
}

// ==========================================
// LOOP
// ==========================================

void loop() {

    unsigned long now = millis();

    server.handleClient();

    // DHT11 - CO 2 SEKUNDY

    if (now - lastDhtRead >= DHT_INTERVAL) {

        lastDhtRead = now;

        float t = dht.readTemperature();
        float h = dht.readHumidity();

        if (!isnan(t) && !isnan(h)) {

            temperature = t;
            humidity = h;
            dhtValid = true;

            bool shouldAlarm =
                temperature >= temperatureLimit;

            if (shouldAlarm != alarmActive) {

                alarmActive = shouldAlarm;
                buzzerOn = false;
                lastAlarmChange = now;

                setBuzzerTone(0);

                Serial.println(
                    alarmActive
                    ? "ALARM: temperatura za wysoka!"
                    : "Temperatura w normie"
                );
            }

        } else {

            dhtValid = false;
            Serial.println("Blad odczytu DHT11");
        }
    }

    // SGP40 - CO SEKUNDE

    if (
        sgpReady &&
        now - lastSgpRead >= SGP_INTERVAL
    ) {

        lastSgpRead = now;

        float tComp = dhtValid ? temperature : 25.0;
        float hComp = dhtValid ? humidity : 50.0;

        vocIndex = sgp40.measureVocIndex(tComp, hComp);

        if (vocIndex >= 0) {

            sgpValid = true;

            Serial.print("VOC: ");
            Serial.print(vocIndex);

            Serial.print(" | Jakosc: ");
            Serial.println(vocQualityText(vocIndex));

        } else {

            sgpValid = false;
            Serial.println("Blad odczytu SGP40");
        }
    }

    // ALARM PRZERYWANY

    if (alarmActive) {

        unsigned long interval =
            buzzerOn ? alarmOnTime : alarmOffTime;

        if (now - lastAlarmChange >= interval) {

            lastAlarmChange = now;
            buzzerOn = !buzzerOn;

            setBuzzerTone(
                buzzerOn ? alarmFrequency : 0
            );
        }

    } else {

        buzzerOn = false;
        setBuzzerTone(0);
    }

    // OLED

    if (now - lastDisplayUpdate >= DISPLAY_INTERVAL) {

        lastDisplayUpdate = now;
        updateDisplay();
    }

    // HISTORIA - CO LOG_INTERVAL (2 s)
    // Zapis na ESP32, nie w przegladarce.

    if (now - lastLogWrite >= LOG_INTERVAL) {

        lastLogWrite = now;
        appendLogLine();
    }

    // PONOWNE LACZENIE WI-FI

    if (
        WiFi.status() != WL_CONNECTED &&
        now - lastWiFiCheck >= WIFI_INTERVAL
    ) {

        lastWiFiCheck = now;
        Serial.println("Ponowna proba Wi-Fi...");
        WiFi.reconnect();
    }

    // SYNCHRONIZACJA CZASU

    if (
        WiFi.status() == WL_CONNECTED &&
        !timeReady() &&
        now - lastTimeCheck >= 30000
    ) {

        lastTimeCheck = now;
        setupTime();
    }

}