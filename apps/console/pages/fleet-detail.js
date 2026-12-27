import { h, button, setText } from "../lib/dom.js";
import { createTable } from "../lib/table.js";
import { pane, link } from "../lib/pane.js";
import { retryCell } from "../lib/cell.js";
import { ago, fold, fullTime, ms, num, until } from "../lib/format.js";
import { badge, label } from "../lib/labels.js";
import { proxyAddress, proxyCell } from "../lib/directory.js";
import { api } from "../lib/api.js";
import { createMetric } from "../lib/cards.js";
import { createPoolMap, advise } from "../lib/pool.js";
import { store } from "../lib/store.js";
import { draft } from "../config/draft.js";
import { attempt, confirmAction } from "../lib/dialog.js";
import { configHref, eventsHref, hashFor } from "../shell/routes.js";

const blank = { text: "\u00a0", title: "" };
export const reasonText = (reason) => [reason?.message, reason?.action].filter(Boolean).join(" ");
// null means no attempt is scheduled: the operator has to clear it. 0 means it is being worked on.
const waitText = (at) => (at ? "Tự thử lại " + until(at) + "." : at === null ? "Cần bạn xử lý." : "");
const memberReason = (row) => [row.reason, row.action, row.reason && waitText(row.nextAttemptAt)].filter(Boolean).join(" ");
const moment = (at) => (at ? { text: ago(at), title: fullTime(at) } : { text: "Chưa lần nào", tone: "muted" });

// What AnyDrip does next with a provider in each state.
const nextStep = {
  cooldown: "Hết thời gian chờ thì tự chạy lại, giữ nguyên danh tính và proxy.",
  auth: "Đứng yên cho tới khi bạn chọn Thử lại ngay, không bị thay.",
  no_key: "Đứng yên cho tới khi có khóa, không bị thay.",
  replacing: "Khi provider mới chạy được, provider này bị gỡ.",
  standby: "Được thử gọi riêng; khi đạt, provider này thay provider cũ.",
  broken: "Đã ngừng dùng, không tự thay.",
};
const shortId = (id) => String(id).slice(0, 8);
// A replacement keeps the name of the provider it replaces, so only the id tells them apart.
const eventsOf = (id) => ({ text: shortId(id), href: eventsHref({ provider: id }), mono: true, title: "Xem sự kiện của provider " + id });

// A replacement that has not taken over yet stands right below the provider it replaces.
function arrange(members) {
  const staying = new Set(members.filter((row) => row.state !== "removing").map((row) => row.id));
  const successors = new Map(members.filter((row) => staying.has(row.replaces)).map((row) => [row.replaces, row]));
  return members.filter((row) => !staying.has(row.replaces)).flatMap((row) => {
    const next = successors.get(row.id);
    return next ? [{ ...row, leaving: true }, { ...next, pending: true }] : [row];
  });
}

function memberTable(onOpen) {
  return createTable({
    key: (row) => row.id, label: "Provider", empty: "Chưa có provider nào được tạo.", onOpen, rowClass: (row) => (row.pending ? "successor" : row.leaving ? "replaced" : ""),
    columns: [
      { id: "name", label: "Provider", width: 140, get: (row) => ({ text: (row.pending ? "↳ " : "") + row.name, href: eventsHref({ provider: row.id }), title: "Xem sự kiện của " + row.name }), sort: (row) => row.name },
      { id: "state", label: "Trạng thái", width: 124, get: (row) => badge("member", row.state), sort: (row) => label("member", row.state) },
      { id: "replaces", label: "Thay cho", width: 76, get: (row) => (row.replaces ? eventsOf(row.replaces) : blank), sort: (row) => row.replaces },
      { id: "proxy", label: "Proxy", width: 146, get: (row) => (row.proxy ? proxyCell(row.proxy) : { text: "Chưa có", tone: "muted" }), sort: (row) => row.proxy },
      { id: "reason", label: "Lý do và việc cần làm", min: 200, wrap: true, get: (row) => (row.reason ? memberReason(row) : blank) },
      { id: "next", label: "Thử lại", width: 96, num: true, get: (row) => retryCell(row.nextAttemptAt) },
      { id: "requests", label: "Yêu cầu", width: 64, num: true, get: (row) => num(row.requests), sort: (row) => row.requests },
      { id: "failures", label: "Lỗi", width: 42, num: true, get: (row) => ({ text: num(row.failures), tone: row.failures ? "error" : null }), sort: (row) => row.failures },
      { id: "p95", wide: true, label: "p95", width: 70, num: true, get: (row) => ms(row.p95Ms), sort: (row) => row.p95Ms },
      { id: "ok", wide: true, label: "Chạy tốt lúc", width: 96, num: true, get: (row) => moment(row.lastOkAt), sort: (row) => row.lastOkAt },
      { id: "created", wide: true, label: "Tạo lúc", width: 96, num: true, get: (row) => ({ ...moment(row.createdAt), tone: null }), sort: (row) => row.createdAt },
    ],
  });
}

// Identity is made once with the provider and never changes, so it is shown as plain text.
function createInspector() {
  const state = h("p"), name = h("b"), why = h("span"), identity = h("p", { class: "note" });
  const client = h("code"), machine = h("code"), created = h("span");
  state.append(name, " ", why);
  identity.append("Mã ứng dụng ", client, ", mã máy ", machine, ", ", created);
  const root = h("aside", { class: "param-help member-help", "aria-label": "Provider đang chọn" }, state, identity);
  return {
    root,
    update(row) {
      root.hidden = !row;
      if (!row) return;
      setText(name, row.name + ":");
      setText(why, [row.reason || label("member", row.state) + ".", row.action, row.reason && waitText(row.nextAttemptAt), nextStep[row.state]].filter(Boolean).join(" "));
      setText(client, row.clientId);
      setText(machine, row.machineId);
      setText(created, "tạo lúc " + fullTime(row.createdAt) + ", chạy tốt lúc " + (fullTime(row.lastOkAt) || "chưa lần nào") + ", p95 " + (ms(row.p95Ms) || "chưa có") + (row.replaces ? ", thay cho " + shortId(row.replaces) : "") + ".");
    },
  };
}

function replacementTable(nameOf) {
  return createTable({
    key: (row) => row.newId, label: "Các lần thay provider",
    columns: [
      { id: "at", label: "Thay lúc", width: 116, get: (row) => moment(row.at) },
      { id: "name", label: "Provider", width: 104, get: (row) => nameOf(row.newId) || { text: "Đã gỡ", tone: "muted" } },
      { id: "old", label: "Provider cũ", width: 96, get: (row) => eventsOf(row.oldId) },
      { id: "new", label: "Provider mới", width: 96, get: (row) => eventsOf(row.newId) },
      { id: "reason", label: "Lý do thay", min: 180, get: (row) => label("breakage", row.reason) },
    ],
  });
}

export function createDetail(read, message) {
  let fleet = null;
  const run = async (event, action, done) => { await attempt(event.currentTarget, () => api("fleets", { action, id: fleet.id }), done); read(); };
  const title = h("h2"), state = h("b"), statePill = h("span", { class: "pill" }, state), reason = h("p", { class: "reason" });
  const pause = button("Tạm dừng", (event) => run(event, fleet.enabled ? "pause" : "resume", fleet.enabled ? "Đã tạm dừng nhóm." : "Nhóm chạy tiếp."));
  const retry = button("Thử lại ngay", (event) => run(event, "retry", "Đang thử lại."), { title: "Bỏ thời gian chờ và lỗi cũ, làm lại từ đầu" });
  const edit = link("Sửa", "#fleets");
  edit.className = "button";
  const remove = button("Xóa", async () => {
    const agreed = await confirmAction("Xóa nhóm " + fleet.name, "Gỡ provider của nhóm khỏi 9Router và trả số proxy này về danh sách chung.", "Xóa nhóm");
    if (!agreed || !(await attempt(remove, () => api("fleets", { action: "remove", id: fleet.id }), "Đã xóa nhóm."))) return;
    location.hash = "#fleets";
    read();
  });
  let chosen = "";
  const phaseCard = createMetric("Trạng thái");
  const poolCard = createMetric("Cỡ pool", "#optimize", { unit: "provider", bar: true });
  const readyCard = createMetric("Sẵn sàng");
  const proxyCard = createMetric("Proxy");
  const routerCard = createMetric("Provider trong 9Router");
  const statCards = h("div", { class: "stat-cards" }, phaseCard.node, poolCard.node, readyCard.node, proxyCard.node, routerCard.node);
  const poolMap = createPoolMap();
  const poolPane = pane("Pool provider", { links: [link("Phương án tối ưu", "#optimize")] }, poolMap.root);
  const adviceText = h("span");
  const adviceButton = button("", () => {});
  const advice = h("div", { class: "advice-line", hidden: true }, adviceText, adviceButton);
  const members = memberTable((row) => { chosen = row.id; showMembers(); });
  members.root.addEventListener("focusin", (event) => {
    const id = event.target.closest("tr[data-key]")?.dataset.key;
    if (id && id !== chosen) { chosen = id; showMembers(); }
  });
  const inspector = createInspector();
  const replaced = replacementTable((id) => fleet.members.find((row) => row.id === id)?.name);
  const history = pane("Các lần thay provider", { className: "replacements" }, replaced.root);
  const search = h("input", { type: "search", placeholder: "Tìm provider, proxy, lý do", "aria-label": "Tìm provider", oninput: () => showMembers() });
  const only = h("input", { type: "checkbox", onchange: () => showMembers() });
  const facts = h("p", { class: "note" });
  const content = h("div", { class: "fleet-detail" },
    h("header", null, title, statePill, h("div", { class: "pane-tools" }, retry, pause, edit, remove)), reason, facts, statCards, advice, poolPane,
    h("div", { class: "toolbar" }, search, h("label", { class: "check" }, only, "Chỉ provider chưa sẵn sàng"), h("span", { class: "spacer" }), link("Cấu hình chung cho nhóm", configHref("fleet"))), members.root, inspector.root, history);
  const root = h("section", { class: "fleet-detail-page", "aria-label": "Chi tiết nhóm" }, message, content);
  function showMembers() {
    const words = fold(search.value).split(/\s+/).filter(Boolean);
    const list = arrange(fleet.members);
    members.update(list.filter((row) => (!only.checked || row.state !== "ready") && words.every((word) => fold([row.name, proxyAddress(row.proxy), memberReason(row), row.clientId, row.machineId, row.id, row.replaces].join(" ")).includes(word))),
      list.length ? "Không có provider nào khớp." : "Chưa có provider nào được tạo.");
    const row = list.find((item) => item.id === chosen) || list.find((item) => item.state !== "ready") || list[0];
    members.select(row?.id);
    inspector.update(row);
  }
  return {
    root,
    update(next) {
      content.hidden = !next;
      message.hidden = !!next;
      fleet = next;
      if (!next) return;
      const phase = badge("phase", next.phase), list = next.members;
      const counted = arrange(list).filter((row) => !row.pending && row.state !== "removing");
      setText(title, next.name);
      setText(state, phase.text);
      statePill.className = "pill " + phase.tone;
      setText(reason, [reasonText(next.reason), next.reason && waitText(next.nextAttemptAt)].filter(Boolean).join(" "));
      reason.hidden = !reason.textContent;
      const direct = next.proxy.mode === "direct";
      const withProxy = counted.filter((row) => row.proxy).length;
      phaseCard.set(phase.text, next.enabled ? "" : "nhóm đang tạm dừng", phase.tone);
      poolCard.set(num(next.desired), next.ready < next.desired ? "đang gấp " + (next.desired - next.ready) + " provider" : "đủ theo thiết kế", next.ready < next.desired ? "warn" : "ok");
      poolCard.setBar(next.ready, next.desired || 1, "sẵn sàng " + next.ready + " / " + next.desired + " provider", next.ready < next.desired ? "warn" : "ok");
      readyCard.set(next.ready + " / " + next.desired, next.ready < next.desired ? "đang gấp" : "đủ theo thiết kế", next.ready < next.desired ? "warn" : "ok");
      proxyCard.set(direct ? "Không cần" : withProxy + " / " + next.desired, direct ? "chế độ không proxy" : "", withProxy < next.desired && !direct ? "warn" : "ok");
      routerCard.set(next.provider.registered ? "Đã tạo" : "Chưa tạo", "", next.provider.registered ? "ok" : "warn");
      setText(facts, "Provider " + next.provider.name + " tới " + next.provider.baseUrl + ", " + (next.upstream.models.length ? "mô hình " + next.upstream.models.join(", ") : "chưa chọn mô hình") + ". " + label("proxyMode", next.proxy.mode) + ".");
      pause.textContent = next.enabled ? "Tạm dừng" : "Chạy tiếp";
      for (const control of [pause, retry, remove]) control.disabled = next.removing;
      if (!next.enabled) retry.disabled = true;
      edit.setAttribute("href", hashFor("fleets", [next.id, "edit"]));
      history.hidden = !next.replacements?.length;
      replaced.update([...(next.replacements || [])].reverse());
      poolMap.update([next]);
      const plan = advise({ snapshot: store.snapshot, fleets: [next], settings: (key) => draft.saved(key) }).pool[0];
      advice.hidden = !plan;
      if (plan) {
        setText(adviceText, plan.suggested === plan.current
          ? plan.reason
          : "Đề xuất cỡ pool " + plan.suggested + " (đang " + plan.current + "). " + plan.reason);
        advice.className = "advice-line tone-" + plan.tone;
        adviceButton.hidden = plan.suggested === plan.current;
        adviceButton.textContent = "Đặt cỡ pool " + plan.suggested;
        adviceButton.onclick = async (event) => {
          const body = { id: next.id, name: next.name, enabled: next.enabled, count: plan.suggested, upstream: next.upstream, proxy: next.proxy, identity: next.identity, recovery: next.recovery };
          await attempt(event.currentTarget, () => api("fleets", { action: "save", fleet: body }), "Đã đặt cỡ pool " + plan.suggested + ".");
          read();
        };
      }
      showMembers();
    },
  };
}
