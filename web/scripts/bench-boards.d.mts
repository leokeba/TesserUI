export declare function loadBenchBoards(path: string): {
  boards?: Array<{ name?: unknown; url?: unknown }>;
};

export declare function boardIp(
  boards: { boards?: Array<{ name?: unknown; url?: unknown }> } | Array<{ name?: unknown; url?: unknown }>,
  name: string,
): string | undefined;

export declare function boardIpByMac(
  boards: { boards?: Array<{ name?: unknown; url?: unknown }> } | Array<{ name?: unknown; url?: unknown }>,
  mac: string,
): string | undefined;
