import { describe, expect, it } from 'vitest';
import { waitForValues } from '../scripts/wait-for-values.mjs';

// gateway-ui.mjs's waitForValues (scripts/gateway-ui.mjs:292-297): "the page
// shows values" — live state and at least one non-empty readout. Its callers
// pass timeouts of 30 s to 120 s (scenario d's post-reload wait is 120 s,
// scenario e's 60 s), but Playwright's waitForFunction takes (pageFunction,
// arg, options): the second argument is the value handed to the page function,
// not the options, so passing `{ timeout: timeoutMs }` there leaves every
// wait on Playwright's 30 s default — visible in the bench events as
// "Timeout 30000ms exceeded" and failures spaced exactly 30.03 s apart.
//
// Scenario: a page whose waitForFunction records its arguments and never
// resolves. waitForValues(page, 120000) must pass the predicate as the first
// argument, undefined as the page-function argument, and
// { timeout: 120000 } as the third, the options.

function fakePage(): { page: any; calls: any[][] } {
  const calls: any[][] = [];
  return {
    page: {
      waitForFunction: (...args: any[]) => {
        calls.push(args);
        return Promise.resolve(undefined);
      },
    },
    calls,
  };
}

describe('gateway-ui waitForValues', () => {
  it('passes the timeout as waitForFunction options, not its page-function argument', async () => {
    const { page, calls } = fakePage();
    await waitForValues(page, 120000);

    expect(calls).toHaveLength(1);
    expect(typeof calls[0][0]).toBe('function');
    expect(calls[0][1]).toBeUndefined();
    expect(calls[0][2]).toEqual({ timeout: 120000 });
  });
});
