// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QThreadPool>
#include <atomic>
#include <future>
#include <vector>

// Shared by local file workers, separate from the tasks waiting for their results.
inline QThreadPool& fileOperationPool()
{
    static QThreadPool pool;
    return pool;
}

// Only pool threads perform I/O, even when several imports wait concurrently.
template <typename T, typename Function>
void processFiles(QList<T>& items, Function process)
{
    auto& pool = fileOperationPool();
    const int workers = static_cast<int>(std::min<qsizetype>(pool.maxThreadCount(), items.size()));
    auto* data = items.data();
    const auto count = items.size();
    std::atomic<qsizetype> next{0};
    std::vector<std::future<void>> futures;
    for (int i = 0; i < workers; ++i) {
        std::packaged_task<void()> work([&] {
            for (;;) {
                const auto index = next.fetch_add(1);
                if (index >= count) return;
                process(data[index]);
            }
        });
        futures.push_back(work.get_future());
        pool.start(std::move(work));
    }
    for (auto& future : futures) future.wait();
    for (auto& future : futures) future.get();
}
