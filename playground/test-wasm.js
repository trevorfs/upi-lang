/* WASM engine tests: run every native test case through
 * playground/upi.wasm (built by ./build-wasm.sh) using the same
 * WASI shim the browser uses, and compare with expected output.
 * Skips cleanly when upi.wasm has not been built. Usage: node test-wasm.js */
'use strict';
const fs = require('fs');
const path = require('path');
const wasmPath = path.join(__dirname, 'upi.wasm');
if (!fs.existsSync(wasmPath)) {
  console.log('SKIP wasm tests (playground/upi.wasm not built; run ./build-wasm.sh)');
  process.exit(0);
}
const UpiWasm = require('./upi-wasm.js');
const root = path.join(__dirname, '..');
(async () => {
  const engine = await UpiWasm.load(fs.readFileSync(wasmPath));
  let passed = 0, failed = 0;
  for (const file of fs.readdirSync(path.join(root, 'tests'))
      .filter(f => f.endsWith('.upi')).sort()) {
    const base = file.replace(/\.upi$/, '');
    const src = fs.readFileSync(path.join(root, 'tests', file), 'utf8');
    const expected = fs.readFileSync(path.join(root, 'tests', base + '.out'), 'utf8');
    const mustFail = fs.existsSync(path.join(root, 'tests', base + '.err'));
    try {
      const result = await engine.run(src);
      if (mustFail) throw new Error('expected an error, program succeeded');
      if (result.output !== expected)
        throw new Error(`output mismatch\nexpected:\n${expected}got:\n${result.output}`);
      console.log('PASS wasm tests/' + base); passed++;
    } catch (e) {
      if (mustFail && !/expected an error/.test(e.message)) {
        console.log('PASS wasm tests/' + base); passed++;
      } else {
        console.log('FAIL wasm tests/' + base, '-', e.message); failed++;
      }
    }
  }
  const checks = [
    ['ask input', 'ask guess\nshow guess\n', { input: ['7'] }, '7\n'],
    ['virtual files',
     'write "hello\\n" to file "note.txt"\nshow read file "note.txt"\n',
     {}, 'hello\n\n'],
  ];
  for (const [name, src, options, expected] of checks) {
    try {
      const result = await engine.run(src, options);
      if (result.output !== expected) throw new Error('got ' + JSON.stringify(result.output));
      console.log('PASS wasm ' + name); passed++;
    } catch (e) { console.log('FAIL wasm ' + name, '-', e.message); failed++; }
  }
  try {
    await engine.run('let r be http get "http://127.0.0.1/hello"\n');
    console.log('FAIL wasm http native-only'); failed++;
  } catch (e) {
    if (/http get\/post is native only/.test(e.message)) {
      console.log('PASS wasm http native-only'); passed++;
    } else { console.log('FAIL wasm http native-only -', e.message); failed++; }
  }
  console.log(`${passed} passed, ${failed} failed`);
  process.exit(failed ? 1 : 0);
})();
