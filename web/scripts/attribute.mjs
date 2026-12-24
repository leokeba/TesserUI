// True per-module ranges of the widgets chunk — the 2026-12-14 audit's
// attribute3.mjs, ported. The map is dense inside module bodies; each .svelte
// module opens with an unmapped head (`var X=/* @__PURE__ */ e({default:...})`,
// templates, injected CSS) that source-map-explorer 2.5.3's carry-forward
// attributes to the PREVIOUS module (Log reads 4,610 B, truly 1,525; Table
// 9,950, truly 13,770 — the preambles' holes 20,078..20,857, 21,633..25,467,
// 36,725..36,937 on widgets-CK9sk4bp.js). Here every module owns its head:
// .svelte ranges run wrapper to wrapper, plain TS modules (no head marker)
// run between their neighbours' first mappings, the last to the `export{`.
// zopfli each range (bundle.mjs: numiterations 15).
// Usage: node scripts/attribute.mjs <chunk.js> <chunk.js.map> [out.json]
import { readFileSync, writeFileSync } from 'node:fs';
import { pathToFileURL } from 'node:url';
import { gzipAsync } from '@gfx/zopfli';

const B64 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
function decodeSegment(seg) {
  const out = [];
  let shift = 0;
  let value = 0;
  for (const ch of seg) {
    const digit = B64.indexOf(ch);
    value += (digit & 31) << shift;
    if (digit & 32) shift += 5;
    else {
      out.push(value & 1 ? -(value >> 1) : value >> 1);
      value = 0;
      shift = 0;
    }
  }
  return out;
}

// The mappings as {col, src} segments: col = the generated column, absolute
// per line (the spec resets it at every ';'), src = an index into sources
// (its delta chain runs across lines).
function decodeMappings(mappings) {
  const segs = [];
  let srcIdx = 0;
  for (const line of mappings.split(';')) {
    let genCol = 0;
    if (!line) continue;
    for (const seg of line.split(',')) {
      const f = decodeSegment(seg);
      if (!f.length) continue;
      genCol += f[0];
      if (f.length >= 4) {
        srcIdx += f[1];
        segs.push({ col: genCol, src: srcIdx });
      }
    }
  }
  return segs;
}

// The per-module attribution of a chunk's code + source map. buf is the
// chunk's bytes (for the zopfli sizes); code/map are the same build's.
export async function attribute(code, map, buf) {
  // The head: the chunk's imports plus chunks.mjs's spliced core read
  // (`const{…}=self.__tesserui;` — the shipped chunk's import+const head);
  // the first module's head starts right after it.
  const preamble = /^(?:import\{[^}]*\}from"[^"]*\.js";)*(?:const\{[^}]*\}=self\.__tesserui;)?/.exec(code)[0];
  const importEnd = preamble.length;
  const line0 = code.slice(0, code.indexOf('\n'));
  const exportAt = line0.indexOf('export{');

  const segs = decodeMappings(map.mappings);
  const firstSeg = (src) => segs.find((s) => s.src === src)?.col;

  // .svelte module heads: the wrapper marks each; its `var NAME=` opens the head.
  const heads = [];
  {
    const re = /\/\* @__PURE__ \*\/ [\w$]+\(\{default:/g;
    let m;
    while ((m = re.exec(code))) {
      const headStart = code.lastIndexOf('var ', m.index);
      const between = code.slice(headStart, m.index);
      if (!/^var [\w$]+=$/.test(between)) throw new Error(`attribute: head not clean at ${m.index}: ${JSON.stringify(between)}`);
      const src = segs.find((s) => s.col >= m.index)?.src;
      if (src === undefined) throw new Error(`attribute: no mapping after head at ${m.index}`);
      heads.push({ headStart, src, name: between.slice(4, -1) });
    }
  }
  heads.sort((a, b) => a.headStart - b.headStart);

  // Plain TS modules: densely mapped, no head; their code starts at their first
  // mapping and ends where the next module's code starts.
  const headSrcs = new Set(heads.map((h) => h.src));
  const tsStarts = map.sources
    .map((_s, i) => i)
    .filter((i) => !headSrcs.has(i))
    .map((src) => ({ src, start: firstSeg(src) }))
    .filter((t) => t.start !== undefined);

  // Build the ordered module list: heads and TS modules interleave in the chunk.
  const mods = [];
  const events = [
    ...heads.map((h) => ({ at: h.headStart, kind: 'head', h })),
    ...tsStarts.map((t) => ({ at: t.start, kind: 'ts', t })),
  ].sort((a, b) => a.at - b.at);
  // A TS module ends where the next event starts; a head ends at the next event.
  for (let i = 0; i < events.length; i++) {
    const end = i + 1 < events.length ? events[i + 1].at : exportAt;
    if (events[i].kind === 'head') mods.push({ src: events[i].h.src, start: events[i].at, end });
    else mods.push({ src: events[i].t.src, start: events[i].at, end });
  }
  // The chunk starts with the first module's head right after the imports.
  if (mods[0].start !== importEnd) throw new Error(`attribute: first module starts at ${mods[0].start}, preamble ends ${importEnd}`);
  for (let i = 1; i < mods.length; i++) if (mods[i].start !== mods[i - 1].end) throw new Error(`attribute: gap between modules ${i}`);
  if (mods[mods.length - 1].end !== exportAt) throw new Error('attribute: last module does not end at the export');

  // Byte offsets (UTF-8) and the per-module measurement.
  const unitToByte = new Uint32Array(code.length + 1);
  {
    let b = 0;
    for (let i = 0; i < code.length; i++) {
      unitToByte[i] = b;
      const c = code.codePointAt(i);
      b += c > 0xffff ? 4 : c > 0x7ff ? 3 : c > 0x7f ? 2 : 1;
      if (c > 0xffff) i++;
    }
    unitToByte[code.length] = b;
  }

  // The injected CSS literals.
  const cssBlocks = [];
  {
    const re = /\{hash:`(s[a-z0-9]{4})`,code:`/g;
    let m;
    while ((m = re.exec(code))) {
      const start = m.index;
      let i = re.lastIndex;
      let css = '';
      for (; i < code.length; i++) {
        const c = code[i];
        if (c === '\\') { css += code[i] + code[i + 1]; i++; continue; }
        if (c === '`') break;
        css += c;
      }
      const end = i + 1;
      let decoded = 0;
      for (let k = 0; k < css.length; k++) {
        if (css[k] === '\\') { k++; decoded++; } else decoded++;
      }
      // The literal's own bytes: backticks and {hash:`sXXXX`,code:` excluded.
      const wrapper = '{hash:`'.length + 5 + '`,code:`'.length;
      cssBlocks.push({ hash: m[1], start, end, stored: end - start - wrapper - 1, decoded });
    }
  }

  const srcName = (i) => (map.sources[i] ?? '?').replace(/^(\.\.\/)+/, '');
  const out = {
    totalBytes: buf.length,
    overhead: { imports: importEnd, export: line0.length - exportAt, eol: 1, comment: code.length - line0.length - 1 },
    modules: [],
  };
  for (const mod of mods) {
    const bytes = unitToByte[mod.end] - unitToByte[mod.start];
    const slice = buf.subarray(unitToByte[mod.start], unitToByte[mod.end]);
    const gz = Buffer.from(await gzipAsync(slice, { numiterations: 15 })).length;
    const css = cssBlocks.filter((b) => b.start >= mod.start && b.start < mod.end);
    out.modules.push({
      source: srcName(mod.src),
      src: mod.src,
      start: mod.start,
      end: mod.end,
      bytes,
      gz,
      cssStored: css.reduce((n, b) => n + b.stored, 0),
      cssDecoded: css.reduce((n, b) => n + b.decoded, 0),
      cssHashes: css.map((b) => b.hash),
    });
  }
  out.cssBlocks = cssBlocks.map((b) => ({ hash: b.hash, module: srcName(mods.find((m) => b.start >= m.start && b.start < m.end)?.src ?? -1), stored: b.stored, decoded: b.decoded }));
  return out;
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const [, , jsPath, mapPath, outPath] = process.argv;
  const buf = readFileSync(jsPath);
  const code = buf.toString('utf8');
  const map = JSON.parse(readFileSync(mapPath, 'utf8'));
  const out = await attribute(code, map, buf);
  out.bundle = jsPath.split('/').pop();
  if (outPath) writeFileSync(outPath, JSON.stringify(out, null, 1));
  console.log('module'.padEnd(32), 'B'.padStart(6), 'gz'.padStart(5), 'css'.padStart(5), 'hashes');
  for (const m of out.modules) console.log(m.source.padEnd(32), String(m.bytes).padStart(6), String(m.gz).padStart(5), String(m.cssStored).padStart(5), m.cssHashes.join(','));
  const sum = out.modules.reduce((n, m) => n + m.bytes, 0) + out.overhead.imports + out.overhead.export + out.overhead.eol + out.overhead.comment;
  console.log('sum (bytes)', sum, '+ utf8 extra', buf.length - sum, '= file bytes', buf.length);
  console.log('overhead', out.overhead);
}