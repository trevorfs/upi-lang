/* Inline upi.js into index.html so the playground works as a single file
   (file previews and shares often serve only the HTML, so an external
   <script src="upi.js"> never loads and Run fails with
   "Can't find variable: Upi"). Usage: node build.js */
'use strict';
const fs = require('fs');
const path = require('path');
const dir = __dirname;
const interpreter = fs.readFileSync(path.join(dir, 'upi.js'), 'utf8');
const wasmLoader = fs.readFileSync(path.join(dir, 'upi-wasm.js'), 'utf8');
for (const [name, code] of [['upi.js', interpreter], ['upi-wasm.js', wasmLoader]])
  if (code.includes('</script'))
    throw new Error(name + ' contains </script> and cannot be inlined safely');
const block =
  '<!-- BEGIN INLINED UPI INTERPRETER (generated from upi.js by build.js; do not edit) -->\n' +
  '<script>\n' + interpreter + '</script>\n' +
  '<!-- END INLINED UPI INTERPRETER -->\n' +
  '<!-- BEGIN INLINED UPI WASM LOADER (generated from upi-wasm.js by build.js; do not edit) -->\n' +
  '<script>\n' + wasmLoader + '</script>\n' +
  '<!-- END INLINED UPI WASM LOADER -->';
const htmlPath = path.join(dir, 'index.html');
let html = fs.readFileSync(htmlPath, 'utf8');
/* Consume the interpreter block plus every following wasm-loader
   block (older regens could duplicate the loader); stopping at the
   first END marker would leave a stale loader copy behind. */
const marked = /<!-- BEGIN INLINED UPI INTERPRETER[\s\S]*?<!-- END INLINED UPI INTERPRETER -->(?:\s*<!-- BEGIN INLINED UPI WASM LOADER[\s\S]*?<!-- END INLINED UPI WASM LOADER -->)*/;
if (marked.test(html)) html = html.replace(marked, () => block);
else if (html.includes('<script src="upi.js"></script>'))
  html = html.replace('<script src="upi.js"></script>', block);
else throw new Error('index.html has no inlined-interpreter markers or upi.js script tag');
fs.writeFileSync(htmlPath, html);
console.log('inlined upi.js + upi-wasm.js into index.html (' + html.length + ' bytes)');
