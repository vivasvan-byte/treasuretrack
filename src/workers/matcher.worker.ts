import createTreasureTrackModule, { TreasureTrackWasmModule } from '../wasm/treasuretrack_wasm.js';
import wasmUrl from '../wasm/treasuretrack_wasm.wasm?url';
import type { MatchResult } from '../types';

let wasmMod: TreasureTrackWasmModule | null = null;
let dbCount = 0;

interface InitMessage {
  type: 'init';
  baseUrl: string;
}

interface MatchMessage {
  type: 'match';
  requestId: number;
  rgbaBuffer: ArrayBuffer;
  width: number;
  height: number;
}

type WorkerRequest = InitMessage | MatchMessage;

async function initEngine(baseUrl: string) {
  try {
    self.postMessage({ type: 'progress', stage: 'Loading OpenCV WebAssembly engine...' });
    wasmMod = await createTreasureTrackModule({
      locateFile: () => wasmUrl,
    });

    self.postMessage({ type: 'progress', stage: 'Loading precomputed clue index...' });
    const indexUrl = `${baseUrl}database/features.bin`;
    const resp = await fetch(indexUrl);
    if (!resp.ok) {
      throw new Error(`Failed to fetch features.bin (${resp.status})`);
    }
    const buf = await resp.arrayBuffer();
    const bytes = new Uint8Array(buf);

    const ptr = wasmMod._malloc(bytes.length);
    if (!ptr) {
      throw new Error('Failed to allocate WASM heap for feature index');
    }
    try {
      wasmMod.HEAPU8.set(bytes, ptr);
      const loaded = wasmMod._tt_init_database(ptr, bytes.length);
      if (loaded <= 0) {
        throw new Error(`Invalid feature index format (code ${loaded})`);
      }
      dbCount = loaded;
    } finally {
      wasmMod._free(ptr);
    }

    self.postMessage({ type: 'ready', count: dbCount });
  } catch (err) {
    self.postMessage({
      type: 'error',
      message: err instanceof Error ? err.message : String(err),
    });
  }
}

self.onmessage = async (event: MessageEvent<WorkerRequest>) => {
  const msg = event.data;
  if (msg.type === 'init') {
    await initEngine(msg.baseUrl);
    return;
  }

  if (msg.type === 'match') {
    if (!wasmMod || dbCount <= 0) {
      self.postMessage({
        type: 'error',
        message: 'Matching engine is not initialized yet.',
      });
      return;
    }

    const rgba = new Uint8Array(msg.rgbaBuffer);
    const ptr = wasmMod._malloc(rgba.length);
    if (!ptr) {
      self.postMessage({
        type: 'error',
        message: 'Out of WebAssembly memory while processing image.',
      });
      return;
    }

    try {
      wasmMod.HEAPU8.set(rgba, ptr);
      const jsonPtr = wasmMod._tt_match_rgba(ptr, msg.width, msg.height);
      const jsonStr = wasmMod.UTF8ToString(jsonPtr);
      const result: MatchResult = JSON.parse(jsonStr);
      self.postMessage({
        type: 'result',
        requestId: msg.requestId,
        result,
      });
    } catch (err) {
      self.postMessage({
        type: 'error',
        message: err instanceof Error ? err.message : String(err),
      });
    } finally {
      wasmMod._free(ptr);
    }
  }
};
