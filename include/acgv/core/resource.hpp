#pragma once

#include <type_traits>
#include <utility>

namespace acgv {

// A small C++20 scope guard for failure paths. Owned library objects themselves
// use unique_ptr with the library-specific deleter at the module boundary.
template<class Action>
class ScopeExit {
    static_assert(std::is_nothrow_invocable_v<Action&>, "Cleanup must not throw.");
    static_assert(std::is_nothrow_move_constructible_v<Action>, "Cleanup must move without throwing.");

public:
    explicit ScopeExit(Action action) noexcept : action_(std::move(action)) {}
    ScopeExit(const ScopeExit&) = delete;
    ScopeExit& operator=(const ScopeExit&) = delete;
    ScopeExit& operator=(ScopeExit&&) = delete;
    ScopeExit(ScopeExit&& other) noexcept
        : action_(std::move(other.action_)), active_(std::exchange(other.active_, false)) {}
    ~ScopeExit() noexcept {
        if (active_) {
            action_();
        }
    }
    void release() noexcept { active_ = false; }

private:
    Action action_;
    bool active_{true};
};

} // namespace acgv
