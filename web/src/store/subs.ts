// Subscriptions (DESIGN.md §7.3): the renderer says what it wants watched,
// this keeps at most 3 subscriptions on the client and polls the rest (or
// everything, over plain HTTP), plus one for the tree's events.

import { lowMemory, reason, type Client, type Reply, type Request } from '../client/types';
import { isUnder, joinPath, segments } from '../model/schema';
import { LINE_SUBS, storageGet, storageSet } from './storage';
import type { Store } from './store.svelte';

export interface SubSpec {
  path: string;
  keys?: string;
  depth?: number;
}

export const MAX_SUBSCRIPTIONS = 3;
export const POLL_MS = 1000;
const RETRY_MS = 5000;
// A poll the node didn't answer waits twice as long each time, up to this.
const MAX_POLL_MS = 30000;
// Values not refreshed for this long, while the node fails to answer, are
// marked stale.
export const STALE_MS = 5000;

// Events from the whole tree, for those that toast wherever the user is
// (DESIGN.md §7.8): a fourth subscription (TesserAPI allows 4 per client),
// without changes, or a streamed GET over HTTP. Firmware that predates `changes` ignores it: the interval
// keeps the tree's changes to one notification a minute there.
export const EVENTS: Request = { op: 'sub', path: '/', changes: false, snapshot: false, interval: 60000 };
// Only those with ui.toast, from TesserAPI v0.3.3 on (37db87d): not every
// log line, while the page's own subscriptions bring its events. A node
// before it refuses the hint (bad_request) and gets EVENTS.
export const TOASTS: Request = { ...EVENTS, events: 'toast' };

interface Active {
  spec: SubSpec;
  mode: 'sub' | 'poll';
  // A failed subscribe (peer offline, timeout) is retried; one the node had
  // no memory for, or refused (its subscription limit), not before `next`,
  // waiting longer each time.
  failed: boolean;
  // Whether the node may hold it: asked for, and not refused. One that
  // timed out may have been taken, and TesserAPI adds a subscription for
  // every sub, even at a path it has: it is given back before it is asked
  // for again, and when it goes.
  taken?: boolean;
  tries: number;
  next: number;
  // Polls: one read at a time, every `wait` ms, not before `due`.
  reading?: boolean;
  wait: number;
  due: number;
  // Too large for a subscription's reply: polled in pieces.
  large?: boolean;
  // The last time its values came.
  ok: number;
}

const keyOf = (s: SubSpec) => `${s.path}|${s.keys ?? ''}|${s.depth ?? ''}`;

export class Subscriptions {
  private active = new Map<string, Active>();
  private pollTimer: ReturnType<typeof setInterval> | undefined;
  private retryTimer: ReturnType<typeof setInterval> | undefined;
  // The events subscription: 'none' once stopped; one that failed is tried
  // again from `eventsAt`; 'shared': another connection to the device holds
  // it (share()).
  private events: 'off' | 'on' | 'failed' | 'none' | 'shared' = 'off';
  // Whether the node takes TOASTS, until it refuses it; and whether the
  // events subscription in place is TOASTS.
  private hints = true;
  private toasts = false;
  private eventsAt = 0;
  // A page hidden for a while gives its subscriptions back (DESIGN.md §7.3):
  // what it wants is kept, and subscribed again when it wakes.
  asleep = false;
  // Paths whose state is too large for a reply: subscribed to without it at once.
  private large = new Set<string>();
  // Names of the children of a path, for reading a too-large page in pieces.
  childNames: (path: string) => string[] = () => [];

  // A node over a line (serial, Bluetooth, a port through the bridge) keeps
  // its subscriptions when the page goes: nothing tells it.
  line = false;

  // Gives back those an earlier page left on the line, which would hold the
  // client's 4 (subscription_limit). They are kept by path, for every line: a
  // node without them ignores it.
  async release() {
    const paths: string[] = JSON.parse(storageGet(LINE_SUBS) ?? '[]');
    await Promise.all(paths.map((path) => this.client().request({ op: 'unsub', path }, 2000)));
    storageSet(LINE_SUBS, null, false);
  }

  // A change nothing here asked for, from a subscription another page left.
  stray(path: string) {
    if (!this.line || [...this.active.values()].some((a) => a.spec.path === path)) return;
    this.client().request({ op: 'unsub', path });
  }

  private sub(r: Request): Promise<Reply> {
    if (this.line) {
      const paths: string[] = JSON.parse(storageGet(LINE_SUBS) ?? '[]');
      if (!paths.includes(r.path)) storageSet(LINE_SUBS, JSON.stringify([...paths, r.path].slice(-32)), false);
    }
    return this.client().request(r);
  }

  constructor(
    private client: () => Client,
    private store: Store,
  ) {}

  // Replaces what is watched. Specs come in screen order: the first ones get
  // the subscriptions when there are more than the budget.
  want(specs: SubSpec[]) {
    const merged = new Map<string, SubSpec>();
    for (const s of specs) {
      // TesserAPI's unsub removes every subscription of a path, so a path is
      // subscribed once: same-path specs merge.
      const old = merged.get(s.path);
      merged.set(s.path, old ? mergeSpecs(old, s) : s);
    }
    const next = [...merged.values()];
    const nextKeys = new Set(next.map(keyOf));
    for (const [k, a] of this.active) {
      if (!nextKeys.has(k)) {
        this.active.delete(k);
        delete this.store.stale[a.spec.path];
        if (this.unsub(a)) {
          // That removed the events subscription too.
          if (a.spec.path === '/' && this.events === 'on') this.events = 'off';
        }
      }
    }
    let subs = [...this.active.values()].filter((a) => a.mode === 'sub').length;
    for (const spec of next) {
      const k = keyOf(spec);
      if (this.active.has(k)) continue;
      const mode = this.client().subscribes && subs < MAX_SUBSCRIPTIONS ? 'sub' : 'poll';
      if (mode === 'sub') subs++;
      const a: Active = { spec, mode, failed: false, tries: 0, next: 0, wait: POLL_MS, due: 0, ok: Date.now() };
      this.active.set(k, a);
      if (this.asleep) continue;
      if (mode === 'sub') this.subscribe(a);
      else this.poll(a);
    }
    // After the page's: they come first within the node's budget.
    if (this.events === 'off' && !this.asleep) this.subscribeEvents();
    else this.widen();
    this.schedule();
  }

  // After a reconnection: the node forgot every subscription.
  // fresh: the node still has them, at a lower level (a line that signed
  // in): replaced.
  renew(fresh = false) {
    if (this.asleep) return;
    let root = false;
    for (const a of this.active.values()) {
      // Reconnected, the node holds none; fresh, subscribe() gives them back.
      a.taken &&= fresh;
      if (a.mode === 'sub') this.subscribe(a);
      else this.poll(a);
      root ||= a.mode === 'sub' && a.spec.path === '/';
    }
    if (this.events === 'none' || this.events === 'shared') return;
    // A page subscription at / was unsubscribed above, and this one with it.
    if (fresh && this.events === 'on' && !root) this.client().request({ op: 'unsub', path: '/' });
    this.subscribeEvents();
  }

  // Overflowed notifications: re-read whatever covers the path.
  reread(path: string) {
    for (const a of this.active.values()) if (isUnder(path, a.spec.path)) this.read(a.spec);
  }

  // A subscription taken at the cap by an events-only one (TesserAPI §11):
  // the node no longer holds it, so poll until a slot frees, then the retry
  // loop subscribes it again, as for a busy refusal. `as` is the ceiling the
  // victim was made at; local specs carry none, so it matches by path only.
  evicted(path: string, as?: string) {
    void as;
    if (this.asleep) return;
    let taken = false;
    for (const a of this.active.values()) {
      if (a.spec.path !== path || a.mode !== 'sub' || a.failed) continue;
      taken = true;
      a.taken = false;
      a.mode = 'poll';
      a.failed = true;
      a.next = Date.now() + RETRY_MS * 2 ** Math.min(a.tries++, 5);
      this.poll(a);
    }
    if (taken) {
      this.schedule();
      this.widen();
    }
  }

  // Whether the page watches `path`: its events are shown there. Or, with
  // `subscribed`, whether a subscription brings them.
  covers(path: string, subscribed = false): boolean {
    for (const { spec, mode, failed } of this.active.values()) {
      if (!isUnder(path, spec.path) || (subscribed && (mode !== 'sub' || failed || this.asleep))) continue;
      const rest = segments(path).slice(segments(spec.path).length);
      if (spec.keys && rest.length && !spec.keys.split(',').includes(rest[0])) continue;
      if (spec.depth === undefined || rest.length <= spec.depth) return true;
    }
    return false;
  }

  // A new node behind the connection (DESIGN.md §7.3): it has none of the
  // subscriptions, and the page asks for its own again.
  forget() {
    this.active.clear();
    this.large.clear();
    this.events = 'off';
    this.hints = true;
    this.store.stale = {};
  }

  // Gives the node back every subscription and the events stream; polls
  // pause already while the page is hidden.
  sleep() {
    if (this.asleep) return;
    for (const a of this.active.values()) this.unsub(a);
    if (this.events === 'on') this.client().request({ op: 'unsub', path: '/' });
    if (this.events === 'on' || this.events === 'failed') this.events = 'off';
    this.asleep = true;
  }

  // In a launcher's workspace, another connection to the same device holds
  // the events subscription and passes its events on (DESIGN.md §9.7.2):
  // this one gives its own back; or takes it again.
  share(shared: boolean) {
    if (shared === (this.events === 'shared') || this.events === 'none') return;
    const on = this.events === 'on';
    this.events = shared ? 'shared' : 'off';
    this.store.noEvents = false;
    if (on && !this.asleep) {
      // That removes the page's subscription at / too: taken again.
      this.client().request({ op: 'unsub', path: '/' });
      for (const a of this.active.values()) if (a.mode === 'sub' && !a.failed && a.spec.path === '/') this.subscribe(a);
    }
    if (!shared && !this.asleep) this.subscribeEvents();
  }

  // Subscribes again: each snapshot brings what changed meanwhile.
  wake() {
    this.asleep = false;
    this.renew();
  }

  stop() {
    const events = this.events;
    this.events = 'none';
    this.want([]);
    if (events === 'on') this.client().request({ op: 'unsub', path: '/' });
    clearInterval(this.pollTimer);
    clearInterval(this.retryTimer);
  }

  // Polls and retries pause while the page is hidden (DESIGN.md §7.3).
  private schedule() {
    const polls = [...this.active.values()].some((a) => a.mode === 'poll');
    if (polls && !this.pollTimer) {
      this.pollTimer = setInterval(() => {
        if (hidden()) return;
        for (const a of this.active.values()) if (a.mode === 'poll' && !a.reading && Date.now() >= a.due) this.poll(a);
      }, POLL_MS);
    } else if (!polls && this.pollTimer) {
      clearInterval(this.pollTimer);
      this.pollTimer = undefined;
    }
    if (!this.retryTimer) {
      this.retryTimer = setInterval(() => {
        if (hidden()) return;
        for (const a of this.active.values()) if (a.failed && Date.now() >= a.next) this.subscribe(a);
        if (this.events === 'failed' && Date.now() >= this.eventsAt) this.subscribeEvents();
      }, RETRY_MS);
    }
  }

  // One read at a time: a node that is busy or slow to answer is asked
  // less often, and its values marked stale after a while.
  private async poll(a: Active) {
    a.reading = true;
    const start = Date.now();
    const fresh = a.large ? !(await this.readInPieces(a.spec)).length : await this.read(a.spec);
    a.reading = false;
    // Pieces of a large page take most of a slow link: a fifth of its time.
    a.wait = fresh ? Math.max(POLL_MS, a.large ? 4 * (Date.now() - start) : 0) : Math.min(a.wait * 2, MAX_POLL_MS);
    a.due = Date.now() + a.wait;
    this.mark(a, fresh);
  }

  private mark(a: Active, fresh: boolean) {
    const now = Date.now();
    if (fresh) a.ok = now;
    if (!this.isCurrent(a)) return;
    if (fresh) delete this.store.stale[a.spec.path];
    else if (now - a.ok > STALE_MS) this.store.stale[a.spec.path] = true;
  }

  // Gives the subscription back if the node may hold it.
  private unsub(a: Active) {
    if (a.taken) this.client().request({ op: 'unsub', path: a.spec.path });
    return a.taken && !(a.taken = false);
  }

  private async subscribe(a: Active) {
    const { path, keys, depth } = a.spec;
    // That of / takes the events' with it: asked for again after this.
    if (this.unsub(a) && path === '/' && this.events === 'on') this.events = 'failed';
    a.taken = true;
    let r: Reply = { status: 'too_large', body: null };
    if (!this.large.has(path)) r = await this.sub({ op: 'sub', path, keys, depth, interval: 100 });
    a.taken = r.status === 'ok' || r.status === 'timeout';
    if (r.status === 'too_large') this.large.add(path);
    if (!this.isCurrent(a)) return;
    // Asleep meanwhile: woken, it subscribes again.
    if (this.asleep) return void this.unsub(a);
    if (r.status === 'too_large') {
      a.taken = true;
      r = await this.sub({ op: 'sub', path, keys, depth, interval: 100, snapshot: false });
      a.taken = r.status === 'ok' || r.status === 'timeout';
      if (!this.isCurrent(a)) return;
      if (r.status === 'ok') {
        a.failed = false;
        a.mode = 'sub';
        // Those that didn't come (a lost message, a busy gateway) are asked
        // for again: no change would bring them.
        let missing = await this.readInPieces(a.spec);
        this.mark(a, !missing.length);
        for (let wait = 500; missing.length && wait <= 16000; wait *= 2) {
          await new Promise((done) => setTimeout(done, wait));
          if (!this.isCurrent(a) || this.asleep || a.failed) return;
          missing = await this.readInPieces(a.spec, missing);
          this.mark(a, !missing.length);
        }
        return;
      }
    }
    if (r.status === 'too_large') {
      // A gateway before TesserAPI's blind subscriptions (§14) asks the peer
      // for the snapshot all the same: polled, in pieces.
      a.mode = 'poll';
      a.failed = false;
      a.large = true;
      this.schedule();
      this.widen();
      return this.poll(a);
    }
    if (r.status === 'ok') {
      a.failed = false;
      a.tries = 0;
      a.mode = 'sub';
      this.store.snapshot(path, r.body, depth, keys);
      this.mark(a, true);
    } else if (r.status === 'not_allowed' || (r.status === 'busy' && !transient(r))) {
      // No subscription to be had here (below a list; the node's limit,
      // which other clients may free: tried again after 5 s, 10 s... 160 s):
      // poll.
      a.mode = 'poll';
      a.failed = r.status === 'busy';
      a.next = Date.now() + RETRY_MS * 2 ** Math.min(a.tries++, 5);
      this.schedule();
      this.widen();
    } else {
      this.mark(a, false);
      a.failed = true;
      if (lowMemory(r)) {
        // A snapshot too large for the node's free memory, such as a peer's
        // whole tree, which its gateway subscribes to: the page is read in
        // pieces, and the subscription tried again after 5, 10, 20, 40 s.
        a.next = Date.now() + RETRY_MS * 2 ** Math.min(a.tries++, 3);
        await this.readInPieces(a.spec);
      } else if (!['timeout', 'disconnected', 'busy'].includes(r.status)) this.store.fail(path, r);
    }
  }

  // Whether the events subscription may keep to toasts: every path the page
  // watches has a subscription of its own, which brings its events. Over
  // HTTP (whose values are polled), or with a path polled, it brings them.
  private toastsOnly() {
    return this.hints && this.client().subscribes && ![...this.active.values()].some((a) => a.mode === 'poll');
  }

  // A path polled since the events subscription was TOASTS: it is taken
  // again for every event. Unsubscribing / takes the page's there too.
  private widen() {
    if (this.events !== 'on' || !this.toasts || this.toastsOnly() || this.asleep) return;
    this.client().request({ op: 'unsub', path: '/' });
    for (const a of this.active.values()) {
      if (a.spec.path !== '/' || a.mode !== 'sub') continue;
      a.taken = false;
      this.subscribe(a);
    }
    this.subscribeEvents();
  }

  // Over HTTP, a stream (HttpClient): the page's values are still polled.
  private async subscribeEvents() {
    this.events = 'on';
    this.toasts = this.toastsOnly();
    let r = await this.sub(this.toasts ? TOASTS : EVENTS);
    if (r.status === 'bad_request' && this.toasts && this.events === 'on') {
      this.hints = this.toasts = false;
      r = await this.sub(EVENTS);
    }
    if (r.status === 'ok') this.store.noEvents = false;
    if (this.events !== 'on' || r.status === 'ok') return;
    // Not to be had (a transport that can't deliver them; firmware without
    // streams): not asked for again on this node. Refused (its streams, held
    // by other pages): again in a minute.
    const passing = ['timeout', 'disconnected'].includes(r.status) || (r.status === 'busy' && transient(r));
    this.events = r.status === 'not_allowed' ? 'none' : 'failed';
    this.eventsAt = Date.now() + (passing ? 0 : 60000);
    this.store.noEvents = r.status === 'busy' && !passing;
  }

  // Whether the values came: whole, or in pieces when too large (not for
  // want of memory: the node is short of it).
  private async read(spec: SubSpec): Promise<boolean> {
    const r = await this.client().request({ op: 'get', path: spec.path, keys: spec.keys, depth: spec.depth });
    if (r.status === 'ok') this.store.snapshot(spec.path, r.body, spec.depth, spec.keys);
    else if (r.status === 'too_large' || lowMemory(r)) return !(await this.readInPieces(spec)).length && !lowMemory(r);
    return r.status === 'ok';
  }

  // One get per child, when the whole page doesn't fit in a response; and per
  // child of a child that doesn't fit either.
  // Returns the names that didn't come.
  private async readInPieces(spec: SubSpec, names = spec.keys ? spec.keys.split(',') : this.childNames(spec.path)): Promise<string[]> {
    const missing: string[] = [];
    for (const name of names) {
      const r = await this.client().request({ op: 'get', path: spec.path, keys: name, depth: spec.depth });
      const path = joinPath(spec.path, name);
      if (r.status === 'ok') this.store.snapshot(spec.path, r.body, spec.depth, name);
      else if (r.status !== 'too_large' || spec.depth === 0 || !this.childNames(path).length || (await this.readInPieces({ path, depth: spec.depth && spec.depth - 1 })).length) missing.push(name);
    }
    return missing;
  }

  private isCurrent(a: Active) {
    return this.active.get(keyOf(a.spec)) === a;
  }
}

const hidden = () => !!globalThis.document?.hidden;

// `busy` for a reason that passes: a peer that can't be reached, too many
// forwarded calls at once, a full queue, not enough memory for the reply.
// Any other `busy` is the node's subscription limit (subscription_limit), or
// a file transfer holding the path.
const transient = (r: Reply) => ['low_memory', 'pending_limit', 'queue_full', 'unreachable'].includes(reason(r));

function mergeSpecs(a: SubSpec, b: SubSpec): SubSpec {
  const keys = a.keys && b.keys ? [...new Set([...a.keys.split(','), ...b.keys.split(',')])].join(',') : undefined;
  const depth = a.depth === undefined || b.depth === undefined ? undefined : Math.max(a.depth, b.depth);
  return { path: a.path, keys, depth };
}

// The deepest path that contains every path given.
export function commonAncestor(paths: string[]): string {
  if (!paths.length) return '/';
  let common = paths[0].split('/').filter(Boolean);
  for (const p of paths.slice(1)) {
    const s = p.split('/').filter(Boolean);
    let i = 0;
    while (i < common.length && i < s.length && common[i] === s[i]) i++;
    common = common.slice(0, i);
  }
  return '/' + common.join('/');
}
