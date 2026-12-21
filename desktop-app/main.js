// Jackrabbit for Windows.
// A window that shows the Jackrabbit web app from its GitHub site (so it updates with every normal update),
// plus what a home bridge needs and a browser tab can't do:
//  - picks the remembered MeshCore radio by itself (Bluetooth or USB), so it reconnects after a restart
//  - starts with Windows, keeps running in the tray when the window is closed, and keeps the computer awake
const { app, BrowserWindow, Tray, Menu, ipcMain, powerSaveBlocker, shell, session, nativeImage, net } = require('electron');
const path = require('path');
const fs = require('fs');

const SITE = 'https://davidburtevans.github.io/Dragons/';
const SITE_ORIGIN = new URL(SITE).origin;
let win = null, tray = null, quitting = false;
let bleWanted = '', bleCallback = null, bleTimer = null, bleList = [], bleSent = '', bleSentAt = 0, pairCallback = null;
const prefFile = () => path.join(app.getPath('userData'), 'prefs.json');
function prefs() { try { return JSON.parse(fs.readFileSync(prefFile(), 'utf8')); } catch (e) { return {}; } }
function savePrefs(p) { try { fs.writeFileSync(prefFile(), JSON.stringify(p)); } catch (e) {} }

// Web Bluetooth's reconnect pieces are still marked experimental in Chromium
app.commandLine.appendSwitch('enable-experimental-web-platform-features');
if (!app.requestSingleInstanceLock()) { app.quit(); }
app.on('second-instance', () => { if (win) { win.show(); win.focus(); } });

function ours(url) { try { return new URL(url).origin === SITE_ORIGIN; } catch (e) { return false; } }

function createWindow() {
  win = new BrowserWindow({
    width: 480, height: 900, title: 'Jackrabbit', icon: path.join(__dirname, 'icon.png'), autoHideMenuBar: true,
    webPreferences: {
      preload: path.join(__dirname, 'preload.js'),
      contextIsolation: true, nodeIntegration: false, sandbox: true,
      backgroundThrottling: false   // the bridge keeps working while the window is hidden
    }
  });
  win.loadURL(SITE);
  // only this app's own site opens here; other links open in the normal browser
  win.webContents.setWindowOpenHandler(({ url }) => { if (/^https:\/\//.test(url)) shell.openExternal(url); return { action: 'deny' }; });
  win.webContents.on('will-navigate', (e, url) => { if (!ours(url)) { e.preventDefault(); if (/^https:\/\//.test(url)) shell.openExternal(url); } });
  win.on('close', (e) => { if (!quitting) { e.preventDefault(); win.hide(); } });   // closing hides it to the tray

  // Bluetooth: Windows apps get no radio picker of their own. Reconnecting: take the remembered radio as soon as
  // it shows up. First time: send the list to the page, which shows it, and use the one picked.
  win.webContents.on('select-bluetooth-device', (event, devices, callback) => {
    event.preventDefault();
    bleList = devices.map((d) => ({ id: d.deviceId, name: d.deviceName || 'Unnamed radio' }));
    if (bleCallback !== callback) { bleCallback = callback; clearTimeout(bleTimer); bleTimer = setTimeout(() => { if (bleCallback) { const cb = bleCallback; bleCallback = null; cb(''); } }, 30000); }
    if (bleWanted) {
      const hit = devices.find((d) => d.deviceName === bleWanted);
      if (hit) { const cb = bleCallback; bleCallback = null; clearTimeout(bleTimer); cb(hit.deviceId); }
      return;
    }
    // Windows reports radios many times a second: only pass the list on when it changes (at most twice a second),
    // or the page gets so busy redrawing it that taps don't land
    const sig = JSON.stringify(bleList);
    if (sig !== bleSent && Date.now() - bleSentAt > 500) { bleSent = sig; bleSentAt = Date.now(); win.webContents.send('jr-ble-devices', bleList); }
  });
  ipcMain.removeAllListeners('jr-ble-choose');
  ipcMain.on('jr-ble-choose', (e, id) => { bleSent = ''; if (bleCallback) { const cb = bleCallback; bleCallback = null; clearTimeout(bleTimer); cb(id || ''); } });
}

// The message relay, reached from the app itself instead of the web page. The page's own requests can fail
// ("Failed to fetch") when the relay answers without the headers a browser needs, for example when it asks to slow down.
// Only the relay's address is allowed here.
ipcMain.handle('jr-http', async (e, o) => {
  const url = String(o && o.url || '');
  if (!/^https:\/\/ntfy\.sh\//.test(url)) return { status: 0, error: 'not allowed', headers: {}, text: '' };
  const method = o.method === 'POST' ? 'POST' : 'GET';
  const ctl = new AbortController(); const t = setTimeout(() => ctl.abort(), 20000);
  try {
    const r = await net.fetch(url, { method, body: method === 'POST' ? String(o.body || '') : undefined, headers: method === 'POST' ? { 'Content-Type': 'text/plain' } : {}, signal: ctl.signal });
    const text = (await r.text()).slice(0, 2000000);
    return { status: r.status, headers: { 'retry-after': r.headers.get('retry-after') || '' }, text };
  } catch (err) { return { status: 0, error: String(err && err.message || err), headers: {}, text: '' }; }
  finally { clearTimeout(t); }
});
ipcMain.handle('jr-ble-reconnect', async (e, name) => {
  // ask the page to open the radio "as if tapped" (Bluetooth needs that), and pick the one with this name
  bleWanted = name || '';
  try { await win.webContents.executeJavaScript('window.__jrBleOpen ? window.__jrBleOpen() : Promise.reject(new Error("not ready"))', true); }
  finally { bleWanted = ''; }
  return true;
});
ipcMain.on('jr-usb-prefer', (e, vid, pid) => { const p = prefs(); p.usb = { vid, pid }; savePrefs(p); });
ipcMain.on('jr-login-item', (e, on) => { app.setLoginItemSettings({ openAtLogin: !!on, args: ['--hidden'] }); const p = prefs(); p.login = !!on; savePrefs(p); buildTray(); });
ipcMain.handle('jr-login-item-get', () => app.getLoginItemSettings().openAtLogin);

function setupPermissions() {
  const s = session.defaultSession;
  // Bluetooth pairing: MeshCore radios ask for a PIN (123456 unless it was changed). Windows asks the app, so the page shows the question.
  if (s.setBluetoothPairingHandler) s.setBluetoothPairingHandler((details, callback) => {
    pairCallback = callback;
    if (win) win.webContents.send('jr-ble-pair', { kind: details.pairingKind, pin: details.pin || '' });
  });
  ipcMain.removeAllListeners('jr-ble-pair-answer');
  ipcMain.on('jr-ble-pair-answer', (e, ans) => { if (pairCallback) { const cb = pairCallback; pairCallback = null; cb(ans && ans.confirmed ? { confirmed: true, pin: String(ans.pin || '') } : { confirmed: false }); } });
  // the radio (USB serial and Bluetooth) and notifications, only for this app's own site
  s.setPermissionCheckHandler((wc, permission, origin) => ours(origin || '') && ['serial', 'bluetooth', 'notifications', 'geolocation', 'clipboard-sanitized-write'].includes(permission));
  s.setPermissionRequestHandler((wc, permission, cb, details) => cb(ours(details.requestingUrl || '') && ['notifications', 'geolocation', 'clipboard-sanitized-write', 'media'].includes(permission)));
  s.setDevicePermissionHandler((details) => ours(details.origin || '') && (details.deviceType === 'serial' || details.deviceType === 'bluetooth'));
  // USB: no picker on Windows either: take the remembered radio, else the first USB serial port
  s.on('select-serial-port', (event, portList, wc, callback) => {
    event.preventDefault();
    const want = prefs().usb || {};
    const pick = portList.find((p) => Number(p.vendorId) === want.vid && Number(p.productId) === want.pid) || portList.find((p) => p.vendorId) || portList[0];
    callback(pick ? pick.portId : '');
  });
}

function buildTray() {
  const icon = nativeImage.createFromPath(path.join(__dirname, 'icon.png')).resize({ width: 16, height: 16 });
  if (!tray) { tray = new Tray(icon); tray.setToolTip('Jackrabbit'); tray.on('click', () => { if (win) { win.show(); win.focus(); } }); }
  tray.setContextMenu(Menu.buildFromTemplate([
    { label: 'Show Jackrabbit', click: () => { win.show(); win.focus(); } },
    { label: 'Start with Windows', type: 'checkbox', checked: app.getLoginItemSettings().openAtLogin, click: (m) => { app.setLoginItemSettings({ openAtLogin: m.checked, args: ['--hidden'] }); } },
    { label: 'Download a newer Windows app', click: () => shell.openExternal('https://github.com/davidburtevans/Dragons/releases') },
    { type: 'separator' },
    { label: 'Quit (stops the bridge)', click: () => { quitting = true; app.quit(); } }
  ]));
}

app.whenReady().then(() => {
  setupPermissions();
  // first run: start with Windows (a bridge should come back after updates and restarts)
  const p = prefs(); if (p.login === undefined) { app.setLoginItemSettings({ openAtLogin: true, args: ['--hidden'] }); p.login = true; savePrefs(p); }
  powerSaveBlocker.start('prevent-app-suspension');   // keeps the computer from sleeping; the screen can still turn off
  createWindow(); buildTray();
  if (process.argv.includes('--hidden')) win.hide();
});
app.on('before-quit', () => { quitting = true; });
app.on('window-all-closed', (e) => { /* stays in the tray */ });
