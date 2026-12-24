import { describe, expect, it, beforeAll } from 'vitest';
import { execFileSync } from 'node:child_process';
import { readdirSync, readFileSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { attribute } from '../scripts/attribute.mjs';

// The widgets attribution tool (cards widgets-attribution-tool, after
// widgets-chunk-map-staleness/baa97f9): dist/ui/widgets-<hash>.js is the
// lazily loaded widgets chunk (the registry's lazy() group in vite.config.ts)
// and chunks.mjs's generateBundle shifts its source map after the core-import
// splice. source-map-explorer 2.5.3's span model (lib/explore.js:136-180)
// gives each module's unmapped preamble — the bundler's
// `var X=e({default:…})` wrapper + template, holes 20,078..20,857,
// 21,633..25,467 and 36,725..36,937 on widgets-CK9sk4bp.js — to the PREVIOUS
// module: Log reads 4,610 B (truly 1,525), Table 9,950 (truly 13,770), and
// Timezone's clamp moves with the map. scripts/attribute.mjs (the audit's
// attribute3.mjs, ported) gives every module its own head instead: .svelte
// modules run wrapper to wrapper, plain TS modules between their neighbours'
// first mappings, the last to the `export{`.
//
// The case builds with the card's command and checks the attribution's
// invariants rather than pinning per-module bytes: a core-only change moves
// a widget's span without editing the widget, so exact bytes churn for no
// reason (Table 13,770 -> 13,777 on one such change). fixtures/
// widgets-attribution.json keeps the tool's output on the fixed map for
// audits (Log 1,525 B, Table 13,770 B, Timezone.svelte 1,033 B — v3's
// number; the staleness card's "822" was its own reconstruction, 807 + the
// 15-byte `}W([...])` tail, flagged there unreproducible). Reverting
// shiftColumns (chunks.mjs:215) leaves the map stale: a plain module's first
// mapping then points inside its neighbour, so its span is attributed to
// the wrong source (Chart twice, Table short) and the one-span-per-source
// check below fails. backlog:4142
// (widgets-chunk-marginal-gz) consumes this tooling.

const web = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');

describe('widgets-attribution', () => {
  beforeAll(() => {
    // The case must see the map chunks.mjs makes today — that is the stale-map
    // canary — so it builds with the card's command rather than reading a
    // committed dist/ (dist/ is gitignored; the build takes ~1.5 s warm).
    // vitest sets NODE_ENV=test, under which vite's build differs: the core
    // chunk carries an import.meta that linkCore (chunks.mjs:119) rejects in a
    // classic script. Dropping it runs the build exactly like the shell's.
    const env = Object.fromEntries(Object.entries(process.env).filter(([k]) => k !== 'NODE_ENV'));
    execFileSync('npx', ['vite', 'build', '--sourcemap'], { cwd: web, stdio: 'pipe', env });
  }, 60000);

  it('attributes each widgets-chunk module its own span and preamble', async () => {
    const dir = path.join(web, 'dist', 'ui');
    const js = readdirSync(dir).find((f) => /^widgets-.*\.js$/.test(f));
    if (!js) throw new Error(`no widgets chunk in ${dir} — vite build did not run`);
    const buf = readFileSync(path.join(dir, js));
    const map = JSON.parse(readFileSync(path.join(dir, js + '.map'), 'utf8'));
    const out = await attribute(buf.toString('utf8'), map, buf);

    // Every .svelte and .ts source in the map gets exactly one module span,
    // in the map's order. A stale map misattributes a plain module's first
    // mapping, so a source appears twice (and another span is displaced)
    // even though the spans still partition the chunk.
    const sources = map.sources
      .filter((s: string) => /\.(svelte|ts)$/.test(s))
      .map((s: string) => s.replace(/^(\.\.\/)+/, ''));
    expect(out.modules.map((m: any) => m.source)).toEqual(sources);
    // The spans and the overhead account for every byte of the chunk —
    // the sum the CLI prints at attribute.mjs's end.
    const sum = out.modules.reduce((n: number, m: any) => n + m.bytes, 0)
      + out.overhead.imports + out.overhead.export + out.overhead.eol + out.overhead.comment;
    expect(sum).toBe(buf.length);
    // No module is empty: a stale map collapses a span to nothing.
    for (const m of out.modules) expect(m.bytes, m.source).toBeGreaterThan(0);
  });
});