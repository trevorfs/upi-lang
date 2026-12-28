/* Inline upi.js into index.html so the playground works as a single file
   (file previews and shares often serve only the HTML, so an external
   <script src="upi.js"> never loads and Run fails with
   "Can't find variable: Upi"). Usage: node build.js */
'use strict';
const fs = require('fs');
const path = require('path');
const dir = __dirname;
const interpreter = fs.readFileSync(path.join(dir, 'upi.js'), 'utf8');
if (interpreter.includes('</script'))
  throw new Error('upi.js contains </script> and cannot be inlined safely');
const block =
  '<!-- BEGIN INLINED UPI INTERPRETER (generated from upi.js by build.js; do not edit) -->\n' +
  '<script>\n' + interpreter + '</script>\n' +
  '<!-- END INLINED UPI INTERPRETER -->';
const htmlPath = path.join(dir, 'index.html');
let html = fs.readFileSync(htmlPath, 'utf8');
const marked = /<!-- BEGIN INLINED UPI INTERPRETER[\s\S]*?<!-- END INLINED UPI INTERPRETER -->/;
if (marked.test(html)) html = html.replace(marked, block);
else if (html.includes('<script src="upi.js"></script>'))
  html = html.replace('<script src="upi.js"></script>', block);
else throw new Error('index.html has no inlined-interpreter markers or upi.js script tag');
fs.writeFileSync(htmlPath, html);
console.log('inlined upi.js into index.html (' + html.length + ' bytes)');
