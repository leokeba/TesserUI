import { afterEach, describe, expect, it, vi } from 'vitest';
import { serialLink } from '../src/client/lines';
import { Session } from '../src/store/session.svelte';

void serialLink; // importing client/lines.ts registers links.serial for useSerial().

// localStorage: its entries are its own keys, as Object.keys() reads them.
class Memory {
  [key: string]: unknown;
  full = false;
  getItem(k: string) {
    return (this[k] as string) ?? null;
  }
  setItem(k: string, v: string) {
    if (this.full && Object.keys(this).some((x) => x.startsWith('tesserui:schema:'))) throw new Error('QuotaExceededError');
    this[k] = v;
  }
  removeItem(k: string) {
    delete this[k];
  }
}
Object.defineProperty(Memory.prototype, 'full', { enumerable: false, writable: true });

// A serial port whose device output the test pushes, recording what the
// page writes. A schema reply is broken by a UART log line
// landing inside it, as when the saved Wi-Fi was missing and the firmware
// logged warnings on UART0 every few seconds: the reply arrives as a
// truncated first line, a log line, and the rest on a third line; the
// request ends at its truncated line. By default only the first such reply
// is broken; with `every`, all of them. The first whoami reply is broken
// too, once, so a retry can learn the level from the second one. With
// `everyWhoami`, every whoami reply is broken, so the retries run out.
// `whoamiStatus` answers the whoami reply with that status instead of ok.
function fakePort(every = false, everyWhoami = false, whoamiStatus = 'ok') {
  const enc = new TextEncoder();
  const dec = new TextDecoder();
  let device!: ReadableStreamDefaultController<Uint8Array>;
  const written: string[] = [];
  let firstSchema = true;
  let firstWhoami = true;
  const brokenReply = (text: string) => {
    const cut = 24;
    device.enqueue(enc.encode(`${text.slice(0, cut)}\nW (3551) wifi: Password length matches the expected length, but it is not a valid password.\n${text.slice(cut)}\n`));
  };
  const reply = (id: number, body: unknown, breakOnce = false, status = 'ok') => {
    const text = JSON.stringify({ id, status, body });
    if (body && typeof body === 'object' && 'children' in body && (every || firstSchema)) {
      firstSchema = false;
      brokenReply(text);
      return;
    }
    if (breakOnce && (everyWhoami || firstWhoami)) {
      firstWhoami = false;
      brokenReply(text);
      return;
    }
    device.enqueue(enc.encode(text + '\n'));
  };
  const port = {
    readable: null as ReadableStream<Uint8Array> | null,
    writable: null as WritableStream<Uint8Array> | null,
    async open() {
      port.readable = new ReadableStream({ start: (c) => void (device = c) });
      port.writable = new WritableStream({
        write(chunk) {
          const text = dec.decode(chunk);
          written.push(text);
          if (!text.startsWith('{"id":')) return;
          const request = JSON.parse(text) as { id: number; op?: string; view?: string; path?: string; depth?: number };
          if (request.view === 'info') reply(request.id, { protocol: 2, hash: 'h1', id: 'dev' });
          else if (request.view === 'schema') {
            const whoami = { type: 'action', ui: { auth: 'whoami' } };
            const auth = { type: 'object', children: { whoami } };
            reply(request.id, request.path === '/' ? { type: 'object', id: 'dev', children: { sys: { type: 'object', children: { auth } } } } : request.path === '/sys' ? { type: 'object', children: { auth } } : request.path === '/sys/auth' ? auth : { type: 'object', children: {} });
          } else if (request.op === 'set' && request.path === '/sys/auth/whoami') reply(request.id, { access: 'admin' }, whoamiStatus === 'ok', whoamiStatus);
          else reply(request.id, null);
        },
      });
    },
    async setSignals() {},
    async close() {},
    getInfo: () => ({ usbVendorId: 0x10c4, usbProductId: 0xea60 }),
  };
  return { port, written };
}

afterEach(() => {
  vi.useRealTimers();
  vi.unstubAllGlobals();
});

describe('loading over a line (DESIGN §9.2)', () => {
  it('loads when a log line breaks the first schema reply', async () => {
    // Scenario: the first get / view=schema depth=3 reply is split by a
    // UART log line. The page must ask again, for less, and load from the
    // second reply instead of staying on "Loading…".
    vi.useFakeTimers();
    vi.stubGlobal('location', new URL('http://node.local/'));
    vi.stubGlobal('localStorage', new Memory());
    const f = fakePort();
    const s = new Session({ api: 'http://node.local/api', ws: null, transport: 'serial' });
    s.useSerial(f.port as unknown as SerialPort);
    await vi.advanceTimersByTimeAsync(40000);
    const schemaReads = f.written.filter((text) => {
      try {
        const r = JSON.parse(text) as { view?: string; path?: string; depth?: number };
        return r.view === 'schema' && r.path === '/';
      } catch {
        return false;
      }
    });
    expect(schemaReads.length).toBeGreaterThanOrEqual(2);
    expect(s.loaded).toBe(true);
    s.close();
  });

  it('learns the level when a log line breaks the first whoami reply', async () => {
    // Scenario: the first set /sys/auth/whoami reply is split by a UART
    // log line, so it ends as a timeout. The page must ask whoami again
    // and learn the level from the second reply, instead of leaving the
    // level unknown until the next load.
    vi.useFakeTimers();
    vi.stubGlobal('location', new URL('http://node.local/'));
    vi.stubGlobal('localStorage', new Memory());
    const f = fakePort();
    const s = new Session({ api: 'http://node.local/api', ws: null, transport: 'serial' });
    s.useSerial(f.port as unknown as SerialPort);
    await vi.advanceTimersByTimeAsync(40000);
    const whoamiRequests = f.written.filter((text) => {
      try {
        const r = JSON.parse(text) as { op?: string; path?: string };
        return r.op === 'set' && r.path === '/sys/auth/whoami';
      } catch {
        return false;
      }
    });
    expect(s.loaded).toBe(true);
    expect(whoamiRequests).toHaveLength(2);
    expect(s.level).toBe('admin');
    s.close();
  });

  it('leaves the level unknown after a bounded number of broken whoami replies', async () => {
    // Scenario: every set /sys/auth/whoami reply is split by a UART log
    // line, so each one ends as a timeout. The page must ask again only a
    // few times, then load with the level still unknown instead of asking
    // forever.
    vi.useFakeTimers();
    vi.stubGlobal('location', new URL('http://node.local/'));
    vi.stubGlobal('localStorage', new Memory());
    const f = fakePort(false, true);
    const s = new Session({ api: 'http://node.local/api', ws: null, transport: 'serial' });
    s.useSerial(f.port as unknown as SerialPort);
    await vi.advanceTimersByTimeAsync(40000);
    const whoamiRequests = f.written.filter((text) => {
      try {
        const r = JSON.parse(text) as { op?: string; path?: string };
        return r.op === 'set' && r.path === '/sys/auth/whoami';
      } catch {
        return false;
      }
    });
    expect(s.loaded).toBe(true);
    expect(whoamiRequests).toHaveLength(5);
    expect(s.level).toBeNull();
    s.close();
  });

  it('asks whoami once when its reply is not a timeout', async () => {
    // Scenario: the whoami reply is intact but unauthorized, not a
    // timeout. Retrying would not learn a level, so the page must ask
    // once and load with the level unknown.
    vi.useFakeTimers();
    vi.stubGlobal('location', new URL('http://node.local/'));
    vi.stubGlobal('localStorage', new Memory());
    const f = fakePort(false, false, 'unauthorized');
    const s = new Session({ api: 'http://node.local/api', ws: null, transport: 'serial' });
    s.useSerial(f.port as unknown as SerialPort);
    await vi.advanceTimersByTimeAsync(40000);
    const whoamiRequests = f.written.filter((text) => {
      try {
        const r = JSON.parse(text) as { op?: string; path?: string };
        return r.op === 'set' && r.path === '/sys/auth/whoami';
      } catch {
        return false;
      }
    });
    expect(s.loaded).toBe(true);
    expect(whoamiRequests).toHaveLength(1);
    expect(s.level).toBeNull();
    s.close();
  });

  it('shows an error, not just Loading…, when every schema reply is broken', async () => {
    // Scenario: every schema reply is split by a UART log line, so the
    // bounded retries run out. The session must not stay silently on "Loading…": it stays
    // unloaded, and a visible error says the schema could not be read.
    vi.useFakeTimers();
    vi.stubGlobal('location', new URL('http://node.local/'));
    vi.stubGlobal('localStorage', new Memory());
    const f = fakePort(true);
    const s = new Session({ api: 'http://node.local/api', ws: null, transport: 'serial' });
    s.useSerial(f.port as unknown as SerialPort);
    await vi.advanceTimersByTimeAsync(40000);
    const schemaReads = f.written.filter((text) => {
      try {
        const r = JSON.parse(text) as { view?: string; path?: string; depth?: number };
        return r.view === 'schema' && r.path === '/';
      } catch {
        return false;
      }
    });
    // One at depth 3, then five for less, and it gives up.
    expect(schemaReads).toHaveLength(6);
    expect(s.loaded).toBe(false);
    expect(s.store.toasts.list).toMatchObject([{ kind: 'error', path: '/' }]);
    s.close();
  });
});
