#include "anydrip/gateway/gateway.hpp"
#include "anydrip/core/settings.hpp"
#include "input/relay.hpp"
#include "output/relay.hpp"
#include "series.hpp"

namespace anydrip {
namespace {
// Request correlation header sent to 9Router. A protocol name of this application, not a tunable.
constexpr const char *traceHeader = "x-anydrip-trace"; // header() lookups take lowercase keys
constexpr std::size_t traceLimit = 64;

bool traceValue(const std::string &value) {
    return !value.empty() && value.size() <= traceLimit &&
           std::all_of(value.begin(), value.end(),
                       [](unsigned char c) { return std::isalnum(c) || c == '-' || c == '_'; });
}
} // namespace

struct Gateway::State {
    asio::io_context &io;
    BufferBudget budget;
    std::shared_ptr<FlushTracker> flush = std::make_shared<FlushTracker>();
    StepSample step;
    InputRelay input;
    OutputRelay output;
    std::function<int()> usable;
    int stepSec = 0;
    Series series;
    const Tick startedAt = epoch(), started = now();
    bool stopping = false, outputOpen = true;

    State(asio::io_context &context, GatewayEndpoint endpoint, const Settings &settings, GatewayHooks hooks)
        : io(context), budget{0, memory(settings)},
          input({context, std::move(endpoint.router), std::move(endpoint.prefix), traceHeader, budget, flush,
                 hooks.event, hooks.span, step},
                InputConfig::from(settings)),
          output({context, endpoint.connections, budget, flush, hooks.event, hooks.span, step},
                 OutputConfig::from(settings)),
          stepSec(settings.integer("system.seriesStepSec")),
          series(context, stepSec, settings.integer("system.seriesPoints"), [this] { return point(); }) {}

    static Tick memory(const Settings &settings) {
        return Tick(settings.integer("input.memoryMiB")) * 1024 * 1024;
    }

    J point() {
        const auto sample = std::exchange(step, {});
        const auto latency = sample.latency.json();
        const auto ttfb = sample.ttfb.json();
        const auto deadtime = sample.deadtime.json();
        return {{"t", epoch()}, {"inRps", double(sample.inbound) / stepSec},
                {"outRps", double(sample.outbound) / stepSec}, {"active", input.active()},
                {"queued", input.queued()}, {"peakActive", sample.peakActive},
                {"peakQueued", sample.peakQueued}, {"errors", sample.errors},
                {"p95Ms", latency["p95Ms"]}, {"ttfbP95Ms", ttfb["p95Ms"]},
                {"deadtimeP95Ms", deadtime["p95Ms"]}, {"failovers", sample.failovers},
                {"switches", sample.switches}, {"breakerTrips", sample.breakerTrips},
                {"retried", sample.retried},
                {"usable", usable ? J(usable()) : J(nullptr)}};
    }

    void checkIdle() {
        // The output side stays open while the input side still has work: what is queued there still has
        // to reach 9Router, and 9Router calls back into the output relay. Draining the output first would
        // refuse exactly those calls.
        if (stopping && outputOpen && input.idle()) {
            outputOpen = false;
            output.beginShutdown();
        }
        if (stopping && !outputOpen && input.idle() && output.idle() && !flush->pending()) {
            series.stop();
            io.stop();
        }
    }

    Correlation correlate(const Client &client, const std::vector<std::string> &models) const {
        const auto given = header(client.headers, traceHeader);
        if (traceValue(given))
            return {given, false};
        const auto candidates = input.runningFor(models);
        if (candidates.size() == 1)
            return {candidates.front(), true};
        return {};
    }
};

Gateway::Gateway(asio::io_context &io, GatewayEndpoint endpoint, std::shared_ptr<const Settings> settings,
                 GatewayHooks hooks)
    : state(std::make_unique<State>(io, std::move(endpoint), *settings, std::move(hooks))) {
    state->flush->changed = [raw = state.get()] { raw->checkIdle(); };
}

Gateway::~Gateway() { state->flush->changed = {}; }

void Gateway::submit(Peer client) { state->input.submit(std::move(client)); }
void Gateway::pause() { state->input.pause(); }
void Gateway::resume(bool drain) { state->input.resume(drain); }
bool Gateway::cancel(const std::string &id) { return state->input.cancel(id); }

Correlation Gateway::forward(Peer client, OutputTarget target, OutputDone done) {
    const auto correlation = state->correlate(*client, target.inputModels);
    state->output.forward(std::move(client), std::move(target), correlation, std::move(done));
    return correlation;
}

void Gateway::reject(Peer client, const OutputTarget &target, const std::string &reason, int status, Tick retryMs,
                     OutputDone done) {
    const auto correlation = state->correlate(*client, target.inputModels);
    state->output.reject(std::move(client), target, reason, status, retryMs, correlation, std::move(done));
}

void Gateway::route(const std::string &requestId, const std::string &proxy) {
    state->output.route(requestId, proxy);
}

void Gateway::configure(std::shared_ptr<const Settings> settings) {
    state->budget.limit = State::memory(*settings);
    state->input.configure(InputConfig::from(*settings));
    state->output.configure(OutputConfig::from(*settings));
    state->stepSec = settings->integer("system.seriesStepSec");
    state->series.configure(state->stepSec, settings->integer("system.seriesPoints"));
}

void Gateway::beginShutdown() {
    state->stopping = true;
    state->input.beginShutdown();
    // The output relay keeps accepting bridge calls until the input relay is empty; see checkIdle.
    asio::post(state->io, [this] { state->checkIdle(); });
}

void Gateway::setUsableProbe(std::function<int()> probe) { state->usable = std::move(probe); }

J Gateway::stats() {
    const Tick t = now();
    return {{"at", epoch()}, {"startedAt", state->startedAt}, {"uptimeMs", std::max<Tick>(0, t - state->started)},
            {"input", state->input.input(t)}, {"router", state->input.router(t)},
            {"output", {{"http", state->output.stats(t)}}}, {"series", state->series.json()}};
}
} // namespace anydrip
