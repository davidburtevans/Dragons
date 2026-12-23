/* ============================================================
   DRAGON BOX  -  the rules of the box, with no hardware in them.
   Commands, signatures, awake hours, which sound to play and when.
   (Kept apart from DragonBox.ino so it can be tested on a computer.)

   Bluetooth service d7a60001-6f1e-4b0a-9c55-0d1a6b0c5e01
     ...0002  STATUS  read    who the box is, its settings, the result of the last command, a fresh nonce
     ...0003  COMMAND write   [op][auth][payload...][signature, 8 bytes]
   The signature is the first 8 bytes of HMAC-SHA256(key, nonce + op + auth + payload).
   The nonce is random, belongs to one connection and is used once, so a recorded command
   can't be played back later.
     auth 0 = play key  (travels in the quest code: can only ask for sounds)
     auth 1 = owner key (stays on the Quest Leader's phone: settings)
     auth 2 = none      (only on a box nobody has added yet)
   ============================================================ */
#pragma once
#include <stdint.h>
#include <string.h>

#define DB_PROTO 1
#define DB_NSOUND 22

/* ---------------- SHA-256 and HMAC ---------------- */
namespace dbsha {
static const uint32_t K[64] = {
  0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
  0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
  0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
  0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
static inline uint32_t rr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
struct Sha { uint32_t h[8]; uint8_t b[64]; uint32_t n; uint64_t len; };
static void block(Sha &s) {
  uint32_t w[64], v[8];
  for (int i = 0; i < 16; i++) w[i] = (uint32_t)s.b[i*4] << 24 | (uint32_t)s.b[i*4+1] << 16 | (uint32_t)s.b[i*4+2] << 8 | s.b[i*4+3];
  for (int i = 16; i < 64; i++) w[i] = w[i-16] + (rr(w[i-15],7) ^ rr(w[i-15],18) ^ (w[i-15] >> 3)) + w[i-7] + (rr(w[i-2],17) ^ rr(w[i-2],19) ^ (w[i-2] >> 10));
  memcpy(v, s.h, 32);
  for (int i = 0; i < 64; i++) {
    uint32_t t1 = v[7] + (rr(v[4],6) ^ rr(v[4],11) ^ rr(v[4],25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i];
    uint32_t t2 = (rr(v[0],2) ^ rr(v[0],13) ^ rr(v[0],22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
    v[7] = v[6]; v[6] = v[5]; v[5] = v[4]; v[4] = v[3] + t1; v[3] = v[2]; v[2] = v[1]; v[1] = v[0]; v[0] = t1 + t2;
  }
  for (int i = 0; i < 8; i++) s.h[i] += v[i];
}
static void init(Sha &s) { static const uint32_t H[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19}; memcpy(s.h, H, 32); s.n = 0; s.len = 0; }
static void add(Sha &s, const uint8_t *p, size_t n) { s.len += n; while (n--) { s.b[s.n++] = *p++; if (s.n == 64) { block(s); s.n = 0; } } }
static void done(Sha &s, uint8_t out[32]) {
  uint64_t bits = s.len * 8; uint8_t x = 0x80; add(s, &x, 1); x = 0; while (s.n != 56) add(s, &x, 1);
  uint8_t l[8]; for (int i = 0; i < 8; i++) l[i] = bits >> (56 - 8 * i); add(s, l, 8);
  for (int i = 0; i < 8; i++) for (int j = 0; j < 4; j++) out[i*4+j] = s.h[i] >> (24 - 8 * j);
}
static void hmac16(const uint8_t key[16], const uint8_t *a, size_t an, const uint8_t *b, size_t bn, uint8_t out[32]) {
  uint8_t pad[64]; Sha s; memset(pad, 0x36, 64); for (int i = 0; i < 16; i++) pad[i] ^= key[i];
  init(s); add(s, pad, 64); add(s, a, an); add(s, b, bn); done(s, out);
  for (int i = 0; i < 64; i++) pad[i] ^= 0x36 ^ 0x5c;
  init(s); add(s, pad, 64); add(s, out, 32); done(s, out);
}
}

/* ---------------- sounds and cues ---------------- */
enum { S_HUFF1, S_HUFF2, S_WARN1, S_WARN2, S_WHISTLE1, S_WHISTLE2, S_SNIFF1, S_SNIFF2, S_CHIME, S_PLAYFUL, S_PURR, S_SHIMMER,
       S_GRUMBLE1, S_GRUMBLE2, S_GRUMBLE3, S_GRUMBLE4, S_BOG1, S_BOG2, S_CACTUS, S_FOGHORN, S_SPIDER, S_WIGHT };
struct Cue { uint8_t id, first, count; uint8_t pct; uint8_t kind; };   // pct: speed and pitch, 100 = as recorded. kind: 0 calling, 1 something happened. (index.html has the same list)
static const Cue CUES[] = {
  {1, S_WHISTLE1, 2, 100, 0}, {2, S_SHIMMER, 1, 100, 0},
  {10, S_GRUMBLE1, 4, 100, 0}, {11, S_PURR, 1, 100, 0},  {12, S_PURR, 1, 100, 1},      // calm: waiting, close, found
  {20, S_PLAYFUL, 1, 100, 0},  {21, S_PURR, 1, 100, 0},  {22, S_PLAYFUL, 1, 100, 1},   // playful
  {30, S_GRUMBLE1, 4, 85, 0},  {31, S_WARN1, 2, 100, 0}, {32, S_HUFF1, 2, 100, 1},     // aggressive
  {40, S_SNIFF1, 2, 100, 0},   {41, S_PURR, 1, 115, 0},  {42, S_PURR, 1, 115, 1},      // curious
  {50, S_BOG1, 2, 100, 1}, {51, S_SPIDER, 1, 100, 1}, {52, S_FOGHORN, 1, 100, 1}, {53, S_WIGHT, 1, 100, 1}, {54, S_CACTUS, 1, 100, 1},
  {60, S_CHIME, 1, 100, 1} };
static const uint8_t SIZE_PCT[5] = {120, 100, 90, 85, 80};   // small, medium, large, extra large, titan
static inline const Cue *findCue(uint8_t id) { for (auto &c : CUES) if (c.id == id) return &c; return nullptr; }

/* ---------------- settings, kept in the box's memory ---------------- */
struct BoxConfig {
  uint8_t ver = 1, claimed = 0;
  uint8_t owner[16] = {0}, play[16] = {0};
  uint8_t vol = 70;              // 0 to 100
  uint16_t onMin = 480, offMin = 1200;   // awake from / until, minutes after midnight; the same = always awake
  int16_t tz = 0;                // minutes to add to UTC
  uint8_t sensor = 0;            // 0 none, 1 motion (PIR), 2 beam
  uint8_t cue = 1, size = 1;     // what the box's own sensor plays
  char name[21] = {0};
};

enum { OP_PLAY = 1, OP_CLAIM = 0x10, OP_CONFIG = 0x11, OP_IDENTIFY = 0x13, OP_RELEASE = 0x14, OP_SLEEP = 0x15 };
enum { RES_NONE = 0, RES_OK = 1, RES_SIG = 2, RES_BUSY = 3, RES_FORMAT = 4, RES_UNCLAIMED = 5, RES_CLAIMED = 6, RES_ASLEEP = 7 };
enum { F_CLAIMED = 1, F_PLAYING = 2, F_LOWBATT = 4, F_ASLEEP = 8, F_CLOCK = 16, F_MOTION = 32 };

struct BoxHal {   // what the box needs from the hardware
  virtual void random(uint8_t *p, size_t n) = 0;
  virtual uint32_t ms() = 0;                    // since power on
  virtual uint32_t epoch() = 0;                 // seconds since 1970, or 0 if the clock was never set
  virtual void setEpoch(uint32_t t) = 0;
  virtual void saveConfig() = 0;
  virtual void play(uint8_t sound, uint16_t pct, uint8_t vol) = 0;
  virtual bool playing() = 0;
  virtual uint16_t batteryMv() = 0;             // 0 = can't tell
};

static const uint32_t STAY_UP = 10 * 60 * 1000UL;   // after power on or the leader's phone: stay awake this long
static const uint32_t GAP_CALL = 8000, GAP_EVENT = 3000, GAP_SENSOR = 30000, MOTION_HOLD = 10000;

class BoxCore {
public:
  BoxHal &hal; BoxConfig cfg; uint8_t id[2] = {0, 0};
  uint32_t awakeUntil = 0; bool lowBatt = false; uint32_t syncedAt = 0;   // syncedAt: epoch of the last clock setting
  struct Conn { uint16_t h; bool used; uint8_t nonce[8]; uint8_t result; } conns[4] = {};
  BoxCore(BoxHal &h) : hal(h) {}

  /* ---- awake hours ---- */
  void stayUp() { awakeUntil = hal.ms() + STAY_UP; if (!awakeUntil) awakeUntil = 1; }
  bool extraTime() { if (awakeUntil && (int32_t)(awakeUntil - hal.ms()) <= 0) awakeUntil = 0; return awakeUntil != 0; }
  bool inHours() {
    uint32_t t = hal.epoch(); if (!t || cfg.onMin == cfg.offMin) return true;   // clock not set: better awake than missing the quest
    // the box's clock drifts while it sleeps, so start early and finish late by up to 20 minutes the longer it's been since a phone set it
    uint32_t since = syncedAt && t > syncedAt ? t - syncedAt : 0; int slack = since / 60 * 3 / 100; if (slack > 20) slack = 20;
    int on = cfg.onMin, off = cfg.offMin, len = (off - on + 1440) % 1440 + 2 * slack; if (len >= 1440) return true;
    int m = (int)(((int64_t)t / 60 + cfg.tz) % 1440); if (m < 0) m += 1440;
    return (m - on + slack + 2 * 1440) % 1440 < len;
  }
  bool awake() { return extraTime() || (cfg.claimed && inHours()); }   // a box nobody has added sleeps after its 10 minutes

  /* ---- playing ---- */
  uint8_t lastVar[256] = {0}; uint32_t lastPlay = 0; bool everPlayed = false; uint32_t lastEvent = 0; bool everEvent = false; uint32_t lastSensor = 0; bool everSensor = false;
  uint8_t cue(uint8_t cueId, uint8_t size, bool fromSensor) {
    const Cue *c = findCue(cueId); if (!c) return RES_FORMAT;
    uint32_t now = hal.ms();
    if (c->kind ? everEvent && now - lastEvent < GAP_EVENT : everPlayed && now - lastPlay < GAP_CALL) return RES_BUSY;   // finding something interrupts the calling
    if (fromSensor && everSensor && now - lastSensor < GAP_SENSOR) return RES_BUSY;
    if (fromSensor) { lastSensor = now; everSensor = true; }
    uint8_t v = 0;
    if (c->count > 1) { uint8_t r; hal.random(&r, 1); uint8_t last = lastVar[cueId];   // never the same one twice running
      if (last) { v = r % (c->count - 1); if (v >= last - 1) v++; } else v = r % c->count; lastVar[cueId] = v + 1; }
    uint16_t pct = c->pct; if (cueId >= 10 && cueId < 50) pct = pct * SIZE_PCT[size < 5 ? size : 1] / 100;
    lastPlay = now; everPlayed = true; if (c->kind) { lastEvent = now; everEvent = true; }
    hal.play(c->first + v, pct, cfg.vol); return RES_OK;
  }
  uint32_t motionAt = 0; bool everMotion = false;   // the phones use this to tell that someone is right at the box
  void motion() { motionAt = hal.ms(); everMotion = true; }
  bool moving() { if (everMotion && hal.ms() - motionAt >= MOTION_HOLD) everMotion = false; return everMotion; }
  void sensorTripped() { motion(); if (cfg.claimed && cfg.sensor && awake() && !lowBatt) cue(cfg.cue, cfg.size, true); }

  /* ---- Bluetooth ---- */
  Conn *conn(uint16_t h, bool make = true) {
    for (auto &c : conns) if (c.used && c.h == h) return &c;
    if (make) for (auto &c : conns) if (!c.used) { c.used = true; c.h = h; c.result = RES_NONE; hal.random(c.nonce, 8); return &c; }
    return nullptr;
  }
  void closed(uint16_t h) { Conn *c = conn(h, false); if (c) { c->used = false; memset(c->nonce, 0, 8); } }
  uint8_t percent() {
    static const uint16_t mv[] = {3400, 3550, 3650, 3700, 3750, 3800, 3870, 3950, 4030, 4110, 4170}; uint16_t v = hal.batteryMv();
    if (!v) return 255; if (v <= mv[0]) return 0; for (int i = 1; i < 11; i++) if (v < mv[i]) return (i - 1) * 10 + 10 * (v - mv[i-1]) / (mv[i] - mv[i-1]); return 100;
  }
  uint8_t flags() { return (cfg.claimed ? F_CLAIMED : 0) | (hal.playing() ? F_PLAYING : 0) | (lowBatt || percent() < 10 ? F_LOWBATT : 0) | (awake() ? 0 : F_ASLEEP) | (hal.epoch() ? F_CLOCK : 0) | (moving() ? F_MOTION : 0); }
  size_t advert(uint8_t *o) { o[0] = 0xFF; o[1] = 0xFF; o[2] = id[0]; o[3] = id[1]; o[4] = flags(); o[5] = percent(); o[6] = DB_PROTO; o[7] = cfg.sensor; return 8; }   // 0xFFFF: the "no company" number
  size_t status(uint16_t h, uint8_t *o) {
    Conn *c = conn(h); if (!c) return 0;
    size_t n = 0; auto p16 = [&](uint16_t v) { o[n++] = v; o[n++] = v >> 8; };
    o[n++] = DB_PROTO; o[n++] = c->result; memcpy(o + n, c->nonce, 8); n += 8; o[n++] = id[0]; o[n++] = id[1];
    o[n++] = flags(); o[n++] = percent(); p16(hal.batteryMv()); uint32_t t = hal.epoch(); p16(t); p16(t >> 16);
    o[n++] = cfg.vol; p16(cfg.onMin); p16(cfg.offMin); p16(cfg.tz); o[n++] = cfg.sensor; o[n++] = cfg.cue; o[n++] = cfg.size;
    size_t l = strnlen(cfg.name, 20); o[n++] = l; memcpy(o + n, cfg.name, l); return n + l;
  }
  static uint32_t g32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
  static uint16_t g16(const uint8_t *p) { return p[0] | (uint16_t)p[1] << 8; }
  void clock(uint32_t t) {   // every signed command carries the phone's time
    if (t < 1700000000UL) return; uint32_t now = hal.epoch(), d = now > t ? now - t : t - now;
    if (!now || d > 2) hal.setEpoch(t); syncedAt = t;
  }
  uint8_t command(uint16_t h, const uint8_t *d, size_t n) {
    Conn *c = conn(h); if (!c) return RES_FORMAT;
    uint8_t r = run(c, d, n); c->result = r; hal.random(c->nonce, 8); return r;   // used once, right or wrong
  }
private:
  uint8_t run(Conn *c, const uint8_t *d, size_t n) {
    if (n < 10 || n > 90) return RES_FORMAT;
    uint8_t op = d[0], auth = d[1]; const uint8_t *p = d + 2; size_t pn = n - 10;
    if (auth == 2) { if (cfg.claimed) return RES_CLAIMED; if (op != OP_CLAIM && op != OP_IDENTIFY) return RES_UNCLAIMED; }
    else {
      if (!cfg.claimed) return RES_UNCLAIMED;
      if (auth > 2 || (auth == 0 && op != OP_PLAY)) return RES_SIG;
      uint8_t mac[32]; dbsha::hmac16(auth ? cfg.owner : cfg.play, c->nonce, 8, d, n - 8, mac);
      uint8_t diff = 0; for (int i = 0; i < 8; i++) diff |= mac[i] ^ d[n - 8 + i]; if (diff) return RES_SIG;
    }
    if (auth) stayUp();
    switch (op) {
      case OP_PLAY:       // cue, size, time (4)
        if (pn < 6) return RES_FORMAT; clock(g32(p + 2)); if (auth == 0 && !awake()) return RES_ASLEEP; return cue(p[0], p[1], false);
      case OP_CLAIM:      // owner key (16), play key (16)
        if (auth != 2) return RES_CLAIMED; if (pn < 32) return RES_FORMAT; memcpy(cfg.owner, p, 16); memcpy(cfg.play, p + 16, 16); cfg.claimed = 1; stayUp(); hal.saveConfig(); return RES_OK;
      case OP_CONFIG: {   // time (4), minutes from UTC (2), volume, awake from (2), until (2), sensor, cue, size, name
        if (pn < 15) return RES_FORMAT; size_t l = p[14]; if (l > 20 || pn < 15 + l) return RES_FORMAT;
        uint16_t on = g16(p + 7), off = g16(p + 9); if (on > 1439 || off > 1439 || p[6] > 100 || p[11] > 2 || !findCue(p[12]) || p[13] > 4) return RES_FORMAT;
        clock(g32(p)); cfg.tz = (int16_t)g16(p + 4); cfg.vol = p[6]; cfg.onMin = on; cfg.offMin = off; cfg.sensor = p[11]; cfg.cue = p[12]; cfg.size = p[13];
        memset(cfg.name, 0, 21); memcpy(cfg.name, p + 15, l); hal.saveConfig(); return RES_OK; }
      case OP_IDENTIFY:   hal.play(S_CHIME, 100, cfg.vol < 50 ? 50 : cfg.vol); lastPlay = hal.ms(); everPlayed = true; return RES_OK;
      case OP_RELEASE:    forget(); return RES_OK;
      case OP_SLEEP:      awakeUntil = 0; return RES_OK;
    }
    return RES_FORMAT;
  }
public:
  void forget() { cfg = BoxConfig(); stayUp(); hal.saveConfig(); }   // back to new: anyone can add it again
};
