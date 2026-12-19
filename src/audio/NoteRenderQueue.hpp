// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "audio/Resampler.hpp"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <future>
#include <list>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace utau::audio::detail {

using NoteAudio = std::shared_ptr<const std::vector<float>>;

/// A hit only keeps the rendered samples alive. Reloading the same path with a
/// different recording invalidates it even if the OTO parameters did not change.
class NoteCache {
public:
    void clear();
    void setLimit(size_t bytes);
    size_t bytes() const;
    NoteAudio find(const std::string& key, const ResampleRequest& req);
    void store(const std::string& key, const ResampleRequest& req, const NoteAudio& audio);

private:
    struct Entry {
        std::weak_ptr<const core::WavData> wav;
        NoteAudio audio;
        std::list<std::string>::iterator position;
        size_t bytes;
    };
    void trim();
    mutable std::mutex m_mutex;
    size_t m_bytes = 0;
    size_t m_limit = 128 * 1024 * 1024;
    std::list<std::string> m_order;
    std::unordered_map<std::string, Entry> m_entries;
};

/// Per-track lookahead. Only cache misses go to workers. Identical requests in
/// the window share one job and each is consumed in score order.
class NoteRenderQueue {
public:
    NoteRenderQueue(const IResampler& engine, NoteCache& cache, size_t count,
                    const std::atomic<bool>* cancel);
    ~NoteRenderQueue();
    size_t window() const { return m_limit > 1 ? 2 * m_limit : 1; }
    void prepare(size_t index, ResampleRequest req, double margin);
    struct Result {
        std::shared_ptr<const ResampleRequest> req;
        NoteAudio audio;
    };
    Result take(size_t index, double margin);
    NoteAudio render(const ResampleRequest& req);

private:
    struct Job {
        std::shared_ptr<const ResampleRequest> req;
        std::string key;
        NoteAudio audio;
        std::future<NoteAudio> future;
    };
    struct Slot {
        size_t index;
        double margin;
        std::shared_ptr<Job> job;
    };
    void worker();
    NoteAudio synthesize(const ResampleRequest& req) const;

    const IResampler& m_engine;
    NoteCache& m_cache;
    const size_t m_limit;
    const std::atomic<bool>* m_cancel;
    std::deque<Slot> m_pending;
    std::mutex m_mutex;
    std::condition_variable m_ready;
    bool m_stop = false;
    std::deque<std::packaged_task<NoteAudio()>> m_tasks;
    std::vector<std::thread> m_workers;
};

} // namespace utau::audio::detail
