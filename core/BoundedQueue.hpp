#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <optional>
#include <utility>

// 队满时生产者不等待。关闭后拒绝写入，消费者仍可排空已有数据。
template<class T, std::size_t Capacity>
class BoundedQueue
{
    static_assert(Capacity > 0, "Queue capacity must be positive");

public:
    static constexpr std::size_t capacity = Capacity;
    enum class Full { Reject, ReplaceOldest };

    bool push(T&& item, Full policy = Full::ReplaceOldest, bool* replaced = nullptr)
    {
        {
            std::lock_guard lock(mutex);
            if (replaced) *replaced = false;
            if (closed)
                return false;
            if (items.size() == capacity)
            {
                if (policy == Full::Reject)
                    return false;
                items.pop_front();
                if (replaced) *replaced = true;
            }
            items.push_back(std::move(item));
        }
        ready.notify_one();
        return true;
    }

    std::optional<T> pop()
    {
        std::unique_lock lock(mutex);
        ready.wait(lock, [this] { return closed || !items.empty(); });
        if (items.empty())
            return std::nullopt;
        T item = std::move(items.front());
        items.pop_front();
        return item;
    }

    void close()
    {
        {
            std::lock_guard lock(mutex);
            closed = true;
        }
        ready.notify_all();
    }

    std::size_t size() const
    {
        std::lock_guard lock(mutex);
        return items.size();
    }

    bool empty() const { return size() == 0; }

private:
    mutable std::mutex mutex;
    std::condition_variable ready;
    std::deque<T> items;
    bool closed = false;
};
