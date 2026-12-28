"""Console interaction audit part 1: overview, stage pages, requests, charts, fleets."""
import json
import sys
import time
from pathlib import Path
from playwright.sync_api import sync_playwright, expect

BASE = "http://127.0.0.1:21150"
OUT = Path(r"C:\Users\Admin\.capy\work\anydrip-305-a\shots")
CHROME = r"C:\Program Files\Google\Chrome\Application\chrome.exe"
results = []
console = []
pageerrors = []
failed = []


def check(name, fn):
    try:
        fn()
        results.append({"name": name, "ok": True})
        print("PASS", name, flush=True)
    except Exception as e:
        results.append({"name": name, "ok": False, "error": str(e)[:500]})
        print("FAIL", name, str(e)[:300], flush=True)


def main():
    with sync_playwright() as play:
        browser = play.chromium.launch(executable_path=CHROME, headless=True)
        context = browser.new_context(viewport={"width": 1366, "height": 768}, accept_downloads=True)
        page = context.new_page()
        page.on("console", lambda m: m.type in ("error", "warning") and console.append({"type": m.type, "text": m.text, "url": page.url}))
        page.on("pageerror", lambda e: pageerrors.append({"error": str(e), "url": page.url}))
        page.on("requestfailed", lambda r: failed.append({"url": r.url, "failure": r.failure}))
        page.goto(BASE + "/#overview")
        page.wait_for_function("() => !document.body.innerText.includes('Đang đọc')", timeout=10000)
        page.wait_for_timeout(500)

        def overview():
            assert page.locator(".pills .pill").count() == 5, "5 pills"
            assert page.locator(".card-metric").count() == 6, "6 cards"
            assert page.locator(".section-toggle").count() == 5, "5 sections"
            page.locator(".section-toggle").first.click()
            page.wait_for_timeout(200)
            assert page.locator(".section .rows").first.is_hidden(), "section collapses"
            page.locator(".section-toggle").first.click()
            page.wait_for_timeout(200)
            assert page.locator(".section .rows").first.is_visible(), "section expands"
        check("overview pills/cards/sections", overview)

        def layout():
            page.locator(".layout-toggle").nth(1).click()
            page.wait_for_timeout(300)
            assert page.locator(".pane-box").count() == 2, "2 panes"
            page.locator(".pane-box").nth(1).locator(".pane-select").click()
            page.locator(".pane-box").nth(1).locator(".pane-menu").get_by_role("menuitem", name="Yêu cầu", exact=True).click()
            page.wait_for_timeout(300)
            assert page.locator(".pane-box").nth(1).get_attribute("data-page") == "requests", "pane switched"
            page.locator(".pane-box").nth(1).locator(".pane-win").last.click()
            page.wait_for_timeout(300)
            assert page.locator(".pane-box").count() == 1, "back to 1 pane"
        check("layout panes", layout)

        def theme():
            page.locator("#theme-menu").click()
            page.locator("#theme-menu-list").get_by_role("menuitemradio", name="Tối").click()
            page.wait_for_timeout(200)
            assert page.evaluate("document.documentElement.dataset.theme") == "dark", "dark theme"
            page.locator("#theme-menu").click()
            page.locator("#theme-menu-list").get_by_role("menuitemradio", name="Sáng").click()
            page.wait_for_timeout(200)
            assert page.evaluate("document.documentElement.dataset.theme") == "light", "light theme"
        check("theme menu", theme)

        def config_menu():
            page.locator("#config-menu").click()
            page.locator("#config-menu-list").get_by_role("menuitem", name="Đọc tất cả").click()
            page.wait_for_timeout(500)
            assert "Đã đọc lại thông số" in page.locator("#toast").inner_text(), "toast read all"
        check("config menu read all", config_menu)

        def input_page():
            page.goto(BASE + "/#input")
            page.wait_for_function("() => !document.body.innerText.includes('Đang đọc')", timeout=8000)
            page.wait_for_timeout(300)
            assert page.locator(".hop-page .pills .pill").count() == 1, "1 pill"
            page.get_by_role("link", name="Cấu hình", exact=True).click()
            page.wait_for_timeout(400)
            assert page.locator("#head h1").inner_text() == "Cấu hình: Relay đầu vào", "config title"
            search = page.get_by_label("Tìm trong thông số")
            search.fill("cong nhan")
            page.wait_for_timeout(200)
            assert page.locator(".param[data-key]").count() == 0, "stage search stays inside stage"
            search.fill("")
            row = page.locator('.param[data-key="input.maxActive"]')
            row.locator("input").fill("12")
            page.wait_for_timeout(200)
            assert "1 thông số chưa ghi" in page.locator("#status").inner_text(), "pending count"
            page.get_by_role("button", name="Xem và ghi").click()
            page.wait_for_timeout(300)
            dialog = page.locator("dialog")
            assert dialog.locator(".diff tbody tr").count() == 1, "diff row"
            dialog.get_by_role("button", name="Ghi", exact=True).click()
            page.wait_for_timeout(800)
            assert "Không có thay đổi" in page.locator(".save-bar").inner_text(), "saved"
            row.get_by_role("button", name="Về mặc định").click()
            page.wait_for_timeout(200)
            page.get_by_role("button", name="Xem và ghi").click()
            page.wait_for_timeout(300)
            page.locator("dialog").get_by_role("button", name="Ghi", exact=True).click()
            page.wait_for_timeout(800)
            assert "Không có thay đổi" in page.locator(".save-bar").inner_text(), "reset saved"
        check("input page config edit/reset", input_page)

        def stage_pages():
            for name, title in (("router", "9Router"), ("output", "Relay đầu ra")):
                page.goto(BASE + "/#" + name)
                page.wait_for_function("() => !document.body.innerText.includes('Đang đọc')", timeout=8000)
                page.wait_for_timeout(300)
                assert page.locator(".hop-page .pills .pill").count() == 1, name + " pill"
                page.get_by_role("link", name="Cấu hình", exact=True).click()
                page.wait_for_timeout(400)
                assert page.locator("#head h1").inner_text().startswith("Cấu hình:"), name + " config"
                assert page.locator(".param[data-key]").count() > 0, name + " params"
        check("router/output pages", stage_pages)

        def requests_page():
            page.goto(BASE + "/#requests")
            page.wait_for_function("() => !document.body.innerText.includes('Đang đọc')", timeout=8000)
            page.wait_for_timeout(400)
            assert page.locator(".requests-page .pills .pill").count() == 4, "4 pills"
            for tab in ("Đang chạy", "Lỗi", "Xong", "Tất cả"):
                page.locator(".requests-page .tabs .tab", has_text=tab).click()
                page.wait_for_timeout(300)
                assert page.locator(".requests-page .tabs .tab[aria-current]").inner_text() == tab, "tab " + tab
            page.get_by_label("Tìm yêu cầu").fill("circuit")
            page.wait_for_timeout(300)
            rows = page.locator("tbody tr")
            assert rows.count() >= 1, "search finds rows"
            rows.first.click()
            page.wait_for_timeout(600)
            assert "#trace/" in page.url, "row opens trace"
        check("requests page tabs/search/open", requests_page)

        def charts_page():
            page.goto(BASE + "/#charts")
            page.wait_for_function("() => !document.body.innerText.includes('Đang đọc')", timeout=8000)
            page.wait_for_timeout(400)
            assert page.locator(".charts-page .chart").count() == 5, "5 charts"
            page.locator(".charts-page select").select_option("300")
            page.wait_for_timeout(300)
            page.get_by_role("button", name="Tạm dừng", exact=True).click()
            page.wait_for_timeout(200)
            assert page.get_by_role("button", name="Tiếp tục", exact=True).is_visible(), "resume button"
            page.get_by_role("button", name="Tiếp tục", exact=True).click()
            page.wait_for_timeout(200)
            with page.expect_download(timeout=5000) as dl:
                page.get_by_role("button", name="Xuất CSV", exact=True).click()
            path = dl.value.path()
            assert path and Path(path).stat().st_size > 0, "csv downloaded"
        check("charts page controls/export", charts_page)

        def fleets_page():
            page.goto(BASE + "/#fleets")
            page.wait_for_function("() => !document.body.innerText.includes('Đang đọc')", timeout=8000)
            page.wait_for_timeout(400)
            assert page.locator(".fleets .pills .pill").count() == 5, "5 pills"
            page.locator(".tabs .tab", has_text="Cấu hình chung").click()
            page.wait_for_timeout(400)
            assert page.locator("#head h1").inner_text() == "Cấu hình: Nhóm provider", "fleet config"
            page.get_by_role("link", name="Các nhóm", exact=True).click()
            page.wait_for_timeout(400)
            page.locator("tbody tr").first.click()
            page.wait_for_timeout(600)
            assert "#fleets/" in page.url, "fleet detail opened"
            assert page.locator(".fleet-detail .stat-cards").count() == 1, "stat cards"
            assert page.locator(".fleet-detail .pool-map .slot").count() >= 3, "pool slots"
            rows = page.locator(".fleet-detail > .table-wrap tbody tr")
            assert rows.count() >= 3, "member rows"
            rows.first.focus()
            page.wait_for_timeout(200)
            assert page.locator(".member-help").is_visible(), "member help"
            page.get_by_role("link", name="Sửa").click()
            page.wait_for_timeout(500)
            assert page.get_by_label("Tên nhóm").is_visible(), "edit form"
            page.goto(BASE + "/#fleets")
            page.wait_for_timeout(400)
        check("fleets list/detail/edit", fleets_page)

        def fleet_create_remove():
            page.goto(BASE + "/#fleets/new")
            page.wait_for_timeout(500)
            page.get_by_role("button", name="Tạo nhóm").click()
            page.wait_for_timeout(300)
            assert page.locator(".field-error:visible").count() >= 3, "validation errors"
            page.get_by_label("Tên nhóm").fill("UIFleet")
            page.get_by_label("Địa chỉ API").fill("http://127.0.0.1:21300/v1")
            page.get_by_label("Biến môi trường chứa khóa").fill("ANYDRIP_KEY_LAB")
            page.get_by_label("Mô hình", exact=True).fill("org/model/slash")
            page.get_by_label("Số provider trong pool", exact=True).fill("1")
            page.get_by_role("button", name="Tạo nhóm").click()
            page.wait_for_timeout(800)
            assert "#fleets/" in page.url, "created fleet detail"
            assert page.locator(".fleet-detail > header h2").inner_text() == "UIFleet", "fleet name"
            page.wait_for_timeout(4000)
            page.screenshot(path=str(OUT / "ui-fleet-detail.png"))
            page.get_by_role("button", name="Xóa").click()
            page.wait_for_timeout(300)
            page.locator("dialog").get_by_role("button", name="Xóa", exact=True).click()
            page.wait_for_timeout(1200)
            assert page.url.endswith("#fleets"), "back to fleets after remove"
            assert "UIFleet" not in page.locator("#view").inner_text(), "fleet removed from list"
        check("fleet create/remove via UI", fleet_create_remove)

        context.close()
        browser.close()
    report = {"results": results, "console": console, "pageerrors": pageerrors, "failed": failed}
    (OUT / "interact1.json").write_text(json.dumps(report, indent=1, ensure_ascii=False), encoding="utf-8")
    print("console errors:", len(console), "pageerrors:", len(pageerrors), "failed:", len(failed))
    for c in console[:10]:
        print("CONSOLE", c)
    for e in pageerrors[:10]:
        print("PAGEERROR", e)
    for f in failed[:10]:
        print("FAILED", f)


if __name__ == "__main__":
    main()
