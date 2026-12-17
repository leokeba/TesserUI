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

// Every /sys section: the index links to each sub-entry. Shared by both
// widths (the source checklist()'s first block).
async function sysWalk(page, run, pre) {
  await page.goto(URL + '#/sys', { waitUntil: 'load' });
  await settle(page);
  const sections = await page.$$eval('a[href^="#/sys/"]', as =>
    [...new Set(as.map(a => a.getAttribute('href')))].filter(h => h && h !== '#/sys/'));
  run.steps.push({ step: 'sys-index', sections });
  check(sections.length > 0, `${run.tag}: the /sys index links to no sections`);
  for (const [i, href] of sections.entries()) {
    await page.goto(URL + href, { waitUntil: 'load' });
    await settle(page, 1200);
    const h = await page.evaluate(() => document.querySelector('h1, h2, .page-title')?.innerText || document.body.innerText.split('\n')[0]);
    const text = await page.evaluate(() => document.body.innerText);
    run.steps.push({ step: 'sys-section', href, title: h?.slice(0, 60), textLen: text.length, errors: errCount(run) });
    check(text.length > 0, `${run.tag}: /sys section ${href} rendered no text`);
    await shot(page, `${pre}-sys-${String(i + 1).padStart(2, '0')}-${href.split('/').pop()}`);
  }
}

// A setting changed and reverted, the files browser, and both editor routes:
// the source checklist()'s middle block, shared by both widths.
async function settingFilesEditor(page, run, pre) {
  // A setting changed and reverted: the LED page's On switch (the header's
  // "Nodes as tabs" is also a checkbox, hence main's first).
  await page.goto(URL + '#/led', { waitUntil: 'load' });
  await settle(page);
  const ledState = async () => (await page.request.get(URL + 'api/led')).json();
  const before = await ledState();
  const sw = page.locator('main input[type="checkbox"]').first();
  await sw.click();
  await settle(page, 1500);
  const mid = await ledState();
  await shot(page, `${pre}-led-mid`);
  await sw.click(); // revert
  await settle(page, 1500);
  const after = await ledState();
  const reverted = JSON.stringify(before) === JSON.stringify(after);
  run.steps.push({ step: 'setting', before, mid, after, reverted });
  check(reverted, `${run.tag}: LED setting did not revert`);
  check(JSON.stringify(before) !== JSON.stringify(mid), `${run.tag}: LED setting change had no effect on the device`);

  // Files browser: the /sys/files section draws the files widget.
  await page.goto(URL + '#/sys/files', { waitUntil: 'load' });
  await settle(page, 2000);
  const filesText = await page.evaluate(() => document.body.innerText);
  run.steps.push({ step: 'files', textLen: filesText.length, excerpt: filesText.slice(0, 400) });
  await shot(page, `${pre}-files`);
  check(/backups|soak|gwtest/.test(filesText), `${run.tag}: files browser did not list the filesystem entries`);

  // Editor via the files browser: a text file opens in the editor
  // (Files.svelte open(): isText -> go). /backups/before-restore.json is text.
  const folder = page.locator('.files .main .list a.name', { hasText: 'backups' }).first();
  if (await folder.count()) {
    await folder.click();
    await settle(page, 1500);
    const file = page.locator('.files .main .list button.name', { hasText: 'before-restore.json' }).first();
    if (await file.count()) {
      await file.click();
      await settle(page, 2500); // the editor chunk loads, then the file's bytes
      const ed = await page.evaluate(() => {
        const ta = document.querySelector('.editor textarea, textarea');
        return { hasEditor: !!document.querySelector('.editor') || !!ta, value: (ta?.value || '').slice(0, 120) };
      });
      run.steps.push({ step: 'editor-files-route', opened: ed.hasEditor && /@version/i.test(ed.value), textLen: ed.value.length, excerpt: ed.value });
      await shot(page, `${pre}-editor-files`);
      check(ed.hasEditor, `${run.tag}: text file in the files browser did not open the editor`);
      check(/@version/i.test(ed.value), `${run.tag}: editor opened but its text is not the file content`);
      const close = page.locator('.editor button[aria-label="Close"], .editor button[title="Close"]').first();
      if (await close.count()) { await close.click(); await settle(page, 800); }
      else { await page.goBack(); await settle(page, 800); }
    } else {
      run.steps.push({ step: 'editor-files-route', opened: false });
      check(false, `${run.tag}: before-restore.json not listed in /backups`);
    }
  } else {
    run.steps.push({ step: 'editor-files-route', opened: false });
    check(false, `${run.tag}: backups folder not listed in the files browser`);
  }

  // Editor via the backup's Settings file node (JSON, readable+writable).
  await page.goto(URL + '#/sys/backup', { waitUntil: 'load' });
  await settle(page);
  const editBtn = page.locator('button', { hasText: 'Edit' }).first();
  if (await editBtn.count()) {
    await editBtn.click();
    await settle(page, 2000);
    const ed = await page.evaluate(() => {
      const ta = document.querySelector('.editor textarea, textarea');
      return { hasEditor: !!document.querySelector('.editor') || !!ta, value: (ta?.value || '').slice(0, 120) };
    });
    run.steps.push({ step: 'editor-backup', opened: ed.hasEditor && /@version/i.test(ed.value), textLen: ed.value.length });
    await shot(page, `${pre}-editor-backup`);
    check(ed.hasEditor, `${run.tag}: backup page Edit did not open the editor`);
    const close = page.locator('.editor button[aria-label="Close"], .editor button[title="Close"]').first();
    if (await close.count()) { await close.click(); await settle(page, 800); }
  } else {
    run.steps.push({ step: 'editor-backup', opened: false });
    check(false, `${run.tag}: no Edit button on the backup page (editor not reachable there)`);
  }
}

// A peer's tab through the gateway and the refused upload's toast: the
// source checklist()'s last block, shared by both widths.
async function peersToast(page, run, pre) {
  // Toasts: an oversized upload is refused by the device before it is sent
  // (maxSize = the partition total, 393216 B), and the files browser toasts
  // the failure. Nothing is written. The 413 in the console is that refusal.
  await page.goto(URL + '#/sys/files', { waitUntil: 'load' });
  await settle(page, 1500);
  const upInput = page.locator('input[type="file"]').first();
  if (await upInput.count()) {
    await upInput.setInputFiles({ name: 'too-big.bin', mimeType: 'application/octet-stream', buffer: Buffer.alloc(400_000, 7) });
    await page.waitForSelector('ol.toasts li.toast', { timeout: 30000 }).catch(() => {});
    await settle(page, 1500);
    await collectToasts(page, run);
    if (!run.toasts.some(t => t.kind === 'error')) {
      // One slow run refused the upload in over 15 s; give it a second chance.
      await page.waitForSelector('ol.toasts li.toast', { timeout: 15000 }).catch(() => {});
      await settle(page, 1000);
      await collectToasts(page, run);
    }
    await shot(page, `${pre}-toast-upload-refused`);
    run.steps.push({ step: 'toast-oversized-upload', toasts: run.toasts });
    check(run.toasts.some(t => t.kind === 'error'), `${run.tag}: no error toast for an upload the device refuses`);
  } else {
    check(false, `${run.tag}: no file input on the files page`);
  }

  // A peer's tab through the gateway: the node tabs in the header. At 390px
  // the tabs may live in the drawer, so fall back to the route itself.
  const peerTabs = await page.$$eval('nav[aria-label="Nodes"] a', as =>
    as.map(a => ({ text: (a.innerText || '').trim(), href: a.getAttribute('href') })));
  run.steps.push({ step: 'peer-tabs', tabs: peerTabs });
  for (const [i, t] of peerTabs.entries()) {
    if (!t.href || !t.href.includes('/peers/')) continue;
    const tab = page.locator(`nav[aria-label="Nodes"] a[href="${t.href}"]`);
    if (await tab.isVisible().catch(() => false)) await tab.click();
    else await page.goto(URL + t.href, { waitUntil: 'load' });
    await settle(page, 3500); // the gateway relays the peer's schema and values
    const text = await page.evaluate(() => document.body.innerText);
    run.steps.push({ step: 'peer', tab: t.text, href: t.href, textLen: text.length, excerpt: text.slice(0, 300), errors: errCount(run) });
    await shot(page, `${pre}-peer-${i}-${t.href.split('/').pop()}`);
    check(/On|Brightness|LED/i.test(text), `${run.tag}: peer tab ${t.text} showed no device controls`);
  }
}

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

  // CASE pages-sys: every top-level page from the side menu, then every
  // /sys section from the index, recording what each one renders.
  // Top-level pages from the side menu.
  const menuLinks = await page.$$eval('nav.side a', as =>
    as.map(a => ({ text: (a.innerText || '').trim(), href: a.getAttribute('href') })).filter(x => x.href));
  run.steps.push({ step: 'menu', links: menuLinks });
  check(menuLinks.length > 0, `${run.tag}: the side menu lists no pages`);
  for (const [i, l] of menuLinks.entries()) {
    await page.click(`a[href="${l.href}"]`);
    await settle(page);
    const text = await page.evaluate(() => document.body.innerText);
    run.steps.push({ step: 'page', label: l.text, href: l.href, textLen: text.length, errors: errCount(run) });
    check(text.length > 0, `${run.tag}: page ${l.href} rendered no text`);
    await shot(page, `desktop-${String(i + 2).padStart(2, '0')}-${(l.href.replace(/[#/]/g, '') || 'root')}`);
  }

  // The "Sections of System" dropdown.
  await page.goto(URL + '#/sys', { waitUntil: 'load' });
  await settle(page);
  const secBtn = page.locator('button[aria-label="Sections of System"]');
  if (await secBtn.count()) {
    await secBtn.click();
    await settle(page, 600);
    await shot(page, 'desktop-sys-dropdown');
    await page.keyboard.press('Escape');
    await settle(page, 300);
  }

  await sysWalk(page, run, 'desktop');
  await settingFilesEditor(page, run, 'desktop');
  await peersToast(page, run, 'desktop');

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

// CASE mobile: the same pass at 390x844 — the burger drawer, the
// top-level pages at this width, then the shared checklist.
async function mobilePass(browser) {
  const { ctx, page, run } = await newRun(browser, 390, 844, 'mobile');
  results.mobile = run; // partial results survive a crash mid-pass
  const t0 = Date.now();
  const resp = await page.goto(URL, { waitUntil: 'load', timeout: 30000 });
  run.httpStatus = resp?.status();
  check(run.httpStatus === 200, `${run.tag}: page loaded with HTTP ${run.httpStatus}`);
  await page.waitForSelector('nav', { timeout: 15000 });
  run.appReadyMs = Date.now() - t0;
  await settle(page, 2500);
  run.navigation = await navTiming(page);
  check(run.navigation && run.navigation.loadEventEnd > 0, `${run.tag}: no navigation timing entry`);
  run.requests = await resources(page);
  run.steps.push({ step: 'load', appReadyMs: run.appReadyMs, totalMs: Date.now() - t0 });
  await shot(page, 'mobile-01-overview');

  // The burger menu at this width. The side nav only exists while the drawer
  // is open, so read its links here; the scrim click is flaky in headless (the
  // panel covers it at 390px), so a reload closes the drawer instead.
  let menuLinks = [];
  const burger = page.locator('button[aria-label="Menu"]').first();
  if (await burger.count()) {
    await burger.click();
    await settle(page, 800);
    const drawerOpen = await page.locator('div.scrim.drawer, .drawer').count();
    run.steps.push({ step: 'menu-drawer', drawerOpen: drawerOpen > 0 });
    check(drawerOpen > 0, 'Mobile: the burger opened no drawer');
    menuLinks = await page.$$eval('nav.side a', as =>
      as.map(a => ({ text: (a.innerText || '').trim(), href: a.getAttribute('href') })).filter(x => x.href));
    await shot(page, 'mobile-02-menu');
    await page.reload({ waitUntil: 'load' }); // a hash goto would keep the drawer open
    await settle(page, 1500);
  } else {
    check(false, 'Mobile: no burger menu button');
  }
  run.steps.push({ step: 'menu', links: menuLinks });

  // The top-level pages at this width (the routes are what the layout has to
  // survive; the drawer itself was checked above).
  for (const [i, l] of menuLinks.entries()) {
    await page.goto(URL + l.href, { waitUntil: 'load' });
    await settle(page, 1200);
    const text = await page.evaluate(() => document.body.innerText);
    run.steps.push({ step: 'page', label: l.text, href: l.href, textLen: text.length, errors: errCount(run) });
    check(text.length > 0, `${run.tag}: page ${l.href} rendered no text`);
    await shot(page, `mobile-1${i}-${(l.href.replace(/[#/]/g, '') || 'root')}`);
  }

  await sysWalk(page, run, 'mobile');
  await settingFilesEditor(page, run, 'mobile');
  await peersToast(page, run, 'mobile');

  await collectToasts(page, run);
  await mergeRequests(page, run);
  run.consoleErrors = run.console.filter(m => ['error', 'pageerror', 'requestfailed'].includes(m.type));
  run.chunkBytes = run.requests.filter(r => r.name.endsWith('.js')).map(r => ({ name: r.name, wire: r.transferSize, gzip: r.encodedBodySize, raw: r.decodedBodySize, ms: r.duration }));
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
writeResults(); // partial results survive a crash in the mobile pass
try {
  await mobilePass(browser);
} catch (e) {
  note(`mobile pass crashed: ${String(e).slice(0, 300)}`);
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
