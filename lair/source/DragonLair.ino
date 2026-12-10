/* ============================================================
   DRAGON LAIR  -  firmware for the ESP32-2432S028R ("Cheap Yellow Display")
   Part of Dragons, Dragons, Dragons.

   - Shows each kid's captured dragons (picture + info + About text)
   - Receives dragons from the phone app over home Wi-Fi
   - Text-based dragon care: feed, play, rest, train, explore, pet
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
#define LAIR_VERSION "1.8"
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
enum Screen { S_HOME, S_GALLERY, S_INFO, S_CARE, S_SETTINGS, S_CAL, S_PIN, S_PINOFFER };
Screen screen = S_HOME;
int homePage = 0, curP = 0, curD = 0, infoScroll = 0;
std::vector<String> careMsg;
bool needRedraw = true;
unsigned long lastTouch = 0, pressStart = 0;
bool touching = false;
/* secret codes: anyone can look, only the owner can care for or reset */
int unlockedP = -1;                  // which kid's profile is unlocked right now
int pinStep = 0;                     // 0 = enter code, 1 = choose a new code, 2 = type it again
String pinEntry = "", pinFirst = "", pinNote = "";

/* ---------------- forward declarations ---------------- */
void drawHome(); void drawGallery(); void drawInfo(); void drawCare(); void drawSettings(); void runCalibration();
void redraw(); void handleTap(int x, int y); void saveLair(); void loadLair();
Parsed parseCode(const String &code); JsonObject curDragon(); JsonArray players();
void updatePet(JsonObject d); String moodOf(JsonObject d); void doAction(int a); void resetDragon(JsonObject d);
void checkEggs(JsonObject d, JsonArray list); void setupWeb(); time_t nowSec(); bool isNight();
void setMoodLed(JsonObject d); void ledOff(); void drawPin(); void drawPinOffer(); void openCare();

/* ============================================================ helpers */
time_t nowSec() {
  time_t t = time(nullptr);
  if (t > 1700000000) return t;
  return (time_t)prefs.getULong("lastT", 1735000000) + millis() / 1000;   // no clock yet: estimate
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
bool touchRaw(int &rx, int &ry) {
  int z1 = xptRead(0xB1), z2 = xptRead(0xC1), z = z1 + 4095 - z2;
  if (z < 400 && digitalRead(T_IRQ) == HIGH) return false;
  long sx = 0, sy = 0;
  for (int i = 0; i < 6; i++) { sx += xptRead(0xD1); sy += xptRead(0x91); }
  rx = sx / 6; ry = sy / 6;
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
  while (millis() - t < 30000) { if (touchRaw(rx, ry)) { long sx = 0, sy = 0; for (int i = 0; i < 8; i++) { int a, b; touchRaw(a, b); sx += a; sy += b; delay(5); } rx = sx / 8; ry = sy / 8; waitRelease(); return true; } delay(10); }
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

/* ============================================================ pet care */
void clampStats(JsonObject d) {
  d["f"] = constrain((int)d["f"], 5, 100); d["hp"] = constrain((int)d["hp"], 5, 100); d["e"] = constrain((int)d["e"], 5, 100);
}
/* Time passing: dragons get hungry and lonely slowly, and rest on their own. They never drop below 5, so they can't die. */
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
void gainXp(JsonObject d, int amount) {
  int x = (int)d["x"] + amount, l = d["l"];
  Parsed p = parseCode(d["c"].as<String>());
  while (x >= xpForNext(l)) {
    x -= xpForNext(l); l++;
    String nm = d["n"].as<String>();
    say(nm + " reached bond level " + String(l) + "!");
    if (l % 2 == 0 && l <= 10 && p.type >= 0) {               // a new power at levels 2, 4, 6, 8 and 10
      const char *pw = TYPES[p.type].powers[l / 2 - 1];
      d["pw"].as<JsonArray>().add(pw);
      say("New power: " + String(pw) + "!");
    }
    // babies grow up as they level: small -> medium at 4 -> large at 7
    if ((d["par"] | 0) && p.size >= 0 && ((l == 4 && p.size == 0) || (l == 7 && p.size == 1))) {
      d["c"] = makeCode(p.type, p.body, p.sec, p.size + 1, p.pers);
      say(nm + " has grown! It is now " + String(SIZE_NAMES[p.size + 1]) + ".");
    }
  }
  d["x"] = x; d["l"] = l;
}
/* Actions: 0 Feed, 1 Play, 2 Rest, 3 Train, 4 Explore, 5 Pet */
void doAction(int a) {
  JsonObject d = curDragon(); if (d.isNull()) return;
  updatePet(d); careMsg.clear();
  Parsed p = parseCode(d["c"].as<String>());
  String nm = d["n"].as<String>();
  const TypeInfo &T = TYPES[p.type < 0 ? 0 : p.type];
  int fav[] = { 2, 1, 3, 4 };                                    // calm loves Rest, playful Play, aggressive Train, curious Explore
  bool loves = p.pers >= 0 && fav[p.pers] == a;
  float mult = loves ? 1.5 : 1.0;
  int f = d["f"], hp = d["hp"], e = d["e"];
  bool night = isNight();
  if (night && (a == 1 || a == 3 || a == 4)) { say(nm + " is fast asleep. Let it rest until morning."); return; }
  switch (a) {
    case 0:
      if (f >= 95) { say(nm + " sniffs the food and turns away. It is completely full!"); break; }
      d["f"] = f + 30; d["hp"] = hp + 5; gainXp(d, 5);
      say(nm + " gobbles up " + T.food + ".");
      break;
    case 1:
      if (e < 20) { say(nm + " is too tired to play. Try letting it rest."); break; }
      d["hp"] = hp + (int)(20 * mult); d["e"] = e - 15; d["f"] = f - 5; gainXp(d, (int)(10 * mult));
      say(p.pers == 1 ? nm + " bounces around in circles, tail wagging. Playing is its favorite thing!" : nm + " plays a game of chase with you.");
      break;
    case 2:
      d["e"] = e + 35; d["hp"] = hp + (loves ? 10 : 0); gainXp(d, (int)(3 * mult));
      say(nm + " " + T.home + " and takes a long nap." + (loves ? " It looks wonderfully peaceful." : ""));
      break;
    case 3:
      if (e < 20) { say(nm + " is too worn out to train. Let it rest first."); break; }
      d["e"] = e - 20; d["f"] = f - 10; d["hp"] = hp + (loves ? 15 : 3); gainXp(d, (int)(20 * mult));
      say(p.pers == 2 ? nm + " trains fiercely, snapping and roaring. It loves a challenge!" : nm + " practices flying, pouncing and roaring.");
      break;
    case 4: {
      if (e < 15) { say(nm + " is too sleepy to go exploring."); break; }
      d["e"] = e - 15; d["f"] = f - 5; d["hp"] = hp + (loves ? 15 : 5); gainXp(d, (int)(15 * mult));
      say(nm + " " + EXPLORE[random(NEXPLORE)]);
      int kids = d["kids"] | 0;
      if ((long)(d["egg"] | 0) == 0 && kids < 3 && (int)d["l"] >= 3 && hp >= 60 && f >= 50 && random(100) < 12) {
        d["egg"] = (long)nowSec() + 20 * 3600;
        say("It found a speckled egg in a hidden nest! Keep " + nm + " happy and the egg will hatch in about a day.");
      }
      break;
    }
    case 5:
      d["hp"] = hp + 10; gainXp(d, hp < 100 ? 4 : 1);
      if (p.pers == 0) say(nm + " leans against you and rumbles softly.");
      else if (p.pers == 1) say(nm + " rolls over for a belly scratch.");
      else if (p.pers == 2) say(nm + " grumbles... then lets you scratch behind its horns.");
      else say(nm + " sniffs your hands curiously, then nuzzles you.");
      break;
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
  say("The egg hatched! Meet " + name + ", a baby " + TYPES[p.type].name + "!");
}
void resetDragon(JsonObject d) {
  d["c"] = d["oc"].as<String>(); d["f"] = 70; d["hp"] = 70; d["e"] = 70; d["x"] = 0; d["l"] = 1;
  d["pw"].to<JsonArray>(); d["egg"] = 0; d["last"] = (long)nowSec(); lairDirty = true;
  careMsg.clear(); careMsg.push_back(d["n"].as<String>() + " is back to just how it was when it was first caught.");
}

/* ============================================================ screens */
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
      lcd.drawString(String(cnt) + (cnt == 1 ? " dragon" : " dragons"), x + 70, y + 24); lcd.setTextDatum(top_left);
      if (String(p["pin"] | "").length()) { lcd.fillRoundRect(x + 122, y + 26, 12, 10, 2, MUTED); lcd.drawArc(x + 128, y + 26, 5, 3, 180, 360, MUTED); }
    }
    if (pages > 1) button(16, 204, 60, 26, "More", INK);
  }
  button(W - 86, 204, 70, 26, "Setup", MUTED);
  lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED);
  if (wifiOK) lcd.drawString(WiFi.localIP().toString(), 90, 210);
}
void letteredCard(JsonObject d) {
  Parsed p = parseCode(d["c"].as<String>());
  lcd.fillScreen(PAPER); lcd.drawRect(12, 12, W - 24, H - 60, INK); lcd.drawRect(15, 15, W - 30, H - 66, INK);
  lcd.setTextColor(INK); lcd.setTextDatum(middle_center); lcd.setFont(&fonts::FreeSerifBold12pt7b);
  lcd.drawString(p.type >= 0 ? TYPES[p.type].name : "Dragon", W / 2, 70);
  lcd.setFont(&fonts::FreeSerif9pt7b);
  if (p.size >= 0 && p.body >= 0) lcd.drawString(String(SIZE_NAMES[p.size]) + " - " + COLOR_NAMES[p.body] + " & " + COLOR_NAMES[p.sec], W / 2, 102);
  lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED); lcd.drawString("Portrait not yet drawn", W / 2, 132);
  String by = d["by"] | ""; if (by.length()) lcd.drawString("Discovered by " + by, W / 2, 154);
  lcd.setTextDatum(top_left);
}
void drawGallery() {
  JsonObject d = curDragon(); if (d.isNull()) { screen = S_HOME; drawHome(); return; }
  JsonArray list = players()[curP]["d"].as<JsonArray>();
  updatePet(d); checkEggs(d, list);
  bool baby = (d["par"] | 0) != 0;
  if (hasImage(d)) {
    String path = imgPath(d);
    if (baby) {                                                  // babies: the parent's portrait, small, with a banner
      lcd.fillScreen(PAPER); lcd.drawJpgFile(*store, path.c_str(), 80, 30, 160, 120, 0, 0, 0.5, 0.5);
      lcd.drawRect(78, 28, 164, 124, INK);
      lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(RUBRIC); lcd.setTextDatum(top_center);
      lcd.drawString(String("Hatchling of ") + (d["pn"] | "its parent"), W / 2, 160); lcd.setTextDatum(top_left);
    } else lcd.drawJpgFile(*store, path.c_str(), 0, 0, W, H);
  } else letteredCard(d);
  // bottom bar
  lcd.fillRect(0, H - 40, W, 40, PAPER); lcd.drawFastHLine(0, H - 40, W, INK); lcd.drawFastHLine(0, H - 37, W, INK);
  button(4, H - 33, 40, 28, "<", INK); button(W - 44, H - 33, 40, 28, ">", INK);
  button(W - 106, H - 33, 58, 28, "Care", RUBRIC, true);
  lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(INK); lcd.setTextDatum(middle_center);
  String nm = d["n"].as<String>(); lcd.drawString(nm.substring(0, 16), 132, H - 25);
  lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED);
  lcd.drawString(String(curD + 1) + " of " + String(list.size()) + "  -  tap name for info", 132, H - 9);
  lcd.setTextDatum(top_left);
  button(4, 4, 56, 24, "Back", INK);
  setMoodLed(d);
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
  add("Bond level " + String((int)d["l"]) + " (" + moodOf(d) + ")");
  JsonArray pw = d["pw"].as<JsonArray>();
  if (pw.size()) { String s = "Powers: "; for (size_t i = 0; i < pw.size(); i++) { if (i) s += ", "; s += pw[i].as<String>(); } add(s); }
  if (d["par"] | 0) add(String("Parent: ") + (d["pn"] | "?"));
  time_t t = d["t"] | 0; if (t > 1700000000) { char buf[40]; struct tm lt; localtime_r(&t, &lt); strftime(buf, sizeof buf, "%b %d, %Y", &lt); add(String("Caught: ") + buf + (d["h"].is<const char*>() ? String(" (") + d["h"].as<String>() + ")" : String(""))); }
  if ((int)(d["kids"] | 0) > 0) add("Babies: " + String((int)d["kids"]));
  String about = d["a"] | "";
  if (about.length()) { infoLines.push_back(""); infoLines.push_back("~ About ~"); add(about); }
}
void drawInfo() {
  JsonObject d = curDragon(); if (d.isNull()) return;
  frame(); buildInfo(d);
  lcd.setFont(&fonts::FreeSerifBold12pt7b); lcd.setTextColor(RUBRIC); lcd.drawString(d["n"].as<String>().substring(0, 18), 14, 12);
  lcd.setFont(&fonts::FreeSerif9pt7b);
  int y = 42, rows = 9;
  for (int i = infoScroll; i < (int)infoLines.size() && i < infoScroll + rows; i++) {
    const String &l = infoLines[i];
    lcd.setTextColor(l.startsWith("~") ? RUBRIC : INK);
    lcd.drawString(l, 14, y); y += 18;
  }
  button(W - 50, 40, 40, 40, "^", INK); button(W - 50, 130, 40, 40, "v", INK);
  button(W - 66, H - 34, 56, 26, "Back", INK);
}
void bar(int x, int y, const char *label, int v, uint16_t col) {
  lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(INK); lcd.drawString(label, x, y - 2);
  lcd.drawRect(x + 56, y, 92, 11, INK); lcd.fillRect(x + 58, y + 2, 88 * v / 100, 7, col);
}
void drawCare() {
  JsonObject d = curDragon(); if (d.isNull()) return;
  JsonArray list = players()[curP]["d"].as<JsonArray>();
  updatePet(d); checkEggs(d, list);
  frame();
  lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(RUBRIC); lcd.drawString(d["n"].as<String>().substring(0, 16), 12, 10);
  lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(MUTED); lcd.setTextDatum(top_right);
  lcd.drawString("is " + moodOf(d), W - 12, 10); lcd.setTextDatum(top_left);
  bar(12, 32, "Full", d["f"], GOOD); bar(12, 47, "Happy", d["hp"], RUBRIC); bar(12, 62, "Energy", d["e"], QUEST);
  int l = d["l"], x = d["x"];
  lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(INK); lcd.drawString("Bond level " + String(l), 172, 30);
  lcd.drawRect(172, 50, 136, 9, INK); lcd.fillRect(174, 52, 132 * x / xpForNext(l), 5, GOLD);
  long egg = d["egg"] | 0;
  if (egg) { long left = (egg - nowSec()) / 3600; lcd.setFont(&fonts::FreeSerifItalic9pt7b); lcd.setTextColor(QUEST); lcd.drawString(left > 0 ? "Egg hatches in ~" + String(left) + "h" : String("The egg is wobbling!"), 172, 60); }
  // message box
  lcd.drawFastHLine(12, 80, W - 24, INK);
  lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(INK);
  std::vector<String> lines;
  if (careMsg.empty()) careMsg.push_back("What would you like to do with " + d["n"].as<String>() + "?");
  for (auto &m : careMsg) for (auto &w : wrap(m, W - 28)) lines.push_back(w);
  int start = lines.size() > 4 ? lines.size() - 4 : 0, y = 84;
  for (size_t i = start; i < lines.size(); i++) { lcd.drawString(lines[i], 14, y); y += 17; }
  // actions
  const char *names[] = { "Feed", "Play", "Rest", "Train", "Explore", "Pet" };
  for (int i = 0; i < 6; i++) button(12 + (i % 3) * 100, 156 + (i / 3) * 30, 96, 26, names[i], INK);
  button(12, H - 26, 60, 20, "Back", INK); button(W - 132, H - 26, 120, 20, "Hold: Reset", MUTED);
  setMoodLed(d);
}
void drawSettings() {
  frame(); lcd.setFont(&fonts::FreeSerifBold12pt7b); lcd.setTextColor(INK); lcd.drawString("Lair setup", 14, 12);
  lcd.setFont(&fonts::FreeSerif9pt7b);
  int y = 44;
  auto line = [&](const String &s) { lcd.drawString(s, 14, y); y += 18; };
  line(wifiOK ? "Wi-Fi: " + WiFi.SSID() : String("Wi-Fi: not connected"));
  if (wifiOK) { line("Address: http://" + WiFi.localIP().toString()); line("or http://dragonlair.local"); }
  line(String("Storage: ") + (usingSD ? "SD card" : "built-in memory"));
  line(String("Clock: ") + (clockValid() ? "set" : "not set (needs Wi-Fi)"));
  button(14, 150, 140, 30, "Wi-Fi setup", INK); button(166, 150, 140, 30, "Calibrate touch", INK);
  button(14, H - 40, 70, 28, "Back", INK);
}
void drawPinOffer() {
  JsonObject p = players()[curP];
  frame(); lcd.setFont(&fonts::FreeSerifBold12pt7b); lcd.setTextColor(RUBRIC); lcd.drawString("A secret code?", 14, 14);
  lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(INK);
  int y = 48;
  for (auto &l : wrap("Make a secret code so only " + p["n"].as<String>() + " can feed, play with or reset these dragons. Everyone can still look at them.", W - 30)) { lcd.drawString(l, 14, y); y += 18; }
  button(14, 160, 140, 34, "Make a code", RUBRIC, true); button(166, 160, 140, 34, "No thanks", INK);
}
void drawPin() {
  JsonObject p = players()[curP];
  frame();
  lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(RUBRIC);
  String title = pinStep == 0 ? p["n"].as<String>() + "'s code" : pinStep == 1 ? String("Choose a code") : String("Type it again");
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
void openCare() {
  JsonObject p = players()[curP];
  String pin = p["pin"] | "";
  if (!pin.length()) { screen = (p["nopin"] | false) ? S_CARE : S_PINOFFER; return; }
  if (unlockedP == curP) { screen = S_CARE; return; }
  pinStep = 0; pinEntry = ""; pinNote = ""; screen = S_PIN;
}
void pinKey(const String &k) {
  JsonObject p = players()[curP];
  if (k == "Clr") pinEntry = ""; else if (k == "<") { if (pinEntry.length()) pinEntry.remove(pinEntry.length() - 1); }
  else if (pinEntry.length() < 4) pinEntry += k;
  pinNote = "";
  if (pinEntry.length() < 4) return;
  if (pinStep == 0) {
    if (pinEntry == p["pin"].as<String>()) { unlockedP = curP; screen = S_CARE; }
    else { pinNote = "That's not it. Try again."; }
    pinEntry = "";
  } else if (pinStep == 1) { pinFirst = pinEntry; pinEntry = ""; pinStep = 2; }
  else {
    if (pinEntry == pinFirst) { p["pin"] = pinFirst; p.remove("nopin"); lairDirty = true; unlockedP = curP; screen = S_CARE; careMsg.clear(); careMsg.push_back("Secret code saved! Only you can care for these dragons now."); }
    else { pinNote = "Those didn't match. Choose a code again."; pinStep = 1; }
    pinEntry = "";
  }
}
void redraw() {
  switch (screen) { case S_HOME: drawHome(); break; case S_GALLERY: drawGallery(); break; case S_INFO: drawInfo(); break;
    case S_CARE: drawCare(); break; case S_SETTINGS: drawSettings(); break; case S_PIN: drawPin(); break; case S_PINOFFER: drawPinOffer(); break; default: break; }
  if (lairDirty) saveLair();
  needRedraw = false;
}
void startWifiPortal(bool force);
void handleTap(int x, int y) {
  JsonArray ps = players();
  switch (screen) {
    case S_HOME: {
      if (inBox(x, y, W - 86, 204, 70, 26)) { screen = S_SETTINGS; break; }
      int n = ps.size();
      if (n > 6 && inBox(x, y, 16, 204, 60, 26)) { homePage++; break; }
      for (int i = 0; i < 6; i++) {
        int k = homePage * 6 + i; if (k >= n) break;
        int bx = 16 + (i % 2) * 146, by = 52 + (i / 2) * 50;
        if (inBox(x, y, bx, by, 140, 44) && ps[k]["d"].as<JsonArray>().size()) { curP = k; curD = 0; careMsg.clear(); screen = S_GALLERY; }
      }
      break;
    }
    case S_GALLERY: {
      int n = ps[curP]["d"].as<JsonArray>().size();
      if (inBox(x, y, 0, 0, 70, 34)) { screen = S_HOME; unlockedP = -1; }
      else if (inBox(x, y, 0, H - 40, 50, 40)) { curD = (curD + n - 1) % n; careMsg.clear(); }
      else if (inBox(x, y, W - 50, H - 40, 50, 40)) { curD = (curD + 1) % n; careMsg.clear(); }
      else if (inBox(x, y, W - 110, H - 40, 62, 40)) openCare();
      else if (y > H - 40) { infoScroll = 0; screen = S_INFO; }
      else return;                                               // tapping the picture does nothing
      break;
    }
    case S_INFO:
      if (inBox(x, y, W - 54, 36, 48, 48)) infoScroll = max(0, infoScroll - 4);
      else if (inBox(x, y, W - 54, 126, 48, 48)) infoScroll = min(max(0, (int)infoLines.size() - 9), infoScroll + 4);
      else if (inBox(x, y, W - 70, H - 40, 64, 36)) screen = S_GALLERY;
      else return;
      break;
    case S_CARE:
      for (int i = 0; i < 6; i++) if (inBox(x, y, 12 + (i % 3) * 100, 156 + (i / 3) * 30, 96, 26)) { doAction(i); break; }
      if (inBox(x, y, 0, H - 30, 80, 30)) screen = S_GALLERY;
      break;
    case S_PINOFFER:
      if (inBox(x, y, 14, 160, 140, 34)) { pinStep = 1; pinEntry = ""; pinNote = ""; screen = S_PIN; }
      else if (inBox(x, y, 166, 160, 140, 34)) { players()[curP]["nopin"] = true; lairDirty = true; screen = S_CARE; }
      break;
    case S_PIN: {
      const char *keys[] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "Clr", "0", "<" };
      for (int i = 0; i < 12; i++) if (inBox(x, y, 148 + (i % 3) * 56, 14 + (i / 3) * 50, 52, 44)) { pinKey(keys[i]); break; }
      if (inBox(x, y, 0, H - 44, 110, 40)) screen = S_GALLERY;
      break;
    }
    case S_SETTINGS:
      if (inBox(x, y, 14, 150, 140, 30)) { startWifiPortal(true); }
      else if (inBox(x, y, 166, 150, 140, 30)) { runCalibration(); }
      else if (inBox(x, y, 0, H - 44, 90, 40)) screen = S_HOME;
      break;
    default: break;
  }
  needRedraw = true;
}

/* ============================================================ Wi-Fi */
WiFiManager wm;
WiFiManagerParameter tzParam("tz", "Time zone (POSIX). Mountain: MST7MDT,M3.2.0,M11.1.0  Eastern: EST5EDT,M3.2.0,M11.1.0", "", 64);
void portalScreen(WiFiManager *) {
  frame(); lcd.setFont(&fonts::FreeSerifBold9pt7b); lcd.setTextColor(RUBRIC); lcd.drawString("Connect the lair to Wi-Fi", 14, 14);
  lcd.setFont(&fonts::FreeSerif9pt7b); lcd.setTextColor(INK);
  int y = 42;
  for (auto &l : wrap("1. On your phone, join the Wi-Fi network named \"Dragon Lair Setup\".\n2. A page opens (or go to 192.168.4.1).\n3. Pick your home Wi-Fi and type its password.\n\nThe lair keeps working without Wi-Fi; it just can't receive new dragons.", W - 28)) { lcd.drawString(l, 14, y); y += 17; }
}
void startWifiPortal(bool force) {
  tzParam.setValue(tzString.c_str(), 64);
  wm.setAPCallback(portalScreen);
  wm.setConfigPortalTimeout(force ? 300 : 180);
  wm.setConnectTimeout(20);
  bool ok = force ? wm.startConfigPortal("Dragon Lair Setup") : wm.autoConnect("Dragon Lair Setup");
  String tz = tzParam.getValue();
  if (tz.length() > 3 && tz != tzString) { tzString = tz; prefs.putString("tz", tzString); }
  wifiOK = ok && WiFi.status() == WL_CONNECTED;
  if (wifiOK) {
    configTzTime(tzString.c_str(), "pool.ntp.org", "time.nist.gov");
    MDNS.begin("dragonlair"); MDNS.addService("http", "tcp", 80);
  }
  needRedraw = true;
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
bool addFromArgs(bool withImage, String &msgOut) {
  String kid = argOr("p"), code = argOr("d"), name = argOr("n");
  kid.trim(); if (!kid.length()) kid = "Hunter";
  Parsed pc = parseCode(code);
  if (pc.type < 0 || pc.body < 0 || pc.sec < 0 || pc.size < 0 || pc.pers < 0) { msgOut = "That dragon's code wasn't recognized."; return false; }
  JsonObject p = findPlayer(kid, true);
  JsonArray list = p["d"].as<JsonArray>();
  long caught = argOr("t", "0").toInt();
  for (JsonObject d : list) if (d["oc"].as<String>() == code && (long)(d["t0"] | 0) == caught && caught) {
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
    if (!p.isNull()) { p.remove("pin"); p.remove("nopin"); saveLair(); unlockedP = -1; if (screen == S_PIN || screen == S_CARE) screen = S_HOME; needRedraw = true; }
    server.sendHeader("Location", "/"); server.send(302, "text/plain", "");
  });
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
  scrOpt = constrain(prefs.getInt("scr3", 0), 0, NSCR - 1);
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
  startWifiPortal(false);
  setupWeb();
  needRedraw = true;
}

int tx = 0, ty = 0;                 // where the finger was last seen
void loop() {
  server.handleClient();
  int x, y;
  bool down = touchPoint(x, y);
  if (down) { tx = x; ty = y; }
  if (down && !touching) { touching = true; pressStart = millis(); }
  bool onReset = screen == S_CARE && inBox(tx, ty, W - 140, H - 30, 140, 30);
  if (down && touching && onReset) {
    // press and hold for 2 seconds to reset this dragon
    unsigned long held = millis() - pressStart;
    lcd.fillRect(W - 130, H - 9, 116 * min(held, 2000UL) / 2000, 3, RUBRIC);
    if (held >= 2000) { JsonObject d = curDragon(); if (!d.isNull()) resetDragon(d); touching = false; waitRelease(); needRedraw = true; }
  }
  if (!down && touching) {
    touching = false;
    unsigned long held = millis() - pressStart;
    if (held < 1500 && millis() - lastTouch > 180 && !onReset) { lastTouch = millis(); handleTap(tx, ty); }
  }
  if (unlockedP >= 0 && millis() - lastTouch > 180000 && !touching) { unlockedP = -1; if (screen == S_CARE) { screen = S_GALLERY; needRedraw = true; } }
  static unsigned long lastTick = 0;
  if (millis() - lastTick > 60000) { lastTick = millis(); if (screen == S_CARE) needRedraw = true; if (lairDirty) saveLair(); }
  if (needRedraw) redraw();
  delay(10);
}
