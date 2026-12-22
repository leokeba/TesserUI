import { mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { describe, expect, it } from 'vitest';
import { waitForValues } from '../scripts/wait-for-values.mjs';
import { boardIp, boardIpByMac, loadBenchBoards } from '../scripts/bench-boards.mjs';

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

// gateway-ui.mjs's bench board IPs (scripts/gateway-ui.mjs:52-54): the
// sampler polls http://${IP}/api/sys/status for all three boards. D2_IP
// still hardcodes devkit-2's old address, 192.168.10.28, while the bench's
// boards file (tk_boards.json, 2026-12-21) lists it at 192.168.10.6, so
// every sample of the 2026-12-21 run2c lost its devkit-2 row to
// d2={"error":"fetch failed"}. C_IP and D_IP are stale the same way.
// boardIp must take the address from the parsed boards file, not a constant.
//
// Scenario: a boards file (the tk_boards/hil_boards format: a `boards`
// array of { name, url }) listing devkit-2 at http://192.168.10.6.
// boardIp(boards, 'devkit-2') must return '192.168.10.6'.
describe('gateway-ui bench boards', () => {
  it('reads devkit-2\'s current IP from the boards file, not the stale constant', () => {
    const boards = {
      boards: [
        { name: 'gledopto-c', url: 'http://192.168.10.10' },
        { name: 'devkit-2', url: 'http://192.168.10.6' },
        { name: 'gledopto-d', url: 'http://192.168.10.25' },
      ],
    };
    expect(boardIp(boards, 'devkit-2')).toBe('192.168.10.6');
  });

  // A boards file need not use gateway-ui's labels: the hil_boards example
  // calls the boards DEVKIT-V3 / Gledopto, not gledopto-c / devkit-2.
  // gateway-ui already knows each board's MAC (scripts/gateway-ui.mjs
  // C_MAC/D2_MAC/D_MAC), so when the name does not match, the address
  // must be found by MAC instead of giving up (and dying).
  //
  // Scenario: a boards file naming devkit-2 "DEVKIT-R1" but carrying its
  // MAC (colon form, as in the example). boardIpByMac(boards, 'b0a732144a68')
  // must return '192.168.10.6'.
  it('finds a board by MAC when the boards file uses a different name', () => {
    const boards = {
      boards: [
        { name: 'DEVKIT-R1', mac: 'b0:a7:32:14:4a:68', url: 'http://192.168.10.6' },
        { name: 'Gledopto', mac: '70:4b:ca:8f:bd:e4', url: 'http://192.168.10.10' },
      ],
    };
    expect(boardIpByMac(boards, 'b0a732144a68')).toBe('192.168.10.6');
    expect(boardIpByMac(boards, 'B0:A7:32:14:4A:68')).toBe('192.168.10.6');
    expect(boardIpByMac(boards, '00:00:00:00:00:00')).toBeUndefined();
  });

  // The same check for C and D as for devkit-2, through the file the
  // script actually reads: loadBenchBoards parses a boards file from
  // disk, and every board gateway-ui samples resolves from it. gledopto-d
  // is listed by hostname (tesserkit-ce48.local), as the script's old
  // D_IP comment noted, so its url need not be an IP.
  //
  // Scenario: a boards file on disk listing gledopto-c at 192.168.10.10,
  // devkit-2 at 192.168.10.6 and gledopto-d at tesserkit-ce48.local.
  // Each boardIp lookup must return that host, and an unlisted board
  // must return undefined (the script dies, rather than sampling a
  // stale constant).
  it('resolves all three boards from a boards file on disk', () => {
    const dir = mkdtempSync(join(tmpdir(), 'bench-boards-'));
    const file = join(dir, 'tk_boards.json');
    writeFileSync(file, JSON.stringify({
      boards: [
        { name: 'gledopto-c', url: 'http://192.168.10.10' },
        { name: 'devkit-2', url: 'http://192.168.10.6' },
        { name: 'gledopto-d', url: 'http://tesserkit-ce48.local' },
      ],
    }));
    const boards = loadBenchBoards(file);
    rmSync(dir, { recursive: true, force: true });
    expect(boardIp(boards, 'gledopto-c')).toBe('192.168.10.10');
    expect(boardIp(boards, 'devkit-2')).toBe('192.168.10.6');
    expect(boardIp(boards, 'gledopto-d')).toBe('tesserkit-ce48.local');
    expect(boardIp(boards, 'soleil')).toBeUndefined();
  });
});
