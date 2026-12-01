// =============================================================================
//  «Ақылды мини-ферма» — ПРОВЕРКА ВСЕЙ СИСТЕМЫ
//  Serial Monitor: 115200 бод, «Новая строка» (NL). Ответы: y = да, n = нет.
//
//  Пины (как в основном скетче):
//    D9 s1 основание · D10 s2 вперёд-назад · D11 s3 вверх-вниз · D12 s4 захват
//    D8 реле помпы · D6 ИК-приёмник · D4 зелёный LED · D3 красный LED
//    A3 TCS3200 OUT · A4 S2 · A5 S3   (S0→5V, S1→GND)
//    A1 датчик воды S · A0 его «+» · A2 фоторезистор (вторая нога на GND)
//
//  Библиотеки: Servo, IRremote 4.x
// =============================================================================
#include <Servo.h>
#define DECODE_NEC
#define NO_LED_FEEDBACK_CODE
#include <IRremote.hpp>

#define RELAY_ACTIVE_LOW 1          // как в основном скетче

const uint8_t SERVO_PIN[4] = {9, 10, 11, 12};
const char* const SERVO_NAME[4] = {"s1 основание", "s2 вперёд-назад", "s3 вверх-вниз", "s4 захват"};
#define PIN_PUMP   8
#define PIN_IR     6
#define PIN_GREEN  4
#define PIN_RED    3
#define PIN_TCS_OUT A3
#define PIN_TCS_S2  A4
#define PIN_TCS_S3  A5
#define PIN_MOIST   A1
#define PIN_MOIST_PWR A0
#define PIN_LDR     A2

enum { T_POWER, T_LED, T_TCS, T_IR, T_MOIST, T_LDR, T_PUMP, T_SERVO, T_COUNT };
const char* const TEST_NAME[T_COUNT] = {
  "Питание Uno", "Светодиоды", "Датчик цвета", "ИК-пульт",
  "Датчик воды", "Фоторезистор", "Реле + помпа", "Сервоприводы"
};
int8_t result[T_COUNT];             // -1 не проверено, 0 ошибка, 1 ок, 2 пропущено
Servo sv;

// ----------------------------- ввод -----------------------------------------
char buf[24];
uint8_t readLine(uint32_t timeoutMs) {
  uint8_t n = 0; uint32_t t = millis();
  while (millis() - t < timeoutMs) {
    if (!Serial.available()) continue;
    char c = Serial.read();
    if (c == '\r') continue;
    if (c == '\n') { if (n) break; else continue; }
    if (n < sizeof(buf) - 1) buf[n++] = tolower(c);
  }
  buf[n] = 0;
  return n;
}
// y / n / s(пропустить)
char ask(const __FlashStringHelper* q) {
  Serial.print(q); Serial.println(F("  [y/n, s = пропустить]"));
  while (true) {
    readLine(0xFFFFFFFF);
    if (buf[0] == 'y' || buf[0] == 'n' || buf[0] == 's') return buf[0];
    Serial.println(F("  Введите y, n или s"));
  }
}
void waitEnter(const __FlashStringHelper* q) {
  Serial.print(q); Serial.println(F("  [Enter]"));
  while (Serial.available()) Serial.read();
  while (!Serial.available()) {}
  delay(30); while (Serial.available()) Serial.read();
}
void ok(const __FlashStringHelper* s)   { Serial.print(F("  [OK]   ")); Serial.println(s); }
void bad(const __FlashStringHelper* s)  { Serial.print(F("  [ОШИБКА] ")); Serial.println(s); }
void hint(const __FlashStringHelper* s) { Serial.print(F("         → ")); Serial.println(s); }
void header(uint8_t t) {
  Serial.println(); Serial.print(F("==== ")); Serial.print(t + 1); Serial.print(F(". "));
  Serial.print(TEST_NAME[t]); Serial.println(F(" ===="));
}

// ----------------------------- 1. питание -----------------------------------
long readVcc() {                     // напряжение питания Uno по внутреннему 1.1 В
  ADMUX = _BV(REFS0) | _BV(MUX3) | _BV(MUX2) | _BV(MUX1);
  delay(3);
  ADCSRA |= _BV(ADSC); while (bit_is_set(ADCSRA, ADSC));
  uint16_t r = ADCL; r |= ADCH << 8;
  return 1125300L / r;               // мВ
}
void testPower() {
  header(T_POWER);
  long v = 0; for (uint8_t i = 0; i < 5; i++) v += readVcc(); v /= 5;
  analogRead(A0);                    // вернуть АЦП к обычному режиму
  Serial.print(F("  Напряжение 5V на Uno: ")); Serial.print(v); Serial.println(F(" мВ"));
  if (v < 4500) { bad(F("слишком низкое")); hint(F("другой USB-порт/кабель, на шине 5V Uno не должно быть серв и помпы")); result[T_POWER] = 0; }
  else if (v > 5400) { bad(F("слишком высокое")); hint(F("Uno должна питаться от USB, не от 6 В+ на пин 5V")); result[T_POWER] = 0; }
  else { ok(F("напряжение в норме")); result[T_POWER] = 1; }
}

// ----------------------------- 2. светодиоды --------------------------------
void testLed() {
  header(T_LED);
  pinMode(PIN_RED, OUTPUT); pinMode(PIN_GREEN, OUTPUT);
  digitalWrite(PIN_GREEN, LOW);
  for (uint8_t i = 0; i < 6; i++) { digitalWrite(PIN_RED, i % 2 == 0); delay(300); }
  digitalWrite(PIN_RED, HIGH);
  char a = ask(F("  Горит/мигал КРАСНЫЙ (D3)?"));
  digitalWrite(PIN_RED, LOW);
  for (uint8_t i = 0; i < 6; i++) { digitalWrite(PIN_GREEN, i % 2 == 0); delay(300); }
  digitalWrite(PIN_GREEN, HIGH);
  char b = ask(F("  Горит/мигал ЗЕЛЁНЫЙ (D4)?"));
  digitalWrite(PIN_GREEN, LOW);
  if (a == 's' || b == 's') { result[T_LED] = 2; return; }
  if (a == 'n') { bad(F("красный не горит")); hint(F("D3 → 330 Ом → длинная нога LED, короткая → GND. Перевернуть LED")); }
  if (b == 'n') { bad(F("зелёный не горит")); hint(F("D4 → 330 Ом → длинная нога LED, короткая → GND. Перевернуть LED")); }
  if (a == 'y' && b == 'y') ok(F("оба светодиода работают"));
  result[T_LED] = (a == 'y' && b == 'y');
}

// ----------------------------- 3. TCS3200 -----------------------------------
uint16_t tcsChannel(bool s2, bool s3) {
  digitalWrite(PIN_TCS_S2, s2); digitalWrite(PIN_TCS_S3, s3);
  delay(5);
  uint32_t sum = 0; uint8_t n = 0;
  for (uint8_t i = 0; i < 4; i++) {
    unsigned long t = pulseIn(PIN_TCS_OUT, LOW, 60000UL);
    if (t) { sum += t; n++; }
  }
  if (!n) return 0;
  uint32_t v = 500000UL * n / sum;
  return v > 65000 ? 65000 : v;
}
void readRGBC(uint16_t& r, uint16_t& g, uint16_t& b, uint16_t& c) {
  r = tcsChannel(LOW, LOW); g = tcsChannel(HIGH, HIGH); b = tcsChannel(LOW, HIGH); c = tcsChannel(HIGH, LOW);
}
// Баланс белого: белый лист = 100%, темнота = 0% по каждому каналу
uint16_t wR = 0, wG = 0, wB = 0, kR = 0, kG = 0, kB = 0;
bool balanced = false;
uint8_t norm(uint16_t v, uint16_t k, uint16_t w) {
  if (w <= k) return 0;
  long n = (long)(v - (long)k) * 100 / (w - k);
  return constrain(n, 0, 255);
}
// 0 красный, 1 оранжевый, 2 зелёный, 3 другое
int8_t guessColor(uint8_t r, uint8_t g, uint8_t b) {
  if (r > g + 15 && r > b + 15) return (g > r * 6 / 10) ? 1 : 0;
  if (g > r + 5 && g > b) return 2;
  return 3;
}
void printRGBC(uint16_t r, uint16_t g, uint16_t b, uint16_t c) {
  Serial.print(F("  сырые R=")); Serial.print(r); Serial.print(F(" G=")); Serial.print(g);
  Serial.print(F(" B=")); Serial.print(b); Serial.print(F(" C=")); Serial.print(c);
  if (balanced) {
    uint8_t nr = norm(r, kR, wR), ng = norm(g, kG, wG), nb = norm(b, kB, wB);
    Serial.print(F("   → R=")); Serial.print(nr); Serial.print(F("% G=")); Serial.print(ng);
    Serial.print(F("% B=")); Serial.print(nb); Serial.print(F("%   похоже: "));
    const char* const NM[4] = {"КРАСНЫЙ", "ОРАНЖЕВЫЙ", "ЗЕЛЁНЫЙ", "?"};
    Serial.println(NM[guessColor(nr, ng, nb)]);
  } else Serial.println(F("   (баланс белого не сделан)"));
}
// Калибровка баланса: белый лист и темнота, на том же расстоянии, что будет помидор
void calibrateWhite() {
  uint16_t c;
  waitEnter(F("  Положите БЕЛЫЙ лист бумаги на 1-2 см от датчика (так же, как будет помидор)."));
  readRGBC(wR, wG, wB, c);
  waitEnter(F("  Уберите всё и закройте датчик сверху чёрным/тёмным (или ладонью на 1-2 см)."));
  readRGBC(kR, kG, kB, c);
  balanced = wR > kR && wG > kG && wB > kB;
  Serial.print(F("  белый R,G,B = ")); Serial.print(wR); Serial.print(','); Serial.print(wG); Serial.print(','); Serial.println(wB);
  Serial.print(F("  тёмный R,G,B = ")); Serial.print(kR); Serial.print(','); Serial.print(kG); Serial.print(','); Serial.println(kB);
  if (balanced) ok(F("баланс белого сделан"));
  else { bad(F("белый не ярче тёмного")); hint(F("белый лист ближе (1-2 см), тёмное — плотнее закрыть")); }
}
void testTcs() {
  header(T_TCS);
  pinMode(PIN_TCS_S2, OUTPUT); pinMode(PIN_TCS_S3, OUTPUT); pinMode(PIN_TCS_OUT, INPUT);
  uint16_t r, g, b, c; readRGBC(r, g, b, c);
  printRGBC(r, g, b, c);
  if (!r && !g && !b && !c) {
    bad(F("нет импульсов с OUT"));
    hint(F("OUT → A3, VCC → 5V, GND → GND, S0 → 5V (если S0 и S1 оба на GND, датчик выключен)"));
    result[T_TCS] = 0; return;
  }
  if (r == g && g == b && b == c) {
    bad(F("все фильтры дают одно и то же"));
    hint(F("не переключаются фильтры: S2 → A4, S3 → A5"));
    result[T_TCS] = 0; return;
  }
  ok(F("датчик отвечает, фильтры переключаются"));
  Serial.println(F("  Предметы держите на 1-2 см от датчика, не вплотную. Лампу/окно лучше закрыть."));
  calibrateWhite();
  if (!balanced) { result[T_TCS] = 0; return; }
  char a = ask(F("  Поднесите КРАСНЫЙ предмет на 1-2 см и нажмите y"));
  if (a == 'y') {
    readRGBC(r, g, b, c); printRGBC(r, g, b, c);
    uint8_t nr = norm(r, kR, wR), ng = norm(g, kG, wG), nb = norm(b, kB, wB);
    if (nr > ng && nr > nb) ok(F("красный определяется"));
    else { bad(F("красный не выше остальных")); hint(F("S2 и S3 перепутаны местами? проверьте расстояние 1-2 см")); result[T_TCS] = 0; return; }
  }
  a = ask(F("  Поднесите ЗЕЛЁНЫЙ предмет и нажмите y"));
  if (a == 'y') {
    readRGBC(r, g, b, c); printRGBC(r, g, b, c);
    uint8_t nr = norm(r, kR, wR), ng = norm(g, kG, wG);
    if (ng > nr) ok(F("зелёный определяется"));
    else { bad(F("зелёный не отличается от красного")); hint(F("S2 и S3 перепутаны местами?")); result[T_TCS] = 0; return; }
  }
  result[T_TCS] = 1;
}

// ----------------------------- 4. ИК -----------------------------------------
void testIr() {
  header(T_IR);
  Serial.println(F("  Нажимайте на пульте по очереди: 1, 2, 3, 4, 5 и кнопку СТОП (0 или *)."));
  Serial.println(F("  Коды запишутся сюда. 15 с тишины или Enter — конец."));
  uint8_t got = 0; uint32_t last = millis();
  while (millis() - last < 15000) {
    if (Serial.available()) { readLine(50); break; }
    if (IrReceiver.decode()) {
      bool rep = IrReceiver.decodedIRData.flags & IRDATA_FLAGS_IS_REPEAT;
      if (!rep) {
        Serial.print(F("  Принято: протокол "));
        Serial.print(getProtocolString(IrReceiver.decodedIRData.protocol));
        Serial.print(F("  код 0x")); Serial.println(IrReceiver.decodedIRData.command, HEX);
        if (IrReceiver.decodedIRData.protocol != UNKNOWN) got++;
        last = millis();
      }
      IrReceiver.resume();
    }
  }
  if (!got) {
    bad(F("ни одного сигнала"));
    hint(F("приёмник S → D6, + → 5V, − → GND; батарейка в пульте; навести пульт ближе"));
    result[T_IR] = 0;
  } else {
    ok(F("ИК работает. Если коды не 0x45/0x46/0x47/0x44/0x40 — в основном скетче сделать learn 1..5"));
    result[T_IR] = 1;
  }
}

// ----------------------------- 5. датчик воды --------------------------------
int moistRead(bool powered) {
  digitalWrite(PIN_MOIST_PWR, powered); delay(30);
  long s = 0; for (uint8_t i = 0; i < 10; i++) { s += analogRead(PIN_MOIST); delay(5); }
  digitalWrite(PIN_MOIST_PWR, LOW);
  return s / 10;
}
void testMoist() {
  header(T_MOIST);
  pinMode(PIN_MOIST_PWR, OUTPUT);
  waitEnter(F("  Датчик воды сухой, в воздухе."));
  int off = moistRead(false), dry = moistRead(true);
  Serial.print(F("  питание выкл: ")); Serial.print(off); Serial.print(F("   питание вкл (сухой): ")); Serial.println(dry);
  if (off > 300) {
    bad(F("сигнал есть при выключенном питании"));
    hint(F("«+» датчика должен быть на A0, а не на 5V; S → A1"));
    result[T_MOIST] = 0; return;
  }
  waitEnter(F("  Опустите дорожки в стакан воды (до линии) или во влажную почву."));
  int wet = moistRead(true);
  Serial.print(F("  мокрый: ")); Serial.println(wet);
  if (wet - dry < 150) {
    bad(F("показания почти не меняются"));
    hint(F("S → A1, + → A0, − → GND; проверить, что дорожки в воде"));
    result[T_MOIST] = 0; return;
  }
  ok(F("датчик реагирует на воду"));
  Serial.print(F("  Для калибровки в основном скетче: сухо ≈ ")); Serial.print(dry);
  Serial.print(F(", мокро ≈ ")); Serial.println(wet);
  result[T_MOIST] = 1;
}

// ----------------------------- 6. фоторезистор -------------------------------
int ldrRead() { long s = 0; for (uint8_t i = 0; i < 8; i++) { s += analogRead(PIN_LDR); delay(3); } return s / 8; }
void testLdr() {
  header(T_LDR);
  pinMode(PIN_LDR, INPUT_PULLUP);
  char h = ask(F("  Фоторезистор подключён (A2 и GND)?"));
  if (h != 'y') { Serial.println(F("  пропущено")); result[T_LDR] = 2; return; }
  waitEnter(F("  Обычный свет, ничего не закрываем."));
  int light = ldrRead();
  waitEnter(F("  Плотно закройте фоторезистор пальцем."));
  int dark = ldrRead();
  Serial.print(F("  свет: ")); Serial.print(light); Serial.print(F("   темно: ")); Serial.println(dark);
  if (light > 1000 && dark > 1000) { bad(F("всегда 1023 — нет контакта")); hint(F("одна нога на A2, вторая на GND")); result[T_LDR] = 0; }
  else if (light < 20 && dark < 20) { bad(F("всегда около 0 — замыкание на GND")); hint(F("A2 не должен идти прямо на GND")); result[T_LDR] = 0; }
  else if (dark - light < 80) { bad(F("слабая разница свет/темно")); hint(F("закрыть плотнее или проверить контакт")); result[T_LDR] = 0; }
  else { ok(F("фоторезистор реагирует")); result[T_LDR] = 1; }
}

// ----------------------------- 7. реле + помпа -------------------------------
void relay(bool on) { digitalWrite(PIN_PUMP, (on ^ RELAY_ACTIVE_LOW) ? HIGH : LOW); }
void testPump() {
  header(T_PUMP);
  relay(false); pinMode(PIN_PUMP, OUTPUT); relay(false);
  char r = ask(F("  Помпа в воде, трубка в стакане?"));
  if (r != 'y') { Serial.println(F("  пропущено (без воды помпу не включаем)")); result[T_PUMP] = 2; return; }
  Serial.println(F("  Реле: 3 щелчка, потом помпа 2 с"));
  for (uint8_t i = 0; i < 3; i++) { relay(true); delay(250); relay(false); delay(400); }
  char c = ask(F("  Было 3 щелчка, на реле мигал светодиод?"));
  if (c == 'n') {
    bad(F("реле не щёлкает"));
    hint(F("IN → D8, VCC → 5V Uno, GND → GND. Если щёлкает наоборот — RELAY_ACTIVE_LOW 0"));
    result[T_PUMP] = 0; return;
  }
  relay(true); delay(2000); relay(false);
  char p = ask(F("  Помпа качала воду?"));
  if (p == 'n') {
    bad(F("реле щёлкает, помпа не качает"));
    hint(F("COM ← +5V USB №1, NO → «+» помпы, «−» помпы → GND; GND двух USB соединены"));
    result[T_PUMP] = 0; return;
  }
  char w = ask(F("  Во время работы помпы Uno НЕ перезагрузилась и сервы не дёрнулись?"));
  if (w == 'n') { bad(F("просадка питания")); hint(F("конденсатор 1000 мкФ на шину серв, помпу — от USB №1, не от Uno")); result[T_PUMP] = 0; return; }
  ok(F("реле и помпа работают")); result[T_PUMP] = 1;
}

// ----------------------------- 8. сервы --------------------------------------
// Сигнальные пины серв держим LOW, пока серво не тестируется:
// «висящий» в воздухе провод ловит помехи (реле, помпа), и серво дёргается.
void servoPinsQuiet() {
  for (uint8_t i = 0; i < 4; i++) { pinMode(SERVO_PIN[i], OUTPUT); digitalWrite(SERVO_PIN[i], LOW); }
}

void sweep(uint8_t from, uint8_t to) {
  int8_t d = to > from ? 1 : -1;
  for (int a = from; a != to; a += d) { sv.write(a); delay(15); }
  sv.write(to);
}
void testServos() {
  header(T_SERVO);
  Serial.println(F("  Перед тестом выставите руку руками в среднее положение."));
  Serial.println(F("  Каждый серво встанет в 90° и качнётся ±10° (захват: открыть-закрыть)."));
  bool all = true;
  for (uint8_t i = 0; i < 4; i++) {
    Serial.print(F("  --- ")); Serial.print(SERVO_NAME[i]); Serial.print(F(" (D")); Serial.print(SERVO_PIN[i]); Serial.println(F(") ---"));
    char g = ask(F("  Двигать?"));
    if (g != 'y') { all = false; continue; }
    sv.write(90); sv.attach(SERVO_PIN[i]); delay(600);
    if (i < 3) { sweep(90, 100); sweep(100, 80); sweep(80, 90); }
    else       { sweep(90, 60); delay(300); sweep(60, 120); delay(300); sweep(120, 90); }
    delay(300); sv.detach(); servoPinsQuiet();
    char m = ask(F("  Двигался плавно, без рывков и гудения?"));
    if (m == 'n') {
      all = false;
      Serial.print(F("  [ОШИБКА] ")); Serial.println(SERVO_NAME[i]);
      hint(F("не двигается: оранжевый → нужный пин, красный → +USB №1, коричневый → GND, GND соединены"));
      hint(F("дёргается/гудит: слабое питание USB или упор в механику"));
    }
  }
  result[T_SERVO] = all ? 1 : 0;
  if (all) ok(F("все 4 серво работают"));
}

// ----------------------------- итог ------------------------------------------
void summary() {
  Serial.println(F("\n================ ИТОГ ================"));
  uint8_t okN = 0, badN = 0;
  for (uint8_t t = 0; t < T_COUNT; t++) {
    Serial.print(result[t] == 1 ? F("  [OK]     ") : result[t] == 0 ? F("  [ОШИБКА] ") :
                 result[t] == 2 ? F("  [пропуск] ") : F("  [ — ]    "));
    Serial.println(TEST_NAME[t]);
    if (result[t] == 1) okN++;
    if (result[t] == 0) badN++;
  }
  Serial.print(F("  Исправно: ")); Serial.print(okN); Serial.print(F(" из ")); Serial.println(T_COUNT);
  bool good = badN == 0 && okN > 0;
  digitalWrite(good ? PIN_GREEN : PIN_RED, HIGH);
  digitalWrite(good ? PIN_RED : PIN_GREEN, LOW);
  Serial.println(good ? F("  Всё подключено правильно (горит зелёный).")
                      : F("  Есть ошибки — смотрите подсказки выше (горит красный)."));
}

// ----------------------------- мониторы --------------------------------------
void monitorColor() {
  pinMode(PIN_TCS_S2, OUTPUT); pinMode(PIN_TCS_S3, OUTPUT); pinMode(PIN_TCS_OUT, INPUT);
  if (!balanced || ask(F("Сделать баланс белого заново?")) == 'y') calibrateWhite();
  Serial.println(F("Монитор цвета, Enter — выход"));
  while (!Serial.available()) { uint16_t r, g, b, c; readRGBC(r, g, b, c); printRGBC(r, g, b, c); delay(300); }
  readLine(50);
}
void monitorSensors() {
  Serial.println(F("Монитор: датчик воды / фоторезистор, Enter — выход"));
  pinMode(PIN_MOIST_PWR, OUTPUT); pinMode(PIN_LDR, INPUT_PULLUP);
  while (!Serial.available()) {
    Serial.print(F("  вода=")); Serial.print(moistRead(true));
    Serial.print(F("   свет(A2)=")); Serial.println(ldrRead());
    delay(400);
  }
  readLine(50);
}


// ============================ ДИАГНОСТИКА ====================================
// p — реле: переключает D8 каждые 2 с и пишет уровень. Смотрим на светодиод реле.
void diagRelay() {
  Serial.println(F("\n--- Диагностика реле (D8). Enter — выход ---"));
  Serial.println(F("D8 будет 2 с LOW, 2 с HIGH по кругу. На одном из уровней реле должно щёлкнуть и загореться его светодиод."));
  pinMode(PIN_PUMP, OUTPUT);
  bool lvl = LOW;
  while (!Serial.available()) {
    digitalWrite(PIN_PUMP, lvl);
    Serial.print(F("  D8 = ")); Serial.println(lvl ? F("HIGH (5V)") : F("LOW (0V)"));
    uint32_t t = millis();
    while (millis() - t < 2000 && !Serial.available()) {}
    lvl = !lvl;
  }
  readLine(50);
  relay(false);
  Serial.println(F("Итог по реле:"));
  Serial.println(F(" - щёлкало на LOW  → всё верно, RELAY_ACTIVE_LOW 1"));
  Serial.println(F(" - щёлкало на HIGH → в обоих скетчах поставить RELAY_ACTIVE_LOW 0"));
  Serial.println(F(" - не щёлкало, светодиод реле не горит вообще → нет питания модуля: VCC→5V, GND→GND"));
  Serial.println(F(" - светодиод питания горит, но не щёлкает → IN не на D8, или перемычка JD-VCC/уровня H-L не на месте"));
  Serial.println(F(" - ручная проверка: отсоедините IN от D8 и коснитесь им GND, потом 5V — щелчок должен быть на одном из них"));
}

// t — датчик цвета: сырые импульсы по каждому фильтру
void diagTcs() {
  Serial.println(F("\n--- Диагностика TCS3200. Enter — выход ---"));
  pinMode(PIN_TCS_S2, OUTPUT); pinMode(PIN_TCS_S3, OUTPUT); pinMode(PIN_TCS_OUT, INPUT);
  const char* const NM[4] = {"красный", "зелёный", "синий  ", "без фил"};
  const bool S2V[4] = {LOW, HIGH, LOW, HIGH}, S3V[4] = {LOW, HIGH, HIGH, LOW};
  Serial.println(F("Белые светодиоды на датчике горят? Если нет — у датчика нет питания (VCC→5V, GND→GND)."));
  while (!Serial.available()) {
    for (uint8_t f = 0; f < 4; f++) {
      digitalWrite(PIN_TCS_S2, S2V[f]); digitalWrite(PIN_TCS_S3, S3V[f]);
      delay(10);
      // считаем перепады OUT за 50 мс
      uint16_t edges = 0; bool prev = digitalRead(PIN_TCS_OUT);
      uint32_t t = micros();
      while (micros() - t < 50000UL) { bool v = digitalRead(PIN_TCS_OUT); if (v != prev) { edges++; prev = v; } }
      unsigned long lo = pulseIn(PIN_TCS_OUT, LOW, 30000UL);
      Serial.print(F("  ")); Serial.print(NM[f]);
      Serial.print(F(": частота ≈ ")); Serial.print(edges * 10UL); Serial.print(F(" Гц"));
      Serial.print(F("   LOW-импульс ")); Serial.print(lo); Serial.println(F(" мкс"));
    }
    Serial.print(F("  OUT сейчас = ")); Serial.println(digitalRead(PIN_TCS_OUT) ? F("HIGH") : F("LOW"));
    Serial.println();
    uint32_t t = millis(); while (millis() - t < 1200 && !Serial.available()) {}
  }
  readLine(50);
  Serial.println(F("Как читать:"));
  Serial.println(F(" - везде 0 Гц, OUT всегда HIGH или LOW → OUT не на A3, или S0 и S1 оба на GND (датчик спит): S0 → 5V"));
  Serial.println(F(" - частоты есть, но одинаковые на всех фильтрах → S2 не на A4 или S3 не на A5"));
  Serial.println(F(" - частоты есть и меняются, если поднести красное/зелёное → датчик исправен"));
  Serial.println(F(" - частота > 20000 Гц → S1 тоже на 5V (масштаб 100%), лучше S1 на GND"));
}

// g — захват: медленный полный ход + проверка «сервопривод или провод»
void diagGrip() {
  Serial.println(F("\n--- Диагностика захвата (D12) ---"));
  Serial.println(F("Шаг 1. Снимите качалку/рычаг с вала MG90S, чтобы механика не мешала."));
  waitEnter(F("Готово?"));
  sv.write(90); sv.attach(SERVO_PIN[3]); delay(500);
  for (uint8_t a = 90; a >= 30; a -= 10) { sv.write(a); Serial.print(F("  угол ")); Serial.println(a); delay(500); }
  for (uint8_t a = 30; a <= 150; a += 10) { sv.write(a); Serial.print(F("  угол ")); Serial.println(a); delay(500); }
  sv.write(90); delay(500); sv.detach(); servoPinsQuiet();
  char m = ask(F("Вал MG90S вращался?"));
  if (m == 'y') {
    Serial.println(F("Сервопривод исправен — мешала механика захвата. Поставьте качалку так, чтобы при 90° захват был полуоткрыт,"));
    Serial.println(F("и найдите углы открыт/закрыт командами s4 в основном скетче (gopen / gclose)."));
    return;
  }
  Serial.println(F("Шаг 2. Подключите MG90S вместо s1 (на провод D9) и проверим."));
  waitEnter(F("Переключили?"));
  sv.write(90); sv.attach(SERVO_PIN[0]); delay(500);
  for (uint8_t a = 90; a >= 50; a -= 10) { sv.write(a); delay(400); }
  for (uint8_t a = 50; a <= 130; a += 10) { sv.write(a); delay(400); }
  sv.write(90); delay(400); sv.detach(); servoPinsQuiet();
  char d9 = ask(F("На D9 MG90S вращался?"));
  if (d9 == 'y') {
    Serial.println(F("Сервопривод исправен, проблема в проводе D12: оранжевый провод не доходит до D12 или плохой контакт."));
  } else {
    Serial.println(F("MG90S не работает и на D9 → сервопривод неисправен (или нет +5V на его красном проводе). Замените MG90S."));
  }
  Serial.println(F("Не забудьте вернуть провода на место: s1 → D9, захват → D12."));
}

void menu() {
  Serial.println(F("\n---------- Меню ----------"));
  Serial.println(F("a — проверить всё по порядку"));
  for (uint8_t t = 0; t < T_COUNT; t++) { Serial.print(t + 1); Serial.print(F(" — ")); Serial.println(TEST_NAME[t]); }
  Serial.println(F("c — монитор цвета   m — монитор датчиков   r — итог"));
  Serial.println(F("p — диагностика реле   t — диагностика датчика цвета   g — диагностика захвата"));
}

void runTest(uint8_t t) {
  switch (t) {
    case T_POWER: testPower(); break;   case T_LED: testLed(); break;
    case T_TCS: testTcs(); break;       case T_IR: testIr(); break;
    case T_MOIST: testMoist(); break;   case T_LDR: testLdr(); break;
    case T_PUMP: testPump(); break;     case T_SERVO: testServos(); break;
  }
}

void setup() {
  // сначала безопасные состояния выходов
  digitalWrite(PIN_PUMP, RELAY_ACTIVE_LOW ? HIGH : LOW); pinMode(PIN_PUMP, OUTPUT);
  pinMode(PIN_RED, OUTPUT); pinMode(PIN_GREEN, OUTPUT);
  pinMode(PIN_MOIST_PWR, OUTPUT); digitalWrite(PIN_MOIST_PWR, LOW);
  servoPinsQuiet();                    // сигналы серв не «висят» в воздухе — нет дёрганий
  Serial.begin(115200);
  IrReceiver.begin(PIN_IR, DISABLE_LED_FEEDBACK);
  for (uint8_t t = 0; t < T_COUNT; t++) result[t] = -1;
  Serial.println(F("\n=== Ақылды мини-ферма: проверка системы ==="));
  Serial.println(F("Serial Monitor: 115200, «Новая строка». Ответы y / n / s."));
  menu();
}

void loop() {
  if (!readLine(0xFFFFFFFF)) return;
  char c = buf[0];
  if (c == 'a') { for (uint8_t t = 0; t < T_COUNT; t++) runTest(t); summary(); }
  else if (c >= '1' && c < '1' + T_COUNT) runTest(c - '1');
  else if (c == 'c') monitorColor();
  else if (c == 'm') monitorSensors();
  else if (c == 'r') summary();
  else if (c == 'p') diagRelay();
  else if (c == 't') diagTcs();
  else if (c == 'g') diagGrip();
  menu();
}
