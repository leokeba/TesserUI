import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { once } from 'node:events';
import { after, before, test } from 'node:test';
import { WebSocket } from 'ws';

// A serial port over WebSocket (DESIGN.md §9.7), on a fake port.
let bridge, url;

before(async () => {
  const port = 20000 + Math.floor(Math.random() * 20000);
  bridge = spawn(process.execPath, ['--import', './test/fake-serial.mjs', 'bridge.mjs', '--port', String(port), '--no-mdns'], { cwd: new URL('..', import.meta.url), stdio: ['ignore', 'pipe', 'inherit'] });
  await once(bridge.stdout, 'data');
  url = `ws://localhost:${port}/s/${encodeURIComponent('/dev/cu.usbserial-fake')}`;
});

after(() => bridge.kill());

const sleep = (ms) => new Promise((done) => setTimeout(done, ms));

// Opens the port and sends an envelope: the line that comes back.
async function echo() {
  const ws = new WebSocket(url);
  await once(ws, 'open');
  await sleep(300);
  assert.equal(ws.readyState, WebSocket.OPEN);
  const reply = once(ws, 'message', { signal: AbortSignal.timeout(2000) });
  ws.send('{"id":1,"body":"Séjour"}');
  const [data] = await reply;
  ws.close();
  await sleep(100);
  return data.toString();
}

test('a character cut between two reads arrives whole', async () => {
  assert.equal(await echo(), '{"id":1,"body":"Séjour"}');
});

test('a page gone while the port opens frees it', async () => {
  const ws = new WebSocket(url);
  await once(ws, 'open');
  ws.close();
  await sleep(400);
  assert.match(await echo(), /id/);
});

test('a page gone while the ports are listed frees it', async () => {
  const ws = new WebSocket(url);
  ws.on('error', () => {});
  await sleep(50);
  ws.terminate();
  await sleep(400);
  assert.match(await echo(), /id/);
});
