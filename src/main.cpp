#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <DHT.h>

#include "secrets.h"

// LCD
LiquidCrystal_I2C lcd(0x27, 16, 2);

// Pins
const int moistPin = 34;  // ADC
const int lightPin = 32;  // ADC

const int pumpPin = 4;
const int growLightPin = 17;
const int fanPin = 16;

// DHT22
const int DHTPIN = 15;
#define DHTTYPE DHT22
DHT dht(DHTPIN, DHTTYPE);

// Control settings
const int waterTimeSec = 60;
const int waitTimeMin = 1;
const int moistureThreshold = 50;
const int lightThreshold = 2000;
const float fanOnTemp = 25.0;
const float fanOffTemp = 22.0;

// Moisture calibration
const int dryADC = 3500;
const int wetADC = 1400;

// Timers
unsigned long lastWaterMs = 0;
unsigned long lastThingSpeakMs = 0;
unsigned long lastLcdMs = 0;
unsigned long lastDhtMs = 0;

bool watering = false;
unsigned long waterStartMs = 0;

// Remote control polling
unsigned long lastControlMs = 0;
const unsigned long controlPollMs = 20000;

// Values
int moistPercent = 0;
int lightValue = 0;
float tempC = NAN;
float hum = NAN;

int pumpStatus = 0;
int lightStatus = 0;
int fanStatus = 0;

// Controller master enable switch (field8)
bool controllerEnabled = true;

void connectWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) {
    delay(200);
  }
}

void sendToThingSpeak() {
  if (WiFi.status() != WL_CONNECTED) {
    connectWiFi();
    if (WiFi.status() != WL_CONNECTED) return;
  }

  // HTTPS client (Wokwi)
  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  String url = "https://api.thingspeak.com/update?api_key=" + String(TS_WRITE_KEY) +
               "&field1=" + String(moistPercent) +
               "&field2=" + String(lightValue) +
               "&field3=" + String(tempC, 1) +
               "&field4=" + String(hum, 1) +
               "&field5=" + String(pumpStatus) +
               "&field6=" + String(lightStatus) +
               "&field7=" + String(fanStatus);


  http.begin(client, url);
  int code = http.GET();
  http.end();

  Serial.print("ThingSpeak HTTPS upload: ");
  Serial.println(code);
}

// Reads ThingSpeak Field 8 last value: "0" or "1"
void fetchControllerSwitch() {
  if (WiFi.status() != WL_CONNECTED) {
    connectWiFi();
    if (WiFi.status() != WL_CONNECTED) return;
  }

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  String url = "https://api.thingspeak.com/channels/" + String(TS_CHANNEL_ID) +
               "/fields/8/last.txt?api_key=" + String(TS_READ_KEY);

  http.begin(client, url);
  int code = http.GET();
/*
  if (code == 200) {
    String body = http.getString();
    body.trim();
    if (body == "0") controllerEnabled = false;
    else if (body == "1") controllerEnabled = true;
  }
*/
  if (code == 200) {
    String body = http.getString();
    body.trim();

    Serial.print("Field8 raw: [");
    Serial.print(body);
    Serial.println("]");

    if (body == "0") {
      controllerEnabled = false;
    } else if (body == "1") {
      controllerEnabled = true;
    } else {
      Serial.println("Field8 unexpected -> ignoring");
    }
  } else {
    Serial.println("Control read failed -> keeping last state");
  }

  http.end();

  Serial.print("ThingSpeak control read: ");
  Serial.println(code);
  Serial.print("controllerEnabled: ");
  Serial.println(controllerEnabled ? "1" : "0");
}

void forceAllOff() {
  watering = false;

  pumpStatus = 0;
  lightStatus = 0;
  fanStatus = 0;

  digitalWrite(pumpPin, LOW);
  digitalWrite(growLightPin, LOW);
  digitalWrite(fanPin, LOW);
}

void setup() {
  Serial.begin(115200);

  pinMode(pumpPin, OUTPUT);
  pinMode(growLightPin, OUTPUT);
  pinMode(fanPin, OUTPUT);

  forceAllOff();

  lcd.init();
  lcd.backlight();

  lcd.setCursor(0, 0); lcd.print("Moist.= ");
  lcd.setCursor(0, 1); lcd.print("Temp .= ");

  dht.begin();
  connectWiFi();
}

void loop() {
  unsigned long now = millis();

  // Read sensors
  lightValue = analogRead(lightPin);

  int moistVal = analogRead(moistPin);              
  moistPercent = map(moistVal, dryADC, wetADC, 0, 100);
  moistPercent = constrain(moistPercent, 0, 100);

  // DHT22
  if (now - lastDhtMs >= 2000) {
    lastDhtMs = now;
    float t = dht.readTemperature();
    float h = dht.readHumidity();
    if (!isnan(t)) tempC = t;
    if (!isnan(h)) hum = h;
  }

  // Remote controller enable/disable
  if (now - lastControlMs > controlPollMs) {
    lastControlMs = now;
    fetchControllerSwitch();
  }

  // Control logic
  if (controllerEnabled) {
    // Light
    if ((lightValue < lightThreshold && tempC <= 28.0) || (tempC <= 16.0)) {
      lightStatus = 1;
    } else if (lightValue > lightThreshold || tempC > 25.0) {
      lightStatus = 0;
    }
    digitalWrite(growLightPin, lightStatus ? HIGH : LOW);

    // Fan
    if (!isnan(tempC)) {
      if (tempC > fanOnTemp) fanStatus = 1;
      if (tempC < fanOffTemp) fanStatus = 0;
    }
    digitalWrite(fanPin, fanStatus ? HIGH : LOW);

    // Pump
    if (!watering) {
      if ((now - lastWaterMs) > (unsigned long)waitTimeMin * 60000UL &&
          moistPercent < moistureThreshold) {
        lastWaterMs = now;
        watering = true;
        waterStartMs = now;

        pumpStatus = 1;
        digitalWrite(pumpPin, HIGH);
      }
    } else {
      if (now - waterStartMs >= (unsigned long)waterTimeSec * 1000UL) {
        watering = false;

        pumpStatus = 0;
        digitalWrite(pumpPin, LOW);
      }
    }
  } else {
    forceAllOff();
  }

  // LCD update
  if (now - lastLcdMs > 1000) {
    lastLcdMs = now;

    lcd.setCursor(0, 0);
    lcd.print("M:");
    lcd.print(moistPercent);
    lcd.print("% L:");
    lcd.print(lightStatus); 
    lcd.print(" ");
    lcd.print(controllerEnabled ? "E1" : "E0"); 

    lcd.setCursor(0, 1);
    lcd.print("T:");
    lcd.print((int)tempC);
    lcd.print("C P:");
    lcd.print(pumpStatus);   
    lcd.print(" F:");
    lcd.print(fanStatus);    
    lcd.print(" ");
  }

  // ThingSpeak upload
  if (now - lastThingSpeakMs > 15000UL) {
    lastThingSpeakMs = now;
    sendToThingSpeak();
  }

  delay(200);
}
