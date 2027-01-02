import { h, button, setText } from "../lib/dom.js";
import { createTable } from "../lib/table.js";
import { link } from "../lib/pane.js";
import { directory, proxyAddress, proxyCell } from "../lib/directory.js";
import { ago, fullTime, ms, num, ratio, until } from "../lib/format.js";
import { badge, errorText, label, options } from "../lib/labels.js";
import { api } from "../lib/api.js";
import { every } from "../lib/poll.js";
import { attempt, confirmAction, openDialog, toast } from "../lib/dialog.js";
import { store } from "../lib/store.js";
import { createPill } from "../lib/cards.js";
import { configHref, fleetHref, hashFor } from "../shell/routes.js";

const when = (at) => (at ? { text: ago(at), title: fullTime(at) } : { text: "Chưa lần nào", tone: "muted" });
const pool = (row) => {
  if (row.quota) return { text: "Có quota", tone: "ok", title: "AI service đã trả lời qua proxy này" };
  if (row.cooling) return { text: "Chờ quota", tone: "warn", title: row.recoverAt ? "Kiểm tra lại " + until(row.recoverAt * 1000) : "Chờ sang ngày UTC mới" };
  if (row.blocked) return { text: "Bị chặn", tone: "error", title: row.recoverAt ? "Mở lại " + until(row.recoverAt * 1000) : "Đang cách ly" };
  return row.alive ? { text: "Sống", title: "Kết nối được, chưa thử qua AI service" } : { text: "—", tone: "muted" };
};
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
    id: "pick", label: "", width: 40,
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
      { id: "address", sortKey: "url", label: "Địa chỉ", width: 162, get: (row) => ({ ...proxyCell(row.url), copy: proxyAddress(row.url), copyLabel: "Chép địa chỉ proxy" }) },
      { id: "protocol", sortKey: "protocol", label: "Loại", width: 68, get: (row) => row.protocol?.toUpperCase() },
      { id: "state", sortKey: "state", label: "Trạng thái", width: 156, get: (row) => (row.checking ? { text: "Đang kiểm tra", tone: "info" } : badge("proxy", row.state)) },
      { id: "pool", label: "Pool", width: 96, get: pool },
      { id: "ms", sortKey: "ms", label: "Độ trễ", width: 60, num: true, get: (row) => ms(row.ms) },
      { id: "quality", sortKey: "quality", label: "Tỷ lệ đạt", width: 68, num: true, get: (row) => ratio(row.quality, 1) },
      { id: "verified", sortKey: "verifiedAt", label: "Đạt lúc", width: 94, num: true, get: (row) => when(row.verifiedAt) },
      { id: "checked", sortKey: "checkedAt", label: "Kiểm tra lúc", width: 94, num: true, get: (row) => when(row.checkedAt) },
      { id: "failures", sortKey: "failures", label: "Trượt", title: "Số lần trượt kiểm tra liên tiếp", width: 54, num: true, get: (row) => num(row.failures) },
      { id: "member", label: "Đang dùng bởi", width: 100, get: member },
      { id: "source", label: "Nguồn", width: 92, get: (row) => row.sources.map((name) => (name === "manual" ? "Nhập tay" : name)).join(", ") },
      { id: "reason", label: "Lý do", min: 78, get: (row) => ({ text: row.reason, title: [row.reason, row.error && errorText(row.error)].filter(Boolean).join(" ") }) },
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

  const act = (name, action, done, question, options) => button(name, async (event) => {
    const control = event.currentTarget, ids = [...picked];
    if (question && !(await confirmAction(name + " " + num(ids.length) + " proxy", question, name, true, options))) return;
    if (await attempt(control, () => api("proxies", { action, ids }), done + " " + num(ids.length) + " proxy.")) picked.clear();
    showPicked();
    read();
  });
  const bulk = [
    act("Kiểm tra", "check", "Đang kiểm tra"), act("Cho phép", "allow", "Đã cho phép"),
    act("Chặn", "block", "Đã chặn", "Proxy bị chặn không bao giờ được dùng, kể cả khi đạt kiểm tra. Provider đang dùng sẽ được đổi proxy.", {
      details: ["Proxy bị chặn không được cấp cho provider nào.", "Provider đang dùng proxy này sẽ được đổi sang proxy khác.", "Có thể bỏ chặn bằng nút Cho phép."],
    }),
    act("Xóa", "remove", "Đã xóa", "Proxy bị xóa khỏi danh sách. Nếu nguồn vẫn có proxy này, lần tải sau sẽ thêm lại.", {
      details: ["Proxy bị xóa khỏi danh sách của AnyDrip.", "Provider đang dùng proxy này sẽ được đổi sang proxy khác.", "Nếu nguồn vẫn còn proxy này, lần tải sau sẽ thêm lại."],
    }),
  ];
  bulk[3].classList.add("danger");
  const chosen = h("b");
  const all = button("Chọn cả trang", () => { const full = rows.every((row) => picked.has(row.id)); rows.forEach((row) => (full ? picked.delete(row.id) : picked.add(row.id))); table.update(rows); showPicked(); });
  const clearPicked = button("Bỏ chọn", () => { picked.clear(); table.update(rows); showPicked(); }, { class: "link-button" });
  const toolbar = h("div", { class: "toolbar" }, search, state, protocol, source, h("span", { class: "spacer" }), all);
  const bulkBar = h("div", { class: "bulk-bar", role: "region", "aria-label": "Thao tác với proxy đã chọn", hidden: true },
    h("span", null, "Đã chọn ", chosen), bulk, h("span", { class: "spacer" }), clearPicked);
  const chips = h("div", { class: "chips filter-chips", hidden: true });
  const foot = h("div", { class: "table-foot" }, range, h("span", { class: "spacer" }), previous, next);
  const paneBody = h("div", { class: "pane-body" }, table.root);
  let chipSignature = "";
  function showPicked() {
    setText(chosen, num(picked.size));
    toolbar.hidden = picked.size > 0;
    bulkBar.hidden = !picked.size;
    all.textContent = rows.length && rows.every((row) => picked.has(row.id)) ? "Bỏ chọn trang" : "Chọn cả trang";
  }
  const chipText = {
    text: (value) => "Tìm: " + value,
    state: (value) => "Trạng thái: " + label("proxy", value),
    protocol: (value) => "Loại: " + value.toUpperCase(),
    source: (value) => "Nguồn: " + (value === "manual" ? "Nhập tay" : value),
  };
  function clearOne(name) {
    filter[name] = "";
    if (name === "text") search.value = "";
    if (name === "state") state.value = "";
    if (name === "protocol") protocol.value = "";
    if (name === "source") source.value = "";
    offset = 0;
    read(true);
  }
  function showChips() {
    const active = Object.keys(chipText).filter((name) => filter[name]);
    const signature = active.map((name) => name + "=" + filter[name]).join("|");
    if (signature === chipSignature) return;
    chipSignature = signature;
    chips.hidden = !active.length;
    const nodes = active.map((name) => {
      const text = chipText[name](filter[name]);
      return button(text + "  ×", () => clearOne(name), { "aria-label": "Bỏ lọc " + text });
    });
    if (active.length) nodes.push(button("Xóa tất cả", clearFilters, { class: "chip-clear" }));
    chips.replaceChildren(...nodes);
  }
  async function add() {
    const text = h("textarea", { rows: 10, spellcheck: "false", "aria-label": "Danh sách proxy", placeholder: "http://127.0.0.1:8080\nsocks5://ten:matkhau@127.0.0.1:1080" });
    let added = 0;
    const done = await openDialog({
      title: "Thêm proxy", submitLabel: "Thêm", cancelLabel: "Bỏ qua", body: [h("p", null, "Mỗi dòng một địa chỉ. Proxy nhập tay không cần duyệt nhưng vẫn phải đạt kiểm tra."), text],
      submit: async () => {
        if (!text.value.trim()) throw Error("Chưa nhập địa chỉ nào. Mỗi dòng một địa chỉ proxy.");
        added = (await api("proxies", { action: "add", text: text.value })).count;
      },
    });
    if (done) { toast("Đã thêm " + num(added) + " proxy."); read(); }
  }
  function clearFilters() {
    for (const name of Object.keys(filter)) filter[name] = "";
    search.value = "";
    state.value = protocol.value = source.value = "";
    offset = 0;
    history.replaceState(null, "", hashFor("inventory"));
    read(true);
  }
  async function read(top = false) {
    const mine = ++turn;
    showChips();
    try {
      const wanted = Object.fromEntries(Object.entries(filter).filter(([, value]) => value));
      const data = await api("proxies", { action: "list", filter: wanted, sort: (sort.dir === "desc" ? "-" : "") + sort.key, offset, limit: PAGE });
      if (mine !== turn) return;
      rows = data.rows;
      total = data.total;
      const filtered = Object.keys(wanted).length > 0;
      table.update(rows,
        filtered ? "Không có proxy nào khớp bộ lọc. Xóa bộ lọc để xem toàn bộ danh sách." : "Thêm nguồn proxy để AnyDrip tự tải, hoặc dán danh sách proxy vào.",
        filtered ? button("Xóa bộ lọc", clearFilters) : [link("Thêm nguồn proxy", "#sources"), button("Thêm proxy", add)],
        filtered ? { icon: "filter", title: "Không khớp bộ lọc" } : { icon: "inventory", title: "Chưa có proxy nào" });
      if (top) paneBody.scrollTop = 0;
      setText(range, total ? num(offset + 1) + " đến " + num(offset + rows.length) + " / " + num(total) : "");
      previous.disabled = offset === 0;
      next.disabled = offset + rows.length >= total;
      showPicked();
    } catch (error) {
      if (mine === turn && !error.offline) table.update(rows, "Không đọc được: " + error.message, [button("Thử lại", () => read(true)), link("Xem sự kiện lỗi", "#events?level=error")], { icon: "alertCircle", title: "Không đọc được danh sách proxy", tone: "error" });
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
    showChips();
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
    links: [link("Cấu hình kiểm tra", configHref("proxy")), link("Nguồn proxy", "#sources"), link("Cung cấp proxy", "#supply")],
    actions: [button("Thêm proxy", add, { class: "primary" })],
    root: h("div", { class: "full inventory" },
      h("p", { class: "page-note" }, "Proxy AnyDrip biết tới. Dùng được nghĩa là đã qua kiểm tra và sẵn sàng cấp cho nhóm; chọn dòng để kiểm tra, cho phép, chặn hoặc xóa."),
      h("div", { class: "pills" }, pills.usable.node, pills.checking.node, pills.waiting.node, pills.failed.node),
      toolbar, chips, bulkBar,
      h("section", { class: "pane grow", "aria-label": "Proxy" }, paneBody, foot)),
    update: fillChoices,
    route(next) { follow(next); read(true); return true; },
    destroy() { stop(); clearTimeout(timer); turn++; },
  };
}
