/* ============================================================
   DRAGON BOX  -  firmware for the ESP32-C3 SuperMini sound box
   Part of Jackrabbit (Dragons, Dragons, Dragons).

   Easiest: install it from the web page box/index.html (no Arduino needed).
   To build it yourself: Arduino IDE, esp32 boards 3.3.x, library NimBLE-Arduino 2.x,
   board "Nologo ESP32C3 Super Mini", Partition Scheme "Huge APP (3MB No OTA/1MB SPIFFS)".

   !! Switch the box OFF before plugging in the ESP32's own USB port. The 5V pin is tied to
      the battery, and USB could push 5 V straight into it. Charge through the TP4056 only.

   Hold the BOOT button for 5 seconds to make the box forget its owner.
   ============================================================ */
#include <Preferences.h>
#include <NimBLEDevice.h>
#include <sys/time.h>
#include <esp_sleep.h>
#include <esp_mac.h>
#include <esp_random.h>
#include <driver/gpio.h>
#include <driver/ledc.h>
#include <hal/ledc_ll.h>
#include "box_core.h"
#include "sounds.h"

#define BOX_VERSION "1.1"
const int PIN_BATT = 0, PIN_SENSOR = 1, PIN_AUDIO = 3, PIN_AMP = 4, PIN_IRLED = 5, PIN_BOOT = 9;
const uint16_t MV_OFF = 3400;                     // shut down below this
#define SVC_UUID "d7a60001-6f1e-4b0a-9c55-0d1a6b0c5e01"
#define STA_UUID "d7a60002-6f1e-4b0a-9c55-0d1a6b0c5e01"
#define CMD_UUID "d7a60003-6f1e-4b0a-9c55-0d1a6b0c5e01"

/* kept while asleep */
RTC_DATA_ATTR uint32_t rtcSynced = 0;
RTC_DATA_ATTR uint8_t lowCount = 0;

/* ---------------- audio: 4-bit ADPCM from flash -> 78 kHz PWM on GPIO 3 ---------------- */
hw_timer_t *atimer = nullptr;
volatile bool aOn = false;
const uint8_t *aData; uint32_t aLen, aPos, aFrac, aStep; int32_t aPred, aPrev; int aIdx, aVol;
static const int16_t STEPS[89] = {7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,107,118,130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,544,598,658,724,796,876,963,1060,1166,1282,1411,1552,1707,1878,2066,2272,2499,2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,15289,16818,18500,20350,22385,24623,27086,29794,32767};
static const int8_t ISTEP[8] = {-1,-1,-1,-1,2,4,6,8};
static inline void setDuty(uint32_t d) {
  ledc_ll_set_duty_int_part(LEDC_LL_GET_HW(), LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, d);
  ledc_ll_set_duty_start(LEDC_LL_GET_HW(), LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
  ledc_ll_ls_channel_update(LEDC_LL_GET_HW(), LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}
void ARDUINO_ISR_ATTR audioTick() {   // 32,000 times a second
  if (!aOn) return;
  aFrac += aStep;
  while (aFrac >= 65536) {
    aFrac -= 65536;
    if (aPos >= aLen) { aOn = false; setDuty(512); return; }
    uint8_t n = (aPos & 1) ? aData[aPos >> 1] >> 4 : aData[aPos >> 1] & 15; aPos++;
    int s = STEPS[aIdx], diff = s >> 3; if (n & 4) diff += s; if (n & 2) diff += s >> 1; if (n & 1) diff += s >> 2;
    aPrev = aPred; aPred += (n & 8) ? -diff : diff; if (aPred > 32767) aPred = 32767; if (aPred < -32768) aPred = -32768;
    aIdx += ISTEP[n & 7]; if (aIdx < 0) aIdx = 0; if (aIdx > 88) aIdx = 88;
  }
  int32_t v = aPrev + (((aPred - aPrev) * (int32_t)(aFrac >> 4)) >> 12);
  setDuty(512 + ((v * aVol) >> 14));           // aVol 0..255, so the swing is at most +-510
}
void pwm(ledc_timer_t t, ledc_channel_t ch, int pin, uint32_t hz, ledc_timer_bit_t bits, uint32_t duty) {
  ledc_timer_config_t tc = {}; tc.speed_mode = LEDC_LOW_SPEED_MODE; tc.duty_resolution = bits; tc.timer_num = t; tc.freq_hz = hz; tc.clk_cfg = LEDC_USE_APB_CLK; ledc_timer_config(&tc);
  ledc_channel_config_t cc = {}; cc.gpio_num = pin; cc.speed_mode = LEDC_LOW_SPEED_MODE; cc.channel = ch; cc.timer_sel = t; cc.duty = duty; ledc_channel_config(&cc);
}
void audioInit() {
  pwm(LEDC_TIMER_0, LEDC_CHANNEL_0, PIN_AUDIO, 78125, LEDC_TIMER_10_BIT, 512);
  atimer = timerBegin(16000000); timerAttachInterrupt(atimer, &audioTick); timerAlarm(atimer, 500, true, 0);
}
bool ampOn = false; uint32_t ampOffAt = 0;
void amp(bool on) { digitalWrite(PIN_AMP, on ? HIGH : LOW); ampOn = on; }

/* ---------------- the hardware, as box_core.h sees it ---------------- */
Preferences prefs;
struct Hal : BoxHal {
  volatile bool wantSave = false; volatile int wantSound = -1; uint16_t wantPct = 100; uint8_t wantVol = 70; uint16_t mv = 0;
  void random(uint8_t *p, size_t n) override { esp_fill_random(p, n); }
  uint32_t ms() override { return millis(); }
  uint32_t epoch() override { time_t t = time(nullptr); return t > 1700000000 ? (uint32_t)t : 0; }
  void setEpoch(uint32_t t) override { struct timeval tv = {(time_t)t, 0}; settimeofday(&tv, nullptr); }
  void saveConfig() override { wantSave = true; }                                      // done in loop(), not inside Bluetooth
  void play(uint8_t s, uint16_t pct, uint8_t vol) override { wantPct = pct; wantVol = vol; wantSound = s; }
  bool playing() override { return aOn || wantSound >= 0; }
  uint16_t batteryMv() override { return mv; }
} hal;
BoxCore core(hal);
SemaphoreHandle_t mtx;
struct Lock { Lock() { xSemaphoreTake(mtx, portMAX_DELAY); } ~Lock() { xSemaphoreGive(mtx); } };

void startSound() {
  int s = hal.wantSound; if (s < 0 || s >= DB_NSOUND) { hal.wantSound = -1; return; }
  aOn = false; if (!ampOn) { setDuty(512); amp(true); delay(30); }   // the amp needs a moment to wake without a pop
  aData = SOUND[s].data; aLen = SOUND[s].samples; aPos = 0; aFrac = 0; aPred = aPrev = 0; aIdx = 0;
  aStep = (uint32_t)hal.wantPct * 65536 / 200;                        // 16 kHz sound, 32 kHz clock
  aVol = (int)hal.wantVol * hal.wantVol * 255 / 10000;                // the ear hears loudness this way
  hal.wantSound = -1; aOn = true; ampOffAt = 0;
}

/* ---------------- battery ---------------- */
void readBattery() {
  uint32_t sum = 0; for (int i = 0; i < 16; i++) { sum += analogReadMilliVolts(PIN_BATT); delayMicroseconds(200); }
  uint32_t v = sum / 16 * 2; if (v < 2500) v = 0;                      // nothing wired to GPIO 0
  hal.mv = hal.mv && v ? (hal.mv * 3 + v) / 4 : v;
}

/* ---------------- Bluetooth ---------------- */
NimBLEServer *srv = nullptr; NimBLECharacteristic *chS, *chC; uint8_t advNow[8]; volatile bool advAgain = false; uint32_t connAt = 0;
struct SrvCb : NimBLEServerCallbacks {
  void onConnect(NimBLEServer *s, NimBLEConnInfo &i) override { { Lock l; core.closed(i.getConnHandle()); core.conn(i.getConnHandle()); } connAt = millis(); advAgain = true; }
  void onDisconnect(NimBLEServer *s, NimBLEConnInfo &i, int why) override { { Lock l; core.closed(i.getConnHandle()); } advAgain = true; }
} srvCb;
struct ChCb : NimBLECharacteristicCallbacks {
  void onRead(NimBLECharacteristic *c, NimBLEConnInfo &i) override { uint8_t b[80]; size_t n; { Lock l; n = core.status(i.getConnHandle(), b); } c->setValue(b, n); }
  void onWrite(NimBLECharacteristic *c, NimBLEConnInfo &i) override { NimBLEAttValue v = c->getValue(); Lock l; if (core.command(i.getConnHandle(), v.data(), v.size()) == RES_OK) { connAt = millis(); rtcSynced = core.syncedAt; } }
} chCb;
void advertise(bool force) {
  uint8_t m[8]; { Lock l; core.advert(m); }
  if (!force && !advAgain && !memcmp(m, advNow, 8)) return;
  advAgain = false; memcpy(advNow, m, 8);
  NimBLEAdvertising *a = NimBLEDevice::getAdvertising(); a->stop();
  if (srv->getConnectedCount() >= 3) return;
  NimBLEAdvertisementData d, r; d.setFlags(BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP); d.setCompleteServices(NimBLEUUID(SVC_UUID)); d.setManufacturerData(m, 8);
  char nm[20]; snprintf(nm, sizeof nm, "DragonBox-%02X%02X", core.id[0], core.id[1]); r.setName(nm);
  bool quick = m[4] & F_ASLEEP; a->setMinInterval(quick ? 64 : 240); a->setMaxInterval(quick ? 80 : 320);   // x 0.625 ms
  a->setAdvertisementData(d); a->setScanResponseData(r); a->start();
}
void bleInit() {
  NimBLEDevice::init("DragonBox"); NimBLEDevice::setPower(9); NimBLEDevice::setMTU(185);
  srv = NimBLEDevice::createServer(); srv->setCallbacks(&srvCb, false); srv->advertiseOnDisconnect(false);
  NimBLEService *s = srv->createService(SVC_UUID);
  chS = s->createCharacteristic(STA_UUID, NIMBLE_PROPERTY::READ); chC = s->createCharacteristic(CMD_UUID, NIMBLE_PROPERTY::WRITE, 96);
  chS->setCallbacks(&chCb); chC->setCallbacks(&chCb);
  srv->start(); advertise(true);
}

/* ---------------- the box's own sensor ---------------- */
uint32_t sensorReady = 0; bool pirWas = false; int beamHits = 0, beamMiss = 0; int sensorSet = -1; uint32_t beamAt = 0;
void sensorSetup(int type) {
  sensorSet = type; pirWas = true; beamHits = beamMiss = 0; sensorReady = millis() + (type == 1 ? 30000 : 1000);   // a motion sensor needs time to settle
  if (type == 2) { pinMode(PIN_SENSOR, INPUT_PULLUP); pwm(LEDC_TIMER_1, LEDC_CHANNEL_1, PIN_IRLED, 38000, LEDC_TIMER_8_BIT, 0); }
  else { pinMode(PIN_SENSOR, INPUT_PULLDOWN); ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, 0); }
}
void irled(int duty) { ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, duty); ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1); }
bool sensorCheck() {   // true at the moment something passes
  int type = core.cfg.sensor; if (type != sensorSet) sensorSetup(type);
  if (!type || (int32_t)(millis() - sensorReady) < 0) return false;
  if (type == 1) { bool on = digitalRead(PIN_SENSOR), hit = on && !pirWas; pirWas = on; if (on) { Lock l; core.motion(); } return hit; }
  if (millis() - beamAt < 50) return false; beamAt = millis();
  if (digitalRead(PIN_SENSOR) == LOW) return false;                   // the receiver sees something before our own flash: sunlight or another remote
  irled(85); delayMicroseconds(700); bool seen = digitalRead(PIN_SENSOR) == LOW; irled(0);   // the receiver's output goes low when it sees the beam
  if (seen) { beamMiss = 0; if (beamHits < 20) beamHits++; return false; }
  if (++beamMiss == 3) { bool was = beamHits >= 20; beamHits = 0; return was; }   // was steady for a second, now gone
  return false;
}

/* ---------------- sleep ---------------- */
void goSleep(bool forever) {
  aOn = false; amp(false); NimBLEDevice::deinit(true);
  ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0); if (sensorSet == 2) ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, 0);
  gpio_hold_en((gpio_num_t)PIN_AMP); gpio_deep_sleep_hold_en();       // keep the amp off, or it hisses and drains the battery
  if (!forever) esp_sleep_enable_timer_wakeup(58ULL * 1000000);
  esp_deep_sleep_start();
}

void shutDown() { { Lock l; core.lowBatt = true; } advertise(true); delay(3000); goSleep(true); }   // tell any phone why, then stop

uint32_t bootAt, battAt = 0, btnAt = 0;
void setup() {
  bool fromSleep = esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER;
  setCpuFrequencyMhz(80);
  gpio_deep_sleep_hold_dis(); gpio_hold_dis((gpio_num_t)PIN_AMP); pinMode(PIN_AMP, OUTPUT); amp(false);
  pinMode(PIN_BOOT, INPUT_PULLUP); mtx = xSemaphoreCreateMutex();
  uint8_t mac[6]; esp_read_mac(mac, ESP_MAC_BT); core.id[0] = mac[4]; core.id[1] = mac[5];
  prefs.begin("box", false);
  BoxConfig c; if (prefs.getBytesLength("cfg") == sizeof c) { prefs.getBytes("cfg", &c, sizeof c); if (c.ver == 1) core.cfg = c; }
  core.syncedAt = rtcSynced; analogSetPinAttenuation(PIN_BATT, ADC_11db); readBattery();
  if (!fromSleep) { core.stayUp(); rtcSynced = 0; core.syncedAt = 0; }   // just switched on: easy to find for 10 minutes
  audioInit(); bleInit(); bootAt = millis();
  if (fromSleep) { if (hal.mv && hal.mv < MV_OFF) lowCount++; else lowCount = 0; if (lowCount >= 3) shutDown(); } else lowCount = 0;
  if (!fromSleep) hal.play(S_CHIME, 100, 40);                             // "I'm on"
}
void loop() {
  uint32_t now = millis(); bool up, conns = srv->getConnectedCount() > 0;
  { Lock l; up = core.awake(); }
  if (hal.wantSound >= 0) { Lock l; startSound(); }
  if (ampOn && !aOn && hal.wantSound < 0) { if (!ampOffAt) ampOffAt = now | 1; else if (now - ampOffAt > 150) { amp(false); ampOffAt = 0; pirWas = true; if ((int32_t)(sensorReady - now) < 2000) sensorReady = now + 2000; } }
  if (hal.wantSave && !aOn) { hal.wantSave = false; BoxConfig c; { Lock l; c = core.cfg; } prefs.putBytes("cfg", &c, sizeof c); }
  if (up && !ampOn && sensorCheck()) { Lock l; core.sensorTripped(); }
  if (now - battAt > 10000 && !aOn) {
    battAt = now; readBattery();
    if (hal.mv && hal.mv < MV_OFF) { if (++lowCount >= 3) shutDown(); } else lowCount = 0;   // until it's charged and switched on again
  }
  if (conns && now - connAt > 60000) for (auto h : srv->getPeerDevices()) srv->disconnect(h);   // a phone that forgot to hang up
  if (digitalRead(PIN_BOOT) == LOW) { if (!btnAt) btnAt = now | 1; else if (now - btnAt > 5000) { { Lock l; core.forget(); hal.play(S_CHIME, 100, 70); } while (digitalRead(PIN_BOOT) == LOW) delay(20); btnAt = 0; } } else btnAt = 0;
  advertise(false);
  if (!up && !conns && !aOn && hal.wantSound < 0 && !hal.wantSave && now - bootAt > 1300 && !(hal.mv > 4450)) goSleep(false);   // over 4.45 V: running from USB on the bench, so stay up
  delay(up ? 5 : 10);
}
