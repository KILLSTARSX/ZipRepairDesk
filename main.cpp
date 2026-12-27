#include "repair_core.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <uxtheme.h>
#include <winhttp.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace {

constexpr wchar_t kWindowClass[] = L"ZipRepairDeskWindow";
constexpr wchar_t kAboutClass[] = L"ZipRepairDeskAbout";
constexpr wchar_t kSettingsKey[] = L"Software\\KILL-STAR SX\\ZipRepairDesk";
constexpr wchar_t kThemeValue[] = L"Theme";
constexpr wchar_t kLanguageValue[] = L"Language";
constexpr wchar_t kThreadsValue[] = L"Threads";
constexpr wchar_t kDeleteSourceValue[] = L"DeleteSource";
constexpr wchar_t kPersonalizeKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
constexpr wchar_t kRepoUrl[] = L"https://github.com/KILLSTARSX/ZipRepairDesk";
constexpr wchar_t kRepoDisplay[] = L"github.com/KILLSTARSX/ZipRepairDesk";
constexpr wchar_t kReleasesPageUrl[] = L"https://github.com/KILLSTARSX/ZipRepairDesk/releases/latest";
constexpr wchar_t kAppVersion[] = L"2.4";
constexpr wchar_t kUserAgent[] = L"ZipRepairDesk/2.4";
constexpr UINT WM_APP_UPDATE_CHECK = WM_APP + 3;

constexpr int IDC_ADD = 1001;
constexpr int IDC_REMOVE = 1002;
constexpr int IDC_CLEAR = 1003;
constexpr int IDC_OUTPUT = 1004;
constexpr int IDC_BROWSE = 1005;
constexpr int IDC_TRIM = 1006;
constexpr int IDC_LIST = 1007;
constexpr int IDC_PROGRESS = 1008;
constexpr int IDC_STATUS = 1009;
constexpr int IDC_START = 1011;
constexpr int IDC_CANCEL = 1012;
constexpr int IDC_OPEN = 1013;
constexpr int IDC_THEME = 1014;
constexpr int IDC_LANGUAGE = 1015;
constexpr int IDC_ABOUT = 1016;
constexpr int IDC_THREADS = 1017;
constexpr int IDC_UPDATE = 1018;
constexpr int IDC_DOWNLOAD = 1019;
constexpr int IDC_DELETE_SOURCE = 1020;

constexpr UINT WM_APP_UPDATE = WM_APP + 1;
constexpr UINT WM_APP_FINISHED = WM_APP + 2;

constexpr UINT_PTR kHoverTimer = 1;
constexpr UINT_PTR kToggleTimer = 2;

enum class UiLanguage { Chinese, English };

struct Palette {
    COLORREF window;
    COLORREF card;
    COLORREF text;
    COLORREF muted;
    COLORREF border;
    COLORREF accent;
    COLORREF accentPressed;
    COLORREF secondary;
    COLORREF success;
    COLORREF error;
    COLORREF trackOff;
    COLORREF disabledFill;
    COLORREF disabledInk;
};

const Palette kLightPalette{
    RGB(246, 248, 252), RGB(255, 255, 255), RGB(28, 35, 52), RGB(105, 114, 134),
    RGB(225, 229, 239), RGB(91, 87, 220), RGB(72, 68, 184), RGB(239, 241, 247),
    RGB(22, 163, 74), RGB(220, 38, 38), RGB(205, 211, 224), RGB(237, 239, 244),
    RGB(155, 161, 175)};

const Palette kDarkPalette{
    RGB(22, 24, 31), RGB(33, 36, 45), RGB(233, 237, 246), RGB(150, 157, 173),
    RGB(58, 63, 78), RGB(124, 120, 255), RGB(101, 97, 228), RGB(45, 49, 60),
    RGB(74, 222, 128), RGB(248, 113, 113), RGB(85, 91, 107), RGB(44, 47, 57),
    RGB(118, 124, 140)};

COLORREF blendColor(COLORREF from, COLORREF to, float amount) {
    if (amount <= 0.0f) return from;
    if (amount >= 1.0f) return to;
    const auto channel = [amount](int a, int b) {
        return static_cast<int>(static_cast<float>(a) + static_cast<float>(b - a) * amount + 0.5f);
    };
    return RGB(channel(GetRValue(from), GetRValue(to)),
               channel(GetGValue(from), GetGValue(to)),
               channel(GetBValue(from), GetBValue(to)));
}

struct HoverState {
    HWND window = nullptr;
    float value = 0.0f;
    bool hot = false;
    bool animating = false;
};

bool queryDword(HKEY root, const wchar_t* subkey, const wchar_t* name, DWORD& value) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, subkey, 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
    DWORD type = 0;
    DWORD data = 0;
    DWORD size = sizeof(data);
    const LONG status = RegQueryValueExW(key, name, nullptr, &type,
                                         reinterpret_cast<LPBYTE>(&data), &size);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS || type != REG_DWORD || size != sizeof(DWORD)) return false;
    value = data;
    return true;
}

void storeDword(const wchar_t* name, DWORD value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, nullptr, 0, KEY_WRITE, nullptr,
                        &key, nullptr) != ERROR_SUCCESS) {
        return;
    }
    RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value),
                   sizeof(value));
    RegCloseKey(key);
}

bool systemUsesLightTheme() {
    DWORD value = 0;
    if (!queryDword(HKEY_CURRENT_USER, kPersonalizeKey, L"AppsUseLightTheme", value)) return false;
    return value != 0;
}

bool systemLanguageIsChinese() {
    const LANGID language = GetUserDefaultUILanguage();
    return PRIMARYLANGID(language) == LANG_CHINESE;
}

std::wstring nativePath(const std::wstring& path) {
    if (path.rfind(LR"(\\?\)", 0) == 0) return path;
    if (path.rfind(LR"(\\)", 0) == 0) return LR"(\\?\UNC\)" + path.substr(2);
    if (path.size() >= 2 && path[1] == L':') return LR"(\\?\)" + path;
    return path;
}

std::wstring joinPath(const std::wstring& directory, const std::wstring& name) {
    if (directory.empty()) return name;
    if (directory.back() == L'\x5c' || directory.back() == L'/') return directory + name;
    return directory + L"\x5c" + name;
}

std::wstring fileName(const std::wstring& path) {
    const size_t separator = path.find_last_of(L"/\x5c");
    return separator == std::wstring::npos ? path : path.substr(separator + 1);
}

std::wstring fileNameOf(const std::wstring& path) {
    const std::wstring name = fileName(path);
    return name.empty() ? path : name;
}

std::wstring normalized(const std::wstring& path) {
    std::vector<wchar_t> buffer(32768, L'\0');
    const DWORD length = GetFullPathNameW(path.c_str(), static_cast<DWORD>(buffer.size()),
                                          buffer.data(), nullptr);
    if (length && length < buffer.size()) return buffer.data();
    return path;
}

uint64_t fileSize(const std::wstring& path) {
    const std::wstring native = nativePath(path);
    HANDLE file = CreateFileW(native.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return 0;
    LARGE_INTEGER size{};
    const bool ok = GetFileSizeEx(file, &size);
    CloseHandle(file);
    return ok ? static_cast<uint64_t>(size.QuadPart) : 0;
}

bool isRegularFile(const std::wstring& path) {
    if (path.empty()) return false;
    const DWORD attributes = GetFileAttributesW(nativePath(path).c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

bool supportedExtension(const wchar_t* path) {
    std::wstring extension = path;
    const size_t dot = extension.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    extension.erase(0, dot);
    CharLowerBuffW(extension.data(), static_cast<DWORD>(extension.size()));
    return extension == L".zip" || extension == L".mp4" || extension == L".rar" ||
           extension == L".7z";
}

void collectSupportedFiles(const std::wstring& directory, std::vector<std::wstring>& output) {
    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileW(nativePath(joinPath(directory, L"*")).c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        if (!wcscmp(data.cFileName, L".") || !wcscmp(data.cFileName, L"..")) continue;
        const std::wstring path = joinPath(directory, data.cFileName);
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!(data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                collectSupportedFiles(path, output);
            }
        } else if (supportedExtension(data.cFileName)) {
            output.push_back(path);
        }
    } while (FindNextFileW(find, &data));
    FindClose(find);
}

enum class UiState {
    Ready,
    NoConversion,
    NotArchive,
    Unsupported,
    Running,
    Success,
    Failure,
    Cancelled
};

const wchar_t* stateText(UiState state, UiLanguage language) {
    const bool english = language == UiLanguage::English;
    switch (state) {
        case UiState::Ready: return english ? L"Ready" : L"待处理";
        case UiState::NoConversion: return english ? L"Nothing to do" : L"无需转换";
        case UiState::NotArchive: return english ? L"Video" : L"视频文件";
        case UiState::Unsupported: return english ? L"Unsupported" : L"暂不支持";
        case UiState::Running: return english ? L"Working" : L"处理中";
        case UiState::Success: return english ? L"Done" : L"已完成";
        case UiState::Cancelled: return english ? L"Cancelled" : L"已取消";
        default: return english ? L"Failed" : L"失败";
    }
}

struct FileItem {
    std::wstring path;
    std::wstring output;
    std::wstring detail;
    ziprepair::Layout layout;
    uint64_t fileSize = 0;
    uint64_t workBytes = 0;
    uint64_t copiedBytes = 0;
    uint64_t lastPostMs = 0;
    UiState state = UiState::Ready;
};

class App {
public:
    enum class UpdateState { Idle, Checking, UpToDate, Available, Unpublished, Failed };

    bool create(HINSTANCE instance, int showCommand) {
        instance_ = instance;
        loadSettings();
        refreshBrushes();
        InitializeCriticalSection(&lock_);
        lockInitialized_ = true;
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        comInitialized_ = SUCCEEDED(com);

        INITCOMMONCONTROLSEX common{sizeof(common), ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS |
                                                      ICC_STANDARD_CLASSES | ICC_LINK_CLASS};
        InitCommonControlsEx(&common);

        WNDCLASSEXW windowClass{sizeof(windowClass)};
        windowClass.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
        windowClass.lpfnWndProc = &App::windowProc;
        windowClass.hInstance = instance_;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.lpszClassName = kWindowClass;
        windowClass.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(1));
        windowClass.hIconSm = windowClass.hIcon;
        if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return false;
        }

        WNDCLASSEXW aboutClass{sizeof(aboutClass)};
        aboutClass.style = CS_HREDRAW | CS_VREDRAW;
        aboutClass.lpfnWndProc = &App::aboutProc;
        aboutClass.hInstance = instance_;
        aboutClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        aboutClass.lpszClassName = kAboutClass;
        aboutClass.hIcon = windowClass.hIcon;
        aboutClass.hIconSm = windowClass.hIcon;
        if (!RegisterClassExW(&aboutClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return false;
        }

        dpi_ = static_cast<int>(GetDpiForSystem());
        RECT rectangle{0, 0, scale(960), scale(720)};
        AdjustWindowRectEx(&rectangle, WS_OVERLAPPEDWINDOW, FALSE, 0);
        window_ = CreateWindowExW(0, kWindowClass, windowTitle(),
                                  WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                  CW_USEDEFAULT, CW_USEDEFAULT,
                                  rectangle.right - rectangle.left, rectangle.bottom - rectangle.top,
                                  nullptr, nullptr, instance_, this);
        if (!window_) return false;
        ShowWindow(window_, showCommand);
        UpdateWindow(window_);
        CheckForUpdates(false);
        return true;
    }

    void addInitialFiles(const std::vector<std::wstring>& paths) { addFiles(paths); }

    ~App() {
        if (worker_) {
            InterlockedExchange(&cancel_, 1);
            WaitForSingleObject(worker_, INFINITE);
            CloseHandle(worker_);
        }
        if (updateWorker_) {
            WaitForSingleObject(updateWorker_, INFINITE);
            CloseHandle(updateWorker_);
            updateWorker_ = nullptr;
        }
        if (lockInitialized_) DeleteCriticalSection(&lock_);
        if (comInitialized_) CoUninitialize();
        if (uiFont_) DeleteObject(uiFont_);
        if (titleFont_) DeleteObject(titleFont_);
        if (sectionFont_) DeleteObject(sectionFont_);
        if (smallFont_) DeleteObject(smallFont_);
        if (headerIcon_) DestroyIcon(headerIcon_);
        if (windowBrush_) DeleteObject(windowBrush_);
        if (cardBrush_) DeleteObject(cardBrush_);
    }

private:
    bool english() const { return language_ == UiLanguage::English; }
    const wchar_t* tr(const wchar_t* chinese, const wchar_t* englishText) const {
        return english() ? englishText : chinese;
    }
    ziprepair::Language coreLanguage() const {
        return english() ? ziprepair::Language::English : ziprepair::Language::Chinese;
    }

    void loadSettings() {
        DWORD storedTheme = 0;
        if (queryDword(HKEY_CURRENT_USER, kSettingsKey, kThemeValue, storedTheme)) {
            light_ = storedTheme != 0;
        } else {
            light_ = systemUsesLightTheme();
            storeDword(kThemeValue, light_ ? 1 : 0);
        }
        DWORD storedLanguage = 0;
        if (queryDword(HKEY_CURRENT_USER, kSettingsKey, kLanguageValue, storedLanguage)) {
            language_ = storedLanguage ? UiLanguage::English : UiLanguage::Chinese;
        } else {
            language_ = systemLanguageIsChinese() ? UiLanguage::Chinese : UiLanguage::English;
            storeDword(kLanguageValue, english() ? 1 : 0);
        }
        DWORD storedThreads = 0;
        if (queryDword(HKEY_CURRENT_USER, kSettingsKey, kThreadsValue, storedThreads)) {
            if (storedThreads <= 2) {
                threadMode_ = static_cast<ziprepair::Options::ThreadMode>(storedThreads);
            }
        }
        DWORD storedDelete = 1;
        if (queryDword(HKEY_CURRENT_USER, kSettingsKey, kDeleteSourceValue, storedDelete)) {
            deleteSourceEnabled_ = storedDelete != 0;
            deleteTogglePos_ = deleteSourceEnabled_ ? 1.0f : 0.0f;
        }
        palette_ = light_ ? kLightPalette : kDarkPalette;
    }

    void refreshBrushes() {
        if (windowBrush_) DeleteObject(windowBrush_);
        if (cardBrush_) DeleteObject(cardBrush_);
        windowBrush_ = CreateSolidBrush(palette_.window);
        cardBrush_ = CreateSolidBrush(palette_.card);
    }

    int scale(int value) const { return MulDiv(value, dpi_, 96); }

    HFONT font(int points, int weight) const {
        return CreateFontW(-MulDiv(points, dpi_, 72), 0, 0, 0, weight, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                           L"Microsoft YaHei UI");
    }

    void recreateFonts() {
        if (uiFont_) DeleteObject(uiFont_);
        if (titleFont_) DeleteObject(titleFont_);
        if (sectionFont_) DeleteObject(sectionFont_);
        if (smallFont_) DeleteObject(smallFont_);
        uiFont_ = font(10, FW_NORMAL);
        titleFont_ = font(20, FW_SEMIBOLD);
        sectionFont_ = font(11, FW_SEMIBOLD);
        smallFont_ = font(9, FW_NORMAL);
    }

    const wchar_t* windowTitle() const {
        return tr(L"伪装压缩包修复器", L"Disguised Archive Repairer");
    }

    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
        App* self = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<App*>(create->lpCreateParams);
            self->window_ = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        return self ? self->handleMessage(message, wParam, lParam)
                    : DefWindowProcW(window, message, wParam, lParam);
    }

    static LRESULT CALLBACK headerProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
                                       UINT_PTR, DWORD_PTR reference) {
        App* self = reinterpret_cast<App*>(reference);
        if (message == WM_ERASEBKGND) return 1;
        if (message == WM_PAINT) {
            PAINTSTRUCT paint{};
            HDC dc = BeginPaint(window, &paint);
            RECT client{};
            GetClientRect(window, &client);
            FillRect(dc, &client, self->cardBrush_);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, self->palette_.muted);
            SelectObject(dc, self->uiFont_);
            const int count = Header_GetItemCount(window);
            for (int i = 0; i < count; ++i) {
                wchar_t text[256]{};
                HDITEMW item{};
                item.mask = HDI_TEXT;
                item.pszText = text;
                item.cchTextMax = 256;
                SendMessageW(window, HDM_GETITEMW, i, reinterpret_cast<LPARAM>(&item));
                RECT rc{};
                SendMessageW(window, HDM_GETITEMRECT, i, reinterpret_cast<LPARAM>(&rc));
                RECT label = rc;
                label.left += self->scale(10);
                label.right -= self->scale(4);
                DrawTextW(dc, text, -1, &label,
                          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                RECT edge = rc;
                edge.left = edge.right - 1;
                HBRUSH border = CreateSolidBrush(self->palette_.border);
                FillRect(dc, &edge, border);
                DeleteObject(border);
            }
            RECT bottom{0, client.bottom - 1, client.right, client.bottom};
            HBRUSH border = CreateSolidBrush(self->palette_.border);
            FillRect(dc, &bottom, border);
            DeleteObject(border);
            EndPaint(window, &paint);
            return 0;
        }
        if (message == WM_NCDESTROY) RemoveWindowSubclass(window, &App::headerProc, 1);
        return DefSubclassProc(window, message, wParam, lParam);
    }


    static LRESULT CALLBACK outputEditProc(HWND window, UINT message, WPARAM wParam,
                                           LPARAM lParam, UINT_PTR, DWORD_PTR reference) {
        App* self = reinterpret_cast<App*>(reference);
        if (message == WM_PAINT && GetFocus() != window) {
            PAINTSTRUCT paint{};
            HDC dc = BeginPaint(window, &paint);
            RECT client{};
            GetClientRect(window, &client);
            FillRect(dc, &client, self->cardBrush_);
            const int length = GetWindowTextLengthW(window);
            std::vector<wchar_t> buffer(static_cast<size_t>(length) + 1, L'\0');
            if (length > 0) GetWindowTextW(window, buffer.data(), length + 1);
            const wchar_t* text = length > 0 ? buffer.data() :
                self->tr(L"留空：与各源文件保存在同一目录",
                         L"Empty: save next to each source file");
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, length > 0 ? self->palette_.text : self->palette_.muted);
            SelectObject(dc, self->uiFont_);
            RECT label = client;
            label.left += self->scale(10);
            label.right -= self->scale(10);
            DrawTextW(dc, text, -1, &label,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX |
                          (length > 0 ? DT_PATH_ELLIPSIS : DT_END_ELLIPSIS));
            EndPaint(window, &paint);
            return 0;
        }
        if (message == WM_SETFOCUS || message == WM_KILLFOCUS) {
            InvalidateRect(window, nullptr, TRUE);
        }
        if (message == WM_NCDESTROY) {
            RemoveWindowSubclass(window, &App::outputEditProc, 1);
        }
        return DefSubclassProc(window, message, wParam, lParam);
    }

    static LRESULT CALLBACK aboutProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
        App* self = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<App*>(create->lpCreateParams);
            self->about_ = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        return self ? self->handleAboutMessage(message, wParam, lParam)
                    : DefWindowProcW(window, message, wParam, lParam);
    }

    HWND makeControl(const wchar_t* className, const wchar_t* text, DWORD style,
                     int x, int y, int width, int height, int id = 0,
                     DWORD extendedStyle = 0) {
        HWND control = CreateWindowExW(extendedStyle, className, text,
                                       WS_CHILD | WS_VISIBLE | style,
                                       scale(x), scale(y), scale(width), scale(height),
                                       window_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                       instance_, nullptr);
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
        return control;
    }

    HWND makeAboutControl(const wchar_t* className, const wchar_t* text, DWORD style,
                          int x, int y, int width, int height, int id = 0,
                          DWORD extendedStyle = 0) {
        HWND control = CreateWindowExW(extendedStyle, className, text,
                                       WS_CHILD | WS_VISIBLE | style,
                                       scale(x), scale(y), scale(width), scale(height),
                                       about_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                       instance_, nullptr);
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
        return control;
    }

    std::wstring themeChipText() const {
        if (english()) return light_ ? L"Light" : L"Dark";
        return light_ ? L"浅色" : L"深色";
    }

    const wchar_t* languageChipText() const {
        return english() ? L"中文" : L"EN";
    }

    const wchar_t* threadModeLabel(ziprepair::Options::ThreadMode mode) const {
        switch (mode) {
            case ziprepair::Options::ThreadMode::Low: return english() ? L"Low" : L"低";
            case ziprepair::Options::ThreadMode::High: return english() ? L"High" : L"高";
            default: return english() ? L"Balanced" : L"中";
        }
    }

    unsigned effectiveThreads() const {
        return ziprepair::resolveThreadCount(0, threadMode_);
    }

    std::wstring threadButtonText() const {
        return english()
            ? L"Threads: " + std::wstring(threadModeLabel(threadMode_)) + L" (" +
                  std::to_wstring(effectiveThreads()) + L")"
            : L"线程：" + std::wstring(threadModeLabel(threadMode_)) + L"（" +
                  std::to_wstring(effectiveThreads()) + L"）";
    }

    void showThreadMenu() {
        if (working_ || !threadsButton_) return;
        static const ziprepair::Options::ThreadMode kModes[] = {
            ziprepair::Options::ThreadMode::Low,
            ziprepair::Options::ThreadMode::Balanced,
            ziprepair::Options::ThreadMode::High,
        };
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        for (unsigned i = 0; i < 3; ++i) {
            const unsigned count = ziprepair::resolveThreadCount(0, kModes[i]);
            std::wstring label = std::wstring(threadModeLabel(kModes[i])) +
                (english() ? L" (" + std::to_wstring(count) + L" threads)"
                           : L"（" + std::to_wstring(count) + L" 线程）");
            const UINT flags = MF_STRING | (threadMode_ == kModes[i] ? MF_CHECKED : MF_UNCHECKED);
            AppendMenuW(menu, flags, i + 1, label.c_str());
        }
        RECT rect{};
        GetWindowRect(threadsButton_, &rect);
        SetForegroundWindow(window_);
        const int command = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_TOPALIGN,
                                           rect.left, rect.bottom + scale(2), 0, window_, nullptr);
        DestroyMenu(menu);
        if (command >= 1 && command <= 3) {
            threadMode_ = kModes[command - 1];
            storeDword(kThreadsValue, static_cast<DWORD>(threadMode_));
            SetWindowTextW(threadsButton_, threadButtonText().c_str());
            InvalidateRect(threadsButton_, nullptr, FALSE);
        }
    }

    void createControls() {
        dpi_ = static_cast<int>(GetDpiForWindow(window_));
        recreateFonts();
        headerIcon_ = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                                    scale(48), scale(48), 0));
        SendMessageW(window_, WM_SETICON, ICON_BIG,
                     reinterpret_cast<LPARAM>(LoadIconW(instance_, MAKEINTRESOURCEW(1))));
        SendMessageW(window_, WM_SETICON, ICON_SMALL,
                     reinterpret_cast<LPARAM>(LoadIconW(instance_, MAKEINTRESOURCEW(1))));

        addButton_ = makeControl(WC_BUTTONW, tr(L"＋ 添加文件", L"+ Add files"),
                                 BS_OWNERDRAW | WS_TABSTOP, 24, 98, 112, 36, IDC_ADD);
        removeButton_ = makeControl(WC_BUTTONW, tr(L"移除所选", L"Remove"),
                                    BS_OWNERDRAW | WS_TABSTOP, 146, 98, 102, 36, IDC_REMOVE);
        clearButton_ = makeControl(WC_BUTTONW, tr(L"清空列表", L"Clear"),
                                   BS_OWNERDRAW | WS_TABSTOP, 258, 98, 102, 36, IDC_CLEAR);
        summary_ = makeControl(WC_STATICW, tr(L"0 个文件", L"0 files"), SS_RIGHT | SS_CENTERIMAGE,
                               660, 98, 276, 36);

        outputLabel_ = makeControl(WC_STATICW, tr(L"保存到", L"Save to"), SS_LEFT | SS_CENTERIMAGE,
                                   42, 158, 58, 28);
        outputEdit_ = makeControl(WC_EDITW, L"", ES_AUTOHSCROLL | WS_TABSTOP,
                                  108, 158, 620, 30, IDC_OUTPUT);
        SetWindowSubclass(outputEdit_, &App::outputEditProc, 1,
                          reinterpret_cast<DWORD_PTR>(this));
        browseButton_ = makeControl(WC_BUTTONW, tr(L"浏览…", L"Browse…"),
                                    BS_OWNERDRAW | WS_TABSTOP, 828, 156, 88, 32, IDC_BROWSE);
        trimCheck_ = makeControl(WC_BUTTONW, tr(L"同时清理末尾的多余数据", L"Trim trailing data"),
                                 BS_OWNERDRAW | WS_TABSTOP, 42, 200, 340, 24, IDC_TRIM);
        deleteCheck_ = makeControl(WC_BUTTONW, tr(L"成功后删除原文件，仅保留压缩包", L"Delete the original on success"),
                                   BS_OWNERDRAW | WS_TABSTOP, 400, 200, 300, 24, IDC_DELETE_SOURCE);
        threadsButton_ = makeControl(WC_BUTTONW, threadButtonText().c_str(),
                                     BS_OWNERDRAW | WS_TABSTOP, 0, 194, 190, 30, IDC_THREADS);

        list_ = makeControl(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SHOWSELALWAYS | WS_TABSTOP,
                            24, 282, 912, 290, IDC_LIST);
        SetWindowTheme(list_, light_ ? L"Explorer" : L"DarkMode_Explorer", nullptr);
        ListView_SetExtendedListViewStyle(list_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER |
                                                 LVS_EX_LABELTIP | LVS_EX_INFOTIP);
        ListView_SetBkColor(list_, palette_.card);
        ListView_SetTextBkColor(list_, palette_.card);
        ListView_SetTextColor(list_, palette_.text);
        listHeader_ = reinterpret_cast<HWND>(SendMessageW(list_, LVM_GETHEADER, 0, 0));
        if (listHeader_) {
            SetWindowSubclass(listHeader_, &App::headerProc, 1,
                              reinterpret_cast<DWORD_PTR>(this));
        }
        emptyText_ = makeControl(WC_STATICW,
            tr(L"把 ZIP、RAR、7Z 或伪装成 MP4 的文件拖到这里\r\n\r\n也可以点击上方“添加文件”，支持批量和整个文件夹",
               L"Drop ZIP, RAR, 7Z or MP4-disguised files here\r\n\r\nOr click “Add files” — batch and whole folders work"),
            SS_CENTER, 160, 360, 640, 90);
        SendMessageW(emptyText_, WM_SETFONT, reinterpret_cast<WPARAM>(sectionFont_), TRUE);

        status_ = makeControl(WC_STATICW, tr(L"准备就绪 · 源文件始终保持不变", L"Ready · source files are never modified"),
                              SS_LEFT | SS_CENTERIMAGE, 24, 594, 912, 24, IDC_STATUS);
        progress_ = makeControl(PROGRESS_CLASSW, L"", PBS_SMOOTH,
                                24, 624, 912, 6, IDC_PROGRESS);
        SendMessageW(progress_, PBM_SETRANGE, 0, MAKELPARAM(0, 1000));
        SendMessageW(progress_, PBM_SETBARCOLOR, 0, palette_.accent);
        SendMessageW(progress_, PBM_SETBKCOLOR, 0, palette_.border);
        ShowWindow(progress_, SW_HIDE);

        author_ = makeControl(WC_STATICW, L"KILL-STAR SX", SS_LEFT | SS_CENTERIMAGE,
                              24, 662, 200, 28);
        SendMessageW(author_, WM_SETFONT, reinterpret_cast<WPARAM>(smallFont_), TRUE);
        openButton_ = makeControl(WC_BUTTONW, tr(L"打开输出位置", L"Open output"),
                                  BS_OWNERDRAW | WS_TABSTOP, 458, 656, 132, 38, IDC_OPEN);
        cancelButton_ = makeControl(WC_BUTTONW, tr(L"取消", L"Cancel"),
                                    BS_OWNERDRAW | WS_TABSTOP, 602, 656, 84, 38, IDC_CANCEL);
        startButton_ = makeControl(WC_BUTTONW, tr(L"开始批量转换", L"Start batch"),
                                   BS_OWNERDRAW | WS_TABSTOP, 698, 656, 238, 38, IDC_START);

        themeChip_ = makeControl(WC_BUTTONW, themeChipText().c_str(), BS_OWNERDRAW | WS_TABSTOP,
                                 0, 28, 88, 34, IDC_THEME);
        languageChip_ = makeControl(WC_BUTTONW, languageChipText(), BS_OWNERDRAW | WS_TABSTOP,
                                    0, 28, 60, 34, IDC_LANGUAGE);
        aboutButton_ = makeControl(WC_BUTTONW, tr(L"关于", L"About"), BS_OWNERDRAW | WS_TABSTOP,
                                   0, 28, 72, 34, IDC_ABOUT);
        updateButton_ = makeControl(WC_BUTTONW, tr(L"检查更新", L"Check updates"),
                                    BS_OWNERDRAW | WS_TABSTOP, 0, 28, 104, 34, IDC_UPDATE);

        for (HWND control : {addButton_, removeButton_, clearButton_, browseButton_, trimCheck_, deleteCheck_,
                             threadsButton_, openButton_, cancelButton_, startButton_, themeChip_,
                             languageChip_, aboutButton_, updateButton_}) {
            SetWindowSubclass(control, &App::hoverProc, 1, reinterpret_cast<DWORD_PTR>(this));
        }

        EnableWindow(cancelButton_, FALSE);
        EnableWindow(openButton_, FALSE);

        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        column.pszText = const_cast<LPWSTR>(tr(L"文件", L"File"));
        column.cx = scale(330);
        column.iSubItem = 0;
        ListView_InsertColumn(list_, 0, &column);
        column.pszText = const_cast<LPWSTR>(tr(L"大小", L"Size"));
        column.cx = scale(96);
        column.iSubItem = 1;
        ListView_InsertColumn(list_, 1, &column);
        column.pszText = const_cast<LPWSTR>(tr(L"状态", L"State"));
        column.cx = scale(86);
        column.iSubItem = 2;
        ListView_InsertColumn(list_, 2, &column);
        column.pszText = const_cast<LPWSTR>(tr(L"检测结果 / 输出", L"Result / Output"));
        column.cx = scale(400);
        column.iSubItem = 3;
        ListView_InsertColumn(list_, 3, &column);

        DragAcceptFiles(window_, TRUE);
        layoutControls();
        updateButtons();
    }

    void layoutControls() {
        if (!list_) return;
        RECT client{};
        GetClientRect(window_, &client);
        const int width = client.right;
        const int height = client.bottom;
        const int margin = scale(24);
        const int content = std::max(scale(300), width - margin * 2);

        MoveWindow(addButton_, margin, scale(98), scale(112), scale(36), TRUE);
        MoveWindow(removeButton_, margin + scale(122), scale(98), scale(102), scale(36), TRUE);
        MoveWindow(clearButton_, margin + scale(234), scale(98), scale(102), scale(36), TRUE);
        MoveWindow(summary_, width - margin - scale(220), scale(98), scale(220), scale(36), TRUE);

        const int aboutWidth = scale(72);
        const int languageWidth = scale(60);
        const int themeWidth = scale(88);
        const int chipGap = scale(8);
        const int chipsY = scale(28);
        int chipX = width - margin - aboutWidth;
        MoveWindow(aboutButton_, chipX, chipsY, aboutWidth, scale(34), TRUE);
        chipX -= languageWidth + chipGap;
        MoveWindow(languageChip_, chipX, chipsY, languageWidth, scale(34), TRUE);
        chipX -= themeWidth + chipGap;
        MoveWindow(themeChip_, chipX, chipsY, themeWidth, scale(34), TRUE);
        const int updateWidth = scale(104);
        chipX -= updateWidth + chipGap;
        MoveWindow(updateButton_, chipX, chipsY, updateWidth, scale(34), TRUE);

        const int browseWidth = scale(88);
        const int browseX = width - margin - scale(18) - browseWidth;
        MoveWindow(browseButton_, browseX, scale(156), browseWidth, scale(32), TRUE);
        MoveWindow(outputLabel_, margin + scale(18), scale(158), scale(58), scale(28), TRUE);
        const int outputX = margin + scale(84);
        MoveWindow(outputEdit_, outputX, scale(158),
                   std::max(scale(100), browseX - outputX - scale(12)), scale(30), TRUE);
        const int trimWidth = scale(340);
        MoveWindow(trimCheck_, margin + scale(18), scale(200), trimWidth, scale(24), TRUE);
        const int threadsWidth = scale(196);
        const int threadsX = width - margin - scale(18) - threadsWidth;
        MoveWindow(threadsButton_, threadsX, scale(194), threadsWidth, scale(30), TRUE);
        const int deleteX = margin + scale(18) + trimWidth + scale(20);
        const int deleteWidth = std::max(scale(120), threadsX - deleteX - scale(12));
        MoveWindow(deleteCheck_, deleteX, scale(200), deleteWidth, scale(24), TRUE);

        const int listY = scale(282);
        const int listHeight = std::max(scale(100), height - listY - scale(142));
        MoveWindow(list_, margin, listY, content, listHeight, TRUE);
        MoveWindow(emptyText_, margin + scale(40), listY + listHeight / 2 - scale(45),
                   std::max(scale(160), content - scale(80)), scale(90), TRUE);

        const int statusY = height - scale(126);
        MoveWindow(status_, margin, statusY, content, scale(24), TRUE);
        MoveWindow(progress_, margin, statusY + scale(30), content, scale(6), TRUE);
        const int buttonY = height - scale(64);
        MoveWindow(startButton_, width - margin - scale(238), buttonY, scale(238), scale(38), TRUE);
        MoveWindow(cancelButton_, width - margin - scale(334), buttonY, scale(84), scale(38), TRUE);
        MoveWindow(openButton_, width - margin - scale(478), buttonY, scale(132), scale(38), TRUE);
        MoveWindow(author_, margin, buttonY + scale(5), scale(200), scale(28), TRUE);

        const int stateWidth = english() ? scale(126) : scale(92);
        ListView_SetColumnWidth(list_, 0,
                                std::max(scale(180), content - scale(96) - stateWidth - scale(400)));
        ListView_SetColumnWidth(list_, 1, scale(96));
        ListView_SetColumnWidth(list_, 2, stateWidth);
        ListView_SetColumnWidth(list_, 3, scale(400));
        InvalidateRect(window_, nullptr, FALSE);
    }

    void setStatus(const std::wstring& text) { SetWindowTextW(status_, text.c_str()); }

    void updateButtons() {
        EnableWindow(addButton_, !working_);
        EnableWindow(removeButton_, !working_ && ListView_GetSelectedCount(list_) > 0);
        EnableWindow(clearButton_, !working_ && !items_.empty());
        EnableWindow(outputEdit_, !working_);
        EnableWindow(browseButton_, !working_);
        EnableWindow(trimCheck_, !working_);
        EnableWindow(deleteCheck_, !working_);
        EnableWindow(threadsButton_, !working_);
        EnableWindow(updateButton_, true);
        EnableWindow(startButton_, !working_ && hasReadyItems());
        EnableWindow(cancelButton_, working_ && !InterlockedCompareExchange(&cancel_, 0, 0));
        EnableWindow(openButton_, !working_ && selectedOutputAvailable());
        ShowWindow(emptyText_, items_.empty() && !working_ ? SW_SHOW : SW_HIDE);
        std::wstring summary;
        if (items_.empty()) {
            summary = tr(L"0 个文件", L"0 files");
        } else if (english()) {
            summary = std::to_wstring(items_.size()) + L" files · " +
                      std::to_wstring(ListView_GetSelectedCount(list_)) + L" selected";
        } else {
            summary = std::to_wstring(items_.size()) + L" 个文件 · " +
                      std::to_wstring(ListView_GetSelectedCount(list_)) + L" 个已选";
        }
        SetWindowTextW(summary_, summary.c_str());
    }

    bool hasReadyItems() const {
        return std::any_of(items_.begin(), items_.end(), [](const FileItem& item) {
            return item.state == UiState::Ready || item.state == UiState::Failure ||
                   item.state == UiState::Cancelled;
        });
    }

    bool selectedOutputAvailable() const {
        const int selected = ListView_GetNextItem(list_, -1, LVNI_SELECTED);
        if (selected < 0 || static_cast<size_t>(selected) >= items_.size()) return false;
        return isRegularFile(items_[static_cast<size_t>(selected)].output);
    }

    bool alreadyAdded(const std::wstring& path) const {
        return std::any_of(items_.begin(), items_.end(), [&](const FileItem& item) {
            return _wcsicmp(item.path.c_str(), path.c_str()) == 0;
        });
    }

    void classify(FileItem& item) {
        const ziprepair::Layout& layout = item.layout;
        if (!layout.error.empty()) {
            item.state = UiState::Failure;
            item.detail = layout.error;
            return;
        }
        if (ziprepair::formatIsVideo(layout.format)) {
            item.state = UiState::NotArchive;
            item.detail = ziprepair::describeLayout(layout, coreLanguage());
            return;
        }
        if (!layout.repairable()) {
            item.state = UiState::Unsupported;
            item.detail = ziprepair::describeLayout(layout, coreLanguage());
            return;
        }
        item.workBytes = layout.fileSize - layout.archiveStart;
        if (layout.archiveStart == 0) {
            item.state = UiState::NoConversion;
            if (layout.trailingBytes()) {
                item.detail = tr(L"结构正常 · 有多余尾部，可直接使用",
                                 L"Structure OK · trailing data present, usable as-is");
            } else {
                item.detail = tr(L"结构正常 · 无需处理", L"Structure OK · nothing to do");
            }
        } else {
            item.state = UiState::Ready;
            item.detail = ziprepair::describeLayout(layout, coreLanguage());
        }
    }

    void addFiles(const std::vector<std::wstring>& paths) {
        if (working_) return;
        size_t added = 0;
        for (const auto& input : paths) {
            const DWORD attributes = GetFileAttributesW(nativePath(input).c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES) continue;
            if (attributes & FILE_ATTRIBUTE_DIRECTORY) {
                std::vector<std::wstring> children;
                collectSupportedFiles(input, children);
                addFiles(children);
                continue;
            }
            const std::wstring path = normalized(input);
            if (alreadyAdded(path)) continue;

            FileItem item;
            item.path = path;
            item.fileSize = fileSize(path);
            item.layout = ziprepair::inspect(path, coreLanguage(), false);
            classify(item);
            items_.push_back(std::move(item));
            ++added;
        }
        rebuildList();
        if (added) setStatus(tr(L"检测完成，点击“开始批量转换”", L"Inspected — click “Start batch”"));
        updateButtons();
    }

    void rebuildList() {
        ListView_DeleteAllItems(list_);
        for (size_t index = 0; index < items_.size(); ++index) {
            const FileItem& item = items_[index];
            LVITEMW row{};
            row.mask = LVIF_TEXT;
            row.iItem = static_cast<int>(index);
            const std::wstring label = fileNameOf(item.path);
            row.pszText = const_cast<LPWSTR>(label.c_str());
            const int inserted = ListView_InsertItem(list_, &row);
            ListView_SetItemText(list_, inserted, 1,
                const_cast<LPWSTR>(ziprepair::formatSize(item.fileSize).c_str()));
            ListView_SetItemText(list_, inserted, 2,
                const_cast<LPWSTR>(stateText(item.state, language_)));
            ListView_SetItemText(list_, inserted, 3, const_cast<LPWSTR>(item.detail.c_str()));
        }
        updateButtons();
    }

    void refreshItem(size_t index) {
        if (index >= items_.size()) return;
        std::wstring detail;
        UiState state = UiState::Ready;
        size_t runningCount = 0;
        uint64_t copiedTotal = 0;
        uint64_t workTotal = 0;
        std::wstring runningName;
        uint64_t runningCopied = 0;
        uint64_t runningWork = 0;
        {
            EnterCriticalSection(&lock_);
            const FileItem& item = items_[index];
            detail = item.detail;
            state = item.state;
            runningCount = runningCount_;
            copiedTotal = copiedTotal_ > 0 ? static_cast<uint64_t>(copiedTotal_) : 0;
            workTotal = totalWork_ > 0 ? static_cast<uint64_t>(totalWork_) : 0;
            if (runningCount == 1) {
                for (size_t i = 0; i < items_.size(); ++i) {
                    if (items_[i].state == UiState::Running) {
                        runningName = fileName(items_[i].path);
                        runningCopied = items_[i].copiedBytes;
                        runningWork = items_[i].workBytes;
                        break;
                    }
                }
            }
            LeaveCriticalSection(&lock_);
        }
        const int position = workTotal
            ? static_cast<int>((static_cast<long double>(copiedTotal) * 1000.0L) /
                               static_cast<long double>(workTotal))
            : 0;
        SendMessageW(progress_, PBM_SETPOS, std::clamp(position, 0, 1000), 0);
        ListView_SetItemText(list_, static_cast<int>(index), 2,
                             const_cast<LPWSTR>(stateText(state, language_)));
        ListView_SetItemText(list_, static_cast<int>(index), 3,
                             const_cast<LPWSTR>(detail.c_str()));
        if (runningCount > 1) {
            setStatus(tr(L"正在并行处理 ", L"Processing ") + std::to_wstring(runningCount) +
                      tr(L" 个文件 · 已复制 ", L" files · copied ") +
                      ziprepair::formatSize(copiedTotal) + L" / " +
                      ziprepair::formatSize(workTotal));
        } else if (runningCount == 1 && !runningName.empty()) {
            setStatus(tr(L"正在处理 ", L"Processing ") + runningName + L" · " +
                      ziprepair::formatSize(runningCopied) + L" / " +
                      ziprepair::formatSize(runningWork));
        }
        updateButtons();
    }

    void chooseFiles() {
        std::vector<wchar_t> buffer(65536, L'\0');
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = window_;
        dialog.lpstrFilter = english()
            ? L"Archives and disguised files (*.zip;*.mp4;*.rar;*.7z)\0*.zip;*.mp4;*.rar;*.7z\0All files (*.*)\0*.*\0\0"
            : L"压缩包和伪装文件 (*.zip;*.mp4;*.rar;*.7z)\0*.zip;*.mp4;*.rar;*.7z\0所有文件 (*.*)\0*.*\0\0";
        dialog.lpstrFile = buffer.data();
        dialog.nMaxFile = static_cast<DWORD>(buffer.size());
        dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_ALLOWMULTISELECT |
                       OFN_EXPLORER | OFN_DONTADDTORECENT;
        dialog.lpstrTitle = tr(L"选择要检测或修复的文件", L"Choose files to inspect or repair");
        if (!GetOpenFileNameW(&dialog)) return;
        std::vector<std::wstring> paths;
        const wchar_t* cursor = buffer.data();
        const std::wstring first = cursor;
        cursor += first.size() + 1;
        if (*cursor == L'\0') {
            paths.push_back(first);
        } else {
            while (*cursor) {
                paths.push_back(joinPath(first, cursor));
                cursor += wcslen(cursor) + 1;
            }
        }
        addFiles(paths);
    }

    void chooseOutputDirectory() {
        IFileDialog* dialog = nullptr;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&dialog)))) return;
        DWORD options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        dialog->SetTitle(tr(L"选择统一输出目录", L"Choose output folder"));
        if (SUCCEEDED(dialog->Show(window_))) {
            IShellItem* result = nullptr;
            if (SUCCEEDED(dialog->GetResult(&result))) {
                PWSTR path = nullptr;
                if (SUCCEEDED(result->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                    SetWindowTextW(outputEdit_, path);
                    CoTaskMemFree(path);
                }
                result->Release();
            }
        }
        dialog->Release();
    }

    void removeSelected() {
        std::vector<int> selected;
        for (int index = ListView_GetNextItem(list_, -1, LVNI_SELECTED); index >= 0;
             index = ListView_GetNextItem(list_, index, LVNI_SELECTED)) {
            selected.push_back(index);
        }
        for (auto it = selected.rbegin(); it != selected.rend(); ++it) {
            if (*it >= 0 && static_cast<size_t>(*it) < items_.size()) {
                items_.erase(items_.begin() + *it);
            }
        }
        rebuildList();
        setStatus(items_.empty()
            ? tr(L"准备就绪 · 源文件始终保持不变", L"Ready · source files are never modified")
            : tr(L"已移除所选文件", L"Selected files removed"));
    }

    void clearItems() {
        items_.clear();
        ListView_DeleteAllItems(list_);
        SendMessageW(progress_, PBM_SETPOS, 0, 0);
        setStatus(tr(L"准备就绪", L"Ready"));
        updateButtons();
    }

    void startBatch() {
        if (working_) return;
        std::vector<wchar_t> output(static_cast<size_t>(GetWindowTextLengthW(outputEdit_)) + 1, L'\0');
        GetWindowTextW(outputEdit_, output.data(), static_cast<int>(output.size()));
        ziprepair::Options options;
        options.outputDirectory = output.data();
        options.trimTail = trimEnabled_;
        options.deleteSource = deleteSourceEnabled_;
        options.language = coreLanguage();
        options.threads = 0;
        options.threadMode = threadMode_;
        queue_.clear();
        EnterCriticalSection(&lock_);
        int64_t totalWork = 0;
        int64_t copiedTotal = 0;
        for (size_t i = 0; i < items_.size(); ++i) {
            FileItem& item = items_[i];
            if (item.state == UiState::Ready || item.state == UiState::Failure ||
                item.state == UiState::Cancelled) {
                item.state = UiState::Ready;
                item.copiedBytes = 0;
                item.lastPostMs = 0;
                item.detail = tr(L"等待处理", L"Queued");
                item.output.clear();
                if (item.workBytes == 0) item.workBytes = item.fileSize;
                queue_.push_back(i);
            } else if (item.state == UiState::NoConversion) {
                item.copiedBytes = item.workBytes;
            }
            totalWork += static_cast<int64_t>(item.workBytes);
            copiedTotal += static_cast<int64_t>(item.copiedBytes);
        }
        totalWork_ = totalWork;
        copiedTotal_ = copiedTotal;
        runningCount_ = 0;
        LeaveCriticalSection(&lock_);
        if (queue_.empty()) return;

        working_ = true;
        batchStartTick_ = GetTickCount64();
        SendMessageW(progress_, PBM_SETPOS, 0, 0);
        ShowWindow(progress_, SW_SHOW);
        closeWhenDone_ = false;
        InterlockedExchange(&cancel_, 0);
        completed_ = succeeded_ = failed_ = cancelled_ = 0;
        setStatus(tr(L"正在准备转换…", L"Preparing…"));
        rebuildList();
        worker_ = CreateThread(nullptr, 0, &App::workerEntry,
                               new WorkerArguments{this, options}, 0, nullptr);
        if (!worker_) {
            working_ = false;
            ShowWindow(progress_, SW_HIDE);
            setStatus(tr(L"无法启动批量任务", L"Unable to start the batch"));
        }
        updateButtons();
    }

    struct WorkerArguments {
        App* app;
        ziprepair::Options options;
    };

    static DWORD WINAPI workerEntry(LPVOID parameter) {
        WorkerArguments* arguments = static_cast<WorkerArguments*>(parameter);
        arguments->app->worker(arguments->options);
        delete arguments;
        return 0;
    }

    static void batchStarted(void* context, size_t index) {
        auto* app = static_cast<App*>(context);
        EnterCriticalSection(&app->lock_);
        if (index < app->items_.size()) {
            FileItem& item = app->items_[index];
            item.state = UiState::Running;
            item.detail = app->tr(L"正在读取并写入新文件…", L"Reading and writing the new file…");
            item.lastPostMs = 0;
            ++app->runningCount_;
        }
        LeaveCriticalSection(&app->lock_);
        PostMessageW(app->window_, WM_APP_UPDATE, static_cast<WPARAM>(index), 0);
    }

    static void batchProgress(void* context, size_t index, uint64_t copied, uint64_t total) {
        auto* app = static_cast<App*>(context);
        bool post = false;
        EnterCriticalSection(&app->lock_);
        if (index < app->items_.size()) {
            FileItem& item = app->items_[index];
            const int64_t oldWork = static_cast<int64_t>(item.workBytes);
            const int64_t oldCopied = static_cast<int64_t>(item.copiedBytes);
            const uint64_t bounded = std::min(copied, total);
            item.workBytes = total;
            item.copiedBytes = bounded;
            app->totalWork_ += static_cast<int64_t>(total) - oldWork;
            app->copiedTotal_ += static_cast<int64_t>(bounded) - oldCopied;
            const uint64_t now = GetTickCount64();
            if (bounded == total || now - item.lastPostMs >= 100) {
                item.lastPostMs = now;
                post = true;
            }
        }
        LeaveCriticalSection(&app->lock_);
        if (post) PostMessageW(app->window_, WM_APP_UPDATE, static_cast<WPARAM>(index), 0);
    }

    static void batchFinished(void* context, size_t index, const ziprepair::Result& result) {
        auto* app = static_cast<App*>(context);
        EnterCriticalSection(&app->lock_);
        if (index < app->items_.size()) {
            FileItem& item = app->items_[index];
            if (item.state == UiState::Running && app->runningCount_ > 0) --app->runningCount_;
            const int64_t oldCopied = static_cast<int64_t>(item.copiedBytes);
            item.output = result.output;
            item.detail = result.message;
            item.layout = result.layout;
            item.layout.entries.clear();
            item.layout.entries.shrink_to_fit();
            if (result.status == ziprepair::Status::Success) {
                item.state = UiState::Success;
                item.copiedBytes = item.workBytes;
                ++app->succeeded_;
            } else if (result.status == ziprepair::Status::NoConversion) {
                item.state = UiState::NoConversion;
                item.copiedBytes = item.workBytes;
            } else if (result.status == ziprepair::Status::Cancelled) {
                item.state = UiState::Cancelled;
                ++app->cancelled_;
            } else {
                item.state = UiState::Failure;
                ++app->failed_;
            }
            app->copiedTotal_ += static_cast<int64_t>(item.copiedBytes) - oldCopied;
            ++app->completed_;
        }
        LeaveCriticalSection(&app->lock_);
        PostMessageW(app->window_, WM_APP_UPDATE, static_cast<WPARAM>(index), 0);
    }

    static bool batchCancelled(void* context) {
        auto* app = static_cast<App*>(context);
        return InterlockedCompareExchange(&app->cancel_, 0, 0) != 0;
    }

    void worker(const ziprepair::Options& options) {
        std::vector<std::wstring> paths;
        paths.reserve(queue_.size());
        for (const size_t index : queue_) paths.push_back(items_[index].path);
        ziprepair::BatchCallbacks callbacks;
        callbacks.context = this;
        callbacks.started = &App::batchStarted;
        callbacks.progress = &App::batchProgress;
        callbacks.finished = &App::batchFinished;
        callbacks.cancelled = &App::batchCancelled;
        ziprepair::convertBatch(paths, options, callbacks);
        PostMessageW(window_, WM_APP_FINISHED, 0, 0);
    }

    void finishBatch() {
        if (worker_) {
            WaitForSingleObject(worker_, INFINITE);
            CloseHandle(worker_);
            worker_ = nullptr;
        }
        working_ = false;
        const uint64_t elapsedMs = GetTickCount64() - batchStartTick_;
        const uint64_t tenths = (elapsedMs + 50) / 100;
        const std::wstring elapsed = std::to_wstring(tenths / 10) + L"." +
                                     std::to_wstring(tenths % 10);
        std::wstring summary;
        if (english()) {
            summary = L"Finished · succeeded " + std::to_wstring(succeeded_) + L" · failed " +
                      std::to_wstring(failed_);
            if (cancelled_) summary += L" · cancelled " + std::to_wstring(cancelled_);
            summary += L" · " + std::to_wstring(completed_) + L" total · " + elapsed + L" s";
        } else {
            summary = L"处理结束 · 成功 " + std::to_wstring(succeeded_) + L" · 失败 " +
                      std::to_wstring(failed_);
            if (cancelled_) summary += L" · 取消 " + std::to_wstring(cancelled_);
            summary += L" · 共 " + std::to_wstring(completed_) + L" 个 · 用时 " + elapsed + L" 秒";
        }
        setStatus(summary);
        updateButtons();
        ShowWindow(progress_, SW_HIDE);
        if (closeWhenDone_) DestroyWindow(window_);
    }

    void openOutput() {
        const int selected = ListView_GetNextItem(list_, -1, LVNI_SELECTED);
        std::wstring target;
        if (selected >= 0 && static_cast<size_t>(selected) < items_.size()) {
            target = items_[static_cast<size_t>(selected)].output;
        }
        if (isRegularFile(target)) {
            const std::wstring arguments = L"/select,\"" + target + L"\"";
            ShellExecuteW(window_, L"open", L"explorer.exe", arguments.c_str(), nullptr, SW_SHOWNORMAL);
            return;
        }
        std::vector<wchar_t> output(static_cast<size_t>(GetWindowTextLengthW(outputEdit_)) + 1, L'\0');
        GetWindowTextW(outputEdit_, output.data(), static_cast<int>(output.size()));
        if (*output.data()) ShellExecuteW(window_, L"open", output.data(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    HoverState& hoverStateFor(HWND hwnd) {
        for (auto& state : hoverStates_) {
            if (state.window == hwnd) return state;
        }
        hoverStates_.push_back(HoverState{hwnd, 0.0f, false, false});
        return hoverStates_.back();
    }

    float hoverAmount(HWND hwnd) const {
        for (const auto& state : hoverStates_) {
            if (state.window == hwnd) return state.value;
        }
        return 0.0f;
    }

    void setHover(HWND hwnd, bool hot) {
        HoverState& state = hoverStateFor(hwnd);
        if (state.hot == hot) return;
        state.hot = hot;
        if (!state.animating) {
            state.animating = true;
            SetTimer(hwnd, kHoverTimer, 16, nullptr);
        }
    }

    bool stepHover(HWND hwnd) {
        HoverState& state = hoverStateFor(hwnd);
        const float target = state.hot ? 1.0f : 0.0f;
        if (state.value < target) state.value = std::min(target, state.value + 0.18f);
        if (state.value > target) state.value = std::max(target, state.value - 0.18f);
        InvalidateRect(hwnd, nullptr, FALSE);
        if (state.value == target) {
            state.animating = false;
            KillTimer(hwnd, kHoverTimer);
            return false;
        }
        return true;
    }

    void forgetHover(HWND hwnd) {
        for (size_t i = 0; i < hoverStates_.size(); ++i) {
            if (hoverStates_[i].window == hwnd) {
                KillTimer(hwnd, kHoverTimer);
                KillTimer(hwnd, kToggleTimer);
                hoverStates_.erase(hoverStates_.begin() + static_cast<ptrdiff_t>(i));
                return;
            }
        }
    }

    static LRESULT CALLBACK hoverProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                      UINT_PTR, DWORD_PTR refData) {
        App* self = reinterpret_cast<App*>(refData);
        switch (message) {
            case WM_MOUSEMOVE:
                if (self && IsWindowEnabled(hwnd)) {
                    self->setHover(hwnd, true);
                    TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
                    TrackMouseEvent(&track);
                }
                break;
            case WM_MOUSELEAVE:
                if (self) self->setHover(hwnd, false);
                break;
            case WM_TIMER:
                if (self && wParam == kHoverTimer) {
                    self->stepHover(hwnd);
                    return 0;
                }
                if (self && wParam == kToggleTimer && hwnd == self->trimCheck_) {
                    self->stepToggle();
                    return 0;
                }
                if (self && wParam == kToggleTimer && hwnd == self->deleteCheck_) {
                    self->stepDeleteToggle();
                    return 0;
                }
                break;
            case WM_NCDESTROY:
                if (self) self->forgetHover(hwnd);
                RemoveWindowSubclass(hwnd, &App::hoverProc, 1);
                break;
            default:
                break;
        }
        return DefSubclassProc(hwnd, message, wParam, lParam);
    }

    void toggleTrim() {
        trimEnabled_ = !trimEnabled_;
        if (trimCheck_) {
            SetTimer(trimCheck_, kToggleTimer, 16, nullptr);
            InvalidateRect(trimCheck_, nullptr, FALSE);
        }
    }

    void stepToggle() {
        if (!trimCheck_) return;
        const float target = trimEnabled_ ? 1.0f : 0.0f;
        if (togglePos_ < target) togglePos_ = std::min(target, togglePos_ + 0.2f);
        if (togglePos_ > target) togglePos_ = std::max(target, togglePos_ - 0.2f);
        InvalidateRect(trimCheck_, nullptr, FALSE);
        if (togglePos_ == target) KillTimer(trimCheck_, kToggleTimer);
    }

    void toggleDeleteSource() {
        deleteSourceEnabled_ = !deleteSourceEnabled_;
        storeDword(kDeleteSourceValue, deleteSourceEnabled_ ? 1 : 0);
        if (deleteCheck_) {
            SetTimer(deleteCheck_, kToggleTimer, 16, nullptr);
            InvalidateRect(deleteCheck_, nullptr, FALSE);
        }
    }

    void stepDeleteToggle() {
        if (!deleteCheck_) return;
        const float target = deleteSourceEnabled_ ? 1.0f : 0.0f;
        if (deleteTogglePos_ < target) deleteTogglePos_ = std::min(target, deleteTogglePos_ + 0.2f);
        if (deleteTogglePos_ > target) deleteTogglePos_ = std::max(target, deleteTogglePos_ - 0.2f);
        InvalidateRect(deleteCheck_, nullptr, FALSE);
        if (deleteTogglePos_ == target) KillTimer(deleteCheck_, kToggleTimer);
    }

    bool edgeRunsElevated() const {
        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE) return false;
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        bool elevated = false;
        if (Process32FirstW(snapshot, &entry)) {
            do {
                if (lstrcmpiW(entry.szExeFile, L"msedge.exe") != 0) continue;
                HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                                             entry.th32ProcessID);
                if (!process) continue;
                HANDLE token = nullptr;
                if (OpenProcessToken(process, TOKEN_QUERY, &token)) {
                    TOKEN_ELEVATION state{};
                    DWORD size = sizeof(state);
                    if (GetTokenInformation(token, TokenElevation, &state, sizeof(state), &size) &&
                        state.TokenIsElevated) {
                        elevated = true;
                    }
                    CloseHandle(token);
                }
                CloseHandle(process);
                if (elevated) break;
            } while (Process32NextW(snapshot, &entry));
        }
        CloseHandle(snapshot);
        return elevated;
    }

    void copyTextToClipboard(const std::wstring& text) {
        if (!OpenClipboard(window_)) return;
        EmptyClipboard();
        const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (memory) {
            void* target = GlobalLock(memory);
            if (target) {
                std::memcpy(target, text.c_str(), bytes);
                GlobalUnlock(memory);
                if (!SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
            } else {
                GlobalFree(memory);
            }
        }
        CloseClipboard();
    }

    // ---------- 检查更新 ----------
    static std::wstring trimWide(std::wstring text) {
        const wchar_t* space = L" \t\r\n";
        const size_t first = text.find_first_not_of(space);
        if (first == std::wstring::npos) return L"";
        const size_t last = text.find_last_not_of(space);
        return text.substr(first, last - first + 1);
    }

    // Extracts the "tag_name" string value from the first GitHub release JSON object.
    static bool parseTagName(const std::string& json, std::wstring& tag) {
        const size_t key = json.find("\"tag_name\"");
        if (key == std::string::npos) return false;
        size_t pos = json.find(':', key + 10);
        if (pos == std::string::npos) return false;
        ++pos;
        while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\n' || json[pos] == '\r')) ++pos;
        if (pos >= json.size() || json[pos] != '"') return false;
        ++pos;
        std::string value;
        while (pos < json.size() && json[pos] != '"') {
            if (json[pos] == '\\' && pos + 1 < json.size()) {
                ++pos;
                if (json[pos] == 'u' && pos + 4 < json.size()) {
                    unsigned code = 0;
                    for (int i = 1; i <= 4; ++i) {
                        const char c = json[pos + i];
                        code <<= 4;
                        if (c >= '0' && c <= '9') code |= static_cast<unsigned>(c - '0');
                        else if (c >= 'a' && c <= 'f') code |= static_cast<unsigned>(c - 'a' + 10);
                        else if (c >= 'A' && c <= 'F') code |= static_cast<unsigned>(c - 'A' + 10);
                        else return false;
                    }
                    value += static_cast<char>(code & 0xFF);
                    pos += 4;
                } else {
                    value += json[pos];
                }
            } else {
                value += json[pos];
            }
            ++pos;
        }
        if (pos >= json.size()) return false;
        const int length = MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
        if (length <= 0) return false;
        tag.assign(static_cast<size_t>(length), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), tag.data(), length);
        tag = trimWide(tag);
        return !tag.empty();
    }

    // Parses "v2.3.1", "2.4" or "2.3.0-beta" into numeric components; trailing text is ignored.
    static bool parseVersion(const std::wstring& text, std::vector<unsigned>& parts) {
        parts.clear();
        std::wstring value = trimWide(text);
        if (!value.empty() && (value[0] == L'v' || value[0] == L'V')) value.erase(0, 1);
        size_t pos = 0;
        while (pos < value.size()) {
            if (value[pos] < L'0' || value[pos] > L'9') break;
            unsigned number = 0;
            while (pos < value.size() && value[pos] >= L'0' && value[pos] <= L'9') {
                number = number * 10 + static_cast<unsigned>(value[pos] - L'0');
                ++pos;
            }
            parts.push_back(number);
            if (pos < value.size() && value[pos] == L'.') {
                ++pos;
            } else {
                break;
            }
        }
        while (!parts.empty() && parts.back() == 0) parts.pop_back();
        return !parts.empty();
    }

    static int compareVersions(const std::wstring& left, const std::wstring& right) {
        std::vector<unsigned> a, b;
        if (!parseVersion(left, a) || !parseVersion(right, b)) return 0;
        const size_t count = std::max(a.size(), b.size());
        for (size_t i = 0; i < count; ++i) {
            const unsigned x = i < a.size() ? a[i] : 0;
            const unsigned y = i < b.size() ? b[i] : 0;
            if (x != y) return x < y ? -1 : 1;
        }
        return 0;
    }

    static std::wstring compactVersion(const std::wstring& tag) {
        std::wstring value = tag;
        if (!value.empty() && (value[0] == L'v' || value[0] == L'V')) value.erase(0, 1);
        return value;
    }

    void setUpdateStatus(UpdateState state, const std::wstring& text) {
        updateState_ = state;
        updateStatusText_ = text;
        if (about_ && aboutStatus_) {
            SetWindowTextW(aboutStatus_, updateStatusText_.c_str());
            InvalidateRect(aboutStatus_, nullptr, TRUE);
        }
        if (about_) updateAboutStatus();
        if (window_) {
            SetWindowTextW(updateButton_, updateState_ == UpdateState::Available
                ? tr(L"有新版本", L"Update available") : tr(L"检查更新", L"Check updates"));
            InvalidateRect(updateButton_, nullptr, FALSE);
        }
    }

    void updateAboutStatus() {
        if (!about_ || !aboutStatus_) return;
        SetWindowTextW(aboutStatus_, updateStatusText_.c_str());
        if (aboutUpdateButton_) {
            SetWindowTextW(aboutUpdateButton_,
                           updateState_ == UpdateState::Available ? tr(L"打开下载页", L"Open download page")
                                                                  : tr(L"检查更新", L"Check for updates"));
            InvalidateRect(aboutUpdateButton_, nullptr, FALSE);
        }
    }

    struct UpdateRequest {
        App* app = nullptr;
        bool manual = false;
    };

    static DWORD WINAPI updateThreadEntry(LPVOID parameter) {
        UpdateRequest* request = static_cast<UpdateRequest*>(parameter);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        request->app->checkUpdatesOnWorker(request->manual);
        delete request;
        return 0;
    }

    void startUpdateCheck(bool manual) {
        if (updateChecking_) {
            if (manual) {
                setUpdateStatus(UpdateState::Checking,
                                tr(L"正在检查更新…", L"Checking for updates…"));
            }
            return;
        }
        updateChecking_ = true;
        setUpdateStatus(UpdateState::Checking,
                        tr(L"正在检查更新…", L"Checking for updates…"));
        updateWorker_ = CreateThread(nullptr, 0, &updateThreadEntry,
                                     new UpdateRequest{this, manual}, 0, nullptr);
        if (!updateWorker_) {
            updateChecking_ = false;
            setUpdateStatus(UpdateState::Failed,
                            tr(L"无法启动更新检查", L"Unable to start the update check"));
        }
    }

    void CheckForUpdates(bool manual) { startUpdateCheck(manual); }

    void checkUpdatesOnWorker(bool manual) {
        std::string body;
        std::wstring tag;
        UpdateState state = UpdateState::Failed;
        std::wstring message;
        bool published = false;
        bool ok = fetchLatestRelease(body);
        if (ok && parseTagName(body, tag) && !tag.empty()) {
            published = true;
        } else {
            tag.clear();
            ok = fetchReleaseAtom(tag, published);
        }
        if (ok && published && !tag.empty()) {
            latestVersion_ = compactVersion(tag);
            const int order = compareVersions(latestVersion_, kAppVersion);
            if (order > 0) {
                state = UpdateState::Available;
                latestReleaseUrl_ = kReleasesPageUrl;
                message = english()
                    ? L"New version " + latestVersion_ + L" is available (you have " + std::wstring(kAppVersion) + L")"
                    : L"发现新版本 " + latestVersion_ + L"（当前 " + std::wstring(kAppVersion) + L"）";
            } else {
                state = UpdateState::UpToDate;
                message = english()
                    ? L"You are up to date (" + std::wstring(kAppVersion) + L")"
                    : L"已是最新版本（" + std::wstring(kAppVersion) + L"）";
            }
        } else if (ok) {
            // The repository has no published release or tag yet. Report that honestly
            // instead of claiming the running build is the latest.
            state = UpdateState::Unpublished;
            message = english()
                ? L"GitHub has no published release yet"
                : L"GitHub 上还没有已发布的版本";
        } else {
            state = UpdateState::Failed;
            message = english()
                ? L"Could not check for updates. Check your network connection."
                : L"检查更新失败，请检查网络连接后重试";
        }
        updateResultMessage_ = message;
        updateChecking_ = false;
        PostMessageW(window_, WM_APP_UPDATE_CHECK, static_cast<WPARAM>(state), 0);
        (void)manual;
    }

    // Fallback when the unauthenticated GitHub API is rate-limited: the public Atom
    // feed is not subject to API quotas. Returns the newest tag, or an empty string.
    bool fetchReleaseAtom(std::wstring& tag, bool& published) {
        tag.clear();
        published = false;
        HINTERNET session = WinHttpOpen(kUserAgent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!session) {
            session = WinHttpOpen(kUserAgent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        }
        if (!session) return false;
        WinHttpSetTimeouts(session, 5000, 5000, 8000, 8000);
        HINTERNET connect = WinHttpConnect(session, L"github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (!connect) {
            WinHttpCloseHandle(session);
            return false;
        }
        bool ok = false;
        for (const wchar_t* path : {L"/KILLSTARSX/ZipRepairDesk/releases.atom",
                                    L"/KILLSTARSX/ZipRepairDesk/tags.atom"}) {
            HINTERNET request = WinHttpOpenRequest(connect, L"GET", path, nullptr,
                                                   WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                   WINHTTP_FLAG_SECURE);
            if (!request) continue;
            WinHttpAddRequestHeaders(request, L"Accept: application/atom+xml\r\n", static_cast<DWORD>(-1),
                                     WINHTTP_ADDREQ_FLAG_ADD);
            WinHttpAddRequestHeaders(request, L"User-Agent: ZipRepairDesk\r\n", static_cast<DWORD>(-1),
                                     WINHTTP_ADDREQ_FLAG_ADD);
            if (WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(request, nullptr)) {
                DWORD status = 0;
                DWORD statusSize = sizeof(status);
                WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
                if (status == 200) {
                    std::string xml;
                    DWORD available = 0;
                    bool complete = true;
                    while (WinHttpQueryDataAvailable(request, &available) && available > 0) {
                        if (xml.size() + available > 512 * 1024) { complete = false; break; }
                        std::string chunk(available, '\0');
                        DWORD got = 0;
                        if (!WinHttpReadData(request, chunk.data(), available, &got) || got == 0) {
                            complete = false;
                            break;
                        }
                        xml.append(chunk.data(), got);
                    }
                    if (complete) {
                        if (extractFirstEntryId(xml, tag)) {
                            published = true;
                            ok = true;
                            WinHttpCloseHandle(request);
                            break;
                        }
                        // A feed with no <entry> means the repository has no releases
                        // or tags yet; the check succeeds but reports "unpublished".
                        if (xml.find("<entry") == std::string::npos) {
                            ok = true;
                            WinHttpCloseHandle(request);
                            break;
                        }
                    }
                }
            }
            WinHttpCloseHandle(request);
        }
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        return ok;
    }

    // Atom entries look like <entry><id>tag:github.com,2008:Repository/123/v2.3.0</id>...
    // The first entry is the newest release/tag. A feed without entries is valid and
    // simply means nothing has been published; fetchReleaseAtom treats that as up to date.
    static bool extractFirstEntryId(const std::string& xml, std::wstring& tag) {
        tag.clear();
        const size_t entry = xml.find("<entry");
        if (entry == std::string::npos) return false;
        const size_t idStart = xml.find("<id>", entry);
        if (idStart == std::string::npos) return false;
        const size_t idEnd = xml.find("</id>", idStart);
        if (idEnd == std::string::npos) return false;
        std::string id = xml.substr(idStart + 4, idEnd - idStart - 4);
        // The tag is the last path component of the entry id.
        const size_t slash = id.find_last_of('/');
        std::string name = slash == std::string::npos ? id : id.substr(slash + 1);
        // Strip URL-encoded characters such as %2F if any; tags here are plain.
        while (!name.empty() && (name.back() == '\r' || name.back() == '\n' || name.back() == ' ')) name.pop_back();
        if (name.empty()) return false;
        const int length = MultiByteToWideChar(CP_UTF8, 0, name.data(), static_cast<int>(name.size()), nullptr, 0);
        if (length <= 0) return false;
        tag.assign(static_cast<size_t>(length), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, name.data(), static_cast<int>(name.size()), tag.data(), length);
        tag = trimWide(tag);
        return !tag.empty();
    }

    // Minimal HTTPS GET using WinHTTP; follows redirects, requires HTTP 200, caps the body.
    bool fetchLatestRelease(std::string& body) {
        const wchar_t* agent = kUserAgent;
        HINTERNET session = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!session) {
            session = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        }
        if (!session) return false;
        WinHttpSetTimeouts(session, 5000, 5000, 8000, 8000);
        HINTERNET connect = WinHttpConnect(session, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (!connect) {
            WinHttpCloseHandle(session);
            return false;
        }
        HINTERNET request = WinHttpOpenRequest(connect, L"GET",
                                               L"/repos/KILLSTARSX/ZipRepairDesk/releases/latest",
                                               nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                               WINHTTP_FLAG_SECURE);
        bool ok = false;
        if (request) {
            WinHttpAddRequestHeaders(request, L"Accept: application/vnd.github+json\r\n", static_cast<DWORD>(-1),
                                     WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
            WinHttpAddRequestHeaders(request, L"User-Agent: ZipRepairDesk\r\n", static_cast<DWORD>(-1),
                                     WINHTTP_ADDREQ_FLAG_ADD);
            if (WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(request, nullptr)) {
                DWORD status = 0;
                DWORD statusSize = sizeof(status);
                WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
                if (status == 200) {
                    DWORD available = 0;
                    body.clear();
                    bool complete = true;
                    while (WinHttpQueryDataAvailable(request, &available) && available > 0) {
                        if (body.size() + available > 256 * 1024) { complete = false; break; }
                        std::string chunk(available, '\0');
                        DWORD got = 0;
                        if (!WinHttpReadData(request, chunk.data(), available, &got) || got == 0) {
                            complete = false;
                            break;
                        }
                        body.append(chunk.data(), got);
                    }
                    ok = complete && !body.empty();
                }
            }
            WinHttpCloseHandle(request);
        }
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        return ok;
    }

    void openExternalUrl(const wchar_t* url) {
        if (edgeRunsElevated()) {
            std::wstring message =
                tr(L"检测到以管理员身份运行的 Microsoft Edge。\n\n"
                   L"请先完全退出 Edge（包括托盘图标），再点一次链接。\n"
                   L"链接已复制，也可以直接粘贴到浏览器打开：\n\n",
                   L"Microsoft Edge is running as administrator.\n\n"
                   L"Fully quit Edge (including its tray icon), then click the link again.\n"
                   L"The link has been copied; you can also paste it into a browser:\n\n");
            message += url;
            copyTextToClipboard(url);
            MessageBoxW(about_ ? about_ : window_, message.c_str(),
                        tr(L"打开链接", L"Open link"), MB_OK | MB_ICONINFORMATION);
            return;
        }
        // Let the shell resolve the registered browser directly. Starting a new
        // explorer.exe process for a URL can fail with STATUS_DLL_INIT_FAILED.
        const HINSTANCE launched =
            ShellExecuteW(window_, L"open", url, nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(launched) <= 32) {
            const std::wstring arguments = L"url.dll,FileProtocolHandler \"" + std::wstring(url) + L"\"";
            ShellExecuteW(window_, L"open", L"rundll32.exe", arguments.c_str(), nullptr, SW_SHOWNORMAL);
        }
    }

    RECT aboutLinkHitRect() {
        RECT rect{scale(34), scale(282), scale(34), scale(282)};
        if (!about_) return rect;
        HDC dc = GetDC(about_);
        if (!dc) return rect;
        HGDIOBJ old = SelectObject(dc, uiFont_);
        SIZE size{};
        GetTextExtentPoint32W(dc, kRepoDisplay, lstrlenW(kRepoDisplay), &size);
        SelectObject(dc, old);
        ReleaseDC(about_, dc);
        rect.right = rect.left + size.cx;
        rect.bottom = rect.top + size.cy;
        InflateRect(&rect, scale(2), scale(2));
        return rect;
    }

    void drawAboutLink(HDC dc) {
        if (!about_) return;
        SetBkMode(dc, TRANSPARENT);
        HGDIOBJ oldFont = SelectObject(dc, uiFont_);
        SetTextColor(dc, palette_.accent);
        const int x = scale(34);
        const int y = scale(282);
        const int length = lstrlenW(kRepoDisplay);
        TextOutW(dc, x, y, kRepoDisplay, length);
        if (aboutLinkHover_) {
            SIZE size{};
            GetTextExtentPoint32W(dc, kRepoDisplay, length, &size);
            HPEN pen = CreatePen(PS_SOLID, 1, palette_.accent);
            HGDIOBJ oldPen = SelectObject(dc, pen);
            MoveToEx(dc, x, y + size.cy + scale(1), nullptr);
            LineTo(dc, x + size.cx, y + size.cy + scale(1));
            SelectObject(dc, oldPen);
            DeleteObject(pen);
        }
        SelectObject(dc, oldFont);
    }

    void drawButton(const DRAWITEMSTRUCT& draw) {
        FillRect(draw.hDC, const_cast<LPRECT>(&draw.rcItem), windowBrush_);
        const int id = static_cast<int>(draw.CtlID);
        wchar_t text[128]{};
        GetWindowTextW(draw.hwndItem, text, 128);
        const bool disabled = (draw.itemState & ODS_DISABLED) != 0;
        const bool pressed = (draw.itemState & ODS_SELECTED) != 0;
        const bool primary = id == IDC_START || id == IDOK;
        const float hot = hoverAmount(draw.hwndItem);
        COLORREF fill = primary ? palette_.accent : palette_.secondary;
        COLORREF ink = primary ? RGB(255, 255, 255) : palette_.text;
        if (!disabled && !pressed) {
            fill = primary ? blendColor(palette_.accent, palette_.accentPressed, hot * 0.55f)
                           : blendColor(palette_.secondary, palette_.border, hot);
        }
        if (!disabled && pressed) fill = primary ? palette_.accentPressed : palette_.border;
        if (disabled) {
            fill = palette_.disabledFill;
            ink = palette_.disabledInk;
        }
        HBRUSH brush = CreateSolidBrush(fill);
        HPEN pen = CreatePen(PS_SOLID, 1, primary ? fill : palette_.border);
        HGDIOBJ oldBrush = SelectObject(draw.hDC, brush);
        HGDIOBJ oldPen = SelectObject(draw.hDC, pen);
        RoundRect(draw.hDC, draw.rcItem.left, draw.rcItem.top, draw.rcItem.right,
                  draw.rcItem.bottom, scale(10), scale(10));
        SelectObject(draw.hDC, oldBrush);
        SelectObject(draw.hDC, oldPen);
        DeleteObject(brush);
        DeleteObject(pen);
        SetBkMode(draw.hDC, TRANSPARENT);
        SetTextColor(draw.hDC, ink);
        SelectObject(draw.hDC, uiFont_);
        DrawTextW(draw.hDC, text, -1, const_cast<LPRECT>(&draw.rcItem),
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        if ((draw.itemState & ODS_FOCUS) && !disabled) {
            RECT focus = draw.rcItem;
            InflateRect(&focus, -scale(3), -scale(3));
            HPEN focusPen = CreatePen(PS_DOT, 1, primary ? RGB(255, 255, 255) : palette_.muted);
            HGDIOBJ old = SelectObject(draw.hDC, focusPen);
            SelectObject(draw.hDC, GetStockObject(HOLLOW_BRUSH));
            RoundRect(draw.hDC, focus.left, focus.top, focus.right, focus.bottom,
                      scale(7), scale(7));
            SelectObject(draw.hDC, old);
            DeleteObject(focusPen);
        }
    }

    void drawChip(const DRAWITEMSTRUCT& draw) {
        FillRect(draw.hDC, const_cast<LPRECT>(&draw.rcItem),
                 draw.CtlID == IDC_THREADS ? cardBrush_ : windowBrush_);
        wchar_t text[64]{};
        GetWindowTextW(draw.hwndItem, text, 64);
        const bool disabled = (draw.itemState & ODS_DISABLED) != 0;
        const bool pressed = (draw.itemState & ODS_SELECTED) != 0;
        const float hot = hoverAmount(draw.hwndItem);
        COLORREF fill = pressed ? palette_.border
                                : blendColor(palette_.secondary, palette_.border, hot);
        COLORREF ink = palette_.text;
        if (disabled) {
            fill = palette_.disabledFill;
            ink = palette_.disabledInk;
        }
        HBRUSH brush = CreateSolidBrush(fill);
        HPEN pen = CreatePen(PS_SOLID, 1, palette_.border);
        HGDIOBJ oldBrush = SelectObject(draw.hDC, brush);
        HGDIOBJ oldPen = SelectObject(draw.hDC, pen);
        RoundRect(draw.hDC, draw.rcItem.left, draw.rcItem.top, draw.rcItem.right,
                  draw.rcItem.bottom, draw.rcItem.bottom - draw.rcItem.top,
                  draw.rcItem.bottom - draw.rcItem.top);
        SelectObject(draw.hDC, oldBrush);
        SelectObject(draw.hDC, oldPen);
        DeleteObject(brush);
        DeleteObject(pen);
        SetBkMode(draw.hDC, TRANSPARENT);
        SetTextColor(draw.hDC, ink);
        SelectObject(draw.hDC, uiFont_);
        DrawTextW(draw.hDC, text, -1, const_cast<LPRECT>(&draw.rcItem),
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    void drawToggle(const DRAWITEMSTRUCT& draw, float position, const wchar_t* labelText) {
        const bool enabled = (draw.itemState & ODS_DISABLED) == 0;
        const RECT rect = draw.rcItem;
        FillRect(draw.hDC, const_cast<LPRECT>(&draw.rcItem), cardBrush_);
        const int trackHeight = scale(20);
        const int trackWidth = scale(38);
        RECT track{rect.left, rect.top + (rect.bottom - rect.top - trackHeight) / 2,
                   rect.left + trackWidth, rect.top + (rect.bottom - rect.top + trackHeight) / 2};
        const COLORREF trackColor = enabled ? blendColor(palette_.trackOff, palette_.accent, position)
                                            : palette_.trackOff;
        HBRUSH brush = CreateSolidBrush(trackColor);
        HPEN pen = CreatePen(PS_SOLID, 1, trackColor);
        HGDIOBJ oldBrush = SelectObject(draw.hDC, brush);
        HGDIOBJ oldPen = SelectObject(draw.hDC, pen);
        RoundRect(draw.hDC, track.left, track.top, track.right, track.bottom,
                  trackHeight, trackHeight);
        SelectObject(draw.hDC, oldBrush);
        SelectObject(draw.hDC, oldPen);
        DeleteObject(brush);
        DeleteObject(pen);

        const int pad = scale(2);
        const int knobSize = trackHeight - pad * 2;
        const int travel = trackWidth - pad * 2 - knobSize;
        const int knobLeft = track.left + pad + static_cast<int>(static_cast<float>(travel) * position + 0.5f);
        RECT knob{knobLeft, track.top + pad, knobLeft + knobSize, track.top + pad + knobSize};
        brush = CreateSolidBrush(RGB(255, 255, 255));
        pen = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
        oldBrush = SelectObject(draw.hDC, brush);
        oldPen = SelectObject(draw.hDC, pen);
        Ellipse(draw.hDC, knob.left, knob.top, knob.right, knob.bottom);
        SelectObject(draw.hDC, oldBrush);
        SelectObject(draw.hDC, oldPen);
        DeleteObject(brush);
        DeleteObject(pen);

        SetBkMode(draw.hDC, TRANSPARENT);
        SetTextColor(draw.hDC, enabled ? palette_.text : palette_.muted);
        SelectObject(draw.hDC, uiFont_);
        RECT label{track.right + scale(10), rect.top, rect.right, rect.bottom};
        DrawTextW(draw.hDC, labelText, -1, &label,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        if ((draw.itemState & ODS_FOCUS) && enabled) {
            RECT focus = label;
            InflateRect(&focus, -scale(2), -scale(2));
            DrawFocusRect(draw.hDC, &focus);
        }
    }

    void paint() {
        PAINTSTRUCT paint{};
        HDC screen = BeginPaint(window_, &paint);
        RECT client{};
        GetClientRect(window_, &client);
        const int width = client.right;
        const int height = client.bottom;
        HDC dc = CreateCompatibleDC(screen);
        HBITMAP bitmap = CreateCompatibleBitmap(screen, width, height);
        HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
        FillRect(dc, &client, windowBrush_);

        const int margin = scale(24);
        if (headerIcon_) {
            DrawIconEx(dc, margin, scale(20), headerIcon_, scale(48), scale(48),
                       0, nullptr, DI_NORMAL);
        }
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, palette_.text);
        SelectObject(dc, titleFont_);
        RECT title{margin + scale(64), scale(20), width - margin - scale(260), scale(50)};
        DrawTextW(dc, windowTitle(), -1, &title, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        SetTextColor(dc, palette_.muted);
        SelectObject(dc, smallFont_);
        RECT subtitle{margin + scale(65), scale(53), width - margin - scale(240), scale(77)};
        DrawTextW(dc,
                  tr(L"识别伪装压缩包、切除视频前缀，恢复 ZIP / RAR / 7Z · 支持 ZIP64 与批量处理",
                     L"Detects disguised archives, strips video prefixes, restores ZIP / RAR / 7Z · ZIP64 and batch ready"),
                  -1, &subtitle, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        RECT card{margin, scale(148), width - margin, scale(238)};
        HBRUSH cardBrush = CreateSolidBrush(palette_.card);
        HPEN border = CreatePen(PS_SOLID, 1, palette_.border);
        SelectObject(dc, cardBrush);
        SelectObject(dc, border);
        RoundRect(dc, card.left, card.top, card.right, card.bottom, scale(16), scale(16));
        DeleteObject(cardBrush);
        DeleteObject(border);

        SetTextColor(dc, palette_.text);
        SelectObject(dc, sectionFont_);
        RECT listTitle{margin, scale(252), margin + scale(180), scale(276)};
        DrawTextW(dc, tr(L"文件列表", L"Files"), -1, &listTitle,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        RECT edit{};
        GetWindowRect(outputEdit_, &edit);
        MapWindowPoints(nullptr, window_, reinterpret_cast<POINT*>(&edit), 2);
        InflateRect(&edit, scale(7), scale(4));
        HBRUSH editBrush = CreateSolidBrush(palette_.card);
        border = CreatePen(PS_SOLID, 1, palette_.border);
        SelectObject(dc, editBrush);
        SelectObject(dc, border);
        RoundRect(dc, edit.left, edit.top, edit.right, edit.bottom, scale(8), scale(8));
        DeleteObject(editBrush);
        DeleteObject(border);

        BitBlt(screen, 0, 0, width, height, dc, 0, 0, SRCCOPY);
        SelectObject(dc, oldBitmap);
        DeleteObject(bitmap);
        DeleteDC(dc);
        EndPaint(window_, &paint);
    }

    void applyFrameTheme(HWND hwnd) {
        if (!hwnd) return;
        HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
        if (!dwm) return;
        using SetAttribute = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
        const auto setAttribute =
            reinterpret_cast<SetAttribute>(GetProcAddress(dwm, "DwmSetWindowAttribute"));
        if (setAttribute) {
            const BOOL dark = light_ ? FALSE : TRUE;
            if (FAILED(setAttribute(hwnd, 20, &dark, sizeof(dark)))) {
                setAttribute(hwnd, 19, &dark, sizeof(dark));
            }
            SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE |
                             SWP_FRAMECHANGED);
        }
        FreeLibrary(dwm);
    }

    void applyTheme() {
        palette_ = light_ ? kLightPalette : kDarkPalette;
        applyFrameTheme(window_);
        refreshBrushes();
        SendMessageW(progress_, PBM_SETBARCOLOR, 0, palette_.accent);
        SendMessageW(progress_, PBM_SETBKCOLOR, 0, palette_.border);
        ListView_SetBkColor(list_, palette_.card);
        ListView_SetTextBkColor(list_, palette_.card);
        ListView_SetTextColor(list_, palette_.text);
        SetWindowTheme(list_, light_ ? L"Explorer" : L"DarkMode_Explorer", nullptr);
        if (listHeader_) InvalidateRect(listHeader_, nullptr, TRUE);
        SetWindowTextW(themeChip_, themeChipText().c_str());
        EnumChildWindows(window_, [](HWND child, LPARAM) -> BOOL {
            InvalidateRect(child, nullptr, TRUE);
            return TRUE;
        }, 0);
        InvalidateRect(window_, nullptr, FALSE);
        if (about_) {
            applyFrameTheme(about_);
            EnumChildWindows(about_, [](HWND child, LPARAM) -> BOOL {
                InvalidateRect(child, nullptr, TRUE);
                return TRUE;
            }, 0);
            InvalidateRect(about_, nullptr, FALSE);
        }
    }

    void toggleTheme() {
        light_ = !light_;
        storeDword(kThemeValue, light_ ? 1 : 0);
        applyTheme();
    }

    void relocalizeItem(FileItem& item) {
        if (working_ && item.state == UiState::Running) return;
        if (item.state == UiState::Success) {
            item.detail = tr(L"已输出：", L"Output: ") + item.output;
            return;
        }
        if (item.state == UiState::Cancelled) {
            item.detail = tr(L"未处理", L"Not processed");
            return;
        }
        item.layout = ziprepair::inspect(item.path, coreLanguage(), false);
        classify(item);
    }

    void applyLanguageChipText() {
        SetWindowTextW(languageChip_, languageChipText());
        SetWindowTextW(themeChip_, themeChipText().c_str());
        SetWindowTextW(aboutButton_, tr(L"关于", L"About"));
    }

    void applyLanguage() {
        SetWindowTextW(window_, windowTitle());
        SetWindowTextW(addButton_, tr(L"＋ 添加文件", L"+ Add files"));
        SetWindowTextW(removeButton_, tr(L"移除所选", L"Remove"));
        SetWindowTextW(clearButton_, tr(L"清空列表", L"Clear"));
        SetWindowTextW(outputLabel_, tr(L"保存到", L"Save to"));
        InvalidateRect(outputEdit_, nullptr, TRUE);
        SetWindowTextW(browseButton_, tr(L"浏览…", L"Browse…"));
        SetWindowTextW(trimCheck_, tr(L"同时清理末尾的多余数据", L"Trim trailing data"));
        SetWindowTextW(deleteCheck_, tr(L"成功后删除原文件，仅保留压缩包", L"Delete the original on success"));
        SetWindowTextW(threadsButton_, threadButtonText().c_str());
        SetWindowTextW(updateButton_, updateState_ == UpdateState::Available
            ? tr(L"有新版本", L"Update available") : tr(L"检查更新", L"Check updates"));
        SetWindowTextW(status_, tr(L"准备就绪", L"Ready"));
        SetWindowTextW(openButton_, tr(L"打开输出位置", L"Open output"));
        SetWindowTextW(cancelButton_, tr(L"取消", L"Cancel"));
        SetWindowTextW(startButton_, tr(L"开始批量转换", L"Start batch"));
        SetWindowTextW(emptyText_,
            tr(L"把 ZIP、RAR、7Z 或伪装成 MP4 的文件拖到这里\r\n\r\n也可以点击上方“添加文件”，支持批量和整个文件夹",
               L"Drop ZIP, RAR, 7Z or MP4-disguised files here\r\n\r\nOr click “Add files” — batch and whole folders work"));
        applyLanguageChipText();
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT;
        column.pszText = const_cast<LPWSTR>(tr(L"文件", L"File"));
        ListView_SetColumn(list_, 0, &column);
        column.pszText = const_cast<LPWSTR>(tr(L"大小", L"Size"));
        ListView_SetColumn(list_, 1, &column);
        column.pszText = const_cast<LPWSTR>(tr(L"状态", L"State"));
        ListView_SetColumn(list_, 2, &column);
        column.pszText = const_cast<LPWSTR>(tr(L"检测结果 / 输出", L"Result / Output"));
        ListView_SetColumn(list_, 3, &column);
        if (listHeader_) InvalidateRect(listHeader_, nullptr, TRUE);
        for (size_t i = 0; i < items_.size(); ++i) relocalizeItem(items_[i]);
        rebuildList();
        layoutControls();
        updateButtons();
        if (about_) updateAboutTexts();
        InvalidateRect(window_, nullptr, FALSE);
    }

    void toggleLanguage() {
        language_ = english() ? UiLanguage::Chinese : UiLanguage::English;
        storeDword(kLanguageValue, english() ? 1 : 0);
        applyLanguage();
    }

    std::wstring aboutLogText() const {
        if (english()) {
            return L"2.4  Delete the original after a verified conversion and keep only the archive (toggle in the main window)\n"
                   L"2.3  Multi-threaded batch processing (up to 64 threads) and chunked large-file copy\n"
                   L"      Buffered metadata parsing, faster CRC-32, preallocated output, memory trimming\n"
                   L"      Check for updates from the main window and the About dialog\n"
                   L"2.2  Hover and toggle animations · link hover style\n"
                   L"      Released under the Apache License 2.0\n"
                   L"2.1  Dark / light theme · Chinese / English UI\n"
                   L"      First run follows system language and theme\n"
                   L"      About window with a direct GitHub link\n"
                   L"2.0  RAR / 7Z repair · video detection · redesigned UI\n"
                   L"1.0  First release: repair MP4-prefixed ZIP";
        }
        return L"2.4  转换并校验成功后默认删除原文件，只保留切出的压缩包（可在主窗口关闭）\n"
               L"2.3  多线程批量处理（最高 64 线程）· 大文件分块并行复制\n"
               L"      元数据缓冲读取 · 更快的 CRC-32 · 预分配输出 · 内存回收\n"
               L"      主窗口与关于窗口新增检查更新\n"
               L"2.2  悬停与开关动画 · 链接悬停样式\n"
               L"      以 Apache 2.0 许可开源发布\n"
               L"2.1  深色 / 浅色主题 · 中文 / 英文界面\n"
               L"      首次启动按系统语言与系统主题自动选择\n"
               L"      新增关于窗口，可直接打开 GitHub\n"
               L"2.0  RAR / 7Z 修复 · 视频文件识别 · 界面重做\n"
               L"1.0  首个版本：修复 MP4 前缀 ZIP";
    }

    void createAboutControls() {
        SetWindowTextW(about_, tr(L"关于 · 伪装压缩包修复器", L"About · Disguised Archive Repairer"));
        aboutTitle_ = makeAboutControl(WC_STATICW, windowTitle(), SS_LEFT,
                                       32, 22, 544, 34);
        SendMessageW(aboutTitle_, WM_SETFONT, reinterpret_cast<WPARAM>(titleFont_), TRUE);
        aboutVersion_ = makeAboutControl(WC_STATICW, tr(L"版本 2.4 · Apache 2.0 许可",
                                                        L"Version 2.4 · Apache License 2.0"),
                                         SS_LEFT, 34, 60, 544, 22);
        aboutLogTitle_ = makeAboutControl(WC_STATICW, tr(L"更新日志", L"Changelog"), SS_LEFT,
                                          34, 96, 544, 24);
        SendMessageW(aboutLogTitle_, WM_SETFONT, reinterpret_cast<WPARAM>(sectionFont_), TRUE);
        aboutLog_ = makeAboutControl(WC_STATICW, aboutLogText().c_str(),
                                     SS_LEFT, 34, 126, 544, 196);
        aboutStatus_ = makeAboutControl(WC_STATICW, L"", SS_LEFT | SS_CENTERIMAGE,
                                        34, 350, 544, 24);
        SendMessageW(aboutStatus_, WM_SETFONT, reinterpret_cast<WPARAM>(smallFont_), TRUE);
        aboutLicense_ = makeAboutControl(WC_STATICW,
            tr(L"© 2026 KILL-STAR SX · Apache 2.0 许可",
               L"© 2026 KILL-STAR SX · Apache 2.0"),
            SS_LEFT | SS_CENTERIMAGE, 34, 386, 250, 30);
        SendMessageW(aboutLicense_, WM_SETFONT, reinterpret_cast<WPARAM>(smallFont_), TRUE);
        aboutUpdateButton_ = makeAboutControl(WC_BUTTONW, tr(L"检查更新", L"Check for updates"),
                                              BS_OWNERDRAW | WS_TABSTOP, 296, 382, 152, 36, IDC_UPDATE);
        aboutClose_ = makeAboutControl(WC_BUTTONW, tr(L"关闭", L"Close"),
                                       BS_OWNERDRAW | WS_TABSTOP, 458, 382, 126, 36, IDOK);
        SetWindowSubclass(aboutUpdateButton_, &App::hoverProc, 1, reinterpret_cast<DWORD_PTR>(this));
        SetWindowSubclass(aboutClose_, &App::hoverProc, 1, reinterpret_cast<DWORD_PTR>(this));
    }

    void updateAboutTexts() {
        if (!about_) return;
        SetWindowTextW(about_, tr(L"关于 · 伪装压缩包修复器", L"About · Disguised Archive Repairer"));
        SetWindowTextW(aboutVersion_, tr(L"版本 2.4 · Apache 2.0 许可",
                                         L"Version 2.4 · Apache License 2.0"));
        SetWindowTextW(aboutLogTitle_, tr(L"更新日志", L"Changelog"));
        SetWindowTextW(aboutLog_, aboutLogText().c_str());
        SetWindowTextW(aboutTitle_, windowTitle());
        SetWindowTextW(aboutLicense_,
            tr(L"© 2026 KILL-STAR SX · Apache 2.0 许可",
               L"© 2026 KILL-STAR SX · Apache 2.0"));
        SetWindowTextW(aboutClose_, tr(L"关闭", L"Close"));
        SetWindowTextW(aboutUpdateButton_, tr(L"检查更新", L"Check for updates"));
        updateAboutStatus();
        InvalidateRect(about_, nullptr, FALSE);
    }

    void showAbout() {
        if (about_) {
            SetForegroundWindow(about_);
            return;
        }
        RECT main{};
        GetWindowRect(window_, &main);
        const int width = scale(620);
        const int height = scale(452);
        const int x = main.left + ((main.right - main.left) - width) / 2;
        const int y = main.top + ((main.bottom - main.top) - height) / 2;
        about_ = CreateWindowExW(WS_EX_DLGMODALFRAME, kAboutClass,
                                 tr(L"关于 · 伪装压缩包修复器", L"About · Disguised Archive Repairer"),
                                 WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
                                 x, y, width, height, window_, nullptr, instance_, this);
        if (!about_) return;
        applyFrameTheme(about_);
        ShowWindow(about_, SW_SHOWNORMAL);
        UpdateWindow(about_);
    }

    LRESULT handleAboutMessage(UINT message, WPARAM wParam, LPARAM lParam) {
        switch (message) {
            case WM_CREATE:
                createAboutControls();
                return 0;
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT: {
                PAINTSTRUCT paint{};
                HDC dc = BeginPaint(about_, &paint);
                RECT client{};
                GetClientRect(about_, &client);
                FillRect(dc, &client, windowBrush_);
                HPEN line = CreatePen(PS_SOLID, 1, palette_.border);
                HGDIOBJ old = SelectObject(dc, line);
                MoveToEx(dc, scale(32), scale(86), nullptr);
                LineTo(dc, client.right - scale(32), scale(86));
                SelectObject(dc, old);
                DeleteObject(line);
                drawAboutLink(dc);
                EndPaint(about_, &paint);
                return 0;
            }
            case WM_CTLCOLORSTATIC: {
                HDC dc = reinterpret_cast<HDC>(wParam);
                HWND control = reinterpret_cast<HWND>(lParam);
                SetBkMode(dc, TRANSPARENT);
                if (control == aboutVersion_ || control == aboutLicense_) {
                    SetTextColor(dc, palette_.muted);
                } else if (control == aboutStatus_ && updateState_ == UpdateState::Unpublished) {
                    SetTextColor(dc, palette_.muted);
                } else if (control == aboutStatus_ &&
                           (updateState_ == UpdateState::Available || updateState_ == UpdateState::Failed)) {
                    SetTextColor(dc, updateState_ == UpdateState::Available ? palette_.success
                                                                            : palette_.error);
                } else {
                    SetTextColor(dc, palette_.text);
                }
                return reinterpret_cast<LRESULT>(windowBrush_);
            }
            case WM_DRAWITEM: {
                const auto* draw = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
                if (draw->CtlType == ODT_BUTTON) {
                    drawButton(*draw);
                    return TRUE;
                }
                break;
            }
            case WM_MOUSEMOVE: {
                const POINT point{static_cast<short>(LOWORD(lParam)),
                                  static_cast<short>(HIWORD(lParam))};
                RECT link = aboutLinkHitRect();
                const bool hot = PtInRect(&link, point) != FALSE;
                if (hot != aboutLinkHover_) {
                    aboutLinkHover_ = hot;
                    InvalidateRect(about_, &link, FALSE);
                }
                if (hot) {
                    TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, about_, 0};
                    TrackMouseEvent(&track);
                }
                break;
            }
            case WM_MOUSELEAVE:
                if (aboutLinkHover_) {
                    aboutLinkHover_ = false;
                    InvalidateRect(about_, nullptr, FALSE);
                }
                return 0;
            case WM_SETCURSOR:
                if (LOWORD(lParam) == HTCLIENT) {
                    POINT point{};
                    GetCursorPos(&point);
                    ScreenToClient(about_, &point);
                    RECT link = aboutLinkHitRect();
                    if (PtInRect(&link, point)) {
                        SetCursor(LoadCursorW(nullptr, IDC_HAND));
                        return TRUE;
                    }
                }
                break;
            case WM_LBUTTONUP: {
                POINT point{static_cast<short>(LOWORD(lParam)),
                            static_cast<short>(HIWORD(lParam))};
                RECT link = aboutLinkHitRect();
                if (PtInRect(&link, point)) {
                    openExternalUrl(kRepoUrl);
                    return 0;
                }
                break;
            }
            case WM_COMMAND:
                if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL) {
                    DestroyWindow(about_);
                    return 0;
                }
                if (LOWORD(wParam) == IDC_UPDATE) {
                    CheckForUpdates(true);
                    return 0;
                }
                if (LOWORD(wParam) == IDC_DOWNLOAD) {
                    openExternalUrl(latestReleaseUrl_.c_str());
                    return 0;
                }
                break;
            case WM_CLOSE:
                DestroyWindow(about_);
                return 0;
            case WM_DESTROY:
                aboutLinkHover_ = false;
                about_ = nullptr;
                return 0;
            default:
                break;
        }
        return DefWindowProcW(about_, message, wParam, lParam);
    }

    LRESULT handleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
        switch (message) {
            case WM_CREATE:
                createControls();
                return 0;
            case WM_SIZE:
                layoutControls();
                return 0;
            case WM_GETMINMAXINFO: {
                auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
                info->ptMinTrackSize.x = scale(800);
                info->ptMinTrackSize.y = scale(620);
                return 0;
            }
            case WM_DPICHANGED: {
                dpi_ = HIWORD(wParam);
                recreateFonts();
                EnumChildWindows(window_, [](HWND child, LPARAM font) -> BOOL {
                    SendMessageW(child, WM_SETFONT, font, TRUE);
                    return TRUE;
                }, reinterpret_cast<LPARAM>(uiFont_));
                SendMessageW(emptyText_, WM_SETFONT, reinterpret_cast<WPARAM>(sectionFont_), TRUE);
                SendMessageW(author_, WM_SETFONT, reinterpret_cast<WPARAM>(smallFont_), TRUE);
                const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
                SetWindowPos(window_, nullptr, suggested->left, suggested->top,
                             suggested->right - suggested->left, suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
                layoutControls();
                return 0;
            }
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT:
                paint();
                return 0;
            case WM_CTLCOLORSTATIC: {
                HDC dc = reinterpret_cast<HDC>(wParam);
                HWND control = reinterpret_cast<HWND>(lParam);
                SetBkMode(dc, TRANSPARENT);
                if (control == outputLabel_) {
                    SetTextColor(dc, palette_.text);
                    return reinterpret_cast<LRESULT>(cardBrush_);
                }
                if (control == emptyText_) {
                    SetTextColor(dc, palette_.muted);
                    return reinterpret_cast<LRESULT>(cardBrush_);
                }
                SetTextColor(dc, control == status_ ? palette_.text : palette_.muted);
                return reinterpret_cast<LRESULT>(windowBrush_);
            }
            case WM_CTLCOLOREDIT: {
                HDC dc = reinterpret_cast<HDC>(wParam);
                SetTextColor(dc, palette_.text);
                SetBkColor(dc, palette_.card);
                return reinterpret_cast<LRESULT>(cardBrush_);
            }
            case WM_CTLCOLORBTN: {
                HDC dc = reinterpret_cast<HDC>(wParam);
                SetBkMode(dc, TRANSPARENT);
                SetBkColor(dc, palette_.card);
                SetTextColor(dc, palette_.text);
                return reinterpret_cast<LRESULT>(cardBrush_);
            }
            case WM_DRAWITEM: {
                const auto* draw = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
                if (draw->CtlID == IDC_TRIM) {
                    drawToggle(*draw, togglePos_, tr(L"同时清理末尾的多余数据", L"Trim trailing data"));
                    return TRUE;
                }
                if (draw->CtlID == IDC_DELETE_SOURCE) {
                    drawToggle(*draw, deleteTogglePos_, tr(L"成功后删除原文件，仅保留压缩包", L"Delete the original on success"));
                    return TRUE;
                }
                if (draw->CtlID == IDC_THEME || draw->CtlID == IDC_LANGUAGE ||
                    draw->CtlID == IDC_ABOUT || draw->CtlID == IDC_UPDATE) {
                    drawChip(*draw);
                    return TRUE;
                }
                if (draw->CtlType == ODT_BUTTON) {
                    drawButton(*draw);
                    return TRUE;
                }
                break;
            }
            case WM_COMMAND:
                if (LOWORD(wParam) == IDC_OUTPUT && HIWORD(wParam) == EN_CHANGE) {
                    InvalidateRect(window_, nullptr, FALSE);
                    return 0;
                }
                switch (LOWORD(wParam)) {
                    case IDC_ADD: chooseFiles(); return 0;
                    case IDC_REMOVE: removeSelected(); return 0;
                    case IDC_CLEAR: clearItems(); return 0;
                    case IDC_BROWSE: chooseOutputDirectory(); return 0;
                    case IDC_TRIM:
                        toggleTrim();
                        return 0;
                    case IDC_DELETE_SOURCE:
                        toggleDeleteSource();
                        return 0;
                    case IDC_THREADS:
                        showThreadMenu();
                        return 0;
                    case IDC_UPDATE:
                        if (updateState_ == UpdateState::Available && !latestReleaseUrl_.empty()) {
                            openExternalUrl(latestReleaseUrl_.c_str());
                        } else {
                            CheckForUpdates(true);
                        }
                        return 0;
                    case IDC_THEME: toggleTheme(); return 0;
                    case IDC_LANGUAGE: toggleLanguage(); return 0;
                    case IDC_ABOUT: showAbout(); return 0;
                    case IDC_START: startBatch(); return 0;
                    case IDC_CANCEL:
                        InterlockedExchange(&cancel_, 1);
                        setStatus(tr(L"正在取消当前文件，临时输出会被删除…",
                                     L"Cancelling — temporary output will be removed…"));
                        updateButtons();
                        return 0;
                    case IDC_OPEN: openOutput(); return 0;
                    default: break;
                }
                break;
            case WM_NOTIFY: {
                const auto* header = reinterpret_cast<LPNMHDR>(lParam);
                if (header->idFrom == IDC_LIST) {
                    if (header->code == LVN_GETINFOTIP) {
                        auto* tip = reinterpret_cast<LPNMLVGETINFOTIPW>(lParam);
                        if (tip->iItem >= 0 && static_cast<size_t>(tip->iItem) < items_.size()) {
                            lstrcpynW(tip->pszText, items_[tip->iItem].path.c_str(),
                                      tip->cchTextMax);
                        }
                        return 0;
                    }
                    if (header->code == LVN_ITEMCHANGED) updateButtons();
                    if (header->code == NM_CUSTOMDRAW) {
                        auto* draw = reinterpret_cast<LPNMLVCUSTOMDRAW>(lParam);
                        if (draw->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
                        if (draw->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) return CDRF_NOTIFYSUBITEMDRAW;
                        if (draw->nmcd.dwDrawStage == CDDS_SUBITEM | CDDS_ITEMPREPAINT) {
                            const size_t index = draw->nmcd.dwItemSpec;
                            if (draw->iSubItem == 2 && index < items_.size()) {
                                draw->clrText = items_[index].state == UiState::Success ? palette_.success
                                    : items_[index].state == UiState::Failure ? palette_.error : palette_.text;
                            }
                            return CDRF_NEWFONT;
                        }
                    }
                }
                return 0;
            }
            case WM_DROPFILES: {
                HDROP drop = reinterpret_cast<HDROP>(wParam);
                const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
                std::vector<std::wstring> paths;
                for (UINT i = 0; i < count; ++i) {
                    const UINT length = DragQueryFileW(drop, i, nullptr, 0);
                    std::vector<wchar_t> path(length + 1, L'\0');
                    DragQueryFileW(drop, i, path.data(), length + 1);
                    paths.emplace_back(path.data());
                }
                DragFinish(drop);
                addFiles(paths);
                return 0;
            }
            case WM_APP_UPDATE:
                refreshItem(static_cast<size_t>(wParam));
                return 0;
            case WM_APP_FINISHED:
                finishBatch();
                return 0;
            case WM_APP_UPDATE_CHECK: {
                if (updateWorker_) {
                    WaitForSingleObject(updateWorker_, INFINITE);
                    CloseHandle(updateWorker_);
                    updateWorker_ = nullptr;
                }
                const auto state = static_cast<UpdateState>(wParam);
                setUpdateStatus(state, updateResultMessage_);
                return 0;
            }
            case WM_CLOSE:
                if (working_) {
                    closeWhenDone_ = true;
                    InterlockedExchange(&cancel_, 1);
                    setStatus(tr(L"正在取消，完成后关闭窗口…", L"Cancelling — the window will close when done"));
                    updateButtons();
                } else {
                    DestroyWindow(window_);
                }
                return 0;
            case WM_DESTROY:
                DragAcceptFiles(window_, FALSE);
                if (about_) DestroyWindow(about_);
                PostQuitMessage(0);
                return 0;
            default:
                break;
        }
        return DefWindowProcW(window_, message, wParam, lParam);
    }

    HINSTANCE instance_ = nullptr;
    HWND window_ = nullptr;
    HWND about_ = nullptr;
    int dpi_ = 96;
    bool comInitialized_ = false;
    bool lockInitialized_ = false;
    bool working_ = false;
    bool closeWhenDone_ = false;
    bool trimEnabled_ = true;
    bool deleteSourceEnabled_ = true;
    bool light_ = false;
    UiLanguage language_ = UiLanguage::Chinese;
    Palette palette_ = kDarkPalette;
    HFONT uiFont_ = nullptr;
    HFONT titleFont_ = nullptr;
    HFONT sectionFont_ = nullptr;
    HFONT smallFont_ = nullptr;
    HICON headerIcon_ = nullptr;
    HBRUSH windowBrush_ = nullptr;
    HBRUSH cardBrush_ = nullptr;

    HWND addButton_ = nullptr;
    HWND removeButton_ = nullptr;
    HWND clearButton_ = nullptr;
    HWND summary_ = nullptr;
    HWND outputLabel_ = nullptr;
    HWND outputEdit_ = nullptr;
    HWND browseButton_ = nullptr;
    HWND trimCheck_ = nullptr;
    HWND deleteCheck_ = nullptr;
    HWND threadsButton_ = nullptr;
    HWND list_ = nullptr;
    HWND listHeader_ = nullptr;
    HWND emptyText_ = nullptr;
    HWND progress_ = nullptr;
    HWND status_ = nullptr;
    HWND author_ = nullptr;
    HWND startButton_ = nullptr;
    HWND cancelButton_ = nullptr;
    HWND openButton_ = nullptr;
    HWND themeChip_ = nullptr;
    HWND languageChip_ = nullptr;
    HWND aboutButton_ = nullptr;

    HWND aboutTitle_ = nullptr;
    HWND aboutVersion_ = nullptr;
    HWND aboutLogTitle_ = nullptr;
    HWND aboutLog_ = nullptr;
    HWND aboutStatus_ = nullptr;
    HWND aboutLicense_ = nullptr;
    HWND aboutUpdateButton_ = nullptr;
    HWND aboutClose_ = nullptr;
    bool aboutLinkHover_ = false;
    float togglePos_ = 1.0f;
    float deleteTogglePos_ = 1.0f;
    std::vector<HoverState> hoverStates_;

    UpdateState updateState_ = UpdateState::Idle;
    std::wstring updateStatusText_;
    std::wstring updateResultMessage_;
    std::wstring latestVersion_;
    std::wstring latestReleaseUrl_;
    HANDLE updateWorker_ = nullptr;
    bool updateChecking_ = false;
    HWND updateButton_ = nullptr;

    CRITICAL_SECTION lock_{};
    HANDLE worker_ = nullptr;
    volatile LONG cancel_ = 0;
    std::vector<FileItem> items_;
    std::vector<size_t> queue_;
    ziprepair::Options::ThreadMode threadMode_ = ziprepair::Options::ThreadMode::Balanced;
    uint64_t batchStartTick_ = 0;
    int64_t totalWork_ = 0;
    int64_t copiedTotal_ = 0;
    size_t runningCount_ = 0;
    size_t completed_ = 0;
    size_t succeeded_ = 0;
    size_t failed_ = 0;
    size_t cancelled_ = 0;
};

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
    App app;
    if (!app.create(instance, showCommand)) {
        MessageBoxW(nullptr, L"Window initialization failed", L"Zip Repair Desk", MB_ICONERROR);
        return 1;
    }

    int count = 0;
    LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    std::vector<std::wstring> paths;
    for (int i = 1; i < count; ++i) paths.emplace_back(arguments[i]);
    if (arguments) LocalFree(arguments);
    if (!paths.empty()) app.addInitialFiles(paths);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}
