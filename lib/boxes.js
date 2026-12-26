/* Dragon boxes: small Bluetooth sound boxes hidden along a quest (see box/).

   This file holds the boxes' radio, their keys, all the dragon and trap sounds, "hot or cold",
   and the Settings page for boxes. index.html calls it through window.BX.

   Who plays what: sounds that say WHERE something is come from the box; sounds about WHAT HAPPENED TO YOU
   come from the phone. With no box (or one that doesn't answer), the phone plays the box's part too.

   Keys: the Quest Leader's phone makes one secret, and works out an owner key and a play key for each box from it.
   A quest code carries only what's needed for the play keys, so trackers can ask for sounds but not change a box. */
(function () {
  var SVC = 'd7a60001-6f1e-4b0a-9c55-0d1a6b0c5e01', STA = 'd7a60002-6f1e-4b0a-9c55-0d1a6b0c5e01', CMD = 'd7a60003-6f1e-4b0a-9c55-0d1a6b0c5e01';
  var OP = { play: 1, claim: 0x10, config: 0x11, identify: 0x13, release: 0x14 };
  var OK = 1, SIG = 2, BUSY = 3, UNCLAIMED = 5, CLAIMED = 6, ASLEEP = 7;
  var FT60 = 18.3, NEAR = -60, NEARS = [[-50, 'Touching it'], [-60, 'Right next to it (about 5 ft)'], [-70, 'A few steps away (about 15 ft)']];   // signal needed to find a box. The distances are rough: they change with the phone, the box and the trees

  /* ---------------- bytes, SHA-256, HMAC (worked out here so quest codes can be made without waiting) ---------------- */
  function hex(a) { var s = ''; for (var i = 0; i < a.length; i++) s += (a[i] < 16 ? '0' : '') + a[i].toString(16); return s; }
  function unhex(s) { s = String(s || '').replace(/[^0-9a-f]/gi, ''); var a = []; for (var i = 0; i + 1 < s.length; i += 2) a.push(parseInt(s.substr(i, 2), 16)); return a; }
  function text(s) { return unescape(encodeURIComponent(s)).split('').map(function (c) { return c.charCodeAt(0); }); }
  var SK = [], SH = [];
  (function () {   // the SHA-256 constants: fractions of the cube and square roots of the first primes
    var frac = function (x) { return ((x - Math.floor(x)) * 4294967296) | 0; };
    for (var n = 2; SK.length < 64; n++) { var p = true; for (var f = 2; f * f <= n; f++) if (n % f === 0) { p = false; break; } if (p) { if (SH.length < 8) SH.push(frac(Math.sqrt(n))); SK.push(frac(Math.cbrt(n))); } }
  })();
  function sha(m) {
    var h = SH.slice(), l = m.length, b = m.concat([128]); while (b.length % 64 !== 56) b.push(0);
    b.push(0, 0, 0, 0, (l * 8 >>> 24) & 255, (l * 8 >>> 16) & 255, (l * 8 >>> 8) & 255, l * 8 & 255);
    var rr = function (x, n) { return (x >>> n) | (x << (32 - n)); };
    for (var o = 0; o < b.length; o += 64) {
      var w = [], v = h.slice(), i;
      for (i = 0; i < 16; i++) w[i] = (b[o + i * 4] << 24) | (b[o + i * 4 + 1] << 16) | (b[o + i * 4 + 2] << 8) | b[o + i * 4 + 3];
      for (; i < 64; i++) { var x = w[i - 15], y = w[i - 2]; w[i] = (w[i - 16] + (rr(x, 7) ^ rr(x, 18) ^ (x >>> 3)) + w[i - 7] + (rr(y, 17) ^ rr(y, 19) ^ (y >>> 10))) | 0; }
      for (i = 0; i < 64; i++) {
        var t1 = (v[7] + (rr(v[4], 6) ^ rr(v[4], 11) ^ rr(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + SK[i] + w[i]) | 0;
        var t2 = ((rr(v[0], 2) ^ rr(v[0], 13) ^ rr(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]))) | 0;
        v = [(t1 + t2) | 0, v[0], v[1], v[2], (v[3] + t1) | 0, v[4], v[5], v[6]];
      }
      for (i = 0; i < 8; i++) h[i] = (h[i] + v[i]) | 0;
    }
    var out = []; h.forEach(function (q) { out.push(q >>> 24, (q >>> 16) & 255, (q >>> 8) & 255, q & 255); }); return out;
  }
  function hmac(key, msg) {
    var i = [], o = []; for (var k = 0; k < 64; k++) { i.push((key[k] || 0) ^ 0x36); o.push((key[k] || 0) ^ 0x5c); }
    return sha(o.concat(sha(i.concat(msg))));
  }
  function k16(key, label) { return hmac(key, text(label)).slice(0, 16); }

  /* ---------------- keys ---------------- */
  function master(make) {
    var m = unhex(load('jr.boxkey')); if (m.length === 16) return m;
    if (!make) return null;
    m = Array.from(crypto.getRandomValues(new Uint8Array(16))); save('jr.boxkey', hex(m)); return m;
  }
  function questKey() {   // the key in the quest code: every play key in this quest comes from it
    var k = unhex(hunt.bk); if (k.length === 16) return k;
    var m = master(); return m ? k16(m, 'quests') : null;
  }
  function playKey(id) { var k = questKey(); return k ? k16(k, 'play' + id) : null; }
  function ownerKey(id, make) { var m = master(make); return m ? k16(m, 'owner' + id) : null; }

  /* ---------------- the radio ---------------- */
  var NB = null, ready = null, scanning = false, scanAt = 0, lastAny = 0, reasons = {}, holdTill = 0, heard = {}, onHear = [];
  function radioOK() { return !!NATIVE; }
  function init() {
    if (ready) return ready;
    NB = NB || nplug('BluetoothLe');
    ready = NB.initialize({ androidNeverForLocation: true }).then(function () {
      if (!init.on) { init.on = true; return NB.addListener('onScanResult', gotAdvert); }
    }).then(function () { return NB.isEnabled(); }).then(function (r) { if (r && r.value === false) throw new Error('Bluetooth is off'); BX.err = ''; });
    ready.catch(function (e) { ready = null; init.wait = Date.now() + 30000; BX.err = /denied/i.test(e && e.message) ? 'Bluetooth permission is off for this app. Turn it on in the phone\u2019s Settings.' : (e && e.message) || 'Bluetooth isn\u2019t available'; });
    return ready;
  }
  function gotAdvert(r) {
    var a = unhex(r && r.manufacturerData && r.manufacturerData['65535']); if (a.length < 6 || a[4] !== 1) return;
    var id = hex(a.slice(0, 2)).toUpperCase(), h = heard[id] = heard[id] || { id: id, sm: null }, now = Date.now(), rs = +r.rssi;
    lastAny = now;
    if (rs < 0 && rs > -127) { var k = h.sm == null || now - h.t > 6000 ? 1 : 0.25; h.sm = h.sm == null ? rs : h.sm + (rs - h.sm) * k; }   // signal strength jumps around: smooth it
    h.t = now; h.dev = r.device && r.device.deviceId; h.claimed = !!(a[2] & 1); h.playing = !!(a[2] & 2); h.low = !!(a[2] & 4); h.asleep = !!(a[2] & 8); if (a[2] & 32) h.moved = now; h.batt = a[3] > 100 ? null : a[3]; h.sensor = a[5];
    onHear.forEach(function (f) { f(id, h); });
  }
  function scanCheck() {   // scan only while something needs it, and start again if Android has quietly stopped
    var want = Object.keys(reasons).some(function (k) { return reasons[k]; }), now = Date.now();
    if (!want) { if (scanning) { scanning = false; if (NB) NB.stopLEScan().catch(function () {}); } return; }
    if (now < holdTill || !radioOK() || now < (init.wait || 0)) return;
    if (scanning && now - scanAt < 20 * 60000 && now - Math.max(lastAny, scanAt) < 60000) return;
    scanning = true; scanAt = now;
    init().then(function () { return NB.requestLEScan({ services: [SVC], allowDuplicates: true, scanMode: 2 }); }).catch(function () { scanning = false; init.wait = Math.max(init.wait || 0, Date.now() + 10000); });
  }
  function need(why, on) { if (!!reasons[why] === !!on) return; reasons[why] = !!on; scanCheck(); }
  function fresh(id, ms) { var h = heard[id]; return h && Date.now() - h.t < (ms || 12000) ? h : null; }
  function waitHear(id, ms) {
    if (fresh(id, heard[id] && heard[id].asleep ? 900 : 8000)) return Promise.resolve(heard[id]);   // a sleeping box only listens for a second
    return new Promise(function (ok, no) {
      var f = function (i) { if (i === id) { end(); ok(heard[id]); } }, t = setTimeout(function () { end(); no(new Error('not heard')); }, ms);
      var end = function () { clearTimeout(t); onHear.splice(onHear.indexOf(f), 1); }; onHear.push(f);
    });
  }
  function bytesOf(v) { return unhex(v && v.value); }
  function readStatus(dev) {
    return NB.read({ deviceId: dev, service: SVC, characteristic: STA }).then(function (v) {
      var a = bytesOf(v); if (a.length < 31) throw new Error('odd answer');
      var u = function (i) { return a[i] | a[i + 1] << 8; };
      return { res: a[1], nonce: a.slice(2, 10), id: hex(a.slice(10, 12)).toUpperCase(), flags: a[12], batt: a[13] > 100 ? null : a[13], mv: u(14) };
    });
  }
  var line = Promise.resolve();   // one box at a time
  /* connect, send one or more signed commands, hang up. cmds: [{op, auth (0 play, 1 owner, 2 none), data, key}]. Gives back the last result. */
  function talk(id, cmds, opt) {
    opt = opt || {};
    var job = function () {
      if (opt.off) throw new Error('too late');
      return init().then(function () { return waitHear(id, opt.wait || 1500); }).then(function (h) {
        var dev = h.dev, res = 0;
        var go = function (tries) { return NB.connect({ deviceId: dev, timeout: 5000 }).catch(function (e) { if (!tries || opt.off) throw e; return NB.disconnect({ deviceId: dev }).catch(function () {}).then(function () { return go(tries - 1); }); }); };
        return go(1).then(function () { return readStatus(dev); }).then(function (st) {
          return cmds.reduce(function (p, c) {
            return p.then(function (st) {
              if (opt.off) throw new Error('too late');
              var m = [c.op, c.auth].concat(c.data || []), mac = c.auth === 2 ? [0, 0, 0, 0, 0, 0, 0, 0] : hmac(c.key, st.nonce.concat(m)).slice(0, 8);
              return NB.write({ deviceId: dev, service: SVC, characteristic: CMD, value: hex(m.concat(mac)) }).then(function () { return readStatus(dev); })
                .then(function (s2) { res = s2.res; if (res !== OK) { var e = new Error('refused'); e.res = res; throw e; } return s2; });
            });
          }, Promise.resolve(st));
        }).then(function (st) { NB.disconnect({ deviceId: dev }).catch(function () {}); return { res: res, st: st }; },
          function (e) { return NB.disconnect({ deviceId: dev }).catch(function () {}).then(function () { throw e; }); });
      });
    };
    var p = line.then(job, job); line = p.catch(function () {}); return p;
  }
  function t4() { var t = Math.round(Date.now() / 1000); return [t & 255, (t >>> 8) & 255, (t >>> 16) & 255, (t >>> 24) & 255]; }
  function le(v) { return [v & 255, (v >> 8) & 255]; }

  /* ask a box for a sound. Answers true if the box is making a sound (this one, or one another phone just asked for). */
  function play(id, cue, size, ms) {
    var key = playKey(id); if (!key || !radioOK() || !fresh(id)) return Promise.resolve(false);
    var opt = {}, t;
    var late = new Promise(function (ok) { t = setTimeout(function () { opt.off = true; ok(false); }, ms || 4000); });
    return Promise.race([late, talk(id, [{ op: OP.play, auth: 0, key: key, data: [cue, size].concat(t4()) }], opt).then(function () { return true; }, function (e) { return e && e.res === BUSY; })])
      .then(function (v) { clearTimeout(t); return v; });
  }

  /* ---------------- sounds on the phone ---------------- */
  /* All 22 sounds are in one file, lib/boxsounds.mp3: [start, length] in seconds. Same order as box_core.h. */
  var AT = [[0.3, 1.646], [2.246, 1.246], [3.792, 1.901], [5.993, 2.151], [8.444, 1.468], [10.212, 1.356], [11.868, 1.721], [13.888, 1.803], [15.991, 0.906], [17.197, 1.787], [19.284, 2.277], [21.861, 1.264], [23.425, 1.381], [25.106, 1.61], [27.016, 1.452], [28.768, 1.542], [30.61, 1.68], [32.59, 1.803], [34.693, 1.311], [36.304, 2.212], [38.816, 0.788], [39.904, 2.051]];
  /* cue: [first sound, how many versions, speed %]. The same list is in box_core.h. */
  var CUES = { 1: [4, 2, 100], 2: [11, 1, 100], 10: [12, 4, 100], 11: [10, 1, 100], 12: [10, 1, 100], 20: [9, 1, 100], 21: [10, 1, 100], 22: [9, 1, 100],
    30: [12, 4, 85], 31: [2, 2, 100], 32: [0, 2, 100], 40: [6, 2, 100], 41: [10, 1, 115], 42: [10, 1, 115], 50: [16, 2, 100], 51: [20, 1, 100], 52: [19, 1, 100], 53: [21, 1, 100], 54: [18, 1, 100], 60: [8, 1, 100] };
  var SIZEPCT = [120, 100, 90, 85, 80], SIZES = ['small', 'medium', 'large', 'extra-large', 'titan'], PERS = { calm: 10, playful: 20, aggressive: 30, curious: 40 };
  var HAZCUE = { bog: 50, web: 51, spider: 51, mist: 52, wight: 53, cactus: 54 };
  var CALL = 1, SIDE = 2, CHIME = 60;
  var buf = null, loading = null, myCtx = null, lastVar = {};
  function ctx() { if (audio) return audio; if (!myCtx) try { myCtx = new (window.AudioContext || window.webkitAudioContext)(); } catch (e) {} return myCtx; }
  function loadSounds() {
    if (buf || loading) return loading; var c = ctx(); if (!c) return null;
    loading = fetch('lib/boxsounds.mp3').then(function (r) { if (!r.ok) throw new Error('missing'); return r.arrayBuffer(); }).then(function (b) { return new Promise(function (ok, no) { c.decodeAudioData(b, ok, no); }); })
      .then(function (b) { buf = b; }).catch(function () {}).then(function () { loading = null; }); return loading;
  }
  /* plays a cue on this phone; gives back its length in seconds, or 0 if it can't play (sounds off, or not loaded yet) */
  function phone(cue, size, vol) {
    var q = CUES[cue], c = ctx(); if (SET.gsound === false || !q || !c) return 0; if (!buf) { loadSounds(); return 0; }
    var v = 0; if (q[1] > 1) { do v = Math.floor(Math.random() * q[1]); while (v === lastVar[cue]); lastVar[cue] = v; }
    try {
      if (c.resume) c.resume(); var s = c.createBufferSource(), g = c.createGain(), at = AT[q[0] + v], rate = q[2] / 100 * (cue >= 10 && cue < 50 ? SIZEPCT[size == null ? 1 : size] / 100 : 1);
      s.buffer = buf; s.playbackRate.value = rate; g.gain.value = vol || 0.8; s.connect(g); g.connect(c.destination); s.start(0, at[0], at[1] + 0.1);
      BX.played.push(cue); if (BX.played.length > 50) BX.played.shift(); return at[1] / rate;
    } catch (e) { return 0; }
  }
  function buzz() { if (typeof wakeForEvent === 'function') wakeForEvent(); if (SET.vib !== false) try { navigator.vibrate && navigator.vibrate([200, 100, 200]); } catch (e) {} }

  /* ---------------- during a quest ---------------- */
  var S = {}, sKey = '';
  function dsize() { var i = SIZES.indexOf(dragon().size.key); return i < 0 ? 1 : i; }
  function dcue(n) { return (PERS[dragon().pers.key] || 10) + n; }
  function lastSign() { return game.idx === game.order.length - 1; }
  function stopNow() { return hunt.stops[game.order[game.idx]]; }
  function playingNow() { return game && game.active && !game.paused && !game.recall && Date.now() >= game.start; }
  function gps() { return fix && Date.now() - fix.t < 40000 && fix.acc <= 50 ? fix : null; }
  function caller(key, box, cue, every, d) {   // (the side quest's item and each sign or dragon have a key of their own)
      // something calling out: from its box every so often, or once from the phone
    var s = S[key] = S[key] || { at: 0, ph: {}, fail: 0 }, now = Date.now();
    if (s.busy) return;
    if (!box || !radioOK()) { if (!s.ph[cue] && phone(cue, dsize())) s.ph[cue] = 1; return; }
    if (now - s.at < (s.cue === cue ? every : 9) * 1000) return;
    var h = fresh(box); if (h && h.playing) { s.at = now; s.cue = cue; return; }
    s.busy = true; s.at = now; s.cue = cue;
    play(box, cue, dsize()).then(function (ok) {
      s.busy = false; if (ok) { s.fail = 0; return; }
      s.at = Date.now() - (every - 4) * 1000;   // try again soon
      if (++s.fail >= 2 && playingNow() && !s.ph[cue] && gps() && d <= FT60 && phone(cue, dsize())) s.ph[cue] = 1;   // close enough that it should have answered
    });
  }
  function tick() {
    var on = !!(game && game.active && !game.paused), any = hunt.stops.concat(hunt.quests || [], hunt.hazards || []).some(function (x) { return x.bx; });
    need('game', on && any && radioOK()); uiTick(); scanCheck();
    if (!on || !playingNow()) return;
    if (!buf) loadSounds();
    var k = game.start + '|' + game.player; if (k !== sKey) { sKey = k; S = {}; }
    if (!hotTimer) hotBeep();
    stuck();
    var f = gps(); if (!f || !$('ov').classList.contains('hidden') || game.freezeUntil > Date.now() || game.cactus) return;
    if (game.aq < 0) {
      var s = stopNow(); if (s) {
        var d = dist(f, s), r = (+s.r || 12) * (game.rmult || 1), h = s.bx && fresh(s.bx, 8000), strong = h && h.sm >= -75 && d <= 40 + f.acc;   // a strong signal counts even when GPS is unsure
        if (lastSign()) { if (d <= (s.bx ? Math.max(FT60, r + 6) : Math.max(30, r + 18)) || strong) { var near = d <= (s.bx ? 9 : r + 6) || (h && h.sm >= -66 && strong); caller('d' + game.idx, s.bx, dcue(near ? 1 : 0), near ? 12 : 20, d); } }
        else if (d <= Math.max(FT60, r + 6) || strong) caller('s' + game.idx, s.bx, CALL, 20, d);
      }
    } else {   // on a side quest: the hidden item calls
      var q = hunt.quests[game.aq], dq = q ? dist(f, { lat: q.ilat, lon: q.ilon }) : 1e9, hq = q && q.bx && fresh(q.bx, 8000);
      if (dq <= FT60 || (hq && hq.sm >= -75 && dq <= 40 + f.acc)) caller('q' + game.aq, q.bx, SIDE, 15, dq);
    }
  }
  function stuck() {   // while the bog holds you or the wight has you, their sounds go on, from the phone
    var now = Date.now(), c = now < (game.bogUntil || 0) ? 50 : now < (game.flipUntil || 0) ? 53 : 0;
    if (!c) { stuck.at = 0; return; } if (!stuck.at) { stuck.at = now; return; }
    if (now - stuck.at > 12000) { stuck.at = now; phone(c, 1, 0.5); }
  }
  /* index.html calls these when something happens */
  function reward(pattern) { if (phone(CHIME, 1)) buzz(); else beep(pattern); }
  function sideStart() { if (phone(SIDE, 1)) buzz(); else beep([523, 784]); }   // a side quest pops up: on the phone
  function sideFound(q) {   // its item is found: from the box hidden with it
    var tones = [784, 988, 1175, 1568]; if (!q || !q.bx || !fresh(q.bx)) { reward(tones); return; }
    buzz(); play(q.bx, CHIME, 1, 3000).then(function (ok) { if (!ok && !phone(CHIME, 1)) beep(tones); });
  }
  function hazard(h) {
    var c = HAZCUE[h.type], here = function () { if (!phone(c, 1)) beep([392, 330, 262]); };
    stuck.at = Date.now(); buzz();
    if (h.type === 'mist' || !h.bx || !fresh(h.bx)) { here(); return; }
    play(h.bx, c, 1, 3000).then(function (ok) { if (!ok) here(); });
  }
  function caught(fanfare) {   // the dragon's own reaction, then the phone's fanfare
    buzz(); var s = stopNow() || hunt.stops[game.order[game.order.length - 1]], c = dcue(2), z = dsize();
    var here = function () { var len = phone(c, z); setTimeout(fanfare, len * 1000); };
    if (!s || !s.bx || !fresh(s.bx) || (fix && dist(fix, s) > 80)) { here(); return; }
    play(s.bx, c, z, 3000).then(function (ok) { if (ok) setTimeout(fanfare, 1500); else here(); });
  }

  /* ---------------- hot or cold (the last leg) ---------------- */
  var hotTimer = 0, HOTW = [[0.15, 'Freezing', '#2f6fb5'], [0.35, 'Cold', '#4f8fc0'], [0.5, 'Cool', '#6f9a8a'], [0.68, 'Warm', '#d09a2a'], [0.86, 'Hot', '#d0642a'], [9, 'Burning hot!', '#b3261e']];
  function hotOn() { return !!(hunt.hot && game && game.active && !game.recall && game.aq < 0 && game.order && lastSign() && Date.now() >= game.start); }
  function heat() {   // 0 (cold) to 1 (there), or null while there's nothing to go on
    var s = stopNow(); if (!s) return null;
    var f = gps(), h = s.bx && fresh(s.bx, 6000), r = Math.max(4, (+s.r || 12) * (game.rmult || 1)), d = f ? dist(f, s) : null, g = null;
    if (d != null) { if (!game.hotD || game.hotI !== game.idx) { game.hotI = game.idx; game.hotD = Math.max(60, Math.min(300, d)); } g = Math.max(0, Math.min(1, 1 - Math.log(Math.max(d, r) / r) / Math.log(Math.max(game.hotD, r * 2) / r))); }
    if (h && h.sm != null && (d == null || d <= FT60 + Math.max(10, f.acc))) { var b = Math.max(0.35, Math.min(1, 0.35 + (h.sm + 92) / 40 * 0.65)); g = g == null ? b : g * 0.3 + b * 0.7; }
    return g;
  }
  function hotDraw() {
    var el = $('hotBox'), on = hotOn(); if (!el) return on; el.classList.toggle('hidden', !on); if (!on) return false;
    var h = heat(), w = HOTW[0]; if (h != null) for (var i = 0; i < HOTW.length; i++) if (h < HOTW[i][0]) { w = HOTW[i]; break; }
    $('hotTxt').textContent = game.paused ? 'PAUSED' : h == null ? 'waiting for GPS' : w[1]; $('hotTxt').style.color = h == null ? '' : w[2];
    $('hotBar').style.width = Math.round((h || 0) * 100) + '%'; $('hotBar').style.background = w[2]; return true;
  }
  function hotBeep() {
    var h = playingNow() && hotOn() && $('ov').classList.contains('hidden') ? heat() : null; clearTimeout(hotTimer);
    if (!(game && game.active)) { hotTimer = 0; return; }
    hotTimer = setTimeout(hotBeep, h == null ? 1000 : 2200 - 1950 * h);
    if (h == null) return; hotDraw();
    if (SET.gsound === false) return; var c = ctx(); if (!c) return;
    try { if (c.resume) c.resume(); var t = c.currentTime, o = c.createOscillator(), g = c.createGain(); o.frequency.value = 420 + 620 * h; o.connect(g); g.connect(c.destination); g.gain.setValueAtTime(0.12, t); g.gain.exponentialRampToValueAtTime(0.001, t + 0.08); o.start(t); o.stop(t + 0.09); } catch (e) {}
  }
  /* Have they found it? With no box, GPS decides (inside = within the sign's circle). With a box in earshot they must be right at it:
     a strong signal, and its motion sensor (if it has one) seeing them. An extra strong signal does without the sensor.
     A small box held in a hand can sound weaker than it should, so staying with a fairly strong signal for 10 seconds counts,
     and so do 90 seconds of searching inside the circle: one weak radio can't strand anybody. */
  var hunting = { key: '', at: 0, told: false, near: 0 }, WEAK = 12;
  var AWAY = 30;   // metres outside the circle where the box still counts: GPS can be off both when hiding it and when looking
  /* for the Parent menu: what this phone knows about the box at the place they're looking for now */
  function here() {
    if (!game || !game.active || game.recall) return '';
    var b = game.aq >= 0 ? hunt.quests[game.aq] : stopNow(), what = game.aq >= 0 ? 'this item' : 'this sign'; if (!b) return '';
    if (!b.bx) return hunt.stops.concat(hunt.quests || [], hunt.hazards || []).some(function (x) { return x.bx; }) ? 'Dragon box: none at ' + what + ' in the quest on this phone.' : '';
    var nm = esc((boxGet(b.bx) || { name: 'Box ' + b.bx }).name), h = heard[b.bx], now = Date.now(), need = b.bn || NEAR;
    if (!radioOK()) return 'Dragon box: this phone can\u2019t hear boxes (only the Android app can), so GPS decides.';
    if (game.paused) return nm + ': not listening while the quest is paused.';
    if (BX.err) return nm + ': ' + esc(BX.err);
    if (!h || now - h.t > 12000) return nm + ': not heard' + (h ? ' for ' + Math.round((now - h.t) / 1000) + ' seconds' : ' yet') + '. Is it switched on and close by?';
    var f = gps(), at = game.aq >= 0 ? { lat: b.ilat, lon: b.ilon } : b, d = f ? dist(f, at) : null, far = d != null && d > (game.aq >= 0 ? 12 : +b.r || 12) + AWAY + f.acc;
    return nm + ': signal ' + Math.round(h.sm) + ' (finding it takes ' + need + ', or ' + (need - WEAK) + ' for 10 seconds)' + (h.asleep ? ', asleep' : '') + (h.sensor ? (now - (h.moved || 0) < 4000 ? ', sees you moving' : ', sees no movement') : '') +
      (d == null ? '. Waiting for GPS.' : '. You\u2019re ' + fmtDist(d) + ' from its place on the map' + (far ? ', <b>too far for it to count</b>.' : '.'));
  }
  function found(s, inside) {
    var b = s.kind === 'sign' ? stopNow() : s.kind === 'quest' ? hunt.quests[game.aq] : null, key = game.start + s.kind + game.idx + '/' + game.aq;
    if (hunting.key !== key) hunting = { key: key, at: 0, told: false, near: 0 };
    if (!b || !b.bx || !radioOK()) return inside;
    var now = Date.now(), h = fresh(b.bx, 12000); if (inside && !hunting.at) hunting.at = now;
    if (!h || h.sm == null) return inside && now - hunting.at > 8000;   // switched off, or a flat battery: GPS decides, once the box has had time to be heard
    var need = b.bn || NEAR, d = fix ? dist(fix, s) : 1e9;
    if (inside) {
      if (!hunting.told) { hunting.told = true; if (typeof msgToastLocal === 'function') msgToastLocal('It\u2019s hidden right around here. Listen for it, and get up close!', 6000); }
      if (now - hunting.at > 90000) return true;
    }
    if (h.sm >= need - WEAK && d <= (+s.r || 12) + AWAY + fix.acc) { if (!hunting.near) hunting.near = now; } else if (h.sm < need - WEAK - 3 || d > (+s.r || 12) + AWAY + fix.acc) hunting.near = 0;
    if (now - h.t > 6000 || d > (+s.r || 12) + AWAY + fix.acc) return false;
    if (hunting.near && now - hunting.near >= 10000) return true;
    return h.sm >= need + 8 || (h.sm >= need && (!h.sensor || now - (h.moved || 0) < 4000));
  }

  /* ---------------- quest codes ---------------- */
  function pack(c) {
    if (hunt.hot) c.hc = 1;
    var l = []; [hunt.stops, hunt.quests || [], hunt.hazards || []].forEach(function (a, k) { a.forEach(function (x, i) { if (x.bx) l.push([k, i, x.bx, (boxGet(x.bx) || {}).near || x.bn || NEAR]); }); });
    var k = l.length && questKey(); if (k) { c.bk = hex(k); c.bx = l; }
  }
  function unpack(o, h) {
    if (o.hc) h.hot = true; if (typeof o.bk !== 'string' || !/^[0-9a-f]{32}$/.test(o.bk)) return;
    var own = master(); if (!(own && hex(k16(own, 'quests')) === o.bk)) h.bk = o.bk;
    sArr(o.bx, 100).forEach(function (a) { if (!Array.isArray(a) || !/^[0-9A-F]{4}$/.test(a[2])) return; var x = [h.stops, h.quests, h.hazards][a[0]]; x = x && x[a[1]]; if (x) { x.bx = a[2]; x.bn = sNum(a[3], -95, -35, NEAR); } });
  }

  /* ---------------- the Quest Leader's boxes ---------------- */
  function boxes() { return load('jr.boxes') || []; }
  function boxGet(id) { return boxes().filter(function (b) { return b.id === id; })[0]; }
  function boxPut(b) { var l = boxes(), i = l.map(function (x) { return x.id; }).indexOf(b.id); if (i < 0) l.push(b); else l[i] = b; save('jr.boxes', l); }
  function boxDrop(id) { save('jr.boxes', boxes().filter(function (b) { return b.id !== id; })); each(function (x) { if (x.bx === id) delete x.bx; }); persistHunt(); }
  function each(f) { hunt.stops.forEach(function (s, i) { f(s, 'stop', i); }); (hunt.quests || []).forEach(function (q, i) { f(q, 'quest', i); }); (hunt.hazards || []).forEach(function (h, i) { f(h, 'haz', i); }); }
  function place(id) { var r = null; each(function (x, k, i) { if (x.bx === id && !r) r = { x: x, k: k, i: i }; }); return r; }
  function isLast(i) { var o = teamOrder(0); return o[o.length - 1] === i; }
  function placeTxt(p) { return !p ? 'not in this quest' : p.k === 'stop' ? (isLast(p.i) ? 'the dragon (sign ' + (p.i + 1) + ')' : 'sign ' + (p.i + 1)) : p.k === 'quest' ? 'the item in side quest ' + (p.i + 1) : 'the ' + ({ bog: 'bog', web: 'spider web', mist: 'mist', spider: 'spider', wight: 'wight', cactus: 'cactus' })[p.x.type]; }
  function sensorCue(id) {   // what the box plays when its own sensor trips
    var p = place(id); if (!p) return [1, 1]; var d = huntDragon(), z = Math.max(0, SIZES.indexOf(d.size.key));
    return p.k === 'quest' ? [SIDE, 1] : p.k === 'haz' ? [HAZCUE[p.x.type], 1] : isLast(p.i) ? [PERS[d.pers.key] || 10, z] : [CALL, 1];
  }
  function cfg(b) { var c = sensorCue(b.id); return [b.vol, b.on, b.off, b.sensor, c[0], c[1], b.name].join('|') + '|' + new Date().getTimezoneOffset(); }
  function due(b) { return b.sig !== cfg(b) || Date.now() - (b.at || 0) > 12 * 3600e3; }   // changed since the box last heard, or its clock could do with setting
  function push(b, opt) {
    var c = sensorCue(b.id), n = text(b.name).slice(0, 20), sig = cfg(b), key = ownerKey(b.id); if (!key) return Promise.reject(new Error('no key'));
    return talk(b.id, [{ op: OP.config, auth: 1, key: key, data: t4().concat(le(-new Date().getTimezoneOffset()), [b.vol], le(b.on), le(b.off), [b.sensor, c[0], c[1], n.length], n) }], opt).then(function (r) {
      var x = boxGet(b.id); if (x) { x.sig = sig; x.at = Date.now(); x.batt = r.st.batt; boxPut(x); } return r;
    });
  }
  function why(e) { return e && e.message === 'not heard' ? 'Didn\u2019t hear the box. A sleeping box wakes for a second each minute: stay close and try again.' : e && e.res === SIG ? 'This box belongs to another phone. To take it over, hold its BOOT button for 5 seconds, then add it.' : e && e.res === UNCLAIMED ? 'This box has been reset. Remove it here, then add it again.' : e && e.res === BUSY ? 'It\u2019s still playing. Try again in a few seconds.' : 'The box didn\u2019t answer. Move closer and try again.'; }
  function claim(id) {
    var h = heard[id]; note(id, 'Adding\u2026');
    var old = h && h.claimed, own = ownerKey(id, true), pk = k16(k16(master(), 'quests'), 'play' + id);
    var b = boxGet(id) || { id: id, name: 'Box ' + (boxes().length + 1), vol: 70, on: 480, off: 1200, sensor: 0 };
    (old ? Promise.resolve() : talk(id, [{ op: OP.claim, auth: 2, data: own.concat(pk) }], { wait: 70000 })).then(function () { return push(b, { wait: 70000 }); })
      .then(function (r) { b.sig = cfg(b); b.at = Date.now(); b.batt = r.st.batt; boxPut(b); note(id, ''); uiDraw(true); }).catch(function (e) { note(id, why(e)); });
  }
  function selHtml(kind, i) {   // the "Dragon box" choice on a sign, side quest, obstacle or trap
    var x = (kind === 'stop' ? hunt.stops : kind === 'quest' ? hunt.quests : hunt.hazards)[i], l = boxes(); if (!x || (!l.length && !x.bx)) return '';
    if (x.bx && !l.some(function (b) { return b.id === x.bx; })) l = l.concat([{ id: x.bx, name: 'Box ' + x.bx }]);
    return '<label>Dragon box' + (kind === 'quest' ? ' (hidden with the item)' : '') + '</label><select data-bxat="' + kind + ',' + i + '"><option value="">None: the phone plays its sounds</option>' + l.map(function (b) { return '<option value="' + b.id + '"' + (b.id === x.bx ? ' selected' : '') + '>' + esc(b.name) + '</option>'; }).join('') + '</select>';
  }
  document.addEventListener('change', function (e) {
    var a = e.target.getAttribute && e.target.getAttribute('data-bxat'); if (!a) return; a = a.split(',');
    var x = (a[0] === 'stop' ? hunt.stops : a[0] === 'quest' ? hunt.quests : hunt.hazards)[+a[1]], id = e.target.value; if (!x) return;
    if (id) { each(function (y) { if (y.bx === id) delete y.bx; }); if (boxGet(id)) delete hunt.bk; x.bx = id; } else delete x.bx; delete x.bn; if (id) x.bn = (boxGet(id) || {}).near || NEAR;
    persistHunt(); renderStops(); renderQuests(); renderHazards();
    msg(id ? (boxGet(id) || { name: 'The box' }).name + ' is now at ' + placeTxt(place(id)) + '.' + (radioOK() ? ' Keep it close for a minute while it hears about it.' : '') : 'No box there now.');
  });

  /* ---- Settings: Dragon boxes ---- */
  var notes = {}, uiOn = false, pushing = {};
  function hm(m) { return pad2(Math.floor(m / 60)) + ':' + pad2(m % 60); }
  function mh(s) { var p = String(s).split(':'); return (+p[0] * 60 + +p[1]) % 1440 || 0; }
  function note(id, t) { notes[id] = t; uiDraw(); }
  function settings() {
    if (!radioOK()) return '<p class="hint">Dragon boxes are small sound boxes you hide along a quest. Setting them up, and playing them, needs the Android app' + (APK ? '' : ' (this is the web version)') + '. On other phones and computers the phone plays the sounds itself.</p>';
    return '<p class="hint">Small sound boxes you hide along a quest. Switch a box on, stay close, and it shows up here. <a href="' + esc(BASE.replace(/[^\/]*$/, '')) + 'box/" target="_blank" rel="noopener">How to build and load one</a></p><p class="hint" id="bxErr"></p>' +
      '<div id="bxMine">' + mineHtml() + '</div><p style="margin:12px 0 4px"><b>New boxes nearby</b></p><div id="bxNear"></div>';
  }
  function mineHtml() {
    return boxes().map(function (b) {
      var always = b.on === b.off;
      return '<div class="card" data-bxc="' + b.id + '"><input data-bxf="name" maxlength="20" value="' + esc(b.name) + '" aria-label="Name"><p class="hint" style="margin:4px 0" data-bxst></p>' +
        '<label>Volume<input type="range" min="5" max="100" step="5" data-bxf="vol" value="' + b.vol + '"></label>' +
        '<label class="setchk"><input type="checkbox" data-bxf="always"' + (always ? ' checked' : '') + '><span>Always awake<br><small>Uses the battery faster</small></span></label>' +
        (always ? '' : '<div class="row"><div><label>Awake from</label><input type="time" data-bxf="on" value="' + hm(b.on) + '"></div><div><label>Until</label><input type="time" data-bxf="off" value="' + hm(b.off) + '"></div></div>') +
        '<label>Its own sensor<select data-bxf="sensor">' + ['None', 'Motion sensor (PIR)', 'Infrared beam'].map(function (n, i) { return '<option value="' + i + '"' + (i === +b.sensor ? ' selected' : '') + '>' + n + '</option>'; }).join('') + '</select></label>' +
        '<label>How close to find it<select data-bxf="near">' + NEARS.map(function (n) { return '<option value="' + n[0] + '"' + (n[0] === (b.near || NEAR) ? ' selected' : '') + '>' + n[1] + '</option>'; }).join('') + '</select></label>' +
        '<div class="row" style="margin-top:8px"><button class="small" data-bxa="beep">Beep to identify</button><button class="small" data-bxa="test">Test its sound</button><button class="small danger" data-bxa="drop">Remove</button></div></div>';
    }).join('') || '<p class="hint">You haven\u2019t added any boxes yet.</p>';
  }
  function uiDraw(all) {
    if (!$('bxNear')) return; if (all) $('bxMine').innerHTML = mineHtml();
    $('bxErr').textContent = BX.err || '';
    var mine = boxes(); mine.forEach(function (b) {
      var el = document.querySelector('[data-bxc="' + b.id + '"] [data-bxst]'), h = fresh(b.id, 70000); if (!el) return;
      var bt = h && h.batt != null ? h.batt : b.batt;
      el.textContent = [notes[b.id], (place(b.id) ? 'At ' : 'N') + placeTxt(place(b.id)).replace(/^n(?=ot in)/, ''), h ? (h.asleep ? 'asleep' : (h.sm >= -65 ? 'very close' : h.sm >= -82 ? 'nearby' : 'far off') + ' (signal ' + Math.round(h.sm) + (h.sm >= (b.near || NEAR) ? ', close enough to find' : '') + ')' + (h.sensor && Date.now() - (h.moved || 0) < 4000 ? ' \u00b7 sees you moving' : '')) : 'not heard yet', bt != null ? 'battery ' + bt + '%' + (h && h.low ? ' (charge it)' : '') : '', due(b) ? (pushing[b.id] ? 'saving\u2026' : 'waiting to save to the box') : 'saved to the box \u2713'].filter(Boolean).join(' \u00b7 ');
    });
    var near = Object.keys(heard).filter(function (id) { return fresh(id, 70000) && !mine.some(function (b) { return b.id === id; }); });
    $('bxNear').innerHTML = near.map(function (id) { var h = heard[id]; return '<div class="card" data-bxc="' + id + '"><b>Box ' + id + '</b> <span class="hint">' + (h.sm >= -65 ? 'very close' : h.sm >= -82 ? 'nearby' : 'far off') + (h.batt != null ? ' \u00b7 battery ' + h.batt + '%' : '') + (h.claimed ? ' \u00b7 already set up' : '') + '</span>' + (notes[id] ? '<p class="hint">' + esc(notes[id]) + '</p>' : '') +
      '<div class="row" style="margin-top:6px"><button class="small ember" data-bxa="add">Add this box</button>' + (h.claimed ? '' : '<button class="small" data-bxa="beep">Beep to identify</button>') + '</div></div>'; }).join('') || '<p class="hint">Listening\u2026 A box that\u2019s asleep can take a minute to show up.</p>';
  }
  function uiTick() {
    uiOn = !$('ov').classList.contains('hidden') && !!document.querySelector('.setsec[data-sec=box][open]');
    var lead = role === 'leader' && !(game && game.active) && !$('leader').classList.contains('hidden') && document.visibilityState === 'visible' && boxes().some(function (b) { return place(b.id) && due(b); });
    need('ui', uiOn && radioOK()); need('lead', lead && radioOK()); if (uiOn) uiDraw();
  }
  onHear.push(function (id, h) {   // a box of ours is in earshot and hasn't got its newest settings: send them
    if (!(uiOn || reasons.lead) || pushing[id] || !h.claimed || Date.now() < (pushing['t' + id] || 0)) return; var b = boxGet(id); if (!b || !due(b)) return;
    pushing[id] = true; pushing['t' + id] = Date.now() + 8000;
    push(b).then(function () { notes[id] = ''; }, function (e) { if (e.res) notes[id] = why(e); }).then(function () { pushing[id] = false; if (uiOn) uiDraw(); else if (boxGet(id) && !due(boxGet(id))) msg(boxGet(id).name + ' is ready.'); });
  });
  document.addEventListener('change', function (e) {
    var f = e.target.getAttribute && e.target.getAttribute('data-bxf'); if (!f) return; var c = e.target.closest('[data-bxc]'), b = c && boxGet(c.getAttribute('data-bxc')), v = e.target.value; if (!b) return;
    if (f === 'name') { b.name = v.trim().slice(0, 20) || 'Box ' + b.id; while (text(b.name).length > 20) b.name = Array.from(b.name).slice(0, -1).join(''); } else if (f === 'always') { b.on = 480; b.off = e.target.checked ? 480 : 1200; } else if (f === 'on' || f === 'off') { if (!v) return; b[f] = mh(v); } else b[f] = +v;
    if (f === 'near') { each(function (x) { if (x.bx === b.id) x.bn = b.near; }); persistHunt(); }
    boxPut(b); notes[b.id] = ''; uiDraw(f !== 'vol');
  });
  document.addEventListener('click', function (e) {
    var a = e.target.getAttribute && e.target.getAttribute('data-bxa'); if (!a) return; var id = e.target.closest('[data-bxc]').getAttribute('data-bxc'), b = boxGet(id), key = ownerKey(id);
    if (a === 'add') { claim(id); return; }
    if (a === 'drop') {
      if (e.target.textContent !== 'Tap again to remove') { e.target.textContent = 'Tap again to remove'; return; }
      note(id, 'Removing\u2026'); talk(id, [{ op: OP.release, auth: 1, key: key }], { wait: 5000 }).then(function () { if (heard[id]) heard[id].claimed = false; }, function () {}).then(function () { notes[id] = ''; boxDrop(id); delete heard[id]; uiDraw(true); }); return;
    }
    var q = b ? sensorCue(id) : null;
    note(id, 'Asking the box\u2026');
    talk(id, [a === 'beep' ? { op: OP.identify, auth: b ? 1 : 2, key: key } : { op: OP.play, auth: 1, key: key, data: q.concat(t4()) }], { wait: 65000 }).then(function () { note(id, ''); }, function (x) { note(id, why(x)); });
  });

  window.BX = { tick: tick, pack: pack, unpack: unpack, reward: reward, hazard: hazard, caught: caught, hotOn: hotOn, hotDraw: hotDraw, found: found, here: here, sideStart: sideStart, sideFound: sideFound, selHtml: selHtml, settings: settings, uiDraw: uiDraw,
    hold: function (ms) { holdTill = Date.now() + ms; if (scanning) { scanning = false; if (NB) NB.stopLEScan().catch(function () {}); } }, load: loadSounds,
    err: '', played: [], _: { sha: sha, hmac: hmac, hex: hex, heard: heard, heat: heat, CUES: CUES, SIZEPCT: SIZEPCT } };
})();
