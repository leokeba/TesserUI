// "The page shows values": live state and at least one non-empty readout.
// Kept apart from gateway-ui.mjs, which runs its scenarios at top level, so
// the wait can be tested against a fake page (test/gateway-ui.test.ts).
// waitForFunction takes (pageFunction, arg, options): the timeout is the
// options, the third argument — as the second it would be handed to the
// page function and every wait would use Playwright's 30 s default.
export const waitForValues = (page, timeoutMs) =>
  page.waitForFunction(
    () => /Live|Polling/.test(document.querySelector('.state')?.textContent ?? '') &&
      [...document.querySelectorAll('output')].some((o) => (o.textContent ?? '').trim() !== ''),
    undefined,
    { timeout: timeoutMs },
  );
