#include "context.hpp"
#include "anydrip/storage/settings_store.hpp"

namespace anydrip {
namespace {
constexpr std::size_t secretBytes = 32; // 256-bit credential of the loopback relay

std::string relayCredential(Database &db) {
    constexpr std::string_view hex = "0123456789abcdef";
    auto stored = str(db.get("proxyRelayCredential"), "value");
    if (stored.size() == 2 * secretBytes && stored.find_first_not_of(hex) == std::string::npos)
        return stored;
    std::random_device random; // platform entropy, never an expanded PRNG seed
    std::uniform_int_distribution<int> byte(0, 255);
    stored.clear();
    for (std::size_t i = 0; i < secretBytes; ++i) {
        const int value = byte(random);
        stored += hex[value >> 4];
        stored += hex[value & 15];
    }
    db.put("proxyRelayCredential", {{"value", stored}});
    return stored;
}
} // namespace

ControlContext::ControlContext(Database &store, Options options, asio::io_context &context, Gateway &relayed,
                               SettingsPtr initial)
    : db(store), opt(std::move(options)), io(context), gateway(relayed), settings(std::move(initial)),
      relaySecret(relayCredential(store)) {
    candidatesPerRequest = settings->integer("output.candidatesPerRequest");
    providerCallTimeoutSec = settings->integer("router.providerCallTimeoutSec");
    probeTimeoutSec = settings->integer("fleet.probeTimeoutSec");
    auto poster = [this](std::function<void()> job) { post(std::move(job)); };
    auto logger = [this](std::string area, std::string event, J meta) { log(area, event, std::move(meta)); };
    supply = std::make_unique<Supply>(db, opt.sources, SupplyHooks{poster, logger, [this] {
        if (reconciler)
            reconciler->trigger();
    }});
    supply->configure(SupplyConfig::from(*settings, opt.probe));
    reconciler = std::make_unique<Reconciler>(db, *supply, "http://127.0.0.1:" + std::to_string(opt.admin) + "/bridge",
                                              ReconcilerHooks{poster, logger,
                                                              [this](std::string fleet, std::string member,
                                                                     std::string header, std::string kind,
                                                                     std::string model) {
                                                                  probeMember(*this, std::move(fleet), std::move(member),
                                                                              std::move(header), std::move(kind),
                                                                              std::move(model));
                                                              },
                                                              [this](std::function<void(bool)> done) {
                                                                  checkAddress(*this, std::move(done));
                                                              }});
    reconciler->configure(ReconcilerConfig::from(*settings, opt.router));
    watch = std::make_unique<RouterWatch>(opt.router, views, *supply, poster);
    watch->configure(*settings);
    migrateProfiles(*this);
}

void ControlContext::post(std::function<void()> job) {
    asio::post(control, [this, job = std::move(job), flag = alive] {
        if (!*flag)
            return;
        try {
            job();
        } catch (const std::exception &error) {
            std::cerr << "Background operation failed: " << error.what() << '\n';
        }
    });
}

void ControlContext::log(const std::string &area, const std::string &event, J meta) {
    meta["area"] = area;
    meta["event"] = event;
    if (!meta.contains("level"))
        meta["level"] = "info";
    db.event(std::move(meta));
}

void ControlContext::applySettings(SettingsPtr next) {
    saveSettings(db, *next);
    settings = next; // the control thread owns it; the IO thread only reads it from a control job
    candidatesPerRequest = next->integer("output.candidatesPerRequest");
    providerCallTimeoutSec = next->integer("router.providerCallTimeoutSec");
    probeTimeoutSec = next->integer("fleet.probeTimeoutSec");
    supply->configure(SupplyConfig::from(*next, opt.probe));
    reconciler->configure(ReconcilerConfig::from(*next, opt.router));
    watch->configure(*next);
    asio::post(io, [this, next, flag = alive] {
        if (!*flag)
            return;
        gateway.configure(next);
        if (!relayStopped)
            relay->configure(next);
        if (settingsListener)
            settingsListener(next);
    });
}

Admin::Admin(Database &db, Options options, asio::io_context &io, Gateway &gateway, SettingsPtr settings)
    : context(std::make_unique<ControlContext>(db, std::move(options), io, gateway, settings)) {
    auto *c = context.get();
    ProxyRelay::Hooks hooks;
    hooks.event = [c, flag = c->alive](J event) {
        if (*flag && !c->relayStopped)
            relayEvent(*c, std::move(event));
    };
    hooks.span = [c, flag = c->alive](J span) {
        if (!*flag)
            return;
        span["area"] = "trace";
        span["level"] = str(span, "status") == "error" ? "error" : "info";
        // Never write the database on the IO thread: a busy or full disk throws.
        c->post([c, span = std::move(span)] { c->db.event(span); });
    };
    c->relay = std::make_unique<ProxyRelay>(
        io, c->opt.maxConnections, settings,
        [c, flag = c->alive](std::string authorization, std::string authority, LeaseReady ready) {
            if (!*flag || c->relayStopped) {
                RouteLease refused;
                refused.denied = "shutdown";
                ready(std::move(refused));
                return;
            }
            resolveRoute(*c, std::move(authorization), std::move(authority), std::move(ready));
        },
        std::move(hooks));
    gateway.setUsableProbe([usable = c->usableProxies] { return usable->load(); });
}

Admin::~Admin() {
    stopRelay();
    join();
}

void Admin::onSettings(std::function<void(SettingsPtr)> listener) {
    context->settingsListener = std::move(listener);
}

void Admin::post(std::function<void()> job) { context->post(std::move(job)); }

void Admin::pulse() {
    if (stopping)
        return;
    auto &c = *context;
    c.supply->pulse();
    c.reconciler->pulse();
    c.watch->pulse();
    c.usableProxies->store(c.supply->usableCount());
    const auto at = now();
    std::erase_if(c.leases, [&](const auto &lease) { return lease.second.expires <= at; });
    c.db.flush(); // buffered events reach the file even when no new event arrives
}

void Admin::tunnel(Peer client, std::string tail) {
    asio::error_code ec;
    const auto remote = client->socket.remote_endpoint(ec);
    // A browser Origin is never a proxy credential; reject before resolution or dialing.
    if (context->relayStopped || ec || !remote.address().is_loopback() ||
        !header(client->headers, "origin").empty()) {
        client->fail(403, "unauthorized");
        return;
    }
    context->relay->serve(std::move(client), std::move(tail));
}

void Admin::beginRelayShutdown() {
    if (context->relay)
        context->relay->beginShutdown();
}

void Admin::stopRelay() {
    if (context->relayStopped)
        return;
    context->relayStopped = true;
    if (context->relay)
        context->relay->stop();
}

void Admin::join() {
    auto &c = *context;
    if (!c.alive->exchange(false))
        return;
    c.views.stop();
    c.views.join();
    c.probes.stop();
    c.probes.join();
    c.control.join();
    c.reconciler->stop();
    c.supply->stop();
}
} // namespace anydrip
