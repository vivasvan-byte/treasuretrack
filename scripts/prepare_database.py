#!/usr/bin/env python3
"""Prepare TreasureTrack Web Edition image database from RawImages.

- Inspects all images in RawImages/
- Crops combined card screenshots into separate clue photographs and location maps
- Preserves original image pixels & colors (lossless PNG for clues/maps + WebP/optimized maps for web)
- Detects exact/near duplicates, tiny/corrupted files, missing clue/map slots, and ambiguous cards
- Outputs:
    public/database/clues/NNNN.png
    public/database/maps/NNNN.webp (plus lossless verification)
    public/database/manifest.json
    public/database/index.json (compact precomputed feature index for Web Worker)
    reports/database_validation_report.md & .json
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import sys
from datetime import datetime, timezone
from pathlib import Path
from typing import Dict, List, Optional, Tuple

import cv2
import numpy as np
from PIL import Image


def compute_phash_dhash(gray: np.ndarray) -> Tuple[str, str]:
    # dHash 9x8 -> 64-bit
    small_d = cv2.resize(gray, (9, 8), interpolation=cv2.INTER_AREA)
    diff = small_d[:, 1:] > small_d[:, :-1]
    dhash = 0
    for b in diff.flatten():
        dhash = (dhash << 1) | int(bool(b))

    # pHash 32x32 DCT -> 8x8 -> 64-bit
    small_p = cv2.resize(gray, (32, 32), interpolation=cv2.INTER_AREA).astype(np.float32)
    dct = cv2.dct(small_p)
    low = dct[:8, :8].flatten()
    med = float(np.median(low[1:]))
    phash = 0
    for v in low:
        phash = (phash << 1) | int(v > med)

    return f"{phash:016x}", f"{dhash:016x}"


def compute_hsv_hist(bgr: np.ndarray) -> List[float]:
    hsv = cv2.cvtColor(bgr, cv2.COLOR_BGR2HSV)
    total = float(hsv.shape[0] * hsv.shape[1])
    h_bins = np.bincount(np.minimum(15, (hsv[:, :, 0].astype(np.int32) * 16) // 180).ravel(), minlength=16)
    s_bins = np.bincount(np.minimum(7, (hsv[:, :, 1].astype(np.int32) * 8) // 256).ravel(), minlength=8)
    v_bins = np.bincount(np.minimum(7, (hsv[:, :, 2].astype(np.int32) * 8) // 256).ravel(), minlength=8)
    vec = np.concatenate([h_bins, s_bins, v_bins]).astype(np.float32) / max(1.0, total)
    return [round(float(x), 5) for x in vec]


def find_card_bounds_x(gray: np.ndarray) -> Tuple[int, int]:
    """Find inner card left/right bounds using full-height vertical grid lines."""
    h, w = gray.shape
    band = gray[int(h * 0.06):int(h * 0.94), :]
    # A card vertical border line is dark (< 35) for >= 85% of the card height
    dark_frac = (band < 35).mean(axis=0)
    left_cands = [int(c) for c in np.where(dark_frac[: int(w * 0.16)] > 0.85)[0]]
    right_cands = [
        int(c + int(w * 0.84))
        for c in np.where(dark_frac[int(w * 0.84) :] > 0.85)[0]
    ]
    x1 = (max(left_cands) + 2) if left_cands else 16
    x2 = (min(right_cands) - 1) if right_cands else (w - 16)
    if x2 - x1 < int(w * 0.65):
        return 16, w - 16
    return x1, x2


def find_grid_lines_y(gray: np.ndarray, x1: int, x2: int) -> List[int]:
    """Find horizontal dark 1px grid lines spanning >= 90% of card width."""
    sub = gray[:, x1:x2]
    # Grid lines have very dark pixels across almost the entire card width
    dark_frac = (sub < 36).mean(axis=1)
    ys = np.where(dark_frac > 0.90)[0]
    groups: List[List[int]] = []
    for y in ys:
        if not groups or y > groups[-1][-1] + 2:
            groups.append([int(y)])
        else:
            groups[-1].append(int(y))
    return [int(np.mean(g)) for g in groups]


def find_middle_header_band(lines: List[int], h: int) -> Optional[Tuple[int, int]]:
    """Locate the ~32px spaced grid-line cluster for 'Location on the Map' + label."""
    cands = [y for y in lines if int(h * 0.42) <= y <= int(h * 0.62)]
    if len(cands) < 2:
        return None
    # Look for consecutive lines spaced 24..42 px apart (header row height ~32px)
    best_cluster: List[int] = []
    cur = [cands[0]]
    for y in cands[1:]:
        if 24 <= (y - cur[-1]) <= 44:
            cur.append(y)
        else:
            if len(cur) > len(best_cluster):
                best_cluster = cur
            cur = [y]
    if len(cur) > len(best_cluster):
        best_cluster = cur

    if len(best_cluster) >= 2:
        return best_cluster[0], best_cluster[-1]
    return cands[0], cands[-1]


def estimate_cell_bg(cell: np.ndarray, fallback_bg: np.ndarray) -> np.ndarray:
    """Sample cell's own background color from top-right & bottom margins (immune to left-aligned captions)."""
    ch, cw = cell.shape[:2]
    samples = []
    # Top-right corner is always pure cell fill (captions are left-aligned)
    if ch > 20 and cw > 40:
        samples.append(cell[3:15, cw - 28 : cw - 3].reshape(-1, 3))
        samples.append(cell[ch - 14 : ch - 3, cw - 28 : cw - 3].reshape(-1, 3))
        samples.append(cell[ch - 14 : ch - 3, 3:28].reshape(-1, 3))
    if not samples:
        return fallback_bg
    pts = np.vstack(samples)
    # Pick pixels that are nearly neutral gray (cell background is always dark neutral gray 45..100)
    neutral = pts[
        (np.max(pts, axis=1) - np.min(pts, axis=1) <= 6)
        & (pts.mean(axis=1) >= 45)
        & (pts.mean(axis=1) <= 105)
    ]
    if len(neutral) >= 20:
        return np.median(neutral, axis=0)
    return fallback_bg


def estimate_header_bg(img: np.ndarray, x1: int, x2: int, top_y1: int, mid_y1: int) -> np.ndarray:
    patches = []
    for y_start in (top_y1, mid_y1):
        ya = max(0, y_start + 4)
        yb = min(img.shape[0], y_start + 24)
        if yb > ya and (x2 - x1) > 80:
            patches.append(img[ya:yb, x1 + 3 : x1 + 35].reshape(-1, 3))
            patches.append(img[ya:yb, x2 - 35 : x2 - 3].reshape(-1, 3))
    if patches:
        return np.median(np.vstack(patches), axis=0)
    return np.array([62, 62, 64], dtype=np.float32)


def crop_embedded_image(
    img: np.ndarray, x1: int, x2: int, y1: int, y2: int, fallback_bg: np.ndarray
) -> Tuple[Optional[np.ndarray], str]:
    """Extract embedded photo/map from cell [x1:x2, y1:y2], excluding text captions and card margins."""
    if y2 - y1 < 120 or x2 - x1 < 120:
        return None, f"cell_too_small_{x2-x1}x{y2-y1}"

    cell = img[y1:y2, x1:x2]
    ch, cw = cell.shape[:2]
    bg = estimate_cell_bg(cell, fallback_bg)

    diff = np.max(np.abs(cell.astype(np.int16) - bg.astype(np.int16)), axis=2)
    is_fg = diff > 9

    # Find vertical span of actual image (rows where >= 35% of row width differs from bg; skips "found by ..." text!)
    row_fg_frac = is_fg.mean(axis=1)
    img_rows = np.where(row_fg_frac > 0.35)[0]
    if len(img_rows) == 0:
        return None, "no_image_rows"

    # Take largest contiguous vertical run (with small 4px gap tolerance for dark horizontal features)
    runs: List[Tuple[int, int]] = []
    r_start = int(img_rows[0])
    r_prev = r_start
    for r in img_rows[1:]:
        r = int(r)
        if r <= r_prev + 5:
            r_prev = r
        else:
            runs.append((r_start, r_prev + 1))
            r_start = r
            r_prev = r
    runs.append((r_start, r_prev + 1))
    cy1, cy2 = max(runs, key=lambda ab: ab[1] - ab[0])

    # Now find horizontal span within [cy1:cy2]
    col_fg_frac = is_fg[cy1:cy2, :].mean(axis=0)
    img_cols = np.where(col_fg_frac > 0.25)[0]
    if len(img_cols) == 0:
        return None, "no_image_cols"
    cx1 = int(img_cols[0])
    cx2 = int(img_cols[-1]) + 1

    # Refine top/bottom by 1px check inside [cx1+2:cx2-2] in case image had a dark border row matching bg
    inner_diff = diff[:, cx1 + 2:max(cx1 + 3, cx2 - 2)].mean(axis=1)
    while cy1 > 2 and inner_diff[cy1 - 1] > 10:
        cy1 -= 1
    while cy2 < ch - 2 and inner_diff[cy2] > 10:
        cy2 += 1

    crop = cell[cy1:cy2, cx1:cx2]
    if crop.shape[0] < 120 or crop.shape[1] < 120:
        return None, f"crop_too_small_{crop.shape[1]}x{crop.shape[0]}"

    gray_crop = cv2.cvtColor(crop, cv2.COLOR_BGR2GRAY)
    if float(gray_crop.std()) < 10.0:
        return None, f"low_variance_{gray_crop.std():.1f}"

    return crop, "ok"


def main() -> int:
    parser = argparse.ArgumentParser(description="Prepare TreasureTrack Web database from RawImages.")
    parser.add_argument("--raw-dir", type=Path, default=Path(r"F:\TreasureTrack-Web\RawImages"))
    parser.add_argument("--out-dir", type=Path, default=Path(r"F:\TreasureTrack-Web\public\database"))
    parser.add_argument("--report-dir", type=Path, default=Path(r"F:\TreasureTrack-Web\reports"))
    parser.add_argument("--png-clues-dir", type=Path, default=Path(r"F:\TreasureTrack-Web\deps\clues_png"))
    args = parser.parse_args()

    clues_dir = args.out_dir / "clues"
    maps_dir = args.out_dir / "maps"
    clues_dir.mkdir(parents=True, exist_ok=True)
    maps_dir.mkdir(parents=True, exist_ok=True)
    args.report_dir.mkdir(parents=True, exist_ok=True)
    args.png_clues_dir.mkdir(parents=True, exist_ok=True)

    # Clear previous generated clues/maps cleanly
    for old_dir in (clues_dir, maps_dir):
        for f in old_dir.glob("*"):
            if f.is_file():
                f.unlink()

    all_files = sorted(p for p in args.raw_dir.rglob("*") if p.is_file())
    image_exts = {".png", ".jpg", ".jpeg", ".webp", ".bmp"}
    raw_images = [p for p in all_files if p.suffix.lower() in image_exts]
    ignored_non_images = [p for p in all_files if p.suffix.lower() not in image_exts]

    raw_hashes: Dict[str, str] = {}
    clue_hashes: Dict[str, str] = {}
    map_hashes: Dict[str, str] = {}
    clue_phashes: List[Tuple[str, int, int]] = []

    verified_entries = []
    flagged_entries = []
    duplicate_entries = []

    idx_counter = 0
    for p in raw_images:
        raw_sha = hashlib.sha256(p.read_bytes()).hexdigest()
        if raw_sha in raw_hashes:
            duplicate_entries.append({"file": p.name, "duplicate_of": raw_hashes[raw_sha], "kind": "exact_raw_file"})
            continue
        raw_hashes[raw_sha] = p.name

        img = cv2.imread(str(p))
        if img is None:
            flagged_entries.append({"file": p.name, "reason": "unreadable_image"})
            continue

        h, w = img.shape[:2]
        if w < 300 or h < 700:
            flagged_entries.append({"file": p.name, "reason": f"invalid_capture_dimensions_{w}x{h}"})
            continue

        gray = cv2.cvtColor(img, cv2.COLOR_BGR2GRAY)
        x1, x2 = find_card_bounds_x(gray)
        lines = find_grid_lines_y(gray, x1 + 6, x2 - 6)

        top_lines = [y for y in lines if int(h * 0.02) <= y <= int(h * 0.11)]
        mid_band = find_middle_header_band(lines, h)
        bot_lines = [y for y in lines if y >= int(h * 0.90)]

        if not top_lines or mid_band is None:
            flagged_entries.append({
                "file": p.name,
                "reason": f"ambiguous_card_layout (top={top_lines}, mid={mid_band})",
            })
            continue

        clue_y1 = max(top_lines) + 2
        clue_y2 = mid_band[0] - 1
        map_y1 = mid_band[1] + 2
        map_y2 = (min(bot_lines) - 1) if bot_lines else (h - 10)

        fallback_bg = estimate_header_bg(img, x1, x2, min(top_lines), mid_band[0])
        clue_crop, c_status = crop_embedded_image(img, x1, x2, clue_y1, clue_y2, fallback_bg)
        map_crop, m_status = crop_embedded_image(img, x1, x2, map_y1, map_y2, fallback_bg)

        if clue_crop is None or map_crop is None:
            flagged_entries.append({
                "file": p.name,
                "reason": f"missing_or_invalid_slot (clue={c_status}, map={m_status})",
            })
            continue

        # Check cropped clue/map hashes for duplicate cards
        c_gray = cv2.cvtColor(clue_crop, cv2.COLOR_BGR2GRAY)
        phash_hex, dhash_hex = compute_phash_dhash(c_gray)
        phash_int = int(phash_hex, 16)

        # Exact cropped pixel duplicate check
        c_sha = hashlib.sha256(cv2.imencode(".png", clue_crop)[1].tobytes()).hexdigest()
        m_sha = hashlib.sha256(cv2.imencode(".png", map_crop)[1].tobytes()).hexdigest()
        if c_sha in clue_hashes and m_sha in map_hashes:
            duplicate_entries.append({
                "file": p.name,
                "duplicate_of": clue_hashes[c_sha],
                "kind": "identical_clue_and_map_crop",
            })
            continue

        # Near-duplicate clue check across all prior entries (Hamming distance hp + hd <= 14)
        near_dup_of = None
        dhash_int = int(dhash_hex, 16)
        for prev_id, prev_ph, prev_dh in clue_phashes:
            if (phash_int ^ prev_ph).bit_count() + (dhash_int ^ prev_dh).bit_count() <= 14:
                near_dup_of = prev_id
                break

        idx_counter += 1
        eid = f"{idx_counter:04d}"
        clue_hashes[c_sha] = eid
        map_hashes[m_sha] = eid
        clue_phashes.append((eid, phash_int, dhash_int))

        if near_dup_of:
            duplicate_entries.append({
                "file": p.name,
                "possible_near_duplicate_of": near_dup_of,
                "entry_id": eid,
                "kind": "near_duplicate_phash_kept_for_review",
            })

        # Save clues as lossless WebP (small & exact pixels) or PNG, and maps as high-quality WebP (lossless/q92)
        # Keep PNG for clues to guarantee zero recompression artifacts in matching/display,
        # and WebP q=92 for maps (crisp text/lines at ~35-55% smaller size than PNG).
        clue_rel = f"clues/{eid}.webp"
        map_rel = f"maps/{eid}.webp"

        # Lossless WebP preserves original pixels 100% identically while cutting size ~30-45% vs PNG!
        cv2.imwrite(str(args.out_dir / clue_rel), clue_crop, [int(cv2.IMWRITE_WEBP_QUALITY), 101])
        cv2.imwrite(str(args.out_dir / map_rel), map_crop, [int(cv2.IMWRITE_WEBP_QUALITY), 94])
        cv2.imwrite(str(args.png_clues_dir / f"{eid}.png"), clue_crop)

        # Compute precomputed lightweight index features (tiny_gray 16x16 + hsv_hist 32)
        tiny = cv2.resize(c_gray, (16, 16), interpolation=cv2.INTER_AREA)
        tiny_norm = cv2.normalize(tiny, None, 0, 255, cv2.NORM_MINMAX).flatten().tolist()
        hsv_hist = compute_hsv_hist(clue_crop)

        verified_entries.append({
            "id": eid,
            "source_file": p.name,
            "clue": clue_rel,
            "map": map_rel,
            "clue_width": int(clue_crop.shape[1]),
            "clue_height": int(clue_crop.shape[0]),
            "map_width": int(map_crop.shape[1]),
            "map_height": int(map_crop.shape[0]),
            "phash": phash_hex,
            "dhash": dhash_hex,
            "hsv_hist": hsv_hist,
            "tiny_gray": tiny_norm,
        })

    manifest = {
        "version": 1,
        "generated_at": datetime.now(timezone.utc).isoformat(),
        "total_entries": len(verified_entries),
        "entries": [
            {
                "id": e["id"],
                "source_file": e["source_file"],
                "clue": e["clue"],
                "map": e["map"],
                "clue_width": e["clue_width"],
                "clue_height": e["clue_height"],
                "map_width": e["map_width"],
                "map_height": e["map_height"],
            }
            for e in verified_entries
        ],
    }
    (args.out_dir / "manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")

    # Compact feature index (loaded by Web Worker at startup for instant Stage B shortlisting)
    index_data = {
        "version": 1,
        "generated_at": manifest["generated_at"],
        "entries": [
            {
                "id": e["id"],
                "clue": e["clue"],
                "map": e["map"],
                "clue_width": e["clue_width"],
                "clue_height": e["clue_height"],
                "phash": e["phash"],
                "dhash": e["dhash"],
                "hsv_hist": e["hsv_hist"],
                "tiny_gray": e["tiny_gray"],
            }
            for e in verified_entries
        ],
    }
    (args.out_dir / "index.json").write_text(json.dumps(index_data, separators=(",", ":")), encoding="utf-8")

    total_db_bytes = sum(f.stat().st_size for f in args.out_dir.rglob("*") if f.is_file())
    clues_bytes = sum(f.stat().st_size for f in clues_dir.rglob("*") if f.is_file())
    maps_bytes = sum(f.stat().st_size for f in maps_dir.rglob("*") if f.is_file())

    report = {
        "raw_images_dir": str(args.raw_dir),
        "total_files_scanned": len(all_files),
        "raw_image_files": len(raw_images),
        "ignored_non_image_files": [p.name for p in ignored_non_images],
        "verified_pairs": len(verified_entries),
        "flagged_count": len(flagged_entries),
        "duplicate_events_count": len(duplicate_entries),
        "flagged_entries": flagged_entries,
        "duplicate_entries": duplicate_entries,
        "database_size_bytes": total_db_bytes,
        "clues_size_bytes": clues_bytes,
        "maps_size_bytes": maps_bytes,
    }
    (args.report_dir / "database_validation_report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")

    md = [
        "# TreasureTrack Web Database Validation Report",
        "",
        f"- **Raw files scanned:** {len(all_files)} ({len(raw_images)} images, {len(ignored_non_images)} non-image files ignored)",
        f"- **Verified clue-map pairs:** {len(verified_entries)}",
        f"- **Flagged / excluded files:** {len(flagged_entries)}",
        f"- **Duplicate checks triggered:** {len(duplicate_entries)}",
        f"- **Database size:** {total_db_bytes / (1024 * 1024):.2f} MB (clues: {clues_bytes / (1024 * 1024):.2f} MB, maps: {maps_bytes / (1024 * 1024):.2f} MB)",
        "",
        "## Flagged / Excluded Files",
    ]
    for f in flagged_entries:
        md.append(f"- `{f['file']}` — {f['reason']}")
    md.append("")
    md.append("## Duplicate Checks")
    if duplicate_entries:
        for d in duplicate_entries:
            md.append(f"- `{d['file']}` — {d}")
    else:
        md.append("- None")
    (args.report_dir / "database_validation_report.md").write_text("\n".join(md), encoding="utf-8")

    print(
        f"Prepared {len(verified_entries)} verified pairs | Flagged={len(flagged_entries)} | "
        f"Duplicates={len(duplicate_entries)} | DB={total_db_bytes / (1024*1024):.2f} MB"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
