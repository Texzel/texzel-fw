// Page logic for the field diagnostics page. Needs brand.js, schema.js and mfdiag.js loaded first.
(function () {
  'use strict';

  var M = window.MFDIAG;
  var BASE = '7a1f%s-6d72-4969-9c3e-5b2d8f4a1c07';
  function uuid(slot) { return BASE.replace('%s', slot); }
  var SVC = uuid('0201'), CTRL = uuid('0202'), RESULTS = uuid('0203'), STREAM = uuid('0204');
  var TIME_EVERY_MS = 10000;

  function $(id) { return document.getElementById(id); }
  var enc = new TextEncoder();

  var state = {
    transport: null,        // 'usb' | 'ble' | null
    capture: '',            // everything inside the current dump markers, plus markers
    inDump: false,
    pending: '',            // partial line
    raw: '',                // raw text of the last complete dump
    records: null,          // records shown
    isBundleFile: false,
    port: null, writer: null, reader: null,
    device: null, ctrl: null, results: null, stream: null,
    connectMs: null, streamBytes: 0, streamStart: 0, streamLast: 0, streamTimer: null,
    timeTimer: null, audio: null, toneArmed: false
  };

  // ---- small helpers
  function el(tag, props, children) {
    var e = document.createElement(tag);
    Object.keys(props || {}).forEach(function (k) {
      if (k === 'text') { e.textContent = props[k]; } else if (k === 'class') { e.className = props[k]; } else { e.setAttribute(k, props[k]); }
    });
    (children || []).forEach(function (c) { e.appendChild(c); });
    return e;
  }

  function setStatus(text, cls) {
    var s = $('status');
    s.textContent = text;
    s.className = cls || '';
  }

  function logLine(text) {
    var box = $('log');
    var atEnd = box.scrollTop + box.clientHeight >= box.scrollHeight - 4;
    box.appendChild(document.createTextNode(text + '\n'));
    while (box.childNodes.length > 400) { box.removeChild(box.firstChild); }
    if (atEnd) { box.scrollTop = box.scrollHeight; }
  }

  function fmt(v, digits) {
    if (v === null || v === undefined) { return 'n/a'; }
    if (typeof v !== 'number') { return String(v); }
    if (Number.isInteger(v)) { return String(v); }
    return v.toFixed(digits === undefined ? 2 : digits).replace(/0+$/, '').replace(/\.$/, '');
  }

  // ---- feature detection
  function detect() {
    var missing = [];
    if (!('serial' in navigator)) { missing.push('Web Serial'); }
    if (!('bluetooth' in navigator)) { missing.push('Web Bluetooth'); }
    var s = $('support');
    if (!missing.length) { s.textContent = 'Web Serial and Web Bluetooth are available in this browser.'; }
    else {
      s.textContent = missing.join(' and ') + ' not available in this browser. Chrome and Edge on a computer have both; ' +
        'Chrome on Android has Bluetooth. You can still open a saved file.';
      s.className = 'warn';
    }
    if (!('serial' in navigator)) { $('btn-usb').disabled = true; }
    if (!('bluetooth' in navigator)) { $('btn-ble').disabled = true; }
    if (!window.isSecureContext && location.protocol !== 'file:') {
      s.textContent += ' This page needs https or localhost for device access.';
      s.className = 'warn';
    }
  }

  // ---- tester id
  function loadTester() {
    var id = null;
    try { id = localStorage.getItem('mfdiag.tester'); } catch (e) { id = null; }
    if (!id || !/^[0-9a-f]{32}$/.test(id)) { id = M.newTesterId(); saveTester(id); }
    $('tester').value = id;
  }
  function saveTester(id) { try { localStorage.setItem('mfdiag.tester', id); } catch (e) { /* storage may be blocked */ } }

  // ---- incoming text
  function feed(chunk) {
    state.pending += chunk;
    var parts = state.pending.split('\n');
    state.pending = parts.pop();
    parts.forEach(function (raw) { handleLine(raw.replace(/\r+$/, '')); });
  }

  function handleLine(line) {
    if (/MFDIAG-BEGIN\s+\d+\s*$/.test(line)) {
      state.inDump = true; state.capture = line + '\n';
      logLine('dump started');
      return;
    }
    if (state.inDump) {
      if (line.indexOf('# ') === 0) { logLine(line); progressHook(line); return; }
      state.capture += line + '\n';
      if (/MFDIAG-END\s/.test(line)) { state.inDump = false; logLine('dump received'); showCapture(state.capture); }
      return;
    }
    if (line.indexOf('# ') === 0) { logLine(line); progressHook(line); }
  }

  function progressHook(line) {
    if (/^#\s+NEED tone/.test(line) && $('auto-tone').checked) { playTone(); }
  }

  // ---- showing a dump or bundle
  function showCapture(text) {
    var d = M.parseDump(text);
    state.isBundleFile = false;
    var problems = [];
    d.warnings.forEach(function (w) { problems.push({ cls: 'warn', text: w }); });
    d.errors.forEach(function (w) { problems.push({ cls: 'err', text: w }); });
    if (d.records.length) { M.check(d.records).forEach(function (p) { problems.push({ cls: 'err', text: M.formatProblem(p) }); }); }
    state.records = d.records;
    state.raw = text;
    var v = $('verdict');
    v.className = d.crcOk ? 'ok' : 'err';
    v.textContent = d.crcOk ? 'CRC ok, ' + d.records.length + ' records.' : 'CRC failed or the dump is incomplete.';
    renderProblems(problems);
    var hdr = d.records[0] && d.records[0].k === 'hdr' ? d.records[0] : null;
    $('clips-row').hidden = !(hdr && hdr.clips === true);
    if (!(hdr && hdr.clips === true)) { $('keep-clips').checked = false; }
    $('btn-save-raw').disabled = false;
    $('btn-save-bundle').disabled = !(hdr && d.ok);
    renderTables(d.records);
  }

  function showBundle(text) {
    var b = M.parseBundle(text);
    var problems = [];
    M.verifyBundle(text).forEach(function (e) { problems.push({ cls: 'err', text: e }); });
    var all = [b.manifest].concat(b.records, [b.trailer]).filter(Boolean);
    M.check(all).forEach(function (p) { problems.push({ cls: 'err', text: M.formatProblem(p) }); });
    state.records = b.records;
    state.isBundleFile = true;
    state.raw = '';
    var v = $('verdict');
    var crcBad = problems.some(function (p) { return /crc/.test(p.text); });
    v.className = crcBad || problems.length ? 'err' : 'ok';
    v.textContent = crcBad || problems.length ? 'Bundle has problems.' : 'Bundle ok, ' + b.records.length + ' records, trailer crc matches.';
    renderProblems(problems);
    $('clips-row').hidden = true;
    $('btn-save-raw').disabled = true;
    $('btn-save-bundle').disabled = true;
    renderTables(b.records, b.manifest && b.manifest.source);
  }

  function renderProblems(list) {
    var ul = $('problems');
    ul.textContent = '';
    list.slice(0, 60).forEach(function (p) { ul.appendChild(el('li', { class: p.cls, text: p.text })); });
    if (list.length > 60) { ul.appendChild(el('li', { class: 'muted', text: (list.length - 60) + ' more not shown' })); }
  }

  function table(head, rows, numeric) {
    var t = el('table');
    var tr = el('tr');
    head.forEach(function (h, i) { tr.appendChild(el('th', { text: h, class: numeric && numeric.indexOf(i) >= 0 ? 'num' : '' })); });
    t.appendChild(el('thead', {}, [tr]));
    var body = el('tbody');
    rows.forEach(function (r) {
      var row = el('tr');
      r.forEach(function (c, i) {
        var cell = typeof c === 'object' && c !== null ? c : { text: c };
        var td = el('td', { text: cell.text === undefined ? '' : String(cell.text),
          class: (numeric && numeric.indexOf(i) >= 0 ? 'num ' : '') + (cell.cls || '') });
        row.appendChild(td);
      });
      body.appendChild(row);
    });
    t.appendChild(body);
    return t;
  }

  function section(title, node) {
    var box = $('tables');
    box.appendChild(el('h2', { text: title }));
    box.appendChild(node);
  }

  function renderTables(records, source) {
    var box = $('tables');
    box.textContent = '';
    var hdr = records.filter(function (r) { return r.k === 'hdr'; })[0] || source;
    if (hdr) {
      section('Board', table(['board', 'mcu', 'firmware', 'encoder', 'sim', 'scale %', 'reset'],
        [[hdr.board, hdr.mcu, hdr.fw, hdr.encoder, { text: String(hdr.sim), cls: hdr.sim ? 'warn' : '' }, hdr.scale, hdr.reset]], [5]));
    }
    var table_ = {};
    M.schema.metrics.forEach(function (m) { table_[m.name] = m; });
    var rows = [];
    records.forEach(function (r) {
      if (r.k === 'metric') {
        var m = table_[r.name], bad = !m || r.v < m.min || r.v > m.max;
        rows.push([r.name, { text: fmt(r.v, 3), cls: bad ? 'err' : '' }, '', '', '', r.u]);
      } else if (r.k === 'stat') {
        var s = table_[r.name], badS = !s || r.min > r.med || r.med > r.p95 || r.p95 > r.max;
        rows.push([r.name, '', { text: fmt(r.med, 1), cls: badS ? 'err' : '' }, fmt(r.p95, 1), fmt(r.max, 1), r.u]);
      }
    });
    // samples lost between the microphone and the application, in words (the numbers are also in the table below)
    var got = {};
    records.forEach(function (r) { if (r.k === 'metric') { got[r.name] = r.v; } });
    if (got['mic.lost_samples'] !== undefined) {
      var lost = got['mic.lost_samples'], longest = got['mic.longest_gap_samples'] || 0;
      section('Audio path', table(['samples lost', 'ms lost', 'gaps', 'longest gap (samples)', 'longest gap (ms)'],
        [[{ text: fmt(lost), cls: lost > 0 ? 'err' : '' }, fmt(lost / 16, 3), fmt(got['mic.gap_events']), fmt(longest), fmt(longest / 16, 3)]], [0, 1, 2, 3, 4]));
    }
    if (rows.length) { section('Metrics', table(['name', 'value', 'median', 'p95', 'max', 'unit'], rows, [1, 2, 3, 4])); }

    var prow = [];
    records.forEach(function (r) {
      if (r.k !== 'phase') { return; }
      var mv = r.mv0 !== null && r.mv1 !== null ? r.mv0 - r.mv1 : null;
      var pc = r.pct0 !== null && r.pct1 !== null ? r.pct0 - r.pct1 : null;
      prow.push([r.name, fmt(r.ms / 1000, 1), fmt(r.mv0), fmt(r.mv1), fmt(mv), fmt(pc), fmt(r.ma, 3)]);
    });
    if (prow.length) { section('Phases', table(['phase', 'seconds', 'mV start', 'mV end', 'mV drop', '% drop', 'mA'], prow, [1, 2, 3, 4, 5, 6])); }

    var skips = records.filter(function (r) { return r.k === 'skip'; }).map(function (r) { return [r.name, { text: r.why, cls: 'warn wrap' }]; });
    if (skips.length) { section('Skipped', table(['name', 'reason'], skips)); }
    var notes = records.filter(function (r) { return r.k === 'note'; });
    if (notes.length) { section('Notes', el('ul', {}, notes.map(function (n) { return el('li', { text: n.text }); }))); }

    var counts = {}, resets = [];
    records.forEach(function (r) {
      counts[r.k] = (counts[r.k] || 0) + 1;
      if (r.k === 'boot') { resets.push(r.reset); }
    });
    if (counts.min) {
      var mins = records.filter(function (r) { return r.k === 'min'; });
      var trig = mins.reduce(function (a, r) { return a + r.trig; }, 0);
      section('Log', table(['minutes', 'triggers', 'boots', 'resets', 'connections', 'transfers'],
        [[mins.length, trig, counts.boot || 0, resets.join(', '), counts.conn || 0, counts.xfer || 0]], [0, 1, 2, 4, 5]));
    }
  }

  // ---- saving
  function download(name, text) {
    var blob = new Blob([text], { type: 'text/plain' });
    var a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = name;
    document.body.appendChild(a);
    a.click();
    setTimeout(function () { URL.revokeObjectURL(a.href); a.remove(); }, 1000);
  }

  function stamp() { return new Date().toISOString().slice(0, 10); }

  function saveBundle() {
    if (!state.records || state.isBundleFile) { return; }
    try {
      var text = M.makeBundle(state.records, { tester: $('tester').value, created: stamp(), keepClips: $('keep-clips').checked });
      var err = M.verifyBundle(text);
      if (err.length) { throw new Error(err.join('; ')); }
      var hdr = state.records[0];
      download(MF_BRAND.slug + '-' + (hdr.mode || 'dump') + '-' + (hdr.board || 'board') + '-' + stamp() + '.mfdiag', text);
      setStatus('Bundle saved.', 'ok');
    } catch (e) { setStatus('Could not make the bundle: ' + e.message, 'err'); }
  }

  function saveRaw() {
    if (state.raw) { download(MF_BRAND.slug + '-raw-' + stamp() + '.txt', state.raw); }
  }

  // ---- the reference tone
  function audioContext() {
    if (!state.audio) {
      var C = window.AudioContext || window.webkitAudioContext;
      if (!C) { throw new Error('Web Audio is not available'); }
      state.audio = new C();
    }
    if (state.audio.state === 'suspended') { state.audio.resume(); }
    return state.audio;
  }

  function playTone() {
    try {
      var ctx = audioContext();
      var osc = ctx.createOscillator(), gain = ctx.createGain();
      osc.type = 'sine';
      osc.frequency.value = 1000;
      gain.gain.value = 0.8;
      osc.connect(gain);
      gain.connect(ctx.destination);
      osc.start();
      osc.stop(ctx.currentTime + 10);
      logLine('reference tone: 1000 Hz for 10 seconds');
    } catch (e) { setStatus('Could not play the tone: ' + e.message, 'err'); }
  }

  // ---- time to the board
  function timeLine() { return 'T ' + Date.now() + '\n'; }

  function sendControl(text) {
    var data = enc.encode(text);
    if (state.transport === 'usb' && state.writer) { return state.writer.write(data); }
    if (state.transport === 'ble' && state.ctrl) {
      return state.ctrl.writeValueWithoutResponse ? state.ctrl.writeValueWithoutResponse(data) : state.ctrl.writeValue(data);
    }
    return Promise.resolve();
  }

  function startTimeLoop() {
    stopTimeLoop();
    var tick = function () { sendControl(timeLine()).catch(function (e) { setStatus('Could not send the time: ' + e.message, 'err'); }); };
    tick();
    state.timeTimer = setInterval(tick, TIME_EVERY_MS);
  }
  function stopTimeLoop() { if (state.timeTimer) { clearInterval(state.timeTimer); state.timeTimer = null; } }

  // ---- USB
  async function connectUsb() {
    try {
      var port = await navigator.serial.requestPort();
      await port.open({ baudRate: 115200, dataBits: 8, stopBits: 1, parity: 'none' });
      state.port = port; state.transport = 'usb';
      state.writer = port.writable.getWriter();
      setConnected('Connected over USB at 115200 8N1.');
      startTimeLoop();
      readUsb(port);
    } catch (e) {
      if (e && e.name === 'NotFoundError') { setStatus('No port was chosen.', 'warn'); }
      else { setStatus('USB error: ' + (e && e.message ? e.message : e), 'err'); }
      cleanup();
    }
  }

  async function readUsb(port) {
    var decoder = new TextDecoder();
    try {
      state.reader = port.readable.getReader();
      for (;;) {
        var r = await state.reader.read();
        if (r.done) { break; }
        feed(decoder.decode(r.value, { stream: true }));
      }
      if (state.transport === 'usb') { setStatus('USB closed.', 'warn'); }
    } catch (e) {
      if (state.transport === 'usb') { setStatus('USB lost: ' + (e && e.message ? e.message : e), 'err'); }
    }
    cleanup();
  }

  // ---- Bluetooth
  async function connectBle() {
    try {
      var dev = await navigator.bluetooth.requestDevice({
        // The service id comes first. The names are ours: the current one and those of boards flashed earlier (brand.js).
        filters: [{ services: [SVC] }].concat(MF_BRAND.blePrefixes.map(function (p) { return { namePrefix: p }; })),
        optionalServices: [SVC]
      });
      state.device = dev;
      dev.addEventListener('gattserverdisconnected', function () {
        if (state.transport === 'ble') { setStatus('Bluetooth disconnected.', 'warn'); cleanup(); }
      });
      setStatus('Connecting to ' + (dev.name || 'device') + '...', '');
      var t0 = performance.now();
      var server = await dev.gatt.connect();
      var svc = await server.getPrimaryService(SVC);
      state.connectMs = Math.round(performance.now() - t0);
      state.ctrl = await svc.getCharacteristic(CTRL);
      state.results = await svc.getCharacteristic(RESULTS);
      state.stream = await svc.getCharacteristic(STREAM);
      var decoder = new TextDecoder();
      state.results.addEventListener('characteristicvaluechanged', function (ev) {
        feed(decoder.decode(ev.target.value, { stream: true }));
      });
      state.stream.addEventListener('characteristicvaluechanged', function (ev) {
        var now = performance.now();
        if (!state.streamBytes) { state.streamStart = now; }
        state.streamBytes += ev.target.value.byteLength;
        state.streamLast = now;
        clearTimeout(state.streamTimer);
        state.streamTimer = setTimeout(finishThroughput, 1500);
      });
      await state.results.startNotifications();
      await state.stream.startNotifications();
      state.transport = 'ble';
      setConnected('Connected over Bluetooth to ' + (dev.name || 'device') + '.');
      $('ble-extras').hidden = false;
      $('ble-info').textContent = 'Connect took ' + state.connectMs + ' ms.';
      startTimeLoop();
    } catch (e) {
      if (e && e.name === 'NotFoundError') { setStatus('No device was chosen.', 'warn'); }
      else { setStatus('Bluetooth error: ' + (e && e.message ? e.message : e), 'err'); }
      cleanup();
    }
  }

  function startThroughput() {
    state.streamBytes = 0;
    logLine('throughput test started');
    sendControl('G\n').catch(function (e) { setStatus('Could not start the test: ' + e.message, 'err'); });
  }

  function finishThroughput() {
    if (!state.streamBytes) { return; }
    var ms = Math.max(1, Math.round(state.streamLast - state.streamStart));
    var kbps = Math.round(state.streamBytes * 8 / ms);
    $('ble-info').textContent = 'Connect ' + state.connectMs + ' ms, received ' + state.streamBytes + ' bytes in ' + ms + ' ms (' + kbps + ' kbit/s).';
    logLine('throughput: ' + state.streamBytes + ' bytes in ' + ms + ' ms');
    sendControl('C ' + state.connectMs + ' ' + state.streamBytes + ' ' + ms + '\n').catch(function () { /* link may be gone */ });
    state.streamBytes = 0;
  }

  function fetchResults() {
    logLine('asking for the results');
    sendControl('R\n').catch(function (e) { setStatus('Could not ask for results: ' + e.message, 'err'); });
  }

  // ---- connection state
  function setConnected(text) {
    setStatus(text, 'ok');
    $('btn-usb').disabled = true; $('btn-ble').disabled = true; $('btn-disconnect').disabled = false;
  }

  async function cleanup() {
    stopTimeLoop();
    clearTimeout(state.streamTimer);
    var t = state.transport;
    state.transport = null;
    try { if (state.reader) { await state.reader.cancel(); state.reader.releaseLock(); } } catch (e) { /* closing */ }
    try { if (state.writer) { state.writer.releaseLock(); } } catch (e) { /* closing */ }
    try { if (state.port) { await state.port.close(); } } catch (e) { /* closing */ }
    try { if (state.device && state.device.gatt.connected) { state.device.gatt.disconnect(); } } catch (e) { /* closing */ }
    state.reader = state.writer = state.port = state.device = state.ctrl = state.results = state.stream = null;
    state.inDump = false; state.pending = '';
    $('ble-extras').hidden = true;
    $('btn-disconnect').disabled = true;
    $('btn-usb').disabled = !('serial' in navigator);
    $('btn-ble').disabled = !('bluetooth' in navigator);
    if (t) { logLine('disconnected'); }
  }

  // ---- files
  function openFile(file) {
    var fr = new FileReader();
    fr.onerror = function () { setStatus('Could not read the file.', 'err'); };
    fr.onload = function () {
      var text = String(fr.result);
      setStatus('Opened ' + file.name + '.', '');
      if (M.looksLikeBundle(text)) { showBundle(text); } else { showCapture(text); }
    };
    fr.readAsText(file);
  }

  // ---- wiring
  function init() {
    detect();
    loadTester();
    $('btn-usb').addEventListener('click', connectUsb);
    $('btn-ble').addEventListener('click', connectBle);
    $('btn-disconnect').addEventListener('click', function () { cleanup(); setStatus('Disconnected.', ''); });
    $('btn-tone').addEventListener('click', function () { playTone(); });
    $('auto-tone').addEventListener('change', function (e) {
      if (e.target.checked) { try { audioContext(); setStatus('The tone will play by itself when the board asks.', ''); } catch (err) { setStatus(err.message, 'err'); } }
    });
    $('btn-newid').addEventListener('click', function () { var id = M.newTesterId(); saveTester(id); $('tester').value = id; });
    $('btn-save-bundle').addEventListener('click', saveBundle);
    $('btn-save-raw').addEventListener('click', saveRaw);
    $('btn-throughput').addEventListener('click', startThroughput);
    $('btn-fetch').addEventListener('click', fetchResults);
    [['btn-log-on', 'L1', 'Logging is on.'], ['btn-log-off', 'L0', 'Logging is off.'], ['btn-clips-on', 'K1', 'Audio clips are allowed. They stay off until you press this.'], ['btn-clear', 'X', 'The log was cleared.']].forEach(function (b) {
      $(b[0]).addEventListener('click', function () { sendControl(b[1] + '\n').then(function () { logLine(b[2]); }).catch(function (e) { setStatus('Could not send: ' + e.message, 'err'); }); });
    });
    $('file').addEventListener('change', function (e) { if (e.target.files[0]) { openFile(e.target.files[0]); } e.target.value = ''; });
    if ('serial' in navigator) {
      navigator.serial.addEventListener('disconnect', function () {
        if (state.transport === 'usb') { setStatus('The USB device was unplugged.', 'err'); cleanup(); }
      });
    }
  }

  init();
})();
