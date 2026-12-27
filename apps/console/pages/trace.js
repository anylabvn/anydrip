import { h, button, setText } from "../lib/dom.js";
import { createTable } from "../lib/table.js";
import { pane, link } from "../lib/pane.js";
import { fullTime, ms } from "../lib/format.js";
import { badge, errorText, label } from "../lib/labels.js";
import { findMember, proxyCell } from "../lib/directory.js";
import { spanText } from "../lib/event-text.js";
import { finishedRequests, watchRequests } from "../lib/requests.js";
import { api } from "../lib/api.js";
import { every } from "../lib/poll.js";
import { createRows, createSection } from "../lib/section.js";
import { eventsHref, fleetHref, traceHref } from "../shell/routes.js";
import { requestTable } from "./shared.js";
import { eventTable } from "./event-table.js";

const READ_MS = 2000;
const depth = { input: 0, router: 1, output: 2, tunnel: 3 };
const blank = { text: "\u00a0", title: "" };

function spanTable(scale) {
  return createTable({
    key: (row) => row.key, label: "Các bước của yêu cầu",
    rowClass: (row) => (row.match === "inferred" ? "loose" : ""),
    columns: [
      { id: "hop", label: "Bước", width: 164, get: (row) => ({ text: "\u2002".repeat(depth[row.hop] ?? 0) + spanText(row) + (row.attempt > 1 ? ", lần " + row.attempt : ""), title: label("hop", row.hop) + ": " + row.name }) },
      { id: "bar", label: scale, min: 120, make: () => h("div", { class: "bar-track" }, h("i")), refresh(node, row) {
        const bar = node.firstChild;
        bar.style.left = row.left + "%";
        bar.style.width = row.width + "%";
        bar.className = row.status === "error" ? "failed" : "";
        node.title = "Bắt đầu sau " + ms(row.offset) + ", kéo dài " + ms(row.ms);
      } },
      { id: "ms", label: "Kéo dài", width: 66, num: true, get: (row) => ms(row.ms) },
      { id: "via", label: "Qua", width: 140, get: (row) => {
        const member = findMember(row.provider);
        if (row.proxy) return proxyCell(row.proxy);
        return row.provider ? { text: member?.name || row.provider, href: member && fleetHref(member.fleet) } : blank;
      } },
      { id: "error", label: "Kết quả", width: 128, get: (row) => (row.status === "error" ? { text: errorText(row.error || "error"), tone: "error", title: row.error } : { text: "Đạt", tone: "ok" }) },
      { id: "match", label: "Liên kết", width: 90, get: (row) => ({ ...badge("match", row.match || "exact"), title: row.match ? "9Router không gửi lại mã yêu cầu. Đây là bước duy nhất khớp về thời gian." : "Mang đúng mã yêu cầu" }) },
    ],
  });
}

export function mount({ route }) {
  let id = route.args[0] || null, turn = 0, settled = false, known = [];
  const recent = requestTable(["at", "state", "model"], [], { onOpen: (row) => (location.hash = traceHref(row.id)) });
  const search = h("input", { type: "search", placeholder: "Nhập mã yêu cầu", "aria-label": "Mã yêu cầu", spellcheck: "false" });
  const find = h("form", { class: "toolbar", onsubmit: (event) => { event.preventDefault(); if (search.value.trim()) location.hash = traceHref(search.value.trim()); } }, search, h("button", { type: "submit" }, "Tìm"));
  const start = h("span", null, "0"), end = h("span");
  const spans = spanTable(h("span", { class: "scale" }, start, end));
  const heading = h("h2"), state = h("span", { class: "pill" }, h("b")), problem = h("p", { class: "reason tone-error", hidden: true }), message = h("p", { class: "empty" });
  const facts = createRows([
    ["Lúc", (row) => row.at],
    ["Ứng dụng", (row) => row.harness],
    ["Mô hình", (row) => row.model],
    ["HTTP", (row) => row.status],
    ["Mất", (row) => row.ms],
  ], "Yêu cầu");
  const steps = createSection("Các bước của yêu cầu", {}, spans.root);
  const events = eventTable({ skip: ["trace", "proxy"], empty: "Không có sự kiện nào gắn với yêu cầu này." });
  const all = link("Mở trong Sự kiện", "#events");
  const loose = h("p", { class: "note", hidden: true }, "Bước ghi Suy đoán không mang mã yêu cầu, nên có thể thuộc yêu cầu khác.");
  const content = h("div", { class: "trace-detail" },
    h("header", null, heading, state, h("div", { class: "pane-tools" }, button("Chép mã", () => navigator.clipboard.writeText(id).catch(() => {})))),
    facts.root, problem, steps.root, loose,
    pane("Sự kiện liên quan", { links: [all], className: "grow" }, events.root));

  // Every step is stored when it ends, so a running request shows only the steps already finished.
  function show(list, log) {
    const whole = list.find((span) => span.hop === "input" && ["request", "rejected"].includes(span.name));
    const first = Math.min(...list.map((span) => span.at)), total = Math.max(1, ...list.map((span) => span.at + span.ms - first));
    const rows = list.map((span, index) => {
      const left = ((span.at - first) / total) * 100;
      return { ...span, key: [span.hop, span.name, span.at, span.proxy, index].join("|"), offset: span.at - first, left, width: Math.max(0.4, Math.min(100 - left, (span.ms / total) * 100)) };
    }).sort((a, b) => a.at - b.at || (depth[a.hop] ?? 9) - (depth[b.hop] ?? 9));
    setText(end, list.length ? ms(total) : "");
    spans.update(rows, "Chưa có bước nào xong.");
    loose.hidden = !rows.some((row) => row.match === "inferred");
    const [final] = finishedRequests(log), last = final || known.find((row) => row.id === id);
    const error = whole?.error || final?.error;
    setText(heading, "Yêu cầu " + id);
    state.className = "pill " + (error ? "error" : final ? "ok" : "info");
    setText(state.firstChild, error ? "Lỗi" : final ? "Xong" : "Đang chạy");
    facts.update({
      at: fullTime(whole?.at ?? last?.at), harness: last?.harness, model: last?.model,
      status: last?.status || null, ms: whole ? ms(whole.ms) : final ? ms(final.elapsedMs) : "đang chạy",
    });
    problem.hidden = !error;
    setText(problem, error ? errorText(error) : "");
    settled = !!(whole && final);
  }
  async function read(force = false) {
    if (!id || (settled && !force)) return;
    const mine = turn;
    try {
      const [{ spans: list }, { rows }] = await Promise.all([api("trace", { id }), api("events", { filter: { trace: id }, limit: 200 })]);
      if (mine !== turn) return;
      const log = rows.filter((row) => row.area !== "trace");
      if (!list.length && !log.length && !known.some((row) => row.id === id)) throw Error("Không còn dữ liệu của yêu cầu này.");
      show(list, log);
      events.update(log);
      message.hidden = true;
      content.hidden = false;
    } catch (error) {
      if (mine !== turn || error.offline) return;
      content.hidden = true;
      message.hidden = false;
      setText(message, error.message);
    }
  }
  function open(next) {
    id = next.args[0] || null;
    turn++;
    settled = false;
    recent.select(id);
    content.hidden = true;
    message.hidden = false;
    setText(message, id ? "Đang đọc." : "Chọn một yêu cầu ở bên trái để xem từng bước.");
    all.setAttribute("href", eventsHref({ trace: id }));
    read(true);
  }
  const watch = watchRequests((rows) => { known = rows; recent.update(rows); });
  open(route);
  const stop = every(READ_MS, () => read());
  return {
    title: "Theo vết yêu cầu",
    root: h("div", { class: "trace-page" }, h("section", { class: "pane trace-list", "aria-label": "Yêu cầu gần đây" }, find, recent.root), h("section", { class: "trace-main", "aria-label": "Đường đi của yêu cầu" }, message, content)),
    update({ snapshot }) { watch.update(snapshot); },
    route(next) { open(next); return true; },
    destroy() { stop(); watch.stop(); turn++; },
  };
}
