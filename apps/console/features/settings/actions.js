import {
  pretty,
  $,
  api,
  area,
  actions,
  button,
  input,
  val,
  saveFile,
  modal,
} from "../../ui.js";
export const supportedActions = [
  "template",
  "preset",
  "store",
  "erase",
  "use",
  "jsonSetting",
  "save",
  "download",
  "execute",
];
export async function handleSettings(a, k, context) {
  const { state, configForm, editor } = context;
  switch (a) {
    case "template":
    case "preset": {
      const current =
        (a === "preset" ? state.presets : state.templates)[k] ||
        (a === "preset"
          ? configForm()
          : {
              resource: "providers",
              method: "POST",
              body: { provider: "openai", keyEnv: "ANYDRIP_KEY_LAB" },
            });
      return modal(
        a,
        input("name", "Tên", k) +
          area("editor", current) +
          actions(
            button("store", "Lưu", "primary", a) +
              button("download", "Xuất JSON", "", k || a) +
              (k ? button("erase", "Xóa", "danger", a) : "") +
              (k && a === "preset" ? button("use", "Áp dụng", "", k) : ""),
          ),
      );
    }
    case "store":
    case "erase":
      await api(k, {
        name: val("name"),
        body: JSON.parse(val("editor")),
        remove: a === "erase",
      });
      return true;
    case "use":
      await api("apply", { name: k });
      return true;
    case "jsonSetting":
      return editor("Cấu hình gateway", "settings", configForm());
    case "save":
      await api("settings", { body: configForm() });
      return true;
    case "download":
      return saveFile(k, JSON.parse(val("editor")));
    case "execute": {
      const body = JSON.parse(val("editor"));
      if (k === "sources") {
        for (const [name, v] of Object.entries(body))
          await api("source", { name, body: v });
        return true;
      }
      if (
        ["router", "batch"].includes(k) &&
        !confirm("Gửi lệnh đến 9Router đang kết nối?")
      )
        return;
      const result = await api(
        k,
        k === "watch"
          ? { ids: body }
          : k === "batch"
            ? { items: body }
            : k === "router"
              ? body
              : { body },
      );
      if (k === "batch" || k === "router") {
        $("#modal").innerHTML = pretty(result);
        return;
      }
      return true;
    }
  }
}
