#!/usr/bin/env node
// tesserui-bridge (docs/DESIGN.md §9.7): what a web page can't do by itself,
// on localhost for TesserUI's launcher.
//
//   - Finds the TesserAPI nodes on the network (mDNS, _tesser._tcp) and lists
//     them, with the serial ports, at GET /nodes.
//   - Proxies each node's API and WebSocket: a page on HTTPS (GitHub Pages)
//     reaches http:// and ws:// on localhost, which browsers trust, so nodes
//     are live in every browser, not only Chromium's local network access.
//   - Carries serial ports over WebSocket, for browsers without Web Serial.
//   - Serves the launcher itself at /, when the bundle is at hand, with the
//     flasher (/flash/) and the firmware of a repository's latest GitHub
//     releases (/firmware/), which a page can't download from GitHub.
//
// Only pages from allowed origins may use it (the launcher's, its own, and
// --origin), only by the name localhost, and it only reaches nodes it listed
// and serial ports it lists: a page can't use it to reach anything else.
//
//   tesserui-bridge [--port 8765] [--origin https://example.com]... [--node host[:port]]...
//                   [--page index.html] [--launcher https://leokeba.github.io/TesserUI/]
//                   [--repo leokeba/TesserUI] [--file [name=]path]... [--no-mdns] [--no-serial]
//
// A project's executable (scripts/macos.mjs) builds in its own page, files,
// launcher and repository, which these options override (files add up).

import { existsSync, readFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { Readable } from 'node:stream';
import { StringDecoder } from 'node:string_decoder';
import { WebSocket, WebSocketServer } from 'ws';
import pkg from './package.json' with { type: 'json' };
import { contentType, fileOption } from './files.mjs';
import { browse, ownPath, proxiable } from './mdns.mjs';
import { latestReleases, manifest } from './releases.mjs';

const args = process.argv.slice(2);
const values = (flag) => args.flatMap((a, i) => (a === flag ? [args[i + 1]] : []));
const port = Number(values('--port')[0] ?? 8765);
// What scripts/macos.mjs builds in: {name, launcher, repo, files, extra}.
const builtIn = globalThis.tesseruiBridge;
const name = builtIn?.name ?? 'tesserui-bridge';
const launcher = values('--launcher')[0] ?? builtIn?.launcher ?? 'https://leokeba.github.io/TesserUI/';
const repo = values('--repo')[0] ?? builtIn?.repo ?? 'leokeba/TesserUI';
const hosts = ['localhost', '127.0.0.1', '[::1]'].map((h) => `${h}:${port}`);
const origins = [new URL(launcher).origin, ...hosts.map((h) => `http://${h}`), ...values('--origin')];
const useMdns = !args.includes('--no-mdns');
const useSerial = !args.includes('--no-serial');
const { version } = pkg;

// Who may use the bridge: requests to this machine by name (a page that
// rebinds its own name to 127.0.0.1 sends its name as the Host, and its
// requests carry no Origin, being its own), from the launcher's origin, the
// bridge's own, and those given. A request without an Origin comes from a
// tool, from the bridge's own page, or from the browser opening a page;
// never from another site's page (an image, a no-cors fetch).
function allowed(req) {
  if (!hosts.includes(req.headers.host?.toLowerCase())) return false;
  const origin = req.headers.origin;
  if (origin) return origins.includes('*') || origins.includes(origin);
  const site = req.headers['sec-fetch-site'];
  return !site || site === 'none' || site === 'same-origin' || req.headers['sec-fetch-mode'] === 'navigate';
}

// Nodes by id ("host:port"): found by mDNS, or given with --node.
const nodes = new Map();
for (const n of values('--node')) {
  const [host, p = '80'] = n.split(':');
  addNode({ name: n, host, port: Number(p), api: '/api', ws: '/ws', via: 'manual' });
}

function addNode(n) {
  const id = `${n.host}:${n.port}`;
  const known = nodes.get(id);
  nodes.set(id, { ...known, ...n, id, seen: Date.now() });
}

// The node's label, from its schema: what the launcher lists; and its
// device id (TesserAPI's root "id"), if mDNS didn't give it. Read once, when
// a page first asks for the list, not as soon as a host announces itself.
async function describe(n) {
  const id = n.id;
  try {
    const r = await fetch(`http://${id}${n.api}/?view=schema&depth=0`, { signal: AbortSignal.timeout(3000) });
    const s = await r.json();
    if (typeof s?.label === 'string') n.label = s.label;
    if (typeof s?.id === 'string') n.device ??= s.id;
  } catch {
    // not answering yet: listed by name
  }
}

async function discover() {
  try {
    for (const s of await browse()) {
      if (!proxiable(s.host)) continue;
      addNode({ name: s.instance, host: s.host, port: s.port, api: ownPath(s.txt.api) ?? '/api', ws: ownPath(s.txt.ws), via: 'mdns', hostname: s.target, ...(s.txt.id && { device: s.txt.id }) });
    }
  } catch (e) {
    console.error('mdns:', e.message);
  }
  // Gone for a minute: forgotten.
  for (const [id, n] of nodes) if (n.via === 'mdns' && Date.now() - n.seen > 60000) nodes.delete(id);
}

// Serial ports, through the optional serialport package.
let SerialPort = null;
if (useSerial) {
  try {
    ({ SerialPort } = await import('serialport'));
  } catch {
    console.error('serial: the serialport package is missing; serial ports are off');
  }
}

async function serialPorts() {
  if (!SerialPort) return [];
  // macOS lists /dev/tty.*, whose open waits for a carrier: use /dev/cu.*.
  const list = await SerialPort.list();
  return list
    .filter((p) => p.vendorId || /usb|serial|acm/i.test(p.path))
    .map((p) => {
      const path = p.path.replace('/dev/tty.', '/dev/cu.');
      return { path, name: `${p.manufacturer ?? 'Serial'} (${path.split('/').pop()})` };
    });
}

const base = `http://localhost:${port}`;
const wsBase = `ws://localhost:${port}`;
async function listing() {
  for (const n of nodes.values()) if (!n.described) (n.described = true), describe(n);
  return {
    bridge: version,
    nodes: [...nodes.values()].map((n) => ({
      id: n.id,
      name: n.name,
      label: n.label ?? n.name,
      // The device's MAC, as in a gateway's remote stubs: one node reached
      // several ways is one tab in the launcher.
      device: n.device ?? null,
      host: n.hostname ?? n.host,
      address: n.id,
      api: `${base}/n/${encodeURIComponent(n.id)}/api`,
      ws: n.ws ? `${wsBase}/n/${encodeURIComponent(n.id)}/ws` : null,
    })),
    ports: (await serialPorts()).map((p) => ({ ...p, ws: `${wsBase}/s/${encodeURIComponent(p.path)}` })),
  };
}

// The launcher's own files (index.html, ui.js and ui/*.js, launcher.js, flash/*.js):
// built into the executable, else from this package (ui/) or the
// repository's build, the page from --page.
const dir = [new URL('./ui/', import.meta.url), new URL('../web/dist/', import.meta.url)].find((u) => existsSync(new URL('ui.js', u)));
const page = values('--page')[0];
function ui(file) {
  if (builtIn) return builtIn.files[file];
  if (file === 'index.html' && page) return readFileSync(page, 'utf8');
  if (dir && existsSync(new URL(file, dir))) return readFileSync(new URL(file, dir), 'utf8');
}

// The project's own files beside its page (files.mjs): built in, base64, or
// read from disk when asked.
const extra = new Map(Object.entries(builtIn?.extra ?? {}).map(([n, data]) => [n, Buffer.from(data, 'base64')]));
try {
  for (const f of values('--file').map(fileOption)) extra.set(f.name, f.path);
} catch (e) {
  console.error(e.message);
  process.exit(2);
}

// The firmware the launcher installs (DESIGN.md §9.7.1): the repository's
// latest releases, as web/scripts/firmware.mjs copies them into a site. The
// list is kept 5 minutes (GitHub's API allows 60 requests an hour without a
// token), a stale one while GitHub fails; an image once fetched.
let found = null;
let foundAt = 0;
let finding = null;
function releases() {
  if (found && Date.now() - foundAt < 300000) return found;
  finding ??= latestReleases(repo, { token: process.env.GITHUB_TOKEN || process.env.GH_TOKEN })
    .then((r) => ((foundAt = Date.now()), (found = r)))
    .catch((e) => {
      console.error('firmware:', e.message);
      if (!found) throw e;
      foundAt = Date.now() - 240000; // asked again in a minute
      return found;
    })
    .finally(() => (finding = null));
  return finding;
}
const images = new Map();
function image(asset) {
  if (!images.has(asset.url)) {
    const got = fetch(asset.url).then(async (r) => {
      if (!r.ok) throw new Error(`${asset.name}: ${r.status}`);
      return Buffer.from(await r.arrayBuffer());
    });
    images.set(asset.url, got);
    got.catch((e) => (console.error('firmware:', e.message), images.delete(asset.url)));
  }
  return images.get(asset.url);
}

function cors(origin) {
  return origin
    ? { 'Access-Control-Allow-Origin': origin, 'Access-Control-Allow-Headers': '*', 'Access-Control-Allow-Methods': 'GET, PUT, POST, PATCH, OPTIONS', 'Access-Control-Allow-Private-Network': 'true', Vary: 'Origin' }
    : {};
}

// A request that can't be read (a stray % in its path) is refused: thrown in
// an async handler, it would end the bridge.
const server = createServer((req, res) => answer(req, res).catch(() => (res.headersSent ? res.destroy() : res.writeHead(400).end())));
async function answer(req, res) {
  if (!allowed(req)) return res.writeHead(403).end('not allowed\n');
  const h = cors(req.headers.origin);
  if (req.method === 'OPTIONS') return res.writeHead(204, h).end();
  const url = new URL(req.url, base);

  if (url.pathname === '/nodes') {
    return res.writeHead(200, { ...h, 'Content-Type': 'application/json', 'Cache-Control': 'no-store' }).end(JSON.stringify(await listing()));
  }

  // /n/<id>/api/...: the node's HTTP API. /n/<id>/<path>: the node's other
  // files, read only (custom elements' scripts, DESIGN.md §9.8).
  const m = url.pathname.match(/^\/n\/([^/]+)(\/api)?(\/.*)?$/);
  if (m) {
    const n = nodes.get(decodeURIComponent(m[1]));
    if (!n) return res.writeHead(404, h).end();
    if (!m[2] && !['GET', 'HEAD'].includes(req.method)) return res.writeHead(405, h).end();
    // The node has 30 s to answer, from the last byte of the request it took;
    // its answer then flows as long as it lasts (a streamed subscription:
    // hours), until the browser goes away.
    const ctl = new AbortController();
    let timer, answered;
    const wait = (ms) => (clearTimeout(timer), answered || (timer = setTimeout(() => ctl.abort(), ms)));
    res.on('close', () => ctl.abort());
    try {
      const r = await fetch(`http://${n.id}${m[2] ? n.api : ''}${m[3] ?? (m[2] ? '' : '/')}${url.search}`, {
        method: req.method,
        headers: Object.fromEntries(['authorization', 'content-type', 'content-length'].filter((k) => req.headers[k]).map((k) => [k, req.headers[k]])),
        ...(await requestBody(req, wait)),
        signal: ctl.signal,
      });
      answered = true;
      clearTimeout(timer);
      // fetch() decodes a gzipped body: its length is no longer the node's.
      const keep = ['content-type', 'content-disposition', 'cache-control', ...(r.headers.get('content-encoding') ? [] : ['content-length'])];
      const pass = Object.fromEntries(keep.filter((k) => r.headers.get(k)).map((k) => [k, r.headers.get(k)]));
      res.writeHead(r.status, { ...h, ...pass });
      if (r.body) Readable.fromWeb(r.body).on('error', () => res.destroy()).pipe(res);
      else res.end();
    } catch {
      clearTimeout(timer);
      if (!res.headersSent) res.writeHead(502, h).end();
    }
    return;
  }

  if (url.pathname === '/firmware/manifest.json') {
    try {
      const body = JSON.stringify(manifest(await releases()));
      return res.writeHead(200, { ...h, 'Content-Type': 'application/json', 'Cache-Control': 'no-cache' }).end(body);
    } catch {
      return res.writeHead(502, h).end();
    }
  }
  // Only the images the manifest lists.
  const f = url.pathname.match(/^\/firmware\/([^/]+)\/([^/]+)$/);
  if (f) {
    try {
      const [tag, file] = [decodeURIComponent(f[1]), decodeURIComponent(f[2])];
      const asset = (await releases()).releases.find((r) => r.tag === tag)?.assets.find((a) => a.name === file);
      if (!asset) return res.writeHead(404, h).end();
      const body = await image(asset);
      return res.writeHead(200, { ...h, 'Content-Type': 'application/octet-stream', 'Content-Length': body.length }).end(body);
    } catch {
      return res.writeHead(502, h).end();
    }
  }

  // The launcher, told that its own origin is the bridge.
  const file = url.pathname === '/' ? 'index.html' : url.pathname.slice(1);
  const body = /^(index\.html|ui\.js|launcher\.js|(ui|flash)\/[\w.-]+\.js)$/.test(file) && ui(file);
  if (body) {
    const text = file === 'index.html' ? body.replace('<head>', '<head><meta name="tesserui-bridge" content="">') : body;
    return res.writeHead(200, { 'Content-Type': contentType(file), 'Cache-Control': 'no-cache' }).end(text);
  }
  const own = extra.get(decodeURIComponent(file));
  if (own) {
    try {
      const data = typeof own === 'string' ? readFileSync(own) : own;
      return res.writeHead(200, { ...h, 'Content-Type': contentType(file), 'Cache-Control': 'no-cache' }).end(data);
    } catch {
      // gone from the disk
    }
  }
  res.writeHead(404, h).end();
}

// A request's body for the node: streamed through, so a firmware upload
// (1.7 MB at 50-70 KB/s over the node's Wi-Fi, after an erase) goes as the
// node takes it, each piece starting the node's 30 s again, and a minute
// after the last (the system's buffers may still hold seconds of it, then the
// node checks the image). A node reads no chunked body (esp_http_server), and
// Bun's fetch sends a stream chunked even with a Content-Length (Bun 1.3.6):
// there it is read whole first, and the node has the time to take it at 8 KB/s.
const REPLY_MS = 30000;
async function requestBody(req, wait) {
  if (['GET', 'HEAD'].includes(req.method)) return wait(REPLY_MS), {};
  if (globalThis.Bun || !req.headers['content-length']) {
    const body = Buffer.concat(await Array.fromAsync(req));
    wait(2 * REPLY_MS + body.length / 8);
    return { body };
  }
  wait(REPLY_MS);
  const chunks = req[Symbol.asyncIterator]();
  const body = new ReadableStream({
    async pull(c) {
      const { done, value } = await chunks.next();
      wait(done ? 2 * REPLY_MS : REPLY_MS);
      if (done) c.close();
      else c.enqueue(new Uint8Array(value));
    },
    cancel: () => req.destroy(),
  });
  return { body, duplex: 'half' };
}

// WebSockets: /n/<id>/ws to a node's, /s/<path> to a serial port the
// bridge lists, which no other page holds (409 then: opening it again would
// reset the board under the other page).
const wss = new WebSocketServer({ noServer: true });
server.on('upgrade', (req, socket, head) => {
  // Node's own handler is gone by now: an error (a page that left) unheard
  // would end the bridge.
  socket.on('error', () => socket.destroy());
  upgrade(req, socket, head).catch(() => socket.destroy());
});
async function upgrade(req, socket, head) {
  if (!allowed(req)) return socket.destroy();
  const url = new URL(req.url, base);
  const n = url.pathname.match(/^\/n\/([^/]+)\/ws$/);
  const s = url.pathname.match(/^\/s\/(.+)$/);
  const node = n && nodes.get(decodeURIComponent(n[1]));
  if (node?.ws) return wss.handleUpgrade(req, socket, head, (ws) => proxyWs(ws, `ws://${node.id}${node.ws}${url.search}`));
  const path = s && decodeURIComponent(s[1]);
  if (path && (await serialPorts().catch(() => [])).some((p) => p.path === path)) {
    if (lines.has(path)) return socket.end('HTTP/1.1 409 Conflict\r\n\r\n');
    // Held from serial() on, called at once, or not at all for a page that
    // left while the ports were listed.
    return wss.handleUpgrade(req, socket, head, (ws) => serial(ws, path));
  }
  socket.destroy();
}

function proxyWs(client, target) {
  const up = new WebSocket(target);
  const early = [];
  client.on('message', (data, binary) => (up.readyState === WebSocket.OPEN ? up.send(data, { binary }) : early.push([data, binary])));
  up.on('open', () => early.splice(0).forEach(([d, binary]) => up.send(d, { binary })));
  up.on('message', (data, binary) => client.send(data, { binary }));
  const end = () => {
    client.close();
    up.terminate();
  };
  up.on('close', end);
  up.on('error', end);
  client.on('close', end);
  client.on('error', end);
}

// One page per port at a time: the port's line, until it closes.
const lines = new Map();
async function serial(ws, path) {
  lines.set(path, ws);
  ws.on('error', () => ws.close());
  const port = new SerialPort({ path, baudRate: 115200, autoOpen: false });
  try {
    await new Promise((resolve, reject) => port.open((e) => (e ? reject(e) : resolve())));
  } catch (e) {
    lines.delete(path);
    ws.close(1011, String(e.message).slice(0, 100));
    return;
  }
  const end = () => {
    if (lines.get(path) === ws) lines.delete(path);
    ws.close();
    if (port.isOpen) port.close();
  };
  port.on('close', end);
  port.on('error', end);
  ws.on('close', end);
  // The page left while the port opened: its 'close' has been.
  if (ws.readyState !== WebSocket.OPEN) return end();
  port.write('\n');  // opening resets most devkits: flush what the board got while booting
  let buf = '';
  // A read may end in the middle of a character.
  const text = new StringDecoder('utf8');
  port.on('data', (d) => {
    buf += text.write(d);
    let nl;
    while ((nl = buf.indexOf('\n')) >= 0) {
      const line = buf.slice(0, nl);
      buf = buf.slice(nl + 1);
      const at = line.indexOf('{"');
      if (at >= 0 && ws.readyState === WebSocket.OPEN) ws.send(line.slice(at).replace(/\r$/, ''));
    }
  });
  ws.on('message', (data) => port.write(data.toString() + '\n'));
}

server.listen(port, '127.0.0.1', () => {
  console.log(`${name} ${version} on ${base}/  (nodes: ${base}/nodes)`);
  console.log(`launcher: ${launcher}${ui('index.html') ? `  or ${base}/` : ''}`);
});
if (useMdns) {
  discover();
  setInterval(discover, 10000);
}
