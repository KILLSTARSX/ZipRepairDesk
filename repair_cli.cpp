#include "repair_core.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <string>
#include <vector>

void print(const std::wstring& text) {
    HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD written = 0;
    const std::wstring line = text + L"\n";
    if (WriteConsoleW(output, line.c_str(), static_cast<DWORD>(line.size()), &written, nullptr)) return;
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, line.data(), static_cast<int>(line.size()),
                                          nullptr, 0, nullptr, nullptr);
    std::string utf8(static_cast<size_t>(std::max(bytes, 0)), '\0');
    if (bytes > 0) WideCharToMultiByte(CP_UTF8, 0, line.data(), static_cast<int>(line.size()),
                                      utf8.data(), bytes, nullptr, nullptr);
    WriteFile(output, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
}

void usage() {
    print(L"用法：");
    print(L"  ZipRepairDesk-CLI.exe inspect <文件> [更多文件…]");
    print(L"  ZipRepairDesk-CLI.exe convert [--output 目录] [--keep-tail] [--keep-source] [--threads N] <文件> [更多文件…]");
    print(L"  --keep-source    保留源文件；默认在转换并校验成功后删除原文件，只保留切出的压缩包");
    print(L"  --threads N      并行线程数 1–64（默认按中档自动分配）");
    print(L"  --thread-mode M  低/中/高档预设：low、balanced（默认）、high，按本机逻辑处理器数分配");
}

struct CliState {
    CRITICAL_SECTION lock{};
    std::vector<int> previous;
    std::vector<std::wstring> names;
    bool single = false;
};

void onStarted(void* context, size_t index) {
    auto* state = static_cast<CliState*>(context);
    EnterCriticalSection(&state->lock);
    print(L"开始: " + state->names[index]);
    LeaveCriticalSection(&state->lock);
}

void onProgress(void* context, size_t index, uint64_t copied, uint64_t total) {
    auto* state = static_cast<CliState*>(context);
    const int percent = total ? static_cast<int>((static_cast<long double>(copied) * 100.0L) /
                                                 static_cast<long double>(total))
                              : 100;
    EnterCriticalSection(&state->lock);
    int& last = state->previous[index];
    if (percent > last && (percent >= last + 10 || percent == 100)) {
        last = percent;
        if (state->single) {
            print(L"进度: " + std::to_wstring(percent) + L"%");
        } else {
            print(L"进度: " + state->names[index] + L" · " + std::to_wstring(percent) + L"%");
        }
    }
    LeaveCriticalSection(&state->lock);
}

void onFinished(void* context, size_t, const ziprepair::Result& result) {
    auto* state = static_cast<CliState*>(context);
    EnterCriticalSection(&state->lock);
    print(ziprepair::statusText(result.status) + L": " + result.message);
    if (!result.output.empty()) print(L"输出: " + result.output);
    LeaveCriticalSection(&state->lock);
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) {
        usage();
        return 2;
    }
    const std::wstring command = argv[1];
    ziprepair::Options options;
    std::vector<std::wstring> paths;
    for (int i = 2; i < argc; ++i) {
        const std::wstring argument = argv[i];
        if (command == L"convert" && argument == L"--output" && i + 1 < argc) {
            options.outputDirectory = argv[++i];
        } else if (command == L"convert" && argument == L"--keep-tail") {
            options.trimTail = false;
        } else if (command == L"convert" && argument == L"--keep-source") {
            options.deleteSource = false;
        } else if (command == L"convert" && argument == L"--thread-mode" && i + 1 < argc) {
            const std::wstring value = argv[++i];
            if (value == L"low") options.threadMode = ziprepair::Options::ThreadMode::Low;
            else if (value == L"balanced") options.threadMode = ziprepair::Options::ThreadMode::Balanced;
            else if (value == L"high") options.threadMode = ziprepair::Options::ThreadMode::High;
            else {
                print(L"线程档位必须是 low、balanced 或 high");
                usage();
                return 2;
            }
        } else if (command == L"convert" && argument == L"--threads" && i + 1 < argc) {
            const std::wstring value = argv[++i];
            wchar_t* end = nullptr;
            const unsigned long parsed = wcstoul(value.c_str(), &end, 10);
            if (!end || *end != L'\0' || value.empty() || parsed > ziprepair::kMaxThreads) {
                print(L"线程数必须是 0–64 的整数");
                usage();
                return 2;
            }
            options.threads = static_cast<unsigned>(parsed);
        } else {
            paths.push_back(argument);
        }
    }
    if (paths.empty() || (command != L"inspect" && command != L"convert")) {
        usage();
        return 2;
    }
    int failures = 0;
    if (command == L"inspect") {
        for (const auto& path : paths) {
            const ziprepair::Layout layout = ziprepair::inspect(path);
            if (!layout.error.empty()) {
                print(L"失败: " + layout.error);
                ++failures;
                continue;
            }
            print(L"文件: " + path);
            print(L"大小: " + std::to_wstring(layout.fileSize));
            print(L"格式: " + std::wstring(ziprepair::formatName(layout.format)));
            print(L"说明: " + ziprepair::describeLayout(layout));
            if (!layout.isZip()) {
                print(L"起点: " + std::to_wstring(layout.archiveStart));
                print(L"结构末尾: " + std::to_wstring(layout.archiveEnd));
                continue;
            }
            print(L"ZIP 起点: " + std::to_wstring(layout.archiveStart));
            print(L"EOCD: " + std::to_wstring(layout.eocdOffset));
            print(L"归档末尾: " + std::to_wstring(layout.archiveEnd));
            print(L"中央目录: " + std::to_wstring(layout.centralOffset));
            print(L"目录大小: " + std::to_wstring(layout.centralSize));
            print(L"条目数: " + std::to_wstring(layout.entryCount));
            print(L"ZIP64: " + std::wstring(layout.zip64 ? L"是" : L"否"));
            print(L"尾部: " + std::to_wstring(layout.trailingBytes()));
            for (const auto& entry : layout.entries) print(L"条目: " + entry.name);
        }
    } else {
        CliState state;
        state.names = paths;
        state.previous.assign(paths.size(), -1);
        state.single = paths.size() == 1;
        InitializeCriticalSection(&state.lock);
        ziprepair::BatchCallbacks callbacks;
        callbacks.context = &state;
        callbacks.started = &onStarted;
        callbacks.progress = &onProgress;
        callbacks.finished = &onFinished;
        const std::vector<ziprepair::Result> results =
            ziprepair::convertBatch(paths, options, callbacks);
        DeleteCriticalSection(&state.lock);
        for (const auto& result : results) {
            if (result.status == ziprepair::Status::Failure ||
                result.status == ziprepair::Status::Cancelled) {
                ++failures;
            }
        }
    }
    return failures ? 1 : 0;
}
