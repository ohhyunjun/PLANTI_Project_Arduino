#include "esp_camera.h"
#include "WiFi.h"
#include "HTTPClient.h"
#include "soc/soc.h"           // 브라운아웃 제어
#include "soc/rtc_cntl_reg.h"  // RTC 제어

// --- 🔧 사용자가 수정해야 할 부분 ---
const char* ssid = "D117-1_2.4G";
const char* password = "d1171d1171";
const char* server_url = "http://192.168.0.176:8080/api/photos";
const char* deviceSerialNumber = "111-222-333";
// ------------------------------------

// 🛡️ 안전장치 설정
const int MIN_FREE_HEAP = 40000;      // 최소 필요 메모리 (40KB)
const int MAX_RETRY_COUNT = 3;        // 최대 재시도 횟수
const unsigned long WDT_TIMEOUT = 60000;  // 소프트 Watchdog (60초)
int consecutiveFailures = 0;          // 연속 실패 카운터
unsigned long lastActivityTime = 0;   // 마지막 활동 시간 (소프트 WDT용)

// ESP32-CAM 핀 설정 (AI-THINKER 모델 기준)
#define PWDN_GPIO_NUM     32
#define RESET_GPIO_NUM    -1
#define XCLK_GPIO_NUM      0
#define SIOD_GPIO_NUM     26
#define SIOC_GPIO_NUM     27
#define Y9_GPIO_NUM       35
#define Y8_GPIO_NUM       34
#define Y7_GPIO_NUM       39
#define Y6_GPIO_NUM       36
#define Y5_GPIO_NUM       21
#define Y4_GPIO_NUM       19
#define Y3_GPIO_NUM       18
#define Y2_GPIO_NUM        5
#define VSYNC_GPIO_NUM    25
#define HREF_GPIO_NUM     23
#define PCLK_GPIO_NUM     22

// 📊 메모리 상태 출력 함수
void printMemoryStatus(const char* context) {
  Serial.printf("\n[%s] 메모리 상태:\n", context);
  Serial.printf("  - Free Heap: %d bytes\n", ESP.getFreeHeap());
  Serial.printf("  - Min Free Heap Ever: %d bytes\n", ESP.getMinFreeHeap());
  Serial.printf("  - Largest Free Block: %d bytes\n", ESP.getMaxAllocHeap());
  
  if (psramFound()) {
    Serial.printf("  - PSRAM Free: %d bytes\n", ESP.getFreePsram());
  }
}

// 🔄 소프트웨어 Watchdog 체크 (하드웨어 WDT 대체)
void checkSoftwareWatchdog() {
  unsigned long currentTime = millis();
  if (currentTime - lastActivityTime > WDT_TIMEOUT) {
    Serial.println("\n⚠️ 소프트웨어 Watchdog 타임아웃! 재시작...");
    ESP.restart();
  }
}

// 활동 시간 업데이트
void updateActivityTime() {
  lastActivityTime = millis();
}

// 🔄 메모리 정리 함수
void performMemoryCleanup() {
  Serial.println("\n🧹 메모리 정리 시작...");
  
  // 1. 카메라 프레임버퍼 강제 정리
  camera_fb_t * fb = esp_camera_fb_get();
  if (fb) {
    esp_camera_fb_return(fb);
    Serial.println("  ✓ 카메라 버퍼 정리 완료");
  }
  
  // 2. WiFi 버퍼 정리
  WiFi.disconnect(true);
  delay(100);
  WiFi.begin(ssid, password);
  
  // 3. 가비지 컬렉션 대기
  delay(500);
  
  printMemoryStatus("정리 후");
}

// 카메라 초기화 함수
bool initCamera() {
  Serial.println("카메라 초기화 시작...");
 
  camera_config_t config;
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;
  config.pin_d0 = Y2_GPIO_NUM;
  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;
  config.pin_xclk = XCLK_GPIO_NUM;
  config.pin_pclk = PCLK_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM;
  config.pin_href = HREF_GPIO_NUM;
  config.pin_sscb_sda = SIOD_GPIO_NUM;
  config.pin_sscb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;
  config.xclk_freq_hz = 20000000;
  config.pixel_format = PIXFORMAT_JPEG;
  
  // 🛡️ 안전한 설정: 메모리 사용량 최적화
  config.frame_size = FRAMESIZE_VGA;  // 640x480 유지
  config.jpeg_quality = 20;           // 적절한 품질
  config.fb_count = 1;                // 단일 버퍼만 사용
  
  // PSRAM이 있으면 사용
  if (psramFound()) {
    config.fb_location = CAMERA_FB_IN_PSRAM;
    config.grab_mode = CAMERA_GRAB_LATEST;
    Serial.println("✅ PSRAM 감지됨 - 카메라 버퍼를 PSRAM에 할당");
  }

  // 카메라 초기화
  esp_err_t err = esp_camera_init(&config);
  if (err != ESP_OK) {
    Serial.printf("❌ 카메라 초기화 실패, 오류 코드: 0x%x\n", err);
    return false;
  }
  Serial.println("✅ 카메라 초기화 성공!");
 
  // 180도 회전 설정
  sensor_t * s = esp_camera_sensor_get();
  s->set_vflip(s, 1);   // 상하 반전
  s->set_hmirror(s, 1); // 좌우 반전
  Serial.println("✅ 카메라 180도 회전 설정 완료");
  
  return true;
}

// 📤 안전한 사진 업로드 함수
bool uploadPhoto() {
  // 🛡️ 메모리 체크
  if (ESP.getFreeHeap() < MIN_FREE_HEAP) {
    Serial.printf("⚠️ 메모리 부족! (현재: %d bytes < 최소: %d bytes)\n", 
                  ESP.getFreeHeap(), MIN_FREE_HEAP);
    performMemoryCleanup();
    return false;
  }
  
  Serial.println("\n📤 서버 업로드 시작...");
  printMemoryStatus("업로드 전");
  
  // 활동 시간 업데이트
  updateActivityTime();
  
  camera_fb_t * fb = esp_camera_fb_get();
  if (!fb) {
    Serial.println("❌ 사진 촬영 실패!");
    consecutiveFailures++;
    return false;
  }
  
  Serial.printf("📷 사진 촬영 완료: %u bytes\n", fb->len);
  
  // 🛡️ 이미지 크기 체크
  if (fb->len > 100000) {  // 100KB 초과 시
    Serial.printf("⚠️ 이미지 크기가 너무 큼: %u bytes\n", fb->len);
    esp_camera_fb_return(fb);
    
    // 품질 자동 조정
    sensor_t * s = esp_camera_sensor_get();
    s->set_quality(s, 25);  // 품질 낮추기
    Serial.println("📉 다음 촬영부터 품질을 낮춥니다");
    return false;
  }
  
  bool uploadSuccess = false;
  HTTPClient http;
  
  // 🛡️ 메모리 여유 확인
  if (ESP.getFreeHeap() > fb->len + 10000) {  // 충분한 여유 메모리 확인
    http.begin(server_url);
    http.setTimeout(15000);
    
    String boundary = "----WebKitFormBoundary7MA4YWxkTrZu0gW";
    String formDataStart = "";
    
    // 디바이스 시리얼 넘버 필드
    formDataStart += "--" + boundary + "\r\n";
    formDataStart += "Content-Disposition: form-data; name=\"serialNumber\"\r\n\r\n";
    formDataStart += deviceSerialNumber;
    formDataStart += "\r\n";
    
    // 이미지 파일 헤더
    formDataStart += "--" + boundary + "\r\n";
    formDataStart += "Content-Disposition: form-data; name=\"imageFile\"; filename=\"camera.jpg\"\r\n";
    formDataStart += "Content-Type: image/jpeg\r\n\r\n";
    
    String formDataEnd = "\r\n--" + boundary + "--\r\n";
    
    size_t totalSize = formDataStart.length() + fb->len + formDataEnd.length();
    
    // 🛡️ 메모리 할당 전 재확인
    if (ESP.getMaxAllocHeap() > totalSize) {
      uint8_t* postData = (uint8_t*)malloc(totalSize);
      
      if (postData) {
        size_t offset = 0;
        memcpy(postData + offset, formDataStart.c_str(), formDataStart.length());
        offset += formDataStart.length();
        memcpy(postData + offset, fb->buf, fb->len);
        offset += fb->len;
        memcpy(postData + offset, formDataEnd.c_str(), formDataEnd.length());
        
        http.addHeader("Content-Type", "multipart/form-data; boundary=" + boundary);
        
        Serial.println("🚀 서버 전송 중...");
        updateActivityTime();  // 활동 시간 업데이트
        
        int httpResponseCode = http.POST(postData, totalSize);
        
        if (httpResponseCode == 201) {
          Serial.println("🎉 업로드 성공!");
          consecutiveFailures = 0;  // 성공 시 카운터 리셋
          uploadSuccess = true;
        } else if (httpResponseCode > 0) {
          Serial.printf("⚠️ 서버 응답: HTTP %d\n", httpResponseCode);
          consecutiveFailures++;
        } else {
          Serial.printf("❌ 업로드 실패! 오류: %s\n", http.errorToString(httpResponseCode).c_str());
          consecutiveFailures++;
        }
        
        free(postData);
      } else {
        Serial.println("❌ POST 데이터 메모리 할당 실패!");
      }
    } else {
      Serial.printf("❌ 메모리 블록 부족 (필요: %d, 가능: %d)\n", 
                    totalSize, ESP.getMaxAllocHeap());
    }
    
    http.end();
  } else {
    Serial.println("❌ 메모리 여유 공간 부족!");
  }
  
  // 🛡️ 항상 프레임버퍼 반환
  esp_camera_fb_return(fb);
  
  printMemoryStatus("업로드 후");
  
  // 🛡️ 연속 실패 체크
  if (consecutiveFailures >= MAX_RETRY_COUNT) {
    Serial.printf("⚠️ %d회 연속 실패! 시스템 재시작...\n", consecutiveFailures);
    delay(1000);
    ESP.restart();
  }
  
  return uploadSuccess;
}

void setup() {
  Serial.begin(115200);
  delay(2000);
  
  Serial.println("\n=== ESP32-CAM 안전 모드 시작 (업로드 보드) ===");
  
  // 🔌 브라운아웃 감지 비활성화 (USB 전원 불안정 대응)
  WRITE_PERI_REG(RTC_CNTL_BROWN_OUT_REG, 0);
  Serial.println("✅ 브라운아웃 감지 비활성화 (USB 전원용)");
  
  // ⚡ CPU 주파수 최적화 (안정성 우선)
  setCpuFrequencyMhz(160);
  Serial.println("✅ CPU 160MHz 설정 (전력 소비 감소)");
  
  // 🛡️ 소프트웨어 Watchdog 초기화
  lastActivityTime = millis();
  Serial.printf("✅ 소프트웨어 Watchdog 설정 (타임아웃: %lu초)\n", WDT_TIMEOUT/1000);
  
  // PSRAM 체크
  if (psramFound()) {
    Serial.printf("✅ PSRAM 발견: %d bytes\n", ESP.getPsramSize());
  } else {
    Serial.println("⚠️ PSRAM 없음 - 내부 RAM만 사용");
  }
  
  printMemoryStatus("시작");
  
  if (!initCamera()) {
    Serial.println("❌ 카메라 초기화 실패! 재시작합니다...");
    delay(5000);
    ESP.restart();
  }
  
  Serial.println("\nWiFi 연결 시작...");
  WiFi.begin(ssid, password);
  
  int wifiRetryCount = 0;
  while (WiFi.status() != WL_CONNECTED && wifiRetryCount < 30) {
    delay(500);
    Serial.print(".");
    wifiRetryCount++;
    updateActivityTime();  // WiFi 연결 중에도 활동 시간 업데이트
  }
  
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("\n❌ WiFi 연결 실패! 재시작합니다...");
    ESP.restart();
  }
  
  Serial.println("\n✅ WiFi 연결 성공!");
  Serial.printf("IP 주소: %s\n", WiFi.localIP().toString().c_str());
  
  // ⚡ WiFi 전송 파워 최적화 (USB 전원 대응)
  WiFi.setTxPower(WIFI_POWER_11dBm);  // 전력 소비 감소
  Serial.println("✅ WiFi 전송 파워 최적화 (11dBm)");
  
  // 📸 플래시 LED 비활성화 (전력 절약)
  pinMode(4, OUTPUT);  // GPIO 4 = 플래시 LED
  digitalWrite(4, LOW);
  Serial.println("✅ 플래시 LED 비활성화");
  
  printMemoryStatus("초기화 완료");
  Serial.println("\n=== 안전 모드 준비 완료 ===\n");
}

void loop() {
  // 🛡️ 소프트웨어 Watchdog 체크
  checkSoftwareWatchdog();
  updateActivityTime();
  
  // 🛡️ 최소 메모리 체크
  if (ESP.getMinFreeHeap() < 20000) {
    Serial.printf("⚠️ 메모리 위험 수준! 최소값: %d bytes\n", ESP.getMinFreeHeap());
    Serial.println("🔄 시스템 재시작...");
    delay(1000);
    ESP.restart();
  }
  
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\n--- 📸 사진 촬영 및 업로드 ---");
    uploadPhoto();
  } else {
    Serial.println("❌ WiFi 연결 끊어짐, 재연결 시도...");
    consecutiveFailures++;
    WiFi.reconnect();
    
    // WiFi 재연결 대기
    int reconnectWait = 0;
    while (WiFi.status() != WL_CONNECTED && reconnectWait < 20) {
      delay(500);
      reconnectWait++;
      updateActivityTime();  // 활동 시간 업데이트
    }
    
    if (WiFi.status() != WL_CONNECTED) {
      Serial.println("⚠️ WiFi 재연결 실패");
    }
  }
  
  Serial.println("\n⏰ 30초 대기 중...");
  
  // 🛡️ 대기 중에도 활동 시간 업데이트
  for (int i = 0; i < 30; i++) {
    updateActivityTime();
    checkSoftwareWatchdog();
    delay(1000);
    
    // 5초마다 상태 표시
    if (i % 5 == 0) {
      Serial.print(".");
    }
  }
  Serial.println();
}