/* Upi Playground interpreter
   A JavaScript implementation of the Upi v0.5 sentence syntax for the
   browser. The native C interpreter in ../native/upi.c is the reference;
   this is a faithful subset (lists, records, JSON, text, files,
   dates/times in UTC) for trying Upi without installing anything.
   HTTP/HTTPS (http get/post), websites (serve website), and
   packages (use "...") are native
   only and are clear errors here. `arguments` is an empty list here.
   Files are virtual (in-memory) and loops have a safety cap so a runaway
   program cannot hang the tab.
   Semantics: lexical scoping (a function reads module/top-level and
   global names, never its caller's locals; writes are local unless the
   name is global), value semantics for lists/records via copy-on-write
   (assignment shares, mutation detaches a shallow copy first), and
   short-circuit `and`/`or` (`and` binds tighter than `or`), `not`
   looser than comparisons, and parentheses required for calls with
   two or more arguments. */
(function (root, factory) {
  const api = factory();
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.Upi = api;
})(typeof self !== 'undefined' ? self : this, function () {
  'use strict';
  const MAX_STEPS = 2000000;
  const MAX_CALL_DEPTH = 512;
  const MAX_SAFE = 9007199254740991;
  const TIME_UNITS = { second: 1, seconds: 1, minute: 60, minutes: 60,
    hour: 3600, hours: 3600, day: 86400, days: 86400,
    week: 604800, weeks: 604800 };

  class UpiError extends Error {
    constructor(message, line, col) {
      const c = col || (line ? 1 : 0);
      super(line ? `error line ${line} column ${c}: ${message}` : `error: ${message}`);
      this.baseMessage = message; // what `error` holds in a try handler
      this.line = line;
      this.col = c;
      this.frames = []; // {name, line, col} per function call, innermost first
      this.fatal = false; // playground safety cap: try must not catch it
    }
  }
  // Full text of an error: line, column, message, then the function call stack.
  function errorText(e) {
    if (!(e instanceof UpiError) || !e.frames.length) return e.message;
    const shown = e.frames.map(f =>
      `  called from ${f.name} at line ${f.line} column ${f.col || 1}`);
    return e.message + '\n' + shown.join('\n');
  }
  class GiveSignal { constructor(value, line) { this.value = value; this.line = line; } }
  class ExitSignal { constructor(code) { this.code = code; } }
  class BreakSignal { constructor(line) { this.line = line; } }
  class ContinueSignal { constructor(line) { this.line = line; } }

  // ---------- tokenizer ----------
  function tokenize(src, lineNo) {
    const tokens = [];
    let i = 0;
    while (i < src.length) {
      const c = src[i];
      if (c === ' ' || c === '\t' || c === '\r') { i++; continue; }
      if (c === '#') break;
      if (c === '"') {
        let j = i + 1, out = '';
        while (j < src.length && src[j] !== '"') {
          if (src[j] === '\\' && j + 1 < src.length) {
            const e = src[j + 1];
            out += e === 'n' ? '\n' : e === 't' ? '\t' : e;
            j += 2;
          } else { out += src[j]; j++; }
        }
        if (j >= src.length) throw new UpiError('unterminated text', lineNo);
        tokens.push({ type: 'string', value: out, col: i + 1 });
        i = j + 1; continue;
      }
      if (/[0-9]/.test(c) || (c === '.' && /[0-9]/.test(src[i + 1] || ''))) {
        let j = i;
        while (j < src.length && /[0-9.]/.test(src[j])) j++;
        const text = src.slice(i, j);
        const value = Number(text);
        if (!isFinite(value)) throw new UpiError('bad number ' + text, lineNo);
        if (Number.isInteger(value) && Math.abs(value) > MAX_SAFE)
          throw new UpiError('number too large to represent exactly', lineNo);
        tokens.push({ type: 'number', value, col: i + 1 });
        i = j; continue;
      }
      if (/[A-Za-z_]/.test(c)) {
        let j = i;
        while (j < src.length && /[A-Za-z0-9_]/.test(src[j])) j++;
        tokens.push({ type: 'word', value: src.slice(i, j), col: i + 1 });
        i = j; continue;
      }
      const two = src.slice(i, i + 2);
      if (['==', '!=', '>=', '<='].includes(two)) {
        tokens.push({ type: 'op', value: two, col: i + 1 }); i += 2; continue;
      }
      if ('+-*/%><(),:'.includes(c)) {
        tokens.push({ type: 'op', value: c, col: i + 1 }); i++; continue;
      }
      throw new UpiError('unexpected character ' + JSON.stringify(c), lineNo, i + 1);
    }
    return tokens;
  }

  // ---------- expression parser (recursive descent) ----------
  class ExprParser {
    constructor(tokens, lineNo, functions) {
      this.t = tokens; this.pos = 0; this.line = lineNo; this.functions = functions;
    }
    peek() { return this.t[this.pos]; }
    next() { return this.t[this.pos++]; }
    col() { const t = this.peek(); return t && t.col ? t.col : 1; }
    err(message) { throw new UpiError(message, this.line, this.col()); }
    atEnd() { return this.pos >= this.t.length; }
    isWord(w) { const t = this.peek(); return t && t.type === 'word' && t.value === w; }
    isOp(o) { const t = this.peek(); return t && t.type === 'op' && t.value === o; }
    peekAtIs(offset, w) {
      const t = this.t[this.pos + offset];
      return t && t.type === 'word' && t.value === w;
    }
    // Contextual keywords: a builtin word (length, date, item, ...)
    // only starts its builtin form when the following tokens make that
    // form unambiguous; otherwise it is an ordinary variable (or a
    // user function) name, so `let length be 5` then `show length`
    // works while `length of xs` still means the builtin.
    startsValueAt(offset, allowMinus) {
      const t = this.t[this.pos + offset];
      if (!t) return false;
      if (t.type === 'number' || t.type === 'string') return true;
      if (t.type === 'op') return t.value === '(' || (allowMinus && t.value === '-');
      return !['then', 'and', 'or', 'contains', 'starts', 'ends', 'matches',
               'with', 'of', 'to', 'from', 'by', 'in'].includes(t.value);
    }
    // Is there a top-level "of" ahead (before then/and/or)? Decides
    // `item 1 of xs` / `field "x" of r` (builtin) versus a variable
    // named item/field in arithmetic like `item - 1`.
    hasTopLevelOf() {
      let depth = 0;
      for (let i = this.pos + 1; i < this.t.length; i++) {
        const t = this.t[i];
        if (t.type === 'op' && t.value === '(') depth++;
        else if (t.type === 'op' && t.value === ')') { if (!depth) return false; depth--; }
        else if (depth === 0 && t.type === 'word') {
          if (t.value === 'of') return true;
          if (['then', 'and', 'or'].includes(t.value)) return false;
        }
      }
      return false;
    }
    expectWord(w) {
      if (!this.isWord(w)) this.err(`expected "${w}"`);
      this.next();
    }
    expectOp(o) {
      if (!this.isOp(o)) this.err(`expected "${o}"`);
      this.next();
    }
    parse() {
      const e = this.parseOr();
      if (!this.atEnd()) this.err('unexpected extra words');
      return e;
    }
    parseOr() {
      let left = this.parseAnd();
      while (this.isWord('or')) {
        this.next();
        left = { kind: 'binary', op: 'or', left, right: this.parseAnd(), line: this.line };
      }
      return left;
    }
    parseNot() {
      if (this.isWord('not')) {
        const nxt = this.t[this.pos + 1];
        const starts = nxt && (nxt.type === 'number' || nxt.type === 'string' ||
          (nxt.type === 'op' && ['(', '-', '+'].includes(nxt.value)) ||
          (nxt.type === 'word' && !['then', 'and', 'or', 'times'].includes(nxt.value)));
        if (starts || (nxt && nxt.type === 'word' && nxt.value === 'not')) {
          this.next();
          return { kind: 'not', expr: this.parseNot(), line: this.line };
        }
      }
      return this.parseComparison();
    }
    parseAnd() {
      let left = this.parseNot();
      while (this.isWord('and')) {
        this.next();
        left = { kind: 'binary', op: 'and', left, right: this.parseNot(), line: this.line };
      }
      return left;
    }
    parseComparison() {
      let left = this.parseAdditive();
      for (;;) {
        const t = this.peek();
        if (t && t.type === 'op' && ['==', '!=', '>', '<', '>=', '<='].includes(t.value)) {
          this.next();
          left = { kind: 'binary', op: t.value, left, right: this.parseAdditive(), line: this.line };
        } else if (this.isWord('contains')) {
          this.next();
          left = { kind: 'contains', left, right: this.parseAdditive(), line: this.line };
        } else if (this.isWord('starts') || this.isWord('ends')) {
          const which = this.next().value;
          this.expectWord('with');
          left = { kind: which + 'With', left, right: this.parseAdditive(), line: this.line };
        } else if (this.isWord('matches')) {
          this.next();
          left = { kind: 'matches', left, right: this.parseAdditive(), line: this.line };
        } else return left;
      }
    }
    parseAdditive() {
      let left = this.parseMultiplicative();
      while (this.isOp('+') || this.isOp('-')) {
        const op = this.next().value;
        left = { kind: 'binary', op, left, right: this.parseMultiplicative(), line: this.line };
      }
      return left;
    }
    parseMultiplicative() {
      let left = this.parseUnary();
      while (this.isOp('*') || this.isOp('/') || this.isOp('%')) {
        const op = this.next().value;
        left = { kind: 'binary', op, left, right: this.parseUnary(), line: this.line };
      }
      return left;
    }
    parseUnary() {
      if (this.isOp('-')) { this.next(); return { kind: 'negate', expr: this.parseUnary(), line: this.line }; }
      if (this.isWord('not')) {
        const nxt = this.t[this.pos + 1];
        const starts = nxt && (nxt.type === 'number' || nxt.type === 'string' ||
          (nxt.type === 'op' && ['(', '-', '+'].includes(nxt.value)) ||
          (nxt.type === 'word' && !['then', 'and', 'or', 'times'].includes(nxt.value)));
        if (starts || (nxt && nxt.type === 'word' && nxt.value === 'not')) {
          this.next();
          return { kind: 'not', expr: this.parseUnary(), line: this.line };
        }
      }
      const expr = this.parsePrimary();
      // A duration: 7 days, 2 hours. A plain number of seconds.
      const t = this.peek();
      const factor = t && t.type === 'word' ? TIME_UNITS[t.value] : undefined;
      if (factor !== undefined) {
        this.next();
        return { kind: 'binary', op: '*', left: expr,
                 right: { kind: 'number', value: factor, line: this.line },
                 line: this.line };
      }
      return expr;
    }
    // argument of a sentence call: additive level, stops before "and"
    parseArg() { return this.parseAdditive(); }
    parsePrimary() {
      const t = this.peek();
      if (!t) throw new UpiError('expected a value', this.line);
      if (t.type === 'number') { this.next(); return { kind: 'number', value: t.value, line: this.line }; }
      if (t.type === 'string') { this.next(); return { kind: 'string', value: t.value, line: this.line }; }
      if (this.isOp('(')) {
        this.next();
        const e = this.parseOr();
        this.expectOp(')');
        return e;
      }
      if (t.type !== 'word') throw new UpiError('expected a value', this.line);
      const word = t.value;
      if (word === 'true' || word === 'false') {
        this.next(); return { kind: 'number', value: word === 'true' ? 1 : 0, line: this.line };
      }
      if (word === 'nothing') {
        this.next();
        return { kind: 'nothing', line: this.line };
      }
      if (word === 'empty' && (this.peekAtIs(1, 'record') || this.peekAtIs(1, 'list'))) {
        this.next();
        if (this.isWord('record')) {
          this.next();
          return { kind: 'record', fields: [], line: this.line };
        }
        this.expectWord('list');
        return { kind: 'list', items: [], line: this.line };
      }
      if (word === 'record' && this.peekAtIs(1, 'with')) {
        // record with name "lopan" and age 30 (nest with parentheses)
        this.next(); this.expectWord('with');
        const fields = [];
        for (;;) {
          const key = this.peek();
          if (!key || (key.type !== 'word' && key.type !== 'string'))
            throw new UpiError('record with needs a field name', this.line);
          this.next();
          fields.push([key.value, this.parseArg()]);
          if (this.isWord('and')) { this.next(); continue; }
          break;
        }
        return { kind: 'record', fields, line: this.line };
      }
      const gpuAliases = { gpu_available: 'available', gpu_info: 'info',
        gpu_add: 'add', gpu_mul: 'multiply', gpu_multiply: 'multiply',
        gpu_dot: 'dot', gpu_sum: 'sum', gpu_relu: 'relu',
        gpu_matmul: 'matmul' };
      if (gpuAliases[word] !== undefined &&
          this.t[this.pos + 1] && this.t[this.pos + 1].type === 'op' &&
          this.t[this.pos + 1].value === '(') {
        // Call-style aliases: gpu_add(a, b) and friends. The
        // playground has no GPU, so these compute on the CPU in
        // float32, exactly like the native CPU fallback.
        const op = gpuAliases[word];
        this.next(); this.expectOp('(');
        const args = [];
        if (!this.isOp(')')) {
          args.push(this.parseOr());
          while (this.isOp(',')) { this.next(); args.push(this.parseOr()); }
        }
        this.expectOp(')');
        const arity = (op === 'available' || op === 'info') ? 0 :
          (op === 'sum' || op === 'relu') ? 1 : 2;
        if (args.length !== arity)
          this.err(`${word} needs ${arity} argument(s), got ${args.length}`);
        return { kind: 'gpu', op, args, line: this.line };
      }
      if (word === 'gpu' &&
          ['available', 'info', 'add', 'multiply', 'dot', 'sum',
           'relu', 'matmul'].some(op => this.peekAtIs(1, op))) {
        this.next();
        const op = this.next().value;
        if (op === 'available' || op === 'info')
          return { kind: 'gpu', op, args: [], line: this.line };
        if (op === 'sum' || op === 'relu')
          return { kind: 'gpu', op, args: [this.parseUnary()], line: this.line };
        const left = this.parseArg();
        this.expectWord('and');
        return { kind: 'gpu', op, args: [left, this.parseArg()], line: this.line };
      }
      if (word === 'http' && (this.peekAtIs(1, 'get') || this.peekAtIs(1, 'post'))) {
        // Native only: the browser interpreter is synchronous and has
        // no sockets; fetch would also be blocked by CORS from file://.
        throw new UpiError('http get/post is native only; the playground cannot make http requests', this.line);
      }
      if (word === 'find' && this.startsValueAt(1, false)) {
        this.next();
        const all = this.isWord('all');
        if (all) this.next();
        const pattern = this.parseArg();
        this.expectWord('in');
        return { kind: all ? 'findAll' : 'find', pattern, expr: this.parseUnary(), line: this.line };
      }
      if (word === 'extract' && this.startsValueAt(1, false)) {
        this.next();
        const pattern = this.parseArg();
        this.expectWord('from');
        return { kind: 'extract', pattern, expr: this.parseUnary(), line: this.line };
      }
      if (word === 'replace' && this.peekAtIs(1, 'matching')) {
        this.next(); this.next();
        const pattern = this.parseArg();
        this.expectWord('with');
        const to = this.parseArg();
        this.expectWord('in');
        return { kind: 'replaceMatching', pattern, to, expr: this.parseUnary(), line: this.line };
      }
      if (word === 'parse' && this.peekAtIs(1, 'json')) {
        this.next(); this.expectWord('json');
        return { kind: 'parseJson', expr: this.parseArg(), line: this.line };
      }
      if (word === 'json' && this.peekAtIs(1, 'of')) {
        this.next(); this.expectWord('of');
        return { kind: 'jsonOf', expr: this.parseUnary(), line: this.line };
      }
      if (word === 'field' && this.startsValueAt(1, true) && this.hasTopLevelOf()) {
        this.next();
        const key = this.parseArg();
        this.expectWord('of');
        return { kind: 'fieldOf', key, expr: this.parseUnary(), line: this.line };
      }
      if (word === 'list' && this.peekAtIs(1, 'of')) {
        this.next(); this.expectWord('of');
        const items = [this.parseArg()];
        while (this.isWord('and')) { this.next(); items.push(this.parseArg()); }
        return { kind: 'list', items, line: this.line };
      }
      if ((word === 'length' || word === 'first' || word === 'last' ||
           word === 'uppercase' || word === 'lowercase' || word === 'fields' ||
           word === 'number' || word === 'text') && this.peekAtIs(1, 'of')) {
        this.next(); this.expectWord('of');
        return { kind: word + 'Of', expr: this.parseUnary(), line: this.line };
      }
      if (word === 'substring' && this.peekAtIs(1, 'of')) {
        // substring of text from A to B (1-based, both ends included)
        this.next(); this.expectWord('of');
        const expr = this.parseArg();
        this.expectWord('from');
        const from = this.parseArg();
        this.expectWord('to');
        return { kind: 'substring', expr, from, to: this.parseArg(), line: this.line };
      }
      if (word === 'item' && this.startsValueAt(1, true) && this.hasTopLevelOf()) {
        this.next();
        const index = this.parseUnary();
        this.expectWord('of');
        return { kind: 'itemOf', index, expr: this.parseUnary(), line: this.line };
      }
      if (word === 'byte' && this.startsValueAt(1, true) && this.hasTopLevelOf()) {
        this.next();
        const index = this.parseUnary();
        this.expectWord('of');
        return { kind: 'byteOf', index, expr: this.parseUnary(), line: this.line };
      }
      if (word === 'trim' && this.startsValueAt(1, false) &&
          this.functions.trim === undefined) {
        this.next();
        return { kind: 'trim', expr: this.parseUnary(), line: this.line };
      }
      if (word === 'replace' && this.startsValueAt(1, false)) {
        this.next();
        const from = this.parseArg();
        this.expectWord('with');
        const to = this.parseArg();
        this.expectWord('in');
        return { kind: 'replace', from, to, expr: this.parseUnary(), line: this.line };
      }
      if (word === 'split' && this.startsValueAt(1, false)) {
        this.next();
        const expr = this.parseArg();
        this.expectWord('by');
        return { kind: 'split', expr, by: this.parseArg(), line: this.line };
      }
      if (word === 'join' && this.startsValueAt(1, false)) {
        this.next();
        const expr = this.parseArg();
        this.expectWord('with');
        return { kind: 'join', expr, with: this.parseArg(), line: this.line };
      }
      if (word === 'read' && (this.peekAtIs(1, 'lines') || this.peekAtIs(1, 'file'))) {
        this.next();
        if (this.isWord('lines')) {
          this.next(); this.expectWord('from'); this.expectWord('file');
          return { kind: 'readLines', expr: this.parseUnary(), line: this.line };
        }
        this.expectWord('file');
        return { kind: 'readFile', expr: this.parseUnary(), line: this.line };
      }
      if (word === 'file' && this.startsValueAt(1, false)) {
        this.next();
        const expr = this.parseUnary();
        this.expectWord('exists');
        return { kind: 'fileExists', expr, line: this.line };
      }
      if ((word === 'arguments' || word === 'now' || word === 'today') &&
          this.functions[word] === undefined) {
        // A variable with this name shadows the builtin (checked at
        // run time, so the shadow follows lexical scoping).
        this.next();
        return { kind: 'contextual', name: word, line: this.line };
      }
      if (word === 'date' && this.peekAtIs(1, 'of')) {
        this.next(); this.expectWord('of');
        return { kind: 'dateText', expr: this.parseUnary(), line: this.line };
      }
      if (word === 'date' && this.startsValueAt(1, false) &&
          this.functions.date === undefined) {
        // date "2026-12-28" / date someText; a bare `date`, `date + 1`
        // or `date - 1` is a variable named date instead.
        this.next();
        return { kind: 'dateParse', expr: this.parseUnary(), line: this.line };
      }
      if (word === 'moment' && this.peekAtIs(1, 'at')) {
        this.next(); this.expectWord('at'); this.expectWord('timestamp');
        return { kind: 'momentTimestamp', expr: this.parseUnary(), line: this.line };
      }
      if (word === 'moment' && this.startsValueAt(1, false) &&
          this.functions.moment === undefined) {
        this.next();
        return { kind: 'momentParse', expr: this.parseUnary(), line: this.line };
      }
      if (word === 'time' && this.peekAtIs(1, 'of')) {
        this.next(); this.expectWord('of');
        return { kind: 'timeText', expr: this.parseUnary(), line: this.line };
      }
      if (['year', 'month', 'day', 'hour', 'minute', 'second',
           'weekday', 'timestamp'].includes(word) &&
          (this.peekAtIs(1, 'of') ||
           (word === 'month' && this.peekAtIs(1, 'name')))) {
        this.next();
        let which = word;
        if (word === 'month' && this.isWord('name')) { this.next(); which = 'monthName'; }
        this.expectWord('of');
        return { kind: 'timePart', which, expr: this.parseUnary(), line: this.line };
      }
      if (TIME_UNITS[word] !== undefined && this.peekAtIs(1, 'between')) {
        this.next(); this.expectWord('between');
        const left = this.parseArg();
        this.expectWord('and');
        return { kind: 'between', unit: word, left, right: this.parseArg(), line: this.line };
      }
      // function call, parenthesised: name(1, 2)
      this.next();
      if (this.isOp('(')) {
        this.next();
        const args = [];
        if (!this.isOp(')')) {
          args.push(this.parseOr());
          while (this.isOp(',')) { this.next(); args.push(this.parseOr()); }
        }
        this.expectOp(')');
        return { kind: 'call', name: word, args, line: this.line, col: t.col || this.col() };
      }
      // Call syntax is unambiguous: 0 args = name / name(); 1 arg =
      // name arg / name(arg); 2+ args always need parentheses.
      const info = this.functions[word];
      if (info !== undefined) {
        const needed = info.variadic ? info.arity - 1 : info.arity;
        const next = this.peek();
        const startsArg = next && (next.type === 'number' ||
          next.type === 'string' ||
          (next.type === 'op' && ['(', '-', '+'].includes(next.value)) ||
          (next.type === 'word' && !['then', 'and', 'or'].includes(next.value)));
        if (needed >= 2) {
          this.err(`function "${word}" needs parentheses for its arguments, like ${word}(...)`);
        }
        const args = [];
        if (needed === 1 || (info.variadic && needed === 0 && startsArg)) {
          args.push(this.parseArg());
          if (info.variadic && this.isWord('and')) {
            const after = this.t[this.pos + 1];
            if (after && (after.type === 'number' || after.type === 'string' ||
                after.type === 'word' ||
                (after.type === 'op' && ['(', '-', '+'].includes(after.value)))) {
              this.err(`function "${word}" needs parentheses for several arguments, like ${word}(...)`);
            }
          }
        } else if (needed > 0) {
          this.err(`function "${word}" needs ${needed} argument(s)`);
        }
        if (!info.variadic && args.length !== info.arity)
          this.err(`function "${word}" needs ${info.arity} argument(s), got ${args.length}`);
        if (info.variadic && args.length < needed)
          this.err(`function "${word}" needs at least ${needed} argument(s), got ${args.length}`);
        return { kind: 'call', name: word, args, line: this.line, col: t.col || this.col() };
      }
      return { kind: 'variable', name: word, line: this.line };
    }
  }

  // ---------- statement parser (indentation blocks) ----------
  function logicalLines(source) {
    const out = [];
    source.split('\n').forEach((raw, idx) => {
      const expanded = raw.replace(/\t/g, '    ');
      const trimmed = expanded.trim();
      if (!trimmed || trimmed.startsWith('#')) return;
      const indent = expanded.length - expanded.trimStart().length;
      out.push({ indent, text: trimmed, line: idx + 1 });
    });
    return out;
  }

  const SIMPLE_TYPES = new Set(['number', 'text', 'nothing', 'date', 'list', 'record']);

  function parseTypeTokens(tokens, i, line) {
    if (i >= tokens.length || tokens[i].type !== 'word')
      throw new UpiError('expected a type name', line, tokens[i] ? tokens[i].col : 1);
    const name = tokens[i].value; i++;
    if (name === 'list') {
      if (i < tokens.length && tokens[i].type === 'word' && tokens[i].value === 'of') {
        i++;
        const inner = parseTypeTokens(tokens, i, line);
        return { type: 'list of ' + inner.type, next: inner.next };
      }
      return { type: 'list', next: i };
    }
    if (name === 'record') {
      if (i < tokens.length && tokens[i].type === 'word' && tokens[i].value === 'with') {
        i++;
        const fields = [];
        for (;;) {
          if (i >= tokens.length || tokens[i].type !== 'word')
            throw new UpiError('record type needs a field name', line);
          const field = tokens[i].value; i++;
          if (!(i < tokens.length && tokens[i].value === 'as'))
            throw new UpiError("record type fields need 'as TYPE'", line);
          i++;
          const inner = parseTypeTokens(tokens, i, line);
          i = inner.next;
          fields.push(field + ' as ' + inner.type);
          if (i < tokens.length && tokens[i].value === 'and') { i++; continue; }
          break;
        }
        return { type: 'record with ' + fields.join(' and '), next: i };
      }
      return { type: 'record', next: i };
    }
    if (!SIMPLE_TYPES.has(name))
      throw new UpiError(`unknown type '${name}'`, line, tokens[i - 1].col);
    return { type: name, next: i };
  }

  function parseOptionalAs(tokens, i, line) {
    if (i < tokens.length && tokens[i].type === 'word' && tokens[i].value === 'as') {
      const parsed = parseTypeTokens(tokens, i + 1, line);
      return { type: parsed.type, next: parsed.next };
    }
    return { type: '', next: i };
  }

  function parseFunctionHeader(text, line) {
    const tokens = tokenize(text, line);
    if (!(tokens[0] && tokens[0].value === 'to')) return null;
    if (!(tokens[1] && tokens[1].type === 'word'))
      throw new UpiError('to needs a function name', line);
    const name = tokens[1].value;
    let i = 2;
    const params = [];
    const paramTypes = [];
    let variadic = false;
    if (!(tokens[i] && tokens[i].value === ':') && !(tokens[i] && tokens[i].value === 'giving')) {
      for (;;) {
        if (tokens[i] && tokens[i].value === 'many') {
          variadic = true; i++;
        }
        if (!(tokens[i] && tokens[i].type === 'word'))
          throw new UpiError('expected a parameter name', line);
        params.push(tokens[i].value); i++;
        const ann = parseOptionalAs(tokens, i, line);
        paramTypes.push(ann.type); i = ann.next;
        if (variadic) break;
        if (tokens[i] && tokens[i].value === 'and') { i++; continue; }
        break;
      }
    }
    let retType = '';
    if (tokens[i] && tokens[i].value === 'giving') {
      const parsed = parseTypeTokens(tokens, i + 1, line);
      retType = parsed.type; i = parsed.next;
    }
    if (!(tokens[i] && tokens[i].value === ':'))
      throw new UpiError('expected ":" at the end', line);
    return { name, params, paramTypes, variadic, retType };
  }

  function collectFunctions(lines) {
    const functions = {};
    for (const l of lines) {
      if (!/^to\s+/.test(l.text)) continue;
      const header = parseFunctionHeader(l.text, l.line);
      if (header) {
        functions[header.name] = {
          arity: header.params.length,
          variadic: header.variadic,
          params: header.params,
          paramTypes: header.paramTypes,
          retType: header.retType,
        };
      }
    }
    return functions;
  }

  function parseProgram(source) {
    const lines = logicalLines(source);
    const functions = collectFunctions(lines);
    let pos = 0;

    // ctx.loopDepth tracks enclosing loops for break/continue; a
    // function body resets it, so break can never cross a call.
    function parseBlock(indent, ctx) {
      const stmts = [];
      while (pos < lines.length && lines[pos].indent === indent) {
        stmts.push(parseStatement(indent, ctx));
      }
      if (pos < lines.length && lines[pos].indent > indent)
        throw new UpiError('unexpected indentation', lines[pos].line);
      return stmts;
    }
    function parseBody(parentIndent, ctx) {
      if (pos >= lines.length || lines[pos].indent <= parentIndent)
        throw new UpiError('expected an indented block', lines[Math.min(pos, lines.length - 1)]?.line);
      return parseBlock(lines[pos].indent, ctx);
    }
    function exprFrom(text, line) {
      return new ExprParser(tokenize(text, line), line, functions).parse();
    }
    function stripColon(text, line) {
      if (!text.endsWith(':')) throw new UpiError('expected ":" at the end', line);
      return text.slice(0, -1).trim();
    }

    function parseStatement(indent, ctx) {
      const { text, line } = lines[pos++];
      let m;
      if (text === 'break' || text === 'continue') {
        if (!ctx.loopDepth)
          throw new UpiError(`"${text}" outside a loop`, line);
        return { kind: text, line };
      }
      if (/^otherwise\b/.test(text))
        throw new UpiError('"otherwise" without a matching "when" or "try"', line);
      if (/^use\s+"/.test(text))
        throw new UpiError('use is native only; the playground cannot load packages', line);
      if (/^serve\s+website\b/.test(text))
        throw new UpiError('serve website is native only; the playground cannot listen on a port', line);
      if ((m = text.match(/^global\s+([A-Za-z_]\w*)(?:\s+as\s+(.+))?\s+be\s+(.+)$/))) {
        let typeAnn = '';
        if (m[2]) typeAnn = parseTypeTokens(tokenize(m[2], line), 0, line).type;
        return { kind: 'global', name: m[1], typeAnn, expr: exprFrom(m[3], line), line };
      }
      if ((m = text.match(/^let\s+([A-Za-z_]\w*)(?:\s+as\s+(.+))?\s+be\s+(.+)$/))) {
        let typeAnn = '';
        if (m[2]) typeAnn = parseTypeTokens(tokenize(m[2], line), 0, line).type;
        return { kind: 'let', name: m[1], typeAnn, expr: exprFrom(m[3], line), line };
      }
      if ((m = text.match(/^show\s+(.+)$/))) {
        // Parse values separated by `then`. A variable named `then` is
        // a value, so only a `then` that follows a complete expression
        // is the separator (same rule as the native interpreter).
        const tokens = tokenize(m[1], line);
        const parser = new ExprParser(tokens, line, functions);
        const exprs = [parser.parseOr()];
        while (parser.isWord('then')) {
          parser.next();
          exprs.push(parser.parseOr());
        }
        if (!parser.atEnd()) parser.err('unexpected extra words');
        return { kind: 'show', exprs, line };
      }
      if ((m = text.match(/^exit(?:\s+with\s+(.+))?$/)))
        return { kind: 'exit', expr: m[1] ? exprFrom(m[1], line) : null, line };
      if ((m = text.match(/^give\s+(.+)$/)))
        return { kind: 'give', expr: exprFrom(m[1], line), line };
      if ((m = text.match(/^ask\s+([A-Za-z_]\w*)(?:\s+as\s+(.+))?$/))) {
        let typeAnn = '';
        if (m[2]) typeAnn = parseTypeTokens(tokenize(m[2], line), 0, line).type;
        return { kind: 'ask', name: m[1], typeAnn, line };
      }
      if (/^to\s+/.test(text)) {
        const header = parseFunctionHeader(text, line);
        return { kind: 'function', name: header.name, params: header.params,
                 paramTypes: header.paramTypes, variadic: header.variadic,
                 retType: header.retType,
                 body: parseBody(indent, { loopDepth: 0 }), line };
      }
      if ((m = text.match(/^when\s+(.+):$/))) {
        // when cond: ... otherwise when cond: ... otherwise: ...
        const branches = [{ cond: exprFrom(m[1], line), body: parseBody(indent, ctx), line }];
        let otherwise = null;
        while (pos < lines.length && lines[pos].indent === indent) {
          const next = lines[pos];
          const elseWhen = next.text.match(/^otherwise\s+when\s+(.+):$/);
          if (elseWhen) {
            pos++;
            branches.push({ cond: exprFrom(elseWhen[1], next.line),
                            body: parseBody(indent, ctx), line: next.line });
          } else if (next.text === 'otherwise:') {
            pos++;
            otherwise = parseBody(indent, ctx);
            break;
          } else break;
        }
        return { kind: 'when', branches, otherwise, line };
      }
      if (text === 'try:') {
        // try: ... otherwise name: ...   (or plain otherwise:)
        // A named handler binds the error message text. Plain
        // otherwise: binds nothing. exit/give/break/continue pass through.
        const body = parseBody(indent, ctx);
        const next = lines[pos];
        const hm = next && next.indent === indent
          ? next.text.match(/^otherwise(?:\s+([A-Za-z_]\w*))?:$/)
          : null;
        if (!hm)
          throw new UpiError('"try" needs an "otherwise" block after it', line);
        const errorName = hm[1] || null;
        if (errorName && /^(let|show|ask|when|otherwise|repeat|while|to|give|true|false|for|exit|global|try|break|continue|use|serve)$/.test(errorName))
          throw new UpiError(`reserved word cannot be a name: '${errorName}'`, next.line);
        pos++;
        return { kind: 'try', body, handler: parseBody(indent, ctx), errorName, line };
      }
      if ((m = text.match(/^while\s+(.+):$/)))
        return { kind: 'while', cond: exprFrom(m[1], line),
                 body: parseBody(indent, { loopDepth: ctx.loopDepth + 1 }), line };
      if ((m = text.match(/^repeat\s+(.+)\s+times:$/)))
        return { kind: 'repeat', count: exprFrom(m[1], line),
                 body: parseBody(indent, { loopDepth: ctx.loopDepth + 1 }), line };
      if ((m = text.match(/^for\s+each\s+([A-Za-z_]\w*)\s+in\s+(.+):$/)))
        return { kind: 'forEach', name: m[1], expr: exprFrom(m[2], line),
                 body: parseBody(indent, { loopDepth: ctx.loopDepth + 1 }), line };
      if ((m = text.match(/^add\s+(.+)\s+to\s+([A-Za-z_]\w*)$/)) && functions.add === undefined)
        return { kind: 'addTo', expr: exprFrom(m[1], line), name: m[2], line };
      if ((m = text.match(/^set\s+field\s+(.+?)\s+of\s+([A-Za-z_]\w*)\s+to\s+(.+)$/)))
        return { kind: 'setField', key: exprFrom(m[1], line), name: m[2], expr: exprFrom(m[3], line), line };
      if ((m = text.match(/^set\s+item\s+(.+)\s+of\s+([A-Za-z_]\w*)\s+to\s+(.+)$/)))
        return { kind: 'setItem', index: exprFrom(m[1], line), name: m[2], expr: exprFrom(m[3], line), line };
      if ((m = text.match(/^remove\s+field\s+(.+)\s+from\s+([A-Za-z_]\w*)$/)))
        return { kind: 'removeField', key: exprFrom(m[1], line), name: m[2], line };
      if ((m = text.match(/^remove\s+(first|last)\s+from\s+([A-Za-z_]\w*)$/)))
        return { kind: 'remove', which: m[1], name: m[2], line };
      if ((m = text.match(/^remove\s+item\s+(.+)\s+from\s+([A-Za-z_]\w*)$/)))
        return { kind: 'remove', which: 'item', index: exprFrom(m[1], line), name: m[2], line };
      if ((m = text.match(/^(write|append)\s+(.+)\s+to\s+file\s+(.+)$/)))
        return { kind: m[1] + 'File', expr: exprFrom(m[2], line), path: exprFrom(m[3], line), line };
      // bare expression statement, e.g. a function call for its effect
      return { kind: 'expr', expr: exprFrom(text, line), line };
    }

    const program = lines.length ? parseBlock(lines[0].indent, { loopDepth: 0 }) : [];
    if (pos < lines.length) throw new UpiError('unexpected indentation', lines[pos].line);
    typecheckProgram(program, functions);
    return program;
  }

  function typeIsAny(t) { return !t; }
  function typesCompatible(expected, actual) {
    if (typeIsAny(expected) || typeIsAny(actual)) return true;
    if (expected === actual) return true;
    if (expected === 'list' && (actual === 'list' || actual.startsWith('list of '))) return true;
    if (expected.startsWith('list of ') && actual === 'list') return true;
    if (expected.startsWith('list of ') && actual.startsWith('list of '))
      return typesCompatible(expected.slice(8), actual.slice(8));
    if (expected === 'record' && (actual === 'record' || actual.startsWith('record with '))) return true;
    if (expected.startsWith('record with ') && actual === 'record') return true;
    return false;
  }
  function inferExpr(node, env, functions) {
    if (!node) return '';
    switch (node.kind) {
      case 'number': case 'bool': return 'number';
      case 'string': return 'text';
      case 'nothing': return 'nothing';
      case 'variable': case 'contextual': return env.get(node.name) || '';
      case 'list': {
        if (!node.items || !node.items.length) return 'list';
        const first = inferExpr(node.items[0], env, functions);
        if (first && node.items.every(it => inferExpr(it, env, functions) === first))
          return 'list of ' + first;
        return 'list';
      }
      case 'record': return 'record';
      case 'call': {
        const fn = functions[node.name];
        if (fn) {
          const fixed = fn.variadic ? fn.params.length - 1 : fn.params.length;
          node.args.forEach((arg, i) => {
            const got = inferExpr(arg, env, functions);
            let pt = (fn.paramTypes && fn.paramTypes[i]) || '';
          if (fn.variadic && i >= (fn.params.length - 1)) {
            const collected = (fn.paramTypes && fn.paramTypes[fn.params.length - 1]) || '';
            pt = collected.startsWith('list of ') ? collected.slice(8) : collected;
          }
            if (pt && !typesCompatible(pt, got))
              throw new UpiError(`type mismatch: argument ${i + 1} of '${node.name}' expects ${pt}, got ${got || 'any'}`, node.line, node.col);
          });
          return fn.retType || '';
        }
        return '';
      }
      case 'unary': case 'not': case 'and': case 'or': case 'compare': return 'number';
      case 'byteOf': case 'lengthOf': case 'numberOf': return 'number';
      case 'binary': {
        if (node.op === '+') {
          const l = inferExpr(node.left, env, functions);
          const r = inferExpr(node.right, env, functions);
          if (l === 'text' || r === 'text') return 'text';
          if (l === 'number' && r === 'number') return 'number';
        }
        return 'number';
      }
      default: return '';
    }
  }
  function typecheckProgram(stmts, functions) {
    const env = new Map();
    function walk(list, retType) {
      for (const s of list || []) {
        if (s.kind === 'let' || s.kind === 'global') {
          const got = inferExpr(s.expr, env, functions);
          if (s.typeAnn && !typesCompatible(s.typeAnn, got))
            throw new UpiError(`type mismatch: ${s.name} expects ${s.typeAnn}, got ${got || 'any'}`, s.line);
          env.set(s.name, s.typeAnn || got);
        } else if (s.kind === 'ask') {
          env.set(s.name, s.typeAnn || '');
        } else if (s.kind === 'function') {
          const saved = new Map(env);
          (s.params || []).forEach((p, i) => env.set(p, (s.paramTypes && s.paramTypes[i]) || ''));
          walk(s.body, s.retType || '');
          env.clear();
          for (const [k, v] of saved) env.set(k, v);
        } else if (s.kind === 'give') {
          const got = inferExpr(s.expr, env, functions);
          if (retType && !typesCompatible(retType, got))
            throw new UpiError(`type mismatch: give expects ${retType}, got ${got || 'any'}`, s.line);
        } else if (s.kind === 'when') {
          for (const b of s.branches) walk(b.body, retType);
          walk(s.otherwise, retType);
        } else if (s.body) {
          walk(s.body, retType);
          if (s.handler) walk(s.handler, retType);
        } else if (s.kind === 'show') {
          (s.exprs || []).forEach(e => inferExpr(e, env, functions));
        } else if (s.expr) {
          inferExpr(s.expr, env, functions);
        }
      }
    }
    walk(stmts, '');
  }

  // ---------- executor ----------
  // Records are Maps (field order is kept), JSON null is null ("nothing").
  // Date/time moments are UpiTime: whole epoch seconds in UTC, years
  // 0001-9999. UTC keeps playground and native results identical on
  // every machine, so tests never depend on the host timezone.
  class UpiTime { constructor(seconds) { this.seconds = seconds; } }
  const MIN_TIME = -62135596800, MAX_TIME = 253402300799;
  function makeTime(seconds, line) {
    if (!isFinite(seconds) || !Number.isInteger(seconds))
      throw new UpiError('date/time needs whole seconds', line);
    if (seconds < MIN_TIME || seconds > MAX_TIME)
      throw new UpiError('date/time out of range (years 0001 to 9999)', line);
    return new UpiTime(seconds);
  }
  const isLeap = y => (y % 4 === 0 && y % 100 !== 0) || y % 400 === 0;
  function daysInMonth(y, m) {
    return [31, isLeap(y) ? 29 : 28, 31, 30, 31, 30,
            31, 31, 30, 31, 30, 31][m - 1];
  }
  // Civil date <-> epoch days (Howard Hinnant's algorithms).
  function daysFromCivil(y, m, d) {
    y -= m <= 2 ? 1 : 0;
    const era = Math.floor(y / 400);
    const yoe = y - era * 400;
    const doy = Math.floor((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5) + d - 1;
    const doe = yoe * 365 + Math.floor(yoe / 4) - Math.floor(yoe / 100) + doy;
    return era * 146097 + doe - 719468;
  }
  function timeParts(seconds) {
    const days = Math.floor(seconds / 86400);
    const rem = seconds - days * 86400;
    let z = days + 719468;
    const era = Math.floor(z / 146097);
    const doe = z - era * 146097;
    const yoe = Math.floor((doe - Math.floor(doe / 1460) +
      Math.floor(doe / 36524) - Math.floor(doe / 146096)) / 365);
    const doy = doe - (365 * yoe + Math.floor(yoe / 4) - Math.floor(yoe / 100));
    const mp = Math.floor((5 * doy + 2) / 153);
    const day = doy - Math.floor((153 * mp + 2) / 5) + 1;
    const month = mp + (mp < 10 ? 3 : -9);
    const year = yoe + era * 400 + (month <= 2 ? 1 : 0);
    return { year, month, day,
      hour: Math.floor(rem / 3600),
      minute: Math.floor((rem % 3600) / 60),
      second: rem % 60,
      weekday: ((days % 7) + 11) % 7 }; // 1970-01-01 was a Thursday
  }
  const pad = (n, w) => String(n).padStart(w, '0');
  function timeText(v) {
    const t = timeParts(v.seconds);
    return `${pad(t.year, 4)}-${pad(t.month, 2)}-${pad(t.day, 2)} ` +
      `${pad(t.hour, 2)}:${pad(t.minute, 2)}:${pad(t.second, 2)} UTC`;
  }
  function timeIso(v) {
    const t = timeParts(v.seconds);
    return `${pad(t.year, 4)}-${pad(t.month, 2)}-${pad(t.day, 2)}T` +
      `${pad(t.hour, 2)}:${pad(t.minute, 2)}:${pad(t.second, 2)}Z`;
  }
  // Strict "2026-12-28" for date, plus " 20:55", " 20:55:18", "T...Z"
  // for moment. 2026-02-30 is an error, never rolled into March.
  function parseDateText(text, withTime, line) {
    const bad = () => {
      throw new UpiError(withTime
        ? 'invalid moment, write it like "2026-12-28 20:55:18"'
        : 'invalid date, write it like "2026-12-28"', line);
    };
    const m = text.match(/^(\d{4})-(\d{2})-(\d{2})(.*)$/s);
    if (!m) bad();
    const year = +m[1], month = +m[2], day = +m[3];
    if (year < 1 || month < 1 || month > 12 ||
        day < 1 || day > daysInMonth(year, month)) bad();
    let seconds = daysFromCivil(year, month, day) * 86400;
    const rest = m[4];
    if (!withTime) {
      if (rest !== '') bad();
      return makeTime(seconds, line);
    }
    if (rest === '') return makeTime(seconds, line);
    const t = rest.match(/^[ T](\d{2}):(\d{2})(?::(\d{2}))?Z?$/);
    if (!t) bad();
    const hour = +t[1], minute = +t[2], second = t[3] ? +t[3] : 0;
    if (hour > 23 || minute > 59 || second > 59) bad();
    return makeTime(seconds + hour * 3600 + minute * 60 + second, line);
  }
  // Copy-on-write value semantics for lists/records: binding,
  // passing, returning or extracting a container shares it and marks
  // it shared; the first mutation through a name detaches a shallow
  // copy (nested containers are then marked shared, so extracting
  // and mutating one of those detaches again). Assignment is O(1)
  // instead of a deep copy, yet no alias ever sees another's edits.
  // Records are JS Maps, so field lookup is already hashed.
  const isContainer = v => Array.isArray(v) || v instanceof Map;
  function markShared(v) { if (isContainer(v)) v.__upiShared = true; return v; }
  // Expressions that build a brand-new container nobody else can see;
  // binding one needs no shared mark (first mutation stays in place).
  const FRESH_KINDS = new Set(['list', 'record', 'parseJson', 'split',
    'fieldsOf', 'readLines', 'arguments']);
  function shareValue(v, expr) {
    if (expr && (FRESH_KINDS.has(expr.kind) ||
        (expr.kind === 'binary' && expr.op === '+'))) return v;
    return markShared(v);
  }
  function detachCopy(v) {
    const copy = Array.isArray(v) ? v.slice() : new Map(v);
    for (const x of (Array.isArray(v) ? v : v.values())) markShared(x);
    return copy;
  }
  function ensureOwned(v) { return isContainer(v) && v.__upiShared ? detachCopy(v) : v; }
  function truthy(v) {
    if (v instanceof UpiTime) return true;
    if (Array.isArray(v)) return v.length > 0;
    if (v instanceof Map) return v.size > 0;
    return !!v;
  }
  function format(v) {
    if (v === null) return 'nothing';
    if (v instanceof UpiTime) return timeText(v);
    if (Array.isArray(v))
      return '[' + v.map(x => typeof x === 'string' ? JSON.stringify(x) : format(x)).join(', ') + ']';
    if (v instanceof Map)
      return '{' + [...v].map(([k, x]) =>
        JSON.stringify(k) + ': ' + (typeof x === 'string' ? JSON.stringify(x) : format(x))).join(', ') + '}';
    if (typeof v === 'number') {
      if (Number.isInteger(v)) return String(v);
      return String(parseFloat(v.toPrecision(15)));
    }
    return String(v);
  }
  // Byte-oriented regex matching native/upi_regex.h. Same dialect on
  // every backend: literals, . ^ $ * + ? {n,m} | () [] and the
  // escapes \n \t \r \d \D \w \W \s \S plus escaped punctuation.
  function upiRegexFail(what, line) {
    throw new UpiError('invalid regex: ' + what, line);
  }
  function upiRegexSearch(pattern, text, whole, line) {
    if (typeof pattern !== 'string' || typeof text !== 'string')
      throw new UpiError('regex needs text', line);
    if (!pattern) upiRegexFail('pattern cannot be empty', line);
    if (pattern.length > 2048) upiRegexFail('pattern too long', line);
    const MAX_CAP = 9, MAX_STEPS = 1000000;
    const isDigit = c => c >= '0' && c <= '9';
    const isWord = c => isDigit(c) || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c === '_';
    const isSpace = c => c === ' ' || c === '\t' || c === '\n' || c === '\r' || c === '\f' || c === '\v';
    function skipClass(p) {
      if (pattern[p] !== '[') upiRegexFail("expected '['", line);
      p++;
      if (pattern[p] === '^') p++;
      if (pattern[p] === ']') p++;
      while (p < pattern.length && pattern[p] !== ']') {
        if (pattern[p] === '\\') { p++; if (p >= pattern.length) upiRegexFail('unterminated escape in class', line); }
        p++;
      }
      if (pattern[p] !== ']') upiRegexFail('unterminated character class', line);
      return p + 1;
    }
    function skipQuant(p) {
      const c = pattern[p];
      if (c === '*' || c === '+' || c === '?') return p + 1;
      if (c === '{') {
        let q = p + 1;
        if (!isDigit(pattern[q] || '')) upiRegexFail('expected a number in {n,m}', line);
        while (isDigit(pattern[q] || '')) q++;
        if (pattern[q] === ',') { q++; while (isDigit(pattern[q] || '')) q++; }
        if (pattern[q] !== '}') upiRegexFail('unterminated {n,m}', line);
        return q + 1;
      }
      return p;
    }
    function skipAtom(p, countCaps) {
      if (p >= pattern.length) upiRegexFail('unexpected end of pattern', line);
      if (pattern[p] === '(') {
        p++;
        if (countCaps) {
          countCaps.n++;
          if (countCaps.n > MAX_CAP) upiRegexFail('too many capturing groups (max 9)', line);
        }
        while (p < pattern.length && pattern[p] !== ')') {
          if (pattern[p] === '|') { p++; continue; }
          p = skipAtom(p, countCaps);
          p = skipQuant(p);
        }
        if (pattern[p] !== ')') upiRegexFail('unterminated group', line);
        return p + 1;
      }
      if (pattern[p] === '[') return skipClass(p);
      if (pattern[p] === '\\') {
        if (p + 1 >= pattern.length) upiRegexFail('unterminated escape', line);
        return p + 2;
      }
      if (')|*+?{'.includes(pattern[p])) upiRegexFail('unexpected operator', line);
      return p + 1;
    }
    (function validate() {
      let p = 0, prev = 0, caps = { n: 0 };
      while (p < pattern.length) {
        const c = pattern[p];
        if (c === '^' || c === '$') { p++; prev = 0; continue; }
        if (c === '|') {
          if (!prev) upiRegexFail('empty alternative', line);
          p++; prev = 0;
          if (p >= pattern.length || pattern[p] === '|' || pattern[p] === ')')
            upiRegexFail('empty alternative', line);
          continue;
        }
        if (c === ')') upiRegexFail("unmatched ')'", line);
        p = skipAtom(p, caps);
        const after = skipQuant(p);
        if (after !== p && skipQuant(after) !== after) upiRegexFail('stacked quantifiers', line);
        p = after; prev = 1;
      }
    })();
    function classHas(from, to, ch) {
      let p = from, neg = 0, found = 0, first = 1;
      if (pattern[p] === '^') { neg = 1; p++; }
      while (p < to) {
        let a;
        if (pattern[p] === '\\' && p + 1 < to) {
          p++;
          const e = pattern[p++];
          if (e === 'd') { if (isDigit(ch)) found = 1; first = 0; continue; }
          if (e === 'D') { if (!isDigit(ch)) found = 1; first = 0; continue; }
          if (e === 'w') { if (isWord(ch)) found = 1; first = 0; continue; }
          if (e === 'W') { if (!isWord(ch)) found = 1; first = 0; continue; }
          if (e === 's') { if (isSpace(ch)) found = 1; first = 0; continue; }
          if (e === 'S') { if (!isSpace(ch)) found = 1; first = 0; continue; }
          a = e === 'n' ? '\n' : e === 't' ? '\t' : e === 'r' ? '\r' : e;
        } else a = pattern[p++];
        if (!first && a === '-' && p < to) {
          let b;
          if (pattern[p] === '\\' && p + 1 < to) {
            p++;
            const e = pattern[p++];
            b = e === 'n' ? '\n' : e === 't' ? '\t' : e === 'r' ? '\r' : e;
          } else b = pattern[p++];
          if (ch >= a && ch <= b) found = 1;
        } else if (ch === a) found = 1;
        first = 0;
      }
      return neg ? !found : found;
    }
    function parseBraces(p) {
      let q = p + 1, n = 0;
      while (isDigit(pattern[q] || '')) { n = n * 10 + (pattern[q] - '0'); if (n > 1000) upiRegexFail('{n,m} is too large', line); q++; }
      let min = n, max = n;
      if (pattern[q] === ',') {
        q++;
        if (pattern[q] === '}') max = 1000;
        else {
          n = 0;
          if (!isDigit(pattern[q] || '')) upiRegexFail('expected a number in {n,m}', line);
          while (isDigit(pattern[q] || '')) { n = n * 10 + (pattern[q] - '0'); if (n > 1000) upiRegexFail('{n,m} is too large', line); q++; }
          max = n;
        }
      }
      if (max < min) upiRegexFail('{n,m} has max smaller than min', line);
      return { min, max, after: q + 1 };
    }
    function matchEscape(e, ch) {
      if (e === 'n') return ch === '\n';
      if (e === 't') return ch === '\t';
      if (e === 'r') return ch === '\r';
      if (e === 'd') return isDigit(ch);
      if (e === 'D') return !isDigit(ch);
      if (e === 'w') return isWord(ch);
      if (e === 'W') return !isWord(ch);
      if (e === 's') return isSpace(ch);
      if (e === 'S') return !isSpace(ch);
      return ch === e;
    }
    function searchFrom(start) {
      const rx = { steps: 0, caps: Array(MAX_CAP + 1).fill(null), cape: Array(MAX_CAP + 1).fill(null) };
      function step() { if (++rx.steps > MAX_STEPS) throw new UpiError('regex took too long', line); }
      function matchAtom(p, s) {
        step();
        if (p >= pattern.length) return null;
        if (pattern[p] === '(') {
          let idx = 0;
          for (let q = 0; q < p; q++) {
            if (pattern[q] === '\\') { q++; continue; }
            if (pattern[q] === '[') { q = skipClass(q) - 1; continue; }
            if (pattern[q] === '(') idx++;
          }
          idx++;
          const cap = idx <= MAX_CAP ? idx : 0;
          const saveS = cap ? rx.caps[cap] : null, saveE = cap ? rx.cape[cap] : null;
          if (cap) { rx.caps[cap] = s; rx.cape[cap] = null; }
          const inner = matchAlt(p + 1, s);
          if (!inner || pattern[inner.p] !== ')') {
            if (cap) { rx.caps[cap] = saveS; rx.cape[cap] = saveE; }
            return null;
          }
          if (cap) rx.cape[cap] = inner.s;
          return { p: inner.p + 1, s: inner.s };
        }
        if (pattern[p] === '.') {
          if (s >= text.length || text[s] === '\n') return null;
          return { p: p + 1, s: s + 1 };
        }
        if (pattern[p] === '[') {
          const close = skipClass(p);
          if (s >= text.length || !classHas(p + 1, close - 1, text[s])) return null;
          return { p: close, s: s + 1 };
        }
        if (pattern[p] === '\\') {
          if (s >= text.length || !matchEscape(pattern[p + 1], text[s])) return null;
          return { p: p + 2, s: s + 1 };
        }
        if ('^$)|'.includes(pattern[p])) return null;
        if (s >= text.length || text[s] !== pattern[p]) return null;
        return { p: p + 1, s: s + 1 };
      }
      function matchConcat(p, s) {
        step();
        if (p >= pattern.length || pattern[p] === '|' || pattern[p] === ')') return { p, s };
        if (pattern[p] === '^') return s === 0 ? matchConcat(p + 1, s) : null;
        if (pattern[p] === '$') return s === text.length ? matchConcat(p + 1, s) : null;
        return matchQuant(p, s);
      }
      function matchQuant(p, s) {
        const afterAtom = skipAtom(p, null);
        let afterQ = skipQuant(afterAtom);
        let min = 1, max = 1;
        if (afterQ !== afterAtom) {
          if (pattern[afterAtom] === '*') { min = 0; max = 1000000; }
          else if (pattern[afterAtom] === '+') { min = 1; max = 1000000; }
          else if (pattern[afterAtom] === '?') { min = 0; max = 1; }
          else { const b = parseBraces(afterAtom); min = b.min; max = b.max; afterQ = b.after; }
        }
        const positions = [s];
        const capS = [rx.caps.slice()], capE = [rx.cape.slice()];
        let cur = s;
        while (positions.length - 1 < max && positions.length < 1024) {
          const m = matchAtom(p, cur);
          if (!m) break;
          if (m.s === cur) {
            positions.push(m.s); capS.push(rx.caps.slice()); capE.push(rx.cape.slice());
            break;
          }
          cur = m.s;
          positions.push(cur); capS.push(rx.caps.slice()); capE.push(rx.cape.slice());
        }
        for (let taken = positions.length - 1; taken >= min; taken--) {
          rx.caps = capS[taken].slice(); rx.cape = capE[taken].slice();
          const rest = matchConcat(afterQ, positions[taken]);
          if (rest) return rest;
        }
        return null;
      }
      function matchAlt(p, s) {
        const startS = s;
        for (;;) {
          const saveS = rx.caps.slice(), saveE = rx.cape.slice();
          const m = matchConcat(p, startS);
          if (m) return m;
          rx.caps = saveS; rx.cape = saveE;
          let depth = 0, advanced = 0, q = p;
          while (q < pattern.length) {
            if (pattern[q] === '\\') { q += 2; continue; }
            if (pattern[q] === '[') { q = skipClass(q); continue; }
            if (pattern[q] === '(') { depth++; q++; continue; }
            if (pattern[q] === ')') { if (depth === 0) return null; depth--; q++; continue; }
            if (pattern[q] === '|' && depth === 0) { q++; advanced = 1; break; }
            q++;
          }
          if (!advanced) return null;
          p = q;
        }
      }
      const m = matchAlt(0, start);
      if (!m || m.p < pattern.length) return null;
      if (whole && (start !== 0 || m.s !== text.length)) return null;
      return { start, end: m.s, caps: rx.caps, cape: rx.cape };
    }
    for (let i = 0; i <= text.length; i++) {
      const hit = searchFrom(i);
      if (hit) return hit;
      if (whole) return null;
    }
    return null;
  }
  function upiRegexReplace(pattern, repl, text, line) {
    let out = '', cursor = 0, guard = 0;
    while (cursor <= text.length) {
      if (++guard > 100000) throw new UpiError('regex took too long', line);
      const m = upiRegexSearch(pattern, text.slice(cursor), false, line);
      if (!m) { out += text.slice(cursor); break; }
      const absStart = cursor + m.start, absEnd = cursor + m.end;
      out += text.slice(cursor, absStart);
      out += repl.replace(/\$(\$|[0-9])/g, (_, g) => {
        if (g === '$') return '$';
        const n = +g;
        if (n === 0) return text.slice(absStart, absEnd);
        const cs = m.caps[n], ce = m.cape[n];
        return cs != null && ce != null ? text.slice(cursor + cs, cursor + ce) : '';
      });
      if (absEnd === absStart) {
        if (absEnd >= text.length) break;
        out += text[absEnd];
        cursor = absEnd + 1;
      } else cursor = absEnd;
      if (out.length > 262144) throw new UpiError('string too long', line);
    }
    if (out.length > 262144) throw new UpiError('string too long', line);
    return out;
  }

  // Compact JSON text for `json of x` (nothing writes as null).
  function jsonText(v) {
    if (v === null) return 'null';
    if (v instanceof UpiTime) return JSON.stringify(timeIso(v));
    if (typeof v === 'string') return JSON.stringify(v);
    if (Array.isArray(v)) return '[' + v.map(jsonText).join(',') + ']';
    if (v instanceof Map)
      return '{' + [...v].map(([k, x]) => JSON.stringify(k) + ':' + jsonText(x)).join(',') + '}';
    return format(v);
  }
  // Strict JSON reader for `parse json text`, mirroring the native one:
  // objects become records, arrays lists, true/false 1/0, null nothing.
  function parseJson(text, line) {
    let pos = 0;
    const die = what => { throw new UpiError(`invalid json at character ${pos + 1}: ${what}`, line); };
    const skip = () => { while (' \t\n\r'.includes(text[pos])) pos++; };
    function parseString() {
      if (text[pos] !== '"') die('expected a string');
      pos++;
      let out = '';
      for (;;) {
        if (pos >= text.length) die('unterminated string');
        const c = text[pos++];
        if (c === '"') break;
        if (c < ' ') die('control character in string');
        if (c !== '\\') { out += c; continue; }
        if (pos >= text.length) die('unterminated string');
        const e = text[pos++];
        const simple = { '"': '"', '\\': '\\', '/': '/', b: '\b', f: '\f', n: '\n', r: '\r', t: '\t' };
        if (e in simple) { out += simple[e]; continue; }
        if (e !== 'u') die('bad escape in string');
        const hex4 = () => {
          const h = text.slice(pos, pos + 4);
          if (!/^[0-9a-fA-F]{4}$/.test(h)) die('bad \\u escape');
          pos += 4;
          return parseInt(h, 16);
        };
        let cp = hex4();
        if (cp >= 0xD800 && cp <= 0xDBFF) {
          if (text[pos] !== '\\' || text[pos + 1] !== 'u') die('lone surrogate in string');
          pos += 2;
          const low = hex4();
          if (low < 0xDC00 || low > 0xDFFF) die('bad surrogate pair');
          cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
        } else if (cp >= 0xDC00 && cp <= 0xDFFF) die('lone surrogate in string');
        out += String.fromCodePoint(cp);
      }
      if (out.length > 262144) die('string too long');
      return out;
    }
    function parseNumber() {
      const start = pos;
      if (text[pos] === '-') pos++;
      if (text[pos] === '0') pos++;
      else if (/[1-9]/.test(text[pos] || '')) { while (/[0-9]/.test(text[pos] || '')) pos++; }
      else die('bad number');
      let integer = true;
      if (text[pos] === '.') {
        integer = false; pos++;
        if (!/[0-9]/.test(text[pos] || '')) die('bad number');
        while (/[0-9]/.test(text[pos] || '')) pos++;
      }
      if (text[pos] === 'e' || text[pos] === 'E') {
        integer = false; pos++;
        if (text[pos] === '+' || text[pos] === '-') pos++;
        if (!/[0-9]/.test(text[pos] || '')) die('bad number');
        while (/[0-9]/.test(text[pos] || '')) pos++;
      }
      const num = Number(text.slice(start, pos));
      if (!isFinite(num)) die('number too large');
      if (integer && Math.abs(num) > MAX_SAFE)
        throw new UpiError('number too large to represent exactly', line);
      return num === 0 ? 0 : num;
    }
    function parseValue(depth) {
      if (depth > 64) die('nested too deeply');
      skip();
      const c = text[pos];
      if (c === '{') {
        pos++;
        const out = new Map();
        skip();
        if (text[pos] === '}') { pos++; return out; }
        for (;;) {
          skip();
          const key = parseString();
          skip();
          if (text[pos] !== ':') die("expected ':' after field name");
          pos++;
          out.set(key, parseValue(depth + 1));
          if (out.size > 1024) die('record has too many fields');
          skip();
          if (text[pos] === ',') { pos++; continue; }
          if (text[pos] === '}') { pos++; return out; }
          die("expected ',' or '}' in object");
        }
      }
      if (c === '[') {
        pos++;
        const out = [];
        skip();
        if (text[pos] === ']') { pos++; return out; }
        for (;;) {
          out.push(parseValue(depth + 1));
          if (out.length > 8192) die('list too long');
          skip();
          if (text[pos] === ',') { pos++; continue; }
          if (text[pos] === ']') { pos++; return out; }
          die("expected ',' or ']' in array");
        }
      }
      if (c === '"') return parseString();
      if (c === '-' || /[0-9]/.test(c || '')) return parseNumber();
      if (text.startsWith('true', pos)) { pos += 4; return 1; }
      if (text.startsWith('false', pos)) { pos += 5; return 0; }
      if (text.startsWith('null', pos)) { pos += 4; return null; }
      die(c ? 'unexpected character' : 'unexpected end of json');
    }
    const value = parseValue(0);
    skip();
    if (pos < text.length) die('extra characters after the json value');
    return value;
  }
  function checkNumber(v, line) {
    if (typeof v === 'number' && Number.isInteger(v) && Math.abs(v) > MAX_SAFE)
      throw new UpiError('number too large to represent exactly', line);
    return v;
  }

  function run(source, options) {
    options = options || {};
    const input = (options.input || []).slice();
    const output = [];
    const files = new Map(Object.entries(options.files || {}));
    const functions = new Map();
    const globals = new Set();
    let steps = 0, callDepth = 0;
    const step = line => {
      if (++steps > MAX_STEPS) {
        const e = new UpiError('program ran too long (playground safety cap)', line);
        e.fatal = true;
        throw e;
      }
    };
    // Lexical scoping: the module env holds top-level (and global)
    // names. A function env holds only its params/locals and reads
    // fall through to the module env -- never to the caller's locals.
    // Writes go to the local env, except a global name (not shadowed
    // by a parameter) writes the module env.
    const moduleEnv = new Map();
    moduleEnv.module = moduleEnv;
    moduleEnv.params = new Set();
    function lookupVar(env, name) {
      if (env.has(name)) return { found: true, value: env.get(name) };
      if (env.module !== env && env.module.has(name))
        return { found: true, value: env.module.get(name) };
      return { found: false, value: undefined };
    }
    function getVar(env, name, line) {
      const found = lookupVar(env, name);
      if (!found.found) throw new UpiError(`unknown name "${name}"`, line);
      return found.value;
    }
    const writesGlobal = (env, name) =>
      env !== moduleEnv && globals.has(name) && !env.params.has(name);
    function setVar(env, name, value) {
      if (writesGlobal(env, name)) { env.delete(name); moduleEnv.set(name, value); }
      else env.set(name, value);
    }
    // Resolve the container a mutation statement (add/set/remove)
    // will edit, detaching a copy-on-write copy when it is shared.
    // Mutating a module name from a function edits a local copy
    // unless the name is global (write-local rule).
    function mutableContainer(env, name, line, wantRecord) {
      let owner, value, forceCopy = false;
      if (writesGlobal(env, name)) {
        if (!moduleEnv.has(name)) throw new UpiError(`unknown name "${name}"`, line);
        owner = moduleEnv; value = moduleEnv.get(name); env.delete(name);
      } else if (env.has(name)) {
        owner = env; value = env.get(name);
      } else if (env !== moduleEnv && moduleEnv.has(name)) {
        owner = env; value = moduleEnv.get(name); forceCopy = true;
      } else throw new UpiError(`unknown name "${name}"`, line);
      if (wantRecord ? !(value instanceof Map) : !Array.isArray(value))
        throw new UpiError(`"${name}" is not a ${wantRecord ? 'record' : 'list'}`, line);
      const owned = forceCopy ? detachCopy(value) : ensureOwned(value);
      owner.set(name, owned);
      return owned;
    }

    function evalExpr(node, env) {
      step(node.line);
      switch (node.kind) {
        case 'number': return node.value;
        case 'string': return node.value;
        case 'list': return node.items.map(e => shareValue(evalExpr(e, env), e));
        case 'record': {
          const out = new Map();
          for (const [key, e] of node.fields) out.set(key, shareValue(evalExpr(e, env), e));
          return out;
        }
        case 'nothing': return null;
        case 'parseJson':
          return parseJson(needText(evalExpr(node.expr, env), node.line), node.line);
        case 'jsonOf': {
          const text = jsonText(evalExpr(node.expr, env));
          if (text.length > 262144) throw new UpiError('string too long', node.line);
          return text;
        }
        case 'fieldOf': {
          const key = needText(evalExpr(node.key, env), node.line);
          const v = evalExpr(node.expr, env);
          if (!(v instanceof Map)) throw new UpiError('field needs a record', node.line);
          if (!v.has(key)) throw new UpiError(`record has no field '${key}'`, node.line);
          return markShared(v.get(key));
        }
        case 'fieldsOf': {
          const v = evalExpr(node.expr, env);
          if (!(v instanceof Map)) throw new UpiError('fields needs a record', node.line);
          return [...v.keys()];
        }
        case 'contextual': {
          const found = lookupVar(env, node.name);
          if (found.found) return found.value;
          if (node.name === 'arguments') return [];
          if (node.name === 'now') return makeTime(Math.floor(Date.now() / 1000), node.line);
          return makeTime(Math.floor(Date.now() / 1000 / 86400) * 86400, node.line);
        }
        case 'dateParse': case 'momentParse':
          return parseDateText(needText(evalExpr(node.expr, env), node.line),
            node.kind === 'momentParse', node.line);
        case 'momentTimestamp': {
          const v = evalExpr(node.expr, env);
          if (typeof v !== 'number')
            throw new UpiError('moment at timestamp needs a number of seconds', node.line);
          return makeTime(v, node.line);
        }
        case 'timePart': case 'dateText': case 'timeText': {
          const v = evalExpr(node.expr, env);
          if (!(v instanceof UpiTime))
            throw new UpiError('that needs a date/time, like date "2026-12-28"', node.line);
          const t = timeParts(v.seconds);
          if (node.kind === 'dateText')
            return `${pad(t.year, 4)}-${pad(t.month, 2)}-${pad(t.day, 2)}`;
          if (node.kind === 'timeText')
            return `${pad(t.hour, 2)}:${pad(t.minute, 2)}:${pad(t.second, 2)}`;
          switch (node.which) {
            case 'year': return t.year;
            case 'month': return t.month;
            case 'day': return t.day;
            case 'hour': return t.hour;
            case 'minute': return t.minute;
            case 'second': return t.second;
            case 'timestamp': return v.seconds;
            case 'weekday':
              return ['Sunday', 'Monday', 'Tuesday', 'Wednesday',
                      'Thursday', 'Friday', 'Saturday'][t.weekday];
            case 'monthName':
              return ['January', 'February', 'March', 'April', 'May', 'June',
                      'July', 'August', 'September', 'October', 'November',
                      'December'][t.month - 1];
          }
          throw new UpiError('cannot evaluate ' + node.which, node.line);
        }
        case 'between': {
          const a = evalExpr(node.left, env), b = evalExpr(node.right, env);
          if (!(a instanceof UpiTime) || !(b instanceof UpiTime))
            throw new UpiError('between needs two dates/times', node.line);
          return (b.seconds - a.seconds) / TIME_UNITS[node.unit];
        }
        case 'variable': return getVar(env, node.name, node.line);
        case 'numberOf': {
          const v = evalExpr(node.expr, env);
          if (typeof v === 'number') return checkNumber(v, node.line);
          if (typeof v !== 'string')
            throw new UpiError('number of needs numeric text like "42"', node.line);
          const text = v.trim();
          if (!/^[+-]?(\d+(\.\d*)?|\.\d+)([eE][+-]?\d+)?$/.test(text))
            throw new UpiError('that text is not a number', node.line);
          return checkNumber(Number(text), node.line);
        }
        case 'textOf': return format(evalExpr(node.expr, env));
        case 'substring': {
          const text = needText(evalExpr(node.expr, env), node.line);
          const from = needNumber(evalExpr(node.from, env), node.line);
          const to = needNumber(evalExpr(node.to, env), node.line);
          if (!Number.isInteger(from) || !Number.isInteger(to) ||
              from < 1 || to > text.length || from > to)
            throw new UpiError(
              `substring from ${from} to ${to} is out of range for text of ` +
              `length ${text.length} (positions 1 to ${text.length}, start not after end)`,
              node.line);
          return text.slice(from - 1, to);
        }
        case 'negate': return checkNumber(-needNumber(evalExpr(node.expr, env), node.line), node.line);
        case 'not': return truthy(evalExpr(node.expr, env)) ? 0 : 1;
        case 'binary': return evalBinary(node, env);
        case 'contains': {
          const l = evalExpr(node.left, env), r = evalExpr(node.right, env);
          if (typeof l === 'string' && typeof r === 'string') return l.includes(r) ? 1 : 0;
          if (Array.isArray(l)) return l.some(x => valuesEqual(x, r)) ? 1 : 0;
          if (l instanceof Map && typeof r === 'string') return l.has(r) ? 1 : 0;
          throw new UpiError('contains needs text, a list, or a record and a field name', node.line);
        }
        case 'matches': {
          const text = needText(evalExpr(node.left, env), node.line);
          const pat = needText(evalExpr(node.right, env), node.line);
          return upiRegexSearch(pat, text, true, node.line) ? 1 : 0;
        }
        case 'find': case 'findAll': {
          const pat = needText(evalExpr(node.pattern, env), node.line);
          const text = needText(evalExpr(node.expr, env), node.line);
          if (node.kind === 'find') {
            const m = upiRegexSearch(pat, text, false, node.line);
            return m ? text.slice(m.start, m.end) : null;
          }
          const out = [];
          let cursor = 0, guard = 0;
          while (cursor <= text.length) {
            if (++guard > 100000) throw new UpiError('regex took too long', node.line);
            const m = upiRegexSearch(pat, text.slice(cursor), false, node.line);
            if (!m) break;
            if (m.end > m.start) {
              if (out.length >= 8192) throw new UpiError('list too long', node.line);
              out.push(text.slice(cursor + m.start, cursor + m.end));
              cursor += m.end;
            } else if (cursor + m.end < text.length) cursor += m.end + 1;
            else break;
          }
          return out;
        }
        case 'extract': {
          const pat = needText(evalExpr(node.pattern, env), node.line);
          const text = needText(evalExpr(node.expr, env), node.line);
          const m = upiRegexSearch(pat, text, false, node.line);
          if (!m) return null;
          const groups = [];
          for (let i = 1; i < m.caps.length; i++) {
            if (m.caps[i] == null && m.cape[i] == null) {
              if (i === 1 || groups.length) {
                /* keep going until the last used group */
              }
            }
            if (m.caps[i] != null || i <= m.caps.reduce((n, v, idx) => v != null ? idx : n, 0))
              groups.push(m.caps[i] != null && m.cape[i] != null ? text.slice(m.caps[i], m.cape[i]) : null);
          }
          // groups: every capturing group in the pattern, unmatched as nothing
          const used = [];
          let last = 0;
          for (let i = 1; i <= 9; i++) if (m.caps[i] != null) last = i;
          // Count groups from the pattern so unmatched trailing groups still appear.
          let n = 0;
          for (let i = 0; i < pat.length; i++) {
            if (pat[i] === '\\') { i++; continue; }
            if (pat[i] === '[') { while (i < pat.length && pat[i] !== ']') { if (pat[i] === '\\') i++; i++; } continue; }
            if (pat[i] === '(') n++;
          }
          for (let i = 1; i <= n; i++)
            used.push(m.caps[i] != null && m.cape[i] != null ? text.slice(m.caps[i], m.cape[i]) : null);
          const rec = new Map();
          rec.set('match', text.slice(m.start, m.end));
          rec.set('groups', used);
          return rec;
        }
        case 'replaceMatching': {
          const pat = needText(evalExpr(node.pattern, env), node.line);
          const to = needText(evalExpr(node.to, env), node.line);
          const text = needText(evalExpr(node.expr, env), node.line);
          return upiRegexReplace(pat, to, text, node.line);
        }
        case 'startsWith': case 'endsWith': {
          const l = needText(evalExpr(node.left, env), node.line);
          const r = needText(evalExpr(node.right, env), node.line);
          return (node.kind === 'startsWith' ? l.startsWith(r) : l.endsWith(r)) ? 1 : 0;
        }
        case 'lengthOf': {
          const v = evalExpr(node.expr, env);
          if (typeof v === 'string' || Array.isArray(v)) return v.length;
          if (v instanceof Map) return v.size;
          throw new UpiError('length needs text, a list, or a record', node.line);
        }
        case 'firstOf': case 'lastOf': {
          const v = evalExpr(node.expr, env);
          if (typeof v === 'string' || Array.isArray(v)) {
            if (!v.length) throw new UpiError('nothing there (empty)', node.line);
            return markShared(node.kind === 'firstOf' ? v[0] : v[v.length - 1]);
          }
          throw new UpiError('first/last needs text or a list; use field ... of ... for a record', node.line);
        }
        case 'itemOf': {
          const v = evalExpr(node.expr, env);
          const idx = needNumber(evalExpr(node.index, env), node.line);
          if (typeof v !== 'string' && !Array.isArray(v))
            throw new UpiError('item needs text or a list; use field ... of ... for a record', node.line);
          if (!Number.isInteger(idx) || idx < 1 || idx > v.length)
            throw new UpiError(`item ${idx} does not exist`, node.line);
          return markShared(v[idx - 1]);
        }
        case 'byteOf': {
          const v = evalExpr(node.expr, env);
          const idx = needNumber(evalExpr(node.index, env), node.line);
          if (typeof v !== 'string')
            throw new UpiError('byte needs text', node.line);
          if (!Number.isInteger(idx) || idx < 1 || idx > v.length)
            throw new UpiError(`byte index out of range (1 to ${v.length})`, node.line);
          return v.charCodeAt(idx - 1);
        }
        case 'uppercaseOf': return needText(evalExpr(node.expr, env), node.line).toUpperCase();
        case 'lowercaseOf': return needText(evalExpr(node.expr, env), node.line).toLowerCase();
        case 'trim': return needText(evalExpr(node.expr, env), node.line).trim();
        case 'replace': {
          const text = needText(evalExpr(node.expr, env), node.line);
          const from = needText(evalExpr(node.from, env), node.line);
          const to = needText(evalExpr(node.to, env), node.line);
          return from === '' ? text : text.split(from).join(to);
        }
        case 'split': {
          const text = needText(evalExpr(node.expr, env), node.line);
          const by = needText(evalExpr(node.by, env), node.line);
          return by === '' ? [text] : text.split(by);
        }
        case 'join': {
          const list = evalExpr(node.expr, env);
          if (!Array.isArray(list)) throw new UpiError('join needs a list', node.line);
          return list.map(format).join(needText(evalExpr(node.with, env), node.line));
        }
        case 'readFile': {
          const path = needText(evalExpr(node.expr, env), node.line);
          if (!files.has(path)) throw new UpiError(`file "${path}" does not exist`, node.line);
          return files.get(path);
        }
        case 'readLines': {
          const path = needText(evalExpr(node.expr, env), node.line);
          if (!files.has(path)) throw new UpiError(`file "${path}" does not exist`, node.line);
          const text = files.get(path);
          const lines = text.split('\n');
          if (lines.length && lines[lines.length - 1] === '') lines.pop();
          return lines;
        }
        case 'fileExists':
          return files.has(needText(evalExpr(node.expr, env), node.line)) ? 1 : 0;
        case 'gpu': {
          // CPU float32 implementation, matching the native
          // fallback semantics and error messages.
          const f32 = x => Math.fround(x);
          const numbers = (v, what) => {
            if (!Array.isArray(v)) throw new UpiError(what, node.line);
            return v.map(x => {
              if (typeof x !== 'number')
                throw new UpiError('gpu lists must contain only numbers', node.line);
              return f32(x);
            });
          };
          if (node.op === 'available') return 0;
          if (node.op === 'info') {
            const rec = new Map();
            rec.set('available', 0); rec.set('backend', 'cpu');
            rec.set('name', ''); rec.set('memory_mb', 0);
            rec.set('major', 0); rec.set('minor', 0);
            return rec;
          }
          const vals = node.args.map(e => evalExpr(e, env));
          if (node.op === 'sum' || node.op === 'relu') {
            const a = numbers(vals[0], 'gpu sum/relu needs a list of numbers');
            if (node.op === 'sum')
              return f32(a.reduce((total, x) => f32(total + x), 0));
            return a.map(x => x > 0 ? x : 0);
          }
          if (node.op === 'matmul') {
            const matrix = v => {
              if (!Array.isArray(v) || !v.length)
                throw new UpiError('gpu matmul needs non-empty matrices', node.line);
              const rows = v.map(row => numbers(row,
                'gpu matmul rows must be lists of numbers'));
              if (!rows[0].length)
                throw new UpiError('gpu matmul needs non-empty matrices', node.line);
              if (rows.some(row => row.length !== rows[0].length))
                throw new UpiError('gpu matmul rows must all have the same length', node.line);
              return rows;
            };
            const a = matrix(vals[0]), b = matrix(vals[1]);
            if (a[0].length !== b.length)
              throw new UpiError('gpu matmul inner dimensions must match', node.line);
            return a.map(row => b[0].map((_, c) => {
              let total = 0;
              for (let i = 0; i < row.length; i++)
                total = f32(total + f32(row[i] * b[i][c]));
              return total;
            }));
          }
          const a = numbers(vals[0],
            'gpu add/multiply/dot needs two lists of numbers');
          const b = numbers(vals[1],
            'gpu add/multiply/dot needs two lists of numbers');
          if (a.length !== b.length)
            throw new UpiError('gpu lists must have the same length', node.line);
          if (node.op === 'dot') {
            let total = 0;
            for (let i = 0; i < a.length; i++)
              total = f32(total + f32(a[i] * b[i]));
            return total;
          }
          return a.map((x, i) => f32(node.op === 'add' ? x + b[i] : x * b[i]));
        }
        case 'call': return callFunction(node, env);
        default: throw new UpiError('cannot evaluate ' + node.kind, node.line);
      }
    }
    function needNumber(v, line) {
      if (typeof v !== 'number') throw new UpiError('expected a number', line);
      return v;
    }
    function needText(v, line) {
      if (typeof v !== 'string') throw new UpiError('expected text', line);
      return v;
    }
    function valuesEqual(a, b) {
      if (a instanceof UpiTime || b instanceof UpiTime)
        return a instanceof UpiTime && b instanceof UpiTime &&
          a.seconds === b.seconds;
      if (Array.isArray(a) && Array.isArray(b))
        return a.length === b.length && a.every((x, i) => valuesEqual(x, b[i]));
      if (a instanceof Map && b instanceof Map)
        return a.size === b.size &&
          [...a].every(([k, x]) => b.has(k) && valuesEqual(x, b.get(k)));
      return a === b;
    }
    function evalBinary(node, env) {
      // Short-circuit: the right side of and/or only runs when the
      // left side does not already decide the result. The parser
      // gives `and` tighter binding than `or`.
      if (node.op === 'and')
        return truthy(evalExpr(node.left, env)) &&
               truthy(evalExpr(node.right, env)) ? 1 : 0;
      if (node.op === 'or')
        return truthy(evalExpr(node.left, env)) ||
               truthy(evalExpr(node.right, env)) ? 1 : 0;
      const l = evalExpr(node.left, env), r = evalExpr(node.right, env);
      switch (node.op) {
        case '+':
          if (l instanceof UpiTime && r instanceof UpiTime)
            throw new UpiError('cannot add two dates/times; subtract them or add a duration like 7 days', node.line);
          if ((l instanceof UpiTime || r instanceof UpiTime) &&
              typeof l !== 'string' && typeof r !== 'string') {
            const moment = l instanceof UpiTime ? l : r;
            const amount = l instanceof UpiTime ? r : l;
            if (typeof amount !== 'number')
              throw new UpiError('adding to a date/time needs a duration like 7 days', node.line);
            return makeTime(moment.seconds + amount, node.line);
          }
          if (Array.isArray(l) && Array.isArray(r)) {
            for (const x of l) markShared(x);
            for (const x of r) markShared(x);
            return l.concat(r);
          }
          if (l instanceof Map && r instanceof Map) {
            const out = new Map(l);
            for (const x of out.values()) markShared(x);
            for (const [k, x] of r) out.set(k, markShared(x));
            return out;
          }
          if (typeof l === 'string' || typeof r === 'string') return format(l) + format(r);
          if (Array.isArray(l) || Array.isArray(r) || l instanceof Map || r instanceof Map)
            throw new UpiError('cannot add a single value to a list or record', node.line);
          return checkNumber(needNumber(l, node.line) + needNumber(r, node.line), node.line);
        case '-':
          if (l instanceof UpiTime && r instanceof UpiTime)
            return l.seconds - r.seconds;
          if (l instanceof UpiTime) {
            if (typeof r !== 'number')
              throw new UpiError('subtracting from a date/time needs a duration like 7 days', node.line);
            return makeTime(l.seconds - r, node.line);
          }
          if (r instanceof UpiTime)
            throw new UpiError('subtracting from a date/time needs a duration like 7 days', node.line);
          return checkNumber(needNumber(l, node.line) - needNumber(r, node.line), node.line);
        case '*': return checkNumber(needNumber(l, node.line) * needNumber(r, node.line), node.line);
        case '/':
          if (needNumber(r, node.line) === 0) throw new UpiError('division by zero', node.line);
          return checkNumber(needNumber(l, node.line) / r, node.line);
        case '%':
          if (needNumber(r, node.line) === 0) throw new UpiError('division by zero', node.line);
          return checkNumber(needNumber(l, node.line) % r, node.line);
        case '==': return valuesEqual(l, r) ? 1 : 0;
        case '!=': return valuesEqual(l, r) ? 0 : 1;
        case '>': case '<': case '>=': case '<=': {
          if (l instanceof UpiTime || r instanceof UpiTime) {
            if (!(l instanceof UpiTime) || !(r instanceof UpiTime))
              throw new UpiError('cannot compare a date/time with another kind of value', node.line);
            const a = l.seconds, b = r.seconds;
            return ({ '>': a > b, '<': a < b, '>=': a >= b, '<=': a <= b })[node.op] ? 1 : 0;
          }
          const bothText = typeof l === 'string' && typeof r === 'string';
          if (!bothText) { needNumber(l, node.line); needNumber(r, node.line); }
          return ({ '>': l > r, '<': l < r, '>=': l >= r, '<=': l <= r })[node.op] ? 1 : 0;
        }
      }
    }
    function callFunction(node, env) {
      const fn = functions.get(node.name);
      if (!fn) throw new UpiError(`unknown function "${node.name}"`, node.line);
      if (fn.variadic ? node.args.length < fn.params.length - 1
                      : node.args.length !== fn.params.length)
        throw new UpiError(fn.variadic
          ? `"${node.name}" needs at least ${fn.params.length - 1} value(s), got ${node.args.length}`
          : `"${node.name}" takes ${fn.params.length} value(s), got ${node.args.length}`, node.line);
      if (++callDepth > MAX_CALL_DEPTH) { callDepth--; throw new UpiError('calls nested too deep', node.line); }
      try {
        // Lexical scope: fresh locals (params only); reads fall
        // through to the module env, never to the caller's locals.
        // Arguments are shared copy-on-write, not deep-copied.
        const local = new Map();
        local.module = moduleEnv;
        local.params = new Set(fn.params);
        const fixed = fn.variadic ? fn.params.length - 1 : fn.params.length;
        for (let i = 0; i < fixed; i++)
          local.set(fn.params[i], shareValue(evalExpr(node.args[i], env), node.args[i]));
        if (fn.variadic)
          local.set(fn.params[fixed],
                    node.args.slice(fixed).map(a => shareValue(evalExpr(a, env), a)));
        try {
          execBlock(fn.body, local);
        } catch (e) {
          if (e instanceof GiveSignal) return e.value;
          if (e instanceof BreakSignal || e instanceof ContinueSignal)
            throw new UpiError(`"${e instanceof BreakSignal ? 'break' : 'continue'}" outside a loop`, e.line);
          if (e instanceof UpiError) e.frames.push({ name: node.name, line: node.line, col: node.col || 1 });
          throw e;
        }
        return 0;
      } finally { callDepth--; }
    }
    function execBlock(stmts, env) { for (const s of stmts) exec(s, env); }
    function exec(stmt, env) {
      step(stmt.line);
      switch (stmt.kind) {
        case 'let': setVar(env, stmt.name, shareValue(evalExpr(stmt.expr, env), stmt.expr)); break;
        case 'global': {
          const value = shareValue(evalExpr(stmt.expr, env), stmt.expr);
          globals.add(stmt.name);
          moduleEnv.set(stmt.name, value);
          if (env !== moduleEnv && !env.params.has(stmt.name)) env.delete(stmt.name);
          break;
        }
        case 'show': output.push(stmt.exprs.map(e => format(evalExpr(e, env))).join(' ')); break;
        case 'exit': {
          let code = 0;
          if (stmt.expr) {
            code = evalExpr(stmt.expr, env);
            if (!Number.isInteger(code) || code < 0 || code > 255)
              throw new UpiError('exit code must be a whole number from 0 to 255', stmt.line);
          }
          throw new ExitSignal(code);
        }
        case 'give': throw new GiveSignal(shareValue(evalExpr(stmt.expr, env), stmt.expr), stmt.line);
        case 'break': throw new BreakSignal(stmt.line);
        case 'continue': throw new ContinueSignal(stmt.line);
        case 'ask': {
          if (!input.length) throw new UpiError('ask: no more input (add values in the Input box)', stmt.line);
          const raw = String(input.shift()).trim();
          const num = Number(raw);
          setVar(env, stmt.name, raw !== '' && isFinite(num) ? num : raw);
          break;
        }
        case 'function': functions.set(stmt.name, stmt); break;
        case 'when': {
          let done = false;
          for (const branch of stmt.branches) {
            if (truthy(evalExpr(branch.cond, env))) {
              execBlock(branch.body, env); done = true; break;
            }
          }
          if (!done && stmt.otherwise) execBlock(stmt.otherwise, env);
          break;
        }
        case 'try':
          try {
            execBlock(stmt.body, env);
          } catch (e) {
            // Only runtime errors are caught: give/break/continue/
            // exit pass through, and so does the safety cap.
            if (!(e instanceof UpiError) || e.fatal) throw e;
            if (stmt.errorName) setVar(env, stmt.errorName, e.baseMessage);
            execBlock(stmt.handler, env);
          }
          break;
        case 'while':
          while (truthy(evalExpr(stmt.cond, env))) {
            step(stmt.line);
            try { execBlock(stmt.body, env); }
            catch (e) {
              if (e instanceof BreakSignal) break;
              if (!(e instanceof ContinueSignal)) throw e;
            }
          }
          break;
        case 'repeat': {
          const n = needNumber(evalExpr(stmt.count, env), stmt.line);
          for (let i = 0; i < n; i++) {
            step(stmt.line);
            try { execBlock(stmt.body, env); }
            catch (e) {
              if (e instanceof BreakSignal) break;
              if (!(e instanceof ContinueSignal)) throw e;
            }
          }
          break;
        }
        case 'forEach': {
          const value = evalExpr(stmt.expr, env);
          const list = value instanceof Map ? [...value.keys()] : value;
          if (!Array.isArray(list)) throw new UpiError('for each needs a list or a record', stmt.line);
          for (const item of list.slice()) {
            step(stmt.line);
            setVar(env, stmt.name, markShared(item));
            try { execBlock(stmt.body, env); }
            catch (e) {
              if (e instanceof BreakSignal) break;
              if (!(e instanceof ContinueSignal)) throw e;
            }
          }
          break;
        }
        case 'addTo': {
          const current = getVar(env, stmt.name, stmt.line);
          if (current instanceof UpiTime) {
            const amount = evalExpr(stmt.expr, env);
            if (typeof amount !== 'number')
              throw new UpiError('adding to a date/time needs a duration like 7 days', stmt.line);
            setVar(env, stmt.name, makeTime(current.seconds + amount, stmt.line));
          } else {
            mutableContainer(env, stmt.name, stmt.line, false)
              .push(shareValue(evalExpr(stmt.expr, env), stmt.expr));
          }
          break;
        }
        case 'setField': {
          const record = mutableContainer(env, stmt.name, stmt.line, true);
          const key = needText(evalExpr(stmt.key, env), stmt.line);
          record.set(key, shareValue(evalExpr(stmt.expr, env), stmt.expr));
          break;
        }
        case 'removeField': {
          const record = mutableContainer(env, stmt.name, stmt.line, true);
          const key = needText(evalExpr(stmt.key, env), stmt.line);
          if (!record.delete(key))
            throw new UpiError(`record has no field '${key}'`, stmt.line);
          break;
        }
        case 'setItem': {
          const list = mutableContainer(env, stmt.name, stmt.line, false);
          const idx = needNumber(evalExpr(stmt.index, env), stmt.line);
          if (!Number.isInteger(idx) || idx < 1 || idx > list.length)
            throw new UpiError(`item ${idx} does not exist`, stmt.line);
          list[idx - 1] = shareValue(evalExpr(stmt.expr, env), stmt.expr);
          break;
        }
        case 'remove': {
          const list = mutableContainer(env, stmt.name, stmt.line, false);
          if (!list.length) throw new UpiError('cannot remove from an empty list', stmt.line);
          if (stmt.which === 'first') list.shift();
          else if (stmt.which === 'last') list.pop();
          else {
            const idx = needNumber(evalExpr(stmt.index, env), stmt.line);
            if (!Number.isInteger(idx) || idx < 1 || idx > list.length)
              throw new UpiError(`item ${idx} does not exist`, stmt.line);
            list.splice(idx - 1, 1);
          }
          break;
        }
        case 'writeFile': case 'appendFile': {
          const path = needText(evalExpr(stmt.path, env), stmt.line);
          const text = format(evalExpr(stmt.expr, env));
          files.set(path, stmt.kind === 'appendFile' ? (files.get(path) || '') + text : text);
          break;
        }
        case 'expr': evalExpr(stmt.expr, env); break;
        default: throw new UpiError('cannot run ' + stmt.kind, stmt.line);
      }
    }

    const program = parseProgram(source);
    try {
      execBlock(program, moduleEnv);
    } catch (e) {
      if (e instanceof ExitSignal) return { output: output.join('\n') + (output.length ? '\n' : ''), files: Object.fromEntries(files), exitCode: e.code };
      if (e instanceof GiveSignal) throw new UpiError('give outside a function', e.line);
      if (e instanceof BreakSignal || e instanceof ContinueSignal)
        throw new UpiError(`"${e instanceof BreakSignal ? 'break' : 'continue'}" outside a loop`, e.line);
      if (e instanceof UpiError && e.frames.length) e.message = errorText(e);
      throw e;
    }
    return { output: output.join('\n') + (output.length ? '\n' : ''), files: Object.fromEntries(files) };
  }

  return { run, UpiError, version: '1.1.2 (playground)' };
});
