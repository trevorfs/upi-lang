'use strict';

const fs = require('fs');
const path = require('path');

const BUILTINS = {
  length: 'length of value — item count, field count, or text length',
  first: 'first of list or text',
  last: 'last of list or text',
  item: 'item N of list or text (1-based)',
  byte: 'byte N of text — byte/character code at a 1-based index',
  list: 'list of a and b and c',
  empty: 'empty list / empty record',
  record: 'record with name "lopan" and age 30',
  field: 'field key of record',
  fields: 'fields of record',
  uppercase: 'uppercase of text',
  lowercase: 'lowercase of text',
  trim: 'trim text',
  split: 'split text by separator',
  join: 'join list with separator',
  replace: 'replace old with new in text',
  contains: 'text contains other',
  matches: 'text matches pattern',
  find: 'find pattern in text',
  extract: 'extract pattern from text',
  parse: 'parse json text',
  json: 'json of value',
  http: 'http get / http post (native)',
  read: 'read file path / read lines from file path',
  arguments: 'list of program arguments',
  now: 'current UTC date/time',
  today: 'today at 00:00:00 UTC',
  date: 'date "YYYY-MM-DD" or date of moment',
  moment: 'moment "YYYY-MM-DD HH:MM:SS"',
  number: 'number of text',
  text: 'text of value',
  substring: 'substring of text from A to B',
  nothing: 'the null value',
};

function loadEngine() {
  const candidates = [
    path.join(__dirname, '..', '..', '..', 'playground', 'upi.js'),
    path.join(__dirname, '..', 'upi.js'),
  ];
  for (const p of candidates) {
    if (fs.existsSync(p)) return require(p);
  }
  return null;
}

function wordAt(text, col) {
  // col is 0-based
  if (col < 0) col = 0;
  if (col > text.length) col = text.length;
  let start = col;
  let end = col;
  while (start > 0 && /[A-Za-z0-9_]/.test(text[start - 1])) start--;
  while (end < text.length && /[A-Za-z0-9_]/.test(text[end])) end++;
  if (start === end) return null;
  return { word: text.slice(start, end), start, end };
}

function parseDiagnostics(source, uriPath) {
  const diagnostics = [];
  const engine = loadEngine();
  if (engine) {
    try {
      engine.run(source);
    } catch (e) {
      const line = Math.max(0, (e.line || 1) - 1);
      const col = Math.max(0, (e.col || 1) - 1);
      const message = e.baseMessage || e.message || String(e);
      diagnostics.push({
        range: {
          start: { line, character: col },
          end: { line, character: col + 1 },
        },
        severity: 1,
        source: 'upi',
        message: message.replace(/^error line \d+ column \d+: /, ''),
      });
    }
  }
  return diagnostics;
}

function nativeCheckDiagnostics(source, uriPath, upiBin) {
  if (!upiBin) return null;
  const { spawnSync } = require('child_process');
  const tmp = path.join(require('os').tmpdir(),
    'upi-lsp-' + process.pid + '-' + Date.now() + '.upi');
  try {
    fs.writeFileSync(tmp, source);
    const r = spawnSync(upiBin, ['check', tmp], { encoding: 'utf8' });
    const err = (r.stderr || '') + (r.stdout || '');
    if (r.status === 0) return [];
    const diagnostics = [];
    const re = /error line (\d+) column (\d+)(?: in [^:]+)?: (.*)/g;
    let m;
    while ((m = re.exec(err))) {
      const line = Math.max(0, parseInt(m[1], 10) - 1);
      const col = Math.max(0, parseInt(m[2], 10) - 1);
      diagnostics.push({
        range: {
          start: { line, character: col },
          end: { line, character: col + 1 },
        },
        severity: 1,
        source: 'upi',
        message: m[3],
      });
    }
    if (!diagnostics.length && err.trim()) {
      diagnostics.push({
        range: { start: { line: 0, character: 0 }, end: { line: 0, character: 1 } },
        severity: 1,
        source: 'upi',
        message: err.trim().split('\n')[0],
      });
    }
    return diagnostics;
  } catch (e) {
    return null;
  } finally {
    try { fs.unlinkSync(tmp); } catch (_) {}
  }
}

function collectSymbols(source) {
  const lines = source.split(/\n/);
  const symbols = [];
  let currentFn = null;
  lines.forEach((raw, idx) => {
    const text = raw.replace(/\t/g, '    ');
    const indent = text.length - text.trimStart().length;
    const trimmed = text.trim();
    if (!trimmed || trimmed.startsWith('#')) return;
    if (indent === 0) currentFn = null;
    let m;
    if ((m = trimmed.match(/^to\s+([A-Za-z_]\w*)\s*(.*):$/))) {
      currentFn = m[1];
      const col = raw.indexOf(m[1]);
      symbols.push({
        name: m[1], kind: 'function', line: idx, col,
        detail: 'to ' + m[1] + (m[2] ? ' ' + m[2].trim() : '') + ':',
        signature: trimmed,
      });
      const header = m[2];
      const paramRe = /(?:many\s+)?([A-Za-z_]\w*)(?:\s+as\s+([^:]+?))?(?=\s+and\s+|\s+giving\s+|$)/g;
      let pm;
      const cleaned = header.replace(/\s+giving\s+.+$/, '');
      while ((pm = paramRe.exec(cleaned))) {
        if (pm[1] === 'many' || pm[1] === 'and' || pm[1] === 'as' || pm[1] === 'giving') continue;
        const pcol = raw.indexOf(pm[1], col + m[1].length);
        symbols.push({
          name: pm[1], kind: 'parameter', line: idx, col: pcol < 0 ? col : pcol,
          detail: pm[2] ? pm[1] + ' as ' + pm[2].trim() : pm[1],
          container: currentFn,
        });
      }
      return;
    }
    if ((m = trimmed.match(/^(let|global)\s+([A-Za-z_]\w*)(?:\s+as\s+(.+))?\s+be\s+/))) {
      const col = raw.indexOf(m[2]);
      symbols.push({
        name: m[2], kind: m[1] === 'global' ? 'global' : 'variable',
        line: idx, col, detail: m[3] ? m[2] + ' as ' + m[3].trim() : m[2],
        container: currentFn,
      });
      return;
    }
    if ((m = trimmed.match(/^ask\s+([A-Za-z_]\w*)(?:\s+as\s+(.+))?$/))) {
      const col = raw.indexOf(m[1]);
      symbols.push({
        name: m[1], kind: 'variable', line: idx, col,
        detail: m[2] ? m[1] + ' as ' + m[2].trim() : m[1],
        container: currentFn,
      });
      return;
    }
    if ((m = trimmed.match(/^for\s+each\s+([A-Za-z_]\w*)\s+in\s+/))) {
      const col = raw.indexOf(m[1]);
      symbols.push({
        name: m[1], kind: 'variable', line: idx, col, detail: m[1],
        container: currentFn,
      });
      return;
    }
    if ((m = trimmed.match(/^otherwise\s+([A-Za-z_]\w*)\s*:$/))) {
      const col = raw.indexOf(m[1]);
      symbols.push({
        name: m[1], kind: 'variable', line: idx, col,
        detail: m[1] + ' as text', container: currentFn,
      });
    }
    if ((m = trimmed.match(/^use\s+"([^"]+)"/))) {
      const col = raw.indexOf(m[1]);
      symbols.push({
        name: m[1], kind: 'module', line: idx, col, detail: 'use "' + m[1] + '"',
      });
    }
  });
  return symbols;
}

function findDefinition(source, line, character, uriPath) {
  const lines = source.split(/\n/);
  const raw = lines[line] || '';
  const at = wordAt(raw, character);
  const symbols = collectSymbols(source);
  if (at) {
    const sameFn = [];
    // Prefer the nearest definition at or before this line, then any later one.
    let best = null;
    for (const s of symbols) {
      if (s.name !== at.word || s.kind === 'module') continue;
      if (!best) best = s;
      else if (s.line <= line && (best.line > line || s.line >= best.line)) best = s;
    }
    if (best) {
      return {
        uriPath,
        range: {
          start: { line: best.line, character: Math.max(0, best.col) },
          end: { line: best.line, character: Math.max(0, best.col) + best.name.length },
        },
      };
    }
  }
  const use = raw.match(/use\s+"([^"]+)"/);
  if (use && uriPath) {
    const base = path.dirname(uriPath);
    const guesses = [
      path.join(base, use[1]),
      path.join(base, use[1] + '.upi'),
      path.join(base, 'upi_modules', use[1], 'main.upi'),
      path.join(base, '..', 'stdlib', use[1] + '.upi'),
    ];
    for (const g of guesses) {
      if (fs.existsSync(g)) {
        return {
          uriPath: g,
          range: { start: { line: 0, character: 0 }, end: { line: 0, character: 0 } },
        };
      }
    }
  }
  return null;
}

function hoverInfo(source, line, character) {
  const lines = source.split(/\n/);
  const raw = lines[line] || '';
  const at = wordAt(raw, character);
  if (!at) return null;
  const symbols = collectSymbols(source);
  let best = null;
  for (const s of symbols) {
    if (s.name !== at.word) continue;
    if (!best || (s.line <= line && s.line >= best.line) || best.line > line) best = s;
  }
  if (best) {
    const kind = best.kind;
    const extra = best.signature || best.detail;
    return {
      contents: { kind: 'markdown', value: '```upi\n' + extra + '\n```\n\n*' + kind + '*' },
      range: {
        start: { line, character: at.start },
        end: { line, character: at.end },
      },
    };
  }
  if (BUILTINS[at.word]) {
    return {
      contents: { kind: 'markdown', value: '**' + at.word + '** — ' + BUILTINS[at.word] },
      range: {
        start: { line, character: at.start },
        end: { line, character: at.end },
      },
    };
  }
  return null;
}

function analyze(source, uriPath, upiBin) {
  const native = nativeCheckDiagnostics(source, uriPath, upiBin);
  const diagnostics = native !== null ? native : parseDiagnostics(source, uriPath);
  return { diagnostics, symbols: collectSymbols(source) };
}

module.exports = {
  analyze, parseDiagnostics, nativeCheckDiagnostics,
  collectSymbols, findDefinition, hoverInfo, wordAt, BUILTINS,
};
