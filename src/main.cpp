#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr int kLowLevelKeyboardHook = WH_KEYBOARD_LL;
constexpr UINT kInputLanguageChangeRequest = WM_INPUTLANGCHANGEREQUEST;
constexpr DWORD kHookTimeoutMs = 75;
constexpr wchar_t kToggleRegistryPath[] = L"Keyboard Layout\\Toggle";

constexpr DWORD kLeftShift = VK_LSHIFT;
constexpr DWORD kRightShift = VK_RSHIFT;
constexpr DWORD kLeftControl = VK_LCONTROL;
constexpr DWORD kRightControl = VK_RCONTROL;
constexpr DWORD kLeftAlt = VK_LMENU;
constexpr DWORD kRightAlt = VK_RMENU;

enum class ShortcutKind {
    CtrlShift,
    LeftAltShift,
    Disabled,
    GraveAccent,
    Unsupported,
};

struct SystemShortcut {
    ShortcutKind kind = ShortcutKind::Unsupported;
    std::wstring registry_value_name;
    std::wstring raw_value;
};

struct Options {
    bool dry_run = false;
    bool allow_win_space_fallback = true;
    std::filesystem::path log_file;
};

std::wstring Timestamp() {
    SYSTEMTIME now{};
    GetLocalTime(&now);

    wchar_t buffer[32]{};
    swprintf_s(
        buffer,
        L"%02u:%02u:%02u.%03u",
        now.wHour,
        now.wMinute,
        now.wSecond,
        now.wMilliseconds
    );
    return buffer;
}

std::string Utf8(std::wstring_view value) {
    if (value.empty()) {
        return {};
    }

    const int length = WideCharToMultiByte(
        CP_UTF8,
        0,
        value.data(),
        static_cast<int>(value.size()),
        nullptr,
        0,
        nullptr,
        nullptr
    );
    std::string result(length, '\0');
    WideCharToMultiByte(
        CP_UTF8,
        0,
        value.data(),
        static_cast<int>(value.size()),
        result.data(),
        length,
        nullptr,
        nullptr
    );
    return result;
}

std::wstring Trim(std::wstring value) {
    const size_t begin = value.find_first_not_of(L" \t\r\n");
    if (begin == std::wstring::npos) {
        return {};
    }
    const size_t end = value.find_last_not_of(L" \t\r\n");
    return value.substr(begin, end - begin + 1);
}

std::optional<std::wstring> ReadToggleRegistryValue(const wchar_t* value_name) {
    DWORD bytes = 0;
    DWORD type = 0;
    LSTATUS status = RegGetValueW(
        HKEY_CURRENT_USER,
        kToggleRegistryPath,
        value_name,
        RRF_RT_REG_SZ,
        &type,
        nullptr,
        &bytes
    );
    if (status != ERROR_SUCCESS || bytes < sizeof(wchar_t)) {
        return std::nullopt;
    }

    std::vector<wchar_t> buffer(bytes / sizeof(wchar_t) + 1, L'\0');
    status = RegGetValueW(
        HKEY_CURRENT_USER,
        kToggleRegistryPath,
        value_name,
        RRF_RT_REG_SZ,
        &type,
        buffer.data(),
        &bytes
    );
    if (status != ERROR_SUCCESS) {
        return std::nullopt;
    }
    return Trim(std::wstring(buffer.data()));
}

SystemShortcut InterpretShortcut(std::wstring value_name, std::wstring raw_value) {
    ShortcutKind kind = ShortcutKind::Unsupported;
    if (raw_value == L"1") {
        kind = ShortcutKind::LeftAltShift;
    } else if (raw_value == L"2") {
        kind = ShortcutKind::CtrlShift;
    } else if (raw_value == L"3") {
        kind = ShortcutKind::Disabled;
    } else if (raw_value == L"4") {
        kind = ShortcutKind::GraveAccent;
    }
    return {kind, std::move(value_name), std::move(raw_value)};
}

SystemShortcut DetectSystemShortcut() {
    // Language Hotkey is the active shortcut for switching input languages.
    // Hotkey is retained as a fallback for older Windows configurations.
    if (const auto value = ReadToggleRegistryValue(L"Language Hotkey")) {
        return InterpretShortcut(L"Language Hotkey", *value);
    }
    if (const auto value = ReadToggleRegistryValue(L"Hotkey")) {
        return InterpretShortcut(L"Hotkey", *value);
    }
    return {ShortcutKind::Unsupported, L"Language Hotkey", L"missing"};
}

bool IsSupported(ShortcutKind shortcut) {
    return shortcut == ShortcutKind::CtrlShift || shortcut == ShortcutKind::LeftAltShift;
}

const wchar_t* ShortcutName(ShortcutKind shortcut) {
    switch (shortcut) {
    case ShortcutKind::CtrlShift:
        return L"Ctrl+Shift";
    case ShortcutKind::LeftAltShift:
        return L"Left Alt+Shift";
    case ShortcutKind::Disabled:
        return L"disabled";
    case ShortcutKind::GraveAccent:
        return L"grave accent";
    case ShortcutKind::Unsupported:
        return L"unsupported";
    }
    return L"unsupported";
}

class Logger {
public:
    explicit Logger(std::filesystem::path log_file) : log_file_(std::move(log_file)) {}

    void Write(std::wstring_view message) const {
        const std::wstring line = L"[" + Timestamp() + L"] " + std::wstring(message);
        OutputDebugStringW((line + L"\n").c_str());

        if (log_file_.empty()) {
            return;
        }

        try {
            if (!log_file_.parent_path().empty()) {
                std::filesystem::create_directories(log_file_.parent_path());
            }
            std::ofstream stream(log_file_, std::ios::binary | std::ios::app);
            stream << Utf8(line) << "\r\n";
        } catch (const std::filesystem::filesystem_error&) {
            // Logging must never prevent keyboard input from reaching Windows.
        }
    }

private:
    std::filesystem::path log_file_;
};

bool IsControl(DWORD key) {
    return key == kLeftControl || key == kRightControl;
}

bool IsShift(DWORD key) {
    return key == kLeftShift || key == kRightShift;
}

const wchar_t* KeyName(DWORD key) {
    switch (key) {
    case kLeftControl:
        return L"LCTRL";
    case kRightControl:
        return L"RCTRL";
    case kLeftAlt:
        return L"LALT";
    case kRightAlt:
        return L"RALT";
    case kLeftShift:
        return L"LSHIFT";
    case kRightShift:
        return L"RSHIFT";
    default:
        return L"UNKNOWN";
    }
}

std::wstring HklText(HKL layout) {
    wchar_t buffer[32]{};
    const auto value = static_cast<unsigned long long>(
        reinterpret_cast<ULONG_PTR>(layout) & 0xFFFFFFFFULL
    );
    swprintf_s(buffer, L"0x%08llX", value);
    return buffer;
}

std::filesystem::path ExecutableDirectory() {
    std::vector<wchar_t> path(32768);
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size()) {
        return std::filesystem::current_path();
    }
    return std::filesystem::path(std::wstring(path.data(), length)).parent_path();
}

Options ParseOptions() {
    Options options{};
    options.log_file = ExecutableDirectory() / L"win_layout_hotkey_helper.log";

    int argument_count = 0;
    LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &argument_count);
    if (arguments == nullptr) {
        return options;
    }

    for (int index = 1; index < argument_count; ++index) {
        const std::wstring_view argument(arguments[index]);
        if (argument == L"--dry-run") {
            options.dry_run = true;
        } else if (argument == L"--no-win-space-fallback") {
            options.allow_win_space_fallback = false;
        } else if (argument == L"--log" && index + 1 < argument_count) {
            options.log_file = arguments[++index];
        }
    }

    LocalFree(arguments);
    return options;
}

class LayoutSwitcher {
public:
    explicit LayoutSwitcher(Options options)
        : options_(std::move(options)), logger_(options_.log_file) {}

    ~LayoutSwitcher() {
        if (hook_ != nullptr) {
            UnhookWindowsHookEx(hook_);
        }
        if (instance_mutex_ != nullptr) {
            CloseHandle(instance_mutex_);
        }
        instance_ = nullptr;
    }

    int Run() {
        instance_mutex_ = CreateMutexW(nullptr, FALSE, L"Local\\WinLayoutHotkeyHelper.SingleInstance");
        if (instance_mutex_ == nullptr) {
            logger_.Write(L"Unable to create the single-instance mutex.");
            return 1;
        }
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            logger_.Write(L"Another WinLayoutHotkeyHelper instance is already running.");
            return 0;
        }

        system_shortcut_ = DetectSystemShortcut();
        logger_.Write(
            L"System input-language hotkey: " + std::wstring(ShortcutName(system_shortcut_.kind)) +
            L" (" + system_shortcut_.registry_value_name + L"=" +
            system_shortcut_.raw_value + L")."
        );

        if (!IsSupported(system_shortcut_.kind)) {
            logger_.Write(
                L"No matching Ctrl+Shift or Left Alt+Shift shortcut is selected; hook was not installed."
            );
            return 0;
        }

        instance_ = this;
        hook_ = SetWindowsHookExW(
            kLowLevelKeyboardHook,
            KeyboardHook,
            GetModuleHandleW(nullptr),
            0
        );
        if (hook_ == nullptr) {
            logger_.Write(L"Unable to install the low-level keyboard hook.");
            return 1;
        }

        logger_.Write(L"Fast layout switching enabled.");
        if (options_.dry_run) {
            logger_.Write(L"Dry-run mode: layouts will not be changed.");
        }

        MSG message{};
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        return 0;
    }

private:
    static inline LayoutSwitcher* instance_ = nullptr;

    static LRESULT CALLBACK KeyboardHook(int code, WPARAM w_param, LPARAM l_param) {
        if (instance_ == nullptr || code < 0) {
            return CallNextHookEx(nullptr, code, w_param, l_param);
        }
        return instance_->OnKeyboardEvent(w_param, l_param);
    }

    LRESULT OnKeyboardEvent(WPARAM w_param, LPARAM l_param) {
        const auto* event = reinterpret_cast<const KBDLLHOOKSTRUCT*>(l_param);
        const DWORD key = event->vkCode;
        const bool is_key_down = w_param == WM_KEYDOWN || w_param == WM_SYSKEYDOWN;
        const bool is_key_up = w_param == WM_KEYUP || w_param == WM_SYSKEYUP;

        if (!IsRelevantKey(key) || (event->flags & LLKHF_INJECTED) != 0) {
            return CallNextHookEx(hook_, 0, w_param, l_param);
        }

        if (is_key_down) {
            if (down_.empty()) {
                first_key_ = key;
            }
            AddKey(key);

            if (swallowed_key_.has_value() && swallowed_key_ == key) {
                return 1;
            }

            if (HasPrimaryModifier() && HasShift() && !chord_active_) {
                chord_active_ = true;
                swallowed_key_ = key;
                SwitchNextLayout();
                return 1;
            }
        } else if (is_key_up) {
            const bool swallow = swallowed_key_.has_value() && swallowed_key_ == key;
            RemoveKey(key);
            ResetChordState();
            if (swallow) {
                swallowed_key_.reset();
                return 1;
            }
        }

        return CallNextHookEx(hook_, 0, w_param, l_param);
    }

    bool IsPrimaryModifier(DWORD key) const {
        if (system_shortcut_.kind == ShortcutKind::CtrlShift) {
            return IsControl(key);
        }
        return key == kLeftAlt;
    }

    bool IsRelevantKey(DWORD key) const {
        return IsPrimaryModifier(key) || IsShift(key);
    }

    void AddKey(DWORD key) {
        if (std::find(down_.begin(), down_.end(), key) == down_.end()) {
            down_.push_back(key);
        }
    }

    void RemoveKey(DWORD key) {
        down_.erase(std::remove(down_.begin(), down_.end(), key), down_.end());
    }

    bool HasPrimaryModifier() const {
        return std::any_of(
            down_.begin(),
            down_.end(),
            [this](DWORD key) { return IsPrimaryModifier(key); }
        );
    }

    bool HasShift() const {
        return std::any_of(down_.begin(), down_.end(), IsShift);
    }

    void ResetChordState() {
        if (!HasPrimaryModifier() || !HasShift()) {
            chord_active_ = false;
        }
        if (down_.empty()) {
            first_key_.reset();
        }
    }

    std::vector<HKL> LoadedLayouts() const {
        const int count = GetKeyboardLayoutList(0, nullptr);
        if (count <= 0) {
            return {};
        }

        std::vector<HKL> layouts(static_cast<size_t>(count));
        const int copied = GetKeyboardLayoutList(count, layouts.data());
        layouts.resize(copied > 0 ? static_cast<size_t>(copied) : 0);
        return layouts;
    }

    bool RequestLayout(HWND window, HKL layout) const {
        DWORD_PTR result = 0;
        return SendMessageTimeoutW(
                   window,
                   kInputLanguageChangeRequest,
                   0,
                   reinterpret_cast<LPARAM>(layout),
                   SMTO_ABORTIFHUNG,
                   kHookTimeoutMs,
                   &result
               ) != 0;
    }

    bool SendWinSpace() const {
        INPUT inputs[4]{};
        inputs[0].type = INPUT_KEYBOARD;
        inputs[0].ki.wVk = VK_LWIN;
        inputs[1].type = INPUT_KEYBOARD;
        inputs[1].ki.wVk = VK_SPACE;
        inputs[2].type = INPUT_KEYBOARD;
        inputs[2].ki.wVk = VK_SPACE;
        inputs[2].ki.dwFlags = KEYEVENTF_KEYUP;
        inputs[3].type = INPUT_KEYBOARD;
        inputs[3].ki.wVk = VK_LWIN;
        inputs[3].ki.dwFlags = KEYEVENTF_KEYUP;

        return SendInput(static_cast<UINT>(std::size(inputs)), inputs, sizeof(INPUT)) == std::size(inputs);
    }

    void SwitchNextLayout() {
        const HWND window = GetForegroundWindow();
        if (window == nullptr) {
            logger_.Write(L"Layout switch skipped: no foreground window.");
            return;
        }

        const DWORD thread_id = GetWindowThreadProcessId(window, nullptr);
        if (thread_id == 0) {
            logger_.Write(L"Layout switch skipped: foreground thread is unknown.");
            return;
        }

        const HKL current = GetKeyboardLayout(thread_id);
        const auto layouts = LoadedLayouts();
        if (layouts.size() < 2) {
            logger_.Write(L"Layout switch skipped: fewer than two layouts are installed.");
            return;
        }

        const auto current_it = std::find(layouts.begin(), layouts.end(), current);
        const HKL target = current_it == layouts.end()
            ? layouts.front()
            : layouts[(std::distance(layouts.begin(), current_it) + 1) % layouts.size()];

        ++switch_count_;
        const std::wstring sequence = first_key_.has_value() && swallowed_key_.has_value()
            ? std::wstring(KeyName(*first_key_)) + L" -> " + KeyName(*swallowed_key_)
            : std::wstring(ShortcutName(system_shortcut_.kind));

        if (options_.dry_run) {
            logger_.Write(
                L"#" + std::to_wstring(switch_count_) + L" " + sequence + L": " +
                HklText(current) + L" -> " + HklText(target) + L" (dry run)"
            );
            return;
        }

        if (RequestLayout(window, target)) {
            logger_.Write(
                L"#" + std::to_wstring(switch_count_) + L" " + sequence + L": " +
                HklText(current) + L" -> " + HklText(target) + L" (direct request)"
            );
            return;
        }

        if (options_.allow_win_space_fallback && SendWinSpace()) {
            logger_.Write(
                L"#" + std::to_wstring(switch_count_) + L" " + sequence +
                L": direct request was rejected; used Win+Space fallback"
            );
            return;
        }

        logger_.Write(L"Layout switch failed: active window rejected the request.");
    }

    Options options_;
    Logger logger_;
    SystemShortcut system_shortcut_;
    HANDLE instance_mutex_ = nullptr;
    HHOOK hook_ = nullptr;
    std::vector<DWORD> down_;
    std::optional<DWORD> first_key_;
    std::optional<DWORD> swallowed_key_;
    bool chord_active_ = false;
    unsigned long long switch_count_ = 0;
};

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    const Options options = ParseOptions();
    LayoutSwitcher switcher(options);
    return switcher.Run();
}
