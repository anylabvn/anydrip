import { h, button, setText } from "../lib/dom.js";
import { icon } from "../lib/icons.js";
import { createFacts } from "../lib/facts.js";
import { createPill, createMetric } from "../lib/cards.js";
import { createSection } from "../lib/section.js";
import { createPoolMap, poolStats } from "../lib/pool.js";
import { ms, num, rate, span } from "../lib/format.js";
import { badge } from "../lib/labels.js";
import { copyText } from "../lib/cell.js";
import { toast } from "../lib/dialog.js";
import { directory, onDirectory } from "../lib/directory.js";
import { refresh } from "../lib/store.js";
import { routerState } from "../shell/statusbar.js";
import { fleetHref } from "../shell/routes.js";

const areaPage = { router: "#router", supply: "#supply", fleet: "#fleets", system: "#system" };
const ONBOARDING_KEY = "anydrip.onboarding.dismissed";

// Where "Xử lý ngay" leads: the fleet that failed, the login page for a router sign-in problem, or the area page.
function fixHref(problem) {
  if (problem.area === "fleet" && problem.fleet) return fleetHref(problem.fleet);
  if (problem.area === "router" && /đăng nhập|hệ thống/i.test(problem.action || "")) return "#system";
  return areaPage[problem.area] || "#events?level=error";
}

export function inputState(input) {
  if (input.draining) return { text: "Đang chờ dừng", tone: "warn" };
  if (input.paused) return { text: "Tạm dừng nhận", tone: "warn" };
  return { text: "Đang nhận", tone: "ok" };
}

// One entry per hop: the state first, then the few numbers that tell how that hop is doing.
function hops({ input, router, output }) {
  const { http, tunnel } = output || {};
  return [
    input && { id: "input", icon: "input", name: "Relay đầu vào", href: "#input", state: inputState(input), active: input.active, limit: input.limits?.active, queued: input.queued, speed: rate(input.rate?.rps), total: input.totals?.received, failed: input.totals?.failed, latency: input.latency },
    router && { id: "router", icon: "router", name: "9Router", href: "#router", state: routerState(router), active: router.active, limit: router.limit, speed: rate(router.rate?.rps), total: router.totals?.attempts, failed: router.totals?.failed, latency: router.latency },
    http && { id: "http", icon: "output", name: "Relay ra: HTTP", href: "#output", state: null, active: http.active, limit: http.limit, speed: rate(http.rate?.rps), total: http.totals?.attempts, failed: http.totals?.failed, latency: http.latency },
    tunnel && { id: "tunnel", icon: "link", name: "Relay ra: proxy", href: "#output", state: null, active: tunnel.active, limit: tunnel.limit, total: tunnel.totals?.requests, failed: tunnel.totals?.failed, latency: tunnel.setup },
  ].filter(Boolean);
}

function hopParts(hop) {
  const parts = [];
  if (hop.id === "input") parts.push(num(hop.queued) + " đang chờ");
  if (hop.speed) parts.push(hop.speed + "/giây");
  parts.push(num(hop.total) + " lượt");
  parts.push(hop.failed ? num(hop.failed) + " lỗi" : "0 lỗi");
  if (hop.latency?.p95Ms != null) parts.push("p95 " + ms(hop.latency.p95Ms));
  return parts;
}

function createPipeline() {
  const root = h("div", { class: "pipeline" });
  let signature = "";
  return {
    root,
    update(snapshot) {
      const list = hops(snapshot);
      const next = JSON.stringify(list.map((hop) => [hop.id, hop.name, hop.href, hop.state?.text, hop.state?.tone, hop.active, hop.limit, hop.queued, hop.speed, hop.total, hop.failed, hop.latency?.p95Ms]));
      if (next === signature) return;
      signature = next;
      root.replaceChildren(...list.map((hop) => {
        const share = hop.limit ? Math.min(1, (hop.active || 0) / hop.limit) : 0;
        const tone = hop.failed ? "error" : hop.state?.tone === "warn" ? "warn" : "ok";
        const bar = h("i");
        bar.style.width = (share * 100).toFixed(0) + "%";
        return h("a", { class: "hop-card", href: hop.href, title: hop.name },
          h("div", { class: "hop-top" },
            h("span", { class: "hop-name" }, icon(hop.icon, 14), hop.name),
            hop.state ? h("span", { class: "badge tone-" + (hop.state.tone || "muted") }, hop.state.text) : null),
          h("div", { class: "hop-main" }, num(hop.active), hop.limit != null ? h("small", null, "/ " + num(hop.limit) + " đang chạy") : h("small", null, "đang chạy")),
          h("div", { class: "hop-sub" }, hopParts(hop).map((part, index) => h("span", null, index === 0 ? h("b", null, part) : part))),
          h("div", { class: "hop-bar tone-" + tone }, bar));
      }));
    },
  };
}

function createFleetList() {
  const root = h("div", { class: "fleet-list" });
  let signature = "";
  return {
    root,
    update(fleets) {
      const list = fleets || [];
      const next = JSON.stringify(list.map((fleet) => [fleet.id, fleet.name, fleet.phase, fleet.ready, fleet.desired, fleet.provider?.name, fleet.upstream?.models?.length, fleet.reason?.message]));
      if (next === signature) return;
      signature = next;
      if (!list.length) {
        root.replaceChildren(h("div", { class: "fleet-row" },
          h("div", { class: "fleet-name" }, icon("fleets", 16), "Chưa có nhóm provider"),
          h("span", { class: "badge tone-muted" }, "Trống"),
          h("div", { class: "fleet-meta" }, "Tạo nhóm đầu tiên để AnyDrip cấp provider và proxy.", h("a", { href: "#fleets/new" }, "Tạo nhóm"))));
        return;
      }
      root.replaceChildren(...list.map((fleet) => {
        const state = badge("phase", fleet.phase);
        return h("div", { class: "fleet-row" },
          h("div", { class: "fleet-name" }, icon("fleets", 16), h("a", { href: fleetHref(fleet.id) }, fleet.name)),
          state ? h("span", { class: "badge tone-" + (state.tone || "muted") }, state.text) : h("span"),
          h("div", { class: "fleet-meta" },
            h("span", null, h("b", null, fleet.ready + " / " + fleet.desired), " sẵn sàng"),
            fleet.upstream?.models ? h("span", null, "· " + fleet.upstream.models.length + " mô hình") : null,
            fleet.reason?.message ? h("span", { class: "tone-" + (state?.tone || "muted"), title: [fleet.reason.message, fleet.reason.action].filter(Boolean).join(" ") }, "· " + fleet.reason.message) : null));
      }));
    },
  };
}

function createProblems() {
  const root = h("div", { class: "problem-list" });
  let signature = "";
  return {
    root,
    update(problems) {
      const list = problems || [];
      const next = JSON.stringify(list.map((item) => [item.severity, item.area, item.message, item.action]));
      if (next === signature) return;
      signature = next;
      root.replaceChildren(...(list.length
        ? list.map((item) => h("div", { class: "problem-row" },
          badge("severity", item.severity),
          h("a", { href: fixHref(item), title: item.message }, item.message),
          item.action ? h("small", null, item.action) : null))
        : [h("div", { class: "problem-row muted" }, icon("checkCircle", 16, "tone-ok"), "Không có vấn đề nào.")]));
    },
  };
}

// First-run checklist: four steps that turn green as the relay is set up, with the way to each step.
function createOnboarding({ onVisibility }) {
  const steps = [
    { id: "fleet", icon: "fleets", title: "Tạo nhóm provider đầu tiên", text: "Khai báo dịch vụ AI, số provider trong pool và biến môi trường chứa khóa.", href: "#fleets/new", action: "Tạo nhóm" },
    { id: "proxy", icon: "shield", title: "Thêm nguồn hoặc nhập proxy", text: "Proxy đạt kiểm tra sẽ được cấp cho từng provider trong nhóm.", href: "#sources", action: "Thêm nguồn proxy" },
    { id: "router", icon: "router", title: "Kết nối 9Router", text: "9Router chuyển yêu cầu tới provider. Cần đăng nhập để quản lý tiến trình và bản cập nhật.", href: "#system", action: "Mở 9Router" },
    { id: "request", icon: "requests", title: "Gửi yêu cầu đầu tiên", text: "Trỏ ứng dụng tới địa chỉ bên dưới rồi gửi thử một yêu cầu.", href: "#requests", action: "Xem yêu cầu" },
  ];
  const baseCode = h("code");
  const copyBase = button("Chép địa chỉ", async () => {
    if (!baseCode.textContent) return;
    await copyText(baseCode.textContent);
    toast("Đã chép địa chỉ.");
  });
  const baseExtra = h("span", { class: "step-extra", hidden: true }, "Địa chỉ gửi yêu cầu: ", baseCode, copyBase);
  const count = h("span", { class: "onboarding-count" });
  const fill = h("i");
  const bar = h("div", { class: "onboarding-bar", role: "progressbar", "aria-valuemin": "0", "aria-valuemax": String(steps.length), "aria-label": "Tiến độ thiết lập" }, fill);
  const dismiss = button("Ẩn hướng dẫn", () => {
    localStorage.setItem(ONBOARDING_KEY, "1");
    paint(lastSnapshot);
  }, { class: "link-button onboarding-dismiss" });
  const nodes = steps.map((step, index) => {
    const mark = h("span", { class: "step-mark", "aria-hidden": "true" });
    const title = h("b", { class: "step-title" });
    const text = h("span", { class: "step-text" });
    const action = h("a", { class: "button step-action" });
    const done = h("span", { class: "step-done", hidden: true }, icon("check", 14), "Xong");
    const state = h("span", { class: "sr-only" });
    const extra = step.id === "request" ? baseExtra : null;
    const node = h("li", { class: "onboarding-step" }, mark,
      h("div", { class: "step-body" }, title, text, extra),
      h("div", { class: "step-side" }, state, action, done));
    return { step, index, node, mark, title, text, action, done, state };
  });
  const root = h("section", { class: "onboarding", "aria-label": "Thiết lập ban đầu", hidden: true },
    h("header", { class: "onboarding-head" },
      h("div", { class: "onboarding-title" },
        h("span", { class: "onboarding-icon", "aria-hidden": "true" }, icon("spark", 18)),
        h("div", null, h("h2", null, "Thiết lập AnyDrip"), h("p", null, "Hoàn tất các bước sau để relay nhận yêu cầu đầu tiên."))),
      h("div", { class: "onboarding-progress" }, count, bar, dismiss)),
    h("ol", { class: "onboarding-steps" }, nodes.map((item) => item.node)));
  let lastSnapshot = null, lastSignature = "";

  function paint(snapshot) {
    if (!snapshot) return;
    lastSnapshot = snapshot;
    const router = snapshot.router || {};
    const done = {
      fleet: (snapshot.fleets || []).length > 0,
      proxy: (snapshot.supply?.total || 0) > 0,
      router: !!router.reachable && !!router.authenticated,
      request: (snapshot.input?.totals?.received || 0) > 0,
    };
    const finished = steps.filter((step) => done[step.id]).length;
    const complete = finished === steps.length;
    const dismissed = localStorage.getItem(ONBOARDING_KEY) === "1";
    const baseUrl = snapshot.input?.baseUrl || "";
    const signature = JSON.stringify([done.fleet, done.proxy, !!router.reachable, !!router.authenticated, done.request, baseUrl, dismissed]);
    if (signature === lastSignature) return;
    lastSignature = signature;
    root.hidden = complete || dismissed;
    onVisibility?.({ complete, dismissed });
    if (root.hidden) return;
    baseCode.textContent = baseUrl;
    let currentFound = false;
    for (const item of nodes) {
      const { step, index, node, mark, title, text, action, done: doneMark, state } = item;
      const isDone = done[step.id];
      const isCurrent = !isDone && !currentFound;
      if (isCurrent) currentFound = true;
      node.className = "onboarding-step " + (isDone ? "done" : isCurrent ? "current" : "todo");
      setText(state, isDone ? "Đã xong." : isCurrent ? "Đang làm." : "Chưa làm.");
      mark.replaceChildren(isDone ? icon("check", 14) : String(index + 1));
      setText(title, step.title);
      let body = step.text, href = step.href, actionText = step.action;
      if (step.id === "router") {
        if (!router.reachable) { body = "9Router chưa phản hồi. Mở Ứng dụng và 9Router để chạy nó."; actionText = "Mở 9Router"; }
        else if (!router.authenticated) { body = "Đăng nhập trang quản trị 9Router để AnyDrip quản lý tiến trình và bản cập nhật."; actionText = "Đăng nhập 9Router"; }
      }
      setText(text, body);
      action.setAttribute("href", href);
      setText(action, actionText);
      action.hidden = isDone;
      doneMark.hidden = !isDone;
      if (step.id === "request") baseExtra.hidden = isDone || !baseUrl;
    }
    setText(count, finished + " / " + steps.length + " bước");
    bar.setAttribute("aria-valuenow", String(finished));
    fill.style.width = ((finished / steps.length) * 100).toFixed(0) + "%";
  }
  return { root, update: paint };
}

// The top row of the page: what is up, and the numbers an operator glances at first.
function createHero() {
  const relayPill = createPill("AnyDrip");
  const routerPill = createPill("9Router");
  const fleetPill = createPill("Nhóm provider");
  const proxyPill = createPill("Proxy");
  const poolPill = createPill("Pool");
  const health = h("span", { class: "hero-health" });
  const pool = createMetric("Cỡ pool", "#fleets", { unit: "provider", bar: true, icon: "fleets" });
  const into = createMetric("Vào mỗi giây", "#input", { spark: "inRps", bar: true, icon: "input", sparkFormat: rate });
  const out = createMetric("Ra mỗi giây", "#output", { spark: "outRps", icon: "output", sparkFormat: rate });
  const errors = createMetric("Yêu cầu lỗi", "#events?level=error", { spark: "errors", bars: true, icon: "alert", sparkFormat: num });
  const latency = createMetric("Độ trễ p95", "#requests", { spark: "p95Ms", icon: "clock", sparkFormat: ms, sparkZero: false });
  const usable = createMetric("Proxy dùng được", "#supply", { spark: "usable", bar: true, icon: "shield", sparkFormat: num });
  const cards = [pool, into, out, errors, latency, usable];
  return {
    root: h("div", { class: "hero" },
      h("div", { class: "hero-top" }, h("div", { class: "pills" }, relayPill.node, routerPill.node, fleetPill.node, proxyPill.node, poolPill.node), health),
      h("div", { class: "cards" }, cards.map((card) => card.node))),
    update({ input, router, fleets, supply, series, problems }) {
      relayPill.set(input ? inputState(input) : null);
      routerPill.set(routerState(router));
      const active = (fleets || []).filter((fleet) => fleet.phase !== "paused");
      const readyFleets = active.filter((fleet) => fleet.phase === "ready").length;
      const blocked = active.some((fleet) => fleet.phase === "blocked");
      fleetPill.set(active.length
        ? { text: readyFleets + " / " + active.length + " đủ", tone: blocked ? "error" : readyFleets < active.length ? "warn" : "ok" }
        : { text: "chưa có nhóm", tone: "warn" });
      proxyPill.set(!supply ? null
        : { text: num(supply.usable) + " / cần " + num(supply.demand), tone: supply.deficit > 0 ? "warn" : "ok" });
      const stats = poolStats(fleets);
      poolPill.set(stats.desired ? { text: stats.ready + " / " + stats.desired, tone: stats.ready < stats.desired ? "warn" : "ok" } : null);
      const issues = (problems || []).length;
      const noFleets = stats.fleets === 0;
      const healthy = !blocked && !issues && !noFleets && stats.ready >= stats.desired && supply && supply.deficit <= 0;
      const healthTone = blocked || issues ? "error" : healthy ? "ok" : "warn";
      const healthText = blocked || issues ? "Cần chú ý · " + (issues || 1) + " vấn đề" : healthy ? "Hệ thống ổn định" : noFleets ? "Chưa có nhóm provider" : "Đang hoàn tất thiết lập";
      const healthSignature = healthTone + "|" + healthText;
      if (health.healthSignature !== healthSignature) {
        health.healthSignature = healthSignature;
        health.className = "hero-health tone-" + healthTone;
        health.replaceChildren(icon(blocked || issues ? "alertCircle" : healthy ? "checkCircle" : "alert", 16), healthText);
      }
      pool.set(stats.desired ? stats.ready + " / " + stats.desired : "—", stats.fleets ? stats.fleets + " nhóm · " + stats.enabled + " đang chạy" : "chưa có nhóm", blocked ? "error" : stats.ready < stats.desired ? "warn" : "ok");
      pool.setBar(stats.ready, stats.desired, stats.desired ? "sẵn sàng " + stats.ready + " / " + stats.desired + " provider" : "chưa có nhóm", stats.ready < stats.desired ? "warn" : "ok");
      const last = series?.points?.at(-1) || {};
      const limits = input?.limits || {};
      const avgIn = series ? points(series, "inRps") : null, avgOut = series ? points(series, "outRps") : null;
      into.set(rate(last.inRps) || "—", avgIn == null ? (series ? "chưa có số liệu" : "") : "trung bình " + rate(avgIn) + "/giây", "ok");
      into.setBar(last.inRps || 0, limits.maxPerSecond ?? 0, limits.maxPerSecond ? "giới hạn " + num(limits.maxPerSecond) + " yêu cầu/giây" : "không giới hạn");
      into.sparkline(series);
      out.set(rate(last.outRps) || "—", avgOut == null ? (series ? "chưa có số liệu" : "") : "trung bình " + rate(avgOut) + "/giây", "ok");
      out.sparkline(series);
      const count = (series?.points || []).reduce((sum, point) => sum + (point.errors || 0), 0);
      errors.set(num(count), series?.points?.length ? "trong " + span(series.points.length * series.stepSec * 1000) + " gần nhất" : series ? "chưa có số liệu" : "", count ? "error" : "ok");
      errors.sparkline(series);
      latency.set(ms(last.p95Ms) || "—", "", "ok");
      latency.sparkline(series);
      usable.set(num(supply?.usable), supply ? "cần " + num(supply.demand) + (supply.deficit > 0 ? ", thiếu " + num(supply.deficit) : "") : "", supply?.deficit > 0 ? "warn" : "ok");
      usable.setBar(supply?.usable || 0, supply?.demand || 0, supply ? "dùng được " + num(supply.usable) + " / cần " + num(supply.demand) : "", supply?.deficit > 0 ? "warn" : "ok");
      usable.sparkline(series);
    },
  };
}
function points(series, key) {
  const values = series.points.map((point) => point[key]).filter((value) => typeof value === "number");
  return values.length ? values.reduce((sum, value) => sum + value, 0) / values.length : null;
}

export function mount() {
  const hero = createHero();
  const faultMessage = h("span", { class: "fault-message" });
  const faultAction = h("small", { class: "fault-action", hidden: true });
  const faultFix = h("a", { class: "fault-fix", href: "#events?level=error" }, "Xử lý ngay");
  const fault = h("div", { class: "fault-banner", role: "alert", hidden: true },
    icon("alert", 16),
    h("div", { class: "fault-text" }, h("b", null, "Sự cố"), faultMessage, faultAction),
    h("div", { class: "fault-actions" }, faultFix, h("a", { href: "#events?level=error" }, "Sự kiện lỗi"), button("Đọc lại", () => refresh())));
  const guideLink = h("a", { href: "#overview", hidden: true, onclick: (event) => { event.preventDefault(); localStorage.removeItem(ONBOARDING_KEY); onboarding.update(lastSnapshot); } }, "Hướng dẫn thiết lập");
  const onboarding = createOnboarding({ onVisibility: ({ complete, dismissed }) => { guideLink.hidden = complete || !dismissed; } });
  const pipeline = createPipeline();
  const fleetList = createFleetList();
  const problems = createProblems();
  const supply = createFacts([
    ["Dùng được", ({ supply }) => num(supply?.usable), ({ supply }) => supply && "cần " + num(supply.demand) + (supply.deficit > 0 ? ", thiếu " + num(supply.deficit) : "")],
    ["Đang kiểm tra", ({ supply }) => num(supply?.checking), ({ supply }) => supply && "trong " + num(supply.total) + " proxy đã biết"],
    ["Bộ nhớ AnyDrip", ({ process }) => num(process?.ramMiB), () => "MiB"],
    ["CPU AnyDrip", ({ process }) => num(process?.cpu, 1), () => "%"],
  ], "Proxy và tài nguyên");
  const poolMap = createPoolMap();
  const address = h("code");
  const copy = button("Chép", () => navigator.clipboard.writeText(address.textContent).then(() => toast("Đã chép địa chỉ."), () => toast("Trình duyệt không cho chép.", "error")));
  const addressBox = h("span", { class: "address", hidden: true }, "Địa chỉ cho ứng dụng ", address, copy);
  const stopDirectory = onDirectory(() => { poolMap.update(directory.fleets); if (directory.fleets?.length) fleetList.update(directory.fleets); });
  const link = (text, href) => h("a", { href }, text);
  let lastSnapshot = null;
  return {
    title: "Tổng quan",
    links: [addressBox, guideLink, link("Biểu đồ", "#charts"), link("Sự kiện", "#events")],
    root: h("div", { class: "overview" },
      hero.root,
      fault,
      onboarding.root,
      createSection("Đường đi của yêu cầu", { links: [link("Xem từng yêu cầu", "#requests")] }, pipeline.root).root,
      createSection("Nhóm provider", { links: [link("Phương án tối ưu", "#optimize"), link("Tạo nhóm", "#fleets/new")] }, fleetList.root).root,
      createSection("Pool provider", { links: [link("Phương án tối ưu", "#optimize")] }, poolMap.root).root,
      createSection("Vấn đề", { links: [link("Mọi sự kiện", "#events")] }, problems.root).root,
      createSection("Proxy và tài nguyên", { open: false, links: [link("Chi tiết", "#supply")] }, supply.root).root),
    update({ snapshot }) {
      if (!snapshot) return;
      lastSnapshot = snapshot;
      addressBox.hidden = !snapshot.input?.baseUrl;
      address.textContent = snapshot.input?.baseUrl || "";
      hero.update(snapshot);
      onboarding.update(snapshot);
      pipeline.update(snapshot);
      fleetList.update(directory.fleets?.length ? directory.fleets : snapshot.fleets);
      problems.update(snapshot.problems);
      const list = snapshot.problems || [];
      fault.hidden = !list.length;
      if (list.length) {
        const first = list[0];
        setText(faultMessage, first.message + (list.length > 1 ? " (+" + (list.length - 1) + " vấn đề khác)" : ""));
        faultAction.hidden = !first.action;
        setText(faultAction, first.action || "");
        faultFix.setAttribute("href", fixHref(first));
        setText(faultFix, first.area && areaPage[first.area] ? "Xử lý ngay" : "Xem sự kiện lỗi");
      }
      supply.update(snapshot);
      poolMap.update(directory.fleets);
    },
    destroy() { stopDirectory(); },
  };
}
