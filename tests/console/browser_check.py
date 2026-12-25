"""Drives the console in a real browser against the fixture server and checks its behaviour.

Start the server first: node tests/console/fixture-server.mjs
"""
import json
import urllib.request

from playwright.sync_api import expect, sync_playwright

BASE = "http://127.0.0.1:20240"
CHROME = r"C:\Program Files\Google\Chrome\Application\chrome.exe"
passed, errors = [], []


def fixture(query):
    return json.loads(urllib.request.urlopen(f"{BASE}/fixture?{query}").read())


def check(name, value):
    assert value, name
    passed.append(name)


def row(page, key):
    return page.locator(f'tr[data-key="{key}"]')


def settings(page):
    page.goto(f"{BASE}/#config/input")
    active = row(page, "input.maxActive").locator("input")
    active.fill("abc")
    expect(row(page, "input.maxActive").locator(".field-error")).to_contain_text("số nguyên")
    active.fill("999")
    expect(row(page, "input.maxActive").locator(".field-error")).to_contain_text("128")
    expect(page.locator(".save-bar .primary")).to_have_text("Tới chỗ cần sửa")
    active.fill("12")
    expect(row(page, "input.maxActive").locator(".field-error")).to_be_hidden()
    check("invalid values are reported on their row", True)
    active.focus()
    page.wait_for_timeout(2500)
    check("polling keeps focus and draft", active.evaluate("node => node === document.activeElement && node.value === '12'"))
    page.goto(f"{BASE}/#overview")
    expect(page.locator("#status .pending")).to_have_text("1 thông số chưa ghi")
    page.goto(f"{BASE}/#config/input")
    expect(active).to_have_value("12")
    check("draft survives another page", True)

    page.get_by_label("Hiện cả mục nâng cao").check()
    row(page, "input.initialBufferKiB").locator("input").fill("8192")
    row(page, "input.responseBufferKiB").locator("input").fill("4096")
    expect(page.locator("tr.invalid")).to_have_count(1)
    row(page, "input.initialBufferKiB").get_by_role("button", name="Hoàn tác").click()
    row(page, "input.responseBufferKiB").get_by_role("button", name="Hoàn tác").click()
    expect(page.locator("tr.invalid")).to_have_count(0)
    check("rules between two values are checked", True)

    row(page, "input.rules").locator("td.editor button").click()
    dialog = page.locator("dialog")
    dialog.get_by_label("Tên").fill("provider:qwen")
    dialog.get_by_label("Cùng lúc").fill("3")
    dialog.get_by_role("button", name="Nhận thay đổi").click()
    expect(row(page, "input.rules").locator("td.editor button")).to_have_text("Sửa 1 mục")
    page.get_by_role("button", name="Xem và ghi").click()
    expect(page.locator("dialog .diff tbody tr")).to_have_count(2)
    check("changes are listed before writing", True)
    page.locator("dialog").get_by_role("button", name="Ghi", exact=True).click()
    expect(page.locator(".save-bar")).to_contain_text("Không có thay đổi")
    call = [item for item in fixture("")["calls"] if item["op"] == "settings"][-1]
    check("only changed keys are written", call["values"]["input.maxActive"] == 12 and set(call["values"]) == {"input.maxActive", "input.rules"} and call["values"]["input.rules"]["provider:qwen"]["active"] == 3)
    row(page, "input.maxActive").get_by_role("button", name="Về mặc định").click()
    page.get_by_role("button", name="Xem và ghi").click()
    page.locator("dialog").get_by_role("button", name="Ghi", exact=True).click()
    expect(page.locator(".save-bar")).to_contain_text("Không có thay đổi")
    check("reset sends the key, not a value", [item for item in fixture("")["calls"] if item["op"] == "settings"][-1]["reset"] == ["input.maxActive"])

    page.goto(f"{BASE}/#config/proxy")
    row(page, "proxy.checkUrl").locator("input").fill("https://bad.test/204")
    page.get_by_role("button", name="Xem và ghi").click()
    page.locator("dialog").get_by_role("button", name="Ghi", exact=True).click()
    expect(page.locator("dialog .form-error")).to_contain_text("Không kết nối được")
    page.locator("dialog").get_by_role("button", name="Quay lại sửa").click()
    expect(row(page, "proxy.checkUrl").locator(".field-error")).to_contain_text("Không kết nối được")
    check("a refusal by the server is shown on its field", True)
    page.get_by_role("button", name="Bỏ mọi thay đổi").click()
    page.locator("dialog").get_by_role("button", name="Bỏ thay đổi").click()

    page.get_by_label("Tìm trong mọi thông số").fill("cong nhan")
    expect(row(page, "system.gatewayPort")).to_be_visible()
    check("search ignores diacritics and covers every area", True)
    page.get_by_label("Tìm trong mọi thông số").fill("")
    row_modified = page.get_by_label("Chỉ mục khác mặc định hoặc đã sửa")
    row_modified.check()
    expect(page.locator(".param-table tbody tr[data-key]")).to_have_count(1)
    check("modified filter", True)


def presets(page):
    page.goto(f"{BASE}/#presets")
    page.locator("textarea").fill('{"input.maxActive": 4, "nope.key": 1, "input.queueSize": "x"}')
    page.get_by_role("button", name="So sánh và đưa vào").click()
    dialog = page.locator("dialog")
    expect(dialog.locator(".diff tbody tr")).to_have_count(1)
    expect(dialog).to_contain_text("nope.key")
    expect(dialog).to_contain_text("Cần một số nguyên")
    dialog.get_by_role("button", name="Đưa 1 giá trị vào bản sửa").click()
    expect(row(page, "input.maxActive").locator("input")).to_have_value("4")
    check("JSON import shows differences and fills the draft", True)
    page.get_by_role("button", name="Bỏ mọi thay đổi").click()
    page.locator("dialog").get_by_role("button", name="Bỏ thay đổi").click()
    page.goto(f"{BASE}/#presets")
    page.get_by_role("button", name="So sánh và dùng").click()
    page.locator("dialog").get_by_role("button", name="Dùng").last.click()
    expect(page.locator("#toast")).to_contain_text("Đã dùng bộ")
    check("preset is compared and applied", True)


def fleets(page):
    page.goto(f"{BASE}/#fleets/new")
    page.get_by_role("button", name="Tạo nhóm").click()
    expect(page.locator(".field-error:visible")).to_have_count(4)
    page.get_by_label("Tên nhóm").fill("thu")
    page.get_by_label("Tên combo").fill("thu-combo")
    page.get_by_label("Địa chỉ API").fill("https://api.example.test/v1")
    page.get_by_label("Biến môi trường chứa khóa").fill("ANYDRIP_KEY_THU")
    page.get_by_label("Mô hình", exact=True).fill("m1\nm2")
    page.get_by_label("Số provider", exact=True).fill("80")
    page.goto(f"{BASE}/#overview")
    page.goto(f"{BASE}/#fleets/new")
    expect(page.get_by_label("Tên nhóm")).to_have_value("thu")
    page.get_by_role("button", name="Tạo nhóm").click()
    expect(page.locator(".field-error:visible")).to_contain_text("50")
    check("unfinished fleet is kept and server errors land on the field", True)
    page.get_by_label("Số provider", exact=True).fill("3")
    page.get_by_role("button", name="Tạo nhóm").click()
    expect(page.locator(".fleet-detail > header h2")).to_have_text("thu")
    expect(page.locator(".fleet-detail > header b")).to_have_text("Đủ", timeout=8000)
    call = [item for item in fixture("")["calls"] if item["op"] == "fleets" and item["action"] == "save"][-1]["fleet"]
    check("one form creates a fleet and progress reaches ready", call["count"] == 3 and call["upstream"]["models"] == ["m1", "m2"] and call["recovery"] == {})
    page.get_by_role("link", name="Sửa").click()
    page.get_by_role("button", name="Tải danh sách mô hình").click()
    page.locator("dialog").get_by_label("m3-large").check()
    page.locator("dialog").get_by_role("button", name="Dùng danh sách này").click()
    expect(page.get_by_label("Mô hình", exact=True)).to_have_value("m1\nm2\nm3-large")
    check("models offered by the provider can be ticked", True)
    page.locator("summary").click()
    override = page.locator(".fleet-form details fieldset").last.locator("input").first
    override.fill("7")
    page.get_by_role("button", name="Lưu").click()
    page.get_by_role("link", name="Sửa").click()
    expect(override).to_have_value("7")
    override.fill("")
    page.get_by_role("button", name="Lưu").click()
    expect(page.locator(".fleet-detail > header h2")).to_have_text("thu")
    call = [item for item in fixture("")["calls"] if item["op"] == "fleets" and item["action"] == "save"][-1]["fleet"]
    check("clearing an override is sent as null", list(call["recovery"].values()) == [None])


def readability(page):
    page.goto(f"{BASE}/#config/input")
    expect(page.locator("#head h1")).to_have_text("Cấu hình: Relay đầu vào")
    expect(row(page, "input.deadlineMs").locator(".unit")).to_contain_text("= 3 phút")
    heights = page.locator(".param-table tbody tr[data-key]").evaluate_all("rows => rows.map(row => row.offsetHeight)")
    check("most parameters take one line", sum(height <= 27 for height in heights) >= len(heights) * 0.7)
    row(page, "input.deadlineMs").locator("input").fill("90000")
    expect(row(page, "input.deadlineMs").locator(".unit")).to_contain_text("= 1 phút 30 giây")
    expect(row(page, "input.minGapMs").locator(".about")).to_contain_text("0: Gửi ngay")
    page.get_by_role("button", name="Xem và ghi").click()
    expect(page.locator("dialog .diff")).to_contain_text("180.000 ms (3 phút)")
    page.locator("dialog").get_by_role("button", name="Quay lại sửa").click()
    check("large times and zeros say what they mean", True)
    row(page, "input.deadlineMs").get_by_role("button", name="Hoàn tác").click()
    page.goto(f"{BASE}/#output")
    expect(page.locator(".page-output")).to_contain_text("Tự tính theo tốc độ đo được của proxy")
    check("a related setting at zero shows its meaning", True)


def replacement(page):
    fixture("scenario=degraded")
    page.goto(f"{BASE}/#fleets/f1")
    states = {key: row(page, key).locator("td").nth(1) for key in ("f1-2", "f1-3", "f1-4", "f1-5", "f1-9")}
    expect(states["f1-3"]).to_have_text("Chờ, tự chạy lại")
    expect(states["f1-4"]).to_have_text("Chờ bạn sửa khóa")
    expect(states["f1-5"]).to_have_text("Hỏng, đã dừng")
    tones = {key: cell.evaluate("cell => { const all = [cell, ...cell.querySelectorAll('*')]; return getComputedStyle(all.at(-1)).color }") for key, cell in states.items()}
    check("waiting, refused and broken providers look different", len({tones["f1-3"], tones["f1-4"], tones["f1-5"]}) == 3)
    expect(row(page, "f1-9")).to_contain_text("f1-2")
    expect(page.locator(".replacements tbody tr")).to_have_count(2)
    expect(page.locator(".replacements")).to_contain_text("f1-old-1")
    check("replacements show the old and the new provider", True)
    expect(page.locator(".fleet-detail > p.note").first).to_contain_text("5 / 5")
    order = page.locator(".fleet-detail > .table-wrap tbody tr").evaluate_all("rows => rows.map(row => row.dataset.key)")
    check("a successor stands right below the provider it replaces", order.index("f1-9") == order.index("f1-2") + 1)
    wrap = row(page, "f1-4").locator("td").nth(4).locator("span")
    check("reason and action fit at 1366", wrap.evaluate("node => node.parentElement.scrollWidth <= node.parentElement.clientWidth"))
    row(page, "f1-4").focus()
    expect(page.locator(".member-help")).to_contain_text("ANYDRIP_KEY_QWEN_4")
    row(page, "f1-3").locator("td").nth(4).click()
    expect(page.locator(".member-help")).to_contain_text("tự chạy lại")
    expect(page.locator(".member-help")).to_contain_text("Mã máy".lower())
    check("the chosen provider shows its fixed identity and what happens next", page.locator(".member-help input, .member-help button").count() == 0)


def tables(page):
    page.goto(f"{BASE}/#inventory")
    page.locator("tbody tr").nth(120).scroll_into_view_if_needed()
    wrap = page.locator(".table-wrap")
    before = wrap.evaluate("node => node.scrollTop")
    page.locator("tbody tr").nth(120).locator("input").check()
    page.wait_for_timeout(3500)
    check("reading the list keeps scroll and selection", abs(wrap.evaluate("node => node.scrollTop") - before) < 2 and page.locator("tbody tr").nth(120).locator("input").is_checked())
    page.goto(f"{BASE}/#requests")
    page.locator("tbody tr").nth(3).focus()
    page.keyboard.press("ArrowDown")
    page.wait_for_timeout(2600)
    check("polling keeps row focus", page.evaluate("document.activeElement.tagName") == "TR")
    page.keyboard.press("Enter")
    expect(page.locator(".trace-detail .bar-track")).to_have_count(8)
    expect(page.locator(".trace-detail")).to_contain_text("Suy đoán")
    check("a request opens its trace by keyboard", True)
    page.goto(f"{BASE}/#trace/khong-co")
    expect(page.locator(".page-trace .empty:visible")).to_contain_text("Không còn dữ liệu")
    page.goto(f"{BASE}/#events?level=error")
    expect(page.locator("tbody tr").first).to_contain_text("Lỗi")
    page.get_by_role("button", name="Tạm dừng cập nhật").click()
    first = page.locator("tbody tr").first.get_attribute("data-key")
    page.wait_for_timeout(6500)
    check("paused events do not move", page.locator("tbody tr").first.get_attribute("data-key") == first)


def outage(page):
    page.goto(f"{BASE}/#config/input")
    row(page, "input.queueSize").locator("input").fill("77")
    fixture("down=1")
    expect(page.locator("#banner")).to_contain_text("Mất kết nối", timeout=6000)
    expect(page.locator("#status")).to_contain_text("Mất kết nối")
    page.get_by_role("button", name="Xem và ghi").click()
    page.locator("dialog").get_by_role("button", name="Ghi", exact=True).click()
    expect(page.locator("dialog .form-error")).to_contain_text("Không kết nối được")
    page.locator("dialog").get_by_role("button", name="Quay lại sửa").click()
    expect(row(page, "input.queueSize").locator("input")).to_have_value("77")
    fixture("down=0")
    expect(page.locator("#banner")).to_be_hidden(timeout=6000)
    expect(row(page, "input.queueSize").locator("input")).to_have_value("77")
    check("server loss is announced, drafts survive, recovery is automatic", True)
    fixture("down=1")
    other = page.context.new_page()
    other.goto(BASE)
    expect(other.locator("#banner")).to_contain_text("Chưa kết nối được")
    fixture("down=0")
    expect(other.locator("#banner")).to_be_hidden(timeout=6000)
    other.close()
    check("opening while the server is down explains and recovers", True)


def main():
    with sync_playwright() as play:
        browser = play.chromium.launch(executable_path=CHROME, headless=True)
        try:
            for part in (settings, presets, fleets, readability, replacement, tables, outage):
                fixture("scenario=normal&down=0&fail=")
                page = browser.new_context(viewport={"width": 1366, "height": 768}).new_page()
                page.set_default_timeout(5000)
                page.on("pageerror", lambda error: errors.append(str(error)))
                # Remote text that ran as HTML would call alert.
                page.add_init_script("window.alert = text => console.error('alert ' + text)")
                page.on("console", lambda message: message.type == "error" and "Failed to load resource" not in message.text and errors.append(message.text))
                page.goto(BASE)
                part(page)
                print(part.__name__, "done", flush=True)
                page.context.close()
        finally:
            fixture("scenario=normal&down=0&fail=")
            browser.close()
    print("\n".join("ok  " + name for name in passed))
    assert not errors, errors
    print(len(passed), "checks passed, no browser errors")


if __name__ == "__main__":
    main()
