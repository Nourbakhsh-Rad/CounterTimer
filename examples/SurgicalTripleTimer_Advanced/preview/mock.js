/* Sample data for the offline preview. Never uploaded to the ESP32.
   Edit it to try other names, states and values. */
(function () {
  const names = ['Surgery', 'Ischemia', 'Anesthesia'];
  const alerts = [60, 10, 30];
  const timers = [{ state: 'run', base: 754000, at: Date.now() }, { state: 'pause', base: 95000, at: 0 }, { state: 'idle', base: 0, at: 0 }];
  const events = [['up 0:12:40', 'B PAUSE 00:01:35 (keypad)'], ['up 0:00:04', 'System ready']];
  const look = { jalali: 0, tz: '<+0330>-3:30', ntp: { enabled: true, server1: 'pool.ntp.org', server2: 'time.nist.gov', minutes: 60 }, title: ['#00E5FF', '#FFD600', '#FF80AB'], value: ['#FFFFFF', '#FFFFFF', '#FFFFFF'], date: '#B0BEC5', dim: ['#4E5B66', '#6B5B2E', '#6B4A55'], time: '#69F0AE' };
  let offset = 0;   // ms added to the browser clock by "Set clock"
  let source = 'RTC';

  const pad = (n) => String(n).padStart(2, '0');
  const ms = (t) => t.base + (t.state === 'run' ? Date.now() - t.at : 0);
  const hms = (v) => { const s = Math.floor(v / 1000); return pad(Math.floor(s / 3600)) + ':' + pad(Math.floor(s / 60) % 60) + ':' + pad(s % 60); };

  function clock() {
    const d = new Date(Date.now() + offset);
    const p = new Intl.DateTimeFormat(look.jalali ? 'en-US-u-ca-persian' : 'en-US', { year: 'numeric', month: '2-digit', day: '2-digit' }).formatToParts(d);
    const get = (type) => p.find((x) => x.type === type).value;
    return { date: get('year') + '/' + get('month') + '/' + get('day'), time: pad(d.getHours()) + ':' + pad(d.getMinutes()) + ':' + pad(d.getSeconds()), source, rtc: true, ntpAgo: 1260 };
  }

  function command(i, cmd) {
    const t = timers[i];
    const active = t.state === 'run' || t.state === 'pause';
    if (cmd === 'start' && !active) Object.assign(t, { state: 'run', base: 0, at: Date.now() });
    else if (cmd === 'pause' && t.state === 'run') Object.assign(t, { base: ms(t), state: 'pause' });
    else if (cmd === 'resume' && t.state === 'pause') Object.assign(t, { state: 'run', at: Date.now() });
    else if (cmd === 'stop' && active) Object.assign(t, { base: ms(t), state: 'stop' });
    else if (cmd === 'reset') Object.assign(t, { base: 0, state: 'idle' });
    else return;
    events.unshift([clock().time, 'ABC'[i] + ' ' + cmd.toUpperCase() + ' ' + hms(ms(t)) + ' (web)']);
  }

  const config = {
    network: { ethDhcp: true, wifiSsid: 'Office-WiFi', wifiDhcp: true },
    security: { webUiPasswordEnabled: false, webUiUsername: 'admin', webUiTlsEnabled: false },
    system: { logLevel: 3 },
    device: { name: 'surgical-timer', apMinutes: 3 },
    ui: { sound: true, remote: true, brightness: 80, alertLedSec: 5, stopHoldMs: 500, resetHoldMs: 1500 },
  };
  names.forEach((name, i) => { config['timer' + 'ABC'[i]] = { name, alertMin: alerts[i], beeps: i + 1 }; });

  window.MOCK = {
    auth: false,
    device: { deviceId: 'STT', deviceName: 'Surgical Triple Timer', deviceDesc: 'Offline preview', about: 'Offline preview.', vendor: 'SHN', designer: 'Sh. Nourbakhsh Rad', designerContact: 'Sh.Nourbakhsh@gmail.com', fwVersion: '1.0.0', hwVersion: '1.0',
      webVersion: '1.0.0', devVersion: '1.0', hasEthernet: false, minPassword: 6, secrets: ['network.wifiPass', 'device.apPassword'] },
    config,
    get status() {
      const list = timers.map((t, i) => ({ label: 'ABC'[i], name: config['timer' + 'ABC'[i]].name, state: t.state, ms: ms(t), text: hms(ms(t)), alertMin: config['timer' + 'ABC'[i]].alertMin }));
      return { hostname: 'surgical-timer', macAddress: 'AA:BB:CC:11:22:33', wifiLinked: true, wifiRssi: -55,
        wifi: { ip: '192.168.1.20', mask: '255.255.255.0', gateway: '192.168.1.1', dns: '192.168.1.1' },
        uptimeSec: 760, freeHeap: 150000, resetReason: 'Power on', otaAvailable: false,
        cards: list.map((t) => ({ label: t.label + ' - ' + t.name, value: t.text, sub: t.state, kind: t.state === 'run' ? 'ok' : t.state === 'pause' ? 'warn' : 'off' })),
        info: [['Remote control', config.ui.remote ? 'Allowed' : 'Disabled'], ['Access point', 'On, off in 2:41']],
        surgical: { remote: config.ui.remote, sound: config.ui.sound, health: 'ok', healthText: 'All systems normal', timers: list, events, clock: clock(), look } };
    },
    scan: [{ ssid: 'Office-WiFi', rssi: -52, secure: true }],
    onAction(name, d) {
      if (name === 'timer') (d.id < 0 ? [0, 1, 2] : [d.id]).forEach((i) => command(i, d.id < 0 && d.cmd === 'pause' && !timers.some((t) => t.state === 'run') ? 'resume' : d.cmd));
      if (name === 'clear_log') events.length = 0;
      if (name === 'look') Object.assign(look, d);
      if (name === 'clock' && d.syncNow) return;
      if (name === 'clock') { offset = (d.epoch ? d.epoch * 1000 : new Date(d.y, d.mo - 1, d.d, d.h, d.mi).getTime()) - Date.now(); source = 'Web'; }
    },
  };
})();
