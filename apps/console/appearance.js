import { $, modal, esc, input, select } from "./ui.js";
const system = matchMedia("(prefers-color-scheme: dark)");
const get = (key, fallback) =>
  localStorage.getItem("anydrip." + key) || fallback;
const put = (key, value) => {
  localStorage.setItem("anydrip." + key, value);
  apply();
};
const mode = () => get("mode", "Tối");
const size = () => get("size", "Vừa");
function apply() {
  const root = document.documentElement;
  root.dataset.mode =
    mode() === "Tối" || (mode() === "Theo hệ thống" && system.matches)
      ? "dark"
      : "light";
  root.dataset.size = { Nhỏ: "small", Vừa: "medium", Lớn: "large" }[size()];
  document.body.classList.toggle("narrow", get("nav", "open") === "closed");
  $("#collapse").setAttribute(
    "aria-expanded",
    !document.body.classList.contains("narrow"),
  );
  if ($("#appearance #colorMode")) $("#appearance #colorMode").value = mode();
}
export function appearance() {
  return (
    '<div class="fields"><label>Chế độ màu' +
    select("colorMode", ["Theo hệ thống", "Sáng", "Tối"], mode()) +
    "</label><label>Cỡ chữ" +
    select("size", ["Nhỏ", "Vừa", "Lớn"], size()) +
    "</label></div><p>Tùy chọn giao diện chỉ được lưu trên trình duyệt này.</p>"
  );
}
export function initialize(pages) {
  apply();
  system.addEventListener("change", apply);
  $("#collapse").onclick = () =>
    put("nav", document.body.classList.contains("narrow") ? "open" : "closed");
  $("#theme").onclick = () =>
    put(
      "mode",
      document.documentElement.dataset.mode === "dark" ? "Sáng" : "Tối",
    );
  document.addEventListener("change", (e) => {
    if (
      ["colorMode", "size"].includes(e.target.id) &&
      e.target.closest("#appearance")
    )
      put(e.target.id === "colorMode" ? "mode" : "size", e.target.value);
  });
  const jump = () => {
    if ($("dialog").open) return;
    modal(
      "Đi đến",
      input("jump", "Tìm trang hoặc chức năng…") + '<div id="results"></div>',
    );
    const search = $("#jump");
    search.oninput = () => {
      $("#results").innerHTML =
        Object.entries(pages)
          .filter(([k, [name]]) =>
            (k + " " + name).toLowerCase().includes(search.value.toLowerCase()),
          )
          .map(([k, [name]]) => '<a href="#' + k + '">' + esc(name) + "</a>")
          .join("") || "<p>Không tìm thấy trang.</p>";
    };
    search.oninput();
    search.focus();
    $("#results").onclick = () => $("dialog").close();
    search.onkeydown = (e) => {
      if (e.key === "Enter") $("#results a")?.click();
    };
  };
  $("#find").onclick = jump;
  document.addEventListener("keydown", (e) => {
    if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === "k") {
      e.preventDefault();
      jump();
    }
  });
}
