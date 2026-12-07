import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import {
  Camera,
  ClipboardPaste,
  Maximize2,
  Search,
  Trash2,
  Upload,
} from 'lucide-react';
import type { ManifestData, ManifestEntry, MatchResult, WorkerStatus } from './types';
import { CropModal } from './components/CropModal';
import { ImageModal } from './components/ImageModal';

const BASE_URL = import.meta.env.BASE_URL;

async function blobToRgba(blob: Blob): Promise<{ buffer: ArrayBuffer; width: number; height: number }> {
  const bmp = await createImageBitmap(blob);
  try {
    const canvas = document.createElement('canvas');
    canvas.width = bmp.width;
    canvas.height = bmp.height;
    const ctx = canvas.getContext('2d', { willReadFrequently: true });
    if (!ctx) throw new Error('Unable to create 2D canvas context');
    ctx.drawImage(bmp, 0, 0);
    const imgData = ctx.getImageData(0, 0, bmp.width, bmp.height);
    return {
      buffer: imgData.data.buffer,
      width: bmp.width,
      height: bmp.height,
    };
  } finally {
    bmp.close();
  }
}

export function App() {
  const workerRef = useRef<Worker | null>(null);
  const fileInputRef = useRef<HTMLInputElement | null>(null);
  const reqIdRef = useRef(0);

  const [manifestMap, setManifestMap] = useState<Map<string, ManifestEntry>>(new Map());
  const [engineReady, setEngineReady] = useState(false);
  const [engineStatus, setEngineStatus] = useState('Initializing matching engine...');
  const [engineError, setEngineError] = useState<string | null>(null);

  const [queryBlob, setQueryBlob] = useState<Blob | null>(null);
  const [queryPreviewUrl, setQueryPreviewUrl] = useState<string | null>(null);
  const [dragActive, setDragActive] = useState(false);

  const [searching, setSearching] = useState(false);
  const [matchResult, setMatchResult] = useState<MatchResult | null>(null);
  const [statusText, setStatusText] = useState('Paste (Ctrl+V), drop, upload, or capture a clue image.');

  const [cropData, setCropData] = useState<{ url: string; width: number; height: number; blob: Blob } | null>(null);
  const [enlarged, setEnlarged] = useState<{ src: string; title: string } | null>(null);

  const screenCaptureSupported = useMemo(
    () => typeof navigator !== 'undefined' && Boolean(navigator.mediaDevices?.getDisplayMedia),
    []
  );

  // Load manifest metadata and initialize WebAssembly Web Worker
  useEffect(() => {
    let cancelled = false;

    fetch(`${BASE_URL}database/manifest.json`)
      .then((r) => {
        if (!r.ok) throw new Error(`Failed to load manifest.json (${r.status})`);
        return r.json() as Promise<ManifestData>;
      })
      .then((data) => {
        if (cancelled) return;
        const map = new Map<string, ManifestEntry>();
        for (const e of data.entries) map.set(e.id, e);
        setManifestMap(map);
      })
      .catch((err) => {
        if (!cancelled) {
          setEngineError(err instanceof Error ? err.message : String(err));
        }
      });

    const worker = new Worker(new URL('./workers/matcher.worker.ts', import.meta.url), {
      type: 'module',
    });
    workerRef.current = worker;

    worker.onmessage = (event: MessageEvent<WorkerStatus>) => {
      const msg = event.data;
      if (msg.type === 'progress') {
        setEngineStatus(msg.stage);
      } else if (msg.type === 'ready') {
        setEngineReady(true);
        setEngineError(null);
        setEngineStatus(`Database Ready (${msg.count} pairs)`);
      } else if (msg.type === 'error') {
        setSearching(false);
        setEngineError(msg.message);
        setStatusText(msg.message);
      } else if (msg.type === 'result') {
        if (msg.requestId !== reqIdRef.current) return;
        setSearching(false);
        setMatchResult(msg.result);
        if (msg.result.found) {
          setStatusText(`Match found in ${Math.round(msg.result.ms)} ms`);
        } else {
          setStatusText(`No reliable match found (${Math.round(msg.result.ms)} ms)`);
        }
      }
    };

    worker.postMessage({ type: 'init', baseUrl: BASE_URL });

    return () => {
      cancelled = true;
      worker.terminate();
      workerRef.current = null;
    };
  }, []);

  // Revoke object URLs cleanly
  useEffect(() => {
    return () => {
      if (queryPreviewUrl) URL.revokeObjectURL(queryPreviewUrl);
    };
  }, [queryPreviewUrl]);

  useEffect(() => {
    return () => {
      if (cropData?.url) URL.revokeObjectURL(cropData.url);
    };
  }, [cropData]);

  const loadQueryBlob = useCallback((blob: Blob, sourceLabel: string) => {
    setQueryBlob(blob);
    setQueryPreviewUrl((prev) => {
      if (prev) URL.revokeObjectURL(prev);
      return URL.createObjectURL(blob);
    });
    setMatchResult(null);
    setStatusText(`${sourceLabel} ready — press Enter or click Find Location.`);
  }, []);

  const handleFindLocation = useCallback(async () => {
    if (!queryBlob) {
      setStatusText('Paste, drop, upload, or capture a clue image first.');
      return;
    }
    if (!engineReady || !workerRef.current) {
      setStatusText('Matching engine is still initializing...');
      return;
    }
    if (searching) return;

    setSearching(true);
    setStatusText('Matching locally in browser...');
    const requestId = ++reqIdRef.current;

    try {
      const { buffer, width, height } = await blobToRgba(queryBlob);
      workerRef.current.postMessage(
        { type: 'match', requestId, rgbaBuffer: buffer, width, height },
        [buffer]
      );
    } catch (err) {
      setSearching(false);
      setStatusText(err instanceof Error ? err.message : 'Failed to decode image');
    }
  }, [queryBlob, engineReady, searching]);

  const handleClear = useCallback(() => {
    ++reqIdRef.current;
    setSearching(false);
    setQueryBlob(null);
    setQueryPreviewUrl((prev) => {
      if (prev) URL.revokeObjectURL(prev);
      return null;
    });
    setMatchResult(null);
    setStatusText('Cleared. Paste (Ctrl+V), drop, upload, or capture a clue image.');
  }, []);

  const handleScreenCapture = useCallback(async () => {
    if (!screenCaptureSupported) {
      setStatusText('Screen capture is not supported in this browser; use upload or paste.');
      return;
    }
    try {
      const stream = await navigator.mediaDevices.getDisplayMedia({
        video: true,
        audio: false,
      });
      try {
        const video = document.createElement('video');
        video.srcObject = stream;
        video.muted = true;
        await video.play();
        await new Promise((res) => requestAnimationFrame(() => res(null)));

        const w = video.videoWidth;
        const h = video.videoHeight;
        if (w <= 0 || h <= 0) {
          throw new Error('Captured video frame was empty');
        }
        const canvas = document.createElement('canvas');
        canvas.width = w;
        canvas.height = h;
        const ctx = canvas.getContext('2d');
        if (!ctx) throw new Error('Failed to access canvas 2D context');
        ctx.drawImage(video, 0, 0, w, h);

        const blob = await new Promise<Blob | null>((resolve) =>
          canvas.toBlob((b) => resolve(b), 'image/png')
        );
        if (!blob) throw new Error('Failed to encode captured frame');
        const url = URL.createObjectURL(blob);
        setCropData({ url, width: w, height: h, blob });
      } finally {
        for (const track of stream.getTracks()) track.stop();
      }
    } catch (err) {
      if (err instanceof DOMException && err.name === 'NotAllowedError') {
        setStatusText('Screen capture permission cancelled.');
      } else {
        setStatusText(err instanceof Error ? err.message : 'Screen capture failed.');
      }
    }
  }, [screenCaptureSupported]);

  // Global Ctrl+V paste, Enter search, and Ctrl+R clear
  useEffect(() => {
    const onPaste = (e: ClipboardEvent) => {
      const items = e.clipboardData?.items;
      if (!items) return;
      for (const item of items) {
        if (item.type.startsWith('image/')) {
          const file = item.getAsFile();
          if (file) {
            e.preventDefault();
            loadQueryBlob(file, 'Pasted image');
            return;
          }
        }
      }
    };

    const onKeyDown = (e: KeyboardEvent) => {
      if (enlarged || cropData) return;
      if (e.key === 'Enter' && !e.ctrlKey && !e.metaKey && !e.shiftKey) {
        e.preventDefault();
        void handleFindLocation();
      } else if ((e.ctrlKey || e.metaKey) && !e.shiftKey && e.key.toLowerCase() === 'r') {
        e.preventDefault();
        handleClear();
      }
    };

    window.addEventListener('paste', onPaste);
    window.addEventListener('keydown', onKeyDown);
    return () => {
      window.removeEventListener('paste', onPaste);
      window.removeEventListener('keydown', onKeyDown);
    };
  }, [enlarged, cropData, loadQueryBlob, handleFindLocation, handleClear]);

  const handlePasteButton = async () => {
    if (!navigator.clipboard?.read) {
      setStatusText('Press Ctrl+V to paste a screenshot directly.');
      return;
    }
    try {
      const items = await navigator.clipboard.read();
      for (const item of items) {
        const imgType = item.types.find((t) => t.startsWith('image/'));
        if (imgType) {
          const blob = await item.getType(imgType);
          loadQueryBlob(blob, 'Clipboard image');
          return;
        }
      }
      setStatusText('Clipboard does not contain an image.');
    } catch {
      setStatusText('Press Ctrl+V to paste a screenshot directly.');
    }
  };

  const handleFileSelected = (file: File | undefined | null) => {
    if (!file) return;
    if (!file.type.startsWith('image/')) {
      setStatusText('Please select a valid image file.');
      return;
    }
    loadQueryBlob(file, file.name);
  };

  const matchedEntry =
    matchResult?.found && matchResult.id ? manifestMap.get(matchResult.id) ?? null : null;

  const matchedClueUrl = matchedEntry ? `${BASE_URL}database/${matchedEntry.clue}` : null;
  const matchedMapUrl = matchedEntry ? `${BASE_URL}database/${matchedEntry.map}` : null;

  return (
    <div className="min-h-screen bg-[#101010] text-[#EEEEEE]">
      <div className="mx-auto flex max-w-6xl flex-col gap-4 px-3 py-4 sm:px-6 sm:py-5">
        {/* Top bar */}
        <header className="flex flex-wrap items-center justify-between gap-2">
          <h1 className="text-lg font-semibold tracking-tight text-[#EEEEEE]">TreasureTrack</h1>
          <div className="flex items-center gap-2 text-xs text-[#909090]">
            <span
              className={`inline-block h-2 w-2 rounded-full ${
                engineError
                  ? 'bg-red-500'
                  : engineReady
                    ? 'bg-[#22C55E]'
                    : 'bg-amber-400'
              }`}
            />
            <span>{engineError ?? engineStatus}</span>
          </div>
        </header>

        {/* Input Section */}
        <section className="rounded-xl border border-[#303030] bg-[#191919] p-3 sm:p-4">
          <div className="grid grid-cols-1 gap-3 md:grid-cols-12">
            {/* Dropzone & Preview */}
            <div
              role="button"
              tabIndex={0}
              onClick={() => fileInputRef.current?.click()}
              onKeyDown={(e) => {
                if (e.key === ' ' || e.key === 'Enter') {
                  e.stopPropagation();
                  if (e.key === ' ') fileInputRef.current?.click();
                  else void handleFindLocation();
                }
              }}
              onDragOver={(e) => {
                e.preventDefault();
                setDragActive(true);
              }}
              onDragLeave={() => setDragActive(false)}
              onDrop={(e) => {
                e.preventDefault();
                setDragActive(false);
                handleFileSelected(e.dataTransfer.files?.[0]);
              }}
              className={`relative flex min-h-44 cursor-pointer items-center justify-center overflow-hidden rounded-lg border transition-colors md:col-span-8 lg:col-span-9 ${
                dragActive
                  ? 'border-[#3B82F6] bg-blue-500/10'
                  : 'border-[#303030] bg-[#101010] hover:border-[#454545]'
              }`}
            >
              <input
                ref={fileInputRef}
                type="file"
                accept="image/*"
                className="hidden"
                onChange={(e) => {
                  handleFileSelected(e.target.files?.[0]);
                  e.currentTarget.value = '';
                }}
              />
              {queryPreviewUrl ? (
                <img
                  src={queryPreviewUrl}
                  alt="Captured or pasted clue"
                  className="max-h-56 w-auto max-w-full object-contain p-1"
                />
              ) : (
                <div className="flex flex-col items-center gap-2 px-4 text-center">
                  <Upload className="h-6 w-6 text-[#909090]" />
                  <p className="text-sm text-[#EEEEEE]">
                    Drop image, click to upload, or press <kbd className="rounded border border-[#303030] bg-[#191919] px-1.5 py-0.5 text-xs">Ctrl+V</kbd>
                  </p>
                  <p className="text-xs text-[#909090]">
                    All matching runs locally in your browser — nothing is uploaded
                  </p>
                </div>
              )}
            </div>

            {/* Action Buttons */}
            <div className="flex flex-col justify-center gap-2 md:col-span-4 lg:col-span-3">
              {screenCaptureSupported && (
                <button
                  type="button"
                  onClick={() => void handleScreenCapture()}
                  disabled={searching}
                  className="flex items-center justify-center gap-2 rounded-lg border border-[#303030] bg-[#242424] px-3 py-2.5 text-sm font-medium text-[#EEEEEE] transition-colors hover:bg-[#303030] disabled:opacity-50"
                >
                  <Camera className="h-4 w-4 text-[#909090]" />
                  Screen Capture
                </button>
              )}

              <button
                type="button"
                onClick={() => void handlePasteButton()}
                disabled={searching}
                className="flex items-center justify-center gap-2 rounded-lg border border-[#303030] bg-[#242424] px-3 py-2.5 text-sm font-medium text-[#EEEEEE] transition-colors hover:bg-[#303030] disabled:opacity-50"
              >
                <ClipboardPaste className="h-4 w-4 text-[#909090]" />
                Paste Image
              </button>

              <button
                type="button"
                onClick={() => void handleFindLocation()}
                disabled={!queryBlob || !engineReady || searching}
                className="flex items-center justify-center gap-2 rounded-lg bg-[#3B82F6] px-3 py-2.5 text-sm font-semibold text-white transition-colors hover:bg-blue-500 disabled:cursor-not-allowed disabled:bg-[#242424] disabled:text-[#909090]"
              >
                <Search className="h-4 w-4" />
                {searching ? 'Searching...' : 'Find Location'}
              </button>

              <button
                type="button"
                onClick={handleClear}
                className="flex items-center justify-center gap-2 rounded-lg border border-[#303030] bg-[#191919] px-3 py-2 text-xs font-medium text-[#909090] transition-colors hover:bg-[#242424] hover:text-[#EEEEEE]"
              >
                <Trash2 className="h-3.5 w-3.5" />
                Clear
              </button>
            </div>
          </div>
        </section>

        {/* Results Section */}
        <section className="grid grid-cols-1 gap-4 md:grid-cols-12">
          {/* Left: Matched Clue Photo */}
          <div className="flex flex-col rounded-xl border border-[#303030] bg-[#191919] p-3 md:col-span-5">
            <div className="mb-2 flex items-center justify-between">
              <span className="text-xs font-medium text-[#909090]">Original Treasure Photo</span>
              {matchedClueUrl && (
                <button
                  type="button"
                  onClick={() =>
                    setEnlarged({
                      src: matchedClueUrl,
                      title: `Original Treasure Photo #${matchedEntry?.id ?? ''}`,
                    })
                  }
                  className="flex items-center gap-1 text-xs text-[#909090] hover:text-[#EEEEEE]"
                >
                  <Maximize2 className="h-3.5 w-3.5" />
                  Enlarge
                </button>
              )}
            </div>
            <div className="flex min-h-64 flex-1 items-center justify-center overflow-hidden rounded-lg border border-[#303030] bg-[#101010] p-1">
              {matchedClueUrl ? (
                <img
                  src={matchedClueUrl}
                  loading="lazy"
                  alt={`Matched clue #${matchedEntry?.id ?? ''}`}
                  onClick={() =>
                    setEnlarged({
                      src: matchedClueUrl,
                      title: `Original Treasure Photo #${matchedEntry?.id ?? ''}`,
                    })
                  }
                  className="max-h-96 w-auto max-w-full cursor-zoom-in object-contain"
                />
              ) : (
                <span className="text-xs text-[#909090]">
                  {matchResult && !matchResult.found ? 'No reliable match found' : 'No result'}
                </span>
              )}
            </div>
          </div>

          {/* Right: Matched Location Map */}
          <div className="flex flex-col rounded-xl border border-[#303030] bg-[#191919] p-3 md:col-span-7">
            <div className="mb-2 flex items-center justify-between">
              <span className="text-xs font-medium text-[#909090]">Corresponding Location Map</span>
              {matchedMapUrl && (
                <button
                  type="button"
                  onClick={() =>
                    setEnlarged({
                      src: matchedMapUrl,
                      title: `Location Map #${matchedEntry?.id ?? ''}`,
                    })
                  }
                  className="flex items-center gap-1 text-xs text-[#909090] hover:text-[#EEEEEE]"
                >
                  <Maximize2 className="h-3.5 w-3.5" />
                  Enlarge
                </button>
              )}
            </div>
            <div className="flex min-h-64 flex-1 items-center justify-center overflow-hidden rounded-lg border border-[#303030] bg-[#101010] p-1">
              {matchedMapUrl ? (
                <img
                  src={matchedMapUrl}
                  loading="lazy"
                  alt={`Location map #${matchedEntry?.id ?? ''}`}
                  onClick={() =>
                    setEnlarged({
                      src: matchedMapUrl,
                      title: `Location Map #${matchedEntry?.id ?? ''}`,
                    })
                  }
                  className="max-h-96 w-auto max-w-full cursor-zoom-in object-contain"
                />
              ) : (
                <span className="text-xs text-[#909090]">
                  {matchResult && !matchResult.found
                    ? 'Try a clearer or less obstructed crop'
                    : 'Location map will appear here'}
                </span>
              )}
            </div>
          </div>
        </section>

        {/* Status Bar */}
        <footer className="flex flex-wrap items-center justify-between gap-2 px-1 text-xs">
          <span
            className={
              matchResult
                ? matchResult.found
                  ? 'text-[#22C55E]'
                  : 'text-red-400'
                : 'text-[#909090]'
            }
          >
            {statusText}
          </span>
          {matchResult?.found && (
            <span className="text-[#22C55E]">
              Entry #{matchResult.id} · Confidence {Math.round(matchResult.confidence)}% ·{' '}
              {matchResult.method}
              {matchResult.inliers > 0 ? ` (${matchResult.inliers} inliers)` : ''}
            </span>
          )}
        </footer>
      </div>

      {cropData && (
        <CropModal
          imageUrl={cropData.url}
          imageWidth={cropData.width}
          imageHeight={cropData.height}
          onConfirm={(croppedBlob) => {
            setCropData(null);
            loadQueryBlob(croppedBlob, 'Cropped screen capture');
          }}
          onUseFull={() => {
            const full = cropData.blob;
            setCropData(null);
            loadQueryBlob(full, 'Screen capture');
          }}
          onCancel={() => {
            setCropData(null);
            setStatusText('Screen capture cancelled.');
          }}
        />
      )}

      {enlarged && (
        <ImageModal
          src={enlarged.src}
          title={enlarged.title}
          onClose={() => setEnlarged(null)}
        />
      )}
    </div>
  );
}

export default App;
