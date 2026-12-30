#include <windows.h>
#include <shellapi.h>
#include <imm.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

constexpr int kLowLevelKeyboardHook = WH_KEYBOARD_LL;
constexpr UINT kInputLanguageChangeRequest = WM_INPUTLANGCHANGEREQUEST;
constexpr UINT kSwitchMessage = WM_APP + 1;
constexpr UINT kHookRefreshFailedMessage = WM_APP + 2;
constexpr UINT kMaskMessage = WM_APP + 3;
constexpr UINT kHookRefreshMs = 10'000;
// An unassigned virtual key. Windows drops its own pending layout toggle when it
// sees one, so the layout is not switched a second time.
constexpr WORD kMaskKey = 0xE8;
constexpr wchar_t kVersion[] = L"1.1.0";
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
    // Nothing is stored until the user changes the setting; Left Alt+Shift applies.
    return {ShortcutKind::LeftAltShift, L"Language Hotkey", L"not set, Windows default"};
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

bool IsKeyDown(DWORD key) {
    return (GetAsyncKeyState(static_cast<int>(key)) & 0x8000) != 0;
}

void SendMaskKey() {
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = kMaskKey;
    inputs[1] = inputs[0];
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(static_cast<UINT>(std::size(inputs)), inputs, sizeof(INPUT));
}

std::wstring WindowClass(HWND window) {
    wchar_t buffer[128]{};
    GetClassNameW(window, buffer, static_cast<int>(std::size(buffer)));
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
        if (hook_thread_.joinable()) {
            PostThreadMessageW(GetThreadId(hook_thread_.native_handle()), WM_QUIT, 0, 0);
            hook_thread_.join();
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

        logger_.Write(L"WinLayoutHotkeyHelper " + std::wstring(kVersion) + L" starting.");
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

        PreferResponsiveScheduling();

        // The queue must exist before the hook thread can post to it.
        MSG message{};
        PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
        worker_thread_id_ = GetCurrentThreadId();
        instance_ = this;

        std::promise<bool> installed;
        std::future<bool> installation = installed.get_future();
        hook_thread_ = std::thread(&LayoutSwitcher::RunHookThread, this, std::move(installed));
        if (!installation.get()) {
            logger_.Write(L"Unable to install the low-level keyboard hook.");
            return 1;
        }

        logger_.Write(L"Fast layout switching enabled.");
        if (options_.dry_run) {
            logger_.Write(L"Dry-run mode: layouts will not be changed.");
        }

        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            if (message.message == kSwitchMessage) {
                SwitchNextLayout(
                    static_cast<DWORD>(message.wParam),
                    static_cast<DWORD>(message.lParam),
                    GetTickCount() - message.time
                );
            } else if (message.message == kHookRefreshFailedMessage) {
                logger_.Write(
                    L"Unable to refresh the keyboard hook, error " + std::to_wstring(message.wParam) + L"."
                );
            }
        }
        return 0;
    }

private:
    static inline LayoutSwitcher* instance_ = nullptr;

    void PreferResponsiveScheduling() const {
        if (!SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS)) {
            logger_.Write(L"Unable to raise the process priority.");
        }

        // Windows may slow down windowless background processes (EcoQoS).
        PROCESS_POWER_THROTTLING_STATE throttling{};
        throttling.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
        throttling.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
        throttling.StateMask = 0;
        SetProcessInformation(
            GetCurrentProcess(),
            ProcessPowerThrottling,
            &throttling,
            sizeof(throttling)
        );
    }

    HHOOK InstallHook() const {
        return SetWindowsHookExW(kLowLevelKeyboardHook, KeyboardHook, GetModuleHandleW(nullptr), 0);
    }

    // This thread only serves the hook. Anything that can block (other processes,
    // the disk) belongs to the main thread, otherwise Windows gives up waiting.
    void RunHookThread(std::promise<bool> installed) {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);

        MSG message{};
        PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
        HHOOK hook = InstallHook();
        installed.set_value(hook != nullptr);
        if (hook == nullptr) {
            return;
        }

        // Windows silently removes a hook that timed out, so renew it regularly.
        SetTimer(nullptr, 0, kHookRefreshMs, nullptr);
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            if (message.message == kMaskMessage) {
                MaskWindowsToggle(static_cast<DWORD>(message.wParam));
                continue;
            }
            if (message.message != WM_TIMER) {
                continue;
            }
            const HHOOK fresh = InstallHook();
            if (fresh == nullptr) {
                PostThreadMessageW(worker_thread_id_, kHookRefreshFailedMessage, GetLastError(), 0);
                continue;
            }
            UnhookWindowsHookEx(hook);
            hook = fresh;
        }
        Disarm();
        UnhookWindowsHookEx(hook);
    }

    static LRESULT CALLBACK KeyboardHook(int code, WPARAM w_param, LPARAM l_param) {
        if (instance_ != nullptr && code >= 0) {
            instance_->OnKeyboardEvent(w_param, *reinterpret_cast<const KBDLLHOOKSTRUCT*>(l_param));
        }
        return CallNextHookEx(nullptr, code, w_param, l_param);
    }

    static LRESULT CALLBACK MouseHook(int code, WPARAM w_param, LPARAM l_param) {
        // Ctrl+Shift+click and Ctrl+Shift+wheel are shortcuts too.
        if (instance_ != nullptr && code >= 0 && w_param != WM_MOUSEMOVE) {
            instance_->Disarm();
        }
        return CallNextHookEx(nullptr, code, w_param, l_param);
    }

    // The helper only watches: every key reaches Windows and the application, so
    // Ctrl+Shift+V, Ctrl+Shift+Esc and the like keep working. The layout changes
    // when the chord is released with nothing else pressed in between.
    void OnKeyboardEvent(WPARAM w_param, const KBDLLHOOKSTRUCT& event) {
        if ((event.flags & LLKHF_INJECTED) != 0) {
            return;
        }

        const DWORD key = event.vkCode;
        const bool is_key_down = w_param == WM_KEYDOWN || w_param == WM_SYSKEYDOWN;

        if (!IsRelevantKey(key)) {
            if (is_key_down) {
                Disarm();
            }
            return;
        }

        // Windows updates the key state after the hooks have run, so key_down_
        // still describes the moment before this event.
        const std::optional<DWORD> partner = HeldPartner(key);
        if (is_key_down) {
            if (partner.has_value() && !key_down_(key) && !HasOtherModifier()) {
                Arm(*partner, key);
            }
            // Auto-repeat included.
            if (armed_) {
                PostThreadMessageW(GetCurrentThreadId(), kMaskMessage, key, 0);
            }
        } else if (armed_) {
            Disarm();
            // No partner means its release was lost (lock screen, UAC prompt).
            if (partner.has_value()) {
                PostThreadMessageW(
                    worker_thread_id_,
                    kSwitchMessage,
                    first_key_,
                    static_cast<LPARAM>(second_key_)
                );
            }
        }
    }

    // Windows has to see the key that completed the chord before the mask key,
    // otherwise its own toggle stays pending. Input sent from inside the hook
    // arrives first, so this runs on the hook thread after the hook returned.
    void MaskWindowsToggle(DWORD key) const {
        // The key state changes once the event has passed all the hooks.
        for (int attempt = 0; attempt < 5 && !key_down_(key); ++attempt) {
            Sleep(1);
        }
        mask_windows_toggle_();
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

    // The held key that would complete the chord with this one.
    std::optional<DWORD> HeldPartner(DWORD key) const {
        for (const DWORD other : {kLeftControl, kRightControl, kLeftAlt, kLeftShift, kRightShift}) {
            if (IsRelevantKey(other) && IsShift(other) != IsShift(key) && key_down_(other)) {
                return other;
            }
        }
        return std::nullopt;
    }

    // Win, Alt or AltGr held next to Ctrl+Shift make it a different shortcut.
    bool HasOtherModifier() const {
        for (const DWORD key :
             {DWORD{VK_LWIN}, DWORD{VK_RWIN}, kLeftAlt, kRightAlt, kLeftControl, kRightControl}) {
            if (!IsPrimaryModifier(key) && key_down_(key)) {
                return true;
            }
        }
        return false;
    }

    void Arm(DWORD first_key, DWORD second_key) {
        armed_ = true;
        first_key_ = first_key;
        second_key_ = second_key;
        // The mouse is watched only while the chord is held.
        if (mouse_hook_ == nullptr) {
            mouse_hook_ = SetWindowsHookExW(WH_MOUSE_LL, MouseHook, GetModuleHandleW(nullptr), 0);
        }
    }

    void Disarm() {
        armed_ = false;
        if (mouse_hook_ != nullptr) {
            UnhookWindowsHookEx(mouse_hook_);
            mouse_hook_ = nullptr;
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

    // The window with keyboard focus can live on another thread than the
    // top-level window (Store apps, hosted controls).
    static HWND FocusedWindow(HWND foreground) {
        GUITHREADINFO info{};
        info.cbSize = sizeof(info);
        const DWORD thread_id = GetWindowThreadProcessId(foreground, nullptr);
        if (thread_id != 0 && GetGUIThreadInfo(thread_id, &info) && info.hwndFocus != nullptr) {
            return info.hwndFocus;
        }
        return foreground;
    }

    static HKL CurrentLayout(HWND window) {
        const HKL layout = GetKeyboardLayout(GetWindowThreadProcessId(window, nullptr));
        if (layout != nullptr) {
            return layout;
        }
        // Classic console windows report no layout; their IME window does.
        const HWND ime = ImmGetDefaultIMEWnd(window);
        return ime == nullptr ? nullptr : GetKeyboardLayout(GetWindowThreadProcessId(ime, nullptr));
    }

    bool SendWinSpace() const {
        std::vector<INPUT> inputs;
        const auto add = [&inputs](DWORD key, DWORD flags) {
            INPUT input{};
            input.type = INPUT_KEYBOARD;
            input.ki.wVk = static_cast<WORD>(key);
            input.ki.dwFlags = flags;
            inputs.push_back(input);
        };

        // Modifiers still held by the user would turn Win+Space into another shortcut.
        for (const DWORD key : {kLeftControl, kRightControl, kLeftAlt, kLeftShift, kRightShift}) {
            if (key_down_(key)) {
                add(key, KEYEVENTF_KEYUP | (key == kRightControl ? KEYEVENTF_EXTENDEDKEY : 0));
            }
        }
        add(VK_LWIN, 0);
        add(VK_SPACE, 0);
        add(VK_SPACE, KEYEVENTF_KEYUP);
        add(VK_LWIN, KEYEVENTF_KEYUP);

        const auto count = static_cast<UINT>(inputs.size());
        return SendInput(count, inputs.data(), sizeof(INPUT)) == count;
    }

    void SwitchNextLayout(DWORD first_key, DWORD second_key, DWORD delay_ms) {
        const HWND foreground = GetForegroundWindow();
        if (foreground == nullptr) {
            logger_.Write(L"Layout switch skipped: no foreground window.");
            return;
        }

        const HWND window = FocusedWindow(foreground);
        const HKL current = CurrentLayout(window);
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
        const std::wstring prefix = L"#" + std::to_wstring(switch_count_) + L" " +
            KeyName(first_key) + L" -> " + KeyName(second_key) + L": " +
            HklText(current) + L" -> " + HklText(target) + L" [" + WindowClass(window) +
            L", " + std::to_wstring(delay_ms) + L" ms]";

        if (options_.dry_run) {
            logger_.Write(prefix + L" (dry run)");
            return;
        }

        // Posted, not sent: a busy application applies the request as soon as it
        // gets to its queue instead of the request timing out.
        if (PostMessageW(window, kInputLanguageChangeRequest, 0, reinterpret_cast<LPARAM>(target))) {
            logger_.Write(prefix + L" (direct request)");
            return;
        }

        const DWORD error = GetLastError();
        if (options_.allow_win_space_fallback && SendWinSpace()) {
            logger_.Write(
                prefix + L": request failed with error " + std::to_wstring(error) +
                L"; used Win+Space fallback"
            );
            return;
        }

        logger_.Write(prefix + L": layout switch failed with error " + std::to_wstring(error));
    }

    Options options_;
    Logger logger_;
    SystemShortcut system_shortcut_;
    HANDLE instance_mutex_ = nullptr;
    std::thread hook_thread_;
    DWORD worker_thread_id_ = 0;
    bool (*key_down_)(DWORD) = IsKeyDown;
    void (*mask_windows_toggle_)() = SendMaskKey;
    HHOOK mouse_hook_ = nullptr;
    bool armed_ = false;
    DWORD first_key_ = 0;
    DWORD second_key_ = 0;
    unsigned long long switch_count_ = 0;
};

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    const Options options = ParseOptions();
    LayoutSwitcher switcher(options);
    return switcher.Run();
}
