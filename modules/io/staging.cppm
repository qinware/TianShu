module;

#include <tianshu/io/staging.hpp>

export module TianShu.IO.Staging;

// Re-export minimal IO.Writer protocol types referenced by StagingFailure and Staging concept.
export namespace TianShu::IO {
using TianShu::IO::WritePhase;
using TianShu::IO::WriteErrc;
using TianShu::IO::WriteError;
using TianShu::IO::Writer;
using TianShu::IO::StagingState;
using TianShu::IO::StagingFailureReason;
using TianShu::IO::StagingFailure;
using TianShu::IO::DurabilityStatus;
using TianShu::IO::CleanupStatus;
using TianShu::IO::CommitReceipt;
using TianShu::IO::Staging;
}
