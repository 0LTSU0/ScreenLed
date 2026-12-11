#pragma once
// Delete this file if your project already has LatestOnlyMailbox. The worker
// only calls publish(T&&); adapt that one call in audio_worker.cpp if your
// mailbox names it differently.

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <utility>

template <typename T>
class LatestOnlyMailbox {
public:
    // Producer side: overwrites whatever has not been consumed yet.
    void publish(T value)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_value = std::move(value);
        }
        m_cv.notify_one();
    }

    // Consumer side, non-blocking. Returns false if nothing new arrived.
    bool tryTake(T& out)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_value) return false;
        out = std::move(*m_value);
        m_value.reset();
        return true;
    }

    // Consumer side, blocking with timeout.
    bool waitTake(T& out, std::chrono::milliseconds timeout)
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        if (!m_cv.wait_for(lock, timeout, [this] { return m_value.has_value(); }))
            return false;
        out = std::move(*m_value);
        m_value.reset();
        return true;
    }

private:
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::optional<T> m_value;
};
