#include "anydrip/control/admin.hpp"
#include "console_assets.hpp"
namespace anydrip {
void Admin::serve(Peer c) {
    std::string host = header(c->headers, "host"), port = ":" + std::to_string(opt.admin);
    if (host != "127.0.0.1" + port && host != "localhost" + port) {
        c->fail(403, "local_only");
        return;
    }
    auto origin = header(c->headers, "origin");
    if (!origin.empty() && origin != "http://" + host) {
        c->fail(403, "origin");
        return;
    }
    if (c->method == "GET" && (c->url == "/" || isConsoleAsset(c->url))) {
        auto f = c->url == "/" ? "/index.html" : c->url;
        std::ifstream in(opt.ui + f, std::ios::binary);
        if (!in) {
            c->fail(404, "ui_missing");
            return;
        }
        std::string data((std::istreambuf_iterator<char>(in)), {});
        c->reply(200, data,
                 f.ends_with(".woff2") ? "font/woff2"
                 : f.ends_with(".png") ? "image/png"
                 : f.ends_with(".js")  ? "text/javascript"
                 : f.ends_with(".css") ? "text/css"
                                       : "text/html; charset=utf-8",
                 "Content-Security-Policy: default-src 'self'; img-src 'self' data:; frame-src " +
                     opt.router +
                     "; frame-ancestors 'none'; base-uri "
                     "'none'\r\n");
        return;
    }
    if (c->method != "POST" || c->url != "/control" || header(c->headers, "x-anydrip") != "1") {
        c->fail(403, "control");
        return;
    }
    auto q = parse(c->body);
    if (!q.is_object()) {
        c->fail(400, "invalid_json");
        return;
    }
    c->expire(60);
    std::string op = str(q, "op");
    if (op == "runtime") {
        runtime(c, q);
        return;
    }
    if (op == "queue") {
        auto a = str(q, "action");
        if (a == "pause")
            gateway.pause();
        else if (a == "resume") {
            gateway.resume();
        } else if (a == "drain") {
            gateway.resume(true);
        } else if (a == "cancel") {
            auto id = str(q, "id");
            if (!gateway.cancel(id)) {
                c->fail(404, "missing");
                return;
            }

        } else {
            c->fail(400, "queue_action");
            return;
        }
        post([this, a] { log("audit", a); });
        c->reply(200, R"({"ok":true})");
        return;
    }
    auto done = [this, w = std::weak_ptr<Client>(c),
                 metrics = op == "summary" ? gateway.stats() : J(nullptr)](J result) {
        if (!metrics.is_null())
            result["gateway"] = metrics;
        auto body = dump(result);
        asio::post(io, [w, body = std::move(body)] {
            if (auto c = w.lock())
                c->reply(200, body);
        });
    };
    post([this, q = std::move(q), done] {
        try {
            action(q, done);
        } catch (const std::invalid_argument &e) {
            done({{"error", e.what()}});
        } catch (...) {
            done({{"error", "Malformed command"}});
        }
    });
}

} // namespace anydrip
