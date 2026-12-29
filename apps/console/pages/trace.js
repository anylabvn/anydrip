import { h, button, setText } from "../lib/dom.js";
import { createTable } from "../lib/table.js";
import { copyText } from "../lib/cell.js";
import { pane, link, emptyState } from "../lib/pane.js";
import { fullTime, ms, ratio } from "../lib/format.js";
import { badge, errorText, label } from "../lib/labels.js";
import { findMember, proxyCell } from "../lib/directory.js";
import { spanText } from "../lib/event-text.js";
import { finishedRequests, watchRequests } from "../lib/requests.js";
import { api } from "../lib/api.js";
import { every } from "../lib/poll.js";
import { createRows, createSection } from "../lib/section.js";
import { toast } from "../lib/dialog.js";
import { eventsHref, fleetHref, traceHref } from "../shell/routes.js";
import { requestTable } from "./shared.js";
import { eventTable } from "./event-table.js";

const READ_MS = 2000;
const depth = { input: 0, router: 1, output: 2, tunnel: 3 };
const HOPS = [["input", "Đầu vào"], ["router", "9Router"], ["output", "Đầu ra"], ["tunnel", "Proxy"]];
const blank = { text: "\u00a0", title: "" };

// The longest chain of non-overlapping steps inside the whole request: the steps that decide its total time.
function criticalChain(rows) {
  const whole = rows.find((row) => row.hop === "input" && ["request", "rejected"].includes(row.name));
  const pool = rows.filter((row) => row !== whole).sort((a, b) => a.offset - b.offset || b.ms - a.ms);
  if (!pool.length) return whole ? [whole] : [];
  const best = pool.map((row) => ({ sum: row.ms, prev: -1 }));
  for (let i = 0; i < pool.length; i++) {
    for (let j = 0; j < i; j++) {
      if (pool[j].offset + pool[j].ms <= pool[i].offset + 0.5 && best[j].sum + pool[i].ms > best[i].sum) {
        best[i] = { sum: best[j].sum + pool[i].ms, prev: j };
      }
    }
  }
  let end = 0;
  for (let i = 1; i < pool.length; i++) if (best[i].sum > best[end].sum) end = i;
  const chain = [];
  for (let at = end; at >= 0; at = best[at].prev) chain.unshift(pool[at]);
  return chain;
}

function spanTable(scale) {
  return createTable({
    key: (row) => row.key, label: "Các bước của yêu cầu",
    rowClass: (row) => [row.match === "inferred" ? "loose" : "", row.critical ? "critical" : ""].filter(Boolean).join(" "),
    columns: [
      { id: "hop", label: "Bước", width: 172, get: (row) => ({ text: "\u2002".repeat(depth[row.hop] ?? 0) + spanText(row) + (row.attempt > 1 ? ", lần " + row.attempt : ""), title: label("hop", row.hop) + ": " + row.name + (row.critical ? " · đường găng" : "") }) },
      { id: "bar", label: scale, min: 96, make: () => h("div", { class: "bar-track" }, h("i")), refresh(node, row) {
        const bar = node.firstChild;
        bar.style.left = row.left + "%";
        bar.style.width = row.width + "%";
        bar.className = row.status === "error" ? "failed" : "";
        node.className = "bar-track hop-" + row.hop + (row.critical ? " critical" : "");
        node.title = "Bắt đầu sau " + ms(row.offset) + ", kéo dài " + ms(row.ms) + ", " + ratio(row.ms, row.total) + " tổng thời gian";
      } },
      { id: "ms", label: "Kéo dài", width: 64, num: true, get: (row) => ms(row.ms) },
      { id: "pct", label: "Tỷ lệ", width: 60, num: true, get: (row) => ({ text: ratio(row.ms, row.total), title: ratio(row.ms, row.total) + " tổng thời gian" }) },
      { id: "via", label: "Qua", width: 122, get: (row) => {
        const member = findMember(row.provider);
        if (row.proxy) return proxyCell(row.proxy);
        return row.provider ? { text: member?.name || row.provider, href: member && fleetHref(member.fleet) } : blank;
      } },
      { id: "error", label: "Kết quả", width: 118, get: (row) => (row.status === "error" ? { text: errorText(row.error || "error"), tone: "error", title: row.error } : { text: "Đạt", tone: "ok" }) },
      { id: "match", label: "Liên kết", width: 108, get: (row) => ({ ...badge("match", row.match || "exact"), title: row.match ? "9Router không gửi lại mã yêu cầu. Đây là bước duy nhất khớp về thời gian." : "Mang đúng mã yêu cầu" }) },
    ],
  });
}

export function mount({ route }) {
  let id = route.args[0] || null, turn = 0, settled = false, known = [];
  let lastRows = [], lastCritical = [], lastTotal = 0;
  const recent = requestTable(["at", "state", "model"], [], { compact: true, onOpen: (row) => (location.hash = traceHref(row.id)) });
  const search = h("input", { type: "search", placeholder: "Nhập mã yêu cầu", "aria-label": "Mã yêu cầu", spellcheck: "false" });
  const find = h("form", { class: "toolbar", onsubmit: (event) => { event.preventDefault(); if (search.value.trim()) location.hash = traceHref(search.value.trim()); } }, search, h("button", { type: "submit" }, "Tìm"));
  const start = h("span", null, "0"), end = h("span");
  const spans = spanTable(h("span", { class: "scale" }, start, " → ", end));
  const heading = h("h2"), state = h("span", { class: "pill" }, h("b")), problem = h("p", { class: "reason tone-error", hidden: true }), message = h("div", { class: "trace-message" });
  const summary = h("div", { class: "trace-summary", hidden: true });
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
  const copy = button("Chép mã", async () => {
    if (!id) return;
    await copyText(id);
    copy.textContent = "Đã chép";
    clearTimeout(copy.timer);
    copy.timer = setTimeout(() => { copy.textContent = "Chép mã"; }, 1400);
  });
  const copyTrace = button("Chép thác nước", async () => {
    if (!lastRows.length) return;
    await copyText(waterfallText());
    copyTrace.textContent = "Đã chép";
    clearTimeout(copyTrace.timer);
    copyTrace.timer = setTimeout(() => { copyTrace.textContent = "Chép thác nước"; }, 1400);
    toast("Đã chép thác nước.");
  });
  const content = h("div", { class: "trace-detail" },
    h("header", null, heading, state, h("div", { class: "pane-tools" }, copyTrace, copy)),
    facts.root, problem, summary, steps.root, loose,
    pane("Sự kiện liên quan", { links: [all], className: "grow" }, events.root));

  const stepName = (row) => spanText(row) + (row.attempt > 1 ? " (lần " + row.attempt + ")" : "");
  function waterfallText() {
    const criticalMs = lastCritical.reduce((sum, row) => sum + row.ms, 0);
    const lines = ["Yêu cầu " + id + " · " + ms(lastTotal) + " · " + lastRows.length + " bước" + (lastCritical.length ? " · đường găng " + ms(criticalMs) + " (" + ratio(criticalMs, lastTotal) + ")" : "")];
    if (lastCritical.length) lines.push("Đường găng: " + lastCritical.map(stepName).join(" → "));
    for (const row of lastRows) {
      lines.push([
        "+" + ms(row.offset),
        ms(row.ms),
        ratio(row.ms, row.total),
        "[" + row.hop + "]",
        stepName(row),
        row.status === "error" ? "LỖI " + (row.error || "") : "Đạt",
        row.match === "inferred" ? "Suy đoán" : "",
      ].filter(Boolean).join("  "));
    }
    return lines.join("\n");
  }

  function renderSummary(rows, chain, total) {
    summary.hidden = !rows.length;
    if (!rows.length) return;
    const failed = rows.filter((row) => row.status === "error").length;
    const criticalMs = chain.reduce((sum, row) => sum + row.ms, 0);
    const stat = (name, value, tone) => h("div", { class: "trace-stat" }, h("span", null, name), h("b", { class: tone || null }, value));
    const legend = h("div", { class: "trace-legend", role: "group", "aria-label": "Màu theo chặng" },
      HOPS.map(([hop, name]) => h("span", { class: "trace-legend-item" }, h("i", { class: "hop-dot hop-" + hop }), name)));
    const criticalLine = chain.length
      ? h("p", { class: "trace-critical" },
        h("span", { class: "critical-mark", "aria-hidden": "true" }, "◆"),
        "Đường găng: ", h("b", null, chain.map(stepName).join(" → ")),
        " · " + ms(criticalMs) + " (" + ratio(criticalMs, total) + " tổng thời gian)")
      : null;
    summary.replaceChildren(
      h("div", { class: "trace-summary-top" },
        h("div", { class: "trace-stats" },
          stat("Tổng thời gian", ms(total)),
          stat("Số bước", String(rows.length)),
          stat("Lỗi", String(failed), failed ? "tone-error" : null),
          stat("Đường găng", chain.length ? ms(criticalMs) + " · " + ratio(criticalMs, total) : "—")),
        legend),
      criticalLine);
  }

  // Every step is stored when it ends, so a running request shows only the steps already finished.
  function show(list, log) {
    const whole = list.find((span) => span.hop === "input" && ["request", "rejected"].includes(span.name));
    const first = Math.min(...list.map((span) => span.at)), total = Math.max(1, ...list.map((span) => span.at + span.ms - first));
    const rows = list.map((span, index) => {
      const left = ((span.at - first) / total) * 100;
      return { ...span, key: [span.hop, span.name, span.at, span.proxy, index].join("|"), offset: span.at - first, left, width: Math.max(0.4, Math.min(100 - left, (span.ms / total) * 100)), total };
    }).sort((a, b) => a.at - b.at || (depth[a.hop] ?? 9) - (depth[b.hop] ?? 9));
    const chain = criticalChain(rows);
    const critical = new Set(chain.map((row) => row.key));
    rows.forEach((row) => { row.critical = critical.has(row.key); });
    lastRows = rows;
    lastCritical = chain;
    lastTotal = total;
    setText(end, list.length ? ms(total) : "");
    spans.update(rows, "Chưa có bước nào xong.");
    loose.hidden = !rows.some((row) => row.match === "inferred");
    renderSummary(rows, chain, total);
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
      message.replaceChildren(emptyState({
        icon: "alertCircle", title: "Không đọc được yêu cầu", text: error.message, tone: "error", role: "alert",
        actions: [button("Thử lại", () => read(true)), link("Về danh sách yêu cầu", "#trace")],
      }));
    }
  }
  function open(next) {
    id = next.args[0] || null;
    turn++;
    settled = false;
    lastRows = [];
    lastCritical = [];
    lastTotal = 0;
    recent.select(id);
    content.hidden = true;
    message.hidden = false;
    message.replaceChildren(id ? h("p", { class: "empty" }, "Đang đọc.") : emptyState({
      icon: "trace", title: "Chọn một yêu cầu",
      text: "Chọn một dòng để xem từng bước, thời gian và sự kiện liên quan; bấm vào mã yêu cầu ở bảng Yêu cầu để mở tại đây.",
      actions: [link("Mở danh sách yêu cầu", "#requests")],
    }));
    all.setAttribute("href", eventsHref({ trace: id }));
    read(true);
  }
  const watch = watchRequests((rows) => { known = rows; recent.update(rows); });
  open(route);
  const stop = every(READ_MS, () => read());
  return {
    title: "Theo vết yêu cầu",
    links: [link("Yêu cầu", "#requests"), link("Sự kiện", "#events")],
    root: h("div", { class: "full trace-view" },
      h("p", { class: "page-note" }, "Chọn một dòng để xem từng bước, thời gian và sự kiện liên quan; bấm vào mã yêu cầu ở bảng Yêu cầu để mở tại đây."),
      h("div", { class: "trace-page" }, h("section", { class: "pane trace-list", "aria-label": "Yêu cầu gần đây" }, find, recent.root), h("section", { class: "trace-main", "aria-label": "Đường đi của yêu cầu" }, message, content))),
    update({ snapshot }) { watch.update(snapshot); },
    route(next) { open(next); return true; },
    destroy() { stop(); watch.stop(); clearTimeout(copy.timer); clearTimeout(copyTrace.timer); turn++; },
  };
}
