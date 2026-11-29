#include <WiFi.h>
#include <WebServer.h>
#include <time.h>
#include <sys/time.h>
#include "esp_camera.h"

// ================= 1. CẤU HÌNH HOTSPOT LAPTOP & SERVER =================
const char* ssid       = "YOUR_WIFI_SSID";
const char* password   = "YOUR_WIFI_PASSWORD";
const char* serverHost = "192.168.137.1";
const int   serverPort = 3000;

// ================= 2. CẤU HÌNH CHÂN PHẦN CỨNG =================
#define SOIL_DO_PIN    13   // HW-080 chân DO
#define TRIG_PIN        2   // AJ-SR04M chân TRIG
#define ECHO_PIN       15   // AJ-SR04M chân ECHO
#define RELAY_PIN      14   // Relay 5V Active LOW (đã nối tiếp diode 1N4007)

#define SOIL_DRY_STATE HIGH

// ================= 3. NGƯỠNG BỂ NƯỚC 2M, ĐỘ ẨM & THỜI GIAN =================
const float TANK_FULL_CM         = 20.0;  // Khoảng cách mặt nước khi ĐẦY (cm)
const float TANK_EMPTY_CM        = 200.0; // Bể cao 2m: khoảng cách khi CẠN (cm)
const int   WATER_LOW_PERCENT    = 15;    // Ngưỡng cảnh báo & ngắt khẩn (%)

const unsigned long AUTO_INTERVAL_MS     = 7200000UL; // Chu kỳ gửi ảnh định kỳ 2 giờ
const unsigned long AUTO_PUMP_TIME_MS    = 5000UL;    // Tưới tự động: 5 giây/nhịp
const unsigned long MANUAL_PUMP_TIME_MS  = 15000UL;   // Tưới thủ công: 15 giây/nhịp
const unsigned long SOAK_TIME_MS         = 5000UL;    // Nghỉ 5 giây để đo lại cảm biến đất
const unsigned long PUMP_WATER_CHECK_MS  = 600UL;     // Đo siêu âm mỗi 600ms khi bơm chạy
const unsigned long PUMP_GRACE_PERIOD_MS = 1500UL;    // Bỏ qua 1.5s đầu lúc bơm vừa đề-pa
const unsigned long WIFI_RETRY_MS        = 5000UL;    // Thử nối lại Wi-Fi mỗi 5 giây khi mất mạng
const int           MAX_WATERING_CYCLES  = 3;         // Tối đa 3 chu kỳ
const int           LOW_WATER_HITS_LIMIT = 4;         // 4 lần đo thấp liên tiếp mới ngắt bơm

int getTargetMoistureForStage(const String& stage) {
  if (stage == "flowering") return 70;
  if (stage == "fruiting")  return 75;
  return 65; // "seedling" và "unknown" dùng ngưỡng cây non (65%)
}

// ================= 4. MÁY TRẠNG THÁI TƯỚI & HÀNG ĐỢI OFFLINE =================
enum WateringMode  { MODE_NONE, MODE_AUTO, MODE_MANUAL };
enum WateringState { STATE_IDLE, STATE_PUMPING, STATE_SOAKING };

WebServer server(80);

String currentStage      = "unknown";
int    targetMoisturePct = 65;

WateringMode  wateringMode       = MODE_NONE;
WateringState wateringState      = STATE_IDLE;
unsigned long stateStartTime     = 0;
unsigned long pumpDurationMs     = AUTO_PUMP_TIME_MS;
unsigned long lastWaterCheckTime = 0;
unsigned long lastAutoTime       = 0;
unsigned long lastWifiRetry      = 0;

int  currentCycle        = 0;
int  maxCycles           = MAX_WATERING_CYCLES;
bool singleShotManual    = false;
bool autoWateringLocked  = false;
int  lowWaterHits        = 0;
bool isPumpOn            = false;
bool isRegistered        = false;
bool wifiWasDisconnected = false;
bool isTimeSynced        = false;

#define MAX_OFFLINE_RECORDS 12 // Lưu tối đa 12 bản ghi định kỳ (24 giờ mất mạng)

struct OfflineRecord {
  char     timestamp[25];
  bool     soilDry;
  int      soilPct;
  float    distanceCm;
  int      waterPct;
  bool     waterLow;
  bool     pumpOn;
  uint8_t* imgBuf;
  size_t   imgLen;
};

OfflineRecord offlineQueue[MAX_OFFLINE_RECORDS];
int offlineCount = 0;

void syncTimeFromEpoch(long epoch) {
  if (epoch < 1700000000L) return;
  struct timeval tv = { .tv_sec = epoch, .tv_usec = 0 };
  settimeofday(&tv, nullptr);
  isTimeSynced = true;
}

String getFormattedLocalTime() {
  if (!isTimeSynced) return "";
  time_t nowUtc = time(nullptr);
  time_t nowVN  = nowUtc + 7 * 3600; // Múi giờ Việt Nam (UTC+7)
  struct tm t;
  gmtime_r(&nowVN, &t);
  char buf[25];
  snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d",
           t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
           t.tm_hour, t.tm_min, t.tm_sec);
  return String(buf);
}

void pushOfflineRecord(bool soilDry, int soilPct, float distanceCm, int waterPct,
                       bool waterLow, bool pumpOn, const uint8_t* buf, size_t len) {
  if (offlineCount >= MAX_OFFLINE_RECORDS) {
    if (offlineQueue[0].imgBuf) free(offlineQueue[0].imgBuf);
    for (int i = 1; i < offlineCount; i++) {
      offlineQueue[i - 1] = offlineQueue[i];
    }
    offlineCount--;
  }

  OfflineRecord& rec = offlineQueue[offlineCount];
  String ts = getFormattedLocalTime();
  strncpy(rec.timestamp, ts.c_str(), sizeof(rec.timestamp) - 1);
  rec.timestamp[sizeof(rec.timestamp) - 1] = '\0';
  rec.soilDry    = soilDry;
  rec.soilPct    = soilPct;
  rec.distanceCm = distanceCm;
  rec.waterPct   = waterPct;
  rec.waterLow   = waterLow;
  rec.pumpOn     = pumpOn;
  rec.imgLen     = len;
  rec.imgBuf     = psramFound() ? (uint8_t*)ps_malloc(len) : (uint8_t*)malloc(len);

  if (rec.imgBuf) {
    memcpy(rec.imgBuf, buf, len);
  } else {
    rec.imgLen = 0;
  }
  offlineCount++;
  Serial.printf("[OFFLINE] Da luu ban ghi #%d vao bo nho (luc %s)\n",
                offlineCount, rec.timestamp);
}

// ================= 5. CHÂN CAMERA AI-THINKER ESP32-CAM =================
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

bool initCamera() {
  pinMode(PWDN_GPIO_NUM, OUTPUT);
  digitalWrite(PWDN_GPIO_NUM, HIGH);
  delay(100);
  digitalWrite(PWDN_GPIO_NUM, LOW);
  delay(100);

  camera_config_t config = {};
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer   = LEDC_TIMER_0;
  config.pin_d0       = Y2_GPIO_NUM;
  config.pin_d1       = Y3_GPIO_NUM;
  config.pin_d2       = Y4_GPIO_NUM;
  config.pin_d3       = Y5_GPIO_NUM;
  config.pin_d4       = Y6_GPIO_NUM;
  config.pin_d5       = Y7_GPIO_NUM;
  config.pin_d6       = Y8_GPIO_NUM;
  config.pin_d7       = Y9_GPIO_NUM;
  config.pin_xclk     = XCLK_GPIO_NUM;
  config.pin_pclk     = PCLK_GPIO_NUM;
  config.pin_vsync    = VSYNC_GPIO_NUM;
  config.pin_href     = HREF_GPIO_NUM;
  config.pin_sccb_sda = SIOD_GPIO_NUM;
  config.pin_sccb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn     = PWDN_GPIO_NUM;
  config.pin_reset    = RESET_GPIO_NUM;
  config.xclk_freq_hz = 10000000;
  config.pixel_format = PIXFORMAT_JPEG;

  if (psramFound()) {
    Serial.println("PSRAM: CO");
    config.frame_size   = FRAMESIZE_VGA;
    config.jpeg_quality = 12;
    config.fb_count     = 2;
    config.fb_location  = CAMERA_FB_IN_PSRAM;
    config.grab_mode    = CAMERA_GRAB_LATEST;
  } else {
    Serial.println("PSRAM: KHONG");
    config.frame_size   = FRAMESIZE_QVGA;
    config.jpeg_quality = 16;
    config.fb_count     = 1;
    config.fb_location  = CAMERA_FB_IN_DRAM;
    config.grab_mode    = CAMERA_GRAB_WHEN_EMPTY;
  }

  esp_err_t err = esp_camera_init(&config);
  if (err != ESP_OK) {
    Serial.printf("Loi khoi tao Camera OV3660: 0x%x\n", err);
    return false;
  }

  sensor_t* s = esp_camera_sensor_get();
  if (s && s->id.PID == OV3660_PID) {
    s->set_vflip(s, 1);
    s->set_brightness(s, 1);
    s->set_saturation(s, -2);
  }
  Serial.println("Khoi tao Camera OV3660 thanh cong!");
  return true;
}

// ================= 6. ĐIỀU KHIỂN RELAY (ĐÃ LẮP DIODE) & ĐỌC CẢM BIẾN =================
void setRelayPhysical(bool on) {
  if (on) {
    pinMode(RELAY_PIN, OUTPUT);
    digitalWrite(RELAY_PIN, LOW);
  } else {
    pinMode(RELAY_PIN, INPUT); // Thả nổi kết hợp diode 1N4007 để ngắt hoàn toàn dòng giữ
  }
  isPumpOn = on;
  Serial.println(on ? ">>> RELAY: BAT (IO14 = LOW)" : ">>> RELAY: TAT (IO14 = INPUT)");
}

bool isSoilDry() {
  return digitalRead(SOIL_DO_PIN) == SOIL_DRY_STATE;
}

int readSoilMoisturePercent() {
  return isSoilDry() ? 35 : 80;
}

// Đo siêu âm AJ-SR04M có thử lại 3 lần để chống nhiễu mất xung
float readWaterDistanceCm() {
  for (int i = 0; i < 3; i++) {
    digitalWrite(TRIG_PIN, LOW);
    delayMicroseconds(5);
    digitalWrite(TRIG_PIN, HIGH);
    delayMicroseconds(20);
    digitalWrite(TRIG_PIN, LOW);

    unsigned long duration = pulseIn(ECHO_PIN, HIGH, 30000UL);
    if (duration > 0) {
      float dist = (duration * 0.0343f) / 2.0f;
      if (dist >= 15.0f && dist <= 450.0f) {
        return dist;
      }
    }
    delay(30);
  }
  return -1.0;
}

int calcWaterPercent(float distanceCm) {
  if (distanceCm < 0) return -1;
  float pct = (TANK_EMPTY_CM - distanceCm) / (TANK_EMPTY_CM - TANK_FULL_CM) * 100.0f;
  return constrain((int)pct, 0, 100);
}

bool isWaterBelowLimit(float distanceCm, int waterPercent) {
  return (distanceCm < 0) || (distanceCm >= TANK_EMPTY_CM) || (waterPercent <= WATER_LOW_PERCENT);
}

void updateStageLocal(const String& newStage) {
  String s = newStage;
  s.toLowerCase();
  if (s != "seedling" && s != "flowering" && s != "fruiting" && s != "unknown") {
    s = "unknown";
  }
  currentStage      = s;
  targetMoisturePct = getTargetMoistureForStage(currentStage);
  Serial.printf("[STAGE] Cap nhat giai doan: %s -> Nguong do am: %d%%\n",
                currentStage.c_str(), targetMoisturePct);
}

// ================= 7. GIAO TIẾP HTTP LÊN FASTAPI =================
void postJsonToServer(const String& path, const String& payload) {
  if (WiFi.status() != WL_CONNECTED) return;

  WiFiClient client;
  if (!client.connect(serverHost, serverPort)) {
    Serial.println("[HTTP] Khong ket noi duoc Server cho " + path);
    return;
  }

  client.println("POST " + path + " HTTP/1.1");
  client.println("Host: " + String(serverHost) + ":" + String(serverPort));
  client.println("Content-Type: application/json");
  client.println("Content-Length: " + String(payload.length()));
  client.println("Connection: close");
  client.println();
  client.print(payload);

  unsigned long timeout = millis();
  while (client.connected() && millis() - timeout < 3000UL) {
    while (client.available()) client.read();
  }
  client.stop();
}

bool registerIpToServer() {
  if (WiFi.status() != WL_CONNECTED) return false;

  WiFiClient client;
  if (!client.connect(serverHost, serverPort)) {
    Serial.println("Chua ket noi duoc FastAPI de dang ky IP.");
    return false;
  }
  String payload = "{\"ip\":\"" + WiFi.localIP().toString() + "\"}";
  client.println("POST /api/device/register HTTP/1.1");
  client.println("Host: " + String(serverHost) + ":" + String(serverPort));
  client.println("Content-Type: application/json");
  client.println("Content-Length: " + String(payload.length()));
  client.println("Connection: close");
  client.println();
  client.print(payload);

  String resp = "";
  unsigned long timeout = millis();
  while (client.connected() && millis() - timeout < 3000UL) {
    while (client.available()) {
      resp += (char)client.read();
      timeout = millis();
    }
  }
  client.stop();

  if (resp.indexOf("200 OK") == -1) {
    return false;
  }

  int idx = resp.indexOf("\"server_epoch\":");
  if (idx != -1) {
    long epoch = resp.substring(idx + 15).toInt();
    syncTimeFromEpoch(epoch);
  }
  Serial.println("Da dang ky IP len Server: " + WiFi.localIP().toString());
  return true;
}

void sendWaterAlertToServer(float distanceCm, int waterPercent, const String& reason) {
  String payload = "{";
  payload += "\"type\":\"LOW_WATER\",";
  payload += "\"reason\":\"" + reason + "\",";
  payload += "\"water_distance_cm\":" + String(distanceCm, 1) + ",";
  payload += "\"water_percent\":" + String(waterPercent) + ",";
  payload += "\"pump_on\":" + String(isPumpOn ? "true" : "false") + ",";
  payload += "\"message\":\"Be nuoc dat nguong gioi han, yeu cau cap them nuoc!\"";
  payload += "}";
  postJsonToServer("/api/device/alert", payload);
}

void sendWateringDoneToServer(const String& modeStr, const String& reason, int cyclesDone) {
  bool  soilDry  = isSoilDry();
  int   soilPct  = readSoilMoisturePercent();
  float distCm   = readWaterDistanceCm();
  int   waterPct = calcWaterPercent(distCm);

  String payload = "{";
  payload += "\"mode\":\"" + modeStr + "\",";
  payload += "\"reason\":\"" + reason + "\",";
  payload += "\"stage\":\"" + currentStage + "\",";
  payload += "\"target_moisture\":" + String(targetMoisturePct) + ",";
  payload += "\"soil_dry\":" + String(soilDry ? "true" : "false") + ",";
  payload += "\"soil_percent\":" + String(soilPct) + ",";
  payload += "\"water_distance_cm\":" + String(distCm, 1) + ",";
  payload += "\"water_percent\":" + String(waterPct) + ",";
  payload += "\"pump_on\":false,";
  payload += "\"cycles_done\":" + String(cyclesDone) + ",";
  payload += "\"auto_locked\":" + String(autoWateringLocked ? "true" : "false");
  payload += "}";
  postJsonToServer("/api/device/watering-done", payload);
  Serial.printf("[CHOT PHIEN TUOI] mode=%s | reason=%s | cycles=%d | soil=%d%%\n",
                modeStr.c_str(), reason.c_str(), cyclesDone, soilPct);
}

void finishWateringSession(const String& reason, bool triggerLowWaterAlert = false,
                           float alertDist = -1.0, int alertPct = -1) {
  setRelayPhysical(false);
  String modeStr = (wateringMode == MODE_MANUAL) ? "MANUAL" : "AUTO";
  int doneCycles = currentCycle;

  if (wateringMode == MODE_AUTO) {
    autoWateringLocked = true;
    Serial.println("[LOCK] Da khoa tuoi tu dong den chu ky gui anh tiep theo.");
  }

  wateringMode     = MODE_NONE;
  wateringState    = STATE_IDLE;
  currentCycle     = 0;
  singleShotManual = false;
  lowWaterHits     = 0;

  if (triggerLowWaterAlert) {
    sendWaterAlertToServer(alertDist, alertPct, reason);
  }
  sendWateringDoneToServer(modeStr, reason, doneCycles);
}

bool startAutoWateringSession() {
  if (autoWateringLocked || wateringState != STATE_IDLE) {
    return false;
  }

  int soilPct = readSoilMoisturePercent();
  if (soilPct >= targetMoisturePct) {
    Serial.printf("[AUTO] Do am dat (%d%%) da dat nguong (%d%%) -> Khong can tuoi.\n",
                  soilPct, targetMoisturePct);
    return false;
  }

  float dist = readWaterDistanceCm();
  int pct    = calcWaterPercent(dist);
  if (isWaterBelowLimit(dist, pct)) {
    sendWaterAlertToServer(dist, pct, "PUMP_BLOCKED_LOW_WATER");
    return false;
  }

  wateringMode       = MODE_AUTO;
  wateringState      = STATE_PUMPING;
  pumpDurationMs     = AUTO_PUMP_TIME_MS;
  maxCycles          = MAX_WATERING_CYCLES;
  currentCycle       = 1;
  singleShotManual   = false;
  lowWaterHits       = 0;
  stateStartTime     = millis();
  lastWaterCheckTime = stateStartTime;

  setRelayPhysical(true);
  Serial.printf("[AUTO] Bat dau tuoi nhip 1/%d (5s) | Stage=%s | Nguong=%d%%\n",
                maxCycles, currentStage.c_str(), targetMoisturePct);
  return true;
}

// ================= 8. CÁC ENDPOINT HTTP TRÊN ESP32-CAM =================
void handleSensors() {
  bool  soilDry    = isSoilDry();
  int   soilPct    = readSoilMoisturePercent();
  float distanceCm = readWaterDistanceCm();
  int   waterPct   = calcWaterPercent(distanceCm);
  bool  waterLow   = isWaterBelowLimit(distanceCm, waterPct);

  String json = "{";
  json += "\"soil_dry\":" + String(soilDry ? "true" : "false") + ",";
  json += "\"soil_percent\":" + String(soilPct) + ",";
  json += "\"water_distance_cm\":" + String(distanceCm, 1) + ",";
  json += "\"water_percent\":" + String(waterPct) + ",";
  json += "\"water_low\":" + String(waterLow ? "true" : "false") + ",";
  json += "\"pump_on\":" + String(isPumpOn ? "true" : "false") + ",";
  json += "\"stage\":\"" + currentStage + "\",";
  json += "\"target_moisture\":" + String(targetMoisturePct) + ",";
  json += "\"auto_locked\":" + String(autoWateringLocked ? "true" : "false");
  json += "}";

  server.send(200, "application/json", json);
}

void handleCapture() {
  camera_fb_t* fb = esp_camera_fb_get();
  if (fb) esp_camera_fb_return(fb);
  fb = esp_camera_fb_get();

  if (!fb) {
    server.send(500, "application/json", "{\"error\":\"Camera capture failed\"}");
    return;
  }

  WiFiClient client = server.client();
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: image/jpeg");
  client.println("Content-Length: " + String(fb->len));
  client.println("Connection: close");
  client.println();

  const size_t chunkSize = 1024;
  for (size_t offset = 0; offset < fb->len; offset += chunkSize) {
    size_t len = (fb->len - offset < chunkSize) ? (fb->len - offset) : chunkSize;
    client.write(fb->buf + offset, len);
  }
  esp_camera_fb_return(fb);
}

void handleSetStage() {
  if (!server.hasArg("stage")) {
    server.send(400, "application/json", "{\"error\":\"Thieu tham so stage\"}");
    return;
  }
  updateStageLocal(server.arg("stage"));
  String json = "{\"stage\":\"" + currentStage + "\",\"target_moisture\":" + String(targetMoisturePct) + "}";
  server.send(200, "application/json", json);
}

void handlePumpOn() {
  float dist = readWaterDistanceCm();
  int pct    = calcWaterPercent(dist);
  if (isWaterBelowLimit(dist, pct)) {
    sendWaterAlertToServer(dist, pct, "PUMP_BLOCKED_LOW_WATER");
    server.send(400, "application/json", "{\"pump_on\":false,\"error\":\"Be nuoc dat nguong gioi han, yeu cau cap them nuoc!\"}");
    return;
  }

  int soilPct = readSoilMoisturePercent();
  if (soilPct >= targetMoisturePct - 5) {
    singleShotManual = true;
    maxCycles        = 1;
  } else {
    singleShotManual = false;
    maxCycles        = MAX_WATERING_CYCLES;
  }

  wateringMode       = MODE_MANUAL;
  wateringState      = STATE_PUMPING;
  pumpDurationMs     = MANUAL_PUMP_TIME_MS;
  currentCycle       = 1;
  lowWaterHits       = 0;
  stateStartTime     = millis();
  lastWaterCheckTime = stateStartTime;

  setRelayPhysical(true);

  String json = "{";
  json += "\"pump_on\":true,";
  json += "\"mode\":\"MANUAL\",";
  json += "\"stage\":\"" + currentStage + "\",";
  json += "\"target_moisture\":" + String(targetMoisturePct) + ",";
  json += "\"soil_percent\":" + String(soilPct) + ",";
  json += "\"single_shot\":" + String(singleShotManual ? "true" : "false") + ",";
  json += "\"message\":\"Da bat bom thu cong 15s\"";
  json += "}";
  server.send(200, "application/json", json);
}

void handlePumpOff() {
  int doneCycles = currentCycle;
  bool wasAuto   = (wateringMode == MODE_AUTO);

  setRelayPhysical(false);
  if (wasAuto) autoWateringLocked = true;

  wateringMode     = MODE_NONE;
  wateringState    = STATE_IDLE;
  currentCycle     = 0;
  singleShotManual = false;
  lowWaterHits     = 0;

  bool  soilDry  = isSoilDry();
  int   soilPct  = readSoilMoisturePercent();
  float distCm   = readWaterDistanceCm();
  int   waterPct = calcWaterPercent(distCm);

  String json = "{";
  json += "\"pump_on\":false,";
  json += "\"reason\":\"MANUAL_USER_STOP\",";
  json += "\"stage\":\"" + currentStage + "\",";
  json += "\"target_moisture\":" + String(targetMoisturePct) + ",";
  json += "\"soil_dry\":" + String(soilDry ? "true" : "false") + ",";
  json += "\"soil_percent\":" + String(soilPct) + ",";
  json += "\"water_distance_cm\":" + String(distCm, 1) + ",";
  json += "\"water_percent\":" + String(waterPct) + ",";
  json += "\"cycles_done\":" + String(doneCycles) + ",";
  json += "\"auto_locked\":" + String(autoWateringLocked ? "true" : "false") + ",";
  json += "\"message\":\"Da tat bom theo lenh nguoi dung\"";
  json += "}";
  server.send(200, "application/json", json);
}

// ================= 9. CHU KỲ GỬI ẢNH ĐỊNH KỲ 2 GIỜ & ĐỒNG BỘ OFFLINE =================
String extractStageFromResponse(const String& resp) {
  if (resp.indexOf("\"flowering\"") != -1) return "flowering";
  if (resp.indexOf("\"fruiting\"")  != -1) return "fruiting";
  if (resp.indexOf("\"seedling\"")  != -1) return "seedling";
  return "unknown";
}

bool uploadReportToServer(bool soilDry, int soilPct, float distanceCm, int waterPct,
                          bool waterLow, bool pumpOn, const uint8_t* imgBuf, size_t imgLen,
                          const String& recordedAt, bool isOfflineSync, String& outResp) {
  WiFiClient client;
  if (!client.connect(serverHost, serverPort)) return false;

  String boundary = "----ESP32CamBoundary";
  String head = "";
  head += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"soil_dry\"\r\n\r\n" + String(soilDry ? 1 : 0) + "\r\n";
  head += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"soil_percent\"\r\n\r\n" + String(soilPct) + "\r\n";
  head += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"water_distance_cm\"\r\n\r\n" + String(distanceCm, 1) + "\r\n";
  head += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"water_percent\"\r\n\r\n" + String(waterPct) + "\r\n";
  head += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"water_low\"\r\n\r\n" + String(waterLow ? 1 : 0) + "\r\n";
  head += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"pump_on\"\r\n\r\n" + String(pumpOn ? 1 : 0) + "\r\n";
  head += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"is_offline_sync\"\r\n\r\n" + String(isOfflineSync ? 1 : 0) + "\r\n";
  if (recordedAt.length() > 0) {
    head += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"recorded_at\"\r\n\r\n" + recordedAt + "\r\n";
  }
  head += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"image\"; filename=\"tomato.jpg\"\r\nContent-Type: image/jpeg\r\n\r\n";
  String tail = "\r\n--" + boundary + "--\r\n";

  size_t totalLen = head.length() + imgLen + tail.length();
  client.println("POST /api/analyze HTTP/1.1");
  client.println("Host: " + String(serverHost) + ":" + String(serverPort));
  client.println("Content-Type: multipart/form-data; boundary=" + boundary);
  client.println("Content-Length: " + String(totalLen));
  client.println("Connection: close");
  client.println();

  client.print(head);
  const size_t chunkSize = 1024;
  for (size_t offset = 0; offset < imgLen; offset += chunkSize) {
    size_t len = (imgLen - offset < chunkSize) ? (imgLen - offset) : chunkSize;
    client.write(imgBuf + offset, len);
  }
  client.print(tail);

  outResp = "";
  unsigned long timeout = millis();
  while (client.connected() && millis() - timeout < 10000UL) {
    while (client.available()) {
      outResp += (char)client.read();
      timeout = millis();
    }
  }
  client.stop();
  return outResp.indexOf("200 OK") != -1;
}

void flushOfflineQueue() {
  while (offlineCount > 0) {
    OfflineRecord& rec = offlineQueue[0];
    String dummyResp;
    bool ok = uploadReportToServer(rec.soilDry, rec.soilPct, rec.distanceCm, rec.waterPct,
                                   rec.waterLow, rec.pumpOn, rec.imgBuf, rec.imgLen,
                                   String(rec.timestamp), true, dummyResp);
    if (!ok) {
      Serial.println("[OFFLINE] Gui bu that bai, giu lai hang doi cho chu ky sau.");
      return;
    }
    Serial.printf("[OFFLINE] Da dong bo thanh cong ban ghi luc %s\n", rec.timestamp);
    if (rec.imgBuf) free(rec.imgBuf);
    for (int i = 1; i < offlineCount; i++) {
      offlineQueue[i - 1] = offlineQueue[i];
    }
    offlineCount--;
  }
}

void sendAutoReportToServer() {
  autoWateringLocked = false;

  bool  soilDry    = isSoilDry();
  int   soilPct    = readSoilMoisturePercent();
  float distanceCm = readWaterDistanceCm();
  int   waterPct   = calcWaterPercent(distanceCm);
  bool  waterLow   = isWaterBelowLimit(distanceCm, waterPct);

  camera_fb_t* fb = esp_camera_fb_get();
  if (fb) esp_camera_fb_return(fb);
  fb = esp_camera_fb_get();
  if (!fb) return;

  bool sentOk = false;
  String response = "";

  // Kiểm tra và khôi phục kết nối Server ngay trong chu kỳ định kỳ 2 giờ
  if (WiFi.status() == WL_CONNECTED) {
    isRegistered = registerIpToServer();
    if (isRegistered) {
      flushOfflineQueue();
      sentOk = uploadReportToServer(soilDry, soilPct, distanceCm, waterPct, waterLow,
                                    isPumpOn, fb->buf, fb->len,
                                    getFormattedLocalTime(), false, response);
    }
  }

  if (sentOk) {
    esp_camera_fb_return(fb);
    updateStageLocal(extractStageFromResponse(response));

    if (waterLow) {
      sendWaterAlertToServer(distanceCm, waterPct, "PERIODIC_CHECK_LOW_WATER");
      return;
    }
    if (response.indexOf("\"WATER_NOW\"") != -1) {
      startAutoWateringSession();
    }
  } else {
    // Mất mạng hoặc Server đang tắt -> Lưu lại đúng thời gian và tự tưới theo giai đoạn cũ
    Serial.printf("[OFFLINE] Mat ket noi Server -> Luu hang doi & dung giai doan cu (%s, nguong %d%%)\n",
                  currentStage.c_str(), targetMoisturePct);
    pushOfflineRecord(soilDry, soilPct, distanceCm, waterPct, waterLow, isPumpOn, fb->buf, fb->len);
    esp_camera_fb_return(fb);

    if (!waterLow && soilPct < targetMoisturePct) {
      startAutoWateringSession();
    }
  }
}

void setup() {
  // Tắt bơm ngay lập tức bằng INPUT (kết hợp diode 1N4007)
  setRelayPhysical(false);

  Serial.begin(115200);
  delay(500);

  pinMode(SOIL_DO_PIN, INPUT);
  pinMode(TRIG_PIN, OUTPUT);
  digitalWrite(TRIG_PIN, LOW);
  pinMode(ECHO_PIN, INPUT);

  if (!initCamera()) return;

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(ssid, password);
  Serial.print("Dang ket noi Hotspot");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWiFi OK! IP ESP32-CAM: " + WiFi.localIP().toString());

  server.on("/sensors",  HTTP_GET,  handleSensors);
  server.on("/capture",  HTTP_GET,  handleCapture);
  server.on("/stage",    HTTP_POST, handleSetStage);
  server.on("/pump/on",  HTTP_POST, handlePumpOn);
  server.on("/pump/off", HTTP_POST, handlePumpOff);
  server.begin();

  isRegistered = registerIpToServer();
}

void loop() {
  unsigned long now = millis();

  // Giữ cơ chế tự nối lại Wi-Fi nhưng không chặn máy trạng thái tưới và chu kỳ 2 giờ
  if (WiFi.status() != WL_CONNECTED) {
    isRegistered = false;
    wifiWasDisconnected = true;
    if (now - lastWifiRetry >= WIFI_RETRY_MS) {
      lastWifiRetry = now;
      WiFi.reconnect();
    }
  } else {
    if (wifiWasDisconnected) {
      wifiWasDisconnected = false;
      isRegistered = registerIpToServer();
    }
    server.handleClient();
  }

  // Cập nhật lại mốc thời gian sau khi xử lý HTTP để tránh tràn số âm (unsigned long underflow)
  now = millis();

  // ================= XỬ LÝ MÁY TRẠNG THÁI BƠM =================
  if (wateringState == STATE_PUMPING) {
    // 1. Giám sát mực nước (bỏ qua 1.5s đầu lúc bơm vừa đề-pa để tránh nhiễu khởi động)
    if ((now - stateStartTime >= PUMP_GRACE_PERIOD_MS) &&
        (now - lastWaterCheckTime >= PUMP_WATER_CHECK_MS)) {
      lastWaterCheckTime = now;
      float dist = readWaterDistanceCm();
      int pct    = calcWaterPercent(dist);

      if (dist < 0) {
        Serial.println("[GIAM SAT BOM] Bo qua mau nhieu sieu am (-1.0)");
      } else if (dist >= TANK_EMPTY_CM || pct <= WATER_LOW_PERCENT) {
        lowWaterHits++;
        Serial.printf("[GIAM SAT BOM] Nuoc thap lan %d/%d (%.1f cm | %d%%)\n",
                      lowWaterHits, LOW_WATER_HITS_LIMIT, dist, pct);
        if (lowWaterHits >= LOW_WATER_HITS_LIMIT) {
          finishWateringSession("PUMP_STOPPED_LOW_WATER", true, dist, pct);
          return;
        }
      } else {
        lowWaterHits = 0;
      }
    }

    // 2. Hết thời gian bơm của nhịp hiện tại (5s AUTO / 15s MANUAL)
    now = millis();
    if (now - stateStartTime >= pumpDurationMs) {
      setRelayPhysical(false);

      if (wateringMode == MODE_MANUAL && singleShotManual) {
        finishWateringSession("MANUAL_TARGET_REACHED");
      } else {
        wateringState  = STATE_SOAKING;
        stateStartTime = millis();
        Serial.printf("[SOAK] Nghi 5s sau nhip %d/%d de do cam bien dat...\n", currentCycle, maxCycles);
      }
    }
  } else if (wateringState == STATE_SOAKING) {
    if (now - stateStartTime >= SOAK_TIME_MS) {
      int soilPct = readSoilMoisturePercent();
      bool targetReached = (wateringMode == MODE_MANUAL)
                             ? (soilPct >= targetMoisturePct - 5)
                             : (soilPct >= targetMoisturePct);

      if (targetReached) {
        String reason = (wateringMode == MODE_MANUAL) ? "MANUAL_TARGET_REACHED" : "AUTO_TARGET_REACHED";
        finishWateringSession(reason);
      } else if (currentCycle >= maxCycles) {
        String reason = (wateringMode == MODE_MANUAL) ? "MANUAL_MAX_CYCLES_STILL_DRY" : "AUTO_MAX_CYCLES_STILL_DRY";
        finishWateringSession(reason);
      } else {
        float dist = readWaterDistanceCm();
        int pct    = calcWaterPercent(dist);
        if (isWaterBelowLimit(dist, pct)) {
          finishWateringSession("PUMP_STOPPED_LOW_WATER", true, dist, pct);
        } else {
          currentCycle++;
          lowWaterHits       = 0;
          wateringState      = STATE_PUMPING;
          stateStartTime     = millis();
          lastWaterCheckTime = stateStartTime;
          setRelayPhysical(true);
          Serial.printf("[NEXT] Chua du am (%d%% < %d%%) -> Bat nhip %d/%d\n",
                        soilPct, targetMoisturePct, currentCycle, maxCycles);
        }
      }
    }
  }

  // ================= CHU KỲ GỬI ẢNH ĐỊNH KỲ 2 GIỜ =================
  // Chỉ chạy khi bơm đang nghỉ (STATE_IDLE) để không làm trễ thời gian ngắt bơm
  now = millis();
  if (wateringState == STATE_IDLE && (lastAutoTime == 0 || (now - lastAutoTime >= AUTO_INTERVAL_MS))) {
    lastAutoTime = now;
    sendAutoReportToServer();
  }
}