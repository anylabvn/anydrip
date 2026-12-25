#pragma once
#include "anydrip/core/options.hpp"
#include "anydrip/gateway/gateway.hpp"
#include "anydrip/storage/database.hpp"

namespace anydrip {
struct ControlContext;

// Local control plane: admin API, bridge, proxy supply and fleet reconciler.
class Admin {
  public:
    Admin(Database &db, Options options, asio::io_context &io, Gateway &gateway, SettingsPtr settings);
    ~Admin();
    Admin(const Admin &) = delete;
    Admin &operator=(const Admin &) = delete;

    // Runs on the IO thread after the operator changes settings; set before io.run().
    void onSettings(std::function<void(SettingsPtr)> listener);

    void pulse();                          // on the control thread, via post()
    void post(std::function<void()> job);  // to the control thread
    void serve(Peer client);               // IO thread
    void tunnel(Peer client, std::string tail);
    void beginRelayShutdown();
    void stopRelay();
    void join();

  private:
    std::unique_ptr<ControlContext> context;
};
} // namespace anydrip
