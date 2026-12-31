module;

#include <tianshu/io/files.hpp>

export module TianShu.IO.Files;

export namespace TianShu::IO {
using TianShu::IO::FileAccessMode;
using TianShu::IO::FileCreationMode;
using TianShu::IO::FileLinkPolicy;
using TianShu::IO::FileOpenOptions;
using TianShu::IO::FileErrc;
using TianShu::IO::FileError;
using TianShu::IO::FileReadResult;
using TianShu::IO::FileWriteResult;
using TianShu::IO::FileWriteError;
using TianShu::IO::HandleDisposition;
using TianShu::IO::FileCloseResult;
using TianShu::IO::FileIdentity;
using TianShu::IO::FileVersionEvidence;
using TianShu::IO::File;
}
