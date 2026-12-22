// The bench's board addresses, from the boards file tk reads
// ($TK_BOARDS, else TesserKIT's test/hil_boards.json): a `boards` array of
// { name, url } with url like "http://192.168.10.6". gateway-ui.mjs used
// to hardcode the addresses, so a board that moved (devkit-2,
// 192.168.10.28 -> 192.168.10.6 on 2026-12-21) kept sampling an address
// nothing answers at and its heap vanished from samples.jsonl silently.
// Kept apart from gateway-ui.mjs, which runs its scenarios at top level,
// so the lookup can be tested (test/gateway-ui.test.ts).
import { readFileSync } from 'node:fs';

export function loadBenchBoards(path) {
  return JSON.parse(readFileSync(path, 'utf8'));
}

const listOf = (boards) => (Array.isArray(boards) ? boards : boards?.boards);
const hostOf = (entry) => {
  if (!entry || typeof entry.url !== 'string') return undefined;
  try {
    return new URL(entry.url).hostname || undefined;
  } catch {
    return undefined;
  }
};

// The host (IP or hostname) of the board called `name`, from a parsed
// boards file, or undefined when the file has no usable url for it.
// Name match is exact first, then case-insensitive.
export function boardIp(boards, name) {
  const list = listOf(boards);
  if (!Array.isArray(list)) return undefined;
  return hostOf(list.find((b) => b?.name === name)
    ?? list.find((b) => typeof b?.name === 'string' && b.name.toLowerCase() === String(name).toLowerCase()));
}

const normMac = (mac) => typeof mac === 'string' ? mac.toLowerCase().replace(/[^0-9a-f]/g, '') : '';
// The host of the board with this MAC, or undefined when the file has no
// usable url for it. MACs compare colonless and case-insensitively, so
// 'b0:a7:32:14:4a:68' in the file matches 'b0a732144a68' (gateway-ui's
// MAC constants). For when the file names boards differently.
export function boardIpByMac(boards, mac) {
  const list = listOf(boards);
  if (!Array.isArray(list)) return undefined;
  const want = normMac(mac);
  if (!want) return undefined;
  return hostOf(list.find((b) => normMac(b?.mac) === want));
}
