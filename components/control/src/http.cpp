#include "ops/ops.hpp"
#include "console_assets.hpp"

// Loopback admin listener: Host/Origin checks, console files, /bridge and /control.
namespace anydrip {
namespace {
constexpr int ok = 200, badRequest = 400, forbidden = 403, missing = 404;

std::string contentType(const std::string &file) {
    if (file.ends_with(".woff2"))
        return "font/woff2";
    if (file.ends_with(".png"))
        return "image/png";
    if (file.ends_with(".js"))
        return "text/javascript";
    if (file.ends_with(".css"))
        return "text/css";
    return "text/html; charset=utf-8";
}

void serveAsset(ControlContext &c, const Peer &client) {
    const auto file = client->url == "/" ? std::string("/index.html") : client->url;
    std::ifstream in(c.opt.ui + file, std::ios::binary);
    if (!in) {
        client->fail(missing, "ui_missing");
        return;
    }
    const std::string data((std::istreambuf_iterator<char>(in)), {});
    client->reply(ok, data, contentType(file),
                  "Content-Security-Policy: default-src 'self'; img-src 'self' data:; frame-src " + c.opt.router +
                      "; frame-ancestors 'none'; base-uri 'none'\r\n");
}

J failure(const std::string &code, const std::string &message, const std::string &field = "") {
    J body = {{"error", code}, {"message", message}};
    if (!field.empty())
        body["field"] = field;
    return body;
}

void run(ControlContext &c, const ops::Op &op, const ops::Request &request) {
    try {
        op.run(c, request);
    } catch (const ApiError &error) {
        request.reply(failure(error.code, error.what(), error.field), "");
    } catch (const SettingsError &error) {
        request.reply(failure("invalid_setting", error.what(), error.key), "");
    } catch (const std::invalid_argument &error) {
        request.reply(failure("invalid_request", error.what()), "");
    } catch (const std::exception &) {
        request.reply(failure("internal", "Không thực hiện được lệnh này."), "");
    }
}

void control(ControlContext &c, const Peer &client) {
    J q = parse(client->body);
    if (!q.is_object()) {
        client->fail(badRequest, "invalid_json");
        return;
    }
    const auto found = ops::table().find(str(q, "op"));
    ops::Request request{std::move(q), [&c, weak = std::weak_ptr<Client>(client), flag = c.alive](J result,
                                                                                               std::string extra) {
        const int status = result.is_object() && result.contains("error") ? badRequest : ok;
        asio::post(c.io, [weak, body = dump(result), extra = std::move(extra), status] {
            if (auto peer = weak.lock())
                peer->reply(status, body, "application/json", extra);
        });
    }};
    if (found == ops::table().end()) {
        request.reply(failure("unknown_op", "Lệnh quản trị không tồn tại."), "");
        return;
    }
    const auto &op = found->second;
    // The runtime manager has its own, longer limit.
    c.post([&c, weak = std::weak_ptr<Client>(client), slow = found->first == "runtime"] {
        const int seconds = c.settings->integer(slow ? "system.managerTimeoutSec" : "system.controlTimeoutSec");
        asio::post(c.io, [weak, seconds] {
            if (auto peer = weak.lock(); peer && !peer->sent)
                peer->expire(seconds);
        });
    });
    if (op.thread == ops::Thread::Io)
        run(c, op, request);
    else
        c.post([&c, &op, request] { run(c, op, request); });
}
} // namespace

void Admin::serve(Peer client) {
    auto &c = *context;
    const auto host = header(client->headers, "host"), port = ":" + std::to_string(c.opt.admin);
    if (host != "127.0.0.1" + port && host != "localhost" + port) {
        client->fail(forbidden, "local_only");
        return;
    }
    const auto origin = header(client->headers, "origin");
    if (!origin.empty() && origin != "http://" + host) {
        client->fail(forbidden, "origin");
        return;
    }
    if (client->url.starts_with("/bridge/"))
        serveBridge(c, std::move(client));
    else if (client->method == "GET" && (client->url == "/" || client->url == "/index.html" || isConsoleAsset(client->url)))
        serveAsset(c, client);
    else if (client->method == "POST" && client->url == "/control" && header(client->headers, "x-anydrip") == "1")
        control(c, client);
    else
        client->fail(forbidden, "control");
}
} // namespace anydrip
