import { expect, test, type Page, type Route } from '@playwright/test';

// A node behind a slow gateway: what the user does before an answer comes
// must not lose anything. Faked over HTTP like files.spec.ts's API, each
// read of values and each write answered when the test says.
interface Schema {
  type: string;
  children?: Record<string, Schema>;
  [k: string]: unknown;
}

const cors = { 'Access-Control-Allow-Origin': '*', 'Access-Control-Allow-Methods': 'GET, PUT', 'Access-Control-Allow-Headers': '*' };

async function node(page: Page, children: Record<string, Schema>, values: Record<string, unknown>) {
  const schema: Schema = { type: 'object', children: { box: { type: 'object', children } } };
  const tree: Record<string, unknown> = { box: values };
  const sets: { path: string; body: unknown }[] = [];
  const api = { sets, writes: Promise.resolve(), reads: Promise.resolve() };
  await page.route('http://slow.test/api/**', async (route: Route) => {
    const r = route.request();
    const url = new URL(r.url());
    const path = url.pathname.slice('/api'.length);
    const reply = (body: unknown) => route.fulfill({ headers: cors, contentType: 'application/json', body: JSON.stringify(body) }).catch(() => {});
    if (r.method() === 'OPTIONS') return route.fulfill({ status: 204, headers: cors });
    if (r.method() === 'PUT') {
      // A file's bytes aren't JSON.
      const body = path.endsWith('/firmware') ? null : JSON.parse(r.postData() ?? 'null');
      sets.push({ path, body });
      await api.writes;
      return reply(body);
    }
    const view = url.searchParams.get('view');
    if (view === 'hash') return reply('h1');
    let at: unknown = view === 'schema' ? schema : tree;
    for (const n of path.split('/').filter(Boolean)) at = view === 'schema' ? (at as Schema).children?.[n] : (at as Record<string, unknown>)?.[n];
    if (view !== 'schema' && path !== '/') await api.reads;
    return reply(at ?? null);
  });
  return api;
}

// A promise and what ends it.
function gate() {
  let open = () => {};
  const shut = new Promise<void>((r) => (open = r));
  return { shut, open };
}

const url = '/?api=http://slow.test/api&ws=#/box';

test('a list and flags are not written before their values are read', async ({ page }) => {
  const api = await node(
    page,
    {
      names: { type: 'array', writable: true, items: { type: 'string', writable: true } },
      days: { type: 'integer', writable: true, ui: { widget: 'flags', labels: 'Mon,Tue,Wed' } },
    },
    { names: ['a', 'b'], days: 5 },
  );
  const reads = gate();
  api.reads = reads.shut;
  await page.goto(url);
  const add = page.getByRole('button', { name: 'Add' });
  const tue = page.getByLabel('Tue');
  await expect(add).toBeVisible();
  await expect(add).toBeDisabled();
  await expect(tue).toBeDisabled();
  reads.open();
  await tue.click();
  await add.click();
  await expect.poll(() => api.sets).toEqual([
    { path: '/box/days', body: 7 },
    { path: '/box/names', body: ['a', 'b', ''] },
  ]);
});

test('a form keeps a field edited while its patch is in flight', async ({ page }) => {
  const api = await node(
    page,
    {
      target: {
        type: 'object',
        ui: { form: true },
        children: { a: { type: 'string', writable: true }, b: { type: 'string', writable: true }, go: { type: 'action' } },
      },
    },
    { target: { a: 'x', b: 'y' } },
  );
  await page.goto(url);
  const a = page.locator('#t_box_target_a');
  const b = page.locator('#t_box_target_b');
  await expect(b).toHaveValue('y');
  await a.fill('new');
  await a.blur();
  const writes = gate();
  api.writes = writes.shut;
  await page.getByRole('button', { name: 'Go', exact: true }).click();
  await expect.poll(() => api.sets.length).toBe(1);
  await b.fill('later');
  await b.blur();
  writes.open();
  await expect(page.getByText('1 modified')).toBeVisible();
  await expect(b).toHaveValue('later');
  await page.getByRole('button', { name: 'Go', exact: true }).click();
  await expect.poll(() => api.sets[1]?.body).toEqual({ b: 'later', go: null });
});

test('a keep-alive waits for the answer of the last one', async ({ page }) => {
  const api = await node(page, { output: { type: 'number', writable: true, min: -1, max: 1, ui: { keepalive: 100 } } }, { output: 0.5 });
  const writes = gate();
  api.writes = writes.shut;
  await page.goto(url);
  await expect.poll(() => api.sets.length).toBe(1);
  await page.waitForTimeout(600);
  expect(api.sets.length).toBe(1);
  writes.open();
  await expect.poll(() => api.sets.length).toBeGreaterThan(3);
});

test('the same file can be uploaded twice', async ({ page }) => {
  const api = await node(page, { firmware: { type: 'file', writable: true, contentType: 'application/octet-stream' } }, {});
  await page.goto(url);
  for (const n of [1, 2]) {
    // As the browser's dialog does: choosing the file the input holds
    // already changes nothing.
    const input = page.locator('input[type=file]');
    await expect(input).toBeAttached();
    expect(await input.evaluate((e: HTMLInputElement) => e.value)).toBe('');
    await input.setInputFiles({ name: 'firmware.bin', mimeType: 'application/octet-stream', buffer: Buffer.from('abc') });
    await page.getByRole('button', { name: 'Upload', exact: true }).click();
    await expect(page.locator('output')).toHaveText(/Uploaded/);
    expect(api.sets.length).toBe(n);
  }
});

test('a web address in a read-only string opens in a new tab, any other scheme is text', async ({ page }) => {
  await node(
    page,
    { login: { type: 'string' }, script: { type: 'string' } },
    { login: 'https://login.example/a/1?x=2', script: 'javascript:alert(1)' },
  );
  await page.goto(url);
  const link = page.locator('output a');
  await expect(link).toHaveCount(1);
  await expect(link).toHaveText('https://login.example/a/1?x=2');
  await expect(link).toHaveAttribute('href', 'https://login.example/a/1?x=2');
  await expect(link).toHaveAttribute('target', '_blank');
  await expect(page.getByText('javascript:alert(1)')).toBeVisible();
});
