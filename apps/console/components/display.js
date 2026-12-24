import { esc } from "./dom.js";
const button = (a, text, cls = "", arg = "") =>
  `<button data-do="${a}" data-arg="${esc(arg)}" class="${cls}">${esc(text)}</button>`;
const actions = (html) => '<div class="actions">' + html + "</div>";
const link = (href, title) =>
  `<a class="button" href="${esc(href)}">${esc(title)}</a>`;
const badge = (label, cls = "") =>
  `<span class="badge ${cls}">${esc(label)}</span>`;
const card = (head, content, buttons = "") =>
  `<section class="card"><div class="row"><h2>${esc(head)}</h2>${actions(buttons)}</div>${content}</section>`;
const line = (name, value) =>
  `<div class="line"><span class="sub">${esc(name)}</span><b>${value}</b></div>`;
const metrics = (items) =>
  '<div class="metrics">' +
  items
    .map(
      ([k, n, tip]) =>
        `<div class="metric"><span>${esc(k)}</span><strong>${esc(n)}</strong><small>${esc(tip)}</small></div>`,
    )
    .join("") +
  "</div>";
const table = (cols, rows, empty = "Chưa có dữ liệu") =>
  `<div class="scroll"><table><thead><tr>${cols.map((v) => "<th>" + v + "</th>").join("")}</tr></thead><tbody>${rows.map((row) => "<tr>" + row.map((cell) => "<td>" + cell + "</td>").join("") + "</tr>").join("")}</tbody></table>${rows.length ? "" : '<div class="empty">' + esc(empty) + "</div>"}</div>`;

export { button, actions, link, badge, card, line, metrics, table };
