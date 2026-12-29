import { h, button, setText } from "../lib/dom.js";
import { createTable } from "../lib/table.js";
import { sheet, link } from "../lib/pane.js";
import { ago, fullTime, num, ratio, until } from "../lib/format.js";
import { api } from "../lib/api.js";
import { every } from "../lib/poll.js";
import { attempt, confirmAction, openDialog, toast } from "../lib/dialog.js";
import { configHref, hashFor } from "../shell/routes.js";
import { field } from "../lib/form.js";
import { badge, protocols } from "../lib/labels.js";
import { createPill } from "../lib/cards.js";

const READ_MS = 3000;

export function mount() {
  const run = async (event, action, name, done) => { await attempt(event.currentTarget, () => api("sources", { action, name }), done); read(); };
  const buttons = {
    id: "act", label: "", width: 148,
    make: (row, current) => h("span", { class: "row-actions" },
      button("Tải", (event) => run(event, "fetch", current().name, "Đang tải nguồn.")), button("Sửa", () => edit(current())),
      button("Xóa", async (event) => {
        const control = event.currentTarget, row = current();
        const agreed = await confirmAction("Xóa nguồn " + row.name, "Xóa nguồn này? Proxy đã tải từ nguồn vẫn được giữ.", "Xóa", true, {
          details: ["Nguồn sẽ không tự tải proxy nữa.", "Proxy đã tải từ nguồn này vẫn được giữ trong danh sách.", "Có thể hoàn tác ngay sau khi xóa."],
        });
        if (!agreed) return;
        await attempt(control, () => api("sources", { action: "remove", name: row.name }), "Đã xóa nguồn.", {
          label: "Hoàn tác",
          run: async () => {
            await api("sources", { action: "save", source: { name: row.name, url: row.url, protocol: row.protocol, enabled: row.enabled, trusted: row.trusted } });
            toast("Đã khôi phục nguồn " + row.name + ".");
            read();
          },
        });
        read();
      })),
  };
  const table = createTable({
    key: (row) => row.name, label: "Nguồn proxy", empty: "Thêm nguồn để AnyDrip tự tải proxy theo chu kỳ hoặc bằng tay.", sort: { id: "name", dir: "asc" }, wideAt: 1200,
    columns: [
      { id: "name", label: "Nguồn", width: 96, get: (row) => ({ text: row.name, href: hashFor("inventory", [], { source: row.name }), title: row.url }), sort: (row) => row.name },
      { id: "status", label: "Trạng thái", width: 104, get: (row) => badge("source", row.status), sort: (row) => row.status },
      { id: "enabled", label: "Tự tải", width: 54, get: (row) => (row.enabled ? { text: "Bật", tone: "ok" } : { text: "Tắt", tone: "muted" }), sort: (row) => +row.enabled },
      { id: "trusted", label: "Tin cậy", width: 62, get: (row) => (row.trusted ? { text: "Có", tone: "ok" } : { text: "Không", tone: "muted" }), sort: (row) => +row.trusted },
      { id: "protocol", label: "Loại", width: 50, get: (row) => row.protocol.toUpperCase() },
      { id: "fetched", label: "Tải lần cuối", width: 92, num: true, get: (row) => (row.fetchedAt ? { text: ago(row.fetchedAt), title: fullTime(row.fetchedAt) } : { text: "Chưa lần nào", tone: "muted" }), sort: (row) => row.fetchedAt },
      { id: "next", label: "Tải tiếp", width: 86, num: true, get: (row) => (row.nextFetchAt ? { text: until(row.nextFetchAt), title: fullTime(row.nextFetchAt) } : { text: "Không hẹn", tone: "muted" }), sort: (row) => row.nextFetchAt },
      { id: "listed", label: "Trong nguồn", title: "Số proxy có trong danh sách lần tải cuối", width: 92, num: true, get: (row) => num(row.yield.listed), sort: (row) => row.yield.listed },
      { id: "held", label: "Giữ", title: "Đang giữ: số proxy của nguồn này còn trong danh sách của AnyDrip", width: 44, num: true, get: (row) => num(row.yield.held), sort: (row) => row.yield.held },
      { id: "checked", wide: true, label: "Đã kiểm tra", width: 86, num: true, get: (row) => num(row.yield.checked), sort: (row) => row.yield.checked },
      { id: "share", label: "Tỷ lệ đạt", width: 70, num: true, get: (row) => ratio(row.yield.passed, row.yield.checked), sort: (row) => (row.yield.checked ? row.yield.passed / row.yield.checked : null) },
      { id: "usable", label: "Dùng được", width: 82, num: true, get: (row) => num(row.yield.usable), sort: (row) => row.yield.usable },
      { id: "error", label: "Lỗi", min: 80, get: (row) => (row.error ? { text: row.error, tone: "error" } : { text: "Không có", tone: "muted" }) }, buttons,
    ],
  });
  const pills = { on: createPill("Đang bật"), off: createPill("Đang tắt"), failed: createPill("Tải lỗi") };
  const count = h("span", { class: "note" });
  function showPills(list) {
    const state = (pill, value, tone) => pill.set({ text: num(value), tone: value ? tone : "" });
    state(pills.on, list.filter((row) => row.enabled).length, "ok");
    state(pills.off, list.filter((row) => !row.enabled).length, "");
    state(pills.failed, list.filter((row) => row.status === "error").length, "error");
    setText(count, num(list.length) + " nguồn");
  }
  async function read() {
    try {
      const { sources } = await api("sources", { action: "list" });
      table.update(sources, "Thêm nguồn để AnyDrip tự tải proxy theo chu kỳ hoặc bằng tay.", sources.length ? null : button("Thêm nguồn", () => edit()), sources.length ? null : { icon: "sources", title: "Chưa có nguồn proxy" });
      showPills(sources);
    } catch (error) {
      if (!error.offline) table.update([], "Không đọc được: " + error.message, [button("Thử lại", read), link("Xem sự kiện lỗi", "#events?level=error")], { icon: "alertCircle", title: "Không đọc được nguồn proxy", tone: "error" });
    }
  }
  async function edit(source = { name: "", url: "", protocol: "http", enabled: true, trusted: false }) {
    const name = field("Tên", h("input", { type: "text", value: source.name }));
    const url = field("Địa chỉ danh sách", h("input", { type: "text", value: source.url, spellcheck: "false", placeholder: "https://" }), "Trang trả về mỗi dòng một proxy, hoặc file:ten-tep.txt trong thư mục nguồn.");
    const protocol = field("Loại", h("select", null, protocols.map(([value, text]) => h("option", { value }, text))), "Dùng cho dòng chỉ có địa chỉ và cổng.");
    protocol.input.value = source.protocol;
    // The name identifies a source, so an existing one keeps it.
    name.input.disabled = !!source.status;
    const enabled = h("input", { type: "checkbox", checked: source.enabled }), trusted = h("input", { type: "checkbox", checked: source.trusted });
    const saved = await openDialog({
      title: source.status ? "Sửa nguồn" : "Thêm nguồn", submitLabel: "Lưu", cancelLabel: "Bỏ qua",
      body: [name.root, url.root, protocol.root, h("label", { class: "check" }, enabled, "Tự tải theo chu kỳ"),
        h("label", { class: "check" }, trusted, "Nguồn tin cậy: proxy đạt kiểm tra được dùng ngay, không cần duyệt")],
      submit: async () => {
        if (!name.input.value.trim()) throw Error("Chưa nhập tên nguồn.");
        if (!url.input.value.trim()) throw Error("Chưa nhập địa chỉ danh sách. Ví dụ: https://… hoặc file:danh-sach.txt.");
        await api("sources", { action: "save", source: { name: name.input.value.trim(), url: url.input.value.trim(), protocol: protocol.input.value, enabled: enabled.checked, trusted: trusted.checked } });
      },
    });
    if (saved) { toast("Đã lưu nguồn."); read(); }
  }
  const stop = every(READ_MS, read);
  return {
    title: "Nguồn proxy",
    links: [link("Cấu hình tải nguồn", configHref("proxy")), link("Danh sách proxy", "#inventory")],
    actions: [button("Tải mọi nguồn", (event) => run(event, "fetch", undefined, "Đang tải mọi nguồn.")), button("Thêm nguồn", () => edit(), { class: "primary" })],
    root: h("div", { class: "full sources-page" },
      h("p", { class: "page-note" }, "Mỗi nguồn là một danh sách proxy tải về theo chu kỳ hoặc bằng tay. Proxy đã tải vẫn được giữ khi xóa nguồn."),
      h("div", { class: "pills" }, pills.on.node, pills.off.node, pills.failed.node, h("span", { class: "spacer" }), count),
      sheet("Nguồn proxy", table.root)),
    destroy: stop,
  };
}
