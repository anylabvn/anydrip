import { createTable } from "../lib/table.js";
import { clock, fullTime, ms } from "../lib/format.js";
import { findMember, proxyCell } from "../lib/directory.js";
import { eventText } from "../lib/event-text.js";
import { badge, label } from "../lib/labels.js";
import { fleetHref, traceHref } from "../shell/routes.js";

const blank = { text: "\u00a0", title: "" };
// skip: column ids that repeat what the page already shows.
export function eventTable({ skip = [], ...props }) {
  const columns = [
    { id: "at", label: "Lúc", width: 90, get: (row) => ({ text: clock(row.at), title: fullTime(row.at) }) },
    { id: "level", label: "Mức", width: 110, get: (row) => badge("severity", row.level) },
    { id: "area", label: "Nơi", width: 124, get: (row) => label("area", row.area) },
    { id: "message", label: "Nội dung", min: 190, wrap: true, get: eventText },
    { id: "provider", label: "Provider", width: 116, get: (row) => {
      const member = findMember(row.provider);
      return row.provider ? { text: member?.name || row.provider, href: member && fleetHref(member.fleet) } : blank;
    } },
    { id: "proxy", label: "Proxy", width: 154, get: (row) => (row.proxy ? proxyCell(row.proxy) : blank) },
    { id: "status", label: "HTTP", width: 54, num: true, get: (row) => (row.status >= 100 ? { text: row.status, tone: row.status >= 400 ? "error" : null } : blank) },
    { id: "ms", label: "Mất", width: 68, num: true, get: (row) => ms(row.ms ?? row.totalMs ?? row.setupMs) ?? blank },
    { id: "trace", label: "Yêu cầu", width: 120, get: (row) => (row.trace ? { text: String(row.trace).slice(0, 10), href: traceHref(row.trace), mono: true, title: "Xem đường đi của " + row.trace, copy: String(row.trace), copyLabel: "Chép mã yêu cầu" }
      : row.area === "trace" ? { text: "Chưa gắn được", tone: "warn", title: "Không đủ căn cứ để biết bước này thuộc yêu cầu nào" } : blank) },
  ];
  return createTable({ key: (row) => row.id, label: "Sự kiện", columns: columns.filter((column) => !skip.includes(column.id)), ...props });
}
