// =============================================================================
//  «Ақылды мини-ферма» — ИИ-көз (камера)
//  Плата: AI-Thinker ESP32-CAM на программаторе ESP32-CAM-MB, USB-кабель в ноутбук.
//  Wi-Fi не нужен: программа AkyldyFerma сама находит камеру и забирает фото по USB.
//
//  Протокол (115200):
//    раз в секунду  -> {"t":"cam","fw":1,"ok":1,"flip":0}
//    "snap"         -> строка "JPG <байты>", затем сам JPEG, затем {"t":"cam","snap":<байты>}
//    "snap 1"       -> то же со вспышкой (если света мало)
//    "flip 0|1"     -> перевернуть картинку на 180° (запоминается)
//  Arduino IDE: плата «AI Thinker ESP32-CAM», ядро esp32 (Espressif) 2.x или 3.x.
// =============================================================================
#include "esp_camera.h"
#include "soc/soc.h"
#include "soc/rtc_cntl_reg.h"
#include <Preferences.h>

#define CAM_FW 1
#define FLASH_LED 4

// пины AI-Thinker
#define PWDN_GPIO_NUM 32
#define RESET_GPIO_NUM -1
#define XCLK_GPIO_NUM 0
#define SIOD_GPIO_NUM 26
#define SIOC_GPIO_NUM 27
#define Y9_GPIO_NUM 35
#define Y8_GPIO_NUM 34
#define Y7_GPIO_NUM 39
#define Y6_GPIO_NUM 36
#define Y5_GPIO_NUM 21
#define Y4_GPIO_NUM 19
#define Y3_GPIO_NUM 18
#define Y2_GPIO_NUM 5
#define VSYNC_GPIO_NUM 25
#define HREF_GPIO_NUM 23
#define PCLK_GPIO_NUM 22

Preferences prefs;
bool camOk = false;
uint8_t flip = 0;
uint32_t lastAlive = 0;
String line;

void applyFlip() {
  sensor_t* s = esp_camera_sensor_get();
  if (!s) return;
  s->set_vflip(s, flip);
  s->set_hmirror(s, flip);
}

bool camInit() {
  camera_config_t c = {};
  c.ledc_channel = LEDC_CHANNEL_0;
  c.ledc_timer = LEDC_TIMER_0;
  c.pin_d0 = Y2_GPIO_NUM; c.pin_d1 = Y3_GPIO_NUM; c.pin_d2 = Y4_GPIO_NUM; c.pin_d3 = Y5_GPIO_NUM;
  c.pin_d4 = Y6_GPIO_NUM; c.pin_d5 = Y7_GPIO_NUM; c.pin_d6 = Y8_GPIO_NUM; c.pin_d7 = Y9_GPIO_NUM;
  c.pin_xclk = XCLK_GPIO_NUM; c.pin_pclk = PCLK_GPIO_NUM; c.pin_vsync = VSYNC_GPIO_NUM; c.pin_href = HREF_GPIO_NUM;
  c.pin_sccb_sda = SIOD_GPIO_NUM; c.pin_sccb_scl = SIOC_GPIO_NUM;
  c.pin_pwdn = PWDN_GPIO_NUM; c.pin_reset = RESET_GPIO_NUM;
  c.xclk_freq_hz = 20000000;
  c.pixel_format = PIXFORMAT_JPEG;
  c.frame_size = FRAMESIZE_HVGA;          // 480x320 — ~12 КБ, по USB ~1 с
  c.jpeg_quality = 12;
  c.fb_count = psramFound() ? 2 : 1;
  c.fb_location = psramFound() ? CAMERA_FB_IN_PSRAM : CAMERA_FB_IN_DRAM;
  c.grab_mode = CAMERA_GRAB_LATEST;
  if (esp_camera_init(&c) != ESP_OK) return false;
  applyFlip();
  return true;
}

void alive() {
  Serial.printf("{\"t\":\"cam\",\"fw\":%d,\"ok\":%d,\"flip\":%d}\n", CAM_FW, camOk ? 1 : 0, flip);
}

void snap(bool useFlash) {
  if (!camOk) { camOk = camInit(); if (!camOk) { Serial.println("{\"t\":\"cam\",\"err\":\"init\"}"); return; } }
  if (useFlash) { digitalWrite(FLASH_LED, HIGH); delay(150); }
  // первые кадры старые / без автоэкспозиции — выбрасываем
  for (int i = 0; i < 2; i++) { camera_fb_t* f = esp_camera_fb_get(); if (f) esp_camera_fb_return(f); }
  camera_fb_t* fb = esp_camera_fb_get();
  if (useFlash) digitalWrite(FLASH_LED, LOW);
  if (!fb) { Serial.println("{\"t\":\"cam\",\"err\":\"capture\"}"); return; }
  Serial.printf("JPG %u\n", (unsigned)fb->len);
  Serial.write(fb->buf, fb->len);
  Serial.flush();
  Serial.printf("\n{\"t\":\"cam\",\"snap\":%u}\n", (unsigned)fb->len);
  esp_camera_fb_return(fb);
}

void handle(String s) {
  s.trim();
  if (s.startsWith("snap")) snap(s.endsWith("1"));
  else if (s.startsWith("flip")) {
    flip = s.endsWith("1") ? 1 : 0;
    prefs.putUChar("flip", flip);
    applyFlip();
    alive();
  }
  else if (s == "ping") alive();
}

void setup() {
  WRITE_PERI_REG(RTC_CNTL_BROWN_OUT_REG, 0);    // от USB ноутбука бывает просадка при старте камеры
  pinMode(FLASH_LED, OUTPUT); digitalWrite(FLASH_LED, LOW);
  Serial.setTxBufferSize(4096);
  Serial.begin(115200);
  prefs.begin("cam", false);
  flip = prefs.getUChar("flip", 0);
  camOk = camInit();
  alive();
}

void loop() {
  while (Serial.available()) {
    char ch = Serial.read();
    if (ch == '\n') { handle(line); line = ""; }
    else if (ch != '\r' && line.length() < 32) line += ch;
  }
  if (millis() - lastAlive > 1000) { lastAlive = millis(); alive(); }
  delay(2);
}
