/* Live page of the surgical triple timer: clocks, commands and event log. */
'use strict';

(function () {
  const STATE = { run: ['Running', 'ok'], pause: ['Paused', 'warn'], stop: ['Stopped', 'info'], idle: ['Ready', 'off'] };
  let clocks = [];
  let ticker = 0;

  // H:MM:SS
  function fmt(ms) {
    const s = Math.floor(ms / 1000);
    return Math.floor(s / 3600) + ':' + String(Math.floor(s / 60) % 60).padStart(2, '0') + ':' + String(s % 60).padStart(2, '0');
  }

  // The device reports the time about once per second. Between two reports the
  // clock of a running timer is advanced locally so the display stays smooth.
  function setClock(i, t) { clocks[i] = { ms: t.ms, at: performance.now(), run: t.state === 'run' }; }
  function clockText(i) {
    const c = clocks[i];
    return c ? fmt(c.ms + (c.run ? performance.now() - c.at : 0)) : '0:00:00';
  }
  function startTicker(el) {
    clearInterval(ticker);
    ticker = setInterval(() => {
      if (!el.isConnected) { clearInterval(ticker); return; }
      const dims = (S.status && S.status.surgical && S.status.surgical.look.dim) || [];
      el.querySelectorAll('[data-clock]').forEach((n) => { const i = Number(n.dataset.clock); n.innerHTML = dimHtml(clockText(i), dims[i] || '#4E5B66'); });
    }, 250);
  }

  // ---- commands ----------------------------------------------------------

  const CONFIRM = {
    stop: ['Stop', (who) => `Stop ${who}? Starting again begins from zero.`],
    reset: ['Reset', (who) => `Clear the value of ${who}?`],
  };

  function send(id, cmd) {
    return Panel.action('timer', { id, cmd }).then(
      () => { toast('Command sent.'); setTimeout(() => refreshStatus().then(refreshView, () => {}), 1200); },
      (e) => toast(e.message, true));
  }

  function run(id, cmd) {
    const c = CONFIRM[cmd];
    if (!c) { send(id, cmd); return; }
    const t = S.status && S.status.surgical.timers[id];
    const who = id < 0 ? 'all timers' : 'timer ' + (t ? t.label : '');
    modal(c[0] + ' ' + who, c[1](who), c[0], true, () => send(id, cmd));
  }

  // ---- live tab ----------------------------------------------------------

  const btn = (cmd, label, cls, extra) => `<button class="btn ${cls || ''}" data-cmd="${cmd}" ${extra || ''}>${label}</button>`;

  function drawLive(s, el) {
    const g = s.surgical;
    const blocks = g.timers.map((t, i) => `<div class="form" data-i="${i}">
      <div class="formHead"><h3>Timer ${esc(t.label)}</h3><span data-state></span></div>
      <div style="background:#000;border-radius:6px;padding:.6rem .8rem"><div data-title></div>
      <div class="metric" data-clock="${i}" style="font-size:2.4rem">0:00:00</div></div>
      <p class="note" data-alert></p>
      <div class="buttons">${btn('start', 'Start', 'primary')}${btn('pause', 'Pause', '', 'data-toggle')}${btn('stop', 'Stop', 'danger')}${btn('reset', 'Reset', 'danger')}</div>
    </div>`).join('');
    const all = `<div class="form" data-i="-1">
      <div class="formHead"><h3>All timers</h3></div>
      <div class="buttons">${btn('start', 'Start all', 'primary')}${btn('pause', 'Pause / resume all')}${btn('stop', 'Stop all', 'danger')}${btn('reset', 'Reset all', 'danger')}</div>
    </div>`;
    el.innerHTML = `<style>.stRoot .btn[data-cmd], .stRoot .btn[data-cmd]:hover { border-color: var(--pb); }
        .stRoot .btn[data-cmd] { font-size: 13px; }
        .stRoot .form:not([data-i="-1"]) .buttons { flex-wrap: nowrap; }
        .stRoot .form:not([data-i="-1"]) .btn { flex: 1; padding: 8px 4px; min-width: 0; }</style>
      <div class="stRoot"><div data-notice></div><div class="forms">${blocks}</div>${all}</div>`;
    el.querySelectorAll('[data-cmd]').forEach((b) => {
      b.onclick = () => run(Number(b.closest('[data-i]').dataset.i), b.dataset.cmd);
    });
    updateLive(s, el);
    startTicker(el);
  }

  function updateLive(s, el) {
    const g = s.surgical;
    const notice = [];
    if (!g.remote) notice.push('Remote control is disabled on the Setup page. Timers can only be controlled with the keypad.');
    if (g.health !== 'ok') notice.push('System: ' + esc(g.healthText));
    el.querySelector('[data-notice]').innerHTML = notice.length ? callout(notice.join('<br>')) : '';

    g.timers.forEach((t, i) => {
      setClock(i, t);
      const box = el.querySelector(`[data-i="${i}"]`);
      const st = STATE[t.state] || STATE.idle;
      const title = box.querySelector('[data-title]');
      title.textContent = t.name;
      title.style.color = g.look.title[i];
      box.querySelector('[data-clock]').style.color = g.look.value[i];
      box.querySelector('[data-state]').innerHTML = badge(st[0], st[1]);
      box.querySelector('[data-alert]').textContent = t.alertMin ? 'Alert every ' + t.alertMin + ' min' : 'No periodic alert';
      const set = (cmd) => box.querySelector(`[data-cmd="${cmd}"]`);
      const toggle = box.querySelector('[data-toggle]');
      toggle.dataset.cmd = t.state === 'pause' ? 'resume' : 'pause';
      toggle.textContent = t.state === 'pause' ? 'Resume' : 'Pause';
      set('start').disabled = !g.remote || !(t.state === 'idle' || t.state === 'stop');
      toggle.disabled = !g.remote || !(t.state === 'run' || t.state === 'pause');
      set('stop').disabled = !g.remote || !(t.state === 'run' || t.state === 'pause');
      set('reset').disabled = !g.remote || t.state === 'idle';
    });
    el.querySelectorAll('[data-i="-1"] [data-cmd]').forEach((b) => { b.disabled = !g.remote; });
  }

  // ---- log tab -----------------------------------------------------------

  function drawLog(s, el) {
    const ev = s.surgical.events;
    el.innerHTML = `<div class="form">${ev.length
      ? infoRows(ev)
      : '<p class="note">No events yet.</p>'}
      <p class="note">Newest first. "up" marks device uptime, used while the clock is not set.</p>
      <div class="buttons"><button class="btn danger" id="clearLog">Clear log</button></div></div>`;
    $('#clearLog').onclick = () => modal('Clear log', 'Delete all logged events?', 'Clear', true,
      () => Panel.action('clear_log').then(() => toast('Log cleared.'), (e) => toast(e.message, true)));
  }

  // ---- page --------------------------------------------------------------

  let view = null;   // { el } of the page that is currently shown
  function refreshView(s) { if (view && view.el.isConnected && s) draw(s, view.el, false); }

  function draw(s, el, fresh) {
    if (!s || !s.surgical) return;
    if (S.tab.surgical === 'log') { drawLog(s, el); return; }
    if (fresh || !el.querySelector('.stRoot')) drawLive(s, el);
    else updateLive(s, el);
  }

  Panel.addPage({ id: 'surgical', title: 'Timers', icon: '\u25F7', desc: 'Live timers and event log.',
    tabs: [['live', 'Live'], ['log', 'Log']],
    async render(el) { view = { el }; draw(S.status || await refreshStatus(), el, true); },
    onStatus(s, el) { view = { el }; draw(s, el, false); },
  }, 'network');
})();
