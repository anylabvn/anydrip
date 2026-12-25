import { h, button, setText } from "../lib/dom.js";
import { sheet } from "../lib/pane.js";
import { fold } from "../lib/format.js";
import { api } from "../lib/api.js";
import { attempt } from "../lib/dialog.js";
import { memberName } from "../lib/directory.js";
import { errorText } from "../lib/labels.js";
import { refresh } from "../lib/store.js";
import { isRunning, watchRequests } from "../lib/requests.js";
import { requestTable } from "./shared.js";

const filters = { text: "", kind: "all" };
const kinds = { all: ["Tất cả", () => true], running: ["Đang chạy hoặc chờ", isRunning], failed: ["Lỗi hoặc bị từ chối", (row) => ["failed", "rejected"].includes(row.state)], done: ["Xong", (row) => row.state === "done"] };

export function mount() {
  let rows = [];
  const count = h("span", { class: "note" });
  const cancel = {
    id: "cancel", label: "", width: 52,
    make: (row, current) => button("Hủy", async (event) => {
      await attempt(event.currentTarget, () => api("queue", { action: "cancel", id: current().id }), "Đã hủy yêu cầu.");
      refresh();
    }),
    refresh: (node, row) => (node.hidden = !isRunning(row)),
  };
  const table = requestTable(["at", "id", "state", "harness", "model", "provider", "queued", "first", "elapsed", "attempts", "status", "error"], [cancel]);
  const text = h("input", { type: "search", placeholder: "Tìm mã, mô hình, ứng dụng, lỗi", "aria-label": "Tìm yêu cầu", value: filters.text, oninput: () => { filters.text = text.value; show(); } });
  const kind = h("select", { "aria-label": "Trạng thái", onchange: () => { filters.kind = kind.value; show(); } }, Object.entries(kinds).map(([value, [name]]) => h("option", { value }, name)));
  kind.value = filters.kind;
  function show() {
    const words = fold(filters.text).split(/\s+/).filter(Boolean);
    const matching = rows.filter((row) => kinds[filters.kind][1](row) && words.every((word) => fold([row.id, row.model, row.harness, memberName(row.provider), errorText(row.error), row.error, row.status].join(" ")).includes(word)));
    table.update(matching, rows.length ? "Không có yêu cầu nào khớp bộ lọc." : "Chưa có yêu cầu nào từ lúc khởi động.");
    setText(count, matching.length + " / " + rows.length + " yêu cầu gần nhất");
  }
  const watch = watchRequests((next) => { rows = next; show(); });
  return {
    title: "Yêu cầu",
    root: h("div", { class: "full" }, h("div", { class: "toolbar" }, text, kind, count), sheet("Yêu cầu đang chạy và mới xong", table.root)),
    update({ snapshot }) {
      if (!snapshot?.input) return;
      watch.update(snapshot);
    },
    destroy: watch.stop,
  };
}
