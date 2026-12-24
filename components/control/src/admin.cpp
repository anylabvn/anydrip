#include "anydrip/control/admin.hpp"

namespace anydrip {
Admin::Admin(Database &db, Options opt, asio::io_context &ctx, Gateway &g)
    : db(db), opt(opt), cfg(validated(db.get("config"))), health(db.get("health")), pool(db, opt),
      io(ctx), gateway(g) {}
void Admin::post(std::function<void()> job) {
    pool.post(std::move(job));
}
void Admin::log(std::string area, std::string event, J meta) {
    pool.log(std::move(area), std::move(event), std::move(meta));
}
void Admin::join() {
    managerWorker.join();
    providers.join();
    pool.join();
}
void Admin::pulse() {
    if (stopping)
        return;
    const int interval = cfg["providerSec"];
    if (interval && now() >= nextHealth) {
        nextHealth = now() + interval * 1000LL;
        testProviders();
    }
    pool.pulse();
}

J Admin::summary() {
    J result = pool.summary();
    result.update(J{{"config", cfg},
                    {"presets", db.all("preset:")},
                    {"templates", db.all("template:")},
                    {"health", health},
                    {"watch", db.get("watch", J::array())},
                    {"process", processUsage()},
                    {"router", opt.router},
                    {"listen", opt.listen + ":" + std::to_string(opt.port)}});
    return result;
}
void Admin::action(J q, Done done) {
    std::string op = str(q, "op"), name = str(q, "name");
    auto body = q.value("body", J::object());
    if (op == "summary") {
        done(summary());
        return;
    }
    if (op == "logs") {
        done(db.search(q));
        return;
    }
    if (op == "router" || op == "batch") {
        providersCommand(q, done);
        return;
    }
    if (op == "settings" || op == "apply") {
        if (op == "apply") {
            body = db.get("preset:" + name);
            require(!body.empty(), "Unknown preset");
        }
        auto v = validated(body, cfg);
        db.put("config", v);
        db.limit = v["logRows"];
        cfg = v;
        pool.configure(v);
        nextHealth = 0;
        asio::post(io, [this, v] { gateway.configure(v); });
    } else if (op == "preset" || op == "template") {
        require(label(name));
        auto key = op + ":" + name;
        if (q.value("remove", false))
            db.erase(key);
        else if (op == "preset")
            db.put(key, validated(body, cfg));
        else {
            safeConfig(body);
            require(body.is_object() && body.contains("resource"));
            db.put(key, body);
        }
    } else if (op == "watch") {
        auto ids = q.at("ids");
        require(ids.is_array() && ids.size() <= 40);
        for (auto &id : ids)
            require(id.is_string() && label(id.get<std::string>()));
        db.put("watch", ids);
    } else if (op == "testProviders") {
        testProviders();
    } else {
        pool.command(q, done);
        return;
    }
    log("audit", op, {{"name", tag(name, "")}});
    done({{"ok", true}});
}

void Admin::runtime(Peer c, const J &q) {
    c->expire(155);
    auto manager = env("ANYDRIP_MANAGER");
    if (manager.empty()) {
        c->reply(200, R"({"managed":false})");
        return;
    }
    if (str(q, "action") == "shutdown-gateway" && str(q, "key") == env("ANYDRIP_SHUTDOWN")) {
        gateway.beginShutdown();
        c->reply(200, "{}");
        return;
    }
    if (busyManager.exchange(true)) {
        c->fail(409, "runtime_busy");
        return;
    }
    asio::post(managerWorker, [this, w = std::weak_ptr<Client>(c), manager, body = c->body] {
        auto res = fetch(manager, 150000, "", "POST", body);
        auto reply = parse(res.data);
        std::string extra;
        if (!reply.is_object())
            reply = {{"error", "Runtime unavailable"}};
        if (reply.contains("session")) {
            std::string cookie = str(reply, "session");
            reply.erase("session");
            if (cookie.starts_with("auth_token=") &&
                cookie.find_first_of("\r\n;") == std::string::npos) {
                setDashboardSession(cookie);
                extra = "Set-Cookie: " + cookie + "; HttpOnly; SameSite=Lax; Path=/\r\n";
            }
        }
        auto op = tag(str(parse(body), "action"));
        if (op != "status")
            post([this, op, ok = !reply.contains("error")] { log("runtime", op, {{"ok", ok}}); });
        busyManager = false;
        asio::post(io, [w, reply, extra] {
            if (auto c = w.lock())
                c->reply(200, dump(reply), "application/json", extra);
        });
    });
    return;
}

} // namespace anydrip
