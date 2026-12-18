#ifndef MAILBOX_H
#define MAILBOX_H

#include <QMutex>
#include <QWaitCondition>
#include <optional>
#include <chrono>

template<typename T>
class LatestOnlyMailbox {
public:
    void put(T item) {
        QMutexLocker lock(&m_mutex);
        m_item = std::move(item);
        m_hasItem = true;
        m_cond.wakeOne();
    }

    // Blocks until an item is available or timeout expires.
    // Returns a default-constructed T on timeout.
    T get(std::chrono::milliseconds timeout = (std::chrono::milliseconds::max)()) {
        QMutexLocker lock(&m_mutex);

        if (!m_hasItem) {
            if (timeout == (std::chrono::milliseconds::max)()) {
                while (!m_hasItem)
                    m_cond.wait(&m_mutex);
            }
            else {
                if (!m_cond.wait(&m_mutex, static_cast<unsigned long>(timeout.count())) && !m_hasItem)
                    return T{};
            }
        }

        T item = std::move(*m_item);
        m_hasItem = false;
        return item;
    }

private:
    QMutex m_mutex;
    QWaitCondition m_cond;
    std::optional<T> m_item;
    bool m_hasItem = false;
};

#endif // MAILBOX_H