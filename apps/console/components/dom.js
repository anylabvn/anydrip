const $ = (s) => document.querySelector(s);
const all = (s) => [...document.querySelectorAll(s)];
const esc = (v) =>
  String(v ?? "").replace(
    /[&<>"']/g,
    (x) =>
      ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[
        x
      ],
  );
const js = (o) => JSON.stringify(o, null, 2);
const pretty = (o) => "<pre>" + esc(js(o)) + "</pre>";
const fmt = (t) => (t ? new Date(t).toLocaleTimeString("vi-VN") : "—");

export { $, all, esc, js, pretty, fmt };
