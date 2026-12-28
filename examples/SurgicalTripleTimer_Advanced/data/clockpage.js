/* "Clock & Colors" page. Inputs are filled once per visit, so status updates
   never overwrite what is being edited. */
'use strict';

(function () {
  const ZONES = [['Tehran', '<+0330>-3:30'], ['UTC', 'UTC0'], ['Dubai', '<+04>-4'], ['Istanbul', '<+03>-3'],
    ['London', 'GMT0BST,M3.5.0/1,M10.5.0'], ['Central Europe', 'CET-1CEST,M3.5.0,M10.5.0/3'],
    ['US Eastern', 'EST5EDT,M3.2.0,M11.1.0']];

  const color = (id, label, v) => `<div class="field"><label for="${id}">${label}</label><div class="ctl">
    <input type="color" id="${id}" value="${esc(v)}" style="width:100%;height:2.4rem"></div></div>`;
  const field = (id, label, control) => `<div class="field"><label for="${id}">${label}</label><div class="ctl">${control}</div></div>`;
  const now = (c) => c.date + '  ' + c.time + '  (source: ' + c.source + (c.rtc ? ', DS3231 found' : ', no DS3231') + ')';

  // Same layout as the TFT, so colors and calendar can be checked before saving.
  function dateText(c, jalali) {
    if (jalali === (S.status || {}).surgical?.look.jalali) return c.date;
    const p = new Intl.DateTimeFormat(jalali ? 'en-US-u-ca-persian' : 'en-US', { year: 'numeric', month: '2-digit', day: '2-digit' })
      .formatToParts(new Date());
    const get = (type) => p.find((x) => x.type === type).value;
    return get('year') + '/' + get('month') + '/' + get('day');
  }

  function drawScreen(g) {
    const rows = g.timers.map((t, i) => `<div style="margin-top:.5rem">
      <div style="color:${esc($('#ckT' + i).value)};font-size:1rem">${esc(t.name)}</div>
      <div style="color:${esc($('#ckV' + i).value)};font-size:2rem;line-height:1.1">${dimHtml(t.text, $('#ckD' + i).value)}</div></div>`).join('');
    $('#ckScreen').innerHTML = `<div style="display:flex;justify-content:space-between;border-bottom:1px solid #444;padding-bottom:.3rem">
      <span style="color:${esc($('#ckDate').value)}">${esc(dateText(g.clock, Number($('#ckCal').value)))}</span>
      <span style="color:${esc($('#ckTime').value)}">${esc(g.clock.time)}</span></div>${rows}`;
  }

  const HOST = /^[A-Za-z0-9.-]{0,39}$/;
  const ago = (s) => s < 0 ? 'not yet (needs the router connection)' : s < 90 ? s + ' s ago' : s < 5400 ? Math.round(s / 60) + ' min ago' : Math.round(s / 3600) + ' h ago';
  const ntpNow = (c) => 'Last sync: ' + ago(c.ntpAgo);

  const send = (name, body, done) => Panel.action(name, body).then(
    () => { toast(done); setTimeout(() => refreshStatus().catch(() => {}), 1200); },
    (e) => toast(e.message, true));

  function draw(s, el) {
    const g = s.surgical;
    const L = g.look;
    el.innerHTML = `<div class="ckRoot"><div class="form"><div class="formHead"><h3>Display preview</h3></div>
      <div id="ckScreen" style="background:#000;font-family:monospace;padding:.8rem;border-radius:6px;max-width:20rem;margin:auto"></div>
      <p class="note">Shows unsaved choices. Press Save to apply them to the device.</p></div><div class="forms">
      <div class="form"><div class="formHead"><h3>Clock</h3></div>
        <p class="note" id="ckNow"></p>
        <div class="buttons"><button class="btn primary" id="ckSync">Use this browser's time</button></div>
        ${field('ckSet', 'Set manually (Gregorian, device time zone)', '<input type="datetime-local" id="ckSet">')}
        <div class="buttons"><button class="btn" id="ckManual">Set clock</button></div></div>
      <div class="form"><div class="formHead"><h3>Date and time zone</h3></div>
        ${field('ckCal', 'Calendar', `<select id="ckCal"><option value="0">Gregorian</option><option value="1">Jalali</option></select>`)}
        ${field('ckZone', 'Time zone preset', `<select id="ckZone"><option value="">Custom</option>${ZONES.map(([n, v]) => `<option value="${esc(v)}">${n}</option>`).join('')}</select>`)}
        ${field('ckTz', 'POSIX TZ string', `<input type="text" id="ckTz" maxlength="47" value="${esc(L.tz)}">`)}</div>
      <div class="form"><div class="formHead"><h3>Time synchronization (NTP)</h3></div>
        ${field('ckNtpOn', 'NTP', `<select id="ckNtpOn"><option value="1">Enabled</option><option value="0">Disabled</option></select>`)}
        ${field('ckNtp1', 'Server 1 (name or IPv4)', `<input type="text" id="ckNtp1" placeholder="pool.ntp.org or 192.168.1.10" maxlength="39" value="${esc(L.ntp.server1)}" autocomplete="off">`)}
        ${field('ckNtp2', 'Server 2 (optional)', `<input type="text" id="ckNtp2" placeholder="name or IPv4" maxlength="39" value="${esc(L.ntp.server2)}" autocomplete="off">`)}
        ${field('ckNtpMin', 'Interval (minutes)', `<input type="number" id="ckNtpMin" min="1" max="1440" value="${esc(L.ntp.minutes)}">`)}
        <p class="note" id="ckNtpNow"></p>
        <p class="note">NTP works only while the device is connected to a router with internet. The DS3231 keeps the time in between.</p>
        <div class="buttons"><button class="btn" id="ckNtpSync">Sync now</button></div></div>
      ${g.timers.map((t, i) => `<div class="form"><div class="formHead"><h3>Timer ${esc(t.label)} colors</h3></div>
        ${color('ckT' + i, 'Title', L.title[i])}${color('ckV' + i, 'Value', L.value[i])}${color('ckD' + i, 'Inactive (leading zeros)', L.dim[i])}</div>`).join('')}
      <div class="form"><div class="formHead"><h3>Date and time colors</h3></div>
        ${color('ckDate', 'Date', L.date)}${color('ckTime', 'Time', L.time)}
        <p class="note">Colors apply to the TFT and this panel. The OLED is monochrome. The TFT background is black.</p></div>
    </div><div class="buttons"><button class="btn primary" id="ckSave">Save</button></div></div>`;

    $('#ckNow').textContent = now(g.clock);
    $('#ckNtpOn').value = L.ntp.enabled ? '1' : '0';
    $('#ckNtpNow').textContent = ntpNow(g.clock);
    $('#ckNtpSync').onclick = () => send('clock', { syncNow: true }, 'Sync requested.');
    $('#ckCal').value = String(L.jalali);
    $('#ckZone').value = ZONES.some(([, v]) => v === L.tz) ? L.tz : '';
    drawScreen(g);
    el.querySelectorAll('input[type=color], #ckCal').forEach((n) => { n.oninput = () => drawScreen(S.status.surgical); });
    $('#ckZone').onchange = (e) => { if (e.target.value) $('#ckTz').value = e.target.value; };
    $('#ckTz').oninput = () => { $('#ckZone').value = ''; };
    $('#ckSync').onclick = () => send('clock', { epoch: Math.floor(Date.now() / 1000) }, 'Clock sent.');
    $('#ckManual').onclick = () => {
      const m = /^(\d+)-(\d+)-(\d+)T(\d+):(\d+)/.exec($('#ckSet').value);
      if (!m) { toast('Pick a date and time first.', true); return; }
      const [y, mo, d, h, mi] = m.slice(1).map(Number);
      send('clock', { y, mo, d, h, mi }, 'Clock sent.');
    };
    $('#ckSave').onclick = () => {
      const s1 = $('#ckNtp1').value.trim(), s2 = $('#ckNtp2').value.trim(), min = Number($('#ckNtpMin').value);
      if (!HOST.test(s1) || !HOST.test(s2)) { toast('NTP server: a host name or an IPv4 address.', true); return; }
      if ($('#ckNtpOn').value === '1' && !s1 && !s2) { toast('Enter at least one NTP server, or disable NTP.', true); return; }
      if (!Number.isInteger(min) || min < 1 || min > 1440) { toast('NTP interval must be 1-1440 minutes.', true); return; }
      save();
    };
    const save = () => send('look', {
      jalali: Number($('#ckCal').value), tz: $('#ckTz').value.trim(),
      title: g.timers.map((t, i) => $('#ckT' + i).value), value: g.timers.map((t, i) => $('#ckV' + i).value),
      date: $('#ckDate').value, time: $('#ckTime').value, dim: g.timers.map((t, i) => $('#ckD' + i).value),
      ntp: { enabled: $('#ckNtpOn').value === '1', server1: $('#ckNtp1').value.trim(), server2: $('#ckNtp2').value.trim(), minutes: Number($('#ckNtpMin').value) },
    }, 'Saved.');
  }

  Panel.addPage({ id: 'clock', title: 'Clock & Colors', icon: '\u25D4', desc: 'Clock, calendar, time zone and colors.',
    async render(el) { const s = S.status || await refreshStatus(); if (s && s.surgical) draw(s, el); },
    onStatus(s, el) {
      if (!s || !s.surgical) return;
      if (!el.querySelector('.ckRoot')) draw(s, el);
      else { $('#ckNow').textContent = now(s.surgical.clock); $('#ckNtpNow').textContent = ntpNow(s.surgical.clock); drawScreen(s.surgical); }
    },
  }, 'network');
})();
