import {
  all,
  pretty,
  button,
  actions,
  area,
  val,
  api,
  saveFile,
  modal,
} from "../../ui.js";

export const supportedActions = [
  "filter",
  "prev",
  "next",
  "scan",
  "bulk",
  "preview",
  "applySync",
  "poolExport",
  "poolImport",
  "import",
];
export async function handlePool(a, k, context) {
  let { offset, list } = context;
  try {
    switch (a) {
      case "filter":
        offset = 0;
        context.offset = offset;
        return list();
      case "prev":
        offset = Math.max(0, offset - 40);
        context.offset = offset;
        return list();
      case "next":
        if (offset + 40 < +k) offset += 40;
        context.offset = offset;
        return list();
      case "scan":
        await api("scanner", { action: k });
        return true;
      case "bulk": {
        const urls = all(".pick:checked").map((x) => x.value),
          action = val("operation");
        if (!urls.length) throw Error("Chọn proxy trước");
        if (
          ["trust", "approve", "delete"].includes(action) &&
          !confirm(action + " · " + urls.length + " proxy?")
        )
          return;
        await api("change", { action, urls });
        return true;
      }
      case "preview": {
        const plan = await api("sync");
        modal(
          "Thay đổi dự kiến",
          pretty(plan.plan) +
            actions(button("applySync", "Đồng bộ", "primary")),
        );
        return;
      }
      case "applySync":
        if (!confirm("Ghi trạng thái pool hiện tại vào 9Router?")) return;
        await api("sync", { apply: true });
        return true;
      case "poolExport":
        return saveFile("pool", (await api("pool", { limit: 25000 })).items);
      case "poolImport":
        return modal(
          "Nhập endpoint",
          area("editor", "") +
            "<p>Mỗi dòng một IP:port hoặc URL proxy. Dữ liệu nhập luôn cần duyệt lại.</p>" +
            actions(button("import", "Nhập", "primary")),
        );
      case "import": {
        let text = val("editor");
        if (text.trim().startsWith("{"))
          text = Object.keys(JSON.parse(text)).join("\n");
        const r = await api("import", { text });
        if (!r.parsed) throw Error("Không tìm thấy endpoint hợp lệ");
        return true;
      }
    }
  } finally {
    context.offset = offset;
  }
}
