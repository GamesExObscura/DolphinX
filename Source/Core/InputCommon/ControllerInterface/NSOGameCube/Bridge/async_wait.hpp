#pragma once
#include <winrt/Windows.Foundation.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <stdexcept>

// C++/WinRT wait_for installs a Completed delegate on each call. Repeating it
// after a short timeout can fail with E_ILLEGAL_DELEGATE_ASSIGNMENT. Register
// exactly once and keep the callback's state alive even if cancellation returns
// before Windows finishes an outstanding Bluetooth operation.
template<class T> auto wait_result(T op,const std::atomic_bool* stop=nullptr,
                                  std::chrono::milliseconds timeout=std::chrono::seconds(8)) {
    struct Completion { std::mutex mutex; std::condition_variable changed; bool done=false; };
    auto state=std::make_shared<Completion>();
    op.Completed([state](auto const&,auto const&) noexcept {
        { std::lock_guard lock(state->mutex); state->done=true; }
        state->changed.notify_all();
    });
    const auto end=std::chrono::steady_clock::now()+timeout;
    std::unique_lock lock(state->mutex);
    while(!state->done) {
        if(stop&&stop->load()) {
            lock.unlock(); op.Cancel(); throw std::runtime_error("Bluetooth operation cancelled.");
        }
        const auto now=std::chrono::steady_clock::now();
        if(now>=end) {
            lock.unlock(); op.Cancel(); throw std::runtime_error("Bluetooth operation timed out.");
        }
        state->changed.wait_until(lock,std::min(end,now+std::chrono::milliseconds(50)));
    }
    lock.unlock();
    return op.GetResults();
}
