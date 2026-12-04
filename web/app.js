'use strict';
/* reflbo web configurator (spec §10.3, D18): plain JS, no build step, English only (spec §5.8).
 * Every page reads the device's REST API; nothing is kept in the browser. */

const main = document.getElementById('main');
let auth = null; /* GET /api/auth */

/* ---- helpers ---- */

function h(tag, attrs, ...kids) {
  const el = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs || {})) {
    if (v === undefined || v === null || v === false) continue;
    if (k.startsWith('on')) el.addEventListener(k.slice(2), v);
    else if (k === 'class') el.className = v;
    else if (k === 'text') el.textContent = v;
    else if (k === 'value') el.value = v;
    else if (k === 'checked' || k === 'selected' || k === 'disabled') el[k] = true;
    else el.setAttribute(k, v === true ? '' : v);
  }
  for (const kid of kids.flat(Infinity)) {
    if (kid !== null && kid !== undefined && kid !== false) el.append(kid instanceof Node ? kid : String(kid));
  }
  return el;
}

const card = (title, ...kids) => h('section', { class: 'card' }, title ? h('h2', { text: title }) : null, ...kids);
const facts = (pairs) => h('dl', { class: 'facts' }, pairs.filter(Boolean).map(([k, v]) => [h('dt', { text: k }), h('dd', {}, v)]));
const actions = (...buttons) => h('div', { class: 'actions' }, ...buttons);
const button = (text, onclick, cls) => h('button', { class: 'btn' + (cls ? ' ' + cls : ''), type: 'button', onclick }, text);
const field = (label, input, hint) => [h('label', {}, label), input, hint ? h('p', { class: 'muted small' }, hint) : null];
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const bytes = (s) => new TextEncoder().encode(s).length;
/* The device's messages are lowercase phrases: "wrong password" reads "Wrong password." */
const sentence = (m) => (m ? m[0].toUpperCase() + m.slice(1) + (/[.!?…]$/.test(m) ? '' : '.') : m);

class ApiError extends Error {
  constructor(message, status, relogin) {
    super(message);
    this.status = status;
    this.relogin = !!relogin; /* the session ended: start() shows the login page instead */
  }
}

async function api(method, path, body) {
  const init = { method, headers: {} };
  if (body instanceof Blob) {
    init.body = body;
    init.headers['Content-Type'] = 'application/octet-stream';
  } else if (method !== 'GET') {
    /* Spec §10.4: the device refuses changes that don't say they are JSON, as a cross-site form
     * can't; that includes requests without a body. */
    init.headers['Content-Type'] = 'application/json';
    if (body !== undefined) init.body = JSON.stringify(body);
  }
  let r;
  try {
    r = await fetch(path, init);
  } catch (e) {
    throw new ApiError("The device doesn't answer. Is this phone still on its network?", 0);
  }
  const json = (r.headers.get('Content-Type') || '').includes('application/json');
  const data = json ? await r.json() : await r.blob();
  if (r.status === 401 && !path.startsWith('/api/auth')) {
    start();
    throw new ApiError(sentence(data.error), 401, true);
  }
  if (!r.ok) throw new ApiError(sentence((json && data.error) || r.statusText), r.status);
  return data;
}

let toastTimer;
function toast(text) {
  const t = document.getElementById('toast');
  t.textContent = text;
  t.hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => (t.hidden = true), 3000);
}

/* Runs `fn` with the element's buttons disabled; an error goes into `note`. */
async function busy(el, note, fn) {
  const buttons = [...el.querySelectorAll('button')];
  buttons.forEach((b) => (b.disabled = true));
  if (note) note.textContent = '';
  try {
    await fn();
  } catch (e) {
    if (note && !e.relogin) {
      note.className = 'bad';
      note.textContent = e.message;
    }
  } finally {
    buttons.forEach((b) => (b.disabled = false));
  }
}

function duration(s) {
  const d = Math.floor(s / 86400), hr = Math.floor((s % 86400) / 3600), m = Math.floor((s % 3600) / 60);
  return d ? `${d} d ${hr} h` : hr ? `${hr} h ${m} min` : `${m} min`;
}

function phoneZone() {
  const tz = Intl.DateTimeFormat().resolvedOptions().timeZone;
  return tz && ZONES[tz] ? tz : null;
}

/* POST /api/time: the phone's clock, and its zone if asked. */
async function setClock(withZone) {
  const body = { epoch: Math.round(Date.now() / 1000) };
  const tz = withZone ? phoneZone() : null;
  if (tz) Object.assign(body, { tz_iana: tz, tz_posix: ZONES[tz] });
  await api('POST', '/api/time', body);
}

function download(blob, name) {
  const a = h('a', { href: URL.createObjectURL(blob), download: name });
  document.body.append(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(a.href), 1000);
}

/* ---- start, password and login (D18) ---- */

async function start() {
  try {
    auth = await api('GET', '/api/auth');
  } catch (e) {
    main.replaceChildren(card('No answer', h('p', { text: e.message }), actions(button('Try again', start))));
    return;
  }
  document.getElementById('device').textContent = auth.host;
  const inside = auth.password_set && auth.logged_in;
  document.getElementById('nav').hidden = !inside;
  document.getElementById('done').hidden = !inside;
  if (!inside) return auth.password_set ? loginPage() : setupPage();
  window.onhashchange = route;
  route();
}

function passwordForm(title, text, submit, withOld) {
  const old = h('input', { type: 'password', autocomplete: 'current-password', required: true });
  const p1 = h('input', { type: 'password', autocomplete: 'new-password', minlength: 8, maxlength: 64, required: true });
  const p2 = h('input', { type: 'password', autocomplete: 'new-password', required: true });
  const note = h('p');
  const form = h('form', {
    onsubmit: (ev) => {
      ev.preventDefault();
      if (p1.value !== p2.value) {
        note.className = 'bad';
        note.textContent = 'The two passwords differ.';
        return;
      }
      busy(form, note, () => submit(p1.value, old.value, note, form));
    },
  },
  text ? h('p', { text }) : null,
  withOld ? field('Current password', old) : null,
  field('New password', p1, '8 to 64 characters.'),
  field('Repeat it', p2),
  note,
  actions(h('button', { class: 'btn primary', type: 'submit' }, title)));
  return form;
}

function setupPage() {
  if (!auth.on_ap) {
    main.replaceChildren(h('h1', { text: 'Welcome' }), card('Choose a password first',
      h('p', {}, 'Only a phone on the device\'s own Wi-Fi can choose the password for this page. Join ',
        h('b', { text: auth.ap_ssid }), ' (its password is on the device\'s screen), then open ',
        h('b', { text: 'http://192.168.4.1' }), '.')));
    return;
  }
  main.replaceChildren(h('h1', { text: 'Welcome' }), card('Choose a password for this page',
    passwordForm('Set password', 'Anyone who joins the device\'s Wi-Fi could open this page; the password keeps the ' +
      'settings to you. If you forget it: Menu ▸ Wi-Fi ▸ Reset web password on the device.',
      async (password) => {
        await api('POST', '/api/auth/setup', { password });
        toast('Password set');
        start();
      })));
}

function loginPage() {
  const pass = h('input', { type: 'password', autocomplete: 'current-password', required: true });
  const note = h('p');
  const form = h('form', {
    onsubmit: (ev) => {
      ev.preventDefault();
      busy(form, note, async () => {
        await api('POST', '/api/auth/login', { password: pass.value });
        start();
      });
    },
  }, field('Password', pass), note, actions(h('button', { class: 'btn primary', type: 'submit' }, 'Log in')));
  main.replaceChildren(h('h1', { text: 'Log in' }), card(null, form,
    h('p', { class: 'muted small', text: 'Forgot it? On the device: Menu ▸ Wi-Fi ▸ Reset web password.' })));
  pass.focus();
}

document.getElementById('done').onclick = async () => {
  let lan = false; /* sync mode Always on keeps the device on the network, and this page with it (spec §9.3) */
  try {
    const s = await api('GET', '/api/status');
    lan = !!s.sync && s.sync.mode === 'always' && s.wifi.state === 'station' && !s.wifi.ap_on;
  } catch (e) { /* the page decides below */ }
  try {
    await api('POST', '/api/done');
  } catch (e) {
    toast(e.message);
    return;
  }
  if (lan) {
    toast('Done. Sync mode Always on keeps the device on your network, so this page still works.');
    return;
  }
  document.getElementById('nav').hidden = true;
  document.getElementById('done').hidden = true;
  main.replaceChildren(card('Wi-Fi is off', h('p', { text: 'You can close this page. To come back, hold BOOT on the ' +
    'device for 3 seconds.' })));
};

/* ---- pages ---- */

const pages = { status: statusPage, wifi: wifiPage, place: placePage, sync: syncPage, radar: radarPage,
                solar: solarPage, pc: pcPage, mqtt: mqttPage, device: devicePage, presets: presetsPage,
                firmware: firmwarePage,
                backup: backupPage };

function route() {
  const name = location.hash.slice(1) || 'status';
  const page = pages[name] || statusPage;
  for (const a of document.querySelectorAll('nav a')) a.classList.toggle('on', a.getAttribute('href') === '#' + name);
  main.replaceChildren(h('p', { class: 'muted', text: 'Loading…' }));
  window.scrollTo(0, 0);
  page().catch((e) => {
    if (!e.relogin) main.replaceChildren(card('Something went wrong', h('p', { class: 'bad', text: e.message }),
      actions(button('Try again', route))));
  });
}

function wifiText(w) {
  switch (w.state) {
  case 'station': return `On ${w.ssid}${w.ip ? ' as ' + w.ip : ''}${w.ap_on ? `, and its own network ${w.ap_ssid}` : ''}`;
  case 'joining': return 'Connecting to a saved network…';
  case 'ap': return `Own network ${w.ap_ssid} only`;
  default: return 'Off';
  }
}

async function statusPage() {
  let s = await api('GET', '/api/status');
  let clockNote = null;
  if (!s.time.valid) { /* no backup cell (D9): the phone's clock is better than none */
    await setClock(false);
    s = await api('GET', '/api/status');
    clockNote = h('p', { class: 'good small', text: 'The device had lost the time; it now has this phone\'s.' });
  }
  const off = Math.round(s.time.epoch - Date.now() / 1000);
  const b = s.battery, env = s.sensors;
  const shot = h('img', { class: 'screen', alt: 'What the device shows', src: '/api/screenshot.bmp?t=' + Date.now() });
  main.replaceChildren(
    h('h1', { text: 'Status' }),
    card('Screen', shot, actions(button('Refresh', () => statusPage().catch(() => {})))),
    card('Device', facts([
      ['Name', `${s.device.id}.local`],
      ['Firmware', s.device.firmware],
      ['Running for', duration(s.device.uptime_s)],
      ['Free memory', `${(s.device.free_heap / 1048576).toFixed(1)} MB`],
      ['Preset', `${s.preset.name}${s.preset.cycle ? ', cycling' : ''}`],
    ])),
    card('Time', facts([
      ['On the device', s.time.local.replace('T', ' ')],
      ['Time zone', s.time.tz_iana],
      ['Clock', Math.abs(off) <= 2 ? 'matches this phone' : `${Math.abs(off)} s ${off > 0 ? 'ahead of' : 'behind'} this phone`],
    ]), clockNote, actions(button('Set the clock from this phone', async (ev) => {
      await busy(ev.target.parentNode, null, async () => {
        await setClock(false);
        toast('Clock set');
        await statusPage();
      });
    }))),
    card('Battery and sensors', facts([
      ['Battery', b.percent !== undefined ? `${b.percent} % · ${(b.mv / 1000).toFixed(2)} V · ${b.state}` : 'no reading yet'],
      b.days_left !== null ? ['Lasts', `about ${b.days_left.toFixed(1)} days`] : null,
      ['Temperature', env.temp_c !== null ? `${env.temp_c.toFixed(1)} °C` : '—'],
      ['Humidity', env.hum_pct !== null ? `${env.hum_pct.toFixed(0)} %` : '—'],
      env.age_s !== undefined ? ['Measured', `${duration(env.age_s)} ago`] : null,
    ])),
    card('Wi-Fi', facts([['Now', wifiText(s.wifi)], s.wifi.ap_on ? ['On its network', `${s.wifi.ap_clients} device(s)`] : null])),
    card('Sync', facts(syncFacts(s.sync)), actions(h('a', { class: 'btn', href: '#sync' }, 'Sync settings'))),
    card('This page', passwordForm('Change password', null, async (password, old, note, form) => {
      await api('POST', '/api/auth/password', { old, password });
      form.reset();
      note.className = 'good';
      note.textContent = 'Password changed.';
    }, true), actions(button('Log out', async () => {
      await api('POST', '/api/auth/logout');
      start();
    }), button('Restart the device', async () => {
      if (!confirm('Restart the device? Wi-Fi comes back on by itself.')) return;
      await api('POST', '/api/reboot');
      waitForRestart('Restarting…');
    }))),
  );
}

/* ---- Sync (spec §9.3, D25) ---- */

const SYNC_STEPS = [['wifi', 'Wi-Fi'], ['time', 'Time'], ['weather', 'Weather'], ['air', 'Air quality'],
                    ['radar', 'Radar'], ['solar', 'Solar forecast'], ['energy', 'House energy'], ['pc', 'PC'],
                    ['mqtt', 'MQTT']];
/* The data steps a sync can leave out (D35): the time always runs, as the clock and its trim need it; MQTT has its
 * own switch, on the MQTT page (M8). */
const STEP_SWITCHES = SYNC_STEPS.slice(2, -1);
/* The steps whose failure fails no sync (D36, D32), as a sentence names them. */
const ASIDE_STEPS = { energy: 'the house\'s energy', mqtt: 'the MQTT session' };
const SYNC_INTERVALS = [15, 30, 60, 120, 180, 360, 720, 1440];
const intervalLabel = (m) => (m < 60 ? `${m} min` : `${m / 60} h`);

function when(epoch) {
  if (!epoch) return '—';
  const d = new Date(epoch * 1000), now = new Date();
  const hm = d.toTimeString().slice(0, 5);
  const day = d.toDateString() === now.toDateString() ? 'today'
    : d.toDateString() === new Date(now.getTime() + 86400000).toDateString() ? 'tomorrow' : d.toISOString().slice(0, 10);
  return `${hm} ${day}`;
}

function syncFacts(sync) {
  if (!sync) return [];
  const last = sync.last;
  return [
    ['Last sync', sync.running ? `running: ${(SYNC_STEPS.find(([k]) => k === sync.step) || [0, '…'])[1]}`
      : !last ? 'not since the device started'
        : last.failed ? `${when(last.at)}: ${(SYNC_STEPS.find(([k]) => k === last.failed) || [0, last.failed])[1]} failed (${last.detail})`
          : `${when(last.at)}, all well`],
    ['Next', sync.next ? `${when(sync.next)}${sync.next_retry ? ', a retry' : ''}` : sync.mode === 'manual' ? 'when you ask' : '—'],
    sync.weather_at ? ['Weather from', when(sync.weather_at)] : null,
  ];
}

async function syncPage() {
  const [s, st] = await Promise.all([api('GET', '/api/settings'), api('GET', '/api/status')]);
  const sync = s.sync || {}, quiet = sync.quiet || {};
  const steps = h('dl', { class: 'facts' });
  /* Each step's row: the last sync's result, or the step's own run when newer (D49), and Run now but for Wi-Fi. */
  const showSteps = (status) => {
    const last = status.sync.last, alone = status.sync.alone || {}, refused = status.sync.alone_refused || {};
    const busyNow = !!(status.sync.running || status.sync.alone_running);
    const detail = (k) => (last.details || {})[k] || (last.failed === k ? last.detail : '');
    const row = (k) => {
      const a = alone[k];
      if (a && a.at && (!last || a.at > last.at)) {
        const hm = new Date(a.at * 1000).toTimeString().slice(0, 5);
        return { result: a.result, text: `${a.result}${a.detail ? `: ${a.detail}` : ''}, run alone at ${hm}` };
      }
      if (!last) return { result: '', text: '—' };
      return { result: last.steps[k], text: last.steps[k] && last.steps[k] !== 'ok' && detail(k)
        ? `${last.steps[k]}: ${detail(k)}` : last.steps[k] || '—' };
    };
    steps.replaceChildren(...SYNC_STEPS.flatMap(([k, name]) => {
      const r = row(k);
      return [h('dt', { text: name }),
        h('dd', { class: r.result === 'ok' ? 'good' : r.result === 'failed' ? 'bad' : r.result ? 'muted' : '' }, r.text,
          k === 'wifi' ? null : ' ', k === 'wifi' ? null : h('button', { class: 'btn small', type: 'button',
            disabled: busyNow || !!refused[k], title: refused[k] || null, onclick: () => runAlone(k, name) }, 'Run now'),
          k !== 'wifi' && refused[k] ? h('span', { class: 'muted small', text: ` ${refused[k]}` }) : null)];
    }));
  };
  /* One step on its own (D49): it runs, then its row and the note say how it went; the rows are drawn again after,
   * as busy() gives back the buttons it took, a greyed one included. */
  const runAlone = (k, name) => busy(nowCard, nowNote, async () => {
    await api('POST', '/api/sync', { step: k });
    nowNote.className = 'muted';
    nowNote.textContent = `${name}: running…`;
    for (let i = 0; i < 40; i++) { /* a step takes some seconds, 45 s at most with the join (spec §9.3) */
      await sleep(1500);
      const now = await api('GET', '/api/status');
      showStatus(now);
      if (!now.sync.alone_running) {
        const a = (now.sync.alone || {})[k] || {};
        nowNote.className = a.result === 'ok' ? 'good' : a.result === 'failed' ? 'bad' : 'muted';
        nowNote.textContent = `${name}: ${a.result || 'done'}${a.detail ? `: ${a.detail}` : ''}`;
        return;
      }
    }
  }).then(() => api('GET', '/api/status').then(showStatus, () => {}));
  const summary = h('div');
  const rtc = h('p', { class: 'muted small' });
  const showStatus = (status) => {
    summary.replaceChildren(facts(syncFacts(status.sync)));
    showSteps(status);
    const r = status.time.rtc || {};
    rtc.textContent = `The clock chip's trim: ${r.trim_steps ?? 0} steps` +
      (r.drift_s_per_day !== undefined ? `; it drifted ${r.drift_s_per_day > 0 ? '+' : ''}${r.drift_s_per_day} s a day before the last sync.` : '.');
  };
  showStatus(st);
  const nowNote = h('p');
  const nowCard = card('Now', summary, steps, rtc, nowNote, actions(button('Sync now', () => busy(nowCard, nowNote, async () => {
    await api('POST', '/api/sync');
    nowNote.className = 'muted';
    nowNote.textContent = 'Syncing…';
    for (let i = 0; i < 60; i++) { /* a sync takes some seconds, 45 s at most (spec §9.3) */
      await sleep(1500);
      const now = await api('GET', '/api/status');
      showStatus(now);
      if (!now.sync.running) { /* the house's energy or MQTT failing alone fails no sync (D36, D32) */
        const last = now.sync.last, done = last && (last.ok ?? !last.failed);
        nowNote.className = done ? 'good' : 'bad';
        nowNote.textContent = !done ? 'The sync failed; see above.'
          : last.failed ? `Synced; ${ASIDE_STEPS[last.failed] || last.failed} failed, see above.` : 'Synced.';
        return;
      }
    }
  }), 'primary')));

  const modes = [['times', 'At set times'], ['interval', 'Every interval'], ['always', 'Always on'], ['manual', 'Only when asked']];
  let mode = modes.some(([m]) => m === sync.mode) ? sync.mode : 'times';
  const radios = modes.map(([m, label]) => h('input', { type: 'radio', name: 'mode', value: m, checked: m === mode,
                                                       onchange: () => { mode = m; showMode(); } }));
  let times = Array.isArray(sync.times) && sync.times.length ? [...sync.times] : ['05:30'];
  const timeList = h('div');
  const showTimes = () => timeList.replaceChildren(...times.map((v, i) => h('div', { class: 'row' },
    h('input', { type: 'time', value: v, onchange: (ev) => { times[i] = ev.target.value; } }),
    times.length > 1 ? button('Remove', () => { times.splice(i, 1); showTimes(); }) : null)),
  times.length < 8 ? button('Add a time', () => { times.push('12:00'); showTimes(); }) : null);
  showTimes();
  const interval = h('select', {}, SYNC_INTERVALS.map((m) => h('option', { value: String(m), selected: m === (sync.interval_min ?? 60) },
    intervalLabel(m))));
  interval.value = String(SYNC_INTERVALS.includes(sync.interval_min) ? sync.interval_min : 60);
  const timesBox = h('div', {}, h('label', {}, 'Times'), timeList);
  const intervalBox = h('div', {}, field('Every', interval));
  const alwaysNote = h('p', { class: 'muted small', text: 'Wi-Fi stays on and the device stays awake: meant for USB ' +
    'power, as it drains the battery in days. This page stays reachable on your network.' });
  const manualNote = h('p', { class: 'muted small', text: 'No sync starts by itself; the weather shows its age.' });
  const showMode = () => {
    timesBox.hidden = mode !== 'times';
    intervalBox.hidden = mode !== 'interval';
    alwaysNote.hidden = mode !== 'always';
    manualNote.hidden = mode !== 'manual';
  };
  showMode();
  const shortcut = (label, m, set) => button(label, () => {
    mode = m;
    radios.forEach((r) => (r.checked = r.value === m));
    set();
    showTimes();
    showMode();
  });
  const quietOn = h('input', { type: 'checkbox', checked: !!quiet.enabled });
  const from = h('input', { type: 'time', value: quiet.from || '23:00' });
  const to = h('input', { type: 'time', value: quiet.to || '06:00' });
  const minutes = (v) => Number(v.slice(0, 2)) * 60 + Number(v.slice(3, 5));
  const inQuiet = (v) => {
    const a = minutes(from.value), b = minutes(to.value), m = minutes(v);
    return a < b ? m >= a && m < b : a > b ? m >= a || m < b : false;
  };
  const note = h('p');
  const schedCard = card('Schedule',
    h('div', { class: 'actions' }, shortcut('Battery saver', 'times', () => { times = ['05:30']; }),
      shortcut('Balanced', 'interval', () => { interval.value = '60'; }), shortcut('Always connected', 'always', () => {})),
    ...modes.map(([m, label], i) => h('label', { class: 'check' }, radios[i], label)),
    timesBox, intervalBox, alwaysNote, manualNote,
    h('h3', { text: 'Quiet hours' }),
    h('p', { class: 'muted small', text: 'No sync starts by itself in these hours; one runs as they end. In "Always on", ' +
      'Wi-Fi goes off for them.' }),
    h('label', { class: 'check' }, quietOn, 'Quiet hours'),
    h('div', { class: 'row' }, h('div', {}, field('From', from)), h('div', {}, field('To', to))),
    note,
    actions(button('Save', () => busy(schedCard, note, async () => {
      const valid = (v) => /^([01]\d|2[0-3]):[0-5]\d$/.test(v);
      const list = [...new Set(times.filter(valid))].sort();
      if (mode === 'times' && !list.length) throw new ApiError('Add a time.');
      if (quietOn.checked && (!valid(from.value) || !valid(to.value) || from.value === to.value)) {
        throw new ApiError('Quiet hours need a start and an end that differ.');
      }
      await api('PATCH', '/api/settings', { sync: { mode, times: list.length ? list : ['05:30'],
        interval_min: Number(interval.value), quiet: { enabled: quietOn.checked, from: from.value, to: to.value } } });
      times = list.length ? list : ['05:30'];
      showTimes();
      const moved = mode === 'times' && quietOn.checked ? list.filter(inQuiet) : [];
      note.className = moved.length ? 'muted' : 'good';
      note.textContent = moved.length ? `Saved. ${moved.join(', ')} falls in the quiet hours: it runs at ${to.value}.` : 'Saved.';
      toast('Saved');
    }), 'primary')));
  const on = new Set(Array.isArray(sync.steps) ? sync.steps : STEP_SWITCHES.map(([k]) => k));
  const switches = STEP_SWITCHES.map(([k, name]) => h('label', { class: 'check' },
    h('input', { type: 'checkbox', checked: on.has(k) }), name));
  const stepsNote = h('p');
  const stepsCard = card('Steps',
    h('p', { class: 'muted small', text: 'A step that is off makes no requests, and its data age out as usual. The time ' +
      'always runs: the clock and its trim need it.' }),
    ...switches, stepsNote,
    actions(button('Save steps', () => busy(stepsCard, stepsNote, async () => {
      const list = STEP_SWITCHES.filter((_, i) => switches[i].children[0].checked).map(([k]) => k);
      await api('PATCH', '/api/settings', { sync: { steps: list } });
      stepsNote.className = 'good';
      stepsNote.textContent = 'Saved.';
      toast('Saved');
    }), 'primary')));
  main.replaceChildren(h('h1', { text: 'Sync' }), nowCard, schedCard, stepsCard);
}

/* ---- Wi-Fi (spec §10.1, §10.2) ---- */

function bars(rssi) {
  const n = rssi >= -55 ? 4 : rssi >= -65 ? 3 : rssi >= -75 ? 2 : 1;
  return '▮'.repeat(n) + '▯'.repeat(4 - n);
}

const TEST_TEXT = {
  'wrong password': 'The password is wrong.',
  'not found': "The device can't see this network. It uses 2.4 GHz only: check the name, and that the router is in reach.",
  failed: "It couldn't connect.",
  invalid: 'The name or password is not valid.',
};

/* The test runs on the device while this phone may drop off its network for a moment (spec §10.2). */
async function tryNetwork(ssid, password, note) {
  await api('POST', '/api/wifi/networks', { ssid, password });
  note.className = 'muted';
  note.textContent = `Trying ${ssid}…`;
  for (const until = Date.now() + 60000; Date.now() < until;) {
    await sleep(1000);
    let n;
    try {
      n = await api('GET', '/api/wifi/networks');
    } catch (e) {
      if (e.relogin) throw e;
      note.textContent = `Trying ${ssid}… This phone lost the device's network for a moment; waiting for it.`;
      continue;
    }
    if (n.test.ssid !== ssid || n.test.result === 'testing') continue;
    if (n.test.result === 'connected') return n;
    throw new ApiError(TEST_TEXT[n.test.result] || n.test.result, 409);
  }
  throw new ApiError('The device gave no answer in time.', 0);
}

async function wifiPage() {
  const n = await api('GET', '/api/wifi/networks');
  const ssid = h('input', { type: 'text', maxlength: 32, autocapitalize: 'off', autocomplete: 'off', required: true });
  const pass = h('input', { type: 'password', maxlength: 64, autocomplete: 'off' });
  const note = h('p');
  const found = h('ul', { class: 'list' });
  const scanNote = h('p', { class: 'muted small' });
  const scan = () => busy(found.parentNode, scanNote, async () => {
    scanNote.textContent = 'Looking…';
    const r = await api('GET', '/api/wifi/scan');
    scanNote.textContent = r.networks.length ? 'Tap one to use its name.' : 'No networks in sight.';
    found.replaceChildren(...r.networks.map((ap) => h('li', {},
      h('button', { class: 'link', type: 'button', onclick: () => { ssid.value = ap.ssid; pass.focus(); } }, ap.ssid),
      h('span', { class: 'muted small', text: ap.open ? 'open' : '' }),
      h('span', { class: 'bars', title: `${ap.rssi} dBm`, text: bars(ap.rssi) }))));
  });
  const valid = () => {
    if (bytes(ssid.value) < 1 || bytes(ssid.value) > 32) return 'The name needs 1 to 32 characters.';
    if (pass.value && (pass.value.length < 8 || pass.value.length > 63) && !/^[0-9a-fA-F]{64}$/.test(pass.value)) {
      return 'A Wi-Fi password has 8 to 63 characters.';
    }
    return null;
  };
  const form = h('form', {
    onsubmit: (ev) => {
      ev.preventDefault();
      const bad = valid();
      if (bad) {
        note.className = 'bad';
        note.textContent = bad;
        return;
      }
      busy(form, note, async () => {
        const r = await tryNetwork(ssid.value, pass.value, note);
        note.className = 'good';
        note.textContent = `Connected: the device is on ${r.ssid} as ${r.ip}. On that network, open ` +
          `http://${auth.host}.local or http://${r.ip}.`;
        pass.value = '';
        refreshLists(await api('GET', '/api/wifi/networks'));
      });
    },
  },
  field('Network name', ssid), field('Password', pass, 'Leave it empty for an open network.'), note,
  actions(h('button', { class: 'btn primary', type: 'submit' }, 'Connect'),
    button('Save without trying', () => {
      const bad = valid();
      if (bad) {
        note.className = 'bad';
        note.textContent = bad;
        return;
      }
      busy(form, note, async () => {
        await api('POST', '/api/wifi/networks', { ssid: ssid.value, password: pass.value, test: false });
        note.className = 'good';
        note.textContent = `Saved: the device tries ${ssid.value} the next time Wi-Fi comes on.`;
        pass.value = '';
        refreshLists(await api('GET', '/api/wifi/networks'));
      });
    })));
  const savedRows = (list) => list.saved.length ? list.saved.map((name) => h('li', {},
    h('span', { class: 'grow', text: name }),
    button('Forget', async (ev) => {
      if (!confirm(`Forget ${name}?`)) return;
      await busy(ev.target.parentNode, null, async () => {
        await api('DELETE', '/api/wifi/networks?ssid=' + encodeURIComponent(name));
        refreshLists(await api('GET', '/api/wifi/networks'));
      });
    }))) : [h('li', { class: 'muted', text: 'None yet.' })];
  const saved = h('ul', { class: 'list' }, ...savedRows(n));
  const now = h('div', {}, facts([['Wi-Fi', wifiText(Object.assign({ ap_ssid: auth.ap_ssid }, n))]]));
  const refreshLists = (list) => {
    saved.replaceChildren(...savedRows(list));
    now.replaceChildren(facts([['Wi-Fi', wifiText(Object.assign({ ap_ssid: auth.ap_ssid }, list))]]));
  };
  const lanNote = !auth.on_ap && n.state === 'station'
    ? h('p', { class: 'muted small', text: `This phone reaches the device over ${n.ssid}. Trying another network may ` +
      'cut this page off: "Save without trying" is safer from here.' }) : null;
  main.replaceChildren(
    h('h1', { text: 'Wi-Fi' }),
    card('Now', now),
    card('Saved networks', saved, h('p', { class: 'muted small', text: 'Tried in this order, at most 5.' })),
    card('Add a network', h('div', {}, found, scanNote, actions(button('Look for networks', scan))), form, lanNote),
  );
  scan();
}

/* ---- Location and time ---- */

/* A place by its name, through the device, which is online (spec §10.3): `onPick` gets the one tapped. */
function placeSearch(note, onPick) {
  const query = h('input', { type: 'search', placeholder: 'A town or city' });
  const found = h('div');
  const search = () => busy(box, note, async () => {
    if (!query.value.trim()) throw new ApiError('Type a place to look for.');
    const r = await api('GET', '/api/geocode?q=' + encodeURIComponent(query.value.trim()));
    found.replaceChildren(...(r.places.length ? r.places.map((pl) => button(
      `${pl.name}${pl.region ? ', ' + pl.region : ''}${pl.country ? ', ' + pl.country : ''}`, () => {
        onPick(pl);
        found.replaceChildren(h('p', { class: 'muted small', text: `${pl.name}: ${pl.lat}, ${pl.lon}. Save it below.` }));
      })) : [h('p', { class: 'muted small', text: 'Nothing found by that name.' })]));
  });
  const box = h('div', {}, h('div', { class: 'row' }, h('div', {}, field('Find a place', query)),
    actions(button('Search', search))), found);
  return box;
}

async function placePage() {
  const s = await api('GET', '/api/settings');
  const loc = s.location || {}, time = s.time || {};
  const name = h('input', { type: 'text', maxlength: 31, value: loc.name || '' });
  const lat = h('input', { type: 'number', step: 'any', min: -90, max: 90, value: loc.lat ?? '' });
  const lon = h('input', { type: 'number', step: 'any', min: -180, max: 180, value: loc.lon ?? '' });
  const locNote = h('p');
  const locCard = card('Location', h('p', { class: 'muted small', text: 'For sunrise, sunset and the weather. ' +
    'Decimal degrees: north and east are positive.' }),
  placeSearch(locNote, (pl) => {
    name.value = pl.name.slice(0, 31);
    lat.value = String(pl.lat);
    lon.value = String(pl.lon);
  }),
  field('Name', name), h('div', { class: 'row' }, h('div', {}, field('Latitude', lat)), h('div', {}, field('Longitude', lon))),
  locNote, actions(button('Save location', () => busy(locCard, locNote, async () => {
    const la = Number(lat.value), lo = Number(lon.value);
    if (!name.value.trim() || bytes(name.value) > 31) throw new ApiError('The name needs 1 to 31 bytes.');
    if (lat.value === '' || !(la >= -90 && la <= 90)) throw new ApiError('Latitude: -90 to 90.');
    if (lon.value === '' || !(lo >= -180 && lo <= 180)) throw new ApiError('Longitude: -180 to 180.');
    await api('PATCH', '/api/settings', { location: { name: name.value.trim(), lat: la, lon: lo } });
    toast('Location saved');
  }), 'primary')));

  const filter = h('input', { type: 'search', placeholder: 'Filter: Prague, New_York, UTC…' });
  const zone = h('select', { size: 8 });
  const fillZones = () => {
    const q = filter.value.trim().toLowerCase().replace(/ /g, '_');
    const names = Object.keys(ZONES).filter((z) => !q || z.toLowerCase().includes(q));
    if (time.tz_iana && !names.includes(time.tz_iana) && !q) names.unshift(time.tz_iana);
    zone.replaceChildren(...names.map((z) => h('option', { value: z, selected: z === time.tz_iana }, z.replace(/_/g, ' '))));
  };
  filter.oninput = fillZones;
  fillZones();
  const h24 = h('input', { type: 'checkbox', checked: time.clock_24h !== false });
  const tzNote = h('p');
  const mine = phoneZone();
  const tzCard = card('Time zone', field('Zone', filter), zone,
    mine && mine !== time.tz_iana ? h('p', { class: 'muted small' }, `This phone: ${mine.replace(/_/g, ' ')}. `,
      h('a', { href: '#', onclick: (ev) => { ev.preventDefault(); filter.value = ''; time.tz_iana = mine; fillZones(); } },
        'Pick it')) : null,
    h('label', { class: 'check' }, h24, '24-hour clock'), tzNote,
    actions(button('Save time zone', () => busy(tzCard, tzNote, async () => {
      const z = zone.value || time.tz_iana;
      if (!ZONES[z] && z !== time.tz_iana) throw new ApiError('Pick a zone from the list.');
      const t = { clock_24h: h24.checked };
      if (ZONES[z]) Object.assign(t, { tz_iana: z, tz_posix: ZONES[z] });
      await api('PATCH', '/api/settings', { time: t });
      time.tz_iana = z;
      toast('Time zone saved');
    }), 'primary')));

  const clockNote = h('p');
  const clockCard = card('Clock', h('p', { class: 'muted small', text: 'Sets the device from this phone\'s clock. ' +
    'Without a backup cell the device forgets the time when it is switched off.' }), clockNote,
  actions(button('Set the clock from this phone', () => busy(clockCard, clockNote, async () => {
    await setClock(false);
    toast('Clock set');
  }))));
  main.replaceChildren(h('h1', { text: 'Location and time' }), locCard, tzCard, clockCard);
}

/* ---- Radar (spec §10.3, §11.1-§11.3, D22, D23, D28) ---- */

const ZOOMS = Array.from({ length: 21 }, (_, i) => 4 + i / 4); /* 4 to 9 in quarters (spec §14.3) */
const RANGES = [10, 15, 20, 25, 30, 40, 50, 60, 75, 100];
/* The ground the Radar layout's 400 px span at a zoom and latitude, in web Mercator (spec §11.1). */
const acrossKm = (zoom, lat) => Math.round(400 * 156543.03 * Math.cos((lat || 0) * Math.PI / 180) / 2 ** zoom / 1000);

/* A radar's centre (spec §11.1): the location, which it then follows, or a place of its own. */
function centreEditor(group, settings, own, note) {
  const loc = settings.location || {};
  const ownSet = typeof (own || {}).lat === 'number' && typeof own.lon === 'number';
  const lat = h('input', { type: 'number', step: 'any', min: -85, max: 85, value: ownSet ? own.lat : loc.lat ?? '' });
  const lon = h('input', { type: 'number', step: 'any', min: -180, max: 180, value: ownSet ? own.lon : loc.lon ?? '' });
  const where = h('div', {}, placeSearch(note, (pl) => { lat.value = String(pl.lat); lon.value = String(pl.lon); }),
    h('div', { class: 'row' }, h('div', {}, field('Latitude', lat)), h('div', {}, field('Longitude', lon))));
  where.hidden = !ownSet;
  const atHome = h('input', { type: 'radio', name: group, checked: !ownSet, onchange: () => { where.hidden = true; } });
  const elsewhere = h('input', { type: 'radio', name: group, checked: ownSet, onchange: () => { where.hidden = false; } });
  return {
    els: [h('label', {}, 'Centre'), h('label', { class: 'check' }, atHome, `The location${loc.name ? ` (${loc.name})` : ''}`),
          h('label', { class: 'check' }, elsewhere, 'A place of its own'), where],
    /* the patch's coordinates: null follows the location again, as a merge patch removes them */
    value() {
      if (atHome.checked) return { lat: null, lon: null };
      const la = Number(lat.value), lo = Number(lon.value);
      if (lat.value === '' || !(la >= -85 && la <= 85)) throw new ApiError('Latitude: -85 to 85.');
      if (lon.value === '' || !(lo >= -180 && lo <= 180)) throw new ApiError('Longitude: -180 to 180.');
      return { lat: la, lon: lo };
    },
  };
}

/* The device draws a radar's layout as saved (POST /api/preview.bmp): one preset on it. */
async function radarPreview(img, layout) {
  const doc = { schema: 1, active: 'preview', presets: [{ id: 'preview', name: 'Preview', layout,
                                                          options: { status_clock: true } }] };
  const bmp = await api('POST', '/api/preview.bmp?preset=preview', doc);
  if (img.src && img.src.startsWith('blob:')) URL.revokeObjectURL(img.src);
  img.src = URL.createObjectURL(bmp);
}

const link = (href, text) => h('a', { href, target: '_blank', rel: 'noopener' }, text);

async function radarPage() {
  const [s, st] = await Promise.all([api('GET', '/api/settings'), api('GET', '/api/status')]);
  const radar = s.radar || {}, wx = radar.weather || {}, fl = radar.flights || {}, now = st.radar || {};
  const always = (s.sync || {}).mode === 'always';
  const lat = typeof wx.lat === 'number' ? wx.lat : (s.location || {}).lat;

  const wxNote = h('p');
  const wxCentre = centreEditor('wx-centre', s, wx, wxNote);
  const zoom = h('select', { name: 'zoom' }, ZOOMS.map((z) => h('option', { value: String(z), selected: z === (wx.zoom ?? 6.5) },
    `${z}: about ${acrossKm(z, lat)} km across`)));
  zoom.value = String(ZOOMS.includes(wx.zoom) ? wx.zoom : 6.5);
  const wxImg = h('img', { class: 'screen', alt: 'The Radar layout' });
  const w = now.weather || {};
  const wxCard = card('Weather radar', wxImg, facts([
    ['Source', w.source === 'rainviewer' ? 'RainViewer, as the centre is outside ČHMÚ\'s area' : 'ČHMÚ'],
    ['Newest frame', w.frame_at ? when(w.frame_at) : 'none yet'],
    ['Frames kept', `${w.frames ?? 0}${always ? ', the last hour for the loop' : ''}`],
    w.error ? ['Last fetch', `failed: ${w.error}`] : null,
  ]),
  h('p', { class: 'muted small', text: 'A frame comes with each sync, and every 5 minutes in sync mode Always on ' +
    '(RainViewer: 10). Rain for a new centre or zoom comes with the next one. In sync mode Always on, BOOT on the ' +
    'Radar layout plays the last hour; otherwise BOOT there syncs for a fresh frame.' }),
  wxCentre.els, field('Zoom', zoom), wxNote,
  actions(button('Save weather radar', () => busy(wxCard, wxNote, async () => {
    await api('PATCH', '/api/settings', { radar: { weather: { ...wxCentre.value(), zoom: Number(zoom.value) } } });
    toast('Weather radar saved');
    await radarPreview(wxImg, 'radar');
  }), 'primary')),
  h('p', { class: 'muted small' }, 'Rain: ', link('https://opendata.chmi.cz', 'Data: ČHMÚ, opendata.chmi.cz'),
    ', CC BY 4.0; outside its area ', link('https://www.rainviewer.com', 'RainViewer'), '.'));

  const flNote = h('p');
  const flCentre = centreEditor('fl-centre', s, fl, flNote);
  const ranges = RANGES.includes(fl.range_km) || fl.range_km === undefined ? RANGES : [...RANGES, fl.range_km].sort((a, b) => a - b);
  const range = h('select', { name: 'range' }, ranges.map((km) => h('option', { value: String(km), selected: km === (fl.range_km ?? 50) },
    `${km} km`)));
  range.value = String(fl.range_km ?? 50);
  const minAlt = h('input', { type: 'number', name: 'min_alt_ft', min: 0, max: 60000, step: 100, value: fl.min_alt_ft ?? 0 });
  const ground = h('input', { type: 'checkbox', name: 'ground', checked: !!fl.ground });
  const max = h('input', { type: 'number', name: 'max', min: 1, max: 100, step: 1, value: fl.max ?? 100 });
  const f = now.flights || {};
  const flImg = h('img', { class: 'screen', alt: 'The Flights layout' });
  const flCard = card('Flight radar',
    always ? null : h('p', { class: 'bad small' }, 'It runs only in sync mode Always on, set on the ',
      h('a', { href: '#sync' }, 'Sync'), ' page.'),
    flImg, facts([['Now', f.on ? `${f.aircraft} aircraft${f.updated ? ' at ' + when(f.updated) : ''}`
      : 'resting: it asks while the Flights view is on the screen'],
    f.failed ? ['Last poll', `failed: ${f.error || 'no reason given'}`] : null,
    f.routes_paused_until ? ['Routes', `paused by adsb.lol until ${when(f.routes_paused_until)}`] : null]),
    h('p', { class: 'muted small', text: 'While the Flights view shows, it asks adsb.fi every 5 to 15 s, more often for ' +
      'a smaller range, and the nearest aircraft\'s route comes from adsb.lol.' }),
    flCentre.els, field('Range', range, 'From the centre to the map\'s top edge.'),
    field('Lowest altitude (ft)', minAlt), h('label', { class: 'check' }, ground, 'Aircraft on the ground too'),
    field('Aircraft at most', max), flNote,
    actions(button('Save flight radar', () => busy(flCard, flNote, async () => {
      const lo = Number(minAlt.value), mx = Number(max.value);
      if (minAlt.value === '' || !(lo >= 0 && lo <= 60000)) throw new ApiError('Lowest altitude: 0 to 60000 ft.');
      if (max.value === '' || !Number.isInteger(mx) || mx < 1 || mx > 100) throw new ApiError('Aircraft at most: 1 to 100.');
      await api('PATCH', '/api/settings', { radar: { flights: { ...flCentre.value(), range_km: Number(range.value),
        min_alt_ft: Math.round(lo), ground: ground.checked, max: mx } } });
      toast('Flight radar saved');
      await radarPreview(flImg, 'flights');
    }), 'primary')),
    h('p', { class: 'muted small' }, 'Aircraft: ', link('https://adsb.fi', 'adsb.fi'), '; routes: ',
      link('https://adsb.lol', 'adsb.lol'), '.'));
  const mapCredit = h('p', { class: 'muted small' }, 'Map: borders and towns from ',
    link('https://www.naturalearthdata.com', 'Natural Earth'), ', airports from ',
    link('https://ourairports.com', 'OurAirports'), '; more towns in ČHMÚ\'s area from ',
    link('https://www.geonames.org', 'GeoNames'), ', CC BY 4.0.');
  main.replaceChildren(h('h1', { text: 'Radar' }), wxCard, flCard, mapCredit);
  await Promise.all([radarPreview(wxImg, 'radar'), radarPreview(flImg, 'flights')]).catch(() => {});
}

/* ---- MQTT and Home Assistant (spec §12, D32) ---- */

const STALE_AFTER = [[0, 'Twice the sync interval'], [3600, '1 h'], [7200, '2 h'], [21600, '6 h'], [43200, '12 h'],
                     [86400, '1 day'], [172800, '2 days'], [604800, '7 days'], [2592000, '30 days']];
const DECIMALS = [['auto', 'As the value comes, up to 3'], ['0', 'None'], ['1', '1'], ['2', '2'], ['3', '3']];
const MQTT_FIELDS_MAX = 32;
const MQTT_KINDS = [['number', 'Number'], ['text', 'Text'], ['time', 'Time']];
/* The common states of a binary sensor and a person, as words (D40); Zigbee2MQTT's contact is true while closed. */
const STATE_PAIRS = [['Open / Closed', { on: 'Open', off: 'Closed' }], ['On / Off', { on: 'On', off: 'Off' }],
                     ['Home / Away', { home: 'Home', not_home: 'Away' }],
                     ['Closed / Open (true / false)', { true: 'Closed', false: 'Open' }]];
const STATES_MAX = 8;

/* The last session (a sync's), or the kept connection in sync mode Always on. */
function mqttFacts(st) {
  const m = st.mqtt || {}, last = m.last;
  if (!m.enabled) return [['Now', 'off']];
  return [
    m.keep ? ['Now', m.connected ? 'connected' : `not connected${m.detail ? ` (${m.detail})` : ''}; it tries again`] : null,
    ['Last session', !last ? 'none yet: one runs with each sync'
      : last.result === 'ok' ? `${when(last.at)}, all well` : `${when(last.at)}: failed (${last.detail || 'no reason given'})`],
  ];
}

/* One mapping (spec §12.5): its controls, and the value it brought last. */
function mappingBox(f, value, onRemove) {
  const select = (pairs, current) => {
    const el = h('select', {}, pairs.map(([v, t]) => h('option', { value: v, selected: v === current }, t)));
    el.value = current;
    return el;
  };
  const key = h('input', { type: 'text', value: f.key || '', autocapitalize: 'off', spellcheck: 'false' });
  const label = h('input', { type: 'text', value: f.label || '' });
  const kind = select(MQTT_KINDS, f.kind === 'text' || f.kind === 'time' ? f.kind : 'number');
  const unit = h('input', { type: 'text', value: f.unit || '' });
  const decimals = select(DECIMALS, typeof f.precision === 'number' ? String(f.precision) : 'auto');
  const topic = h('input', { type: 'text', value: f.topic || '', autocapitalize: 'off', spellcheck: 'false' });
  const path = h('input', { type: 'text', value: f.json_path || '', autocapitalize: 'off', spellcheck: 'false' });
  const ttl = f.ttl_s || 0;
  const stale = select([...STALE_AFTER, ...(STALE_AFTER.some(([s]) => s === ttl) ? [] : [[ttl, duration(ttl)]])]
    .map(([s, t]) => [String(s), t]), String(ttl));
  /* A text's state labels (D40): a state of Home Assistant's shown as words; one without a label shows as it comes. */
  const stateList = h('div');
  let stateRows = [];
  const showStates = () => stateList.replaceChildren(...stateRows);
  const stateRow = (state, shown) => {
    const st = h('input', { type: 'text', value: state, autocapitalize: 'off', spellcheck: 'false' });
    const lb = h('input', { type: 'text', value: shown });
    const row = h('div', { class: 'row state' }, h('div', {}, field('State', st)), h('div', {}, field('Shown as', lb)),
      actions(button('Remove', () => { stateRows = stateRows.filter((r) => r !== row); showStates(); })));
    row.read = () => [st.value.trim(), lb.value.trim()];
    return row;
  };
  const setStates = (states) => {
    stateRows = Object.entries(states || {}).slice(0, STATES_MAX).map(([st, shown]) => stateRow(st, shown));
    showStates();
  };
  setStates(f.states);
  const numberOnly = h('div', { class: 'row' }, h('div', {}, field('Unit', unit)),
    h('div', {}, field('Decimals', decimals)));
  const textOnly = h('div', {},
    h('p', { class: 'muted small', text: 'Words for Home Assistant\'s states, such as Open for on; a state without ' +
      'one shows as it comes. Zigbee2MQTT\'s true or false can have words too (a contact is true while closed); ' +
      'without them they show as on and off.' }),
    stateList,
    actions(button('Add a state', () => {
      if (stateRows.length < STATES_MAX) {
        stateRows.push(stateRow('', ''));
        showStates();
      }
    }), ...STATE_PAIRS.map(([name, pair]) => button(name, () => setStates(pair)))));
  const showKind = () => {
    numberOnly.hidden = kind.value !== 'number';
    textOnly.hidden = kind.value !== 'text';
  };
  kind.addEventListener('change', showKind);
  showKind();
  const box = h('div', { class: 'mapping' },
    h('div', { class: 'row' }, h('div', {}, field('Key', key)), h('div', {}, field('Label', label))),
    field('Kind', kind, 'A number, a text, or a time such as a timestamp sensor\'s, shown as the clock shows times; ' +
      'a date sensor\'s date shows as a date.'),
    numberOnly, textOnly,
    field('Topic', topic), field('JSON path', path, 'Keys joined by dots, such as co2 or state.temperature; empty ' +
      'for the whole payload.'),
    field('Stale after', stale),
    h('p', { class: 'muted small', text: value ? `Last value: ${value.value || '—'}${value.state === 'stale' ? ', stale' : ''}`
      : 'No value yet: it comes with the next sync.' }),
    actions(button('Remove', onRemove)));
  /* The mapping as mqtt_fields.json has it, checked as the device would (spec §12.5); `n` names it. */
  box.read = (n) => {
    const k = key.value.trim(), name = k || `number ${n}`;
    if (!/^[a-z0-9_]{1,23}$/.test(k)) throw new ApiError(`Field ${name}: a key is 1 to 23 characters of a–z, 0–9 and _.`);
    const t = topic.value.trim();
    if (!t || bytes(t) > 127 || /[\x00-\x1f\x7f"\\]/.test(t)) { /* UTF-8 is fine: Zigbee2MQTT's names */
      throw new ApiError(`Field ${k}: a topic of 1 to 127 bytes, without quotes, backslashes or control characters.`);
    }
    if (/[+#]/.test(t)) throw new ApiError(`Field ${k}: a topic without + or #.`);
    const pth = path.value.trim();
    if (pth && (bytes(pth) > 47 || !/^[\x20-\x7e]+$/.test(pth) || /["\\]|^\.|\.$|\.\./.test(pth))) {
      throw new ApiError(`Field ${k}: the JSON path is keys joined by dots, up to 47 characters.`);
    }
    if (bytes(label.value) > 23) throw new ApiError(`Field ${k}: a label of up to 23 bytes.`);
    const kd = kind.value, number = kd === 'number';
    if (number && bytes(unit.value) > 7) throw new ApiError(`Field ${k}: a unit of up to 7 bytes.`);
    const states = new Map(); /* ha_fields.c's rules */
    for (const row of kd === 'text' ? stateRows : []) {
      const [st, shown] = row.read();
      if (!st && !shown) continue; /* an empty row is left out */
      if (!st || bytes(st) > 23 || !/^[\x20-\x7e]+$/.test(st)) {
        throw new ApiError(`Field ${k}: a state is 1 to 23 plain characters.`);
      }
      if (states.has(st)) throw new ApiError(`Field ${k}: the state ${st} twice.`);
      if (!shown) throw new ApiError(`Field ${k}: a label for the state ${st}.`);
      if (bytes(shown) > 23) throw new ApiError(`Field ${k}: a label of up to 23 bytes for the state ${st}.`);
      states.set(st, shown);
    }
    return { key: k, label: label.value.trim() || k, kind: kd, unit: number ? unit.value.trim() : '',
             precision: !number || decimals.value === 'auto' ? null : Number(decimals.value), topic: t,
             json_path: pth || null, ttl_s: Number(stale.value),
             ...(states.size ? { states: Object.fromEntries(states) } : {}) };
  };
  return box;
}

/* A place of HA's list (D48, spec §12.12): "home s2 (chart)", "grid cell 3". */
const haWhere = (q) => `${q.preset} ${q.slot || `cell ${q.cell}`}${q.show && q.show !== 'value' ? ` (${q.show})` : ''}`;

/* The fields Home Assistant's blueprint sends (D48, spec §12.12), with their places: read-only, changed in HA. */
function haFieldsCard(ha, values) {
  const fields = ha.fields || [];
  if (!fields.length && !ha.note) return null;
  return card('From Home Assistant',
    h('p', { class: 'muted small', text: 'The fields the reflbo blueprint\'s automation in Home Assistant sends, and ' +
      'where they show. Change them in that automation; a field here with the key of one above is left out.' }),
    ha.note ? h('p', { class: 'bad', text: `Home Assistant: ${ha.note}.` }) : null,
    h('ul', { class: 'list' }, fields.map((f) => {
      const v = values[`mqtt.${f.key}`];
      return h('li', {}, h('b', { text: `mqtt.${f.key}` }), ` — ${f.label || f.key}${v && v.value ? ` · ${v.value}` : ''}`,
        (f.place || []).length ? h('div', { class: 'muted small', text: `In ${f.place.map(haWhere).join(', ')}` }) : null);
    })));
}

async function mqttPage() {
  const [s, st, doc, cat, ha] = await Promise.all([api('GET', '/api/settings'), api('GET', '/api/status'),
    api('GET', '/api/mqtt_fields'), api('GET', '/api/fields'),
    api('GET', '/api/mqtt_fields_ha').catch(() => ({ fields: [] }))]); /* an image before D48 has no list */
  const m = s.mqtt || {}, now = st.mqtt || {};

  const enabled = h('input', { type: 'checkbox', checked: !!m.enabled });
  const host = h('input', { type: 'text', value: m.host || '', autocapitalize: 'off', spellcheck: 'false' });
  const port = h('input', { type: 'number', min: 1, max: 65535, value: m.port ?? 1883 });
  const user = h('input', { type: 'text', value: m.user || '', autocapitalize: 'off', autocomplete: 'off' });
  const password = h('input', { type: 'password', autocomplete: 'new-password' });
  const forget = now.password_set ? h('input', { type: 'checkbox', name: 'forget' }) : null;
  const discovery = h('input', { type: 'checkbox', checked: m.discovery !== false });
  const prefix = h('input', { type: 'text', value: m.discovery_prefix || 'homeassistant', autocapitalize: 'off' });
  const brokerNote = h('p');
  const brokerCard = card('Broker',
    h('label', { class: 'check' }, enabled, 'Connect to an MQTT broker'),
    field('Host', host, 'Its name or address, such as homeassistant.local or 192.168.1.10.'), field('Port', port),
    field('User', user), field('Password', password, now.password_set ? 'Saved on the device, which never shows it. Leave ' +
      'it empty to keep it.' : 'None saved.'),
    forget ? h('label', { class: 'check' }, forget, 'Forget the saved password') : null,
    h('label', { class: 'check' }, discovery, 'Home Assistant discovery: the device appears in Home Assistant by itself'),
    field('Discovery prefix', prefix, 'Home Assistant\'s, "homeassistant" unless you changed it there.'),
    brokerNote,
    actions(button('Save broker', () => busy(brokerCard, brokerNote, async () => {
      const h_ = host.value.trim(), pr = prefix.value.trim(), po = Number(port.value);
      if (enabled.checked && !h_) throw new ApiError('MQTT needs the broker\'s host.');
      if (h_ && (bytes(h_) > 63 || !/^[A-Za-z0-9.-]+$/.test(h_))) { /* settings.c's host_name() */
        throw new ApiError('Host: a name or an address, of letters, digits, dots and dashes; no mqtt:// or port.');
      }
      if (bytes(user.value.trim()) > 63 || /[\x00-\x1f\x7f]/.test(user.value)) {
        throw new ApiError('User: up to 63 bytes, without control characters.');
      }
      if (!Number.isInteger(po) || po < 1 || po > 65535) throw new ApiError('Port: 1 to 65535.');
      if (!pr || bytes(pr) > 31 || /^\/|\/$|[+#\s]/.test(pr) || !/^[\x21-\x7e]+$/.test(pr)) {
        throw new ApiError('Discovery prefix: up to 31 characters, without spaces, + or #, and not starting or ' +
          'ending with /.');
      }
      if (bytes(password.value) > 127) throw new ApiError('Password: up to 127 bytes.');
      const patch = { enabled: enabled.checked, host: h_, port: po, user: user.value.trim(), discovery: discovery.checked,
                      discovery_prefix: pr };
      if (password.value) patch.password = password.value;
      else if (forget && forget.checked) patch.password = null;
      await api('PATCH', '/api/settings', { mqtt: patch });
      password.value = '';
      brokerNote.className = 'good';
      brokerNote.textContent = 'Saved. The next sync connects with it.';
      toast('Broker saved');
    }), 'primary')));

  const status = h('div', {}, facts(mqttFacts(st)));
  const testNote = h('p');
  const testCard = card('Connection', status,
    h('p', { class: 'muted small', text: 'A session runs with each sync: it sends the device\'s state and takes ' +
      'Home Assistant\'s commands and the fields\' values. In sync mode Always on the device stays connected. Test ' +
      'connection tries the saved broker, which needs the device on your network.' }),
    testNote,
    actions(button('Test connection', () => busy(testCard, testNote, async () => {
      await api('POST', '/api/mqtt/test');
      testNote.className = 'muted';
      testNote.textContent = 'Connecting…';
      for (let i = 0; i < 30; i++) { /* it gives up after 10 s */
        await sleep(1000);
        const t = await api('GET', '/api/status');
        status.replaceChildren(facts(mqttFacts(t)));
        const r = (t.mqtt || {}).test || {};
        if (!r.running) {
          testNote.className = r.ok ? 'good' : 'bad';
          testNote.textContent = r.ok ? 'Connected to the broker.' : `It couldn't connect: ${r.detail || 'no reason given'}.`;
          return;
        }
      }
    }))));

  const values = Object.fromEntries((cat.fields || []).map((f) => [f.id, f]));
  const list = h('div');
  let boxes = [];
  const fieldsNote = h('p');
  const add = (f) => {
    const box = mappingBox(f, values[`mqtt.${f.key}`], () => { boxes = boxes.filter((b) => b !== box); show(); });
    boxes.push(box);
  };
  const show = () => list.replaceChildren(...boxes, ...(boxes.length < MQTT_FIELDS_MAX ? []
    : [h('p', { class: 'muted small', text: `${MQTT_FIELDS_MAX} fields at most.` })]));
  (doc.fields || []).forEach(add);
  show();
  const fieldsCard = card('Fields',
    h('p', { class: 'muted small', text: 'Values from Home Assistant and other devices, shown on the dashboard as ' +
      'mqtt.<key> fields; choose them for a preset\'s slots on the Presets page.' }),
    h('p', { class: 'muted small', text: 'The device sleeps between syncs, so it reads only retained messages: ' +
      'publishers must retain theirs, or go through Home Assistant\'s MQTT statestream. Zigbee2MQTT needs retain: true ' +
      'for each device.' }),
    list, fieldsNote,
    actions(button('Add a field', () => {
      if (boxes.length >= MQTT_FIELDS_MAX) return;
      add({ kind: 'number', precision: null, ttl_s: 0 });
      show();
    }), button('Save fields', () => busy(fieldsCard, fieldsNote, async () => {
      const fields = boxes.map((b, i) => b.read(i + 1));
      const keys = new Set();
      for (const f of fields) {
        if (keys.has(f.key)) throw new ApiError(`Two fields have the key ${f.key}.`);
        keys.add(f.key);
      }
      await api('PUT', '/api/mqtt_fields', { schema: 1, fields });
      fieldsNote.className = 'good';
      fieldsNote.textContent = 'Saved. Their values come with the next sync.';
      toast('Fields saved');
    }), 'primary')));

  const haCard = haFieldsCard(ha, values);
  main.replaceChildren(h('h1', { text: 'MQTT and Home Assistant' }), brokerCard, testCard, fieldsCard,
    ...(haCard ? [haCard] : []));
}

/* ---- Device: the settings the menu also has (spec §5.7, D19) ---- */

/* ---- Solar (spec §11.5, §11.6, D35, D36, D37) ---- */

const SOLAR_SOURCES = [['off', 'Off'], ['open-meteo', 'Open-Meteo, through the device\'s own model'],
                       ['forecast-solar', 'Forecast.Solar'], ['solcast', 'Solcast']];
const ENERGY_SOURCES = [['off', 'Off'], ['solax-dev', 'SolaX Cloud, Developer API'],
                        ['solax', 'SolaX Cloud, Token ID'], ['mqtt', 'MQTT (mapped fields)']];
/* The values the house's energy takes from MQTT's number fields (D40, spec §12.11), as energy.mqtt names them. */
const ENERGY_VALUES = [['pv', 'Solar'], ['grid', 'Grid'], ['load', 'Home'], ['battery', 'Battery'],
                       ['soc', 'Battery charge'], ['yield', 'Produced today'], ['to_grid', 'To the grid'],
                       ['from_grid', 'From the grid']];
const GRID_SIGNS = [['import', 'comes from the grid'], ['export', 'goes to the grid']];
const BATTERY_SIGNS = [['charge', 'charges it'], ['discharge', 'comes out of it']];
const COUNTERS = [['today', 'Today\'s, from 0 each midnight'], ['lifetime', 'Since installation']];
const SOLAX_REGIONS = [['eu', 'Europe'], ['cn', 'China'], ['in', 'India']];
const BATTERY_MODES = [['auto', 'Automatic: a hybrid inverter, or a charge above 0 %'], ['on', 'Shown'],
                       ['off', 'Hidden']];

function choose(options, value) {
  const el = h('select', {}, options.map(([v, t]) => h('option', { value: v, selected: v === value }, t)));
  el.value = value;
  return el;
}

/* A number input bound to obj[key]. */
function numberInput(obj, key, min, max, step) {
  return h('input', { type: 'number', min: String(min), max: String(max), step: String(step), value: String(obj[key]),
                      oninput: (ev) => { obj[key] = Number(ev.target.value); } });
}

/* A write-only key (spec §10.3): empty, it says whether one is set; what you type is sent; Clear sends null. */
function secretInput(label, isSet, hint) {
  /* new-password: a password manager never fills the device's web password into a key, which the requests send on */
  const input = h('input', { type: 'password', autocomplete: 'new-password', 'data-1p-ignore': '', 'data-lpignore': 'true',
                             placeholder: isSet ? 'set: type to replace it' : '' });
  const note = h('p', { class: 'muted small', text: isSet ? 'A key is set.' : 'None is set.' });
  const s = { input, isSet, cleared: false };
  s.value = () => (input.value ? input.value : s.cleared ? null : undefined);
  s.el = [field(label, input, hint), note,
          isSet ? actions(button('Clear the key', () => { s.cleared = true; input.value = ''; note.textContent = 'It goes when you save.'; }))
                : null];
  return s;
}

async function solarPage() {
  const [s, st, mapped, ha] = await Promise.all([api('GET', '/api/settings'), api('GET', '/api/status'),
    api('GET', '/api/mqtt_fields').catch(() => ({ fields: [] })),
    api('GET', '/api/mqtt_fields_ha').catch(() => ({ fields: [] }))]);
  const solar = s.solar || {}, energy = s.energy || {}, keys = solar.keys || {}, ekeys = energy.keys || {};

  const source = choose(SOLAR_SOURCES, solar.source || 'off');
  const planes = (Array.isArray(solar.planes) && solar.planes.length ? solar.planes : [{ kwp: 5, tilt: 35, azimuth: 0 }])
    .slice(0, 2).map((q) => ({ kwp: q.kwp, tilt: q.tilt, azimuth: q.azimuth }));
  const planeBox = h('div');
  const showPlanes = () => planeBox.replaceChildren(...[...planes.map((q, i) => h('div', {},
    h('h3', { text: planes.length > 1 ? `Plane ${i + 1}` : 'The roof' }),
    h('div', { class: 'row' }, h('div', {}, field('kWp', numberInput(q, 'kwp', 0.1, 100, 0.01))),
      h('div', {}, field('Tilt (°)', numberInput(q, 'tilt', 0, 90, 1))),
      h('div', {}, field('Azimuth (°)', numberInput(q, 'azimuth', -180, 180, 1)))),
    planes.length > 1 ? actions(button('Remove this plane', () => { planes.splice(i, 1); showPlanes(); })) : null)),
  h('p', { class: 'muted small', text: 'Azimuth 0 is south, -90 east, 90 west.' }),
  planes.length < 2 ? actions(button('Add a second plane', () => { planes.push({ kwp: 2, tilt: 35, azimuth: -90 }); showPlanes(); }))
    : null].filter(Boolean));
  showPlanes();
  const model = { losses: solar.losses_pct ?? 14, inverter: solar.inverter_kw ?? 0 };
  const modelBox = h('div', { class: 'row' },
    h('div', {}, field('Losses (%)', numberInput(model, 'losses', 0, 50, 1))),
    h('div', {}, field('Inverter limit (kW)', numberInput(model, 'inverter', 0, 100, 0.01), '0 for none.')));
  const fsKey = secretInput('Forecast.Solar key (optional)', !!keys.fs_key,
    'Without one: one plane, hourly values, today and tomorrow. A second plane needs one.');
  const scKey = secretInput('Solcast API key', !!keys.solcast_key);
  const sites = [secretInput('First site id', (keys.solcast_sites || 0) >= 1),
                 secretInput('Second site id (optional)', (keys.solcast_sites || 0) >= 2)];
  const fsBox = h('div', {}, fsKey.el);
  const scBox = h('div', {}, h('p', { class: 'muted small', text: 'Solcast knows the roof: its tilt, azimuth and kWp ' +
    'are set on solcast.com. A hobbyist account has 10 calls a day: the device asks at most every 3 h with one site, ' +
    'every 6 h with two, and keeps the forecast it has in between.' }), scKey.el, sites[0].el, sites[1].el);
  const show = () => {
    const v = source.value;
    planeBox.hidden = v !== 'open-meteo' && v !== 'forecast-solar';
    modelBox.hidden = v !== 'open-meteo';
    fsBox.hidden = v !== 'forecast-solar';
    scBox.hidden = v !== 'solcast';
  };
  source.addEventListener('change', show);
  show();

  const esource = choose(ENERGY_SOURCES, energy.source || 'off');
  const region = choose(SOLAX_REGIONS, energy.region || 'eu');
  const clientId = secretInput('Client ID', !!ekeys.solax_client_id);
  const secret = secretInput('Client Secret', !!ekeys.solax_client_secret);
  const devBox = h('div', {}, h('p', { class: 'muted small', text: 'From developer.solaxcloud.com: the Client ID and ' +
    'Client Secret of the application you created there. The device logs in with them and finds the plant and its ' +
    'inverter, battery and meter itself; today\'s totals are SolaX\'s own.' }), clientId.el, secret.el,
  field('Region', region, 'Where the SolaX account is.'));
  const token = secretInput('Token ID', !!ekeys.solax_token, 'From the API page of solaxcloud.com, for accounts ' +
    'that have one.');
  const sn = secretInput('Registration number', !!ekeys.solax_sn, 'The dongle\'s, on its label.');
  const battery = choose(BATTERY_MODES, energy.battery || 'auto');
  const solaxBox = h('div', {}, token.el, sn.el);
  /* D40: each value from a number field of the MQTT page; one whose field is gone stays, marked */
  const em = energy.mqtt || {};
  const own = mapped.fields || [], fromHa = (ha.fields || []).filter((f) => !own.some((o) => o.key === f.key));
  const numbers = [...own, ...fromHa].filter((f) => f.kind === 'number');
  const valueSelect = (key) => {
    const current = em[key] || '';
    const options = [['', '(none)'], ...numbers.map((f) => [f.key, `${f.label || f.key} (${f.key}${fromHa.includes(f)
      ? ', from Home Assistant' : ''})`])];
    if (current && !numbers.some((f) => f.key === current)) options.push([current, `${current} (no mapping)`]);
    return choose(options, current);
  };
  const values = ENERGY_VALUES.map(([key]) => valueSelect(key));
  const gridSign = choose(GRID_SIGNS, em.grid_sign === 'export' ? 'export' : 'import');
  const batSign = choose(BATTERY_SIGNS, em.battery_sign === 'discharge' ? 'discharge' : 'charge');
  const counters = choose(COUNTERS, em.totals === 'lifetime' ? 'lifetime' : 'today');
  const mqttBox = h('div', {},
    h('p', { class: 'muted small' }, 'From the number fields mapped on the ',
      h('a', { href: '#mqtt' }, 'MQTT page'), ': solar and grid are needed, the rest may be left out. Powers in kW ' +
      'or W, energies in kWh or Wh, the charge in %.'),
    ENERGY_VALUES.map(([, name], i) => field(name, values[i])),
    field('A positive grid value', gridSign), field('A positive battery value', batSign),
    field('Counters', counters, 'To and from the grid. Produced today is today\'s either way.'));
  const eshow = () => {
    solaxBox.hidden = esource.value !== 'solax';
    devBox.hidden = esource.value !== 'solax-dev';
    mqttBox.hidden = esource.value !== 'mqtt';
  };
  esource.addEventListener('change', eshow);
  eshow();

  const note = h('p');
  const save = card(null, note, actions(button('Save', () => busy(save, note, async () => {
    const touched = sites.some((x) => x.value() !== undefined);
    if (touched && sites.some((x) => x.isSet && x.value() === undefined)) {
      throw new ApiError('Type both site ids, or clear the one you don\'t want.');
    }
    if (esource.value === 'mqtt' && (!values[0].value || !values[1].value)) {
      throw new ApiError('The house\'s energy from MQTT needs its solar and grid values.');
    }
    const out = { solar: { source: source.value, planes: planes.map((q) => ({ kwp: Number(q.kwp), tilt: Number(q.tilt),
                                                                             azimuth: Number(q.azimuth) })),
                           losses_pct: Number(model.losses), inverter_kw: Number(model.inverter) },
                  energy: { source: esource.value, region: region.value, battery: battery.value } };
    const put = (obj, key, v) => { if (v !== undefined) obj[key] = v; };
    put(out.solar, 'fs_key', fsKey.value());
    put(out.solar, 'solcast_key', scKey.value());
    if (touched) out.solar.solcast_sites = sites.map((x) => x.value() || '').filter(Boolean);
    put(out.energy, 'solax_token', token.value());
    put(out.energy, 'solax_sn', sn.value());
    put(out.energy, 'solax_client_id', clientId.value());
    put(out.energy, 'solax_client_secret', secret.value());
    if (esource.value === 'mqtt') {
      out.energy.mqtt = { ...Object.fromEntries(ENERGY_VALUES.map(([key], i) => [key, values[i].value])),
                          grid_sign: gridSign.value, battery_sign: batSign.value, totals: counters.value };
    }
    await api('PATCH', '/api/settings', out);
    note.className = 'good';
    note.textContent = 'Saved.';
    toast('Saved');
  }), 'primary')));

  const facts2 = h('div');
  const showNow = (status) => {
    const f = status.solar || {}, e = status.energy || {};
    facts2.replaceChildren(facts([
      ['Forecast', f.fetched_at ? `from ${when(f.fetched_at)}` : 'none yet'],
      f.kept ? ['Its last step', f.kept !== 'kept' ? `kept the forecast (${f.kept})` : 'kept the forecast: Solcast ' +
        `is asked again from ${f.next_at ? when(f.next_at) : 'its next sync'}, within its 10 calls a day`] : null,
      f.error ? ['Its last call', `failed: ${f.error}`] : null,
      ['House reading', e.reading_at ? `from ${when(e.reading_at)}` : 'none yet'],
      e.source === 'solax-dev' ? ['SolaX plant', e.plant || 'not found yet'] : null,
      e.error ? ['Its last step', `failed: ${e.error}`] : null,
    ]));
  };
  showNow(st);
  const checkNote = h('p');
  const nowCard = card('Now', facts2, checkNote, actions(button('Check now', () => busy(nowCard, checkNote, async () => {
    const before = await api('GET', '/api/status');
    const tried = (x) => `${(x.solar || {}).tried_at}/${(x.energy || {}).tried_at}`;
    await api('POST', '/api/solar/check');
    checkNote.className = 'muted';
    checkNote.textContent = 'Checking…';
    for (let i = 0; i < 40; i++) { /* the two steps take some seconds, 45 s at most (spec §9.3) */
      await sleep(1500);
      const now = await api('GET', '/api/status');
      if (tried(now) !== tried(before)) {
        showNow(now);
        checkNote.className = 'good';
        checkNote.textContent = 'Checked.';
        return;
      }
    }
    checkNote.textContent = 'No result yet; see Sync.';
  }))));

  main.replaceChildren(h('h1', { text: 'Solar' }),
    card('PV forecast', field('Source', source), planeBox, modelBox, fsBox, scBox),
    card('The house\'s energy', field('Source', esource), devBox, solaxBox, mqttBox, field('Home battery', battery)),
    save, nowCard,
    card('Credits', h('p', { class: 'muted small', text: 'Forecasts: Open-Meteo (CC BY 4.0), Forecast.Solar (CC BY-SA ' +
      '4.0), Solcast (for personal use only, as its terms say). The house\'s readings: SolaX Cloud, or MQTT.' })));
}

/* ---- PC (spec §10.3, §12a, M7, D44) ---- */

const HWINFO_STATES = { ok: 'running', 'not running': 'not running', 'shm off': 'running, its Shared Memory Support off',
                        stale: 'not updating', unknown: '—' };
/* The panel's frame time (ms) at the refresh rate on the Device page: a reading faster than it can't show. */
const frameMs = (settings) => Math.round(1000 / ((settings.display || {}).lpm_hz || 1));
const msLabel = (ms) => (ms < 1000 ? `${ms} ms` : `${+(ms / 1000).toFixed(2)} s`);

async function pcPage() {
  const [s, doc, pc] = await Promise.all([api('GET', '/api/settings'), api('GET', '/api/presets'), api('GET', '/api/pc')]);
  const set = s.pc || {}, keys = set.keys || {};
  const enabled = h('input', { type: 'checkbox', checked: !!set.enabled });
  const host = h('input', { type: 'text', value: set.host || '', placeholder: '192.168.1.20 or desktop-pc.local',
                            autocapitalize: 'off', spellcheck: 'false' });
  const conn = { port: set.port ?? 47123, interval: set.interval_ms ?? 1000 };
  const port = numberInput(conn, 'port', 1, 65535, 1);
  const interval = numberInput(conn, 'interval', 250, 10000, 50);
  const frame = frameMs(s);
  const warning = h('p', { class: 'bad small' });
  const warn = () => {
    const ms = Number(conn.interval);
    warning.hidden = !(ms < frame);
    warning.textContent = `Shorter than the panel's frame time (${msLabel(frame)} at ${(s.display || {}).lpm_hz || 1} Hz, ` +
      'on the Device page): the values in between don\'t show.';
  };
  interval.addEventListener('input', warn);
  warn();
  const token = secretInput('Token', !!keys.token, 'From the PC app\'s page: ABCDE-FGHIJ-…, with or without the dashes.');
  const always = h('input', { type: 'checkbox', checked: set.auto_always !== false });
  const preset = choose([['', 'None'], ...doc.presets.map((p) => [p.id, p.name])], set.preset ?? 'pc');
  const note = h('p');
  const save = card(null, note, actions(button('Save', () => busy(save, note, async () => {
    const out = { pc: { enabled: enabled.checked, host: host.value.trim(), port: Number(conn.port),
                        interval_ms: Number(conn.interval), auto_always: always.checked, preset: preset.value } };
    const t = token.value();
    if (t !== undefined) out.pc.token = t;
    await api('PATCH', '/api/settings', out);
    note.className = 'good';
    note.textContent = 'Saved.';
    toast('Saved');
  }), 'primary')));

  const nowBox = h('div');
  const showNow = (x) => {
    const age = x.age_ms ? msLabel(x.age_ms) + ' ago' : '—';
    nowBox.replaceChildren(facts([
      ['Session', x.demo ? 'the sample PC (pc demo)' : x.session ? (x.connected ? 'running' : 'running, reconnecting')
        : x.since ? `none since ${when(x.since)}` : 'none yet'],
      x.name ? ['PC', x.name] : null,
      x.session ? ['HWiNFO', HWINFO_STATES[x.hwinfo] || x.hwinfo] : null,
      x.session ? ['Last message', age] : null,
      x.session && x.set_always ? ['Sync mode', 'Always on, until the session ends'] : null,
      x.trouble ? ['Last trouble', x.trouble] : null,
      x.step && x.step.at ? ['Last sync\'s PC step', `${x.step.result}${x.step.detail ? `: ${x.step.detail}` : ''}`] : null,
      x.test && x.test.at ? ['Last test', `${when(x.test.at)}: ${x.test.result === 'ok' ? 'found' : 'not found'}` +
        `${x.test.detail ? ` (${x.test.detail})` : ''}`] : null,
    ]), ...(x.catalog && x.catalog.length ? [h('h3', { text: `Readings (${x.catalog.length})` }),
      h('ul', { class: 'plain small' }, x.catalog.map((r) => h('li', {}, h('b', { text: r.label || r.id }),
        ` pc.${r.id}${r.unit ? ` · ${r.unit}` : ''}`)))]
      : [h('p', { class: 'muted small', text: 'No readings yet: they come with the first session, and stay for the ' +
        'Presets page while the PC is off.' })]));
  };
  showNow(pc);
  const testNote = h('p');
  const nowCard = card('Now', nowBox, testNote, actions(button('Test', () => busy(nowCard, testNote, async () => {
    const before = (pc.test || {}).at || 0;
    await api('POST', '/api/pc/test');
    testNote.className = 'muted';
    testNote.textContent = 'Asking the PC…';
    for (let i = 0; i < 20; i++) { /* joining Wi-Fi first can take some seconds */
      await sleep(1000);
      const now = await api('GET', '/api/pc');
      if ((now.test || {}).at && now.test.at !== before) {
        showNow(now);
        const ok = now.test.result === 'ok';
        testNote.className = ok ? 'good' : 'bad';
        testNote.textContent = ok ? `Found ${now.name || 'the PC'}.` : sentence(`Not found: ${now.test.detail || 'no answer'}`);
        return;
      }
    }
    testNote.textContent = 'No answer yet.';
  }))));

  main.replaceChildren(h('h1', { text: 'PC' }),
    card('PC stats', h('label', { class: 'check' }, enabled, 'On'),
      h('p', { class: 'muted small', text: 'The PC runs reflbo-stats, which reads HWiNFO. A sync looks for it; while it ' +
        'answers, its readings come live.' }),
      field('Address', host), field('Port', port), token.el,
      field('A reading every (ms)', interval, '250 ms to 10 s.'), warning),
    card('When the PC is on', h('label', { class: 'check' }, always, 'Switch to Always on'),
      h('p', { class: 'muted small', text: 'Without it, a session starts only in sync mode Always on.' }),
      field('Show preset', preset, 'When the PC goes quiet, what you haven\'t changed comes back.')),
    save, nowCard);
}

/* ---- Show as (spec §5.3, §10.3, M7, D44) ---- */

const SHOW_AS = [['', 'Value'], ['chart', 'History chart'], ['bar', 'Bar'], ['ring', 'Ring'], ['gauge', 'Gauge']];
const SPANS = [10, 30, 60, 300, 900, 1800, 3600, 7200, 21600, 43200, 86400];
const spanLabel = (s) => (s % 3600 === 0 ? `${s / 3600} h` : s >= 120 && s % 60 === 0 ? `${s / 60} min` : `${s} s`);
/* Whether a visual has room in w×h, by the rules GET /api/layouts publishes. */
function showFits(as, w, hgt) {
  const v = (catalogue.visuals || {})[as];
  return !!v && w >= v.min_w && hgt >= v.min_h;
}
/* A slot's or a cell's visual, for a field that is a number: the visuals that fit, a minimum and maximum (empty for
 * the field's own, auto for a chart's), a chart's span and its numbers. `set` gets the new one, or undefined. */
/* The field a slot names: its catalogue's entry, or a PC reading the PC no longer sends, still a number. */
const fieldNamed = (ed, id) => ed.fields.find((f) => f.id === id)
  || (id && id.startsWith('pc.') ? { id, label: id, kind: 'number', numeric: true } : undefined);

function showEditor(f, w, hgt, vis, set) {
  if (!f || !f.numeric) return null;
  let cur = vis; /* the controls below change it one after another, without a redraw between */
  const update = (next, rerender) => {
    cur = next;
    set(next, rerender);
  };
  const offered = SHOW_AS.filter(([as]) => !as || showFits(as, w, hgt));
  const as = vis && offered.some(([a]) => a === vis.as) ? vis.as : '';
  const kind = choose(offered, as);
  kind.addEventListener('change', (ev) => {
    const a = ev.target.value;
    update(!a ? undefined : a === 'chart' ? { as: a, span_s: 60, numbers: true } : { as: a }, true);
  });
  if (!as) return h('div', { class: 'show' }, field('Show as', kind));
  const ownRange = f.min !== undefined && f.max !== undefined;
  const bound = (key, label) => h('div', {}, field(label, h('input', {
    type: 'text', inputmode: 'decimal', value: cur[key] === undefined ? '' : String(cur[key]),
    placeholder: ownRange ? String(f[key]) : as === 'chart' ? 'auto' : '',
    onchange: (ev) => {
      const t = ev.target.value.trim().replace(',', '.'), next = { ...cur };
      if (t === '') delete next[key];
      else if (as === 'chart' && t.toLowerCase() === 'auto') next[key] = 'auto';
      else if (Number.isFinite(Number(t))) next[key] = Number(t);
      else {
        ev.target.value = cur[key] === undefined ? '' : String(cur[key]);
        return toast(as === 'chart' ? 'A number, or auto' : 'A number');
      }
      update(next, false);
    } })));
  const parts = [field('Show as', kind), h('div', { class: 'row' }, bound('min', 'Minimum'), bound('max', 'Maximum'))];
  if (!ownRange && as !== 'chart') {
    parts.push(h('p', { class: 'muted small', text: 'This field has no range of its own: left empty, it runs from 0 to ' +
      'a round number past the value.' }));
  }
  if (as === 'chart') {
    const spans = SPANS.includes(vis.span_s ?? 60) ? SPANS : [...SPANS, vis.span_s].sort((a, b) => a - b);
    const span = choose(spans.map((x) => [String(x), spanLabel(x)]), String(vis.span_s ?? 60));
    span.addEventListener('change', (ev) => update({ ...cur, span_s: Number(ev.target.value) }, false));
    parts.push(field('Span', span, 'Up to 1 h from each value; longer from each minute\'s low, mean and high.'),
      h('label', { class: 'check' }, h('input', { type: 'checkbox', checked: vis.numbers !== false,
        onchange: (ev) => update({ ...cur, numbers: ev.target.checked }, false) }), 'Numbers over the chart'));
  }
  return h('div', { class: 'show' }, parts);
}

const LANGUAGES = [['en', 'English'], ['cs', 'Čeština'], ['pl', 'Polski']];
const SENSOR_MIN = [1, 2, 5, 10, 15, 30];
const RATES = [0.25, 0.5, 1, 2, 4, 8];

async function devicePage() {
  const [s, st] = await Promise.all([api('GET', '/api/settings'), api('GET', '/api/status')]);
  const sensors = s.sensors || {}, display = s.display || {};
  const select = (pairs, current) => h('select', {}, pairs.map(([v, t]) => h('option', { value: v, selected: v === current }, t)));
  const language = select(LANGUAGES, s.language || 'en');
  const unit = select([['C', '°C'], ['F', '°F']], (s.units || {}).temp === 'F' ? 'F' : 'C');
  const temp = h('input', { type: 'number', step: 0.1, min: -10, max: 10, value: sensors.temp_offset_c ?? 0 });
  const hum = h('input', { type: 'number', step: 0.5, min: -20, max: 20, value: sensors.hum_offset_pct ?? 0 });
  const every = select(SENSOR_MIN.map((m) => [String(m), `${m} min`]), String(sensors.interval_min ?? 5));
  const update = select(Array.from({ length: 15 }, (_, i) => [String(i + 1), `${i + 1} min`]), String(display.update_min ?? 1));
  const rate = select(RATES.map((r) => [String(r), `${String(r)} Hz`]), String(display.lpm_hz ?? 1));
  const bat = s.battery || {};
  const learned = Array.isArray(bat.learned_mv); /* D21: a full discharge was learned */
  const levelFrom = select([['curve', 'The built-in Li-ion curve'], ['manual', 'My own voltages'],
    ...(learned ? [['learned', `Learned from a discharge (${new Date(bat.learned_at * 1000).toISOString().slice(0, 10)})`]] : [])],
    bat.level_from === 'manual' || (learned && bat.level_from === 'learned') ? bat.level_from : 'curve');
  const learn = (st.battery && st.battery.learn) || { state: 'off', hours: 0 };
  const learnNote = h('p', { class: 'muted small', text: {
    waiting: 'Learning: waiting for a full charge. Charge the battery full, then unplug it.',
    recording: `Learning: ${learn.hours} h of discharge so far. It ends when the battery is low.`,
    failed: 'The last discharge was too short to learn from; the next full charge tries again.',
  }[learn.state] || 'The device can learn this battery\'s own curve from one full discharge: charge it full, ' +
    'unplug it, and it learns until the battery is low, about a week on this board. It then uses that curve.' });
  const running = ['waiting', 'recording', 'failed'].includes(learn.state);
  const learnButton = button(running ? 'Stop learning' : 'Learn from the next full discharge', () => busy(batCard,
    learnNote, async () => {
      await api('POST', '/api/battery/learn', running ? { stop: true } : { start: true });
      await devicePage();
    }));
  const fullV = h('input', { type: 'number', step: 0.01, min: 3.6, max: 4.4, value: bat.full_v ?? 4.2 });
  const emptyV = h('input', { type: 'number', step: 0.01, min: 3, max: 4, value: bat.empty_v ?? 3.27 });
  const note = h('p');
  const batCard = card('Battery', field('Battery level from', levelFrom), field('Full, V', fullV), field('Empty, V', emptyV,
    'With your own voltages the level follows the Li-ion curve stretched between them. Read them on the ' +
    'Status page: full just after the charger stops, empty when the device shows its low-battery screen.'),
  learnNote, actions(learnButton));
  const form = h('div', {},
    card('Language and units', field('Language on the device', language), field('Temperature', unit)),
    card('Sensors', field('Temperature offset, °C', temp, 'Added to every reading. The board warms the sensor by ' +
      'about 2 °C, which the default −2.0 makes up for; trim it against a thermometer you trust.'),
    field('Humidity offset, %', hum), field('Measure every', every)),
    card('Screen', field('Update every', update, 'How often the dashboard is redrawn. Each update wakes the device.'),
      field('Refresh rate', rate, 'How often the panel repaints its image between updates. At 1 Hz it looked as ' +
        'good as the faster rates (D12).')),
    batCard,
    note,
    actions(button('Save', () => busy(form, note, async () => {
      const t = Number(temp.value), hu = Number(hum.value);
      if (temp.value === '' || !(t >= -10 && t <= 10)) throw new ApiError('Temperature offset: -10 to 10 °C.');
      if (hum.value === '' || !(hu >= -20 && hu <= 20)) throw new ApiError('Humidity offset: -20 to 20 %.');
      const battery = { level_from: levelFrom.value };
      if (levelFrom.value === 'manual') {
        const fv = Number(fullV.value), ev = Number(emptyV.value);
        if (emptyV.value === '' || !(ev >= 3 && ev <= 4)) throw new ApiError('Empty: 3.0 to 4.0 V.');
        if (fullV.value === '' || !(fv >= 3.6 && fv <= 4.4)) throw new ApiError('Full: 3.6 to 4.4 V.');
        if (Math.round((fv - ev) * 100) < 30) throw new ApiError('Full must be at least 0.3 V above empty.');
        Object.assign(battery, { empty_v: Math.round(ev * 100) / 100, full_v: Math.round(fv * 100) / 100 });
      }
      await api('PATCH', '/api/settings', {
        language: language.value,
        units: { temp: unit.value },
        sensors: { temp_offset_c: Math.round(t * 10) / 10, hum_offset_pct: Math.round(hu * 2) / 2,
                   interval_min: Number(every.value) },
        display: { update_min: Number(update.value), lpm_hz: Number(rate.value) },
        battery,
      });
      toast('Saved');
    }), 'primary')));
  main.replaceChildren(h('h1', { text: 'Device' }), form);
}

/* ---- Presets (spec §5.4) ---- */

const LAYOUT_NAMES = { classic: 'Classic', weather: 'Weather', grid: 'Grid', focus: 'Focus', radar: 'Radar',
                       flights: 'Flights', split: 'Split', solar: 'Solar', energy: 'Energy' };
const NO_SLOTS = { radar: 'This layout draws the weather radar: its centre and zoom are on the Radar page.',
                   flights: 'This layout draws the flight radar: its centre, range and filters are on the Radar page.',
                   solar: 'This layout draws today\'s PV forecast: its source is on the Solar page.',
                   energy: 'This layout draws the house\'s energy now: its source is on the Solar page.' };
/* The sync step a field's data come from (spec §9.3, D35): a field whose step is off ages out. */
const fieldStep = (id) => (/^(wx\.)/.test(id) ? 'weather' : /^(aq|pollen)\./.test(id) ? 'air' : id === 'rain.map' ? 'radar'
  : id.startsWith('pv.') ? 'solar' : id.startsWith('energy.') ? 'energy' : id.startsWith('pc.') ? 'pc'
  : id.startsWith('mqtt.') ? 'mqtt' : null);
const FIELD_GROUPS = [['solar', 'Solar forecast'], ['energy', 'House energy'], ['pc', 'PC'], ['mqtt', 'MQTT']];

/* A slot's or a cell's choices: the fields `fits` allows, the Solar and Energy ones in their groups, each marked
 * when its sync step is off. */
function fieldOptions(ed, fits, selected) {
  const option = (f) => h('option', { value: f.id, selected: selected === f.id },
    `${f.label} — ${f.value || 'no data yet'}${ed.stepsOff.has(fieldStep(f.id)) ? ' (its sync step is off)' : ''}`);
  const grouped = new Set(FIELD_GROUPS.map(([k]) => k));
  /* a PC reading the PC no longer sends (spec §12a.3): it stays, named, until the slot changes */
  const gone = selected && selected.startsWith('pc.') && !fits.some((f) => f.id === selected)
    ? h('option', { value: selected, selected: true }, `${selected} (not sent now)`) : null;
  return [h('option', { value: '' }, '(empty)'), gone, fits.filter((f) => !grouped.has(fieldStep(f.id))).map(option),
          FIELD_GROUPS.map(([k, label]) => {
            const list = fits.filter((f) => fieldStep(f.id) === k);
            return list.length ? h('optgroup', { label }, list.map(option)) : null;
          }), unlisted(ed, selected)];
}
const CYCLE_S = [10, 15, 30, 60, 120, 300, 600, 900, 1800, 3600];
const cycleLabel = (s) => (s < 60 ? `${s} s` : s < 3600 ? `${s / 60} min` : `${s / 3600} h`);
const DAYS = ['Mo', 'Tu', 'We', 'Th', 'Fr', 'Sa', 'Su']; /* bit 0 is Monday */

/* A cycle window's end (spec §5.4, D41): "HH:MM", or sunrise or sunset with "+N" or "-N" minutes. Read as it is
 * written, offsets out of range included, so the editor shows it and windowError() names what's wrong. */
function parseBound(text) {
  const m = /^(?:(\d\d:\d\d)|(sunrise|sunset)(?:([+-]\d+))?)$/.exec(text || '');
  if (!m) return { kind: 'time', time: '07:00' };
  return m[1] ? { kind: 'time', time: m[1] } : { kind: m[2], offset: Number(m[3] || 0) };
}
const boundOk = (text) => /^(?:([01]\d|2[0-3]):[0-5]\d|(sunrise|sunset)([+-](?:[1-9]\d?|1[0-7]\d|180))?)$/.test(text || '');
const windowText = (w) => `${w.from} – ${w.until}${(w.days ?? 127) === 127 ? ''
  : `, ${DAYS.filter((d, bit) => (w.days ?? 127) & (1 << bit)).join(' ')}`}`;

/* What the device would refuse in a preset's window (spec §5.4), as a sentence; null when it takes it. */
function windowError(p) {
  const w = p.window;
  if (!w) return null;
  if (!boundOk(w.from) || !boundOk(w.until)) return `${p.name}: a window's ends are times, or sunrise or sunset within 180 minutes.`;
  if (w.from === w.until) return `${p.name}: the window's from and until can't be the same.`;
  const days = w.days ?? 127;
  if (!Number.isInteger(days) || days < 1 || days > 127) return `${p.name}: a window opens on one day at least.`;
  return null;
}
let catalogue = null; /* GET /api/layouts, cached: it doesn't change while the page is open */

function uniqueId(doc, base) {
  const stem = (base.toLowerCase().normalize('NFD').replace(/[^a-z0-9_-]+/g, '-').replace(/^-+|-+$/g, '') || 'preset')
    .slice(0, 12);
  let id = stem;
  for (let i = 2; doc.presets.some((p) => p.id === id); i++) id = `${stem}-${i}`.slice(0, 15);
  return id;
}

/* A title as the device keeps it: at most 23 bytes of UTF-8, cut where a letter starts (spec §10.3, D42). */
function cutTitle(s) {
  let out = '';
  for (const ch of s.trim()) {
    if (bytes(out + ch) > 23) break;
    out += ch;
  }
  return out;
}

/* A slot's or cell's own title, in place of its field's label: `set` gets it cut, or '' to clear it. */
function titleInput(value, f, set) {
  const input = h('input', { type: 'text', value: value || '', placeholder: f ? f.label : '', onchange: (ev) => {
    ev.target.value = cutTitle(ev.target.value);
    set(ev.target.value);
  } });
  return [h('label', { class: 'title-label', text: 'Title' }), input];
}

/* Import (spec §10.3, D42): a file Export wrote, or a bare preset. The device checks it as it checks a save, in its
 * place after the selected preset; one it refuses isn't added. */
async function importPreset(ed, input) {
  const f = input.files && input.files[0];
  input.value = '';
  if (!f) return;
  const doc = ed.doc;
  if (doc.presets.length >= 16) return toast('16 presets at most');
  let obj;
  try { obj = JSON.parse(await f.text()); } catch (e) { return toast('That file is not JSON.'); }
  const p = obj && obj.reflbo === 'preset' ? obj.preset : obj;
  if (!p || typeof p !== 'object' || typeof p.layout !== 'string') return toast('That file holds no preset.');
  const copy = JSON.parse(JSON.stringify(p));
  copy.name = String(copy.name || copy.id || 'Preset').slice(0, 23);
  copy.id = uniqueId(doc, copy.name);
  copy.in_cycle = true; /* a new preset shows up on KEY */
  const isObj = (x) => x !== null && typeof x === 'object' && !Array.isArray(x);
  copy.options = isObj(copy.options) ? copy.options : {};
  if (copy.layout === 'split') { /* the editor's shape: a tree, or slots, never neither */
    copy.split = isObj(copy.split) ? copy.split : {};
    delete copy.slots;
  } else {
    copy.slots = isObj(copy.slots) ? copy.slots : {};
    delete copy.split;
  }
  const presets = [...doc.presets.slice(0, ed.sel + 1), copy, ...doc.presets.slice(ed.sel + 1)];
  try {
    await api('POST', '/api/preview.bmp?preset=' + encodeURIComponent(copy.id), { ...doc, presets });
  } catch (e) {
    return toast(`Can't import ${copy.name}: ${e.message}`);
  }
  doc.presets = presets;
  ed.sel++;
  toast(`${copy.name} imported. Save keeps it.`);
  changed(ed, true);
}

async function presetsPage() {
  if (!catalogue) catalogue = await api('GET', '/api/layouts');
  const [doc, fieldList, settings, ha] = await Promise.all([api('GET', '/api/presets'), api('GET', '/api/fields'),
    api('GET', '/api/settings').catch(() => ({})), api('GET', '/api/mqtt_fields_ha').catch(() => ({ fields: [] }))]);
  const steps = (settings.sync || {}).steps;
  const ed = {
    doc, fields: fieldList.fields, dirty: false,
    stepsOff: new Set(Array.isArray(steps) ? STEP_SWITCHES.map(([k]) => k).filter((k) => !steps.includes(k)) : []),
    sel: Math.max(0, doc.presets.findIndex((p) => p.id === doc.active)),
    img: h('img', { class: 'screen', alt: 'Preview' }), previewNote: h('p', { class: 'small' }),
    timer: null, url: null, saveNote: h('p'),
    haPlaces: (ha.fields || []).flatMap((f) => (f.place || []).map((q) => ({ ...q, key: f.key }))),
  };
  if (!ed.doc.schedule) ed.doc.schedule = { enabled: false, entries: [] };
  renderPresets(ed);
  preview(ed);
}

/* The preview, with each slot's name at its top right corner, as the slot fields below call them
 * (the renderer puts captions top left); a split preset's cells by their numbers. */
/* A slot's or a cell's field the catalogue doesn't list, such as an mqtt.<key> no mapping names (spec §12.5): an
 * option of its own, so the slot shows it and keeps it. */
const unlisted = (ed, id) => (id && !ed.fields.some((f) => f.id === id)
  ? h('option', { value: id, selected: true }, id.startsWith('mqtt.') ? `${id} (no mapping)` : id) : null);

/* A slot or cell HA's list fills (D48, spec §12.12): it shows the field HA put there. Read-only in the editor. */
const fromHa = (ed, p, slot, cell, field) => ed.haPlaces.some((q) => q.preset === p.id
  && (slot ? q.slot === slot : q.cell === cell) && field === `mqtt.${q.key}`);
const haNote = () => h('p', { class: 'muted small', text: 'From Home Assistant: change it in the blueprint\'s automation.' });

function previewBox(ed, slots) {
  const pct = (v, of) => `${+(100 * v / of).toFixed(3)}%`;
  return h('div', { class: 'preview' }, ed.img, slots.map((slot) => {
    const tag = h('span', { class: 'slot-tag', text: slot.id });
    tag.style.left = pct(slot.x + slot.w, catalogue.width);
    tag.style.top = pct(slot.y, catalogue.height);
    return tag;
  }));
}

function layoutOf(id) {
  return catalogue.layouts.find((l) => l.id === id) || catalogue.layouts[0];
}

/* ---- the split layout (spec §5.2, D31): its tree, by the rules GET /api/layouts publishes ---- */

const splitArea = () => ({ x: catalogue.split.x, y: catalogue.split.y, w: catalogue.split.w, h: catalogue.split.h });

/* A split's two parts of r: the first gets its ratio, rounded down, then a 1 px gap. */
function splitParts(node, r) {
  const [num, den] = node.ratio.split('/').map(Number);
  if (node.split === 'columns') {
    const first = Math.floor(r.w * num / den);
    return [{ x: r.x, y: r.y, w: first, h: r.h }, { x: r.x + first + 1, y: r.y, w: r.w - first - 1, h: r.h }];
  }
  const first = Math.floor(r.h * num / den);
  return [{ x: r.x, y: r.y, w: r.w, h: first }, { x: r.x, y: r.y + first + 1, w: r.w, h: r.h - first - 1 }];
}

/* The cells under `node` with their rectangles, in the device's order: its error messages count them so. */
function splitCells(node, r, out = []) {
  if (!node.split) out.push({ node, r });
  else splitParts(node, r).forEach((part, i) => splitCells(i ? node.b : node.a, part, out));
  return out;
}

/* Every part of the tree is at least min_w × min_h. */
function splitFits(node, r) {
  if (r.w < catalogue.split.min_w || r.h < catalogue.split.min_h) return false;
  if (!node.split) return true;
  const [a, b] = splitParts(node, r);
  return splitFits(node.a, a) && splitFits(node.b, b);
}

/* A cell's size class, or the size a field of `kind` draws at in it: the first size, largest first, whose
 * least width and height it has; null if none. */
function splitSize(w, h, kind) {
  const wide = w >= catalogue.split.narrow_w ? 1 : 0;
  const size = catalogue.split.sizes.find((s) => {
    const need = kind ? s.kinds[kind] : s.min_h;
    return w >= s.min_w && need && h >= need[wide];
  });
  return size ? size.size : null;
}

const cellCount = (node) => (node.split ? cellCount(node.a) + cellCount(node.b) : 1);
const firstField = (node) => (node.split ? firstField(node.a) || firstField(node.b) : node.field);
const firstCell = (node) => (node.split ? firstCell(node.a) || firstCell(node.b) : node.field ? node : null);
/* A cell's field with its title and force, as they go together (spec §10.3, D42). */
const fieldPart = (cell) => {
  const out = { field: cell.field };
  if (cell.title) out.title = cell.title;
  if (cell.force_title) out.force_title = true;
  if (cell.show) out.show = cell.show; /* M7: its visual, where it still fits */
  return out;
};
/* A cell's visual that has no room in r any more goes; true if one went. */
function dropShow(cell, r) {
  if (cell.show && !showFits(cell.show.as, r.w, r.h)) {
    delete cell.show;
    return true;
  }
  return false;
}

/* The preview's tags: each cell's number where a slot's name goes. */
function slotsOf(p) {
  if (p.layout !== 'split') return layoutOf(p.layout).slots;
  return splitCells(p.split, splitArea()).map(({ r }, i) => ({ id: String(i + 1), ...r }));
}

/* The tree as nested boxes (spec §10.3): a cell's size, class (and its field's, when smaller) and the
 * fields that fit it, Split into rows or columns; a split's ratio, Separator and Join. */
function splitEditor(ed, p) {
  const fieldOf = (id) => ed.fields.find((f) => f.id === id);
  let number = 0;
  const box = (node, r, set) => {
    if (!node.split) {
      number++;
      const fits = ed.fields.filter((f) => splitSize(r.w, r.h, f.kind));
      const ha = fromHa(ed, p, '', number, node.field); /* D48: HA's field, changed in HA */
      const select = h('select', { disabled: ha, onchange: (ev) => {
        const was = fieldOf(node.field);
        if (ev.target.value) node.field = ev.target.value;
        else delete node.field;
        const now = fieldOf(node.field);
        if (!now || !now.numeric) delete node.show; /* a visual shows a number (spec §5.4) */
        changed(ed, !!(was && was.numeric) !== !!(now && now.numeric));
      } }, fieldOptions(ed, fits, node.field));
      const splitButton = (dir, text) => {
        const half = { split: dir, ratio: '1/2', line: true, a: {}, b: {} }; /* the field goes to the first part */
        const b = button(text, () => {
          const f = fieldOf(node.field), [a] = splitParts(half, r);
          if (f && splitSize(a.w, a.h, f.kind)) {
            half.a = fieldPart(node);
            if (dropShow(half.a, a)) toast(`No room for its ${node.show.as}`);
          } else if (f) toast(`No room for ${f.label}`);
          set(half);
          changed(ed, true);
        });
        b.disabled = cellCount(p.split) >= catalogue.split.cells || !splitFits(half, r);
        return b;
      };
      const size = splitSize(r.w, r.h), f = fieldOf(node.field), at = f && splitSize(r.w, r.h, f.kind);
      const smaller = at && at !== size ? ` (${f.label} at ${at})` : '';
      const name = `${number} · ${r.w}×${r.h} · ${size || 'too small'}${smaller}`;
      const title = titleInput(node.title, f, (v) => {
        if (v) node.title = v;
        else delete node.title;
        changed(ed, false);
      });
      const force = node.field ? h('label', { class: 'check' }, h('input', { type: 'checkbox', checked: !!node.force_title,
        onchange: (ev) => {
          if (ev.target.checked) node.force_title = true;
          else delete node.force_title;
          changed(ed, false);
        } }), 'Always show the title') : null;
      const show = ha ? haNote() : showEditor(f || fieldNamed(ed, node.field), r.w, r.h, node.show, (v, rerender) => {
        if (v) node.show = v;
        else delete node.show;
        changed(ed, rerender);
      });
      return h('div', { class: 'cell' }, h('label', { class: 'cell-name', text: name }),
        select, title, force, show,
        actions(splitButton('rows', 'Split into rows'), splitButton('columns', 'Split into columns')));
    }
    const [ra, rb] = splitParts(node, r);
    const ratio = h('select', { onchange: (ev) => {
      node.ratio = ev.target.value;
      const dropped = []; /* a smaller cell may lose its field */
      for (const { node: cell, r: cr } of splitCells(p.split, splitArea())) {
        const f = fieldOf(cell.field);
        if (f && !splitSize(cr.w, cr.h, f.kind)) {
          delete cell.field; /* its title, force and visual with it */
          delete cell.title;
          delete cell.force_title;
          delete cell.show;
          dropped.push(f.label);
        } else if (f && cell.show && dropShow(cell, cr)) {
          dropped.push(`${f.label}'s visual`);
        }
      }
      if (dropped.length) toast(`No room for ${dropped.join(', ')}`);
      changed(ed, true);
    } }, catalogue.split.ratios.map((q) => h('option', { value: q, selected: node.ratio === q,
                                                         disabled: !splitFits({ ...node, ratio: q }, r) }, q)));
    return h('div', { class: 'split' }, h('div', { class: 'row' },
      h('span', { class: 'muted', text: node.split === 'columns' ? 'Columns' : 'Rows' }), ratio,
      h('label', { class: 'check' }, h('input', { type: 'checkbox', checked: node.line !== false,
        onchange: (ev) => { node.line = ev.target.checked; changed(ed, false); } }), 'Separator'),
      button('Join', () => {
        const c = firstCell(node); /* it had room in a part, so it has room in the whole */
        set(c ? fieldPart(c) : {});
        changed(ed, true);
      })),
    box(node.a, ra, (x) => { node.a = x; }), box(node.b, rb, (x) => { node.b = x; }));
  };
  return h('div', { class: 'tree' }, box(p.split, splitArea(), (x) => { p.split = x; }));
}

/* The device renders the preset as it stands in the editor (POST /api/preview.bmp). */
function preview(ed) {
  clearTimeout(ed.timer);
  ed.timer = setTimeout(async () => {
    const p = ed.doc.presets[ed.sel];
    try {
      const bmp = await api('POST', '/api/preview.bmp?preset=' + encodeURIComponent(p.id), ed.doc);
      if (ed.url) URL.revokeObjectURL(ed.url);
      ed.url = URL.createObjectURL(bmp);
      ed.img.src = ed.url;
      ed.previewNote.textContent = '';
    } catch (e) {
      ed.previewNote.className = 'bad small';
      ed.previewNote.textContent = e.message;
    }
  }, 250);
}

function changed(ed, rerender) {
  ed.dirty = true;
  if (rerender) renderPresets(ed);
  else ed.saveBar && (ed.saveBar.hidden = false);
  preview(ed);
}

function renderPresets(ed) {
  const doc = ed.doc, p = doc.presets[ed.sel];
  const list = h('ul', { class: 'list' }, doc.presets.map((q, i) => h('li', { class: i === ed.sel ? 'sel' : null },
    h('input', { type: 'radio', name: 'active', title: 'Show this one now', checked: q.id === doc.active,
                 onchange: () => { doc.active = q.id; changed(ed, true); } }),
    h('button', { class: 'link', type: 'button', onclick: () => { ed.sel = i; renderPresets(ed); preview(ed); } },
      h('b', { text: q.name }), ' ', h('span', { class: 'muted small', text: LAYOUT_NAMES[q.layout] || q.layout })),
    h('label', { class: 'check small', title: 'KEY and the auto-cycle step through these' },
      h('input', { type: 'checkbox', checked: q.in_cycle, onchange: (ev) => { q.in_cycle = ev.target.checked; changed(ed, false); } }),
      'cycle'),
    q.window ? h('span', { class: 'muted small', text: ` ${windowText(q.window)}` }) : null)));
  const importInput = h('input', { type: 'file', accept: '.json,application/json', hidden: true,
                                   onchange: (ev) => importPreset(ed, ev.target) });
  const listCard = card('Presets', list, h('p', { class: 'muted small', text: 'Tap a preset to edit it. The dot marks ' +
    'the one on the screen now; "cycle" puts a preset in the order KEY and the auto-cycle step through.' }), importInput,
  actions(
    button('New preset', () => {
      if (doc.presets.length >= 16) return toast('16 presets at most');
      const copy = JSON.parse(JSON.stringify(p));
      copy.name = `${p.name} copy`.slice(0, 23);
      copy.id = uniqueId(doc, copy.name);
      copy.in_cycle = true; /* a new preset shows up on KEY, whatever it was copied from */
      doc.presets.splice(ed.sel + 1, 0, copy);
      ed.sel++;
      changed(ed, true);
    }),
    button('Import…', () => importInput.click())));

  const name = h('input', { type: 'text', maxlength: 23, value: p.name,
                            onchange: (ev) => { p.name = ev.target.value.trim() || p.id; changed(ed, true); } });
  const layout = h('select', { onchange: (ev) => {
    const old = p.slots || {};
    const first = p.layout === 'split' ? firstField(p.split)
                                       : layoutOf(p.layout).slots.map((s) => old[s.id]).find(Boolean);
    const oldTitles = p.titles || {}, oldVisuals = p.visuals || {};
    delete p.titles;
    delete p.visuals;
    p.layout = ev.target.value;
    if (p.layout === 'split') { /* spec §10.3: one cell, holding the first field */
      const f = ed.fields.find((x) => x.id === first), all = splitArea();
      delete p.slots;
      p.split = f && splitSize(all.w, all.h, f.kind) ? { field: f.id } : {};
      return changed(ed, true);
    }
    delete p.split;
    p.slots = {};
    const titles = {}, visuals = {};
    for (const slot of layoutOf(p.layout).slots) { /* keep what still fits, with its title and visual */
      const f = old[slot.id] && ed.fields.find((x) => x.id === old[slot.id]);
      if (f && slot.kinds.includes(f.kind)) {
        p.slots[slot.id] = f.id;
        if (oldTitles[slot.id]) titles[slot.id] = oldTitles[slot.id];
        const v = oldVisuals[slot.id];
        if (v && showFits(v.as, slot.w, slot.h)) visuals[slot.id] = v;
      }
    }
    if (Object.keys(titles).length) p.titles = titles;
    if (Object.keys(visuals).length) p.visuals = visuals;
    changed(ed, true);
  } }, catalogue.layouts.map((l) => h('option', { value: l.id, selected: l.id === p.layout }, LAYOUT_NAMES[l.id] || l.id)));
  const slots = p.layout === 'split' ? splitEditor(ed, p)
    : h('div', { class: 'slots' }, layoutOf(p.layout).slots.map((slot) => fromHa(ed, p, slot.id, 0, p.slots[slot.id])
      ? h('div', { class: 'slot' }, h('label', { text: `${slot.id} · ${slot.size}` }),
        h('select', { disabled: true }, fieldOptions(ed, ed.fields.filter((f) => slot.kinds.includes(f.kind)),
          p.slots[slot.id])),
        titleInput((p.titles || {})[slot.id], ed.fields.find((f) => f.id === p.slots[slot.id]), (v) => {
          const titles = { ...p.titles };
          if (v) titles[slot.id] = v;
          else delete titles[slot.id];
          if (Object.keys(titles).length) p.titles = titles;
          else delete p.titles;
          changed(ed, false);
        }), haNote())
      : h('div', { class: 'slot' },
    h('label', { text: `${slot.id} · ${slot.size}` }),
    h('select', { onchange: (ev) => {
      const fieldOf = (id) => ed.fields.find((f) => f.id === id), was = fieldOf(p.slots[slot.id]);
      if (ev.target.value) p.slots[slot.id] = ev.target.value;
      else delete p.slots[slot.id];
      const now = fieldOf(p.slots[slot.id]);
      if ((!now || !now.numeric) && p.visuals && p.visuals[slot.id]) { /* a visual shows a number (spec §5.4) */
        delete p.visuals[slot.id];
        if (!Object.keys(p.visuals).length) delete p.visuals;
      }
      changed(ed, !!(was && was.numeric) !== !!(now && now.numeric));
    } }, fieldOptions(ed, ed.fields.filter((f) => slot.kinds.includes(f.kind)), p.slots[slot.id])),
    titleInput((p.titles || {})[slot.id], ed.fields.find((f) => f.id === p.slots[slot.id]), (v) => {
      const titles = { ...p.titles };
      if (v) titles[slot.id] = v;
      else delete titles[slot.id];
      if (Object.keys(titles).length) p.titles = titles;
      else delete p.titles;
      changed(ed, false);
    }),
    showEditor(fieldNamed(ed, p.slots[slot.id]), slot.w, slot.h, (p.visuals || {})[slot.id],
      (v, rerender) => {
        const visuals = { ...p.visuals };
        if (v) visuals[slot.id] = v;
        else delete visuals[slot.id];
        if (Object.keys(visuals).length) p.visuals = visuals;
        else delete p.visuals;
        changed(ed, rerender);
      }))));

  const o = p.options;
  const check = (key, text) => h('label', { class: 'check' }, h('input', { type: 'checkbox', checked: !!o[key],
    onchange: (ev) => { o[key] = ev.target.checked; changed(ed, key === 'seconds'); } }), text);
  const clock = h('select', { onchange: (ev) => {
    if (ev.target.value === '') delete o.clock_24h;
    else o.clock_24h = ev.target.value === '24';
    changed(ed, false);
  } }, h('option', { value: '', selected: o.clock_24h === undefined }, 'As set for the device'),
  h('option', { value: '24', selected: o.clock_24h === true }, '24-hour'),
  h('option', { value: '12', selected: o.clock_24h === false }, '12-hour'));
  const stale = h('select', { onchange: (ev) => { o.stale_policy = ev.target.value; changed(ed, false); } },
    [['stale', 'Show it with its age'], ['placeholder', 'Show a dash'], ['hide', 'Leave the slot empty']]
      .map(([v, t]) => h('option', { value: v, selected: (o.stale_policy || 'stale') === v }, t)));
  const battery = new Set(o.status_battery || ['percent']);
  const part = (key, text) => h('label', { class: 'check' }, h('input', { type: 'checkbox', checked: battery.has(key),
    onchange: (ev) => {
      ev.target.checked ? battery.add(key) : battery.delete(key);
      o.status_battery = ['percent', 'voltage', 'days'].filter((k) => battery.has(k));
      changed(ed, false);
    } }), text);
  /* The cycle window (spec §5.4, D41): each end a time, or sunrise or sunset with an offset, and the days. */
  const bound = (key) => {
    const b = parseBound(p.window[key]);
    const kind = choose([['time', 'At a time'], ['sunrise', 'Sunrise'], ['sunset', 'Sunset']], b.kind);
    kind.addEventListener('change', (ev) => {
      const k = ev.target.value, now = parseBound(p.window[key]); /* the offset as typed since the last render */
      p.window[key] = k === 'time' ? '07:00' : `${k}${now.offset ? (now.offset > 0 ? '+' : '') + now.offset : ''}`;
      changed(ed, true);
    });
    const value = b.kind === 'time'
      ? h('input', { type: 'time', value: b.time, onchange: (ev) => { p.window[key] = ev.target.value; changed(ed, false); } })
      : h('input', { type: 'number', min: -180, max: 180, step: 1, value: b.offset, title: 'Minutes after (+) or before (-)',
                     onchange: (ev) => {
                       const n = Number(ev.target.value);
                       p.window[key] = n ? `${b.kind}${n > 0 ? '+' : ''}${n}` : b.kind; /* 1.5 or 200: refused at Save */
                       changed(ed, false);
                     } });
    return h('div', { class: 'row' }, kind, value);
  };
  const cycleWindow = choose([['all', 'All day'], ['window', 'Within a window']], p.window ? 'window' : 'all');
  cycleWindow.addEventListener('change', (ev) => {
    if (ev.target.value === 'window') p.window = { from: 'sunrise', until: 'sunset', days: 127 };
    else delete p.window;
    changed(ed, true);
  });
  const windowDays = () => h('div', { class: 'days' }, DAYS.map((d, bit) => h('label', {}, h('input', { type: 'checkbox',
    checked: (p.window.days ?? 127) & (1 << bit), onchange: (ev) => {
      p.window.days = ((p.window.days ?? 127) & ~(1 << bit)) | (ev.target.checked ? 1 << bit : 0);
      changed(ed, false);
    } }), d)));

  const editCard = card(`Edit ${p.name}`, previewBox(ed, slotsOf(p)), ed.previewNote,
    field('Name', name), field('Layout', layout), slots,
    NO_SLOTS[p.layout] ? h('p', { class: 'muted small', text: NO_SLOTS[p.layout] }) : null,
    field('In the cycle', cycleWindow, 'The auto-cycle skips this preset while its window is closed; KEY still reaches it.'),
    p.window ? [field('From', bound('from')), field('Until', bound('until')), field('Days', windowDays()),
                h('p', { class: 'muted small', text: 'Sunrise and sunset are the location\'s, with minutes after (+) or ' +
                  'before (-). Evening to morning runs past midnight (sunset to sunrise, 22:00 to 06:00), as do two ' +
                  'times whose end comes first; a day when the sun puts the end before the start has no window.' })] : null,
    field('Time format', clock), check('seconds', 'Show seconds'),
    o.seconds ? h('p', { class: 'bad small', text: 'Seconds wake the device every second: the battery lasts far less.' }) : null,
    check('invert', 'White on black'), field('Old or missing data', stale),
    h('label', {}, 'Status bar'), check('status_clock', 'A small clock'),
    h('label', { class: 'check' }, h('input', { type: 'checkbox', checked: !!o.status_sync, onchange: (ev) => {
      if (ev.target.checked) o.status_sync = true;
      else delete o.status_sync; /* the device writes it only when on (spec §5.4) */
      changed(ed, false);
    } }), 'Last sync time'),
    part('percent', 'Battery level'), part('voltage', 'Battery voltage'), part('days', 'Days of battery left'),
    actions(
      button('Export', () => download(new Blob([JSON.stringify({ reflbo: 'preset', version: 1, preset: p }, null, 2)],
                                               { type: 'application/json' }), `${p.id}.json`)),
      button('Move up', () => { if (ed.sel > 0) { doc.presets.splice(ed.sel - 1, 0, doc.presets.splice(ed.sel, 1)[0]); ed.sel--; changed(ed, true); } }),
      button('Move down', () => { if (ed.sel < doc.presets.length - 1) { doc.presets.splice(ed.sel + 1, 0, doc.presets.splice(ed.sel, 1)[0]); ed.sel++; changed(ed, true); } }),
      button('Delete', () => {
        if (doc.presets.length < 2) return toast('The last preset stays');
        if (!confirm(`Delete ${p.name}?`)) return;
        doc.presets.splice(ed.sel, 1);
        doc.schedule.entries = doc.schedule.entries.filter((e) => e.action !== 'preset' || e.preset !== p.id);
        if (doc.active === p.id) doc.active = doc.presets[0].id;
        ed.sel = Math.min(ed.sel, doc.presets.length - 1);
        changed(ed, true);
      }, 'danger')));

  const intervals = CYCLE_S.includes(doc.cycle.interval_s) ? CYCLE_S : [...CYCLE_S, doc.cycle.interval_s].sort((a, b) => a - b);
  const cycleCard = card('Auto-cycle',
    h('label', { class: 'check' }, h('input', { type: 'checkbox', checked: doc.cycle.enabled,
      onchange: (ev) => { doc.cycle.enabled = ev.target.checked; changed(ed, false); } }), 'Step through the presets by itself'),
    field('Every', h('select', { onchange: (ev) => { doc.cycle.interval_s = Number(ev.target.value); changed(ed, false); } },
      intervals.map((s) => h('option', { value: s, selected: s === doc.cycle.interval_s }, cycleLabel(s))))),
    h('p', { class: 'muted small', text: 'Each switch wakes the device: short intervals cost battery.' }));

  const sched = doc.schedule;
  const entry = (e, i) => {
    const at = h('input', { type: 'time', value: e.at, required: true, onchange: (ev) => { e.at = ev.target.value; changed(ed, false); } });
    const days = h('div', { class: 'days' }, DAYS.map((d, bit) => h('label', {}, h('input', { type: 'checkbox',
      checked: (e.days ?? 127) & (1 << bit), onchange: (ev) => {
        e.days = ((e.days ?? 127) & ~(1 << bit)) | (ev.target.checked ? 1 << bit : 0);
        changed(ed, false);
      } }), d)));
    const kind = h('select', { onchange: (ev) => {
      e.action = ev.target.value;
      if (e.action === 'night') { delete e.preset; e.until = e.until || '06:00'; }
      else { delete e.until; e.preset = e.preset || p.id; }
      changed(ed, true);
    } }, h('option', { value: 'preset', selected: e.action === 'preset' }, 'Switch to a preset'),
    h('option', { value: 'night', selected: e.action === 'night' }, 'Night: screen off until'));
    const what = e.action === 'night'
      ? h('input', { type: 'time', value: e.until, onchange: (ev) => { e.until = ev.target.value; changed(ed, false); } })
      : h('select', { onchange: (ev) => { e.preset = ev.target.value; changed(ed, false); } },
        doc.presets.map((q) => h('option', { value: q.id, selected: q.id === e.preset }, q.name)));
    return h('div', { class: 'entry' }, h('div', { class: 'row' }, at, kind, what), days,
      actions(button('Remove', () => { sched.entries.splice(i, 1); changed(ed, true); })));
  };
  const schedCard = card('Schedule',
    h('label', { class: 'check' }, h('input', { type: 'checkbox', checked: sched.enabled,
      onchange: (ev) => { sched.enabled = ev.target.checked; changed(ed, false); } }), 'Run the schedule'),
    h('p', { class: 'muted small', text: 'At each time, on the ticked days, the device switches preset, or turns the ' +
      'screen off for the night. A press on KEY or BOOT shows the screen for a minute.' }),
    sched.entries.map(entry),
    actions(button('Add a time', () => {
      if (sched.entries.length >= 8) return toast('8 times at most');
      sched.entries.push({ at: '22:00', days: 127, action: 'preset', preset: p.id });
      changed(ed, true);
    })));

  ed.saveBar = card(null, ed.saveNote, actions(
    button('Save', () => busy(ed.saveBar, ed.saveNote, async () => {
      const bad = ed.doc.presets.map(windowError).find(Boolean);
      if (bad) throw new ApiError(bad);
      ed.doc = await api('PUT', '/api/presets', ed.doc);
      if (!ed.doc.schedule) ed.doc.schedule = { enabled: false, entries: [] };
      ed.dirty = false;
      toast('Presets saved');
      renderPresets(ed);
    }), 'primary'),
    button('Undo changes', () => {
      if (!confirm('Drop the changes that aren\'t saved?')) return; /* the bar floats over other buttons */
      presetsPage().catch(() => {});
    })));
  ed.saveBar.hidden = !ed.dirty;
  ed.saveBar.style.position = 'sticky';
  ed.saveBar.style.bottom = '8px';
  const y = window.scrollY; /* a re-render keeps the place on the page */
  main.replaceChildren(h('h1', { text: 'Presets' }), listCard, editCard, cycleCard, schedCard, ed.saveBar);
  window.scrollTo(0, y);
}

/* ---- Firmware (spec §10.5) ---- */

function waitForRestart(text) {
  document.getElementById('nav').hidden = true;
  document.getElementById('done').hidden = true;
  const note = h('p', { class: 'muted', text: 'Waiting for the device…' });
  main.replaceChildren(card(text, h('p', { text: 'The device restarts and turns Wi-Fi on again. If this phone ' +
    'doesn\'t rejoin its network by itself, join it again.' }), note));
  (async () => {
    await sleep(8000);
    for (const until = Date.now() + 120000; Date.now() < until; await sleep(2000)) {
      try {
        await api('GET', '/api/auth');
        location.reload();
        return;
      } catch (e) { /* not back yet */ }
    }
    note.textContent = 'No answer yet. Once the device shows its Wi-Fi screen, reload this page.';
  })();
}

function upload(file, progress) {
  return new Promise((resolve, reject) => {
    const x = new XMLHttpRequest();
    x.open('POST', '/api/ota');
    x.setRequestHeader('Content-Type', 'application/octet-stream');
    x.upload.onprogress = (e) => e.lengthComputable && (progress.value = e.loaded / e.total);
    x.onload = () => {
      let d = {};
      try { d = JSON.parse(x.responseText); } catch (e) { /* not JSON */ }
      if (x.status === 200) resolve(d);
      else reject(new ApiError(sentence(d.error || x.statusText), x.status));
    };
    x.onerror = () => reject(new ApiError('The upload broke off.', 0));
    x.send(file);
  });
}

async function firmwarePage() {
  const o = await api('GET', '/api/ota/status');
  const file = h('input', { type: 'file', accept: '.bin,application/octet-stream' });
  const progress = h('progress', { max: 1, value: 0, hidden: true });
  const note = h('p');
  const upCard = card('Update', h('p', { class: 'muted small', text: 'Pick reflbo.bin from a build. The device ' +
    'checks that it is reflbo firmware for this chip, writes it next to the running one and restarts into it. ' +
    'If the new firmware doesn\'t run properly for a minute, the device goes back to this one.' }),
  file, progress, note, actions(button('Update', () => busy(upCard, note, async () => {
    const f = file.files[0];
    if (!f) throw new ApiError('Pick a file first.');
    const head = new Uint8Array(await f.slice(0, 1).arrayBuffer());
    if (f.size < 65536 || head[0] !== 0xe9) throw new ApiError('That is not an ESP32 firmware image.');
    progress.hidden = false;
    const r = await upload(f, progress);
    waitForRestart(`Updated to ${r.version}`);
  }), 'primary')));
  main.replaceChildren(h('h1', { text: 'Firmware' }),
    card('Running', facts([
      ['Version', o.version], ['Built', o.built], ['Slot', o.partition],
      o.pending ? ['State', 'New: it proves itself during its first minute'] : null,
    ]), o.rolled_back_from ? h('p', { class: 'bad', text: `An update in ${o.rolled_back_from} didn't work, so the ` +
      'device went back to this version.' }) : null),
    upCard);
}

/* ---- Backup (spec §14.4) ---- */

async function backupPage() {
  const note = h('p');
  const file = h('input', { type: 'file', accept: '.json,application/json' });
  const saveCard = card('Back up', h('p', { class: 'muted small', text: 'Settings and presets in one file. Wi-Fi ' +
    'passwords and the web password are not in it.' }), actions(button('Download backup', async () => {
    const backup = await api('GET', '/api/backup'); /* parsed, as it is JSON: a file again */
    download(new Blob([JSON.stringify(backup, null, 2)], { type: 'application/json' }),
      `${auth.host}-${new Date().toISOString().slice(0, 10)}.json`);
  }, 'primary')));
  const restoreCard = card('Restore', file, note, actions(button('Restore', () => busy(restoreCard, note, async () => {
    const f = file.files[0];
    if (!f) throw new ApiError('Pick a backup file first.');
    let bundle;
    try { bundle = JSON.parse(await f.text()); } catch (e) { throw new ApiError('That file is not JSON.'); }
    const r = await api('POST', '/api/restore', bundle);
    note.className = 'good';
    note.textContent = 'Restored.' + (r.skipped.length ? ` Left out, for a later firmware: ${r.skipped.join(', ')}.` : '') +
      (r.notes || []).map((n) => ` ${n[0].toUpperCase()}${n.slice(1)}.`).join('');
  }))));
  const resetCard = card('Factory reset', h('p', { class: 'muted small', text: 'Erases the settings, presets, saved ' +
    'Wi-Fi networks and the web password, then restarts. The device then starts like new.' }),
  actions(button('Factory reset…', async () => {
    if (!confirm('Erase everything on the device and restart it?')) return;
    await api('POST', '/api/factory-reset');
    document.getElementById('nav').hidden = true;
    document.getElementById('done').hidden = true;
    main.replaceChildren(card('Erased', h('p', { text: 'The device restarts with its first-run screen.' })));
  }, 'danger')));
  main.replaceChildren(h('h1', { text: 'Backup' }), saveCard, restoreCard, resetCard);
}

start();
