#include <SoftwareSerial.h>
#include "DHT.h"
#include <ArduinoJson.h>

// --- 사용자 설정 ---
String ssid = "D117-1_2.4G";
String password = "d1171d1171";
String server_ip = "192.168.0.176";
String device_serial_number = "111-222-333";

// --- 핀 번호 상수 정의 ---
const int MOTOR_A_1A = 11;
const int MOTOR_A_2A = 12;
const int DHT_PIN = 4;
const int TRIG_PIN = 9;
const int ECHO_PIN = 8;
const int SOIL_PIN = A0;
const int LED_PIN = 10;

SoftwareSerial espSerial(2, 3);

#define DHTTYPE DHT11
DHT dht(DHT_PIN, DHTTYPE);

// --- 상태 변수 ---
int ledServerIntensity = 0;
bool isConnected = false;

// --- 타이밍 변수 (단축된 간격) ---
unsigned long lastSensorReadTime = 0;
unsigned long lastLedCheckTime = 0;
unsigned long lastPumpCheckTime = 0;

const long sensorReadInterval = 8000;   // 8초로 단축 (기존 20초)
const long ledCheckInterval = 12000;    // 12초로 단축 (기존 35초)
const long pumpCheckInterval = 500;     // 0.5초로 단축 (기존 1초)

// --- 센서 데이터를 위한 전역 변수 (메모리 절약) ---
float globalTemp = 0;
float globalHum = 0;
float globalDist = 0;
int globalSoil = 0;

void setup() {
  Serial.begin(9600);
  espSerial.begin(9600);
  dht.begin();

  pinMode(MOTOR_A_1A, OUTPUT);
  pinMode(MOTOR_A_2A, OUTPUT);
  pinMode(LED_PIN, OUTPUT);
  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);

  stopPump();

  Serial.println(F("ESP8266 초기화 시작..."));
  initESP8266();
  Serial.println(F("ESP8266 초기화 완료."));
}

void loop() {
  unsigned long currentTime = millis();

  // LED 밝기 적용
  analogWrite(LED_PIN, ledServerIntensity);
  
  // 1. 펌프 제어 (가장 빠르게 - 0.5초마다)
  if (currentTime - lastPumpCheckTime >= pumpCheckInterval) {
    lastPumpCheckTime = currentTime;
    controlPump();
  }

  // 2. 센서 데이터 읽기 및 전송 (8초마다)
  if (currentTime - lastSensorReadTime >= sensorReadInterval) {
    lastSensorReadTime = currentTime;
    readAllSensors();
    sendAllSensorData();
    delay(1000); // 전송 완료 대기 (기존 2초에서 단축)
  }

  // 3. LED 설정 조회 (12초마다)
  if (currentTime - lastLedCheckTime >= ledCheckInterval) {
    lastLedCheckTime = currentTime;
    getLedSettingsFromServer();
    delay(500); // LED 조회 완료 대기 (기존 1초에서 단축)
  }
}

void initESP8266() {
  sendCommandSimple("AT+RST", 3000);
  sendCommandSimple("AT+CWMODE=1", 1000);
  sendCommandSimple("AT+CWJAP=\"" + ssid + "\",\"" + password + "\"", 10000);
  sendCommandSimple("AT+CIPMUX=0", 1000); // 단일 연결 모드 설정
}

void readAllSensors() {
  globalHum = dht.readHumidity();
  globalTemp = dht.readTemperature();
  globalSoil = analogRead(SOIL_PIN);
  globalDist = readDistance();
  
  printSensorData();
}

void sendAllSensorData() {
  Serial.println(F("\n=== 센서 데이터 전송 시작 ==="));
  
  // 온도 전송
  if (!isnan(globalTemp)) {
    if (sendSingleSensorData("TEMPERATURE", String(globalTemp))) {
      Serial.println(F("온도 데이터 전송 성공"));
    } else {
      Serial.println(F("온도 데이터 전송 실패"));
    }
    delay(800); // 각 전송 사이 대기시간 단축 (기존 1500ms)
  }
  
  // 습도 전송
  if (!isnan(globalHum)) {
    if (sendSingleSensorData("HUMIDITY", String(globalHum))) {
      Serial.println(F("습도 데이터 전송 성공"));
    } else {
      Serial.println(F("습도 데이터 전송 실패"));
    }
    delay(800);
  }
  
  // 토양 수분 전송
  if (sendSingleSensorData("SOIL_MOISTURE", String(globalSoil))) {
    Serial.println(F("토양수분 데이터 전송 성공"));
  } else {
    Serial.println(F("토양수분 데이터 전송 실패"));
  }
  delay(800);
  
  // 물 수위 전송
  if (sendSingleSensorData("WATER_LEVEL", String(globalDist))) {
    Serial.println(F("물수위 데이터 전송 성공"));
  } else {
    Serial.println(F("물수위 데이터 전송 실패"));
  }
  
  Serial.println(F("=== 센서 데이터 전송 완료 ===\n"));
}

bool sendSingleSensorData(String sensorType, String value) {
  // 연결 확인 및 종료
  ensureConnectionClosed();
  
  // JSON 페이로드 생성 (F 매크로로 메모리 절약)
  String jsonPayload = "{\"sensor_type\":\"" + sensorType + 
                      "\",\"value\":\"" + value + 
                      "\",\"serial_number\":\"" + device_serial_number + "\"}";
  
  // HTTP 헤더 생성
  String httpRequest = "POST /api/sensor_log HTTP/1.1\r\n";
  httpRequest += "Host: " + server_ip + "\r\n";
  httpRequest += "Content-Type: application/json\r\n";
  httpRequest += "Content-Length: " + String(jsonPayload.length()) + "\r\n\r\n";
  httpRequest += jsonPayload;
  
  // TCP 연결
  String connectResp = sendCommandSimple("AT+CIPSTART=\"TCP\",\"" + server_ip + "\",8080", 3000);
  if (connectResp.indexOf("CONNECT") == -1 && connectResp.indexOf("ALREADY") == -1) {
    Serial.println(F("TCP 연결 실패"));
    ensureConnectionClosed();
    return false;
  }
  
  // 데이터 전송
  sendCommandSimple("AT+CIPSEND=" + String(httpRequest.length()), 1000);
  delay(100);
  
  espSerial.print(httpRequest);
  
  // 응답 대기
  String response = waitForResponse(3000); // 타임아웃 단축 (기존 4000ms)
  
  // 연결 종료
  ensureConnectionClosed();
  
  // 성공 판단 로직 개선
  bool isSuccess = (response.indexOf("200") != -1) || 
                   (response.indexOf("201") != -1) || 
                   (response.indexOf("SEND OK") != -1) ||
                   (response.indexOf("CLOSED") != -1 && response.length() > 10);
  
  return isSuccess;
}

void getLedSettingsFromServer() {
  Serial.println(F("\n=== LED 설정 조회 시작 ==="));
  
  // 연결 확인 및 종료
  ensureConnectionClosed();
  
  String httpRequest = "GET /api/leds/" + device_serial_number + "/status HTTP/1.1\r\n";
  httpRequest += "Host: " + server_ip + "\r\n\r\n";
  
  // TCP 연결
  String connectResp = sendCommandSimple("AT+CIPSTART=\"TCP\",\"" + server_ip + "\",8080", 3000);
  if (connectResp.indexOf("CONNECT") == -1 && connectResp.indexOf("ALREADY") == -1) {
    Serial.println(F("LED 조회용 TCP 연결 실패"));
    ensureConnectionClosed();
    return;
  }
  
  // HTTP 요청 전송
  sendCommandSimple("AT+CIPSEND=" + String(httpRequest.length()), 1000);
  delay(100);
  espSerial.print(httpRequest);
  
  // JSON 응답 파싱
  String jsonResponse = extractJsonFromResponse();
  
  // 연결 종료
  ensureConnectionClosed();
  
  // JSON 파싱 및 LED 설정 적용
  if (jsonResponse.length() > 0) {
    Serial.println("받은 LED 설정: " + jsonResponse);
    
    JsonDocument doc;
    DeserializationError error = deserializeJson(doc, jsonResponse);
    
    if (!error) {
      ledServerIntensity = doc["intensity"];
      Serial.print(F("LED 밝기 업데이트: "));
      Serial.println(ledServerIntensity);
    } else {
      Serial.println(F("JSON 파싱 실패"));
    }
  }
  
  Serial.println(F("=== LED 설정 조회 완료 ===\n"));
}

String extractJsonFromResponse() {
  String jsonResponse = "";
  unsigned long startTime = millis();
  bool jsonStarted = false;
  int braceCount = 0;

  while (millis() - startTime < 3000) { // 타임아웃 단축 (기존 4000ms)
    if (espSerial.available()) {
      char c = espSerial.read();
      if (c == '{') {
        jsonStarted = true;
        braceCount++;
        jsonResponse += c;
      } else if (jsonStarted) {
        jsonResponse += c;
        if (c == '{') {
          braceCount++;
        } else if (c == '}') {
          braceCount--;
        }
        if (braceCount == 0) {
          break;
        }
      }
    }
  }
  
  return jsonResponse;
}

void ensureConnectionClosed() {
  sendCommandSimple("AT+CIPCLOSE", 1000);
  delay(300); // 연결 종료 완료 대기 (기존 500ms에서 단축)
}

String sendCommandSimple(String command, const int timeout) {
  // 버퍼 클리어
  while (espSerial.available()) {
    espSerial.read();
  }
  
  String response = "";
  espSerial.println(command);
  
  unsigned long startTime = millis();
  while (millis() - startTime < timeout) {
    while (espSerial.available()) {
      char c = espSerial.read();
      response += c;
    }
  }
  
  return response;
}

String waitForResponse(int timeout) {
  String response = "";
  unsigned long startTime = millis();
  
  while (millis() - startTime < timeout) {
    while (espSerial.available()) {
      char c = espSerial.read();
      response += c;
    }
  }
  
  return response;
}

void controlPump() {
  int soilMoisture = analogRead(SOIL_PIN);
  if (soilMoisture >= 430) {
    runPump();
  } else {
    stopPump();
  }
}

void runPump() {
  digitalWrite(MOTOR_A_1A, HIGH);
  digitalWrite(MOTOR_A_2A, LOW);
}

void stopPump() {
  digitalWrite(MOTOR_A_1A, LOW);
  digitalWrite(MOTOR_A_2A, LOW);
}

float readDistance() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);
  long duration = pulseIn(ECHO_PIN, HIGH);
  return (duration / 2.0) * 0.034;
}

void printSensorData() {
  Serial.println(F("--------------------"));
  if (isnan(globalHum) || isnan(globalTemp)) {
    Serial.println(F("DHT 센서 읽기 실패!"));
  } else {
    Serial.print(F("온도: "));
    Serial.print((int)globalTemp);
    Serial.print(F("°C, 습도: "));
    Serial.print((int)globalHum);
    Serial.println(F("%"));
  }
  Serial.print(F("물 수위: "));
  Serial.print(globalDist);
  Serial.println(F(" cm"));
  Serial.print(F("토양 습도: "));
  Serial.print(globalSoil);
  Serial.print(F(" -> "));
  printSoilStatus(globalSoil);
}

void printSoilStatus(int moisture) {
  if (moisture >= 430) {
    Serial.println(F("** 건조함 **"));
  } else if (moisture >= 350 && moisture < 430) {
    Serial.println(F("** 습함 **"));
  } else if (moisture >= 260 && moisture < 350) {
    Serial.println(F("** 매우 습함 **"));
  } else {
    Serial.println(F("** 상태 알 수 없음 **"));
  }
}
