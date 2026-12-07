export interface TreasureTrackWasmModule {
  HEAPU8: Uint8Array;
  _malloc(size: number): number;
  _free(ptr: number): void;
  _tt_init_database(binPtr: number, binLen: number): number;
  _tt_database_count(): number;
  _tt_match_rgba(rgbaPtr: number, width: number, height: number): number;
  UTF8ToString(ptr: number): string;
}

declare function createTreasureTrackModule(opts?: {
  locateFile?: (path: string, prefix: string) => string;
}): Promise<TreasureTrackWasmModule>;

export default createTreasureTrackModule;
