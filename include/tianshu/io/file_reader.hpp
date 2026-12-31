#ifndef TIANSHU_IO_FILE_READER_HPP
#define TIANSHU_IO_FILE_READER_HPP

// A08: IO.FileReader public header MUST NOT include IO.Files or expose File/FileIdentity!
#include <tianshu/io/reader.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>

namespace TianShu::IO {

enum class FileReaderOpenErrc
{
    InvalidPath,
    NotFound,
    PermissionDenied,
    Unsupported,
    IoError
};

struct FileReaderOpenError
{
    FileReaderOpenErrc code;
    std::optional<std::int64_t> nativeCode = std::nullopt;
};

struct FileReaderOptions
{
    bool followLinks = false;
};

// Opens an authorized path by name and keeps the opened object bound across positional reads.
class FileReader
{
public:
    FileReader(const FileReader&) = delete;
    FileReader& operator=(const FileReader&) = delete;
    FileReader(FileReader&& other) noexcept;
    FileReader& operator=(FileReader&&) = delete;
    ~FileReader() noexcept;

    [[nodiscard]] static std::expected<FileReader, FileReaderOpenError> open(
        const std::filesystem::path& path,
        FileReaderOptions options = {}) noexcept;

    [[nodiscard]] bool isOpen() const noexcept;

    // Stops accepting new reads; underlying file stays alive until the last in-flight read exits.
    void close() noexcept;

    [[nodiscard]] std::expected<ReadResult, ReadError> readAt(
        std::uint64_t offset, std::span<std::byte> target) const noexcept;

private:
    struct Impl;
    explicit FileReader(std::shared_ptr<Impl> impl) noexcept;

    std::shared_ptr<Impl> m_impl;
};

static_assert(Reader<FileReader>);
static_assert(Reader<const FileReader>);

} // namespace TianShu::IO

#endif
