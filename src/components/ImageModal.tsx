import React, { useEffect } from 'react';
import { X } from 'lucide-react';

interface ImageModalProps {
  src: string;
  title: string;
  onClose: () => void;
}

export const ImageModal: React.FC<ImageModalProps> = ({ src, title, onClose }) => {
  useEffect(() => {
    const handleKey = (e: KeyboardEvent) => {
      if (e.key === 'Escape') {
        e.preventDefault();
        onClose();
      }
    };
    window.addEventListener('keydown', handleKey);
    return () => window.removeEventListener('keydown', handleKey);
  }, [onClose]);

  return (
    <div
      className="fixed inset-0 z-50 flex flex-col bg-black/90 p-3 sm:p-6"
      onClick={onClose}
      role="dialog"
      aria-modal="true"
      aria-label={title}
    >
      <div
        className="mx-auto mb-3 flex w-full max-w-6xl items-center justify-between rounded-lg border border-[#303030] bg-[#191919] px-4 py-2.5"
        onClick={(e) => e.stopPropagation()}
      >
        <span className="text-sm font-medium text-[#EEEEEE]">{title}</span>
        <button
          type="button"
          onClick={onClose}
          className="flex items-center gap-1 rounded-md border border-[#303030] bg-[#242424] px-2.5 py-1 text-xs text-[#909090] hover:text-[#EEEEEE]"
        >
          <X className="h-3.5 w-3.5" />
          ESC
        </button>
      </div>
      <div className="flex flex-1 items-center justify-center overflow-hidden">
        <img
          src={src}
          alt={title}
          onClick={(e) => e.stopPropagation()}
          className="max-h-[calc(100vh-6.5rem)] max-w-full rounded-lg border border-[#303030] bg-[#101010] object-contain"
        />
      </div>
    </div>
  );
};
