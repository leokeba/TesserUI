// One connection to a node (or a UI host and the peers behind it): its
// client, the store and the subscriptions, on the schema tree fetched so far
// (schemas.svelte.ts). Apply to all is apply.ts; what the page keeps,
// storage.ts.

import { EnvelopeClient, webSocketLink, type Link } from '../client/envelope';
import { retry } from '../client/retry';
import { HttpClient } from '../client/http';
import { isObject, stringify } from '../client/json';
import type { BluetoothDeviceLike, SerialPortLike } from '../client/lines';
import { errorText, type Client, type ConnState, type Notification, type Reply, type Request } from '../client/types';
import type { Firmware } from '../flash/firmware';
import { nodeActions, toastKind, visiblePaths, type Item, type Leaf, type Page, type Section } from '../model/model';
import { isUnder, joinPath, parentPath, rank, remoteOf, segments, type Level, type Schema } from '../model/schema';
import { relocate, type ViewPage } from '../model/views';
import { applyHere, applyWrite, renames, type Applied } from './apply';
import { Schemas } from './schemas.svelte';
import { storageGet, storageSet } from './storage';
import { Store } from './store.svelte';
import { commonAncestor, Subscriptions, type SubSpec } from './subs';

// The links of Web Serial and Bluetooth, which client/lines.ts gives when it
// loads: ui.js loads it with its connection screen, a chunk (DESIGN.md §9.4).
export const links: { serial?: (port: SerialPortLike) => Link; ble?: (device: BluetoothDeviceLike) => Link } = {};

export interface Config {
  api: string;
  ws: string | null;
  // serial and ble wait for the user to choose a device (DESIGN.md §9.7).
  transport: 'ws' | 'http' | 'serial' | 'ble';
  minVersion?: string;
  // The page title until the node's label is known.
  title?: string;
  // Module scripts defining custom elements (DESIGN.md §9.8).
  scripts?: string[];
  // CSS variables without their "--": {"accent": "#d97706"}.
  theme?: Record<string, string>;
  // The interface's own text, by its English text (DESIGN.md §9.10).
  strings?: Record<string, string>;
  // The path the UI starts from and doesn't go above (embedding a subtree).
  path?: string;
  // The top bar: device label, connection state, sign-in.
  header?: boolean;
  // The navigation menu (DESIGN.md §6.3): one page per entry. Default: on
  // for the node's own page, off when embedded or without the header.
  menu?: boolean;
  // Nodes as tabs (DESIGN.md §6.5): the node, then each remote node of its
  // tree, each with its own menu. Default: on with the menu.
  tabs?: boolean;
  // 'hash' follows location.hash; 'memory' keeps the route to itself, for
  // UIs embedded in a page that owns the URL.
  routing?: 'hash' | 'memory';
  // A page that no node served (GitHub Pages, DESIGN.md §9.7): it connects
  // to the node the user picks, and remembers them.
  launcher?: boolean;
  // Firmware the launcher installs over USB (§9.7.1), with flash.js.
  firmware?: Firmware;
  // Claiming (§9.7.3): the path of the node's accounts (TesserKIT's
  // /sys/auth). While its `open` is true, the launcher offers a first
  // admin account, added to its `users`.
  claim?: string;
  // The bridge's macOS executables the launcher links to (§9.7): the latest
  // release of `repo` has <name>-macos-arm64.zip and -x64.zip. Default:
  // TesserUI's own.
  bridge?: { repo: string; name: string };
}

// A hidden page keeps its subscriptions this long: switching tabs and back
// doesn't churn them (DESIGN.md §7.3).
export const HIDDEN_MS = 30000;

const LEVELS: Level[] = ['public', 'user', 'admin'];
const asLevel = (v: unknown): Level | null => (LEVELS.includes(v as Level) ? (v as Level) : null);

// The connection and its fallbacks, signing in, serial and Bluetooth
// lines, the events a launcher's connections share, and what the page shows.
export class Session extends Schemas {
  state: ConnState = $state('connecting');
  // Each node's view pages, by its root ('/', or a remote node's path),
  // once read: [] when it has none.
  views: Record<string, ViewPage[]> = $state({});
  loaded = $state(false);
  // The node stopped answering just after an action (a restart): the page
  // says so until it answers again (DESIGN.md §6.7).
  restarting = $state(false);
  private watching = 0;
  // Who hears every event, hidden ones too (a files widget, its `changed`).
  heard = new Set<(n: Notification) => void>();
  needToken = $state(false);
  // This client's access level, when the node says (a `whoami` action); null
  // while unknown: nothing is disabled for it then.
  level: Level | null = $state(null);
  signedIn = $state(false);
  // Actions with ui.auth: "login" signs in with its object argument and
  // replies with a token; "whoami" replies with the client's level
  // (DESIGN.md §7.4).
  login: { path: string; schema: Schema } | null = $state(null);
  private whoamiPath: string | null = null;
  // Apply to all: the user's writes on one node go to every other node
  // (tab) at the same path below its root; each node's result, by its root.
  all = $state(false);
  applied: Record<string, Applied> = $state({});
  // In a launcher's workspace (DESIGN.md §9.7.2): this connection's tabs,
  // without the nodes another connection shows; and the other connections,
  // which apply to all reaches too.
  only: string[] | null = $state(null);
  others?: (rel: string, body: unknown) => Promise<[string, Applied][]>[];
  // Whether its nodes' own scripts (ui.script, DESIGN.md §9.8) may run on
  // this page: in a launcher, not for a node the bridge found until the
  // user opens it.
  nodeScripts = true;
  store: Store;
  subs: Subscriptions;
  // The peers whose root was asked for, by advertised hash, and the nodes
  // whose /_ui was (tabs.ts): each merge shows the page again.
  asked = new Set<string>();

  // A launcher talks to many nodes from one origin: each has its token.
  private tokenKey: string;
  // The line's key: with the API's URL otherwise, the node this session
  // talks to as far as the page knows. Its schemas are cached under it
  // (DESIGN.md §7.2).
  private lineKey = '';

  constructor(readonly config: Config) {
    super();
    this.tokenKey = 'tesserui:token' + (config.launcher ? ':' + this.apiUrl() : '');
    this.signedIn = !!this.token();
    this.store = new Store(() => this.client);
    this.store.onUnauthorized = () => (this.needToken = true);
    this.store.t = (text) => this.t(text);
    this.store.onWrite = (path, body) => this.all && applyWrite(this, path, body);
    this.store.onWritten = (path, body) => renames(this, path, body) && this.relabel(path);
    this.subs = new Subscriptions(() => this.client, this.store);
    this.subs.childNames = (path) => {
      const s = this.schemaAt(path);
      return Object.keys((s?.type === 'remote' ? s.tree : s)?.children ?? {});
    };
    globalThis.document?.addEventListener('visibilitychange', this.visibility);
  }

  // Hidden for HIDDEN_MS, the page gives the node its subscriptions and
  // events stream back; shown again, it takes them (with snapshots of what
  // changed) once the node is known to be the same one (DESIGN.md §7.3).
  private hiding: ReturnType<typeof setTimeout> | undefined;
  private visibility = () => {
    clearTimeout(this.hiding);
    if (document.hidden) this.hiding = setTimeout(() => this.subs.sleep(), HIDDEN_MS);
    else if (this.subs.asleep) {
      this.subs.asleep = false;
      // Down: the connection's return does it.
      if (this.state === 'open') this.resume();
    }
  };

  // The interface's text, translated by config.strings; {name} in the text
  // is replaced by vars.name.
  t(text: string, vars?: Record<string, string | number>): string {
    const s = this.config.strings?.[text] ?? text;
    return vars ? s.replace(/\{(\w+)\}/g, (m, k) => (k in vars ? String(vars[k]) : m)) : s;
  }

  // The transport in use, once there is one: reactive, for the launcher.
  kind: Client['kind'] | undefined = $state();

  token(): string | null {
    return storageGet(this.tokenKey);
  }

  setToken(token: string | null) {
    storageSet(this.tokenKey, token);
    this.signedIn = !!token;
    this.needToken = false;
    this.store.toasts.show(this.t(token ? 'Signed in' : 'Signed out'), 'ok');
    this.reload();
  }

  // Whether this client may change a node needing `need`.
  can(need: Level | undefined): boolean {
    return this.level === null || rank(this.level) >= rank(need);
  }

  // Signs in through the login action; returns an error text, or null.
  async signIn(values: Record<string, unknown>): Promise<string | null> {
    if (!this.login) return null;
    const r = await this.client.request({ op: 'set', path: this.login.path, body: values });
    if (r.status !== 'ok') return errorText(r, this.store.t);
    const body = r.body as { token?: unknown } | string;
    const token = typeof body === 'string' ? body : body?.token;
    if (typeof token !== 'string') return this.t('No token in the reply');
    this.setToken(token);
    return null;
  }

  signOut() {
    this.setToken(null);
  }

  // A new identity: what the node shows may differ, so the schema is read
  // again. The WebSocket authenticates on its handshake: it reconnects.
  private reload() {
    if (!this.client) return;
    this.forget();
    if (this.line()) {
      this.authLine().then(async () => {
        await this.load();
        this.subs.renew(true);
      });
    } else if (this.client.kind === 'ws') {
      this.client.close();
      this.client.connect();
    } else {
      // The events stream opens again with the new token.
      this.load().then(() => this.subs.renew(true));
    }
  }

  private forget() {
    this.asked.clear();
    this.loaded = false;
    this.views = {};
    for (const k of Object.keys(this.root)) delete (this.root as unknown as Record<string, unknown>)[k];
    this.root.type = 'object';
    this.schemaVersion++;
  }

  start() {
    const t = this.config.transport;
    if (t === 'serial' || t === 'ble') return; // waits for useSerial() or useBle()
    if (this.config.transport === 'http' || !this.config.ws) return this.use(this.httpClient());
    const ws = new EnvelopeClient('ws', () => webSocketLink(this.wsUrl()));
    // A serial port through the bridge (its api is /s) has no HTTP: the bridge
    // answers /s only over a WebSocket, so its link retries instead.
    const serial = /\/s$/.test(this.config.api);
    // A node without enableWebSocket(), or one that wasn't reachable yet
    // (restarting): fall back to HTTP, and switch back once a WebSocket opens.
    ws.onState((s) => {
      if (s === 'down' && ws.opened === 0 && this.client === ws && !this.closed && !serial) {
        // Switch first: closing emits 'down' again.
        this.use(this.httpClient());
        ws.close();
        this.probe(5000);
      }
    });
    this.use(ws);
  }

  private probe(delay: number) {
    setTimeout(() => {
      if (this.client?.kind !== 'http' || this.closed) return;
      let p: WebSocket;
      try {
        p = new WebSocket(this.wsUrl());
      } catch {
        return;
      }
      p.onopen = () => {
        p.close();
        const http = this.client;
        if (http?.kind !== 'http' || this.closed) return;
        this.start();
        http.close();
      };
      p.onerror = () => this.probe(Math.min(delay * 2, 60000));
    }, delay);
  }

  // Closed for good: the fallback's probe doesn't open it again.
  private closed = false;
  close() {
    this.closed = true;
    for (const t of this.stubRefresh.values()) clearTimeout(t);
    this.via?.relay.delete(this);
    globalThis.document?.removeEventListener('visibilitychange', this.visibility);
    clearTimeout(this.hiding);
    this.subs.stop();
    this.client?.close();
  }

  // Web Serial: the port comes from a user gesture (navigator.serial.requestPort()).
  // Or a line the flasher already opened (§9.7.1).
  useSerial(port: SerialPortLike | Client) {
    this.useLine('serial', 'request' in port ? port : new EnvelopeClient('serial', () => links.serial!(port)));
  }

  // Web Bluetooth: the device too (navigator.bluetooth.requestDevice()).
  // Chrome keeps a device's id across visits: its token is kept by it.
  useBle(device: BluetoothDeviceLike) {
    this.useLine(`ble:${device.id ?? device.name ?? ''}`, new EnvelopeClient('ble', () => links.ble!(device)));
  }

  private useLine(key: string, client: Client) {
    this.tokenKey = `tesserui:token:${key}`;
    // Every port's token, before they were kept per device: forgotten.
    if (key === 'serial') storageSet(this.tokenKey, null);
    this.lineKey = key;
    this.signedIn = !!this.token();
    this.use(client);
  }

  private line() {
    return this.client?.kind === 'serial' || this.client?.kind === 'ble';
  }

  // A line presents its token again after each connection. A serial port
  // has no identity of its own (Web Serial gives only its USB ids, which
  // every board with the same bridge chip shares): its token is its
  // device's, by the id read first (DESIGN.md §9.7).
  private async relog() {
    if (this.lineKey === 'serial') {
      this.tokenKey = 'tesserui:token:serial:' + (JSON.parse(await this.identify())[1] ?? '');
      this.signedIn = !!this.token();
    }
    if (this.token()) await this.authLine();
  }

  // A line (serial, Bluetooth) presents its token in an auth envelope
  // (TesserAPI §10.4), after each connection and after signing in or out:
  // an empty token signs out. A token the node refuses comes back "public":
  // it is stale, and forgotten. Older firmware answers bad_request.
  private async authLine() {
    const token = this.token() ?? '';
    const r = await this.patient({ op: 'auth', path: '/', token });
    if (r.status === 'ok' && token && (r.body as { access?: string } | null)?.access === 'public') {
      storageSet(this.tokenKey, null);
      this.signedIn = false;
    }
  }

  // Files go over HTTP, raw and faster, wherever there is one; with none
  // (a line, or a serial port through the bridge, whose api is its /s), in
  // envelopes through the client returned here. So do those below a remote
  // node over a WebSocket: a gateway relaying one over HTTP serves nothing
  // else meanwhile, the WebSocket included (TesserAPI §14; DESIGN.md §4).
  fileClient(path: string): Client | null {
    const ws = this.client.kind === 'ws' && remoteOf(this.root, path);
    return ws || this.line() || /\/s$/.test(this.config.api) ? this.client : null;
  }

  // The URL of a path of the API over HTTP.
  apiUrl(path = '') {
    return new URL(this.config.api, location.href).href.replace(/\/$/, '') + path;
  }

  private httpClient() {
    return new HttpClient(this.apiUrl(), () => this.token());
  }

  private wsUrl(): string {
    const ws = this.config.ws!;
    const url = new URL(ws, location.href);
    if (url.protocol === 'http:' || url.protocol === 'https:') url.protocol = url.protocol === 'https:' ? 'wss:' : 'ws:';
    const token = this.token();
    if (token) url.searchParams.set('token', token);
    return url.href;
  }

  private use(client: Client) {
    this.client = client;
    this.kind = client.kind;
    client.far = (path) => !!remoteOf(this.root, path);
    this.subs.line = this.line() || /\/s$/.test(this.config.api);
    client.onNotify((n) => this.notify(n));
    client.onState((s) => {
      if (this.client !== client) return;
      const wasDown = this.state !== 'open';
      this.state = s;
      if (s !== 'open' || !wasDown) return;
      // The banner said it was lost.
      if (this.loaded && !this.restarting) this.store.toasts.show(this.t('Connected again'), 'ok');
      // A line forgets its token when it reconnects.
      if (this.subs.line) this.open();
      else this.resume();
    });
    client.connect();
  }

  // A line's node answers once booted, and may hold another page's
  // subscriptions (Subscriptions.release()).
  private async open() {
    if (this.line()) await this.relog();
    await this.patient({ op: 'get', path: '/', view: 'info' });
    await this.subs.release();
    this.resume();
  }

  // After an action: a node that stops answering within a few seconds (a
  // read and its second try: one slow read is a busy node) is taken to be
  // restarting, until it answers again. A WebSocket to a node
  // that restarted may never hear it close: it is opened again, and its
  // reconnection reads the node again (resume()), as HTTP's does. A serial
  // or Bluetooth line stays open: it is asked until the node answers.
  async watchNode() {
    const at = ++this.watching;
    const answers = async (again = true): Promise<boolean> => {
      const r = this.state === 'open' ? await this.client.request({ op: 'get', path: '/', view: 'info' }, 2500) : null;
      return (!!r && r.status !== 'timeout' && r.status !== 'disconnected') || (again && r?.status === 'timeout' && answers(false));
    };
    const sleep = (ms: number) => new Promise((done) => setTimeout(done, ms));
    // TesserKIT goes down 2 s after its reply, and a line's node answers again
    // a second later: hence the look at 2.5 s.
    for (let look = 0; ; look++) {
      if (look === 3) return;
      await sleep([1000, 1500, 1000][look]);
      if (at !== this.watching || this.restarting) return;
      if (!(await answers()) && at === this.watching) break;
    }
    this.restarting = true;
    if (this.kind === 'ws') return void (this.client.close(), this.client.connect());
    while (this.line() && this.restarting && at === this.watching) {
      await sleep(2000);
      if (this.restarting && (await answers())) await this.relog().then(() => this.resume());
    }
  }

  // After a reconnection, or a long hide: the same node is subscribed
  // again. Another device at that address, or the same with new firmware
  // (an update, a reboot), is read again, as on the first connection; so is
  // a node that restarted.
  private async resume() {
    const changed = this.loaded && (await this.identify()) !== this.identity;
    // Gone again before it said: its return asks again. Taken for another
    // node, the page would reload with none there to serve it.
    if (this.state === 'down') return;
    // The node's own page, back with new firmware: the node may serve
    // another bundle than the one running, which only a reload runs.
    if (changed && !this.config.launcher && this.config.routing !== 'memory' && new URL(this.apiUrl(), location.href).origin === location.origin) return location.reload();
    const same = this.loaded && !changed && !this.restarting;
    this.restarting = false;
    if (same) return this.subs.renew();
    this.forget();
    this.subs.forget();
    this.store.values = {};
    this.load();
  }

  // Opening a serial port resets most boards, which answer once booted (a
  // Wi-Fi node takes seconds): the first request is asked again, briefly,
  // until one answers.
  private async patient(r: Request): Promise<Reply> {
    let reply = await this.client.request(r, 1500);
    for (let i = 0; reply.status === 'timeout' && i < 40 && this.state === 'open'; i++) reply = await this.client.request(r, 1500);
    return reply;
  }

  // What the node is, read on every connection: the hash of its schema for
  // this client, and its device's id (TesserAPI §14), with its protocol, in
  // its view=info (§10.1.2). A node that predates it (bad_request: protocol
  // 1) is asked for its view=hash and its root at depth 0.
  private identity = '';
  private async identify(): Promise<string> {
    const r = await this.patient({ op: 'get', path: '/', view: 'info' });
    let info = r.status === 'ok' ? (r.body as { protocol?: number; features?: string[]; hash?: unknown; id?: string }) : null;
    if (r.status === 'bad_request') {
      const h = await this.patient({ op: 'get', path: '/', view: 'hash' });
      const s = await this.client.request({ op: 'get', path: '/', view: 'schema', depth: 0 });
      info = { protocol: 1, hash: h.status === 'ok' && h.body, id: (s.body as Schema | null)?.id };
    }
    this.client.protocol = info?.protocol;
    this.client.features = info?.features;
    this.rootHash = typeof info?.hash === 'string' ? info.hash : null;
    return JSON.stringify([this.rootHash, info?.id]);
  }

  // Which node this is: where it is reached, and its id.
  cacheNode(): unknown[] {
    return [this.lineKey || this.apiUrl(), JSON.parse(this.identity || '[]')[1]];
  }

  private async load() {
    this.identity = await this.identify();
    if (!(await this.fetchSchema('/', 3))) return;
    this.findAuth();
    await this.whoami();
    // Views first: they decide the landing page.
    await this.loadViews('/');
    // The connection went meanwhile: its return loads again.
    if (this.views['/']) this.loaded = true;
  }

  // A node's views (DESIGN.md §8), at its /_ui; a remote node's are read
  // through the gateway and moved below it. A read the node or the gateway
  // refuses for now — busy, or a timeout on the path to it — is asked again
  // with backoff, so a hiccup leaves the view missing for seconds, not the
  // whole visit (2026-12-08: a refused /_ui, no second frame in 30 s, the
  // tab empty until the script's reload).
  async loadViews(node: string) {
    // Undefined until the read settles: [] means "no views", and the router
    // would leave for the node's first page before its views arrive.
    if (!this.pageSchema(node)?.children?._ui) {
      this.views[node] = [];
      return;
    }
    const r = await retry(() => this.client.request({ op: 'get', path: joinPath(node, '_ui') }), (r, attempt) => (r.status === 'busy' || r.status === 'timeout' || (r.status === 'disconnected' && this.state === 'open')) && 500 * 2 ** attempt);
    // Not known, the connection gone: read again once it is back (load(), tabs.ts).
    if (r.status === 'disconnected') return;
    if (r.status === 'ok' && isObject(r.body) && Array.isArray(r.body.pages)) this.views[node] = relocate(r.body.pages as unknown as ViewPage[], node);
    else this.views[node] = [];
  }

  // A node's label: its own, else its name (DESIGN.md §6.5).
  nodeLabel(path: string): string {
    const s = this.schemaAt(path);
    return (path === '/' ? this.root.label : (s?.label ?? s?.tree?.label)) ?? (path === '/' ? (this.config.title ?? 'TesserUI') : path.slice(path.lastIndexOf('/') + 1));
  }

  // Writes `rel` on each node of this connection but `except` (apply.ts).
  applyHere(rel: string, body: unknown, except?: string): Promise<[string, Applied][]> {
    return applyHere(this, rel, body, except);
  }

  // A renamed node's label is its root's (DESIGN.md §6.5): read again, past
  // the cache, whose entries are the old hash's. The node itself is asked
  // for its new hash first, for what is cached from now on.
  private async relabel(path: string) {
    const root = this.nodeRoot(path);
    if (root === '/') this.identity = await this.identify();
    const r = await this.ask({ op: 'get', path: root, view: 'schema', depth: 0 });
    if (r.status === 'ok') this.merge(root, r.body as Schema);
  }

  // The nodes this connection shows as tabs: itself, then its remote nodes.
  tabs(): string[] {
    return this.only ?? ['/', ...this.nodes()];
  }

  private findAuth() {
    this.login = null;
    this.whoamiPath = null;
    const walk = (s: Schema, path: string) => {
      for (const [name, c] of Object.entries(s.children ?? {})) {
        const p = joinPath(path, name);
        if (c.type === 'object') walk(c, p);
        else if (c.type === 'action' && c.ui?.auth === 'login') this.login = { path: p, schema: c };
        else if (c.type === 'action' && c.ui?.auth === 'whoami') this.whoamiPath = p;
      }
    };
    walk(this.root, '/');
  }

  private async whoami() {
    this.level = null;
    if (!this.whoamiPath) return;
    // A `set`, so `ask()`'s no-retry rule for writes would leave it alone,
    // but whoami is a read-only report: a reply lost on a line link (a
    // log line splitting it) is a timeout, and asking again learns the
    // level instead of leaving it unknown until the next load. Only a
    // timeout is asked again, and only a few times, with short backoff.
    const path = this.whoamiPath;
    const r = await retry(() => this.client.request({ op: 'set', path, body: null }), (r, attempt) => r.status === 'timeout' && 200 * (attempt + 1));
    if (r.status === 'ok') this.level = asLevel(isObject(r.body) ? r.body.access : r.body);
  }

  // In a launcher's workspace, the connection holding the events
  // subscription of this one's device, and those it passes them to
  // (DESIGN.md §9.7.2).
  private via: Session | null = null;
  private relay = new Set<Session>();
  eventsFrom(holder: Session | null) {
    if (holder === this.via) return;
    this.via?.relay.delete(this);
    this.via = holder;
    holder?.relay.add(this);
    this.subs.share(!!holder);
  }

  private notify(n: Notification) {
    if (n.op === 'evicted') {
      this.subs.evicted(n.path, n.as);
      return;
    }
    if (n.op === 'event') {
      // Not those a subscription of its own brings.
      for (const s of this.relay) if (!s.subs.covers(n.path, true)) s.event(n);
      this.event(n);
      return;
    }
    this.subs.stray(n.path);
    this.store.notify(n);
    if (n.overflow) this.subs.reread(n.path);
    // A remote node's value turning up in a change ({"peer": null}) means its
    // stub changed: online state or advertised schema (TesserAPI §14.1).
    for (const r of this.remotePaths) {
      if (!isUnder(r, n.path)) continue;
      let v: unknown = n.body;
      for (const s of segments(r.slice(n.path === '/' ? 0 : n.path.length))) v = isObject(v) ? v[s] : undefined;
      if (v === null) this.refreshStub(r);
    }
  }

  // An event goes to the page's log when the page watches its path, unless
  // ui.hidden; with ui.toast, it is a toast wherever the user is (DESIGN.md
  // §7.8). One from elsewhere (the events subscription) may need its schema
  // read first.
  private async event(n: Notification) {
    for (const f of this.heard) f(n);
    let s = this.schemaAt(n.path);
    if (s?.ui?.hidden !== true && this.subs.covers(n.path)) this.store.notify(n);
    if (!s && (await this.ensure(parentPath(n.path), 1))) s = this.schemaAt(n.path);
    const kind = s?.type === 'event' ? toastKind(s.ui?.toast) : undefined;
    if (kind) this.store.toasts.show(n.body === null ? '' : typeof n.body === 'string' ? n.body : stringify(n.body), kind, n.path);
  }

  // What the screen shows: subscriptions follow (DESIGN.md §7.3). `specs`
  // are the main ones (the page, or a view's groups); conditions outside
  // them and the stub of the peer being shown are added.
  // Node-wide actions (ui.placement "node"), for the header's node menu.
  nodeActions(root: string): Leaf[] {
    void this.schemaVersion;
    const s = this.pageSchema(root);
    return s ? nodeActions(s, root) : [];
  }

  show(items: Item[], specs: SubSpec[], at: string) {
    const store = this.store;
    store.visible = visiblePaths({ cards: items.filter((i): i is Section => i.kind === 'section') });
    for (const i of items) store.visible.add(i.path);
    store.charts.clear();
    store.lines.clear();
    // Paths followed though not shown: conditions', option lists'; the
    // header's node menu's too, on every page (its errors are toasts).
    const followed: string[] = [];
    for (const a of this.nodeActions(this.nodeRoot(at))) for (const c of [...(a.visibleWhen ?? []), ...(a.enabledWhen ?? [])]) followed.push(c.path);
    const peers: string[] = [];
    walk(items, (i) => {
      for (const c of [...(i.visibleWhen ?? []), ...(i.enabledWhen ?? [])]) followed.push(c.path);
      if (i.kind === 'leaf') {
        // Bounds that follow another value (ui.bounds), its params' too.
        if (i.bounds) followed.push(i.bounds);
        // The value a choice list's rows must match (ui.optionsWhere).
        if (i.optionsWhere) followed.push(i.optionsWhere.path);
        for (const p of i.params ?? []) if (p.bounds) followed.push(p.bounds);
        // An object's children (nodes under /peers): a stub's change, its
        // online state, comes in the object's value.
        if (i.optionsFrom) {
          const s = this.schemaAt(i.optionsFrom);
          const nodes = s?.type === 'object' ? Object.keys(s.children ?? {}).map((k) => joinPath(i.optionsFrom!, k)) : [];
          followed.push(...(nodes.length ? nodes : [i.optionsFrom]));
        }
        if (i.history) store.charts.set(i.path, i.history);
        if (i.lines) store.lines.set(i.path, i.lines);
      } else if (i.kind === 'link' && i.remote && i.online && !this.schemaAt(i.path)?.tree) {
        const k = i.path + ' ' + this.schemaAt(i.path)?.schema;
        if (!this.asked.has(k)) this.asked.add(k), peers.push(i.path);
      }
    });
    const all = [...specs];
    // A path a spec already brings (within its keys and depth) needs no
    // subscription of its own.
    const watched = (p: string, spec: SubSpec) => {
      if (!isUnder(p, spec.path)) return false;
      const rest = segments(p.slice(spec.path.length));
      if (spec.keys && rest.length && !spec.keys.split(',').includes(rest[0])) return false;
      return spec.depth === undefined || rest.length <= spec.depth;
    };
    const outside = followed.filter((p) => !specs.some((s) => watched(p, s)));
    if (outside.length) {
      const base = commonAncestor(outside.map(parentPath));
      all.push({ path: base, depth: Math.max(...outside.map((p) => segments(p).length - segments(base).length)) });
    }
    // The stubs of the node's remote nodes, for their tabs' online states
    // and labels, and the one of the peer being shown.
    for (const p of new Set(this.nodes().map(parentPath))) all.push({ path: p, depth: 1 });
    const remote = remoteOf(this.root, at);
    if (remote) {
      const name = remote.path.slice(remote.path.lastIndexOf('/') + 1);
      all.push({ path: parentPath(remote.path), keys: name, depth: 1 });
    }
    this.subs.want(all);
    // Peers' labels are in their own root schemas: fetch them, one by one,
    // each once per advertised hash.
    (async () => {
      for (const p of peers) await this.fetchSchema(p, 0);
    })();
  }

  showPage(page: Page) {
    let keys = page.keys;
    let depth = Number.isFinite(page.depth) ? page.depth : undefined;
    // Its links' summaries (ui.summary): the page's subscription reaches them.
    const n = segments(page.path).length;
    const sums: string[] = [];
    walk(page.cards, (i) => i.kind === 'link' && i.summary && isUnder(i.summary, page.path) && sums.push(i.summary));
    if (sums.length) {
      if (keys !== undefined) keys = [...new Set([...keys.split(',').filter(Boolean), ...sums.map((p) => segments(p)[n])])].join(',');
      if (depth !== undefined) depth = Math.max(depth, ...sums.map((p) => segments(p).length - n));
    }
    this.show(page.cards, [{ path: page.path, keys, depth }], page.path);
  }
}

function walk(items: Item[], fn: (i: Item) => void) {
  for (const i of items) {
    fn(i);
    if (i.kind === 'section') walk([...i.items, ...i.advancedItems], fn);
  }
}

export type { Applied, Leaf };
