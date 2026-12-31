module;

#include <tianshu/handles.hpp>

export module TianShu.Handles;

export namespace TianShu::Resources {
using TianShu::Resources::Lease;
}

export namespace TianShu {
using TianShu::HandleError;
using TianShu::Handle;
using TianShu::AcquiredHandle;
using TianShu::HandleTable;
}
