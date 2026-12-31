module;

#include <tianshu/io/file_staging.hpp>

export module TianShu.IO.FileStaging;

// A09: re-export original WriteError, StagingState, and CommitReceipt declarations needed
// for minimal standalone consumption of IO.FileStaging without exposing File or FilePublication.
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
using TianShu::IO::FileStagingPolicy;
using TianShu::IO::FileStagingCreateErrc;
using TianShu::IO::FileStagingWriter;
using TianShu::IO::FileStaging;
}
