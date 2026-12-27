const KEY = "anydrip.theme";
const system = matchMedia("(prefers-color-scheme: dark)");
export const themes = [["light", "Sáng"], ["dark", "Tối"], ["system", "Theo hệ thống"]];
export const currentTheme = () => localStorage.getItem(KEY) || "light";
function apply() {
  const chosen = currentTheme();
  document.documentElement.dataset.theme = chosen === "system" ? (system.matches ? "dark" : "light") : chosen;
}
export function setTheme(value) {
  localStorage.setItem(KEY, value);
  apply();
}
export function initTheme() {
  apply();
  system.addEventListener("change", apply);
}
