//
// KeyKeyEngine.h
// Modernized Windows 11 in-process KeyKey runtime & session facade backed by
// the 2026 pure-Rust engine (`EngineRust`), zero-copy `KeyKeyLexicon.klm`,
// and Windows 11 inbox `winsqlite3.dll`.
// KeyKeyWin created by Keith Li. MIT License.
//

#pragma once

#ifndef WIN32
#define WIN32
#endif

#include <windows.h>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

struct KkRuntime;
struct KkSession;
struct KkPlist;

namespace KeyKeyWin {

namespace OVKeyCode {
constexpr unsigned int Delete = 127;
constexpr unsigned int Backspace = 8;
constexpr unsigned int Up = 30;
constexpr unsigned int Down = 31;
constexpr unsigned int Left = 28;
constexpr unsigned int Right = 29;
constexpr unsigned int Home = 1;
constexpr unsigned int End = 4;
constexpr unsigned int PageUp = 11;
constexpr unsigned int PageDown = 12;
constexpr unsigned int Tab = 9;
constexpr unsigned int Esc = 27;
constexpr unsigned int Space = 32;
constexpr unsigned int Return = 13;
constexpr unsigned int Enter = Return;
} // namespace OVKeyCode

namespace OVKeyMask {
constexpr unsigned int Alt = 0x0001;
constexpr unsigned int Opt = 0x0002;
constexpr unsigned int AltOpt = 0x0003;
constexpr unsigned int Ctrl = 0x0004;
constexpr unsigned int Shift = 0x0008;
constexpr unsigned int Command = 0x0010;
constexpr unsigned int NumLock = 0x0020;
constexpr unsigned int CapsLock = 0x0040;
constexpr unsigned int DirectText = 0x0080;
} // namespace OVKeyMask

struct KeyKeyAppearanceSettings {
    bool horizontalCandidatePanel = false;
    std::string themeMode = "Auto"; // "Auto", "Dark", "Light", "Classic"
    int candidateFontSize = 14;
    bool showNotifyWindow = false;
    bool ignoreShiftToggle = false;
    bool capsLockAlphanumeric = false;
    std::string initialInputMode = "Chinese"; // "Chinese" or "English"
    std::string chineseConverterToggleKey = "s";
    std::string uiLanguage; // "zh_HK", "zh_CN", "en"
    bool toggleInputMethodWithCtrlBackslash = true;
    std::string repeatLastCommitTextKey = "g";
    std::string oneKeyTrigger;
    bool playSoundOnTypingError = true;
    bool showFloatingBar = true;
    bool floatingBarMiniMode = false;
    bool floatingBarAutoHide = false;
    bool shiftSpaceTogglesFullWidth = true;
    int floatingBarPosX = -1;
    int floatingBarPosY = -1;
    bool transparentStatusBar = false;
    bool useFloatingInputBuffer = false;
    bool keyboardFollowCursor = true;
    std::string highlightColor;
    std::string backgroundColor;
    std::string textColor;
    int lastSymbolTablePage = 0;
};

struct KeyKeyInputMethodInfo {
    std::string identifier;
    std::wstring localizedName;
    bool suppressed = false;
};

struct KeyKeySymbolCategory {
    std::wstring name;
    std::vector<std::wstring> items;
    std::vector<std::wstring> itemLabels;
    bool isButtonList = false;
};

struct KeyKeyStepResult {
    bool handled = false;
    bool stateChanged = false;
    bool beep = false;

    std::wstring committedText;
    std::wstring composingText;
    size_t cursorIndex = 0; // UTF-16 offset in composingText
    std::vector<std::pair<size_t, size_t>> solidHighlightRanges; // (utf16Start, utf16Length)

    bool candidateVisible = false;
    bool candidateHorizontal = false;
    std::vector<std::wstring> candidates;      // current page items
    std::vector<std::wstring> allCandidates;   // full candidate list for UILess TSF
    std::vector<wchar_t> selectionKeys;        // current page selection keys
    size_t highlightedCandidateIndex = 0;      // 0-based within current page
    size_t currentPage = 0;
    size_t pageCount = 0;
    size_t candidatesPerPage = 10;

    std::wstring toolTipText;
    std::wstring statusToastTitle;
    std::wstring statusToastBody;
    std::pair<size_t, size_t> readingRangeUtf16 = {0, 0};
    bool candidateInControl = true;

    bool openSymbolWindow = false;
    bool openPunctuationKeyboard = false;
    bool openPreferences = false;
};

// Pure-Rust atomic Apple XML .plist helper with sharing-violation retry & dirty preservation.
class KeyKeyPlistWriter {
public:
    KeyKeyPlistWriter(const std::string& pathUtf8, bool readIfExists);
    ~KeyKeyPlistWriter();

    KeyKeyPlistWriter(const KeyKeyPlistWriter&) = delete;
    KeyKeyPlistWriter& operator=(const KeyKeyPlistWriter&) = delete;

    void setString(const std::string& key, const std::string& value);
    std::string getString(const std::string& key) const;
    bool write();

private:
    KkPlist* m_plist = nullptr;
};

class KeyKeyEngineSession;

class KeyKeyEngineRuntime {
public:
    static constexpr const wchar_t* kRuntimeEvictEventName = L"Local\\KeyKeyWin_EvictRuntimeEvent";

    static std::shared_ptr<KeyKeyEngineRuntime> SharedInstance(HMODULE moduleHandle = nullptr);
    static void EvictSharedInstance();
    static bool IsEvictionSignaled(HMODULE moduleHandle = nullptr);

    // Explicit constructor for isolated unit tests or custom directories.
    KeyKeyEngineRuntime(const std::wstring& dataDir,
                        const std::wstring& userDir,
                        const std::string& localeOverride = "",
                        bool applyAppContainerAcl = false);
    ~KeyKeyEngineRuntime();

    KeyKeyEngineRuntime(const KeyKeyEngineRuntime&) = delete;
    KeyKeyEngineRuntime& operator=(const KeyKeyEngineRuntime&) = delete;

    bool isInitialized() const;
    std::string lastError() const;
    std::string locale() const;
    std::wstring dataDirectory() const;
    std::wstring userDirectory() const;
    std::string databaseVersion() const;

    // 2026 architecture introspection
    static std::string SqliteRuntimeVersion();
    static std::wstring ComposeBopomofoKeysForTest(const std::string& layoutName, const std::string& keys);
    bool isMemoryMappedLexiconActive() const;
    size_t unigramCount() const;
    size_t bigramCount() const;

    std::unique_ptr<KeyKeyEngineSession> createSession();

    // Runtime configuration & mode controls (thread-safe).
    void checkAndReloadConfigIfNeeded(bool force = false);
    void checkConfigStampsNow();
    static void SignalConfigReloadEvent();
    static void SignalConfigReloadForUserDir(const std::wstring& userDir);

    KeyKeyAppearanceSettings appearanceSettings() const;
    std::vector<KeyKeyInputMethodInfo> availableInputMethods() const;
    std::string primaryInputMethod() const;
    std::wstring primaryInputMethodLocalizedName() const;
    bool setPrimaryInputMethod(const std::string& identifier);
    std::string cycleNextInputMethod();

    bool isSimplifiedChineseEnabled() const;
    bool toggleSimplifiedChinese();
    bool setSimplifiedChineseEnabled(bool enabled);

    std::string activeReverseLookup() const;
    bool setReverseLookup(const std::string& identifier);

    std::vector<KeyKeySymbolCategory> symbolCategories() const;

    std::wstring convertOutputFilters(const std::wstring& input) const;

    // Utilities
    static std::wstring Utf8ToWide(const std::string& utf8);
    static std::string WideToUtf8(const std::wstring& wide);
    static bool IsEnglishUiLocaleTag(const std::string& tag);
    static bool IsSimplifiedChineseUiLocaleTag(const std::string& tag);
    static std::wstring ResolveCanonicalRoamingAppData();
    static bool EnsureDirectoryAppContainerAccessible(const std::wstring& dirPath);
    static bool ConfigureUserDirectoryAppContainerAccess(const std::wstring& userDir);
    static bool IsUserDirectoryAppContainerConfigured(const std::wstring& userDir);
    static std::wstring ResolveDefaultDataDirectory(HMODULE moduleHandle);
    static std::wstring ResolveDefaultUserDirectory(bool applyAcl);
    static bool IsDirectoryWritableForTest(const std::wstring& dirPath);

    // Deterministic US-QWERTY shifted printable ASCII translation required by KeyKeyCore.
    static bool PrintableAsciiFromVirtualKey(UINT vk, bool shiftDown, bool capsLockOn, char& outChar);

private:
    friend class KeyKeyEngineSession;

    bool initializeLocked();
    void refreshAppearanceLocked();
    void loadSymbolCategoriesLocked();

    mutable std::recursive_mutex m_mutex;
    bool m_initialized = false;
    std::string m_lastError;
    std::string m_locale;
    std::wstring m_dataDir;
    std::wstring m_userDir;
    std::string m_databaseVersion;

    KkRuntime* m_rustRuntime = nullptr;

    KeyKeyAppearanceSettings m_appearance;
    mutable bool m_symbolCategoriesLoaded = false;
    mutable std::vector<KeyKeySymbolCategory> m_symbolCategories;
    HANDLE m_reloadEvent = nullptr;
    std::string m_lastReloadGenToken;
};

class KeyKeyEngineSession {
public:
    explicit KeyKeyEngineSession(KeyKeyEngineRuntime* runtime);
    ~KeyKeyEngineSession();

    KeyKeyEngineSession(const KeyKeyEngineSession&) = delete;
    KeyKeyEngineSession& operator=(const KeyKeyEngineSession&) = delete;

    void activate();
    void deactivate();
    void clearComposition();
    void cancelPendingShiftTap();

    bool isAlphanumericMode() const;
    void setAlphanumericMode(bool alphanumeric);
    bool isFullWidthMode() const;
    void setFullWidthMode(bool fullWidth);
    bool isComposing() const;
    bool isCandidateVisible() const;

    // Virtual-key entry point for Windows TSF (handles shortcuts, Shift tap, CapsLock, and key mapping).
    KeyKeyStepResult handleVirtualKey(UINT vk,
                                      UINT scanCode,
                                      const BYTE keyState[256],
                                      bool isKeyUp,
                                      bool testOnly);

    // Direct key entry point (for unit tests and programmatic control).
    KeyKeyStepResult handleOVKey(unsigned int keyCode,
                                 unsigned int ovModifiers,
                                 const std::string& directText = "");

    // Mouse click or UILess selection on candidate list.
    KeyKeyStepResult highlightCandidateAtGlobalIndex(size_t globalIndex);
    KeyKeyStepResult selectCandidateAtPageIndex(size_t pageLocalIndex);
    KeyKeyStepResult changeCandidatePage(bool nextPage);
    KeyKeyStepResult cancelCandidates();

    // Commit symbol / canned phrase through active output filters (e.g. TC2SC).
    KeyKeyStepResult commitDirectText(const std::wstring& text);

    // Repeat the most recently committed phrase/text (`Ctrl+Alt+G`).
    KeyKeyStepResult repeatLastCommittedText();

    // Refresh snapshot of current composition and candidate state.
    KeyKeyStepResult snapshotState() const;

    // Mode helpers that return toast info when notifications are enabled.
    KeyKeyStepResult toggleAlphanumericModeWithToast();
    KeyKeyStepResult toggleFullWidthModeWithToast();
    KeyKeyStepResult toggleSimplifiedChineseWithToast();
    KeyKeyStepResult cycleInputMethodWithToast();
    KeyKeyStepResult selectInputMethodWithToast(const std::string& identifier);

private:
    KeyKeyStepResult populateSnapshotLocked(bool handled) const;
    std::wstring toFullWidthAscii(char c) const;
    bool shouldPassThroughWhenIdle(UINT vk, bool ctrl, bool alt, bool win, bool shift) const;

    KeyKeyEngineRuntime* m_runtime = nullptr;
    KkSession* m_rustSession = nullptr;
    bool m_activated = false;
    bool m_alphanumericMode = false;
    bool m_fullWidthMode = false;
    bool m_shiftTapPending = false;
    ULONGLONG m_shiftDownTick = 0;
};

} // namespace KeyKeyWin
