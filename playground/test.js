/* Playground tests: run every native test case and example through the
   JS interpreter and compare with the expected output. Usage: node test.js */
'use strict';
const fs = require('fs');
const path = require('path');
const Upi = require('./upi.js');
const root = path.join(__dirname, '..');
let passed = 0, failed = 0;
function check(name, fn) {
  try { fn(); console.log('PASS', name); passed++; }
  catch (e) { console.log('FAIL', name, '-', e.message); failed++; }
}
function eq(actual, expected, what) {
  if (actual !== expected)
    throw new Error(`${what}\nexpected:\n${expected}got:\n${actual}`);
}
// native test suite: tests/*.upi with .out (and .err = must fail)
for (const file of fs.readdirSync(path.join(root, 'tests')).filter(f => f.endsWith('.upi')).sort()) {
  const base = file.replace(/\.upi$/, '');
  const src = fs.readFileSync(path.join(root, 'tests', file), 'utf8');
  const expected = fs.readFileSync(path.join(root, 'tests', base + '.out'), 'utf8');
  const mustFail = fs.existsSync(path.join(root, 'tests', base + '.err'));
  check('tests/' + base, () => {
    let out = null, err = null;
    try { out = Upi.run(src).output; } catch (e) { err = e; }
    if (mustFail && !err) throw new Error('expected an error, program succeeded');
    if (!mustFail && err) throw err;
    if (out !== null) eq(out, expected, 'output mismatch');
  });
}
// examples (guess needs input; files uses the virtual file system)
const examples = {
  hello: 'Hello lopan\n5\nfive wins\nUpi lives\nUpi lives\nUpi lives\n',
  balance: 'balance 260\nhealthy\n',
  fib: '0\n1\n1\n2\n3\n5\n8\n13\n21\n34\n',
  lists: '[10, 20, 30, 40]\ncount 4\nsecond 20\ntotal 100\nhas 30\n',
  text: 'LOPAN\n5\nstarts with lo\nupi\n["red", "green", "blue"]\nred + green + blue\n',
  files: 'hello from Upi\nsecond line\n\nlines 2\nsecond line\nfile is there\n',
  json: 'lopan 30\n{"name":"lopan","age":31,"city":"Medan"}\n{"name": "upi", "version": 4}\n',
  date: 'start 2026-12-28 00:00:00 UTC\ndeadline 2027-01-04 Monday\ndays left 7\nmeeting 20:55:18\n',
};
for (const [name, expected] of Object.entries(examples)) {
  check('examples/' + name, () => {
    const src = fs.readFileSync(path.join(root, 'examples', name + '.upi'), 'utf8');
    eq(Upi.run(src).output, expected, 'output mismatch');
  });
}
check('examples/guess (input 3, 9, 7)', () => {
  const src = fs.readFileSync(path.join(root, 'examples', 'guess.upi'), 'utf8');
  eq(Upi.run(src, { input: ['3', '9', '7'] }).output, 'too small\ntoo big\ncorrect\n', 'output mismatch');
});
check('http is native only, clear error in playground', () => {
  let err = null;
  try { Upi.run('let reply be http get "http://127.0.0.1:8765/hello"\n'); }
  catch (e) { err = e; }
  if (!err || !/http get\/post is native only/.test(err.message))
    throw new Error('expected native-only http error, got ' + err);
});
check('serve website is native only, clear error in playground', () => {
  let err = null;
  try { Upi.run('to handle request:\n    give "<h1>hi</h1>"\nserve website on port 8080 with handle\n'); }
  catch (e) { err = e; }
  if (!err || !/serve website is native only/.test(err.message))
    throw new Error('expected native-only serve website error, got ' + err);
});
check('use is native only, clear error in playground', () => {
  let err = null;
  try { Upi.run('use "greet"\nshow greet "lopan"\n'); }
  catch (e) { err = e; }
  if (!err || !/use is native only/.test(err.message))
    throw new Error('expected native-only use error, got ' + err);
});
check('exit stops the program with a code', () => {
  const r = Upi.run('show "before"\nexit with 3\nshow "after"\n');
  if (r.output !== 'before\n' || r.exitCode !== 3)
    throw new Error('bad exit result ' + JSON.stringify(r));
});
check('runaway loop hits safety cap, does not hang', () => {
  let err = null;
  try { Upi.run('while 1:\n    show "x"\n'); } catch (e) { err = e; }
  if (!err || !/safety cap/.test(err.message)) throw new Error('expected safety cap error, got ' + err);
});
// index.html must work as a single file: file previews/shares may serve only
// the HTML, so an external upi.js never loads and Run fails in Safari with
// "Can't find variable: Upi". The interpreter must be inlined, in sync.
check('index.html inlines the interpreter (single-file playground)', () => {
  const html = fs.readFileSync(path.join(__dirname, 'index.html'), 'utf8');
  if (/<script[^>]+src=/.test(html))
    throw new Error('index.html references an external script; run node build.js');
  const interpreter = fs.readFileSync(path.join(__dirname, 'upi.js'), 'utf8');
  if (!html.includes(interpreter))
    throw new Error('inlined interpreter is out of sync with upi.js; run node build.js');
  const wasmLoader = fs.readFileSync(path.join(__dirname, 'upi-wasm.js'), 'utf8');
  if (!html.includes(wasmLoader))
    throw new Error('inlined wasm loader is out of sync with upi-wasm.js; run node build.js');
  // run the inlined script alone (no external files) like a browser preview
  const vm = require('vm');
  const scripts = [...html.matchAll(/<script>([\s\S]*?)<\/script>/g)].map(m => m[1]);
  const sandbox = {};
  sandbox.self = sandbox;
  vm.runInNewContext(scripts[0], sandbox);
  const balance = 'let balance be 100\nlet income be 250\nlet expense be 90\n' +
    'let balance be balance + income - expense\nshow "balance" then balance\n' +
    'when balance > 200:\n    show "healthy"\notherwise:\n    show "tight"\n';
  eq(sandbox.Upi.run(balance, { input: ['Tight'] }).output,
     'balance 260\nhealthy\n', 'inlined balance output mismatch');
});
check('chosen logo is inlined (single-file playground)', () => {
  const html = fs.readFileSync(path.join(__dirname, 'index.html'), 'utf8');
  if (!html.includes('<link rel="icon" href="data:image/svg+xml,'))
    throw new Error('favicon logo is not an inlined data URI');
  if (!/<img src="data:image\/svg\+xml,[^"]+" alt="Upi logo"/.test(html))
    throw new Error('header logo is not an inlined data URI');
  if (/<img[^>]+src="(?!data:)/.test(html))
    throw new Error('index.html references an external image');
});
console.log(`${passed} passed, ${failed} failed`);
process.exit(failed ? 1 : 0);
