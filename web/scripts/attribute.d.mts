export interface AttributionModule {
  source: string;
  src: number;
  start: number;
  end: number;
  bytes: number;
  gz: number;
  cssStored: number;
  cssDecoded: number;
  cssHashes: string[];
}

export interface AttributionCssBlock {
  hash: string;
  module: string;
  stored: number;
  decoded: number;
}

export interface Attribution {
  totalBytes: number;
  overhead: { imports: number; export: number; eol: number; comment: number };
  modules: AttributionModule[];
  cssBlocks: AttributionCssBlock[];
}

export declare function attribute(
  code: string,
  map: { sources: string[]; mappings: string },
  buf: Uint8Array,
): Promise<Attribution>;