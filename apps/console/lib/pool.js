import { h, setText } from "./dom.js";
import { ms, num, ratio } from "./format.js";
import { badge, label } from "./labels.js";
import { fleetHref } from "../shell/routes.js";

// Pool size is the number of providers a fleet keeps; each one carries its own identity and proxy.
export const poolStats = (fleets) => {
  const list = fleets || [];
  return {
    desired: list.reduce((sum, fleet) => sum + (fleet.desired ?? fleet.count ?? 0), 0),
    ready: list.reduce((sum, fleet) => sum + (fleet.ready || 0), 0),
    fleets: list.length,
    enabled: list.filter((fleet) => fleet.enabled).length,
  };
};

// One chip per provider slot, coloured by its state, so the pool size is visible at a glance.
export function createPoolMap() {
  const root = h("div", { class: "pool-map" });
  const empty = h("p", { class: "empty" }, "Chưa có nhóm nào. ", h("a", { href: "#fleets/new" }, "Tạo nhóm"));
  root.append(empty);
  let signature = "";
  return {
    root,
    update(fleets) {
      const list = fleets || [];
      const next = JSON.stringify(list.map((fleet) => [fleet.id, fleet.name, fleet.ready, fleet.desired, (fleet.members || []).map((member) => [member.id, member.name, member.state, member.proxy, member.requests, member.failures, member.p95Ms])]));
      if (next === signature) return;
      signature = next;
      empty.hidden = list.length > 0;
      const rows = list.map((fleet) => {
        const members = (fleet.members || []).filter((member) => member.state !== "removing");
        const slots = members.map((member, index) => {
          const state = badge("member", member.state);
          const tip = [
            member.name + ": " + (state?.text || member.state),
            member.proxy ? "proxy " + member.proxy : "không proxy",
            num(member.requests) + " yêu cầu",
            member.failures ? num(member.failures) + " lỗi" : null,
            member.p95Ms ? "p95 " + ms(member.p95Ms) : null,
          ].filter(Boolean).join(" · ");
          return h("a", {
            class: "slot tone-" + (state?.tone || "muted"), href: fleetHref(fleet.id), title: tip,
            "aria-label": tip,
          }, String(index + 1));
        });
        return h("div", { class: "pool-fleet" },
          h("div", { class: "pool-head" },
            h("a", { class: "pool-name", href: fleetHref(fleet.id) }, fleet.name),
            h("span", { class: "pool-count" }, fleet.ready + " / " + fleet.desired),
            h("span", { class: "pool-pct" }, ratio(fleet.ready, fleet.desired) || "")),
          h("div", { class: "pool-slots" }, slots.length ? slots : h("span", { class: "note" }, "Chưa có provider")));
      });
      root.replaceChildren(empty, ...rows);
    },
  };
}

// The live load the advisor reasons about, read from the monitor series and the counters.
export function loadFacts(snapshot) {
  const series = snapshot?.series?.points || [];
  const peak = (key) => series.reduce((top, point) => Math.max(top, typeof point[key] === "number" ? point[key] : 0), 0);
  const last = series.at(-1) || {};
  const limits = snapshot?.input?.limits || {};
  const totals = snapshot?.input?.totals || {};
  const errors = [
    ...(snapshot?.input?.errors || []), ...(snapshot?.router?.errors || []),
    ...(snapshot?.output?.http?.errors || []), ...(snapshot?.output?.tunnel?.errors || []),
  ];
  const count = (pattern) => errors.filter((row) => pattern.test(row.code)).reduce((sum, row) => sum + (row.count || 0), 0);
  const supply = snapshot?.supply || {};
  return {
    points: series.length,
    peakActive: peak("active"), peakQueued: peak("queued"), peakIn: peak("inRps"), peakOut: peak("outRps"),
    avgIn: series.length ? series.reduce((sum, point) => sum + (point.inRps || 0), 0) / series.length : 0,
    p95: last.p95Ms ?? null,
    rateLimited: count(/429|rate/i), timeouts: count(/timeout/i), failed: totals.failed || 0, rejected: totals.rejected || 0, retried: totals.retried || 0,
    maxActive: limits.active ?? null, maxPerSecond: limits.maxPerSecond ?? null, maxPerMinute: limits.maxPerMinute ?? null, queueSize: limits.queue ?? null,
    usable: supply.usable ?? 0, demand: supply.demand ?? 0, reserve: supply.reserve ?? 0, deficit: supply.deficit ?? 0,
  };
}

// How many concurrent requests one provider is expected to carry comfortably.
export const PER_PROVIDER = 2;

// The smallest pool that covers the observed peak plus a spare provider for failover.
export function poolFloor(facts, { perProvider = PER_PROVIDER, spare = 1 } = {}) {
  const need = Math.max(1, Math.ceil(facts.peakActive / perProvider));
  return need + spare + (facts.rateLimited > 0 ? 1 : 0);
}

// Recommendations for the live load: pool size per fleet and the settings that cap it.
export function advise({ snapshot, fleets, settings }) {
  const facts = loadFacts(snapshot);
  const read = (key) => settings(key);
  const maxMembers = read("fleet.maxMembers") ?? 50;
  const reserve = read("proxy.reserve") ?? 3;
  const candidates = read("output.candidatesPerRequest") ?? 4;
  const floor = poolFloor(facts);
  const pool = [];
  for (const fleet of fleets || []) {
    const direct = fleet.proxy?.mode === "direct";
    const current = fleet.desired ?? fleet.count ?? 0;
    const available = direct ? maxMembers : Math.max(1, facts.usable - reserve);
    const target = Math.min(maxMembers, floor, available);
    const ceiling = Math.max(target * 2, target + 4);
    let suggested = current, reason = "", tone = "ok";
    if (fleet.enabled === false) {
      reason = "Nhóm đang tạm dừng; chạy tiếp rồi xem lại cỡ pool.";
    } else if (current < target) {
      suggested = target;
      tone = "warn";
      reason = facts.peakActive > 0
        ? "Tải đỉnh " + num(facts.peakActive) + " yêu cầu cùng lúc: cần " + target + " provider (mỗi provider khoảng " + PER_PROVIDER + " yêu cầu, cộng dự phòng)."
        : "Cần ít nhất " + target + " provider để có dự phòng khi một provider hỏng.";
      if (!direct && available < floor) reason += " Kho proxy dùng được chỉ còn " + num(available) + " sau " + num(reserve) + " dự phòng.";
    } else if (current > ceiling) {
      suggested = target;
      tone = "info";
      reason = "Cỡ pool " + current + " vượt xa nhu cầu hiện tại (" + target + " provider là đủ); giảm bớt để tiết kiệm proxy và danh tính.";
    } else {
      reason = "Đủ cho tải hiện tại (tối thiểu " + target + " provider, đang có " + current + ").";
    }
    pool.push({ id: fleet.id, name: fleet.name, current, suggested, target, tone, reason, direct, ready: fleet.ready, phase: fleet.phase });
  }
  const changes = [];
  const suggest = (key, label, current, suggested, reason) => {
    if (suggested == null || current == null || suggested === current) return;
    changes.push({ key, label, current, suggested, reason });
  };
  if (facts.maxActive && facts.peakActive >= facts.maxActive * 0.8 && (facts.peakQueued > 0 || facts.rejected > 0))
    suggest("input.maxActive", "Số yêu cầu xử lý cùng lúc", facts.maxActive, Math.min(128, Math.max(facts.maxActive + 4, Math.ceil(facts.peakActive * 1.5))),
      "Tải đỉnh " + num(facts.peakActive) + "/" + num(facts.maxActive) + (facts.peakQueued ? ", có " + num(facts.peakQueued) + " yêu cầu phải chờ" : "") + ".");
  if (facts.maxPerSecond && facts.peakIn >= facts.maxPerSecond * 0.8)
    suggest("input.maxPerSecond", "Số yêu cầu tối đa mỗi giây", facts.maxPerSecond, Math.min(1000, Math.ceil(facts.peakIn * 1.5)),
      "Đỉnh " + num(facts.peakIn, 2) + " yêu cầu/giây, sát giới hạn " + num(facts.maxPerSecond) + ".");
  if (facts.maxPerMinute && facts.peakIn * 60 >= facts.maxPerMinute * 0.8)
    suggest("input.maxPerMinute", "Số yêu cầu tối đa mỗi phút", facts.maxPerMinute, Math.min(60000, Math.ceil(facts.peakIn * 60 * 1.2)),
      "Đỉnh " + num(facts.peakIn * 60) + " yêu cầu/phút, sát giới hạn " + num(facts.maxPerMinute) + ".");
  const totalPool = (fleets || []).reduce((sum, fleet) => sum + (fleet.desired ?? fleet.count ?? 0), 0);
  if (totalPool > candidates)
    suggest("output.candidatesPerRequest", "Số member tối đa thử cho một request", candidates, Math.min(8, totalPool),
      "Pool có " + totalPool + " provider nhưng mỗi yêu cầu chỉ thử tối đa " + candidates + "; tăng để dùng hết chiều sâu dự phòng.");
  if ((fleets || []).some((fleet) => (fleet.members || []).some((member) => member.state === "auth")) && read("fleet.proveBeforeServing") === false)
    suggest("fleet.proveBeforeServing", "Chỉ phục vụ bằng provider đã được thử gọi đạt", false, true,
      "Có provider bị dịch vụ AI từ chối sau khi đã phục vụ; thử trước khi phục vụ để khách không gặp lỗi đó.");
  if (facts.deficit > 0)
    changes.push({ key: "proxy.reserve", label: "Proxy dự phòng", current: facts.reserve, suggested: facts.reserve, tone: "warn",
      reason: "Thiếu " + num(facts.deficit) + " proxy so với nhu cầu " + num(facts.demand) + "; thêm nguồn proxy hoặc giảm cỡ pool.", info: true });
  return { facts, pool, changes, floor };
}

// The optimal configuration for an expected load: rps, latency per request and how much one provider carries.
export function planFor({ rps, latencyMs, perProvider = PER_PROVIDER, spare = 1, reserve = 3, maxMembers = 50 }) {
  const concurrency = Math.max(1, Math.ceil(rps * latencyMs / 1000));
  const maxActive = Math.min(128, Math.max(1, Math.ceil(concurrency * 1.25)));
  const pool = Math.min(maxMembers, Math.max(1, Math.ceil(concurrency / perProvider) + spare));
  const maxPerSecond = Math.min(1000, Math.max(1, Math.ceil(rps * 1.5)));
  const maxPerMinute = Math.min(60000, Math.max(1, Math.ceil(rps * 60 * 1.2)));
  const candidates = Math.min(8, Math.max(1, pool));
  return { concurrency, maxActive, pool, maxPerSecond, maxPerMinute, candidates, proxies: pool + reserve, perProvider };
}
