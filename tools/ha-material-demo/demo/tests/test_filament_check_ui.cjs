const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');
const vm = require('node:vm');

const checkId = 'c0c48aa6-4f15-4210-85ba-4ecacdb31fdf';
const expectedRoll = 'cd79fb48-efcb-4bfc-904a-a2c01fa0b610';
const otherRoll = 'f7d15c2a-a029-4b4b-94f5-ffcb75361ac0';
const endpoint = 'quack_materials/filament_check/' + checkId;
const origin = 'http://homeassistant.local:8123';
const prints = '/dashboard-filament/prints?filament_check=' + checkId;
const rolls = '/dashboard-filament/rolls?spool=';

function dashboard(viewPath = prints) {
  const reads = [], writes = [], assigned = [], scheduled = new Set(), stored = new Map();
  const control = {};
  const location = {href: origin + viewPath};
  const ctx = {
    URL, location, window: {history: {replaceState(_state, _title, url) { location.href = origin + url; }}},
    HTMLElement: class {}, customElements: {define() {}},
    setInterval(callback) { scheduled.add(callback); return callback; },
    clearInterval(callback) { scheduled.delete(callback); },
    sessionStorage: {
      getItem: key => stored.get(key), setItem: (key, value) => stored.set(key, value),
      removeItem: key => stored.delete(key),
    },
  };
  vm.runInNewContext(fs.readFileSync(path.join(__dirname, '../custom_components/quack_materials/inventory.js'), 'utf8') +
    ';globalThis.Card=QuackInventoryCard;', ctx);
  const status = {id: checkId, expected: 'PLA · Weiß <Etikett>', slot: 'EXT', layer: 7, test: false, status: 'waiting', scanned: null};
  function card(view, user = 'ha-user') {
    const item = Object.create(ctx.Card.prototype);
    item.view = view;
    item.data = {};
    item.render = () => {};
    item.isConnected = true;
    item.assignRoll = uuid => assigned.push(uuid);
    item.shadowRoot = {querySelector: () => ({})};
    item._hass = {user: {id: user}, async callApi(method, apiPath, body) {
      assert.equal(apiPath, endpoint);
      if (method === 'GET') {
        reads.push(apiPath);
        await control.readBarrier;
      }
      else {
        writes.push({...body});
        if (body.spool_uuid && body.spool_uuid === control.unknown) {
          throw Object.assign(Error('Diese Rolle ist in HA unbekannt.'), {status: 404});
        }
        if (body.spool_uuid && status.status !== 'expired') {
          status.status = body.spool_uuid === expectedRoll ? 'match' : 'wrong';
          status.scanned = status.status === 'match' ? status.expected : 'PETG · Schwarz';
        }
      }
      return {...status};
    }};
    item.sheet = (title, html) => {
      item.editing = true;
      const controls = new Map();
      item.overlay = {title, html, querySelector(selector) {
        if (!controls.has(selector)) controls.set(selector, {});
        return controls.get(selector);
      }, remove() { item.overlay = null; }};
      return item.overlay;
    };
    return item;
  }
  return {location, card, status, reads, writes, assigned, scheduled, control};
}

test('notification opens a voluntary check and polling shows the NFC match', async () => {
  const fixture = dashboard();
  const card = fixture.card('prints');
  await card.processQrIntent();
  assert.deepEqual(fixture.writes, [{arm: true}]);
  assert.match(card.overlay.html, /optional/);
  assert.match(card.overlay.html, /<div data-filament-manual hidden>\s*<form><label>Rollen-UUID oder QR-Link<input/);
  assert.equal(card.overlay.querySelector('[data-filament-manual]').hidden, false);
  assert.equal(card.overlay.querySelector('[data-filament-expected]').textContent, fixture.status.expected);
  assert.match(card.overlay.querySelector('[data-filament-target]').textContent, /EXT.*7/);
  await card.processQrIntent();
  assert.equal(fixture.writes.length, 1, 'rerender must not arm again');
  fixture.status.status = 'match';
  fixture.status.scanned = fixture.status.expected;
  const [poll] = fixture.scheduled;
  await poll();
  assert.deepEqual(fixture.reads, [endpoint]);
  assert.match(card.overlay.querySelector('[data-filament-status]').textContent, /stimmt überein/);
  assert.equal(fixture.scheduled.size, 0);
  assert.deepEqual(fixture.assigned, []);
});

test('an active check consumes a QR route and an incorrect roll can be retried', async () => {
  const fixture = dashboard();
  await fixture.card('prints').processQrIntent();
  fixture.location.href = origin + rolls + otherRoll;
  const card = fixture.card('rolls');
  await card.processQrIntent();
  assert.deepEqual(fixture.writes, [{arm: true}, {spool_uuid: otherRoll}]);
  assert.match(card.overlay.querySelector('[data-filament-status]').textContent, /Falsche Rolle/);
  assert.equal(card.overlay.querySelector('[data-filament-scanned]').textContent, 'Gescannt: PETG · Schwarz');
  assert.deepEqual(fixture.assigned, []);
  assert.equal(new URL(fixture.location.href).searchParams.has('spool'), false);

  card.overlay.querySelector('[name=spool]').value = origin + rolls + expectedRoll;
  await card.overlay.querySelector('form').onsubmit({preventDefault() {}});
  assert.deepEqual(fixture.writes.at(-1), {spool_uuid: expectedRoll});
  assert.match(card.overlay.querySelector('[data-filament-status]').textContent, /stimmt überein/);

  fixture.location.href = origin + rolls + expectedRoll;
  await fixture.card('rolls').processQrIntent();
  assert.deepEqual(fixture.assigned, [expectedRoll]);
});

test('expired, closed and other-account checks preserve ordinary QR assignment', async () => {
  const fixture = dashboard();
  const pending = fixture.card('prints');
  await pending.processQrIntent();
  fixture.location.href = origin + rolls + expectedRoll;
  await fixture.card('rolls', 'other-user').processQrIntent();
  assert.deepEqual(fixture.assigned, [expectedRoll]);
  assert.deepEqual(fixture.reads, []);

  fixture.location.href = origin + prints;
  await pending.overlay.querySelector('[data-close]').onclick();
  assert.equal(new URL(fixture.location.href).searchParams.has('filament_check'), false);
  assert.deepEqual(fixture.writes.at(-1), {close: true});
  assert.equal(fixture.scheduled.size, 0);
  fixture.location.href = origin + rolls + expectedRoll;
  await fixture.card('rolls').processQrIntent();
  assert.deepEqual(fixture.assigned, [expectedRoll, expectedRoll]);

  fixture.location.href = origin + prints;
  await fixture.card('prints').processQrIntent();
  fixture.status.status = 'expired';
  fixture.location.href = origin + rolls + expectedRoll;
  await fixture.card('rolls').processQrIntent();
  assert.deepEqual(fixture.assigned, [expectedRoll, expectedRoll, expectedRoll]);
  assert.deepEqual(fixture.writes, [{arm: true}, {close: true}, {arm: true}]);
});

test('a manual scan waits for a status read and an unknown spool leaves the check active', async () => {
  const fixture = dashboard();
  const card = fixture.card('prints');
  await card.processQrIntent();
  fixture.control.unknown = otherRoll;
  let releaseRead;
  fixture.control.readBarrier = new Promise(resolve => { releaseRead = resolve; });
  const [poll] = fixture.scheduled;
  const read = poll();
  card.overlay.querySelector('[name=spool]').value = otherRoll;
  const form = card.overlay.querySelector('form');
  const submission = form.onsubmit({preventDefault() {}});
  assert.equal(fixture.writes.length, 1);
  releaseRead();
  await Promise.all([read, submission]);
  assert.deepEqual(fixture.writes.at(-1), {spool_uuid: otherRoll});
  assert.match(card.overlay.querySelector('.sheet-error').textContent, /unbekannt/);
  assert.equal(card.overlay.querySelector('[data-filament-manual]').hidden, false);
  assert.equal(fixture.scheduled.size, 1);

  card.overlay.querySelector('[name=spool]').value = expectedRoll;
  await form.onsubmit({preventDefault() {}});
  assert.match(card.overlay.querySelector('[data-filament-status]').textContent, /stimmt überein/);
});
