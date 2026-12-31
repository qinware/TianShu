#ifndef TIANSHU_PLATFORM_FILE_PUBLICATION_INTERNAL_HPP
#define TIANSHU_PLATFORM_FILE_PUBLICATION_INTERNAL_HPP

#include <tianshu/io/file_publication.hpp>

#include <cstdint>
#include <optional>
#include <string>

namespace TianShu::IO::detail {

struct PublicationFaultHooks
{
    bool failDirSync = false;
    bool loseReceiptAfterRename = false;
    bool failCleanupUnlink = false;
    bool simulateAtomicVersionCas = false;
    int renameCalls = 0;
};

struct FilePublicationInternalAccess
{
    static void setFaultHooksForTest(FilePublication& pub, PublicationFaultHooks* hooks) noexcept;
    static std::string stagingNameForTest(const FilePublication& pub);
    static void setActivePendingRecordsForTest(std::size_t count) noexcept;
    static std::size_t activePendingRecordsForTest() noexcept;
};

} // namespace TianShu::IO::detail

#endif
