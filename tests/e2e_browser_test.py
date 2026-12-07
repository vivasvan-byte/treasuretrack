#!/usr/bin/env python3
"""End-to-end headless Microsoft Edge test against the Vite production build."""

from __future__ import annotations

import base64
import io
import os
import subprocess
import sys
import tempfile
import time
import urllib.request
from pathlib import Path

from PIL import Image
from playwright.sync_api import sync_playwright

ROOT = Path(r"F:\TreasureTrack-Web")
EDGE_PATH = r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"
BASE_URL = "http://127.0.0.1:4173/treasuretrack/"


def wait_for_server(url: str, timeout: float = 15.0) -> None:
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            with urllib.request.urlopen(url, timeout=2) as r:
                if r.status == 200:
                    return
        except Exception:
            time.sleep(0.25)
    raise RuntimeError(f"Preview server did not start at {url}")


def main() -> int:
    proc = subprocess.Popen(
        ["cmd", "/c", "npx.cmd", "vite", "preview", "--host", "127.0.0.1", "--port", "4173", "--strictPort"],
        cwd=str(ROOT),
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )

    try:
        wait_for_server(BASE_URL)
        print("Preview server ready at", BASE_URL)

        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)

            # Prepare test images:
            # 1) Cropped JPEG of clue 0042
            im42 = Image.open(ROOT / "deps" / "clues_png" / "0042.png")
            w, h = im42.size
            crop42 = im42.crop((int(w * 0.15), int(h * 0.15), int(w * 0.85), int(h * 0.85)))
            q42_path = td_path / "query_0042_crop.jpg"
            crop42.save(q42_path, format="JPEG", quality=45)

            # 2) Resized PNG of clue 0108 for clipboard paste test
            im108 = Image.open(ROOT / "deps" / "clues_png" / "0108.png")
            im108_small = im108.resize((max(180, im108.width // 2), max(180, im108.height // 2)))
            buf108 = io.BytesIO()
            im108_small.save(buf108, format="PNG")
            b64_108 = base64.b64encode(buf108.getvalue()).decode("ascii")

            # 3) Unrelated solid/text image
            neg_im = Image.new("RGB", (400, 320), (35, 38, 44))
            neg_path = td_path / "unrelated.png"
            neg_im.save(neg_path, format="PNG")

            console_errors: list[str] = []
            page_errors: list[str] = []

            with sync_playwright() as p:
                browser = p.chromium.launch(executable_path=EDGE_PATH, headless=True)
                context = browser.new_context(viewport={"width": 1280, "height": 860})
                page = context.new_page()

                page.on("console", lambda msg: console_errors.append(msg.text) if msg.type == "error" else None)
                page.on("pageerror", lambda err: page_errors.append(str(err)))
                page.on("response", lambda r: console_errors.append(f"HTTP {r.status}: {r.url}") if r.status >= 400 else None)

                page.goto(BASE_URL, wait_until="networkidle")

                # Wait for WASM + features.bin ready
                page.get_by_text("Database Ready (316 pairs)").wait_for(timeout=20000)
                print("Browser UI + WASM Worker initialized: PASS")

                # Test 1: Upload cropped JPEG of 0042 -> Enter -> verify clue & map + click-to-enlarge + ESC + Clear
                page.locator('input[type="file"]').set_input_files(str(q42_path))
                page.keyboard.press("Enter")
                page.get_by_text("Entry #0042").wait_for(timeout=15000)

                clue_img = page.locator('img[alt="Matched clue #0042"]')
                map_img = page.locator('img[alt="Location map #0042"]')
                clue_img.wait_for(state="visible", timeout=10000)
                map_img.wait_for(state="visible", timeout=10000)
                page.wait_for_function(
                    """() => {
                        const c = document.querySelector('img[alt="Matched clue #0042"]');
                        const m = document.querySelector('img[alt="Location map #0042"]');
                        return c && m && c.complete && m.complete && c.naturalWidth > 0 && m.naturalWidth > 0;
                    }""",
                    timeout=10000,
                )
                print("Upload + Enter + Clue/Map image render (#0042): PASS")

                # Click map to enlarge -> ESC to close
                map_img.click()
                dialog = page.locator('[role="dialog"]')
                dialog.wait_for(state="visible", timeout=5000)
                page.keyboard.press("Escape")
                dialog.wait_for(state="hidden", timeout=5000)
                print("Click-to-enlarge map + ESC close: PASS")

                # Clear button
                page.get_by_role("button", name="Clear").click()
                assert page.locator('img[alt="Location map #0042"]').count() == 0
                print("Clear button reset: PASS")

                # Test 2: Clipboard Paste event (Ctrl+V equivalent) -> Enter -> #0108
                page.evaluate(
                    """(b64) => {
                        const bin = atob(b64);
                        const arr = new Uint8Array(bin.length);
                        for (let i = 0; i < bin.length; i++) arr[i] = bin.charCodeAt(i);
                        const file = new File([arr], 'pasted.png', { type: 'image/png' });
                        const dt = new DataTransfer();
                        dt.items.add(file);
                        const ev = new ClipboardEvent('paste', { clipboardData: dt, bubbles: true, cancelable: true });
                        window.dispatchEvent(ev);
                    }""",
                    b64_108,
                )
                page.get_by_text("Pasted image ready").wait_for(timeout=5000)
                page.keyboard.press("Enter")
                page.get_by_text("Entry #0108").wait_for(timeout=15000)
                print("Clipboard paste + Enter match (#0108): PASS")

                # Test 3: Negative rejection
                page.locator('input[type="file"]').set_input_files(str(neg_path))
                page.get_by_text("unrelated.png ready").wait_for(timeout=5000)
                page.keyboard.press("Enter")
                page.wait_for_function(
                    "() => { const t = document.querySelector('footer')?.textContent || ''; return t.includes('Match found') || t.includes('No reliable match found'); }",
                    timeout=15000,
                )
                footer_txt = page.locator("footer").inner_text()
                print("Negative test footer:", repr(footer_txt))
                assert "No reliable match found" in footer_txt, f"Unexpected negative footer: {footer_txt}"
                print("Negative image rejection in browser UI: PASS")

                # Test 4: Mobile viewport responsiveness (390x844)
                page.set_viewport_size({"width": 390, "height": 844})
                page.wait_for_timeout(150)
                overflow = page.evaluate("() => document.documentElement.scrollWidth > window.innerWidth")
                assert not overflow, "Horizontal overflow detected on 390px mobile viewport"
                print("Mobile viewport (390x844) layout check: PASS")

                browser.close()

            assert not console_errors, f"Browser console errors: {console_errors}"
            assert not page_errors, f"Browser page errors: {page_errors}"
            print("Zero console/page errors: PASS")
            return 0
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=4)
        except Exception:
            proc.kill()


if __name__ == "__main__":
    raise SystemExit(main())
