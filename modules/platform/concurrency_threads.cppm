module;

#include <tianshu/concurrency/threads.hpp>

export module TianShu.Concurrency.Threads;

export namespace TianShu::Concurrency {
using TianShu::Concurrency::CpuTarget;
using TianShu::Concurrency::ThreadOpErrc;
using TianShu::Concurrency::NameLengthUnit;
using TianShu::Concurrency::ThreadNameOptions;
using TianShu::Concurrency::ThreadNameResult;
using TianShu::Concurrency::AffinityReadbackStatus;
using TianShu::Concurrency::ThreadAffinityResult;
using TianShu::Concurrency::set_current_thread_name;
using TianShu::Concurrency::get_current_thread_name;
using TianShu::Concurrency::set_current_thread_affinity;
using TianShu::Concurrency::get_current_thread_affinity;
using TianShu::Concurrency::set_thread_name;
using TianShu::Concurrency::get_thread_name;
using TianShu::Concurrency::set_thread_affinity;
using TianShu::Concurrency::get_thread_affinity;
}
