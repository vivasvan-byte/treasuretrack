#!/usr/bin/env python3
"""Generate realistic test query variations from the actual 316 extracted clue photographs."""

from __future__ import annotations

import json
import random
from pathlib import Path

import cv2
import numpy as np


def main() -> int:
    root = Path(r"F:\TreasureTrack-Web")
    manifest = json.loads((root / "public" / "database" / "manifest.json").read_text(encoding="utf-8"))
    entries = manifest["entries"]
    report_path = root / "reports" / "database_validation_report.json"
    equiv_map: dict[str, list[str]] = {}
    if report_path.exists():
        rep = json.loads(report_path.read_text(encoding="utf-8"))
        for d in rep.get("duplicate_entries", []):
            a = d.get("entry_id")
            b = d.get("possible_near_duplicate_of")
            if a and b:
                equiv_map.setdefault(a, [a]).append(b)
                equiv_map.setdefault(b, [b]).append(a)

    out_dir = root / "deps" / "web_test_queries"
    out_dir.mkdir(parents=True, exist_ok=True)
    for old in out_dir.glob("*"):
        if old.is_file():
            old.unlink()

    # Sample 18 diverse clues spread across the 316-entry dataset
    step = max(1, len(entries) // 18)
    sampled = entries[::step][:18]
    cases = []

    def save_rgba(name: str, bgr: np.ndarray, expected_id: str, variant: str):
        rgba = cv2.cvtColor(bgr, cv2.COLOR_BGR2RGBA)
        raw_path = out_dir / f"{name}.rgba"
        raw_path.write_bytes(rgba.tobytes())
        cases.append({
            "file": raw_path.name,
            "width": int(bgr.shape[1]),
            "height": int(bgr.shape[0]),
            "expected_id": expected_id,
            "acceptable_ids": equiv_map.get(expected_id, [expected_id]) if expected_id else [],
            "variant": variant,
        })

    for e in sampled:
        eid = e["id"]
        src = cv2.imread(str(root / "public" / "database" / e["clue"]))
        h, w = src.shape[:2]

        save_rgba(f"{eid}_original", src, eid, "original")
        save_rgba(f"{eid}_resized_small", cv2.resize(src, (max(180, w // 2), max(180, h // 2)), interpolation=cv2.INTER_AREA), eid, "resized_small")
        save_rgba(f"{eid}_resized_large", cv2.resize(src, (int(w * 1.5), int(h * 1.5)), interpolation=cv2.INTER_CUBIC), eid, "resized_large")
        save_rgba(f"{eid}_crop_center_60", src[int(h*0.2):int(h*0.8), int(w*0.2):int(w*0.8)], eid, "crop_center_60")
        save_rgba(f"{eid}_crop_upper_65", src[0:int(h*0.72), int(w*0.15):int(w*0.92)], eid, "crop_upper_65")

        ok, jpg_buf = cv2.imencode(".jpg", src, [int(cv2.IMWRITE_JPEG_QUALITY), 28])
        assert ok
        jpg_bgr = cv2.imdecode(jpg_buf, cv2.IMREAD_COLOR)
        save_rgba(f"{eid}_jpeg_q28", jpg_bgr, eid, "jpeg_q28")

        bright = np.clip(src.astype(np.int16) + 42, 0, 255).astype(np.uint8)
        save_rgba(f"{eid}_bright_plus42", bright, eid, "bright_plus42")

        dark = np.clip(src.astype(np.int16) - 38, 0, 255).astype(np.uint8)
        save_rgba(f"{eid}_dark_minus38", dark, eid, "dark_minus38")

        bordered = cv2.copyMakeBorder(src, 40, 50, 60, 60, cv2.BORDER_CONSTANT, value=(0, 0, 0))
        cv2.rectangle(bordered, (0, 0), (bordered.shape[1], 32), (24, 24, 28), -1)
        cv2.putText(bordered, "GRAND RP HUD | 10:42", (14, 22), cv2.FONT_HERSHEY_SIMPLEX, 0.55, (210, 220, 210), 2)
        save_rgba(f"{eid}_borders_hud", bordered, eid, "borders_hud")

    # Negative unrelated images (must return found=false)
    rng = np.random.default_rng(12345)
    save_rgba("neg_noise", rng.integers(0, 255, (400, 420, 3), dtype=np.uint8), "", "negative_noise")
    save_rgba("neg_solid_blank", np.full((320, 400, 3), (35, 38, 44), dtype=np.uint8), "", "negative_solid_blank")

    blank_ui = np.full((380, 520, 3), (32, 34, 38), dtype=np.uint8)
    cv2.rectangle(blank_ui, (40, 40), (480, 340), (60, 65, 72), 2)
    cv2.putText(blank_ui, "DESKTOP / BROWSER WINDOW", (80, 190), cv2.FONT_HERSHEY_SIMPLEX, 0.75, (220, 220, 220), 2)
    save_rgba("neg_desktop_ui", blank_ui, "", "negative_desktop_ui")

    # Also test an actual location map image as query (maps are NOT clues -> must not false-match!)
    map_img = cv2.imread(str(root / "public" / "database" / entries[5]["map"]))
    save_rgba("neg_map_image", map_img, "", "negative_map_instead_of_clue")

    # Also test a synthetic non-database photo-like scene
    synth = np.zeros((420, 380, 3), dtype=np.uint8)
    for y in range(420):
        synth[y, :] = (40 + y // 4, 90, 160 - y // 4)
    cv2.rectangle(synth, (70, 140), (260, 330), (190, 180, 170), -1)
    cv2.circle(synth, (290, 110), 42, (60, 200, 240), -1)
    cv2.line(synth, (0, 360), (380, 240), (45, 45, 50), 22)
    save_rgba("neg_synthetic_scene", synth, "", "negative_synthetic_scene")

    (out_dir / "cases.json").write_text(json.dumps(cases, indent=2), encoding="utf-8")
    print(f"Generated {len(cases)} web query test cases across {len(sampled)} real clues + 4 negative controls.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
