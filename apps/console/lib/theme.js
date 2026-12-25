const KEY = "anydrip.theme";
const system = matchMedia("(prefers-color-scheme: dark)");
export const themes = [["system", "Theo hệ thống"], ["light", "Sáng"], ["dark", "Tối"]];
export const currentTheme = () => localStorage.getItem(KEY) || "system";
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
