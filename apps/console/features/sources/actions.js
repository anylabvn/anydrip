import {
  $,
  button,
  actions,
  input,
  select,
  val,
  api,
  saveFile,
  modal,
} from "../../ui.js";

export const supportedActions = [
  "source",
  "storeSource",
  "removeSource",
  "srcExport",
  "srcImport",
  "collect",
];
export async function handleSources(a, k, context) {
  const { state, list, editor } = context;
  switch (a) {
    case "source": {
      const v = state.sources[k] || { url: "", enabled: true };
      return modal(
        "Nguồn proxy",
        '<div class="fields">' +
          input("name", "Tên nguồn", k) +
          input("url", "https:// hoặc file:list.txt", v.url) +
          select(
            "protocol",
            ["http", "https", "socks4", "socks5"],
            v.protocol,
          ) +
          '<label>Bật<input type="checkbox" id="enabled" ' +
          (v.enabled ? "checked" : "") +
          "></label></div>" +
          actions(button("storeSource", "Lưu", "primary")),
      );
    }
    case "storeSource":
      await api("source", {
        name: val("name"),
        body: {
          url: val("url"),
          protocol: val("protocol"),
          enabled: $("#enabled").checked,
        },
      });
      return true;
    case "removeSource":
      if (!confirm("Xóa nguồn " + k + "?")) return;
      await api("source", { name: k, remove: true });
      return true;
    case "srcExport":
      return saveFile("sources", state.sources);
    case "srcImport":
      return editor("Nhập nguồn", "sources", {});
    case "collect":
      await api("collect");
      return true;
  }
}
