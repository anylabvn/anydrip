import { pretty, saveFile, modal } from "../../ui.js";

export const supportedActions = ["logs", "exportLogs", "detail"];
export async function handleLogs(a, k, context) {
  const { logRows, logs } = context;
  switch (a) {
    case "logs":
      return logs();
    case "exportLogs":
      return saveFile("events", logRows);
    case "detail":
      return modal("Sự kiện", pretty(logRows[k]));
  }
}
