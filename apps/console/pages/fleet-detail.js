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
import { attempt, confirmAction, toast } from "../lib/dialog.js";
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
      { id: "name", label: "Provider", width: 128, get: (row) => ({ text: (row.pending ? "↳ " : "") + row.name, href: eventsHref({ provider: row.id }), title: "Xem sự kiện của " + row.name }), sort: (row) => row.name },
      { id: "state", label: "Trạng thái", width: 122, get: (row) => badge("member", row.state), sort: (row) => label("member", row.state) },
      { id: "replaces", label: "Thay cho", width: 72, get: (row) => (row.replaces ? eventsOf(row.replaces) : blank), sort: (row) => row.replaces },
      { id: "proxy", label: "Proxy", width: 136, get: (row) => (row.proxy ? proxyCell(row.proxy) : { text: "Chưa có", tone: "muted" }), sort: (row) => row.proxy },
      { id: "reason", label: "Lý do và việc cần làm", min: 150, wrap: true, get: (row) => (row.reason ? memberReason(row) : blank) },
      { id: "next", label: "Thử lại", width: 100, num: true, get: (row) => retryCell(row.nextAttemptAt), sort: (row) => row.nextAttemptAt },
      { id: "requests", label: "Yêu cầu", width: 66, num: true, get: (row) => num(row.requests), sort: (row) => row.requests },
      { id: "failures", label: "Lỗi", width: 38, num: true, get: (row) => ({ text: num(row.failures), tone: row.failures ? "error" : null }), sort: (row) => row.failures },
      { id: "p95", wide: true, label: "p95", width: 60, num: true, get: (row) => ms(row.p95Ms), sort: (row) => row.p95Ms },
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
      setText(created, "tạo lúc " + fullTime(row.createdAt) + ", chạy tốt lúc " + (fullTime(row.lastOkAt) || "chưa lần nào") + ", p95 " + (ms(row.p95Ms) || "chưa có") + ", phản hồi đầu p95 " + (ms(row.ttfbP95Ms) || "chưa có") + ", đổi provider " + num(row.failovers || 0) + " lần" + (row.replaces ? ", thay cho " + shortId(row.replaces) : "") + ".");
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
  const run = async (event, action, done, undo = null) => {
    const id = fleet.id;
    const ok = await attempt(event.currentTarget, () => api("fleets", { action, id }), done, undo ? {
      label: "Hoàn tác",
      run: async () => {
        await api("fleets", { action: undo, id });
        toast(undo === "resume" ? "Đã chạy tiếp nhóm." : "Đã tạm dừng nhóm.");
        read();
      },
    } : null);
    read();
    return ok;
  };
  const title = h("h2"), state = h("b"), statePill = h("span", { class: "pill" }, state), reason = h("p", { class: "reason" });
  const pause = button("Tạm dừng", (event) => run(event, fleet.enabled ? "pause" : "resume", fleet.enabled ? "Đã tạm dừng nhóm." : "Nhóm chạy tiếp.", fleet.enabled ? "resume" : "pause"));
  const retry = button("Thử lại ngay", (event) => run(event, "retry", "Đang thử lại."), { title: "Bỏ thời gian chờ và lỗi cũ, làm lại từ đầu" });
  const edit = link("Sửa", "#fleets");
  edit.className = "button";
  edit.title = "Mở form sửa nhóm";
  const remove = button("Xóa", async () => {
    const agreed = await confirmAction("Xóa nhóm " + fleet.name, "Xóa nhóm này và gỡ provider của nhóm khỏi 9Router?", "Xóa nhóm", true, {
      details: ["Provider của nhóm bị gỡ khỏi 9Router.", "Proxy của nhóm trở về danh sách chung.", "Danh tính và lịch sử của từng provider trong nhóm sẽ mất."],
      irreversible: true,
    });
    if (!agreed || !(await attempt(remove, () => api("fleets", { action: "remove", id: fleet.id }), "Đã xóa nhóm."))) return;
    location.hash = "#fleets";
    read();
  });
  let chosen = "";
  const phaseCard = createMetric("Trạng thái", null, { icon: "activity" });
  const poolCard = createMetric("Cỡ pool", "#optimize", { unit: "provider", bar: true, icon: "fleets" });
  const readyCard = createMetric("Sẵn sàng", null, { icon: "checkCircle" });
  const proxyCard = createMetric("Proxy", null, { icon: "shield" });
  const routerCard = createMetric("Provider trong 9Router", null, { icon: "router" });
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
  const count = h("span", { class: "note" });
  const fleetEvents = link("Sự kiện của nhóm", "#events");
  const content = h("div", { class: "fleet-detail" },
    h("header", null, title, statePill, h("div", { class: "pane-tools" }, retry, pause, edit, remove)), reason, facts, statCards, advice, poolPane,
    h("div", { class: "toolbar" }, search, h("label", { class: "check" }, only, "Chỉ provider chưa sẵn sàng"), h("span", { class: "spacer" }), count, fleetEvents, link("Cấu hình chung cho nhóm", configHref("fleet"))), members.root, inspector.root, history);
  const root = h("section", { class: "fleet-detail-page", "aria-label": "Chi tiết nhóm" }, message, content);
  function showMembers() {
    const words = fold(search.value).split(/\s+/).filter(Boolean);
    const list = arrange(fleet.members);
    const matching = list.filter((row) => (!only.checked || row.state !== "ready") && words.every((word) => fold([row.name, proxyAddress(row.proxy), memberReason(row), row.clientId, row.machineId, row.id, row.replaces].join(" ")).includes(word)));
    members.update(matching, list.length ? "Không có provider nào khớp bộ lọc." : "Chưa có provider nào được tạo.", null, list.length ? { icon: "filter", title: "Không khớp bộ lọc" } : { icon: "fleets", title: "Chưa có provider nào" });
    setText(count, matching.length + " / " + list.length + " provider");
    const row = list.find((item) => item.id === chosen) || list.find((item) => item.state !== "ready") || list[0];
    members.select(row?.id, { scroll: !!chosen });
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
      const traffic = next.traffic;
      setText(facts, "Provider " + next.provider.name + " tới " + next.provider.baseUrl + ", " + (next.upstream.models.length ? "mô hình " + next.upstream.models.join(", ") : "chưa chọn mô hình") + ". " + label("proxyMode", next.proxy.mode) + "." + (traffic ? " " + num(traffic.requests) + " yêu cầu, " + num(traffic.failovers) + " lần đổi provider, " + num(traffic.switches) + " lần gửi lại." : ""));
      pause.textContent = next.enabled ? "Tạm dừng" : "Chạy tiếp";
      for (const control of [pause, retry, remove]) control.disabled = next.removing;
      if (!next.enabled) retry.disabled = true;
      edit.setAttribute("href", hashFor("fleets", [next.id, "edit"]));
      fleetEvents.setAttribute("href", eventsHref({ fleet: next.id }));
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
        adviceButton.title = "Lưu ngay cỡ pool " + plan.suggested + " cho nhóm này";
        adviceButton.onclick = async (event) => {
          const before = next.desired;
          const body = { id: next.id, name: next.name, enabled: next.enabled, count: plan.suggested, upstream: next.upstream, proxy: next.proxy, identity: next.identity, recovery: next.recovery };
          await attempt(event.currentTarget, () => api("fleets", { action: "save", fleet: body }), "Đã đặt cỡ pool " + plan.suggested + ".", before !== plan.suggested ? {
            label: "Hoàn tác",
            run: async () => {
              await api("fleets", { action: "save", fleet: { ...body, count: before } });
              toast("Đã trả cỡ pool " + before + " cho nhóm " + next.name + ".");
              read();
            },
          } : null);
          read();
        };
      }
      showMembers();
    },
  };
}
