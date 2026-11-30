// =============================================================================
//  «Ақылды мини-ферма» v2 — роборука + Arduino Uno + программа на ноутбуке
//
//  Управление: ИК-пульт (1 Тексеру · 2 Суару · 3 Нәтиже · 4 Сұрыптау · 5 Авто · 0 Стоп)
//              и программа «Ақылды ферма» на ноутбуке (USB, 115200).
//  Все настройки (границы, позы, калибровки) хранятся в EEPROM Uno.
//
//  Библиотеки: Servo, IRremote 4.x (Armin Joachimsmeyer)
//  Пины: серво D9 D10 D11 D12 · реле помпы D8 · ИК D6 · LED зелёный D4, красный D3
//        TCS3200: OUT A3, S2 A4, S3 A5 (S0→5V, S1→GND) · датчик воды: S A1, «+» A0
//        v10 (2-тур): DHT11 S→D2 · датчик света A2 (фоторезистор A2–GND без резистора,
//        или модуль: AO→A2). Камера ESP32-CAM подключается к ноутбуку отдельно.
// =============================================================================
#include <Servo.h>
#include <EEPROM.h>
#define NO_LED_FEEDBACK_CODE
#include <IRremote.hpp>

#define FW_VER            13
#define NUM_SERVOS        4        // s1 основание, s2 вперёд-назад, s3 вверх-вниз, s4 захват
#define RELAY_ACTIVE_LOW  1
#define STEP_MS           12       // 1° за 12 мс
#define GRIP_STEP_MS      6
#define SOIL_WAIT_MS      2000
#define STATUS_MS         250      // статус в программу 4 раза в секунду

const uint8_t SERVO_PIN[NUM_SERVOS] = {9, 10, 11, 12};
const uint8_t GRIP = NUM_SERVOS - 1;

#define PIN_IR        6
#define PIN_PUMP      8
#define PIN_MOIST     A1
#define PIN_MOIST_PWR A0
#define PIN_TCS_OUT   A3
#define PIN_TCS_S2    A4
#define PIN_TCS_S3    A5
#define PIN_GREEN     3        // v11: зелёный светодиод на D3 (так подключено на макете)
#define PIN_RED       4
#define PIN_DHT       2
#define PIN_LIGHT     A2

enum {
  P_HOME, P_A1, P_A2, P_A3, P_M1, P_M2, P_M3, P_W1, P_W2, P_W3,
  P_FA, P_FG, P_SCAN, P_B1, P_B2, P_B3, NUM_POSES
};
const char* const POSE_NAME[NUM_POSES] = {
  "home", "a1", "a2", "a3", "m1", "m2", "m3", "w1", "w2", "w3",
  "fa", "fg", "scan", "b1", "b2", "b3"
};
enum { K_RED, K_ORANGE, K_GREEN };
enum { BTN_STOP = 5 };

// ----------------------------- EEPROM ----------------------------------------
struct Config {
  uint16_t magic;
  uint8_t  pose[NUM_POSES][NUM_SERVOS];
  uint16_t poseSet;                 // бит на каждую записанную позу
  uint8_t  lo[NUM_SERVOS], hi[NUM_SERVOS];
  uint8_t  gripOpen, gripClose, gripSet;   // gripSet: бит0 открыт, бит1 закрыт
  int16_t  moistAir, moistWater;    // сухо / мокро (сырые значения)
  uint8_t  moistSet;                // бит0 сухо, бит1 мокро
  uint8_t  dryPct;
  uint16_t pumpMs;
  int16_t  colRef[3][2];            // доли r,g (‰) для красного/оранжевого/зелёного
  uint16_t colC[3];
  uint16_t colEmptyC;
  uint8_t  colSet;                  // биты 0..2 эталоны, бит3 «пусто»
  uint8_t  ir[6][2];                // коды кнопок 1..5 и Стоп
  uint8_t  nPots;                   // сколько горшков на макете (1..3)
  uint8_t  useOrange;               // (не используется: 2 класса - красный и зелёный)
  uint8_t  autoWater;               // автополив: 1 = сам поливает, когда сухо
  // --- v10: датчик света (добавлено в конец, старые настройки не теряются)
  int16_t  lightDark, lightBright;  // сырые значения «темно» / «светло»
  uint8_t  lightSet;                // бит0 темно, бит1 светло
  uint8_t  nightNoWater;            // 1 = ночью автополив не включается
  uint8_t  nightPct;                // ниже этого % света — ночь
};
#define CFG_MAGIC 0xFB02
Config cfg;
bool cfgBad = false;

// ----------------------------- СОСТОЯНИЕ -------------------------------------
Servo servo[NUM_SERVOS];
uint8_t cur[NUM_SERVOS];
bool tcsOk = false, busy = false, aborted = false, pumpOn = false, liveMoist = false;
uint8_t ledState = 0;               // 0 выкл, 1 красный, 2 зелёный, 3 оба
int8_t moistPct[3] = {-1, -1, -1};
int8_t lastCls = -9;
uint8_t curCmd = 0;
char job[20] = "idle";
uint32_t lastStatus = 0, lastCmdEnd = 0, lastLive = 0, lastJog = 0;
uint32_t lastMeasure = 0, lastWater = 0, ledManualUntil = 0;
int moistRaw = -1;
int lightRaw = -1;
int8_t lightPct = -1;             // -1 = датчик не откалиброван
bool night = false;
int8_t airT = -128, airH = -1;    // DHT11; -128/-1 = нет датчика
uint8_t dhtFail = 0;
uint32_t lastDht = 0, lastLight = 0;
uint8_t jt[NUM_SERVOS];           // цель ручного движения (не блокирует)
bool jogging = false;
bool gripOn = true;               // захват под током (держит)
bool armOn = true;                // s1-s3 под током
uint32_t armT = 0;
uint32_t gripT = 0;
uint16_t lastR, lastG, lastB, lastC;
int16_t lastRn, lastGn;
char serialBuf[48];
uint8_t serialLen = 0;

// ----------------------------- ПРОТОТИПЫ -------------------------------------
void printCfg();
void status(bool force);
bool waitMs(uint16_t ms);
bool moveTo(const uint8_t* target, bool withGrip, uint8_t stepMs);
int8_t buttonOf(uint8_t cmd);
void handleLine(char* s);

// ----------------------------- ВЫВОД -----------------------------------------
void setJob(const char* j) { strncpy(job, j, sizeof(job) - 1); job[sizeof(job) - 1] = 0; status(true); }
void setJobN(const char* j, uint8_t n) { char b[20]; snprintf(b, sizeof(b), "%s:%d", j, n); setJob(b); }
void evOk(const __FlashStringHelper* what) { Serial.print(F("{\"t\":\"ok\",\"what\":\"")); Serial.print(what); Serial.println(F("\"}")); }
void evErr(const __FlashStringHelper* what) { Serial.print(F("{\"t\":\"err\",\"msg\":\"")); Serial.print(what); Serial.println(F("\"}")); }

void printArr8(const uint8_t* a, uint8_t n) {
  Serial.print('[');
  for (uint8_t i = 0; i < n; i++) { if (i) Serial.print(','); Serial.print(a[i]); }
  Serial.print(']');
}

void status(bool force) {
  if (!force && millis() - lastStatus < STATUS_MS) return;
  lastStatus = millis();
  Serial.print(F("{\"t\":\"st\",\"a\":")); printArr8(cur, NUM_SERVOS);
  Serial.print(F(",\"busy\":")); Serial.print(busy);
  Serial.print(F(",\"cmd\":")); Serial.print(curCmd);
  Serial.print(F(",\"job\":\"")); Serial.print(job);
  Serial.print(F("\",\"pump\":")); Serial.print(pumpOn);
  Serial.print(F(",\"led\":")); Serial.print(ledState);
  Serial.print(F(",\"mp\":[")); for (uint8_t i = 0; i < 3; i++) { if (i) Serial.print(','); Serial.print(moistPct[i]); }
  Serial.print(F("],\"cls\":")); Serial.print(lastCls);
  Serial.print(F(",\"tcs\":")); Serial.print(tcsOk);
  Serial.print(F(",\"live\":")); Serial.print(liveMoist);
  Serial.print(F(",\"gr\":")); Serial.print(gripOn);
  Serial.print(F(",\"ar\":")); Serial.print(armOn);
  Serial.print(F(",\"mr\":")); Serial.print(moistRaw);
  Serial.print(F(",\"tc\":")); Serial.print(airT);
  Serial.print(F(",\"ha\":")); Serial.print(airH);
  Serial.print(F(",\"lr\":")); Serial.print(lightRaw);
  Serial.print(F(",\"lx\":")); Serial.print(lightPct);
  Serial.print(F(",\"nt\":")); Serial.print(night);
  Serial.println('}');
}

void printCfg() {
  Serial.print(F("{\"t\":\"cfg\",\"v\":")); Serial.print(FW_VER);
  Serial.print(F(",\"poses\":["));
  for (uint8_t p = 0; p < NUM_POSES; p++) { if (p) Serial.print(','); printArr8(cfg.pose[p], NUM_SERVOS); }
  Serial.print(F("],\"poseSet\":")); Serial.print(cfg.poseSet);
  Serial.print(F(",\"lo\":")); printArr8(cfg.lo, NUM_SERVOS);
  Serial.print(F(",\"hi\":")); printArr8(cfg.hi, NUM_SERVOS);
  Serial.print(F(",\"gOpen\":")); Serial.print(cfg.gripOpen);
  Serial.print(F(",\"gClose\":")); Serial.print(cfg.gripClose);
  Serial.print(F(",\"gSet\":")); Serial.print(cfg.gripSet);
  Serial.print(F(",\"air\":")); Serial.print(cfg.moistAir);
  Serial.print(F(",\"water\":")); Serial.print(cfg.moistWater);
  Serial.print(F(",\"mSet\":")); Serial.print(cfg.moistSet);
  Serial.print(F(",\"dry\":")); Serial.print(cfg.dryPct);
  Serial.print(F(",\"pumpMs\":")); Serial.print(cfg.pumpMs);
  Serial.print(F(",\"colRef\":["));
  for (uint8_t k = 0; k < 3; k++) { if (k) Serial.print(','); Serial.print('['); Serial.print(cfg.colRef[k][0]); Serial.print(','); Serial.print(cfg.colRef[k][1]); Serial.print(','); Serial.print(cfg.colC[k]); Serial.print(']'); }
  Serial.print(F("],\"colEmpty\":")); Serial.print(cfg.colEmptyC);
  Serial.print(F(",\"cSet\":")); Serial.print(cfg.colSet);
  Serial.print(F(",\"pots\":")); Serial.print(cfg.nPots);
  Serial.print(F(",\"orange\":")); Serial.print(cfg.useOrange);
  Serial.print(F(",\"aw\":")); Serial.print(cfg.autoWater);
  Serial.print(F(",\"bad\":")); Serial.print(cfgBad);
  Serial.print(F(",\"ld\":")); Serial.print(cfg.lightDark);
  Serial.print(F(",\"lb\":")); Serial.print(cfg.lightBright);
  Serial.print(F(",\"lSet\":")); Serial.print(cfg.lightSet);
  Serial.print(F(",\"nw\":")); Serial.print(cfg.nightNoWater);
  Serial.print(F(",\"np\":")); Serial.print(cfg.nightPct);
  Serial.print(F(",\"ir\":["));
  for (uint8_t b = 0; b < 6; b++) { if (b) Serial.print(','); Serial.print(cfg.ir[b][0]); }
  Serial.println(F("]}"));
}

// ----------------------------- КОНФИГ ----------------------------------------
void lightDefaults() { cfg.lightDark = 0; cfg.lightBright = 0; cfg.lightSet = 0; cfg.nightNoWater = 1; cfg.nightPct = 25; }
void setDefaults() {
  memset(&cfg, 0, sizeof(cfg));
  cfg.magic = CFG_MAGIC;
  for (uint8_t p = 0; p < NUM_POSES; p++) for (uint8_t i = 0; i < NUM_SERVOS; i++) cfg.pose[p][i] = 90;
  for (uint8_t i = 0; i < NUM_SERVOS; i++) { cfg.lo[i] = 0; cfg.hi[i] = 180; }
  cfg.gripOpen = 60; cfg.gripClose = 110;
  cfg.moistAir = 0; cfg.moistWater = 600;
  cfg.dryPct = 40; cfg.pumpMs = 2000;
  cfg.nPots = 1; cfg.useOrange = 0; cfg.autoWater = 0;
  lightDefaults();
  cfg.colRef[K_RED][0] = 560;    cfg.colRef[K_RED][1] = 220;
  cfg.colRef[K_ORANGE][0] = 470; cfg.colRef[K_ORANGE][1] = 310;
  cfg.colRef[K_GREEN][0] = 320;  cfg.colRef[K_GREEN][1] = 430;
  const uint8_t def[6][2] = { {0x0C, 0x45}, {0x18, 0x46}, {0x5E, 0x47}, {0x08, 0x44}, {0x1C, 0x40}, {0x16, 0x19} };
  memcpy(cfg.ir, def, sizeof(def));
}
void saveCfg() { EEPROM.put(0, cfg); }
uint8_t clampA(uint8_t i, int a) {
  int lo = min(cfg.lo[i], 180), hi = min(cfg.hi[i], 180);
  if (lo > hi) { lo = 0; hi = 180; }
  return constrain(a, lo, hi);
}
// Проверка памяти при включении: если какие-то значения испорчены (скачок питания при записи),
// плата чинит их сама и сообщает программе, чтобы та предложила вернуть копию настроек.
void sanitizeCfg() {
  for (uint8_t i = 0; i < NUM_SERVOS; i++)
    if (cfg.lo[i] > 180 || cfg.hi[i] > 180 || cfg.lo[i] > cfg.hi[i]) { cfg.lo[i] = 0; cfg.hi[i] = 180; cfgBad = true; }
  for (uint8_t p = 0; p < NUM_POSES; p++)
    for (uint8_t i = 0; i < NUM_SERVOS; i++)
      if (cfg.pose[p][i] > 180) { cfg.pose[p][i] = 90; cfg.poseSet &= ~(1u << p); cfgBad = true; }
  if (cfg.gripOpen > 180 || cfg.gripClose > 180) { cfg.gripOpen = 60; cfg.gripClose = 110; cfg.gripSet = 0; cfgBad = true; }
  if (cfg.dryPct < 1 || cfg.dryPct > 99) { cfg.dryPct = 40; cfgBad = true; }
  if (cfg.pumpMs < 200 || cfg.pumpMs > 10000) { cfg.pumpMs = 2000; cfgBad = true; }
  if (cfg.autoWater > 1) { cfg.autoWater = 0; cfgBad = true; }
  // после обновления с v9 эти байты пустые (0xFF) — тихо ставим значения по умолчанию
  if (cfg.lightSet > 3 || cfg.nightNoWater > 1 || cfg.nightPct < 1 || cfg.nightPct > 90 ||
      cfg.lightDark < 0 || cfg.lightDark > 1023 || cfg.lightBright < 0 || cfg.lightBright > 1023) { lightDefaults(); saveCfg(); }
  if (cfgBad) saveCfg();
}

// ----------------------------- ВЫХОДЫ ----------------------------------------
void pump(bool on) { pumpOn = on; digitalWrite(PIN_PUMP, (on ^ RELAY_ACTIVE_LOW) ? HIGH : LOW); }
void setLeds(bool red, bool green) {
  digitalWrite(PIN_RED, red); digitalWrite(PIN_GREEN, green);
  ledState = (red ? 1 : 0) | (green ? 2 : 0);
}
// днём: красный = сухо, зелёный = влажно. ночью (датчик света): зелёный горит всегда как ночник, красный = сухо
void ledSummary() {
  bool any = false, dry = false;
  for (uint8_t i = 0; i < 3; i++) if (moistPct[i] >= 0) { any = true; if (moistPct[i] < cfg.dryPct) dry = true; }
  // v13: светодиоды показывают день и ночь: днём горит красный, ночью зелёный.
  // если датчик света не откалиброван — как раньше: красный сухо, зелёный влажно
  if (lightPct >= 0) setLeds(!night, night);
  else setLeds(any && dry, any && !dry);
}

// ----------------------------- ДВИЖЕНИЕ --------------------------------------
bool checkStop() {
  if (IrReceiver.decode()) {
    uint8_t c = IrReceiver.decodedIRData.command;
    bool rep = IrReceiver.decodedIRData.flags & IRDATA_FLAGS_IS_REPEAT;
    bool known = IrReceiver.decodedIRData.protocol != UNKNOWN;
    IrReceiver.resume();
    if (known && !rep && buttonOf(c) == BTN_STOP) aborted = true;
  }
  if (Serial.available() && Serial.peek() == '!') { Serial.read(); aborted = true; }
  if (aborted) pump(false);
  return aborted;
}
bool waitMs(uint16_t ms) {
  uint32_t t = millis();
  while (millis() - t < ms) {
    if (checkStop()) return false;
    status(false);
    delay(2);
  }
  return true;
}
// Защита захвата: MG90S в покое отключается от сигнала (не держит, не жужжит, не греется)
void gripAttach() {
  if (!gripOn) { servo[GRIP].write(cur[GRIP]); servo[GRIP].attach(SERVO_PIN[GRIP]); gripOn = true; }
  gripT = millis();
}
void gripRelax() {
  if (!gripOn || busy || (jogging && jt[GRIP] != cur[GRIP]) || millis() - gripT < 1500) return;
  servo[GRIP].detach();
  pinMode(SERVO_PIN[GRIP], OUTPUT); digitalWrite(SERVO_PIN[GRIP], LOW);
  gripOn = false;
  status(true);
}
// Защита больших серво: когда рука стоит «дома» больше 3 с, s1-s3 отключаются (не держат, не греются).
// Поза «дом» должна быть такой, чтобы рука стояла сама, не падая.
void armAttach() {
  if (!armOn) {
    for (uint8_t i = 0; i < GRIP; i++) { servo[i].write(cur[i]); servo[i].attach(SERVO_PIN[i]); }
    armOn = true;
  }
  armT = millis();
}
bool atHome() {
  if (!(cfg.poseSet & 1)) return false;
  for (uint8_t i = 0; i < GRIP; i++) if (abs((int)cur[i] - (int)cfg.pose[P_HOME][i]) > 2) return false;
  return true;
}
void armRelax() {
  if (!armOn || busy || jogging || millis() - armT < 3000 || !atHome()) return;
  for (uint8_t i = 0; i < GRIP; i++) { servo[i].detach(); pinMode(SERVO_PIN[i], OUTPUT); digitalWrite(SERVO_PIN[i], LOW); }
  armOn = false;
  status(true);
}
bool moveToRaw(const uint8_t* target, bool withGrip, uint8_t stepMs);
bool moveTo(const uint8_t* target, bool withGrip, uint8_t stepMs) {
  jogging = false;
  if (withGrip && target[GRIP] != cur[GRIP]) gripAttach();
  for (uint8_t i = 0; i < GRIP; i++) if (clampA(i, target[i]) != cur[i]) { armAttach(); break; }
  bool ok = moveToRaw(target, withGrip, stepMs);
  if (withGrip) gripT = millis();
  armT = millis();
  memcpy(jt, cur, NUM_SERVOS);
  return ok;
}
bool moveToRaw(const uint8_t* target, bool withGrip, uint8_t stepMs) {
  if (aborted) return false;
  uint8_t start[NUM_SERVOS];
  int maxd = 0;
  for (uint8_t i = 0; i < NUM_SERVOS; i++) {
    start[i] = cur[i];
    if (i == GRIP && !withGrip) continue;
    int d = abs((int)clampA(i, target[i]) - (int)cur[i]);
    if (d > maxd) maxd = d;
  }
  for (int s = 1; s <= maxd; s++) {
    for (uint8_t i = 0; i < NUM_SERVOS; i++) {
      if (i == GRIP && !withGrip) continue;
      int tg = clampA(i, target[i]);
      int a = start[i] + (int)((long)(tg - (int)start[i]) * s / maxd);
      if (a != cur[i]) { cur[i] = a; servo[i].write(a); }
    }
    if (!waitMs(stepMs)) return false;
  }
  return true;
}
bool goPose(uint8_t p) { return moveTo(cfg.pose[p], false, STEP_MS); }
// безопасный переезд: сначала поднять/отвести руку как в «доме», повернуть основание, потом опуститься к точке
bool travel(uint8_t p) {
  if (!(cfg.poseSet & 1)) return goPose(p);
  uint8_t t[NUM_SERVOS]; memcpy(t, cur, NUM_SERVOS);
  for (uint8_t i = 1; i < GRIP; i++) t[i] = cfg.pose[P_HOME][i];
  if (!moveTo(t, false, STEP_MS)) return false;
  t[0] = cfg.pose[p][0];
  if (!moveTo(t, false, STEP_MS)) return false;
  return goPose(p);
}
bool setGrip(uint8_t a) { uint8_t t[NUM_SERVOS]; memcpy(t, cur, NUM_SERVOS); t[GRIP] = a; return moveTo(t, true, GRIP_STEP_MS); }

// ручное движение: плата сразу принимает новые команды, ничего не копится
void jogTick() {
  if (!jogging || millis() - lastJog < 8) return;
  lastJog = millis();
  bool moving = false;
  for (uint8_t i = 0; i < NUM_SERVOS; i++) {
    if (cur[i] == jt[i]) continue;
    if (i == GRIP) gripAttach(); else armAttach();
    cur[i] += (jt[i] > cur[i]) ? 1 : -1;
    servo[i].write(cur[i]);
    moving = true;
  }
  if (!moving) { jogging = false; armT = millis(); setJob("idle"); }
}
void jogStart() { if (!jogging) { jogging = true; setJob("jog"); } }

// ----------------------------- ДАТЧИКИ ---------------------------------------
// датчик стоит в горшке; питание на датчик только на время замера (меньше ржавеет)
int readMoistRaw() {
  digitalWrite(PIN_MOIST_PWR, HIGH); delay(10);
  long sum = 0;
  for (uint8_t i = 0; i < 16; i++) sum += analogRead(PIN_MOIST);
  digitalWrite(PIN_MOIST_PWR, LOW);
  moistRaw = sum / 16;
  return moistRaw;
}
int moistToPct(int raw) {
  if (cfg.moistAir == cfg.moistWater) return 0;
  return constrain(map(raw, cfg.moistAir, cfg.moistWater, 0, 100), 0, 100);
}
void evMoist(int8_t pot, int raw, int pct) {
  Serial.print(F("{\"t\":\"moist\",\"pot\":")); Serial.print(pot);
  Serial.print(F(",\"raw\":")); Serial.print(raw); Serial.print(F(",\"pct\":")); Serial.print(pct); Serial.println('}');
}
// датчик света: фоторезистор между A2 и GND, подтяжка внутри Arduino (резистор не нужен)
int readLightRaw() {
  long sum = 0;
  for (uint8_t i = 0; i < 8; i++) sum += analogRead(PIN_LIGHT);
  lightRaw = sum / 8;
  if ((cfg.lightSet & 3) == 3 && cfg.lightDark != cfg.lightBright) {
    lightPct = constrain(map(lightRaw, cfg.lightDark, cfg.lightBright, 0, 100), 0, 100);
    // гистерезис 5%, чтобы день/ночь не мигали на границе
    if (lightPct < cfg.nightPct) night = true;
    else if (lightPct > cfg.nightPct + 5) night = false;
  } else { lightPct = -1; night = false; }
  lastLight = millis();
  return lightRaw;
}
// DHT11 без библиотеки и без запрета прерываний (серво и пульт не дёргаются). Ошибка — просто пропуск.
bool dhtWait(uint8_t level, uint8_t us) {
  uint32_t t = micros();
  while (((PIND >> 2) & 1) != level) if (micros() - t > us) return false;
  return true;
}
void readDht() {
  lastDht = millis();
  uint8_t d[5] = {0, 0, 0, 0, 0};
  pinMode(PIN_DHT, OUTPUT); digitalWrite(PIN_DHT, LOW); delay(20);
  pinMode(PIN_DHT, INPUT_PULLUP);
  bool ok = dhtWait(0, 120) && dhtWait(1, 120) && dhtWait(0, 120);
  for (uint8_t i = 0; ok && i < 40; i++) {
    if (!dhtWait(1, 90)) { ok = false; break; }
    uint32_t t = micros();
    if (!dhtWait(0, 120)) { ok = false; break; }
    if (micros() - t > 45) d[i >> 3] |= 0x80 >> (i & 7);
  }
  if (ok && (uint8_t)(d[0] + d[1] + d[2] + d[3]) == d[4] && d[0] <= 100 && d[2] <= 60) {
    airH = d[0]; airT = d[2]; dhtFail = 0;
  } else if (++dhtFail >= 6) { airH = -1; airT = -128; dhtFail = 6; }   // ~30 с без ответа — датчика нет
}
uint16_t tcsChannel(bool s2, bool s3) {
  digitalWrite(PIN_TCS_S2, s2); digitalWrite(PIN_TCS_S3, s3);
  delay(5);
  uint32_t sum = 0; uint8_t n = 0;
  for (uint8_t i = 0; i < 4; i++) { unsigned long t = pulseIn(PIN_TCS_OUT, LOW, 60000UL); if (t) { sum += t; n++; } }
  if (!n) return 0;
  uint32_t v = 500000UL * n / sum;
  return v > 65000 ? 65000 : v;
}
bool tomatoPresent(uint16_t c) {
  if (!(cfg.colSet & 8)) return true;
  long minDiff = 0x7FFFFFFF;
  for (uint8_t k = 0; k < 3; k++) if ((cfg.colSet & (1 << k)) && k != K_ORANGE) minDiff = min(minDiff, labs((long)cfg.colC[k] - cfg.colEmptyC));
  if (minDiff == 0x7FFFFFFF || minDiff < 4) return true;
  return labs((long)c - cfg.colEmptyC) * 2 > minDiff;
}
// 0..2 класс, -1 нет помидора, -2 нет датчика
int8_t readColor() {
  if (!tcsOk) { lastCls = -2; return -2; }
  lastR = tcsChannel(LOW, LOW); lastG = tcsChannel(HIGH, HIGH); lastB = tcsChannel(LOW, HIGH); lastC = tcsChannel(HIGH, LOW);
  uint32_t sum = (uint32_t)lastR + lastG + lastB; if (!sum) sum = 1;
  lastRn = (uint32_t)lastR * 1000 / sum; lastGn = (uint32_t)lastG * 1000 / sum;
  int8_t best = -1; long bestD = 0x7FFFFFFF;
  for (uint8_t k = 0; k < 3; k++) {
    if (k == K_ORANGE) continue;
    long dr = lastRn - cfg.colRef[k][0], dg = lastGn - cfg.colRef[k][1], d = dr * dr + dg * dg;
    if (d < bestD) { bestD = d; best = k; }
  }
  lastCls = tomatoPresent(lastC) ? best : -1;
  Serial.print(F("{\"t\":\"color\",\"r\":")); Serial.print(lastR); Serial.print(F(",\"g\":")); Serial.print(lastG);
  Serial.print(F(",\"b\":")); Serial.print(lastB); Serial.print(F(",\"c\":")); Serial.print(lastC);
  Serial.print(F(",\"rn\":")); Serial.print(lastRn); Serial.print(F(",\"gn\":")); Serial.print(lastGn);
  Serial.print(F(",\"cls\":")); Serial.print(lastCls); Serial.println('}');
  return lastCls;
}

// ----------------------------- ФУНКЦИИ ---------------------------------------
// какие позы нужны для команды
// рука нужна только для сортировки; влажность и полив - без движения руки
uint16_t needMask(uint8_t n) {
  if (n != 4 && n != 5) return 0;
  return (1u << P_HOME) | (1u << P_FA) | (1u << P_FG) | (1u << P_SCAN) | (1u << P_B1) | (1u << P_B3);
}
int measure() {
  int raw = readMoistRaw();
  moistPct[0] = moistToPct(raw);
  lastMeasure = millis();
  if ((long)(millis() - ledManualUntil) >= 0) ledSummary();
  return raw;
}
bool cmdCheck() {
  setJob("check:1");
  int raw = measure();
  evMoist(0, raw, moistPct[0]);
  ledManualUntil = 0; ledSummary();
  return waitMs(800);
}
bool doWater() {
  setJob("water:1");
  pump(true); bool ok = waitMs(cfg.pumpMs); pump(false);
  lastWater = millis();
  return ok;
}
bool cmdWater() {
  if (!cmdCheck()) return false;
  if (moistPct[0] >= cfg.dryPct) { setJob("water:ok"); return waitMs(1000); }
  return doWater() && waitMs(500);
}
void showResults() {
  setJob("result:1");
  measure();
  bool dry = moistPct[0] < cfg.dryPct;
  for (uint8_t k = 0; k < 3; k++) {
    setLeds(dry, !dry); if (!waitMs(400)) return;
    setLeds(false, false); if (!waitMs(250)) return;
  }
  ledManualUntil = 0; ledSummary();
}
// калибровка: среднее из 10 замеров (~2 с), чтобы эталон не зависел от одного случайного
void avgColor() {
  long rn = 0, gn = 0, c = 0;
  for (uint8_t i = 0; i < 10; i++) { readColor(); rn += lastRn; gn += lastGn; c += lastC; waitMs(100); }
  lastRn = rn / 10; lastGn = gn / 10; lastC = c / 10;
}
// ~3,5 с считываем цвет много раз и выбираем то, что видели чаще всего
int8_t scanColor() {
  uint8_t vr = 0, vg = 0, vn = 0;
  uint32_t t0 = millis();
  while (millis() - t0 < 3500) {
    int8_t k = readColor();
    if (k == K_RED) vr++; else if (k == K_GREEN) vg++; else vn++;
    if (!waitMs(150)) return -3;
  }
  Serial.print(F("{\"t\":\"vote\",\"red\":")); Serial.print(vr); Serial.print(F(",\"green\":")); Serial.print(vg);
  Serial.print(F(",\"none\":")); Serial.print(vn); Serial.println('}');
  // помидор есть, если хотя бы 30% замеров увидели цвет (рука могла чуть качнуться)
  if ((uint16_t)(vr + vg) * 10 < (uint16_t)(vr + vg + vn) * 3) { lastCls = -1; return -1; }
  lastCls = (vr >= vg) ? K_RED : K_GREEN;
  return lastCls;
}
// взять помидор -> к датчику цвета -> красный в общий бак (b1), зелёный в мусорку (b3)
bool cmdSort() {
  if (!tcsOk) { evErr(F("tcs")); return false; }
  setJob("sort:pick");
  // не спеша: опуститься медленно -> подождать, пока рука встанет -> медленно сжать -> подождать -> медленно поднять
  if (!setGrip(cfg.gripOpen) || !travel(P_FA) || !waitMs(400)) return false;
  if (!moveTo(cfg.pose[P_FG], false, 20) || !waitMs(1000)) return false;
  { uint8_t t[NUM_SERVOS]; memcpy(t, cur, NUM_SERVOS); t[GRIP] = cfg.gripClose; if (!moveTo(t, true, 12)) return false; }
  if (!waitMs(800) || !moveTo(cfg.pose[P_FA], false, 22) || !waitMs(300)) return false;
  setJob("sort:scan");
  if (!travel(P_SCAN) || !waitMs(1500)) return false;     // дать руке успокоиться над датчиком
  int8_t k = scanColor();
  if (k == -1) { if (!waitMs(500)) return false; k = scanColor(); }   // не увидел — ещё раз
  if (k == -3) return false;
  if (k < 0) {
    // цвет так и не определён: НЕ бросаем помидор на датчик, а кладём обратно в лунку
    setJob("sort:none");
    if (!travel(P_FA) || !moveTo(cfg.pose[P_FG], false, 20) || !waitMs(600) || !setGrip(cfg.gripOpen) || !waitMs(500) || !moveTo(cfg.pose[P_FA], false, 22)) return false;
    return false;
  }
  uint8_t box = (k == K_RED) ? P_B1 : P_B3;
  setJobN("sort:put", box == P_B1 ? 1 : 3);
  if (!travel(box) || !waitMs(500) || !setGrip(cfg.gripOpen) || !waitMs(600)) return false;
  return true;
}
bool cmdAuto() {
  if (!cmdWater() || !waitMs(500)) return false;
  if (!cmdSort() && aborted) return false;
  return true;
}
void runCommand(uint8_t n) {
  uint16_t miss = needMask(n) & ~cfg.poseSet;
  bool gmiss = (n == 4 || n == 5) && (cfg.gripSet & 3) != 3;
  if (n != 3 && (miss || gmiss)) {
    Serial.print(F("{\"t\":\"err\",\"msg\":\"poses\",\"miss\":")); Serial.print(miss);
    Serial.print(F(",\"grip\":")); Serial.print(gmiss); Serial.println('}');
    return;
  }
  aborted = false; busy = true; curCmd = n;
  Serial.print(F("{\"t\":\"start\",\"cmd\":")); Serial.print(n); Serial.println('}');
  bool ok = true;
  switch (n) {
    case 1: ok = cmdCheck(); break;
    case 2: ok = cmdWater(); break;
    case 3: showResults(); break;
    case 4: ok = cmdSort(); break;
    case 5: ok = cmdAuto(); break;
  }
  if (!aborted && (n == 4 || n == 5)) { setJob("home"); travel(P_HOME); }
  pump(false);
  busy = false; curCmd = 0;
  setJob(aborted ? "stopped" : "idle");
  Serial.print(F("{\"t\":\"done\",\"cmd\":")); Serial.print(n);
  Serial.print(F(",\"ok\":")); Serial.print(ok && !aborted);
  Serial.print(F(",\"stop\":")); Serial.print(aborted); Serial.println('}');
  lastCmdEnd = millis();
  if (IrReceiver.decode()) IrReceiver.resume();
}

// ----------------------------- ИК ---------------------------------------------
// Пульт из комплекта работает всегда (коды зашиты в прошивку), даже если в памяти записан другой пульт.
const uint8_t KIT_IR[6]  = {0x0C, 0x18, 0x5E, 0x08, 0x1C, 0x16};   // 1 2 3 4 5 0(стоп)
const uint8_t KIT_IR2[6] = {0x45, 0x46, 0x47, 0x44, 0x40, 0x19};   // запасные: CH- CH CH+ PREV NEXT 100+
int8_t buttonOf(uint8_t c) {
  for (uint8_t i = 0; i < 6; i++) if (cfg.ir[i][0] == c || cfg.ir[i][1] == c) return i;   // выученный пульт
  for (uint8_t i = 0; i < 6; i++) if (KIT_IR[i] == c) return i;                           // пульт из комплекта
  for (uint8_t i = 0; i < 6; i++) if (KIT_IR2[i] == c) return i;
  return -1;
}
void handleIR() {
  if (!IrReceiver.decode()) return;
  uint8_t c = IrReceiver.decodedIRData.command;
  bool rep = IrReceiver.decodedIRData.flags & IRDATA_FLAGS_IS_REPEAT;
  bool known = IrReceiver.decodedIRData.protocol != UNKNOWN;
  IrReceiver.resume();
  if (rep) return;
  int8_t b = known ? buttonOf(c) : -1;
  Serial.print(F("{\"t\":\"ir\",\"code\":")); Serial.print(c); Serial.print(F(",\"btn\":")); Serial.print(b);
  Serial.print(F(",\"known\":")); Serial.print(known); Serial.println('}');
  if (!known) return;
  if (millis() - lastCmdEnd < 700) return;
  if (b >= 0 && b < 5) runCommand(b + 1);
}

// ----------------------------- SERIAL ----------------------------------------
void handleSerial() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\r') continue;
    if (c == '\n') { serialBuf[serialLen] = 0; if (serialLen) handleLine(serialBuf); serialLen = 0; }
    else if (serialLen < sizeof(serialBuf) - 1) serialBuf[serialLen++] = tolower(c);
  }
}
int8_t poseIndex(const char* n) { if (!n) return -1; for (uint8_t p = 0; p < NUM_POSES; p++) if (!strcmp(n, POSE_NAME[p])) return p; return -1; }
int argi(char* p, int def) { return p ? atoi(p) : def; }

void handleLine(char* s) {
  char* cmd = strtok(s, " ");
  if (!cmd) return;
  if (cmd[0] == '!') { memcpy(jt, cur, NUM_SERVOS); jogging = false; pump(false); setJob("idle"); return; }
  bool isJog = cmd[0] == 's' && cmd[1] >= '1' && cmd[1] <= '0' + NUM_SERVOS && cmd[2] == 0;
  if (!isJog && strcmp(cmd, "st?") && strcmp(cmd, "cfg?") && jogging) { memcpy(jt, cur, NUM_SERVOS); jogging = false; setJob("idle"); }
  char* a1 = strtok(NULL, " "); char* a2 = strtok(NULL, " "); char* a3 = strtok(NULL, " ");
  char* a4 = strtok(NULL, " "); char* a5 = strtok(NULL, " ");
  aborted = false;

  if (isJog && a1) {                                                          // s2 90 | s2 +5
    uint8_t i = cmd[1] - '1';
    int a = (a1[0] == '+' || a1[0] == '-') ? jt[i] + atoi(a1) : atoi(a1);
    jt[i] = clampA(i, constrain(a, 0, 180));
    jogStart();
  }
  else if (!strcmp(cmd, "center")) {                                         // s1-s3 в 90° для установки качалок
    for (uint8_t i = 0; i < 3 && i < GRIP; i++) { cfg.lo[i] = 0; cfg.hi[i] = 180; jt[i] = 90; }
    saveCfg(); printCfg(); jogStart();
  }
  else if (!strcmp(cmd, "cfg?")) printCfg();
  else if (!strcmp(cmd, "st?")) status(true);
  else if ((!strcmp(cmd, "lo") || !strcmp(cmd, "hi")) && a1) {                // lo 2: текущий угол = граница
    uint8_t i = atoi(a1) - 1; if (i >= NUM_SERVOS) return;
    if (cmd[0] == 'l') cfg.lo[i] = cur[i]; else cfg.hi[i] = cur[i];
    if (cfg.lo[i] > cfg.hi[i]) { uint8_t t = cfg.lo[i]; cfg.lo[i] = cfg.hi[i]; cfg.hi[i] = t; }
    saveCfg(); printCfg();
  }
  else if (!strcmp(cmd, "lim") && a1 && a2 && a3) {                          // lim 2 30 150
    uint8_t i = atoi(a1) - 1; if (i >= NUM_SERVOS) return;
    int lo = constrain(atoi(a2), 0, 180), hi = constrain(atoi(a3), 0, 180);
    if (lo > hi) { int t = lo; lo = hi; hi = t; }
    cfg.lo[i] = lo; cfg.hi[i] = hi; saveCfg(); printCfg();
  }
  else if (!strcmp(cmd, "unlim") && a1) { uint8_t i = atoi(a1) - 1; if (i < NUM_SERVOS) { cfg.lo[i] = 0; cfg.hi[i] = 180; saveCfg(); printCfg(); } }
  else if (!strcmp(cmd, "save")) {
    int8_t p = poseIndex(a1); if (p < 0) { evErr(F("pose")); return; }
    memcpy(cfg.pose[p], cur, NUM_SERVOS); cfg.poseSet |= (1u << p); saveCfg(); printCfg();
  }
  else if (!strcmp(cmd, "forget")) { int8_t p = poseIndex(a1); if (p >= 0) { cfg.poseSet &= ~(1u << p); saveCfg(); printCfg(); } }
  else if (!strcmp(cmd, "pset") && a5) {                                     // pset m1 90 80 70 60 (восстановление)
    int8_t p = poseIndex(a1); if (p < 0) return;
    cfg.pose[p][0] = atoi(a2); cfg.pose[p][1] = atoi(a3); cfg.pose[p][2] = atoi(a4); cfg.pose[p][3] = atoi(a5);
    cfg.poseSet |= (1u << p); cfgBad = false; saveCfg(); evOk(F("pset"));
  }
  else if (!strcmp(cmd, "go")) {
    int8_t p = poseIndex(a1); if (p < 0) { evErr(F("pose")); return; }
    busy = true; setJob("move"); goPose(p); busy = false; setJob("idle");
  }
  else if (!strcmp(cmd, "gopen"))  { cfg.gripOpen = cur[GRIP];  cfg.gripSet |= 1; saveCfg(); printCfg(); }
  else if (!strcmp(cmd, "gclose")) { cfg.gripClose = cur[GRIP]; cfg.gripSet |= 2; saveCfg(); printCfg(); }
  else if (!strcmp(cmd, "gset") && a2) { cfg.gripOpen = atoi(a1); cfg.gripClose = atoi(a2); cfg.gripSet = 3; saveCfg(); evOk(F("gset")); }
  else if (!strcmp(cmd, "open"))  { setJob("move"); setGrip(cfg.gripOpen);  setJob("idle"); }
  else if (!strcmp(cmd, "close")) { setJob("move"); setGrip(cfg.gripClose); setJob("idle"); }
  else if (!strcmp(cmd, "cal") && a1) {
    if (!strcmp(a1, "air") || !strcmp(a1, "water")) {
      setJob("measure"); int raw = readMoistRaw(); setJob("idle");
      if (a1[0] == 'a') { cfg.moistAir = raw; cfg.moistSet |= 1; } else { cfg.moistWater = raw; cfg.moistSet |= 2; }
      evMoist(-1, raw, moistToPct(raw));
    } else if (!strcmp(a1, "empty")) {
      setJob("color"); avgColor(); setJob("idle"); cfg.colEmptyC = lastC; cfg.colSet |= 8;
      Serial.print(F("{\"t\":\"calok\",\"k\":3,\"c\":")); Serial.print(lastC); Serial.println('}');
    } else {
      int8_t k = !strcmp(a1, "red") ? K_RED : !strcmp(a1, "orange") ? K_ORANGE : !strcmp(a1, "green") ? K_GREEN : -1;
      if (k < 0) return;
      setJob("color"); avgColor(); setJob("idle");
      cfg.colRef[k][0] = lastRn; cfg.colRef[k][1] = lastGn; cfg.colC[k] = lastC; cfg.colSet |= (1 << k);
      Serial.print(F("{\"t\":\"calok\",\"k\":")); Serial.print(k); Serial.print(F(",\"rn\":")); Serial.print(lastRn);
      Serial.print(F(",\"gn\":")); Serial.print(lastGn); Serial.print(F(",\"c\":")); Serial.print(lastC); Serial.println('}');
    }
    saveCfg(); printCfg();
  }
  else if (!strcmp(cmd, "lcal") && a1) {                                     // lcal dark | lcal bright
    readLightRaw();
    if (a1[0] == 'd') { cfg.lightDark = lightRaw; cfg.lightSet |= 1; } else { cfg.lightBright = lightRaw; cfg.lightSet |= 2; }
    saveCfg(); readLightRaw(); printCfg(); status(true);
  }
  else if (!strcmp(cmd, "lset") && a2) { cfg.lightDark = atoi(a1); cfg.lightBright = atoi(a2); cfg.lightSet = 3; saveCfg(); evOk(F("lset")); }
  else if (!strcmp(cmd, "night") && a1) {                                    // night 1 [25]
    cfg.nightNoWater = atoi(a1) ? 1 : 0;
    if (a2) cfg.nightPct = constrain(atoi(a2), 1, 90);
    saveCfg(); readLightRaw(); printCfg();
  }
  else if (!strcmp(cmd, "mset") && a2) { cfg.moistAir = atoi(a1); cfg.moistWater = atoi(a2); cfg.moistSet = 3; saveCfg(); evOk(F("mset")); }
  else if (!strcmp(cmd, "cset") && a4) {                                     // cset 0..2 rn gn c | cset 3 0 0 c
    uint8_t k = atoi(a1);
    if (k < 3) { cfg.colRef[k][0] = atoi(a2); cfg.colRef[k][1] = atoi(a3); cfg.colC[k] = atoi(a4); cfg.colSet |= (1 << k); }
    else { cfg.colEmptyC = atoi(a4); cfg.colSet |= 8; }
    saveCfg(); evOk(F("cset"));
  }
  else if (!strcmp(cmd, "dry") && a1)    { cfg.dryPct = constrain(atoi(a1), 1, 99); saveCfg(); printCfg(); }
  else if (!strcmp(cmd, "pots") && a1) {
    cfg.nPots = constrain(atoi(a1), 1, 3);
    for (uint8_t i = cfg.nPots; i < 3; i++) moistPct[i] = -1;
    saveCfg(); printCfg(); status(true);
  }
  else if (!strcmp(cmd, "orange") && a1) { cfg.useOrange = atoi(a1) ? 1 : 0; saveCfg(); printCfg(); }
  else if (!strcmp(cmd, "pumpms") && a1) { cfg.pumpMs = constrain(atoi(a1), 200, 10000); saveCfg(); printCfg(); }
  else if (!strcmp(cmd, "m?")) { setJob("measure"); int raw = readMoistRaw(); setJob("idle"); evMoist(-1, raw, moistToPct(raw)); }
  else if (!strcmp(cmd, "c?")) { setJob("color"); readColor(); setJob("idle"); }
  else if (!strcmp(cmd, "live") && a1) { liveMoist = atoi(a1); status(true); }
  else if (!strcmp(cmd, "pump")) {                                           // pump 2000 — ручной полив
    busy = true; setJob("pump"); pump(true); waitMs(constrain(argi(a1, cfg.pumpMs), 100, 10000)); pump(false); busy = false; setJob("idle");
  }
  else if (!strcmp(cmd, "led") && a1) { uint8_t v = atoi(a1); setLeds(v & 1, v & 2); ledManualUntil = millis() + 30000UL; status(true); }
  else if (!strcmp(cmd, "autow") && a1) { cfg.autoWater = atoi(a1) ? 1 : 0; lastWater = millis(); saveCfg(); printCfg(); }
  else if (!strcmp(cmd, "spin") && a1) {                                     // проверка 360°: +25° на 1,5 с
    uint8_t i = atoi(a1) - 1; if (i >= NUM_SERVOS) return;
    uint8_t base = cur[i], t = base <= 150 ? base + 25 : base - 25;
    if (i == GRIP) gripAttach(); else armAttach();
    busy = true; setJobN("spin", i + 1);
    servo[i].write(t); waitMs(1500); servo[i].write(base);
    busy = false; setJob("idle");
  }
  else if (!strcmp(cmd, "run") && a1) runCommand(constrain(atoi(a1), 1, 5));
  else if (!strcmp(cmd, "learn") && a1) {
    int8_t b = !strcmp(a1, "stop") ? BTN_STOP : atoi(a1) - 1;
    if (b < 0 || b > BTN_STOP) return;
    setJob("learn");
    if (IrReceiver.decode()) IrReceiver.resume();
    uint32_t t = millis();
    uint8_t unk = 0;
    while (millis() - t < 15000) {
      status(false);
      if (Serial.available() && Serial.peek() == '!') { Serial.read(); setJob("idle"); return; }
      if (IrReceiver.decode()) {
        bool known = IrReceiver.decodedIRData.protocol != UNKNOWN;
        bool rep = IrReceiver.decodedIRData.flags & IRDATA_FLAGS_IS_REPEAT;
        uint8_t c = IrReceiver.decodedIRData.command;
        IrReceiver.resume();
        if (!known) { unk++; continue; }
        if (rep) continue;
        cfg.ir[b][0] = cfg.ir[b][1] = c; saveCfg(); setJob("idle"); printCfg(); return;
      }
    }
    setJob("idle");
    if (unk) evErr(F("learn_unk")); else evErr(F("learn"));
  }
  else if (!strcmp(cmd, "irset") && a2) { uint8_t b = atoi(a1); if (b < 6) { cfg.ir[b][0] = cfg.ir[b][1] = atoi(a2); saveCfg(); evOk(F("irset")); } }
  else if (!strcmp(cmd, "reset") && a1 && !strcmp(a1, "yes")) { setDefaults(); saveCfg(); printCfg(); }
  else evErr(F("unknown"));
}

// =============================================================================
void setup() {
  Serial.begin(115200);
  pump(false); pinMode(PIN_PUMP, OUTPUT); pump(false);
  pinMode(PIN_RED, OUTPUT); pinMode(PIN_GREEN, OUTPUT); setLeds(false, false);
  pinMode(PIN_MOIST_PWR, OUTPUT); digitalWrite(PIN_MOIST_PWR, LOW);
  pinMode(PIN_LIGHT, INPUT_PULLUP);
  pinMode(PIN_DHT, INPUT_PULLUP);

  EEPROM.get(0, cfg);
  if (cfg.magic != CFG_MAGIC) { setDefaults(); saveCfg(); }
  sanitizeCfg();

  pinMode(PIN_TCS_S2, OUTPUT); pinMode(PIN_TCS_S3, OUTPUT); pinMode(PIN_TCS_OUT, INPUT);
  digitalWrite(PIN_TCS_S2, HIGH); digitalWrite(PIN_TCS_S3, LOW);
  tcsOk = pulseIn(PIN_TCS_OUT, LOW, 60000UL) > 0;
  IrReceiver.begin(PIN_IR, DISABLE_LED_FEEDBACK);

  for (uint8_t i = 0; i < NUM_SERVOS; i++) {
    cur[i] = clampA(i, (i == GRIP) ? cfg.gripOpen : cfg.pose[P_HOME][i]);
    servo[i].write(cur[i]);
    servo[i].attach(SERVO_PIN[i]);
    delay(250);
  }
  memcpy(jt, cur, NUM_SERVOS);
  gripT = armT = millis();
  Serial.print(F("{\"t\":\"hello\",\"fw\":")); Serial.print(FW_VER); Serial.println('}');
  printCfg();
  status(true);
}

void loop() {
  handleSerial();
  handleIR();
  jogTick();
  gripRelax();
  armRelax();
  // влажность меряется сама каждые 2 с; автополив - если включён, откалиброван и прошла минута
  // DHT11 раз в 5 с, свет — вместе с влажностью
  if (!busy && !jogging && millis() - lastDht > 5000) readDht();
  if (!busy && !jogging && millis() - lastMeasure > 2000) {
    readLightRaw();
    measure();
    bool nightSkip = night && cfg.nightNoWater;         // ночью растения не поливают
    if (cfg.autoWater && !nightSkip && (cfg.moistSet & 3) == 3 && moistPct[0] < cfg.dryPct && millis() - lastWater > 60000UL) {
      aborted = false; busy = true; curCmd = 2;
      Serial.println(F("{\"t\":\"auto\",\"what\":\"water\"}"));
      doWater();
      busy = false; curCmd = 0; setJob("idle");
    }
  }
  status(false);
}
