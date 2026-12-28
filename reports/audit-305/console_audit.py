"""Audit the live AnyDrip console in a real Chrome browser.

Visits every page/tab, records console errors, page errors, failed requests,
layout overflow and screenshots. Read-only except explicit interaction steps.
"""
import json
import sys
import time
from pathlib import Path
from playwright.sync_api import sync_playwright

BASE = sys.argv[1] if len(sys.argv) > 1 else "http://127.0.0.1:21150"
OUT = Path(sys.argv[2] if len(sys.argv) > 2 else r"C:\Users\Admin\.capy\work\anydrip-305-a\shots")
OUT.mkdir(parents=True, exist_ok=True)
CHROME = r"C:\Program Files\Google\Chrome\Application\chrome.exe"

PAGES = [
    "overview", "input", "input/config", "router", "router/config", "output", "output/config",
    "requests", "charts", "fleets", "fleets/new", "fleets/config", "optimize",
    "supply", "supply/config", "inventory", "sources", "trace", "events",
    "config", "presets", "system", "system/config",
]

LAYOUT = """() => {
  const found = [], view = document.querySelector('#view');
  if (document.documentElement.scrollWidth > innerWidth) found.push('page scrolls sideways ' + document.documentElement.scrollWidth + '>' + innerWidth);
  if (view && view.scrollWidth > view.clientWidth + 1) found.push('view scrolls sideways ' + view.scrollWidth + '>' + view.clientWidth);
  const bar = document.querySelector('#status');
  if (bar && bar.scrollWidth > bar.clientWidth + 1) found.push('status bar cut ' + bar.scrollWidth + '>' + bar.clientWidth);
  return found;
}"""

SETTLE = """() => !document.body.innerText.includes('Đang đọc')"""


def main():
    report = {"base": BASE, "pages": {}, "interactions": [], "console": [], "pageerrors": [], "failed": []}
    with sync_playwright() as play:
        browser = play.chromium.launch(executable_path=CHROME, headless=True)
        for width, height in ((1366, 768), (1920, 1080)):
            for theme in ("light", "dark"):
                context = browser.new_context(viewport={"width": width, "height": height}, color_scheme=theme)
                context.add_init_script(f"localStorage.setItem('anydrip.theme', '{theme}')")
                page = context.new_page()
                page.on("console", lambda m: m.type in ("error", "warning") and report["console"].append({"page": page.url, "type": m.type, "text": m.text}))
                page.on("pageerror", lambda e: report["pageerrors"].append({"page": page.url, "error": str(e)}))
                page.on("requestfailed", lambda r: report["failed"].append({"page": page.url, "url": r.url, "failure": r.failure}))
                for name in PAGES:
                    page.goto(f"{BASE}/#{name}")
                    try:
                        page.wait_for_function(SETTLE, timeout=8000)
                    except Exception:
                        report["pages"].setdefault(name, {})["still_loading"] = True
                    page.wait_for_timeout(400)
                    key = f"{name}@{width}x{height}-{theme}"
                    problems = page.evaluate(LAYOUT)
                    if problems:
                        report["pages"].setdefault(name, {})["layout"] = problems
                    if width == 1366 and theme == "light":
                        page.screenshot(path=str(OUT / f"{name.replace('/', '_')}-{width}-{theme}.png"), full_page=False)
                    if width == 1920 and theme == "dark":
                        page.screenshot(path=str(OUT / f"{name.replace('/', '_')}-{width}-{theme}.png"), full_page=False)
                context.close()
        browser.close()
    (OUT / "report.json").write_text(json.dumps(report, indent=1, ensure_ascii=False), encoding="utf-8")
    print(json.dumps({k: (v if k != "pages" else {p: d for p, d in v.items() if d}) for k, v in report.items()}, indent=1, ensure_ascii=False))


if __name__ == "__main__":
    main()
