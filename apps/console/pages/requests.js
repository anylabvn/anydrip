import { h, button, setText } from "../lib/dom.js";
import { sheet, link } from "../lib/pane.js";
import { fold, num } from "../lib/format.js";
import { api } from "../lib/api.js";
import { attempt, toast } from "../lib/dialog.js";
import { copyText } from "../lib/cell.js";
import { memberName, onDirectory } from "../lib/directory.js";
import { errorText } from "../lib/labels.js";
import { refresh, store } from "../lib/store.js";
import { isRunning, watchRequests } from "../lib/requests.js";
import { createPill } from "../lib/cards.js";
import { createTabs } from "../lib/tabs.js";
import { requestTable } from "./shared.js";

const filters = { text: "", kind: "all" };
const kinds = { all: ["Tất cả", () => true], running: ["Đang chạy hoặc chờ", isRunning], failed: ["Lỗi hoặc bị từ chối", (row) => ["failed", "rejected"].includes(row.state)], done: ["Xong", (row) => row.state === "done"] };
const modes = [["all", "Tất cả"], ["running", "Đang chạy"], ["failed", "Lỗi"], ["done", "Xong"]];

export function mount() {
  let rows = [];
  const count = h("span", { class: "note" });
  const pills = {
    running: createPill("Đang chạy"), done: createPill("Xong"), failed: createPill("Lỗi"), rejected: createPill("Bị từ chối"),
  };
  const cancel = {
    id: "cancel", label: "", width: 56,
    make: (row, current) => button("Hủy", async (event) => {
      await attempt(event.currentTarget, () => api("queue", { action: "cancel", id: current().id }), "Đã hủy yêu cầu.");
      refresh();
    }),
    refresh: (node, row) => (node.hidden = !isRunning(row)),
  };
  const table = requestTable(["at", "id", "state", "harness", "model", "provider", "queued", "first", "elapsed", "attempts", "status", "error"], [cancel]);
  const text = h("input", { type: "search", placeholder: "Tìm mã, mô hình, ứng dụng, lỗi", "aria-label": "Tìm yêu cầu", value: filters.text, oninput: () => { filters.text = text.value; show(); } });
  const baseCode = h("code");
  const baseHint = h("span", { class: "empty-base" }, "Địa chỉ gửi yêu cầu: ", baseCode, button("Chép địa chỉ", async () => {
    if (!baseCode.textContent) return;
    await copyText(baseCode.textContent);
    toast("Đã chép địa chỉ.");
  }));
  const nav = createTabs(modes.map(([id, label]) => ({ id, label, onSelect: (next) => { filters.kind = next; nav.set(next); show(); } })), { label: "Lọc theo trạng thái" });
  function clearFilters() {
    filters.text = "";
    filters.kind = "all";
    text.value = "";
    nav.set("all");
    show();
  }
  function show() {
    const words = fold(filters.text).split(/\s+/).filter(Boolean);
    const matching = rows.filter((row) => kinds[filters.kind][1](row) && words.every((word) => fold([row.id, row.model, row.harness, memberName(row.provider), errorText(row.error), row.error, row.status].join(" ")).includes(word)));
    const baseUrl = store.snapshot?.input?.baseUrl || "";
    baseCode.textContent = baseUrl;
    const action = rows.length
      ? (matching.length ? null : button("Xóa bộ lọc", clearFilters))
      : [link("Mở Relay đầu vào", "#input"), link("Xem biểu đồ", "#charts")];
    const look = rows.length
      ? (matching.length ? null : { icon: "filter", title: "Không khớp bộ lọc" })
      : { icon: "requests", title: "Chưa có yêu cầu nào", hint: baseUrl ? baseHint : null };
    table.update(matching, rows.length ? "Không có yêu cầu nào khớp bộ lọc." : "Yêu cầu từ ứng dụng sẽ hiện ở đây. Gửi yêu cầu tới địa chỉ bên dưới để bắt đầu.", action, look);
    setText(count, matching.length + " / " + rows.length + " yêu cầu gần nhất");
    const tally = (test) => rows.filter(test).length;
    const state = (pill, value, tone) => pill.set({ text: num(value), tone: value ? tone : "" });
    state(pills.running, tally(isRunning), "info");
    state(pills.done, tally((row) => row.state === "done"), "ok");
    state(pills.failed, tally((row) => row.state === "failed"), "error");
    state(pills.rejected, tally((row) => row.state === "rejected"), "warn");
  }
  nav.set(filters.kind);
  const problem = h("div", { class: "notice tone-error", role: "status", hidden: true });
  const watch = watchRequests((next) => { rows = next; show(); }, (error) => {
    problem.hidden = !error;
    if (error) problem.replaceChildren(h("b", null, "Không đọc được yêu cầu đã xong"), error.message + " Đang thử lại mỗi 2 giây.");
  });
  const stopDirectory = onDirectory(show);
  return {
    title: "Yêu cầu",
    links: [link("Sự kiện lỗi", "#events?level=error"), link("Theo vết yêu cầu", "#trace")],
    root: h("div", { class: "full requests-page" },
      h("p", { class: "page-note" }, "Yêu cầu từ ứng dụng đi qua relay đầu vào. Chọn một dòng để mở đường đi của yêu cầu; nút Hủy dừng yêu cầu đang chạy hoặc đang chờ."),
      h("div", { class: "pills" }, pills.running.node, pills.done.node, pills.failed.node, pills.rejected.node),
      problem,
      h("div", { class: "tabs-row" }, nav.root, h("span", { class: "spacer" }), text, count),
      sheet("Yêu cầu đang chạy và mới xong", table.root)),
    update({ snapshot }) {
      if (!snapshot?.input) return;
      watch.update(snapshot);
    },
    destroy() { watch.stop(); stopDirectory(); },
  };
}
