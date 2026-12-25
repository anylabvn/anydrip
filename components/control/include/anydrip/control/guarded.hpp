#pragma once
#include <asio.hpp>
#include <exception>
#include <utility>

namespace anydrip {
// Posts a job to a worker pool. An exception there would terminate the process, so it
// is turned into a call to `failed` instead.
template <class Job, class Failed> void postGuarded(asio::thread_pool &pool, Job job, Failed failed) {
    asio::post(pool, [job = std::move(job), failed = std::move(failed)]() mutable {
        try {
            job();
        } catch (...) {
            failed();
        }
    });
}
} // namespace anydrip
