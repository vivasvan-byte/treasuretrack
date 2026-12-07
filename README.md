# TreasureTrack Web Edition

Browser-based offline treasure clue & location map finder built with React, TypeScript, Vite, Tailwind CSS, Lucide React, and OpenCV compiled to WebAssembly running inside a Web Worker.

## Workflow

**Capture → Paste → Enter → Treasure Location**

- **Paste (`Ctrl+V`)**, drag-and-drop, click to upload, or click **Screen Capture** (`getDisplayMedia` with interactive region cropper).
- Press **Enter** or click **Find Location**.
- Click either the matched clue photo or location map to enlarge (`ESC` to close).
- Press **Ctrl+R** or click **Clear** to reset.

## Privacy & Offline Operation

- All image preprocessing, perceptual hashing, ORB feature matching, and RANSAC geometric verification execute **100% locally in your browser** inside a Web Worker using WebAssembly.
- User screenshots are never uploaded to any server.
- A Service Worker (`public/sw.js`) caches the application bundle, WebAssembly binary, `database/features.bin`, `database/manifest.json`, and lazy-loaded clue/map images for offline reuse.

## Hosting on GitHub Pages

Configured for `https://vivasvan-byte.github.io/treasuretrack/`:

- `vite.config.ts` sets `base: '/treasuretrack/'`.
- `.github/workflows/deploy.yml` builds and deploys `dist/` via GitHub Pages Actions.

> **Before publishing publicly:** Confirm that all clue and map images in `public/database/` are authorized for public redistribution.

## Local Development & Database Preparation

```powershell
python scripts\prepare_database.py
npm install
npm run build
npm run preview
```
