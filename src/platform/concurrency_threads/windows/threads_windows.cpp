#include "threads_internal.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace TianShu::Concurrency {

namespace {

// Windows UNICODE_STRING thread description limit (excluding NUL):
// RtlInitUnicodeStringEx caps MaximumLength at 0xFFFE bytes (32767 WCHARs incl. NUL -> 32766 chars).
constexpr std::size_t kWinMaxThreadNameUtf16Units = 32766;
constexpr std::uint32_t kWinCpuDomain = 0;

bool utf8ToUtf16Strict(std::string_view input, std::wstring& out) noexcept
{
    out.clear();
    if (input.empty()) {
        return true;
    }
    if (input.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return false;
    }
    const int needed = ::MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, input.data(), static_cast<int>(input.size()), nullptr, 0);
    if (needed <= 0) {
        return false;
    }
    try {
        out.resize(static_cast<std::size_t>(needed));
    } catch (...) {
        return false;
    }
    const int written = ::MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, input.data(), static_cast<int>(input.size()), out.data(), needed);
    return written == needed;
}

bool utf16ToUtf8(std::wstring_view input, std::string& out) noexcept
{
    out.clear();
    if (input.empty()) {
        return true;
    }
    if (input.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return false;
    }
    const int needed = ::WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, input.data(), static_cast<int>(input.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return false;
    }
    try {
        out.resize(static_cast<std::size_t>(needed));
    } catch (...) {
        return false;
    }
    const int written = ::WideCharToMultiByte(
        CP_UTF8,
        WC_ERR_INVALID_CHARS,
        input.data(),
        static_cast<int>(input.size()),
        out.data(),
        needed,
        nullptr,
        nullptr);
    return written == needed;
}

std::size_t truncateUtf16Boundary(std::wstring_view input, std::size_t maxUnits) noexcept
{
    if (input.size() <= maxUnits) {
        return input.size();
    }
    std::size_t len = maxUnits;
    // Never leave an unpaired high surrogate (0xD800..0xDBFF) at the end!
    if (len > 0) {
        const std::uint16_t last = static_cast<std::uint16_t>(input[len - 1]);
        if (last >= 0xD800U && last <= 0xDBFFU) {
            --len;
        }
    }
    return len;
}

ThreadNameResult setNameImpl(
    HANDLE handle, std::string_view name, ThreadNameOptions options) noexcept
{
    if (name.find('\0') != std::string_view::npos) {
        return ThreadNameResult(
            ThreadOpErrc::InvalidArgument,
            NameLengthUnit::Utf16CodeUnits,
            kWinMaxThreadNameUtf16Units,
            false);
    }

    std::wstring wide;
    if (!utf8ToUtf16Strict(name, wide)) {
        return ThreadNameResult(
            ThreadOpErrc::InvalidEncoding,
            NameLengthUnit::Utf16CodeUnits,
            kWinMaxThreadNameUtf16Units,
            false);
    }

    bool truncated = false;
    if (wide.size() > kWinMaxThreadNameUtf16Units) {
        if (!options.allowTruncation) {
            return ThreadNameResult(
                ThreadOpErrc::NameTooLong,
                NameLengthUnit::Utf16CodeUnits,
                kWinMaxThreadNameUtf16Units,
                false);
        }
        try {
            wide.resize(truncateUtf16Boundary(wide, kWinMaxThreadNameUtf16Units));
        } catch (...) {
            return ThreadNameResult(
                ThreadOpErrc::OperationFailed,
                NameLengthUnit::Utf16CodeUnits,
                kWinMaxThreadNameUtf16Units,
                false);
        }
        truncated = true;
    }

    const HRESULT hr = ::SetThreadDescription(handle, wide.c_str());
    if (FAILED(hr)) {
        const auto errc = (hr == E_ACCESSDENIED) ? ThreadOpErrc::PermissionDenied
                        : (hr == E_INVALIDARG) ? ThreadOpErrc::InvalidArgument
                        : ThreadOpErrc::OperationFailed;
        return ThreadNameResult(
            errc,
            NameLengthUnit::Utf16CodeUnits,
            kWinMaxThreadNameUtf16Units,
            false,
            std::nullopt,
            static_cast<std::int64_t>(hr));
    }

    std::string appliedUtf8;
    if (utf16ToUtf8(wide, appliedUtf8)) {
        return ThreadNameResult(
            ThreadOpErrc::Ok,
            NameLengthUnit::Utf16CodeUnits,
            kWinMaxThreadNameUtf16Units,
            truncated,
            std::move(appliedUtf8));
    }
    return ThreadNameResult(
        ThreadOpErrc::Ok,
        NameLengthUnit::Utf16CodeUnits,
        kWinMaxThreadNameUtf16Units,
        truncated);
}

ThreadNameResult getNameImpl(HANDLE handle) noexcept
{
    PWSTR rawDesc = nullptr;
    const HRESULT hr = ::GetThreadDescription(handle, &rawDesc);
    if (FAILED(hr)) {
        const auto errc = (hr == E_ACCESSDENIED) ? ThreadOpErrc::PermissionDenied
                        : ThreadOpErrc::OperationFailed;
        return ThreadNameResult(
            errc,
            NameLengthUnit::Utf16CodeUnits,
            kWinMaxThreadNameUtf16Units,
            false,
            std::nullopt,
            static_cast<std::int64_t>(hr));
    }

    std::string utf8;
    bool ok = true;
    if (rawDesc != nullptr) {
        ok = utf16ToUtf8(std::wstring_view(rawDesc), utf8);
        ::LocalFree(rawDesc);
    }
    if (!ok) {
        return ThreadNameResult(
            ThreadOpErrc::InvalidEncoding,
            NameLengthUnit::Utf16CodeUnits,
            kWinMaxThreadNameUtf16Units,
            false);
    }

    return ThreadNameResult(
        ThreadOpErrc::Ok,
        NameLengthUnit::Utf16CodeUnits,
        kWinMaxThreadNameUtf16Units,
        false,
        std::move(utf8));
}

std::optional<std::vector<CpuTarget>> readAffinityImpl(HANDLE handle, DWORD& outErr) noexcept
{
    GROUP_AFFINITY ga{};
    if (!::GetThreadGroupAffinity(handle, &ga)) {
        outErr = ::GetLastError();
        return std::nullopt;
    }

    try {
        std::vector<CpuTarget> result;
        const std::uint32_t grp = static_cast<std::uint32_t>(ga.Group);
        for (std::uint32_t bit = 0; bit < sizeof(KAFFINITY) * 8U; ++bit) {
            if ((ga.Mask & (KAFFINITY{1} << bit)) != 0U) {
                result.push_back(CpuTarget{kWinCpuDomain, grp, bit});
            }
        }
        outErr = ERROR_SUCCESS;
        return result;
    } catch (...) {
        outErr = ERROR_OUTOFMEMORY;
        return std::nullopt;
    }
}

ThreadAffinityResult setAffinityImpl(
    HANDLE handle,
    std::span<const CpuTarget> cpus,
    bool forceReadbackFailure) noexcept
{
    std::vector<CpuTarget> reqCopy;
    try {
        reqCopy.assign(cpus.begin(), cpus.end());
    } catch (...) {
        return ThreadAffinityResult(
            ThreadOpErrc::OperationFailed,
            {},
            AffinityReadbackStatus::Unknown,
            {},
            static_cast<std::int64_t>(ERROR_OUTOFMEMORY));
    }

    if (cpus.empty()) {
        return ThreadAffinityResult(
            ThreadOpErrc::InvalidArgument,
            std::move(reqCopy),
            AffinityReadbackStatus::Unknown,
            {});
    }

    const WORD activeGroups = ::GetActiveProcessorGroupCount();
    std::optional<WORD> selectedGroup = std::nullopt;
    KAFFINITY targetMask = 0;

    for (const auto& target : cpus) {
        if (target.domain != kWinCpuDomain || target.group >= static_cast<std::uint32_t>(activeGroups)) {
            return ThreadAffinityResult(
                ThreadOpErrc::UnknownCpuDomain,
                std::move(reqCopy),
                AffinityReadbackStatus::Unknown,
                {});
        }
        const WORD grp = static_cast<WORD>(target.group);
        if (selectedGroup.has_value() && *selectedGroup != grp) {
            return ThreadAffinityResult(
                ThreadOpErrc::Unsupported,
                std::move(reqCopy),
                AffinityReadbackStatus::Unknown,
                {});
        }
        selectedGroup = grp;

        const DWORD activeInGroup = ::GetActiveProcessorCount(grp);
        if (target.id >= activeInGroup || target.id >= sizeof(KAFFINITY) * 8U) {
            return ThreadAffinityResult(
                ThreadOpErrc::CpuUnavailable,
                std::move(reqCopy),
                AffinityReadbackStatus::Unknown,
                {});
        }
        targetMask |= (KAFFINITY{1} << target.id);
    }

    if (!selectedGroup.has_value()) {
        return ThreadAffinityResult(
            ThreadOpErrc::InvalidArgument,
            std::move(reqCopy),
            AffinityReadbackStatus::Unknown,
            {});
    }
    const WORD targetGroup = *selectedGroup;

    // Re-verify against current process mask if single-group to honor OS job/affinity bounds.
    if (activeGroups == 1 && targetGroup == 0) {
        DWORD_PTR procMask = 0;
        DWORD_PTR sysMask = 0;
        if (::GetProcessAffinityMask(::GetCurrentProcess(), &procMask, &sysMask)) {
            if ((targetMask & procMask) != targetMask) {
                return ThreadAffinityResult(
                    ThreadOpErrc::CpuUnavailable,
                    std::move(reqCopy),
                    AffinityReadbackStatus::Unknown,
                    {});
            }
        }
    }

    GROUP_AFFINITY ga{};
    ga.Group = targetGroup;
    ga.Mask = targetMask;
    if (!::SetThreadGroupAffinity(handle, &ga, nullptr)) {
        const DWORD err = ::GetLastError();
        const auto errc = (err == ERROR_ACCESS_DENIED) ? ThreadOpErrc::PermissionDenied
                        : (err == ERROR_INVALID_PARAMETER) ? ThreadOpErrc::CpuUnavailable
                        : ThreadOpErrc::OperationFailed;
        return ThreadAffinityResult(
            errc,
            std::move(reqCopy),
            AffinityReadbackStatus::Unknown,
            {},
            static_cast<std::int64_t>(err));
    }

    if (forceReadbackFailure) {
        return ThreadAffinityResult(
            ThreadOpErrc::Ok,
            std::move(reqCopy),
            AffinityReadbackStatus::Unknown,
            {},
            static_cast<std::int64_t>(ERROR_ACCESS_DENIED));
    }

    DWORD rbErr = ERROR_SUCCESS;
    auto effective = readAffinityImpl(handle, rbErr);
    if (!effective.has_value()) {
        return ThreadAffinityResult(
            ThreadOpErrc::Ok,
            std::move(reqCopy),
            AffinityReadbackStatus::Unknown,
            {},
            static_cast<std::int64_t>(rbErr));
    }

    return ThreadAffinityResult(
        ThreadOpErrc::Ok,
        std::move(reqCopy),
        AffinityReadbackStatus::Known,
        std::move(*effective));
}

ThreadAffinityResult getAffinityImpl(HANDLE handle) noexcept
{
    DWORD err = ERROR_SUCCESS;
    auto effective = readAffinityImpl(handle, err);
    if (!effective.has_value()) {
        const auto errc = (err == ERROR_ACCESS_DENIED) ? ThreadOpErrc::PermissionDenied
                        : ThreadOpErrc::ReadbackFailed;
        return ThreadAffinityResult(
            errc,
            {},
            AffinityReadbackStatus::Unknown,
            {},
            static_cast<std::int64_t>(err));
    }
    return ThreadAffinityResult(
        ThreadOpErrc::Ok,
        {},
        AffinityReadbackStatus::Known,
        std::move(*effective));
}

} // namespace

ThreadNameResult set_current_thread_name(
    std::string_view name, ThreadNameOptions options) noexcept
{
    return setNameImpl(::GetCurrentThread(), name, options);
}

ThreadNameResult get_current_thread_name() noexcept
{
    return getNameImpl(::GetCurrentThread());
}

ThreadAffinityResult set_current_thread_affinity(std::span<const CpuTarget> cpus) noexcept
{
    return setAffinityImpl(::GetCurrentThread(), cpus, false);
}

ThreadAffinityResult get_current_thread_affinity() noexcept
{
    return getAffinityImpl(::GetCurrentThread());
}

ThreadNameResult set_thread_name(
    std::thread& target, std::string_view name, ThreadNameOptions options) noexcept
{
    if (!target.joinable()) {
        return ThreadNameResult(
            ThreadOpErrc::TargetNotJoinable,
            NameLengthUnit::Utf16CodeUnits,
            kWinMaxThreadNameUtf16Units,
            false);
    }
    return setNameImpl(static_cast<HANDLE>(target.native_handle()), name, options);
}

ThreadNameResult set_thread_name(
    std::jthread& target, std::string_view name, ThreadNameOptions options) noexcept
{
    if (!target.joinable()) {
        return ThreadNameResult(
            ThreadOpErrc::TargetNotJoinable,
            NameLengthUnit::Utf16CodeUnits,
            kWinMaxThreadNameUtf16Units,
            false);
    }
    return setNameImpl(static_cast<HANDLE>(target.native_handle()), name, options);
}

ThreadNameResult get_thread_name(std::thread& target) noexcept
{
    if (!target.joinable()) {
        return ThreadNameResult(
            ThreadOpErrc::TargetNotJoinable,
            NameLengthUnit::Utf16CodeUnits,
            kWinMaxThreadNameUtf16Units,
            false);
    }
    return getNameImpl(static_cast<HANDLE>(target.native_handle()));
}

ThreadNameResult get_thread_name(std::jthread& target) noexcept
{
    if (!target.joinable()) {
        return ThreadNameResult(
            ThreadOpErrc::TargetNotJoinable,
            NameLengthUnit::Utf16CodeUnits,
            kWinMaxThreadNameUtf16Units,
            false);
    }
    return getNameImpl(static_cast<HANDLE>(target.native_handle()));
}

ThreadAffinityResult set_thread_affinity(
    std::thread& target, std::span<const CpuTarget> cpus) noexcept
{
    if (!target.joinable()) {
        return ThreadAffinityResult(
            ThreadOpErrc::TargetNotJoinable,
            {},
            AffinityReadbackStatus::Unknown,
            {});
    }
    return setAffinityImpl(static_cast<HANDLE>(target.native_handle()), cpus, false);
}

ThreadAffinityResult set_thread_affinity(
    std::jthread& target, std::span<const CpuTarget> cpus) noexcept
{
    if (!target.joinable()) {
        return ThreadAffinityResult(
            ThreadOpErrc::TargetNotJoinable,
            {},
            AffinityReadbackStatus::Unknown,
            {});
    }
    return setAffinityImpl(static_cast<HANDLE>(target.native_handle()), cpus, false);
}

ThreadAffinityResult get_thread_affinity(std::thread& target) noexcept
{
    if (!target.joinable()) {
        return ThreadAffinityResult(
            ThreadOpErrc::TargetNotJoinable,
            {},
            AffinityReadbackStatus::Unknown,
            {});
    }
    return getAffinityImpl(static_cast<HANDLE>(target.native_handle()));
}

ThreadAffinityResult get_thread_affinity(std::jthread& target) noexcept
{
    if (!target.joinable()) {
        return ThreadAffinityResult(
            ThreadOpErrc::TargetNotJoinable,
            {},
            AffinityReadbackStatus::Unknown,
            {});
    }
    return getAffinityImpl(static_cast<HANDLE>(target.native_handle()));
}

ThreadAffinityResult detail::ThreadsTestAccess::setCurrentAffinityWithReadbackFailure(
    std::span<const CpuTarget> cpus) noexcept
{
    return setAffinityImpl(::GetCurrentThread(), cpus, true);
}

} // namespace TianShu::Concurrency
