module;

#include <tianshu/tasks/scope.hpp>

export module TianShu.Tasks.Scope;

// Re-export minimal Tasks.Contract protocol types required by Scope::submit.
export namespace TianShu::Tasks {
using TianShu::Tasks::SubmitErrc;
using TianShu::Tasks::SubmitError;
using TianShu::Tasks::TaskStatus;
using TianShu::Tasks::Executor;
using TianShu::Tasks::TrackedExecutor;
using TianShu::Tasks::ScopeState;
using TianShu::Tasks::DrainStatus;
using TianShu::Tasks::DrainResult;
using TianShu::Tasks::TrackedStopRegistration;
using TianShu::Tasks::ScopeWaitHandle;
using TianShu::Tasks::Scope;
}
