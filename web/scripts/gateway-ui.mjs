#!/usr/bin/env node
// gateway-ui.mjs — reproduce and catalogue the errors of driving peers through a
// USB-connected board in TesserUI's launcher (nightly card 2026-12-06-gateway-ui-repro).
//
// Leo's path: the launcher in Chrome on a Mac, one board (gledopto-c) over USB
// (Web Serial), its peers (devkit-2, gledopto-d) over NowTP. A headless browser
// has no Web Serial, so the launcher is driven through TesserUI's bridge
// (bridge/bridge.mjs), which carries a serial port over WebSocket and serves
// the launcher itself from web/dist (build it first: `pnpm build`).
//
// The script:
//   - starts the bridge (--no-mdns: no node list, only the serial way, like Leo's path);
//   - opens gledopto-c's port BY ITS by-path (resolved to its /dev/ttyUSB* name at run
//     time; the never-touch board is excluded by its own by-path, never "the only port");
//   - runs scenarios a-e (serial modes) or a+c (direct-HTTP modes), each a set number of
//     times, and records everything that isn't a success, with the time and the scenario:
//       * every reply with an error status, as the launcher's client gets it (the serial
//         line is logged frame by frame through a relay between page and bridge);
//       * console errors and page errors;
//       * the text of every toast the page shows (a MutationObserver in the page);
//       * for slow replies: whether one came later and how late (request/reply matched
//         by their envelope id in the relay log, against REQUEST_TIMEOUT_MS).
//   - samples /sys/status (heap, minHeap, maxBlock) of all three boards and gledopto-c's
//     /sys/peers/status every 10 s, nothing more often: over Wi-Fi HTTP, never over a
//     serial port (the 2026-12-06-0000 run's smoke died opening gledopto-d's port while
//     something else still held it open; d has a Wi-Fi address now, 192.168.10.25).
//
// Modes (the second part of the card, to tell the layers apart):
//   --mode serial-nowtp    the launcher over serial, /sys/peers/order nowtp (part 1)
//   --mode serial-udp      the launcher over serial, order set to udp/wifi: no NowTP route
//   --mode http-gateway    gledopto-c's own page over Wi-Fi HTTP: no serial line
//   --mode direct-peer     devkit-2's own page directly: no gateway
//
// Usage: node scripts/gateway-ui.mjs --mode <m> --out <dir> [--boards <file>] [--a N] [--b N] [--c-min M]
//                                          [--d N] [--e-min M] [--c-sec S] [--e-sec S]
// Results (events.jsonl, samples.jsonl; serial.jsonl for the serial modes, ws.jsonl for
// the direct ones — the frames the launcher's line carried) go in --out, outside the repo.

import { spawn } from 'node:child_process';
import { appendFileSync, existsSync, mkdirSync, readFileSync, readlinkSync } from 'node:fs';
import { WebSocketServer, WebSocket } from 'ws';
import { chromium } from '@playwright/test';
import { waitForValues } from './wait-for-values.mjs';
import { boardIp, boardIpByMac, loadBenchBoards } from './bench-boards.mjs';

const WEB = new URL('..', import.meta.url);
const BRIDGE = new URL('../../bridge/', import.meta.url); // TesserUI/bridge, beside web/

// The bench (tk_boards.json). gledopto-c is the gateway on USB; devkit-2 the peer to
// measure; gledopto-d a known-faulty radio, kept as a peer but counted apart.
// The boards' addresses come from the bench's boards file (--boards, else
// $TK_BOARDS, the file tk reads), not constants: a hardcoded address goes
// stale when a board moves (devkit-2: 192.168.10.28 -> 192.168.10.6 on
// 2026-12-21, and every sample lost its devkit-2 row to "fetch failed").
const C_PATH = '/dev/serial/by-path/pci-0000:00:14.0-usb-0:9:1.0-port0'; // gateway
const NEVER_TOUCH = '/dev/serial/by-path/pci-0000:00:14.0-usb-0:10:1.0-port0'; // "soleil"
// The boards' MAC ids, as /sys/peers/status lists them (lowercase, no colons): a peer's
// mount name under /peers is looked up by it, not guessed from the label.
const C_MAC = '704bca8fbde4';
const D2_MAC = 'b0a732144a68';
const D_MAC = '489d31c5ce48';
// web/src/client/types.ts: the client gives up on a request after this long.
const REQUEST_TIMEOUT_MS = 6000;
const BRIDGE_PORT = 8910;
const RELAY_PORT = 8911;

const args = process.argv.slice(2);
const arg = (f, d) => { const i = args.indexOf(f); return i >= 0 ? args[i + 1] : d; };
const boardsFile = arg('--boards', process.env.TK_BOARDS);
let benchBoards = null;
if (boardsFile) {
  try { benchBoards = loadBenchBoards(boardsFile); }
  catch (e) { die(`cannot read the bench boards file ${boardsFile}: ${e.message}`); }
}
// By name first, then by MAC: the boards file need not use these labels
// (the hil_boards example names them DEVKIT-V3 / Gledopto).
const benchIp = (name, mac) => {
  const ip = benchBoards && (boardIp(benchBoards, name) ?? boardIpByMac(benchBoards, mac));
  if (!ip) die(`no usable url for ${name} in the bench boards file (${boardsFile ?? 'none given: pass --boards or set TK_BOARDS'})`);
  return ip;
};
const C_IP = benchIp('gledopto-c', C_MAC);
const D2_IP = benchIp('devkit-2', D2_MAC);
const D_IP = benchIp('gledopto-d', D_MAC); // over Wi-Fi (tesserkit-ce48.local); never open its port
const mode = arg('--mode', 'serial-nowtp');
if (!['serial-nowtp', 'serial-udp', 'http-gateway', 'direct-peer'].includes(mode)) die('bad --mode');
const outDir = arg('--out');
if (!outDir) die('--out <dir> is required (results stay outside the repository)');
const N_A = Number(arg('--a', 10)); // scenario a: attempts per peer
const N_B = Number(arg('--b', 5)); // scenario b: write/read/write-back cycles per peer
const C_MS = arg('--c-sec') ? Number(arg('--c-sec')) * 1000 : Number(arg('--c-min', 10)) * 60000;
const N_D = Number(arg('--d', 10)); // scenario d: reloads
const E_MS = arg('--e-sec') ? Number(arg('--e-sec')) * 1000 : Number(arg('--e-min', 15)) * 60000;
const serialMode = mode.startsWith('serial');

function die(msg) { console.error(`gateway-ui: ${msg}`); process.exit(2); }
mkdirSync(outDir, { recursive: true });
const eventsPath = `${outDir}/events.jsonl`;
const samplesPath = `${outDir}/samples.jsonl`;
const serialPath = `${outDir}/serial.jsonl`;
let scenario = 'setup';
function event(kind, extra) {
  // kind first: an event's own kind field (attempt's, a toast's) may override it.
  appendFileSync(eventsPath, JSON.stringify({ ts: Date.now(), scenario, kind, ...extra }) + '\n');
}
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let samplerStopped = false;

// ---------------------------------------------------------------- the bridge
let bridge = null;
let browser = null;
let relayWss = null;
let lastError = null;
// Never leave the bridge (and with it the board's serial line) orphaned when the
// script dies: the first smoke run's crash did, and it held port 8910 until killed.
process.on('exit', () => { try { bridge?.kill('SIGTERM'); } catch {} });
process.on('uncaughtException', (e) => {
  lastError = e;
  console.error(`gateway-ui: ${String(e.message ?? e)}`);
  event('fatal', { error: String(e.stack ?? e).slice(0, 500) });
  finish().catch(() => process.exit(1));
});
async function startBridge() {
  if (!existsSync(new URL('dist/ui.js', WEB))) die('web/dist is missing: run `pnpm build` in web/ first');
  bridge = spawn(process.execPath, ['bridge.mjs', '--port', String(BRIDGE_PORT), '--no-mdns'], {
    cwd: new URL('.', BRIDGE).pathname,
    stdio: ['ignore', 'pipe', 'inherit'],
  });
  const up = await new Promise((resolve, reject) => {
    const t = setTimeout(() => reject(new Error('the bridge did not start')), 15000);
    bridge.stdout.on('data', (d) => d.toString().includes(`on http://localhost:${BRIDGE_PORT}`) && (clearTimeout(t), resolve()));
    bridge.on('exit', (c) => reject(new Error(`the bridge exited early (${c})`)));
  });
  await up;
}

// The relay: between the page and the bridge's serial WebSocket, logging every frame.
// It is where "what the bridge carries" becomes a file, and where request/reply pairs
// are matched by their envelope id to measure lateness against REQUEST_TIMEOUT_MS.
function startRelay() {
  // No host: the page dials ws://localhost, which may resolve to ::1 first.
  relayWss = new WebSocketServer({ port: RELAY_PORT });
  const wss = relayWss;
  const pending = new Map(); // request id -> {ts, op, path}
  const frame = (dir, text) => appendFileSync(serialPath, JSON.stringify({ ts: Date.now(), dir, text }) + '\n');
  wss.on('connection', (ws, req) => {
    let up;
    try {
      up = new WebSocket(`ws://127.0.0.1:${BRIDGE_PORT}${req.url}`);
    } catch (e) {
      ws.close(1011, String(e.message).slice(0, 100));
      return;
    }
    const fail = () => {
      for (const [id, r] of pending) event('reply', { id, op: r.op, path: r.path, status: 'link-closed', reason: 'the serial line closed before a reply' });
      pending.clear();
    };
    up.on('message', (d) => {
      const text = d.toString();
      frame('board', text);
      if (ws.readyState === WebSocket.OPEN) ws.send(text);
      let m;
      try { m = JSON.parse(text); } catch { return; }
      if (typeof m?.id === 'number' && typeof m.status === 'string' && 'body' in m) {
        const r = pending.get(m.id);
        pending.delete(m.id);
        if (!r) return; // a reply to something this run did not ask
        const lateMs = Date.now() - r.ts;
        if (m.status !== 'ok' || lateMs > REQUEST_TIMEOUT_MS) {
          event('reply', {
            id: m.id, op: r.op, path: r.path, status: m.status,
            // The error body carries both: error (the status name) and reason (the
            // specific one: low_memory, no_answer, unreachable, ...). Record the
            // specific one; part 1's events kept the status name and its report's
            // table had to be reconstructed from the raw frames.
            reason: m.body?.reason ?? m.body?.error ?? null, message: m.body?.message ?? null,
            ms: lateMs, timedOutClientSide: lateMs > REQUEST_TIMEOUT_MS,
          });
        }
        // change notifications are in serial.jsonl as raw frames; not events.
      }
    });
    ws.on('message', (d) => {
      const text = d.toString();
      frame('page', text);
      if (up.readyState === WebSocket.OPEN) up.send(text);
      let m;
      try { m = JSON.parse(text); } catch { return; }
      if (typeof m?.id === 'number' && m.op) pending.set(m.id, { ts: Date.now(), op: m.op, path: m.path ?? null });
    });
    const end = () => { fail(); try { up.close(); } catch {} try { ws.close(); } catch {} };
    up.on('close', end);
    up.on('error', end);
    ws.on('close', end);
  });
}

// The direct modes have no relay: the launcher's own WebSocket to the board is where its
// replies come from, so log them frame by frame (ws.jsonl, beside the serial modes'
// serial.jsonl) and match request/reply by envelope id exactly as the relay does, so the
// error rows of the run have the same shape in every mode.
function attachWsLog(page) {
  const wsPath = `${outDir}/ws.jsonl`;
  const pending = new Map(); // request id -> {ts, op, path}
  const frame = (dir, text) => appendFileSync(wsPath, JSON.stringify({ ts: Date.now(), dir, text }) + '\n');
  page.on('websocket', (ws) => {
    event('ws', { url: ws.url() });
    ws.on('framereceived', ({ payload }) => {
      const text = typeof payload === 'string' ? payload : '';
      frame('board', text);
      let m;
      try { m = JSON.parse(text); } catch { return; }
      if (typeof m?.id === 'number' && typeof m.status === 'string' && 'body' in m) {
        const r = pending.get(m.id);
        pending.delete(m.id);
        if (!r) return; // a reply to something this run did not ask
        const lateMs = Date.now() - r.ts;
        if (m.status !== 'ok' || lateMs > REQUEST_TIMEOUT_MS) {
          event('reply', {
            id: m.id, op: r.op, path: r.path, status: m.status,
            // The error body carries both: error (the status name) and reason (the
            // specific one: low_memory, no_answer, unreachable, ...). Record the
            // specific one; part 1's events kept the status name and its report's
            // table had to be reconstructed from the raw frames.
            reason: m.body?.reason ?? m.body?.error ?? null, message: m.body?.message ?? null,
            ms: lateMs, timedOutClientSide: lateMs > REQUEST_TIMEOUT_MS,
          });
        }
        // change notifications are in ws.jsonl as raw frames; not events.
      }
    });
    ws.on('framesent', ({ payload }) => {
      const text = typeof payload === 'string' ? payload : '';
      frame('page', text);
      let m;
      try { m = JSON.parse(text); } catch { return; }
      if (typeof m?.id === 'number' && m.op) pending.set(m.id, { ts: Date.now(), op: m.op, path: m.path ?? null });
    });
    ws.on('close', () => {
      for (const [id, r] of pending) event('reply', { id, op: r.op, path: r.path, status: 'link-closed', reason: 'the line closed before a reply' });
      pending.clear();
    });
  });
}

// ---------------------------------------------------------------- the sampler
// Every 10 s, nothing more often: /sys/status of all three boards and the gateway's
// /sys/peers/status, all over Wi-Fi HTTP. No serial port is opened here: the launcher's
// line belongs to the run, and the 2026-12-06-0000 smoke died opening gledopto-d's port
// while something else still held it open ("Port is opening").
async function startSampler() {
  const get = async (url, ms = 4000) => {
    try {
      const r = await fetch(url, { signal: AbortSignal.timeout(ms) });
      return { status: r.status, body: r.ok ? await r.json() : null };
    } catch (e) {
      return { error: e.name === 'TimeoutError' ? 'timeout' : e.message };
    }
  };
  const sample = async () => {
    const [c, d2, peers, d] = await Promise.all([
      get(`http://${C_IP}/api/sys/status`),
      get(`http://${D2_IP}/api/sys/status`),
      get(`http://${C_IP}/api/sys/peers/status`),
      get(`http://${D_IP}/api/sys/status`),
    ]);
    const pick = (r) => (r.body ? { heap: r.body.heap, minHeap: r.body.minHeap, maxBlock: r.body.maxBlock } : r);
    appendFileSync(samplesPath, JSON.stringify({ ts: Date.now(), scenario, c: pick(c), d2: pick(d2), d: pick(d), peers: peers.body ?? peers }) + '\n');
  };
  (async () => {
    for (;;) {
      if (samplerStopped) return;
      await sleep(10000);
      if (samplerStopped) return;
      try { await sample(); } catch (e) { event('sample', { error: e.message }); }
    }
  })();
}

// ---------------------------------------------------------------- the page
const tabBy = (page, suffix) => page.locator('nav.tabs a', { hasText: suffix }).first();
const menuLink = (page, name) => page.locator('nav.side a', { hasText: name }).first();
// The launcher's tabs are <a href="#<path>"> (App.svelte): a peer's tab href is its mount
// name under /peers, which is not its MAC suffix — devkit-2 is "test1" on gledopto-c and
// its tab reads "Test Device", so the text matching part 1 used finds no tab any more (its
// pre-fix smoke: "waiting for locator('nav.side a').filter({ hasText: '4a68' })" timed out
// on every attempt, and the boards' own pages put peers in tabs, never in the side menu).
// Resolve each peer's href from the host's own /sys/peers/status before the scenarios;
// fall back to the text suffix when the host does not list the peer.
async function resolveTabHrefs(ip, peers) {
  let status = [];
  try {
    status = await (await fetch(`http://${ip}/api/sys/peers/status`, { signal: AbortSignal.timeout(4000) })).json();
  } catch (e) {
    event('tabmap', { host: ip, error: String(e.message ?? e) });
  }
  const byId = new Map((Array.isArray(status) ? status : []).map((p) => [String(p.id ?? '').toLowerCase(), p.name]));
  for (const p of peers) {
    const name = byId.get(p.mac);
    if (name) p.href = `#/peers/${name}`;
    event('tabmap', { host: ip, peer: p.name, mac: p.mac, mount: name ?? null, href: p.href ?? null });
  }
}
// The peer's tab locator, as-is: when the tab is not rendered yet (the launcher adds a
// peer's tab a moment after "Live" — the part-2 run's first direct attempt clicked a
// not-yet-rendered tab and failed on a selector race, where part 1's text click waited
// it out), the click's own wait covers it; counting first and falling through to the
// text suffix would throw that wait away, and the suffix matches no tab any more.
const tabFor = (page, peer) => (peer.href ? page.locator(`nav.tabs a[href="${peer.href}"]`).first() : tabBy(page, peer.suffix));
async function makePage(browser, outDir2) {
  const page = await browser.newPage();
  // Headless Chromium may expose navigator.serial; the launcher then hides the
  // bridge's port buttons (Ways.svelte shows them only without Web Serial), so
  // take it away: this run drives the serial line through the bridge, as a
  // browser without Web Serial would.
  await page.addInitScript(() => {
    try { delete Navigator.prototype.serial; } catch {}
    window.__gw = { toasts: [] };
    const rec = (el) => window.__gw.toasts.push({ kind: el.dataset.kind ?? '', text: (el.textContent ?? '').trim() });
    document.querySelectorAll('.toast').forEach(rec);
    // observe(document, ...): at document_start documentElement is still null (a reload
    // threw "parameter 1 is not of type 'Node'" with it); document itself is a Node.
    new MutationObserver((muts) => {
      for (const m of muts) for (const n of m.addedNodes) {
        if (n.nodeType !== 1) continue;
        if (n.matches?.('.toast')) rec(n);
        else n.querySelectorAll?.('.toast').forEach(rec);
      }
    }).observe(document, { subtree: true, childList: true });
  });
  page.on('console', (m) => m.type() === 'error' && event('console-error', { text: m.text().slice(0, 500) }));
  page.on('pageerror', (e) => event('pageerror', { text: String(e).slice(0, 500) }));
  // Playwright 1.64 has no request.timestamp(): remember when each request left.
  const reqStart = new Map();
  page.on('request', (r) => reqStart.set(r, Date.now()));
  page.on('response', (r) => {
    const ms = Date.now() - (reqStart.get(r.request()) ?? Date.now());
    if (r.status() >= 400 || ms > REQUEST_TIMEOUT_MS) event('http', { url: r.url(), status: r.status(), ms });
  });
  const drain = setInterval(async () => {
    try {
      for (const t of await page.evaluate(() => window.__gw.toasts.splice(0))) event('toast', { toastKind: t.kind, text: t.text });
    } catch {}
  }, 400);
  let lastState = '';
  const states = setInterval(async () => {
    try {
      const s = await page.locator('.state').first().textContent();
      if (s !== lastState) { lastState = s; event('state', { text: s.trim() }); }
    } catch {}
  }, 1000);
  return { page, close: async () => (clearInterval(drain), clearInterval(states), page.close()) };
}

// A clean start for the gateway: the board keeps its serial session's subscriptions
// across a port open (the 2026-12-06 smoke inherited a change flood for a sub the killed
// run had left, and some of its gets went unanswered), so restart it over Wi-Fi HTTP and
// wait for it, and its peers, to be online again.
async function resetGateway() {
  let before = null;
  try { before = (await (await fetch(`http://${C_IP}/api/sys/status`, { signal: AbortSignal.timeout(4000) })).json()).uptime; } catch {}
  event('reset', { uptimeBefore: before });
  try {
    await fetch(`http://${C_IP}/api/sys/restart`, { method: 'POST', body: '{}', headers: { 'content-type': 'application/json' }, signal: AbortSignal.timeout(5000) });
  } catch (e) { event('reset', { error: `restart: ${String(e.message ?? e)}` }); }
  const t0 = Date.now();
  for (;;) {
    if (Date.now() - t0 > 90000) throw new Error('gledopto-c did not come back online after the restart');
    await sleep(2000);
    try {
      const s = await (await fetch(`http://${C_IP}/api/sys/status`, { signal: AbortSignal.timeout(4000) })).json();
      if (s.state === 'online' && (before === null || s.uptime < before)) { event('reset', { ms: Date.now() - t0, uptime: s.uptime }); break; }
    } catch {}
  }
  // Wait for the peers to be heard again before driving them.
  const t1 = Date.now();
  for (;;) {
    if (Date.now() - t1 > 60000) { event('reset', { error: 'peers not online within 60 s after the restart' }); break; }
    await sleep(3000);
    try {
      const ps = await (await fetch(`http://${C_IP}/api/sys/peers/status`, { signal: AbortSignal.timeout(4000) })).json();
      const on = (id) => ps.some((p) => p.id === id && p.online);
      if (on('b0a732144a68') && on('489d31c5ce48')) { event('reset', { peersOnlineMs: Date.now() - t1 }); return; }
    } catch {}
  }
}

// ---------------------------------------------------------------- scenarios
async function connectSerial(page) {
  // The launcher served by the bridge shows the bridge's serial ports as buttons
  // (headless Chromium has no navigator.serial). Pick gledopto-c BY ITS PATH: resolve
  // its by-path to the /dev/ttyUSB* name node-serialport lists, and refuse if that is
  // the never-touch board or the match is not unique.
  const tty = readlinkSync(C_PATH);
  let never = null;
  try { never = readlinkSync(NEVER_TOUCH); } catch {}
  if (never !== null && tty === never) throw new Error('gledopto-c resolves to the never-touch port; aborting');
  // The bridge's /nodes listing, with the serial ports' WebSocket moved through
  // the relay, so every frame the bridge carries is in serial.jsonl.
  await page.route(`http://localhost:${BRIDGE_PORT}/nodes`, async (route) => {
    const r = await fetch(`http://127.0.0.1:${BRIDGE_PORT}/nodes`);
    const json = await r.json();
    for (const p of json.ports ?? []) p.ws = p.ws.replace(/^ws:\/\/[^/]+/, `ws://localhost:${RELAY_PORT}`);
    route.fulfill({ status: r.status, contentType: 'application/json', body: JSON.stringify(json) });
  });
  await page.goto(`http://localhost:${BRIDGE_PORT}/`);
  await page.waitForSelector('button.way.port', { timeout: 20000 });
  const buttons = page.locator('button.way.port');
  const n = await buttons.count();
  const mine = page.locator(`button.way.port`, { hasText: `(${tty.split('/').pop()})` });
  if ((await mine.count()) !== 1) throw new Error(`expected exactly one port button for ${tty}, found ${await mine.count()} of ${n}`);
  event('connect', { port: C_PATH, tty, buttonsListed: n });
  const t0 = Date.now();
  await mine.click();
  await page.waitForFunction(() => /Live/.test(document.querySelector('.state')?.textContent ?? ''), { timeout: 120000 });
  event('connect', { msToLive: Date.now() - t0 });
  // The tabs: the gateway itself and its peers, by MAC suffix. A longer wait than the
  // schema load needs, and a loud failure with diagnostics if they never come (the first
  // smoke's 30 s wait threw inside a finally that exited 0, hiding it).
  try {
    await page.waitForSelector('nav.tabs a', { timeout: 60000 });
  } catch (e) {
    const state = (await page.locator('.state').first().textContent().catch(() => '?')).trim();
    let frames = -1;
    try { frames = readFileSync(serialPath, 'utf8').split('\n').filter(Boolean).length; } catch {}
    event('tabs-timeout', { state, serialFrames: frames });
    throw e;
  }
  const tabLinks = await page.locator('nav.tabs a').evaluateAll((els) => els.map((e) => ({ text: (e.textContent ?? '').trim(), href: e.getAttribute('href') })));
  event('tabs', { texts: tabLinks.map((t) => t.text), hrefs: tabLinks.map((t) => t.href) });
}

async function scenarioA(page, peer) { // open the peer's tab until its page shows values; time it
  for (let i = 1; i <= N_A; i++) {
    scenario = `a-${peer.name}`;
    const t0 = Date.now();
    await (await tabFor(page, peer)).click();
    try {
      await waitForValues(page, 45000);
      event('attempt', { kind: 'a', peer: peer.name, attempt: i, ok: true, ms: Date.now() - t0 });
    } catch {
      const state = (await page.locator('.state').first().textContent().catch(() => '?')).trim();
      event('attempt', { kind: 'a', peer: peer.name, attempt: i, ok: false, error: `no values within 45 s`, state });
    }
  }
}

async function scenarioB(page, peer) { // write /led/on, see it shown, write it back
  for (let i = 1; i <= N_B; i++) {
    scenario = `b-${peer.name}`;
    await (await tabFor(page, peer)).click();
    try {
      await waitForValues(page, 45000);
    } catch {
      event('attempt', { kind: 'b', peer: peer.name, attempt: i, ok: false, error: 'no values before the write' });
      continue;
    }
    await menuLink(page, 'LED').click();
    const row = page.locator('.row', { has: page.locator('label span:text-is("On")') }).first();
    const cb = row.locator('input[type=checkbox]');
    if ((await cb.count()) === 0) { event('attempt', { kind: 'b', peer: peer.name, attempt: i, ok: false, error: 'no /led/on row on the page' }); continue; }
    const original = await cb.isChecked();
    const t0 = Date.now();
    try {
      if (original) await cb.uncheck({ timeout: 15000 });
      else await cb.check({ timeout: 15000 });
      // "See it shown": the readout holds the new value past the client's timeout
      // (the change notification for the node is in serial.jsonl).
      await sleep(REQUEST_TIMEOUT_MS + 2000);
      const shown = (await cb.isChecked()) === !original;
      event('attempt', { kind: 'b', peer: peer.name, attempt: i, ok: shown, wrote: !original, heldMs: Date.now() - t0, error: shown ? undefined : 'the page does not show the written value' });
    } catch (e) {
      event('attempt', { kind: 'b', peer: peer.name, attempt: i, ok: false, wrote: !original, error: String(e).slice(0, 200) });
    }
    const t1 = Date.now();
    try {
      if (original) await cb.check({ timeout: 15000 });
      else await cb.uncheck({ timeout: 15000 });
      await sleep(REQUEST_TIMEOUT_MS + 2000);
      const back = (await cb.isChecked()) === original;
      event('attempt', { kind: 'b-revert', peer: peer.name, attempt: i, ok: back, heldMs: Date.now() - t1, error: back ? undefined : 'the page does not show the value written back' });
    } catch (e) {
      event('attempt', { kind: 'b-revert', peer: peer.name, attempt: i, ok: false, error: String(e).slice(0, 200) });
    }
  }
}

async function scenarioC(page, tabs, ms) // switch between the gateway's tab and the peers' every 3 s
{
  scenario = 'c';
  const tEnd = Date.now() + ms;
  let i = 0;
  event('attempt', { kind: 'c-start', order: tabs.map((t) => t.name) });
  for (;;) {
    if (Date.now() >= tEnd) break;
    const to = tabs[i % tabs.length];
    i++;
    try { await (await tabFor(page, to)).click(); event('switch', { to: to.name }); } catch (e) { event('switch-error', { to: to.name, error: String(e).slice(0, 200) }); }
    // Always wait out the interval, up to the end: skipping the wait when the next
    // switch would pass tEnd turned the last seconds into a tight click loop (a 25 s
    // smoke made 48 switches instead of 9).
    await sleep(Math.max(0, Math.min(Date.now() + 3000, tEnd) - Date.now()));
  }
  event('attempt', { kind: 'c-end', switches: i });
}

// Which side dropped the values after the reload: the bridge's serial re-open —
// the line never came back (.state not Live/Polling, or the board sent no frame
// after the reload) — or the page's re-subscribe (the line was up and the board
// answered, yet the page's readouts stayed empty: the board refusing the new
// subs with subscription_limit while the line's client still held the old
// page's, or the peer's page schema (_ui) refused or slow so there was nothing
// to render the polled values with). On 2026-12-08 both d attempts failed this
// way — the after-run's serial.jsonl shows the _ui fetch refused busy/
// unreachable right after the reload — and e's start-wait stopped the hour at
// +34 min with all three boards healthy.
async function droppedSide(page, t0) {
  const state = (await page.locator('.state').first().textContent().catch(() => '?')).trim();
  let boardFrames = 0; // board frames since t0: did the line come back at all?
  let refusedSubs = 0; // busy/subscription_limit: the old page's subs still held
  let refusedUi = 0;   // busy/timeout on a page schema (_ui): nothing to render
  try {
    for (const line of readFileSync(serialPath, 'utf8').split('\n')) {
      if (!line) continue;
      let f;
      try { f = JSON.parse(line); } catch { continue; }
      if (f.ts < t0 || f.dir !== 'board') continue;
      boardFrames++;
      if (f.text.includes('subscription_limit')) refusedSubs++;
      else if ((f.text.includes('"busy"') || f.text.includes('"timeout"')) && f.text.includes('_ui')) refusedUi++;
    }
  } catch {}
  const lineUp = /Live|Polling/.test(state) && boardFrames > 0;
  return { droppedBy: lineUp ? 'page-resubscribe' : 'bridge-serial', state, boardFrames, refusedSubs, refusedUi };
}

// A re-connect through the bridge, as at the start: the remembered connections
// are cleared so the launcher shows its ways again (a remembered connection
// reconnects by itself — the path that just failed), the port button clicked
// (the bridge re-opens the port), the page Live with its tabs. The board need
// not reset — a CH340's port does not reset it on open — so the line's client
// may still hold the old page's subs; the wait after this covers the page's own
// sub-retry cycle (5, 10, 20, 40 s).
async function reconnectViaBridge(page) {
  // Workspace.svelte's NODES and ACTIVE: the launcher's remembered connections.
  // Cleared so the launcher shows its ways again — a remembered connection
  // reconnects by itself (the auto-reconnect path that just failed), a port
  // button is a fresh connection through the bridge.
  await page.evaluate(() => { localStorage.removeItem('tesserui:nodes'); localStorage.removeItem('tesserui:active'); });
  await page.goto(`http://localhost:${BRIDGE_PORT}/`);
  await page.waitForSelector('button.way.port', { timeout: 20000 });
  // Give the old page's WebSocket close time to reach the bridge: /s/ answers
  // 409 while the port is still listed (bridge.mjs), and a 409'd click leaves
  // the page silent for the whole Live wait below.
  await sleep(500);
  const tty = readlinkSync(C_PATH);
  const mine = page.locator('button.way.port', { hasText: `(${tty.split('/').pop()})` });
  if ((await mine.count()) !== 1) throw new Error(`expected exactly one port button for ${tty}, found ${await mine.count()}`);
  const t0 = Date.now();
  await mine.click();
  await page.waitForFunction(() => /Live/.test(document.querySelector('.state')?.textContent ?? ''), { timeout: 120000 });
  await page.waitForSelector('nav.tabs a', { timeout: 60000 });
  return Date.now() - t0;
}

async function scenarioD(page, peer) // reload the launcher while on a peer's tab
{
  for (let i = 1; i <= N_D; i++) {
    scenario = `d-${peer.name}`;
    await (await tabFor(page, peer)).click();
    try { await waitForValues(page, 60000); } catch { event('attempt', { kind: 'd', attempt: i, ok: false, error: 'no values before the reload' }); continue; }
    const t0 = Date.now();
    await page.reload();
    // The connection is remembered and reconnects by itself (Workspace.svelte
    // restores it; the bridge re-opens the port on the new WebSocket), but the
    // board does not reset — opening a CH340's port leaves it running — so the
    // board's line client keeps the old page's subs and the page's new ones can
    // be refused (subscription_limit): the racy recovery droppedSide and the
    // re-connect below measure.
    await page.waitForSelector('.state', { timeout: 30000 });
    const t1 = Date.now();
    try {
      await (await tabFor(page, peer)).click();
      await waitForValues(page, 120000);
      event('attempt', { kind: 'd', attempt: i, ok: true, reloadMs: t1 - t0, backToValuesMs: Date.now() - t1 });
    } catch (e) {
      // One flaky reload must not end the hour: say which side dropped the values,
      // re-connect through the bridge, and wait for them again.
      const side = await droppedSide(page, t0);
      event('attempt', { kind: 'd', attempt: i, ok: false, reloadMs: t1 - t0, error: String(e).slice(0, 200), ...side });
      try {
        const reconnectMs = await reconnectViaBridge(page);
        const t2 = Date.now();
        await (await tabFor(page, peer)).click();
        await waitForValues(page, 120000);
        event('attempt', { kind: 'd-retry', attempt: i, ok: true, ...side, reconnectMs, backToValuesMs: Date.now() - t2 });
      } catch (e2) {
        event('attempt', { kind: 'd-retry', attempt: i, ok: false, error: String(e2).slice(0, 200), ...(await droppedSide(page, t0)) });
        // Leave the page usable for the next attempt and for e: re-connect once
        // more, best-effort. A gateway that is truly sick refuses again — but a
        // fresh connection at least measures it fairly, where the broken page
        // would fail every later attempt's before-the-reload wait (the
        // 2026-12-08 cascade: one failed reload stopped the hour).
        try { await reconnectViaBridge(page); } catch {}
      }
    }
  }
}

async function scenarioE(page, peer, ms) // the peer's tab left open with live values
{
  scenario = `e-${peer.name}`;
  await (await tabFor(page, peer)).click();
  try { await waitForValues(page, 60000); } catch { event('attempt', { kind: 'e', ok: false, error: 'no values at the start' }); return; }
  const tEnd = Date.now() + ms;
  let updates = 0;
  let last = '';
  while (Date.now() < tEnd) {
    await sleep(15000);
    const now = (await page.evaluate(() => [...document.querySelectorAll('output')].map((o) => o.textContent).join('|'))).slice(0, 4000);
    if (now !== last) updates++;
    last = now;
  }
  event('attempt', { kind: 'e', ok: true, minutes: Math.round(ms / 60000), valueUpdates: updates });
}

// Direct-HTTP modes: the board's own page (no bridge, no serial). Peers are the page's
// tabs there too (#/peers/<name>), so "switching" clicks them as in the serial modes;
// the launcher's WebSocket to the board is logged frame by frame instead of a serial
// line (attachWsLog): no relay, so no serial.jsonl.
async function directSetup(page, url) {
  await page.goto(url);
  const t0 = Date.now();
  await page.waitForFunction(() => /Live|Polling/.test(document.querySelector('.state')?.textContent ?? ''), { timeout: 30000 });
  event('connect', { mode, msToLive: Date.now() - t0 });
}

async function directA(page, peer) // open the peer's tab until its page shows values; time it
{
  for (let i = 1; i <= N_A; i++) {
    scenario = `a-${peer.name}`;
    await page.evaluate(() => (location.hash = ''));
    await sleep(500);
    const t0 = Date.now();
    try {
      await (await tabFor(page, peer)).click({ timeout: 15000 });
      await waitForValues(page, 45000);
      event('attempt', { kind: 'a', peer: peer.name, attempt: i, ok: true, ms: Date.now() - t0 });
    } catch (e) {
      const state = (await page.locator('.state').first().textContent().catch(() => '?')).trim();
      event('attempt', { kind: 'a', peer: peer.name, attempt: i, ok: false, error: String(e).slice(0, 200), state });
    }
  }
}

async function directC(page, entries, ms) // switch between the root page and the peers' pages every 3 s
{
  scenario = 'c';
  const tEnd = Date.now() + ms;
  let i = 0;
  event('attempt', { kind: 'c-start', order: ['root', ...entries.map((e) => e.name)] });
  for (;;) {
    if (Date.now() >= tEnd) break;
    try {
      if (i % (entries.length + 1) === 0) await page.evaluate(() => (location.hash = ''));
      else await (await tabFor(page, entries[i % entries.length])).click({ timeout: 15000 });
      i++;
    } catch (e) { event('switch-error', { error: String(e).slice(0, 200) }); }
    // Always wait out the interval, up to the end: skipping the wait when the next
    // switch would pass tEnd turned the last seconds into a tight click loop (a 25 s
    // smoke made 48 switches instead of 9).
    await sleep(Math.max(0, Math.min(Date.now() + 3000, tEnd) - Date.now()));
  }
  event('attempt', { kind: 'c-end', switches: i });
}

// ---------------------------------------------------------------- main
const main = async () => {
  event('start', { mode, outDir, args });
  scenario = 'setup';
  browser = await chromium.launch({ headless: true, args: ['--disable-features=LocalNetworkAccessChecks'] });
  if (serialMode) {
      await startBridge();
      startRelay();
      await startSampler();
      await resetGateway();
      const { page, close } = await makePage(browser);
      await connectSerial(page);
      // The order the gateway routes by: nowtp for part 1, udp/wifi for the second part.
      const want = mode === 'serial-udp' ? 'udp/wifi' : 'nowtp';
      const r = await fetch(`http://${C_IP}/api/sys/peers/order`);
      const order = (await r.json()).body;
      if (order !== want) {
        const s = await fetch(`http://${C_IP}/api/sys/peers/order`, { method: 'POST', body: JSON.stringify(want), headers: { 'content-type': 'application/json' } });
        event('order', { was: order, set: want, status: s.status });
      } else event('order', { was: order });
      const gw = { name: 'gledopto-c', suffix: 'bde4', mac: C_MAC, href: '#/' }; // its own tab is the root
      const d2 = { name: 'devkit-2', suffix: '4a68', mac: D2_MAC };
      const d = { name: 'gledopto-d', suffix: 'ce48', mac: D_MAC };
      await resolveTabHrefs(C_IP, [gw, d2, d]);
      await scenarioA(page, d2);
      await scenarioA(page, d); // kept as a peer; its errors are counted apart by the peer field
      await scenarioB(page, d2);
      await scenarioB(page, d);
      await scenarioC(page, [gw, d2, d], C_MS);
      await scenarioD(page, d2);
      await scenarioE(page, d2, E_MS);
      await close();
    } else {
      await startSampler();
      const url = mode === 'http-gateway' ? `http://${C_IP}/` : `http://${D2_IP}/`;
      const { page, close } = await makePage(browser);
      attachWsLog(page); // before the goto: the launcher's WS opens with the page
      await directSetup(page, url);
      if (mode === 'http-gateway') {
        const d2 = { name: 'devkit-2', suffix: '4a68', mac: D2_MAC };
        const d = { name: 'gledopto-d', suffix: 'ce48', mac: D_MAC };
        await resolveTabHrefs(C_IP, [d2, d]); // the page is gledopto-c's: its peers' tabs
        await directA(page, d2);
        await directA(page, d);
        await directC(page, [d2, d], C_MS);
      } else {
        // devkit-2's own page: "a" is its own values; "c" switches between its root
        // and the peers it hears (no gateway in this path).
        scenario = 'a-self';
        const t0 = Date.now();
        await waitForValues(page, 30000);
        event('attempt', { kind: 'a', peer: 'devkit-2(self)', attempt: 1, ok: true, ms: Date.now() - t0 });
        const d = { name: 'gledopto-d', suffix: 'ce48', mac: D_MAC };
        const c = { name: 'gledopto-c', suffix: 'bde4', mac: C_MAC };
        await resolveTabHrefs(D2_IP, [d, c]); // the page is devkit-2's: its peers' tabs
        await directC(page, [d, c], C_MS);
      }
      await close();
    }
};

// A summary line, then exit with the right code: the sampler's loop, the relay's server
// and the page's intervals must not keep the process alive after the last scenario (the
// 2026-12-06 smoke ran its scenarios and then hung until killed), and a failure must not
// leave with a clean exit code (an earlier fix did: a thrown wait exited 0 and hid it).
const summary = () => {
  let line = `gateway-ui: done mode=${mode}`;
  try {
    const lines = readFileSync(eventsPath, 'utf8').split('\n').filter(Boolean).map((l) => JSON.parse(l));
    const n = (f) => lines.filter(f).length;
    line += ` ${JSON.stringify({
      events: lines.length,
      badReplies: n((e) => e.kind === 'reply' && e.status !== 'ok'),
      consoleErrors: n((e) => e.kind === 'console-error'),
      pageErrors: n((e) => e.kind === 'pageerror'),
      errorToasts: n((e) => e.kind === 'toast' && e.toastKind === 'error'),
      failedAttempts: n((e) => e.ok === false), // attempt records carry their scenario's kind (a, b, d, e): no kind filter
    })}`;
  } catch (e) { line += ` (summary failed: ${e.message})`; }
  if (lastError) line += ` FATAL ${String(lastError.message ?? lastError)}`;
  console.log(line);
};
const finish = async () => {
  samplerStopped = true;
  event('stop', {});
  await browser?.close().catch(() => {});
  bridge?.kill('SIGTERM');
  relayWss?.close();
  summary();
  process.exit(lastError ? 1 : 0);
};
main().then(
  () => finish(),
  (e) => { lastError = e; console.error(`gateway-ui: ${String(e.message ?? e)}`); event('fatal', { error: String(e.stack ?? e).slice(0, 500) }); return finish(); },
);
