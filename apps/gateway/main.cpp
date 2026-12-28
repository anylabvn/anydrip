// Wiring only: settings and state, then the gateway, control plane and listeners.
#include "arguments.hpp"
#include "anydrip/control/admin.hpp"
#include "anydrip/network/transport.hpp"
#include "anydrip/storage/settings_store.hpp"
#include <curl/curl.h>

namespace anydrip {
namespace {
constexpr auto usage =
    "anydrip [--port N] [--listen IP] [--router URL] [--admin N] [--prefix /base] [--probe URL] "
    "[--state DIR] [--ui DIR] [--sources DIR] [--connections N] [--config FILE] [--set KEY=JSON]";
// The admin listener is only ever reachable from this machine.
constexpr auto adminAddress = "127.0.0.1";
// A managed call holds a /bridge and a CONNECT connection; the rest serve the console.
constexpr int consoleHeadroom = 32;

// --config only fills a state directory that has no settings yet.
void seedSettings(Database &db, const std::string &path) {
    if (path.empty() || !db.get("settings", nullptr).is_null() ||
        !db.get("config", nullptr).is_null())
        return;
    std::ifstream file(path);
    require(file.good(), "Gateway config not found");
    saveSettings(db, Settings::from(J::parse(file)));
}

struct CurlLibrary {
    CurlLibrary() { require(curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK, "curl init"); }
    ~CurlLibrary() { curl_global_cleanup(); }
};

void serve(const Arguments &arguments) {
    const CurlLibrary curl;
    asio::io_context io;
    Database db(arguments.state);
    seedSettings(db, arguments.config);
    auto settings =
        std::make_shared<const Settings>(loadSettings(db).with(arguments.settings));
    const Options options = launchOptions(arguments, *settings);
    configureTransport(TransportConfig::from(*settings));

    // Log rows are written on the control thread once it exists.
    Admin *control = nullptr;
    const Sink record = [&](J entry) {
        if (!entry.contains("at"))
            entry["at"] = epoch();
        const auto write = [&db, entry = std::move(entry)] {
            try {
                db.event(entry);
            } catch (const std::exception &error) {
                std::cerr << "event not stored: " << error.what() << std::endl;
            }
        };
        if (control)
            control->post(write);
        else
            write();
    };
    GatewayHooks hooks;
    hooks.event = record;
    hooks.span = [&](J span) {
        span["area"] = "trace";
        span["level"] = str(span, "status") == "error" ? "error" : "info";
        record(std::move(span));
    };
    Gateway gateway(io, {options.router, options.prefix, options.maxConnections}, settings,
                    std::move(hooks));
    Admin admin(db, options, io, gateway, settings);
    control = &admin;
    // Stops the control thread before the gateway and database it uses go away.
    struct ControlLifetime {
        Admin *&control;
        void close() {
            if (control) {
                control->stopRelay();
                control->join();
                control = nullptr;
            }
        }
        ~ControlLifetime() { close(); }
    } lifetime{control};

    Server api(io, options.listen, options.port, options.maxConnections,
               HttpLimits::from(*settings), [&](Peer client) { gateway.submit(client); });
    Server console(
        io, adminAddress, options.admin, 2 * options.maxConnections + consoleHeadroom,
        HttpLimits::from(*settings), [&](Peer client) { admin.serve(client); },
        [&](Peer client, std::string tail) { admin.tunnel(std::move(client), std::move(tail)); });

    auto tick = std::chrono::milliseconds(settings->integer("system.backgroundTickMs"));
    admin.onSettings([&](SettingsPtr next) {
        api.configure(HttpLimits::from(*next));
        console.configure(HttpLimits::from(*next));
        configureTransport(TransportConfig::from(*next));
        tick = std::chrono::milliseconds(next->integer("system.backgroundTickMs"));
    });

    asio::signal_set signals(io, SIGINT, SIGTERM);
    signals.async_wait([&](auto, int) {
        api.acceptor.close();
        console.acceptor.close();
        admin.beginRelayShutdown();
        gateway.beginShutdown();
    });
    asio::steady_timer timer(io);
    std::function<void()> pulse = [&] {
        admin.post([&] { admin.pulse(); });
        timer.expires_after(tick);
        timer.async_wait([&](auto error) {
            if (!error)
                pulse();
        });
    };
    record({{"area", "system"}, {"event", "started"}});
    pulse();
    std::cout << "AnyDrip " << options.listen << ":" << options.port << " -> " << options.router
              << options.prefix << " | http://" << adminAddress << ":" << options.admin << "/"
              << std::endl;
    io.run();
    stopping = true;
    lifetime.close();
    record({{"area", "system"}, {"event", "stopped"}});
}
} // namespace
} // namespace anydrip

int main(int argc, char **argv) {
    try {
        const auto arguments = anydrip::parseArguments(argc, argv);
        if (arguments.help)
            std::cout << anydrip::usage << std::endl;
        else
            anydrip::serve(arguments);
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
