// Field diagnostics core: CRC32, dump parser, schema check and bundle maker.
// No DOM. Works in the browser (window.MFDIAG) and in node (module.exports).
// It must produce the same bytes as tools/fielddiag/bundle.py.
//
// Number rule: an integer valued number prints without a decimal point, any other number prints
// in fixed notation with at most six decimals and no trailing zeros, no exponent, no negative zero.
(function (root) {
  'use strict';

  var isNode = typeof module !== 'undefined' && module.exports;
  var SCHEMA = isNode ? require('./schema.js') : root.MFDIAG_SCHEMA;
  var TOOL = 'fielddiag 1';
  var REMOVED = '[removed]';

  // ---- CRC32 (IEEE, the zlib one)
  var TABLE = (function () {
    var t = new Uint32Array(256);
    for (var n = 0; n < 256; n++) {
      var c = n;
      for (var k = 0; k < 8; k++) { c = (c & 1) ? (0xEDB88320 ^ (c >>> 1)) : (c >>> 1); }
      t[n] = c >>> 0;
    }
    return t;
  })();

  function utf8(text) { return new TextEncoder().encode(text); }

  function crc32Bytes(bytes) {
    var c = 0xFFFFFFFF;
    for (var i = 0; i < bytes.length; i++) { c = TABLE[(c ^ bytes[i]) & 0xFF] ^ (c >>> 8); }
    return (c ^ 0xFFFFFFFF) >>> 0;
  }

  function hex8(n) { return ('00000000' + (n >>> 0).toString(16)).slice(-8); }

  // The crc of every line followed by a newline.
  function crcOfLines(lines) { return hex8(crc32Bytes(utf8(lines.map(function (l) { return l + '\n'; }).join('')))); }

  // ---- canonical JSON
  function fmtNumber(x) {
    if (Number.isInteger(x) && Math.abs(x) < 1e15) { return String(x); }
    var s = x.toFixed(6).replace(/0+$/, '').replace(/\.$/, '');
    if (s === '' || s === '-0') { return '0'; }
    return s;
  }

  function dumps(v) {
    if (v === null) { return 'null'; }
    if (v === true) { return 'true'; }
    if (v === false) { return 'false'; }
    if (typeof v === 'number') { return fmtNumber(v); }
    if (typeof v === 'string') { return JSON.stringify(v); }
    if (Array.isArray(v)) { return '[' + v.map(dumps).join(',') + ']'; }
    return '{' + Object.keys(v).map(function (k) { return JSON.stringify(k) + ':' + dumps(v[k]); }).join(',') + '}';
  }

  function isObj(v) { return v !== null && typeof v === 'object' && !Array.isArray(v); }

  // ---- parse a raw capture
  var BEGIN_RE = /MFDIAG-BEGIN\s+(\d+)\s*$/;
  var END_RE = /MFDIAG-END\s+crc=([0-9a-fA-F]{8})\s+lines=(\d+)\s*$/;

  function parseDump(text) {
    var res = { records: [], lines: [], warnings: [], errors: [], crcOk: null, complete: false, dumpsSeen: 0, ok: false };
    var blocks = [], current = null, m;
    text.split('\n').forEach(function (raw) {
      var line = raw.replace(/\r+$/, '');
      if ((m = BEGIN_RE.exec(line))) {
        if (current) { blocks.push(current); }
        current = { fmt: parseInt(m[1], 10), lines: [], end: null };
        return;
      }
      if ((m = END_RE.exec(line))) {
        if (current) { current.end = [m[1].toLowerCase(), parseInt(m[2], 10)]; blocks.push(current); current = null; }
        return;
      }
      if (current && line.charAt(0) === '{') { current.lines.push(line); }
    });
    if (current) { blocks.push(current); }
    res.dumpsSeen = blocks.length;
    var complete = blocks.filter(function (b) { return b.end !== null; });
    if (!complete.length) {
      res.errors.push(blocks.length ? 'the dump was cut off before MFDIAG-END' : 'no MFDIAG-BEGIN found in the capture');
      return res;
    }
    var chosen = complete[complete.length - 1];
    if (blocks[blocks.length - 1] !== chosen) { res.warnings.push('a later dump was cut off, using the last complete one'); }
    if (complete.length > 1) { res.warnings.push(complete.length + ' dumps found, using the last complete one'); }
    if (chosen.fmt !== 1) { res.warnings.push('dump format ' + chosen.fmt + ', this tool knows format 1'); }
    res.complete = true;
    res.lines = chosen.lines;
    if (res.lines.length !== chosen.end[1]) {
      res.errors.push('line count mismatch: the end marker says ' + chosen.end[1] + ', found ' + res.lines.length);
    }
    var got = crcOfLines(res.lines);
    res.crcOk = got === chosen.end[0];
    if (!res.crcOk) { res.errors.push('bad crc: the end marker says ' + chosen.end[0] + ', the lines give ' + got); }
    res.lines.forEach(function (line, i) {
      var rec;
      try { rec = JSON.parse(line); } catch (e) { res.errors.push('record ' + (i + 1) + ' is not valid JSON (' + e.message + ')'); return; }
      if (!isObj(rec)) { res.errors.push('record ' + (i + 1) + ' is not an object'); return; }
      res.records.push(rec);
    });
    var first = res.records[0];
    if (first && first.k === 'hdr' && first.mode === 'bench' &&
        !res.records.some(function (r) { return r.k === 'done'; })) {
      res.warnings.push('the run was cut short: there is no done record');
    }
    res.ok = res.errors.length === 0;
    return res;
  }

  // ---- parse and verify a bundle
  function parseBundle(text) {
    var b = { manifest: null, trailer: null, records: [], lines: [], errors: [] };
    if (text === '') { b.errors.push('the bundle is empty'); return b; }
    if (text.slice(-1) !== '\n') { b.errors.push('the bundle does not end with a newline'); }
    var raw = text.split('\n');
    if (raw.length && raw[raw.length - 1] === '') { raw.pop(); }
    b.lines = raw.map(function (r) { return r.replace(/\r+$/, ''); });
    var recs = b.lines.map(function (line, i) {
      var rec;
      try { rec = JSON.parse(line); } catch (e) { b.errors.push('line ' + (i + 1) + ' is not valid JSON (' + e.message + ')'); return null; }
      if (!isObj(rec)) { b.errors.push('line ' + (i + 1) + ' is not an object'); return null; }
      return rec;
    });
    if (recs.length && recs[0] && recs[0].k === 'manifest') { b.manifest = recs[0]; }
    else { b.errors.push('the first line is not a manifest'); }
    var middle;
    if (recs.length > 1 && recs[recs.length - 1] && recs[recs.length - 1].k === 'trailer') {
      b.trailer = recs[recs.length - 1];
      middle = recs.slice(1, -1);
    } else {
      b.errors.push('the last line is not a trailer');
      middle = recs.slice(1);
    }
    b.records = middle.filter(function (r) { return r !== null; });
    return b;
  }

  function looksLikeBundle(text) {
    var lines = text.split('\n');
    for (var i = 0; i < lines.length; i++) {
      if (lines[i].trim()) { return lines[i].indexOf('{"k":"manifest"') === 0; }
    }
    return false;
  }

  function verifyBundle(text) {
    var b = parseBundle(text);
    var errors = b.errors.slice();
    if (b.trailer) {
      var body = b.lines.slice(0, -1);
      if (b.trailer.lines !== body.length) { errors.push('the trailer says ' + b.trailer.lines + ' lines, the bundle has ' + body.length); }
      var got = crcOfLines(body);
      if (b.trailer.crc32 !== got) { errors.push('bad crc: the trailer says ' + b.trailer.crc32 + ', the lines give ' + got); }
    }
    return errors;
  }

  // ---- schema check (same checks and messages as schemacheck.py)
  var TYPE_WORDS = { int: 'an integer', num: 'a number', str: 'a string', bool: 'a boolean', obj: 'an object', arr: 'an array' };

  function isNum(v) { return typeof v === 'number' && isFinite(v); }

  function specFields(spec, schema) {
    return spec.like ? schema.kinds[spec.like].fields : (spec.f || {});
  }

  function validateValue(v, spec, path, out, schema) {
    if (v === null) { if (!spec['null']) { out.push("field '" + path + "' must not be null"); } return; }
    var t = spec.t, good = false;
    if (t === 'int') { good = isNum(v) && Number.isInteger(v); }
    else if (t === 'num') { good = isNum(v); }
    else if (t === 'str') { good = typeof v === 'string'; }
    else if (t === 'bool') { good = typeof v === 'boolean'; }
    else if (t === 'obj') { good = isObj(v); }
    else if (t === 'arr') { good = Array.isArray(v); }
    if (!good) { out.push("field '" + path + "' must be " + TYPE_WORDS[t]); return; }
    if (t === 'obj') { validateObj(v, specFields(spec, schema), path, out, schema, false); return; }
    if (t === 'arr') { v.forEach(function (item, i) { validateValue(item, spec.items, path + '[' + i + ']', out, schema); }); return; }
    if (spec.enum && spec.enum.indexOf(v) < 0) { out.push("field '" + path + "' must be one of " + spec.enum.join(', ')); }
    if (t === 'int' || t === 'num') {
      if (spec.min !== undefined && v < spec.min) { out.push("field '" + path + "' is " + fmtNumber(v) + ', below the minimum ' + fmtNumber(spec.min)); }
      if (spec.max !== undefined && v > spec.max) { out.push("field '" + path + "' is " + fmtNumber(v) + ', above the maximum ' + fmtNumber(spec.max)); }
    }
    if (spec.re && !new RegExp(spec.re).test(v)) { out.push("field '" + path + "' has the wrong form"); }
  }

  function validateObj(obj, fields, path, out, schema, top) {
    Object.keys(obj).forEach(function (key) {
      if (top && key === 'k') { return; }
      var p = path ? path + '.' + key : key;
      if (!Object.prototype.hasOwnProperty.call(fields, key)) { out.push("unknown field '" + p + "'"); }
      else { validateValue(obj[key], fields[key], p, out, schema); }
    });
    Object.keys(fields).forEach(function (key) {
      if (fields[key].req && !Object.prototype.hasOwnProperty.call(obj, key)) {
        out.push("missing field '" + (path ? path + '.' + key : key) + "'");
      }
    });
  }

  function check(records, schema) {
    schema = schema || SCHEMA;
    var kinds = schema.kinds, problems = [];
    var table = {};
    schema.metrics.forEach(function (m) { table[m.name] = m; });
    function add(line, msg) { problems.push({ line: line, msg: msg }); }
    if (!records.length) { add(0, 'no records'); return problems; }
    var first = records[0];
    var isBundle = isObj(first) && first.k === 'manifest';
    var mode = null;
    if (isBundle) { mode = first.kind; }
    else if (isObj(first) && first.k === 'hdr') { mode = first.mode; }
    else { add(1, 'the first record must be hdr'); }
    var last = records.length - 1, seen = {}, doneLine = null;
    records.forEach(function (rec, i) {
      var line = i + 1;
      if (!isObj(rec)) { add(line, 'the record is not an object'); return; }
      var k = rec.k;
      if (typeof k !== 'string' || !Object.prototype.hasOwnProperty.call(kinds, k)) {
        add(line, typeof k === 'string' ? "unknown kind '" + k + "'" : 'the record has no kind');
        return;
      }
      var spec = kinds[k], out = [];
      validateObj(rec, spec.fields, '', out, schema, true);
      out.forEach(function (m) { add(line, m); });
      if (k === 'hdr' && (i > 0 || isBundle)) { add(line, 'hdr must be exactly one and first'); }
      if (k === 'manifest' && (i > 0 || !isBundle)) { add(line, 'manifest must be the first record of a bundle only'); }
      if (k === 'trailer' && (i !== last || !isBundle)) { add(line, 'trailer must be the last record of a bundle only'); }
      if (spec.side && (mode === 'bench' || mode === 'log') && spec.side !== mode) {
        add(line, 'a ' + k + ' record does not belong in a ' + mode + ' dump');
      }
      if (k === 'done') {
        if (doneLine !== null) { add(line, 'more than one done record'); }
        doneLine = line;
        if (i !== last - (isBundle ? 1 : 0)) { add(line, 'done must be the last record'); }
      }
      if (k === 'metric' || k === 'stat' || k === 'skip') {
        var name = rec.name;
        seen[name] = true;
        var m = typeof name === 'string' && Object.prototype.hasOwnProperty.call(table, name) ? table[name] : null;
        if (!m) { add(line, "unknown metric '" + name + "'"); }
        else if (k === 'skip') { /* a skip counts as present */ }
        else if (m.kind !== k) { add(line, "'" + name + "' is a " + m.kind + ', not a ' + k); }
        else {
          if (rec.u !== m.unit) { add(line, "'" + name + "' has unit '" + rec.u + "', expected '" + m.unit + "'"); }
          (k === 'metric' ? ['v'] : ['min', 'med', 'p95', 'max', 'mean']).forEach(function (f) {
            var v = rec[f];
            if (isNum(v) && (v < m.min || v > m.max)) {
              add(line, "'" + name + "' " + f + ' is ' + fmtNumber(v) + ', outside ' + fmtNumber(m.min) + ' to ' + fmtNumber(m.max));
            }
          });
          if (k === 'stat') {
            var q = [rec.min, rec.med, rec.p95, rec.max];
            if (q.every(isNum)) {
              if (!(q[0] <= q[1] && q[1] <= q[2] && q[2] <= q[3])) { add(line, "stat '" + name + "' is out of order (min <= med <= p95 <= max)"); }
              if (isNum(rec.mean) && (rec.mean < q[0] || rec.mean > q[3])) { add(line, "stat '" + name + "' has a mean outside min to max"); }
            }
          }
        }
      }
    });
    if (isBundle && !records.some(function (r) { return isObj(r) && r.k === 'trailer'; })) { add(records.length, 'the bundle has no trailer'); }
    if (mode === 'bench' && doneLine !== null) {
      schema.metrics.forEach(function (m) {
        if (m.required && !Object.prototype.hasOwnProperty.call(seen, m.name)) { add(doneLine, "required metric '" + m.name + "' is missing"); }
      });
    }
    return problems;
  }

  function formatProblem(p) { return p.line ? 'record ' + p.line + ': ' + p.msg : p.msg; }

  // ---- privacy and the bundle
  var UUID = /[0-9A-Fa-f]{8}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{12}/g;
  var MAC = /(?<![0-9A-Fa-f])[0-9A-Fa-f]{2}(?:[:-][0-9A-Fa-f]{2}){5}(?![0-9A-Fa-f])/g;
  var DOTTED = /(?<![0-9A-Fa-f])[0-9A-Fa-f]{4}(?:\.[0-9A-Fa-f]{4}){2}(?![0-9A-Fa-f])/g;
  var LONGHEX = /[0-9A-Fa-f]{12,}/g;
  var NO_SCRUB = { b64: true };

  function scrub(s) {
    return s.replace(UUID, REMOVED).replace(MAC, REMOVED).replace(DOTTED, REMOVED).replace(LONGHEX, REMOVED);
  }

  function filterValue(v, spec, schema, key) {
    if (v === null) { return spec['null'] ? { keep: true, value: null } : { keep: false }; }
    if (spec.t === 'obj') {
      if (!isObj(v)) { return { keep: false }; }
      return { keep: true, value: filterObj(v, specFields(spec, schema), schema, false) };
    }
    if (spec.t === 'arr') {
      if (!Array.isArray(v)) { return { keep: false }; }
      var items = [];
      v.forEach(function (item) { var r = filterValue(item, spec.items, schema); if (r.keep) { items.push(r.value); } });
      return { keep: true, value: items };
    }
    if (typeof v === 'object') { return { keep: false }; }
    if (typeof v === 'string') { return { keep: true, value: NO_SCRUB[key] ? v : scrub(v) }; }
    return { keep: true, value: v };
  }

  function filterObj(obj, fields, schema, top) {
    var out = {};
    Object.keys(obj).forEach(function (key) {
      if (top && key === 'k') { out[key] = obj[key]; return; }
      if (!Object.prototype.hasOwnProperty.call(fields, key)) { return; }
      var r = filterValue(obj[key], fields[key], schema, key);
      if (r.keep) { out[key] = r.value; }
    });
    return out;
  }

  function filterRecord(rec, schema) {
    schema = schema || SCHEMA;
    var k = isObj(rec) ? rec.k : null;
    if (typeof k !== 'string' || !Object.prototype.hasOwnProperty.call(schema.kinds, k)) { return null; }
    if (k === 'hdr' || k === 'manifest' || k === 'trailer') { return null; }
    return filterObj(rec, schema.kinds[k].fields, schema, true);
  }

  function finishBundle(lines) {
    var trailer = dumps({ k: 'trailer', lines: lines.length, crc32: crcOfLines(lines) });
    return lines.concat([trailer]).join('\n') + '\n';
  }

  function makeBundle(records, opts) {
    opts = opts || {};
    if (!records.length || !isObj(records[0]) || records[0].k !== 'hdr') { throw new Error('the dump has no hdr record first'); }
    var hdr = records[0];
    var keep = !!opts.keepClips && hdr.clips === true;
    var rest = {};
    Object.keys(hdr).forEach(function (key) { if (key !== 'k') { rest[key] = hdr[key]; } });
    var manifest = {
      k: 'manifest', mfdiag: 1, kind: hdr.mode === undefined ? null : hdr.mode, tester: opts.tester,
      created: opts.created || new Date().toISOString().slice(0, 10), tool: TOOL,
      source: filterObj(rest, SCHEMA.kinds.hdr.fields, SCHEMA, false), opt: { clips: keep }
    };
    var lines = [dumps(manifest)];
    records.slice(1).forEach(function (rec) {
      if (isObj(rec) && rec.k === 'clip' && !keep) { return; }
      var kept = filterRecord(rec, SCHEMA);
      if (kept !== null) { lines.push(dumps(kept)); }
    });
    return finishBundle(lines);
  }

  function newTesterId() {
    var b = new Uint8Array(16);
    (root.crypto || require('crypto').webcrypto).getRandomValues(b);
    return Array.prototype.map.call(b, function (x) { return ('0' + x.toString(16)).slice(-2); }).join('');
  }

  var API = {
    crc32: function (text) { return hex8(crc32Bytes(utf8(text))); },
    crcOfLines: crcOfLines, fmtNumber: fmtNumber, dumps: dumps, parseDump: parseDump,
    parseBundle: parseBundle, verifyBundle: verifyBundle, looksLikeBundle: looksLikeBundle,
    check: check, formatProblem: formatProblem, scrub: scrub, filterRecord: filterRecord,
    makeBundle: makeBundle, newTesterId: newTesterId, schema: SCHEMA
  };

  if (isNode) { module.exports = API; } else { root.MFDIAG = API; }

  // node command line, used by the Python tests: bundle <dump> <tester> <created> [keepclips], check <dump>
  if (isNode && require.main === module) {
    var fs = require('fs');
    var args = process.argv.slice(2);
    var d = parseDump(fs.readFileSync(args[1], 'utf8'));
    if (args[0] === 'bundle') {
      process.stdout.write(makeBundle(d.records, { tester: args[2], created: args[3], keepClips: args[4] === 'keepclips' }));
    } else if (args[0] === 'check') {
      process.stdout.write(JSON.stringify(d.errors.concat(check(d.records).map(formatProblem))));
    }
  }
})(typeof window !== 'undefined' ? window : globalThis);
