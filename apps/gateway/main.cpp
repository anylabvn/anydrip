#include "anydrip/control/admin.hpp"

int main(int argc, char **argv) {
    using namespace anydrip;
    using namespace std::chrono_literals;
    try {
        Options o;
        for (int i = 1; i < argc; i++) {
            std::string key = argv[i];
            if (key == "--help") {
                std::cout
                    << "anydrip [--port 20128] [--listen 127.0.0.1] [--router http://127.0.0.1:20129] "
                       "[--admin 20130] [--prefix /base] [--probe URL] [--state state] [--ui "
                       "apps/console] "
                       "[--sources sources] [--connections N] [--config FILE]\n";
                return 0;
            }
            require(++i < argc, "Missing value");
            std::string v = argv[i];
            if (key == "--config")
                o.config = v;
            else if (key == "--listen")
                o.listen = v;
            else if (key == "--port")
                o.port = number(v);
            else if (key == "--router")
                o.router = v;
            else if (key == "--admin")
                o.admin = number(v);
            else if (key == "--state")
                o.state = v;
            else if (key == "--ui")
                o.ui = v;
            else if (key == "--sources")
                o.sources = v;
            else if (key == "--prefix")
                o.prefix = v;
            else if (key == "--connections")
                o.maxConnections = number(v);
            else if (key == "--probe")
                o.probe = v;
            else
                require(false, "Unknown option");
        }
        if (o.router.ends_with('/'))
            o.router.pop_back();
        require(safeURL(o.router) && (o.probe.empty() || safeURL(o.probe)), "Invalid upstream or probe");
        require(o.admin != o.port && o.admin > 0 && o.port > 0 && o.admin <= 65535 && o.port <= 65535 &&
                    o.maxConnections > 0 && o.maxConnections <= 1024,
                "Invalid listener");
        require(o.prefix.empty() ||
                (o.prefix.starts_with("/") && !o.prefix.ends_with("/") && label(o.prefix)));
        for (auto host : {"127.0.0.1", "localhost"})
            for (auto port : {o.port, o.admin})
                require(o.router != "http://" + std::string(host) + ":" + std::to_string(port),
                        "Proxy loop");
        require(curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK, "curl init");
        {
            asio::io_context io;
            Database db(o.state);
            if (!o.config.empty() && db.get("config").empty()) {
                std::ifstream file(o.config);
                require(file.good(), "Gateway config not found");
                db.put("config", validated(J::parse(file)));
            }
            Admin *worker = nullptr;
            Gateway gateway(io, o, validated(db.get("config")), [&](J entry) {
                entry["at"] = epoch();
                worker->post([&db, entry = std::move(entry)] { db.event(entry); });
            });
            Admin admin(db, o, io, gateway);
            worker = &admin;
            Server api(io, o.listen, o.port, o.maxConnections, [&](Peer c) { gateway.submit(c); });
            Server console(io, "127.0.0.1", o.admin, 32, [&](Peer c) { admin.serve(c); });
            asio::signal_set signals(io, SIGINT, SIGTERM);
            signals.async_wait([&](auto, int) {
                api.acceptor.close();
                console.acceptor.close();
                gateway.beginShutdown();
            });
            asio::steady_timer timer(io);
            std::function<void()> pulse = [&] {
                admin.post([&] { admin.pulse(); });
                timer.expires_after(250ms);
                timer.async_wait([&](auto ec) {
                    if (!ec)
                        pulse();
                });
            };
            db.event({{"area", "system"}, {"event", "started"}});
            pulse();
            std::cout << "AnyDrip " << o.listen << ":" << o.port << " -> " << o.router << o.prefix
                      << " | http://127.0.0.1:" << o.admin << "/" << std::endl;
            io.run();
            stopping = true;

            admin.join();
            db.event({{"area", "system"}, {"event", "stopped"}});
        }
        curl_global_cleanup();
    } catch (const std::exception &e) {
        std::cerr << e.what() << std::endl;
        return 1;
    }
}
