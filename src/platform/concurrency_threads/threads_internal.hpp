#ifndef TIANSHU_INTERNAL_CONCURRENCY_THREADS_HPP
#define TIANSHU_INTERNAL_CONCURRENCY_THREADS_HPP

#include <tianshu/concurrency/threads.hpp>

namespace TianShu::Concurrency::detail {

struct ThreadsTestAccess
{
    static ThreadAffinityResult setCurrentAffinityWithReadbackFailure(
        std::span<const CpuTarget> cpus) noexcept;
};

} // namespace TianShu::Concurrency::detail

#endif
