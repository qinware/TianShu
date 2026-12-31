module;

#include <tianshu/tasks/contract.hpp>

export module TianShu.Tasks.Contract;

export namespace TianShu::Tasks {
using TianShu::Tasks::SubmitErrc;
using TianShu::Tasks::SubmitError;
using TianShu::Tasks::TaskStatus;
using TianShu::Tasks::Executor;
using TianShu::Tasks::TrackedExecutor;
using TianShu::Tasks::remaining_until;
using TianShu::Tasks::ClaimError;
using TianShu::Tasks::ResultChannel;
}
