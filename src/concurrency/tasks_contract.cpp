#include <tianshu/tasks/contract.hpp>

namespace TianShu::Tasks {

std::chrono::steady_clock::duration remaining_until(
    std::chrono::steady_clock::time_point now,
    std::chrono::steady_clock::time_point deadline) noexcept
{
    if (now >= deadline) {
        return std::chrono::steady_clock::duration::zero();
    }
    return deadline - now;
}

} // namespace TianShu::Tasks
