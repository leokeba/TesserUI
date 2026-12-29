import { expect, test, type Page } from '@playwright/test';

// Each WebSocket connection gets a fresh device, so every test starts from
// the demo tree's initial state.
const open = (page: Page, hash = '#/', query = '') => page.goto(`/?api=http://localhost:8091/api${query}${hash}`);
const row = (page: Page, label: string) => page.locator('.row', { has: page.locator(`label span:text-is("${label}")`) });
const card = (page: Page, title: string) => page.locator('fieldset.card', { has: page.locator(`.title:text-is("${title}")`) });
const main = (page: Page) => page.locator('main');
// A value the demo animates, read on its page.
// The temperature is 21.5 + 1.5 sin(t / 20 s): at a peak or a trough its
// readout holds for about 10 s (the shared node's first peak is ~31 s in).
async function live(page: Page) {
  const temperature = row(page, 'Temperature').locator('output');
  const first = await temperature.textContent();
  await expect(temperature).not.toHaveText(first!, { timeout: 12000 });
}

test('renders the tree, live, one page per menu entry', async ({ page }) => {
  await open(page);
  await expect(page.locator('.state')).toHaveText('Live');
  await expect(page.locator('.brand')).toHaveText('TesserUI demo');
  const menu = page.locator('nav.side');
  for (const t of ['Overview', 'Status', 'Lamp', 'Motor', 'Sensors', 'Settings', 'Widget overrides', 'Nodes']) {
    await expect(menu.getByRole('link', { name: t, exact: true })).toBeVisible();
  }
  // The start page: the node's own values, not its objects.
  await expect(row(page, 'Uptime')).toBeVisible();
  await expect(row(page, 'Brightness')).toHaveCount(0);
  await menu.getByRole('link', { name: 'Sensors' }).click();
  await expect(page).toHaveURL(/#\/sensors$/);
  await expect(page.locator('h1')).toHaveText('Sensors');
  await expect(menu.locator('[aria-current=page]')).toHaveText('Sensors');
  await live(page);
  // Nodes lists its peers once open.
  await menu.getByRole('link', { name: 'Nodes' }).click();
  await expect(menu.getByRole('link', { name: 'Porch lamp' })).toBeVisible({ timeout: 10000 });
});

test('writes are read back, and errors roll back', async ({ page }) => {
  await open(page, '#/lamp');
  const lamp = main(page);
  // Power is computed by the device from on and brightness.
  await expect(row(page, 'Power').locator('output')).toHaveText('36 W');
  await row(page, 'On').locator('input[role=switch]').click();
  await expect(row(page, 'Power').locator('output')).toHaveText('0 W');
  await row(page, 'On').locator('input[role=switch]').click();
  const entry = row(page, 'Brightness').locator('input[type=number]');
  await entry.fill('100');
  await entry.press('Enter');
  await expect(row(page, 'Power').locator('output')).toHaveText('20 W');
  await entry.fill('300');
  await entry.press('Enter');
  await expect(lamp.locator('.error')).toHaveText('out of range');
  await expect(entry).toHaveValue('100');
});

test('actions: results, deferred calls, confirmations', async ({ page }) => {
  await open(page, '#/motor');
  const count = row(page, 'Count');
  await page.getByRole('button', { name: 'Count' }).click();
  await expect(page.locator('.action output').first()).toHaveText('→ 1');
  const home = page.getByRole('button', { name: /^Home/ });
  await home.click();
  await expect(home).toBeDisabled();
  await expect(home).toBeEnabled({ timeout: 5000 });
  page.once('dialog', (d) => d.accept());
  const move = row(page, 'Move to');
  await move.locator('input[type=number]').fill('90');
  await move.locator('input[type=number]').press('Enter');
  await move.getByRole('button', { name: 'Run' }).click();
  await expect(row(page, 'Position').locator('output').first()).toHaveText('90 °', { timeout: 5000 });
  void count;
});

test('keep-alives outlast dead-man timers, and stop with the control', async ({ page }) => {
  await open(page, '#/motor');
  // The jog stops unless called within a second: held, it's repeated.
  const jog = page.getByRole('button', { name: 'Jog' });
  const jogging = row(page, 'Jogging').locator('.led');
  const box = (await jog.boundingBox())!;
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down();
  await expect(jogging).toHaveAttribute('aria-label', 'On');
  await page.waitForTimeout(2500);
  await expect(jogging).toHaveAttribute('aria-label', 'On');
  await page.mouse.up();
  await expect(jogging).toHaveAttribute('aria-label', 'Off');

  // The drive falls back to 0 unless rewritten within a second: while it
  // isn't 0 and is on screen, the UI re-sends it.
  const drive = row(page, 'Drive').locator('input[type=number]');
  await drive.fill('0.5');
  await drive.press('Enter');
  await page.waitForTimeout(2500);
  await expect(drive).toHaveValue('0.50');
  // Back to 0 in one click, or by dragging close to the middle (a detent).
  await row(page, 'Drive').getByRole('button', { name: 'Set to 0' }).click();
  await expect(drive).toHaveValue('0.00');
  const slider = row(page, 'Drive').locator('input[type=range]');
  const s = (await slider.boundingBox())!;
  await page.mouse.move(s.x + s.width * 0.8, s.y + s.height / 2);
  await page.mouse.down();
  await page.mouse.move(s.x + s.width * 0.51, s.y + s.height / 2, { steps: 5 });
  await page.mouse.up();
  await expect(drive).toHaveValue('0.00');
  await expect(slider).toHaveValue('0');
  // Keys aren't snapped: the smallest step away from 0 stays.
  await slider.press('ArrowRight');
  await expect(drive).toHaveValue('0.01');
  await slider.press('ArrowLeft');
  await expect(drive).toHaveValue('0.00');
  await drive.fill('0.5');
  await drive.press('Enter');
  // Off screen, the device's timer stops it.
  await page.locator('nav.side').getByRole('link', { name: 'Lamp' }).click();
  await page.waitForTimeout(1600);
  await page.locator('nav.side').getByRole('link', { name: 'Motor' }).click();
  await expect(drive).toHaveValue('0.00');
});

test('events log on their page, and toast wherever the user is', async ({ page }) => {
  // The events subscription asks for those with ui.toast only (TesserAPI
  // v0.3.3): the log's lines and Pressed don't reach a page without them.
  const subs: unknown[] = [];
  const heard: string[] = [];
  page.on('websocket', (ws) => {
    ws.on('framesent', (f) => {
      const m = typeof f.payload === 'string' ? JSON.parse(f.payload) : null;
      if (m?.op === 'sub' && m.path === '/') subs.push(m.events);
    });
    ws.on('framereceived', (f) => {
      const m = typeof f.payload === 'string' ? JSON.parse(f.payload) : null;
      if (m?.op === 'event') heard.push(m.path);
    });
  });
  await open(page, '#/sensors');
  await expect(row(page, 'Pressed').locator('li').first()).toBeVisible({ timeout: 7000 });
  await expect(page.locator('.toast')).toHaveCount(0);
  // Homing ends with a hidden event marked ui.toast, seen from another page.
  await page.locator('nav.side').getByRole('link', { name: 'Motor' }).click();
  await page.getByRole('button', { name: /^Home/ }).click();
  await page.locator('nav.side').getByRole('link', { name: 'Lamp' }).click();
  const toast = page.locator('.toast[data-kind=ok]');
  await expect(toast).toHaveText(/Motor › Homed: at 0°/, { timeout: 5000 });
  await toast.getByRole('link', { name: 'Motor › Homed' }).click();
  await expect(page).toHaveURL(/#\/motor$/);
  await toast.getByRole('button', { name: 'Dismiss' }).click();
  await expect(toast).toHaveCount(0);
  await page.locator('nav.side').getByRole('link', { name: 'Lamp' }).click();
  heard.length = 0;
  await page.waitForTimeout(6500);
  expect(subs).toContain('toast');
  expect(heard).toEqual([]);
});

test('a log shows its lines oldest first, coloured by level, until cleared', async ({ page }) => {
  // The demo's /system/log: an ESP-IDF line every 3 s, the third a warning.
  await open(page, '#/system');
  const lines = page.getByRole('log').locator('div');
  await expect(lines).toHaveCount(3, { timeout: 11000 });
  await expect(lines.nth(0)).toHaveText(/^I \(\d+\) demo: tick$/);
  await expect(lines.nth(2)).toHaveText(/^W \(\d+\) mqtt: can't resolve the broker's name$/);
  await expect(lines.nth(2)).toHaveClass(/\bW\b/);
  // A long line wraps in the box, which stays in its card, with the clear
  // button below it, where it covers no line.
  const box = (await page.getByRole('log').boundingBox())!;
  const clear = (await page.getByRole('button', { name: 'Clear' }).boundingBox())!;
  const sys = (await page.locator('fieldset.card', { has: page.getByRole('log') }).boundingBox())!;
  expect(await page.getByRole('log').evaluate((e) => e.scrollWidth > e.clientWidth)).toBe(false);
  expect(box.x + box.width).toBeLessThanOrEqual(sys.x + sys.width);
  expect(clear.x + clear.width).toBeLessThanOrEqual(box.x + box.width);
  expect(clear.y).toBeGreaterThanOrEqual(box.y + box.height);
  await page.getByRole('button', { name: 'Clear' }).click();
  await expect(page.getByRole('log')).toHaveText('No events yet');
});

test('an error with no place on screen toasts, until a write there succeeds', async ({ page }) => {
  // The reply to the first write of /lamp/on is held, and comes back an
  // error once the page has changed.
  let release: (() => void) | undefined;
  await page.routeWebSocket(/\/ws/, (ws) => {
    const server = ws.connectToServer();
    ws.onMessage((m) => {
      const msg = JSON.parse(String(m));
      if (!release && msg.op === 'set' && msg.path === '/lamp/on') {
        const body = { error: 'invalid_value', path: '/lamp/on', message: 'refused' };
        release = () => ws.send(JSON.stringify({ id: msg.id, status: 'invalid_value', body }));
      } else server.send(m);
    });
  });
  await open(page, '#/lamp');
  await row(page, 'On').locator('input[role=switch]').click();
  await page.locator('nav.side').getByRole('link', { name: 'Sensors' }).click();
  await expect(page.locator('h1')).toHaveText('Sensors');
  release!();
  const toast = page.locator('.toast[data-kind=error]');
  await expect(toast).toHaveText(/Lamp › On: refused/);
  await expect(toast).toHaveAttribute('role', 'alert');
  await toast.getByRole('link', { name: 'On' }).click();
  await expect(page.locator('h1')).toHaveText('Lamp');
  await expect(main(page).locator('.error')).toHaveCount(0);
  await row(page, 'On').locator('input[role=switch]').click();
  await expect(toast).toHaveCount(0);
});

test('conditions and forms', async ({ page }) => {
  await open(page, '#/config');
  const config = main(page);
  await expect(row(page, 'Manual speed')).toBeVisible();
  await config.getByRole('radio', { name: 'auto' }).click();
  await expect(row(page, 'Manual speed')).toHaveCount(0);
  await row(page, 'Enabled').locator('input[role=switch]').click();
  await expect(row(page, 'Threshold').locator('input')).toBeDisabled();

  await open(page, '#/settings');
  const settings = main(page);
  await row(page, 'Ssid').locator('input').fill('field-net');
  await row(page, 'Ssid').locator('input').press('Enter');
  await expect(settings.locator('.form-actions span')).toHaveText('1 modified');
  await settings.getByRole('button', { name: 'Apply' }).click();
  await expect(settings.locator('.form-actions span')).toHaveCount(0);
  await expect(row(page, 'Ssid').locator('input')).toHaveValue('field-net');

  // A field's error goes when it is edited, and with the next submit.
  const ssid = row(page, 'Ssid');
  await ssid.locator('input').fill('');
  await ssid.locator('input').press('Enter');
  await settings.getByRole('button', { name: 'Apply' }).click();
  await expect(ssid.locator('.error')).toHaveText(/a network name/);
  await ssid.locator('input').fill('x');
  await ssid.locator('input').press('Enter');
  await expect(ssid.locator('.error')).toHaveCount(0);
  await ssid.locator('input').fill('');
  await ssid.locator('input').press('Enter');
  await settings.getByRole('button', { name: 'Apply' }).click();
  await expect(ssid.locator('.error')).toHaveCount(1);
  await settings.getByRole('button', { name: 'Reset' }).click();
  await row(page, 'Notes').locator('textarea').fill('Moved.');
  await row(page, 'Notes').locator('textarea').press('Tab');
  await settings.getByRole('button', { name: 'Apply' }).click();
  await expect(settings.locator('.form-actions span')).toHaveCount(0);
  await expect(ssid.locator('.error')).toHaveCount(0);
});

test('a password shows on demand', async ({ page }) => {
  await open(page, '#/settings');
  const password = row(page, 'Password');
  await expect(password.locator('input')).toHaveAttribute('type', 'password');
  await password.getByRole('button', { name: 'Show password' }).click();
  await expect(password.locator('input')).toHaveAttribute('type', 'text');
  await expect(password.getByRole('button', { name: 'Show password' })).toHaveAttribute('aria-pressed', 'true');
});

// Elements edited as forms (ui.form): each element's edits are a draft sent
// as one patch; a new one is a draft too, sent with the list on Save, or
// filled from the scan's rows (ui.suggest). Nothing is written before.
test('a list of forms: drafts, and new elements from suggestions', async ({ page }) => {
  const sent: { path: string; body: unknown }[] = [];
  page.on('websocket', (ws) =>
    ws.on('framesent', (f) => {
      const m = typeof f.payload === 'string' ? JSON.parse(f.payload) : null;
      if (m?.op === 'set' && m.path.startsWith('/system/wifi')) sent.push(m);
    }),
  );
  await open(page, '#/system');
  const wifi = card(page, 'Wi-Fi');
  const items = wifi.locator('.lv .item');
  await expect(items).toHaveCount(1);
  // The scan is the list's, not a button of its own.
  await expect(wifi.getByRole('button', { name: 'Scan' })).toHaveCount(1);

  // A saved element: its conditions follow the draft.
  await items.first().locator('.head').click();
  const detail = wifi.locator('.detail');
  await detail.getByText('Static IP').click();
  await page.getByRole('switch', { name: 'Use a static address' }).click();
  const address = page.getByRole('textbox', { name: 'Address', exact: true });
  await address.fill('192.168.1.80');
  await address.press('Enter');
  expect(sent).toEqual([]);
  await detail.getByRole('button', { name: 'Apply' }).click();
  await expect(detail.locator('.form-actions span')).toHaveCount(0);
  expect(sent).toEqual([expect.objectContaining({ path: '/system/wifi/networks/home', body: { static: { enabled: true, ip: '192.168.1.80' } } })]);
  await items.first().locator('.head').click();

  // A new one: the key field first; Save sends the list with it whole, the
  // others without their unread passwords.
  await wifi.getByRole('button', { name: /^Add/ }).click();
  const draft = wifi.locator('.new');
  await expect(wifi.getByRole('textbox', { name: /^Network/ })).toBeFocused();
  await expect(draft.getByRole('button', { name: 'Save' })).toBeDisabled();
  await wifi.getByRole('textbox', { name: /^Network/ }).fill('office');
  await draft.getByRole('textbox', { name: 'Password', exact: true }).fill('secret1');
  await draft.getByRole('button', { name: 'Save' }).click();
  await expect(items).toHaveCount(2);
  expect(sent.length).toBe(2);
  expect(sent[1].path).toBe('/system/wifi/networks');
  expect((sent[1].body as Record<string, unknown>[]).map((e) => [e.ssid, e.password])).toEqual([
    ['home', undefined],
    ['office', 'secret1'],
  ]);
  await expect(items.nth(1)).toHaveClass(/open/);
  await items.nth(1).locator('.head').click();

  // Suggestions: the scan's rows, the saved one marked; picking one fills
  // its name and asks for its password. Cancel goes back to them.
  await wifi.getByRole('button', { name: 'Scan' }).click();
  const picks = wifi.locator('.pick');
  await expect(picks).toHaveText([/home/, /lab/, /cafe/]);
  await expect(picks.nth(0).locator('.saved')).toBeVisible();
  await expect(picks.nth(1)).toContainText('-60 dBm');
  await picks.nth(2).click();
  await expect(wifi.getByRole('textbox', { name: /^Network/ })).toHaveValue('cafe');
  await draft.getByRole('button', { name: 'Cancel' }).click();
  await picks.nth(1).click();
  await expect(wifi.getByRole('textbox', { name: /^Network/ })).toHaveValue('lab');
  await expect(draft.getByRole('textbox', { name: 'Password', exact: true })).toBeFocused();
  await page.keyboard.type('secret2');
  await draft.getByRole('button', { name: 'Save' }).click();
  await expect(items).toHaveCount(3);
  expect(sent[2]).toMatchObject({ path: '/system/wifi/scan', body: null });
  expect((sent[3].body as Record<string, unknown>[])[2]).toEqual({ ssid: 'lab', password: 'secret2' });
  await expect(picks).toHaveCount(0);
  // A saved one opens.
  await items.nth(2).locator('.head').click();
  await wifi.getByRole('button', { name: 'Scan' }).click();
  await picks.first().click();
  await expect(items.first()).toHaveClass(/open/);
  await expect(draft).toHaveCount(0);
  expect(sent.length).toBe(5);
});

test("a select of a keyed list's keys", async ({ page }) => {
  await open(page, '#/widgets');
  const select = row(page, 'Source').locator('select');
  await expect(select.locator('option')).toHaveText(['Sun', 'Tower', 'Pool']);
  await expect(select).toHaveValue('Tower');
  await select.selectOption('Pool');
  await expect(select).toHaveValue('Pool');
  await expect(row(page, 'Source').locator('.busy')).toHaveCount(0);
});

// ui.options naming an object: its children, here the nodes under /peers,
// an offline one marked.
test('a select of the nodes under /peers', async ({ page }) => {
  await open(page, '#/widgets');
  const select = row(page, 'Node').locator('select');
  await expect(select.locator('option')).toHaveText(['Heliostat', 'kitchen-lamp (offline)', 'Porch lamp']);
  await expect(select).toHaveValue('porch-lamp');
  await select.selectOption('heliostat-3');
  await expect(row(page, 'Node').locator('.busy')).toHaveCount(0);
  await expect(select).toHaveValue('heliostat-3');
});

// ui.optionsValue: the same choice, storing a node's device id (TesserAPI
// 02c3bf4's "id" in a remote stub). The stored id is of a device not mounted.
test('a select of the nodes under /peers, by device id', async ({ page }) => {
  await open(page, '#/widgets');
  const select = row(page, 'Node id').locator('select');
  // Labelled from the peers' roots, which the node tabs read.
  await expect(select.locator('option')).toHaveText(['246f280a0b0c (not found)', 'Heliostat', 'kitchen-lamp (offline)', 'Porch lamp']);
  await select.selectOption('Porch lamp');
  await expect(row(page, 'Node id').locator('.busy')).toHaveCount(0);
  await expect(select).toHaveValue('246f28070809');
  await expect(select.locator('option')).toHaveText(['Heliostat', 'kitchen-lamp (offline)', 'Porch lamp']);
});

// ui.reorder: rows move up and down, the whole array written each time
// and read back.
test('an array whose rows move', async ({ page }) => {
  await open(page, '#/tables');
  const card = (title: string) => page.locator('.card', { has: page.locator('h2', { hasText: title }) });
  const table = card('Transport priority');
  const values = () => table.locator('tbody input').evaluateAll((e) => e.map((i) => (i as HTMLInputElement).value));
  await expect.poll(values).toEqual(['udp', 'nowtp', 'serial']);
  await expect(table.getByRole('button', { name: 'Move row 0 up' })).toBeDisabled();
  await expect(table.getByRole('button', { name: 'Move row 2 down' })).toBeDisabled();
  await table.getByRole('button', { name: 'Move row 0 down' }).click();
  await expect.poll(values).toEqual(['nowtp', 'udp', 'serial']);
  await table.getByRole('button', { name: 'Move row 2 up' }).click();
  await expect.poll(values).toEqual(['nowtp', 'serial', 'udp']);
  // A fixed-length array: no add or remove.
  await expect(table.getByRole('button', { name: /Remove|Add/ })).toHaveCount(0);
  // Other arrays don't move.
  await expect(card('Gains').locator('table')).toBeVisible();
  await expect(card('Gains').getByRole('button', { name: /Move/ })).toHaveCount(0);
});

test('groups load their schema on opening', async ({ page }) => {
  await open(page, '#/config');
  // Network is a collapsed card, Deep a heading, Deeper a group below the
  // page's schema depth: fetched when opened, then shown.
  await page.locator('summary', { hasText: 'Network' }).click();
  await page.locator('summary', { hasText: 'Deeper' }).click();
  await expect(row(page, 'Leaf').locator('input')).toHaveValue('42');
});

test('warnings show while their condition holds', async ({ page }) => {
  await open(page, '#/config');
  await page.locator('summary', { hasText: 'Network' }).click();
  const warning = row(page, 'Static address');
  await expect(warning).toHaveClass(/warning/);
  await expect(warning.locator('output')).toHaveText('Make sure no other device on the network uses this address.');
  await row(page, 'Dhcp').locator('input[role=switch]').click();
  await expect(warning).toHaveCount(0);
});

test('lists are edited element by element', async ({ page }) => {
  await open(page);
  // The start page also has the read-only Networks nearby list.
  const schedule = card(page, 'Schedule');
  const items = schedule.locator('.lv .item');
  await expect(items).toHaveCount(2);
  // An element opens into its own controls; Runs is read-only. Writes leave
  // it out, or the device would refuse them.
  await items.first().locator('.head').click();
  await expect(schedule.locator('.lv .detail output')).toHaveText(['12']);
  await items.first().locator('.head').click();
  await page.getByRole('button', { name: /Add/ }).click();
  await expect(items).toHaveCount(3);
  await page.getByRole('button', { name: 'Remove row 0' }).click();
  await expect(items).toHaveCount(2);
  await items.first().locator('.head').click();
  const label = page.getByRole('textbox', { name: 'Label', exact: true });
  await expect(label).toHaveValue('Evening');
  await label.fill('Dusk');
  await label.press('Enter');
  await page.getByRole('button', { name: /Add/ }).click();
  await expect(items).toHaveCount(3);
  await expect(label).toHaveValue('Dusk');
  await expect(schedule.locator('.lv .error')).toHaveCount(0);
});

test('views come first and combine peers', async ({ page }) => {
  await page.goto('/?api=http://localhost:8091/api');
  await expect(page).toHaveURL(/#\/v\/overview$/);
  await expect(page.getByText('Live values from')).toBeVisible();
  await expect(row(page, 'Porch lamp').locator('input[role=switch]')).toBeVisible({ timeout: 10000 });
  await expect(page.getByText('/peers/kitchen-lamp/lamp/on: offline')).toBeVisible({ timeout: 10000 });
  // The heliostat has no lamp: said on its item, and only there (§7.8).
  await expect(page.getByText('/peers/heliostat-3/lamp/on: unavailable')).toBeVisible();
  await expect(page.locator('.toast')).toHaveCount(0);
  // A wide card spans every column of the grid.
  const width = (sel: string) => page.locator(sel).first().evaluate((e) => e.getBoundingClientRect().width);
  await expect(page.locator('.card.wide h2')).toHaveText('Sequence');
  expect(await width('.card.wide')).toBe(await width('.grid'));
  expect(await width('.grid > .card:not(.wide)')).toBeLessThan((await width('.grid')) / 2);
});

test('peer pages go through the gateway', async ({ page }) => {
  // With the node tabs, a peer's root opens its first menu entry.
  await open(page, '#/peers/heliostat-3');
  await expect(page).toHaveURL(/#\/peers\/heliostat-3\/azimuth$/);
  await expect(page.locator('h1')).toHaveText('Azimuth motor');
  await expect(card(page, 'Control')).toBeVisible();
  await open(page, '#/peers/kitchen-lamp');
  await expect(page.getByText('This node is offline')).toBeVisible();
});

test('HTTP fallback polls', async ({ page }) => {
  await open(page, '#/sensors', '&ws=');
  await expect(page.locator('.state')).toHaveText('Polling');
  await live(page);
});

test('HTTP fallback streams the events', async ({ page }) => {
  await open(page, '#/sensors', '&ws=');
  await expect(page.locator('.state')).toHaveText('Polling');
  await expect(row(page, 'Pressed').locator('li').first()).toBeVisible({ timeout: 7000 });
  await page.locator('nav.side').getByRole('link', { name: 'Motor' }).click();
  await page.getByRole('button', { name: /^Home/ }).click();
  await page.locator('nav.side').getByRole('link', { name: 'Lamp' }).click();
  await expect(page.locator('.toast[data-kind=ok]')).toHaveText(/Motor › Homed: at 0°/, { timeout: 5000 });
});

test('phone width: no horizontal scroll, 44 px controls, the menu in a drawer', async ({ page }) => {
  await page.setViewportSize({ width: 360, height: 780 });
  await open(page, '#/lamp');
  await expect(row(page, 'Brightness')).toBeVisible();
  const menu = page.locator('nav.side');
  await expect(menu).not.toBeInViewport();
  await page.getByRole('button', { name: 'Menu' }).click();
  await expect(menu).toBeInViewport();
  await menu.getByRole('link', { name: 'Motor' }).click();
  await expect(page.locator('h1')).toHaveText('Motor');
  await expect(menu).not.toBeInViewport();
  await open(page, '#/lamp');
  await expect(row(page, 'Brightness')).toBeVisible();
  expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBeLessThanOrEqual(360);
  // The node tabs get a row of their own, below the menu button, the shown
  // node's label and the connection's dot (its text for screen readers);
  // the current tab scrolls into view.
  const tabs = page.locator('nav.tabs');
  const burger = (await page.getByRole('button', { name: 'Menu' }).boundingBox())!;
  expect((await tabs.boundingBox())!.y).toBeGreaterThanOrEqual(burger.y + burger.height - 1);
  await expect(page.locator('header .node')).toHaveText('TesserUI demo');
  await expect(page.locator('.state')).toHaveText('Live');
  expect((await page.locator('.state').boundingBox())!.width).toBeLessThan(20);
  await page.evaluate(() => (location.hash = '#/peers/porch-lamp'));
  await expect(page.locator('header .node')).toHaveText('Porch lamp');
  await expect(tabs.getByRole('link', { name: 'Porch lamp' })).toBeInViewport({ ratio: 0.95 });
  await expect(row(page, 'Brightness')).toBeVisible();
  const small = await page.evaluate(
    () =>
      [...document.querySelectorAll('input:not([type=checkbox]):not([type=radio]):not([type=range]), select, button')].filter(
        (e) => (e as HTMLElement).offsetParent && e.getBoundingClientRect().height < 43.5,
      ).length,
  );
  expect(small).toBe(0);
});

test('an action with fields is a fieldset, its button at the end of the line', async ({ page }) => {
  let sent: unknown;
  page.on('websocket', (ws) =>
    ws.on('framesent', (f) => {
      const m = typeof f.payload === 'string' ? JSON.parse(f.payload) : null;
      if (m?.op === 'set' && m.path === '/widgets/scale') sent = m.body;
    }),
  );
  await open(page, '#/widgets');
  const form = page.locator('fieldset.action-form', { has: page.locator('legend:text-is("Scale")') });
  await expect(form).toBeVisible();
  const field = form.locator('input[type=number]');
  const label = form.locator('label:text-is("Factor")');
  const button = form.getByRole('button', { name: 'Scale' });
  const [f, l, b] = await Promise.all([field, label, button].map((e) => e.boundingBox()));
  // One line: label, field, then the button at its end.
  expect(l!.x + l!.width).toBeLessThanOrEqual(f!.x + 1);
  expect(b!.x).toBeGreaterThanOrEqual(f!.x + f!.width - 1);
  for (const y of [l!.y + l!.height / 2, b!.y + b!.height / 2]) expect(Math.abs(y - (f!.y + f!.height / 2))).toBeLessThan(4);
  await field.fill('3');
  await field.press('Enter');
  await button.click();
  await expect(button).toBeEnabled();
  await expect.poll(() => sent).toEqual({ factor: 3 });
});

test('a range follows another value (ui.bounds)', async ({ page }) => {
  await open(page, '#/lamp');
  const slider = row(page, 'Brightness').locator('input[type=range]');
  // The lamp's ceiling starts at 200: 0..255 scaled to it.
  await expect(slider).toHaveAttribute('max', '200');
  const ceiling = row(page, 'Brightness ceiling').locator('input[type=number]');
  await ceiling.fill('120');
  await ceiling.press('Enter');
  await expect(slider).toHaveAttribute('max', '120');
  await ceiling.fill('255');
  await ceiling.press('Enter');
  await expect(slider).toHaveAttribute('max', '255');
});

test('a slider or a knob that asks (ui.confirm) does once, when let go', async ({ page }) => {
  await open(page, '#/widgets');
  const asked: string[] = [];
  let yes = false;
  page.on('dialog', (d) => (asked.push(d.message()), yes ? d.accept() : d.dismiss()));
  const drag = async (name: string, sel: string) => {
    const el = row(page, name).locator(sel);
    await el.scrollIntoViewIfNeeded();
    const b = (await el.boundingBox())!;
    const y = b.y + b.height / 2;
    await page.mouse.move(b.x + b.width * 0.2, y);
    await page.mouse.down();
    await page.mouse.move(b.x + b.width * 0.5, y - 2, { steps: 4 });
    await page.mouse.move(b.x + b.width * 0.8, y - 2, { steps: 4 });
    await page.waitForTimeout(250); // past the writes' throttle
    expect(asked).toEqual([]);
    await page.mouse.up();
    await expect.poll(() => asked.length).toBe(1);
    await page.waitForTimeout(100);
    return asked.splice(0);
  };
  const blast = row(page, 'Blast').locator('input[type=number]');
  expect(await drag('Blast', 'input[type=range]')).toEqual(['Really set it?']);
  await expect(blast).toHaveValue('0'); // declined: the device's value
  await expect(row(page, 'Blast').locator('input[type=range]')).toHaveValue('0');
  yes = true;
  expect(await drag('Blast', 'input[type=range]')).toEqual(['Really set it?']);
  await expect.poll(async () => Number(await blast.inputValue())).toBeGreaterThan(60);
  const aim = row(page, 'Aim').locator('[role=slider]');
  yes = false;
  expect(await drag('Aim', '[role=slider]')).toEqual(['Really aim?']);
  await expect(aim).toHaveAttribute('aria-valuenow', '0');
  yes = true;
  expect(await drag('Aim', '[role=slider]')).toEqual(['Really aim?']);
  await expect(aim).not.toHaveAttribute('aria-valuenow', '0');
});

test('a range control stays inside its card with a usable slider width', async ({ page }) => {
  await page.setViewportSize({ width: 576, height: 900 });
  await open(page, '#/lamp');
  const brightness = row(page, 'Brightness');
  const range = brightness.locator('.range');
  await range.evaluate((el) => {
    // The demo range has no unit; mirror a motor card's value.
    const unit = document.createElement('span');
    unit.className = 'unit';
    unit.textContent = 'rpm';
    el.querySelector('.value')?.append(unit);
  });
  const layout = async () =>
    range.evaluate((el) => {
      const box = (element: Element) => {
        const { left, right, top, bottom, width } = element.getBoundingClientRect();
        return { left, right, top, bottom, width };
      };
      return {
        slider: box(el.querySelector('input[type=range]')!),
        entry: box(el.querySelector('.entry')!),
        unit: box(el.querySelector('.unit')!),
        label: box(el.parentElement!.parentElement!.querySelector(':scope > label')!),
        card: box(el.closest('fieldset.card')!),
      };
    });
  for (const width of [360, 576, 1024]) {
    await page.setViewportSize({ width, height: 900 });
    const boxes = await layout();
    expect(boxes.slider.width).toBeGreaterThan(150);
    expect(boxes.slider.left).toBeGreaterThanOrEqual(boxes.card.left);
    expect(boxes.slider.right).toBeLessThanOrEqual(boxes.card.right);
    expect(boxes.entry.right).toBeLessThanOrEqual(boxes.unit.left);
    expect(boxes.unit.right).toBeLessThanOrEqual(boxes.card.right);
    expect(boxes.slider.top).toBeGreaterThanOrEqual(boxes.label.bottom);
    const mode = row(page, 'Mode');
    const modeBoxes = await mode.evaluate((el) => {
      const label = el.querySelector(':scope > label')!.getBoundingClientRect();
      const control = el.querySelector('[role=radiogroup]')!.getBoundingClientRect();
      return { label, control };
    });
    if (width <= 360) expect(modeBoxes.control.top).toBeGreaterThanOrEqual(modeBoxes.label.bottom);
    else {
      expect(modeBoxes.control.left).toBeGreaterThan(modeBoxes.label.right);
      expect(modeBoxes.control.top).toBeLessThan(modeBoxes.label.bottom);
    }
  }
  // In a narrow column (an action's field), the value stays beside the
  // slider: no second row under it.
  await page.setViewportSize({ width: 576, height: 900 });
  await range.evaluate((el) => (el.style.width = '180px'));
  const tight = await layout();
  expect(tight.slider.right).toBeLessThanOrEqual(tight.entry.left + 0.5);
  expect(tight.slider.top).toBeLessThan(tight.entry.bottom);
  expect(tight.entry.top).toBeLessThan(tight.slider.bottom);
  await range.evaluate((el) => (el.style.width = ''));
});

// A list the device fills (TesserAPI's ListNode::readOnly()) has no
// "writable" in its schema: its rows show, with nothing to add, remove or
// edit, and their actions still run. Elements with actions open into their
// own controls, since a table has no cell for an action.
test('a read-only list shows its rows, without editing', async ({ page }) => {
  await open(page, '#/networks');
  const list = main(page);
  await expect(list.getByRole('button', { name: /^Add/ })).toHaveCount(0);
  await expect(list.getByRole('button', { name: /Remove row/ })).toHaveCount(0);
  await list.getByRole('button', { name: /^home/ }).click();
  await expect(list.locator('.detail')).toContainText('-48');
  await expect(list.locator('.detail input:not([type=hidden])')).toHaveCount(0);
  await expect(list.locator('.detail').getByRole('button', { name: /join/i })).toBeEnabled();
});

// DESIGN.md §6.5: the node, then its remote nodes, as tabs; each opens that
// node's own menu, views first (the porch lamp's, read through the gateway).
test('nodes as tabs, each with its own menu and views', async ({ page }) => {
  // The node's own page: a launcher always shows its tabs (§9.7.2).
  await page.goto('http://localhost:8091/#/');
  const tabs = page.locator('nav.tabs');
  await expect(tabs.getByRole('link')).toHaveText(['TesserUI demo', 'Heliostat', 'kitchen-lamp', 'Porch lamp'], { timeout: 10000 });
  await expect(tabs.getByRole('link', { name: 'kitchen-lamp' }).locator('.off')).toBeVisible();
  await tabs.getByRole('link', { name: 'Porch lamp' }).click();
  await expect(page).toHaveURL(/#\/peers\/porch-lamp\/_ui\/porch$/);
  await expect(tabs.locator('[aria-current=page]')).toHaveText('Porch lamp');
  const menu = page.locator('nav.side');
  await expect(menu.getByRole('link')).toHaveText(['Porch', 'Lamp', 'Sensors']);
  await expect(row(page, 'Brightness')).toBeVisible();
  await menu.getByRole('link', { name: 'Sensors' }).click();
  await expect(page).toHaveURL(/#\/peers\/porch-lamp\/sensors$/);
  await expect(row(page, 'Temperature')).toBeVisible();
  // Its pages are a node's: no way back above it.
  await expect(page.locator('.back')).toHaveCount(0);
  await tabs.getByRole('link', { name: 'Heliostat' }).click();
  await expect(menu.locator('[aria-current=page]')).toHaveText('Azimuth motor');
  // A tab opens its node's root: the device's status.
  await tabs.getByRole('link', { name: 'TesserUI demo' }).click();
  await expect(menu.locator('[aria-current=page]')).toHaveText('Status');
  await expect(row(page, 'Uptime')).toBeVisible();
  // Off: the device's menu again, its peers under Nodes; remembered.
  await page.locator('nav.side').getByRole('switch', { name: 'Nodes as tabs' }).click();
  await expect(tabs).toHaveCount(0);
  await expect(page.locator('.brand')).toHaveText('TesserUI demo');
  await page.reload();
  await expect(page.locator('.state')).toHaveText('Live');
  await expect(page.locator('nav.side').getByRole('switch', { name: 'Nodes as tabs' })).not.toBeChecked();
  await expect(tabs).toHaveCount(0);
});

// DESIGN.md §6.6: while on, a write on one node goes to every other tab's
// node at the same path, each tab marked with its result.
test('apply to all: writes reach every node, each result on its tab', async ({ page }) => {
  await open(page, '#/lamp');
  const tabs = page.locator('nav.tabs');
  await expect(tabs.getByRole('link', { name: 'Porch lamp' })).toBeVisible({ timeout: 10000 });
  await page.getByRole('button', { name: 'Apply to all' }).click();
  await expect(page.getByRole('button', { name: 'Apply to all' })).toHaveAttribute('aria-pressed', 'true');
  const entry = row(page, 'Brightness').locator('input[type=number]');
  await entry.fill('100');
  await entry.press('Enter');
  await expect(row(page, 'Power').locator('output')).toHaveText('20 W');
  const mark = (tab: string) => tabs.getByRole('link', { name: tab }).locator('.mark');
  await expect(mark('Porch lamp')).toHaveClass(/done/);
  await expect(mark('Heliostat')).toHaveClass(/absent/);
  await expect(mark('kitchen-lamp')).toHaveCount(0);
  // The offline node didn't get it: one toast says so.
  await expect(page.locator('.toast[data-kind=warn]')).toHaveText(/Lamp › Brightness: Applied to 1 of 3 other nodes\. kitchen-lamp: offline/);
  // The porch lamp has it, and a write there comes back to the device.
  await tabs.getByRole('link', { name: 'Porch lamp' }).click();
  await expect(row(page, 'Brightness').locator('input[type=number]')).toHaveValue('100');
  await row(page, 'On').locator('input[role=switch]').click();
  await expect(mark('TesserUI demo')).toHaveClass(/done/);
  await tabs.getByRole('link', { name: 'TesserUI demo' }).click();
  await expect(page.locator('nav.side [aria-current=page]')).toHaveText('Status');
  await page.locator('nav.side').getByRole('link', { name: 'Lamp' }).click();
  await expect(row(page, 'Power').locator('output')).toHaveText('0 W');
  // Off: writes stay on their node, and the marks go.
  await page.getByRole('button', { name: 'Apply to all' }).click();
  await expect(tabs.locator('.mark')).toHaveCount(0);
});

// DESIGN.md §9.4: the node's own page loads ui.js alone, and the chunk of
// the widgets few pages use once a page draws one, from beside ui.js.
test('widgets few pages use come from a chunk, loaded on demand', async ({ page }) => {
  const chunks: { path: string; status: number; cache?: string }[] = [];
  page.on('response', (r) => {
    const path = new URL(r.url()).pathname;
    if (path.startsWith('/ui/')) chunks.push({ path, status: r.status(), cache: r.headers()['cache-control'] });
  });
  // Settings: a form of fields every page has (the device's root has lists).
  await page.goto('http://localhost:8091/#/settings');
  await expect(page.locator('.state')).toHaveText('Live');
  await expect(row(page, 'Notes')).toBeVisible();
  expect(chunks).toEqual([]);
  await page.goto('http://localhost:8091/#/lamp');
  await expect(row(page, 'Power').getByRole('meter')).toBeVisible();
  // With Rolldown's helper, which the file browser's and the editor's
  // chunks share.
  const chunk = (name: string) => ({ path: expect.stringMatching(new RegExp(`^/ui/${name}-[\\w-]+\\.js$`)), status: 200, cache: expect.stringContaining('immutable') });
  expect(chunks).toEqual([chunk('widgets'), chunk('rolldown-runtime')]);
  // The others are in it already.
  await page.locator('nav.side').getByRole('link', { name: 'Motor', exact: true }).click();
  await expect(row(page, 'Speed').getByRole('slider')).toBeVisible();
  await expect(row(page, 'Position').getByRole('img')).toBeVisible();
  expect(chunks).toHaveLength(2);
  // The file browser comes from a chunk of its own.
  await page.locator('nav.side').getByRole('link', { name: 'Files', exact: true }).click();
  await expect(page.locator('.files .row').first()).toBeVisible();
  expect(chunks.slice(2)).toEqual([chunk('files')]);
});

// DESIGN.md §9.4: the chunk may be gone after an update: the page reloads
// once, and then it's a readout.
test('a widget whose chunk fails to load shows as a readout, after one reload', async ({ page }) => {
  await page.route('**/ui/*.js', (r) => r.abort());
  let loads = 0;
  page.on('load', () => loads++);
  await page.goto('http://localhost:8091/#/lamp');
  await expect.poll(() => loads).toBe(2);
  await expect(row(page, 'Power').locator('output')).toHaveText('36 W');
  await expect(row(page, 'Power').getByRole('meter')).toHaveCount(0);
  await page.waitForTimeout(1000);
  expect(loads).toBe(2);
});

// DESIGN.md §9.4: a firmware built without the file browser and the editor
// answers for their chunks with a module that throws: no reload, a readout.
test("a chunk the firmware left out shows as a readout, and doesn't reload", async ({ page }) => {
  await page.route(/\/ui\/(files|editor)-[\w-]+\.js$/, (r) => r.fulfill({ contentType: 'application/javascript', body: 'throw Error("not in this firmware")' }));
  let loads = 0;
  page.on('load', () => loads++);
  await page.goto('http://localhost:8091/#/files');
  await expect(page.locator('main output').first()).toBeVisible();
  await expect(page.locator('.files')).toHaveCount(0);
  // Edit closes again.
  await page.goto('http://localhost:8091/#/system');
  await page.getByRole('button', { name: 'Edit' }).click();
  await expect(page.getByRole('button', { name: 'Edit' })).toBeVisible();
  await page.waitForTimeout(1000);
  expect(loads).toBe(1);
});

// DESIGN.md §6.3: an entry's sub-entries fold and unfold with its chevron,
// on a phone without closing the drawer; ui.group gathers them.
test('menu: sub-entries unfold in place, grouped', async ({ page }) => {
  await page.setViewportSize({ width: 390, height: 844 });
  await open(page, '#/lamp');
  const menu = page.locator('nav.side');
  await page.getByRole('button', { name: 'Menu' }).click();
  await expect(menu.getByRole('link', { name: 'Network' })).toHaveCount(0);
  const fold = menu.getByRole('button', { name: 'Sections of Device info' });
  await expect(fold).toHaveAttribute('aria-expanded', 'false');
  await fold.click();
  await expect(menu).toBeInViewport();
  await expect(fold).toHaveAttribute('aria-expanded', 'true');
  await expect(menu.locator('.group', { hasText: 'Connections' })).toBeVisible();
  await expect(menu.getByRole('link', { name: 'MQTT' })).toBeVisible();
  await menu.getByRole('link', { name: 'Network' }).click();
  await expect(page).toHaveURL(/#\/info\/network$/);
  await expect(menu).not.toBeInViewport();
});

// DESIGN.md §6.3: an object with ui.page and sub-entries is their index.
test('index: a page of links to its sub-entries, grouped', async ({ page }) => {
  await open(page, '#/info');
  await expect(row(page, 'Version')).toBeVisible();
  const index = main(page).locator('fieldset.card', { has: page.locator('.title', { hasText: 'Connections' }) });
  await expect(index.locator('a.link')).toHaveText([/Network/, /MQTT/, /Firmware/, /About/]);
  // Each with its summary (ui.summary), read through the page's subscription.
  await expect(index.getByRole('link', { name: /Network/ })).toContainText('connected');
  await expect(index.getByRole('link', { name: /Firmware/ })).toContainText('1.2.0');
  // The sub-entries' own values are on their pages, not here.
  await expect(row(page, 'Ssid')).toHaveCount(0);
  await index.getByRole('link', { name: /Network/ }).click();
  await expect(page).toHaveURL(/#\/info\/network$/);
  await expect(row(page, 'Ssid')).toBeVisible();
  await page.locator('.back').click();
  await expect(page).toHaveURL(/#\/info$/);
});

// DESIGN.md §6.7: a node-wide action is in the header's node menu on every
// page, with its confirmation.
test('node menu: node-wide actions from any page', async ({ page }) => {
  await open(page, '#/lamp');
  const more = page.getByRole('button', { name: 'Node actions' });
  await more.click();
  const restart = page.locator('.acts').getByRole('button', { name: 'Restart' });
  await expect(restart).toBeVisible();
  let asked = '';
  page.once('dialog', (d) => ((asked = d.message()), d.dismiss()));
  await restart.click();
  expect(asked).toBe('Restart the device?');
  // Tapping outside closes it, and so does another page.
  await page.mouse.click(600, 400);
  await expect(page.locator('.acts')).toHaveCount(0);
  await more.click();
  await page.evaluate(() => (location.hash = '#/motor'));
  await expect(page.locator('.acts')).toHaveCount(0);
});
