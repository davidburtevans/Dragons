// Dragons, Dragons, Dragons service worker: keeps the app, map tiles and dragon pictures available offline.
var APP = 'ddd-app-v43';
var TILES = 'ddd-tiles-v2';   // v2: map pieces saved with their real size (v1 is deleted on update)
var ART = 'ddd-art-v1';
var FILES = ['./', './index.html', './manifest.json', './icon-192.png', './icon-512.png',
  './lib/leaflet.js', './lib/leaflet.css', './lib/qrcode.js', './lib/dragons.js', './lib/wmm.js', './lib/jsqr.js', './lib/pako.js', './lib/capacitor.js', './lib/meshcore.js',
  './lib/fonts/uncial.woff2', './lib/icons/bog.png', './lib/icons/web.png', './lib/icons/mist.png', './lib/icons/spider.png', './lib/icons/wight.png', './lib/icons/cactus.png', './lib/icons/bog-map.png', './lib/icons/web-map.png', './lib/icons/mist-map.png', './lib/icons/spider-map.png', './lib/icons/wight-map.png', './lib/icons/cactus-map.png', './lib/fonts/fell.woff2', './lib/fonts/fell-italic.woff2',
  './art/backgrounds/B_D_0.png', './art/backgrounds/B_D_1.png', './art/backgrounds/B_D_2.png', './art/backgrounds/B_D_3.png', './art/backgrounds/B_D_4.png', './art/backgrounds/B_D_5.png', './art/backgrounds/B_N_0.png', './art/backgrounds/B_N_1.png', './art/backgrounds/B_N_2.png', './art/backgrounds/B_N_3.png', './art/backgrounds/B_N_4.png', './art/backgrounds/B_N_5.png', './art/backgrounds/B_N_S.png', './art/backgrounds/B_DDD.png', './art/backgrounds/B_H.png', './art/backgrounds/B_N.png'];
var TILE_HOSTS = ['basemap.nationalmap.gov', 'elevation.nationalmap.gov'];

self.addEventListener('install', function (e) {
  // cache: 'reload' skips the browser's own short-term copies, so a new version never saves old files
  e.waitUntil(caches.open(APP).then(function (c) { return c.addAll(FILES.map(function (u) { return new Request(u, { cache: 'reload' }); })); }));
  self.skipWaiting();
});

self.addEventListener('activate', function (e) {
  e.waitUntil(caches.keys().then(function (keys) {
    return Promise.all(keys.filter(function (k) { return k !== APP && k !== TILES && k !== ART; }).map(function (k) { return caches.delete(k); }));
  }));
  self.clients.claim();
});

/* Map pieces are fetched the "cors" way so Chrome sees their real size. Fetched the "no-cors" way, Chrome counts
   every piece as about 7 MB of storage for privacy reasons. If a map server ever refuses, fall back to no-cors. */
function tileFetch(u) {
  return fetch(new Request(u, { mode: 'cors', credentials: 'omit' })).then(function (r) { if (!r.ok) throw new Error('status'); return r; })
    .catch(function () { return fetch(u, { mode: 'no-cors' }); });
}
function isTile(u) { return TILE_HOSTS.some(function (h) { return u.indexOf(h) !== -1; }); }

self.addEventListener('fetch', function (e) {
  var url = e.request.url;
  // Map tiles: saved copy first, otherwise download and save
  if (isTile(url)) {
    e.respondWith(caches.open(TILES).then(function (c) {
      return c.match(url).then(function (hit) {
        return hit || tileFetch(url).then(function (res) {
          if (res && (res.ok || res.type === 'opaque')) c.put(url, res.clone());
          return res;
        });
      });
    }));
    return;
  }
  // Dragon pictures and the catalog: network first so new pictures show up, saved copy when offline
  if (url.indexOf('/art/') !== -1) {
    var key = url.split('?')[0];
    e.respondWith(caches.open(ART).then(function (c) {
      return fetch(e.request).then(function (res) { if (res && res.ok) c.put(key, res.clone()); return res; })
        .catch(function () { return c.match(key); });
    }));
    return;
  }
  // messages go straight to the relay
  if (url.indexOf('ntfy.sh') !== -1 || e.request.method !== 'GET') return;
  // the version check always asks the website
  if (url.indexOf('version.json') !== -1) { e.respondWith(fetch(e.request)); return; }
  // The app itself: saved copy first so it works with no internet
  e.respondWith(caches.match(e.request, { ignoreSearch: true }).then(function (hit) { return hit || fetch(e.request); }));
});

// The page asks us to save a list of map tiles (or a dragon picture) for offline use; we report progress back.
self.addEventListener('message', function (e) {
  if (!e.data || e.data.type !== 'tiles') return;
  var urls = e.data.urls || [], port = e.ports && e.ports[0], done = 0, failed = 0, i = 0;
  var isArt = urls.length > 0 && urls[0].indexOf('/art/') !== -1;
  function report(fin) { if (port) port.postMessage({ done: done, failed: failed, total: urls.length, finished: !!fin }); }
  e.waitUntil(caches.open(isArt ? ART : TILES).then(function (c) {
    function next() {
      if (i >= urls.length) return Promise.resolve();
      var u = urls[i++];
      return c.match(u).then(function (hit) {
        if (hit) return;
        return (isArt ? fetch(u) : tileFetch(u)).then(function (res) {
          if (isArt && !res.ok) throw new Error('missing');
          return c.put(u, res);
        });
      }).catch(function () { failed++; }).then(function () { done++; if (done % 10 === 0) report(false); return next(); });
    }
    var workers = [];
    for (var w = 0; w < 6; w++) workers.push(next());
    return Promise.all(workers).then(function () { report(true); });
  }));
});

// tapping a message notification opens the app on that group's messages
self.addEventListener('notificationclick', function (e) {
  e.notification.close();
  var gid = e.notification.data && e.notification.data.gid;
  e.waitUntil(self.clients.matchAll({ type: 'window', includeUncontrolled: true }).then(function (cs) {
    if (cs.length) { cs[0].postMessage({ t: 'openchat', gid: gid }); return cs[0].focus(); }
    return self.clients.openWindow('./');
  }));
});
