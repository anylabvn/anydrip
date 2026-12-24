import {
  $,
  pretty,
  button,
  actions,
  card,
  input,
  select,
  view,
} from "../../ui.js";

export async function renderRouting(context) {
  const { state, resource, readRoute } = context;

  $("#buttons").innerHTML =
    button("exportRoute", "Xuất JSON") +
    button("batch", "Tạo hàng loạt") +
    button("editRoute", "Thay đổi", "primary");
  view.innerHTML =
    card(
      "Quản trị qua 9Router",
      actions(
        select(
          "resource",
          [
            "providers",
            "provider-nodes",
            "combos",
            "models/alias",
            "settings",
            "proxy-pools",
            "test",
            "usage",
            "models",
          ],
          resource,
        ) +
          input("providerId", "Connection ID") +
          button("loadRoute", "Truy vấn"),
      ) + '<div id="remote"></div>',
    ) +
    card(
      "Template",
      actions(
        Object.keys(state.templates)
          .map((k) => button("template", k, "", k))
          .join("") + button("template", "Thêm template"),
      ),
    ) +
    card(
      "Theo dõi provider",
      pretty(state.health),
      button("watch", "Chọn ID") + button("test", "Kiểm tra"),
    );
  if (!["usage", "test", "models"].includes(resource)) await readRoute();
}
