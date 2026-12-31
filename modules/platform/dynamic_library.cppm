module;

#include <tianshu/dynamic_library.hpp>

export module TianShu.DynamicLibrary;

export namespace TianShu::System {
using TianShu::System::CompleteFunctionSignature;
using TianShu::System::DynamicLibraryErrc;
using TianShu::System::DynamicLibraryError;
using TianShu::System::LibraryVisibility;
using TianShu::System::DynamicLibraryOpenOptions;
using TianShu::System::UnloadPendingReport;
using TianShu::System::LibraryUnloadDisposition;
using TianShu::System::DynamicLibraryUnloadResult;
using TianShu::System::LibraryLoadGuard;
using TianShu::System::LibrarySymbol;
using TianShu::System::DynamicLibrary;
}
