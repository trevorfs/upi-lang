#!/usr/bin/env node
/* Automated tests for the Upi LSP handlers (diagnostics, hover, definition). */
'use strict';

const { spawn } = require('child_process');
const path = require('path');
const fs = require('fs');

const root = path.join(__dirname, '..');
const server = path.join(root, 'tools', 'vscode-upi', 'server', 'lsp-server.js');
const upiBin = fs.existsSync(path.join(root, 'native', 'upi'))
  ? path.join(root, 'native', 'upi') : '';

let passed = 0, failed = 0;
function check(name, cond, detail) {
  if (cond) { console.log('PASS', name); passed++; }
  else { console.log('FAIL', name, detail || ''); failed++; }
}

function rpcClient() {
  const proc = spawn(process.execPath, [server], {
    stdio: ['pipe', 'pipe', 'pipe'],
    env: Object.assign({}, process.env, upiBin ? { UPI_BIN: upiBin } : {}),
    cwd: root,
  });
  let nextId = 1;
  const pending = new Map();
  const notes = [];
  let buffer = Buffer.alloc(0);
  proc.stdout.on('data', chunk => {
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
      const msg = JSON.parse(body);
      if (msg.id !== undefined && pending.has(msg.id)) {
        pending.get(msg.id)(msg);
        pending.delete(msg.id);
      } else notes.push(msg);
    }
  });
  function send(msg) {
    const body = Buffer.from(JSON.stringify(msg), 'utf8');
    proc.stdin.write('Content-Length: ' + body.length + '\r\n\r\n');
    proc.stdin.write(body);
  }
  function request(method, params) {
    const id = nextId++;
    send({ jsonrpc: '2.0', id, method, params });
    return new Promise(resolve => pending.set(id, resolve));
  }
  function waitNote(method, timeoutMs) {
    const start = Date.now();
    return new Promise((resolve, reject) => {
      const tick = () => {
        const i = notes.findIndex(n => n.method === method);
        if (i >= 0) return resolve(notes.splice(i, 1)[0]);
        if (Date.now() - start > (timeoutMs || 3000))
          return reject(new Error('timeout waiting for ' + method));
        setTimeout(tick, 20);
      };
      tick();
    });
  }
  return { proc, send, request, waitNote, notes };
}

async function main() {
  const c = rpcClient();
  const init = await c.request('initialize', {
    processId: process.pid, capabilities: {},
    initializationOptions: upiBin ? { upiPath: upiBin } : {},
  });
  check('lsp-initialize', init.result && init.result.capabilities.hoverProvider
        && init.result.capabilities.definitionProvider);
  c.send({ jsonrpc: '2.0', method: 'initialized', params: {} });

  const uri = 'file:///tmp/upi-lsp-test.upi';
  const good = 'to add a as number and b as number giving number:\n    give a + b\nshow add(2, 3)\n';
  c.send({
    jsonrpc: '2.0', method: 'textDocument/didOpen',
    params: { textDocument: { uri, languageId: 'upi', version: 1, text: good } },
  });
  const diagOk = await c.waitNote('textDocument/publishDiagnostics');
  check('lsp-diagnostics-clean', diagOk.params.diagnostics.length === 0,
        JSON.stringify(diagOk.params.diagnostics));

  const hoverFn = await c.request('textDocument/hover', {
    textDocument: { uri }, position: { line: 2, character: 6 },
  });
  check('lsp-hover-function', hoverFn.result &&
        /add/.test(JSON.stringify(hoverFn.result)),
        JSON.stringify(hoverFn.result));

  const hoverBuiltin = await c.request('textDocument/hover', {
    textDocument: { uri: 'file:///tmp/upi-lsp-builtin.upi' },
    position: { line: 0, character: 1 },
  });
  // open a builtin document
  c.send({
    jsonrpc: '2.0', method: 'textDocument/didOpen',
    params: { textDocument: { uri: 'file:///tmp/upi-lsp-builtin.upi', languageId: 'upi',
                              version: 1, text: 'show length of "hi"\n' } },
  });
  await c.waitNote('textDocument/publishDiagnostics');
  const hoverLen = await c.request('textDocument/hover', {
    textDocument: { uri: 'file:///tmp/upi-lsp-builtin.upi' },
    position: { line: 0, character: 6 },
  });
  check('lsp-hover-builtin', hoverLen.result &&
        /length/.test(JSON.stringify(hoverLen.result)),
        JSON.stringify(hoverLen.result));

  const def = await c.request('textDocument/definition', {
    textDocument: { uri }, position: { line: 2, character: 6 },
  });
  check('lsp-goto-function', def.result && def.result.range.start.line === 0,
        JSON.stringify(def.result));

  const defParam = await c.request('textDocument/definition', {
    textDocument: { uri }, position: { line: 1, character: 10 },
  });
  check('lsp-goto-parameter', defParam.result && defParam.result.range.start.line === 0,
        JSON.stringify(defParam.result));

  const badUri = 'file:///tmp/upi-lsp-bad.upi';
  c.send({
    jsonrpc: '2.0', method: 'textDocument/didOpen',
    params: { textDocument: { uri: badUri, languageId: 'upi', version: 1,
                              text: 'let n as number be "x"\nshow n\n' } },
  });
  const diagBad = await c.waitNote('textDocument/publishDiagnostics');
  check('lsp-diagnostics-type-error',
        diagBad.params.diagnostics.length >= 1 &&
        /type mismatch|unknown type|expects/.test(diagBad.params.diagnostics[0].message),
        JSON.stringify(diagBad.params.diagnostics));
  check('lsp-diagnostics-range',
        diagBad.params.diagnostics[0] &&
        diagBad.params.diagnostics[0].range.start.line === 0,
        JSON.stringify(diagBad.params.diagnostics));

  const parseUri = 'file:///tmp/upi-lsp-parse.upi';
  c.send({
    jsonrpc: '2.0', method: 'textDocument/didOpen',
    params: { textDocument: { uri: parseUri, languageId: 'upi', version: 1,
                              text: 'when 5 > :\n    show 1\n' } },
  });
  const diagParse = await c.waitNote('textDocument/publishDiagnostics');
  check('lsp-diagnostics-parse-error', diagParse.params.diagnostics.length >= 1,
        JSON.stringify(diagParse.params.diagnostics));

  await c.request('shutdown', {});
  c.send({ jsonrpc: '2.0', method: 'exit' });
  c.proc.kill();
  console.log(passed + ' passed, ' + failed + ' failed');
  process.exit(failed ? 1 : 0);
}

main().catch(err => {
  console.error(err);
  process.exit(1);
});
