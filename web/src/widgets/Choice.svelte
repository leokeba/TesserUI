<script lang="ts">
  import { getContext } from 'svelte';
  import { DRAFT, reader, useSession, type Draft } from '../shared.svelte';
  import type { WidgetProps } from './types';
  import { choiceLabel, rowMatches } from '../model/model';
  let { leaf, value, set, disabled, id }: WidgetProps = $props();
  const session = useSession();
  const draft = getContext<Draft | undefined>(DRAFT);
  // ui.optionsWhere compares with what the form holds now (its draft first).
  const get = reader(session.store, draft);
  // ui.options: the fixed choices, then the keyed list's current keys, or
  // the object's children: the nodes under /peers, offline ones marked, by
  // name or by a field of their schemas (ui.optionsValue: "id").
  const options = $derived.by(() => {
    const fixed = leaf.options ?? [];
    if (!leaf.optionsFrom) return fixed;
    void session.schemaVersion;
    const s = session.schemaAt(leaf.optionsFrom);
    const list = session.store.get(leaf.optionsFrom);
    const where = leaf.optionsWhere;
    const want = where ? get(where.path) : undefined;
    const more =
      s?.type === 'object'
        ? Object.entries(s.children ?? {}).flatMap(([k, c]) => {
            const v = leaf.optionsValue ? (c as unknown as Record<string, unknown>)[leaf.optionsValue] : k;
            return typeof v === 'string' ? [{ value: v, label: (c.tree?.label ?? c.label ?? k) + (c.online === false ? ` (${session.t('offline')})` : '') }] : [];
          })
        : Array.isArray(list) && s?.key
          ? list.flatMap((e) => {
              const k = e?.[s.key!];
              return typeof k === 'string' && rowMatches(e, where, want) ? [{ value: k, label: choiceLabel(k, e, leaf.optionsLabel ?? [], s.items) }] : [];
            })
          : [];
    return [...fixed, ...more.filter((m) => !fixed.some((o) => o.value === m.value))];
  });
</script>

{#if leaf.widget === 'segmented'}
  <div class="seg" role="radiogroup" aria-label={leaf.label} {id}>
    {#each options as o (o.value)}
      <button type="button" role="radio" aria-checked={value === o.value} {disabled} onclick={() => value !== o.value && set(o.value)}>
        {o.label}
      </button>
    {/each}
  </div>
{:else if leaf.widget === 'radio'}
  <div class="radio" role="radiogroup" aria-label={leaf.label} {id}>
    {#each options as o (o.value)}
      <label><input type="radio" name={leaf.path} checked={value === o.value} {disabled} onchange={() => set(o.value)} />{o.label}</label>
    {/each}
  </div>
{:else}
  <select {id} {disabled} onchange={(e) => set(e.currentTarget.value)}>
    <!-- A stored value that is no choice (yet): a node not mounted. -->
    {#if !options.some((o) => o.value === value)}<option value="" selected disabled>{value ?? ''}{leaf.optionsFrom && value ? ` (${session.t('not found')})` : ''}</option>{/if}
    {#each options as o (o.value)}<option value={o.value} selected={value === o.value}>{o.label}</option>{/each}
  </select>
{/if}

<style>
  .seg {
    display: inline-flex;
    flex-wrap: wrap;
    border: 1px solid var(--border);
    border-radius: calc(var(--radius) - 4px);
    overflow: hidden;
    max-width: 100%;
  }
  .seg button {
    border: 0;
    border-radius: 0;
    background: var(--surface-2);
    flex: 1 0 auto;
    padding: 0 10px;
  }
  .seg button + button {
    border-left: 1px solid var(--border);
  }
  .seg button[aria-checked='true'] {
    background: var(--accent);
    color: var(--on-accent);
  }
  .radio {
    display: flex;
    flex-wrap: wrap;
    gap: 4px 14px;
  }
  .radio label {
    display: flex;
    align-items: center;
    gap: 6px;
    min-height: var(--control);
  }
  select {
    max-width: 100%;
  }
</style>
