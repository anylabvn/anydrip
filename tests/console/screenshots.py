"""Captures every console page from the fixture server in both themes and sizes, and reports layout and console errors.

python tests/console/screenshots.py OUTPUT_DIR [scenario] [page,page] [WIDTHxHEIGHT,...]
"""
import os
import sys
import urllib.request
from pathlib import Path

from playwright.sync_api import sync_playwright

BASE = os.environ.get("ANYDRIP_FIXTURE_BASE", "http://127.0.0.1:20240")
CHROME = r"C:\Program Files\Google\Chrome\Application\chrome.exe"
PAGES = {
    "overview": "overview", "input": "input", "router": "router", "output": "output", "requests": "requests", "charts": "charts",
    "fleets": "fleets", "fleet-detail": "fleets/f1", "fleet-new": "fleets/new", "fleet-edit": "fleets/f1/edit", "optimize": "optimize", "supply": "supply",
    "inventory": "inventory", "sources": "sources", "trace": "trace", "events": "events",
    "config": "config", "config-search": "config", "presets": "presets", "system": "system",
    "input-config": "input/config", "router-config": "router/config", "output-config": "output/config",
    "supply-config": "supply/config", "fleets-config": "fleets/config", "system-config": "system/config",
}
# Reports anything that sticks out sideways. Pages flow and scroll down inside #view by design.
LAYOUT = """() => {
  const found = [], view = document.querySelector('#view');
  if (document.documentElement.scrollWidth > innerWidth) found.push('page scrolls sideways');
  if (view.scrollWidth > view.clientWidth + 1) found.push('view scrolls sideways ' + view.scrollWidth + '>' + view.clientWidth);
  const bar = document.querySelector('#status');
  if (bar.scrollWidth > bar.clientWidth + 1) found.push('status bar cut ' + bar.scrollWidth + '>' + bar.clientWidth);
  return found;
}"""

# The pages paint the data once the console's own read returns; a fixed wait catches
# some of them mid-load. Wait for the loading text to disappear instead.
SETTLE = """() => !document.body.innerText.includes('Đang đọc')"""


def settle(page):
    try:
        page.wait_for_function(SETTLE, timeout=8000)
    except Exception:
        print("STILL LOADING", page.url)
    page.wait_for_timeout(250)


def main():
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    scenario = sys.argv[2] if len(sys.argv) > 2 else "normal"
    names = sys.argv[3].split(",") if len(sys.argv) > 3 and sys.argv[3] else list(PAGES)
    sizes = [tuple(map(int, size.split("x"))) for size in (sys.argv[4] if len(sys.argv) > 4 else "1366x768,1920x1080").split(",")]
    urllib.request.urlopen(f"{BASE}/fixture?scenario={scenario}&down=0&fail=").read()
    with sync_playwright() as play:
        browser = play.chromium.launch(executable_path=CHROME, headless=True)
        for width, height in sizes:
            for theme in ("dark", "light"):
                context = browser.new_context(viewport={"width": width, "height": height}, color_scheme=theme)
                context.add_init_script(f"localStorage.setItem('anydrip.theme', '{theme}')")
                page = context.new_page()
                page.on("console", lambda message: message.type in ("error", "warning") and print("CONSOLE", message.text))
                page.on("pageerror", lambda error: print("PAGE ERROR", error))
                for name in names:
                    page.goto(f"{BASE}/#{PAGES[name]}")
                    settle(page)
                    if name == "trace" and scenario != "empty":
                        page.locator(".trace-list tbody tr").nth(5).click()
                        settle(page)
                    if name == "config-search":
                        page.locator(".toolbar input[type=search]").fill("thoi gian cho")
                    for problem in page.evaluate(LAYOUT):
                        print(name, width, theme, problem)
                    page.screenshot(path=out / f"{name}-{width}-{theme}{'' if scenario == 'normal' else '-' + scenario}.png")
                context.close()
        browser.close()


if __name__ == "__main__":
    main()
