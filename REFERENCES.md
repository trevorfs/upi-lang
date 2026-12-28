# Referensi GitHub untuk Upi

Dicatat 2026-12-28. Adaptasi ide saja. Jangan copy kode tanpa lisensi jelas
dan atribusi. Upi sendiri MIT, experimental v0.4.

## Yang sudah kita punya

- Tokenizer -> parser -> AST, syntax error sebelum side effect.
- AST -> bytecode -> stack VM, mode --tree untuk differential test.
- List, text, file, JSON/record, date/time UTC, HTTP/HTTPS native.
- Playground JS single-file, tests .upi + .out/.err, benchmarks.
- README experimental, CONTRIBUTING, CHANGELOG, LICENSE MIT, VERSION.
- Belum: package manager, module/import resmi, variadic args, closures/upvalues,
  GC umum, self-hosting, registry, lockfile, formatter/LSP.

## Bahasa sederhana + bytecode VM

### Crafting Interpreters / Lox
- Repo: https://github.com/munificent/craftinginterpreters/blob/main/LICENSE
- Lisensi: kode .c/.h/.java/.lox MIT; teks buku CC BY-NC-ND 4.0.
  Artinya ide dan kode MIT boleh diadaptasi dengan atribusi, teks buku jangan dicopy.
- Berguna: urutan belajar tree-walk lalu bytecode, call frames, closures/upvalues,
  GC mark-sweep, string interning, hash table, test suite per fitur.
- Sudah punya: tokenizer/parser/AST/bytecode stack VM, recursion, locals tidak bocor.
- Ambil berikutnya: closures/upvalues, disassembler bytecode untuk debug,
  stack trace dengan nama fungsi + baris, GC atau arena yang jelas batasnya.

### Wren
- Repo disebut di hasil pencarian: https://github.com/wren-lang/wren
- Lisensi MIT.
- Berguna: VM C kecil <4000 semicolon, single-pass compiler ke bytecode,
  fibers, C embedding API, host mengontrol module loading dan foreign functions.
- Sudah punya: native C satu file, bytecode VM, playground.
- Ambil berikutnya: pisahkan core VM dari CLI, API embed sederhana,
  module loader yang host bisa batasi, fibers hanya kalau bot butuh async.

### Lua
- Manual: https://lua.org/manual/5.5/manual.html
- Lisensi MIT.
- Berguna: register-based VM, satu struktur table untuk array+record,
  coroutines, incremental GC, C API lewat virtual stack, stdlib kecil.
- Sudah punya: list + record terpisah, JSON, HTTP.
- Ambil berikutnya: pertimbangkan register VM hanya setelah benchmark membuktikan
  stack VM jadi bottleneck; jangan ganti arsitektur karena ikut-ikutan.
  Table tunggal mungkin menyederhanakan bahasa, tapi bisa mengaburkan
  list vs record yang sekarang jelas buat pemula.

### Janet
- Repo: https://github.com/janet-lang/janet
- Lisensi MIT.
- Berguna: bytecode VM + REPL + debugger, fibers/green threads, event loop,
  socket/subprocess/filesystem di core, PEG, distribusi janet.c/janet.h,
  package manager jpm dan library spork terpisah dari core.
- Sudah punya: file, HTTP, JSON, date, playground.
- Ambil berikutnya: REPL resmi, stack trace/debugger sederhana,
  stdlib di luar core, event loop hanya setelah HTTP client stabil.

## Self-hosting

### chibicc
- Repo: https://github.com/lynn/chibicc (fork MIT; upstream rui314/chibicc MIT)
- Berguna: compiler kecil readable, incremental commit per fitur,
  self-hosting dibuktikan dengan compile dirinya + program nyata,
  output assembly lalu pakai assembler/linker yang ada.
- Untuk Upi: jangan langsung native codegen. Tahap aman:
  1. Tulis lexer Upi pakai Upi, output token JSON, bandingkan dengan native.
  2. Parser Upi pakai Upi, output AST JSON.
  3. Compiler AST -> bytecode Upi pakai Upi.
  4. Bootstrap 3 tahap: native menjalankan compiler-Upi, hasil bytecode
     menjalankan compiler-Upi lagi, output harus identik.
- Syarat bahasa sebelum itu: module/import, variadic args, string builder
  efisien, map/record iterasi stabil, error handling, baca argv, exit code.

### Simpler / Pry / not-abc
- https://github.com/isene/simpler — Unlicense. Ide: spec satu halaman,
  compiler ditulis di bahasanya, transpile ke C, bootstrap fixpoint
  byte-identical 3 tahap, C compiler saja untuk bootstrap.
- https://github.com/Baitinq/pry-lang/ — lisensi belum terverifikasi di
  pencarian ini, jadi ide saja: multi-stage bootstrap, compiler modular.
- not-abc — lisensi belum terverifikasi, ide saja: bahasa sangat kecil pun
  cukup untuk compiler kalau nilai dan builtin dipilih tepat; bukti
  self-hosting = output compiler untuk dirinya identik (diff kosong).
- Untuk Upi: target bukti yang sama, tapi targetnya bytecode, bukan LLVM.
  Simpan seed bootstrap: native/upi.c tetap ada sebagai stage-0 selamanya,
  seperti Python/C. Independen bukan berarti menghapus seed.

## Package manager

### Go modules / Minimal Version Selection
- https://research.swtch.com/vgo-principles
- https://go.googlesource.com/proposal/+/052dc08f85e77907e2e7d193bb549bf5f13aba3b/design/24301-versioned-go.md
- Ide: dependency hanya menyatakan versi minimum. Resolver memilih
  maksimum dari minimum yang diminta. Tidak ada SAT solver, tidak ada
  backtracking, hasil deterministik, publish versi baru tidak mengubah
  build orang. Import compatibility rule: path sama = harus kompatibel;
  major baru = path baru.
- Cocok untuk Upi karena sederhana dan bisa ditulis pakai Upi sendiri.
- Rancangan awal Upi:
  - Manifest `upi.json`: name, version, dependencies {name: "1.2.0"} minimum.
  - Lockfile `upi.lock.json`: versi terpilih + hash SHA-256 tiap paket.
    MVS tidak wajib lockfile, tapi hash tetap perlu untuk keamanan.
  - Registry awal: index JSON statis di GitHub Pages / repo git,
    paket = tarball/zip berisi file .upi + upi.json. Belum perlu server.
  - Install ke folder lokal `upi_packages/<name>/`, tidak global.
  - `use "name"` / import membaca dari folder itu saja, tanpa script
    install yang menjalankan kode sembarangan.
  - Verifikasi hash sebelum ekstrak, tolak path traversal di arsip.

### Cargo / pnpm / Cosm (ide saja)
- Cargo: manifest + lockfile + registry index, resolver range semver.
  Lebih fleksibel tapi resolver jauh lebih rumit dari MVS.
- pnpm: content-addressable store, hardlink, lockfile berversi.
  Berguna nanti kalau paket besar; awal cukup folder lokal.
- Cosm https://github.com/renehiemstra/cosm/blob/HEAD/README.md :
  MVS tanpa lockfile, registry git, core language-agnostic + plugin.
  Lisensi belum terverifikasi di pencarian ini, ide saja.

## Urutan rekomendasi

1. Module/import lokal + argv + exit code + error handling.
2. Variadic args + closures/upvalues + stack trace.
3. Package manager MVS + lockfile hash + registry index statis.
4. REPL + formatter sederhana + dokumentasi pemula.
5. Lexer/parser/compiler Upi ditulis pakai Upi, bootstrap 3 tahap identik.
6. Baru pertimbangkan register VM / JIT / native codegen dari benchmark.
