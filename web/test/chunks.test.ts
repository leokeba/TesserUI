import { describe, expect, it } from 'vitest';
import { classicEntry } from '../scripts/chunks.mjs';

// The chunk machinery (DESIGN §9.4, scripts/chunks.mjs): generateBundle
// turns a chunk's core import into a read of the __tesserui global after
// rolldown has made the chunk's source map, and used to leave that map as it
// was. Every column past the splice was then off by (const length − import
// length) — measured on the widgets chunk (widgets-CK9sk4bp.js): the core
// import (557 B there) becomes a shorter `const{…}=self.__tesserui;` (341 B),
// the map's last column 37,960 ran past the code's 37,854, unmapped bytes read
// 1,049 instead of 833 and source-map-explorer clamped Timezone at 701 instead
// of 917. The fix shifts the chunk map's mappings columns at/after the splice.
//
// Scenario, shaped like the real build (vite.config.ts: ui/[name]-[hash].js):
// the ui.js facade, which only imports the core; the core chunk
// ui/core-abc.js, exporting x; and the widgets chunk ui/widgets-abc.js,
// whose one line imports {x} from the core at columns 0..28 and continues at
// column 29 (`const q=window;`). Its map's second segment maps generated
// column 30 — past the splice — to the module's source. The 29-byte import
// becomes the 25-byte `const{x}=self.__tesserui;`, so that segment must move
// to generated column 26.

// Source map VLQ: base64 digits, five bits a digit, the high bit "another
// digit of this value follows".
const B64 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
const vlq = (value: number) => {
  let v = value < 0 ? (-value << 1) | 1 : value << 1;
  let out = '';
  do {
    let digit = v & 31;
    v >>>= 5;
    if (v) digit |= 32;
    out += B64[digit];
  } while (v);
  return out;
};

// One mappings row's generated columns: each segment's first field is a
// delta from the segment before it.
function decodeColumns(row: string): number[] {
  let col = 0;
  const cols: number[] = [];
  for (const seg of row.split(',')) {
    if (!seg) continue;
    const fields: number[] = [];
    for (let at = 0; at < seg.length; ) {
      let v = 0;
      let shift = 0;
      let digit = 0;
      do {
        digit = B64.indexOf(seg[at++]);
        v += (digit & 31) << shift;
        shift += 5;
      } while (digit & 32);
      fields.push(v & 1 ? -(v >> 1) : v >> 1);
    }
    col += fields[0];
    cols.push(col);
  }
  return cols;
}

function fakeBundle(): Record<string, any> {
  return {
    'ui.js': { type: 'chunk', name: 'ui', code: 'import"./ui/core-abc.js";' },
    'ui/core-abc.js': { type: 'chunk', name: 'core', code: 'const x=1;export{x};' },
    'ui/widgets-abc.js': {
      type: 'chunk',
      name: 'widgets',
      code: 'import{x}from"./core-abc.js";const q=window;',
    },
    'ui/widgets-abc.js.map': {
      type: 'asset',
      source: JSON.stringify({
        version: 3,
        file: 'widgets-abc.js',
        sources: ['../../src/widgets/Log.svelte.ts'],
        names: [],
        // One generated line, two segments: column 0 of the module, then
        // column 30 (deltas from the first segment, which are the values).
        mappings: [
          [0, 0, 0, 0],
          [30, 0, 0, 30],
        ]
          .map((seg) => seg.map(vlq).join(''))
          .join(','),
      }),
    },
  };
}

describe('chunks', () => {
  it('shifts the chunk map past the core import it replaces', () => {
    const bundle = fakeBundle();
    const plugin = classicEntry() as any;
    plugin.generateBundle.call({ emitFile: () => {} }, {}, bundle);

    // What holds today: the code is spliced, the core chunk is consumed.
    expect(bundle['ui/widgets-abc.js'].code).toBe('const{x}=self.__tesserui;const q=window;');
    expect(bundle['ui/core-abc.js']).toBeUndefined();

    // The map moves with the code: the segment at generated column 30, past
    // the 29-byte import that becomes a 25-byte const, lands at column 26, so
    // the map columns stay within the spliced code.
    const map = JSON.parse(bundle['ui/widgets-abc.js.map'].source);
    expect(decodeColumns(map.mappings)).toEqual([0, 26]);
  });
});
