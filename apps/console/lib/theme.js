const KEY = "anydrip.theme";
const DENSITY_KEY = "anydrip.density";
const system = matchMedia("(prefers-color-scheme: dark)");
export const themes = [["light", "Sáng"], ["dark", "Tối"], ["system", "Theo hệ thống"]];
export const currentTheme = () => localStorage.getItem(KEY) || "light";
function apply() {
  const chosen = currentTheme();
  const resolved = chosen === "system" ? (system.matches ? "dark" : "light") : chosen;
  document.documentElement.dataset.theme = resolved;
  document.querySelector('meta[name="theme-color"]')?.setAttribute("content", resolved === "dark" ? "#0a0f1a" : "#f1f4f9");
  window.dispatchEvent(new CustomEvent("anydrip:theme", { detail: resolved }));
}
export function setTheme(value) {
  localStorage.setItem(KEY, value);
  apply();
}
export function initTheme() {
  apply();
  system.addEventListener("change", apply);
}

// Table density: comfortable by default, compact fits more rows on screen.
export const currentDensity = () => (localStorage.getItem(DENSITY_KEY) === "compact" ? "compact" : "comfortable");
function applyDensity() {
  const value = currentDensity();
  document.documentElement.dataset.density = value;
  window.dispatchEvent(new CustomEvent("anydrip:density", { detail: value }));
}
export function setDensity(value) {
  localStorage.setItem(DENSITY_KEY, value === "compact" ? "compact" : "comfortable");
  applyDensity();
}
export function initDensity() {
  applyDensity();
}
