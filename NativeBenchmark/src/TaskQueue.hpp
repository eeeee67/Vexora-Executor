#pragma once

#include <functional>
#include <queue>
#include <vector>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>

namespace nativebenchmark {

/// Asynchronous task queue with worker threads. RAII for mutex guards and thread handles.
class TaskQueue {
public:
    explicit TaskQueue(int workers = 2);
    ~TaskQueue(); // graceful shutdown: stop accepting work, drain remaining tasks, join workers

    void Enqueue(std::function<void()> task);
    bool WaitForCompletion(int timeoutMs = 5000); // true if queue is empty and all workers are done
    int PendingCount() const;

private:
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::queue<std::function<void()>> tasks_;
    std::vector<std::thread> workers_;
    bool shutdown_ = false;
    std::atomic<int> activeWorkers_{0};

    void WorkerLoop();
    bool IsAllIdle() const;
};

} // namespace nativebenchmark