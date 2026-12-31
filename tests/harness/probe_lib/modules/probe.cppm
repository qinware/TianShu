module;

#include <tianshu_probe/probe.hpp>

export module TianShuProbe;

export namespace TianShuProbe {
using TianShuProbe::ProbeErrc;
using TianShuProbe::ProbeValue;
using TianShuProbe::probeTypeIdentityAddress;
using TianShuProbe::makeProbeValue;
using TianShuProbe::ProbeProvider;
using TianShuProbe::invokeProvider;
}
