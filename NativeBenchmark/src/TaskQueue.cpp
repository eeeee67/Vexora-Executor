#include "TaskQueue.hpp"

namespace nativebenchmark {

TaskQueue::TaskQueue(int workers) {
    for (int i = 0; i < workers; ++i)
        workers_.emplace_back([this]() { WorkerLoop(); });
}

TaskQueue::~TaskQueue() {
    // Graceful shutdown: stop accepting new work, then drain and join.
    {
        std::lock_guard<std::mutex> guard(mutex_);
        shutdown_ = true;
    }
    cv_.notify_all();
    for (auto& worker : workers_)
        if (worker.joinable()) worker.join();
}

void TaskQueue::Enqueue(std::function<void()> task) {
    std::lock_guard<std::mutex> guard(mutex_);
    tasks_.push(task);
    cv_.notify_one();
}

int TaskQueue::PendingCount() const {
    std::lock_guard<std::mutex> guard(mutex_);
    return static_cast<int>(tasks_.size());
}

bool TaskQueue::WaitForCompletion(int timeoutMs) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (PendingCount() == 0 && activeWorkers_.load() == 0) return true;
        // Wait for a notification or timeout.
        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait_for(lock, std::chrono::milliseconds(100));
    }
    return PendingCount() == 0 && activeWorkers_.load() == 0;
}

bool TaskQueue::IsAllIdle() const {
    return PendingCount() == 0 && activeWorkers_.load() == 0;
}

void TaskQueue::WorkerLoop() {
    while (true) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this]() { return shutdown_ || !tasks_.empty(); });
            if (shutdown_ && tasks_.empty()) return;
            task = tasks_.front();
            tasks_.pop();
        }
        activeWorkers_.fetch_add(1);
        try { task(); } catch (...) {} // graceful: swallow worker exceptions so the queue keeps running
        activeWorkers_.fetch_sub(1);
        cv_.notify_all();
    }
}

} // namespace nativebenchmark