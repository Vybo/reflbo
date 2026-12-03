// web/app.js against a fake device (spec §10.3, §10.4). Node's own test runner, no packages:
// `node --test test/web/test_app.mjs`; ctest runs it too (test/host/CMakeLists.txt).
import assert from 'node:assert/strict';
import fs from 'node:fs';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';
import vm from 'node:vm';

const APP_JS = fileURLToPath(new URL('../../web/app.js', import.meta.url));

/* ---- a DOM just big enough for app.js ---- */

class FakeNode {}

class FakeElement extends FakeNode {
  constructor(tag) {
    super();
    Object.assign(this, { tag, children: [], attrs: {}, listeners: {}, className: '', textContent: '', value: '',
                          hidden: false, disabled: false, checked: false, style: {} });
    this.classList = { toggle() {}, add() {}, remove() {} };
  }
  append(...kids) { this.children.push(...kids); }
  replaceChildren(...kids) { this.children = kids; }
  remove() {}
  focus() {}
  setAttribute(k, v) { this.attrs[k] = v; }
  getAttribute(k) { return this.attrs[k]; }
  get href() { return this.attrs.href; }
  addEventListener(type, fn) { (this.listeners[type] ||= []).push(fn); }
  click() { return Promise.all((this.listeners.click || []).map((fn) => fn({ preventDefault() {} }))); }
  querySelectorAll(selector) { return below(this).filter((e) => e.tag === selector); }
}

/* `el` and every element under it. */
function below(el) {
  return [el, ...el.children.filter((k) => k instanceof FakeElement).flatMap(below)];
}

/* The text of an element and everything under it. */
function text(el) {
  return typeof el === 'string' ? el : el.textContent + el.children.map(text).join('');
}

function buttonNamed(root, name) {
  const b = below(root).find((e) => e.tag === 'button' && text(e) === name);
  assert.ok(b, `no button "${name}"`);
  return b;
}

/* ---- the device ---- */

function reply(status, body, type = 'application/json') {
  return {
    status, ok: status >= 200 && status < 300, statusText: String(status),
    headers: { get: (k) => (k.toLowerCase() === 'content-type' ? type : null) },
    json: async () => body,
    blob: async () => new Blob([typeof body === 'string' ? body : JSON.stringify(body)], { type }),
  };
}

/* The server's own rule (components/webui/webui.c): a request that changes something, other than a
 * firmware upload, must say it is JSON, which a cross-site form cannot. */
function device(routes) {
  return async (path, init = {}) => {
    const method = init.method || 'GET';
    const type = (init.headers || {})['Content-Type'] || '';
    if (method !== 'GET' && path !== '/api/ota' && !type.startsWith('application/json')) {
      return reply(415, { error: 'send application/json' });
    }
    const route = routes[`${method} ${path.split('?')[0]}`];
    return route ? route(init) : reply(404, { error: 'no such API' });
  };
}

/* Loads app.js with the device answering `routes`. */
async function load(routes = {}, opts = {}) {
  const calls = [], blobs = [], byId = {};
  const document = {
    getElementById: (id) => (byId[id] ||= new FakeElement('div')),
    createElement: (tag) => new FakeElement(tag),
    querySelectorAll: () => [],
    body: new FakeElement('body'),
  };
  const url = {
    createObjectURL(obj) {
      if (!(obj instanceof Blob)) throw new TypeError('createObjectURL needs a Blob'); /* as browsers do */
      blobs.push(obj);
      return `blob:${blobs.length}`;
    },
    revokeObjectURL() {},
  };
  const answer = device({
    'GET /api/auth': () => reply(200, { password_set: true, logged_in: false, on_ap: true, host: 'reflbo-bb94',
                                        ap_ssid: 'reflbo-bb94', version: '0.4.0' }),
    ...routes,
  });
  const ctx = vm.createContext({
    document, Node: FakeNode, Blob, TextEncoder, Intl, URL: url, console,
    fetch: (path, init) => { calls.push({ path, init }); return answer(path, init); },
    setTimeout: () => 0, clearTimeout() {}, confirm: opts.confirm || (() => true),
    location: { hash: '', reload() {} }, window: { scrollTo() {}, scrollY: 0 }, ZONES: {},
  });
  vm.runInContext(fs.readFileSync(APP_JS, 'utf8'), ctx, { filename: 'app.js' });
  await settle();
  return { ctx, calls, blobs, main: byId.main, byId };
}

/* Lets the fake device's answers run through their promise chains. */
async function settle() {
  for (let i = 0; i < 10; i++) await new Promise((r) => setImmediate(r));
}

/* ---- the tests ---- */

test('requests without a body still say they are JSON', async () => {
  const ok = () => reply(200, { ok: true });
  const { ctx, calls } = await load({
    'POST /api/done': ok, 'POST /api/auth/logout': ok, 'POST /api/reboot': ok, 'POST /api/factory-reset': ok,
    'DELETE /api/wifi/networks': ok,
  });
  for (const [method, path] of [['POST', '/api/done'], ['POST', '/api/auth/logout'], ['POST', '/api/reboot'],
                                ['POST', '/api/factory-reset'], ['DELETE', '/api/wifi/networks?ssid=Home']]) {
    await ctx.api(method, path);
    assert.equal(calls.at(-1).init.headers['Content-Type'], 'application/json', `${method} ${path}`);
  }
});

test('Done turns Wi-Fi off', async () => {
  const { byId } = await load({ 'POST /api/done': () => reply(200, { ok: true }) });
  await byId.done.onclick();
  assert.match(text(byId.main), /Wi-Fi is off/);
});

test('Download backup saves the backup as a JSON file', async () => {
  const backup = { reflbo_backup: 1, device: 'reflbo-bb94', firmware: '0.4.0',
                   files: { 'settings.json': { schema: 1, language: 'cs' } } };
  const { ctx, blobs, main } = await load({ 'GET /api/backup': () => reply(200, backup) });
  await ctx.backupPage();
  await buttonNamed(main, 'Download backup').click();
  assert.equal(blobs.length, 1);
  assert.deepEqual(JSON.parse(await blobs[0].text()), backup);
});

test('a restore says what waits for a key', async () => {
  const note = 'a second plane needs a Forecast.Solar key: the forecast uses the first plane until one is set';
  const { ctx, calls, main } = await load({
    'POST /api/restore': () => reply(200, { ok: true, skipped: [], notes: [note] }),
  });
  await ctx.backupPage();
  const file = below(main).find((e) => e.tag === 'input');
  file.files = [{ text: async () => JSON.stringify({ reflbo_backup: 1, files: { 'settings.json': { schema: 1 } } }) }];
  await buttonNamed(main, 'Restore').click();
  await settle();
  assert.ok(calls.some((c) => c.path === '/api/restore' && c.init.method === 'POST'));
  assert.match(text(main), /Restored\. A second plane needs a Forecast\.Solar key: the forecast uses the first plane until one is set\./);
});

test('Factory reset erases and says so', async () => {
  const { ctx, calls, main } = await load({ 'POST /api/factory-reset': () => reply(200, { ok: true }) });
  await ctx.backupPage();
  await buttonNamed(main, 'Factory reset…').click();
  assert.equal(calls.at(-1).path, '/api/factory-reset');
  assert.match(text(main), /Erased/);
});

/* ---- the preset editor ---- */

const CATALOGUE = {
  width: 400, height: 300, status_h: 20,
  layouts: [{ id: 'classic', slots: [
    { id: 'main', x: 0, y: 21, w: 400, h: 150, size: 'XL', kinds: ['time'] },
    { id: 's1', x: 0, y: 172, w: 200, h: 128, size: 'S', kinds: ['number'] },
  ] }],
};
const FIELDS = { fields: [{ id: 'time.clock', kind: 'time', name: 'Time', value: '12:15' },
                          { id: 'env.temp', kind: 'number', name: 'Temperature', value: '23.7 °C' }] };
const preset = (id, name, inCycle) => ({ id, name, layout: 'classic', in_cycle: inCycle,
                                         slots: { main: 'time.clock', s1: 'env.temp' }, options: {} });

/* A device with presets: Home in the cycle, Weather out of it; PUTs are kept in `saved`; `edit` may change the doc. */
function presetDevice(saved, edit = () => {}) {
  const doc = { schema: 1, active: 'weather', presets: [preset('home', 'Home', true), preset('weather', 'Weather', false)],
                cycle: { enabled: false, interval_s: 60 }, schedule: { enabled: false, entries: [] } };
  edit(doc);
  return {
    'GET /api/layouts': () => reply(200, CATALOGUE),
    'GET /api/presets': () => reply(200, JSON.parse(JSON.stringify(doc))),
    'GET /api/fields': () => reply(200, FIELDS),
    'POST /api/preview.bmp': () => reply(200, 'BM', 'image/bmp'),
    'PUT /api/presets': (init) => { saved.push(JSON.parse(init.body)); return reply(200, JSON.parse(init.body)); },
  };
}

test('a new preset joins the cycle, even as a copy of one outside it', async () => {
  const saved = [];
  const { ctx, main } = await load(presetDevice(saved));
  await ctx.presetsPage(); /* Weather, the active one, is selected */
  await buttonNamed(main, 'New preset').click();
  await buttonNamed(main, 'Save').click();
  await settle();
  const added = saved.at(-1).presets.find((p) => p.name.startsWith('Weather copy'));
  assert.ok(added, 'the copy was saved');
  assert.equal(added.in_cycle, true);
});

test('Undo changes asks before it drops the edits', async () => {
  const saved = [];
  let asked = 0;
  const { ctx, calls, main } = await load(presetDevice(saved), { confirm: () => { asked++; return false; } });
  await ctx.presetsPage();
  await buttonNamed(main, 'New preset').click();
  const before = calls.filter((c) => c.path === '/api/presets').length;
  await buttonNamed(main, 'Undo changes').click();
  await settle();
  assert.equal(asked, 1);
  assert.equal(calls.filter((c) => c.path === '/api/presets').length, before, 'nothing reloaded');
  assert.match(text(main), /Weather copy/);
});

/* spec §12.5: a slot keeps an mqtt.<key> no mapping names; the editor shows it rather than an empty slot. */
test('a slot whose MQTT key has no mapping shows it, and keeps it', async () => {
  const saved = [];
  const routes = presetDevice(saved);
  const doc = JSON.parse(JSON.stringify(await (await routes['GET /api/presets']()).json()));
  doc.presets[1].slots.s1 = 'mqtt.gone';
  routes['GET /api/presets'] = () => reply(200, JSON.parse(JSON.stringify(doc)));
  routes['GET /api/layouts'] = () => reply(200, { ...CATALOGUE, layouts: [{ id: 'classic', slots: [
    CATALOGUE.layouts[0].slots[0], { ...CATALOGUE.layouts[0].slots[1], kinds: ['number', 'text'] }] }] });
  const { ctx, main } = await load(routes);
  await ctx.presetsPage(); /* Weather, the active one */
  const opts = below(main).filter((e) => e.tag === 'option' && e.value === 'mqtt.gone');
  assert.equal(opts.length, 1);
  assert.equal(text(opts[0]), 'mqtt.gone (no mapping)');
  assert.ok(opts[0].selected);
  await buttonNamed(main, 'New preset').click();
  await buttonNamed(main, 'Save').click();
  await settle();
  assert.equal(saved.at(-1).presets.find((p) => p.id === 'weather').slots.s1, 'mqtt.gone');
});

test('the preview names each slot where the layout puts it', async () => {
  const { ctx, main } = await load(presetDevice([]));
  await ctx.presetsPage();
  const tags = below(main).filter((e) => e.className.split(' ').includes('slot-tag'));
  assert.deepEqual(tags.map(text), ['main', 's1']);
  assert.deepEqual(tags.map((e) => [e.style.left, e.style.top]), [['100%', '7%'], ['50%', '57.333%']]); /* top right */
});

/* ---- a preset's cycle window (spec §5.4, §10.3, D41) ---- */

test('a preset gets a cycle window, sunrise to sunset by default, and the list shows it (D41)', async () => {
  const saved = [];
  const { ctx, main } = await load(presetDevice(saved));
  await ctx.presetsPage(); /* Weather, the active one, is selected */
  assert.equal(control(main, 'In the cycle').value, 'all');
  await type(control(main, 'In the cycle'), 'window');
  await buttonNamed(main, 'Save').click();
  await settle();
  assert.deepEqual(saved.at(-1).presets[1].window, { from: 'sunrise', until: 'sunset', days: 127 });
  assert.equal(saved.at(-1).presets[0].window, undefined);
  assert.match(text(main), /sunrise – sunset/);
  assert.match(text(main), /skips this preset while its window is closed; KEY still reaches it/);
});

test('a window\'s ends take a time, or sunrise or sunset with an offset, and its days (D41)', async () => {
  const saved = [];
  const { ctx, main } = await load(presetDevice(saved));
  await ctx.presetsPage();
  await type(control(main, 'In the cycle'), 'window');
  await type(control(main, 'From').children[0], 'time');
  await type(control(main, 'From').children[1], '22:00');
  await type(control(main, 'Until').children[1], '-30'); /* sunset, 30 min before */
  await type(control(main, 'Until').children[0], 'sunrise'); /* the offset stays */
  const days = below(control(main, 'Days')).filter((e) => e.tag === 'input');
  for (const i of [5, 6]) { days[i].checked = false; await Promise.all(days[i].listeners.change.map((fn) => fn({ target: days[i] }))); }
  await buttonNamed(main, 'Save').click();
  await settle();
  assert.deepEqual(saved.at(-1).presets[1].window, { from: '22:00', until: 'sunrise-30', days: 31 });
  assert.match(text(main), /22:00 – sunrise-30, Mo Tu We Th Fr/);
});

test('the page refuses a window the device would refuse (D41)', async () => {
  const saved = [];
  const { ctx, main } = await load(presetDevice(saved, (doc) => {
    doc.presets[1].window = { from: 'sunset', until: 'sunset+200', days: 127 };
  }));
  await ctx.presetsPage();
  await type(control(main, 'Until').children[1], '200'); /* the page changed nothing yet: a save is due */
  await buttonNamed(main, 'Save').click();
  await settle();
  assert.match(text(main), /Weather: a window's ends are times, or sunrise or sunset within 180 minutes\./);
  await type(control(main, 'Until').children[1], '0');
  await buttonNamed(main, 'Save').click();
  await settle();
  assert.match(text(main), /Weather: the window's from and until can't be the same\./);
  await type(control(main, 'Until').children[1], '15');
  const days = below(control(main, 'Days')).filter((e) => e.tag === 'input');
  for (const d of days) { d.checked = false; await Promise.all(d.listeners.change.map((fn) => fn({ target: d }))); }
  await buttonNamed(main, 'Save').click();
  await settle();
  assert.match(text(main), /Weather: a window opens on one day at least\./);
  assert.equal(saved.length, 0);
});

test('All day removes the window (D41)', async () => {
  const saved = [];
  const { ctx, main } = await load(presetDevice(saved, (doc) => {
    doc.presets[1].window = { from: 'sunrise', until: 'sunset', days: 127 };
  }));
  await ctx.presetsPage();
  assert.equal(control(main, 'In the cycle').value, 'window');
  await type(control(main, 'In the cycle'), 'all');
  await buttonNamed(main, 'Save').click();
  await settle();
  assert.equal(saved.at(-1).presets[1].window, undefined);
});

/* ---- the Device page's battery calibration (owner, 2026-09-30) ---- */

/* The control a field() label introduces: the element after it. */
function control(root, label) {
  for (const el of below(root)) {
    const i = el.children.findIndex((k) => k instanceof FakeElement && k.tag === 'label' && text(k) === label);
    if (i >= 0) return el.children[i + 1];
  }
  assert.fail(`no field "${label}"`);
}

function settingsDevice(patches, battery = {}, learn = { state: 'off', hours: 0 }, learnCalls = []) {
  const settings = { schema: 1, language: 'en', units: { temp: 'C' },
                     sensors: { interval_min: 5, temp_offset_c: -2, hum_offset_pct: 0 },
                     display: { update_min: 1, lpm_hz: 1 },
                     battery: { level_from: 'curve', empty_v: 3.27, full_v: 4.2, ...battery } };
  return {
    'GET /api/settings': () => reply(200, settings),
    'GET /api/status': () => reply(200, { battery: { percent: 82, mv: 4050, learn } }),
    'PATCH /api/settings': (init) => { patches.push(JSON.parse(init.body)); return reply(200, settings); },
    'POST /api/battery/learn': (init) => { learnCalls.push(JSON.parse(init.body)); return reply(200, { state: 'waiting' }); },
  };
}

const options = (sel) => sel.children.filter((k) => k instanceof FakeElement).map((o) => o.value);

test('the Device page saves your own battery voltages', async () => {
  const patches = [];
  const { ctx, main } = await load(settingsDevice(patches));
  await ctx.devicePage();
  control(main, 'Battery level from').value = 'manual';
  control(main, 'Full, V').value = '4.12';
  control(main, 'Empty, V').value = '3.45';
  await buttonNamed(main, 'Save').click();
  await settle();
  assert.deepEqual(patches.at(-1).battery, { level_from: 'manual', empty_v: 3.45, full_v: 4.12 });
});

test('the Device page wants room between the battery voltages', async () => {
  const patches = [];
  const { ctx, main } = await load(settingsDevice(patches));
  await ctx.devicePage();
  control(main, 'Battery level from').value = 'manual';
  control(main, 'Full, V').value = '4.0';
  control(main, 'Empty, V').value = '3.9';
  await buttonNamed(main, 'Save').click();
  await settle();
  assert.equal(patches.length, 0);
  assert.match(text(main), /0\.3 V/);
});

/* ---- learning the battery curve from a full discharge (D21) ---- */

test('the learned curve is on offer once there is one', async () => {
  let page = await load(settingsDevice([]));
  await page.ctx.devicePage();
  assert.deepEqual(options(control(page.main, 'Battery level from')), ['curve', 'manual']);
  const curve = Array.from({ length: 21 }, (_, i) => 3300 + 45 * i);
  page = await load(settingsDevice([], { level_from: 'learned', learned_mv: curve, learned_at: 1790786009 }));
  await page.ctx.devicePage();
  assert.deepEqual(options(control(page.main, 'Battery level from')), ['curve', 'manual', 'learned']);
});

test('Learn from the next full discharge arms it', async () => {
  const learnCalls = [];
  const { ctx, main } = await load(settingsDevice([], {}, { state: 'off', hours: 0 }, learnCalls));
  await ctx.devicePage();
  await buttonNamed(main, 'Learn from the next full discharge').click();
  await settle();
  assert.deepEqual(learnCalls, [{ start: true }]);
});

test('a discharge being learned shows its hours and can be stopped', async () => {
  const learnCalls = [];
  const { ctx, main } = await load(settingsDevice([], {}, { state: 'recording', hours: 42 }, learnCalls));
  await ctx.devicePage();
  assert.match(text(main), /42 h/);
  await buttonNamed(main, 'Stop learning').click();
  await settle();
  assert.deepEqual(learnCalls, [{ stop: true }]);
});

/* ---- sync (spec §9.3, D25) ---- */

const SYNC_SETTINGS = { schema: 1, sync: { mode: 'times', times: ['05:30'], interval_min: 60,
                                           quiet: { enabled: false, from: '23:00', to: '06:00' } } };
const syncStatus = (sync) => ({ device: {}, time: { valid: true, rtc: { trim_steps: -9, drift_s_per_day: -0.2 } },
                                battery: {}, sensors: {}, preset: {}, sync,
                                wifi: { state: sync.mode === 'always' ? 'station' : 'off', ap_on: false } });

test('the Sync page saves the mode, the times and the quiet hours', async () => {
  const patches = [];
  const { ctx, main } = await load({
    'GET /api/settings': () => reply(200, SYNC_SETTINGS),
    'GET /api/status': () => reply(200, syncStatus({ mode: 'times', running: false })),
    'PATCH /api/settings': (init) => { patches.push(JSON.parse(init.body)); return reply(200, SYNC_SETTINGS); },
  });
  await ctx.syncPage();
  const inputs = below(main).filter((e) => e.tag === 'input');
  const time = inputs.find((e) => e.attrs.type === 'time' && e.value === '05:30');
  time.value = '04:45';
  await Promise.all((time.listeners.change || []).map((fn) => fn({ target: time })));
  inputs.find((e) => e.attrs.type === 'checkbox').checked = true; /* quiet hours 23:00-06:00 */
  await buttonNamed(main, 'Save').click();
  assert.deepEqual(patches.at(-1), { sync: { mode: 'times', times: ['04:45'], interval_min: 60,
                                             quiet: { enabled: true, from: '23:00', to: '06:00' } } });
  assert.match(text(main), /04:45 falls in the quiet hours: it runs at 06:00/);
});

test('the Balanced shortcut syncs every hour', async () => {
  const patches = [];
  const { ctx, main } = await load({
    'GET /api/settings': () => reply(200, SYNC_SETTINGS),
    'GET /api/status': () => reply(200, syncStatus({ mode: 'times', running: false })),
    'PATCH /api/settings': (init) => { patches.push(JSON.parse(init.body)); return reply(200, SYNC_SETTINGS); },
  });
  await ctx.syncPage();
  await buttonNamed(main, 'Balanced').click();
  await buttonNamed(main, 'Save').click();
  assert.equal(patches.at(-1).sync.mode, 'interval');
  assert.equal(patches.at(-1).sync.interval_min, 60);
});

test('Sync now follows the sync to its end', async () => {
  let polls = 0;
  const done = { mode: 'times', running: false, last: { at: 1790859600, failed: 'weather', detail: 'HTTP 503',
                 steps: { wifi: 'ok', time: 'ok', weather: 'failed', air: 'ok' } } };
  const { ctx, calls, main } = await load({
    'GET /api/settings': () => reply(200, SYNC_SETTINGS),
    'GET /api/status': () => reply(200, syncStatus(++polls < 3 ? { mode: 'times', running: true, step: 'weather' } : done)),
    'POST /api/sync': () => reply(202, { started: true }),
  });
  ctx.setTimeout = (fn) => { fn(); return 0; }; /* sleep() returns at once */
  await ctx.syncPage();
  await buttonNamed(main, 'Sync now').click();
  await settle();
  assert.ok(calls.some((c) => c.path === '/api/sync' && c.init.method === 'POST'));
  assert.match(text(main), /The sync failed/);
  assert.match(text(main), /failed: HTTP 503/);
});

test('a sync whose only failure is the house\'s energy is done, as the device counts it (D36)', async () => {
  let polls = 0;
  const done = { mode: 'times', running: false, last: { at: 1790859600, ok: true, failed: 'energy',
                 detail: 'tokenId is invalid', steps: { wifi: 'ok', time: 'ok', weather: 'ok', air: 'ok', radar: 'ok',
                                                        solar: 'ok', energy: 'failed' } } };
  const { ctx, main } = await load({
    'GET /api/settings': () => reply(200, SYNC_SETTINGS),
    'GET /api/status': () => reply(200, syncStatus(++polls < 3 ? { mode: 'times', running: true, step: 'energy' } : done)),
    'POST /api/sync': () => reply(202, { started: true }),
  });
  ctx.setTimeout = (fn) => { fn(); return 0; };
  await ctx.syncPage();
  await buttonNamed(main, 'Sync now').click();
  await settle();
  assert.doesNotMatch(text(main), /The sync failed/);
  assert.match(text(main), /Synced; the house's energy failed, see above\./);
});

/* D49 (spec §9.3): each step but Wi-Fi runs on its own from its row; Sync now still runs them all. */
const LAST = { at: 1790859600, ok: true, steps: { wifi: 'ok', time: 'ok', weather: 'ok', air: 'ok', radar: 'ok',
               solar: 'skipped', energy: 'skipped', pc: 'skipped', mqtt: 'ok' } };
const rowOf = (main, name) => {
  const all = below(main), dt = all.find((e) => e.tag === 'dt' && text(e) === name);
  assert.ok(dt, `no row "${name}"`);
  return all[all.indexOf(dt) + below(dt).length]; /* the dd after it */
};
const runButton = (dd) => below(dd).find((e) => e.tag === 'button' && text(e) === 'Run now');
const hm = (epoch) => new Date(epoch * 1000).toTimeString().slice(0, 5);

test('each step but Wi-Fi has Run now, which runs it alone (D49)', async () => {
  const posts = [];
  let started = false;
  const after = LAST.at + 3600;
  const { ctx, main } = await load({
    'GET /api/settings': () => reply(200, SYNC_SETTINGS),
    'GET /api/status': () => reply(200, syncStatus({ mode: 'times', running: false, last: LAST,
      alone: started ? { mqtt: { result: 'ok', detail: '', at: after } } : {}, alone_refused: { wifi: 'Wi-Fi joins for every step' } })),
    'POST /api/sync': (init) => { posts.push(init.body ? JSON.parse(init.body) : null); started = true;
                                  return reply(202, { started: true, step: 'mqtt' }); },
  });
  ctx.setTimeout = (fn) => { fn(); return 0; };
  await ctx.syncPage();
  assert.equal(runButton(rowOf(main, 'Wi-Fi')), undefined, 'Wi-Fi joins for every step');
  for (const name of ['Time', 'Weather', 'Air quality', 'Radar', 'Solar forecast', 'House energy', 'PC', 'MQTT']) {
    assert.ok(runButton(rowOf(main, name)), `Run now for ${name}`);
  }
  await runButton(rowOf(main, 'MQTT')).click();
  await settle();
  assert.deepEqual(posts, [{ step: 'mqtt' }]);
  assert.match(text(rowOf(main, 'MQTT')), new RegExp(`^ok, run alone at ${hm(after)}`));
  assert.match(text(main), /MQTT: ok/);
});

test('a step with nothing to run has its button greyed, with the reason (D49)', async () => {
  const { ctx, main } = await load({
    'GET /api/settings': () => reply(200, SYNC_SETTINGS),
    'GET /api/status': () => reply(200, syncStatus({ mode: 'times', running: false, last: LAST,
      alone: {}, alone_refused: { wifi: 'Wi-Fi joins for every step', solar: 'no source' } })),
  });
  await ctx.syncPage();
  const solar = runButton(rowOf(main, 'Solar forecast'));
  assert.ok(solar.disabled);
  assert.equal(solar.attrs.title, 'no source');
  assert.match(text(rowOf(main, 'Solar forecast')), /no source/, 'shown beside it: a phone has no hover');
  assert.doesNotMatch(text(rowOf(main, 'Wi-Fi')), /joins for every step/, 'Wi-Fi has no button to explain');
  assert.ok(!runButton(rowOf(main, 'Radar')).disabled);
  await runButton(rowOf(main, 'Radar')).click(); /* the device refuses it: the buttons come back, Solar's still greyed */
  await settle();
  assert.ok(runButton(rowOf(main, 'Solar forecast')).disabled, 'still greyed after another run');
});

test('an older device without the rules leaves every button usable, and shows its refusal (D49)', async () => {
  const { ctx, main } = await load({
    'GET /api/settings': () => reply(200, SYNC_SETTINGS),
    'GET /api/status': () => reply(200, syncStatus({ mode: 'times', running: false, last: LAST })),
    'POST /api/sync': () => reply(409, { error: 'switched off' }),
  });
  await ctx.syncPage();
  const radar = runButton(rowOf(main, 'Radar'));
  assert.ok(!radar.disabled);
  await radar.click();
  await settle();
  assert.match(text(main), /Switched off\./, 'the device\'s reason');
});

test('a run alone older than the last sync shows the sync\'s result (D49)', async () => {
  const { ctx, main } = await load({
    'GET /api/settings': () => reply(200, SYNC_SETTINGS),
    'GET /api/status': () => reply(200, syncStatus({ mode: 'times', running: false,
      last: { ...LAST, steps: { ...LAST.steps, time: 'failed' }, details: { time: 'no answer' } },
      alone: { time: { result: 'ok', detail: '', at: LAST.at - 60 } }, alone_refused: {} })),
  });
  await ctx.syncPage();
  assert.match(text(rowOf(main, 'Time')), /^failed: no answer/);
});

test('Sync now still runs every step (D49)', async () => {
  const bodies = [];
  const { ctx, main } = await load({
    'GET /api/settings': () => reply(200, SYNC_SETTINGS),
    'GET /api/status': () => reply(200, syncStatus({ mode: 'times', running: false, last: LAST, alone: {}, alone_refused: {} })),
    'POST /api/sync': (init) => { bodies.push(init.body); return reply(202, { started: true }); },
  });
  ctx.setTimeout = (fn) => { fn(); return 0; };
  await ctx.syncPage();
  await buttonNamed(main, 'Sync now').click();
  await settle();
  assert.equal(bodies.length, 1);
  assert.ok(!bodies[0] || !('step' in JSON.parse(bodies[0])), 'no step: all of them');
});

test('the place search fills in the name and the coordinates', async () => {
  const { ctx, calls, main } = await load({
    'GET /api/settings': () => reply(200, { schema: 1, location: { name: 'Brno', lat: 49.1951, lon: 16.6068 }, time: {} }),
    'GET /api/geocode': () => reply(200, { places: [{ name: 'Olomouc', region: 'Olomoucký', country: 'CZ', lat: 49.5938,
                                                      lon: 17.2509, timezone: 'Europe/Prague' }] }),
  });
  await ctx.placePage();
  const query = below(main).find((e) => e.tag === 'input' && e.attrs.type === 'search' && e.attrs.placeholder === 'A town or city');
  query.value = 'Olomouc';
  await buttonNamed(main, 'Search').click();
  assert.equal(calls.at(-1).path, '/api/geocode?q=Olomouc');
  await buttonNamed(main, 'Olomouc, Olomoucký, CZ').click();
  const values = below(main).filter((e) => e.tag === 'input').map((e) => e.value);
  assert.ok(values.includes('Olomouc') && values.includes('49.5938') && values.includes('17.2509'), values.join(' '));
});

test('Done keeps the page when sync mode Always on keeps the network', async () => {
  const { byId } = await load({
    'GET /api/status': () => reply(200, syncStatus({ mode: 'always', running: false })),
    'POST /api/done': () => reply(200, { ok: true }),
  });
  await byId.done.onclick();
  assert.doesNotMatch(text(byId.main), /Wi-Fi is off/);
});

/* ---- the Radar page (spec §10.3, M6) ---- */

const RADAR_SETTINGS = { schema: 1, location: { name: 'Brno', lat: 49.1951, lon: 16.6068 }, sync: { mode: 'times' },
                         radar: { weather: { zoom: 6.5 }, flights: { range_km: 50, min_alt_ft: 0, ground: false, max: 100 } } };
const radarStatus = (radar) => ({ device: {}, time: { valid: true }, battery: {}, sensors: {}, preset: {}, sync: {}, radar });

function radarDevice(settings, patches, previews) {
  return {
    'GET /api/settings': () => reply(200, settings),
    'GET /api/status': () => reply(200, radarStatus({ weather: { source: 'chmu', frames: 1, frame_at: 1790880000 },
                                                      flights: { on: false, aircraft: 0, failed: false } })),
    'PATCH /api/settings': (init) => { patches.push(JSON.parse(init.body)); return reply(200, settings); },
    'POST /api/preview.bmp': (init) => { previews.push(JSON.parse(init.body)); return reply(200, 'BM', 'image/bmp'); },
  };
}

/* The radio buttons of a radar's card: a browser unchecks the other of a group by itself. */
function pick(main, group, label) {
  const radios = below(main).filter((e) => e.tag === 'input' && e.attrs.type === 'radio' && e.attrs.name === group);
  const labels = below(main).filter((e) => e.tag === 'label' && e.children.some((k) => radios.includes(k)));
  for (const l of labels) {
    const r = l.children.find((k) => radios.includes(k));
    r.checked = text(l).startsWith(label);
    if (r.checked) (r.listeners.change || []).forEach((fn) => fn({ target: r }));
  }
}

test('the Radar page saves the weather radar\'s own centre and zoom', async () => {
  const patches = [], previews = [];
  const { ctx, main } = await load(radarDevice(RADAR_SETTINGS, patches, previews));
  await ctx.radarPage();
  pick(main, 'wx-centre', 'A place of its own');
  const numbers = below(main).filter((e) => e.tag === 'input' && e.attrs.type === 'number');
  numbers[0].value = '50.0755'; /* the weather card's latitude and longitude come first */
  numbers[1].value = '14.4378';
  const zoom = below(main).find((e) => e.tag === 'select' && e.attrs.name === 'zoom');
  zoom.value = '7.25';
  await buttonNamed(main, 'Save weather radar').click();
  assert.deepEqual(patches.at(-1), { radar: { weather: { lat: 50.0755, lon: 14.4378, zoom: 7.25 } } });
});

test('the location again clears a radar\'s own centre', async () => {
  const patches = [], previews = [];
  const settings = { ...RADAR_SETTINGS, radar: { weather: { lat: 50.0755, lon: 14.4378, zoom: 7 }, flights: {} } };
  const { ctx, main } = await load(radarDevice(settings, patches, previews));
  await ctx.radarPage();
  pick(main, 'wx-centre', 'The location');
  await buttonNamed(main, 'Save weather radar').click();
  assert.deepEqual(patches.at(-1), { radar: { weather: { lat: null, lon: null, zoom: 7 } } }); /* RFC 7396 removes them */
});

test('the flight radar\'s filters are saved within their bounds', async () => {
  const patches = [], previews = [];
  const { ctx, main } = await load(radarDevice(RADAR_SETTINGS, patches, previews));
  await ctx.radarPage();
  const range = below(main).find((e) => e.tag === 'select' && e.attrs.name === 'range');
  range.value = '25';
  const byName = (n) => below(main).find((e) => e.tag === 'input' && e.attrs.name === n);
  byName('min_alt_ft').value = '3000';
  byName('ground').checked = true;
  byName('max').value = '0';
  await buttonNamed(main, 'Save flight radar').click();
  assert.equal(patches.length, 0);
  assert.match(text(main), /Aircraft at most: 1 to 100/);
  byName('max').value = '40';
  await buttonNamed(main, 'Save flight radar').click();
  assert.deepEqual(patches.at(-1), { radar: { flights: { lat: null, lon: null, range_km: 25, min_alt_ft: 3000,
                                                         ground: true, max: 40 } } });
});

test('the flight radar says it runs only in sync mode Always on', async () => {
  const { ctx, main } = await load(radarDevice(RADAR_SETTINGS, [], []));
  await ctx.radarPage();
  assert.match(text(main), /runs only in sync mode Always on/);
  const always = { ...RADAR_SETTINGS, sync: { mode: 'always' } };
  const again = await load(radarDevice(always, [], []));
  await again.ctx.radarPage();
  assert.doesNotMatch(text(again.main), /runs only in sync mode Always on/);
});

test('the flight radar says why its last poll failed and when routes come back', async () => {
  const device = radarDevice({ ...RADAR_SETTINGS, sync: { mode: 'always' } }, [], []);
  device['GET /api/status'] = () => reply(200, radarStatus({ weather: { source: 'chmu', frames: 1, frame_at: 1790880000 },
    flights: { on: true, aircraft: 0, failed: true, error: 'HTTP 429', routes_paused_until: 1790883600 } }));
  const { ctx, main } = await load(device);
  await ctx.radarPage();
  assert.match(text(main), /Last pollfailed: HTTP 429/);
  assert.match(text(main), /Routespaused by adsb\.lol until /);
});

test('the Radar page previews both radars and credits their sources', async () => {
  const previews = [];
  const { ctx, main } = await load(radarDevice(RADAR_SETTINGS, [], previews));
  await ctx.radarPage();
  await settle();
  assert.deepEqual(previews.map((d) => d.presets[0].layout).sort(), ['flights', 'radar']);
  const all = text(main);
  for (const credit of ['ČHMÚ', 'CC BY 4.0', 'RainViewer', 'adsb.fi', 'adsb.lol', 'GeoNames']) assert.ok(all.includes(credit), credit);
  assert.match(all, /Newest frame/);
});

test('the Sync page shows the radar\'s step', async () => {
  const last = { at: 1790880000, steps: { wifi: 'ok', time: 'ok', weather: 'ok', air: 'ok', radar: 'failed' },
                 failed: 'radar', detail: 'HTTP 503' };
  const { ctx, main } = await load({
    'GET /api/settings': () => reply(200, SYNC_SETTINGS),
    'GET /api/status': () => reply(200, syncStatus({ mode: 'times', running: false, last })),
  });
  await ctx.syncPage();
  assert.match(text(main), /Radar failed \(HTTP 503\)/);
  assert.match(text(main), /Radarfailed: HTTP 503/); /* the steps' list: its name, then its result */
});

test('a preset on a radar layout has no slots to fill', async () => {
  const catalogue = { ...CATALOGUE, layouts: [...CATALOGUE.layouts, { id: 'radar', slots: [] }, { id: 'flights', slots: [] }] };
  const doc = { schema: 1, active: 'rain', presets: [{ id: 'rain', name: 'Rain radar', layout: 'radar', in_cycle: true,
                                                         slots: {}, options: {} }],
                cycle: { enabled: false, interval_s: 60 }, schedule: { enabled: false, entries: [] } };
  const { ctx, main } = await load({
    'GET /api/layouts': () => reply(200, catalogue), 'GET /api/presets': () => reply(200, doc),
    'GET /api/fields': () => reply(200, FIELDS), 'POST /api/preview.bmp': () => reply(200, 'BM', 'image/bmp'),
  });
  await ctx.presetsPage();
  assert.match(text(main), /Rain radar Radar/); /* the list names its layout */
  assert.match(text(main), /This layout draws the weather radar/);
});

/* ---- the split layout's editor (M6b, spec §5.2, §10.3, D31) ---- */

/* The device's rules (GET /api/layouts, ui_catalog.c) for the kinds these tests use. */
const SPLIT = {
  x: 0, y: 21, w: 400, h: 279, cells: 24, min_w: 40, min_h: 20, narrow_w: 150, inset: 8, /* M6c, D34 */
  ratios: ['1/4', '1/3', '1/2', '2/3', '3/4'],
  sizes: [
    { size: 'XL', min_w: 400, min_h: [120, 120], kinds: { time: [120, 120], number: [120, 120] } },
    { size: 'L', min_w: 200, min_h: [150, 150], kinds: { time: [150, 150], number: [150, 150] } },
    { size: 'M', min_w: 130, min_h: [80, 80], kinds: { time: [80, 80], number: [80, 80], series: [80, 80] } },
    { size: 'S', min_w: 90, min_h: [40, 40], kinds: { time: [40, 40], number: [40, 40] } },
    { size: 'XS', min_w: 40, min_h: [20, 20], kinds: { time: [20, 20], number: [20, 20] } },
  ],
};
const SPLIT_CATALOGUE = { ...CATALOGUE, layouts: [...CATALOGUE.layouts, { id: 'split', slots: [] }], split: SPLIT };
const SPLIT_FIELDS = { fields: [...FIELDS.fields, { id: 'wx.hourly', kind: 'series', label: 'Next hours', value: '' }] };

/* A device with one preset, Home: Classic, or on the split layout with `tree`. */
function splitDevice(saved, tree) {
  const home = tree ? { id: 'home', name: 'Home', layout: 'split', in_cycle: true, split: tree, options: {} }
                    : preset('home', 'Home', true);
  const doc = { schema: 1, active: 'home', presets: [home], cycle: { enabled: false, interval_s: 60 },
                schedule: { enabled: false, entries: [] } };
  return {
    'GET /api/layouts': () => reply(200, SPLIT_CATALOGUE),
    'GET /api/presets': () => reply(200, JSON.parse(JSON.stringify(doc))),
    'GET /api/fields': () => reply(200, SPLIT_FIELDS),
    'POST /api/preview.bmp': () => reply(200, 'BM', 'image/bmp'),
    'PUT /api/presets': (init) => { saved.push(JSON.parse(init.body)); return reply(200, JSON.parse(init.body)); },
  };
}

async function change(el, value) {
  if (el.attrs.type === 'checkbox') el.checked = value;
  else el.value = value;
  await Promise.all((el.listeners.change || []).map((fn) => fn({ target: el })));
}

const ratioSelects = (root) => below(root).filter((e) => e.tag === 'select' && options(e).includes('1/4'));
const cellLabels = (root) => below(root).filter((e) => e.className === 'cell-name').map(text);

async function savedTree(main, saved) {
  await buttonNamed(main, 'Save').click();
  await settle();
  return saved.at(-1).presets[0];
}

test('switching a preset to Split starts from one cell holding its first field', async () => {
  const saved = [];
  const { ctx, main } = await load(splitDevice(saved));
  await ctx.presetsPage();
  await change(control(main, 'Layout'), 'split');
  assert.deepEqual(cellLabels(main), ['1 · 400×279 · XL']);
  const p = await savedTree(main, saved);
  assert.deepEqual(p.split, { field: 'time.clock' });
  assert.equal(p.slots, undefined, 'a split preset has its tree instead of slots');
});

test('Split into rows halves a cell, its field going to the first part', async () => {
  const saved = [];
  const { ctx, main } = await load(splitDevice(saved, { field: 'time.clock' }));
  await ctx.presetsPage();
  await buttonNamed(main, 'Split into rows').click();
  assert.deepEqual(cellLabels(main), ['1 · 400×139 · XL', '2 · 400×139 · XL']); /* XL from 120 px */
  const tags = below(main).filter((e) => e.className.split(' ').includes('slot-tag'));
  assert.deepEqual(tags.map((e) => [text(e), e.style.left, e.style.top]),
                   [['1', '100%', '7%'], ['2', '100%', '53.667%']]); /* each cell's number at its top right */
  const p = await savedTree(main, saved);
  assert.deepEqual(p.split, { split: 'rows', ratio: '1/2', line: true, a: { field: 'time.clock' }, b: {} });
});

test('a split offers only the ratios that leave every part 40×20', async () => {
  const { ctx, main } = await load(splitDevice([], { split: 'rows', ratio: '1/4', line: true,
                                                     a: { split: 'rows', ratio: '1/2', line: true, a: {}, b: {} },
                                                     b: {} }));
  await ctx.presetsPage();
  const [outer, inner] = ratioSelects(main);
  const disabled = (sel) => sel.children.filter((o) => o.disabled).map((o) => o.value);
  assert.deepEqual(disabled(outer), []);             /* a quarter, 69 px, halves into 34 */
  assert.deepEqual(disabled(inner), ['1/4', '3/4']); /* 69 px: 17 at a quarter */
  const splitButtons = below(main).filter((e) => e.tag === 'button' && /^Split into/.test(text(e)));
  assert.deepEqual(splitButtons.map((b) => b.disabled), [true, false, true, false, false, false]); /* 400×34 */
});

/* Eight columns of halves, a row of cells 50 or 49 px wide (M6c). */
const eightColumns = () => {
  const half = (a, b) => ({ split: 'columns', ratio: '1/2', line: true, a, b });
  const four = () => half(half({}, {}), half({}, {}));
  return half(four(), four());
};

test('a cell under 90 px wide is XS', async () => {
  const { ctx, main } = await load(splitDevice([], { split: 'columns', ratio: '1/4', line: true,
    a: { split: 'columns', ratio: '1/2', line: true, a: { field: 'env.temp' }, b: {} }, b: {} }));
  await ctx.presetsPage();
  assert.deepEqual(cellLabels(main), ['1 · 50×279 · XS', '2 · 49×279 · XS', '3 · 299×279 · L']);
});

test('a tree of 24 cells splits no further', async () => {
  const rows = { split: 'rows', ratio: '1/3', line: true, a: eightColumns(),
                 b: { split: 'rows', ratio: '1/2', line: true, a: eightColumns(), b: eightColumns() } };
  const { ctx, main } = await load(splitDevice([], rows));
  await ctx.presetsPage();
  assert.equal(cellLabels(main).length, 24);
  assert.equal(cellLabels(main)[23], '24 · 49×92 · XS');
  const splitButtons = below(main).filter((e) => e.tag === 'button' && /^Split into/.test(text(e)));
  assert.equal(splitButtons.length, 48);
  assert.ok(splitButtons.every((b) => b.disabled));
});

test('a cell offers only the fields that fit it', async () => {
  const { ctx, main } = await load(splitDevice([], { split: 'rows', ratio: '3/4', line: true, a: {}, b: {} }));
  await ctx.presetsPage();
  const fieldSelects = below(main).filter((e) => e.tag === 'select' && options(e).includes(''));
  assert.deepEqual(options(fieldSelects[0]), ['', 'time.clock', 'env.temp', 'wx.hourly']); /* 400×209 */
  assert.deepEqual(options(fieldSelects[1]), ['', 'time.clock', 'env.temp']); /* 400×69: no series */
});

test('Join keeps the first field found inside the split', async () => {
  const saved = [];
  const { ctx, main } = await load(splitDevice(saved, { split: 'columns', ratio: '1/2', line: true, a: {},
    b: { split: 'rows', ratio: '1/2', line: true, a: { field: 'env.temp' }, b: { field: 'time.clock' } } }));
  await ctx.presetsPage();
  await buttonNamed(main, 'Join').click(); /* the outer split's, the first */
  const p = await savedTree(main, saved);
  assert.deepEqual(p.split, { field: 'env.temp' });
});

test('each split keeps its own separator', async () => {
  const saved = [];
  const { ctx, main } = await load(splitDevice(saved, { split: 'rows', ratio: '1/2', line: true, a: {},
                                                        b: { split: 'columns', ratio: '1/2', line: true, a: {}, b: {} } }));
  await ctx.presetsPage();
  const boxes = below(main).filter((e) => e.tag === 'label' && text(e) === 'Separator').map((l) => l.children[0]);
  assert.equal(boxes.length, 2);
  await change(boxes[1], false);
  const p = await savedTree(main, saved);
  assert.equal(p.split.line, true);
  assert.equal(p.split.b.line, false);
});

test('a ratio that leaves a field without room empties its cell, and says so', async () => {
  const saved = [];
  const { ctx, main, byId } = await load(splitDevice(saved, { split: 'rows', ratio: '1/2', line: true, a: {},
                                                              b: { field: 'wx.hourly' } }));
  await ctx.presetsPage();
  await change(ratioSelects(main)[0], '3/4'); /* the bottom cell: 400×69, too low for a series */
  assert.equal(text(byId.toast), 'No room for Next hours');
  const p = await savedTree(main, saved);
  assert.deepEqual(p.split.b, {});
});

test('a split that leaves no room for the cell\'s field says so', async () => {
  const saved = [];
  const { ctx, main, byId } = await load(splitDevice(saved, { split: 'rows', ratio: '1/2', line: true,
                                                              a: { field: 'wx.hourly' }, b: {} }));
  await ctx.presetsPage();
  await buttonNamed(main, 'Split into rows').click(); /* the first cell's: 400×69 halves, too low for a series */
  assert.equal(text(byId.toast), 'No room for Next hours');
  const p = await savedTree(main, saved);
  assert.deepEqual(p.split.a, { split: 'rows', ratio: '1/2', line: true, a: {}, b: {} });
});

test('a cell says when its field draws at a smaller size than the cell\'s', async () => {
  const { ctx, main } = await load(splitDevice([], { split: 'rows', ratio: '3/4', line: true,
                                                     a: { field: 'wx.hourly' }, b: { field: 'env.temp' } }));
  await ctx.presetsPage();
  assert.deepEqual(cellLabels(main), ['1 · 400×209 · XL (Next hours at M)', '2 · 400×69 · S']);
});

/* ---- M6d: the steps' switches, the Solar page, the editor's Solar and Energy fields ---- */

const STEP_SETTINGS = { ...SYNC_SETTINGS, sync: { ...SYNC_SETTINGS.sync,
                                                  steps: ['weather', 'air', 'radar', 'solar', 'energy'] } };

test('the Sync page switches the data steps on and off, the time always on', async () => {
  const patches = [];
  const { ctx, main } = await load({
    'GET /api/settings': () => reply(200, STEP_SETTINGS),
    'GET /api/status': () => reply(200, syncStatus({ mode: 'times', running: false })),
    'PATCH /api/settings': (init) => { patches.push(JSON.parse(init.body)); return reply(200, STEP_SETTINGS); },
  });
  await ctx.syncPage();
  const box = (name) => below(main).find((e) => e.tag === 'label' && text(e) === name).children[0];
  assert.equal(box('Radar').checked, true);
  box('Radar').checked = false;
  box('House energy').checked = false;
  await buttonNamed(main, 'Save steps').click();
  assert.deepEqual(patches.at(-1), { sync: { steps: ['weather', 'air', 'solar'] } });
  assert.match(text(main), /The time always runs/);
});

test('the Sync page shows the Solar and Energy steps, a kept one as kept', async () => {
  const last = { at: 1790880000, failed: 'energy', detail: 'tokenId is invalid',
                 steps: { wifi: 'ok', time: 'ok', weather: 'ok', air: 'ok', radar: 'ok', solar: 'kept', energy: 'failed' } };
  const { ctx, main } = await load({
    'GET /api/settings': () => reply(200, STEP_SETTINGS),
    'GET /api/status': () => reply(200, syncStatus({ mode: 'times', running: false, last })),
  });
  await ctx.syncPage();
  assert.match(text(main), /Solar forecastkept/);
  assert.match(text(main), /House energyfailed: tokenId is invalid/);
});

test('the Sync page says why a step was kept or skipped', async () => {
  const last = { at: 1790880000, steps: { wifi: 'ok', time: 'ok', weather: 'skipped', air: 'ok', radar: 'ok',
                                          solar: 'kept', energy: 'skipped' },
                 details: { weather: 'off', solar: 'HTTP 429', energy: 'no source' } };
  const { ctx, main } = await load({
    'GET /api/settings': () => reply(200, STEP_SETTINGS),
    'GET /api/status': () => reply(200, syncStatus({ mode: 'times', running: false, last })),
  });
  await ctx.syncPage();
  assert.match(text(main), /Weatherskipped: off/);
  assert.match(text(main), /Solar forecastkept: HTTP 429/);
  assert.match(text(main), /House energyskipped: no source/);
});

test('the Sync page shows the MQTT step, whose switch is on the MQTT page (M8)', async () => {
  const last = { at: 1790880000, failed: 'mqtt', detail: 'no broker',
                 steps: { wifi: 'ok', time: 'ok', weather: 'ok', air: 'ok', radar: 'ok', solar: 'ok', energy: 'skipped',
                          mqtt: 'failed' },
                 details: { energy: 'no source', mqtt: 'no broker' } };
  const { ctx, main } = await load({
    'GET /api/settings': () => reply(200, STEP_SETTINGS),
    'GET /api/status': () => reply(200, syncStatus({ mode: 'times', running: false, last })),
  });
  await ctx.syncPage();
  assert.match(text(main), /MQTTfailed: no broker/);
  assert.ok(!below(main).some((e) => e.tag === 'label' && text(e) === 'MQTT'));
});

const SOLAR_SETTINGS = { schema: 1, location: { name: 'Brno', lat: 49.1951, lon: 16.6068 },
                         sync: { steps: ['weather', 'air', 'radar', 'solar', 'energy'] },
                         solar: { source: 'open-meteo', planes: [{ kwp: 5, tilt: 35, azimuth: 0 }], losses_pct: 14,
                                  inverter_kw: 0, keys: { fs_key: false, solcast_key: false, solcast_sites: 0 } },
                         energy: { source: 'off', battery: 'auto', keys: { solax_token: false, solax_sn: false } } };
const solarStatus = (solar = {}, energy = {}) => ({ device: {}, time: { valid: true }, battery: {}, sensors: {},
  preset: {}, wifi: { state: 'station', ap_on: false }, sync: { mode: 'times', running: false },
  solar: { source: 'open-meteo', ...solar }, energy: { source: 'off', ...energy } });

function solarDevice(patches, settings = SOLAR_SETTINGS, extra = {}) {
  return {
    'GET /api/settings': () => reply(200, JSON.parse(JSON.stringify(settings))),
    'GET /api/status': () => reply(200, solarStatus()),
    'PATCH /api/settings': (init) => { patches.push(JSON.parse(init.body)); return reply(200, settings); },
    ...extra,
  };
}

/* An input by its label's text, in the order the page shows them. */
function inputNamed(root, name, n = 0) {
  const labels = below(root).filter((e) => e.tag === 'label' && text(e) === name);
  assert.ok(labels.length > n, `no field "${name}"`);
  const all = below(root);
  return all.slice(all.indexOf(labels[n]) + 1).find((e) => e.tag === 'input' || e.tag === 'select');
}

async function type(el, value) {
  el.value = value;
  await Promise.all([...(el.listeners.input || []), ...(el.listeners.change || [])].map((fn) => fn({ target: el })));
}

test('the Solar page saves our model\'s planes, losses and inverter limit', async () => {
  const patches = [];
  const { ctx, main } = await load(solarDevice(patches));
  await ctx.solarPage();
  await type(inputNamed(main, 'kWp'), '5.2');
  await buttonNamed(main, 'Add a second plane').click();
  await type(inputNamed(main, 'kWp', 1), '2.4');
  await type(inputNamed(main, 'Tilt (°)', 1), '20');
  await type(inputNamed(main, 'Azimuth (°)', 1), '-90');
  await type(inputNamed(main, 'Losses (%)'), '10');
  await type(inputNamed(main, 'Inverter limit (kW)'), '4.6');
  await buttonNamed(main, 'Save').click();
  assert.deepEqual(patches.at(-1).solar, { source: 'open-meteo', planes: [{ kwp: 5.2, tilt: 35, azimuth: 0 },
                                                                        { kwp: 2.4, tilt: 20, azimuth: -90 }],
                                           losses_pct: 10, inverter_kw: 4.6 });
});

test('keys are write-only: the page says which are set and sends only what you type', async () => {
  const patches = [];
  const settings = { ...SOLAR_SETTINGS, solar: { ...SOLAR_SETTINGS.solar, source: 'forecast-solar',
                                                 keys: { fs_key: true, solcast_key: false, solcast_sites: 0 } } };
  const { ctx, main } = await load(solarDevice(patches, settings));
  await ctx.solarPage();
  const key = inputNamed(main, 'Forecast.Solar key (optional)');
  assert.equal(key.value, '');
  assert.equal(key.attrs.type, 'password');
  assert.equal(key.attrs.autocomplete, 'new-password'); /* never the web password a password manager keeps */
  assert.match(text(main), /A key is set/);
  await buttonNamed(main, 'Save').click();
  assert.equal(patches.at(-1).solar.fs_key, undefined); /* nothing typed: the key stays as it is */
  await type(key, 'AbC123');
  await buttonNamed(main, 'Save').click();
  assert.equal(patches.at(-1).solar.fs_key, 'AbC123');
  await buttonNamed(main, 'Clear the key').click();
  await buttonNamed(main, 'Save').click();
  assert.equal(patches.at(-1).solar.fs_key, null);
});

test('a refused save says why: a second plane needs a Forecast.Solar key', async () => {
  const patches = [];
  const settings = { ...SOLAR_SETTINGS, solar: { ...SOLAR_SETTINGS.solar, source: 'forecast-solar' } };
  const { ctx, main } = await load(solarDevice(patches, settings, {
    'PATCH /api/settings': () => reply(400, { error: 'a second plane needs a Forecast.Solar key' }),
  }));
  await ctx.solarPage();
  await buttonNamed(main, 'Add a second plane').click();
  await buttonNamed(main, 'Save').click();
  assert.match(text(main), /A second plane needs a Forecast.Solar key/);
});

test('Solcast takes its key and two sites, and its planes are set on solcast.com', async () => {
  const patches = [];
  const settings = { ...SOLAR_SETTINGS, solar: { ...SOLAR_SETTINGS.solar, source: 'solcast' } };
  const { ctx, main } = await load(solarDevice(patches, settings));
  await ctx.solarPage();
  assert.equal(below(main).some((e) => e.tag === 'label' && text(e) === 'kWp' && !hiddenAbove(main, e)), false);
  await type(inputNamed(main, 'Solcast API key'), 'Kk_1-2');
  await type(inputNamed(main, 'First site id'), 'ab12-cd34');
  await type(inputNamed(main, 'Second site id (optional)'), 'ef56');
  await buttonNamed(main, 'Save').click();
  assert.equal(patches.at(-1).solar.solcast_key, 'Kk_1-2');
  assert.deepEqual(patches.at(-1).solar.solcast_sites, ['ab12-cd34', 'ef56']);
  assert.match(text(main), /10 calls a day/);
});

/* Whether `el` sits in a part of the page that is hidden. */
function hiddenAbove(root, el) {
  const path = (node, target, trail = []) => {
    if (node === target) return trail;
    for (const k of node.children.filter((c) => c instanceof FakeElement)) {
      const found = path(k, target, [...trail, node]);
      if (found) return found;
    }
    return null;
  };
  return (path(root, el) || []).some((n) => n.hidden);
}

test('the house\'s energy takes SolaX Cloud\'s token and registration number, and the battery', async () => {
  const patches = [];
  const { ctx, main } = await load(solarDevice(patches));
  await ctx.solarPage();
  await type(inputNamed(main, 'Source', 1), 'solax');
  await type(inputNamed(main, 'Token ID'), '20200722');
  await type(inputNamed(main, 'Registration number'), 'SXA1B2C3D4');
  await type(inputNamed(main, 'Home battery'), 'on');
  await buttonNamed(main, 'Save').click();
  assert.deepEqual(patches.at(-1).energy, { source: 'solax', region: 'eu', battery: 'on', solax_token: '20200722',
                                            solax_sn: 'SXA1B2C3D4' });
});

/* D40 (spec §12.11): the house's energy from MQTT's number fields. */
const ENERGY_MAPPINGS = { schema: 1, fields: [
  { key: 'pv_power', label: 'PV power', kind: 'number', unit: 'W', precision: null, topic: 'solax/pv', json_path: null,
    ttl_s: 0 },
  { key: 'grid_power', label: 'Grid power', kind: 'number', unit: 'W', precision: null, topic: 'solax/grid',
    json_path: null, ttl_s: 0 },
  { key: 'pv_today', label: 'PV today', kind: 'number', unit: 'kWh', precision: null, topic: 'solax/today',
    json_path: null, ttl_s: 0 },
  { key: 'front_door', label: 'Door', kind: 'text', unit: '', precision: null, topic: 'door', json_path: null, ttl_s: 0 },
] };
const mappedSolarDevice = (patches, settings = SOLAR_SETTINGS) =>
  solarDevice(patches, settings, { 'GET /api/mqtt_fields': () => reply(200, ENERGY_MAPPINGS) });

test('the house\'s energy from MQTT also takes Home Assistant\'s number fields (D48)', async () => {
  const ha = { schema: 1, fields: [{ key: 'house_load', topic: 'reflbo/x/ha/house_load', kind: 'number', label: 'House' },
                                   { key: 'pv_power', topic: 'reflbo/x/ha/pv_power', kind: 'number', label: 'Twin' },
                                   { key: 'gate', topic: 'reflbo/x/ha/gate', kind: 'text', label: 'Gate' }] };
  const { ctx, main } = await load(solarDevice([], SOLAR_SETTINGS, {
    'GET /api/mqtt_fields': () => reply(200, ENERGY_MAPPINGS), 'GET /api/mqtt_fields_ha': () => reply(200, ha) }));
  await ctx.solarPage();
  assert.deepEqual(below(inputNamed(main, 'Home')).filter((e) => e.tag === 'option').map(text),
                   ['(none)', 'PV power (pv_power)', 'Grid power (grid_power)', 'PV today (pv_today)',
                    'House (house_load, from Home Assistant)']); /* the page's pv_power wins, as on the board */
});

test('the house\'s energy from MQTT takes mapped number fields, its signs and its counters (D40)', async () => {
  const patches = [];
  const { ctx, main } = await load(mappedSolarDevice(patches));
  await ctx.solarPage();
  await type(inputNamed(main, 'Source', 1), 'mqtt');
  assert.ok(hiddenAbove(main, inputNamed(main, 'Token ID')));
  assert.ok(!hiddenAbove(main, inputNamed(main, 'Solar')));
  assert.deepEqual(below(inputNamed(main, 'Solar')).filter((e) => e.tag === 'option').map(text),
                   ['(none)', 'PV power (pv_power)', 'Grid power (grid_power)', 'PV today (pv_today)']);
  await type(inputNamed(main, 'Solar'), 'pv_power');
  await type(inputNamed(main, 'Grid'), 'grid_power');
  await type(inputNamed(main, 'Produced today'), 'pv_today');
  await type(inputNamed(main, 'A positive grid value'), 'export');
  await type(inputNamed(main, 'Counters'), 'lifetime');
  await buttonNamed(main, 'Save').click();
  assert.deepEqual(patches.at(-1).energy, { source: 'mqtt', region: 'eu', battery: 'auto',
    mqtt: { pv: 'pv_power', grid: 'grid_power', load: '', battery: '', soc: '', yield: 'pv_today', to_grid: '',
            from_grid: '', grid_sign: 'export', battery_sign: 'charge', totals: 'lifetime' } });
  assert.match(text(main), /MQTT page/);
});

test('the house\'s energy from MQTT needs its solar and grid values (D40)', async () => {
  const patches = [];
  const { ctx, main } = await load(mappedSolarDevice(patches));
  await ctx.solarPage();
  await type(inputNamed(main, 'Source', 1), 'mqtt');
  await type(inputNamed(main, 'Solar'), 'pv_power');
  await buttonNamed(main, 'Save').click();
  assert.equal(patches.length, 0);
  assert.match(text(main), /needs its solar and grid values/);
});

test('a value whose field is gone from the MQTT page stays, marked (D40)', async () => {
  const settings = { ...SOLAR_SETTINGS, energy: { ...SOLAR_SETTINGS.energy, source: 'mqtt',
    mqtt: { pv: 'old_pv', grid: 'grid_power', load: '', battery: '', soc: '', yield: '', to_grid: '', from_grid: '',
            grid_sign: 'import', battery_sign: 'discharge', totals: 'today' } } };
  const patches = [];
  const { ctx, main } = await load(mappedSolarDevice(patches, settings));
  await ctx.solarPage();
  const solar = inputNamed(main, 'Solar');
  assert.equal(solar.value, 'old_pv');
  assert.ok(below(solar).some((e) => e.tag === 'option' && text(e) === 'old_pv (no mapping)'));
  assert.equal(inputNamed(main, 'A positive battery value').value, 'discharge');
  await buttonNamed(main, 'Save').click();
  assert.equal(patches.at(-1).energy.mqtt.pv, 'old_pv');
});

test('the Developer API takes an application\'s Client ID and Client Secret and SolaX\'s region (D37)', async () => {
  const patches = [];
  const { ctx, main } = await load(solarDevice(patches));
  await ctx.solarPage();
  await type(inputNamed(main, 'Source', 1), 'solax-dev');
  assert.ok(hiddenAbove(main, inputNamed(main, 'Token ID')), 'the Token ID shows with the Developer API');
  assert.ok(!hiddenAbove(main, inputNamed(main, 'Client ID')), 'no Client ID');
  await type(inputNamed(main, 'Client ID'), 'a1b2-c3');
  await type(inputNamed(main, 'Client Secret'), 'S3cr_et');
  await type(inputNamed(main, 'Region'), 'cn');
  await buttonNamed(main, 'Save').click();
  assert.deepEqual(patches.at(-1).energy, { source: 'solax-dev', region: 'cn', battery: 'auto',
                                            solax_client_id: 'a1b2-c3', solax_client_secret: 'S3cr_et' });
  assert.match(text(main), /developer\.solaxcloud\.com/);
});

test('the Developer API is the first SolaX source, and Europe its region by default', async () => {
  const { ctx, main } = await load(solarDevice([]));
  await ctx.solarPage();
  const source = inputNamed(main, 'Source', 1);
  assert.deepEqual(source.children.filter((c) => c instanceof FakeElement).map((o) => o.value),
                   ['off', 'solax-dev', 'solax', 'mqtt']); /* MQTT's mapped fields last (D40) */
  assert.equal(inputNamed(main, 'Region').value, 'eu');
  assert.ok(hiddenAbove(main, inputNamed(main, 'Client ID')), 'its keys show with the source off');
});

test('the Solar page names the plant the Developer API found', async () => {
  const { ctx, main } = await load(solarDevice([], SOLAR_SETTINGS, {
    'GET /api/status': () => reply(200, solarStatus({}, { source: 'solax-dev', plant: '1234567890123456789' })),
  }));
  await ctx.solarPage();
  assert.match(text(main), /SolaX plant1234567890123456789/);
});

test('Check now runs the two steps and shows what they brought', async () => {
  let polls = 0;
  const { ctx, calls, main } = await load(solarDevice([], SOLAR_SETTINGS, {
    'GET /api/status': () => reply(200, ++polls < 3 ? solarStatus({ tried_at: 100 }, { source: 'solax', tried_at: 100 })
      : solarStatus({ tried_at: 200, fetched_at: 200, day: 20731 },
                    { source: 'solax', tried_at: 200, error: 'tokenId is invalid' })),
    'POST /api/solar/check': () => reply(202, { started: true }),
  }));
  ctx.setTimeout = (fn) => { fn(); return 0; };
  await ctx.solarPage();
  await buttonNamed(main, 'Check now').click();
  await settle();
  assert.ok(calls.some((c) => c.path === '/api/solar/check' && c.init.method === 'POST'));
  assert.match(text(main), /tokenId is invalid/);
  assert.match(text(main), /Checked/);
});

test('the Solar page says when Solcast is asked again, and why its last call failed', async () => {
  const solcast = solarStatus({ source: 'solcast', fetched_at: 100, tried_at: 300, kept: 'kept', next_at: 1790890800,
                                error: 'HTTP 401' });
  const { ctx, main } = await load(solarDevice([], SOLAR_SETTINGS, { 'GET /api/status': () => reply(200, solcast) }));
  await ctx.solarPage();
  assert.match(text(main), /Its last stepkept the forecast: Solcast is asked again from /);
  assert.match(text(main), /Its last callfailed: HTTP 401/);
  const limited = solarStatus({ source: 'forecast-solar', fetched_at: 100, tried_at: 300, kept: 'HTTP 429' });
  const page = await load(solarDevice([], SOLAR_SETTINGS, { 'GET /api/status': () => reply(200, limited) }));
  await page.ctx.solarPage();
  assert.match(text(page.main), /Its last stepkept the forecast \(HTTP 429\)/);
  assert.doesNotMatch(text(page.main), /Its last call/);
});

test('the Solar page credits its sources', async () => {
  const { ctx, main } = await load(solarDevice([]));
  await ctx.solarPage();
  const all = text(main);
  for (const credit of ['Open-Meteo', 'Forecast.Solar', 'CC BY-SA 4.0', 'Solcast', 'personal use', 'SolaX Cloud']) {
    assert.ok(all.includes(credit), credit);
  }
});

test('a preset on the Solar or Energy layout has no slots to fill', async () => {
  const catalogue = { ...CATALOGUE, layouts: [...CATALOGUE.layouts, { id: 'solar', slots: [] }, { id: 'energy', slots: [] }] };
  const doc = { schema: 1, active: 'solar', presets: [{ id: 'solar', name: 'Solar', layout: 'solar', in_cycle: false,
                                                          slots: {}, options: {} }],
                cycle: { enabled: false, interval_s: 60 }, schedule: { enabled: false, entries: [] } };
  const { ctx, main } = await load({
    'GET /api/layouts': () => reply(200, catalogue), 'GET /api/presets': () => reply(200, doc),
    'GET /api/fields': () => reply(200, FIELDS), 'POST /api/preview.bmp': () => reply(200, 'BM', 'image/bmp'),
    'GET /api/settings': () => reply(200, STEP_SETTINGS),
  });
  await ctx.presetsPage();
  assert.match(text(main), /today's PV forecast: its source is on the Solar page/);
  assert.match(text(main), /Solar/);
});

test('the field lists group the Solar and Energy fields and mark those whose step is off', async () => {
  const catalogue = { ...CATALOGUE, layouts: [{ id: 'classic', slots: [
    { id: 's1', x: 0, y: 172, w: 200, h: 128, size: 'S', kinds: ['number'] }] }] };
  const fields = { fields: [{ id: 'env.temp', kind: 'number', label: 'Temperature', value: '23.7 °C' },
                            { id: 'pv.now', kind: 'number', label: 'Forecast now', value: '3.50 kW' },
                            { id: 'energy.pv', kind: 'number', label: 'Solar', value: '3.42 kW' }] };
  const doc = { schema: 1, active: 'home', presets: [{ id: 'home', name: 'Home', layout: 'classic', in_cycle: true,
                                                         slots: {}, options: {} }],
                cycle: { enabled: false, interval_s: 60 }, schedule: { enabled: false, entries: [] } };
  const settings = { ...STEP_SETTINGS, sync: { ...STEP_SETTINGS.sync, steps: ['weather', 'air', 'radar', 'solar'] } };
  const { ctx, main } = await load({
    'GET /api/layouts': () => reply(200, catalogue), 'GET /api/presets': () => reply(200, doc),
    'GET /api/fields': () => reply(200, fields), 'POST /api/preview.bmp': () => reply(200, 'BM', 'image/bmp'),
    'GET /api/settings': () => reply(200, settings),
  });
  await ctx.presetsPage();
  const groups = below(main).filter((e) => e.tag === 'optgroup').map((g) => g.attrs.label);
  assert.ok(groups.includes('Solar forecast') && groups.includes('House energy'), groups.join());
  const options = below(main).filter((e) => e.tag === 'option').map(text);
  assert.ok(options.some((o) => /^Solar — 3.42 kW \(its sync step is off\)$/.test(o)), options.join(' | '));
  assert.ok(options.some((o) => /^Forecast now — 3.50 kW$/.test(o)), options.join(' | '));
});

/* ---- titles and shared presets (D42, spec §10.3) ---- */

const inputsLabelled = (root, label) => below(root).flatMap((el) => el.children
  .map((k, i) => (k instanceof FakeElement && k.tag === 'label' && text(k) === label ? el.children[i + 1] : null))
  .filter(Boolean));
const checkNamed = (root, name) => below(root).find((e) => e.tag === 'label' && text(e) === name).children[0];

test('the status bar\'s last sync time is saved while ticked and left out when not (D43)', async () => {
  const saved = [];
  const { ctx, main } = await load(presetDevice(saved));
  await ctx.presetsPage();
  await change(checkNamed(main, 'Last sync time'), true);
  await buttonNamed(main, 'Save').click();
  await settle();
  assert.deepEqual(saved.at(-1).presets.filter((p) => p.options && p.options.status_sync === true).length, 1);
  await change(checkNamed(main, 'Last sync time'), false);
  await buttonNamed(main, 'Save').click();
  await settle();
  assert.ok(saved.at(-1).presets.every((p) => !p.options || !('status_sync' in p.options)), JSON.stringify(saved.at(-1)));
});

test('a cell\'s title and its force are saved with it, and gone when cleared', async () => {
  const saved = [];
  const { ctx, main } = await load(splitDevice(saved, { field: 'env.temp' }));
  await ctx.presetsPage();
  await change(control(main, 'Title'), '  Obývák ');
  await change(checkNamed(main, 'Always show the title'), true);
  let p = await savedTree(main, saved);
  assert.deepEqual(p.split, { field: 'env.temp', title: 'Obývák', force_title: true });
  await change(control(main, 'Title'), '');
  await change(checkNamed(main, 'Always show the title'), false);
  p = await savedTree(main, saved);
  assert.deepEqual(p.split, { field: 'env.temp' });
});

test('a title is cut to 23 bytes where a letter starts', async () => {
  const saved = [];
  const { ctx, main } = await load(splitDevice(saved, { field: 'env.temp' }));
  await ctx.presetsPage();
  await change(control(main, 'Title'), 'ř'.repeat(12)); /* 24 bytes */
  const p = await savedTree(main, saved);
  assert.equal(p.split.title, 'ř'.repeat(11));
});

test('a title says what shows without one: the field\'s own label', async () => {
  const { ctx, main } = await load(splitDevice([], { field: 'wx.hourly' }));
  await ctx.presetsPage();
  assert.equal(control(main, 'Title').attrs.placeholder, 'Next hours');
});

test('an empty cell offers no force for its title', async () => {
  const { ctx, main } = await load(splitDevice([], {}));
  await ctx.presetsPage();
  assert.equal(below(main).find((e) => e.tag === 'label' && text(e) === 'Always show the title'), undefined);
});

test('a fixed slot\'s title is saved in the preset\'s titles', async () => {
  const saved = [];
  const { ctx, main } = await load(presetDevice(saved));
  await ctx.presetsPage();
  const [mainTitle, s1Title] = inputsLabelled(main, 'Title');
  assert.ok(mainTitle && s1Title, 'a title for each slot');
  await change(s1Title, 'Obývák');
  await buttonNamed(main, 'Save').click();
  await settle();
  assert.deepEqual(saved.at(-1).presets[1].titles, { s1: 'Obývák' });
  await change(inputsLabelled(main, 'Title')[1], '');
  await buttonNamed(main, 'Save').click();
  await settle();
  assert.equal(saved.at(-1).presets[1].titles, undefined);
});

test('Split and Join keep a cell\'s title and force with its field', async () => {
  const saved = [];
  const { ctx, main } = await load(splitDevice(saved, { field: 'time.clock', title: 'Praha', force_title: true }));
  await ctx.presetsPage();
  await buttonNamed(main, 'Split into rows').click();
  let p = await savedTree(main, saved);
  assert.deepEqual(p.split.a, { field: 'time.clock', title: 'Praha', force_title: true });
  assert.deepEqual(p.split.b, {});
  await buttonNamed(main, 'Join').click();
  p = await savedTree(main, saved);
  assert.deepEqual(p.split, { field: 'time.clock', title: 'Praha', force_title: true });
});

test('a ratio that leaves a field without room takes its title too', async () => {
  const saved = [];
  const { ctx, main } = await load(splitDevice(saved, { split: 'rows', ratio: '1/2', line: true, a: {},
                                                        b: { field: 'wx.hourly', title: 'Hodiny', force_title: true } }));
  await ctx.presetsPage();
  await change(ratioSelects(main)[0], '3/4');
  const p = await savedTree(main, saved);
  assert.deepEqual(p.split.b, {});
});

test('Export downloads the preset as a reflbo file named by its id', async () => {
  const { ctx, blobs, main } = await load(splitDevice([], { field: 'env.temp', title: 'Obývák' }));
  await ctx.presetsPage();
  await buttonNamed(main, 'Export').click();
  assert.equal(blobs.length, 1); /* the preview's timer never fires here */
  const file = JSON.parse(await blobs[0].text());
  assert.deepEqual(file, { reflbo: 'preset', version: 1, preset: { id: 'home', name: 'Home', layout: 'split',
                                                                  in_cycle: true, split: { field: 'env.temp', title: 'Obývák' }, options: {} } });
  const link = ctx.document.body.children.find((e) => e.tag === 'a');
  assert.equal(link.attrs.download, 'home.json');
});

/* A device for imports: Home and Weather as presetDevice(), its preview answering `preview` for each POST. */
function importDevice(saved, previews, preview = () => reply(200, 'BM', 'image/bmp')) {
  return { ...presetDevice(saved),
           'POST /api/preview.bmp': (init) => { previews.push(JSON.parse(init.body)); return preview(init); } };
}

async function importFile(main, content) {
  const input = below(main).find((e) => e.tag === 'input' && e.attrs.type === 'file');
  assert.ok(input, 'a file input');
  input.files = [{ text: async () => content }];
  await Promise.all((input.listeners.change || []).map((fn) => fn({ target: input })));
  await settle();
}

const EXPORTED = JSON.stringify({ reflbo: 'preset', version: 1, preset: {
  id: 'weather', name: 'Weather', layout: 'classic', in_cycle: false, slots: { main: 'time.clock' },
  titles: { main: 'Hodiny' }, options: { seconds: false }, window: { from: 'sunrise', until: 'sunset' } } });

test('Import adds the preset after the selected one, with an id of its own, in the cycle', async () => {
  const saved = [], previews = [];
  const { ctx, main, byId } = await load(importDevice(saved, previews));
  await ctx.presetsPage(); /* Weather, the second, is selected */
  await importFile(main, EXPORTED);
  const asked = previews.at(-1);
  assert.deepEqual(asked.presets.map((p) => p.id), ['home', 'weather', 'weather-2'], 'the device checked it in place');
  assert.match(text(byId.toast), /Weather imported/);
  await buttonNamed(main, 'Save').click();
  await settle();
  const added = saved.at(-1).presets[2];
  assert.equal(added.id, 'weather-2');
  assert.equal(added.in_cycle, true);
  assert.deepEqual(added.titles, { main: 'Hodiny' });
  assert.deepEqual(added.window, { from: 'sunrise', until: 'sunset' }, 'keys this page doesn\'t know go along');
});

test('Import takes a bare preset too', async () => {
  const saved = [], previews = [];
  const { ctx, main } = await load(importDevice(saved, previews));
  await ctx.presetsPage();
  await importFile(main, JSON.stringify({ id: 'x', name: 'Bare', layout: 'classic', slots: {}, options: {} }));
  await buttonNamed(main, 'Save').click();
  await settle();
  assert.equal(saved.at(-1).presets[2].name, 'Bare');
});

test('a preset the device refuses is not added, and the page says why', async () => {
  const saved = [], previews = [];
  const { ctx, main, byId } = await load(importDevice(saved, previews,
    () => reply(400, { error: 'preset "weather-2": a split\'s parts must be at least 40×20' })));
  await ctx.presetsPage();
  await importFile(main, EXPORTED);
  assert.match(text(byId.toast), /Can't import Weather: Preset "weather-2": a split's parts must be at least 40×20\./);
  assert.equal(below(main).filter((e) => e.tag === 'li').length, 2, 'the list as it was');
});

test('a file that is no preset says so', async () => {
  const previews = [];
  const { ctx, main, byId } = await load(importDevice([], previews));
  await ctx.presetsPage();
  await importFile(main, '{"foo": 1}');
  assert.equal(text(byId.toast), 'That file holds no preset.');
  await importFile(main, 'not json');
  assert.equal(text(byId.toast), 'That file is not JSON.');
  assert.equal(previews.length, 0, 'nothing asked of the device');
});

test('Import at 16 presets says so', async () => {
  const doc = { schema: 1, active: 'p0', presets: Array.from({ length: 16 }, (_, i) => preset(`p${i}`, `P${i}`, true)),
                cycle: { enabled: false, interval_s: 60 }, schedule: { enabled: false, entries: [] } };
  const { ctx, main, byId } = await load({ ...presetDevice([]), 'GET /api/presets': () => reply(200, doc) });
  await ctx.presetsPage();
  await importFile(main, EXPORTED);
  assert.equal(text(byId.toast), '16 presets at most');
});

test('a bare preset without slots or a tree imports as an empty one, and the page carries on', async () => {
  const saved = [], previews = [];
  const { ctx, main, byId } = await load({ ...importDevice(saved, previews), 'GET /api/layouts': () => reply(200, SPLIT_CATALOGUE) });
  await ctx.presetsPage();
  await importFile(main, JSON.stringify({ name: 'Bare split', layout: 'split' }));
  await importFile(main, JSON.stringify({ name: 'Bare classic', layout: 'classic', split: { field: 'env.temp' } }));
  assert.match(text(byId.toast), /Bare classic imported/);
  assert.deepEqual(cellLabels(main), [], 'the selected one, Bare classic, has slots, not a tree');
  await buttonNamed(main, 'Save').click();
  await settle();
  const [split, classic] = saved.at(-1).presets.slice(2);
  assert.deepEqual([split.name, split.split, split.slots], ['Bare split', {}, undefined]);
  assert.deepEqual([classic.name, classic.slots, classic.split], ['Bare classic', {}, undefined]);
});

/* ---- M7 (D44): the PC page, Show as, the PC's readings in the editor ---- */

const PC_SETTINGS = { schema: 1, display: { update_min: 1, lpm_hz: 1 },
                      pc: { enabled: false, host: '', port: 47123, interval_ms: 1000, auto_always: true, preset: 'pc',
                            keys: { token: false } } };
const PC_PRESETS = { schema: 1, active: 'home', presets: [preset('home', 'Home', true), { ...preset('pc', 'PC', false),
                     layout: 'pc' }], cycle: { enabled: false, interval_s: 60 }, schedule: { enabled: false, entries: [] } };
const PC_STATE = { enabled: false, session: false, connected: false, demo: false, set_always: false, name: '',
                   hwinfo: 'unknown', preset: '', since: 0, age_ms: 0, trouble: '', catalog: [],
                   step: { at: 0, result: 'not run', detail: '' }, test: { at: 0, result: 'not run', detail: '' },
                   testing: false };

function pcDevice(patches, settings = PC_SETTINGS, states = [PC_STATE], extra = {}) {
  let n = 0;
  return {
    'GET /api/settings': () => reply(200, settings),
    'GET /api/presets': () => reply(200, PC_PRESETS),
    'GET /api/pc': () => reply(200, states[Math.min(n++, states.length - 1)]),
    'PATCH /api/settings': (init) => { patches.push(JSON.parse(init.body)); return reply(200, settings); },
    ...extra,
  };
}

test('the PC page saves the address, the port, the interval and what a session switches', async () => {
  const patches = [];
  const { ctx, main } = await load(pcDevice(patches));
  await ctx.pcPage();
  checkNamed(main, 'On').checked = true;
  await type(inputNamed(main, 'Address'), ' 192.168.1.20 ');
  await type(inputNamed(main, 'Port'), '47200');
  await type(inputNamed(main, 'A reading every (ms)'), '2000');
  checkNamed(main, 'Switch to Always on').checked = false;
  await change(control(main, 'Show preset'), '');
  await buttonNamed(main, 'Save').click();
  assert.deepEqual(patches.at(-1), { pc: { enabled: true, host: '192.168.1.20', port: 47200, interval_ms: 2000,
                                           auto_always: false, preset: '' } });
  assert.deepEqual(options(control(main, 'Show preset')), ['', 'home', 'pc']); /* none, or any preset */
});

test('the PC\'s token is write-only: the page says whether one is set and sends only what you type', async () => {
  const patches = [];
  const settings = { ...PC_SETTINGS, pc: { ...PC_SETTINGS.pc, keys: { token: true } } };
  const { ctx, main } = await load(pcDevice(patches, settings));
  await ctx.pcPage();
  const token = inputNamed(main, 'Token');
  assert.equal(token.attrs.type, 'password');
  assert.match(text(main), /A key is set/);
  await buttonNamed(main, 'Save').click();
  assert.equal(patches.at(-1).pc.token, undefined); /* nothing typed: it stays */
  await type(token, 'ABCDE-FGHIJ-KLMNO-PQRST-UVWXY-Z');
  await buttonNamed(main, 'Save').click();
  assert.equal(patches.at(-1).pc.token, 'ABCDE-FGHIJ-KLMNO-PQRST-UVWXY-Z'); /* as typed (spec §12a.1) */
});

test('an interval shorter than the panel\'s frame time shows a warning', async () => {
  const { ctx, main } = await load(pcDevice([]));
  await ctx.pcPage();
  const warning = below(main).find((e) => /frame time/.test(e.textContent));
  assert.ok(warning, 'the warning is there');
  assert.equal(warning.hidden, true); /* 1 s at 1 Hz */
  await type(inputNamed(main, 'A reading every (ms)'), '500');
  assert.equal(warning.hidden, false);
  assert.match(warning.textContent, /1 s at 1 Hz/);
  const fast = { ...PC_SETTINGS, display: { lpm_hz: 2 } }; /* 500 ms at 2 Hz */
  const page = await load(pcDevice([], fast));
  await page.ctx.pcPage();
  await type(inputNamed(page.main, 'A reading every (ms)'), '500');
  assert.equal(below(page.main).find((e) => /frame time/.test(e.textContent)).hidden, true);
});

test('Test asks the PC at once and says what came back', async () => {
  const found = { ...PC_STATE, session: true, connected: true, name: 'DESKTOP-PC', hwinfo: 'ok',
                  test: { at: 1800000000, result: 'ok', detail: '' } };
  const tested = [];
  const { ctx, main } = await load(pcDevice([], PC_SETTINGS, [PC_STATE, PC_STATE, found], {
    'POST /api/pc/test': () => { tested.push(true); return reply(202, { started: true }); },
  }));
  ctx.setTimeout = (fn) => { fn(); return 0; }; /* sleep() returns at once */
  await ctx.pcPage();
  await buttonNamed(main, 'Test').click();
  await settle();
  assert.equal(tested.length, 1);
  assert.match(text(main), /Found DESKTOP-PC\./);
  assert.match(text(main), /HWiNFO\s*running/);
  const refused = { ...PC_STATE, test: { at: 1800000000, result: 'failed', detail: 'wrong token' } };
  const page = await load(pcDevice([], PC_SETTINGS, [PC_STATE, refused], {
    'POST /api/pc/test': () => reply(202, { started: true }),
  }));
  page.ctx.setTimeout = (fn) => { fn(); return 0; };
  await page.ctx.pcPage();
  await buttonNamed(page.main, 'Test').click();
  await settle();
  assert.match(text(page.main), /Not found: wrong token\./);
});

test('the PC page shows the session and the readings it knows', async () => {
  const state = { ...PC_STATE, session: true, connected: true, name: 'DESKTOP-PC', hwinfo: 'stale', age_ms: 400,
                  set_always: true, catalog: [{ id: 'cpu_load', label: 'CPU load', unit: '%' },
                                              { id: 'ram_used', label: 'RAM', unit: 'GB' }] };
  const { ctx, main } = await load(pcDevice([], PC_SETTINGS, [state]));
  await ctx.pcPage();
  const all = text(main);
  assert.match(all, /Session\s*running/);
  assert.match(all, /HWiNFO\s*not updating/);
  assert.match(all, /400 ms ago/);
  assert.match(all, /Always on, until the session ends/);
  assert.match(all, /Readings \(2\)/);
  assert.match(all, /CPU load pc\.cpu_load · %/);
});

/* The device's rules for the visuals (GET /api/layouts, ui_catalog.c). */
const VISUALS = { visuals: { chart: { min_w: 80, min_h: 40 }, bar: { min_w: 60, min_h: 16 },
                             ring: { min_w: 40, min_h: 40 }, gauge: { min_w: 60, min_h: 40 } },
                  spans: { min_s: 10, values_max_s: 3600, hours_min_s: 7200, max_s: 86400 } };
const SHOW_FIELDS = { fields: [{ id: 'time.clock', kind: 'time', label: 'Time', value: '12:15' },
                               { id: 'env.temp', kind: 'number', label: 'Temperature', value: '23.7 °C', numeric: true },
                               { id: 'env.hum', kind: 'number', label: 'Humidity', value: '45 %', numeric: true,
                                 min: 0, max: 100 },
                               { id: 'pc.cpu_load', kind: 'number', label: 'CPU load', value: '55 %', numeric: true,
                                 min: 0, max: 100, group: 'pc' }] };

function showDevice(saved, slots, tree) {
  const catalogue = { ...SPLIT_CATALOGUE, ...VISUALS, layouts: [{ id: 'classic', slots }, { id: 'split', slots: [] }] };
  const home = tree ? { id: 'home', name: 'Home', layout: 'split', in_cycle: true, split: tree, options: {} }
                    : { id: 'home', name: 'Home', layout: 'classic', in_cycle: true, slots: { s1: 'env.temp' },
                        options: {} };
  const doc = { schema: 1, active: 'home', presets: [home], cycle: { enabled: false, interval_s: 60 },
                schedule: { enabled: false, entries: [] } };
  return {
    'GET /api/layouts': () => reply(200, catalogue),
    'GET /api/presets': () => reply(200, JSON.parse(JSON.stringify(doc))),
    'GET /api/fields': () => reply(200, SHOW_FIELDS),
    'POST /api/preview.bmp': () => reply(200, 'BM', 'image/bmp'),
    'PUT /api/presets': (init) => { saved.push(JSON.parse(init.body)); return reply(200, JSON.parse(init.body)); },
  };
}
const BIG = [{ id: 's1', x: 0, y: 172, w: 200, h: 128, size: 'S', kinds: ['number', 'time'] }];

test('a number offers Show as, with only the visuals that fit its slot', async () => {
  const { ctx, main } = await load(showDevice([], BIG));
  await ctx.presetsPage();
  assert.deepEqual(options(control(main, 'Show as')), ['', 'chart', 'bar', 'ring', 'gauge']);
  const small = [{ id: 's1', x: 0, y: 172, w: 70, h: 30, size: 'XS', kinds: ['number', 'time'] }];
  const page = await load(showDevice([], small));
  await page.ctx.presetsPage();
  assert.deepEqual(options(control(page.main, 'Show as')), ['', 'bar']); /* 70×30: a bar alone */
});

test('a chart is saved in the preset\'s visuals with its span, bounds and numbers', async () => {
  const saved = [];
  const { ctx, main } = await load(showDevice(saved, BIG));
  await ctx.presetsPage();
  await change(control(main, 'Show as'), 'chart');
  await change(control(main, 'Span'), '7200');
  await type(inputNamed(main, 'Minimum'), 'auto');
  await type(inputNamed(main, 'Maximum'), '30');
  checkNamed(main, 'Numbers over the chart').checked = false;
  await Promise.all(checkNamed(main, 'Numbers over the chart').listeners.change.map((fn) => fn({ target: { checked: false } })));
  await buttonNamed(main, 'Save').click();
  await settle();
  assert.deepEqual(saved.at(-1).presets[0].visuals, { s1: { as: 'chart', span_s: 7200, numbers: false, min: 'auto',
                                                           max: 30 } });
});

test('a field\'s own range shows where a bound is left empty', async () => {
  const { ctx, main } = await load(showDevice([], BIG));
  await ctx.presetsPage();
  const select = below(main).find((e) => e.tag === 'select' && options(e).includes('env.hum'));
  await change(select, 'env.hum');
  await change(control(main, 'Show as'), 'gauge');
  assert.equal(inputNamed(main, 'Minimum').attrs.placeholder, '0');
  assert.equal(inputNamed(main, 'Maximum').attrs.placeholder, '100');
  await change(select, 'env.temp'); /* no range of its own: the page says what empty means */
  await change(control(main, 'Show as'), 'bar');
  assert.match(text(main), /no range of its own/);
});

test('a field that isn\'t a number takes its slot\'s visual away', async () => {
  const saved = [];
  const { ctx, main } = await load(showDevice(saved, BIG));
  await ctx.presetsPage();
  await change(control(main, 'Show as'), 'ring');
  const select = below(main).find((e) => e.tag === 'select' && options(e).includes('time.clock'));
  await change(select, 'time.clock');
  assert.ok(!below(main).some((e) => e.tag === 'label' && text(e) === 'Show as'), 'no Show as for a time');
  await buttonNamed(main, 'Save').click();
  await settle();
  assert.equal(saved.at(-1).presets[0].visuals, undefined);
});

test('a cell\'s visual goes with its field on Split, and stays out where it has no room', async () => {
  const saved = [];
  const { ctx, main } = await load(showDevice(saved, BIG, { field: 'env.temp', show: { as: 'chart', span_s: 60,
                                                                                   numbers: true } }));
  await ctx.presetsPage();
  await buttonNamed(main, 'Split into rows').click(); /* 400×139: the chart still fits */
  let p = await savedTree(main, saved);
  assert.deepEqual(p.split.a, { field: 'env.temp', show: { as: 'chart', span_s: 60, numbers: true } });
  const page = await load(showDevice(saved, BIG, { field: 'env.temp', show: { as: 'gauge' } }));
  await page.ctx.presetsPage();
  const ratio = { split: 'columns', ratio: '1/2', line: true, a: { field: 'env.temp', show: { as: 'gauge' } }, b: {} };
  const narrow = await load(showDevice(saved, BIG, ratio));
  await narrow.ctx.presetsPage();
  await change(ratioSelects(narrow.main)[0], '1/4'); /* 100 px: a gauge's 60 px still fit */
  p = await savedTree(narrow.main, saved);
  assert.deepEqual(p.split.a.show, { as: 'gauge' });
});

test('the field lists group the PC\'s readings', async () => {
  const { ctx, main } = await load(showDevice([], BIG));
  await ctx.presetsPage();
  const groups = below(main).filter((e) => e.tag === 'optgroup').map((g) => g.attrs.label);
  assert.ok(groups.includes('PC'), groups.join());
  assert.ok(below(main).filter((e) => e.tag === 'option').map(text).includes('CPU load — 55 %'));
});

test('the field lists group the MQTT fields, and an MQTT number offers Show as (M8)', async () => {
  const device = showDevice([], BIG);
  const fields = JSON.parse(JSON.stringify(SHOW_FIELDS));
  fields.fields.push({ id: 'mqtt.outdoor', kind: 'number', label: 'Outside', value: '21.5 °C', state: 'fresh',
                       numeric: true, group: 'mqtt' },
                     { id: 'mqtt.door', kind: 'text', label: 'Front door', value: 'Closed', state: 'fresh',
                       group: 'mqtt' });
  device['GET /api/fields'] = () => reply(200, fields);
  const { ctx, main } = await load(device);
  await ctx.presetsPage();
  const groups = below(main).filter((e) => e.tag === 'optgroup');
  const mqtt = groups.find((g) => g.attrs.label === 'MQTT');
  assert.ok(mqtt, groups.map((g) => g.attrs.label).join());
  assert.ok(below(mqtt).filter((e) => e.tag === 'option').map(text).includes('Outside — 21.5 °C'));
  const select = below(main).find((e) => e.tag === 'select'
    && below(e).some((o) => o.tag === 'option' && o.value === 'mqtt.outdoor')); /* inside its group */
  await change(select, 'mqtt.outdoor');
  assert.deepEqual(options(control(main, 'Show as')), ['', 'chart', 'bar', 'ring', 'gauge']);
});

test('the Sync page switches the PC step too', async () => {
  const patches = [];
  const settings = { ...STEP_SETTINGS, sync: { ...STEP_SETTINGS.sync, steps: ['weather', 'pc'] } };
  const { ctx, main } = await load({
    'GET /api/settings': () => reply(200, settings),
    'GET /api/status': () => reply(200, syncStatus({ mode: 'times', running: false })),
    'PATCH /api/settings': (init) => { patches.push(JSON.parse(init.body)); return reply(200, settings); },
  });
  await ctx.syncPage();
  const box = (name) => below(main).find((e) => e.tag === 'label' && text(e) === name).children[0];
  assert.equal(box('PC').checked, true);
  box('PC').checked = false;
  await buttonNamed(main, 'Save steps').click();
  assert.deepEqual(patches.at(-1), { sync: { steps: ['weather'] } });
});

test('a slot\'s PC reading the PC no longer sends stays, named, with its visual', async () => {
  const saved = [];
  const device = showDevice(saved, BIG);
  const doc = { schema: 1, active: 'home', presets: [{ id: 'home', name: 'Home', layout: 'classic', in_cycle: true,
                slots: { s1: 'pc.gone' }, visuals: { s1: { as: 'ring' } }, options: {} }],
                cycle: { enabled: false, interval_s: 60 }, schedule: { enabled: false, entries: [] } };
  device['GET /api/presets'] = () => reply(200, JSON.parse(JSON.stringify(doc)));
  const { ctx, main } = await load(device);
  await ctx.presetsPage();
  const select = below(main).find((e) => e.tag === 'select' && options(e).includes('pc.gone'));
  assert.ok(select, 'the slot still names it');
  assert.ok(select.children.some((o) => o instanceof FakeElement && o.value === 'pc.gone' && o.selected));
  assert.ok(below(main).filter((e) => e.tag === 'option').map(text).some((t) => /^pc\.gone \(not sent now\)$/.test(t)));
  assert.equal(control(main, 'Show as').value, 'ring');
  await buttonNamed(main, 'Save').click();
  await settle();
  assert.deepEqual(saved.at(-1).presets[0].visuals, { s1: { as: 'ring' } });
});

/* ---- MQTT and Home Assistant (spec §12, D32) ---- */

const MQTT_SETTINGS = { schema: 1, sync: { mode: 'times' },
                        mqtt: { enabled: true, host: 'ha.local', port: 1883, user: 'reflbo', discovery: true,
                                discovery_prefix: 'homeassistant' } };
const OUTSIDE = { key: 'outdoor_temp', label: 'Outside', kind: 'number', unit: '°C', precision: 1,
                  topic: 'ha/statestream/sensor/outdoor_temperature/state', json_path: null, ttl_s: 0 };
const mqttStatus = (mqtt) => ({ device: {}, time: { valid: true }, battery: {}, sensors: {}, preset: {},
                                sync: { mode: 'times', running: false }, wifi: { state: 'station' },
                                mqtt: { enabled: true, connected: false, keep: false, password_set: true, ...mqtt } });

function mqttDevice({ patches = [], puts = [], tests = [], status = () => mqttStatus({}), fields = [OUTSIDE] } = {}) {
  return {
    'GET /api/settings': () => reply(200, MQTT_SETTINGS),
    'GET /api/status': () => reply(200, status()),
    'GET /api/mqtt_fields': () => reply(200, { schema: 1, fields: JSON.parse(JSON.stringify(fields)) }),
    'GET /api/fields': () => reply(200, { fields: [{ id: 'mqtt.outdoor_temp', kind: 'number', label: 'Outside',
                                                     value: '12.5 °C', state: 'fresh' }] }),
    'PATCH /api/settings': (init) => { patches.push(JSON.parse(init.body)); return reply(200, MQTT_SETTINGS); },
    'PUT /api/mqtt_fields': (init) => { puts.push(JSON.parse(init.body)); return reply(200, JSON.parse(init.body)); },
    'POST /api/mqtt/test': () => { tests.push(true); return reply(202, { started: true }); },
  };
}

const mappings = (main) => below(main).filter((e) => e.className === 'mapping');

/* D48: HA's fields from its blueprint, listed with their places, read-only: they change in Home Assistant. */
const HA_LIST = { schema: 1, fields: [{ key: 'outside', topic: 'reflbo/reflbo-bb94/ha/outside', kind: 'number',
  label: 'Outside', unit: '°C', place: [{ preset: 'weather', slot: 's1', show: 'chart' }, { preset: 'home', cell: 2 }] }] };

test('the MQTT page lists the fields from Home Assistant, read-only', async () => {
  const device = mqttDevice();
  device['GET /api/mqtt_fields_ha'] = () => reply(200, JSON.parse(JSON.stringify(HA_LIST)));
  const { ctx, main } = await load(device);
  await ctx.mqttPage();
  const texts = below(main).map(text);
  assert.ok(texts.includes('From Home Assistant'), 'its card');
  assert.ok(texts.some((t) => t.includes('mqtt.outside') && t.includes('Outside')), texts.join(' | '));
  assert.ok(texts.some((t) => t.includes('weather s1 (chart)') && t.includes('home cell 2')), texts.join(' | '));
  assert.equal(mappings(main).length, 1, 'only the page\'s own field is editable');
});

test('the MQTT page shows no Home Assistant card without its list', async () => {
  const { ctx, main } = await load(mqttDevice()); /* a device without the route: an older image */
  await ctx.mqttPage();
  assert.ok(!below(main).map(text).includes('From Home Assistant'));
});

test('the MQTT page says what Home Assistant\'s last list left out, or why it was refused', async () => {
  const device = mqttDevice();
  device['GET /api/mqtt_fields_ha'] = () => reply(200, { schema: 1, fields: [],
    note: 'its last list was refused: field t: a cell is 1 to 24' });
  const { ctx, main } = await load(device);
  await ctx.mqttPage();
  const texts = below(main).map(text);
  assert.ok(texts.includes('From Home Assistant'), 'the card, though it has no fields');
  assert.ok(texts.some((t) => t === 'Home Assistant: its last list was refused: field t: a cell is 1 to 24.'), texts.join(' | '));
});

test('a slot Home Assistant places is read-only in the editor', async () => {
  const saved = [];
  const device = presetDevice(saved, (doc) => { doc.presets[1].slots.s1 = 'mqtt.outside'; }); /* the board put it there */
  device['GET /api/mqtt_fields_ha'] = () => reply(200, JSON.parse(JSON.stringify(HA_LIST)));
  const { ctx, main } = await load(device);
  await ctx.presetsPage(); /* Weather, the active one */
  const slotOf = (id) => below(main).find((e) => e.className === 'slot' && e.children.some((x) => x.tag === 'label'
    && text(x).startsWith(`${id} `)));
  const s1 = slotOf('s1'), main1 = slotOf('main');
  assert.ok(s1 && main1, 'the slots');
  assert.ok(below(s1).filter((e) => e.tag === 'select').every((e) => e.disabled), 'its field is HA\'s');
  assert.ok(below(s1).map(text).some((t) => t.includes('From Home Assistant')), 'the note');
  assert.ok(!below(main1).find((e) => e.tag === 'select').disabled, 'a slot HA doesn\'t place stays editable');
  const refused = presetDevice(saved); /* s1 still shows the page's field: the board left the place out */
  refused['GET /api/mqtt_fields_ha'] = () => reply(200, JSON.parse(JSON.stringify(HA_LIST)));
  const again = await load(refused);
  await again.ctx.presetsPage();
  const s1r = below(again.main).find((e) => e.className === 'slot' && text(e.children[0]).startsWith('s1 '));
  assert.ok(!below(s1r).find((e) => e.tag === 'select').disabled, 'a place the board refused stays editable');
});

test('a cell Home Assistant places is read-only, its neighbour not', async () => {
  const device = splitDevice([], { split: 'columns', ratio: '1/2', line: true, a: { field: 'env.temp' },
                                   b: { field: 'mqtt.outside' } }); /* HA's list: home cell 2 */
  device['GET /api/mqtt_fields_ha'] = () => reply(200, JSON.parse(JSON.stringify(HA_LIST)));
  const { ctx, main } = await load(device);
  await ctx.presetsPage();
  const cells = below(main).filter((e) => e.className === 'cell');
  const select = (c) => below(c).find((e) => e.tag === 'select');
  assert.equal(cells.length, 2);
  assert.ok(!select(cells[0]).disabled, 'cell 1 is the page\'s');
  assert.ok(select(cells[1]).disabled, 'cell 2 is HA\'s');
  assert.ok(below(cells[1]).map(text).some((t) => t.includes('From Home Assistant')), 'the note');
});

test('the MQTT page keeps the saved password unless one is typed', async () => {
  const patches = [];
  const { ctx, main } = await load(mqttDevice({ patches }));
  await ctx.mqttPage();
  control(main, 'Host').value = 'mqtt.lan';
  await buttonNamed(main, 'Save broker').click();
  assert.deepEqual(patches.at(-1), { mqtt: { enabled: true, host: 'mqtt.lan', port: 1883, user: 'reflbo',
                                             discovery: true, discovery_prefix: 'homeassistant' } });
  control(main, 'Password').value = 'n3w-secret';
  await buttonNamed(main, 'Save broker').click();
  assert.equal(patches.at(-1).mqtt.password, 'n3w-secret');
  assert.equal(control(main, 'Password').value, '', 'the field empties once saved');
});

test('the MQTT page takes a password manager\'s 64 characters, up to 127 bytes', async () => {
  const patches = [];
  const { ctx, main } = await load(mqttDevice({ patches }));
  await ctx.mqttPage();
  control(main, 'Password').value = 'x'.repeat(64);
  await buttonNamed(main, 'Save broker').click();
  assert.equal(patches.at(-1).mqtt.password, 'x'.repeat(64));
  const sent = patches.length;
  control(main, 'Password').value = 'x'.repeat(128);
  await buttonNamed(main, 'Save broker').click();
  assert.equal(patches.length, sent, 'refused before sending');
  assert.ok(below(main).map(text).some((t) => t.includes('Password: up to 127 bytes.')));
});

test('the MQTT page can forget the saved password', async () => {
  const patches = [];
  const { ctx, main } = await load(mqttDevice({ patches }));
  await ctx.mqttPage();
  below(main).find((e) => e.tag === 'input' && e.attrs.name === 'forget').checked = true;
  await buttonNamed(main, 'Save broker').click();
  assert.equal(patches.at(-1).mqtt.password, null);
});

test('the MQTT page checks the broker before it saves', async () => {
  const patches = [];
  const { ctx, main } = await load(mqttDevice({ patches }));
  await ctx.mqttPage();
  for (const [label, value, error] of [['Host', '', /needs the broker's host/], ['Host', 'mqtt://ha.local', /Host: /],
                                       ['Host', 'my_broker', /Host: /], ['Host', '192.168.1.10:1883', /Host: /],
                                       ['User', 'u'.repeat(64), /User: /], ['User', 'tab\there', /User: /],
                                       ['Port', '70000', /Port: 1 to 65535/], ['Discovery prefix', 'ha/', /Discovery prefix/]]) {
    const el = control(main, label), before = el.value;
    el.value = value;
    await buttonNamed(main, 'Save broker').click();
    assert.match(text(main), error);
    el.value = before;
  }
  assert.equal(patches.length, 0);
});

test('Test connection follows the test to its result', async () => {
  let polls = 0;
  const tests = [];
  const status = () => mqttStatus({ test: ++polls < 3 ? { running: true }
    : { running: false, ok: false, detail: 'no broker' } });
  const { ctx, main } = await load(mqttDevice({ tests, status }));
  ctx.setTimeout = (fn) => { fn(); return 0; }; /* sleep() returns at once */
  await ctx.mqttPage();
  await buttonNamed(main, 'Test connection').click();
  await settle();
  assert.equal(tests.length, 1);
  assert.match(text(main), /It couldn't connect: no broker/);
});

test('Test connection says why the device refused it', async () => {
  const routes = mqttDevice();
  routes['POST /api/mqtt/test'] = () => reply(409, { error: 'the device is on its own network only' });
  const { ctx, main } = await load(routes);
  await ctx.mqttPage();
  await buttonNamed(main, 'Test connection').click();
  await settle();
  assert.match(text(main), /The device is on its own network only\./);
});

test('the MQTT page shows each field with its last value, and what publishers must do', async () => {
  const { ctx, main } = await load(mqttDevice());
  await ctx.mqttPage();
  assert.equal(mappings(main).length, 1);
  assert.match(text(mappings(main)[0]), /12\.5 °C/);
  assert.match(text(main), /retain/);
});

test('a new field is saved with the others', async () => {
  const puts = [];
  const { ctx, main } = await load(mqttDevice({ puts }));
  await ctx.mqttPage();
  await buttonNamed(main, 'Add a field').click();
  const row = mappings(main)[1];
  control(row, 'Key').value = 'co2';
  control(row, 'Label').value = 'CO2';
  control(row, 'Unit').value = 'ppm';
  control(row, 'Decimals').value = '0';
  control(row, 'Topic').value = 'zigbee2mqtt/living_room';
  control(row, 'JSON path').value = 'co2';
  await buttonNamed(main, 'Save fields').click();
  assert.deepEqual(puts.at(-1), { schema: 1, fields: [OUTSIDE, { key: 'co2', label: 'CO2', kind: 'number', unit: 'ppm',
                                                                precision: 0, topic: 'zigbee2mqtt/living_room',
                                                                json_path: 'co2', ttl_s: 0 }] });
});

/* D40: a text's states as words, a time as the clock shows times. */
const DOOR = { key: 'front_door', label: 'Door', kind: 'text', unit: '', precision: null,
               topic: 'ha/statestream/binary_sensor/front_door/state', json_path: null, ttl_s: 0, states: { on: 'Open' } };
const stateRows = (row) => below(row).filter((e) => e.className === 'row state');

test('a text field turns its states into words, and the common pairs fill them in (D40)', async () => {
  const puts = [];
  const { ctx, main } = await load(mqttDevice({ puts, fields: [DOOR] }));
  await ctx.mqttPage();
  const row = mappings(main)[0];
  assert.equal(control(stateRows(row)[0], 'Shown as').value, 'Open');
  assert.ok(hiddenAbove(main, control(row, 'Unit')), 'a text has no unit');
  await buttonNamed(row, 'Open / Closed').click();
  await buttonNamed(main, 'Save fields').click();
  assert.deepEqual(puts.at(-1).fields[0].states, { on: 'Open', off: 'Closed' });
  await buttonNamed(row, 'Home / Away').click();
  await buttonNamed(main, 'Save fields').click();
  assert.deepEqual(puts.at(-1).fields[0].states, { home: 'Home', not_home: 'Away' });
});

test('a state label is added by hand and checked as the device checks it (D40)', async () => {
  const puts = [];
  const { ctx, main } = await load(mqttDevice({ puts, fields: [DOOR] }));
  await ctx.mqttPage();
  const row = mappings(main)[0];
  await buttonNamed(row, 'Add a state').click();
  const added = stateRows(row)[1];
  control(added, 'State').value = 'off';
  control(added, 'Shown as').value = 'Closed';
  await buttonNamed(main, 'Save fields').click();
  assert.deepEqual(puts.at(-1).fields[0].states, { on: 'Open', off: 'Closed' });
  for (const [state, label, error] of [['zapnuto ✓', 'On', /a state is 1 to 23 plain characters/],
                                       ['on', 'Closed', /the state on twice/], ['off', '', /a label for the state off/],
                                       ['off', 'Zavřeno, dveře do zahrady', /a label of up to 23 bytes/]]) {
    control(added, 'State').value = state;
    control(added, 'Shown as').value = label;
    await buttonNamed(main, 'Save fields').click();
    assert.match(text(main), error);
  }
  assert.equal(puts.length, 1);
  for (let i = 0; i < 10; i++) await buttonNamed(row, 'Add a state').click();
  assert.equal(stateRows(row).length, 8);
});

test('a topic may have diacritics, and Zigbee2MQTT\'s true and false take words too (D40)', async () => {
  const puts = [];
  const { ctx, main } = await load(mqttDevice({ puts, fields: [DOOR] }));
  await ctx.mqttPage();
  const row = mappings(main)[0];
  control(row, 'Topic').value = 'zigbee2mqtt/obývák';
  control(row, 'JSON path').value = 'contact';
  await buttonNamed(row, 'Closed / Open (true / false)').click();
  await buttonNamed(main, 'Save fields').click();
  assert.equal(puts.at(-1).fields[0].topic, 'zigbee2mqtt/obývák');
  assert.deepEqual(puts.at(-1).fields[0].states, { true: 'Closed', false: 'Open' });
  assert.match(text(main), /true or false/);
  control(row, 'Topic').value = 'a"b';
  await buttonNamed(main, 'Save fields').click();
  assert.match(text(main), /a topic of 1 to 127 bytes/);
  assert.equal(puts.length, 1);
});

test('the time kind is offered, without a unit, decimals or states (D40)', async () => {
  const puts = [];
  const { ctx, main } = await load(mqttDevice({ puts }));
  await ctx.mqttPage();
  await buttonNamed(main, 'Add a field').click();
  const row = mappings(main)[1];
  assert.match(text(row), /a date sensor's date shows as a date/);
  control(row, 'Key').value = 'next_alarm';
  control(row, 'Label').value = 'Alarm';
  control(row, 'Topic').value = 'ha/statestream/sensor/phone_next_alarm/state';
  control(row, 'Unit').value = 'ms';
  await type(control(row, 'Kind'), 'time');
  assert.ok(hiddenAbove(main, control(row, 'Unit')));
  assert.ok(hiddenAbove(main, buttonNamed(row, 'Add a state')));
  await buttonNamed(main, 'Save fields').click();
  assert.deepEqual(puts.at(-1).fields[1], { key: 'next_alarm', label: 'Alarm', kind: 'time', unit: '', precision: null,
                                           topic: 'ha/statestream/sensor/phone_next_alarm/state', json_path: null,
                                           ttl_s: 0 });
});

test('the MQTT page refuses a key that is taken or malformed, and a topic with a wildcard', async () => {
  const puts = [];
  const { ctx, main } = await load(mqttDevice({ puts }));
  await ctx.mqttPage();
  await buttonNamed(main, 'Add a field').click();
  const row = mappings(main)[1];
  control(row, 'Topic').value = 't';
  for (const [key, error] of [['outdoor_temp', /Two fields have the key outdoor_temp/], ['CO2', /a–z, 0–9 and _/],
                              ['', /a–z, 0–9 and _/]]) {
    control(row, 'Key').value = key;
    await buttonNamed(main, 'Save fields').click();
    assert.match(text(main), error);
  }
  control(row, 'Key').value = 'ok';
  control(row, 'Topic').value = 'zigbee2mqtt/#';
  await buttonNamed(main, 'Save fields').click();
  assert.match(text(main), /without \+ or #/);
  assert.equal(puts.length, 0);
});

test('Remove takes a field out of the mappings', async () => {
  const puts = [];
  const { ctx, main } = await load(mqttDevice({ puts }));
  await ctx.mqttPage();
  await buttonNamed(mappings(main)[0], 'Remove').click();
  await buttonNamed(main, 'Save fields').click();
  assert.deepEqual(puts.at(-1), { schema: 1, fields: [] });
});

test('a time to live the page has no option for is kept', async () => {
  const puts = [];
  const { ctx, main } = await load(mqttDevice({ puts, fields: [{ ...OUTSIDE, ttl_s: 5400 }] }));
  await ctx.mqttPage();
  assert.ok(options(control(mappings(main)[0], 'Stale after')).includes('5400'));
  await buttonNamed(main, 'Save fields').click();
  assert.equal(puts.at(-1).fields[0].ttl_s, 5400);
});

test('a sync whose only failure is the MQTT session is done, and says which step failed (D32)', async () => {
  let polls = 0;
  const done = { mode: 'times', running: false, last: { at: 1790859600, ok: true, failed: 'mqtt', detail: 'no broker',
                 steps: { wifi: 'ok', time: 'ok', weather: 'ok', air: 'ok', radar: 'ok', solar: 'ok', energy: 'skipped',
                          mqtt: 'failed' } } };
  const { ctx, main } = await load({
    'GET /api/settings': () => reply(200, SYNC_SETTINGS),
    'GET /api/status': () => reply(200, syncStatus(++polls < 3 ? { mode: 'times', running: true, step: 'mqtt' } : done)),
    'POST /api/sync': () => reply(202, { started: true }),
  });
  ctx.setTimeout = (fn) => { fn(); return 0; };
  await ctx.syncPage();
  await buttonNamed(main, 'Sync now').click();
  await settle();
  assert.doesNotMatch(text(main), /The sync failed/);
  assert.match(text(main), /Synced; the MQTT session failed, see above\./);
});
