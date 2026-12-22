import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { EnvelopeClient, type Link } from '../src/client/envelope';
import type { Reply, Request } from '../src/client/types';
import type { Schema } from '../src/model/schema';
import { Session } from '../src/store/session.svelte';
import { LINE_SUBS } from '../src/store/storage';
import { Store } from '../src/store/store.svelte';
import { Subscriptions } from '../src/store/subs';
import { FakeClient, tick } from './fake';

const settle = async () => {
  for (let i = 0; i < 20; i++) await tick();
};
const tooLarge: Reply = { status: 'too_large', body: { error: 'too_large' } };

const saved = new Map<string, string>();
beforeEach(() => {
  saved.clear();
  vi.stubGlobal('location', new URL('http://elsewhere.local/'));
  vi.stubGlobal('localStorage', {
    getItem: (k: string) => saved.get(k) ?? null,
    setItem: (k: string, v: string) => void saved.set(k, v),
    removeItem: (k: string) => void saved.delete(k),
  });
});
afterEach(() => vi.unstubAllGlobals());

// A client over a link the test answers by hand.
async function linked() {
  const sent: { id: number; op: string; path: string }[] = [];
  let receive!: (text: string) => void;
  let lose!: () => void;
  const link: Link = {
    async open(onMessage, onClose) {
      receive = onMessage;
      lose = onClose;
    },
    send: (text) => void sent.push(JSON.parse(text)),
    close() {},
  };
  const client = new EnvelopeClient('serial', () => link);
  client.far = (path) => path.startsWith('/peers/');
  client.connect();
  await tick();
  const answer = (id: number) => receive(JSON.stringify({ id, status: 'ok', body: null }));
  return { client, sent, answer, receive: (t: string) => receive(t), lose: () => lose() };
}

describe('requests below a remote node take turns (DESIGN §9.2)', () => {
  it('keeps three in flight, in order; the node’s own and writes go at once', async () => {
    const { client, sent, answer } = await linked();
    const paths = () => sent.map((r) => r.path);
    for (const p of ['a', 'b', 'c', 'd', 'e']) client.request({ op: 'get', path: '/peers/' + p });
    client.request({ op: 'get', path: '/own' });
    client.request({ op: 'set', path: '/peers/w', body: 1 });
    expect(paths()).toEqual(['/peers/a', '/peers/b', '/peers/c', '/own', '/peers/w']);
    answer(1);
    expect(sent.length).toBe(5); // the write took its place
    answer(2);
    expect(paths().slice(5)).toEqual(['/peers/d']);
    answer(3);
    expect(paths().slice(6)).toEqual(['/peers/e']);
  });

  it('an unsubscribe withdraws the subscribe still waiting, which would land after it', async () => {
    const { client, sent, answer } = await linked();
    for (const p of ['a', 'b', 'c']) client.request({ op: 'get', path: '/peers/' + p });
    const reply = client.request({ op: 'sub', path: '/peers/d' });
    client.request({ op: 'get', path: '/peers/d' });
    client.request({ op: 'unsub', path: '/peers/d' });
    for (const id of [1, 2, 3]) answer(id);
    expect(sent.map((r) => r.op)).toEqual(['get', 'get', 'get', 'unsub', 'get']);
    expect((await reply).status).toBe('disconnected');
  });

  it('answers those waiting when the link goes, and starts afresh', async () => {
    const { client, sent, lose } = await linked();
    const replies = ['a', 'b', 'c', 'd'].map((p) => client.request({ op: 'get', path: '/peers/' + p }));
    lose();
    expect((await Promise.all(replies)).map((r) => r.status)).toEqual(Array(4).fill('disconnected'));
    client.close();
    client.connect();
    await tick();
    sent.length = 0;
    for (const p of ['a', 'b', 'c', 'd']) client.request({ op: 'get', path: '/peers/' + p });
    expect(sent.length).toBe(3);
    client.close();
  });
});

describe('a reply broken by a log line (DESIGN §9.2)', () => {
  it('ends its request at once', async () => {
    const { client, receive } = await linked();
    const r = client.request({ op: 'get', path: '/' });
    receive('{"id":1,"status":"ok","body":{"enum":["idle","recW (3551) wifi:Password length matches');
    expect(await r).toMatchObject({ status: 'timeout', body: { reason: 'broken' } });
    client.close();
  });

  it('has the schema read in pieces', async () => {
    const client = new FakeClient();
    const tree = { type: 'object', children: { lamp: { type: 'object', children: { on: { type: 'boolean' } } } } } as Schema;
    client.answer = (r: Request) => {
      if (r.view === 'info') return { status: 'ok', body: { protocol: 2, features: [], hash: 'h', id: 'x' } };
      if (r.view === 'schema' && r.path === '/') return r.depth! > 1 ? { status: 'timeout', body: { error: 'timeout', reason: 'broken' } } : { status: 'ok', body: { type: 'object', children: { lamp: { type: 'object' } } } };
      if (r.view === 'schema') return { status: 'ok', body: tree.children!.lamp };
      return { status: 'ok', body: null };
    };
    const s = new Session({ api: 'http://node.local/api', ws: '/ws', transport: 'ws' });
    (s as unknown as { use(c: FakeClient): void }).use(client);
    client.state('open');
    await settle();
    expect(s.loaded).toBe(true);
    expect(s.schemaAt('/lamp/on')).toEqual({ type: 'boolean' });
    expect(client.sent.filter((r) => r.view === 'schema' && r.depth === 3).length).toBe(1);
    s.close();
  });
});

describe('subscriptions through a gateway and over a line (DESIGN §7.3)', () => {
  function subs(children: Record<string, string[]> = {}) {
    const client = new FakeClient();
    const store = new Store(() => client);
    const s = new Subscriptions(() => client, store);
    s.childNames = (p) => children[p] ?? [];
    return { client, store, s };
  }

  it('polls, in smaller and smaller pieces, a page no subscription can bring', async () => {
    const { client, store, s } = subs({ '/d': ['1', '2'], '/d/1': ['v', 'regs'] });
    client.answer = (r) => {
      if (r.op === 'sub') return r.path === '/d' ? tooLarge : { status: 'ok', body: null };
      if (r.path === '/d' && r.keys === '1') return tooLarge;
      return { status: 'ok', body: { [r.keys!]: 7 } };
    };
    s.want([{ path: '/d', depth: 3 }]);
    await settle();
    expect(store.values).toEqual({ d: { 1: { v: 7, regs: 7 }, 2: 7 } });
    expect(store.errors ?? {}).toEqual({});
    s.stop();
  });

  it('asks again for a lost piece only, and knows the page is large next time', async () => {
    vi.useFakeTimers();
    const { client, store, s } = subs();
    let lose = true;
    client.answer = (r) => {
      if (r.op === 'sub') return r.path === '/d' && r.snapshot !== false ? tooLarge : { status: 'ok', body: null };
      if (r.keys === 'b' && lose) return { status: 'timeout', body: { error: 'timeout' } };
      return { status: 'ok', body: { [r.keys!]: 7 } };
    };
    s.want([{ path: '/d', keys: 'a,b', depth: 1 }]);
    await vi.advanceTimersByTimeAsync(100);
    expect(store.values).toEqual({ d: { a: 7 } });
    lose = false;
    client.sent.length = 0;
    await vi.advanceTimersByTimeAsync(600);
    expect(client.sent.map((r) => r.keys)).toEqual(['b']);
    expect(store.values).toEqual({ d: { a: 7, b: 7 } });
    client.sent.length = 0;
    s.want([{ path: '/d', keys: 'a,b', depth: 2 }]);
    await vi.advanceTimersByTimeAsync(100);
    expect(client.sent.filter((r) => r.op === 'sub' && r.path === '/d').map((r) => r.snapshot)).toEqual([false]);
    s.stop();
    vi.useRealTimers();
  });

  it('gives back what an earlier page left on the line, and nothing on a WebSocket', async () => {
    const { client, s } = subs();
    client.answer = () => ({ status: 'ok', body: null });
    s.want([{ path: '/a' }]);
    expect(saved.has(LINE_SUBS)).toBe(false);
    s.stop();
    // A page on a line, gone without a word.
    s.line = true;
    const page = subs();
    page.client.answer = client.answer;
    page.s.line = true;
    page.s.want([{ path: '/a' }, { path: '/b' }]);
    await settle();
    expect(JSON.parse(saved.get(LINE_SUBS)!).sort()).toEqual(['/', '/a', '/b']);
    client.sent.length = 0;
    await s.release();
    expect(client.sent.map((r) => r.op + ' ' + r.path).sort()).toEqual(['unsub /', 'unsub /a', 'unsub /b']);
    expect(saved.has(LINE_SUBS)).toBe(false);
    page.s.stop();
  });

  it('ends a subscription whose changes nothing here asked for', () => {
    const { client, s } = subs();
    client.answer = () => ({ status: 'ok', body: null });
    s.line = true;
    s.want([{ path: '/a' }]);
    client.sent.length = 0;
    s.stray('/a');
    s.stray('/peers');
    expect(client.sent).toEqual([{ op: 'unsub', path: '/peers' }]);
    s.stop();
  });
});
