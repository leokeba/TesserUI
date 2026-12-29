<script lang="ts" module>
  // Module scripts, each loaded once per page: resolves false on error.
  const scripts = new Map<string, Promise<boolean>>();
  function load(url: string): Promise<boolean> {
    let p = scripts.get(url);
    if (!p) {
      p = new Promise((done) => {
        const s = document.createElement('script');
        s.type = 'module';
        s.src = url;
        s.onload = () => done(true);
        s.onerror = () => done(false);
        document.head.append(s);
      });
      scripts.set(url, p);
    }
    return p;
  }
</script>

<script lang="ts">
  // A custom element (DESIGN.md §9.8): the node's value and schema go in as
  // properties, writes and calls come back through its `tesser` handle. If
  // it never gets defined, the inferred widget stands in.
  import { parse, stringify } from '../client/json';
  import { errorBody, type Reply } from '../client/types';
  import { buildLeaf, toastKind } from '../model/model';
  import { parentPath } from '../model/schema';
  import { useSession } from '../shared.svelte';
  import JsonView from './JsonView.svelte';
  import { widgetOf } from './registry.svelte';
  import { claim, disown, nodeScript } from './script';
  import { transfer } from './transfer';
  import type { WidgetProps } from './types';

  let { leaf, value, set, disabled, id }: WidgetProps = $props();
  const session = useSession();
  const store = session.store;

  type Custom = HTMLElement & Record<string, unknown>;
  let host: HTMLDivElement | undefined = $state();
  let el: Custom | undefined = $state();
  let failed = $state(false);
  // Another node's version of the element is defined (claim()).
  let refused = $state(false);

  const copy = (v: unknown) => (v === undefined ? undefined : parse(stringify(v)));
  // Paths: relative to the node, or absolute within the node's tree.
  const abs = (p?: string) => {
    if (!p) return leaf.path;
    if (!p.startsWith('/')) return `${leaf.path}/${p}`;
    const root = session.nodeRoot(leaf.path);
    return root === '/' ? p : root + p;
  };
  const ok = (r: Reply) => {
    if (r.status !== 'ok') throw errorBody(r);
    return r.body;
  };
  const file = async (p?: string, body: File | null = null, progress = (_: number) => {}) => ok(await transfer(session, abs(p), body, progress));
  const handle = {
    get node() {
      return [...session.cacheNode(), session.nodeRoot(leaf.path)].join(' ');
    },
    get path() {
      return leaf.path;
    },
    get: (p?: string) => copy(store.get(abs(p))),
    set(p: string | undefined, v: unknown, drag = false) {
      const a = abs(p);
      if (a === leaf.path) set(v, drag);
      else if (drag) store.writeSoon(a, v);
      else store.write(a, v);
    },
    async call(p: string | undefined, arg?: unknown) {
      return ok(await store.call(abs(p), arg));
    },
    // A file node's content, over whatever carries it: a File named by the
    // node; and one sent, with the text of the node's reply.
    download: (p?: string, progress?: (f: number) => void) => file(p, null, progress),
    upload: file,
    toast: (text: string, kind?: string) => store.toasts.show(String(text), toastKind(kind) ?? 'info'),
  };

  // svelte-ignore state_referenced_locally
  const tag = leaf.widget;
  // The page's scripts resolve against the page; a node's (ui.script)
  // against the node, i.e. its API's URL, and a path from its root against
  // the folder above its API: the node's root, also behind the bridge's
  // proxy (/n/<host>/api, DESIGN.md §9.8). Only paths on the node: a URL
  // elsewhere is refused, like a script that fails to load; so is any, in a
  // launcher, of a node the user neither added nor opened.
  // svelte-ignore state_referenced_locally
  const urls = [...(session.config.scripts ?? []).map((u) => new URL(u, location.href).href)];
  // svelte-ignore state_referenced_locally
  const script = leaf.script;
  const own = script && session.nodeScripts && nodeScript(script, session.apiUrl());
  if (script && !own) console.error(`<${tag}>: ui.script refused:`, script), (failed = !customElements.get(tag));
  for (const url of urls) load(url).then((ok) => ok || customElements.get(tag) || (failed = true));
  if (own) {
    claim(tag, own).then((mine) => {
      if (!mine) return console.error(`<${tag}>: another node's version is defined; not`, own), (refused = failed = true);
      load(own).then((ok) => ok || (disown(tag, own), customElements.get(tag) || (failed = true)));
    });
  }
  const timer = setTimeout(() => (failed = refused || !customElements.get(tag)), 8000);
  customElements.whenDefined(tag).then(() => {
    clearTimeout(timer);
    if (refused) return;
    try {
      const e = document.createElement(tag) as Custom;
      e.tesser = handle;
      e.schema = leaf.schema;
      e.label = leaf.label;
      el = e;
      failed = false;
    } catch (err) {
      // A broken element: the inferred widget instead.
      console.error(`<${tag}>:`, err);
      failed = true;
    }
  });
  $effect(() => () => clearTimeout(timer));
  $effect(() => {
    if (host && el && el.parentNode !== host) host.append(el);
  });
  $effect(() => {
    if (el) el.value = copy(value);
  });
  $effect(() => {
    if (!el) return;
    el.disabled = disabled;
    el.error = store.errors[leaf.path] ?? null;
  });

  // The inferred widget, without the custom one.
  const fallback = $derived(
    failed && leaf.type !== 'object'
      ? { ...buildLeaf(leaf.name, leaf.path, { ...leaf.schema, ui: { ...leaf.schema.ui, widget: '' } }, parentPath(leaf.path)), access: leaf.access }
      : null,
  );
  const Fallback = $derived(fallback ? widgetOf(fallback).component : null);
</script>

{#if failed}
  {#if fallback && Fallback}
    <Fallback leaf={fallback} {value} {set} {disabled} {id} />
  {:else}
    <JsonView leaf={{ ...leaf, widget: 'json', editable: false }} {value} {set} {disabled} {id} />
  {/if}
  {#if refused}<p class="note">{session.t('Another node’s <{tag}> is in use on this page: reload this page to see this node’s own.', { tag })}</p>{/if}
{:else}
  <div class="element" bind:this={host}></div>
{/if}

<style>
  .note {
    margin: 0.25rem 0 0;
    color: var(--muted);
    font-size: 0.85em;
  }
  .element {
    min-width: 0;
    width: 100%;
  }
</style>
