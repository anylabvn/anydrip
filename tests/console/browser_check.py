"""Drives the console in a real browser against the fixture server and checks its behaviour.

Start the server first: node tests/console/fixture-server.mjs
"""
import json
import os
import re
import subprocess
import urllib.request
from pathlib import Path

from playwright.sync_api import expect, sync_playwright

BASE = os.environ.get("ANYDRIP_FIXTURE_BASE", "http://127.0.0.1:20240")
CHROME = r"C:\Program Files\Google\Chrome\Application\chrome.exe"
passed, errors = [], []


def fixture(query):
    return json.loads(urllib.request.urlopen(f"{BASE}/fixture?{query}").read())


def check(name, value):
    assert value, name
    passed.append(name)


def row(page, key):
    return page.locator(f'tr[data-key="{key}"]')


def param(page, key):
    return page.locator(f'.param[data-key="{key}"]')


def cell(page, key, index):
    return row(page, key).locator("td").nth(index)


def settings(page):
    page.goto(f"{BASE}/#input/config")
    active = param(page, "input.maxActive").locator("input")
    active.fill("abc")
    expect(param(page, "input.maxActive").locator(".field-error")).to_contain_text("số nguyên")
    active.fill("999")
    expect(param(page, "input.maxActive").locator(".field-error")).to_contain_text("128")
    expect(page.locator(".save-bar .primary")).to_have_text("Tới chỗ cần sửa")
    active.fill("12")
    expect(param(page, "input.maxActive").locator(".field-error")).to_be_hidden()
    check("invalid values are reported on their row", True)
    active.focus()
    page.wait_for_timeout(2500)
    check("polling keeps focus and draft", active.evaluate("node => node === document.activeElement && node.value === '12'"))
    page.goto(f"{BASE}/#overview")
    expect(page.locator("#status .pending")).to_have_text("1 thông số chưa ghi")
    page.goto(f"{BASE}/#input/config")
    expect(active).to_have_value("12")
    check("draft survives another page", True)

    page.get_by_label("Hiện cả mục nâng cao").check()
    param(page, "input.initialBufferKiB").locator("input").fill("8192")
    param(page, "input.responseBufferKiB").locator("input").fill("4096")
    expect(page.locator(".param.invalid")).to_have_count(1)
    param(page, "input.initialBufferKiB").get_by_role("button", name="Hoàn tác").click()
    param(page, "input.responseBufferKiB").get_by_role("button", name="Hoàn tác").click()
    expect(page.locator(".param.invalid")).to_have_count(0)
    check("rules between two values are checked", True)

    param(page, "input.rules").locator(".editor button").click()
    dialog = page.locator("dialog")
    dialog.get_by_label("Tên").fill("provider:opencode")
    dialog.get_by_label("Cùng lúc").fill("3")
    dialog.get_by_role("button", name="Nhận thay đổi").click()
    expect(param(page, "input.rules").locator(".editor button")).to_have_text("Sửa 1 mục")
    page.get_by_role("button", name="Xem và ghi").click()
    expect(page.locator("dialog .diff tbody tr")).to_have_count(2)
    check("changes are listed before writing", True)
    page.locator("dialog").get_by_role("button", name="Ghi", exact=True).click()
    expect(page.locator(".save-bar")).to_contain_text("Không có thay đổi")
    call = [item for item in fixture("")["calls"] if item["op"] == "settings"][-1]
    check("only changed keys are written", call["values"]["input.maxActive"] == 12 and set(call["values"]) == {"input.maxActive", "input.rules"} and call["values"]["input.rules"]["provider:opencode"]["active"] == 3)
    param(page, "input.maxActive").get_by_role("button", name="Về mặc định").click()
    page.get_by_role("button", name="Xem và ghi").click()
    page.locator("dialog").get_by_role("button", name="Ghi", exact=True).click()
    expect(page.locator(".save-bar")).to_contain_text("Không có thay đổi")
    check("reset sends the key, not a value", [item for item in fixture("")["calls"] if item["op"] == "settings"][-1]["reset"] == ["input.maxActive"])

    page.goto(f"{BASE}/#supply/config")
    param(page, "proxy.checkUrl").locator("input").fill("https://bad.test/204")
    page.get_by_role("button", name="Xem và ghi").click()
    page.locator("dialog").get_by_role("button", name="Ghi", exact=True).click()
    expect(page.locator("dialog .form-error")).to_contain_text("Không kết nối được")
    page.locator("dialog").get_by_role("button", name="Quay lại sửa").click()
    expect(param(page, "proxy.checkUrl").locator(".field-error")).to_contain_text("Không kết nối được")
    check("a refusal by the server is shown on its field", True)
    page.get_by_role("button", name="Bỏ mọi thay đổi").click()
    page.locator("dialog").get_by_role("button", name="Bỏ thay đổi").click()

    page.goto(f"{BASE}/#config")
    page.get_by_label("Tìm trong mọi thông số").fill("cong nhan")
    expect(param(page, "system.gatewayPort")).to_be_visible()
    check("search ignores diacritics and covers every area", True)
    page.get_by_label("Tìm trong mọi thông số").fill("")
    page.get_by_label("Chỉ mục khác mặc định hoặc đã sửa").check()
    expect(page.locator(".param[data-key]")).to_have_count(1)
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
    expect(param(page, "input.maxActive").locator("input")).to_have_value("4")
    check("JSON import shows differences and fills the draft", True)
    page.get_by_role("button", name="Bỏ mọi thay đổi").click()
    page.locator("dialog").get_by_role("button", name="Bỏ thay đổi").click()
    page.goto(f"{BASE}/#presets")
    page.get_by_role("button", name="So sánh và dùng").click()
    page.locator("dialog").get_by_role("button", name="Dùng").last.click()
    expect(page.locator("#toast")).to_contain_text("Đã dùng bộ")
    check("preset is compared and applied", True)


def forms(page):
    page.goto(f"{BASE}/#config")
    search = page.get_by_label("Tìm trong mọi thông số")
    search.fill("thoi gian cho")
    expect(page.locator(".param[data-key]").first).to_be_visible()
    expect(page.locator(".config mark.hit").first).to_be_visible()
    expect(page.locator(".config .toolbar .note").first).to_contain_text("khớp")
    check("config search highlights matches and counts them", page.locator(".config mark.hit").count() > 0)
    search.press("Escape")
    expect(search).to_have_value("")
    expect(page.locator(".param[data-key]").first).to_be_visible()
    check("Escape clears the config search", page.locator(".config mark.hit").count() == 0)
    page.locator(".config .toolbar .note").first.click()
    page.keyboard.press("/")
    check("slash focuses the config search", page.evaluate("document.activeElement === document.querySelector('.config input[type=search]')"))
    page.keyboard.press("Escape")

    active = param(page, "input.maxActive").locator("input")
    active.fill("abc")
    expect(page.locator(".config .error-summary")).to_be_visible()
    expect(page.locator(".config .error-summary")).to_contain_text("Số yêu cầu xử lý cùng lúc")
    page.locator(".config .error-summary button").first.click()
    check("the error summary jumps to the invalid field", page.evaluate("document.activeElement === document.querySelector('.param[data-key=\"input.maxActive\"] input')"))
    active.fill("8")
    expect(page.locator(".config .error-summary")).to_be_hidden()
    check("the error summary clears when the value is fixed", True)

    active.fill("9")
    group = page.locator('[id="group-input.limits"]')
    expect(group.locator(".group-dirty")).to_contain_text("1 thay đổi")
    expect(group.locator(".group-revert")).to_be_visible()
    expect(page.locator(".config-nav .nav-dirty").first).to_contain_text("1")
    group.get_by_role("button", name="Hoàn tác nhóm").click()
    expect(group.locator(".group-dirty")).to_be_hidden()
    expect(page.locator(".save-bar")).to_contain_text("Không có thay đổi")
    check("a group shows its unsaved count and can revert together", True)

    page.goto(f"{BASE}/#fleets/new")
    name = page.get_by_label("Tên nhóm")
    name.focus()
    page.get_by_label("Địa chỉ API").focus()
    expect(page.locator(".field-error:visible")).to_have_count(1)
    check("leaving a required field empty reports it on blur", "tên nhóm" in page.locator(".field-error:visible").first.inner_text())
    page.get_by_role("button", name="Tạo nhóm").click()
    expect(page.locator(".fleet-form .error-summary")).to_be_visible()
    expect(page.locator(".fleet-form .error-summary li")).to_have_count(2)
    page.locator(".fleet-form .error-summary button").first.click()
    check("the fleet error summary links to its field", page.evaluate("document.activeElement === document.querySelector('.fleet-form input')"))
    name.fill("thu")
    expect(page.locator(".fleet-form .error-summary li")).to_have_count(1)
    expect(page.locator(".fleet-form .save-bar")).to_contain_text("1 mục đã sửa")
    expect(page.locator(".fleet-form .field.dirty")).to_have_count(1)
    page.locator(".fleet-form .field.dirty").get_by_role("button", name="Đặt lại").click()
    expect(name).to_have_value("")
    expect(page.locator(".fleet-form .save-bar")).to_contain_text("Chưa có thay đổi")
    check("fleet fields mark unsaved edits and reset one at a time", True)
    name.fill("thu")
    page.get_by_label("Địa chỉ API").fill("https://opencode.ai/zen/v1")
    page.get_by_label("Biến môi trường chứa khóa").fill("ANYDRIP_KEY_THU")
    page.get_by_label("Số provider trong pool", exact=True).fill("3")
    page.keyboard.press("Control+s")
    expect(page.locator(".fleet-detail > header h2")).to_have_text("thu", timeout=8000)
    check("Ctrl S saves the fleet form", True)

    page.goto(f"{BASE}/#presets")
    area = page.locator("textarea")
    area.fill('{"input.maxActive": 4,')
    expect(page.locator(".json-status")).to_contain_text("chưa hợp lệ")
    area.fill('{"input.maxActive": 4, "input.queueSize": "x"}')
    expect(page.locator(".json-status")).to_contain_text("JSON hợp lệ")
    expect(page.locator(".json-status")).to_contain_text("1 giá trị sai")
    page.get_by_role("button", name="Định dạng").click()
    expect(area).to_have_value(re.compile(r'"input\.maxActive": 4'))
    area.press("Control+Enter")
    dialog = page.locator("dialog")
    expect(dialog.locator(".diff-summary")).to_contain_text("1 thay đổi")
    expect(dialog.locator(".notice")).to_contain_text("Cần một số nguyên")
    dialog.get_by_role("button", name="Đóng", exact=True).click()
    check("JSON status, formatting and the diff summary explain an import", True)
    page.get_by_role("button", name="Lưu giá trị đang dùng").click()
    check("a form dialog focuses its first field", page.evaluate("document.activeElement === document.querySelector('dialog input')"))
    page.locator("dialog").get_by_role("button", name="Bỏ qua").click()


def fleets(page):
    page.goto(f"{BASE}/#fleets/new")
    page.get_by_role("button", name="Tạo nhóm").click()
    expect(page.locator(".field-error:visible")).to_have_count(2)
    page.get_by_label("Tên nhóm").fill("thu")
    page.get_by_label("Địa chỉ API").fill("https://opencode.ai/zen/v1")
    page.get_by_label("Biến môi trường chứa khóa").fill("ANYDRIP_KEY_THU")
    page.get_by_label("Mô hình", exact=True).fill("big-pickle\ndeepseek-v4.1-flash-free")
    page.get_by_label("Số provider trong pool", exact=True).fill("80")
    page.goto(f"{BASE}/#overview")
    page.goto(f"{BASE}/#fleets/new")
    expect(page.get_by_label("Tên nhóm")).to_have_value("thu")
    page.get_by_role("button", name="Tạo nhóm").click()
    expect(page.locator(".field-error:visible")).to_contain_text("50")
    check("unfinished fleet is kept and server errors land on the field", True)
    page.get_by_label("Số provider trong pool", exact=True).fill("3")
    page.get_by_role("button", name="Tạo nhóm").click()
    expect(page.locator(".fleet-detail > header h2")).to_have_text("thu")
    expect(page.locator(".fleet-detail > header b")).to_have_text("Đủ", timeout=8000)
    call = [item for item in fixture("")["calls"] if item["op"] == "fleets" and item["action"] == "save"][-1]["fleet"]
    check("one form creates a fleet and progress reaches ready", call["count"] == 3 and call["upstream"]["models"] == ["big-pickle", "deepseek-v4.1-flash-free"] and call["recovery"] == {})
    page.get_by_role("link", name="Sửa").click()
    page.get_by_role("button", name="Tải danh sách mô hình").click()
    page.locator("dialog").get_by_label("mimo-v2.6-flash-free").check()
    page.locator("dialog").get_by_role("button", name="Dùng danh sách này").click()
    expect(page.get_by_label("Mô hình", exact=True)).to_have_value("big-pickle\ndeepseek-v4.1-flash-free\nmimo-v2.6-flash-free")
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


def optimize(page):
    page.goto(f"{BASE}/#overview")
    expect(page.locator(".card-metric").first).to_contain_text("Cỡ pool")
    expect(page.locator(".card-metric").first).to_contain_text("5 / 7")
    expect(page.locator("#status a", has_text="Pool")).to_contain_text("5 / 7")
    expect(page.locator(".pool-map .pool-fleet").first.locator(".slot")).to_have_count(5)
    check("pool size is a headline metric with a slot map", True)
    page.goto(f"{BASE}/#optimize")
    expect(page.locator("#head h1")).to_have_text("Phương án tối ưu")
    expect(page.locator(".advice-list")).to_contain_text("Nhóm opencode: cỡ pool 5 → 6")
    expect(page.locator(".advice-list")).not_to_contain_text("du-phong")
    check("the advisor proposes a pool size from the live load", True)
    page.locator(".advice-list").get_by_role("button", name="Đặt cỡ pool 6").click()
    expect(page.locator("#toast")).to_contain_text("Đã đặt cỡ pool 6")
    call = [item for item in fixture("")["calls"] if item["op"] == "fleets" and item["action"] == "save"][-1]["fleet"]
    check("applying the pool size saves the fleet count", call["count"] == 6 and call["name"] == "opencode")
    page.goto(f"{BASE}/#fleets/f1")
    expect(page.locator(".stat-cards")).to_contain_text("Cỡ pool")
    expect(page.locator(".fleet-detail .pool-map .slot")).to_have_count(6)
    expect(page.locator(".fleet-detail > header b")).to_have_text("Đủ", timeout=9000)
    check("the fleet page shows its pool size and slots", True)
    page.goto(f"{BASE}/#optimize")
    fields = page.locator(".calc-field input")
    fields.nth(0).fill("10")
    fields.nth(1).fill("2000")
    facts = page.locator(".calculator .facts")
    expect(facts).to_contain_text("20")
    expect(facts).to_contain_text("11 provider")
    page.get_by_role("button", name="Đưa thông số vào bản sửa").click()
    dialog = page.locator("dialog")
    expect(dialog).to_contain_text("Ghi 4 thông số")
    expect(dialog).to_contain_text("25")
    dialog.get_by_role("button", name="Quay lại sửa").click()
    expect(page.locator("#status .pending")).to_contain_text("4 thông số chưa ghi")
    check("the load calculator turns expected traffic into settings", True)


def information(page):
    page.goto(f"{BASE}/#overview")
    expect(page.locator(".pills .pill")).to_have_count(5)
    expect(page.locator(".section-toggle")).to_have_count(5)
    expect(page.locator(".overview .hop-card")).to_have_count(4)
    expect(page.locator(".overview .fleet-row")).to_have_count(2)
    expect(page.locator(".overview .chart")).to_have_count(0)
    expect(page.locator(".fault-banner")).to_be_hidden()
    check("the overview is state, cards and collapsible sections, not a chart dump", True)
    page.locator(".section-toggle", has_text="Nhóm provider").click()
    expect(page.locator(".section", has_text="Nhóm provider").locator(".fleet-list")).to_be_hidden()
    page.locator(".section-toggle", has_text="Nhóm provider").click()
    expect(page.locator(".section", has_text="Nhóm provider").locator(".fleet-list")).to_be_visible()
    check("sections open and close", True)
    page.goto(f"{BASE}/#charts")
    expect(page.locator("#head h1")).to_have_text("Biểu đồ")
    expect(page.locator(".charts-page .chart")).to_have_count(5)
    page.locator(".charts-page select").select_option("300")
    expect(page.locator(".charts-page .chart").first).to_be_visible()
    pause = page.get_by_role("button", name="Tạm dừng", exact=True)
    pause.click()
    expect(page.get_by_role("button", name="Tiếp tục", exact=True)).to_be_visible()
    page.get_by_role("button", name="Tiếp tục", exact=True).click()
    expect(page.get_by_role("button", name="Xuất CSV", exact=True)).to_be_visible()
    check("the charts page carries the scope controls", True)
    page.goto(f"{BASE}/#input")
    expect(page.locator(".hop-page .chart")).to_have_count(0)
    expect(page.locator(".hop-page .section-toggle")).to_have_count(2)
    check("hop pages keep cards and sections, charts live on their own page", True)
    page.goto(f"{BASE}/#overview")
    page.locator(".layout-toggle").nth(1).click()
    expect(page.locator(".pane-box")).to_have_count(2)
    expect(page.locator(".pane-box").nth(1)).to_have_attribute("data-page", "charts")
    expect(page.locator("#head h1")).to_have_text("Tổng quan")
    page.locator(".pane-box").nth(1).locator(".pane-select").click()
    page.locator(".pane-box").nth(1).locator(".pane-menu").get_by_role("menuitem", name="Yêu cầu", exact=True).click()
    expect(page.locator(".pane-box").nth(1)).to_have_attribute("data-page", "requests")
    expect(page.locator("#head h1")).to_have_text("Tổng quan")
    page.locator(".pane-box").nth(1).locator(".pane-win").last.click()
    expect(page.locator(".pane-box")).to_have_count(1)
    expect(page.locator("#head h1")).to_have_text("Tổng quan")
    check("the layout switches split the workspace into panes with their own page selectors", True)
    page.goto(f"{BASE}/#requests")
    expect(page.locator(".requests-page .tabs .tab[aria-current]")).to_have_text("Tất cả")
    expect(page.locator(".requests-page .pills .pill")).to_have_count(4)
    page.locator(".requests-page .tabs .tab", has_text="Lỗi").click()
    expect(page.locator(".requests-page .tabs .tab[aria-current]")).to_have_text("Lỗi")
    expect(page.locator("tbody tr").first).to_contain_text("Lỗi")
    check("requests are filtered by mode tabs with a state summary", True)
    page.goto(f"{BASE}/#events?level=error")
    expect(page.locator(".events-page .tabs .tab[aria-current]")).to_have_text("Lỗi")
    expect(page.locator(".events-page .pills .pill")).to_have_count(3)
    check("events carry level tabs and a severity summary", True)
    page.goto(f"{BASE}/#inventory")
    expect(page.locator(".inventory .pills .pill")).to_have_count(4)
    page.goto(f"{BASE}/#sources")
    expect(page.locator(".sources-page .pills .pill")).to_have_count(3)
    page.goto(f"{BASE}/#system")
    expect(page.locator(".hop-page .pills .pill")).to_have_count(3)
    page.goto(f"{BASE}/#fleets")
    expect(page.locator(".fleets .pills .pill")).to_have_count(5)
    check("list pages open with a state summary", True)
    page.goto(f"{BASE}/#input/config")
    expect(page.locator(".tabs .tab[aria-current]")).to_have_text("Cấu hình")
    expect(page.locator(".tabs .tab-indicator.on")).to_be_visible()
    # The highlight is the sliding indicator pill sitting exactly under the chosen tab.
    tab_style = page.evaluate("""() => {
      const root = document.querySelector('.tabs');
      const active = root.querySelector('.tab[aria-current]'), idle = root.querySelector('.tab:not([aria-current])');
      const pill = root.querySelector('.tab-indicator');
      const a = active.getBoundingClientRect(), p = pill.getBoundingClientRect();
      return { color: getComputedStyle(active).color !== getComputedStyle(idle).color, weight: getComputedStyle(active).fontWeight, pill: pill.classList.contains('on') && Math.abs(a.left - p.left) < 2 && Math.abs(a.top - p.top) < 2 && Math.abs(a.width - p.width) < 2, bg: getComputedStyle(pill).backgroundColor };
    }""")
    check("the chosen tab is highlighted", tab_style["color"] and tab_style["weight"] == "600" and tab_style["pill"] and tab_style["bg"] != "rgba(0, 0, 0, 0)")
    page.goto(f"{BASE}/#trace")
    page.locator(".trace-list tbody tr").nth(5).click()
    expect(page.locator(".trace-detail > header .pill")).to_be_visible()
    check("a traced request opens with its state pill and label/value rows", page.locator(".trace-detail .rows .row").count() >= 4)


def readability(page):
    page.goto(f"{BASE}/#input/config")
    expect(page.locator("#head h1")).to_have_text("Cấu hình: Relay đầu vào")
    expect(page.locator(".tabs .tab[aria-current]")).to_have_text("Cấu hình")
    expect(page.locator(".stage-panel")).to_be_hidden()
    page.get_by_role("link", name="Giám sát", exact=True).click()
    expect(page.locator("#head h1")).to_have_text("Relay đầu vào")
    expect(page.locator(".stage-panel")).to_be_visible()
    expect(page.locator(".config")).to_be_hidden()
    page.get_by_role("link", name="Cấu hình", exact=True).click()
    expect(page.locator("#head h1")).to_have_text("Cấu hình: Relay đầu vào")
    check("each stage carries its own settings tab", True)
    page.get_by_label("Tìm trong thông số").fill("cong nhan")
    expect(page.locator(".param[data-key]")).to_have_count(0)
    page.get_by_label("Tìm trong thông số").fill("")
    expect(param(page, "input.deadlineMs")).to_be_visible()
    check("a stage search stays inside the stage", True)
    page.goto(f"{BASE}/#fleets/config")
    expect(page.locator("#head h1")).to_have_text("Cấu hình: Nhóm provider")
    expect(param(page, "fleet.onFailure")).to_be_visible()
    expect(page.locator(".fleets")).to_be_hidden()
    check("the fleet page keeps its shared settings on a tab", True)
    page.goto(f"{BASE}/#input/config")
    expect(page.locator("#head h1")).to_have_text("Cấu hình: Relay đầu vào")
    expect(param(page, "input.deadlineMs").locator(".unit")).to_contain_text("= 3 phút")
    heights = page.locator(".param[data-key]").evaluate_all("rows => rows.map(row => row.offsetHeight)")
    check("every parameter takes at most two lines", max(heights) <= 60)
    columns = page.locator(".param-columns").first.evaluate("node => getComputedStyle(node).gridTemplateColumns.split(' ').length")
    check("parameters sit two to a line", columns == 2)
    wrap = page.locator("#view").evaluate("node => node.scrollWidth <= node.clientWidth")
    check("the configuration page never scrolls sideways", wrap)
    param(page, "input.deadlineMs").locator("input").fill("90000")
    expect(param(page, "input.deadlineMs").locator(".unit")).to_contain_text("= 1 phút 30 giây")
    expect(param(page, "input.minGapMs").locator(".about")).to_contain_text("0: Gửi ngay")
    page.get_by_role("button", name="Xem và ghi").click()
    expect(page.locator("dialog .diff")).to_contain_text("180.000 ms (3 phút)")
    page.locator("dialog").get_by_role("button", name="Quay lại sửa").click()
    check("large times and zeros say what they mean", True)
    expand = param(page, "input.deadlineMs").get_by_role("button", name="?")
    expand.click()
    expect(param(page, "input.deadlineMs").locator(".more")).to_be_visible()
    expect(param(page, "input.deadlineMs").locator(".more")).to_contain_text("Mặc định: 180.000 ms (3 phút)")
    expand.click()
    expect(param(page, "input.deadlineMs").locator(".more")).to_be_hidden()
    check("long help opens and closes on its own row", True)
    param(page, "input.deadlineMs").get_by_role("button", name="Hoàn tác").click()
    page.goto(f"{BASE}/#output")
    expect(page.locator(".page-output")).to_contain_text("Tự tính theo tốc độ đo được của proxy")
    check("a related setting at zero shows its meaning", True)


def replacement(page):
    fixture("scenario=degraded")
    page.goto(f"{BASE}/#fleets/f1")
    states = {key: cell(page, key, 1) for key in ("f1-2", "f1-3", "f1-4", "f1-5", "f1-9")}
    expect(states["f1-3"]).to_have_text("Chờ, tự chạy lại")
    expect(states["f1-4"]).to_have_text("Chờ bạn sửa khóa")
    expect(states["f1-5"]).to_have_text("Hỏng, đã dừng")
    tones = {key: item.evaluate("cell => { const all = [cell, ...cell.querySelectorAll('*')]; return getComputedStyle(all.at(-1)).color }") for key, item in states.items()}
    check("waiting, refused and broken providers look different", len({tones["f1-3"], tones["f1-4"], tones["f1-5"]}) == 3)
    expect(row(page, "f1-9")).to_contain_text("f1-2")
    # A broken provider has no scheduled retry, so its row says the operator has to act.
    expect(cell(page, "f1-5", 5)).to_have_text("Cần bạn xử lý")
    expect(cell(page, "f1-3", 5)).to_contain_text("sau")
    check("no scheduled retry says the operator has to act", True)
    expect(page.locator(".replacements tbody tr")).to_have_count(2)
    expect(page.locator(".replacements")).to_contain_text("f1-old-1")
    check("replacements show the old and the new provider", True)
    expect(page.locator(".fleet-detail .stat-cards")).to_contain_text("5 / 5")
    order = page.locator(".fleet-detail > .table-wrap tbody tr").evaluate_all("rows => rows.map(row => row.dataset.key)")
    check("a successor stands right below the provider it replaces", order.index("f1-9") == order.index("f1-2") + 1)
    wrap = cell(page, "f1-4", 4)
    check("reason and action fit at 1366", wrap.evaluate("node => node.scrollWidth <= node.clientWidth") or "CODE" in wrap.get_attribute("title"))
    # The successor carries its own proxy and identity, never the ones of the provider it replaces.
    old = row(page, "f1-2").locator("td").nth(3).inner_text()
    successor = row(page, "f1-9").locator("td").nth(3).inner_text()
    check("a successor has its own proxy", old.strip() and successor.strip() and old != successor)
    row(page, "f1-9").focus()
    expect(page.locator(".member-help")).to_contain_text("m-8a31c05e")
    check("a successor has its own identity", page.locator(".member-help").inner_text().count("c-4d9e2b7f") == 1)
    row(page, "f1-4").focus()
    expect(page.locator(".member-help")).to_contain_text("ANYDRIP_KEY_OPENCODE_4")
    expect(page.locator(".member-help")).to_contain_text("Cần bạn xử lý")
    cell(page, "f1-3", 4).click()
    expect(page.locator(".member-help")).to_contain_text("tự chạy lại")
    expect(page.locator(".member-help")).to_contain_text("Mã máy".lower())
    check("the chosen provider shows its fixed identity and what happens next", page.locator(".member-help input, .member-help button").count() == 0)


def process(page):
    page.goto(f"{BASE}/#system")
    run = page.get_by_role("button", name="Dừng", exact=True)
    run.click()
    page.locator("dialog").get_by_role("button", name="Dừng", exact=True).click()
    expect(page.locator(".pane", has_text="9Router").first.locator("tr", has_text="Tiến trình")).to_contain_text("Đã dừng", timeout=6000)
    expect(page.get_by_role("button", name="Chạy", exact=True)).to_be_visible()
    actions = [item["action"] for item in fixture("")["calls"] if item["op"] == "runtime"]
    check("stopping 9Router calls the runtime and the page shows what it answered", "stop" in actions)
    page.get_by_role("button", name="Chạy", exact=True).click()
    expect(page.locator(".pane", has_text="9Router").first.locator("tr", has_text="Tiến trình")).to_contain_text("Đang chạy", timeout=6000)
    check("starting again is reflected too", [item["action"] for item in fixture("")["calls"] if item["op"] == "runtime"][-1] == "start")
    before = page.locator(".pane", has_text="9Router").first.locator("tr", has_text="Phiên bản").locator("td").first.inner_text()
    page.get_by_role("button", name="Cập nhật").click()
    page.locator("dialog").get_by_role("button", name="Cập nhật", exact=True).click()
    version = page.locator(".pane", has_text="9Router").first.locator("tr", has_text="Phiên bản").locator("td").first
    expect(version).not_to_have_text(before, timeout=6000)
    check("an update changes the version the page shows", bool(version.inner_text()) and version.inner_text() != before)
    page.get_by_role("button", name="Về bản trước").click()
    page.locator("dialog").get_by_role("button", name="Về bản trước", exact=True).click()
    expect(page.locator(".pane", has_text="9Router").first.locator("tr", has_text="Phiên bản").locator("td").first).to_have_text(before, timeout=6000)
    check("rollback returns to the previous version", True)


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


def experience(page):
    page.goto(f"{BASE}/#overview")
    page.keyboard.press("Control+k")
    expect(page.locator("#command-dialog")).to_be_visible()
    page.locator("#command-input").fill("bieu do")
    expect(page.locator("#command-list .command-item.active")).to_contain_text("Biểu đồ")
    page.keyboard.press("Enter")
    expect(page.locator("#head h1")).to_have_text("Biểu đồ")
    expect(page.locator("#command-dialog")).to_be_hidden()
    check("command palette opens with Ctrl+K and jumps to a page", True)
    page.keyboard.press("Control+k")
    page.locator("#command-input").fill("giao dien")
    page.keyboard.press("Enter")
    expect(page.locator("html")).to_have_attribute("data-theme", "dark")
    check("command palette runs a global action", True)
    page.locator("#theme-menu").click()
    page.locator("#theme-menu-list").get_by_role("menuitemradio", name="Sáng").click()
    expect(page.locator("html")).to_have_attribute("data-theme", "light")
    check("theme menu switches back to light", True)
    page.locator("#sidebar-toggle").click()
    check("sidebar collapses", page.locator("body").evaluate("node => node.classList.contains('sidebar-collapsed')"))
    page.locator("#sidebar-toggle").click()
    check("sidebar reopens", not page.locator("body").evaluate("node => node.classList.contains('sidebar-collapsed')"))
    page.locator("#shortcuts-button").click()
    expect(page.locator("#shortcuts-dialog")).to_be_visible()
    expect(page.locator("#shortcuts-body")).to_contain_text("Ctrl")
    page.keyboard.press("Escape")
    expect(page.locator("#shortcuts-dialog")).to_be_hidden()
    check("shortcut sheet lists the keys", True)
    page.goto(f"{BASE}/#charts")
    area = page.locator(".charts-page .chart-area").first
    box = area.bounding_box()
    page.mouse.move(box["x"] + box["width"] * 0.6, box["y"] + box["height"] * 0.5)
    expect(page.locator(".charts-page .chart-tip").first).to_be_visible()
    check("charts show a readout under the pointer", True)
    page.goto(f"{BASE}/#config")
    expect(page.locator(".config-nav button").first).to_be_visible()
    check("config group chips jump to a group", page.locator(".config-nav button").count() > 1)
    fixture("scenario=blocked")
    page.goto(f"{BASE}/#overview")
    expect(page.locator("#problems-button .badge-count")).to_be_visible()
    page.locator("#problems-button").click()
    expect(page.locator("#problems-pop")).to_be_visible()
    expect(page.locator("#problems-pop")).to_contain_text("opencode")
    page.keyboard.press("Escape")
    expect(page.locator("#problems-pop")).to_be_hidden()
    check("problems popover lists what is wrong", True)


def observability(page):
    page.goto(f"{BASE}/#charts")
    expect(page.locator(".charts-page .chart")).to_have_count(5)
    expect(page.locator(".chart-summary-bar")).to_contain_text("điểm trong")
    expect(page.locator(".chart-summary-bar")).to_contain_text("p95 TB")
    expect(page.locator(".chart-live")).to_contain_text("Trực tiếp")
    first = page.locator(".charts-page .chart").first
    ticks = first.locator("svg .tick-y").all_text_contents()
    check("chart axes carry units and round gridlines", any("yc/s" in text for text in ticks) and len(ticks) >= 3 and first.locator("svg .tick-x").count() >= 3)
    area = first.locator(".chart-area")
    box = area.bounding_box()
    page.mouse.move(box["x"] + box["width"] * 0.55, box["y"] + box["height"] * 0.5)
    expect(first.locator(".chart-tip")).to_be_visible()
    expect(first.locator(".chart-tip")).to_contain_text("yc/s")
    expect(first.locator(".chart-tip-head")).to_contain_text("hôm nay")
    check("the chart readout names the time and every series with its unit", "Vào" in first.locator(".chart-tip").inner_text() and "Ra" in first.locator(".chart-tip").inner_text())
    page.mouse.move(10, 10)
    second = first.locator(".chart-series").nth(1)
    second.click()
    expect(second).to_have_attribute("aria-pressed", "false")
    expect(second).to_contain_text("ẩn")
    expect(first.locator(".chart-summary")).not_to_contain_text("Ra (yc/s)")
    second.click()
    expect(second).to_have_attribute("aria-pressed", "true")
    expect(first.locator(".chart-summary")).to_contain_text("Ra (yc/s)")
    check("legend buttons hide and show a series and update the summary", True)
    area.focus()
    page.keyboard.press("Home")
    expect(first.locator(".chart-when")).to_have_text(re.compile(r"\d{2}:\d{2}:\d{2}"))
    expect(first.locator(".sr-only")).to_contain_text("Vào")
    page.keyboard.press("Escape")
    expect(first.locator(".chart-when")).to_have_text("mới nhất")
    check("keyboard Home, End and Escape read the chart and announce the point", True)
    first.locator(".chart-data summary").click()
    expect(first.locator(".chart-table tbody tr").first).to_be_visible()
    expect(first.locator(".chart-table thead")).to_contain_text("Vào (yc/s)")
    check("each chart offers a data table fallback", first.locator(".chart-table tbody tr").count() > 3)
    page.get_by_role("button", name="Tạm dừng", exact=True).click()
    expect(page.locator(".chart-live")).to_contain_text("Đã tạm dừng")
    page.get_by_role("button", name="Tiếp tục", exact=True).click()
    expect(page.locator(".chart-live")).to_contain_text("Trực tiếp")
    check("pausing the charts says so next to the live indicator", True)

    page.goto(f"{BASE}/#input")
    expect(page.locator(".hop-page")).to_contain_text("Phản hồi đầu (p95)")
    expect(page.locator(".hop-page")).to_contain_text("Thời gian chết (p95)")
    page.goto(f"{BASE}/#output")
    expect(page.locator(".hop-page")).to_contain_text("Lần đổi provider")
    expect(page.locator(".hop-page")).to_contain_text("Chọn đường ra (p95)")
    page.goto(f"{BASE}/#fleets/f1")
    expect(page.locator(".fleet-detail")).to_contain_text("lần đổi provider")
    check("hop and fleet pages show first-byte, deadtime and switching diagnostics", True)

    page.goto(f"{BASE}/#overview")
    expect(page.locator(".card-metric .spark svg[role='img']").first).to_be_visible()
    expect(page.locator(".card-metric .spark svg[role='img']").first).to_have_attribute("aria-label", re.compile("Xu hướng"))
    expect(page.locator(".card-metric .limit-bar[role='progressbar']").first).to_have_attribute("aria-valuenow", re.compile(r"\d"))
    check("sparklines describe their trend and limit bars expose their value", page.locator(".card-metric .spark svg[role='img']").count() >= 4)

    page.goto(f"{BASE}/#trace")
    page.locator(".trace-list tbody tr").nth(5).click()
    expect(page.locator(".trace-summary")).to_be_visible()
    expect(page.locator(".trace-summary")).to_contain_text("Đường găng")
    expect(page.locator(".trace-summary")).to_contain_text("Tổng thời gian")
    steps = page.get_by_role("table", name="Các bước của yêu cầu")
    expect(steps.locator("thead")).to_contain_text("Tỷ lệ")
    expect(steps.locator("tbody tr").first.locator("td").nth(3)).to_contain_text("%")
    check("the trace waterfall marks the critical path and each step's share", page.locator(".trace-detail tr.critical").count() >= 1 and page.locator(".trace-detail .bar-track.critical").count() >= 1)
    page.get_by_role("button", name="Chép thác nước").click()
    expect(page.locator("#toast")).to_contain_text("Đã chép thác nước")
    copied = page.evaluate("navigator.clipboard.readText()")
    check("the waterfall can be copied as text", "Đường găng:" in copied and "bước" in copied and "[router]" in copied)

    fixture("scenario=empty")
    page.goto(f"{BASE}/#charts")
    expect(page.locator(".charts-page .chart-empty").first).to_be_visible()
    expect(page.locator(".charts-page .chart-empty").first).to_contain_text("Chưa có số liệu")
    expect(page.locator(".charts-page .chart-empty").first).to_contain_text("Số liệu sẽ hiện")
    expect(page.locator(".chart-summary-bar")).to_contain_text("Chưa có số liệu trong khoảng này")
    check("empty charts explain what will fill them", True)
    fixture("scenario=normal")


def outage(page):
    page.goto(f"{BASE}/#input/config")
    param(page, "input.queueSize").locator("input").fill("77")
    fixture("down=1")
    expect(page.locator("#banner")).to_contain_text("Mất kết nối", timeout=6000)
    expect(page.locator("#status")).to_contain_text("Mất kết nối")
    page.get_by_role("button", name="Xem và ghi").click()
    page.locator("dialog").get_by_role("button", name="Ghi", exact=True).click()
    expect(page.locator("dialog .form-error")).to_contain_text("Không kết nối được")
    page.locator("dialog").get_by_role("button", name="Quay lại sửa").click()
    expect(param(page, "input.queueSize").locator("input")).to_have_value("77")
    fixture("down=0")
    expect(page.locator("#banner")).to_be_hidden(timeout=6000)
    expect(param(page, "input.queueSize").locator("input")).to_have_value("77")
    check("server loss is announced, drafts survive, recovery is automatic", True)
    fixture("down=1")
    other = page.context.new_page()
    other.goto(BASE)
    expect(other.locator("#banner")).to_contain_text("Chưa kết nối được")
    fixture("down=0")
    expect(other.locator("#banner")).to_be_hidden(timeout=6000)
    other.close()
    check("opening while the server is down explains and recovers", True)


def onboarding(page):
    fixture("scenario=empty")
    page.goto(f"{BASE}/#overview")
    expect(page.locator(".onboarding")).to_be_visible()
    expect(page.locator(".onboarding-step")).to_have_count(4)
    expect(page.locator(".onboarding-step.current")).to_contain_text("Tạo nhóm provider")
    expect(page.locator(".onboarding-count")).to_contain_text("/ 4 bước")
    expect(page.locator(".onboarding-step.current .step-action")).to_have_attribute("href", "#fleets/new")
    expect(page.locator(".onboarding .step-extra")).to_contain_text("http://127.0.0.1:20129/v1")
    expect(page.locator(".overview")).not_to_contain_text("null")
    check("first-run checklist guides the four setup steps and the empty overview has no null text", True)
    page.locator(".onboarding").get_by_role("button", name="Chép địa chỉ").click()
    expect(page.locator("#toast")).to_contain_text("Đã chép địa chỉ")
    check("the checklist base URL can be copied", page.evaluate("navigator.clipboard.readText()") == "http://127.0.0.1:20129/v1")
    page.locator(".onboarding").get_by_role("button", name="Ẩn hướng dẫn").click()
    expect(page.locator(".onboarding")).to_be_hidden()
    expect(page.locator("#head-links").get_by_role("link", name="Hướng dẫn thiết lập")).to_be_visible()
    page.locator("#head-links").get_by_role("link", name="Hướng dẫn thiết lập").click()
    expect(page.locator(".onboarding")).to_be_visible()
    check("the checklist can be hidden and brought back from the overview links", True)
    page.goto(f"{BASE}/#inventory")
    expect(page.locator(".inventory .empty .empty-title")).to_have_text("Chưa có proxy nào")
    expect(page.locator(".inventory .empty .empty-icon")).to_be_visible()
    page.goto(f"{BASE}/#requests")
    expect(page.locator(".requests-page .empty .empty-title")).to_have_text("Chưa có yêu cầu nào")
    expect(page.locator(".requests-page .empty .empty-hint")).to_contain_text("http://127.0.0.1:20129/v1")
    page.goto(f"{BASE}/#supply")
    expect(page.locator(".hop-page .empty-title").first).to_have_text("Chưa có proxy nào")
    check("empty states carry an icon, a heading and the next action", True)
    fixture("scenario=normal")
    page.goto(f"{BASE}/#overview")
    expect(page.locator(".onboarding")).to_be_hidden()
    check("the checklist disappears once setup is complete", True)


def resilience(page):
    fixture("scenario=normal&down=0&fail=")
    page.goto(f"{BASE}/#fleets/f1")
    page.locator(".fleet-detail").get_by_role("button", name="Xóa", exact=True).click()
    dialog = page.locator("dialog")
    expect(dialog.locator(".confirm-details li")).to_have_count(3)
    expect(dialog.locator(".confirm-warning")).to_contain_text("Không thể hoàn tác")
    dialog.get_by_role("button", name="Không").click()
    check("a destructive confirmation lists its consequences and warns when it cannot be undone", True)

    page.goto(f"{BASE}/#sources")
    expect(row(page, "kho-cu")).to_be_visible()
    row(page, "kho-cu").get_by_role("button", name="Xóa").click()
    dialog = page.locator("dialog")
    expect(dialog.locator(".confirm-details")).to_contain_text("vẫn được giữ")
    dialog.get_by_role("button", name="Xóa", exact=True).click()
    expect(page.locator("#toast")).to_contain_text("Đã xóa nguồn")
    expect(row(page, "kho-cu")).to_have_count(0)
    page.locator("#toast").get_by_role("button", name="Hoàn tác").click()
    expect(row(page, "kho-cu")).to_be_visible(timeout=6000)
    expect(page.locator("#toast")).to_contain_text("Đã khôi phục nguồn")
    check("deleting a source offers an undo that restores it", True)

    fixture("fail=proxies")
    page.goto(f"{BASE}/#inventory")
    expect(page.locator(".inventory .empty")).to_contain_text("Không đọc được")
    expect(page.locator(".inventory .empty .empty-title")).to_have_text("Không đọc được danh sách proxy")
    expect(page.locator(".inventory .empty").get_by_role("button", name="Thử lại")).to_be_visible()
    fixture("fail=")
    retry = page.locator(".inventory .empty").get_by_role("button", name="Thử lại")
    if retry.count():
        retry.click()
    expect(page.locator(".inventory tbody tr").first).to_be_visible()
    check("a failed read shows an error card whose retry loads the list", True)

    fixture("scenario=blocked")
    page.goto(f"{BASE}/#overview")
    expect(page.locator(".fault-banner")).to_be_visible()
    expect(page.locator(".fault-banner .fault-fix")).to_have_attribute("href", "#fleets/f1")
    expect(page.locator(".fault-banner .fault-action")).to_contain_text("ANYDRIP_KEY_OPENCODE")
    expect(page.locator(".fault-banner").get_by_role("button", name="Đọc lại")).to_be_visible()
    check("the fault banner names the fix and links straight to the page that needs it", True)

    fixture("scenario=normal&down=0&fail=")
    page.goto(f"{BASE}/#input/config")
    param(page, "input.queueSize").locator("input").fill("77")
    fixture("down=1")
    expect(page.locator("#banner")).to_contain_text("Mất kết nối", timeout=6000)
    expect(page.locator("#banner").get_by_role("button", name="Thử lại ngay")).to_be_visible()
    page.get_by_role("button", name="Xem và ghi").click()
    page.locator("dialog").get_by_role("button", name="Ghi", exact=True).click()
    expect(page.locator("dialog .form-error")).to_contain_text("Kiểm tra ứng dụng")
    page.locator("dialog").get_by_role("button", name="Quay lại sửa").click()
    fixture("down=0")
    expect(page.locator("#banner")).to_be_hidden(timeout=6000)
    expect(page.locator("#toast")).to_contain_text("Đã kết nối lại")
    check("the offline banner offers a retry, errors say what to do, and reconnecting is announced", True)

    fixture("down=1")
    other = page.context.new_page()
    other.goto(BASE)
    expect(other.locator("#banner")).to_contain_text("Chưa kết nối được")
    expect(other.locator(".page-offline")).to_be_visible()
    expect(other.locator(".page-offline")).to_contain_text("Thử lại ngay")
    fixture("down=0")
    expect(other.locator("#banner")).to_be_hidden(timeout=6000)
    expect(other.locator(".page-offline")).to_be_hidden(timeout=6000)
    expect(other.locator(".overview .hero")).to_be_visible()
    other.close()
    check("opening while the server is down shows an offline card and recovers", True)


def navigation(page):
    page.goto(f"{BASE}/#overview")
    groups = page.locator(".nav-group").evaluate_all("nodes => nodes.map(node => node.getAttribute('aria-label'))")
    check("the sidebar groups every page into five sections", groups == ["Giám sát", "Mục tiêu", "Proxy", "Chẩn đoán", "Cấu hình & hệ thống"])
    fits = page.locator(".tree-scroll").evaluate("node => node.scrollHeight <= node.clientHeight + 1")
    check("the whole sidebar fits at 1366x768 without scrolling", fits)
    expect(page.locator("#tree .leaf", has_text="Bộ giá trị và JSON")).to_be_visible()
    page.locator(".pane-select").click()
    expect(page.locator(".pane-menu [aria-current='page']")).to_have_text("Tổng quan")
    expect(page.locator(".pane-menu").get_by_role("menuitem", name="Bộ giá trị và JSON", exact=True)).to_be_visible()
    page.keyboard.press("Escape")
    check("the page selector marks the open page and lists every page", True)
    page.goto(f"{BASE}/#input")
    expect(page.locator(".hop-page > *").first).to_have_class(re.compile("page-note"))
    page.locator("#head-links").get_by_role("link", name="9Router", exact=True).click()
    expect(page.locator("#head h1")).to_have_text("9Router")
    page.locator("#head-links").get_by_role("link", name="Relay đầu ra", exact=True).click()
    expect(page.locator("#head h1")).to_have_text("Relay đầu ra")
    check("stage pages describe themselves first and link to the next and previous hop", True)
    page.keyboard.press("Control+k")
    expect(page.locator("#command-list .command-group", has_text="Giám sát")).to_be_visible()
    expect(page.locator("#command-list .command-group", has_text="Cấu hình & hệ thống")).to_be_visible()
    page.locator("#command-input").fill("bo gia tri")
    expect(page.locator("#command-list .command-item.active")).to_contain_text("Bộ giá trị và JSON")
    page.keyboard.press("Enter")
    expect(page.locator("#head h1")).to_have_text("Bộ giá trị và JSON")
    check("the command palette groups pages like the sidebar and reaches every page", True)
    page.keyboard.press("Control+k")
    page.locator("#command-input").fill("thanh ben")
    expect(page.locator("#command-list .command-item.active")).to_contain_text("Ẩn hoặc hiện thanh bên")
    page.keyboard.press("Enter")
    check("the command palette can hide the sidebar", page.locator("body").evaluate("node => node.classList.contains('sidebar-collapsed')"))
    page.locator("#sidebar-toggle").click()
    page.keyboard.press("Control+k")
    page.locator("#command-input").fill("dung nhanh")
    expect(page.locator("#command-list .command-item.active")).to_contain_text("Dừng nhanh")
    page.keyboard.press("Enter")
    expect(page.locator("dialog")).to_contain_text("Dừng nhanh")
    page.locator("dialog").get_by_role("button", name="Không").click()
    expect(page.locator("dialog")).to_be_hidden()
    check("the command palette runs the quick-stop action with its confirmation", True)
    expect(page.locator("#status a").first).to_have_attribute("title", re.compile("AnyDrip"))
    expect(page.locator("#status .stamp")).to_have_text(re.compile(r"\d{2}:\d{2}"))
    check("status bar cells explain where they lead and when data was read", page.locator("#status .box").first.get_attribute("title") is not None)
    page.goto(f"{BASE}/#supply")
    expect(page.locator(".pane", has_text="Theo nguồn")).to_contain_text("noi-bo")
    check("the supply page lists proxy sources instead of an empty pane", True)
    page.goto(f"{BASE}/#config")
    page.get_by_label("Tìm trong mọi thông số").fill("zzzz")
    expect(page.locator(".config .empty")).to_contain_text("Xóa tìm kiếm")
    page.locator(".config .empty").get_by_role("button", name="Xóa tìm kiếm").click()
    expect(page.locator(".param[data-key]").first).to_be_visible()
    check("an empty search offers a way back", True)
    fixture("scenario=empty")
    page.goto(f"{BASE}/#inventory")
    expect(page.locator(".inventory .empty")).to_contain_text("Thêm nguồn proxy")
    page.goto(f"{BASE}/#sources")
    expect(page.locator(".sources-page .empty")).to_contain_text("Thêm nguồn")
    page.goto(f"{BASE}/#fleets")
    expect(page.locator(".fleets .empty")).to_contain_text("Tạo nhóm đầu tiên")
    page.goto(f"{BASE}/#requests")
    expect(page.locator(".requests-page .empty")).to_contain_text("Mở Relay đầu vào")
    check("empty pages point to the next action", True)
    fixture("scenario=normal")
    page.goto(f"{BASE}/#inventory?state=blocked")
    page.locator(".inventory .toolbar input[type=search]").fill("khong-co-dau")
    expect(page.locator(".inventory .empty")).to_contain_text("Xóa bộ lọc")
    page.locator(".inventory .empty").get_by_role("button", name="Xóa bộ lọc").click()
    expect(page.locator(".inventory tbody tr").first).to_be_visible()
    check("a filtered empty list offers to clear the filter", True)
    mobile = page.context.browser.new_context(viewport={"width": 390, "height": 844}).new_page()
    mobile.set_default_timeout(5000)
    mobile.goto(f"{BASE}/#overview")
    mobile.locator("#sidebar-toggle").click()
    expect(mobile.locator("body")).to_have_class(re.compile("sidebar-open"))
    expect(mobile.locator(".tree-head")).to_be_visible()
    mobile.locator("#tree .leaf", has_text="Sự kiện").click()
    expect(mobile.locator("#head h1")).to_have_text("Sự kiện")
    check("the mobile drawer closes after choosing a page", not mobile.locator("body").evaluate("node => node.classList.contains('sidebar-open')"))
    mobile.close()


def density(page):
    page.goto(f"{BASE}/#requests")
    expect(page.locator("tbody tr").first).to_be_visible()
    pad = "() => getComputedStyle(document.querySelector('tbody td')).paddingTop"
    tall = page.evaluate(pad)
    page.locator("#density-toggle").click()
    expect(page.locator("html")).to_have_attribute("data-density", "compact")
    short = page.evaluate(pad)
    check("the density toggle packs more rows on screen", short == "3px" and tall == "6px" and page.locator("#density-toggle").get_attribute("aria-pressed") == "true")
    page.reload()
    expect(page.locator("tbody tr").first).to_be_visible()
    check("density is remembered across reloads", page.locator("html").get_attribute("data-density") == "compact" and page.evaluate(pad) == "3px")
    page.locator("#density-toggle").click()
    expect(page.locator("html")).to_have_attribute("data-density", "comfortable")
    check("density switches back to comfortable", page.evaluate(pad) == "6px")

    first = page.locator("tbody tr").first
    key = first.get_attribute("data-key")
    target = page.locator(f'tr[data-key="{key}"]')
    target.hover()
    target.locator(".copy-button").first.click()
    expect(target.locator(".copy-button").first).to_have_class(re.compile("copied"))
    check("a request id can be copied without opening the trace", page.evaluate("navigator.clipboard.readText()") == key and page.url.endswith("#requests"))
    model = page.locator("thead .sort", has_text="Mô hình")
    model.click()
    expect(page.locator("thead th[aria-sort]")).to_have_attribute("aria-sort", "ascending")
    expect(page.locator("thead th[aria-sort]")).to_contain_text("Mô hình")
    model.click()
    expect(page.locator("thead th[aria-sort]")).to_have_attribute("aria-sort", "descending")
    check("sortable headers show their direction", page.locator("thead th[aria-sort]").count() == 1)
    page.locator("tbody tr").nth(3).focus()
    page.keyboard.press("End")
    check("End jumps to the last row", page.evaluate("document.activeElement.dataset.key") == page.locator("tbody tr").last.get_attribute("data-key"))
    page.keyboard.press("Home")
    check("Home jumps to the first row", page.evaluate("document.activeElement.dataset.key") == page.locator("tbody tr").first.get_attribute("data-key"))

    # The list fills its pane: the header sticks to the scrolling body and the table never scrolls sideways at 1366.
    page.goto(f"{BASE}/#inventory")
    expect(page.locator("tbody tr").first).to_be_visible()
    sticky = page.evaluate("""() => {
      const wrap = document.querySelector('.table-wrap'), body = wrap.closest('.pane-body'), th = wrap.querySelector('thead th');
      body.scrollTop = 300;
      const delta = Math.round(th.getBoundingClientRect().top - body.getBoundingClientRect().top);
      const fits = wrap.scrollWidth <= wrap.clientWidth + 1;
      body.scrollTop = 0;
      return { delta, fits };
    }""")
    check("the table header stays pinned while the list scrolls", sticky["delta"] == 0)
    check("the proxy table fits its pane at 1366", sticky["fits"])
    expect(page.locator(".table-foot")).to_contain_text("1 đến 200 / 640")
    page.locator("tbody tr").nth(2).locator("input").check()
    expect(page.locator(".bulk-bar")).to_be_visible()
    expect(page.locator(".bulk-bar")).to_contain_text("Đã chọn 1")
    check("selecting rows swaps the toolbar for a bulk action bar", page.locator(".inventory .toolbar").is_hidden())
    page.locator(".bulk-bar").get_by_role("button", name="Bỏ chọn").click()
    expect(page.locator(".inventory .toolbar")).to_be_visible()
    expect(page.locator(".bulk-bar")).to_be_hidden()
    page.locator(".inventory .toolbar select").first.select_option("usable")
    expect(page.locator(".filter-chips")).to_contain_text("Trạng thái: Dùng được")
    expect(page.locator(".filter-chips")).to_contain_text("Xóa tất cả")
    page.locator(".filter-chips").get_by_role("button", name="Xóa tất cả").click()
    expect(page.locator(".filter-chips")).to_be_hidden()
    check("active filters show as removable chips with a clear-all", page.locator(".inventory .toolbar select").first.input_value() == "")

    page.goto(f"{BASE}/#events?level=error&area=request")
    expect(page.locator(".events-page .chips")).to_contain_text("Mức: Lỗi")
    expect(page.locator(".events-page .chips")).to_contain_text("Nơi: Yêu cầu")
    page.locator(".events-page .chips").get_by_role("button", name="Xóa tất cả").click()
    expect(page.locator(".events-page .tabs .tab[aria-current]")).to_have_text("Mọi mức")
    check("events list every active filter as a chip and clear them together", page.locator(".events-page .chips button").count() == 0)

    page.goto(f"{BASE}/#sources")
    expect(page.locator(".sources-page .pills")).to_contain_text("3 nguồn")
    page.goto(f"{BASE}/#fleets")
    expect(page.locator(".fleets .pane header")).to_contain_text("2 nhóm")
    page.goto(f"{BASE}/#fleets/f1")
    expect(page.locator(".fleet-detail .toolbar")).to_contain_text("5 / 5 provider")
    check("list pages state how many rows they hold", True)

    mobile = page.context.browser.new_context(viewport={"width": 390, "height": 844}).new_page()
    mobile.set_default_timeout(5000)
    mobile.goto(f"{BASE}/#requests")
    expect(mobile.locator("tbody tr").first).to_be_visible()
    edge = mobile.evaluate("""() => {
      const wrap = document.querySelector('.table-wrap'), body = wrap.closest('.pane-body'), td = wrap.querySelector('tbody td');
      body.scrollLeft = 220;
      return { scrolled: body.scrollLeft, delta: Math.round(td.getBoundingClientRect().left - body.getBoundingClientRect().left), overflow: body.scrollWidth - body.clientWidth };
    }""")
    check("on a phone the table scrolls sideways under a pinned first column", edge["scrolled"] > 100 and edge["overflow"] > 100 and abs(edge["delta"]) <= 1)
    mobile.close()


CONTRAST_JS = r"""() => {
  const parse = (c) => { const m = c.match(/rgba?\(([^)]+)\)/); if (!m) return null; const p = m[1].split(/[ ,\/]+/).filter(Boolean).map(Number); return { r: p[0], g: p[1], b: p[2], a: p.length > 3 ? p[3] : 1 }; };
  const colors = (s) => { const out = []; const re = /rgba?\([^)]+\)|#[0-9a-fA-F]{3,8}/g; let m; while ((m = re.exec(s))) { if (m[0][0] === '#') { let h = m[0].slice(1); if (h.length === 3) h = h.split('').map((x) => x + x).join(''); out.push({ r: parseInt(h.slice(0, 2), 16), g: parseInt(h.slice(2, 4), 16), b: parseInt(h.slice(4, 6), 16), a: h.length >= 8 ? parseInt(h.slice(6, 8), 16) / 255 : 1 }); } else { const c = parse(m[0]); if (c) out.push(c); } } return out; };
  const lum = ({ r, g, b }) => { const f = (v) => { v /= 255; return v <= 0.03928 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4); }; return 0.2126 * f(r) + 0.7152 * f(g) + 0.0722 * f(b); };
  const ratio = (a, b) => { const l1 = lum(a), l2 = lum(b); return (Math.max(l1, l2) + 0.05) / (Math.min(l1, l2) + 0.05); };
  const blend = (fg, bg) => ({ r: fg.r * fg.a + bg.r * (1 - fg.a), g: fg.g * fg.a + bg.g * (1 - fg.a), b: fg.b * fg.a + bg.b * (1 - fg.a), a: 1 });
  const backgrounds = (el) => {
    let node = el, layers = [], gradients = [];
    while (node && node.nodeType === 1) {
      const s = getComputedStyle(node);
      if (s.backgroundImage && s.backgroundImage !== 'none' && /gradient/.test(s.backgroundImage) && !/radial-gradient/.test(s.backgroundImage)) gradients.push(colors(s.backgroundImage));
      const c = parse(s.backgroundColor);
      if (c && c.a > 0) { layers.push(c); if (c.a >= 1) break; }
      node = node.parentElement;
    }
    let base = { r: 255, g: 255, b: 255, a: 1 };
    if (!layers.length || layers.at(-1).a < 1) base = parse(getComputedStyle(document.body).backgroundColor) || base;
    for (let i = layers.length - 1; i >= 0; i--) base = blend(layers[i], base);
    if (gradients.length) {
      const list = [];
      for (const stops of gradients) for (const stop of stops) list.push(stop.a >= 1 ? stop : blend(stop, base));
      return list;
    }
    return [base];
  };
  const results = [];
  const walker = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT);
  const seen = new Set();
  let n;
  while ((n = walker.nextNode())) {
    const text = n.textContent.trim();
    if (!text) continue;
    const el = n.parentElement;
    if (!el || seen.has(el)) continue;
    seen.add(el);
    if (el.closest('[hidden], .sr-only, .skip, script, style, noscript, svg')) continue;
    const r = el.getBoundingClientRect();
    if (r.width === 0 || r.height === 0) continue;
    const s = getComputedStyle(el);
    if (s.visibility === 'hidden' || +s.opacity === 0) continue;
    if (el.closest('[disabled], [aria-disabled=true]')) continue;
    let opacity = 1, anc = el;
    while (anc && anc.nodeType === 1) { opacity *= +getComputedStyle(anc).opacity; anc = anc.parentElement; }
    if (opacity < 0.99) continue;
    const fg = parse(s.color);
    if (!fg) continue;
    const bgs = backgrounds(el);
    let worst = 99, worstBg = null;
    for (const bg of bgs) {
      const eff = fg.a < 1 ? blend(fg, bg) : fg;
      const cr = ratio(eff, bg);
      if (cr < worst) { worst = cr; worstBg = bg; }
    }
    const size = parseFloat(s.fontSize), weight = parseInt(s.fontWeight, 10) || 400;
    const need = (size >= 24 || (size >= 18.66 && weight >= 700)) ? 3 : 4.5;
    if (worst < need) results.push({ text: text.slice(0, 40), cls: String(el.className || '').slice(0, 40), cr: +worst.toFixed(2), need, color: s.color, bg: 'rgb(' + Math.round(worstBg.r) + ', ' + Math.round(worstBg.g) + ', ' + Math.round(worstBg.b) + ')' });
  }
  return results;
}"""


def accessibility(page):
    # Skip link: first tab stop, visible when focused, moves focus to main.
    page.goto(f"{BASE}/#overview")
    expect(page.locator("#head h1")).to_have_text("Tổng quan")
    page.keyboard.press("Tab")
    first = page.evaluate("() => ({ id: document.activeElement.id, left: document.activeElement.getBoundingClientRect().left, outline: getComputedStyle(document.activeElement).outlineStyle })")
    check("the first Tab reaches a visible skip link", first["id"] == "skip" and first["left"] >= 0 and first["outline"] != "none")
    page.keyboard.press("Enter")
    check("the skip link moves focus to the main content", page.evaluate("document.activeElement.id") == "main")
    landmarks = page.evaluate("() => ['header#topbar', 'nav#tree', 'main#main', 'footer#status'].map((sel) => !!document.querySelector(sel))")
    check("the shell exposes banner, navigation, main and contentinfo landmarks", all(landmarks))
    check("each page has one visible h1", page.locator("h1:visible").count() == 1 and page.locator("#head h1").inner_text() == "Tổng quan")
    check("the sidebar marks the open page with aria-current", page.locator('#tree .leaf[aria-current="page"]').inner_text().strip().startswith("Tổng quan"))

    # Icon-only toolbar buttons keep an accessible name when their text label is hidden.
    narrow = page.context.browser.new_context(viewport={"width": 1100, "height": 768}).new_page()
    narrow.set_default_timeout(5000)
    narrow.goto(f"{BASE}/#overview")
    expect(narrow.locator("#head h1")).to_have_text("Tổng quan")
    names = narrow.evaluate("() => ['pause-input', 'quick-stop', 'save-flash', 'config-menu', 'theme-menu', 'problems-button', 'shortcuts-button', 'density-toggle', 'sidebar-toggle', 'command-open'].map((id) => [id, document.getElementById(id)?.getAttribute('aria-label') || ''])")
    check("icon-only toolbar buttons keep accessible names on narrow screens", all(name for _, name in names) and narrow.locator("#pause-input .label").is_hidden())
    narrow.close()

    # Menus follow the APG menu button pattern: arrows move, Escape closes and restores focus.
    page.locator("#theme-menu").focus()
    page.keyboard.press("ArrowDown")
    expect(page.locator("#theme-menu-list")).to_be_visible()
    check("ArrowDown opens the theme menu on its first item", page.evaluate("document.activeElement.getAttribute('role')") == "menuitemradio" and "Sáng" in page.evaluate("document.activeElement.textContent"))
    page.keyboard.press("ArrowDown")
    check("arrow keys move between menu items", "Tối" in page.evaluate("document.activeElement.textContent"))
    page.keyboard.press("Escape")
    check("Escape closes the menu and returns focus to its trigger", page.locator("#theme-menu-list").is_hidden() and page.evaluate("document.activeElement.id") == "theme-menu" and page.locator("#theme-menu").get_attribute("aria-expanded") == "false")

    page.locator(".pane-select").focus()
    page.keyboard.press("ArrowDown")
    expect(page.locator(".pane-menu")).to_be_visible()
    check("the page selector opens by keyboard with focus on a menuitem", page.evaluate("document.activeElement.getAttribute('role')") == "menuitem")
    page.keyboard.press("Escape")
    check("Escape closes the page selector and restores focus", page.locator(".pane-menu").is_hidden() and page.evaluate("document.activeElement.classList.contains('pane-select')"))

    # Problems popover: opens with focus inside, Escape closes and returns focus.
    page.locator("#problems-button").click()
    expect(page.locator("#problems-pop")).to_be_visible()
    check("the problems popover moves focus inside and exposes aria-controls", page.evaluate("document.querySelector('#problems-pop').contains(document.activeElement)") and page.locator("#problems-button").get_attribute("aria-controls") == "problems-pop")
    page.keyboard.press("Escape")
    check("Escape closes the problems popover and returns focus to its button", page.locator("#problems-pop").is_hidden() and page.evaluate("document.activeElement.id") == "problems-button")

    # Shortcuts dialog: labelled by its heading, traps Tab, closes on Escape and restores focus.
    page.locator("#shortcuts-button").click()
    expect(page.locator("#shortcuts-dialog")).to_be_visible()
    dialog_info = page.evaluate("() => { const d = document.querySelector('dialog'); return { count: document.querySelectorAll('dialog').length, labelledby: d.getAttribute('aria-labelledby'), title: document.getElementById(d.getAttribute('aria-labelledby'))?.textContent }; }")
    check("a dialog is labelled by its heading and only one dialog exists", dialog_info["count"] == 1 and dialog_info["title"] == "Phím tắt")
    inside = []
    for _ in range(6):
        page.keyboard.press("Tab")
        inside.append(page.evaluate("document.querySelector('dialog').contains(document.activeElement)"))
    page.keyboard.press("Shift+Tab")
    inside.append(page.evaluate("document.querySelector('dialog').contains(document.activeElement)"))
    check("Tab and Shift+Tab stay inside the modal dialog", all(inside))
    page.keyboard.press("Escape")
    expect(page.locator("dialog")).to_have_count(0)
    check("Escape closes the dialog and restores focus to the trigger", page.evaluate("document.activeElement.id") == "shortcuts-button")

    # Confirm dialog: described by its question, initial focus on the safe choice, focus restored.
    page.goto(f"{BASE}/#fleets/f1")
    page.locator(".fleet-detail").get_by_role("button", name="Xóa", exact=True).click()
    expect(page.locator("dialog")).to_be_visible()
    confirm = page.evaluate("() => { const d = document.querySelector('dialog'); const desc = document.getElementById(d.getAttribute('aria-describedby')); return { labelledby: !!document.getElementById(d.getAttribute('aria-labelledby')), desc: desc?.textContent || '', active: document.activeElement.textContent }; }")
    check("a confirmation dialog names its heading and question and starts on the safe button", confirm["labelledby"] and "Xóa nhóm" in confirm["desc"] and confirm["active"] == "Không")
    page.keyboard.press("Escape")
    expect(page.locator("dialog")).to_have_count(0)
    check("cancelling a confirmation returns focus to the button that opened it", page.evaluate("document.activeElement.textContent") == "Xóa")

    # Command palette: combobox semantics, aria-activedescendant, live result count, focus to main after navigation.
    page.goto(f"{BASE}/#overview")
    page.keyboard.press("Control+k")
    expect(page.locator("#command-dialog")).to_be_visible()
    combo = page.evaluate("() => { const i = document.querySelector('#command-input'); return { role: i.getAttribute('role'), expanded: i.getAttribute('aria-expanded'), controls: i.getAttribute('aria-controls'), active: i.getAttribute('aria-activedescendant'), option: document.querySelector('#command-list .command-item.active')?.id }; }")
    check("the command palette input is a combobox that points at the active option", combo["role"] == "combobox" and combo["expanded"] == "true" and combo["controls"] == "command-list" and combo["active"] == combo["option"] and combo["option"])
    page.keyboard.press("Tab")
    check("Tab stays inside the command palette", page.evaluate("document.querySelector('#command-dialog').contains(document.activeElement)"))
    page.keyboard.press("ArrowDown")
    moved = page.evaluate("() => ({ active: document.querySelector('#command-input').getAttribute('aria-activedescendant'), option: document.querySelector('#command-list .command-item.active')?.id })")
    check("arrow keys move the active option and aria-activedescendant together", moved["active"] == moved["option"] and moved["active"] != combo["active"])
    page.locator("#command-input").fill("bieu do")
    expect(page.locator("#command-list .command-item.active")).to_contain_text("Biểu đồ")
    check("the palette announces how many results match", "1 kết quả" in page.locator("#command-dialog .sr-only[role=status]").inner_text())
    page.keyboard.press("Enter")
    expect(page.locator("#head h1")).to_have_text("Biểu đồ")
    check("choosing a page moves focus to the main content", page.evaluate("document.activeElement.id") == "main" and page.locator("dialog").count() == 0)

    # Table: roving tabindex, keyboard sorting, aria-sort, arrow-key tabs.
    page.goto(f"{BASE}/#requests")
    expect(page.locator("tbody tr").first).to_be_visible()
    check("a table is one tab stop with a roving tabindex", page.locator('tbody tr[tabindex="0"]').count() == 1 and page.locator('tbody tr[tabindex="-1"]').count() > 1)
    page.locator("tbody tr").nth(3).focus()
    page.keyboard.press("ArrowDown")
    check("arrow keys move focus and the tab stop to the next row", page.evaluate("() => { const zero = document.querySelector('tbody tr[tabindex=\"0\"]'); return zero === document.activeElement; }"))
    sort = page.locator("thead .sort", has_text="Mô hình")
    sort.focus()
    page.keyboard.press("Enter")
    expect(page.locator("thead th[aria-sort]")).to_have_attribute("aria-sort", "ascending")
    check("sortable headers work from the keyboard and expose aria-sort", page.locator("thead th[aria-sort]").count() == 1)
    tabs = page.locator(".requests-page .tabs .tab")
    tabs.first.focus()
    page.keyboard.press("ArrowRight")
    check("arrow keys move between mode tabs and switch them", page.locator(".requests-page .tabs .tab[aria-current]").inner_text() == "Đang chạy")

    # Sidebar: hidden links are inert; collapsing moves focus out; mobile drawer traps focus and restores it.
    page.goto(f"{BASE}/#overview")
    page.locator("#sidebar-toggle").click()
    check("a collapsed sidebar is inert so hidden links cannot take focus", page.evaluate("document.querySelector('#tree').inert === true"))
    page.locator("#sidebar-toggle").click()
    check("expanding the sidebar makes its links reachable again", page.evaluate("document.querySelector('#tree').inert === false"))
    mobile = page.context.browser.new_context(viewport={"width": 390, "height": 844}).new_page()
    mobile.set_default_timeout(5000)
    mobile.goto(f"{BASE}/#overview")
    expect(mobile.locator("#head h1")).to_have_text("Tổng quan")
    check("the closed mobile drawer is inert", mobile.evaluate("document.querySelector('#tree').inert === true"))
    mobile.locator("#sidebar-toggle").click()
    expect(mobile.locator("body")).to_have_class(re.compile("sidebar-open"))
    check("opening the mobile drawer moves focus inside it and makes the page behind inert", mobile.evaluate("() => document.querySelector('#tree').contains(document.activeElement) && document.querySelector('#main').inert === true"))
    mobile.keyboard.press("Escape")
    check("Escape closes the mobile drawer and returns focus to the toggle", mobile.evaluate("() => !document.body.classList.contains('sidebar-open') && document.activeElement.id === 'sidebar-toggle' && document.querySelector('#tree').inert === true && document.querySelector('#main').inert === false"))
    mobile.close()

    # Toasts are announced through a live region; status is never carried by colour alone.
    page.goto(f"{BASE}/#overview")
    page.keyboard.press("Control+k")
    page.locator("#command-input").fill("doc lai so lieu")
    page.keyboard.press("Enter")
    expect(page.locator("#toast")).to_contain_text("Đã đọc lại số liệu")
    expect(page.locator("#announcer")).to_have_text("Đã đọc lại số liệu.")
    check("toasts are announced through a polite live region", page.locator("#toast").get_attribute("role") == "region" and page.locator("#alert-announcer").inner_text() == "")
    check("an assertive live region is ready for errors", page.locator("#alert-announcer").get_attribute("role") == "alert" and page.locator("#alert-announcer").get_attribute("aria-live") == "assertive")
    expect(page.locator(".pills .pill").first).to_be_visible()
    check("status pills and fleet dots carry text, not only colour", all(text.strip() for text in page.locator(".pills .pill").all_inner_texts()) and page.locator("#tree .leaf.child .sr-only").first.inner_text().strip() != "")

    # Forms: invalid fields expose aria-invalid, aria-errormessage and a described error.
    page.goto(f"{BASE}/#fleets/new")
    page.get_by_role("button", name="Tạo nhóm").click()
    expect(page.locator(".fleet-form .error-summary")).to_be_visible()
    invalid = page.evaluate("() => { const input = document.querySelector('.fleet-form input[aria-invalid]'); return { invalid: !!input, err: document.getElementById(input?.getAttribute('aria-errormessage'))?.textContent || '', described: (input?.getAttribute('aria-describedby') || '').split(' ').some((id) => document.getElementById(id)?.textContent) }; }")
    check("invalid fields expose aria-invalid, aria-errormessage and a described error", invalid["invalid"] and invalid["err"] and invalid["described"])

    # Contrast: every visible text node meets WCAG AA in both themes.
    for theme in ("light", "dark"):
        ctx = page.context.browser.new_context(viewport={"width": 1366, "height": 768})
        ctx.add_init_script(f"localStorage.setItem('anydrip.theme', '{theme}')")
        probe = ctx.new_page()
        probe.set_default_timeout(5000)
        probe.goto(f"{BASE}/#overview")
        expect(probe.locator("#head h1")).to_have_text("Tổng quan")
        low = []
        for name in ("overview", "requests", "input/config", "fleets/new", "charts", "inventory", "events", "optimize"):
            probe.goto(f"{BASE}/#{name}")
            probe.wait_for_timeout(900)
            low.extend([(name, item) for item in probe.evaluate(CONTRAST_JS)])
        check(f"text meets WCAG AA contrast in the {theme} theme", not low)
        ctx.close()

    # Reduced motion: animations and transitions collapse.
    calm = page.context.browser.new_context(viewport={"width": 1366, "height": 768}, reduced_motion="reduce").new_page()
    calm.goto(f"{BASE}/#overview")
    expect(calm.locator("#head h1")).to_have_text("Tổng quan")
    motion = calm.evaluate("() => ({ dur: getComputedStyle(document.documentElement).getPropertyValue('--dur-ui').trim(), led: getComputedStyle(document.querySelector('.live-chip .led.ok')).animationDuration, page: getComputedStyle(document.querySelector('.pane-content .page')).animationDuration })")
    check("prefers-reduced-motion stops pulses, shimmer and page motion", motion["dur"] == "1ms" and motion["led"] in ("0.01ms", "1e-05s") and motion["page"] in ("0.01ms", "1e-05s"))
    calm.close()


OVERFLOW_JS = """() => {
  const out = [];
  const de = document.documentElement;
  if (de.scrollWidth > innerWidth + 1) out.push('page ' + de.scrollWidth + '>' + innerWidth);
  for (const sel of ['#view', '#status', '#topbar']) {
    const node = document.querySelector(sel);
    if (node && node.scrollWidth > node.clientWidth + 1) out.push(sel + ' ' + node.scrollWidth + '>' + node.clientWidth);
  }
  const pane = document.querySelector('.pane-content');
  if (pane && pane.scrollWidth > pane.clientWidth + 1) out.push('.pane-content ' + pane.scrollWidth + '>' + pane.clientWidth);
  return out;
}"""

TOUCH_JS = """() => {
  const sel = 'button, input:not([type=hidden]):not([type=checkbox]):not([type=radio]), select, textarea, summary, .tab, .leaf, .nav-head, .section-toggle, .pane-select, .pane-win, .chart-series, .slot, #status a';
  const small = [];
  for (const el of document.querySelectorAll(sel)) {
    if (el.closest('[hidden], .sr-only, .skip, dialog')) continue;
    if (el.matches('.copy-button')) continue;
    const r = el.getBoundingClientRect();
    if (r.width === 0 || r.height === 0) continue;
    const s = getComputedStyle(el);
    if (s.visibility === 'hidden' || +s.opacity === 0) continue;
    if (r.width < 43.5 || r.height < 43.5) small.push((el.id || String(el.className) || el.tagName) + ' ' + Math.round(r.width) + 'x' + Math.round(r.height));
  }
  return small;
}"""


def responsive(page):
    # No sideways page scroll at 320, 390 and 768 on the densest pages.
    pages = ["overview", "requests", "events", "inventory", "fleets/f1", "charts", "config", "fleets/new", "trace", "system", "sources", "presets"]
    for width, height in ((320, 568), (390, 844), (768, 1024)):
        ctx = page.context.browser.new_context(viewport={"width": width, "height": height})
        probe = ctx.new_page()
        probe.set_default_timeout(5000)
        bad = []
        for name in pages:
            probe.goto(f"{BASE}/#{name}")
            probe.wait_for_timeout(700)
            if name == "trace":
                probe.locator(".trace-list tbody tr").nth(5).click()
                probe.wait_for_timeout(500)
            problems = probe.evaluate(OVERFLOW_JS)
            if problems:
                bad.append((name, problems))
        check(f"no sideways scroll at {width}px on any page", not bad)
        if width == 320:
            # With unsaved changes the save button appears in the top bar and the status bar stays whole.
            probe.goto(f"{BASE}/#config")
            probe.wait_for_timeout(800)
            probe.locator('.param[data-key="input.maxActive"] input').fill("9")
            probe.wait_for_timeout(300)
            dirty = probe.evaluate("() => ({ save: document.getElementById('save-flash').getBoundingClientRect().width, pending: !document.querySelector('#status .pending').hidden, overflow: (" + OVERFLOW_JS + ")() })")
            check("at 320px a dirty draft shows the save button and status without overflow", dirty["save"] >= 44 and dirty["pending"] and not dirty["overflow"])
        ctx.close()

    # Touch targets at 390: every control is at least 44px; inline copy buttons and row checkboxes meet the 24px AA floor.
    ctx = page.context.browser.new_context(viewport={"width": 390, "height": 844})
    mobile = ctx.new_page()
    mobile.set_default_timeout(5000)
    small = []
    for name in ("overview", "requests", "events", "inventory", "fleets/f1", "charts", "config", "fleets/new", "sources", "presets", "system", "trace"):
        mobile.goto(f"{BASE}/#{name}")
        mobile.wait_for_timeout(800)
        small.extend((name, item) for item in mobile.evaluate(TOUCH_JS))
    check("every control on a phone is at least 44px", not small)
    floors = mobile.evaluate("""() => {
      const pick = [...document.querySelectorAll('.copy-button')].map((n) => Math.min(n.getBoundingClientRect().width, n.getBoundingClientRect().height));
      const box = [...document.querySelectorAll('table.grid input[type=checkbox]')].map((n) => Math.min(n.getBoundingClientRect().width, n.getBoundingClientRect().height));
      return { copy: pick.length ? Math.min(...pick) : 24, box: box.length ? Math.min(...box) : 24 };
    }""")
    check("inline copy buttons and row checkboxes meet the 24px WCAG 2.5.8 floor", floors["copy"] >= 23.5 and floors["box"] >= 23.5)

    # Mobile tables keep the pinned first column and explain that they scroll sideways.
    mobile.goto(f"{BASE}/#requests")
    mobile.wait_for_timeout(900)
    table = mobile.evaluate("""() => {
      const wrap = document.querySelector('.table-wrap'), td = wrap.querySelector('tbody td');
      return { scrollable: wrap.classList.contains('scrollable'), hint: getComputedStyle(wrap, '::before').content, sticky: getComputedStyle(td).position, row: Math.round(wrap.querySelector('tbody tr').getBoundingClientRect().height) };
    }""")
    check("a phone table shows a swipe hint, pins its first column and keeps rows touch-sized", table["scrollable"] and "Vuốt ngang" in table["hint"] and table["sticky"] == "sticky" and table["row"] >= 44)

    # The command palette fills the screen; other dialogs become bottom sheets with 44px actions.
    mobile.keyboard.press("Control+k")
    expect(mobile.locator("#command-dialog")).to_be_visible()
    mobile.wait_for_timeout(300)
    palette = mobile.evaluate("""() => { const d = document.querySelector('#command-dialog').getBoundingClientRect(); const item = document.querySelector('.command-item').getBoundingClientRect(); return { w: Math.round(d.width), h: Math.round(d.height), top: Math.round(d.top), item: Math.round(item.height) }; }""")
    check("the command palette is a full-height sheet on a phone", palette["w"] == 390 and palette["h"] == 844 and palette["top"] == 0 and palette["item"] >= 44)
    mobile.keyboard.press("Escape")
    expect(mobile.locator("dialog")).to_have_count(0)
    mobile.keyboard.press("?")
    expect(mobile.locator("#shortcuts-dialog")).to_be_visible()
    mobile.wait_for_timeout(300)
    sheet = mobile.evaluate("""() => { const d = document.querySelector('#shortcuts-dialog').getBoundingClientRect(); const close = document.querySelector('#shortcuts-dialog .dialog-close').getBoundingClientRect(); const action = document.querySelector('#shortcuts-dialog .dialog-actions button').getBoundingClientRect(); return { w: Math.round(d.width), bottom: Math.round(d.bottom), top: Math.round(d.top), close: Math.round(close.width), action: Math.round(action.height), radius: getComputedStyle(document.querySelector('#shortcuts-dialog')).borderTopLeftRadius }; }""")
    check("dialogs are bottom sheets on a phone with 44px close and action buttons", sheet["w"] == 390 and sheet["bottom"] == 844 and sheet["top"] > 0 and sheet["close"] >= 44 and sheet["action"] >= 44 and sheet["radius"] != "0px")
    mobile.keyboard.press("Escape")
    expect(mobile.locator("dialog")).to_have_count(0)

    # Charts stay readable at 390: taller plot, readable ticks, no overflow.
    mobile.goto(f"{BASE}/#charts")
    mobile.wait_for_timeout(1000)
    chart = mobile.evaluate("""() => { const area = document.querySelector('.charts-page .chart-area'); const tick = document.querySelector('.charts-page .chart svg .tick-y'); const card = document.querySelector('.charts-page .chart'); return { h: Math.round(area.getBoundingClientRect().height), font: parseFloat(getComputedStyle(tick).fontSize), fits: card.scrollWidth <= card.clientWidth + 1 }; }""")
    check("charts grow taller and keep readable ticks on a phone", chart["h"] >= 180 and chart["font"] >= 10.5 and chart["fits"])

    # Landscape phones keep the chrome slim and never scroll sideways.
    mobile.set_viewport_size({"width": 844, "height": 390})
    mobile.goto(f"{BASE}/#overview")
    mobile.wait_for_timeout(900)
    landscape = mobile.evaluate("() => ({ top: Math.round(document.getElementById('topbar').getBoundingClientRect().height), overflow: (" + OVERFLOW_JS + ")() })")
    check("a phone held sideways keeps a slim top bar and no sideways scroll", landscape["top"] <= 48 and not landscape["overflow"])
    ctx.close()


def motion(page):
    # Motion tokens: one easing and duration scale shared by every transition.
    page.goto(f"{BASE}/#overview")
    expect(page.locator("#head h1")).to_have_text("Tổng quan")
    tokens = page.evaluate("""() => { const s = getComputedStyle(document.documentElement); return { press: s.getPropertyValue('--dur-press').trim(), fast: s.getPropertyValue('--dur-fast').trim(), exit: s.getPropertyValue('--dur-exit').trim(), ui: s.getPropertyValue('--dur-ui').trim(), page: s.getPropertyValue('--dur-page').trim(), slow: s.getPropertyValue('--dur-slow').trim(), drawer: s.getPropertyValue('--ease-drawer').trim(), spring: s.getPropertyValue('--ease-spring').trim() }; }""")
    check("motion tokens define one easing and duration scale", tokens["press"] == "110ms" and tokens["fast"] == "120ms" and tokens["exit"] == "140ms" and tokens["ui"] == "180ms" and tokens["page"] == "240ms" and tokens["slow"] == "280ms" and "cubic-bezier" in tokens["drawer"] and "cubic-bezier" in tokens["spring"])

    # Press feedback: buttons shrink slightly while held and ease back on release.
    box = page.locator("#refresh").bounding_box()
    page.mouse.move(box["x"] + box["width"] / 2, box["y"] + box["height"] / 2)
    page.mouse.down()
    page.wait_for_timeout(150)
    pressed = page.evaluate("() => { const s = getComputedStyle(document.querySelector('#refresh')); return { transform: s.transform, transition: s.transitionProperty }; }")
    page.mouse.up()
    check("buttons give press feedback and transition transform", pressed["transform"].startswith("matrix(0.94") and "transform" in pressed["transition"])

    # Sidebar collapse animates its grid column instead of jumping.
    sidebar = page.evaluate("() => getComputedStyle(document.body).transitionProperty")
    page.locator("#sidebar-toggle").click()
    collapsed = page.evaluate("() => document.body.classList.contains('sidebar-collapsed')")
    page.locator("#sidebar-toggle").click()
    check("the sidebar column animates when it collapses", "grid-template-columns" in sidebar and collapsed and not page.evaluate("() => document.body.classList.contains('sidebar-collapsed')"))

    # Command palette opens instantly: it is a keyboard action used all day.
    page.keyboard.press("Control+k")
    expect(page.locator("#command-dialog")).to_be_visible()
    palette = page.evaluate("() => getComputedStyle(document.querySelector('#command-dialog')).animationName")
    check("the command palette opens without an entrance animation", palette == "none")
    page.keyboard.press("Escape")
    expect(page.locator("dialog")).to_have_count(0)

    # Dialogs animate in, play a shorter exit before removal, and never stack.
    page.locator("#shortcuts-button").click()
    expect(page.locator("#shortcuts-dialog")).to_be_visible()
    enter = page.evaluate("() => getComputedStyle(document.querySelector('#shortcuts-dialog')).animationName")
    closing = page.evaluate("() => { const d = document.querySelector('#shortcuts-dialog'); d.querySelector('.dialog-close').click(); return { cls: d.classList.contains('closing'), name: getComputedStyle(d).animationName, dur: getComputedStyle(d).animationDuration }; }")
    expect(page.locator("dialog")).to_have_count(0)
    check("dialogs animate in and play a shorter exit before leaving the DOM", enter == "dialog-in" and closing["cls"] and closing["name"] == "dialog-out" and closing["dur"] == "0.14s")
    check("closing a dialog returns focus to its trigger", page.evaluate("document.activeElement.id") == "shortcuts-button")

    page.goto(f"{BASE}/#fleets/f1")
    expect(page.locator(".fleet-detail")).to_be_visible()
    page.locator(".fleet-detail").get_by_role("button", name="Xóa", exact=True).click()
    expect(page.locator("dialog")).to_be_visible()
    stacked = page.evaluate("""() => {
      const trigger = [...document.querySelectorAll('.fleet-detail button')].find((b) => b.textContent.trim() === 'Xóa');
      const first = document.querySelector('dialog');
      first.querySelector('.dialog-actions button').click();
      trigger.click();
      return { count: document.querySelectorAll('dialog').length, gone: !first.isConnected };
    }""")
    check("opening a dialog finishes a closing one first so only one dialog exists", stacked["count"] == 1 and stacked["gone"])
    page.keyboard.press("Escape")
    expect(page.locator("dialog")).to_have_count(0)

    # Toast: transitions instead of keyframes, icon pop, and a leaving state that fades out.
    page.goto(f"{BASE}/#overview")
    expect(page.locator("#head h1")).to_have_text("Tổng quan")
    page.keyboard.press("Control+k")
    page.locator("#command-input").fill("doc lai so lieu")
    page.keyboard.press("Enter")
    expect(page.locator("#toast")).to_contain_text("Đã đọc lại số liệu")
    toast = page.evaluate("() => { const t = document.querySelector('#toast'); const s = getComputedStyle(t); return { prop: s.transitionProperty, name: s.animationName, icon: getComputedStyle(t.querySelector('.icon')).animationName }; }")
    page.evaluate("() => document.querySelector('#toast').classList.add('leaving')")
    page.wait_for_timeout(220)
    leaving = page.evaluate("() => { const t = document.querySelector('#toast'); const s = getComputedStyle(t); const out = { opacity: s.opacity, transform: s.transform }; t.classList.remove('leaving'); return out; }")
    check("toasts enter and leave with transitions and a pop on the status icon", "opacity" in toast["prop"] and "transform" in toast["prop"] and toast["name"] == "none" and toast["icon"] == "icon-pop" and leaving["opacity"] == "0" and leaving["transform"] != "none")

    # Tab indicator slides under the chosen tab.
    page.goto(f"{BASE}/#requests")
    expect(page.locator(".requests-page .tabs .tab[aria-current]")).to_have_text("Tất cả")
    page.wait_for_timeout(250)
    tabs = page.evaluate("""() => { const root = document.querySelector('.requests-page .tabs'); const pill = root.querySelector('.tab-indicator'); const active = root.querySelector('.tab[aria-current]'); const a = active.getBoundingClientRect(), p = pill.getBoundingClientRect(); return { exists: !!pill, on: pill.classList.contains('on'), ready: pill.classList.contains('ready'), transition: getComputedStyle(pill).transitionProperty, dx: Math.abs(a.left - p.left), dy: Math.abs(a.top - p.top), dw: Math.abs(a.width - p.width), transform: getComputedStyle(pill).transform }; }""")
    check("the chosen tab is marked by a sliding indicator pill", tabs["exists"] and tabs["on"] and tabs["ready"] and "transform" in tabs["transition"] and tabs["dx"] < 2 and tabs["dy"] < 2 and tabs["dw"] < 2)
    page.locator(".requests-page .tabs .tab", has_text="Lỗi").click()
    expect(page.locator(".requests-page .tabs .tab[aria-current]")).to_have_text("Lỗi")
    page.wait_for_timeout(260)
    moved = page.evaluate("""() => { const root = document.querySelector('.requests-page .tabs'); const pill = root.querySelector('.tab-indicator'); const active = root.querySelector('.tab[aria-current]'); const a = active.getBoundingClientRect(), p = pill.getBoundingClientRect(); return { dx: Math.abs(a.left - p.left), dy: Math.abs(a.top - p.top), transform: getComputedStyle(pill).transform }; }""")
    check("the tab indicator slides to the newly chosen tab", moved["dx"] < 2 and moved["dy"] < 2 and moved["transform"] != tabs["transform"])

    # Charts draw their lines in on first render; steady polls stay still; sparklines fade in once.
    page.goto(f"{BASE}/#charts")
    expect(page.locator(".charts-page .chart svg .line").first).to_be_attached()
    page.wait_for_timeout(400)
    chart = page.evaluate("""() => { const svg = document.querySelector('.charts-page .chart svg'); const line = svg.querySelector('.line'); svg.classList.add('chart-enter'); const out = { pathLength: line.getAttribute('pathLength'), name: getComputedStyle(line).animationName, dur: getComputedStyle(line).animationDuration }; svg.classList.remove('chart-enter'); return out; }""")
    page.wait_for_timeout(1300)
    steady = page.evaluate("() => document.querySelector('.charts-page .chart svg').classList.contains('chart-enter')")
    check("chart lines draw in on first render and steady polls stay still", chart["pathLength"] == "1" and chart["name"] == "chart-draw" and chart["dur"] == "0.28s" and not steady)
    page.goto(f"{BASE}/#overview")
    expect(page.locator(".card-metric .spark svg.spark-enter").first).to_be_attached()
    spark = page.evaluate("() => { const p = document.querySelector('.card-metric .spark svg.spark-enter path.line'); return { name: getComputedStyle(p).animationName, dur: getComputedStyle(p).animationDuration }; }")
    check("sparklines fade in once when their first samples arrive", spark["name"] == "chart-fade" and spark["dur"] == "0.22s")

    # Busy buttons show a fast spinner while an action runs.
    busy = page.evaluate("""() => { const b = document.querySelector('#refresh'); b.setAttribute('aria-busy', 'true'); const s = getComputedStyle(b, '::before'); const out = { content: s.content, anim: s.animationName, dur: s.animationDuration }; b.removeAttribute('aria-busy'); return out; }""")
    check("busy buttons show a fast spinner while the action runs", busy["content"] not in ("none", "normal", "") and busy["anim"] == "spin" and busy["dur"] == "0.6s")

    # Reduced motion: the whole motion scale collapses and dialogs close at once.
    calm = page.context.browser.new_context(viewport={"width": 1366, "height": 768}, reduced_motion="reduce").new_page()
    calm.goto(f"{BASE}/#overview")
    expect(calm.locator("#head h1")).to_have_text("Tổng quan")
    calm_tokens = calm.evaluate("""() => { const s = getComputedStyle(document.documentElement); const probe = document.createElement('div'); probe.className = 'skeleton'; document.body.append(probe); const shimmer = getComputedStyle(probe, '::after').animationDuration; probe.remove(); const toast = getComputedStyle(document.querySelector('#toast')); return { press: s.getPropertyValue('--dur-press').trim(), exit: s.getPropertyValue('--dur-exit').trim(), page: s.getPropertyValue('--dur-page').trim(), shimmer, toast: toast.transitionDuration }; }""")
    check("prefers-reduced-motion collapses the whole motion scale", calm_tokens["press"] == "1ms" and calm_tokens["exit"] == "1ms" and calm_tokens["page"] == "1ms" and calm_tokens["shimmer"] in ("0.01ms", "1e-05s") and calm_tokens["toast"] in ("0.01ms", "1e-05s"))
    calm.locator("#shortcuts-button").click()
    expect(calm.locator("#shortcuts-dialog")).to_be_visible()
    calm.keyboard.press("Escape")
    calm_count = calm.evaluate("() => document.querySelectorAll('dialog').length")
    check("with reduced motion a dialog closes immediately without an exit animation", calm_count == 0)
    calm.close()


def typography(page):
    # Type scale, Vietnamese-safe line-heights, tabular numerals and spacing rhythm.
    page.goto(f"{BASE}/#overview")
    expect(page.locator("#head h1")).to_have_text("Tổng quan")
    scale = page.evaluate("""() => {
      const root = getComputedStyle(document.documentElement);
      const body = getComputedStyle(document.body);
      const h1 = getComputedStyle(document.querySelector('#head h1'));
      const nav = getComputedStyle(document.querySelector('.nav-head'));
      const metric = getComputedStyle(document.querySelector('.card-metric .v'));
      const card = getComputedStyle(document.querySelector('.card-metric'));
      const section = getComputedStyle(document.querySelector('.section-toggle'));
      const ratio = (s) => parseFloat(s.lineHeight) / parseFloat(s.fontSize);
      return {
        tokens: ['--text', '--small', '--tiny', '--micro', '--lead', '--title', '--headline', '--detail', '--metric', '--lh-snug', '--lh-body', '--lh-prose', '--space-4'].map((name) => root.getPropertyValue(name).trim()),
        bodySize: parseFloat(body.fontSize), bodyLh: ratio(body), bodyNumeric: body.fontVariantNumeric, bodySynthesis: body.fontSynthesis,
        h1Lh: ratio(h1), navSize: parseFloat(nav.fontSize), navLh: ratio(nav),
        metricSize: parseFloat(metric.fontSize), metricLh: ratio(metric), metricNumeric: metric.fontVariantNumeric,
        cardPad: parseFloat(card.paddingLeft), sectionSize: parseFloat(section.fontSize),
      };
    }""")
    check("the type scale is defined as tokens", scale["tokens"] == ["13px", "12px", "11px", "10.5px", "14px", "16px", "20px", "22px", "27px", "1.3", "1.5", "1.55", "16px"])
    check("body text uses a Vietnamese-safe line-height, tabular numerals and no synthetic weights", scale["bodySize"] == 13 and abs(scale["bodyLh"] - 1.5) < 0.02 and "tabular-nums" in scale["bodyNumeric"] and scale["bodySynthesis"] == "none")
    check("headings, prose and metric values each get their own line-height", abs(scale["h1Lh"] - 1.3) < 0.02 and abs(scale["metricLh"] - 1.1) < 0.02)
    check("uppercase section labels leave room for stacked diacritics", scale["navSize"] >= 11 and scale["navLh"] >= 1.3)
    check("metric values use the metric size and tabular numerals", scale["metricSize"] == 27 and "tabular-nums" in scale["metricNumeric"])
    check("cards and section titles share one spacing rhythm", scale["cardPad"] == 16 and scale["sectionSize"] == 13)

    fonts = page.evaluate("""async () => {
      await document.fonts.ready;
      const loaded = [...new Set([...document.fonts].filter((face) => face.status === 'loaded').map((face) => face.family))];
      return { loaded, brand: getComputedStyle(document.querySelector('.brand-text b')).fontFamily, inter: document.fonts.check('13px Inter') };
    }""")
    check("Inter and Source Serif load for the interface and the wordmark", fonts["inter"] and "Inter" in fonts["loaded"] and "Source Serif 4" in fonts["loaded"] and fonts["brand"].startswith('"Source Serif 4"'))

    # Vietnamese headings with stacked marks are not clipped and keep a readable line-height.
    clipped = page.evaluate("""() => {
      const nodes = [...document.querySelectorAll('.pane-select h1, .section-toggle, .card-metric .k, .empty-title, .hop-name, .hop-main')];
      return nodes.filter((node) => {
        const s = getComputedStyle(node), r = node.getBoundingClientRect();
        if (!r.width || !r.height) return false;
        const lh = parseFloat(s.lineHeight) / parseFloat(s.fontSize);
        return node.scrollHeight > node.clientHeight + 1 || lh < 1.15;
      }).map((node) => node.textContent.trim().slice(0, 30));
    }""")
    check("Vietnamese headings with stacked marks are not clipped", not clipped)

    # Icons: one stroke weight, square sizes on a 2px grid, and SVG chevrons instead of text carets.
    icons = page.evaluate("""() => {
      const nodes = [...document.querySelectorAll('.icon')].filter((node) => node.getBoundingClientRect().width > 0);
      const bad = nodes.filter((node) => node.getAttribute('viewBox') !== '0 0 24 24' || node.getAttribute('stroke-width') !== '1.75' || node.getAttribute('width') !== node.getAttribute('height') || !['12', '14', '16', '18', '20', '22', '26'].includes(node.getAttribute('width'))).length;
      return { count: nodes.length, bad, carets: ['.section-toggle .caret svg', '.nav-head .chev svg', '.pane-select .caret svg'].every((sel) => !!document.querySelector(sel)) };
    }""")
    check("every icon shares one 24px grid, 1.75 stroke and an even size", icons["count"] > 20 and icons["bad"] == 0 and icons["carets"])

    # Sparkline end dots stay inside the card instead of being clipped at the edge.
    spark = page.evaluate("() => { const dot = document.querySelector('.card-metric .spark circle.last'); return dot ? parseFloat(dot.getAttribute('cx')) : null; }")
    check("sparkline end dots sit inside the viewBox", spark is not None and spark <= 98.5)

    # Tables: numeric cells use tabular numerals, headers are compact and rows keep a readable line-height.
    page.goto(f"{BASE}/#requests")
    expect(page.locator("tbody tr").first).to_be_visible()
    table = page.evaluate("""() => {
      const th = getComputedStyle(document.querySelector('table.grid th'));
      const td = getComputedStyle(document.querySelector('table.grid td'));
      const num = getComputedStyle(document.querySelector('table.grid td.num'));
      const note = getComputedStyle(document.querySelector('.page-note'));
      return { thSize: parseFloat(th.fontSize), thLh: parseFloat(th.lineHeight) / parseFloat(th.fontSize), tdLh: parseFloat(td.lineHeight) / parseFloat(td.fontSize), numeric: num.fontVariantNumeric, noteLh: parseFloat(note.lineHeight) / parseFloat(note.fontSize) };
    }""")
    check("table headers, numeric cells and page notes follow the type scale", table["thSize"] == 11 and table["thLh"] >= 1.25 and table["tdLh"] >= 1.4 and "tabular-nums" in table["numeric"] and abs(table["noteLh"] - 1.55) < 0.02)

    # Charts: the data-table toggle uses the same SVG chevron and the card headers share one height.
    page.goto(f"{BASE}/#charts")
    expect(page.locator(".charts-page .chart svg .line").first).to_be_attached()
    chart = page.evaluate("""() => {
      const fig = document.querySelector('.charts-page .chart figcaption').getBoundingClientRect().height;
      const summary = document.querySelector('.charts-page .chart-data summary');
      return { fig: Math.round(fig), caret: !!summary.querySelector('.caret svg'), text: summary.textContent.trim(), titleSize: parseFloat(getComputedStyle(document.querySelector('.charts-page .chart-title')).fontSize) };
    }""")
    check("chart headers and data-table toggles match the card system", chart["fig"] == 42 and chart["caret"] and chart["text"] == "Bảng số liệu" and chart["titleSize"] == 13)

    # Dialog close is an SVG icon on the 32px control grid.
    page.locator("#shortcuts-button").click()
    expect(page.locator("#shortcuts-dialog")).to_be_visible()
    close = page.evaluate("() => { const b = document.querySelector('#shortcuts-dialog .dialog-close'); return { icon: !!b.querySelector('svg.icon'), w: b.offsetWidth, h: b.offsetHeight }; }")
    page.keyboard.press("Escape")
    expect(page.locator("dialog")).to_have_count(0)
    check("dialog close uses a 16px SVG icon in a 32px button", close["icon"] and close["w"] == 32 and close["h"] == 32)

    # Dark theme: surfaces step up in luminance and cards get a subtle top edge.
    ctx = page.context.browser.new_context(viewport={"width": 1366, "height": 768})
    ctx.add_init_script("localStorage.setItem('anydrip.theme', 'dark')")
    dark = ctx.new_page()
    dark.goto(f"{BASE}/#overview")
    expect(dark.locator("#head h1")).to_have_text("Tổng quan")
    surfaces = dark.evaluate("""() => {
      const s = getComputedStyle(document.documentElement);
      const lum = (hex) => { const h = hex.trim().replace('#', ''); const c = [0, 2, 4].map((i) => parseInt(h.slice(i, i + 2), 16) / 255).map((v) => v <= 0.03928 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4); return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]; };
      return { bg: lum(s.getPropertyValue('--bg')), panel: lum(s.getPropertyValue('--panel')), raised: lum(s.getPropertyValue('--raised')), shadow: s.getPropertyValue('--shadow-sm') };
    }""")
    ctx.close()
    check("dark surfaces step up from canvas to panel to card with a top edge highlight", surfaces["bg"] < surfaces["panel"] < surfaces["raised"] and "inset" in surfaces["shadow"])


HYGIENE_JS = r"""(() => {
  const live = { observers: [], listeners: new Map() };
  const RO = window.ResizeObserver;
  if (RO) window.ResizeObserver = class extends RO {
    constructor(cb) { super(cb); this.__targets = new Set(); live.observers.push(this); }
    observe(t) { this.__targets.add(t); return super.observe(t); }
    unobserve(t) { this.__targets.delete(t); return super.unobserve(t); }
    disconnect() { this.__targets.clear(); return super.disconnect(); }
  };
  const add = EventTarget.prototype.addEventListener, rem = EventTarget.prototype.removeEventListener;
  const keyOf = (t) => (t === window ? "window" : t === document ? "document" : null);
  EventTarget.prototype.addEventListener = function (type, fn, opts) {
    const k = keyOf(this);
    if (k) live.listeners.set(k + ":" + type, (live.listeners.get(k + ":" + type) || 0) + 1);
    return add.call(this, type, fn, opts);
  };
  EventTarget.prototype.removeEventListener = function (type, fn, opts) {
    const k = keyOf(this);
    if (k) live.listeners.set(k + ":" + type, (live.listeners.get(k + ":" + type) || 0) - 1);
    return rem.call(this, type, fn, opts);
  };
  window.__hygiene = () => ({
    detachedObserved: live.observers.reduce((n, o) => n + [...o.__targets].filter((t) => !t.isConnected).length, 0),
    observed: live.observers.reduce((n, o) => n + o.__targets.size, 0),
    keydown: live.listeners.get("document:keydown") || 0,
    beforeunload: live.listeners.get("window:beforeunload") || 0,
    dialogs: document.querySelectorAll("dialog").length,
  });
})()"""


def hygiene(page):
    # Leak check: navigating every page repeatedly must not leave observers or listeners behind.
    page.add_init_script(HYGIENE_JS)
    page.goto(f"{BASE}/?hygiene=1#overview")
    expect(page.locator("#head h1")).to_have_text("Tổng quan")
    expect(page.locator("#tree .leaf.child").first).to_be_visible(timeout=6000)
    page.wait_for_timeout(400)
    base = page.evaluate("window.__hygiene()")
    tour = ["input", "router", "output", "requests", "charts", "fleets", "fleets/f1", "fleets/new", "fleets/f1/edit", "optimize", "supply",
            "inventory", "sources", "trace", "events", "config", "presets", "system", "input/config", "router/config", "fleets/config", "system/config"]
    for _ in range(2):
        for name in tour:
            page.goto(f"{BASE}/#{name}")
            if name in ("fleets/new", "fleets/f1/edit"):
                expect(page.locator(".fleet-form")).to_be_visible()
            page.wait_for_timeout(140)
    page.goto(f"{BASE}/#overview")
    expect(page.locator("#head h1")).to_have_text("Tổng quan")
    page.wait_for_timeout(500)
    after = page.evaluate("window.__hygiene()")
    check("leaving a page disconnects its ResizeObservers", after["detachedObserved"] == 0 and after["observed"] <= base["observed"] + 1)
    check("leaving a page removes its document and window listeners", after["keydown"] == base["keydown"] and after["beforeunload"] == base["beforeunload"])
    check("no dialog is left behind after navigating", after["dialogs"] == 0)

    # Re-render churn: steady polls patch values instead of rebuilding buttons, health line and advice rows.
    page.evaluate("""() => { window.__refs = { pause: document.querySelector('#pause-input svg'), quick: document.querySelector('#quick-stop svg'), save: document.querySelector('#save-flash svg'), health: document.querySelector('.hero-health svg') }; }""")
    page.wait_for_timeout(2600)
    kept = page.evaluate("""() => ({ pause: document.querySelector('#pause-input svg') === window.__refs.pause, quick: document.querySelector('#quick-stop svg') === window.__refs.quick, save: document.querySelector('#save-flash svg') === window.__refs.save, health: document.querySelector('.hero-health svg') === window.__refs.health })""")
    check("steady polls keep toolbar and health nodes instead of rebuilding them", kept["pause"] and kept["quick"] and kept["save"] and kept["health"])
    page.goto(f"{BASE}/#optimize")
    expect(page.locator(".advice-list")).to_be_visible()
    page.wait_for_timeout(600)
    page.evaluate("""() => { window.__refs = { advice: document.querySelector('.advice-list').firstElementChild }; }""")
    page.wait_for_timeout(2600)
    kept_advice = page.evaluate("""() => document.querySelector('.advice-list').firstElementChild === window.__refs.advice""")
    check("steady polls keep advice rows in place", kept_advice)

    # DOM budget: the events table keeps the newest page in the DOM while older rows stay in memory.
    page.goto(f"{BASE}/#events")
    expect(page.locator(".events-page tbody tr").first).to_be_visible()
    first_rows = page.locator(".events-page tbody tr").count()
    page.get_by_role("button", name="Tải thêm cũ hơn").click()
    page.wait_for_timeout(700)
    more_rows = page.locator(".events-page tbody tr").count()
    page.locator(".events-page .tabs .tab", has_text="Lỗi").click()
    page.wait_for_timeout(700)
    filtered_rows = page.locator(".events-page tbody tr").count()
    check("the events table caps live rows and resets when the filter changes", first_rows <= 200 and more_rows > first_rows and filtered_rows <= 200)

    # Polling pauses while the tab is hidden and resumes at once when it comes back.
    page.goto(f"{BASE}/#overview")
    expect(page.locator("#head h1")).to_have_text("Tổng quan")
    page.wait_for_timeout(900)
    page.evaluate("""() => { window.__calls = 0; const f = window.fetch; window.fetch = (...a) => { if (String(a[0]).includes('/control')) window.__calls++; return f(...a); }; }""")
    page.wait_for_timeout(2200)
    visible_calls = page.evaluate("window.__calls")
    page.evaluate("""() => { Object.defineProperty(document, 'hidden', { configurable: true, get: () => true }); Object.defineProperty(document, 'visibilityState', { configurable: true, get: () => 'hidden' }); document.dispatchEvent(new Event('visibilitychange')); window.__calls = 0; }""")
    page.wait_for_timeout(2600)
    hidden_calls = page.evaluate("window.__calls")
    page.evaluate("""() => { delete document.hidden; delete document.visibilityState; document.dispatchEvent(new Event('visibilitychange')); }""")
    page.wait_for_timeout(700)
    resumed_calls = page.evaluate("window.__calls")
    check("polling stops while the tab is hidden and resumes when it is visible again", visible_calls > 0 and hidden_calls == 0 and resumed_calls > 0)

    # A toast stays readable while the tab is hidden, then counts down again once it is back.
    page.keyboard.press("Control+k")
    page.locator("#command-input").fill("doc lai so lieu")
    page.keyboard.press("Enter")
    expect(page.locator("#toast")).to_contain_text("Đã đọc lại số liệu")
    page.evaluate("""() => { Object.defineProperty(document, 'hidden', { configurable: true, get: () => true }); Object.defineProperty(document, 'visibilityState', { configurable: true, get: () => 'hidden' }); document.dispatchEvent(new Event('visibilitychange')); }""")
    page.wait_for_timeout(4400)
    still_shown = page.evaluate("() => !document.querySelector('#toast').hidden")
    page.evaluate("""() => { delete document.hidden; delete document.visibilityState; document.dispatchEvent(new Event('visibilitychange')); }""")
    page.wait_for_timeout(3400)
    gone = page.evaluate("() => document.querySelector('#toast').hidden")
    check("toast timers pause while the tab is hidden", still_shown and gone)


def main():
    # A key added to the schema without a page path must fail before any pixel is checked.
    paths = subprocess.run(["node", str(Path(__file__).with_name("schema_paths.mjs"))], cwd=Path(__file__).parents[2], capture_output=True, text=True)
    print(paths.stdout.strip() or paths.stderr.strip())
    assert paths.returncode == 0, "a schema key has no console path"
    check("every schema key has a console path", True)
    with sync_playwright() as play:
        browser = play.chromium.launch(executable_path=CHROME, headless=True)
        try:
            for part in (settings, presets, forms, fleets, optimize, information, readability, replacement, process, tables, density, experience, observability, onboarding, resilience, navigation, outage, accessibility, responsive, motion, typography, hygiene):
                fixture("scenario=normal&down=0&fail=")
                page = browser.new_context(viewport={"width": 1366, "height": 768}, permissions=["clipboard-read", "clipboard-write"]).new_page()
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
