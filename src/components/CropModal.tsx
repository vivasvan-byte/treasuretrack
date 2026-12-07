import React, { useEffect, useRef, useState } from 'react';
import { Check, Crop, X } from 'lucide-react';

interface CropModalProps {
  imageUrl: string;
  imageWidth: number;
  imageHeight: number;
  onConfirm: (croppedBlob: Blob) => void;
  onUseFull: () => void;
  onCancel: () => void;
}

interface NormRect {
  x: number;
  y: number;
  w: number;
  h: number;
}

export const CropModal: React.FC<CropModalProps> = ({
  imageUrl,
  imageWidth,
  imageHeight,
  onConfirm,
  onUseFull,
  onCancel,
}) => {
  const imgRef = useRef<HTMLImageElement | null>(null);
  const [dragging, setDragging] = useState(false);
  const [startPt, setStartPt] = useState<{ x: number; y: number } | null>(null);
  const [sel, setSel] = useState<NormRect | null>(null);

  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      if (e.key === 'Escape') {
        e.preventDefault();
        onCancel();
      }
    };
    window.addEventListener('keydown', onKey);
    return () => window.removeEventListener('keydown', onKey);
  }, [onCancel]);

  const toNorm = (clientX: number, clientY: number) => {
    const el = imgRef.current;
    if (!el) return { x: 0, y: 0 };
    const r = el.getBoundingClientRect();
    return {
      x: Math.max(0, Math.min(1, (clientX - r.left) / Math.max(1, r.width))),
      y: Math.max(0, Math.min(1, (clientY - r.top) / Math.max(1, r.height))),
    };
  };

  const handlePointerDown = (e: React.PointerEvent) => {
    e.currentTarget.setPointerCapture(e.pointerId);
    const pt = toNorm(e.clientX, e.clientY);
    setDragging(true);
    setStartPt(pt);
    setSel({ x: pt.x, y: pt.y, w: 0, h: 0 });
  };

  const handlePointerMove = (e: React.PointerEvent) => {
    if (!dragging || !startPt) return;
    const pt = toNorm(e.clientX, e.clientY);
    setSel({
      x: Math.min(startPt.x, pt.x),
      y: Math.min(startPt.y, pt.y),
      w: Math.abs(pt.x - startPt.x),
      h: Math.abs(pt.y - startPt.y),
    });
  };

  const handlePointerUp = () => {
    setDragging(false);
  };

  const applyCrop = () => {
    const el = imgRef.current;
    if (!el || !sel || sel.w < 0.02 || sel.h < 0.02) {
      onUseFull();
      return;
    }
    const sx = Math.round(sel.x * imageWidth);
    const sy = Math.round(sel.y * imageHeight);
    const sw = Math.max(16, Math.round(sel.w * imageWidth));
    const sh = Math.max(16, Math.round(sel.h * imageHeight));

    const canvas = document.createElement('canvas');
    canvas.width = sw;
    canvas.height = sh;
    const ctx = canvas.getContext('2d');
    if (!ctx) return;
    ctx.drawImage(el, sx, sy, sw, sh, 0, 0, sw, sh);
    canvas.toBlob((blob) => {
      if (blob) onConfirm(blob);
    }, 'image/png');
  };

  const hasValidSelection = Boolean(sel && sel.w >= 0.02 && sel.h >= 0.02);

  return (
    <div
      className="fixed inset-0 z-50 flex flex-col bg-black/90 p-3 sm:p-5 select-none"
      role="dialog"
      aria-modal="true"
      aria-label="Crop captured screen"
    >
      <div className="mx-auto mb-3 flex w-full max-w-6xl flex-wrap items-center justify-between gap-2 rounded-lg border border-[#303030] bg-[#191919] px-4 py-2.5">
        <div className="flex items-center gap-2 text-sm text-[#EEEEEE]">
          <Crop className="h-4 w-4 text-[#3B82F6]" />
          <span>Drag to select the treasure clue photograph, or use the full frame</span>
        </div>
        <div className="flex items-center gap-2">
          <button
            type="button"
            onClick={onUseFull}
            className="rounded-md border border-[#303030] bg-[#242424] px-3 py-1.5 text-xs font-medium text-[#EEEEEE] hover:bg-[#303030]"
          >
            Use Full Frame
          </button>
          <button
            type="button"
            onClick={applyCrop}
            disabled={!hasValidSelection}
            className="flex items-center gap-1.5 rounded-md bg-[#3B82F6] px-3 py-1.5 text-xs font-medium text-white hover:bg-blue-500 disabled:cursor-not-allowed disabled:opacity-45"
          >
            <Check className="h-3.5 w-3.5" />
            Crop Selection
          </button>
          <button
            type="button"
            onClick={onCancel}
            className="flex items-center gap-1 rounded-md border border-[#303030] bg-[#242424] px-2.5 py-1.5 text-xs text-[#909090] hover:text-[#EEEEEE]"
          >
            <X className="h-3.5 w-3.5" />
            Cancel
          </button>
        </div>
      </div>

      <div className="flex flex-1 items-center justify-center overflow-hidden">
        <div
          className="relative inline-block max-h-full max-w-full cursor-crosshair touch-none"
          onPointerDown={handlePointerDown}
          onPointerMove={handlePointerMove}
          onPointerUp={handlePointerUp}
        >
          <img
            ref={imgRef}
            src={imageUrl}
            alt="Captured screen"
            draggable={false}
            className="block max-h-[calc(100vh-7rem)] max-w-full rounded border border-[#303030] object-contain"
          />
          {sel && sel.w > 0 && sel.h > 0 && (
            <div
              className="pointer-events-none absolute border-2 border-[#3B82F6] bg-blue-500/15 shadow-[0_0_0_9999px_rgba(0,0,0,0.52)]"
              style={{
                left: `${sel.x * 100}%`,
                top: `${sel.y * 100}%`,
                width: `${sel.w * 100}%`,
                height: `${sel.h * 100}%`,
              }}
            />
          )}
        </div>
      </div>
    </div>
  );
};
