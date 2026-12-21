import type { Page } from '@playwright/test';

// The page is anything with Playwright's waitForFunction: a real Page, or the
// test's fake (test/gateway-ui.test.ts).
export declare function waitForValues(
  page: Pick<Page, 'waitForFunction'>,
  timeoutMs: number,
): ReturnType<Page['waitForFunction']>;
