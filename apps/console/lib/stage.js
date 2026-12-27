import { h } from "./dom.js";
import { createTabs } from "./tabs.js";
import { createConfigView } from "../pages/config.js";

// A monitor page with its settings as a second tab, so each stage carries its own configuration.
export function createStage({ page, title, area, monitor, tabs, onTitle }) {
  let current = "monitor";
  const config = createConfigView({ area, onTitle: (next) => { if (current === "config") onTitle?.(next); } });
  const nav = createTabs(tabs || [
    { id: "monitor", label: "Giám sát", href: "#" + page },
    { id: "config", label: "Cấu hình", href: "#" + page + "/config" },
  ]);
  const panel = h("div", { class: "stage-panel" }, monitor);
  const root = h("div", { class: "stage" }, nav.root, panel, config.root);
  return {
    root,
    show(tab, route) {
      current = tab === "config" ? "config" : "monitor";
      nav.set(current);
      panel.hidden = current !== "monitor";
      config.root.hidden = current !== "config";
      if (current === "config") config.route(route || { args: [], query: new URLSearchParams() });
    },
    title: () => (current === "config" ? config.title() : title),
    destroy: () => config.destroy(),
  };
}
