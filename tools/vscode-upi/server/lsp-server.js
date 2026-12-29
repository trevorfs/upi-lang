#!/usr/bin/env node
'use strict';

/* Lightweight Upi language server: diagnostics, hover, go-to-definition.
   Speaks LSP over stdio with Content-Length framing. */

const fs = require('fs');
const path = require('path');
const { analyze, findDefinition, hoverInfo } = require('./analyze');

const docs = new Map();
let upiBin = process.env.UPI_BIN || '';

function uriToPath(uri) {
  if (!uri) return '';
  if (uri.startsWith('file://')) {
    let p = decodeURIComponent(uri.slice('file://'.length));
    if (/^\/[A-Za-z]:/.test(p)) p = p.slice(1);
    return p;
  }
  return uri;
}

function pathToUri(p) {
  const abs = path.resolve(p);
  return 'file://' + abs.split(path.sep).map(encodeURIComponent).join('/');
}

function findUpiBin(hint) {
  const candidates = [];
  if (hint) candidates.push(hint);
  if (upiBin) candidates.push(upiBin);
  candidates.push(path.join(process.cwd(), 'native', 'upi'));
  candidates.push('upi');
  for (const c of candidates) {
    if (!c) continue;
    if (c === 'upi') return c;
    try { if (fs.existsSync(c)) return c; } catch (_) {}
  }
  return '';
}

function send(msg) {
  const body = Buffer.from(JSON.stringify(msg), 'utf8');
  process.stdout.write('Content-Length: ' + body.length + '\r\n\r\n');
  process.stdout.write(body);
}

function publish(uri) {
  const doc = docs.get(uri);
  if (!doc) return;
  const result = analyze(doc.text, uriToPath(uri), findUpiBin());
  send({
    jsonrpc: '2.0',
    method: 'textDocument/publishDiagnostics',
    params: { uri, diagnostics: result.diagnostics },
  });
}

function handle(msg) {
  if (msg.method === 'initialize') {
    const opts = (msg.params && msg.params.initializationOptions) || {};
    if (opts.upiPath) upiBin = opts.upiPath;
    send({
      jsonrpc: '2.0',
      id: msg.id,
      result: {
        capabilities: {
          textDocumentSync: 1,
          hoverProvider: true,
          definitionProvider: true,
        },
        serverInfo: { name: 'upi-lsp', version: '0.7.0' },
      },
    });
    return;
  }
  if (msg.method === 'initialized') return;
  if (msg.method === 'shutdown') {
    send({ jsonrpc: '2.0', id: msg.id, result: null });
    return;
  }
  if (msg.method === 'exit') process.exit(0);
  if (msg.method === 'textDocument/didOpen') {
    const d = msg.params.textDocument;
    docs.set(d.uri, { text: d.text, version: d.version });
    publish(d.uri);
    return;
  }
  if (msg.method === 'textDocument/didChange') {
    const d = msg.params.textDocument;
    const change = msg.params.contentChanges && msg.params.contentChanges[0];
    if (change) docs.set(d.uri, { text: change.text, version: d.version });
    publish(d.uri);
    return;
  }
  if (msg.method === 'textDocument/didClose') {
    docs.delete(msg.params.textDocument.uri);
    send({
      jsonrpc: '2.0',
      method: 'textDocument/publishDiagnostics',
      params: { uri: msg.params.textDocument.uri, diagnostics: [] },
    });
    return;
  }
  if (msg.method === 'textDocument/hover') {
    const uri = msg.params.textDocument.uri;
    const doc = docs.get(uri);
    const pos = msg.params.position;
    const hover = doc ? hoverInfo(doc.text, pos.line, pos.character) : null;
    send({ jsonrpc: '2.0', id: msg.id, result: hover });
    return;
  }
  if (msg.method === 'textDocument/definition') {
    const uri = msg.params.textDocument.uri;
    const doc = docs.get(uri);
    const pos = msg.params.position;
    const def = doc ? findDefinition(doc.text, pos.line, pos.character, uriToPath(uri)) : null;
    let result = null;
    if (def) {
      result = {
        uri: def.uriPath === uriToPath(uri) ? uri : pathToUri(def.uriPath),
        range: def.range,
      };
    }
    send({ jsonrpc: '2.0', id: msg.id, result });
    return;
  }
  if (msg.id !== undefined) {
    send({ jsonrpc: '2.0', id: msg.id, result: null });
  }
}

let buffer = Buffer.alloc(0);
process.stdin.on('data', chunk => {
  buffer = Buffer.concat([buffer, chunk]);
  for (;;) {
    const headerEnd = buffer.indexOf('\r\n\r\n');
    if (headerEnd < 0) return;
    const header = buffer.slice(0, headerEnd).toString('utf8');
    const match = header.match(/Content-Length:\s*(\d+)/i);
    if (!match) { buffer = buffer.slice(headerEnd + 4); continue; }
    const len = parseInt(match[1], 10);
    const start = headerEnd + 4;
    if (buffer.length < start + len) return;
    const body = buffer.slice(start, start + len).toString('utf8');
    buffer = buffer.slice(start + len);
    try { handle(JSON.parse(body)); }
    catch (e) { /* ignore malformed */ }
  }
});
process.stdin.on('end', () => process.exit(0));
