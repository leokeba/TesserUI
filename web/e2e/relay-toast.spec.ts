import { expect, test, type Route } from '@playwright/test';

// A gateway relaying an action to a peer that never answers: the relay
// gives up with a timeout whose reason is no_answer. The action may have
// run and can't be read back, so Store.call (web/src/store/store.svelte.ts)
// toasts "The action wasn't confirmed" (warn) instead of the raw relay
// error. An action the gateway confirms toasts nothing. Faked over HTTP
// like files.spec.ts's fake API: the schema below offers both actions,
// and the set for the relayed one answers timeout/no_answer.
const schema = {
  type: 'object',
  children: {
    peer: {
      type: 'object',
      children: {
        restart: { type: 'action', ui: { label: 'Restart' } },
        ping: { type: 'action', ui: { label: 'Ping' } },
      },
    },
  },
};

test('a relayed action that isn\'t confirmed toasts, an ok one doesn\'t', async ({ page }) => {
  const cors = { 'Access-Control-Allow-Origin': '*', 'Access-Control-Allow-Methods': 'GET, PUT', 'Access-Control-Allow-Headers': '*', 'Access-Control-Expose-Headers': 'Content-Disposition' };
  await page.route('http://relay.test/api/**', async (route: Route) => {
    const r = route.request();
    const url = new URL(r.url());
    const path = url.pathname.slice('/api'.length);
    if (r.method() === 'OPTIONS') return route.fulfill({ status: 204, headers: cors });
    if (r.method() === 'PUT') {
      // A set over HTTP: a non-OK reply's error becomes the Reply status
      // (client/http.ts), so the gateway's relay timeout is a 504 whose
      // body carries reason no_answer.
      if (path === '/peer/restart') {
        return route.fulfill({
          status: 504, headers: cors, contentType: 'application/json',
          body: JSON.stringify({ error: 'timeout', reason: 'no_answer', path, message: "the remote node didn't answer" }),
        });
      }
      return route.fulfill({ headers: cors, contentType: 'application/json', body: 'null' });
    }
    const view = url.searchParams.get('view');
    let body: unknown = view === 'hash' ? 'h1' : view === 'schema' ? schema : {};
    for (const name of path.split('/').filter(Boolean)) {
      body = view === 'schema' ? (body as typeof schema).children[name as 'peer'] : (body as Record<string, unknown>)[name];
    }
    return route.fulfill({ headers: cors, contentType: 'application/json', body: JSON.stringify(body) });
  });
  await page.goto('/?api=http://relay.test/api&ws=#/peer');

  // For contrast first: a confirmed action toasts nothing.
  await page.getByRole('button', { name: 'Ping' }).click();
  await expect(page.locator('.toast')).toHaveCount(0);

  // The relayed action never answers: the warn toast, not the raw relay error.
  await page.getByRole('button', { name: 'Restart' }).click();
  await expect(page.locator('.toast[data-kind=warn]')).toHaveText(/The action wasn't confirmed/, { timeout: 5000 });
});
