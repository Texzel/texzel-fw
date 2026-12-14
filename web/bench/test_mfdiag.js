// Run with: node web/bench/test_mfdiag.js
'use strict';
const test = require('node:test');
const assert = require('node:assert');
const M = require('./mfdiag.js');
const S = require('./schema.js');

function hdr(extra) {
  return Object.assign({ k: 'hdr', fmt: 1, mode: 'bench', fw: 'texzel-bench-0.1.0', model: 'Omi DK2', board: 'xiao_sense',
    mcu: 'nrf52840', encoder: 'opus', sim: false, clips: false, scale: 100, reset: 'power',
    caps: { board: 'xiao_sense', wifi: false } }, extra || {});
}

function goodRecords() {
  const recs = [hdr()];
  S.metrics.forEach(function (m) {
    if (m.kind === 'metric') {
      recs.push({ k: 'metric', name: m.name, u: m.unit, v: Math.max(m.min, Math.min(m.max, 5)) });
    } else {
      recs.push({ k: 'stat', name: m.name, u: m.unit, n: 10, min: 1, med: 2, p95: 3, max: 4, mean: 2.5 });
    }
  });
  recs.push({ k: 'done', ms: 1000, phases: 10, skipped: 0 });
  return recs;
}

function render(records) {
  const lines = records.map(M.dumps);
  return 'MFDIAG-BEGIN 1\n' + lines.map(function (l) { return l + '\n'; }).join('') +
    'MFDIAG-END crc=' + M.crcOfLines(lines) + ' lines=' + lines.length + '\n';
}

test('crc32 matches the zlib check value', () => {
  assert.strictEqual(M.crc32('123456789'), 'cbf43926');
});

test('numbers print by one rule', () => {
  assert.strictEqual(M.fmtNumber(100), '100');
  assert.strictEqual(M.fmtNumber(-71.2), '-71.2');
  assert.strictEqual(M.fmtNumber(0.0000001), '0');
  assert.strictEqual(M.fmtNumber(3120.5), '3120.5');
  assert.strictEqual(M.dumps({ a: 1.0, b: [true, null, 'x"y'] }), '{"a":1,"b":[true,null,"x\\"y"]}');
});

test('parseDump skips noise and progress lines and takes the last dump', () => {
  const first = render([hdr(), { k: 'note', text: 'old' }]);
  const second = render(goodRecords());
  const text = 'boot noise\n# progress 3\n' + first + '# NEED tone\n<inf> something\n' + second + 'tail\n';
  const d = M.parseDump(text);
  assert.ok(d.ok, d.errors.join());
  assert.strictEqual(d.records.length, goodRecords().length);
  assert.ok(d.warnings.some((w) => /2 dumps/.test(w)));
});

test('parseDump reports a bad crc as an error and a cut run as a warning', () => {
  const bad = render(goodRecords()).replace(/crc=[0-9a-f]{8}/, 'crc=00000000');
  const d = M.parseDump(bad);
  assert.strictEqual(d.crcOk, false);
  assert.ok(d.errors.length > 0);
  const noDone = goodRecords().slice(0, -1);
  const c = M.parseDump(render(noDone));
  assert.ok(c.ok);
  assert.ok(c.warnings.some((w) => /cut short/.test(w)));
  const cut = M.parseDump('MFDIAG-BEGIN 1\n' + M.dumps(hdr()) + '\n');
  assert.ok(cut.errors.length > 0);
});

test('check passes a good dump and catches each kind of bad one', () => {
  assert.deepStrictEqual(M.check(goodRecords()), []);
  const unknown = goodRecords(); unknown[1].extra = 1;
  assert.ok(M.check(unknown).some((p) => /unknown field 'extra'/.test(p.msg)));
  const range = goodRecords(); range[1].v = 99999999;
  assert.ok(M.check(range).some((p) => /outside|above/.test(p.msg)));
  const order = goodRecords();
  order.forEach((r) => { if (r.k === 'stat') { r.min = 9; } });
  assert.ok(M.check(order).some((p) => /out of order/.test(p.msg)));
  assert.ok(M.check(goodRecords().slice(1)).some((p) => /first record must be hdr/.test(p.msg)));
  const missing = goodRecords().filter((r) => r.name !== 'boot.ms');
  assert.ok(M.check(missing).some((p) => /required metric 'boot.ms'/.test(p.msg)));
  const skipped = goodRecords().map((r) => (r.name === 'boot.ms' ? { k: 'skip', name: 'boot.ms', why: 'none' } : r));
  assert.deepStrictEqual(M.check(skipped), []);
});

test('makeBundle strips identifiers and clips', () => {
  const recs = goodRecords();
  recs[0].caps.device_id = 'AABBCCDDEEFF0011';
  recs.splice(2, 0,
    { k: 'note', text: 'seen at AA:BB:CC:DD:EE:FF and 0123456789abcdef0123' },
    { k: 'skip', name: 'ble.mtu', why: 'peer 11:22:33:44:55:66' },
    { k: 'clip', b: 1, t: 5, why: 'onset', fmt: 'opus16', ms: 2000, b64: 'AAAA' });
  const text = M.makeBundle(recs, { tester: 'a'.repeat(32), created: '2026-11-23' });
  assert.ok(!/AABBCCDDEEFF|AA:BB|0123456789abcdef|11:22:33|b64|"k":"clip"|device_id/.test(text));
  assert.deepStrictEqual(M.verifyBundle(text), []);
  assert.deepStrictEqual(M.check(M.parseBundle(text).records.length ? [M.parseBundle(text).manifest].concat(M.parseBundle(text).records, [M.parseBundle(text).trailer]) : []), []);
});

test('keepClips keeps a clip only when the header allows it', () => {
  const clip = { k: 'clip', b: 1, t: 5, why: 'onset', fmt: 'opus16', ms: 2000, b64: 'AAAA' };
  const off = goodRecords(); off.splice(1, 0, clip);
  assert.ok(!/"clip"/.test(M.makeBundle(off, { tester: 'b'.repeat(32), created: '2026-11-23', keepClips: true })));
  const on = goodRecords(); on[0] = hdr({ clips: true }); on.splice(1, 0, clip);
  assert.ok(/"k":"clip".*"b64":"AAAA"/.test(M.makeBundle(on, { tester: 'b'.repeat(32), created: '2026-11-23', keepClips: true })));
  assert.ok(!/"clip"/.test(M.makeBundle(on, { tester: 'b'.repeat(32), created: '2026-11-23' })));
});

test('a damaged bundle is detected', () => {
  const text = M.makeBundle(goodRecords(), { tester: 'c'.repeat(32), created: '2026-11-23' });
  const broken = text.replace('"v":5', '"v":6');
  assert.ok(M.verifyBundle(broken).length > 0);
});

test('new tester ids are 32 hex and differ', () => {
  const a = M.newTesterId(), b = M.newTesterId();
  assert.match(a, /^[0-9a-f]{32}$/);
  assert.notStrictEqual(a, b);
});
