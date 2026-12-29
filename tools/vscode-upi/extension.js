'use strict';

const vscode = require('vscode');
const { spawn } = require('child_process');
const path = require('path');

let client = null;

function startClient(context) {
  const config = vscode.workspace.getConfiguration('upi');
  const upiPath = config.get('executablePath') || 'upi';
  const serverPath = path.join(context.extensionPath, 'server', 'lsp-server.js');
  const proc = spawn(process.execPath, [serverPath], {
    stdio: ['pipe', 'pipe', 'pipe'],
    env: Object.assign({}, process.env, { UPI_BIN: upiPath }),
  });
  const diagnostics = vscode.languages.createDiagnosticCollection('upi');
  context.subscriptions.push(diagnostics);

  let nextId = 1;
  const pending = new Map();
  let buffer = Buffer.alloc(0);

  function send(msg) {
    const body = Buffer.from(JSON.stringify(msg), 'utf8');
    proc.stdin.write('Content-Length: ' + body.length + '\r\n\r\n');
    proc.stdin.write(body);
  }
  function request(method, params) {
    const id = nextId++;
    send({ jsonrpc: '2.0', id, method, params });
    return new Promise((resolve, reject) => pending.set(id, { resolve, reject }));
  }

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
      let msg;
      try { msg = JSON.parse(body); } catch (_) { continue; }
      if (msg.id !== undefined && pending.has(msg.id)) {
        pending.get(msg.id).resolve(msg.result);
        pending.delete(msg.id);
      } else if (msg.method === 'textDocument/publishDiagnostics') {
        const uri = vscode.Uri.parse(msg.params.uri);
        const diags = (msg.params.diagnostics || []).map(d => {
          const range = new vscode.Range(
            d.range.start.line, d.range.start.character,
            d.range.end.line, d.range.end.character);
          const item = new vscode.Diagnostic(range, d.message,
            d.severity === 2 ? vscode.DiagnosticSeverity.Warning
                             : vscode.DiagnosticSeverity.Error);
          item.source = d.source || 'upi';
          return item;
        });
        diagnostics.set(uri, diags);
      }
    }
  });

  proc.stderr.on('data', data => {
    console.error('[upi-lsp]', data.toString());
  });

  function syncDoc(doc, method) {
    if (doc.languageId !== 'upi') return;
    if (method === 'open') {
      send({
        jsonrpc: '2.0', method: 'textDocument/didOpen',
        params: { textDocument: { uri: doc.uri.toString(), languageId: 'upi',
                                  version: doc.version, text: doc.getText() } },
      });
    } else if (method === 'change') {
      send({
        jsonrpc: '2.0', method: 'textDocument/didChange',
        params: { textDocument: { uri: doc.uri.toString(), version: doc.version },
                  contentChanges: [{ text: doc.getText() }] },
      });
    } else {
      send({
        jsonrpc: '2.0', method: 'textDocument/didClose',
        params: { textDocument: { uri: doc.uri.toString() } },
      });
      diagnostics.delete(doc.uri);
    }
  }

  request('initialize', {
    processId: process.pid,
    rootUri: vscode.workspace.workspaceFolders && vscode.workspace.workspaceFolders[0]
      ? vscode.workspace.workspaceFolders[0].uri.toString() : null,
    capabilities: {},
    initializationOptions: { upiPath },
  }).then(() => {
    send({ jsonrpc: '2.0', method: 'initialized', params: {} });
    vscode.workspace.textDocuments.forEach(doc => syncDoc(doc, 'open'));
  });

  context.subscriptions.push(
    vscode.workspace.onDidOpenTextDocument(doc => syncDoc(doc, 'open')),
    vscode.workspace.onDidChangeTextDocument(e => syncDoc(e.document, 'change')),
    vscode.workspace.onDidCloseTextDocument(doc => syncDoc(doc, 'close')),
    vscode.languages.registerHoverProvider('upi', {
      provideHover(doc, pos) {
        return request('textDocument/hover', {
          textDocument: { uri: doc.uri.toString() },
          position: { line: pos.line, character: pos.character },
        }).then(result => {
          if (!result) return null;
          const value = result.contents && result.contents.value
            ? result.contents.value : String(result.contents || '');
          return new vscode.Hover(new vscode.MarkdownString(value));
        });
      },
    }),
    vscode.languages.registerDefinitionProvider('upi', {
      provideDefinition(doc, pos) {
        return request('textDocument/definition', {
          textDocument: { uri: doc.uri.toString() },
          position: { line: pos.line, character: pos.character },
        }).then(result => {
          if (!result) return null;
          const target = vscode.Uri.parse(result.uri);
          const range = new vscode.Range(
            result.range.start.line, result.range.start.character,
            result.range.end.line, result.range.end.character);
          return new vscode.Location(target, range);
        });
      },
    }),
    { dispose() { try { proc.kill(); } catch (_) {} } },
  );

  client = { proc, request };
}

function activate(context) {
  startClient(context);
}

function deactivate() {
  if (client && client.proc) {
    try { client.proc.kill(); } catch (_) {}
  }
}

module.exports = { activate, deactivate };
