// The only things the web app can ask the Windows app for. Nothing else from Windows is reachable from the page.
const { contextBridge, ipcRenderer } = require('electron');
contextBridge.exposeInMainWorld('jrDesktop', {
  isDesktop: true,
  // reconnect to the Bluetooth radio with this name, without anyone picking it from a list
  bleReconnect: (name) => ipcRenderer.invoke('jr-ble-reconnect', String(name || '')),
  // the first time: the list of radios found, and the one the person picked
  onBleDevices: (cb) => { ipcRenderer.removeAllListeners('jr-ble-devices'); ipcRenderer.on('jr-ble-devices', (e, list) => cb(list)); },
  chooseBle: (id) => ipcRenderer.send('jr-ble-choose', String(id || '')),
  // the message relay, reached by the app (see main.js)
  http: (url, method, body) => ipcRenderer.invoke('jr-http', { url: String(url), method: String(method || 'GET'), body: body == null ? '' : String(body) }),
  // pairing: Windows asks for the radio's PIN (or to confirm one)
  onBlePair: (cb) => { ipcRenderer.removeAllListeners('jr-ble-pair'); ipcRenderer.on('jr-ble-pair', (e, d) => cb(d)); },
  answerPair: (confirmed, pin) => ipcRenderer.send('jr-ble-pair-answer', { confirmed: !!confirmed, pin: String(pin || '') }),
  // USB: remember which radio to pick next time
  preferUsb: (vid, pid) => ipcRenderer.send('jr-usb-prefer', Number(vid) || 0, Number(pid) || 0),
  setStartWithWindows: (on) => ipcRenderer.send('jr-login-item', !!on),
  getStartWithWindows: () => ipcRenderer.invoke('jr-login-item-get')
});
