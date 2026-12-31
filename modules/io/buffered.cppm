module;

#include <tianshu/io/buffered.hpp>

export module TianShu.IO.Buffered;

// Re-export minimal IO.Reader protocol types required by BufferedReader's public signature.
export namespace TianShu::IO {
using TianShu::IO::ReadResult;
using TianShu::IO::ReadErrc;
using TianShu::IO::ReadError;
using TianShu::IO::Reader;
using TianShu::IO::BufferGuard;
using TianShu::IO::BufferedReader;
}
