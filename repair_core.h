#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ziprepair {

struct EntryInfo {
    std::wstring name;
    uint64_t localOffset = 0;
};

// 导入文件的实际格式：压缩包与视频分开判断，避免把「视频+压缩包」的伪装样本
// 当成纯视频，也避免把纯视频当成坏掉的压缩包。
enum class Format {
    Unknown = 0,
    Zip,
    Rar4,
    Rar5,
    SevenZip,
    Cab,
    Iso,
    GZip,
    BZip2,
    Xz,
    Zstd,
    Tar,
    Ace,
    Arj,
    Lzh,
    Mp4,
    Matroska,
    Avi,
    Flv,
    Asf,
    MpegPs,
    MpegTs
};

struct Layout {
    uint64_t fileSize = 0;
    uint64_t archiveStart = 0;  // 压缩包或视频结构的起始偏移
    uint64_t eocdOffset = 0;    // 仅 ZIP
    uint64_t archiveEnd = 0;    // 自校验确认的结构末尾，0 表示未知
    uint64_t centralOffset = 0; // 仅 ZIP
    uint64_t centralSize = 0;   // 仅 ZIP
    uint32_t entryCount = 0;    // 仅 ZIP
    std::vector<EntryInfo> entries;
    bool zip64 = false;
    Format format = Format::Unknown;
    bool verified = false;      // 结构自校验是否通过
    std::wstring error;

    uint64_t prefixBytes() const { return archiveStart; }
    uint64_t trailingBytes() const {
        return archiveEnd && archiveEnd <= fileSize ? fileSize - archiveEnd : 0;
    }
    bool isZip() const { return format == Format::Zip; }
    bool repairable() const;
};

enum class Language { Chinese = 0, English = 1 };

struct Options {
    std::wstring outputDirectory;
    bool trimTail = true;
    // Remove the source file after the converted output has been verified.
    // Only applies when a new archive was actually produced (Status::Success).
    bool deleteSource = true;
    Language language = Language::Chinese;
    // 0 = automatic (see ThreadMode); 1..kMaxThreads = explicit worker count.
    unsigned threads = 0;
    // Preset used when threads == 0. Ignored when threads is set explicitly.
    enum class ThreadMode { Balanced, High, Low } threadMode = ThreadMode::Balanced;
    // Upper bound for threads used to verify archive signatures (0 = all logical).
    unsigned verifyThreads = 0;
};

constexpr unsigned kMaxThreads = 64;

enum class Status { Success, NoConversion, Cancelled, Failure };

struct Result {
    Status status = Status::Failure;
    std::wstring input;
    std::wstring output;
    std::wstring message;
    Layout layout;
};

using ProgressCallback = void (*)(void* context, uint64_t copied, uint64_t total);
using CancelCallback = bool (*)(void* context);

// collectEntries = false skips decoding and storing entry names (the count is still reported).
Layout inspect(const std::wstring& path, Language language = Language::Chinese,
               bool collectEntries = true);
// Returns the effective worker count for a requested value (0 = automatic preset).
unsigned resolveThreadCount(unsigned requested, Options::ThreadMode mode = Options::ThreadMode::Balanced);
// Total logical processors visible to the process, across all processor groups.
unsigned logicalProcessorCount();
Result convert(const std::wstring& path,
               const Options& options,
               void* context = nullptr,
               ProgressCallback progress = nullptr,
               CancelCallback cancelled = nullptr);

struct BatchCallbacks {
    void* context = nullptr;
    void (*started)(void* context, size_t index) = nullptr;
    void (*progress)(void* context, size_t index, uint64_t copied, uint64_t total) = nullptr;
    void (*finished)(void* context, size_t index, const Result& result) = nullptr;
    bool (*cancelled)(void* context) = nullptr;
};

// Converts all paths with a bounded worker pool. Results are in the same order as paths.
// Each worker runs one file at a time; when there are fewer files than threads, the
// remaining threads help copy large files in parallel chunks.
std::vector<Result> convertBatch(const std::vector<std::wstring>& paths,
                                 const Options& options,
                                 const BatchCallbacks& callbacks = BatchCallbacks{});
std::wstring makeOutputPath(const std::wstring& source,
                            const std::wstring& outputDirectory,
                            Format format = Format::Zip,
                            Language language = Language::Chinese);
std::wstring formatSize(uint64_t bytes);
std::wstring statusText(Status status, Language language = Language::Chinese);

const wchar_t* formatName(Format format);
const wchar_t* formatExtension(Format format);
bool formatIsArchive(Format format);
bool formatIsVideo(Format format);
std::wstring describeLayout(const Layout& layout, Language language = Language::Chinese);

} // namespace ziprepair
