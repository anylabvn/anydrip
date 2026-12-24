import { val, api, saveFile } from "../../ui.js";

export const supportedActions = [
  "loadRoute",
  "exportRoute",
  "editRoute",
  "batch",
  "watch",
  "test",
];
export async function handleRouting(a, k, context) {
  const { state, resource, remoteData, editor, readRoute } = context;
  switch (a) {
    case "loadRoute":
      return readRoute();
    case "exportRoute":
      return saveFile(resource.replace("/", "-"), remoteData);
    case "editRoute":
      return editor("Gửi lệnh quản trị", "router", {
        resource: val("resource"),
        method: "GET",
        id: val("providerId"),
        body: {},
      });
    case "batch":
      return editor("Danh sách lệnh theo thứ tự", "batch", [
        {
          resource: "providers",
          method: "POST",
          body: {
            provider: "openai",
            name: "Lab",
            keyEnv: "ANYDRIP_KEY_LAB",
          },
        },
      ]);
    case "watch":
      return editor("ID kết nối cần kiểm tra", "watch", state.watch);
    case "test":
      await api("testProviders");
      return true;
  }
}
