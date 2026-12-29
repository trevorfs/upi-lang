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
// --- language alignment with native: otherwise when, break/continue,
// try/otherwise error, short-circuit logic, lexical scoping,
// contextual keywords, number/text/substring, copy-on-write ---
function runEq(src, expected) {
  eq(Upi.run(src).output, expected, 'output mismatch');
}
function runErr(src, pattern) {
  let err = null;
  try { Upi.run(src); } catch (e) { err = e; }
  if (!err || !pattern.test(err.message))
    throw new Error(`expected error matching ${pattern}, got ${err && err.message}`);
}
check('otherwise when chains (else-if)', () => {
  const grade = n => `let score be ${n}\nwhen score >= 90:\n    show "A"\n` +
    'otherwise when score >= 80:\n    show "B"\n' +
    'otherwise when score >= 70:\n    show "C"\notherwise:\n    show "D"\n';
  runEq(grade(95), 'A\n'); runEq(grade(85), 'B\n');
  runEq(grade(75), 'C\n'); runEq(grade(10), 'D\n');
  // nested chain keeps its own otherwise
  runEq('let x be 2\nwhen x > 0:\n    when x == 1:\n        show "one"\n' +
        '    otherwise when x == 2:\n        show "two"\n    otherwise:\n        show "many"\n' +
        'otherwise:\n    show "neg"\n', 'two\n');
  runErr('otherwise:\n    show 1\n', /line 1 column \d+: "otherwise" without a matching/);
  runErr('when 0:\n    show 1\notherwise:\n    show 2\notherwise when 1:\n    show 3\n',
         /line 5 column \d+: "otherwise" without a matching/);
});
check('break and continue in while/repeat/for each', () => {
  runEq('let i be 0\nwhile 1:\n    let i be i + 1\n    when i == 3:\n        continue\n' +
        '    when i > 5:\n        break\n    show i\n', '1\n2\n4\n5\n');
  runEq('let total be 0\nlet i be 0\nrepeat 5 times:\n    let i be i + 1\n' +
        '    when i == 3:\n        continue\n    let total be total + i\nshow total\n', '12\n');
  // break leaves only the innermost loop
  runEq('for each a in list of 1 and 2 and 3:\n    for each b in list of 10 and 20 and 30:\n' +
        '        when b == 20:\n            break\n        show a then b\n',
        '1 10\n2 10\n3 10\n');
  runErr('break\n', /line 1 column \d+: "break" outside a loop/);
  runErr('continue\n', /line 1 column \d+: "continue" outside a loop/);
  // a function defined inside a loop still cannot break it
  runErr('repeat 3 times:\n    to f:\n        break\n    show f\n',
         /line 3 column \d+: "break" outside a loop/);
});
check('try catches runtime errors into error (otherwise error: and otherwise:)', () => {
  runEq('try:\n    show 1 / 0\notherwise error:\n    show "caught" then error\nshow "after"\n',
        'caught division by zero\nafter\n');
  runEq('try:\n    show missing\notherwise problem:\n    show problem\n',
        'unknown name "missing"\n');
  runEq('try:\n    show 1 / 0\notherwise:\n    show "plain"\n', 'plain\n');
  runEq('try:\n    show "fine"\notherwise error:\n    show "no"\n', 'fine\n');
  // nested try: inner handler runs, later error reaches the outer one
  runEq('try:\n    try:\n        show 1 / 0\n    otherwise error:\n        show "inner"\n' +
        '    show missing\notherwise error:\n    show "outer"\n', 'inner\nouter\n');
  // give/break/exit are not errors and pass through try
  runEq('to f:\n    try:\n        give 7\n    otherwise error:\n        give 9\nshow f\n', '7\n');
  runEq('let i be 0\nwhile 1:\n    let i be i + 1\n    try:\n        when i == 2:\n            break\n' +
        '    otherwise error:\n        show "no"\nshow i\n', '2\n');
  const r = Upi.run('try:\n    exit with 3\notherwise error:\n    show "no"\n');
  if (r.output !== '' || r.exitCode !== 3) throw new Error('exit through try failed');
  runErr('try:\n    show 1\nshow 2\n', /"try" needs an "otherwise" block/);
  runEq('try:\n    show 1 / 0\notherwise problem:\n    show "caught" then problem\n',
        'caught division by zero\n');
});
check('and/or short-circuit, and binds tighter than or', () => {
  runEq('show 0 and missing\nshow 1 or missing\nshow 1 or 0 and missing\n', '0\n1\n1\n');
  runEq('show 1 or 0 and 0\nshow 0 and 1 or 1\n', '1\n1\n');
  // right side with a side effect must not run when decided
  runEq('global calls be 0\nto side:\n    let calls be calls + 1\n    give 1\n' +
        'show 0 and side\nshow 1 or side\nshow calls\nshow 1 and side\nshow calls\n',
        '0\n1\n0\n1\n1\n');
});
check('lexical scoping: module/global reads, local writes', () => {
  // caller local never visible; module value is
  runEq('let x be "module"\nto readx:\n    give x\nto caller:\n    let x be "caller"\n' +
        '    give readx\nshow caller\n', 'module\n');
  runErr('to inner:\n    give secret\nto outer:\n    let secret be 1\n    give inner\nshow outer\n',
         /unknown name "secret"/);
  // module defined after the function, reassigned later: live read
  runEq('to readx:\n    give x\nlet x be 7\nshow readx\nlet x be 8\nshow readx\n', '7\n8\n');
  // writing a module (non-global) name inside a function stays local
  runEq('let count be 1\nto bump:\n    let count be 99\n    give count\nshow bump then count\n',
        '99 1\n');
  // mutating a module list inside a function edits a local copy
  runEq('let xs be list of 1 and 2\nto poke:\n    add 3 to xs\n    give xs\nshow poke\nshow xs\n',
        '[1, 2, 3]\n[1, 2]\n');
  // global writes and mutations do persist; a parameter shadows a global
  runEq('global counter be 5\nto f counter:\n    let counter be counter + 1\n    give counter\n' +
        'show f 10 then counter\n', '11 5\n');
  runEq('global xs be list of 1\nlet ys be xs\nto poke:\n    add 2 to xs\npoke\nshow xs then ys\n',
        '[1, 2] [1]\n');
});
check('contextual keywords: length/date/item etc. as variables', () => {
  runEq('let length be 5\nlet date be 10\nlet item be 3\n' +
        'show length then date then item\nshow length + date - item\nshow item - 1\n',
        '5 10 3\n12\n2\n');
  // builtin forms still win when unambiguous
  runEq('let length be 5\nlet xs be list of 7 and 8\n' +
        'show length of xs then item 2 of xs then length\nshow date "2026-12-28"\n',
        '2 8 5\n2026-12-28 00:00:00 UTC\n');
  runEq('to f length and date and item:\n    give length + date + item\nshow f(1, 2, 3)\n', '6\n');
  runEq('for each item in list of 10 and 20:\n    show item\n', '10\n20\n');
  runEq('let text be "hi"\nlet number be 5\nlet list be 6\nlet record be 7\n' +
        'show text then number then list + record\nshow list of 1 and 2\nshow record with a 1\n',
        'hi 5 13\n[1, 2]\n{"a": 1}\n');
  runEq('let now be 5\nshow now\n', '5\n');
});
check('number of / text of / substring of ... from ... to ...', () => {
  runEq('show number of "42" + 1\nshow number of " -3.5 "\nshow number of 7\n', '43\n-3.5\n7\n');
  runErr('show number of "42abc"\n', /line 1 column \d+: that text is not a number/);
  runErr('show number of ""\n', /that text is not a number/);
  runEq('show text of 42 + "!"\nshow text of "hi"\nshow text of nothing\n' +
        'show text of list of 1 and 2\n', '42!\nhi\nnothing\n[1, 2]\n');
  runEq('let name be "lopan"\nshow substring of name from 2 to 4\n' +
        'show substring of name from 1 + 1 to length of name\n' +
        'show substring of name from 1 to 1 then substring of name from 5 to 5\n',
        'opa\nopan\nl n\n');
  runErr('show substring of "abc" from 2 to 9\n',
         /substring from 2 to 9 is out of range for text of length 3/);
  runErr('show substring of "abc" from 0 to 2\n', /substring from 0 to 2 is out of range/);
  runErr('show substring of "abc" from 3 to 2\n', /substring from 3 to 2 is out of range/);
});
check('copy-on-write: aliases never see each other\'s edits', () => {
  runEq('let a be list of 1 and 2\nlet b be a\nadd 3 to b\nshow a then b\n', '[1, 2] [1, 2, 3]\n');
  runEq('let a be list of (list of 1)\nlet inner be item 1 of a\nadd 2 to inner\nshow a then inner\n',
        '[[1]] [1, 2]\n');
  runEq('let r be record with xs (list of 1)\nlet s be r\nset field "xs" of s to list of 9\n' +
        'show r then s\nlet ys be field "xs" of r\nadd 2 to ys\nshow r then ys\n',
        '{"xs": [1]} {"xs": [9]}\n{"xs": [1]} [1, 2]\n');
  // argument and return value are shared, not deep-copied, yet isolated
  runEq('let a be list of 1\nto poke xs:\n    add 2 to xs\n    give xs\nshow poke a\nshow a\n',
        '[1, 2]\n[1]\n');
  runEq('to make:\n    let xs be list of 1\n    give xs\nlet a be make\nlet b be a\nadd 2 to b\nshow a then b\n',
        '[1] [1, 2]\n');
  // concat/merge results share elements safely
  runEq('let a be list of (list of 1)\nlet b be a + list of 2\nlet inner be item 1 of b\n' +
        'add 9 to inner\nshow a then b\n', '[[1]] [[1], 2]\n');
  runEq('let a be list of (list of 1) and (list of 2)\nfor each xs in a:\n    add 9 to xs\nshow a\n',
        '[[1], [2]]\n');
});
check('errors carry line and function stack', () => {
  runErr('to inner:\n    give 1 / 0\nto outer:\n    give inner\nshow outer\n',
         /error line 2 column \d+: division by zero\n {2}called from inner at line 4 column \d+\n {2}called from outer at line 5 column \d+/);
  // in a handler, error is the bare message text
  runEq('to inner:\n    give 1 / 0\ntry:\n    show inner\notherwise error:\n    show error\n',
        'division by zero\n');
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
check('GitHub Pages links stay on github.com (docs are not deployed)', () => {
  const html = fs.readFileSync(path.join(__dirname, 'index.html'), 'utf8');
  if (html.includes('href="../'))
    throw new Error('index.html still has a ../ relative link that 404s on GitHub Pages');
  const started = 'href="https://github.com/trevorfs/upi-lang/blob/main/docs/GETTING-STARTED.md"';
  if (!html.includes(started))
    throw new Error('Getting started must link to the GitHub docs URL');
  if (!html.includes('href="https://github.com/trevorfs/upi-lang"'))
    throw new Error('playground header must link to the GitHub repo');
  if (!/target="_blank" rel="noopener"/.test(html))
    throw new Error('external playground links must use target=_blank rel=noopener');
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
