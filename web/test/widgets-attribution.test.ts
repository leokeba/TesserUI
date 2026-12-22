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
// The case builds with the card's command and compares the per-module bytes
// with the committed fixtures/widgets-attribution.json (the tool's output on
// the fixed map: Log 1,525 B, Table 13,770 B; Timezone.svelte 1,033 B — v3's
// number; the staleness card's "822" was its own reconstruction, 807 + the
// 15-byte `}W([...])` tail, flagged there unreproducible). Reverting
// shiftColumns (chunks.mjs:170) leaves the map stale: the preamble boundaries
// and Timezone's clamp move, and this case fails. backlog:4142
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

    const fixture = JSON.parse(readFileSync(new URL('../../fixtures/widgets-attribution.json', import.meta.url), 'utf8'));
    const pinned = (o: any) => o.modules.map((m: any) => [m.source, m.bytes]);
    expect(pinned(out)).toEqual(pinned(fixture));

    // The card's numbers on the fixed map (v3's run, the fixture's provenance).
    const bytes = Object.fromEntries(out.modules.map((m) => [m.source, m.bytes]));
    expect(bytes['src/widgets/Log.svelte']).toBe(1525);
    expect(bytes['src/widgets/Table.svelte']).toBe(13770);
    expect(bytes['src/widgets/Timezone.svelte']).toBe(1033);
  });
});