#pragma once
#include "anydrip/storage/database.hpp"
#include "anydrip/integrations/router.hpp"
#include "anydrip/proxy/endpoint.hpp"
#include <asio.hpp>

namespace anydrip {
class Pool {
    Database &db;
    Options opt;
    J cfg, rows, sources;
    asio::thread_pool control{1}, collectors{6}, checks{24}, syncer{1}, watcher{1};
    std::set<std::string> inspecting, fetching;
    std::map<std::string, Tick> next;
    bool scanning = false, hold = false, syncing = false, monitoring = false, collecting = false;
    int pending = 0;
    std::deque<Tick> scanned;
    std::string pressure = "manual";
    J remote;
    std::deque<std::size_t> lastLines;
    bool baseline = false;

  public:
    J summary();
    void command(const J &q, Done done);
    void configure(const J &settings);
    void pulse();
    Pool(Database &store, Options options);
    void join();
    void post(std::function<void()> f);
    void log(std::string area, std::string event, J meta = J::object());

  private:
    void persist(std::string url);
    void saveScan();
    bool allowed(std::string url);
    bool fresh(J &r);
    bool authorized(J &r);
    J candidates();
    int ingest(const std::string &input, std::string name, std::string scheme, bool local = false);
    void collect();
    void result(std::string url, std::string rev, Result res);
    void check();
    void sync(bool apply, Done done);
    void monitor();
};

} // namespace anydrip
