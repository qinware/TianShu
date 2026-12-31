module;

#include <tianshu/process.hpp>

export module TianShu.Process;

export namespace TianShu::System {
using TianShu::System::ProcessEnvPolicy;
using TianShu::System::ProcessCwdPolicy;
using TianShu::System::InheritMode;
using TianShu::System::InheritSlotSpec;
using TianShu::System::ProcessStartErrc;
using TianShu::System::ProcessStartError;
using TianShu::System::ParentInitStatus;
using TianShu::System::InheritEndpointOutcome;
using TianShu::System::ProcessExitKind;
using TianShu::System::ProcessExitStatus;
using TianShu::System::ProcessWaitErrc;
using TianShu::System::ProcessWaitError;
using TianShu::System::TakeoverStatus;
using TianShu::System::ProcessStartOptions;
using TianShu::System::Process;
}
