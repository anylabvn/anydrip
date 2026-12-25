import { $, h, setText } from "./lib/dom.js";
import { clock, span } from "./lib/format.js";
import { initTheme } from "./lib/theme.js";
import { store, subscribe, startPolling } from "./lib/store.js";
import { startDirectory } from "./lib/directory.js";
import { draft, loadSettings } from "./config/draft.js";
import { parseHash } from "./shell/routes.js";
import { createTree } from "./shell/tree.js";
import { createStatusBar } from "./shell/statusbar.js";
import * as overview from "./pages/overview.js";
import * as input from "./pages/input.js";
import * as router from "./pages/router.js";
import * as output from "./pages/output.js";
import * as requests from "./pages/requests.js";
import * as fleets from "./pages/fleets.js";
import * as supply from "./pages/supply.js";
import * as inventory from "./pages/inventory.js";
import * as sources from "./pages/sources.js";
import * as trace from "./pages/trace.js";
import * as events from "./pages/events.js";
import * as config from "./pages/config.js";
import * as presets from "./pages/presets.js";
import * as system from "./pages/system.js";

// A page exports mount(context) -> {title, root, links?, actions?, update?(store), route?(route), destroy?()}.
// route() returning true means the open page handled the new address itself.
const pages = { overview, input, router, output, requests, fleets, supply, inventory, sources, trace, events, config, presets, system };

initTheme();
const updateTree = createTree($("#tree"));
const updateStatus = createStatusBar($("#status"));
let active = null, activeName = "";

function showShell() {
  updateTree({ fleets: store.snapshot?.fleets, schema: draft.schema, draft });
  updateStatus(store, draft.changes().length);
  const banner = $("#banner");
  const lost = store.connected === false;
  banner.hidden = !lost;
  $("#view").classList.toggle("stale", lost);
  if (lost) setText(banner, store.snapshot
    ? `Mất kết nối với AnyDrip từ ${clock(store.lostAt)} (${span(Date.now() - store.lostAt)}). Đang hiện số liệu đọc lúc ${clock(store.readAt)}. Tự thử lại mỗi giây.`
    : "Chưa kết nối được với AnyDrip. Hãy kiểm tra ứng dụng còn chạy không. Tự thử lại mỗi giây.");
}
function setTitle(title) {
  setText($("#head h1"), title);
  document.title = title + " - AnyDrip";
}
function navigate() {
  const route = parseHash();
  const name = Object.hasOwn(pages, route.page) ? route.page : "overview";
  if (active && name === activeName && active.route?.(route)) {
    setTitle(active.title);
    return showShell();
  }
  active?.destroy?.();
  active = pages[name].mount({ route, setTitle });
  activeName = name;
  setTitle(active.title);
  $("#head-links").replaceChildren(...(active.links || []));
  $("#head-actions").replaceChildren(...(active.actions || []));
  $("#view").replaceChildren(h("div", { class: "page page-" + name }, active.root));
  active.update?.(store);
  showShell();
}

subscribe(() => {
  if (store.connected) loadSettings().catch(() => {});
  active?.update?.(store);
  showShell();
});
draft.subscribe(showShell);
window.addEventListener("hashchange", navigate);
window.addEventListener("beforeunload", (event) => { if (draft.changes().length) event.preventDefault(); });
$("#skip").addEventListener("click", (event) => { event.preventDefault(); $("#main").focus(); });
navigate();
startPolling();
startDirectory();
