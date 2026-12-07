import fs from 'node:fs';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

const root = 'F:/TreasureTrack-Web';
const wasmJsPath = path.join(root, 'src/wasm/treasuretrack_wasm.js');
const wasmBinPath = path.join(root, 'src/wasm/treasuretrack_wasm.wasm');
const indexBinPath = path.join(root, 'public/database/features.bin');
const queriesDir = path.join(root, 'deps/web_test_queries');

const { default: createModule } = await import(pathToFileURL(wasmJsPath).href);
const wasmBinary = fs.readFileSync(wasmBinPath);
const mod = await createModule({ wasmBinary });

const indexBytes = fs.readFileSync(indexBinPath);
const tInit0 = performance.now();
const idxPtr = mod._malloc(indexBytes.length);
mod.HEAPU8.set(indexBytes, idxPtr);
const count = mod._tt_init_database(idxPtr, indexBytes.length);
mod._free(idxPtr);
const tInit1 = performance.now();
console.log(`WASM loaded ${count} database entries from features.bin (${indexBytes.length} bytes) in ${(tInit1 - tInit0).toFixed(2)} ms`);

const cases = JSON.parse(fs.readFileSync(path.join(queriesDir, 'cases.json'), 'utf8'));
let passed = 0;
let posTotal = 0;
let posPassed = 0;
let negTotal = 0;
let negPassed = 0;
const times = [];

for (const c of cases) {
  const rgba = fs.readFileSync(path.join(queriesDir, c.file));
  const ptr = mod._malloc(rgba.length);
  mod.HEAPU8.set(rgba, ptr);
  const jsonPtr = mod._tt_match_rgba(ptr, c.width, c.height);
  const res = JSON.parse(mod.UTF8ToString(jsonPtr));
  mod._free(ptr);
  times.push(res.ms);

  let ok = false;
  if (!c.expected_id) {
    negTotal++;
    ok = !res.found;
    if (ok) negPassed++;
  } else {
    posTotal++;
    const allowed = Array.isArray(c.acceptable_ids) && c.acceptable_ids.length > 0
      ? c.acceptable_ids
      : [c.expected_id];
    ok = res.found && allowed.includes(res.id);
    if (ok) posPassed++;
  }
  if (ok) {
    passed++;
  } else {
    console.log(`  FAIL [${c.file}] expected=${c.expected_id || 'NONE'} got=${res.found ? res.id : 'NONE'} conf=${res.confidence} inl=${res.inliers} ncc=${res.ncc} ssim=${res.ssim} (${res.ms} ms)`);
  }
}

const avg = times.reduce((a, b) => a + b, 0) / times.length;
const max = Math.max(...times);
console.log(`\n=== WASM Benchmark Summary ===`);
console.log(`Total cases: ${passed}/${cases.length}`);
console.log(`Positive recall: ${posPassed}/${posTotal}`);
console.log(`Negative rejection: ${negPassed}/${negTotal}`);
console.log(`Avg search latency: ${avg.toFixed(2)} ms | Max search latency: ${max.toFixed(2)} ms`);
if (passed !== cases.length) process.exit(1);
