/* Upi WebAssembly engine: the native C interpreter (../native/upi.c)
 * compiled to wasm32-wasi, so the playground runs the exact same
 * bytecode VM as the CLI instead of a second implementation.
 * Build it with ./build-wasm.sh (needs a WASI SDK); the GitHub Pages
 * workflow builds and ships upi.wasm next to index.html. When the
 * .wasm file is absent (single-file preview, file://) or the browser
 * cannot instantiate it (setjmp needs WebAssembly exception handling),
 * index.html falls back to the JS interpreter in upi.js.
 *
 * The WASI shim below is deliberately small: stdout/stderr capture,
 * stdin lines for `ask`, an in-memory file system reset per run
 * (same contract as the JS playground), clock, and randomness.
 * Sockets do not exist here: http get/post and serve website are
 * clear native-only errors from the C code itself. There is no step
 * safety cap in the WASM engine (native `while` has no cap either);
 * the JS fallback keeps its cap. */
(function (root, factory) {
  const api = factory();
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.UpiWasm = api;
})(typeof self !== 'undefined' ? self : this, function () {
  'use strict';
  const ERRNO_BADF = 8, ERRNO_NOENT = 44, ERRNO_ISDIR = 31;

  async function load(source) {
    let bytes = source;
    if (typeof source === 'string') {
      const response = await fetch(source);
      if (!response.ok) throw new Error('cannot fetch ' + source);
      bytes = await response.arrayBuffer();
    }
    const module = await WebAssembly.compile(bytes);
    return { run: (src, options) => runOnce(module, src, options || {}) };
  }

  async function runOnce(module, source, options) {
    let memory = null;
    let stdout = '', stderr = '';
    const stdin = new TextEncoder().encode(
      (options.input || []).map(line => line + '\n').join(''));
    let stdinPos = 0;
    const files = new Map(); /* path -> Uint8Array, reset per run */
    const fds = new Map();   /* fd -> {path, pos, append} */
    let nextFd = 4; /* fd 3 is the preopened '.' directory */
    const view = () => new DataView(memory.buffer);
    const bytesAt = (ptr, len) => new Uint8Array(memory.buffer, ptr, len);
    const writeU32 = (ptr, v) => view().setUint32(ptr, v, true);
    const writeU64 = (ptr, v) => view().setBigUint64(ptr, BigInt(v), true);

    function filestat(buf, size, filetype) {
      bytesAt(buf, 64).fill(0);
      view().setUint8(buf + 16, filetype);
      writeU64(buf + 32, size);
      return 0;
    }
    const wasi = {
      environ_sizes_get: (countPtr, sizePtr) => {
        writeU32(countPtr, 0); writeU32(sizePtr, 0); return 0;
      },
      environ_get: () => 0,
      clock_time_get: (id, precision, resultPtr) => {
        writeU64(resultPtr, BigInt(Date.now()) * 1000000n); return 0;
      },
      random_get: (buf, len) => {
        const target = bytesAt(buf, len);
        if (typeof crypto !== 'undefined' && crypto.getRandomValues)
          crypto.getRandomValues(target);
        else for (let i = 0; i < len; i++) target[i] = Math.random() * 256;
        return 0;
      },
      proc_exit: (code) => { throw { upiExit: code }; },
      sched_yield: () => 0,
      fd_prestat_get: (fd, buf) => {
        if (fd !== 3) return ERRNO_BADF;
        view().setUint8(buf, 0); /* prestat type: directory */
        writeU32(buf + 4, 1);    /* name length: '.' */
        return 0;
      },
      fd_prestat_dir_name: (fd, pathPtr, pathLen) => {
        if (fd !== 3) return ERRNO_BADF;
        bytesAt(pathPtr, Math.min(pathLen, 1)).set([46]); /* '.' */
        return 0;
      },
      fd_fdstat_get: (fd, buf) => {
        bytesAt(buf, 24).fill(0);
        const isFile = fds.has(fd);
        view().setUint8(buf, fd === 3 ? 3 : isFile ? 4 : 2); /* regular file / character device */
        if (isFile && fds.get(fd).append) view().setUint16(buf + 2, 1, true);
        return (fd <= 3 || isFile) ? 0 : ERRNO_BADF;
      },
      fd_fdstat_set_flags: () => 0,
      fd_filestat_get: (fd, buf) => {
        if (fd <= 2) return filestat(buf, 0, 2);
        const entry = fds.get(fd);
        if (!entry) return ERRNO_BADF;
        return filestat(buf, files.get(entry.path).length, 4);
      },
      fd_close: (fd) => { fds.delete(fd); return 0; },
      fd_seek: (fd, offset, whence, newPosPtr) => {
        const entry = fds.get(fd);
        if (!entry) return ERRNO_BADF;
        const size = files.get(entry.path).length;
        let pos = whence === 0 ? Number(offset)
          : whence === 1 ? entry.pos + Number(offset)
          : size + Number(offset);
        if (pos < 0) return 28; /* EINVAL */
        entry.pos = pos;
        writeU64(newPosPtr, pos);
        return 0;
      },
      fd_read: (fd, iovs, iovsLen, resultPtr) => {
        let total = 0;
        for (let i = 0; i < iovsLen; i++) {
          const ptr = view().getUint32(iovs + i * 8, true);
          const len = view().getUint32(iovs + i * 8 + 4, true);
          let chunk;
          if (fd === 0) {
            chunk = stdin.subarray(stdinPos, stdinPos + len);
            stdinPos += chunk.length;
          } else {
            const entry = fds.get(fd);
            if (!entry) return ERRNO_BADF;
            const data = files.get(entry.path);
            chunk = data.subarray(entry.pos, entry.pos + len);
            entry.pos += chunk.length;
          }
          bytesAt(ptr, chunk.length).set(chunk);
          total += chunk.length;
          if (chunk.length < len) break;
        }
        writeU32(resultPtr, total);
        return 0;
      },
      fd_write: (fd, iovs, iovsLen, resultPtr) => {
        let total = 0;
        for (let i = 0; i < iovsLen; i++) {
          const ptr = view().getUint32(iovs + i * 8, true);
          const len = view().getUint32(iovs + i * 8 + 4, true);
          const chunk = bytesAt(ptr, len).slice();
          if (fd === 1) stdout += new TextDecoder().decode(chunk);
          else if (fd === 2) stderr += new TextDecoder().decode(chunk);
          else {
            const entry = fds.get(fd);
            if (!entry) return ERRNO_BADF;
            let data = files.get(entry.path);
            const end = entry.pos + chunk.length;
            if (end > data.length) {
              const grown = new Uint8Array(end);
              grown.set(data);
              data = grown;
              files.set(entry.path, data);
            }
            data.set(chunk, entry.pos);
            entry.pos = end;
          }
          total += len;
        }
        writeU32(resultPtr, total);
        return 0;
      },
      path_open: (dirfd, dirflags, pathPtr, pathLen, oflags,
                  rightsBase, rightsInh, fdflags, openedFdPtr) => {
        let path = new TextDecoder().decode(bytesAt(pathPtr, pathLen));
        path = path.replace(/^\.\//, '');
        const CREAT = 1, DIRECTORY = 2, TRUNC = 8;
        if (oflags & DIRECTORY) return ERRNO_ISDIR;
        if (!files.has(path)) {
          if (!(oflags & CREAT)) return ERRNO_NOENT;
          files.set(path, new Uint8Array(0));
        }
        if (oflags & TRUNC) files.set(path, new Uint8Array(0));
        const append = (fdflags & 1) !== 0;
        const fd = nextFd++;
        fds.set(fd, { path, pos: append ? files.get(path).length : 0, append });
        writeU32(openedFdPtr, fd);
        return 0;
      },
      path_filestat_get: (fd, flags, pathPtr, pathLen, buf) => {
        let path = new TextDecoder().decode(bytesAt(pathPtr, pathLen));
        path = path.replace(/^\.\//, '');
        if (!files.has(path)) return ERRNO_NOENT;
        return filestat(buf, files.get(path).length, 4);
      },
      path_readlink: () => ERRNO_NOENT,
      poll_oneoff: (inPtr, outPtr, nsubscriptions, resultPtr) => {
        writeU32(resultPtr, 0);
        return 0;
      },
    };
    /* Any other WASI import the libc asks for gets a clear errno
     * instead of failing instantiation. */
    const imports = {};
    for (const imp of WebAssembly.Module.imports(module)) {
      if (imp.module !== 'wasi_snapshot_preview1') continue;
      imports[imp.name] = wasi[imp.name] || (() => ERRNO_BADF);
    }
    const instance = await WebAssembly.instantiate(module, {
      wasi_snapshot_preview1: imports,
    });
    memory = instance.exports.memory;
    if (instance.exports._initialize) instance.exports._initialize();
    const encoded = new TextEncoder().encode(source);
    const ptr = instance.exports.malloc(encoded.length + 1);
    bytesAt(ptr, encoded.length).set(encoded);
    view().setUint8(ptr + encoded.length, 0);
    let status;
    try {
      status = instance.exports.upi_run_source(ptr, 0, 0);
    } catch (e) {
      if (e && typeof e.upiExit === 'number') status = e.upiExit;
      else throw e;
    }
    if (status !== 0 && stderr) {
      const message = stderr.trim().replace(/^error /, '');
      const err = new Error(message);
      err.output = stdout;
      err.exitCode = status;
      throw err;
    }
    return { output: stdout, exitCode: status };
  }
  return { load };
});
