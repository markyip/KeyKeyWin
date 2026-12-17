//
// TextService.h
// Core Windows 11 TSF Text Input Processor implementing ITfTextInputProcessorEx and sinks.
//

#pragma once

#include "../Core/KeyKeyEngine.h"
#include "CandidateWindow.h"
#include "FloatingBarWindow.h"
#include "InputBufferWindow.h"
#include "NotifyWindow.h"
#include "PunctuationKeyboardWindow.h"
#include "SymbolWindow.h"

#include <msctf.h>
#include <ctffunc.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace KeyKeyWin {

class KeyKeyLangBarButton;
class KeyKeyCandidateUIElement;

class KeyKeyTextService final
    : public ITfTextInputProcessorEx
    , public ITfThreadMgrEventSink
    , public ITfThreadFocusSink
    , public ITfActiveLanguageProfileNotifySink
    , public ITfKeyEventSink
    , public ITfCompositionSink
    , public ITfTextLayoutSink
    , public ITfTextEditSink
    , public ITfCompartmentEventSink
    , public ITfDisplayAttributeProvider
    , public ITfFnConfigure {
public:
    KeyKeyTextService();
    ~KeyKeyTextService();

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ITfTextInputProcessor
    STDMETHODIMP Activate(ITfThreadMgr* ptim, TfClientId tid) override;
    STDMETHODIMP Deactivate() override;

    // ITfTextInputProcessorEx
    STDMETHODIMP ActivateEx(ITfThreadMgr* ptim, TfClientId tid, DWORD dwFlags) override;

    // ITfThreadMgrEventSink
    STDMETHODIMP OnInitDocumentMgr(ITfDocumentMgr* pdim) override;
    STDMETHODIMP OnUninitDocumentMgr(ITfDocumentMgr* pdim) override;
    STDMETHODIMP OnSetFocus(ITfDocumentMgr* pdimFocus, ITfDocumentMgr* pdimPrevFocus) override;
    STDMETHODIMP OnPushContext(ITfContext* pic) override;
    STDMETHODIMP OnPopContext(ITfContext* pic) override;

    // ITfThreadFocusSink
    STDMETHODIMP OnSetThreadFocus() override;
    STDMETHODIMP OnKillThreadFocus() override;

    // ITfActiveLanguageProfileNotifySink
    STDMETHODIMP OnActivated(REFCLSID clsid, REFGUID guidProfile, BOOL fActivated) override;

    // ITfKeyEventSink
    STDMETHODIMP OnSetFocus(BOOL fForeground) override;
    STDMETHODIMP OnTestKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnTestKeyUp(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnKeyUp(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnPreservedKey(ITfContext* pic, REFGUID rguid, BOOL* pfEaten) override;

    // ITfCompositionSink
    STDMETHODIMP OnCompositionTerminated(TfEditCookie ecWrite, ITfComposition* pComposition) override;

    // ITfTextLayoutSink
    STDMETHODIMP OnLayoutChange(ITfContext* pic, TfLayoutCode lcode, ITfContextView* pView) override;

    // ITfTextEditSink
    STDMETHODIMP OnEndEdit(ITfContext* pic, TfEditCookie ecReadOnly, ITfEditRecord* pEditRecord) override;

    // ITfCompartmentEventSink
    STDMETHODIMP OnChange(REFGUID rguid) override;

    // ITfDisplayAttributeProvider
    STDMETHODIMP EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo** ppEnum) override;
    STDMETHODIMP GetDisplayAttributeInfo(REFGUID guid, ITfDisplayAttributeInfo** ppInfo) override;

    // ITfFunction / ITfFnConfigure
    STDMETHODIMP GetDisplayName(BSTR* pbstrName) override;
    STDMETHODIMP Show(HWND hwndParent, LANGID langid, REFGUID rguidProfile) override;

    // Helpers invoked by KeyKeyLangBarButton
    std::wstring currentModeBadgeGlyph() const;
    std::wstring currentModeTooltip() const;
    std::vector<KeyKeyInputMethodInfo> availableInputMethods() const;
    std::string primaryInputMethod() const;
    std::string uiLanguage() const;
    std::string chineseConverterToggleKey() const;
    bool isAlphanumericMode() const;
    bool isFullWidthMode() const;
    bool isSimplifiedChineseEnabled() const;
    bool isSymbolPickerAvailable() const;
    bool isPunctuationKeyboardAvailable() const;
    bool isFloatingBarEnabled() const;
    bool isFloatingBarMiniMode() const;
    bool isCapsLockAlphanumericMode() const;
    bool isSecureMode() const { return (m_activateFlags & TF_TMF_SECUREMODE) != 0; }
    void toggleAlphanumericFromLangBar();
    void toggleFullWidthFromLangBar();
    void toggleSimplifiedFromLangBar();
    void toggleFloatingBarVisibilityFromUi();
    void toggleFloatingBarMiniModeFromUi();
    void selectInputMethodFromLangBar(const std::string& identifier);
    void openSymbolPopupFromLangBar();
    void openPunctuationKeyboardFromLangBar();
    HRESULT launchPreferencesApp(const std::wstring& arguments);

    // Deterministic unit-testing inspection helpers.
    HRESULT lastEditResult() const { return m_lastEditHr; }
    const std::wstring& pendingCommitText() const { return m_pendingCommitText; }
    uint64_t editGeneration() const { return m_editGeneration; }
    KeyKeyEngineSession* engineSessionForTest() const { return m_session.get(); }
    KeyKeyCandidateUIElement* candidateUIElementForTest() const { return m_uiElement; }
    const CandidateWindow& candidateWindowForTest() const { return m_candidateWindow; }
    CandidateWindow& candidateWindowMutableForTest() { return m_candidateWindow; }
    const FloatingBarWindow& floatingBarWindowForTest() const { return m_floatingBarWindow; }
    FloatingBarWindow& floatingBarWindowMutableForTest() { return m_floatingBarWindow; }
    const InputBufferWindow& inputBufferWindowForTest() const { return m_inputBufferWindow; }
    InputBufferWindow& inputBufferWindowMutableForTest() { return m_inputBufferWindow; }
    const PunctuationKeyboardWindow& punctuationKeyboardWindowForTest() const { return m_punctuationKeyboardWindow; }
    PunctuationKeyboardWindow& punctuationKeyboardWindowMutableForTest() { return m_punctuationKeyboardWindow; }
    const NotifyWindow& notifyWindowForTest() const { return m_notifyWindow; }
    NotifyWindow& notifyWindowMutableForTest() { return m_notifyWindow; }
    const NotifyWindow& toolTipWindowForTest() const { return m_toolTipWindow; }
    const SymbolWindow& symbolWindowForTest() const { return m_symbolWindow; }
    SymbolWindow& symbolWindowMutableForTest() { return m_symbolWindow; }
    bool isUsingFloatingInputBufferForTest() const { return m_usingFloatingInputBuffer; }
    RECT lastCaretRectForTest() const { return m_lastCaretRect; }
    bool hasValidCaretRectForTest() const { return m_hasValidCaretRect; }
    bool hasActiveCompositionForTest() const { return m_composition != nullptr; }
    bool isProfileActiveForTest() const { return m_isProfileActive; }
    bool hasActiveProfileSinkForTest() const { return m_activeProfileSinkCookie != TF_INVALID_COOKIE; }
    bool hasThreadFocusSinkForTest() const { return m_threadFocusSinkCookie != TF_INVALID_COOKIE; }
    DWORD activateFlagsForTest() const { return m_activateFlags; }
    const CandidateWindowData& lastCandidateWindowDataForTest() const { return m_lastCandidateWindowData; }
    bool hasRuntimeForTest() const { return m_runtime != nullptr; }
    HRESULT applyStepResultForTest(ITfContext* context, const KeyKeyStepResult& result) {
        return applyStepResult(context, result, true);
    }

    // Exposed for deterministic TSF range-attribute unit testing.
    static void ApplyDisplayAttributesToRange(TfEditCookie ec,
                                              ITfContext* context,
                                              ITfRange* compRange,
                                              TfGuidAtom inputAttrAtom,
                                              TfGuidAtom targetAttrAtom,
                                              const std::vector<std::pair<size_t, size_t>>& solidHighlightRanges);

private:
    bool initThreadMgrEventSink();
    void uninitThreadMgrEventSink();
    bool initThreadFocusSink();
    void uninitThreadFocusSink();
    bool initActiveLanguageProfileNotifySink();
    void uninitActiveLanguageProfileNotifySink();
    bool initKeyEventSink();
    void uninitKeyEventSink();
    void registerPreservedKeys();
    void unregisterPreservedKeys();
    UINT resolveDesiredSimpToggleVk() const;
    void syncDynamicPreservedKeys();
    void initLangBarItem();
    void uninitLangBarItem();
    void initDisplayAttributeAtoms();
    void adviseTextLayoutSink(ITfContext* context);
    void unadviseTextLayoutSink();
    void initCompartments();
    void uninitCompartments();
    void setCompositionContext(ITfContext* context);
    void setCachedInputScopeContext(ITfContext* context, bool isPassword);
    void clearCachedInputScopeContext();
    void setPendingInputScopeProbeContext(ITfContext* context);
    void invalidateInputScopeCache();
    void resetInlineCompositionCache();
    void ensureActiveContext(ITfContext* context);
    void cleanupCompositionForContextSwitch(ITfContext* oldContext);
    bool queryCompositionCaretRect(TfEditCookie ec,
                                   ITfContext* context,
                                   ITfRange* compRange,
                                   size_t cursorIndex,
                                   RECT& outRect);
    bool querySelectionCaretRect(TfEditCookie ec,
                                 ITfContext* context,
                                 RECT& outRect);
    void primeCaretRectFromContext(ITfContext* context);

    HRESULT applyStepResult(ITfContext* context, const KeyKeyStepResult& result, bool allowAsyncFallback = true);
    HRESULT applyCompositionEdit(TfEditCookie ec,
                                 ITfContext* context,
                                 const KeyKeyStepResult& result,
                                 RECT& outCaretRect,
                                 bool& outCaretRectMeasured,
                                 bool& outCompositionRejected);
    void applyDisplayAttributes(TfEditCookie ec, ITfContext* context, ITfRange* compRange, const KeyKeyStepResult& result);
    void clearDisplayAttributes(TfEditCookie ec, ITfContext* context, ITfRange* range);
    void updateInputBufferPresentation(const KeyKeyStepResult& result, const RECT& caretRect);
    void updateCandidatePresentation(const KeyKeyStepResult& result, const RECT& caretRect);
    void presentAuxiliaryPopups(const KeyKeyStepResult& step, const RECT& anchorRect);
    bool ensureCandidateWindow();
    bool ensureInputBufferWindow();
    bool ensurePunctuationKeyboardWindow();
    bool ensureNotifyWindow();
    bool ensureToolTipWindow();
    bool ensureSymbolWindow();
    bool ensureFloatingBarWindow();
    void toggleSymbolWindow(const RECT* explicitAnchor, bool activateKeyboardNav = true);
    void togglePunctuationKeyboard(const RECT& caretRect);
    void ensureUIElementCreated();
    void onUiElementShowChanged(bool wantShow);
    void endUIElementIfNeeded();
    void syncCompartmentsFromSession();
    FloatingBarState buildFloatingBarState() const;
    void syncFloatingBar(bool allowShow, bool deferredForWinSpace);
    void persistLoaderPlistKey(const std::string& key, const std::string& value);
    void persistFloatingBarPosition(int x, int y);
    void showPopupMenuFromFloatingBar(HMENU hMenu, POINT screenAnchor, bool openAbove);
    UINT showPopupMenuFromSymbolWindow(HMENU hMenu, POINT screenAnchor);
    bool isContextDisabledOrPassword(ITfContext* context);
    void cleanupForDisabledContext(ITfContext* context);
    bool shouldShowOwnCandidatePopup() const;
    bool isOwnPopupHwnd(HWND hwnd) const;
    HWND resolveActiveOwnerHwnd(ITfContext* preferredContext = nullptr) const;
    RECT fallbackCaretRect() const;
    ITfContext* getFocusedContext() const;

    volatile LONG m_refCount;
    ITfThreadMgr* m_threadMgr = nullptr;
    TfClientId m_clientId = TF_CLIENTID_NULL;
    DWORD m_activateFlags = 0;

    DWORD m_threadMgrEventSinkCookie = TF_INVALID_COOKIE;
    DWORD m_threadFocusSinkCookie = TF_INVALID_COOKIE;
    DWORD m_activeProfileSinkCookie = TF_INVALID_COOKIE;
    DWORD m_textLayoutSinkCookie = TF_INVALID_COOKIE;
    DWORD m_textEditSinkCookie = TF_INVALID_COOKIE;
    DWORD m_openCloseCompSinkCookie = TF_INVALID_COOKIE;
    DWORD m_conversionCompSinkCookie = TF_INVALID_COOKIE;
    bool m_updatingCompartments = false;
    bool m_inOwnEditSession = false;
    ITfComposition* m_composition = nullptr;
    ITfContext* m_compositionContext = nullptr;
    ITfContext* m_layoutSinkContext = nullptr;
    ITfContext* m_activeContext = nullptr;
    ITfContext* m_cachedInputScopeContext = nullptr;
    ITfContext* m_pendingInputScopeProbeContext = nullptr;
    uint64_t m_inputScopeGeneration = 0;
    bool m_cachedInputScopeIsPassword = false;
    bool m_hasExplicitFocusLoss = false;
    bool m_isProfileActive = true;
    bool m_hasValidCaretRect = false;
    size_t m_lastCursorIndex = 0;
    std::wstring m_lastInlineComposingText;
    std::vector<std::pair<size_t, size_t>> m_lastInlineHighlightRanges;
    std::wstring m_lastFloatingComposingText;

    TfGuidAtom m_inputAttrAtom = TF_INVALID_GUIDATOM;
    TfGuidAtom m_targetAttrAtom = TF_INVALID_GUIDATOM;
    UINT m_simpToggleVk = 'S';
    bool m_cyclePreservedKeyRegistered = false;
    bool m_fullWidthPreservedKeyRegistered = false;
    bool m_symbolPreservedKeyRegistered = false;
    bool m_symbolTablePreservedKeyRegistered = false;
    bool m_symbolWindowWanted = false;
    bool m_symbolKeyboardNavActive = false;
    bool m_usingFloatingInputBuffer = false;

    uint64_t m_editGeneration = 0;
    std::wstring m_pendingCommitText;
    ITfContext* m_pendingCommitContext = nullptr;
    HRESULT m_lastEditHr = S_OK;

    std::shared_ptr<KeyKeyEngineRuntime> m_runtime;
    std::unique_ptr<KeyKeyEngineSession> m_session;

    KeyKeyLangBarButton* m_langBarButton = nullptr;
    KeyKeyCandidateUIElement* m_uiElement = nullptr;
    DWORD m_uiElementId = TF_INVALID_UIELEMENTID;
    bool m_uiElementActive = false;
    bool m_candidateSessionActive = false;
    bool m_hostWantsUiElementWindow = true;
    CandidateWindowData m_lastCandidateWindowData;
    InputBufferWindowData m_lastInputBufferData;

    CandidateWindow m_candidateWindow;
    FloatingBarWindow m_floatingBarWindow;
    InputBufferWindow m_inputBufferWindow;
    PunctuationKeyboardWindow m_punctuationKeyboardWindow;
    NotifyWindow m_notifyWindow;
    NotifyWindow m_toolTipWindow;
    SymbolWindow m_symbolWindow;
    RECT m_lastCaretRect = {200, 200, 202, 224};
};

} // namespace KeyKeyWin
