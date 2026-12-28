#!/usr/bin/env node
// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
// Requires Node 22+ (WebSocket) and Chrome. Set CHROME for a nonstandard path.
// Usage: node tools/web-smoke.mjs <build/web dir> <App.html>
// Passes when the page logs two "tick:" lines (the run loop survived its
// Asyncify rewinds) and throws nothing.
import {spawn} from 'node:child_process';
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';

const [dir, page] = process.argv.slice(2);
const chrome = process.env.CHROME || '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome';
const types = {'.html': 'text/html', '.js': 'text/javascript', '.wasm': 'application/wasm'};
const srv = http.createServer((q, r) => {
  const file = q.url.split('?')[0];
  if (!/^\/[\w.-]+\.(html|js|wasm|data)$/.test(file)) {
    r.writeHead(404);
    return r.end();
  }
  fs.readFile(path.join(dir, file), (e, d) => {
    if (e) { r.writeHead(404); return r.end(); }
    r.writeHead(200, {'content-type': types[path.extname(file)] || 'application/octet-stream'});
    r.end(d);
  });
});
await new Promise(ok => srv.listen(0, '127.0.0.1', ok));
const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'ge-web-smoke-'));
const proc = spawn(chrome, ['--headless=new', '--mute-audio', '--remote-debugging-port=0',
  `--user-data-dir=${profile}`, '--use-angle=metal', 'about:blank']);
let result;
// A renderer can abort before DevTools reports anything useful (🎯T289).
// Keep the diagnostic specific without dumping the browser's stderr.
let sandboxFailure = false;
// The message can straddle two chunks, so match against a short tail.
let stderrTail = '';
proc.stderr.on('data', data => {
  stderrTail = (stderrTail + data).slice(-512);
  if (/sandbox initialization failed|failed to initialize sandbox/i.test(stderrTail)) sandboxFailure = true;
});
function failureReason(why) {
  const reason = why || 'DevTools connection failed';
  return sandboxFailure ? `${reason} (Chrome failed to initialize its sandbox)` : reason;
}
const timeout = setTimeout(() => finish(1, 'no two "tick:" lines in 30 s'), 30000);
function finish(code, why) {
  if (result !== undefined) return;
  result = code;
  clearTimeout(timeout);
  console.log(`web-smoke: ${code ? 'FAIL' : 'PASS'} — ${code ? failureReason(why) : why}`);
  proc.kill();
  setTimeout(() => proc.kill('SIGKILL'), 3000).unref();
}
proc.once('error', e => finish(1, e.message));
proc.once('close', (code, signal) => {
  if (result === undefined) console.error('web-smoke: FAIL —', failureReason(`Chrome exited early (${signal ?? code})`));
  fs.rmSync(profile, {recursive: true, force: true, maxRetries: 5});
  process.exit(result ?? 1);
});

async function observe() {
  const port = await new Promise(ok => proc.stderr.on('data', d => {
    const m = String(d).match(/127\.0\.0\.1:(\d+)\/devtools/);
    if (m) ok(m[1]);
  }));
  const tab = (await (await fetch(`http://127.0.0.1:${port}/json`)).json()).find(t => t.type === 'page');
  const ws = new WebSocket(tab.webSocketDebuggerUrl);
  ws.onerror = e => finish(1, e.message);
  ws.onclose = () => finish(1, 'Chrome disconnected');
  await new Promise(ok => { ws.onopen = ok; });
  let ticks = 0, id = 0;
  const send = (method, params = {}) => ws.send(JSON.stringify({id: ++id, method, params}));
  ws.onmessage = e => {
    const m = JSON.parse(e.data);
    if (m.method === 'Runtime.exceptionThrown') {
      const x = m.params.exceptionDetails;
      finish(1, `${x.exception?.description || x.text}`);
    }
    if (m.method === 'Runtime.consoleAPICalled' &&
        m.params.args.some(a => String(a.value).includes('tick: dt=')) && ++ticks === 2) {
      finish(0, 'two TiltBuggy ticks');
    }
  };
  send('Runtime.enable');
  send('Page.navigate', {url: `http://127.0.0.1:${srv.address().port}/${page}`});
}
observe().catch(e => finish(1, e.message));
