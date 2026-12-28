"""Console interaction audit part 2: optimize, supply, inventory, sources, trace, events, config, presets, system, topbar."""
import json
import sys
import time
from pathlib import Path
from playwright.sync_api import sync_playwright

BASE = "http://127.0.0.1:21150"
OUT = Path(r"C:\Users\Admin\.capy\work\anydrip-305-a\shots")
CHROME = r"C:\Program Files\Google\Chrome\Application\chrome.exe"
results, console, pageerrors, failed = [], [], [], []


def check(name, fn):
    try:
        fn()
        results.append({"name": name, "ok": True})
        print("PASS", name, flush=True)
    except Exception as e:
        results.append({"name": name, "ok": False, "error": str(e)[:500]})
        print("FAIL", name, str(e)[:300], flush=True)


def settle(page, ms=600):
    try:
        page.wait_for_function("() => !document.body.innerText.includes('Đang đọc')", timeout=8000)
    except Exception:
        pass
    page.wait_for_timeout(ms)


def main():
    with sync_playwright() as play:
        browser = play.chromium.launch(executable_path=CHROME, headless=True)
        context = browser.new_context(viewport={"width": 1366, "height": 768}, accept_downloads=True)
        page = context.new_page()
        page.on("console", lambda m: m.type in ("error", "warning") and console.append({"type": m.type, "text": m.text, "url": page.url}))
        page.on("pageerror", lambda e: pageerrors.append({"error": str(e), "url": page.url}))
        page.on("requestfailed", lambda r: failed.append({"url": r.url, "failure": r.failure}))

        def optimize():
            page.goto(BASE + "/#optimize")
            settle(page)
            assert page.locator("#head h1").inner_text() == "Phương án tối ưu", "title"
            assert page.locator(".advice-list").count() == 1, "advice list"
            fields = page.locator(".calc-field input")
            assert fields.count() >= 2, "calculator fields"
            fields.nth(0).fill("10")
            fields.nth(1).fill("2000")
            page.wait_for_timeout(300)
            assert "20" in page.locator(".calculator .facts").inner_text(), "calculator facts"
            page.get_by_role("button", name="Đưa thông số vào bản sửa").click()
            page.wait_for_timeout(400)
            assert page.locator("dialog").is_visible(), "review dialog"
            page.locator("dialog").get_by_role("button", name="Quay lại sửa").click()
            page.wait_for_timeout(300)
            assert "thông số chưa ghi" in page.locator("#status").inner_text(), "pending draft"
            page.get_by_role("button", name="Bỏ mọi thay đổi").click()
            page.wait_for_timeout(300)
            page.locator("dialog").get_by_role("button", name="Bỏ thay đổi").click()
            page.wait_for_timeout(300)
        check("optimize page calculator/advice", optimize)

        def supply():
            page.goto(BASE + "/#supply")
            settle(page)
            assert page.locator(".hop-page .pills .pill").count() >= 1, "supply pills"
            page.get_by_role("link", name="Cấu hình", exact=True).click()
            page.wait_for_timeout(400)
            assert page.locator("#head h1").inner_text() == "Cấu hình: Cung cấp proxy", "supply config title"
            assert page.locator('.param[data-key="proxy.checkUrl"]').count() == 1, "checkUrl param"
        check("supply page tabs/config", supply)

        def inventory():
            page.goto(BASE + "/#inventory")
            settle(page)
            assert page.locator(".inventory .pills .pill").count() == 4, "4 pills"
            page.get_by_label("Tìm địa chỉ").fill("21306")
            page.wait_for_timeout(900)
            rows = page.locator("tbody tr")
            assert rows.count() == 1, "search narrows to 1 row"
            rows.first.locator("input[type=checkbox]").check()
            page.wait_for_timeout(300)
            assert page.get_by_role("button", name="Chặn").is_enabled(), "bulk block enabled"
            page.get_by_role("button", name="Chặn").click()
            page.wait_for_timeout(300)
            page.locator("dialog").get_by_role("button", name="Chặn", exact=True).click()
            page.wait_for_timeout(1200)
            assert "Đã chặn" in page.locator("#toast").inner_text(), "blocked toast"
            page.get_by_label("Tìm địa chỉ").fill("21306")
            page.wait_for_timeout(900)
            rows = page.locator("tbody tr")
            rows.first.locator("input[type=checkbox]").check()
            page.wait_for_timeout(200)
            page.get_by_role("button", name="Cho phép").click()
            page.wait_for_timeout(1200)
            assert "Đã cho phép" in page.locator("#toast").inner_text(), "allowed toast"
            page.get_by_role("button", name="Thêm proxy").click()
            page.wait_for_timeout(300)
            assert page.locator("dialog").is_visible(), "add dialog"
            page.locator("dialog").get_by_role("button", name="Bỏ qua").click()
            page.wait_for_timeout(200)
            page.get_by_label("Tìm địa chỉ").fill("")
            page.wait_for_timeout(800)
        check("inventory filters/bulk block-allow/add dialog", inventory)

        def sources():
            page.goto(BASE + "/#sources")
            settle(page)
            assert page.locator(".sources-page .pills .pill").count() == 3, "3 pills"
            page.get_by_role("button", name="Thêm nguồn").click()
            page.wait_for_timeout(300)
            dialog = page.locator("dialog")
            dialog.get_by_label("Tên").fill("ui-src")
            dialog.get_by_label("Địa chỉ danh sách").fill("http://127.0.0.1:21304/proxies.txt")
            dialog.get_by_role("button", name="Lưu").click()
            page.wait_for_timeout(1000)
            assert "Đã lưu nguồn" in page.locator("#toast").inner_text(), "source saved"
            row = page.locator('tr[data-key="ui-src"]')
            assert row.count() == 1, "source row"
            row.get_by_role("button", name="Tải").click()
            page.wait_for_timeout(1200)
            row.get_by_role("button", name="Xóa").click()
            page.wait_for_timeout(300)
            page.locator("dialog").get_by_role("button", name="Xóa", exact=True).click()
            page.wait_for_timeout(1000)
            assert page.locator('tr[data-key="ui-src"]').count() == 0, "source removed"
        check("sources add/fetch/remove", sources)

        def trace():
            page.goto(BASE + "/#trace")
            settle(page)
            rows = page.locator(".trace-list tbody tr")
            assert rows.count() >= 1, "trace list rows"
            rows.first.click()
            page.wait_for_timeout(800)
            assert page.locator(".trace-detail").count() == 1, "trace detail"
            assert page.locator(".trace-detail .rows .row").count() >= 4, "trace rows"
            assert page.locator(".trace-detail table tbody tr").count() >= 1, "trace spans"
            page.get_by_label("Mã yêu cầu").fill("nonexistent-id")
            page.get_by_label("Mã yêu cầu").press("Enter")
            page.wait_for_timeout(500)
        check("trace list/detail/search", trace)

        def events():
            page.goto(BASE + "/#events")
            settle(page)
            assert page.locator(".events-page .pills .pill").count() == 3, "3 pills"
            for tab in ("Lỗi", "Cảnh báo", "Thông tin", "Mọi mức"):
                page.locator(".events-page .tabs .tab", has_text=tab).click()
                page.wait_for_timeout(400)
                assert page.locator(".events-page .tabs .tab[aria-current]").inner_text() == tab, "tab " + tab
            rows = page.locator("tbody tr")
            assert rows.count() >= 1, "event rows"
            rows.first.click()
            page.wait_for_timeout(400)
            assert page.locator(".event-detail, .detail, .events-page .rows").count() >= 1, "event detail"
        check("events tabs/row detail", events)

        def config():
            page.goto(BASE + "/#config")
            settle(page)
            search = page.get_by_label("Tìm trong mọi thông số")
            search.fill("cong nhan")
            page.wait_for_timeout(300)
            assert page.locator('.param[data-key="system.gatewayPort"]').is_visible(), "diacritic search finds gatewayPort"
            search.fill("")
            page.wait_for_timeout(300)
            page.get_by_label("Chỉ mục khác mặc định hoặc đã sửa").check()
            page.wait_for_timeout(300)
            assert page.locator(".param[data-key]").count() >= 1, "modified filter shows changed keys"
            page.get_by_label("Chỉ mục khác mặc định hoặc đã sửa").uncheck()
            page.wait_for_timeout(300)
            row = page.locator('.param[data-key="input.deadlineMs"]')
            row.locator("input").fill("90000")
            page.wait_for_timeout(200)
            assert "1 phút 30 giây" in row.locator(".unit").inner_text(), "unit updates"
            row.get_by_role("button", name="Hoàn tác").click()
            page.wait_for_timeout(200)
            assert "Không có thay đổi" in page.locator(".save-bar").inner_text(), "reverted"
        check("config search/filter/edit/revert", config)

        def presets():
            page.goto(BASE + "/#presets")
            settle(page)
            page.get_by_role("button", name="Lưu giá trị đang dùng").click()
            page.wait_for_timeout(300)
            page.locator("dialog").get_by_label("Tên").fill("ui-preset")
            page.locator("dialog").get_by_role("button", name="Lưu").click()
            page.wait_for_timeout(800)
            assert "Đã lưu bộ giá trị" in page.locator("#toast").inner_text(), "preset saved"
            assert page.locator('tr[data-key="ui-preset"]').count() == 1, "preset row"
            page.get_by_label("Nội dung JSON").fill('{"input.maxActive": 4, "nope.key": 1}')
            page.get_by_role("button", name="So sánh và đưa vào").click()
            page.wait_for_timeout(400)
            dialog = page.locator("dialog")
            assert "nope.key" in dialog.inner_text(), "unknown key shown"
            dialog.get_by_role("button", name="Đưa 1 giá trị vào bản sửa").click()
            page.wait_for_timeout(600)
            assert "1 thông số chưa ghi" in page.locator("#status").inner_text(), "draft filled"
            page.get_by_role("button", name="Bỏ mọi thay đổi").click()
            page.wait_for_timeout(300)
            page.locator("dialog").get_by_role("button", name="Bỏ thay đổi").click()
            page.wait_for_timeout(300)
            page.goto(BASE + "/#presets")
            settle(page)
            page.locator('tr[data-key="ui-preset"]').get_by_role("button", name="So sánh và dùng").click()
            page.wait_for_timeout(400)
            page.locator("dialog").get_by_role("button", name="Dùng", exact=False).last.click()
            page.wait_for_timeout(1000)
            assert "Đã dùng bộ" in page.locator("#toast").inner_text(), "preset applied"
            page.goto(BASE + "/#presets")
            settle(page)
            page.locator('tr[data-key="ui-preset"]').get_by_role("button", name="Xóa").click()
            page.wait_for_timeout(300)
            page.locator("dialog").get_by_role("button", name="Xóa", exact=True).click()
            page.wait_for_timeout(800)
            assert page.locator('tr[data-key="ui-preset"]').count() == 0, "preset removed"
        check("presets save/import/apply/remove", presets)

        def system():
            page.goto(BASE + "/#system")
            settle(page)
            assert page.locator(".hop-page .pills .pill").count() == 3, "3 pills"
            pane_text = page.locator(".pane", has_text="9Router").first.inner_text()
            assert "Đang chạy" in pane_text, "9Router running"
            settings_text = page.locator(".pane", has_text="Thông số liên quan").inner_text()
            assert "Cổng của 9Router" in settings_text, "settings pane"
            page.get_by_role("button", name="Tìm bản mới").click()
            page.wait_for_timeout(4000)
            page.get_by_role("button", name="Khởi động lại 9Router").click()
            page.wait_for_timeout(300)
            page.locator("dialog").get_by_role("button", name="Khởi động lại 9Router", exact=True).click()
            page.wait_for_timeout(9000)
            assert "Đang chạy" in page.locator(".pane", has_text="9Router").first.inner_text(), "9Router restarted"
            page.get_by_role("button", name="Dừng", exact=True).click()
            page.wait_for_timeout(300)
            page.locator("dialog").get_by_role("button", name="Dừng", exact=True).click()
            page.wait_for_timeout(5000)
            assert "Đã dừng" in page.locator(".pane", has_text="9Router").first.inner_text(), "9Router stopped"
            page.get_by_role("button", name="Chạy", exact=True).click()
            page.wait_for_timeout(9000)
            assert "Đang chạy" in page.locator(".pane", has_text="9Router").first.inner_text(), "9Router started"
            page.get_by_role("button", name="Đăng nhập").click()
            page.wait_for_timeout(300)
            assert page.locator("dialog").is_visible(), "login dialog"
            page.locator("dialog").get_by_role("button", name="Bỏ qua").click()
            page.wait_for_timeout(200)
            page.get_by_role("button", name="Khởi động lại AnyDrip").click()
            page.wait_for_timeout(300)
            page.locator("dialog").get_by_role("button", name="Khởi động lại AnyDrip", exact=True).click()
            page.wait_for_timeout(4000)
            page.goto(BASE + "/#system")
            settle(page, 1500)
            assert "Đang chạy" in page.locator(".pane", has_text="9Router").first.inner_text(), "gateway restarted"
        check("system page runtime controls", system)

        def topbar():
            page.goto(BASE + "/#overview")
            settle(page)
            page.locator("#conn-select").select_option("gateway")
            page.wait_for_timeout(400)
            assert page.url.endswith("#system"), "conn select gateway -> system"
            page.locator("#conn-select").select_option("router")
            page.wait_for_timeout(400)
            assert page.url.endswith("#router"), "conn select router -> router"
            page.goto(BASE + "/#overview")
            settle(page)
            page.locator("#pause-input").click()
            page.wait_for_timeout(300)
            page.locator("dialog").get_by_role("button", name="Tạm dừng", exact=True).click()
            page.wait_for_timeout(800)
            assert "Nhận lại yêu cầu" in page.locator("#pause-input").inner_text(), "paused label"
            page.locator("#pause-input").click()
            page.wait_for_timeout(300)
            page.locator("dialog").get_by_role("button", name="Tạm dừng", exact=True).click()
            page.wait_for_timeout(800)
            assert "Tạm dừng nhận" in page.locator("#pause-input").inner_text(), "resumed label"
            page.locator("#quick-stop").click()
            page.wait_for_timeout(300)
            page.locator("dialog").get_by_role("button", name="Dừng nhanh", exact=True).click()
            page.wait_for_timeout(1500)
            assert "Chạy tiếp" in page.locator("#quick-stop").inner_text(), "quick stop label"
            page.locator("#quick-stop").click()
            page.wait_for_timeout(1500)
            assert "Dừng nhanh" in page.locator("#quick-stop").inner_text(), "quick resume label"
        check("topbar conn/pause/quick-stop", topbar)

        context.close()
        browser.close()
    report = {"results": results, "console": console, "pageerrors": pageerrors, "failed": failed}
    (OUT / "interact2.json").write_text(json.dumps(report, indent=1, ensure_ascii=False), encoding="utf-8")
    print("console errors:", len(console), "pageerrors:", len(pageerrors), "failed:", len(failed))
    for c in console[:10]:
        print("CONSOLE", c)
    for e in pageerrors[:10]:
        print("PAGEERROR", e)
    for f in failed[:10]:
        print("FAILED", f)


if __name__ == "__main__":
    main()
