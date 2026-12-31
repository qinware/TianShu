module;

#include <tianshu/io/file_reader.hpp>

export module TianShu.IO.FileReader;

// Re-export minimal IO.Reader result types returned by FileReader::readAt (A08: NEVER File/FileIdentity).
export namespace TianShu::IO {
using TianShu::IO::ReadResult;
using TianShu::IO::ReadErrc;
using TianShu::IO::ReadError;
using TianShu::IO::Reader;
using TianShu::IO::FileReaderOpenErrc;
using TianShu::IO::FileReaderOpenError;
using TianShu::IO::FileReaderOptions;
using TianShu::IO::FileReader;
}
