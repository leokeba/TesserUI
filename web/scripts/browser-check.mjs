// browser-check: headless Chromium pass over a board's TesserUI web UI.
//
// Scenario: desktop width and 390px, the same checklist at both — load time
// and bytes per chunk (resource timing), console errors, every top-level page
// and all /sys sections opened, a setting changed and reverted, the files
// browser, both editor routes, a peer's tab through the gateway, and the
// refused-upload toast. Screenshots and browser-check-results.json go to the
// out dir; the process exits 0 only with no findings.
//
// Cases, one per commit: desktop-load (load, chunk bytes, console errors),
// pages and /sys walk, setting + files + editor, peer tabs + upload toast,
// mobile pass. Moved from the nightly bench's browser check of the
// 2026-12-14 run, parameterised for reuse.
//
// Usage: node web/scripts/browser-check.mjs [url] [outdir]
//   url     the board's page (default http://192.168.10.10/)
//   outdir  argv[3] or $BROWSER_CHECK_OUT (default ./browser-check);
//           browser-check-results.json and shots/ are written there
//
// Playwright comes from the global install: the script has no repo
// dependencies, so it runs from a clean checkout with plain node.
import { writeFileSync, mkdirSync } from 'node:fs';
import { execSync } from 'node:child_process';

let chromium;
try {
  ({ chromium } = await import('playwright'));
} catch {
  const root = execSync('npm root -g', { encoding: 'utf8' }).trim();
  ({ chromium } = await import(`${root}/playwright/index.mjs`));
}

const URL = process.argv[2] || 'http://192.168.10.10/';
const OUT = process.argv[3] || process.env.BROWSER_CHECK_OUT || 'browser-check';
mkdirSync(`${OUT}/shots`, { recursive: true });

const results = { url: URL, out: OUT, started: new Date().toISOString(), desktop: null, mobile: null, findings: [] };
const note = (s) => { results.findings.push(s); console.log('FINDING:', s); };
const check = (ok, s) => { if (!ok) note(s); return ok; };

// The one console error a clean board produces: the 413 that refuses an
// oversized upload (the upload-toast case). Anything else is a finding.
const expectedError = (m) => /413/.test(m.text);

async function newRun(browser, width, height, tag) {
  const ctx = await browser.newContext({ viewport: { width, height }, deviceScaleFactor: 1 });
  const page = await ctx.newPage();
  const run = { tag, width, height, console: [], requests: [], steps: [], toasts: [] };
  page.on('console', m => run.console.push({ type: m.type(), text: m.text().slice(0, 300) }));
  page.on('pageerror', e => run.console.push({ type: 'pageerror', text: String(e).slice(0, 300) }));
  page.on('requestfailed', r => run.console.push({ type: 'requestfailed', text: `${r.url()} ${r.failure()?.errorText}` }));
  // Every toast that appears, whenever: a MutationObserver on the toast list.
  await page.addInitScript(() => {
    window.__toasts = [];
    const grab = () => {
      for (const li of document.querySelectorAll('ol.toasts li.toast')) {
        const rec = { kind: li.dataset.kind, text: li.innerText.trim(), at: Math.round(performance.now()) };
        if (!window.__toasts.some(t => t.text === rec.text && t.kind === rec.kind)) window.__toasts.push(rec);
      }
    };
    addEventListener('DOMContentLoaded', () => {
      new MutationObserver(grab).observe(document.body, { childList: true, subtree: true });
      grab();
    });
  });
  return { ctx, page, run };
}

async function collectToasts(page, run) {
  run.toasts = await page.evaluate(() => window.__toasts || []);
}

// Performance resource entries: bytes per chunk as the wire saw them.
async function resources(page) {
  return page.evaluate(() => performance.getEntriesByType('resource').map(e => ({
    name: e.name.replace(location.origin, ''), transferSize: e.transferSize,
    encodedBodySize: e.encodedBodySize, decodedBodySize: e.decodedBodySize,
    duration: Math.round(e.duration), start: Math.round(e.startTime),
  })));
}

async function mergeRequests(page, run) {
  const late = await resources(page);
  const seen = new Set(run.requests.map(r => r.name));
  run.requests.push(...late.filter(r => !seen.has(r.name)));
}

async function navTiming(page) {
  return page.evaluate(() => {
    const n = performance.getEntriesByType('navigation')[0];
    return n ? {
      ttfb: Math.round(n.responseStart), domContentLoaded: Math.round(n.domContentLoadedEventEnd),
      loadEventEnd: Math.round(n.loadEventEnd), transferSize: n.transferSize,
      encodedBodySize: n.encodedBodySize, decodedBodySize: n.decodedBodySize,
    } : null;
  });
}

const errCount = run => run.console.filter(m => ['error', 'pageerror', 'requestfailed'].includes(m.type)).length;

async function shot(page, name) {
  await page.screenshot({ path: `${OUT}/shots/${name}.png`, fullPage: true });
}

const settle = (page, ms = 1800) => page.waitForTimeout(ms);

// CASE desktop-load: open the board's page at desktop width (1440x900), wait
// for the app's nav, and measure the load — navigation timing, bytes per
// chunk from resource timing, console errors — into results.desktop.
async function desktopPass(browser) {
  const { ctx, page, run } = await newRun(browser, 1440, 900, 'desktop');
  results.desktop = run; // partial results survive a crash mid-pass
  const t0 = Date.now();
  const resp = await page.goto(URL, { waitUntil: 'load', timeout: 30000 });
  run.httpStatus = resp?.status();
  check(run.httpStatus === 200, `${run.tag}: page loaded with HTTP ${run.httpStatus}`);
  await page.waitForSelector('nav', { timeout: 15000 });
  run.appReadyMs = Date.now() - t0;
  await settle(page, 2500); // WS subscriptions, peer probing
  run.navigation = await navTiming(page);
  check(run.navigation && run.navigation.loadEventEnd > 0, `${run.tag}: no navigation timing entry`);
  run.requests = await resources(page);
  run.steps.push({ step: 'load', appReadyMs: run.appReadyMs, totalMs: Date.now() - t0 });
  await shot(page, 'desktop-01-overview');

  await collectToasts(page, run);
  await mergeRequests(page, run); // the files/editor chunks load late
  run.consoleErrors = run.console.filter(m => ['error', 'pageerror', 'requestfailed'].includes(m.type));
  run.chunkBytes = run.requests.filter(r => r.name.endsWith('.js')).map(r => ({ name: r.name, wire: r.transferSize, gzip: r.encodedBodySize, raw: r.decodedBodySize, ms: r.duration }));

  // The bundle is the thing boards serve: it must have come off the wire.
  const uijs = run.chunkBytes.find(c => c.name.endsWith('/ui.js'));
  check(uijs && uijs.gzip > 0 && uijs.wire > 0, `${run.tag}: ui.js not measured on the wire`);
  for (const e of run.consoleErrors) check(expectedError(e), `${run.tag}: unexpected console ${e.type}: ${e.text}`);
  await ctx.close();
}

const writeResults = () => writeFileSync(`${OUT}/browser-check-results.json`, JSON.stringify(results, null, 2));

const browser = await chromium.launch({ headless: true });
try {
  await desktopPass(browser);
} catch (e) {
  note(`desktop pass crashed: ${String(e).slice(0, 300)}`);
}
results.finished = new Date().toISOString();
writeResults();

// Console summary
for (const r of [results.desktop, results.mobile]) {
  if (!r) continue;
  console.log(`\n== ${r.tag} ${r.width}x${r.height}: status ${r.httpStatus}, appReady ${r.appReadyMs}ms, nav ${JSON.stringify(r.navigation)}`);
  console.log('chunks:');
  for (const c of (r.chunkBytes || [])) console.log(`   ${c.name} gzip=${c.gzip} wire=${c.wire} raw=${c.raw} ${c.ms}ms`);
  console.log('console errors:', (r.consoleErrors || []).length);
  for (const e of (r.consoleErrors || [])) console.log('  ', e.type, e.text);
  console.log('toasts:', JSON.stringify(r.toasts));
}
console.log('\nresults:', `${OUT}/browser-check-results.json`);
console.log('findings:', results.findings.length);
for (const f of results.findings) console.log(' -', f);
process.exit(results.findings.length ? 1 : 0);
