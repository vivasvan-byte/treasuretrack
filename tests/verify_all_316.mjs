import fs from 'node:fs';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

const root = 'F:/TreasureTrack-Web';
const wasmJsPath = path.join(root, 'src/wasm/treasuretrack_wasm.js');
const wasmBinPath = path.join(root, 'src/wasm/treasuretrack_wasm.wasm');
const indexBinPath = path.join(root, 'public/database/features.bin');
const rgbaDir = path.join(root, 'deps/all316_rgba');

const { default: createModule } = await import(pathToFileURL(wasmJsPath).href);
const mod = await createModule({ wasmBinary: fs.readFileSync(wasmBinPath) });

const indexBytes = fs.readFileSync(indexBinPath);
const idxPtr = mod._malloc(indexBytes.length);
mod.HEAPU8.set(indexBytes, idxPtr);
const count = mod._tt_init_database(idxPtr, indexBytes.length);
mod._free(idxPtr);
console.log(`Loaded ${count} entries into WASM`);

const meta = JSON.parse(fs.readFileSync(path.join(rgbaDir, 'meta.json'), 'utf8'));
let exact = 0;
let equiv = 0;
let wrong = 0;
let missed = 0;
const times = [];
const nonExact = [];

for (const item of meta) {
  const rgba = fs.readFileSync(path.join(rgbaDir, `${item.id}.rgba`));
  const ptr = mod._malloc(rgba.length);
  mod.HEAPU8.set(rgba, ptr);
  const jsonPtr = mod._tt_match_rgba(ptr, item.w, item.h);
  const res = JSON.parse(mod.UTF8ToString(jsonPtr));
  mod._free(ptr);
  times.push(res.ms);

  if (!res.found) {
    missed++;
    nonExact.push({ expected: item.id, got: null, res });
  } else if (res.id === item.id) {
    exact++;
  } else if (item.equiv.includes(res.id)) {
    equiv++;
    nonExact.push({ expected: item.id, got: res.id, kind: 'near_duplicate', res });
  } else {
    wrong++;
    nonExact.push({ expected: item.id, got: res.id, kind: 'WRONG', res });
  }
}

const avg = times.reduce((a, b) => a + b, 0) / times.length;
const max = Math.max(...times);
console.log(`Exact ID matches: ${exact}/${meta.length}`);
console.log(`Near-duplicate matches: ${equiv}/${meta.length}`);
console.log(`Wrong matches: ${wrong} | Unmatched: ${missed}`);
console.log(`Avg latency: ${avg.toFixed(2)} ms | Max latency: ${max.toFixed(2)} ms`);
for (const n of nonExact) {
  console.log(' ', JSON.stringify(n));
}
