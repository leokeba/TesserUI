// A gateway's tabs (DESIGN.md §6.5): the remote nodes' labels are in their
// own root schemas, and their views at their /_ui: each read once, a label
// once per advertised hash.

import type { Session } from './session.svelte';

// `home` is the node whose tab is shown, as a getter: the derived route can
// move while a read is in flight. Capture it here so the /_ui read and its
// views stay with the node whose key is in `asked`, the session's: signing in,
// or a node read again, forgets both.
export async function askTabs(session: Session, home: () => string, ui: string, want: string[]) {
  const node = home();
  const { asked } = session;
  for (const p of want) {
    const key = p === ui ? p : p + ' ' + session.schemaAt(p)?.schema;
    if (asked.has(key)) continue;
    asked.add(key);
    if (p !== ui) await session.fetchSchema(p, 0);
    else if (await session.ensure(node, 1)) {
      await session.loadViews(node);
      if (!session.views[node]) asked.delete(key);
    }
    // Offline: no views until it's back (asked again then).
    else (session.views[node] = []), asked.delete(key);
  }
}
