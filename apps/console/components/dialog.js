import { $, esc, js } from "./dom.js";
function saveFile(name, data) {
  const a = document.createElement("a");
  a.href = URL.createObjectURL(
    new Blob([js(data)], { type: "application/json" }),
  );
  a.download = name + ".json";
  a.click();
  setTimeout(() => URL.revokeObjectURL(a.href), 5000);
}
function modal(title, body) {
  $("#modal").innerHTML = "<h2>" + esc(title) + "</h2>" + body;
  $("dialog").showModal();
}

export { saveFile, modal };
