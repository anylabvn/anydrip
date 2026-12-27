import { h, button, setText } from "../lib/dom.js";
import { createTable } from "../lib/table.js";
import { sheet, link } from "../lib/pane.js";
import { directory, proxyAddress, proxyCell } from "../lib/directory.js";
import { ago, fullTime, ms, num, ratio } from "../lib/format.js";
import { badge, errorText, options } from "../lib/labels.js";
import { api } from "../lib/api.js";
import { every } from "../lib/poll.js";
import { attempt, confirmAction, openDialog, toast } from "../lib/dialog.js";
import { store } from "../lib/store.js";
import { createPill } from "../lib/cards.js";
import { configHref, fleetHref } from "../shell/routes.js";

const when = (at) => (at ? { text: ago(at), title: fullTime(at) } : { text: "Chưa lần nào", tone: "muted" });
const member = (row) => {
  const found = directory.byProxy.get(proxyAddress(row.url));
  return found ? { text: found.name, href: fleetHref(found.fleet) } : { text: "Còn trống", tone: "muted" };
};
const PAGE = 200, READ_MS = 3000, TYPING_MS = 250;

export function mount({ route }) {
  const filter = { text: "", state: "", protocol: "", source: "" };
  const picked = new Set();
  let sort = { key: "verifiedAt", dir: "desc" }, offset = 0, total = 0, rows = [], turn = 0, timer;

  const pick = {
    id: "pick", label: "", width: 28,
    make: (row, current) => {
      const box = h("input", { type: "checkbox", "aria-label": "Chọn " + proxyAddress(row.url), onchange: () => { box.checked ? picked.add(current().id) : picked.delete(current().id); showPicked(); } });
      return box;
    },
    refresh: (box, row) => (box.checked = picked.has(row.id)),
  };
  const table = createTable({
    key: (row) => row.id, label: "Danh sách proxy", sort: { id: sort.key, dir: sort.dir },
    onSort: (order) => { sort = { key: order.id, dir: order.dir }; offset = 0; read(); },
    columns: [pick,
      { id: "address", sortKey: "url", label: "Địa chỉ", width: 150, get: (row) => proxyCell(row.url) },
      { id: "protocol", sortKey: "protocol", label: "Loại", width: 74, get: (row) => row.protocol?.toUpperCase() },
      { id: "state", sortKey: "state", label: "Trạng thái", width: 116, get: (row) => (row.checking ? { text: "Đang kiểm tra", tone: "info" } : badge("proxy", row.state)) },
      { id: "ms", sortKey: "ms", label: "Độ trễ", width: 68, num: true, get: (row) => ms(row.ms) },
      { id: "quality", sortKey: "quality", label: "Tỷ lệ đạt", width: 74, num: true, get: (row) => ratio(row.quality, 1) },
      { id: "verified", sortKey: "verifiedAt", label: "Đạt lúc", width: 94, num: true, get: (row) => when(row.verifiedAt) },
      { id: "checked", sortKey: "checkedAt", label: "Kiểm tra lúc", width: 94, num: true, get: (row) => when(row.checkedAt) },
      { id: "failures", sortKey: "failures", label: "Trượt liền", width: 80, num: true, get: (row) => num(row.failures) },
      { id: "member", label: "Đang dùng bởi", width: 110, get: member },
      { id: "source", label: "Nguồn", width: 94, get: (row) => row.sources.map((name) => (name === "manual" ? "Nhập tay" : name)).join(", ") },
      { id: "reason", label: "Lý do", min: 100, get: (row) => ({ text: row.reason, title: [row.reason, row.error && errorText(row.error)].filter(Boolean).join(" ") }) },
    ],
  });
  const pills = { usable: createPill("Dùng được"), checking: createPill("Đang kiểm tra"), waiting: createPill("Chờ cho phép"), failed: createPill("Chưa đạt") };
  const range = h("span", { class: "note" });
  const previous = button("Trước", () => { offset = Math.max(0, offset - PAGE); read(true); });
  const next = button("Sau", () => { offset += PAGE; read(true); });
  const select = (name, text, items) => {
    const node = h("select", { "aria-label": text, onchange: () => { filter[name] = node.value; offset = 0; read(true); } }, h("option", { value: "" }, text), items.map((item) => h("option", { value: item.value }, item.label)));
    return node;
  };
  const search = h("input", { type: "search", placeholder: "Tìm địa chỉ", "aria-label": "Tìm địa chỉ", oninput: () => { filter.text = search.value.trim(); offset = 0; clearTimeout(timer); timer = setTimeout(() => read(true), TYPING_MS); } });
  const state = select("state", "Mọi trạng thái", options("proxy"));
  const protocol = select("protocol", "Mọi loại", []), source = select("source", "Mọi nguồn", []);

  const act = (name, action, done, question) => button(name, async (event) => {
    const control = event.currentTarget, ids = [...picked];
    if (question && !(await confirmAction(name + " " + num(ids.length) + " proxy", question, name))) return;
    if (await attempt(control, () => api("proxies", { action, ids }), done + " " + num(ids.length) + " proxy.")) picked.clear();
    showPicked();
    read();
  });
  const bulk = [
    act("Kiểm tra", "check", "Đang kiểm tra"), act("Cho phép", "allow", "Đã cho phép"),
    act("Chặn", "block", "Đã chặn", "Proxy bị chặn không bao giờ được dùng, kể cả khi đạt kiểm tra. Provider đang dùng sẽ được đổi proxy."),
    act("Xóa", "remove", "Đã xóa", "Proxy bị xóa khỏi danh sách. Nếu nguồn vẫn có proxy này, lần tải sau sẽ thêm lại."),
  ];
  const chosen = h("span", { class: "note" });
  const all = button("Chọn cả trang", () => { const full = rows.every((row) => picked.has(row.id)); rows.forEach((row) => (full ? picked.delete(row.id) : picked.add(row.id))); table.update(rows); showPicked(); });
  function showPicked() {
    setText(chosen, picked.size ? "Đã chọn " + num(picked.size) : "");
    bulk.forEach((control) => (control.disabled = !picked.size));
    all.textContent = rows.length && rows.every((row) => picked.has(row.id)) ? "Bỏ chọn trang" : "Chọn cả trang";
  }
  async function add() {
    const text = h("textarea", { rows: 10, spellcheck: "false", "aria-label": "Danh sách proxy", placeholder: "http://127.0.0.1:8080\nsocks5://ten:matkhau@127.0.0.1:1080" });
    let added = 0;
    const done = await openDialog({
      title: "Thêm proxy", submitLabel: "Thêm", cancelLabel: "Bỏ qua", body: [h("p", null, "Mỗi dòng một địa chỉ. Proxy nhập tay không cần duyệt nhưng vẫn phải đạt kiểm tra."), text],
      submit: async () => {
        if (!text.value.trim()) throw Error("Chưa nhập địa chỉ nào.");
        added = (await api("proxies", { action: "add", text: text.value })).count;
      },
    });
    if (done) { toast("Đã thêm " + num(added) + " proxy."); read(); }
  }
  async function read(top = false) {
    const mine = ++turn;
    try {
      const wanted = Object.fromEntries(Object.entries(filter).filter(([, value]) => value));
      const data = await api("proxies", { action: "list", filter: wanted, sort: (sort.dir === "desc" ? "-" : "") + sort.key, offset, limit: PAGE });
      if (mine !== turn) return;
      rows = data.rows;
      total = data.total;
      table.update(rows, Object.keys(wanted).length ? "Không có proxy nào khớp bộ lọc." : "Chưa có proxy nào. Thêm nguồn proxy hoặc nhập tay.");
      if (top) table.root.scrollTop = 0;
      setText(range, total ? num(offset + 1) + " đến " + num(offset + rows.length) + " / " + num(total) : "");
      previous.disabled = offset === 0;
      next.disabled = offset + rows.length >= total;
      showPicked();
    } catch (error) {
      if (mine === turn && !error.offline) table.update(rows, "Không đọc được: " + error.message);
    }
  }
  function fill(node, name, items) {
    const known = new Set([...node.options].map((option) => option.value));
    for (const item of items) if (!known.has(item.value)) node.append(h("option", { value: item.value }, item.label));
    if (node.value !== filter[name]) node.value = filter[name];
  }
  function follow(next) {
    for (const name of Object.keys(filter)) filter[name] = next.query.get(name) || "";
    search.value = filter.text;
    state.value = filter.state;
    fillChoices();
    offset = 0;
  }
  function fillChoices() {
    const supply = store.snapshot?.supply;
    fill(protocol, "protocol", Object.keys(supply?.byProtocol || {}).map((value) => ({ value, label: value.toUpperCase() })));
    fill(source, "source", Object.keys(supply?.bySource || {}).map((name) => ({ value: name, label: name === "manual" ? "Nhập tay" : name })));
    if (!supply) return;
    const by = supply.byState || {}, state = (pill, value, tone) => pill.set({ text: num(value), tone: value ? tone : "" });
    state(pills.usable, supply.usable, "ok");
    state(pills.checking, supply.checking, "info");
    state(pills.waiting, by.unadmitted || 0, "warn");
    state(pills.failed, (by.failed || 0) + (by.quarantine || 0), "error");
  }
  follow(route);
  fillChoices();
  showPicked();
  const stop = every(READ_MS, () => read());
  return {
    title: "Danh sách proxy",
    links: [link("Cấu hình kiểm tra", configHref("proxy"))],
    actions: [button("Thêm proxy", add, { class: "primary" })],
    root: h("div", { class: "full inventory" },
      h("p", { class: "page-note" }, "Proxy AnyDrip biết tới. Dùng được nghĩa là đã qua kiểm tra và sẵn sàng cấp cho nhóm; chọn dòng để kiểm tra, cho phép, chặn hoặc xóa."),
      h("div", { class: "pills" }, pills.usable.node, pills.checking.node, pills.waiting.node, pills.failed.node),
      h("div", { class: "toolbar" }, search, state, protocol, source, h("span", { class: "spacer" }), chosen, all, bulk, range, previous, next),
      sheet("Proxy", table.root)),
    update: fillChoices,
    route(next) { follow(next); read(true); return true; },
    destroy() { stop(); clearTimeout(timer); },
  };
}
