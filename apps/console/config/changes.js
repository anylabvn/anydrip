import { h } from "../lib/dom.js";
import { openDialog, toast, attempt } from "../lib/dialog.js";
import { api } from "../lib/api.js";
import { describe } from "./validate.js";
import { draft } from "./draft.js";

export function changeTable(changes, [beforeLabel, afterLabel] = ["Đang dùng", "Sẽ ghi"]) {
  return h("div", { class: "table-wrap" }, h("table", { class: "grid diff" },
    h("thead", null, h("tr", null, h("th", null, "Thông số"), h("th", null, beforeLabel), h("th", null, afterLabel))),
    h("tbody", null, changes.map(({ spec, before, after }) => h("tr", null,
      h("td", { title: spec.key }, spec.label), h("td", { class: "before" }, describe(spec, before)), h("td", { class: "after" }, describe(spec, after)))))));
}

// Lists the pending changes, then writes them. Returns true once written.
export async function reviewAndSave() {
  const changes = draft.changes();
  if (!changes.length) return false;
  const restart = changes.filter((change) => change.spec.restart);
  const saved = await openDialog({
    title: "Ghi " + changes.length + " thông số", wide: true, submitLabel: "Ghi", cancelLabel: "Quay lại sửa",
    body: [changeTable(changes), restart.length > 0 && h("p", { class: "tone-warn" }, "Cần khởi động lại AnyDrip để dùng: " + restart.map((change) => change.spec.label.toLowerCase()).join(", ") + ".")],
    submit: () => draft.save(),
  });
  if (!saved) return false;
  toast("Đã ghi " + changes.length + " thông số.");
  if (saved.restarting) announceRestart(saved.adminPort);
  else if (restart.length) await offerRestart();
  return true;
}

// After a change of the admin port this page is gone, so the new address has to be shown before that.
export function announceRestart(port) {
  if (!port || String(port) === location.port) return toast("AnyDrip đang khởi động lại để dùng giá trị mới.");
  const address = location.protocol + "//" + location.hostname + ":" + port + "/";
  openDialog({ title: "Trang quản trị chuyển sang cổng mới", body: h("p", null, "AnyDrip đang khởi động lại. Mở tiếp tại ", h("a", { href: address }, address)) });
}
async function offerRestart() {
  const agreed = await openDialog({
    title: "Khởi động lại AnyDrip", submitLabel: "Khởi động lại ngay", cancelLabel: "Để sau",
    body: h("p", null, "Yêu cầu đang chạy được chờ xong trước khi dừng. Nếu đổi cổng trang quản trị, hãy mở lại trang ở cổng mới."),
  });
  if (agreed) await attempt(null, () => api("runtime", { action: "restartGateway" }), "Đang khởi động lại AnyDrip.");
}
