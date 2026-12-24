import {
  handleSettings,
  supportedActions as settingsActions,
} from "./features/settings/actions.js";
import { renderOverview } from "./features/overview/view.js";
import { renderPool, renderPoolList } from "./features/pool/view.js";
import { renderSources } from "./features/sources/view.js";
import { renderRouting } from "./features/routing/view.js";
import { renderLogRows, renderLogs } from "./features/logs/view.js";
import { renderRouter } from "./features/router/view.js";
import {
  handlePool,
  supportedActions as poolActions,
} from "./features/pool/actions.js";
import {
  handleSources,
  supportedActions as sourcesActions,
} from "./features/sources/actions.js";
import {
  handleRouting,
  supportedActions as routingActions,
} from "./features/routing/actions.js";
import {
  handleLogs,
  supportedActions as logsActions,
} from "./features/logs/actions.js";
import {
  handleRouter,
  supportedActions as routerActions,
} from "./features/router/actions.js";
import { setupHelp } from "./help.js";
import { initialize } from "./appearance.js";
import { showSettings } from "./settings.js";
import {
  $,
  all,
  esc,
  js,
  pretty,
  button,
  actions,
  link,
  badge,
  input,
  area,
  val,
  view,
  api,
  saveFile,
  modal,
  readFields,
} from "./ui.js";

const pages = {
  overview: [
    "Tổng quan",
    "M3 3h7v7H3z M14 3h7v7h-7z M3 14h7v7H3z M14 14h7v7h-7z",
  ],
  queue: ["Hàng đợi", "M3 6h18M3 12h14M3 18h9M16 15l4 3-4 3"],
  pool: ["Proxy pool", "M3 4h18v6H3z M3 14h18v6H3z M7 7h1M7 17h1"],
  sources: ["Nguồn proxy", "M12 3v12m-5-5 5 5 5-5M4 15v5h16v-5"],
  routing: ["Provider & route", "M3 5h6v5H3z M15 14h6v6h-6z M6 10v7h9M9 7h9v7"],
  router: ["9Router", "M3 4h18v16H3z M3 9h18M7 6.5h1"],
  logs: ["Nhật ký", "M4 3h16v18H4z M8 8h8M8 12h8M8 16h5"],
  settings: [
    "Cài đặt",
    "M3 7h4M11 7h10M3 17h10M17 17h4M7 5h4v4H7zM13 15h4v4h-4z",
  ],
};
let state,
  runtime,
  page = "",
  samples = [],
  timer,
  offset = 0,
  resource = "providers",
  logRows = [],
  remoteData = {};
const notify = (msg) => {
  clearTimeout(timer);
  $("#notice").hidden = false;
  $("#notice").textContent = msg;
  timer = setTimeout(() => ($("#notice").hidden = true), 4200);
};
async function readRoute() {
  resource = val("resource");
  try {
    remoteData = await api("router", {
      resource,
      id: ["test", "usage", "models"].includes(resource)
        ? val("providerId")
        : "",
      method: resource === "test" ? "POST" : "GET",
    });
    $("#remote").innerHTML = pretty(remoteData);
  } catch (e) {
    $("#remote").innerHTML =
      "<p>" + esc(e.message) + "</p>" + link("#router", "Kết nối 9Router");
  }
}
const dashboard = () => renderOverview({ state, runtime, page, samples });
const pool = () => renderPool({ state, list });
const list = () => renderPoolList({ offset });
const sources = () => renderSources({ state });
const routing = () => renderRouting({ state, resource, readRoute });
const logs = () =>
  renderLogRows({
    onRows: (value) => {
      logRows = value;
    },
  });
const logView = () => renderLogs({ logs });
const router = () => renderRouter({ state, runtime });
const render = {
  overview: dashboard,
  queue: dashboard,
  sources,
  pool,
  logs: logView,
  router,
  routing,
  settings: () => showSettings(state, runtime),
};
async function refresh() {
  state = await api("summary");
  $("#live").innerHTML = badge("Gateway online", "dot ok");
  $("#address").textContent = state.listen;
}
async function navigate() {
  page = Object.hasOwn(pages, location.hash.slice(1))
    ? location.hash.slice(1)
    : "overview";
  $("nav").innerHTML = Object.entries(pages)
    .map(
      ([k, [title, path]], i) =>
        (i === 0
          ? "<small>Vận hành</small>"
          : i === 2
            ? "<small>Điều phối</small>"
            : i === 6
              ? "<small>Hệ thống</small>"
              : "") +
        `<a href="#${k}" aria-label="${title}" class="${k === page ? "on" : ""}"><svg viewBox="0 0 24 24"><path d="${path}"/></svg><span>${title}</span></a>`,
    )
    .join("");
  $("h1").textContent = pages[page][0];
  $("#crumb").textContent = "AnyDrip / " + page;
  $("#buttons").innerHTML = "";
  view.innerHTML = "<p>Đang tải…</p>";
  try {
    await refresh();
    runtime = await api("runtime", { action: "status" }).catch(
      () => runtime || { managed: false },
    );
    await render[page]();
  } catch (e) {
    notify(e.message);
  }
}
const configForm = () => ({ ...readFields(state.config), mode: val("mode") });
function editor(title, op, data, name = "") {
  modal(
    title,
    area("editor", data) +
      actions(
        button("execute", "Thực hiện", "primary", op) +
          button("download", "Xuất JSON", "", name || op),
      ),
  );
}
const actionHandlers = new Map([
  ...settingsActions.map((action) => [action, handleSettings]),
  ...poolActions.map((action) => [action, handlePool]),
  ...sourcesActions.map((action) => [action, handleSources]),
  ...routingActions.map((action) => [action, handleRouting]),
  ...logsActions.map((action) => [action, handleLogs]),
  ...routerActions.map((action) => [action, handleRouter]),
]);
const context = {
  get state() {
    return state;
  },
  get runtime() {
    return runtime;
  },
  get offset() {
    return offset;
  },
  set offset(value) {
    offset = value;
  },
  get resource() {
    return resource;
  },
  get remoteData() {
    return remoteData;
  },
  get logRows() {
    return logRows;
  },
  notify,
  list,
  editor,
  readRoute,
  logs,
  navigate,
  configForm,
};
async function perform(a, k) {
  const handler = actionHandlers.get(a);
  if (handler) {
    if (!(await handler(a, k, context))) return;
  } else {
    switch (a) {
      case "copy":
        await navigator.clipboard.writeText("http://" + state.listen + "/v1");
        return notify("Đã sao chép Base URL");
      case "pause":
      case "resume":
      case "drain":
      case "cancel":
        await api("queue", { action: a, id: k });
        break;
      default:
        return;
    }
  }
  $("dialog").close();
  notify("Đã ghi nhận");
  await navigate();
}
document.addEventListener("click", async (e) => {
  const b = e.target.closest("button[data-do]");
  if (!b) return;
  b.disabled = true;
  try {
    await perform(b.dataset.do, b.dataset.arg);
  } catch (e) {
    if ($("dialog").open) alert(e.message);
    else notify(e.message);
  } finally {
    b.disabled = false;
  }
});
document.addEventListener("change", (e) => {
  if (e.target.id === "all")
    all(".pick").forEach((el) => (el.checked = e.target.checked));
});
setupHelp();
initialize(pages);
window.addEventListener("hashchange", navigate);
navigate();
let updating = false;
setInterval(async () => {
  if (updating || document.hidden) return;
  updating = true;
  try {
    await refresh();
    samples.push([state.gateway.rps, state.gateway.outRps]);
    if (samples.length > 61) samples.shift();
    if (
      runtime &&
      ["overview", "queue"].includes(page) &&
      !$(".metric:hover, #view button:hover, #view button:focus") &&
      !$("#buttons button:hover") &&
      !$("#buttons button:focus")
    )
      dashboard();
  } catch {
    $("#live").textContent = "Mất kết nối";
  } finally {
    updating = false;
  }
}, 1000);
