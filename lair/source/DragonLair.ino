/* ============================================================
   DRAGON LAIR  -  firmware for the ESP32-2432S028R ("Cheap Yellow Display")
   Part of Dragons, Dragons, Dragons.

   - Shows each kid's captured dragons (picture + info + About text)
   - Receives dragons from the phone app over home Wi-Fi
   - One dragon at a time is out of its den: its picture, bars and actions on one screen
   - Teaching (math, spelling, new words, Spanish, kindness) with grown-up-set levels
   - Games: bounce, number gates, fly, garden
   - Remembers every Wi-Fi network it has joined, and joins whichever is in range
   - Play timers: a grown-up can give each kid so many minutes a day, and add more
     Dragons never die. They level up, learn powers, find eggs and
     have babies. Any dragon can be reset to how it was when caught.

   Board settings (Arduino IDE): "ESP32 Dev Module",
   Partition Scheme "No OTA (2MB APP/2MB SPIFFS)".
   Libraries: LovyanGFX, WiFiManager (tzapu), ArduinoJson 7.
   ============================================================ */
#include <LittleFS.h>
#include <SD.h>
#include <SPI.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <time.h>
#include <vector>
#include <WiFiManager.h>
#include <ArduinoJson.h>
#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include "content.h"   // word lists and pictures for lessons and games

/* ---------------- display ----------------
   These boards come with a few different screen chips, mounted different ways round.
   The lair keeps a list of the known combinations, and on first start lets you tap
   through them until the picture looks right (see pickScreen). */
struct ScrOpt { uint8_t chip, rot; bool inv, rgb; };   // chip: 0 = ILI9341, 1 = ILI9342 (made wide), 2 = ST7789
const ScrOpt SCR[] = {
  {1,2,true,true},   {1,2,true,false},  {1,2,false,true},  {1,2,false,false},   // this board (choice 4 of 1.7 was the right way round, but dark)
  {1,6,true,true},   {1,0,true,true},   {1,4,true,true},
  {1,6,false,true},  {1,0,false,true},  {1,4,false,true},
  {0,1,false,false}, {0,3,false,false}, {0,5,false,false}, {0,7,false,false},
  {2,1,true,false},  {2,3,true,false} };
const int NSCR = sizeof(SCR) / sizeof(SCR[0]);
#define LAIR_VERSION "2.7"
class LGFX : public lgfx::LGFX_Device {
  lgfx::Panel_ILI9341 _p41; lgfx::Panel_ILI9342 _p42; lgfx::Panel_ST7789 _p89; lgfx::Bus_SPI _bus; lgfx::Light_PWM _light;
public:
  void setup(const ScrOpt &o) {
    { auto c = _bus.config(); c.spi_host = HSPI_HOST; c.spi_mode = 0; c.freq_write = 40000000; c.freq_read = 16000000;
      c.pin_sclk = 14; c.pin_mosi = 13; c.pin_miso = 12; c.pin_dc = 2; _bus.config(c); }
    lgfx::Panel_Device *pn = o.chip == 1 ? (lgfx::Panel_Device *)&_p42 : o.chip == 2 ? (lgfx::Panel_Device *)&_p89 : (lgfx::Panel_Device *)&_p41;
    pn->setBus(&_bus);
    { auto c = pn->config(); c.pin_cs = 15; c.pin_rst = -1; c.pin_busy = -1; c.readable = true; c.bus_shared = false; c.invert = o.inv; c.rgb_order = o.rgb; pn->config(c); }
    { auto c = _light.config(); c.pin_bl = 21; c.invert = false; c.freq = 44100; c.pwm_channel = 7; _light.config(c); pn->setLight(&_light); }
    setPanel(pn);
  }
};
LGFX lcd;
int scrOpt = 0;
const int W = 320, H = 240;
uint16_t PAPER, PAPER2, INK, RUBRIC, QUEST, MUTED, GOOD, GOLD;

/* ---------------- touch (XPT2046, read by bit-banging) ---------------- */
const int T_CLK = 25, T_MOSI = 32, T_MISO = 39, T_CS = 33, T_IRQ = 36;
Preferences prefs;
struct Cal { int x0, x1, y0, y1; bool swap; } cal = { 200, 3700, 240, 3800, false };

/* ---------------- storage, network ---------------- */
fs::FS *store = &LittleFS;
bool usingSD = false;
WebServer server(80);
JsonDocument lair;          // { "players":[{ "n":name, "d":[dragon...] }], "next": id }
bool lairDirty = false;
String tzString = "MST7MDT,M3.2.0,M11.1.0";
bool wifiOK = false;
bool sleeping = false;     // the resting screen is showing
struct Net { String ssid, pass; };
std::vector<Net> nets;     // Wi-Fi networks that have worked, the latest first

/* ---------------- dragon tables ---------------- */
struct TypeInfo { const char *key, *name, *food, *home; const char *powers[5]; };
const TypeInfo TYPES[] = {
  { "dragon", "Dragon", "a roast leg of mutton", "curls around its hoard", { "Fire Breath", "Treasure Sense", "Thunderous Roar", "Wing Gust", "Ancient Wisdom" } },
  { "drake", "Drake", "a whole pumpkin", "digs a cozy hollow", { "Boulder Charge", "Iron Hide", "Earthshake Stomp", "Tunnel Dig", "Mountain Strength" } },
  { "wyvern", "Wyvern", "a fresh trout", "perches on a high rock", { "Venom Barb", "Dive Strike", "Storm Rider", "Night Vision", "Sky Hunter" } },
  { "wyrm", "Wyrm", "a heap of mushrooms", "coils up under the roots", { "Earth Tunnel", "Coil Crush", "Stone Skin", "Deep Rumble", "Mountain Sleeper" } },
  { "hydra", "Hydra", "five bowls of stew, one for each head", "piles its heads together", { "Grow a New Head", "Many Eyes", "Swamp Breath", "Regeneration", "Hundred Voices" } },
  { "cockatrice", "Cockatrice", "a pile of beetles and seeds", "fluffs up its feathers", { "Stone Gaze", "Thunder Crow", "Quick Talons", "Feather Shield", "Basilisk Stare" } },
  { "amphiptere", "Amphiptere", "a dripping honeycomb", "coils on a high branch", { "Sky Coil", "Wind Whistle", "Rainbow Scales", "Cloud Hide", "Tornado Spin" } },
  { "quetzalcoatl", "Quetzalcoatl", "ripe mangoes and cocoa beans", "spreads its plumes in the sun", { "Sun Plume", "Wind Song", "Feather Healing", "Morning Star", "Rainbow Bridge" } },
  { "sea-serpent", "Sea Serpent", "a bucket of fish", "floats in its pool", { "Tidal Wave", "Whirlpool", "Deep Dive", "Fog Breath", "Song of the Sea" } },
  { "lindwurm", "Lindwurm", "wild berries and roots", "rests its chin on its claws", { "Iron Grip", "Forest Prowl", "Poison Breath", "Root Bind", "Ancient Guardian" } },
  { "salamander", "Salamander", "a handful of glowing coals", "nestles into the warm ashes", { "Ember Glow", "Flame Dance", "Fire Walk", "Lava Swim", "Phoenix Spark" } },
  { "chinese-dragon", "Chinese Dragon", "sweet rice cakes", "drifts on a little cloud", { "Rain Call", "Cloud Ride", "Pearl of Wisdom", "Lucky Wind", "Thunder Dance" } }
};
const int NTYPES = 12;
const char *COLORS[] = { "red", "orange", "yellow", "green", "blue", "purple", "black", "grey", "white" };
const char *COLOR_NAMES[] = { "Red", "Orange", "Yellow", "Green", "Blue", "Purple", "Black", "Grey", "White" };
const char *SIZES[] = { "small", "medium", "large", "extra-large", "titan" };
const char *SIZE_NAMES[] = { "Small", "Medium", "Large", "Extra Large", "Titan" };
const char *SIZE_LEN[] = { "about 5 feet", "about 15 feet", "about 30 feet", "about 60 feet", "about 200 feet" };
const char *PERS[] = { "calm", "playful", "aggressive", "curious" };
const char *PERS_NAMES[] = { "Calm", "Playful", "Aggressive", "Curious" };
const char *LEVEL_NAMES[] = { "", "Apprentice", "Ranger", "Master Tracker" };   // level 1 easiest ... 3 hardest
const char *BABY_NAMES[] = { "Pip", "Sprout", "Ember", "Button", "Pebble", "Twig", "Nib", "Ash", "Bean", "Fig", "Moss", "Sparky", "Wren", "Tuft", "Acorn", "Puddle" };
const char *EXPLORE[] = {
  "found a shiny pebble and added it to its collection.", "chased a rabbit... and lost. It looks a little embarrassed.",
  "made friends with an old owl.", "discovered a hidden waterfall and splashed around.", "dug up a very old coin.",
  "watched the clouds roll by for a whole hour.", "found a mysterious footprint and sniffed it all over.",
  "napped in a warm patch of sunlight.", "startled a crow, who scolded it loudly.", "found a patch of wild strawberries.",
  "climbed the tallest hill and looked out over the whole land.", "found a feather from a very large bird."
};
const int NEXPLORE = 12;

struct Parsed { int type = -1, body = -1, sec = -1, size = -1, pers = -1; bool img = false; };

/* ---------------- UI state ---------------- */
enum Screen { S_LEVELUP, S_HOME, S_BASE, S_GALLERY, S_INFO, S_SETTINGS, S_CAL, S_PIN, S_PINOFFER, S_TEACH, S_LESSON, S_RESULT, S_GAMES, S_GATES, S_GARDEN, S_PARENT, S_PARENTKID, S_KIDTIME, S_MINUTES, S_TIMEUP };
Screen screen = S_HOME;
int homePage = 0, curP = 0, curD = 0, infoScroll = 0;
std::vector<String> careMsg;
bool needRedraw = true;
unsigned long lastTouch = 0, pressStart = 0, lastActivity = 0;
bool touching = false;
/* secret codes: anyone can look, only the owner can care for or reset */
int unlockedP = -1;                  // which kid's profile is unlocked right now
int pinStep = 0;                     // 0 = enter code, 1 = choose a new code, 2 = type it again
String pinEntry = "", pinFirst = "", pinNote = "";
int pinFor = 0;                      // 0 = a kid's code, 1 = the grown-up code
Screen afterPin = S_BASE, pinBack = S_BASE, infoFrom = S_BASE;   // pinBack: where Cancel goes
bool parentOK = false; int parentP = 0, parentPage = 0;
int portraitId = -1; bool portraitEgg = false;   // the main screen's picture stays put between updates (no flicker)
int lvlUpTo = 0; String lvlUpName, lvlUpNews; Screen lvlReturn = S_BASE;   // a level-up to celebrate

/* ---------------- forward declarations ---------------- */
void drawHome(); void drawGallery(); void drawInfo(); void drawBase(); void drawSettings(); void runCalibration(); void say(const String &s);
void redraw(); void handleTap(int x, int y); void saveLair(); void loadLair();
Parsed parseCode(const String &code); JsonObject curDragon(); JsonArray players();
void updatePet(JsonObject d); String moodOf(JsonObject d); void doAction(int a); void resetDragon(JsonObject d);
void checkEggs(JsonObject d, JsonArray list); void setupWeb(); time_t nowSec(); bool isNight();
void setMoodLed(JsonObject d); void ledOff(); void drawPin(); void drawPinOffer();

/* ============================================================ helpers */
time_t nowSec() {
  time_t t = time(nullptr);
  if (t > 1700000000) return t;
  static const unsigned long base = prefs.getULong("lastT", 1735000000);   // read once: saving moves lastT on, and would count the time since starting twice
  return (time_t)base + millis() / 1000;   // no clock yet: estimate
}
bool clockValid() { return time(nullptr) > 1700000000; }
bool isNight() { if (!clockValid()) return false; time_t t = time(nullptr); struct tm lt; localtime_r(&t, &lt); return lt.tm_hour >= 21 || lt.tm_hour < 7; }
int idxOf(const char *const *list, int n, const String &k) { for (int i = 0; i < n; i++) if (k == list[i]) return i; return -1; }

Parsed parseCode(const String &code) {
  Parsed p; String base = code; base.toLowerCase();
  int slash = base.lastIndexOf('/'); if (slash >= 0) base = base.substring(slash + 1);
  int dot = base.lastIndexOf('.'); if (dot > 0) { p.img = true; base = base.substring(0, dot); }
  String part[5]; int n = 0, start = 0;
  for (int i = 0; i <= (int)base.length() && n < 5; i++) if (i == (int)base.length() || base[i] == '_') { part[n++] = base.substring(start, i); start = i + 1; }
  for (int i = 0; i < NTYPES; i++) if (part[0] == TYPES[i].key) p.type = i;
  p.body = idxOf(COLORS, 9, part[1]); p.sec = idxOf(COLORS, 9, part[2]); p.size = idxOf(SIZES, 5, part[3]); p.pers = idxOf(PERS, 4, part[4]);
  return p;
}
String makeCode(int type, int body, int sec, int size, int pers) {
  return String(TYPES[type].key) + "_" + COLORS[body] + "_" + COLORS[sec] + "_" + SIZES[size] + "_" + PERS[pers];
}
std::vector<String> wrap(const String &text, int maxW) {
  std::vector<String> out; String line = "", word = "";
  for (int i = 0; i <= (int)text.length(); i++) {
    char c = i < (int)text.length() ? text[i] : ' ';
    if (c == ' ' || c == '\n') {
      String test = line.length() ? line + " " + word : word;
      if (lcd.textWidth(test) > maxW && line.length()) { out.push_back(line); line = word; } else line = test;
      word = "";
      if (c == '\n') { out.push_back(line); line = ""; }
    } else word += c;
  }
  if (line.length()) out.push_back(line);
  return out;
}
void frame() { lcd.fillScreen(PAPER); lcd.drawRect(3, 3, W - 6, H - 6, INK); lcd.drawRect(6, 6, W - 12, H - 12, INK); }
void button(int x, int y, int w, int h, const char *label, uint16_t col, bool filled = false) {
  if (filled) lcd.fillRoundRect(x, y, w, h, 4, col); else { lcd.fillRoundRect(x, y, w, h, 4, PAPER2); lcd.drawRoundRect(x, y, w, h, 4, col); }
  lcd.setTextColor(filled ? PAPER : col); lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextDatum(middle_center);
  lcd.drawString(label, x + w / 2, y + h / 2 + 1); lcd.setTextDatum(top_left);
}
/* the biggest clear font that fits a box: for answers, letters and numbers */
const lgfx::IFont *bestFont(const String &t, int maxW, int maxH) {
  static const lgfx::IFont *F[] = { &fonts::FreeSansBold24pt7b, &fonts::FreeSansBold18pt7b, &fonts::FreeSansBold12pt7b, &fonts::FreeSansBold9pt7b };
  static const int CAP[] = { 34, 26, 18, 13 };
  for (int i = 0; i < 4; i++) { lcd.setFont(F[i]); if (lcd.textWidth(t) <= maxW && CAP[i] <= maxH) return F[i]; }
  return F[3];
}
void bigText(const String &t, int cx, int cy, int maxW, int maxH, uint16_t col) {   // centered on (cx, cy)
  lcd.setFont(bestFont(t, maxW, maxH)); lcd.setTextColor(col); lcd.setTextDatum(middle_center); lcd.drawString(t, cx, cy); lcd.setTextDatum(top_left);
}
bool inBox(int x, int y, int bx, int by, int bw, int bh) { return x >= bx && x < bx + bw && y >= by && y < by + bh; }
void ledSet(bool r, bool g, bool b) { digitalWrite(4, r ? LOW : HIGH); digitalWrite(16, g ? LOW : HIGH); digitalWrite(17, b ? LOW : HIGH); }
void ledOff() { ledSet(false, false, false); }

/* ============================================================ touch */
uint16_t xptRead(uint8_t cmd) {
  digitalWrite(T_CS, LOW);
  for (int i = 7; i >= 0; i--) { digitalWrite(T_MOSI, (cmd >> i) & 1); digitalWrite(T_CLK, HIGH); delayMicroseconds(1); digitalWrite(T_CLK, LOW); delayMicroseconds(1); }
  uint16_t v = 0;
  for (int i = 0; i < 16; i++) { digitalWrite(T_CLK, HIGH); delayMicroseconds(1); v = (v << 1) | digitalRead(T_MISO); digitalWrite(T_CLK, LOW); delayMicroseconds(1); }
  digitalWrite(T_CS, HIGH);
  return (v >> 3) & 0x0FFF;
}
/* The touch layer reads a voltage; rolling presses give stray values. So: take several readings and use
   the middle one (the median), which ignores the odd wild one. */
int median7(int *v) { std::sort(v, v + 7); return v[3]; }
bool touchRaw(int &rx, int &ry) {
  int z1 = xptRead(0xB1), z2 = xptRead(0xC1), z = z1 + 4095 - z2;
  if (z < 400 && digitalRead(T_IRQ) == HIGH) return false;   // same test as before 2.4 (this board's pressure reading is weak)
  int xs[7], ys[7];
  for (int i = 0; i < 7; i++) { xs[i] = xptRead(0xD1); ys[i] = xptRead(0x91); }
  rx = median7(xs); ry = median7(ys);
  return rx > 50 && ry > 50 && rx < 4050 && ry < 4050;
}
bool touchPoint(int &x, int &y) {
  int rx, ry; if (!touchRaw(rx, ry)) return false;
  int a = cal.swap ? ry : rx, b = cal.swap ? rx : ry;
  x = map(a, cal.x0, cal.x1, 0, W); y = map(b, cal.y0, cal.y1, 0, H);
  x = constrain(x, 0, W - 1); y = constrain(y, 0, H - 1);
  return true;
}
void waitRelease() { int rx, ry; unsigned long t = millis(); while (touchRaw(rx, ry) && millis() - t < 3000) delay(10); delay(80); }
bool calTarget(int tx, int ty, int &rx, int &ry, const char *msg) {
  frame(); lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(INK); lcd.setTextDatum(middle_center);
  lcd.drawString("Touch calibration", W / 2, 90); lcd.drawString(msg, W / 2, 115); lcd.setTextDatum(top_left);
  lcd.drawCircle(tx, ty, 10, RUBRIC); lcd.drawLine(tx - 14, ty, tx + 14, ty, RUBRIC); lcd.drawLine(tx, ty - 14, tx, ty + 14, RUBRIC);
  waitRelease();
  unsigned long t = millis();
  while (millis() - t < 30000) {
    if (touchRaw(rx, ry)) {
      delay(120);                                     // let the press settle
      std::vector<int> xs, ys;
      for (int i = 0; i < 25; i++) { int a, b; if (touchRaw(a, b)) { xs.push_back(a); ys.push_back(b); } delay(6); }
      if (xs.size() < 8) { waitRelease(); continue; }  // too light or too short: ask again
      std::sort(xs.begin(), xs.end()); std::sort(ys.begin(), ys.end());
      rx = xs[xs.size() / 2]; ry = ys[ys.size() / 2]; waitRelease(); return true;
    }
    delay(10);
  }
  return false;
}
void runCalibration() {
  int ax, ay, bx, by, cx, cy;
  // targets: top-left, top-right, bottom-left (20 px in from the edges)
  if (!calTarget(20, 20, ax, ay, "Tap the center of the cross")) return;
  if (!calTarget(W - 20, 20, bx, by, "Now this one")) return;
  if (!calTarget(20, H - 20, cx, cy, "And this one")) return;
  bool swap = abs(by - ay) > abs(bx - ax);                     // moving right changed raw Y more than raw X
  float px0 = swap ? ay : ax, px1 = swap ? by : bx;             // raw values at x=20 and x=W-20
  float py0 = swap ? ax : ay, py1 = swap ? cx : cy;             // raw values at y=20 and y=H-20
  float sx = (px1 - px0) / (W - 40.0), sy = (py1 - py0) / (H - 40.0);
  cal.swap = swap; cal.x0 = px0 - 20 * sx; cal.x1 = cal.x0 + W * sx; cal.y0 = py0 - 20 * sy; cal.y1 = cal.y0 + H * sy;
  prefs.putBool("calOK", true); prefs.putBool("cSwap", cal.swap);
  prefs.putInt("cx0", cal.x0); prefs.putInt("cx1", cal.x1); prefs.putInt("cy0", cal.y0); prefs.putInt("cy1", cal.y1);
}

/* ============================================================ lair data */
JsonArray players() { return lair["players"].as<JsonArray>(); }
JsonObject curDragon() {
  JsonArray ps = players(); if (curP >= (int)ps.size()) return JsonObject();
  JsonArray ds = ps[curP]["d"].as<JsonArray>(); if (curD >= (int)ds.size()) return JsonObject();
  return ds[curD].as<JsonObject>();
}
void loadLair() {
  File f = store->open("/lair.json", "r");
  if (!f || deserializeJson(lair, f)) { lair.clear(); lair["players"].to<JsonArray>(); lair["next"] = 1; }
  if (f) f.close();
  if (!lair["players"].is<JsonArray>()) lair["players"].to<JsonArray>();
}
void saveLair() {
  File f = store->open("/lair.tmp", "w"); if (!f) return;
  serializeJson(lair, f); f.close();
  store->remove("/lair.json"); store->rename("/lair.tmp", "/lair.json");
  prefs.putULong("lastT", (unsigned long)nowSec());
  lairDirty = false;
}
JsonObject findPlayer(const String &name, bool create) {
  for (JsonObject p : players()) { String n = p["n"].as<String>(); if (n.equalsIgnoreCase(name)) return p; }
  if (!create) return JsonObject();
  JsonObject p = players().add<JsonObject>(); p["n"] = name; p["d"].to<JsonArray>(); return p;
}
JsonObject newDragon(JsonArray list, const String &code, const String &name) {
  JsonObject d = list.add<JsonObject>();
  int id = lair["next"] | 1; lair["next"] = id + 1;
  d["id"] = id; d["c"] = code; d["oc"] = code; d["n"] = name; d["t"] = (long)nowSec();
  d["f"] = 70; d["hp"] = 70; d["e"] = 70; d["x"] = 0; d["l"] = 1; d["pw"].to<JsonArray>(); d["egg"] = 0; d["kids"] = 0; d["last"] = (long)nowSec();
  return d;
}
String imgPath(JsonObject d) { int src = d["imgOf"] | (int)d["id"]; return "/img/" + String(src) + ".jpg"; }
bool hasImage(JsonObject d) { return (d["img"] | false) && store->exists(imgPath(d)); }

/* ============================================================ kids, the active dragon */
JsonObject curPlayer() { JsonArray ps = players(); return curP < (int)ps.size() ? ps[curP].as<JsonObject>() : JsonObject(); }
JsonArray kidDragons() { JsonObject p = curPlayer(); return p.isNull() ? JsonArray() : p["d"].as<JsonArray>(); }
/* Only one dragon at a time is out of its den: the active one. The others rest, and their bars don't change. */
int activeIdx() {
  JsonObject p = curPlayer(); if (p.isNull()) return -1;
  JsonArray ds = p["d"].as<JsonArray>(); if (!ds.size()) return -1;
  int act = p["act"] | 0;
  for (size_t i = 0; i < ds.size(); i++) if ((int)ds[i]["id"] == act) return i;
  p["act"] = (int)ds[0]["id"]; ds[0]["last"] = (long)nowSec(); lairDirty = true; return 0;
}
JsonObject activeDragon() { int i = activeIdx(); return i < 0 ? JsonObject() : kidDragons()[i].as<JsonObject>(); }
void setActive(int idx) {
  JsonArray ds = kidDragons(); if (idx < 0 || idx >= (int)ds.size()) return;
  JsonObject old = activeDragon(); if (!old.isNull()) updatePet(old);       // bring the old one up to date, then it rests
  JsonObject d = ds[idx]; curPlayer()["act"] = (int)d["id"]; d["last"] = (long)nowSec(); lairDirty = true;
  careMsg.clear(); say(d["n"].as<String>() + " comes out of its den, ready to go!");
}
const int NSUBJ = 5;
const char *SUBJ_NAMES[] = { "Math", "Spelling", "New words", "Spanish", "Kindness" };
const int SUBJ_PIC[] = { P_1234, P_abc, P_book, P_flagmes, P_heart };
int subjLevel(JsonObject p, int s) { JsonArray a = p["lvl"].as<JsonArray>(); return (a.isNull() || (int)a.size() <= s) ? 1 : (int)a[s]; }
void setSubjLevel(JsonObject p, int s, int v) {
  JsonArray a = p["lvl"].as<JsonArray>();
  if (a.isNull() || a.size() < NSUBJ) { a = p["lvl"].to<JsonArray>(); for (int i = 0; i < NSUBJ; i++) a.add(1); }
  a[s] = v; lairDirty = true;
}
int subjStep(JsonObject p, int s) { JsonArray a = p["st"].as<JsonArray>(); return (a.isNull() || (int)a.size() <= s) ? 0 : (int)a[s]; }
void setSubjStep(JsonObject p, int s, int v) {
  JsonArray a = p["st"].as<JsonArray>();
  if (a.isNull() || a.size() < NSUBJ) { a = p["st"].to<JsonArray>(); for (int i = 0; i < NSUBJ; i++) a.add(0); }
  a[s] = constrain(v, 0, 4); lairDirty = true;
}
long dayNum() {   // days, counted by the local calendar
  time_t t = nowSec(); struct tm lt, gt; localtime_r(&t, &lt); gmtime_r(&t, &gt); gt.tm_isdst = lt.tm_isdst;
  long off = (long)(mktime(&lt) - mktime(&gt)); return (long)((t + off) / 86400);
}

String clockStr(bool withDay = false) {
  if (!clockValid()) return "";
  time_t t = nowSec(); struct tm lt; localtime_r(&t, &lt); char b[24];
  int h = lt.tm_hour % 12; if (!h) h = 12;
  if (withDay) { char d[8]; strftime(d, sizeof d, "%a", &lt); snprintf(b, sizeof b, "%s %d:%02d %s", d, h, lt.tm_min, lt.tm_hour < 12 ? "am" : "pm"); }
  else snprintf(b, sizeof b, "%d:%02d %s", h, lt.tm_min, lt.tm_hour < 12 ? "am" : "pm");
  return b;
}
/* ============================================================ pictures */
void drawPic(int i, int x, int y, float sc = 1.0f) { if (i >= 0 && i < N_PICS) lcd.drawPng(PICS[i].d, PICS[i].n, x, y, 0, 0, 0, 0, sc, sc); }
void fadeBox(int x, int y, int w, int h) {   // a light screen of paper over something, so it looks faded
  lcd.startWrite();
  for (int yy = y; yy < y + h; yy++) for (int xx = x + (yy & 1); xx < x + w; xx += 2) lcd.writePixel(xx, yy, PAPER);
  lcd.endWrite();
}
String fit(String s, int maxW) { if (lcd.textWidth(s) <= maxW) return s; while (s.length() > 1 && lcd.textWidth(s + "..") > maxW) s.remove(s.length() - 1); return s + ".."; }
void centerText(const String &s, int x, int y) { lcd.setTextDatum(top_center); lcd.drawString(s, x, y); lcd.setTextDatum(top_left); }

/* ============================================================ pet care */
void clampStats(JsonObject d) {
  d["f"] = constrain((int)d["f"], 5, 100); d["hp"] = constrain((int)d["hp"], 5, 100); d["e"] = constrain((int)d["e"], 5, 100);
}
/* Time passing, for the active dragon only: it gets hungry and lonely slowly, and rests on its own. Never below 5. */
void updatePet(JsonObject d) {
  time_t now = nowSec(); long last = d["last"] | (long)now;
  float h = (now - last) / 3600.0; if (h < 0.05) return; if (h > 168) h = 168;
  int f = d["f"], hp = d["hp"], e = d["e"];
  f -= (int)(4 * h); hp -= (int)(2 * h); if (f < 30) hp -= (int)(2 * h); e += (int)(3 * h);
  d["f"] = f; d["hp"] = hp; d["e"] = e; d["last"] = (long)now; clampStats(d); lairDirty = true;
}
String moodOf(JsonObject d) {
  int f = d["f"], hp = d["hp"], e = d["e"];
  if (isNight()) return "asleep";
  if (e < 25) return "sleepy"; if (f < 30) return "hungry"; if (hp < 35) return "lonely";
  if (hp > 80 && f > 60) return "overjoyed"; return "content";
}
void setMoodLed(JsonObject d) {
  String m = moodOf(d);
  if (m == "hungry") ledSet(true, true, false); else if (m == "sleepy" || m == "asleep") ledSet(false, false, true);
  else if (m == "lonely") ledSet(true, false, true); else ledSet(false, true, false);
}
int xpForNext(int lvl) { return 60 + lvl * 40; }
void say(const String &s) { careMsg.push_back(s); }
/* Feeding, petting and resting fill the bars any time, but only give bond points once in a while,
   so tapping Pet over and over isn't a shortcut. Teaching is where bond points come from. */
bool careXpReady(JsonObject d, int action, int minutes) {
  JsonArray t = d["ct"].as<JsonArray>();
  if (t.isNull() || t.size() < 3) { t = d["ct"].to<JsonArray>(); t.add(0); t.add(0); t.add(0); }
  long last = t[action], now = nowSec();
  if (now - last < minutes * 60L) return false;
  t[action] = now; return true;
}
void gainXp(JsonObject d, int amount) {
  int x = (int)d["x"] + amount, l = d["l"];
  Parsed p = parseCode(d["c"].as<String>());
  while (x >= xpForNext(l)) {
    x -= xpForNext(l); l++;
    String nm = d["n"].as<String>();
    say(nm + " reached bond level " + String(l) + "!");
    if (!lvlUpTo) lvlUpNews = ""; lvlUpTo = l; lvlUpName = nm;
    if (l % 2 == 0 && l <= 10 && p.type >= 0) {               // a new power at levels 2, 4, 6, 8 and 10
      const char *pw = TYPES[p.type].powers[l / 2 - 1];
      d["pw"].as<JsonArray>().add(pw);
      say("New power: " + String(pw) + "!"); lvlUpNews += String("It learned a new power: ") + pw + "!\n";
    }
    if ((d["par"] | 0) && p.size >= 0 && ((l == 4 && p.size == 0) || (l == 7 && p.size == 1))) {   // babies grow up
      d["c"] = makeCode(p.type, p.body, p.sec, p.size + 1, p.pers);
      say(nm + " has grown! It is now " + String(SIZE_NAMES[p.size + 1]) + "."); lvlUpNews += String("It has grown! It is now ") + SIZE_NAMES[p.size + 1] + ".\n";
    }
  }
  d["x"] = x; d["l"] = l;
}
/* Games give a little bond, at most 20 a day per dragon. Teaching gives the most. */
int gameXp(JsonObject d, int want) {
  long today = dayNum(); JsonArray g = d["gx"].as<JsonArray>();
  int used = (!g.isNull() && g.size() == 2 && (long)g[0] == today) ? (int)g[1] : 0;
  int give = constrain(want, 0, 20 - used);
  g = d["gx"].to<JsonArray>(); g.add(today); g.add(used + give);
  if (give) gainXp(d, give);
  return give;
}
bool tooTired(JsonObject d, const char *what) {
  String nm = d["n"].as<String>();
  if (isNight()) { say(nm + " is fast asleep. Let it rest until morning."); return true; }
  if ((int)d["e"] < 15) { say(nm + " is too tired to " + what + ". Let it rest first."); return true; }
  return false;
}
/* Actions on the main screen: 0 Feed, 1 Pet, 2 Rest, 3 Explore */
void doAction(int a) {
  JsonObject d = activeDragon(); if (d.isNull()) return;
  updatePet(d); careMsg.clear();
  Parsed p = parseCode(d["c"].as<String>());
  String nm = d["n"].as<String>();
  const TypeInfo &T = TYPES[p.type < 0 ? 0 : p.type];
  bool calm = p.pers == 0, curious = p.pers == 3;
  int f = d["f"], hp = d["hp"], e = d["e"];
  switch (a) {
    case 0:
      if (f >= 95) { say(nm + " sniffs the food and turns away. It is completely full!"); break; }
      d["f"] = f + 30; d["hp"] = hp + 5;
      say(nm + " gobbles up " + T.food + ".");
      if (careXpReady(d, 0, 60)) gainXp(d, 3);
      break;
    case 1:
      d["hp"] = hp + 10;
      if (careXpReady(d, 1, 30)) gainXp(d, 2);
      else if (hp >= 95) { say(nm + " is as happy as can be. Try teaching it something!"); break; }
      if (p.pers == 0) say(nm + " leans against you and rumbles softly.");
      else if (p.pers == 1) say(nm + " rolls over for a belly scratch.");
      else if (p.pers == 2) say(nm + " grumbles... then lets you scratch behind its horns.");
      else say(nm + " sniffs your hands curiously, then nuzzles you.");
      break;
    case 2:
      if (e >= 95) { say(nm + " isn't sleepy. It's full of energy!"); break; }
      d["e"] = e + 35; d["hp"] = hp + (calm ? 10 : 0); if (careXpReady(d, 2, 60)) gainXp(d, 2);
      say(nm + " " + T.home + " and takes a long nap." + (calm ? " It looks wonderfully peaceful." : ""));
      break;
    case 3: {
      if (tooTired(d, "go exploring")) break;
      d["e"] = e - 15; d["f"] = f - 5; d["hp"] = hp + (curious ? 15 : 5); gainXp(d, curious ? 8 : 5);
      say(nm + " " + EXPLORE[random(NEXPLORE)]);
      int kids = d["kids"] | 0;
      if ((long)(d["egg"] | 0) == 0 && kids < 3 && (int)d["l"] >= 3 && hp >= 60 && f >= 50 && random(100) < 12) {
        d["egg"] = (long)nowSec() + 20 * 3600;
        say("It found a speckled egg in a hidden nest! Keep " + nm + " happy and the egg will hatch in about a day.");
      }
      break;
    }
  }
  clampStats(d); lairDirty = true;
  if ((int)d["f"] < 30 && a != 0) say(nm + " looks hungry.");
}
/* An egg that is due hatches into a baby of the same kind, added to the same kid's lair */
void checkEggs(JsonObject d, JsonArray list) {
  long due = d["egg"] | 0; if (!due || nowSec() < due) return;
  Parsed p = parseCode(d["c"].as<String>()); if (p.type < 0) { d["egg"] = 0; return; }
  int body = random(2) ? p.body : p.sec, sec = random(2) ? p.sec : p.body;
  String name = BABY_NAMES[random(16)];
  JsonObject b = newDragon(list, makeCode(p.type, body, sec, 0, random(4)), name);
  b["par"] = (int)d["id"]; b["pn"] = d["n"].as<String>(); b["h"] = "Hatched in the lair";
  b["a"] = String("The baby of ") + d["n"].as<String>() + ". It hatched from a speckled egg found while exploring.";
  if (d["img"] | false) { b["img"] = true; b["imgOf"] = (int)(d["imgOf"] | (int)d["id"]); }
  if (d["by"].is<const char*>()) b["by"] = d["by"].as<String>();
  d["egg"] = 0; d["kids"] = (int)(d["kids"] | 0) + 1; lairDirty = true;
  say("The egg hatched! Meet " + name + ", a baby " + TYPES[p.type].name + "! Find it under Dragons.");
}
void resetDragon(JsonObject d) {
  d["c"] = d["oc"].as<String>(); d["f"] = 70; d["hp"] = 70; d["e"] = 70; d["x"] = 0; d["l"] = 1;
  d["pw"].to<JsonArray>(); d["egg"] = 0; d["last"] = (long)nowSec(); d.remove("sr"); d.remove("gx"); d.remove("tb"); lairDirty = true;
  careMsg.clear(); careMsg.push_back(d["n"].as<String>() + " is back to just how it was when it was first caught.");
}

/* ============================================================ play time
   A grown-up can give each kid so many minutes a day (p["pt"]; no "pt" means no timer). p["pl"] is the
   seconds left today, p["pd"] the day they are for. Time only runs while that kid's screens are open and
   the lair is awake. If the kid has a secret code, it only runs once the code is in, so somebody else
   looking at their dragons doesn't use it up. */
const long PLAY_MAX = 24 * 3600L;
const int CHIP_W = 100, CHIP_H = 28;
unsigned long playT = 0, playMs = 0, playUnsaved = 0;
String chipShown, upNote;                    // the time last drawn, and what a game or lesson earned just before time ran out
int minP = 0, minMode = 0;                   // typing minutes: for which kid, and 0 = add time, 1 = minutes each day
String minEntry, minNote; Screen minBack = S_BASE;
bool hasTimer(JsonObject p) { return !p.isNull() && p["pt"].is<int>(); }
long playLeft(JsonObject p) { return p["pl"] | 0L; }
void setPlayLeft(JsonObject p, long sec) { p["pl"] = constrain(sec, 0L, PLAY_MAX); lairDirty = true; }
bool playOut(JsonObject p) { return hasTimer(p) && playLeft(p) <= 0; }
void playDay(JsonObject p) {   // a new day: a fresh set of minutes
  if (!hasTimer(p)) return;
  long today = dayNum(), was = p["pd"] | 0L;
  if (today > was || (today < was && clockValid())) { p["pd"] = today; setPlayLeft(p, (long)(int)p["pt"] * 60); }
}
String minText(long m) { if (m < 60) return String(m) + " min"; if (m >= 600) return String(m / 60) + " h"; char b[16]; snprintf(b, sizeof b, "%ldh %02ldm", m / 60, m % 60); return b; }
String leftText(JsonObject p) { return minText((playLeft(p) + 59) / 60); }
bool playRunning() {
  JsonObject p = curPlayer(); if (!hasTimer(p)) return false;
  if (String(p["pin"] | "").length() && unlockedP != curP) return false;
  switch (screen) {
    case S_BASE: case S_GALLERY: case S_INFO: case S_TEACH: case S_LESSON: case S_RESULT: case S_GAMES: case S_GATES: case S_GARDEN: return true;
    default: return false;
  }
}
/* a clock with a plus next to it; (x, y) is the middle of the clock */
void clockPlus(int x, int y, int r, uint16_t col) {
  lcd.drawCircle(x, y, r, col); lcd.drawCircle(x, y, r - 1, col);
  lcd.fillRect(x - 1, y - r + 4, 2, r - 3, col); lcd.fillRect(x - 1, y - 1, r - 4, 2, col);
  int px = x + r + 6; lcd.fillRect(px - 4, y - 1, 9, 3, col); lcd.fillRect(px - 1, y - 4, 3, 9, col);
}
bool chipAt(int &x, int &y) {   // where the time left goes on each screen
  if (!hasTimer(curPlayer())) return false;
  switch (screen) {
    case S_BASE: x = 11; y = 11; return true;
    case S_TEACH: case S_GAMES: x = W - 88 - CHIP_W; y = 10; return true;
    case S_GATES: x = W - 50 - CHIP_W; y = 5; return true;
    case S_GARDEN: x = W - 14 - CHIP_W; y = 6; return true;
    default: return false;
  }
}
void drawPlayTime() {   // the time left, with the clock-and-plus to add more
  JsonObject p = curPlayer(); if (!hasTimer(p)) return;
  chipShown = leftText(p); uint16_t col = playLeft(p) <= 300 ? RUBRIC : INK;   // red for the last 5 minutes
  int x, y;
  if (chipAt(x, y)) {
    lcd.fillRoundRect(x, y, CHIP_W, CHIP_H, 6, PAPER); lcd.drawRoundRect(x, y, CHIP_W, CHIP_H, 6, col);
    clockPlus(x + 13, y + 14, 9, col);
    lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(col); lcd.setTextDatum(middle_center); lcd.drawString(chipShown, x + 67, y + 14); lcd.setTextDatum(top_left);
  } else if (screen == S_LESSON) {
    lcd.fillRect(98, 11, 54, 18, PAPER); lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(playLeft(p) <= 300 ? RUBRIC : MUTED); lcd.drawString(chipShown, 98, 12);
  }
}
void playTick(bool mayDraw = true) {   // called all the time, also from inside the games
  unsigned long now = millis(), dt = now - playT; playT = now;
  playMs += min(dt, 3000UL);           // a long gap is the resting screen or Wi-Fi setup, not play
  if (playMs < 1000) return;
  long sec = playMs / 1000; playMs %= 1000;
  JsonObject p = curPlayer(); if (!hasTimer(p)) return;
  playDay(p);
  if (screen == S_TIMEUP && !playOut(p)) { screen = S_BASE; careMsg.clear(); needRedraw = true; return; }
  if (!playRunning()) return;
  long left = max(0L, playLeft(p) - sec); p["pl"] = left;
  playUnsaved += sec; if (playUnsaved >= 60 || !left) { playUnsaved = 0; lairDirty = true; }   // the time used is saved about once a minute
  if (!left) needRedraw = true;        // redraw() puts up the "time's up" screen
  else if (mayDraw && !needRedraw && leftText(p) != chipShown) drawPlayTime();
}
/* The clock-and-plus: the grown-up code, then how many minutes to add. It asks for the code every time. */
void openMinutes(int kid, int mode, Screen back) { minP = kid; minMode = mode; minBack = back; minEntry = ""; minNote = ""; }
void openAddTime() {
  openMinutes(curP, 0, screen == S_TIMEUP ? S_BASE : screen);
  pinFor = 1; pinEntry = ""; pinNote = ""; pinStep = prefs.getString("ppin", "").length() ? 0 : 1;
  pinBack = screen; afterPin = S_MINUTES; screen = S_PIN;
}

/* ============================================================ secret codes */
/* Anyone can look; only the owner (or nobody, if they chose no code) can care for, teach or switch dragons */
bool guard(Screen after) {
  JsonObject p = curPlayer(); if (p.isNull()) return false;
  playDay(p); if (playOut(p)) { upNote = ""; screen = S_TIMEUP; return false; }
  pinBack = S_BASE;
  String pin = p["pin"] | "";
  if (!pin.length()) { if (p["nopin"] | false) return true; afterPin = after; pinFor = 0; screen = S_PINOFFER; return false; }
  if (unlockedP == curP) return true;
  afterPin = after; pinFor = 0; pinStep = 0; pinEntry = ""; pinNote = ""; screen = S_PIN; return false;
}
void openParent() {
  String pp = prefs.getString("ppin", "");
  pinFor = 1; pinEntry = ""; pinNote = ""; pinStep = pp.length() ? 0 : 1; afterPin = S_PARENT; pinBack = S_SETTINGS; screen = S_PIN;
}
void drawPinOffer() {
  JsonObject p = curPlayer();
  frame(); lcd.setFont(&fonts::FreeSerifBold12pt7b); lcd.setTextColor(RUBRIC); lcd.drawString("A secret code?", 14, 14);
  lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(INK);
  int y = 48;
  for (auto &l : wrap("Make a secret code so only " + p["n"].as<String>() + " can feed, teach, play with or reset these dragons. Everyone can still look at them.", W - 30)) { lcd.drawString(l, 14, y); y += 18; }
  button(14, 160, 140, 34, "Make a code", RUBRIC, true); button(166, 160, 140, 34, "No thanks", INK);
}
void drawPin() {
  frame();
  lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(RUBRIC);
  String who = pinFor ? String("Grown-up") : curPlayer()["n"].as<String>() + "'s";
  String title = pinStep == 0 ? who + " code" : pinStep == 1 ? (pinFor ? String("Choose a grown-up code") : String("Choose a code")) : String("Type it again");
  int y = 14; for (auto &l : wrap(title, 128)) { lcd.drawString(l, 12, y); y += 18; }
  lcd.setFont(&fonts::FreeSerifBold12pt7b); lcd.setTextColor(INK);
  String dots = ""; for (size_t i = 0; i < 4; i++) dots += i < pinEntry.length() ? "* " : "_ ";
  lcd.drawString(dots, 14, 70);
  lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(RUBRIC);
  y = 104; for (auto &l : wrap(pinNote, 126)) { lcd.drawString(l, 12, y); y += 17; }
  const char *keys[] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "Clr", "0", "<" };
  for (int i = 0; i < 12; i++) button(148 + (i % 3) * 56, 14 + (i / 3) * 50, 52, 44, keys[i], INK);
  button(12, H - 40, 90, 28, "Cancel", INK);
}
void pinKey(const String &k) {
  if (k == "Clr") pinEntry = ""; else if (k == "<") { if (pinEntry.length()) pinEntry.remove(pinEntry.length() - 1); }
  else if (pinEntry.length() < 4) pinEntry += k;
  pinNote = "";
  if (pinEntry.length() < 4) return;
  String saved = pinFor ? prefs.getString("ppin", "") : String(curPlayer()["pin"] | "");
  if (pinStep == 0) {
    if (pinEntry == saved) { if (!pinFor) unlockedP = curP; else parentOK = true; screen = afterPin; }
    else pinNote = "That's not it. Try again.";
    pinEntry = "";
  } else if (pinStep == 1) { pinFirst = pinEntry; pinEntry = ""; pinStep = 2; }
  else {
    if (pinEntry == pinFirst) {
      if (pinFor) { prefs.putString("ppin", pinFirst); parentOK = true; }
      else { JsonObject p = curPlayer(); p["pin"] = pinFirst; p.remove("nopin"); lairDirty = true; unlockedP = curP; careMsg.clear(); say("Secret code saved! Only you can care for these dragons now."); }
      screen = afterPin;
    } else { pinNote = "Those didn't match. Choose a code again."; pinStep = 1; }
    pinEntry = "";
  }
}

/* ============================================================ screens */
void drawHomeClock() {
  lcd.fillRect(90, 198, 132, 30, PAPER);
  lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED); centerText(clockStr(true), 156, 205);
}
void drawHome() {
  ledOff(); frame();
  lcd.setTextColor(INK); lcd.setFont(&fonts::FreeSerifBold12pt7b); lcd.setTextDatum(top_center);
  lcd.drawString("The Dragon Lair", W / 2, 14);
  lcd.drawFastHLine(60, 42, W - 120, INK);
  lcd.setTextDatum(top_left);
  JsonArray ps = players();
  if (ps.size() == 0) {
    lcd.setFont(&fonts::FreeSerif9pt7b);
    String ip = wifiOK ? WiFi.localIP().toString() : String("(not on Wi-Fi)");
    String t = "No dragons yet!\nIn the Dragons app, open My dragon lair and tap Send to lair.\n\nLair address: " + ip;
    int y = 56; for (auto &l : wrap(t, W - 40)) { lcd.drawString(l, 20, y); y += 18; }
  } else {
    int per = 6, n = ps.size(), pages = (n + per - 1) / per; if (homePage >= pages) homePage = 0;
    for (int i = 0; i < per; i++) {
      int k = homePage * per + i; if (k >= n) break;
      int col = i % 2, row = i / 2, x = 16 + col * 146, y = 52 + row * 50;
      JsonObject p = ps[k]; int cnt = p["d"].as<JsonArray>().size();
      lcd.fillRoundRect(x, y, 140, 44, 4, PAPER2); lcd.drawRoundRect(x, y, 140, 44, 4, INK);
      lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(INK); lcd.setTextDatum(top_center);
      lcd.drawString(p["n"].as<String>().substring(0, 14), x + 70, y + 5);
      lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED);
      playDay(p); if (playOut(p)) lcd.setTextColor(RUBRIC);
      lcd.drawString(hasTimer(p) ? leftText(p) + " left" : String(cnt) + (cnt == 1 ? " dragon" : " dragons"), x + 70, y + 24); lcd.setTextDatum(top_left);
      if (String(p["pin"] | "").length()) { lcd.fillRoundRect(x + 122, y + 26, 12, 10, 2, MUTED); lcd.drawArc(x + 128, y + 26, 5, 3, 180, 360, MUTED); }
    }
    if (pages > 1) button(16, 198, 64, 30, "More", INK);
  }
  button(W - 90, 198, 74, 30, "Setup", MUTED);
  drawHomeClock();
}
/* the dragon's picture, made to fit a box */
void drawPortrait(JsonObject d, int x, int y, int w, int h) {
  lcd.fillRect(x, y, w, h, PAPER2);
  bool baby = (d["par"] | 0) != 0;
  if (hasImage(d)) {
    String path = imgPath(d);
    float sc = min(w / 320.0f, h / 240.0f) * (baby ? 0.7f : 1.0f);
    int pw = 320 * sc, ph = 240 * sc;
    lcd.drawJpgFile(*store, path.c_str(), x + (w - pw) / 2, y + (baby ? 2 : (h - ph) / 2), pw, ph, 0, 0, sc, sc);
    if (baby) { lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(RUBRIC); centerText(fit(String("Hatchling of ") + (d["pn"] | "its parent"), w - 6), x + w / 2, y + h - 18); }
  } else {
    Parsed p = parseCode(d["c"].as<String>());
    lcd.drawRect(x + 4, y + 4, w - 8, h - 8, MUTED);
    lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(INK); centerText(p.type >= 0 ? TYPES[p.type].name : "Dragon", x + w / 2, y + h / 2 - 30);
    lcd.setFont(&fonts::FreeSerif9pt7b);
    if (p.size >= 0 && p.body >= 0 && p.sec >= 0) { centerText(SIZE_NAMES[p.size], x + w / 2, y + h / 2 - 10); centerText(String(COLOR_NAMES[p.body]) + " & " + COLOR_NAMES[p.sec], x + w / 2, y + h / 2 + 8); }
    lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED); centerText("No picture yet", x + w / 2, y + h / 2 + 28);
  }
  lcd.drawRect(x - 1, y - 1, w + 2, h + 2, INK);
}
void letteredCard(JsonObject d) {
  Parsed p = parseCode(d["c"].as<String>());
  lcd.fillScreen(PAPER); lcd.drawRect(12, 12, W - 24, H - 60, INK); lcd.drawRect(15, 15, W - 30, H - 66, INK);
  lcd.setTextColor(INK); lcd.setTextDatum(middle_center); lcd.setFont(&fonts::FreeSerifBold12pt7b);
  lcd.drawString(p.type >= 0 ? TYPES[p.type].name : "Dragon", W / 2, 66);
  lcd.setFont(&fonts::FreeSerif9pt7b);
  if (p.size >= 0 && p.body >= 0 && p.sec >= 0) lcd.drawString(String(SIZE_NAMES[p.size]) + " - " + COLOR_NAMES[p.body] + " & " + COLOR_NAMES[p.sec], W / 2, 96);
  lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED); lcd.drawString("No picture yet. Send it again from the app.", W / 2, 124);
  String by = d["by"] | ""; if (by.length()) lcd.drawString("Discovered by " + by, W / 2, 148);
  lcd.setTextDatum(top_left);
}
void bar(int x, int y, const char *label, int v, uint16_t col) {
  lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(INK); lcd.drawString(label, x, y - 3);
  lcd.drawRect(x + 52, y, 84, 11, INK); lcd.fillRect(x + 54, y + 2, 80 * v / 100, 7, col);
}
/* The main screen for a kid: the active dragon's picture and bars, the buttons, then what's happening.
   Buttons sit away from the screen's edges, where touch is least accurate. */
void eggBadge(JsonObject d, int x, int y) {   // the egg, and how long until it hatches
  long egg = d["egg"] | 0; if (!egg) return;
  long left = egg - nowSec(); int hrs = left > 0 ? (left + 3599) / 3600 : 0;
  lcd.fillRoundRect(x, y, 66, 30, 6, PAPER); lcd.drawRoundRect(x, y, 66, 30, 6, QUEST);
  drawPic(P_egg, x + 2, y + 2, 0.4f);
  lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(QUEST); lcd.drawString(hrs ? String(hrs) + "h" : String("Soon!"), x + 30, y + 7);
}
void drawBase() {
  JsonObject d = activeDragon(); if (d.isNull()) { screen = S_HOME; drawHome(); return; }
  updatePet(d); checkEggs(d, kidDragons());
  bool egg = (long)(d["egg"] | 0) != 0;
  if (portraitId != (int)d["id"] || portraitEgg != egg) {          // only repaint the picture when it changes
    lcd.fillScreen(PAPER); lcd.drawRect(2, 2, W - 4, H - 4, INK);
    drawPortrait(d, 8, 8, 160, 112); portraitId = d["id"]; portraitEgg = egg;
  } else { lcd.fillRect(170, 4, W - 174, 120, PAPER); lcd.fillRect(4, 123, W - 8, H - 127, PAPER); }
  eggBadge(d, 98, 86); drawPlayTime();
  int x = 176;
  lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(RUBRIC); lcd.drawString(fit(d["n"].as<String>(), W - x - 8), x, 8);
  lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED); lcd.drawString("is " + moodOf(d), x, 26);
  bar(x, 47, "Full", d["f"], GOOD); bar(x, 63, "Happy", d["hp"], RUBRIC); bar(x, 79, "Energy", d["e"], QUEST);
  int l = d["l"], xp = d["x"];
  lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(GOLD); lcd.drawString("Bond " + String(l), x, 93);
  lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED); lcd.setTextDatum(top_right); lcd.drawString(clockStr(), W - 10, 93); lcd.setTextDatum(top_left);
  lcd.drawRect(x, 112, 136, 9, INK); lcd.fillRect(x + 2, 114, 132 * xp / xpForNext(l), 5, GOLD);
  const char *row1[] = { "Feed", "Pet", "Rest", "Explore" };
  for (int i = 0; i < 4; i++) button(8 + i * 77, 128, 73, 26, row1[i], INK);
  button(8, 158, 73, 26, "Back", MUTED); button(85, 158, 73, 26, "Dragons", INK);
  button(162, 158, 73, 26, "Teach", RUBRIC, true); button(239, 158, 73, 26, "Play", QUEST, true);
  // what's happening
  std::vector<String> lines;
  if (careMsg.empty()) {
    long egg = d["egg"] | 0;
    if (egg) say(egg > nowSec() ? "Its egg is getting warmer. Keep it happy until it hatches!" : String("Its egg is wobbling!"));
    else say("What would you like to do with " + d["n"].as<String>() + "?");
  }
  lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(INK);
  for (auto &m : careMsg) for (auto &w : wrap(m, W - 20)) lines.push_back(w);
  int start = lines.size() > 3 ? lines.size() - 3 : 0, y = 188;
  for (size_t i = start; i < lines.size(); i++) { lcd.drawString(lines[i], 10, y); y += 16; }
  setMoodLed(d);
}
/* All of a kid's dragons, one big picture at a time; choose which one comes out */
void drawGallery() {
  JsonArray list = kidDragons(); if (!list.size()) { screen = S_HOME; drawHome(); return; }
  if (curD >= (int)list.size()) curD = 0;
  JsonObject d = list[curD]; checkEggs(d, list);
  bool baby = (d["par"] | 0) != 0;
  if (hasImage(d)) {
    String path = imgPath(d);
    if (baby) {
      lcd.fillScreen(PAPER); lcd.drawJpgFile(*store, path.c_str(), 80, 30, 160, 120, 0, 0, 0.5, 0.5);
      lcd.drawRect(78, 28, 164, 124, INK);
      lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(RUBRIC); centerText(String("Hatchling of ") + (d["pn"] | "its parent"), W / 2, 160);
    } else lcd.drawJpgFile(*store, path.c_str(), 0, 0, W, H);
  } else letteredCard(d);
  lcd.fillRect(0, H - 52, W, 52, PAPER); lcd.drawFastHLine(0, H - 52, W, INK); lcd.drawFastHLine(0, H - 49, W, INK);
  button(8, H - 46, 42, 32, "<", INK); button(W - 50, H - 46, 42, 32, ">", INK);
  bool act = curD == activeIdx();
  if (act) button(W - 122, H - 46, 68, 32, "Out now", GOOD); else button(W - 122, H - 46, 68, 32, "Choose", RUBRIC, true);
  lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(INK); lcd.setTextDatum(middle_center);
  lcd.drawString(fit(d["n"].as<String>(), 136), 126, H - 38);
  lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED);
  lcd.drawString(String(curD + 1) + " of " + String(list.size()) + ", tap for info", 126, H - 20);
  lcd.setTextDatum(top_left);
  button(8, 8, 60, 28, "Back", INK);
  ledOff();
}
/* what a dragon has learned, from its lesson memory */
int knownCount(JsonObject d, int subj, int *practicing = nullptr, String *list = nullptr) {
  int k = 0, pr = 0; JsonObject sr = d["sr"].as<JsonObject>(); if (sr.isNull()) return 0;
  for (JsonPair kv : sr) {
    const char *key = kv.key().c_str(); if (key[0] != 's' || key[1] - '0' != subj) continue;
    JsonArray a = kv.value().as<JsonArray>(); int box = a[0];
    if (box >= 4) {
      k++;
      if (list && subj == 3) { int lvl = key[2] - '0', idx = atoi(key + 4); const char *w = lvl == 3 ? (idx < N_ES3 ? ES3[idx].es : "") : (idx < N_ES1 ? ES1[idx].es : ""); if (list->length()) *list += ", "; *list += w; }
    } else if (box > 0) pr++;
  }
  if (practicing) *practicing = pr;
  return k;
}
std::vector<String> infoLines;
void buildInfo(JsonObject d) {
  infoLines.clear();
  Parsed p = parseCode(d["c"].as<String>());
  lcd.setFont(&fonts::FreeSerif9pt7b);
  auto add = [&](const String &s) { for (auto &l : wrap(s, W - 70)) infoLines.push_back(l); };
  if (p.type >= 0) add(String("Kind: ") + TYPES[p.type].name);
  if (p.size >= 0) add(String("Size: ") + SIZE_NAMES[p.size] + ", " + SIZE_LEN[p.size] + " long");
  if (p.body >= 0) add(String("Colors: ") + COLOR_NAMES[p.body] + (p.sec != p.body ? String(" with ") + COLOR_NAMES[p.sec] : String("")));
  if (p.pers >= 0) add(String("Nature: ") + PERS_NAMES[p.pers]);
  String by = d["by"] | ""; if (by.length()) add("Discovered by: " + by);
  int lv = d["lv"] | 0; if (lv >= 1 && lv <= 3) add("Enticed at: Level " + String(lv) + " (" + LEVEL_NAMES[lv] + ")");
  add("Bond level " + String((int)d["l"]) + ((int)(d["id"]) == (int)(curPlayer()["act"] | 0) ? " (" + moodOf(d) + ")" : String(", resting in its den")));
  JsonArray pw = d["pw"].as<JsonArray>();
  if (pw.size()) { String s = "Powers: "; for (size_t i = 0; i < pw.size(); i++) { if (i) s += ", "; s += pw[i].as<String>(); } add(s); }
  // what it has learned
  infoLines.push_back(""); infoLines.push_back("~ What it has learned ~");
  bool any = false;
  for (int s = 1; s < NSUBJ; s++) {
    int pr = 0; String words = ""; int k = knownCount(d, s, &pr, &words);
    if (!k && !pr) continue; any = true;
    String what = s == 1 ? "words it can spell" : s == 2 ? "new words" : s == 3 ? "Spanish words" : "kind choices";
    add(String(SUBJ_NAMES[s]) + ": " + (k ? "knows " + String(k) + " " + what + (pr ? ", practicing " + String(pr) + " more" : String("")) : "practicing " + String(pr) + " " + what) + (words.length() ? " (" + words + ")" : String("")));
  }
  int mq = d["mq"] | 0; if (mq) { any = true; add("Math: " + String(mq) + " problems solved"); }
  if (!any) add("Nothing yet. Tap Teach to start!");
  if (d["par"] | 0) add(String("Parent: ") + (d["pn"] | "?"));
  time_t t = d["t"] | 0; if (t > 1700000000) { char buf[40]; struct tm lt; localtime_r(&t, &lt); strftime(buf, sizeof buf, "%b %d, %Y", &lt); add(String("Caught: ") + buf + (d["h"].is<const char*>() ? String(" (") + d["h"].as<String>() + ")" : String(""))); }
  long egg = d["egg"] | 0; if (egg) { long left = egg - nowSec(); add(left > 0 ? "Egg: hatches in about " + String((left + 3599) / 3600) + " hours" : String("Egg: wobbling, about to hatch!")); }
  if ((int)(d["kids"] | 0) > 0) add("Babies: " + String((int)d["kids"]));
  String about = d["a"] | "";
  if (about.length()) { infoLines.push_back(""); infoLines.push_back("~ About ~"); add(about); }
}
void drawInfo() {
  JsonArray list = kidDragons(); if (curD >= (int)list.size()) return;
  JsonObject d = list[curD];
  frame(); buildInfo(d);
  lcd.setFont(&fonts::FreeSerifBold12pt7b); lcd.setTextColor(RUBRIC); lcd.drawString(fit(d["n"].as<String>(), W - 30), 14, 12);
  lcd.setFont(&fonts::FreeSerif9pt7b);
  int y = 42, rows = 8;
  for (int i = infoScroll; i < (int)infoLines.size() && i < infoScroll + rows; i++) {
    const String &l = infoLines[i];
    lcd.setTextColor(l.startsWith("~") ? RUBRIC : INK);
    lcd.drawString(l, 14, y); y += 18;
  }
  button(W - 50, 40, 40, 40, "^", INK); button(W - 50, 130, 40, 40, "v", INK);
  button(W - 70, H - 42, 60, 30, "Back", INK);
  button(12, H - 42, 120, 30, "Hold: Reset", MUTED);
}
void drawSettings() {
  frame(); lcd.setFont(&fonts::FreeSerifBold12pt7b); lcd.setTextColor(INK); lcd.drawString("Lair setup", 14, 12);
  lcd.setFont(&fonts::FreeSerif9pt7b);
  int y = 42;
  auto line = [&](const String &s) { lcd.drawString(s, 14, y); y += 18; };
  line(wifiOK ? "Wi-Fi: " + WiFi.SSID() : String(nets.size() ? "Wi-Fi: looking for a saved network" : "Wi-Fi: not connected"));
  if (wifiOK) line("Address: http://" + WiFi.localIP().toString());
  line(String("Storage: ") + (usingSD ? "SD card" : "built-in memory") + "   Clock: " + (clockValid() ? "set" : "not set"));
  line("Lair version " LAIR_VERSION "   Saved Wi-Fi: " + String(nets.size()));
  button(14, 124, 140, 30, "Wi-Fi setup", INK); button(166, 124, 140, 30, "Calibrate touch", INK);
  button(14, 160, 292, 30, "Grown-ups: lessons and play time", RUBRIC, true);
  button(14, H - 44, 74, 30, "Back", INK);
  lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED); lcd.drawString("Pictures: Twemoji, CC-BY 4.0", 98, H - 37);
}
/* ---------- grown-ups: which lessons each kid gets, and at what level ---------- */
void drawParent() {
  frame(); lcd.setFont(&fonts::FreeSerifBold12pt7b); lcd.setTextColor(RUBRIC); lcd.drawString("Lessons and play time", 14, 12);
  lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(INK); lcd.drawString("Choose a kid:", 14, 42);
  JsonArray ps = players();
  if (parentPage * 6 >= (int)ps.size()) parentPage = 0;
  for (int i = 0; i < 6 && parentPage * 6 + i < (int)ps.size(); i++) button(14 + (i % 2) * 150, 66 + (i / 2) * 40, 142, 34, ps[parentPage * 6 + i]["n"].as<String>().substring(0, 14).c_str(), INK);
  if (ps.size() > 6) button(W - 88, H - 44, 74, 30, "More", INK);
  if (!ps.size()) lcd.drawString("No kids yet. Send a dragon from the app first.", 14, 70);
  button(14, H - 44, 74, 30, "Back", INK);
}
void drawParentKid() {
  JsonObject p = players()[parentP];
  frame(); lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(RUBRIC); lcd.drawString(fit(p["n"].as<String>() + "'s lessons", 200), 12, 10);
  button(W - 82, 10, 70, 28, "Back", INK);
  lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED); lcd.drawString("1 needs no reading, 3 for readers", 12, 28);
  const char *lab[] = { "Off", "1", "2", "3" };
  for (int s = 0; s < NSUBJ; s++) {
    int y = 48 + s * 30, cur = subjLevel(p, s);
    lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(INK); lcd.drawString(SUBJ_NAMES[s], 12, y + 6);
    for (int v = 0; v < 4; v++) button(112 + v * 50, y, 46, 26, lab[v], v == cur ? RUBRIC : INK, v == cur);
  }
  button(12, 200, W - 24, 30, (hasTimer(p) ? "Play time: " + minText((int)p["pt"]) + " a day" : String("Play time: no limit")).c_str(), QUEST, true);
}
/* ---------- grown-ups: play time for one kid ---------- */
void drawKidTime() {
  JsonObject p = players()[parentP]; playDay(p);
  frame(); lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(QUEST); lcd.drawString(fit(p["n"].as<String>() + "'s play time", 210), 14, 16);
  button(W - 82, 10, 70, 28, "Back", INK);
  lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(INK);
  if (!hasTimer(p)) {
    lcd.drawString("No limit right now.", 14, 60);
    button(14, 92, W - 28, 36, "Set minutes for each day", RUBRIC, true);
  } else {
    lcd.drawString("Each day: " + minText((int)p["pt"]), 14, 61); button(196, 52, 110, 34, "Change", INK);
    lcd.drawString("Left today: " + leftText(p), 14, 105); button(196, 96, 110, 34, "Add time", RUBRIC, true);
    button(196, 140, 110, 34, "No limit", MUTED);
  }
  lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED);
  int y = 186; for (auto &l : wrap("The minutes start fresh each day. Added time is for today only.", W - 30)) { lcd.drawString(l, 14, y); y += 18; }
}
void drawMinutes() {
  JsonObject p = players()[minP];
  frame(); lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(RUBRIC);
  int y = 14; for (auto &l : wrap(minMode ? String("Minutes each day for") : String("Add minutes for"), 128)) { lcd.drawString(l, 12, y); y += 18; }
  lcd.drawString(fit(p["n"].as<String>(), 128), 12, y); y += 22;
  if (!minMode) { lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED); lcd.drawString(leftText(p) + " left", 12, y); }
  lcd.setFont(&fonts::FreeSerifBold12pt7b); lcd.setTextColor(INK); lcd.drawString((minEntry.length() ? minEntry : String("__")) + " min", 14, 100);
  lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(RUBRIC); y = 126; for (auto &l : wrap(minNote, 128)) { lcd.drawString(l, 12, y); y += 16; }
  const char *keys[] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "Clr", "0", "<" };
  for (int i = 0; i < 12; i++) button(148 + (i % 3) * 56, 14 + (i / 3) * 50, 52, 44, keys[i], INK);
  button(12, H - 78, 124, 32, minMode ? "Set" : "Add", RUBRIC, true);
  button(12, H - 40, 90, 28, "Cancel", INK);
}
void minutesDone() {   // from a kid's own screens, the grown-up part closes again right away
  screen = minBack; if (minBack != S_KIDTIME) parentOK = false;
}
void minutesKey(const String &k) {
  minNote = "";
  if (k == "Clr") minEntry = ""; else if (k == "<") { if (minEntry.length()) minEntry.remove(minEntry.length() - 1); }
  else if (minEntry.length() < 3) { minEntry += k; if (minEntry.length() > 1 && minEntry[0] == '0') minEntry.remove(0, 1); }
}
void minutesOk() {
  JsonObject p = players()[minP]; int m = minEntry.toInt();
  if (!minEntry.length() || (!minMode && !m)) { minNote = "Type the minutes first."; return; }
  if (minMode) { p["pt"] = m; p["pd"] = dayNum(); setPlayLeft(p, m * 60L); }
  else if (hasTimer(p)) { playDay(p); setPlayLeft(p, playLeft(p) + m * 60L); }
  minutesDone();
}
/* ---------- time's up ---------- */
void drawTimeUp() {
  JsonObject p = curPlayer(), d = activeDragon(); if (d.isNull()) { screen = S_HOME; drawHome(); return; }
  ledOff(); frame();
  lcd.setFont(&fonts::FreeSerifBold12pt7b); lcd.setTextColor(RUBRIC); centerText("Time's up!", W / 2, 24);
  lcd.drawFastHLine(60, 54, W - 120, INK);
  lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(INK);
  int y = 68;
  if (upNote.length()) { for (auto &l : wrap(upNote, W - 40)) { if (y > 104) break; centerText(l, W / 2, y); y += 18; } y += 4; }
  String t = d["n"].as<String>() + " is going to rest now. ";
  t += (int)p["pt"] ? "Come back tomorrow, or ask a grown-up for more time." : "Ask a grown-up for more time.";
  for (auto &l : wrap(t, W - 40)) { centerText(l, W / 2, y); y += 18; }
  button(14, 184, 120, 40, "Home", INK);
  lcd.fillRoundRect(146, 184, 160, 40, 4, PAPER2); lcd.drawRoundRect(146, 184, 160, 40, 4, RUBRIC); clockPlus(168, 204, 12, RUBRIC);
  lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(RUBRIC); lcd.setTextDatum(middle_center); lcd.drawString("Add time", 250, 205); lcd.setTextDatum(top_left);
}
void drawTeachMenu() {
  JsonObject d = activeDragon(), p = curPlayer();
  frame(); lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(RUBRIC); lcd.drawString(fit("Teach " + d["n"].as<String>(), hasTimer(p) ? W - 212 : W - 110), 14, 14);
  button(W - 82, 10, 70, 28, "Back", INK); drawPlayTime();
  int row = 0;
  for (int s = 0; s < NSUBJ; s++) {
    int lv = subjLevel(p, s); if (!lv) continue;
    int y = 44 + row * 36; row++;
    lcd.fillRoundRect(12, y, W - 24, 32, 4, PAPER2); lcd.drawRoundRect(12, y, W - 24, 32, 4, INK);
    drawPic(SUBJ_PIC[s], 18, y + 2, 0.44f);
    lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(INK); lcd.drawString(SUBJ_NAMES[s], 56, y + 8);
    lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED); lcd.setTextDatum(top_right); lcd.drawString("level " + String(lv), W - 22, y + 8); lcd.setTextDatum(top_left);
  }
  if (!row) { lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(INK); int y = 56; for (auto &l : wrap("No lessons are turned on. A grown-up can turn them on in Setup.", W - 30)) { lcd.drawString(l, 14, y); y += 18; } }
}
int teachRowSubject(int row) { JsonObject p = curPlayer(); int r = 0; for (int s = 0; s < NSUBJ; s++) { if (!subjLevel(p, s)) continue; if (r == row) return s; r++; } return -1; }
void drawGamesMenu() {
  JsonObject d = activeDragon();
  frame(); lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(QUEST); lcd.drawString(hasTimer(curPlayer()) ? fit("Play: " + d["n"].as<String>(), W - 212) : fit("Play with " + d["n"].as<String>(), W - 110), 14, 14);
  button(W - 82, 10, 70, 28, "Back", INK); drawPlayTime();
  const char *names[] = { "Bounce", "Number gates", "Fly", "Garden" };
  const char *subs[] = { "keep the ball up", "pick gates, beat the number", "fly through the cliffs", "grow food for your dragon" };
  const int pics[] = { P_table_tennis_paddle_and_ball, P_door, P_wind_blowing_face, P_seedling };
  for (int i = 0; i < 4; i++) {
    int y = 44 + i * 44;
    lcd.fillRoundRect(12, y, W - 24, 40, 4, PAPER2); lcd.drawRoundRect(12, y, W - 24, 40, 4, INK);
    drawPic(pics[i], 18, y + 4, 0.5f);
    lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(INK); lcd.drawString(names[i], 60, y + 4);
    lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED); lcd.drawString(subs[i], 60, y + 21);
  }
}

/* ============================================================ teaching
   The kid "teaches" the dragon: a question comes up, and the kid shows it the right answer.
   - Levels per kid and subject are set by a grown-up; inside a level the difficulty steps
     up or down so the kid gets about 5 of 6 right.
   - Each dragon has its own short list of words. Words it misses come back soon; words it
     knows come back days later, and count as learned once it gets them right on several days.
   - Sometimes the dragon guesses wrong, and the kid corrects it.  No timers anywhere. */
enum { SU_MATH, SU_SPELL, SU_WORDS, SU_SPAN, SU_KIND };
enum { K_CHOICE, K_THUMBS, K_PAIR, K_LETTERS };
const int QPER = 6;
const int INTERVAL[] = { 0, 1, 2, 4, 7, 14 };   // days until a word comes back, by how well it's known
struct Lesson {
  int subj = 0, level = 1, step = 0, qn = 0, right = 0, xp = 0; bool bonus = false; bool res[QPER];
  int kind = K_CHOICE; String title, prompt, big, sub; int pic = -1, picStyle = 0, dots = 0, dots2 = 0; char dotOp = 0;
  String opt[4]; int nOpt = 0, ans = 0, guess = -1, chosen = -1; bool stack = false;
  int sceneA = -1, sceneB = -1;                 // kindness pictures
  String word; int letterPos = 0, letterAns = 0; char letterOpt[3]; bool letterMiss = false;
  int srIdx = -1, lastIdx = -1, newCount = 0; std::vector<int> missed;
  int phase = 0; unsigned long phaseT = 0; bool lastRight = false;
} L;

int poolSize(int s, int lv) {
  switch (s) {
    case SU_SPELL: return lv == 1 ? N_SP1 : lv == 2 ? N_SP2 : N_SP3;
    case SU_WORDS: return lv == 1 ? N_VO1 : lv == 2 ? N_VO2 : N_VO3;
    case SU_SPAN: return lv == 3 ? N_ES3 : N_ES1;
    case SU_KIND: return lv == 1 ? N_KS : lv == 2 ? 8 : N_KS3;   // level 2 picks among the 8 kind scenes
  }
  return 0;
}
/* this dragon's own words for a subject: always the same ones for the same dragon, some shared with others */
std::vector<int> dragonSet(JsonObject d, int s, int lv) {
  int n = poolSize(s, lv); std::vector<int> v; for (int i = 0; i < n; i++) v.push_back(i);
  uint32_t seed = (uint32_t)((int)d["id"] * 2654435761u) ^ (s * 101 + lv * 7919);
  for (int i = n - 1; i > 0; i--) { seed = seed * 1103515245u + 12345u; int j = (seed >> 8) % (i + 1); std::swap(v[i], v[j]); }
  int k = s == SU_SPAN ? 8 : s == SU_KIND ? n : 15; if ((int)v.size() > k) v.resize(k);
  return v;
}
String srKey(int s, int lv, int idx) { return "s" + String(s) + String(lv) + "_" + String(idx); }
JsonArray srGet(JsonObject d, int s, int lv, int idx) { JsonObject sr = d["sr"].as<JsonObject>(); return sr.isNull() ? JsonArray() : sr[srKey(s, lv, idx)].as<JsonArray>(); }
int srBox(JsonObject d, int s, int lv, int idx) { JsonArray a = srGet(d, s, lv, idx); return a.isNull() ? 0 : (int)a[0]; }
void srGrade(JsonObject d, int s, int lv, int idx, bool ok) {
  JsonObject sr = d["sr"].is<JsonObject>() ? d["sr"].as<JsonObject>() : d["sr"].to<JsonObject>();
  JsonArray a = sr[srKey(s, lv, idx)].as<JsonArray>();
  int box = a.isNull() ? 0 : (int)a[0]; long last = a.isNull() ? 0 : (long)a[2], today = dayNum();
  if (ok) { if (box == 0 || last != today) box = min(box + 1, 5); }   // only one step up per day: "known" means right on several days
  else box = 1;
  a = sr[srKey(s, lv, idx)].to<JsonArray>(); a.add(box); a.add(today + (ok ? INTERVAL[box] : 0)); a.add(today);
  lairDirty = true;
}
/* which word next: one it missed in this lesson, then ones that are due, then a couple of new ones, then any */
int pickItem(JsonObject d) {
  std::vector<int> set = dragonSet(d, L.subj, L.level); if (set.empty()) return -1;
  if (!L.missed.empty() && L.qn >= 2) { for (size_t i = 0; i < L.missed.size(); i++) if (L.missed[i] != L.lastIdx) { int v = L.missed[i]; L.missed.erase(L.missed.begin() + i); return v; } }
  long today = dayNum(); std::vector<int> due, fresh, rest;
  for (int idx : set) {
    if (idx == L.lastIdx) continue;
    JsonArray a = srGet(d, L.subj, L.level, idx);
    if (a.isNull()) fresh.push_back(idx); else if ((long)a[1] <= today) due.push_back(idx); else rest.push_back(idx);
  }
  if (!due.empty()) return due[random(due.size())];
  if (!fresh.empty() && L.newCount < 3) { L.newCount++; return fresh[random(fresh.size())]; }
  if (!rest.empty()) return rest[random(rest.size())];
  if (!fresh.empty()) return fresh[random(fresh.size())];
  return set[random(set.size())];
}
void shuffleOpts(int n) { for (int i = n - 1; i > 0; i--) { int j = random(i + 1); std::swap(L.opt[i], L.opt[j]); if (L.ans == i) L.ans = j; else if (L.ans == j) L.ans = i; } }
/* the right answer plus wrong ones taken from the same list */
template <typename F> void wordOptions(const String &right, int n, int total, F nameOf) {
  L.nOpt = n; L.opt[0] = right; L.ans = 0; int k = 1, tries = 0;
  while (k < n && tries++ < 200) { String w = nameOf(random(total)); bool dup = false; for (int i = 0; i < k; i++) if (L.opt[i] == w) dup = true; if (!dup) L.opt[k++] = w; }
  L.nOpt = k; shuffleOpts(k);
}
void numOptions(long a, int n) {
  L.nOpt = n; L.opt[0] = String(a); L.ans = 0; int k = 1, tries = 0;
  long spread = a >= 40 ? 10 : a >= 12 ? 3 : 2;
  while (k < n && tries++ < 100) {
    long c = a + (random(2) ? 1 : -1) * (random(2) ? random(1, 3) : spread * random(1, 3));
    if (c < 0) continue; String s = String(c); bool dup = false; for (int i = 0; i < k; i++) if (L.opt[i] == s) dup = true; if (!dup) L.opt[k++] = s;
  }
  L.nOpt = k; shuffleOpts(k);
}
/* ---------- question makers ---------- */
void makeMath() {
  int lv = L.level, st = L.step; long a, b, ans; L.prompt = ""; L.big = "";
  int nopt = lv == 1 ? 3 : (st >= 2 ? 4 : 3);
  if (L.qn % 4 == 3) {                         // number sense, mixed in
    if (lv == 1) {
      if (random(2)) { a = random(1, 10); b = random(1, 10); while (b == a) b = random(1, 10); L.prompt = "Which number is bigger?"; L.nOpt = 2; L.opt[0] = String(a); L.opt[1] = String(b); L.ans = a > b ? 0 : 1; return; }
      a = random(1, 7); L.prompt = "What comes next?"; L.big = String(a) + ", " + String(a + 1) + ", " + String(a + 2) + ", ?"; numOptions(a + 3, 3); return;
    } else if (lv == 2) {
      int by[] = { 2, 5, 10 }; int k = by[random(3)]; a = k * random(1, 6);
      if (random(2)) { L.prompt = "Count by " + String(k) + "s. What comes next?"; L.big = String(a) + ", " + String(a + k) + ", " + String(a + 2 * k) + ", ?"; numOptions(a + 3 * k, nopt); return; }
      a = random(11, 99); L.prompt = "How many tens are in this number?"; L.big = String(a); numOptions(a / 10, 3); return;
    } else {
      if (random(2)) { a = random(11, 999); bool hund = a > 99 && random(2); L.prompt = String("Round to the nearest ") + (hund ? "hundred" : "ten"); L.big = String(a); long r = hund ? ((a + 50) / 100) * 100 : ((a + 5) / 10) * 10; numOptions(r, 3); if (hund) { for (int i = 0; i < L.nOpt; i++) if (i != L.ans) L.opt[i] = String(max(0L, r + (i < L.ans ? -100 : 100))); } return; }
      long t = random(2) ? 100 : 50; long c[3] = { t + random(-6, 7), t + random(-25, -9), t + random(10, 26) };
      L.prompt = "Which is closest to " + String(t) + "?"; L.nOpt = 3; for (int i = 0; i < 3; i++) L.opt[i] = String(c[i]); L.ans = 0; shuffleOpts(3); return;
    }
  }
  if (lv == 1) {
    if (st <= 1) { a = random(1, st == 0 ? 6 : 11); L.prompt = "How many dots?"; L.dots = a; numOptions(a, 3); return; }
    if (st == 2) { a = random(1, 4); b = random(1, 4); L.prompt = "Add them up!"; L.dots = a; L.dots2 = b; L.dotOp = '+'; numOptions(a + b, 3); return; }
    int top = st == 3 ? 10 : 20; a = random(0, top + 1); b = random(0, top + 1);
    if (random(2)) { if (a + b > top) b = top - a; L.big = String(a) + " + " + String(b) + " = ?"; ans = a + b; } else { if (b > a) std::swap(a, b); L.big = String(a) + " - " + String(b) + " = ?"; ans = a - b; }
    L.prompt = "Teach me this one:"; numOptions(ans, 3); return;
  }
  if (lv == 2) {
    if (st <= 2) { int top = st == 0 ? 20 : st == 1 ? 50 : 100; a = random(1, top); b = random(1, top);
      if (random(2) || st == 0) { if (a + b > top) b = max(1L, top - a); L.big = String(a) + " + " + String(b) + " = ?"; ans = a + b; } else { if (b > a) std::swap(a, b); L.big = String(a) + " - " + String(b) + " = ?"; ans = a - b; } }
    else { int t[] = { 2, 5, 10 }; a = st == 3 ? t[random(3)] : random(2, 11); b = random(1, 11); if (random(2)) std::swap(a, b); L.big = String(a) + " x " + String(b) + " = ?"; ans = a * b; }
    L.prompt = "Teach me this one:"; numOptions(ans, nopt); return;
  }
  // level 3
  if (st == 0) { a = random(2, 11); b = random(2, 11); L.big = String(a) + " x " + String(b) + " = ?"; ans = a * b; }
  else if (st == 1) { b = random(2, 11); ans = random(2, 11); a = b * ans; L.big = String(a) + " / " + String(b) + " = ?"; }
  else if (st == 2) { a = random(12, 50); b = random(2, 10); L.big = String(a) + " x " + String(b) + " = ?"; ans = a * b; }
  else if (st == 3) { a = random(2, 10); b = random(2, 10); long c = random(1, 20); L.big = String(a) + " x " + String(b) + " + " + String(c) + " = ?"; ans = a * b + c; }
  else { int k = random(3); int dv[] = { 2, 4, 3 }; const char *nm[] = { "half", "a quarter", "a third" }; ans = random(3, 26); a = ans * dv[k]; L.big = String("What is ") + nm[k] + " of " + String(a) + "?"; }
  L.prompt = "Teach me this one:"; numOptions(ans, nopt);
}
String misspell(const String &w) {
  const char *vow = "aeiou";
  for (int tries = 0; tries < 20; tries++) {
    String m = w; int n = m.length(), how = random(4), i = random(n);
    if (how == 0 && n > 2) { int j = random(n - 1); char c = m[j]; m[j] = m[j + 1]; m[j + 1] = c; }
    else if (how == 1) { std::vector<int> vs; for (int k = 0; k < n; k++) if (strchr(vow, m[k])) vs.push_back(k); if (vs.size()) { int k = vs[random(vs.size())]; char c; do c = vow[random(5)]; while (c == m[k]); m[k] = c; } }
    else if (how == 2 && n > 3) m.remove(i, 1);
    else { if (!strchr(vow, m[i])) m = m.substring(0, i + 1) + m.substring(i); }
    if (m != w) return m;
  }
  return w + "e";
}
char confusable(char c) {
  const char *pairs[] = { "bdp", "dbp", "pbq", "mnw", "nmu", "aeo", "eai", "iey", "oau", "uoa", "cks", "kcg", "scz", "gjq", "jgy", "vfw", "fvt", "wvu", "yie", "rwl", "lri", "tdf", "hnk", "qpg", "xzs", "zsx" };
  for (auto p : pairs) if (p[0] == c) return p[1 + random(2)];
  return 'a' + random(26);
}
void makeLetters() {   // the next letter of a spelling-level-3 word
  char c = L.word[L.letterPos]; L.letterOpt[0] = c; int k = 1, tries = 0;
  while (k < 3 && tries++ < 40) { char o = k == 1 ? confusable(c) : (random(2) ? confusable(c) : 'a' + random(26)); bool dup = o == c; for (int i = 0; i < k; i++) if (L.letterOpt[i] == o) dup = true; if (!dup) L.letterOpt[k++] = o; }
  L.letterAns = 0; for (int i = 2; i > 0; i--) { int j = random(i + 1); std::swap(L.letterOpt[i], L.letterOpt[j]); if (L.letterAns == i) L.letterAns = j; else if (L.letterAns == j) L.letterAns = i; }
}
void makeItemQuestion(JsonObject d) {
  int idx = pickItem(d); L.srIdx = idx; L.lastIdx = idx; if (idx < 0) { makeMath(); return; }
  int lv = L.level, st = L.step, n4 = st >= 3 ? 4 : 3;
  switch (L.subj) {
    case SU_SPELL:
      if (lv == 1) {
        String w = SP1[idx].w; L.pic = SP1[idx].pic; int pos = random(w.length()); char c = w[pos];
        String shown = ""; for (int i = 0; i < (int)w.length(); i++) { if (i) shown += " "; shown += i == pos ? "_" : String(w[i]); }
        L.big = shown; L.prompt = "Which letter is missing?";
        L.nOpt = 3; L.opt[0] = String(c); L.ans = 0; int k = 1, tries = 0;
        while (k < 3 && tries++ < 50) { char o = strchr("aeiou", c) ? "aeiou"[random(5)] : confusable(c); if (st >= 2 && random(2)) o = confusable(c); String s = String(o); bool dup = false; for (int i = 0; i < k; i++) if (L.opt[i] == s) dup = true; if (!dup) L.opt[k++] = s; }
        L.nOpt = k; shuffleOpts(k);
      } else if (lv == 2) {
        String w = SP2[idx].w; L.pic = SP2[idx].pic; L.prompt = "Which spelling is right?";
        L.nOpt = 3; L.opt[0] = w; L.ans = 0; int k = 1, tries = 0;
        while (k < 3 && tries++ < 50) { String m = misspell(w); bool dup = false; for (int i = 0; i < k; i++) if (L.opt[i] == m) dup = true; if (!dup) L.opt[k++] = m; }
        L.nOpt = k; shuffleOpts(k);
      } else {
        L.kind = K_LETTERS; L.word = SP3[idx].w; L.sub = SP3[idx].def; L.letterPos = 0; L.letterMiss = false; makeLetters();
        L.phase = 1; L.phaseT = millis();             // show the word first, then hide it
      }
      break;
    case SU_WORDS:
      if (lv <= 2) { const PWord *P = lv == 1 ? VO1 : VO2; int N = lv == 1 ? N_VO1 : N_VO2; L.pic = P[idx].pic; L.prompt = "What is this called?"; wordOptions(P[idx].w, n4, N, [&](int i) { return String(P[i].w); }); }
      else { L.prompt = "Which word means:"; L.big = String(VO3[idx].def); wordOptions(VO3[idx].w, n4, N_VO3, [](int i) { return String(VO3[i].w); }); }
      break;
    case SU_SPAN:
      if (lv == 1) { L.pic = ES1[idx].pic; L.prompt = "What is this in Spanish?"; wordOptions(ES1[idx].es, n4, N_ES1, [](int i) { return String(ES1[i].es); }); }
      else if (lv == 2) { int box = srBox(d, SU_SPAN, 2, idx); L.pic = box >= 3 ? -1 : ES1[idx].pic; L.picStyle = box >= 2 ? 1 : 2; L.big = String(ES1[idx].en); L.prompt = "How do you say this in Spanish?"; wordOptions(ES1[idx].es, n4, N_ES1, [](int i) { return String(ES1[i].es); }); }
      else { L.prompt = "Which Spanish word means:"; L.big = "\"" + String(ES3[idx].en) + "\""; wordOptions(ES3[idx].es, n4, N_ES3, [](int i) { return String(ES3[i].es); }); }
      break;
    case SU_KIND:
      if (lv == 1) { L.kind = K_THUMBS; L.sceneA = idx; L.prompt = "Is this dragon being kind?"; L.nOpt = 2; L.ans = KS[idx].kind ? 0 : 1; }
      else if (lv == 2) { L.kind = K_PAIR; int bad = 8 + random(N_KS - 8); bool top = random(2); L.sceneA = top ? idx : bad; L.sceneB = top ? bad : idx; L.ans = top ? 0 : 1; L.nOpt = 2; L.prompt = "Which dragon is being kind?"; }
      else { L.prompt = KS3[idx].sit; L.nOpt = 3; L.opt[0] = KS3[idx].good; L.opt[1] = KS3[idx].bad1; L.opt[2] = KS3[idx].bad2; L.ans = 0; shuffleOpts(3); L.stack = true; }
      break;
  }
}
void newQuestion() {
  JsonObject d = activeDragon();
  L.kind = K_CHOICE; L.prompt = ""; L.big = ""; L.sub = ""; L.pic = -1; L.picStyle = 0; L.dots = L.dots2 = 0; L.dotOp = 0;
  L.nOpt = 0; L.guess = -1; L.chosen = -1; L.stack = false; L.sceneA = L.sceneB = -1; L.srIdx = -1; L.phase = 0;
  if (L.subj == SU_MATH) makeMath(); else makeItemQuestion(d);
  if (L.kind == K_CHOICE && !L.stack) { lcd.setFont(&fonts::FreeSerifBold9pt7b); for (int i = 0; i < L.nOpt; i++) if (lcd.textWidth(L.opt[i]) > (L.nOpt >= 3 ? 90 : 130)) L.stack = L.nOpt <= 3; }
  // now and then the dragon has a guess, and it's wrong: the kid sets it straight
  if (L.kind == K_CHOICE && L.qn > 0 && L.nOpt >= 2 && random(3) == 0) { do L.guess = random(L.nOpt); while (L.guess == L.ans); }
}
void startLesson(int subj) {
  JsonObject p = curPlayer(); JsonObject d = activeDragon(); if (d.isNull()) return;
  L = Lesson(); L.subj = subj; L.level = constrain(subjLevel(p, subj), 1, 3); L.step = subjStep(p, subj); L.title = SUBJ_NAMES[subj];
  long today = dayNum(); L.bonus = (long)(d["tb"] | 0) != today;   // first lesson of the day: a come-back bonus
  newQuestion(); screen = S_LESSON;
}
/* ---------- drawing ---------- */
void drawDots(int n, int x0, int y0, int w) {   // dots in rows of five, easy to count
  int r = 8, gap = 22, perRow = 5, rows = (n + perRow - 1) / perRow;
  for (int i = 0; i < n; i++) { int row = i / perRow, col = i % perRow, inRow = min(perRow, n - row * perRow); int x = x0 + (w - (inRow - 1) * gap) / 2 + col * gap; int y = y0 + row * gap; lcd.fillCircle(x, y, r, RUBRIC); }
  (void)rows;
}
void drawScene(int s, int x, int y, bool boxed, uint16_t edge) {   // dragon, what it does, who to, how they feel
  if (boxed) { lcd.fillRoundRect(x, y, 296, 58, 6, PAPER); lcd.drawRoundRect(x, y, 296, 58, 6, edge); }
  drawPic(P_dragon, x + 8, y + 5, 0.75f); drawPic(KS[s].act, x + 76, y + 5, 0.75f); drawPic(KS[s].who, x + 144, y + 5, 0.75f);
  lcd.setFont(&fonts::FreeSerifBold12pt7b); lcd.setTextColor(MUTED); lcd.drawString("=", x + 200, y + 18);
  drawPic(KS[s].face, x + 230, y + 5, 0.75f);
}
void optBox(int i, int &x, int &y, int &w, int &h) {
  if (L.stack) { x = 14; w = W - 28; h = 30; y = 100 + i * 34; return; }
  if (L.nOpt == 4) { w = 140; h = 34; x = 16 + (i % 2) * 148; y = 140 + (i / 2) * 38; return; }
  w = L.nOpt == 2 ? 136 : 92; h = 46; x = L.nOpt == 2 ? 18 + i * 148 : 14 + i * 99; y = 144;
}
void drawLesson() {
  JsonObject d = activeDragon(); String nm = d["n"].as<String>();
  lcd.fillScreen(PAPER); lcd.drawRect(2, 2, W - 4, H - 4, INK);
  // top: subject, progress, quit
  lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(RUBRIC); lcd.drawString(L.title, 10, 12);
  for (int i = 0; i < QPER; i++) { int x = 160 + i * 18; if (i < L.qn) lcd.fillCircle(x, 20, 6, L.res[i] ? GOOD : RUBRIC); else lcd.drawCircle(x, 20, 6, i == L.qn ? INK : MUTED); }
  button(W - 44, 8, 36, 26, "X", MUTED); drawPlayTime();
  bool fb = L.phase == 2;
  int y = 32;
  if (L.kind == K_LETTERS) {
    lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED); int yy = 34; for (auto &l : wrap("A word that means: " + L.sub, W - 24)) { lcd.drawString(l, 12, yy); yy += 17; }
    String shown = "";
    for (int i = 0; i < (int)L.word.length(); i++) { if (i) shown += " "; shown += (L.phase == 1 || fb || i < L.letterPos) ? String(L.word[i]) : String("_"); }
    bigText(shown, W / 2, 98, W - 24, 34, INK);
    lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED);
    if (L.phase == 1) centerText("Look closely! Then the word hides.", W / 2, 140);
    else if (!fb) {
      centerText(fit("Teach " + nm + " the next letter:", W - 16), W / 2, 130);
      for (int i = 0; i < 3; i++) { int bx = 30 + i * 92; lcd.fillRoundRect(bx, 154, 76, 50, 6, PAPER2); lcd.drawRoundRect(bx, 154, 76, 50, 6, INK); bigText(String(L.letterOpt[i]), bx + 38, 179, 66, 40, INK); }
    }
  } else if (L.kind == K_THUMBS) {
    lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(INK); centerText(L.prompt, W / 2, 34);
    drawScene(L.sceneA, 12, 56, true, INK);
    lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED); centerText(KS[L.sceneA].cap, W / 2, 120);
    for (int i = 0; i < 2; i++) {
      int bx = 40 + i * 140; uint16_t edge = INK;
      if (fb) edge = i == L.ans ? GOOD : (i == L.chosen ? RUBRIC : MUTED);
      lcd.fillRoundRect(bx, 140, 100, 72, 8, PAPER); lcd.drawRoundRect(bx, 140, 100, 72, 8, edge);
      if (fb && (i == L.ans || i == L.chosen)) for (int k = 1; k < 4; k++) lcd.drawRoundRect(bx - k, 140 - k, 100 + 2 * k, 72 + 2 * k, 8 + k, edge);
      drawPic(i == 0 ? P_p1 : P_m1, bx + 18, 144);
    }
  } else if (L.kind == K_PAIR) {
    lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(INK); centerText(L.prompt, W / 2, 34);
    for (int i = 0; i < 2; i++) {
      int s = i == 0 ? L.sceneA : L.sceneB, by = 50 + i * 80;
      uint16_t edge = fb ? (i == L.ans ? GOOD : (i == L.chosen ? RUBRIC : MUTED)) : INK;
      drawScene(s, 12, by, true, edge); if (fb) { lcd.drawRoundRect(11, by - 1, 298, 60, 7, edge); lcd.drawRoundRect(10, by - 2, 300, 62, 8, edge); }
      lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED); centerText(KS[s].cap, W / 2, by + 60);
    }
  } else {
    // the question
    lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(INK);
    if (L.subj == SU_KIND) { int yy = 36; for (auto &l : wrap(L.prompt, W - 24)) { lcd.drawString(l, 12, yy); yy += 18; } lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED); lcd.drawString("What should " + nm + " do?", 12, yy + 2); }
    else {
      centerText(L.prompt, W / 2, y + 2);
      int cy = 56;
      if (L.dots) {
        if (L.dots2) { drawDots(L.dots, 10, 74, 130); drawDots(L.dots2, 180, 74, 130); lcd.setFont(&fonts::FreeSerifBold12pt7b); lcd.setTextColor(INK); centerText(String(L.dotOp), W / 2, 64); }
        else drawDots(L.dots, 10, 66, W - 20);
      } else if (L.pic >= 0 && L.big.length()) {   // a picture beside a word (Spanish level 2, spelling level 1)
        float sc = L.picStyle == 2 ? 0.8f : 1.0f; int px = 36;
        drawPic(L.pic, px, cy, sc); if (L.picStyle == 1) { fadeBox(px, cy, 64, 64); fadeBox(px, cy, 64, 64); }
        bigText(L.big, 200, cy + 32, 190, 34, INK);
      } else if (L.pic >= 0) drawPic(L.pic, W / 2 - 32, cy - 6);
      else if (L.big.length()) {
        lcd.setFont(&fonts::FreeSansBold12pt7b);
        if (lcd.textWidth(L.big) <= W - 30) bigText(L.big, W / 2, cy + 28, W - 30, 34, INK);   // short: as big as it fits
        else { lcd.setFont(&fonts::FreeSerifBold12pt7b); lcd.setTextColor(INK); int yy = cy + 6; for (auto &l : wrap(L.big, W - 30)) { centerText(l, W / 2, yy); yy += 24; } }
      }
    }
    // the dragon's guess
    if (L.guess >= 0 && !fb) {
      lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(QUEST);
      String g = nm + " guesses \"" + L.opt[L.guess] + "\". Is that right?"; if (lcd.textWidth(g) > W - 16) g = "It guesses \"" + L.opt[L.guess] + "\". Is that right?";
      centerText(fit(g, W - 16), W / 2, L.stack ? 206 : 122);
    }
    // one size for all the answers, as big as the longest one allows
    const lgfx::IFont *optFont = nullptr; int smallest = 99;
    static const lgfx::IFont *SIZES[] = { &fonts::FreeSansBold24pt7b, &fonts::FreeSansBold18pt7b, &fonts::FreeSansBold12pt7b, &fonts::FreeSansBold9pt7b };
    for (int i = 0; i < L.nOpt && !L.stack; i++) { int bx, by, bw, bh; optBox(i, bx, by, bw, bh); const lgfx::IFont *f = bestFont(L.opt[i], bw - 10, bh - 10); for (int k = 0; k < 4; k++) if (SIZES[k] == f && k < 99) { if (smallest == 99 || k > smallest) smallest = k; } }
    if (smallest != 99) optFont = SIZES[smallest];
    for (int i = 0; i < L.nOpt; i++) {
      int bx, by, bw, bh; optBox(i, bx, by, bw, bh);
      uint16_t col = INK; bool fill = false;
      if (fb && i == L.ans) { col = GOOD; fill = true; } else if (fb && i == L.chosen) { col = RUBRIC; fill = true; } else if (fb) col = MUTED;
      if (fill) lcd.fillRoundRect(bx, by, bw, bh, 4, col); else { lcd.fillRoundRect(bx, by, bw, bh, 4, PAPER2); lcd.drawRoundRect(bx, by, bw, bh, 4, col); }
      if (!fb && i == L.guess) { lcd.drawRoundRect(bx - 2, by - 2, bw + 4, bh + 4, 6, QUEST); lcd.drawRoundRect(bx - 3, by - 3, bw + 6, bh + 6, 7, QUEST); }
      if (L.stack) { lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(fill ? PAPER : col); lcd.setTextDatum(middle_center); lcd.drawString(fit(L.opt[i], bw - 8), bx + bw / 2, by + bh / 2 + 1); lcd.setTextDatum(top_left); }
      else { lcd.setFont(optFont); lcd.setTextColor(fill ? PAPER : col); lcd.setTextDatum(middle_center); lcd.drawString(L.opt[i], bx + bw / 2, by + bh / 2 + 1); lcd.setTextDatum(top_left); }
    }
  }
  if (fb) {   // how it went
    int fy = L.kind == K_THUMBS ? 216 : L.kind == K_PAIR ? 32 : L.kind == K_LETTERS ? 150 : (L.stack ? 206 : 200);
    lcd.fillRect(8, fy - 2, W - 16, 20, PAPER);
    lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(L.lastRight ? GOOD : RUBRIC);
    auto pick = [&](const String &a, const String &b) { return lcd.textWidth(a) <= W - 20 ? a : b; };
    String m = L.lastRight ? (L.guess >= 0 ? pick("Yes! You set " + nm + " straight.", "Yes! You set it straight.") : pick("Yes! " + nm + " learned it.", "Yes! It learned that.")) : pick("Not quite. " + nm + " will remember the green one.", "Not quite. The green one is right.");
    if (L.kind == K_LETTERS) m = L.lastRight ? pick("Yes! " + nm + " spelled it!", "Yes! Spelled it!") : pick(nm + " will practice that word again.", "It will practice that word again.");
    centerText(fit(m, W - 20), W / 2, fy);
  }
}
void drawResult() {
  JsonObject d = activeDragon(); String nm = d["n"].as<String>();
  frame();
  drawPic(L.right == QPER ? P_trophy : P_star2, W / 2 - 32, 14);
  lcd.setFont(&fonts::FreeSerifBold12pt7b); lcd.setTextColor(RUBRIC);
  String t = nm + " learned " + String(L.right) + " of " + String(QPER) + "!"; if (lcd.textWidth(t) > W - 30) t = "Learned " + String(L.right) + " of " + String(QPER) + "!";
  centerText(t, W / 2, 84);
  lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(INK);
  int y = 112;
  std::vector<String> lines; lines.push_back("+" + String(L.xp) + " bond points");
  for (auto &m : careMsg) lines.push_back(m);
  for (auto &l : lines) for (auto &w : wrap(l, W - 40)) { if (y > 160) break; centerText(w, W / 2, y); y += 16; }
  button(30, 180, 120, 36, "Again", RUBRIC, true); button(170, 180, 120, 36, "Done", INK);
}
void finishLesson() {
  JsonObject d = activeDragon(), p = curPlayer(); careMsg.clear();
  int xp = L.right * 5 + 5 + (L.bonus ? 10 : 0);                // teaching is the best way to build a bond
  L.xp = xp; gainXp(d, xp);                                     // (level-ups and new powers are said first)
  if (L.bonus) { say("Includes +10 for teaching today. Welcome back!"); d["tb"] = dayNum(); }
  else say("Come back tomorrow for a bonus!");
  if (L.subj == SU_MATH) d["mq"] = (int)(d["mq"] | 0) + L.right;
  d["e"] = (int)d["e"] - 10; d["f"] = (int)d["f"] - 5; d["hp"] = (int)d["hp"] + 10; clampStats(d);
  // keep it about 5 out of 6
  if (L.right == QPER) setSubjStep(p, L.subj, L.step + 1); else if (L.right <= 3) setSubjStep(p, L.subj, L.step - 1);
  lairDirty = true; screen = S_RESULT;
}
void answer(int i) {
  if (L.phase != 0) return;
  JsonObject d = activeDragon();
  if (L.kind == K_LETTERS) {
    bool ok = i == L.letterAns; if (!ok) L.letterMiss = true;
    L.letterPos++;
    if (L.letterPos < (int)L.word.length()) {
      if (!ok) { lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(RUBRIC); centerText("It's \"" + String(L.word[L.letterPos - 1]) + "\"", W / 2, 120); delay(900); }
      makeLetters(); needRedraw = true; return;
    }
    L.lastRight = !L.letterMiss;
  } else { L.chosen = i; L.lastRight = i == L.ans; }
  L.res[L.qn] = L.lastRight; if (L.lastRight) L.right++;
  if (L.srIdx >= 0) { srGrade(d, L.subj, L.level, L.srIdx, L.lastRight); if (!L.lastRight) L.missed.push_back(L.srIdx); }
  L.phase = 2; L.phaseT = millis(); needRedraw = true;
}
void nextQuestion() { L.qn++; if (L.qn >= QPER) finishLesson(); else newQuestion(); needRedraw = true; }
void lessonTap(int x, int y) {
  if (inBox(x, y, W - 54, 0, 54, 40)) { screen = S_BASE; careMsg.clear(); return; }
  if (L.phase == 2) { nextQuestion(); return; }
  if (L.phase == 1) { L.phase = 0; return; }
  if (L.kind == K_LETTERS) { for (int i = 0; i < 3; i++) if (inBox(x, y, 26 + i * 92, 150, 84, 58)) { answer(i); return; } return; }
  if (L.kind == K_THUMBS) { for (int i = 0; i < 2; i++) if (inBox(x, y, 36 + i * 140, 136, 108, 80)) { answer(i); return; } return; }
  if (L.kind == K_PAIR) { for (int i = 0; i < 2; i++) if (inBox(x, y, 12, 48 + i * 80, 296, 78)) { answer(i); return; } return; }
  for (int i = 0; i < L.nOpt; i++) { int bx, by, bw, bh; optBox(i, bx, by, bw, bh); if (inBox(x, y, bx - 2, by - 2, bw + 4, bh + 4)) { answer(i); return; } }
}
void lessonTick() {   // called from loop: move on after showing how it went, and hide the spelling word
  if (screen != S_LESSON) return;
  if (L.phase == 1 && millis() - L.phaseT > 2600) { L.phase = 0; needRedraw = true; }
  if (L.phase == 2 && millis() - L.phaseT > (L.lastRight ? 1800UL : 3200UL)) nextQuestion();
}

/* ============================================================ games
   Bounce and Fly draw into an off-screen picture each frame (no flicker); both run until
   the game ends, and keep answering the web page meanwhile. Gates and Garden are normal screens. */
String who(JsonObject d) { String nm = d["n"].as<String>(); lcd.setFont(&fonts::FreeSerif9pt7b); return lcd.textWidth(nm) <= 100 ? nm : String("It"); }   // short name for messages
/* The games draw each frame in strips, 40 rows at a time, through one small off-screen picture.
   That needs about 25 KB instead of a whole-screen picture, which there often isn't room for. */
const int BAND = 40;
LGFX_Sprite *makeBand() {
  LGFX_Sprite *b = new LGFX_Sprite(&lcd); b->setColorDepth(16);
  if (!b->createSprite(W, BAND)) { b->setColorDepth(8); if (!b->createSprite(W, BAND)) { delete b; return nullptr; } }
  return b;
}
void hud(LGFX_Sprite &b, int oy, const String &left) {   // the top bar: score and the X to quit
  if (oy != 0) return;
  b.fillRect(0, 0, W, 34, PAPER); b.drawFastHLine(0, 34, W, INK);
  b.setFont(&fonts::FreeSerifBold9pt7b); b.setTextColor(INK); b.setTextDatum(top_left); b.drawString(left, 10, 10);
  b.fillRoundRect(W - 44, 6, 36, 24, 4, PAPER2); b.drawRoundRect(W - 44, 6, 36, 24, 4, MUTED); b.setTextColor(MUTED); b.drawString("X", W - 31, 10);
  JsonObject p = curPlayer();
  if (hasTimer(p)) { b.setFont(&fonts::FreeSerifItalic9pt7b); if (playLeft(p) <= 300) b.setTextColor(RUBRIC); b.setTextDatum(top_right); b.drawString(leftText(p), W - 50, 10); b.setTextDatum(top_left); }
}
bool quitTap(int x, int y) { return inBox(x, y, W - 56, 0, 56, 40); }
void gameOver(JsonObject d, const String &what, int want, int energy) {
  careMsg.clear(); say(what);
  int got = gameXp(d, want);
  d["e"] = (int)d["e"] - energy; d["hp"] = (int)d["hp"] + 10; clampStats(d); lairDirty = true;
  if (got) say("+" + String(got) + " bond points.");
  else if (want > 0) say("It had fun! Games have given all their bond points for today. Teaching gives the most.");
  else say("It had fun! Play again to earn bond points.");
  upNote = ""; if (playOut(curPlayer())) for (auto &m : careMsg) upNote += m + " ";   // shown on the "time's up" screen
  screen = S_BASE; needRedraw = true; waitRelease();
  lastTouch = lastActivity = millis();   // a long game isn't being away: don't rest or lock right after it
}
void runBounce() {
  JsonObject d = activeDragon();
  LGFX_Sprite *bp = makeBand();
  if (!bp) { careMsg.clear(); say("Not enough memory for this game right now. Try restarting the lair."); screen = S_BASE; return; }
  LGFX_Sprite &b = *bp;
  float bx = W / 2, by = 80, vx = 2.0, vy = 2.2; int px = W / 2 - 34, hits = 0, lives = 3; const int PW = 68, PY = 206;
  bool started = false; unsigned long last = millis();
  while (true) {
    server.handleClient(); playTick(false); if (playOut(curPlayer())) break;
    int x, y; bool down = touchPoint(x, y);
    if (down && quitTap(x, y)) break;
    if (down && y > 100) { px = constrain(x - PW / 2, 6, W - PW - 6); started = true; }   // drag anywhere in the bottom half
    if (started) {
      bx += vx; by += vy;
      if (bx < 12 || bx > W - 12) { vx = -vx; bx = constrain(bx, 12.0f, (float)W - 12); }
      if (by < 42) { vy = fabsf(vy); }
      if (vy > 0 && by >= PY - 7 && by <= PY + 5 && bx >= px - 5 && bx <= px + PW + 5) {
        vy = -fabsf(vy) - 0.1f; vx += (bx - (px + PW / 2)) / 20.0f; vx = constrain(vx, -4.5f, 4.5f); hits++;
      }
      if (by > H + 10) { lives--; if (!lives) break; bx = W / 2; by = 80; vx = random(2) ? 2.0 : -2.0; vy = 2.2; started = false; }
    }
    for (int oy = 0; oy < H; oy += BAND) {
      b.fillScreen(PAPER); b.drawRect(2, 2 - oy, W - 4, H - 4, INK);
      hud(b, oy, "Bounces: " + String(hits));
      if (oy == 0) for (int i = 0; i < lives; i++) b.fillCircle(170 + i * 16, 18, 5, RUBRIC);
      b.fillCircle(bx, by - oy, 7, RUBRIC); b.fillRoundRect(px, PY - oy, PW, 10, 4, QUEST);
      if (!started) { b.setFont(&fonts::FreeSerifItalic9pt7b); b.setTextColor(MUTED); b.setTextDatum(top_center); b.drawString("Touch the bottom half and slide", W / 2, 130 - oy); b.setTextDatum(top_left); }
      b.pushSprite(0, oy);
    }
    while (millis() - last < 30) delay(1); last = millis();
  }
  b.deleteSprite(); delete bp;
  gameOver(d, who(d) + " bounced the ball " + String(hits) + (hits == 1 ? " time!" : " times!"), hits / 2, 8);
}
void runFly() {
  JsonObject d = activeDragon();
  LGFX_Sprite *bp = makeBand();
  if (!bp) { careMsg.clear(); say("Not enough memory for this game right now. Try restarting the lair."); screen = S_BASE; return; }
  LGFX_Sprite &b = *bp;
  uint32_t sky = b.color888(170, 210, 250), rock = b.color888(146, 109, 73);
  LGFX_Sprite dr(&lcd); dr.setColorDepth(16); dr.createSprite(32, 32); dr.fillScreen(PAPER); dr.drawPng(PICS[P_dragon].d, PICS[P_dragon].n, 0, 0, 0, 0, 0, 0, 0.5f, 0.5f);
  float dy = 110, vy = 0; const int DX = 60; float cx[3]; int gapY[3]; const int GAP = 92, CW = 34; int score = 0; bool started = false, wasDown = false;
  for (int i = 0; i < 3; i++) { cx[i] = W + i * 120; gapY[i] = random(56, H - 40 - GAP); }
  unsigned long last = millis();
  while (true) {
    server.handleClient(); playTick(false); if (playOut(curPlayer())) break;
    int x, y; bool down = touchPoint(x, y);
    if (down && quitTap(x, y)) break;
    if (down && !wasDown) { vy = -4.2f; started = true; }   // each tap: a flap
    wasDown = down;
    if (started) {
      vy += 0.3f; dy += vy;
      for (int i = 0; i < 3; i++) {
        float before = cx[i]; cx[i] -= 2.6f;
        if (before + CW >= DX && cx[i] + CW < DX) score++;
        if (cx[i] < -CW) { cx[i] += 360; gapY[i] = random(56, H - 40 - GAP); }
      }
      bool hit = dy < 36 || dy > H - 30;
      for (int i = 0; i < 3; i++) if (DX + 26 > cx[i] && DX + 6 < cx[i] + CW && (dy + 6 < gapY[i] || dy + 26 > gapY[i] + GAP)) hit = true;
      if (hit) break;
    }
    for (int oy = 0; oy < H; oy += BAND) {
      b.fillScreen(sky);
      for (int i = 0; i < 3; i++) {
        b.fillRect(cx[i], 35 - oy, CW, gapY[i] - 35, rock); b.drawRect(cx[i], 35 - oy, CW, gapY[i] - 35, INK);
        b.fillRect(cx[i], gapY[i] + GAP - oy, CW, H - gapY[i] - GAP, rock); b.drawRect(cx[i], gapY[i] + GAP - oy, CW, H - gapY[i] - GAP, INK);
      }
      dr.pushSprite(&b, DX, (int)dy - oy, PAPER);
      hud(b, oy, "Cliffs passed: " + String(score));
      b.drawRect(0, -oy, W, H, INK);
      if (!started) { b.setFont(&fonts::FreeSerifItalic9pt7b); b.setTextColor(INK); b.setTextDatum(top_center); b.drawString("Tap to flap!", W / 2, 150 - oy); b.setTextDatum(top_left); }
      b.pushSprite(0, oy);
    }
    while (millis() - last < 30) delay(1); last = millis();
  }
  dr.deleteSprite(); b.deleteSprite(); delete bp;
  gameOver(d, who(d) + " flew past " + String(score) + (score == 1 ? " cliff!" : " cliffs!"), score, 8);
}
/* ---------- number gates: pick a gate in each row, finish above the goal ---------- */
struct Gates { int start, goal, cur, row, rows; char op[6][2]; int val[6][2]; bool done; String note; } G;
long applyOp(long v, char op, int k) { return op == '+' ? v + k : op == '-' ? v - k : op == 'x' ? v * k : v / k; }
void newGates() {
  int lv = constrain(subjLevel(curPlayer(), SU_MATH), 1, 3); if (!lv) lv = 1;
  G.rows = 5; G.row = 0; G.done = false; G.note = "";
  G.start = lv == 1 ? random(1, 6) : lv == 2 ? random(2, 12) : random(5, 25); G.cur = G.start;
  std::vector<long> reach = { G.start };
  for (int r = 0; r < G.rows; r++) {
    long mn = reach[0]; bool allEven = true, all3 = true; for (long v : reach) { mn = min(mn, v); if (v % 2) allEven = false; if (v % 3) all3 = false; }
    for (int s = 0; s < 2; s++) {
      char op; int k;
      for (int tries = 0; ; tries++) {
        int pick = random(lv == 1 ? 3 : 5);
        if (pick == 0) { op = '+'; k = random(1, lv == 1 ? 6 : 13); }
        else if (pick == 1) { op = 'x'; k = lv == 1 ? 2 : random(2, 4); }
        else if (pick == 2) { op = '-'; k = random(1, lv == 1 ? 4 : 9); if (mn - k < 0) continue; }
        else if (pick == 3) { op = '/'; k = allEven ? 2 : (all3 ? 3 : 0); if (!k) continue; }   // only when it divides evenly
        else { op = '+'; k = random(5, 20); }
        if (s == 1 && op == G.op[r][0] && k == G.val[r][0] && tries < 20) continue;
        break;
      }
      G.op[r][s] = op; G.val[r][s] = k;
    }
    std::vector<long> nx; for (long v : reach) for (int s = 0; s < 2; s++) nx.push_back(min(9999L, applyOp(v, G.op[r][s], G.val[r][s])));
    reach = nx;
  }
  long best = reach[0], worst = reach[0]; for (long v : reach) { best = max(best, v); worst = min(worst, v); }
  G.goal = worst + (best - worst) * 2 / 3; if (G.goal >= best) G.goal = best - 1;   // always winnable, but you have to think
}
void drawGates() {
  JsonObject d = activeDragon(); String nm = d["n"].as<String>();
  frame();
  lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(QUEST); lcd.drawString("Number gates", 14, 12);
  button(W - 46, 10, 36, 28, "X", MUTED); drawPlayTime();
  lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(INK); lcd.drawString("Finish with more than " + String(G.goal) + "!", 14, 36);
  drawPic(P_dragon, 18, 62, 0.75f);
  lcd.setFont(&fonts::FreeSerifBold12pt7b); lcd.setTextColor(RUBRIC); lcd.drawString(String(G.cur), 74, 78);
  lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED);
  if (!G.done) {
    lcd.drawString(fit(nm, 110) + "   gate " + String(G.row + 1) + " of " + String(G.rows), 74, 104);
    for (int s = 0; s < 2; s++) {
      int bx = 30 + s * 140; char lab[12]; char o = G.op[G.row][s]; snprintf(lab, sizeof lab, "%c %d", o == '/' ? '/' : o, G.val[G.row][s]);
      lcd.fillRoundRect(bx, 128, 120, 80, 10, PAPER2); lcd.drawRoundRect(bx, 128, 120, 80, 10, INK); lcd.drawRoundRect(bx + 3, 131, 114, 74, 8, INK);
      lcd.setFont(&fonts::FreeSerifBold12pt7b); lcd.setTextColor(INK); lcd.setTextDatum(middle_center); lcd.drawString(lab, bx + 60, 168); lcd.setTextDatum(top_left);
    }
    // the rows still to come, small
    lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(MUTED);
    String next = ""; for (int r = G.row + 1; r < G.rows; r++) { next += String(G.op[r][0]) + String(G.val[r][0]) + " or " + String(G.op[r][1]) + String(G.val[r][1]); if (r < G.rows - 1) next += ",  "; }
    if (next.length()) lcd.drawString(fit("Then: " + next, W - 28), 14, 214);
  } else {
    lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(G.cur > G.goal ? GOOD : RUBRIC);
    int y = 112; for (auto &l : wrap(G.note, W - 30)) { lcd.drawString(l, 14, y); y += 18; }
    button(30, 180, 120, 36, "Again", QUEST, true); button(170, 180, 120, 36, "Done", INK);
  }
}
void gatesTap(int x, int y) {
  JsonObject d = activeDragon(); String nm = d["n"].as<String>();
  if (inBox(x, y, W - 54, 0, 54, 44)) { screen = S_BASE; careMsg.clear(); return; }
  if (G.done) {
    if (inBox(x, y, 26, 176, 128, 44)) { careMsg.clear(); if (tooTired(d, "play")) { screen = S_BASE; return; } newGates(); }
    else if (inBox(x, y, 166, 176, 128, 44)) { screen = S_BASE; }
    return;
  }
  for (int s = 0; s < 2; s++) if (inBox(x, y, 30 + s * 140, 128, 120, 80)) {
    G.cur = min(9999L, applyOp(G.cur, G.op[G.row][s], G.val[G.row][s])); G.row++;
    if (G.row >= G.rows) {
      G.done = true; bool win = G.cur > G.goal; careMsg.clear();
      int got = win ? 12 : 4; gainXp(d, got);                     // a thinking game: more than the other games
      d["e"] = (int)d["e"] - 6; d["hp"] = (int)d["hp"] + 8; clampStats(d); lairDirty = true;
      nm = who(d); G.note = (win ? nm + " finished with " + String(G.cur) + ", more than " + String(G.goal) + ". You did it!" : nm + " finished with " + String(G.cur) + ". So close! Try a different path.") + "  +" + String(got) + " bond points.";
      for (auto &m : careMsg) G.note += "  " + m;
    }
    return;
  }
}
/* ---------- garden: plant, water, wait, pick, and the dragon eats it ---------- */
const int CROP[] = { P_carrot, P_tomato, P_corn };
const char *CROP_NAME[] = { "carrots", "tomatoes", "corn" };
JsonArray gardenPlots() {
  JsonObject p = curPlayer(); JsonArray g = p["g"].as<JsonArray>();
  if (g.isNull() || g.size() != 3) { g = p["g"].to<JsonArray>(); for (int i = 0; i < 3; i++) { JsonArray a = g.add<JsonArray>(); a.add(0); a.add(0); a.add(false); } lairDirty = true; }
  return g;
}
bool growGarden() {   // a watered plant grows one step every 3 hours, then needs water again
  JsonArray g = gardenPlots(); long now = nowSec(); bool grew = false;
  for (JsonArray a : g) { int st = a[0]; if (st >= 1 && st < 3 && (bool)a[2] && now - (long)a[1] >= 3 * 3600) { a[0] = st + 1; a[1] = now; a[2] = false; lairDirty = true; grew = true; } }
  return grew;
}
String gardenNote;
void drawGarden() {
  growGarden(); JsonArray g = gardenPlots();
  frame(); lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(GOOD); lcd.drawString("The garden", 14, 12); drawPlayTime();
  for (int i = 0; i < 3; i++) {
    JsonArray a = g[i]; int st = a[0]; bool wet = a[2]; int x = 14 + i * 100;
    lcd.fillRoundRect(x, 36, 92, 132, 6, PAPER2); lcd.drawRoundRect(x, 36, 92, 132, 6, INK);
    lcd.fillRect(x + 6, 110, 80, 16, wet ? lcd.color565(92, 64, 40) : lcd.color565(150, 110, 70));
    int pic = st == 0 ? -1 : st == 1 ? P_chestnut : st == 2 ? P_seedling : CROP[i];
    if (pic >= 0) drawPic(pic, x + 14, 44);
    lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED);
    const char *lab = st == 0 ? "Tap to plant" : st == 3 ? "Ready! Tap to pick" : wet ? "Growing..." : "Tap to water";
    std::vector<String> ls = wrap(lab, 84); int yy = 130; for (auto &l : ls) { centerText(l, x + 46, yy); yy += 15; }
    if (st >= 1 && st < 3 && !wet) drawPic(P_droplet, x + 66, 40, 0.35f);
  }
  lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(INK);
  int y = 176; for (auto &l : wrap(gardenNote.length() ? gardenNote : String("Plant seeds, water them, and come back in a few hours."), W - 116)) { lcd.drawString(l, 14, y); y += 16; }
  button(W - 90, H - 44, 74, 30, "Back", INK);
}
void gardenTap(int x, int y) {
  if (inBox(x, y, W - 96, H - 52, 90, 48)) { screen = S_BASE; careMsg.clear(); return; }
  JsonObject d = activeDragon(); String nm = d["n"].as<String>(); JsonArray g = gardenPlots();
  for (int i = 0; i < 3; i++) if (inBox(x, y, 14 + i * 100, 36, 92, 132)) {
    JsonArray a = g[i]; int st = a[0];
    if (st == 0) { a[0] = 1; a[1] = (long)nowSec(); a[2] = false; gardenNote = "You planted " + String(CROP_NAME[i]) + " seeds. Now give them water!"; }
    else if (st == 3) {
      a[0] = 0; a[2] = false; careMsg.clear();
      d["f"] = (int)d["f"] + 25; d["hp"] = (int)d["hp"] + 5; clampStats(d);
      int got = gameXp(d, 6);
      gardenNote = nm + " munches the fresh " + String(CROP_NAME[i]) + ". Yum!" + (got ? " +" + String(got) + " bond points." : String(""));
    } else if (!(bool)a[2]) { a[2] = true; a[1] = (long)nowSec(); gardenNote = "Splash! Come back in about 3 hours to see them grow."; }
    else gardenNote = "These are watered and growing. Check back later!";
    lairDirty = true; return;
  }
}

/* ============================================================ drawing and taps */
void drawLevelUp() {
  frame();
  drawPic(P_sparkles, 14, 12, 0.5f); drawPic(P_sparkles, W - 46, 12, 0.5f); drawPic(P_sparkles, 14, H - 46, 0.5f); drawPic(P_sparkles, W - 46, H - 46, 0.5f);
  drawPic(P_trophy, W / 2 - 32, 16);
  lcd.setFont(&fonts::FreeSerifBold12pt7b); lcd.setTextColor(GOLD); centerText("LEVEL UP!", W / 2, 86);
  lcd.setTextColor(RUBRIC); String t = lvlUpName + " is now bond level " + String(lvlUpTo) + "!"; lcd.setFont(lcd.textWidth(t) > W - 30 ? &fonts::FreeSerifBold9pt7b : &fonts::FreeSerifBold12pt7b);
  int y = 114; for (auto &l : wrap(t, W - 30)) { centerText(l, W / 2, y); y += 22; }
  lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(QUEST);
  for (auto &l : wrap(lvlUpNews, W - 40)) { if (y > 176) break; centerText(l, W / 2, y); y += 18; }
  button(W / 2 - 60, 186, 120, 34, "Hooray!", GOLD, true);
  for (int k = 0; k < 3; k++) { ledSet(true, false, false); delay(90); ledSet(false, true, false); delay(90); ledSet(false, false, true); delay(90); }
  ledOff();
}
void timeUp() {   // play time just ran out, or they came back with none left
  if (screen == S_LESSON) {                       // keep the bond points for what was already taught
    upNote = ""; JsonObject d = activeDragon();
    if (L.right && !d.isNull()) { careMsg.clear(); gainXp(d, L.right * 5); upNote = "+" + String(L.right * 5) + " bond points for teaching."; lairDirty = true; }
  } else if (screen != S_BASE) upNote = "";       // (after a game, S_BASE: gameOver has written it)
  screen = S_TIMEUP;
}
void redraw() {
  if (playRunning()) { playDay(curPlayer()); if (playOut(curPlayer())) timeUp(); }
  if (lvlUpTo && screen != S_LEVELUP && screen != S_LESSON) { lvlReturn = screen; screen = S_LEVELUP; }
  if (screen != S_BASE) portraitId = -1;
  switch (screen) {
    case S_LEVELUP: drawLevelUp(); break;
    case S_HOME: drawHome(); break; case S_BASE: drawBase(); break; case S_GALLERY: drawGallery(); break; case S_INFO: drawInfo(); break;
    case S_SETTINGS: drawSettings(); break; case S_PIN: drawPin(); break; case S_PINOFFER: drawPinOffer(); break;
    case S_TEACH: drawTeachMenu(); break; case S_LESSON: drawLesson(); break; case S_RESULT: drawResult(); break;
    case S_GAMES: drawGamesMenu(); break; case S_GATES: drawGates(); break; case S_GARDEN: drawGarden(); break;
    case S_PARENT: drawParent(); break; case S_PARENTKID: drawParentKid(); break;
    case S_KIDTIME: drawKidTime(); break; case S_MINUTES: drawMinutes(); break; case S_TIMEUP: drawTimeUp(); break; default: break;
  }
  if (lairDirty) saveLair();
  needRedraw = false;
}
void startWifiPortal(bool force);
void handleTap(int x, int y) {
  JsonArray ps = players();
  int cx, cy; if (chipAt(cx, cy) && inBox(x, y, cx - 5, cy - 6, CHIP_W + 8, 37)) { openAddTime(); needRedraw = true; return; }
  switch (screen) {
    case S_LEVELUP: lvlUpTo = 0; screen = lvlReturn; break;
    case S_HOME: {
      if (inBox(x, y, W - 94, 194, 82, 40)) { screen = S_SETTINGS; break; }
      int n = ps.size();
      if (n > 6 && inBox(x, y, 12, 194, 72, 40)) { homePage++; break; }
      for (int i = 0; i < 6; i++) {
        int k = homePage * 6 + i; if (k >= n) break;
        int bx = 16 + (i % 2) * 146, by = 52 + (i / 2) * 50;
        if (inBox(x, y, bx, by, 140, 44) && ps[k]["d"].as<JsonArray>().size()) { curP = k; careMsg.clear(); upNote = ""; curD = activeIdx(); screen = S_BASE; }
      }
      break;
    }
    case S_BASE: {
      JsonObject d = activeDragon(); if (d.isNull()) { screen = S_HOME; break; }
      if (inBox(x, y, 6, 6, 164, 116)) { curD = activeIdx(); infoScroll = 0; infoFrom = S_BASE; screen = S_INFO; break; }
      for (int i = 0; i < 4; i++) if (inBox(x, y, 6 + i * 77, 124, 77, 31)) { if (guard(S_BASE)) doAction(i); break; }
      if (inBox(x, y, 6, 155, 77, 34)) { screen = S_HOME; unlockedP = -1; }
      else if (inBox(x, y, 83, 155, 77, 34)) { curD = activeIdx(); screen = S_GALLERY; }
      else if (inBox(x, y, 160, 155, 77, 34)) { if (guard(S_TEACH)) { careMsg.clear(); if (tooTired(d, "learn")) break; screen = S_TEACH; } }
      else if (inBox(x, y, 237, 155, 80, 34)) { if (guard(S_GAMES)) screen = S_GAMES; }
      break;
    }
    case S_GALLERY: {
      int n = kidDragons().size(); if (!n) { screen = S_HOME; break; }
      if (inBox(x, y, 0, 0, 76, 44)) { screen = S_BASE; careMsg.clear(); }
      else if (inBox(x, y, 0, H - 52, 54, 52)) curD = (curD + n - 1) % n;
      else if (inBox(x, y, W - 54, H - 52, 54, 52)) curD = (curD + 1) % n;
      else if (inBox(x, y, W - 126, H - 52, 74, 52)) { if (curD != activeIdx() && guard(S_GALLERY)) { setActive(curD); screen = S_BASE; } }
      else if (y > H - 52) { infoScroll = 0; infoFrom = S_GALLERY; screen = S_INFO; }
      else return;
      break;
    }
    case S_INFO:
      if (inBox(x, y, W - 54, 36, 48, 48)) infoScroll = max(0, infoScroll - 4);
      else if (inBox(x, y, W - 54, 126, 48, 48)) infoScroll = min(max(0, (int)infoLines.size() - 8), infoScroll + 4);
      else if (inBox(x, y, W - 74, H - 48, 70, 44)) screen = infoFrom;
      else if (inBox(x, y, 8, H - 48, 128, 44)) { if (guard(S_INFO)) { careMsg.clear(); say("Hold the Reset button for 2 seconds to reset this dragon."); infoScroll = 0; } }
      else return;
      break;
    case S_TEACH: {
      if (inBox(x, y, W - 90, 0, 90, 44)) { screen = S_BASE; break; }
      for (int r = 0; r < 5; r++) if (inBox(x, y, 12, 44 + r * 36, W - 24, 34)) { int s = teachRowSubject(r); if (s >= 0) startLesson(s); break; }
      break;
    }
    case S_LESSON: lessonTap(x, y); break;
    case S_RESULT:
      if (inBox(x, y, 26, 176, 128, 44)) { JsonObject d = activeDragon(); careMsg.clear(); if (tooTired(d, "learn more")) screen = S_BASE; else startLesson(L.subj); }
      else if (inBox(x, y, 166, 176, 128, 44)) screen = S_BASE;
      break;
    case S_GAMES: {
      if (inBox(x, y, W - 90, 0, 90, 44)) { screen = S_BASE; break; }
      JsonObject d = activeDragon();
      for (int i = 0; i < 4; i++) if (inBox(x, y, 12, 44 + i * 44, W - 24, 42)) {
        careMsg.clear();
        if (i == 3) { gardenNote = ""; screen = S_GARDEN; break; }
        if (tooTired(d, "play")) { screen = S_BASE; break; }
        waitRelease();
        if (i == 0) runBounce(); else if (i == 1) { newGates(); screen = S_GATES; } else runFly();
        break;
      }
      break;
    }
    case S_GATES: gatesTap(x, y); break;
    case S_GARDEN: gardenTap(x, y); break;
    case S_PINOFFER:
      if (inBox(x, y, 14, 160, 140, 34)) { pinStep = 1; pinEntry = ""; pinNote = ""; screen = S_PIN; }
      else if (inBox(x, y, 166, 160, 140, 34)) { curPlayer()["nopin"] = true; lairDirty = true; screen = afterPin; }
      break;
    case S_PIN: {
      const char *keys[] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "Clr", "0", "<" };
      for (int i = 0; i < 12; i++) if (inBox(x, y, 148 + (i % 3) * 56, 14 + (i / 3) * 50, 52, 44)) { pinKey(keys[i]); break; }
      if (inBox(x, y, 0, H - 44, 110, 40)) screen = pinBack;
      break;
    }
    case S_SETTINGS:
      if (inBox(x, y, 14, 124, 140, 30)) { startWifiPortal(true); }
      else if (inBox(x, y, 166, 124, 140, 30)) { runCalibration(); }
      else if (inBox(x, y, 14, 160, 292, 30)) { if (parentOK) screen = S_PARENT; else openParent(); }
      else if (inBox(x, y, 0, H - 52, 96, 48)) { screen = S_HOME; parentOK = false; }
      break;
    case S_PARENT:
      if (inBox(x, y, 0, H - 52, 96, 48)) { screen = S_SETTINGS; break; }
      if (ps.size() > 6 && inBox(x, y, W - 94, H - 52, 94, 48)) { parentPage++; break; }
      for (int i = 0; i < 6 && parentPage * 6 + i < (int)ps.size(); i++) if (inBox(x, y, 14 + (i % 2) * 150, 66 + (i / 2) * 40, 142, 34)) { parentP = parentPage * 6 + i; screen = S_PARENTKID; }
      break;
    case S_PARENTKID: {
      if (inBox(x, y, W - 90, 0, 90, 44)) { screen = S_PARENT; break; }
      if (inBox(x, y, 8, 198, W - 16, 38)) { screen = S_KIDTIME; break; }
      JsonObject p = ps[parentP];
      for (int s = 0; s < NSUBJ; s++) for (int v = 0; v < 4; v++) if (inBox(x, y, 112 + v * 50, 47 + s * 30, 48, 29)) { if (subjLevel(p, s) != v) { setSubjLevel(p, s, v); setSubjStep(p, s, 0); } }
      break;
    }
    case S_KIDTIME: {
      if (inBox(x, y, W - 90, 0, 90, 44)) { screen = S_PARENTKID; break; }
      JsonObject p = ps[parentP]; int go = -1;
      if (!hasTimer(p)) { if (inBox(x, y, 10, 88, W - 20, 44)) go = 1; }
      else if (inBox(x, y, 190, 48, 122, 42)) go = 1;
      else if (inBox(x, y, 190, 92, 122, 42)) go = 0;
      else if (inBox(x, y, 190, 136, 122, 42)) { p.remove("pt"); p.remove("pl"); p.remove("pd"); lairDirty = true; }
      if (go >= 0) { openMinutes(parentP, go, S_KIDTIME); screen = S_MINUTES; }
      break;
    }
    case S_MINUTES: {
      const char *keys[] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "Clr", "0", "<" };
      for (int i = 0; i < 12; i++) if (inBox(x, y, 148 + (i % 3) * 56, 14 + (i / 3) * 50, 52, 44)) { minutesKey(keys[i]); break; }
      if (inBox(x, y, 6, H - 82, 134, 38)) minutesOk();
      else if (inBox(x, y, 0, H - 44, 110, 40)) minutesDone();
      break;
    }
    case S_TIMEUP:
      if (inBox(x, y, 8, 178, 130, 52)) { screen = S_HOME; unlockedP = -1; }
      else if (inBox(x, y, 142, 178, 170, 52)) openAddTime();
      break;
    default: break;
  }
  needRedraw = true;
}

/* ============================================================ Wi-Fi */
WiFiManager wm;
WiFiManagerParameter tzParam("tz", "Time zone (POSIX). Mountain: MST7MDT,M3.2.0,M11.1.0  Eastern: EST5EDT,M3.2.0,M11.1.0", "", 64);
bool webUp = false, mdnsUp = false;

/* ---------- saved networks ---------- */
const size_t MAX_NETS = 10;
void saveNets() {
  JsonDocument j; JsonArray a = j.to<JsonArray>();
  for (auto &n : nets) { JsonObject o = a.add<JsonObject>(); o["s"] = n.ssid; o["p"] = n.pass; }
  String t; serializeJson(j, t); prefs.putString("nets", t);
}
void loadNets() {
  nets.clear();
  if (prefs.isKey("nets")) {
    JsonDocument j; deserializeJson(j, prefs.getString("nets", "[]"));
    for (JsonObject o : j.as<JsonArray>()) nets.push_back({ o["s"].as<String>(), o["p"].as<String>() });
    return;
  }
  // first start of this version: bring over the one network that earlier versions kept
  String s = wm.getWiFiSSID(true), p = wm.getWiFiPass(true);
  if (s.length()) { nets.push_back({ s, p }); saveNets(); }
}
void rememberNet(const String &ssid, const String &pass) {   // only called once a network has worked
  if (!ssid.length() || (nets.size() && nets[0].ssid == ssid && nets[0].pass == pass)) return;
  for (size_t i = 0; i < nets.size(); i++) if (nets[i].ssid == ssid) { nets.erase(nets.begin() + i); break; }
  nets.insert(nets.begin(), { ssid, pass });
  if (nets.size() > MAX_NETS) nets.resize(MAX_NETS);
  saveNets();
}

/* ---------- finding a saved network: look around, then try the ones in range, strongest first ----------
   Runs a little at a time from loop(), so the lair stays usable while it looks. */
enum { WF_WAIT, WF_SCAN, WF_JOIN };
int wfState = WF_WAIT, wfRounds = 0;   // rounds: how many times it has looked without getting on
unsigned long wfAt = 0;                // WAIT: when the wait began. JOIN: when this try began
unsigned long wfWait = 0;
std::vector<Net> wfQueue;
void wifiLookIn(unsigned long ms) { wfState = WF_WAIT; wfAt = millis(); wfWait = ms; wfQueue.clear(); }
void wifiChanged() { if (!sleeping && (screen == S_SETTINGS || screen == S_HOME)) needRedraw = true; }
void wifiUp() {
  wifiOK = true; wfRounds = 0; wifiLookIn(0);
  rememberNet(WiFi.SSID(), WiFi.psk());
  configTzTime(tzString.c_str(), "pool.ntp.org", "time.nist.gov");
  if (mdnsUp) MDNS.end();
  mdnsUp = MDNS.begin("dragonlair"); if (mdnsUp) MDNS.addService("http", "tcp", 80);
  wifiChanged();
}
void wifiTryNext() {
  if (wfQueue.empty()) { bool tried = wfState == WF_JOIN; WiFi.disconnect(); wfRounds++; wifiLookIn(!tried && wfRounds < 15 ? 20000 : 60000); return; }
  Net n = wfQueue.front(); wfQueue.erase(wfQueue.begin());
  WiFi.disconnect();
  WiFi.begin(n.ssid.c_str(), n.pass.length() ? n.pass.c_str() : nullptr);
  wfState = WF_JOIN; wfAt = millis();
}
void wifiTick() {
  if (WiFi.status() == WL_CONNECTED) { if (!wifiOK) wifiUp(); return; }
  if (wifiOK) { wifiOK = false; wifiLookIn(3000); wifiChanged(); }   // just lost it
  if (nets.empty()) return;
  if (wfState == WF_WAIT) {
    if (millis() - wfAt < wfWait) return;
    WiFi.scanNetworks(true, true); wfState = WF_SCAN;
  } else if (wfState == WF_SCAN) {
    int n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING) return;
    if (n < 0) { wfRounds++; wifiLookIn(5000); return; }
    std::vector<std::pair<int, size_t>> seen; bool hidden = false;   // signal, which saved network
    for (int i = 0; i < n; i++) {
      String s = WiFi.SSID(i); if (!s.length()) { hidden = true; continue; }
      for (size_t k = 0; k < nets.size(); k++) if (nets[k].ssid == s) {
        bool have = false; for (auto &e : seen) if (e.second == k) { have = true; e.first = std::max(e.first, (int)WiFi.RSSI(i)); }
        if (!have) seen.push_back({ (int)WiFi.RSSI(i), k });
      }
    }
    WiFi.scanDelete();
    std::sort(seen.begin(), seen.end(), [](const std::pair<int, size_t> &a, const std::pair<int, size_t> &b) { return a.first > b.first; });
    wfQueue.clear(); for (auto &e : seen) wfQueue.push_back(nets[e.second]);
    if (wfQueue.empty() && hidden) wfQueue.push_back(nets[0]);   // it may be one that hides its name
    wifiTryNext();
  } else if (millis() - wfAt > 15000) wifiTryNext();
}

/* ---------- the setup page a phone can open ---------- */
void portalScreen(WiFiManager *) {
  frame(); lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(RUBRIC); lcd.drawString("Connect the lair to Wi-Fi", 14, 14);
  lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(INK);
  int y = 38;
  for (auto &l : wrap("1. On your phone, join the Wi-Fi network named \"Dragon Lair Setup\".\n2. A page opens (or go to 192.168.4.1).\n3. Pick your Wi-Fi and type its password.\nThe lair remembers each Wi-Fi it joins. It works without Wi-Fi too, but can't receive new dragons.", W - 28)) { lcd.drawString(l, 14, y); y += 17; }
  button(W - 114, H - 40, 100, 30, "Not now", INK);
}
void startWifiPortal(bool force) {
  if (webUp) server.stop();   // the setup page needs the same port as the lair's own page
  tzParam.setValue(tzString.c_str(), 64);
  wm.setAPCallback(portalScreen);
  wm.setConfigPortalTimeout(force ? 300 : 180);
  wm.setConnectTimeout(20);
  wm.setConfigPortalBlocking(false);
  wifiLookIn(3000);
  wm.startConfigPortal("Dragon Lair Setup");
  waitRelease();
  bool wasTouching = false, phoneSeen = false; int x = 0, y = 0, lx = 0, ly = 0;
  while (wm.getConfigPortalActive()) {
    if (wm.process()) break;   // joined the network picked on the phone
    if (!force) {              // nobody asked for this page, so keep looking for a saved network until a phone joins (looking would keep dropping the phone)
      if (WiFi.softAPgetStationNum() > 0) phoneSeen = true;
      if (!phoneSeen) wifiTick();
      else if (wfState != WF_WAIT) { if (wfState == WF_JOIN && WiFi.status() != WL_CONNECTED) WiFi.disconnect(); wifiLookIn(3000); }
      if (WiFi.status() == WL_CONNECTED) break;
    }
    bool down = touchPoint(x, y);
    if (down) { lx = x; ly = y; }
    else if (wasTouching && inBox(lx, ly, W - 120, H - 48, 120, 48)) break;
    wasTouching = down;
    delay(5);
  }
  if (wm.getConfigPortalActive()) wm.stopConfigPortal();
  String tz = tzParam.getValue();
  if (tz.length() > 3 && tz != tzString) { tzString = tz; prefs.putString("tz", tzString); }
  if (WiFi.status() == WL_CONNECTED) wifiUp(); else { wifiOK = false; wfRounds = 0; wifiLookIn(3000); }
  if (webUp) server.begin();
  lastActivity = millis(); needRedraw = true;
}
void startWifi() {   // when the lair starts: a saved network if one is in range, otherwise the setup page
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(false);   // wifiTick does this, and can change to another network
  loadNets();
  wifiLookIn(0);
  if (nets.size()) while (!wifiOK && wfRounds == 0) { wifiTick(); delay(20); }
  if (!wifiOK) startWifiPortal(false);
}

/* ============================================================ web: receiving dragons from the app */
const char PAGE_HEAD[] PROGMEM = R"HTML(<!DOCTYPE html><html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>Dragon Lair</title>
<style>body{margin:0;background:#efe3c4;color:#2b2118;font:18px/1.45 Georgia,serif;padding:20px;text-align:center}h1{font-weight:400;color:#8e2b1c;margin:6px 0 10px}
.box{max-width:460px;margin:0 auto;border:4px double #2b2118;padding:16px;background:#f6eedb}a,button{color:#2b2118;font:inherit}button{border:1.5px solid #2b2118;background:#fff8e8;padding:10px 16px;border-radius:3px;margin:6px}
li{text-align:left;margin:4px 0}small{color:#5e4e3b}canvas{display:none}</style></head><body><div class="box">)HTML";
const char PAGE_ADD[] PROGMEM = R"HTML(<h1>The Dragon Lair</h1><p id="msg">Sending your dragon...</p><canvas id="c" width="320" height="240"></canvas>
<p><button onclick="history.back()">Back to the Dragons app</button></p>
<script>
(function(){
  var q = new URLSearchParams(location.search), d = q.get('d') || '', s = q.get('s') || '', msg = document.getElementById('msg');
  var who = (q.get('n') || 'Your dragon'), kid = q.get('p') || 'you';
  msg.textContent = 'Sending ' + who + ' to ' + kid + "'s lair...";
  function done(r) { msg.textContent = r && r.msg ? r.msg : 'Something went wrong. Try again.'; }
  function meta() { fetch('/addmeta?' + q.toString()).then(function (r) { return r.json(); }).then(done).catch(function () { done(); }); }
  if (!/\.(png|jpe?g|webp|gif)$/i.test(d) || !s) { meta(); return; }
  var url = s + 'art/dragons/' + d.split('_')[0] + '/' + d;
  fetch(url, { mode: 'cors' }).then(function (r) { if (!r.ok) throw 0; return r.blob(); })
    .then(function (b) { return createImageBitmap(b); })
    .then(function (img) {
      var c = document.getElementById('c'), x = c.getContext('2d');
      x.fillStyle = '#efe3c4'; x.fillRect(0, 0, 320, 240);
      var k = Math.min(320 / img.width, 240 / img.height), w = img.width * k, h = img.height * k;
      x.drawImage(img, (320 - w) / 2, (240 - h) / 2, w, h);
      c.toBlob(function (blob) {
        var fd = new FormData(); fd.append('img', blob, 'dragon.jpg');
        fetch('/upload?' + q.toString(), { method: 'POST', body: fd }).then(function (r) { return r.json(); }).then(done).catch(function () { done(); });
      }, 'image/jpeg', 0.86);
    })
    .catch(function () { msg.textContent = 'Could not get the picture, so the dragon is going in without it. Check that the Netlify site is set to Public (not Private) and includes the _headers file, then send it again to add the picture.'; meta(); });
})();
</script>)HTML";

/* The screen's fonts only have plain letters, so swap curly quotes, dashes and accents for plain ones */
String plain(String t) {
  const char *from[] = { "\xE2\x80\x9C", "\xE2\x80\x9D", "\xE2\x80\x98", "\xE2\x80\x99", "\xE2\x80\x93", "\xE2\x80\x94", "\xE2\x80\xA6", "\xC3\xA9", "\xC3\xA8", "\xC3\xB1", "\xC3\xBC", "\xC3\xB6", "\xC3\xA1", "\xC3\xAD", "\xC3\xB3" };
  const char *to[] = { "\"", "\"", "'", "'", "-", " - ", "...", "e", "e", "n", "u", "o", "a", "i", "o" };
  for (int i = 0; i < 15; i++) t.replace(from[i], to[i]);
  String out; for (size_t i = 0; i < t.length(); i++) { unsigned char c = t[i]; if (c >= 32 && c < 127) out += (char)c; else if (c == '\n') out += ' '; }
  return out;
}
const char PAGE_EXPORT[] PROGMEM = R"HTML(<h1>The Dragon Lair</h1><p id="msg">Gathering dragons...</p>
<p><button onclick="history.back()">Back to the Dragons app</button></p>
<script>
(function(){
  var q = new URLSearchParams(location.search), p = q.get('p') || '', r = q.get('r') || '', msg = document.getElementById('msg');
  fetch('/api/p?p=' + encodeURIComponent(p)).then(function (x) { return x.json(); }).then(function (j) {
    if (!j.n) { msg.textContent = 'The lair has no dragons for "' + p + '" yet.'; return; }
    var data = { k: 'd', p: j.n, d: j.d.map(function (d) { return [d.c, d.n, d.t * 1000, d.h || '', d.lv || 0, d.a || '']; }) };
    var b = btoa(unescape(encodeURIComponent(JSON.stringify(data)))).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
    msg.textContent = 'Sending ' + j.d.length + ' of ' + j.n + "'s dragons to the phone...";
    if (r) location.replace(r + '#dragons=' + b);
  }).catch(function () { msg.textContent = 'Something went wrong. Try again.'; });
})();
</script>)HTML";
String argOr(const char *k, const char *def = "") { return server.hasArg(k) ? plain(server.arg(k)) : String(def); }
void wakeUp();
bool addFromArgs(bool withImage, String &msgOut) {
  wakeUp();   // a dragon arriving wakes the screen
  String kid = argOr("p"), code = argOr("d"), name = argOr("n");
  kid.trim(); if (!kid.length()) kid = "Hunter";
  Parsed pc = parseCode(code);
  if (pc.type < 0 || pc.body < 0 || pc.sec < 0 || pc.size < 0 || pc.pers < 0) { msgOut = "That dragon's code wasn't recognized."; return false; }
  JsonObject p = findPlayer(kid, true);
  JsonArray list = p["d"].as<JsonArray>();
  long caught = argOr("t", "0").toInt();
  auto noExt = [](String c) { int dot = c.lastIndexOf('.'); return dot > 0 ? c.substring(0, dot) : c; };
  for (JsonObject d : list) if (noExt(d["oc"].as<String>()) == noExt(code) && (long)(d["t0"] | 0) == caught && caught) {
    // already here: if it arrived without its picture before, add the picture now
    if (withImage && !(d["img"] | false)) {
      String path = "/img/" + String((int)d["id"]) + ".jpg"; store->remove(path); store->rename("/img/up.tmp", path);
      d["img"] = true; saveLair(); needRedraw = true;
      msgOut = name + "'s picture is now in " + kid + "'s lair!"; return true;
    }
    msgOut = name + " is already in " + kid + "'s lair."; return false;
  }
  JsonObject d = newDragon(list, code, name.length() ? name : String("Dragon"));
  d["t0"] = caught; if (caught > 1700000000) d["t"] = caught;
  d["h"] = argOr("h"); d["a"] = argOr("a"); d["by"] = argOr("by"); d["lv"] = constrain((int)argOr("lv", "0").toInt(), 0, 3); d["img"] = withImage;
  if (withImage) { String path = "/img/" + String((int)d["id"]) + ".jpg"; store->remove(path); store->rename("/img/up.tmp", path); }
  saveLair();
  msgOut = name + " flew into " + kid + "'s lair!";
  if (screen == S_HOME) needRedraw = true;
  return true;
}
File upFile;
void onUploadChunk() {
  HTTPUpload &u = server.upload();
  if (u.status == UPLOAD_FILE_START) { if (!store->exists("/img")) store->mkdir("/img"); upFile = store->open("/img/up.tmp", "w"); }
  else if (u.status == UPLOAD_FILE_WRITE) { if (upFile) upFile.write(u.buf, u.currentSize); }
  else if (u.status == UPLOAD_FILE_END || u.status == UPLOAD_FILE_ABORTED) { if (upFile) upFile.close(); }
}
void reply(bool ok, const String &m) {
  JsonDocument r; r["ok"] = ok; r["msg"] = m; String out; serializeJson(r, out); server.send(200, "application/json", out);
}
void setupWeb() {
  server.on("/add", []() { server.send(200, "text/html", String(FPSTR(PAGE_HEAD)) + FPSTR(PAGE_ADD) + "</div></body></html>"); });
  server.on("/upload", HTTP_POST, []() { String m; bool ok = store->exists("/img/up.tmp") && addFromArgs(true, m); if (!ok && !m.length()) m = "The picture didn't arrive. Try again."; reply(ok, m); }, onUploadChunk);
  server.on("/addmeta", []() { String m; bool ok = addFromArgs(false, m); reply(ok, m); });
  server.on("/", []() {
    String h = String(FPSTR(PAGE_HEAD)) + "<h1>The Dragon Lair</h1>";
    JsonArray ps = players();
    if (!ps.size()) h += "<p>No dragons yet. In the Dragons app, open <b>My dragon lair</b> and tap <b>Send to lair</b>.</p>";
    for (JsonObject p : ps) {
      String pn = p["n"].as<String>(), enc = "";
      for (size_t i = 0; i < pn.length(); i++) { char c = pn[i]; if (isalnum(c)) enc += c; else { char b[4]; snprintf(b, sizeof b, "%%%02X", (unsigned char)c); enc += b; } }
      h += "<h3>" + pn + (String(p["pin"] | "").length() ? " <small>(has a secret code: <a href='/clearpin?p=" + enc + "' onclick=\"return confirm('Clear this secret code?')\">clear it</a>)</small>" : String("")) + "</h3><ul>";
      for (JsonObject d : p["d"].as<JsonArray>()) h += "<li>" + d["n"].as<String>() + " <small>care level " + String((int)d["l"]) + ((int)(d["lv"] | 0) ? String(", enticed at level ") + String((int)d["lv"]) : String("")) + "</small> <a href='/del?id=" + String((int)d["id"]) + "' onclick=\"return confirm('Remove this dragon from the lair?')\">remove</a></li>";
      h += "</ul>";
    }
    h += "<p><small>Forgot the grown-up code? <a href='/clearparent' onclick=\"return confirm('Clear the grown-up code?')\">Clear it</a></small></p>";
    h += "<p><small>Lair address: http://" + WiFi.localIP().toString() + " or http://dragonlair.local</small></p></div></body></html>";
    server.send(200, "text/html", h);
  });
  /* send one hunter's dragons back to a phone */
  server.on("/export", []() { server.send(200, "text/html", String(FPSTR(PAGE_HEAD)) + FPSTR(PAGE_EXPORT) + "</div></body></html>"); });
  server.on("/api/p", []() {
    JsonDocument r;
    JsonObject p = findPlayer(server.arg("p"), false);
    if (!p.isNull()) {
      r["n"] = p["n"].as<String>();
      JsonArray out = r["d"].to<JsonArray>();
      for (JsonObject d : p["d"].as<JsonArray>()) {
        JsonObject o = out.add<JsonObject>();
        o["c"] = d["c"].as<String>(); o["n"] = d["n"].as<String>();
        long t0 = d["t0"] | 0; o["t"] = t0 ? t0 : (long)(d["t"] | 0);
        if (d["h"].is<const char*>()) o["h"] = d["h"].as<String>();
        if ((int)(d["lv"] | 0)) o["lv"] = (int)d["lv"];
        if ((d["par"] | 0) && d["a"].is<const char*>()) o["a"] = d["a"].as<String>();   // babies' stories only exist on the lair
      }
    }
    String body; serializeJson(r, body); server.send(200, "application/json", body);
  });
  server.on("/clearpin", []() {
    JsonObject p = findPlayer(argOr("p"), false);
    if (!p.isNull()) { p.remove("pin"); p.remove("nopin"); saveLair(); unlockedP = -1; if (screen != S_HOME && screen != S_SETTINGS) screen = S_HOME; needRedraw = true; }
    server.sendHeader("Location", "/"); server.send(302, "text/plain", "");
  });
  server.on("/clearparent", []() { prefs.remove("ppin"); parentOK = false; server.sendHeader("Location", "/"); server.send(302, "text/plain", ""); });
  server.on("/del", []() {
    int id = argOr("id", "0").toInt();
    JsonArray ps = players();
    for (size_t i = 0; i < ps.size(); i++) {
      JsonArray ds = ps[i]["d"].as<JsonArray>();
      for (size_t j = 0; j < ds.size(); j++) if ((int)ds[j]["id"] == id) {
        if (!(ds[j]["imgOf"] | 0)) store->remove("/img/" + String(id) + ".jpg");
        ds.remove(j); break;
      }
      if (ds.size() == 0) { ps.remove(i); break; }
    }
    for (JsonObject p : players()) { JsonArray ds = p["d"].as<JsonArray>(); bool found = false; for (JsonObject d : ds) if ((int)d["id"] == (int)(p["act"] | 0)) found = true; if (!found) p.remove("act"); }
    saveLair(); curP = 0; curD = 0; unlockedP = -1; screen = S_HOME; needRedraw = true;
    server.sendHeader("Location", "/"); server.send(302, "text/plain", "");
  });
  server.begin();
}

/* ============================================================ screen picker */
void pickScreen() {
  int rx, ry;
  waitRelease();
  for (int left = 20; left > 0; left--) {
    lcd.fillScreen(PAPER); lcd.drawRect(4, 4, W - 8, H - 8, INK);
    // an arrow pointing up and words: easy to see if it's sideways, upside down or mirrored
    lcd.fillTriangle(W / 2, 14, W / 2 - 16, 40, W / 2 + 16, 40, RUBRIC); lcd.fillRect(W / 2 - 5, 40, 10, 22, RUBRIC);
    lcd.setTextColor(INK); lcd.setTextDatum(middle_center);
    lcd.setFont(&fonts::FreeSerifBold12pt7b); lcd.drawString("Dragon Lair", W / 2, 84);
    lcd.setFont(&fonts::FreeSerif9pt7b);
    lcd.drawString("Is this the right way round,", W / 2, 116);
    lcd.drawString("arrow up, words not mirrored?", W / 2, 136);
    lcd.drawString("No: tap the screen (or press BOOT).", W / 2, 166);
    lcd.drawString("Yes: don't touch it. Keeping it in " + String(left), W / 2, 190);
    lcd.setTextColor(MUTED); lcd.drawString("Screen choice " + String(scrOpt + 1) + " of " + String(NSCR) + "   (lair " LAIR_VERSION ")", W / 2, 216);
    lcd.setTextDatum(top_left);
    unsigned long t = millis();
    while (millis() - t < 1000) {
      if (touchRaw(rx, ry) || digitalRead(0) == LOW) {   // a tap, or the BOOT button on the back   // try the next combination (restarting is the cleanest way to switch screen chips)
        prefs.putInt("scr3", (scrOpt + 1) % NSCR); prefs.putBool("scrOK3", false);
        lcd.fillScreen(PAPER); waitRelease(); while (digitalRead(0) == LOW) delay(10); delay(100); ESP.restart();
      }
      delay(20);
    }
  }
  prefs.putBool("scrOK3", true);
  prefs.putBool("calOK", false);   // the touch needs setting up again to match
}

/* ============================================================ setup & loop */
void setup() {
  Serial.begin(115200);
  pinMode(4, OUTPUT); pinMode(16, OUTPUT); pinMode(17, OUTPUT); ledOff();
  pinMode(T_CLK, OUTPUT); pinMode(T_MOSI, OUTPUT); pinMode(T_CS, OUTPUT); pinMode(T_MISO, INPUT); pinMode(T_IRQ, INPUT);
  digitalWrite(T_CS, HIGH); digitalWrite(T_CLK, LOW); pinMode(0, INPUT_PULLUP);
  prefs.begin("lair", false);
  scrOpt = constrain(prefs.getInt("scr3", 1), 0, NSCR - 1);   // choice 2 is right for this board
  lcd.setup(SCR[scrOpt]); lcd.init(); lcd.setRotation(SCR[scrOpt].rot); lcd.setBrightness(200);
  PAPER = lcd.color565(239, 227, 196); PAPER2 = lcd.color565(246, 238, 219); INK = lcd.color565(43, 33, 24); RUBRIC = lcd.color565(142, 43, 28);
  QUEST = lcd.color565(91, 58, 122); MUTED = lcd.color565(94, 78, 59); GOOD = lcd.color565(61, 107, 58); GOLD = lcd.color565(154, 116, 23);
  frame(); lcd.setTextColor(INK); lcd.setFont(&fonts::FreeSerifBold12pt7b); lcd.setTextDatum(middle_center);
  lcd.drawString("The Dragon Lair", W / 2, H / 2 - 12); lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.drawString("waking up...  version " LAIR_VERSION, W / 2, H / 2 + 16);
  lcd.setTextDatum(top_left);

  // first start (or a finger held on the screen while it starts): make sure the picture is the right way round
  { int rx, ry; if (!prefs.getBool("scrOK3", false) || touchRaw(rx, ry) || digitalRead(0) == LOW) pickScreen(); }
  tzString = prefs.getString("tz", tzString);
  setenv("TZ", tzString.c_str(), 1); tzset();
  if (prefs.getBool("calOK", false)) { cal.swap = prefs.getBool("cSwap", false); cal.x0 = prefs.getInt("cx0", 200); cal.x1 = prefs.getInt("cx1", 3700); cal.y0 = prefs.getInt("cy0", 240); cal.y1 = prefs.getInt("cy1", 3800); }

  // storage: an SD card if one is inserted, otherwise the built-in memory
  SPIClass *sdSpi = new SPIClass(VSPI); sdSpi->begin(18, 19, 23, 5);
  if (SD.begin(5, *sdSpi)) { store = &SD; usingSD = true; }
  else { LittleFS.begin(true); store = &LittleFS; }
  if (!store->exists("/img")) store->mkdir("/img");
  loadLair();
  randomSeed(esp_random());

  if (!prefs.getBool("calOK", false)) runCalibration();
  wm.addParameter(&tzParam);
  startWifi();
  setupWeb(); webUp = true;
  needRedraw = true;
}

int tx = 0, ty = 0;                 // where the finger was last seen
/* ---------- resting screen: after 2 minutes untouched, go dark and dim the backlight ----------
   A black picture alone saves almost nothing on this kind of screen (the backlight shines either way);
   turning the backlight down is what saves power. A dim line shows it's still on; a tap wakes it. */
const unsigned long SLEEP_AFTER = 120000;
void drawSleep() {
  lcd.fillScreen(TFT_BLACK);
  lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(lcd.color565(110, 100, 80)); lcd.setTextDatum(middle_center);
  int y = 40 + (millis() / 60000) % 6 * 30;   // moves a little each minute
  String t = clockStr(true); lcd.drawString(String("The Dragon Lair") + (t.length() ? "  -  " + t : String("")), W / 2, y);
  lcd.drawString("Tap to wake", W / 2, y + 22); lcd.setTextDatum(top_left);
}
bool grownupScreen() { return screen == S_PARENT || screen == S_PARENTKID || screen == S_KIDTIME || screen == S_MINUTES; }
void goToSleep() {
  if (parentOK) { parentOK = false; if (grownupScreen()) screen = S_HOME; }   // don't wake up inside the grown-up part
  sleeping = true; ledOff(); drawSleep(); lcd.setBrightness(20);
}
void wakeUp() { if (!sleeping) return; sleeping = false; lastActivity = millis(); lcd.setBrightness(200); portraitId = -1; needRedraw = true; }
void loop() {
  server.handleClient();
  wifiTick();
  int x, y;
  bool down = touchPoint(x, y);
  static std::vector<int16_t> pxs, pys;               // where the finger has been during this press
  if (down) { tx = x; ty = y; if (!touching) { pxs.clear(); pys.clear(); } if (pxs.size() < 60) { pxs.push_back(x); pys.push_back(y); } }
  if (down) lastActivity = millis();
  if (sleeping) {   // any touch just wakes it up; it doesn't press anything
    if (unlockedP >= 0 && millis() - lastTouch > 180000) unlockedP = -1;   // away for 3 minutes: locked again
    if (down) { waitRelease(); touching = false; lastTouch = millis(); wakeUp(); }
    else { static unsigned long lastSleepDraw = 0; if (millis() - lastSleepDraw > 60000) { lastSleepDraw = millis(); drawSleep(); } delay(20); return; }
  }
  if (!sleeping && millis() - lastActivity > SLEEP_AFTER && !touching && screen != S_CAL) { if (lairDirty) saveLair(); goToSleep(); return; }
  if (down && !touching) { touching = true; pressStart = millis(); }
  JsonObject pl = curPlayer();
  bool mayReset = screen == S_INFO && !pl.isNull() && (unlockedP == curP || (!String(pl["pin"] | "").length() && (pl["nopin"] | false)));
  bool onReset = mayReset && inBox(tx, ty, 8, H - 48, 128, 44);
  if (down && touching && onReset) {
    // press and hold for 2 seconds to reset this dragon
    unsigned long held = millis() - pressStart;
    lcd.fillRect(16, H - 17, 112 * min(held, 2000UL) / 2000, 3, RUBRIC);
    if (held >= 2000) { JsonArray ds = kidDragons(); if (curD < (int)ds.size()) resetDragon(ds[curD]); touching = false; waitRelease(); screen = infoFrom == S_BASE ? S_BASE : S_GALLERY; needRedraw = true; }
  }
  if (!down && touching && pxs.size() >= 3) {
    // the last readings, as the finger lifts, are the least reliable: drop them, and take the middle of the rest
    std::vector<int16_t> a(pxs.begin(), pxs.end() - (pxs.size() > 4 ? 2 : 1)), b(pys.begin(), pys.end() - (pys.size() > 4 ? 2 : 1));
    std::sort(a.begin(), a.end()); std::sort(b.begin(), b.end()); tx = a[a.size() / 2]; ty = b[b.size() / 2];
  }
  if (!down && touching) {
    touching = false;
    unsigned long held = millis() - pressStart;
    if (held < 1500 && millis() - lastTouch > 180 && !onReset) { lastTouch = millis(); handleTap(tx, ty); }
  }
  if (digitalRead(0) == LOW) {   // the BOOT button on the back: recalibrate touch (works even if touch is way off)
    unsigned long t = millis(); while (digitalRead(0) == LOW && millis() - t < 3000) delay(10);
    wakeUp(); sleeping = false; lcd.setBrightness(200); runCalibration(); portraitId = -1; needRedraw = true; lastActivity = millis();
  }
  lessonTick();
  if (unlockedP >= 0 && millis() - lastTouch > 180000 && !touching && screen != S_LESSON) { unlockedP = -1; }
  if (parentOK && millis() - lastTouch > 120000) { parentOK = false; if (grownupScreen()) { screen = S_HOME; needRedraw = true; } }
  static unsigned long lastTick = 0;
  if (millis() - lastTick > 30000) {   // keep the clock and bars current, without repainting the whole screen
    lastTick = millis();
    if (screen == S_BASE) needRedraw = true; else if (screen == S_HOME) drawHomeClock(); else if (screen == S_GARDEN && growGarden()) needRedraw = true;
    if (lairDirty) saveLair();
  }
  playTick();
  if (needRedraw) redraw();
  delay(10);
}
