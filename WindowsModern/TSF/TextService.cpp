//
// TextService.cpp
// Core Windows 11 TSF Text Input Processor implementing ITfTextInputProcessorEx and sinks.
//

#include "TextService.h"
#include "ComServer.h"
#include "DisplayAttribute.h"
#include "EditSession.h"
#include "Guids.h"
#include "LangBarButton.h"
#include "ThemeHelper.h"
#include "UIElement.h"

#include <inputscope.h>
#include <oleauto.h>
#include <shellapi.h>

#include <algorithm>
#include <new>

#ifndef TF_TMF_IMMERSIVEMODE
#define TF_TMF_IMMERSIVEMODE 0x40000000
#endif

namespace KeyKeyWin {

namespace {

bool IsSecureMode(DWORD flags) {
    return (flags & TF_TMF_SECUREMODE) != 0;
}

bool IsImmersiveMode(DWORD flags) {
    return (flags & TF_TMF_IMMERSIVEMODE) != 0;
}

bool IsNonImmersiveGameUiLessMode(DWORD flags) {
    return ((flags & TF_TMF_UIELEMENTENABLEDONLY) != 0) && !IsImmersiveMode(flags);
}

bool IsPasswordOrPinInputScope(InputScope scope) {
    return scope == IS_PASSWORD ||
           scope == IS_NUMERIC_PASSWORD ||
           scope == IS_NUMERIC_PIN ||
           scope == IS_ALPHANUMERIC_PIN ||
           scope == IS_ALPHANUMERIC_PIN_SET;
}

bool IsKeyboardDisabledCompartment(IUnknown* owner) {
    if (!owner) {
        return false;
    }
    ITfCompartmentMgr* compMgr = nullptr;
    if (FAILED(owner->QueryInterface(IID_ITfCompartmentMgr, reinterpret_cast<void**>(&compMgr))) || !compMgr) {
        return false;
    }
    bool disabled = false;
    ITfCompartment* comp = nullptr;
    if (SUCCEEDED(compMgr->GetCompartment(GUID_COMPARTMENT_KEYBOARD_DISABLED, &comp)) && comp) {
        VARIANT var;
        VariantInit(&var);
        if (SUCCEEDED(comp->GetValue(&var)) && var.vt == VT_I4 && var.lVal != 0) {
            disabled = true;
        }
        VariantClear(&var);
        comp->Release();
    }
    compMgr->Release();
    return disabled;
}

std::wstring GetSiblingExePath(HINSTANCE hInst, const wchar_t* exeName) {
    std::wstring path;
    if (FAILED(GetModuleFullPath(hInst, path)) || path.empty()) {
        return exeName;
    }
    size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) {
        return exeName;
    }
    return path.substr(0, pos + 1) + exeName;
}

HRESULT ShellExecuteStatusToHresult(INT_PTR code, DWORD lastError) {
    if (code > 32) {
        return S_OK;
    }
    if (lastError != ERROR_SUCCESS) {
        return HRESULT_FROM_WIN32(lastError);
    }
    switch (code) {
        case 0:
        case SE_ERR_OOM:          return E_OUTOFMEMORY;
        case ERROR_FILE_NOT_FOUND:return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        case ERROR_PATH_NOT_FOUND:return HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
        case ERROR_BAD_FORMAT:    return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
        case SE_ERR_ACCESSDENIED: return E_ACCESSDENIED;
        case SE_ERR_SHARE:        return HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION);
        default:                  return E_FAIL;
    }
}

} // namespace

KeyKeyTextService::KeyKeyTextService()
    : m_refCount(1) {
    DllAddRef();
}

KeyKeyTextService::~KeyKeyTextService() {
    unadviseTextLayoutSink();
    if (m_composition) {
        m_composition->Release();
        m_composition = nullptr;
    }
    setCompositionContext(nullptr);
    invalidateInputScopeCache();
    if (m_activeContext) {
        m_activeContext->Release();
        m_activeContext = nullptr;
    }
    if (m_uiElement) {
        m_uiElement->setShowCallback(nullptr);
        m_uiElement->setBehaviorCallbacks(nullptr, nullptr, nullptr);
        m_uiElement->setDocumentMgr(nullptr);
        m_uiElement->Release();
        m_uiElement = nullptr;
    }
    if (m_langBarButton) {
        m_langBarButton->detachOwner();
        m_langBarButton->Release();
        m_langBarButton = nullptr;
    }
    m_candidateWindow.destroy();
    m_floatingBarWindow.destroy();
    m_inputBufferWindow.destroy();
    m_punctuationKeyboardWindow.destroy();
    m_notifyWindow.destroy();
    m_toolTipWindow.destroy();
    m_symbolWindow.destroy();
    DllRelease();
}

STDMETHODIMP KeyKeyTextService::QueryInterface(REFIID riid, void** ppvObj) {
    if (!ppvObj) {
        return E_INVALIDARG;
    }
    *ppvObj = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) ||
        IsEqualIID(riid, IID_ITfTextInputProcessor) ||
        IsEqualIID(riid, IID_ITfTextInputProcessorEx)) {
        *ppvObj = static_cast<ITfTextInputProcessorEx*>(this);
    } else if (IsEqualIID(riid, IID_ITfThreadMgrEventSink)) {
        *ppvObj = static_cast<ITfThreadMgrEventSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfThreadFocusSink)) {
        *ppvObj = static_cast<ITfThreadFocusSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfActiveLanguageProfileNotifySink)) {
        *ppvObj = static_cast<ITfActiveLanguageProfileNotifySink*>(this);
    } else if (IsEqualIID(riid, IID_ITfKeyEventSink)) {
        *ppvObj = static_cast<ITfKeyEventSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfCompositionSink)) {
        *ppvObj = static_cast<ITfCompositionSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfTextLayoutSink)) {
        *ppvObj = static_cast<ITfTextLayoutSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfTextEditSink)) {
        *ppvObj = static_cast<ITfTextEditSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfCompartmentEventSink)) {
        *ppvObj = static_cast<ITfCompartmentEventSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfDisplayAttributeProvider)) {
        *ppvObj = static_cast<ITfDisplayAttributeProvider*>(this);
    } else if (IsEqualIID(riid, IID_ITfFunction) || IsEqualIID(riid, IID_ITfFnConfigure)) {
        *ppvObj = static_cast<ITfFnConfigure*>(this);
    }

    if (*ppvObj) {
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) KeyKeyTextService::AddRef() {
    return static_cast<ULONG>(InterlockedIncrement(&m_refCount));
}

STDMETHODIMP_(ULONG) KeyKeyTextService::Release() {
    LONG c = InterlockedDecrement(&m_refCount);
    if (c == 0) {
        delete this;
    }
    return static_cast<ULONG>(c);
}

STDMETHODIMP KeyKeyTextService::Activate(ITfThreadMgr* ptim, TfClientId tid) {
    return ActivateEx(ptim, tid, 0);
}

STDMETHODIMP KeyKeyTextService::ActivateEx(ITfThreadMgr* ptim, TfClientId tid, DWORD dwFlags) {
    if (!ptim) {
        return E_INVALIDARG;
    }
    if (m_threadMgr) {
        Deactivate();
    }

    auto runtime = KeyKeyEngineRuntime::SharedInstance(g_hInstance);
    if (!runtime || !runtime->isInitialized()) {
        m_session.reset();
        m_runtime.reset();
        return E_FAIL;
    }
    runtime->checkConfigStampsNow();
    auto session = runtime->createSession();
    if (!session) {
        m_session.reset();
        m_runtime.reset();
        return E_FAIL;
    }

    m_threadMgr = ptim;
    m_threadMgr->AddRef();
    m_clientId = tid;
    m_activateFlags = dwFlags;
    // Windows 11 UWP/XAML/SearchHost expose TF_TMF_IMMERSIVEMODE via ITfThreadMgrEx::GetActiveFlags,
    // not via ActivateEx dwFlags. Merge authoritative thread-manager flags so immersive hosts are
    // distinguished from non-immersive fullscreen DirectX UILess games.
    ITfThreadMgrEx* tmEx = nullptr;
    if (SUCCEEDED(m_threadMgr->QueryInterface(IID_ITfThreadMgrEx, reinterpret_cast<void**>(&tmEx))) && tmEx) {
        DWORD activeFlags = 0;
        if (SUCCEEDED(tmEx->GetActiveFlags(&activeFlags))) {
            m_activateFlags |= (activeFlags & (TF_TMF_IMMERSIVEMODE | TF_TMF_SECUREMODE | TF_TMF_UIELEMENTENABLEDONLY));
        }
        tmEx->Release();
    }
    m_hasExplicitFocusLoss = false;
    m_isProfileActive = true;
    m_hasValidCaretRect = false;
    resetInlineCompositionCache();
    m_symbolWindowWanted = false;
    m_usingFloatingInputBuffer = false;
    m_lastInputBufferData = {};
    invalidateInputScopeCache();
    setCompositionContext(nullptr);
    m_pendingCommitText.clear();
    m_pendingCommitContext = nullptr;
    m_lastEditHr = S_OK;

    m_runtime = std::move(runtime);
    m_session = std::move(session);
    m_session->activate();

    initDisplayAttributeAtoms();

    if (!initThreadMgrEventSink()) {
        Deactivate();
        m_runtime.reset();
        return E_FAIL;
    }
    // Non-fatal on minimal mock hosts that do not expose IID_ITfThreadFocusSink or IID_ITfActiveLanguageProfileNotifySink.
    (void)initThreadFocusSink();
    (void)initActiveLanguageProfileNotifySink();
    if (!initKeyEventSink()) {
        Deactivate();
        m_runtime.reset();
        return E_FAIL;
    }

    registerPreservedKeys();
    initLangBarItem();
    initCompartments();

    ITfDocumentMgr* focusedDoc = nullptr;
    if (SUCCEEDED(m_threadMgr->GetFocus(&focusedDoc)) && focusedDoc) {
        focusedDoc->GetTop(&m_activeContext);
        focusedDoc->Release();
        if (m_activeContext) {
            adviseTextLayoutSink(m_activeContext);
            primeCaretRectFromContext(m_activeContext);
        }
    }
    if (isFloatingBarEnabled()) {
        ensureFloatingBarWindow();
    }
    syncFloatingBar(true, true);
    return S_OK;
}

STDMETHODIMP KeyKeyTextService::Deactivate() {
    ++m_editGeneration;
    m_pendingCommitText.clear();
    m_pendingCommitContext = nullptr;
    m_hasExplicitFocusLoss = false;
    m_hasValidCaretRect = false;
    resetInlineCompositionCache();
    m_symbolWindowWanted = false;
    m_usingFloatingInputBuffer = false;
    m_lastInputBufferData = {};
    invalidateInputScopeCache();

    endUIElementIfNeeded();
    if (m_uiElement) {
        m_uiElement->setShowCallback(nullptr);
        m_uiElement->setBehaviorCallbacks(nullptr, nullptr, nullptr);
        m_uiElement->setDocumentMgr(nullptr);
        m_uiElement->Release();
        m_uiElement = nullptr;
    }
    m_candidateWindow.hide();
    m_floatingBarWindow.hide();
    m_inputBufferWindow.hide();
    m_punctuationKeyboardWindow.hide();
    m_notifyWindow.hide();
    m_toolTipWindow.hide();
    m_symbolWindow.hide();

    uninitCompartments();
    uninitLangBarItem();
    unregisterPreservedKeys();
    uninitKeyEventSink();
    uninitActiveLanguageProfileNotifySink();
    uninitThreadFocusSink();
    uninitThreadMgrEventSink();
    unadviseTextLayoutSink();
    m_isProfileActive = false;

    if (m_composition) {
        m_composition->Release();
        m_composition = nullptr;
    }
    setCompositionContext(nullptr);
    invalidateInputScopeCache();
    if (m_activeContext) {
        m_activeContext->Release();
        m_activeContext = nullptr;
    }

    // Critical invariant: destroy EngineSession in Deactivate so SmartMandarin flushes learned bigrams to disk,
    // and reset m_runtime on this service instance; the process-wide warm cache stays ready across Win+Space
    // and is evicted cleanly in DllCanUnloadNow() or immediately when Local\KeyKeyWin_EvictRuntimeEvent is signaled.
    if (m_session) {
        m_session->deactivate();
        m_session.reset();
    }
    m_runtime.reset();
    if (KeyKeyEngineRuntime::IsEvictionSignaled(g_hInstance)) {
        KeyKeyEngineRuntime::EvictSharedInstance();
        EvictSharedDirect2DFactories();
    }

    if (m_threadMgr) {
        m_threadMgr->Release();
        m_threadMgr = nullptr;
    }
    m_clientId = TF_CLIENTID_NULL;
    m_activateFlags = 0;
    return S_OK;
}

bool KeyKeyTextService::initThreadMgrEventSink() {
    if (!m_threadMgr) {
        return false;
    }
    ITfSource* source = nullptr;
    if (FAILED(m_threadMgr->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source))) || !source) {
        return false;
    }
    HRESULT hr = source->AdviseSink(IID_ITfThreadMgrEventSink,
                                    static_cast<ITfThreadMgrEventSink*>(this),
                                    &m_threadMgrEventSinkCookie);
    source->Release();
    return SUCCEEDED(hr);
}

void KeyKeyTextService::uninitThreadMgrEventSink() {
    if (!m_threadMgr || m_threadMgrEventSinkCookie == TF_INVALID_COOKIE) {
        return;
    }
    ITfSource* source = nullptr;
    if (SUCCEEDED(m_threadMgr->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source))) && source) {
        source->UnadviseSink(m_threadMgrEventSinkCookie);
        source->Release();
    }
    m_threadMgrEventSinkCookie = TF_INVALID_COOKIE;
}

bool KeyKeyTextService::initThreadFocusSink() {
    if (!m_threadMgr) {
        return false;
    }
    ITfSource* source = nullptr;
    if (FAILED(m_threadMgr->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source))) || !source) {
        return false;
    }
    DWORD cookie = TF_INVALID_COOKIE;
    HRESULT hr = source->AdviseSink(IID_ITfThreadFocusSink,
                                    static_cast<ITfThreadFocusSink*>(this),
                                    &cookie);
    source->Release();
    if (SUCCEEDED(hr) && cookie != TF_INVALID_COOKIE) {
        m_threadFocusSinkCookie = cookie;
        return true;
    }
    return false;
}

void KeyKeyTextService::uninitThreadFocusSink() {
    if (!m_threadMgr || m_threadFocusSinkCookie == TF_INVALID_COOKIE) {
        return;
    }
    ITfSource* source = nullptr;
    if (SUCCEEDED(m_threadMgr->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source))) && source) {
        source->UnadviseSink(m_threadFocusSinkCookie);
        source->Release();
    }
    m_threadFocusSinkCookie = TF_INVALID_COOKIE;
}

bool KeyKeyTextService::initActiveLanguageProfileNotifySink() {
    if (!m_threadMgr) {
        return false;
    }
    ITfSource* source = nullptr;
    if (FAILED(m_threadMgr->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source))) || !source) {
        return false;
    }
    DWORD cookie = TF_INVALID_COOKIE;
    HRESULT hr = source->AdviseSink(IID_ITfActiveLanguageProfileNotifySink,
                                    static_cast<ITfActiveLanguageProfileNotifySink*>(this),
                                    &cookie);
    source->Release();
    if (SUCCEEDED(hr) && cookie != TF_INVALID_COOKIE) {
        m_activeProfileSinkCookie = cookie;
        return true;
    }
    return false;
}

void KeyKeyTextService::uninitActiveLanguageProfileNotifySink() {
    if (!m_threadMgr || m_activeProfileSinkCookie == TF_INVALID_COOKIE) {
        return;
    }
    ITfSource* source = nullptr;
    if (SUCCEEDED(m_threadMgr->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source))) && source) {
        source->UnadviseSink(m_activeProfileSinkCookie);
        source->Release();
    }
    m_activeProfileSinkCookie = TF_INVALID_COOKIE;
}

bool KeyKeyTextService::initKeyEventSink() {
    if (!m_threadMgr) {
        return false;
    }
    ITfKeystrokeMgr* keyMgr = nullptr;
    if (FAILED(m_threadMgr->QueryInterface(IID_ITfKeystrokeMgr, reinterpret_cast<void**>(&keyMgr))) || !keyMgr) {
        return false;
    }
    HRESULT hr = keyMgr->AdviseKeyEventSink(m_clientId, static_cast<ITfKeyEventSink*>(this), TRUE);
    keyMgr->Release();
    return SUCCEEDED(hr);
}

void KeyKeyTextService::uninitKeyEventSink() {
    if (!m_threadMgr) {
        return;
    }
    ITfKeystrokeMgr* keyMgr = nullptr;
    if (SUCCEEDED(m_threadMgr->QueryInterface(IID_ITfKeystrokeMgr, reinterpret_cast<void**>(&keyMgr))) && keyMgr) {
        keyMgr->UnadviseKeyEventSink(m_clientId);
        keyMgr->Release();
    }
}

void KeyKeyTextService::registerPreservedKeys() {
    if (!m_threadMgr) {
        return;
    }
    ITfKeystrokeMgr* keyMgr = nullptr;
    if (FAILED(m_threadMgr->QueryInterface(IID_ITfKeystrokeMgr, reinterpret_cast<void**>(&keyMgr))) || !keyMgr) {
        return;
    }

    m_fullWidthPreservedKeyRegistered = false;
    if (!m_runtime || m_runtime->appearanceSettings().shiftSpaceTogglesFullWidth) {
        TF_PRESERVEDKEY pkFullWidth = {VK_SPACE, TF_MOD_SHIFT};
        if (SUCCEEDED(keyMgr->PreserveKey(m_clientId, GUID_KeyKeyPreservedKey_FullWidth, &pkFullWidth, L"Full/Half Width", 15))) {
            m_fullWidthPreservedKeyRegistered = true;
        }
    }

    m_cyclePreservedKeyRegistered = false;
    if (!m_runtime || m_runtime->appearanceSettings().toggleInputMethodWithCtrlBackslash) {
        TF_PRESERVEDKEY pkCycle = {VK_OEM_5, TF_MOD_CONTROL};
        if (SUCCEEDED(keyMgr->PreserveKey(m_clientId, GUID_KeyKeyPreservedKey_CycleIM, &pkCycle, L"Cycle Input Method", 18))) {
            m_cyclePreservedKeyRegistered = true;
        }
    }

    m_symbolPreservedKeyRegistered = false;
    if (isPunctuationKeyboardAvailable()) {
        TF_PRESERVEDKEY pkSymbol = {VK_OEM_COMMA, TF_MOD_CONTROL | TF_MOD_ALT};
        if (SUCCEEDED(keyMgr->PreserveKey(m_clientId, GUID_KeyKeyPreservedKey_Symbol, &pkSymbol, L"Punctuation Keyboard", 20))) {
            m_symbolPreservedKeyRegistered = true;
        }
    }

    m_symbolTablePreservedKeyRegistered = false;
    if (isSymbolPickerAvailable()) {
        TF_PRESERVEDKEY pkTable = {VK_OEM_PERIOD, TF_MOD_CONTROL | TF_MOD_ALT};
        if (SUCCEEDED(keyMgr->PreserveKey(m_clientId, GUID_KeyKeyPreservedKey_SymbolTable, &pkTable, L"Symbol Table", 12))) {
            m_symbolTablePreservedKeyRegistered = true;
        }
    }

    m_simpToggleVk = resolveDesiredSimpToggleVk();
    if (m_simpToggleVk != 0) {
        TF_PRESERVEDKEY pkSimp = {m_simpToggleVk, TF_MOD_CONTROL | TF_MOD_ALT};
        keyMgr->PreserveKey(m_clientId, GUID_KeyKeyPreservedKey_SimpToggle, &pkSimp, L"Simplified Output", 17);
    }

    keyMgr->Release();
}

UINT KeyKeyTextService::resolveDesiredSimpToggleVk() const {
    if (!m_runtime) {
        return 'S';
    }
    std::string toggleKey = m_runtime->appearanceSettings().chineseConverterToggleKey;
    if (toggleKey.empty()) {
        return 0;
    }
    char ch = toggleKey[0];
    if (ch >= 'a' && ch <= 'z') {
        ch = static_cast<char>(ch - 'a' + 'A');
    }
    if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')) {
        return static_cast<UINT>(static_cast<unsigned char>(ch));
    }
    return 0;
}

void KeyKeyTextService::syncDynamicPreservedKeys() {
    if (!m_threadMgr) {
        return;
    }
    const UINT desiredVk = resolveDesiredSimpToggleVk();
    const bool wantCycle = !m_runtime || m_runtime->appearanceSettings().toggleInputMethodWithCtrlBackslash;
    const bool wantFullWidth = !m_runtime || m_runtime->appearanceSettings().shiftSpaceTogglesFullWidth;
    if (desiredVk == m_simpToggleVk && wantCycle == m_cyclePreservedKeyRegistered &&
        wantFullWidth == m_fullWidthPreservedKeyRegistered) {
        return;
    }
    ITfKeystrokeMgr* keyMgr = nullptr;
    if (FAILED(m_threadMgr->QueryInterface(IID_ITfKeystrokeMgr, reinterpret_cast<void**>(&keyMgr))) || !keyMgr) {
        return;
    }
    if (wantFullWidth != m_fullWidthPreservedKeyRegistered) {
        TF_PRESERVEDKEY pkFullWidth = {VK_SPACE, TF_MOD_SHIFT};
        if (wantFullWidth) {
            if (SUCCEEDED(keyMgr->PreserveKey(m_clientId, GUID_KeyKeyPreservedKey_FullWidth, &pkFullWidth, L"Full/Half Width", 15))) {
                m_fullWidthPreservedKeyRegistered = true;
            }
        } else {
            keyMgr->UnpreserveKey(GUID_KeyKeyPreservedKey_FullWidth, &pkFullWidth);
            m_fullWidthPreservedKeyRegistered = false;
        }
    }
    if (wantCycle != m_cyclePreservedKeyRegistered) {
        TF_PRESERVEDKEY pkCycle = {VK_OEM_5, TF_MOD_CONTROL};
        if (wantCycle) {
            if (SUCCEEDED(keyMgr->PreserveKey(m_clientId, GUID_KeyKeyPreservedKey_CycleIM, &pkCycle, L"Cycle Input Method", 18))) {
                m_cyclePreservedKeyRegistered = true;
            }
        } else {
            keyMgr->UnpreserveKey(GUID_KeyKeyPreservedKey_CycleIM, &pkCycle);
            m_cyclePreservedKeyRegistered = false;
        }
    }
    if (desiredVk != m_simpToggleVk) {
        if (m_simpToggleVk != 0) {
            TF_PRESERVEDKEY oldPk = {m_simpToggleVk, TF_MOD_CONTROL | TF_MOD_ALT};
            keyMgr->UnpreserveKey(GUID_KeyKeyPreservedKey_SimpToggle, &oldPk);
        }
        if (desiredVk == 0) {
            m_simpToggleVk = 0;
        } else {
            TF_PRESERVEDKEY newPk = {desiredVk, TF_MOD_CONTROL | TF_MOD_ALT};
            if (SUCCEEDED(keyMgr->PreserveKey(m_clientId, GUID_KeyKeyPreservedKey_SimpToggle, &newPk, L"Simplified Output", 17))) {
                m_simpToggleVk = desiredVk;
            } else {
                m_simpToggleVk = 0;
            }
        }
    }
    keyMgr->Release();
}

void KeyKeyTextService::unregisterPreservedKeys() {
    if (!m_threadMgr) {
        return;
    }
    ITfKeystrokeMgr* keyMgr = nullptr;
    if (FAILED(m_threadMgr->QueryInterface(IID_ITfKeystrokeMgr, reinterpret_cast<void**>(&keyMgr))) || !keyMgr) {
        return;
    }
    if (m_fullWidthPreservedKeyRegistered) {
        TF_PRESERVEDKEY pkFullWidth = {VK_SPACE, TF_MOD_SHIFT};
        keyMgr->UnpreserveKey(GUID_KeyKeyPreservedKey_FullWidth, &pkFullWidth);
        m_fullWidthPreservedKeyRegistered = false;
    }
    if (m_cyclePreservedKeyRegistered) {
        TF_PRESERVEDKEY pkCycle = {VK_OEM_5, TF_MOD_CONTROL};
        keyMgr->UnpreserveKey(GUID_KeyKeyPreservedKey_CycleIM, &pkCycle);
        m_cyclePreservedKeyRegistered = false;
    }
    if (m_symbolPreservedKeyRegistered) {
        TF_PRESERVEDKEY pkSymbol = {VK_OEM_COMMA, TF_MOD_CONTROL | TF_MOD_ALT};
        keyMgr->UnpreserveKey(GUID_KeyKeyPreservedKey_Symbol, &pkSymbol);
        m_symbolPreservedKeyRegistered = false;
    }
    if (m_symbolTablePreservedKeyRegistered) {
        TF_PRESERVEDKEY pkTable = {VK_OEM_PERIOD, TF_MOD_CONTROL | TF_MOD_ALT};
        keyMgr->UnpreserveKey(GUID_KeyKeyPreservedKey_SymbolTable, &pkTable);
        m_symbolTablePreservedKeyRegistered = false;
    }
    if (m_simpToggleVk != 0) {
        TF_PRESERVEDKEY pkSimp = {m_simpToggleVk, TF_MOD_CONTROL | TF_MOD_ALT};
        keyMgr->UnpreserveKey(GUID_KeyKeyPreservedKey_SimpToggle, &pkSimp);
        m_simpToggleVk = 0;
    }
    keyMgr->Release();
}

void KeyKeyTextService::initLangBarItem() {
    if (!m_threadMgr || IsSecureMode(m_activateFlags)) {
        return;
    }
    ITfLangBarItemMgr* mgr = nullptr;
    if (FAILED(m_threadMgr->QueryInterface(IID_ITfLangBarItemMgr, reinterpret_cast<void**>(&mgr))) || !mgr) {
        return;
    }
    m_langBarButton = new (std::nothrow) KeyKeyLangBarButton(this);
    if (m_langBarButton) {
        if (FAILED(mgr->AddItem(static_cast<ITfLangBarItemButton*>(m_langBarButton)))) {
            m_langBarButton->detachOwner();
            m_langBarButton->Release();
            m_langBarButton = nullptr;
        }
    }
    mgr->Release();
}

void KeyKeyTextService::uninitLangBarItem() {
    if (!m_langBarButton) {
        return;
    }
    if (m_threadMgr) {
        ITfLangBarItemMgr* mgr = nullptr;
        if (SUCCEEDED(m_threadMgr->QueryInterface(IID_ITfLangBarItemMgr, reinterpret_cast<void**>(&mgr))) && mgr) {
            mgr->RemoveItem(static_cast<ITfLangBarItemButton*>(m_langBarButton));
            mgr->Release();
        }
    }
    m_langBarButton->detachOwner();
    m_langBarButton->Release();
    m_langBarButton = nullptr;
}

void KeyKeyTextService::initDisplayAttributeAtoms() {
    ITfCategoryMgr* catMgr = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_ITfCategoryMgr, reinterpret_cast<void**>(&catMgr))) && catMgr) {
        catMgr->RegisterGUID(GUID_KeyKeyDisplayAttrInput, &m_inputAttrAtom);
        catMgr->RegisterGUID(GUID_KeyKeyDisplayAttrTarget, &m_targetAttrAtom);
        catMgr->Release();
    }
}

void KeyKeyTextService::adviseTextLayoutSink(ITfContext* context) {
    if (m_layoutSinkContext == context) {
        return;
    }
    unadviseTextLayoutSink();
    if (!context) {
        return;
    }
    ITfSource* source = nullptr;
    if (SUCCEEDED(context->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source))) && source) {
        DWORD layoutCookie = TF_INVALID_COOKIE;
        DWORD editCookie = TF_INVALID_COOKIE;
        const bool advisedLayout =
            SUCCEEDED(source->AdviseSink(IID_ITfTextLayoutSink,
                                         static_cast<ITfTextLayoutSink*>(this),
                                         &layoutCookie)) && layoutCookie != TF_INVALID_COOKIE;
        const bool advisedEdit =
            SUCCEEDED(source->AdviseSink(IID_ITfTextEditSink,
                                         static_cast<ITfTextEditSink*>(this),
                                         &editCookie)) && editCookie != TF_INVALID_COOKIE;
        if (advisedLayout || advisedEdit) {
            m_layoutSinkContext = context;
            m_layoutSinkContext->AddRef();
            m_textLayoutSinkCookie = advisedLayout ? layoutCookie : TF_INVALID_COOKIE;
            m_textEditSinkCookie = advisedEdit ? editCookie : TF_INVALID_COOKIE;
        }
        source->Release();
    }
}

void KeyKeyTextService::unadviseTextLayoutSink() {
    if (m_layoutSinkContext) {
        if (m_textLayoutSinkCookie != TF_INVALID_COOKIE || m_textEditSinkCookie != TF_INVALID_COOKIE) {
            ITfSource* source = nullptr;
            if (SUCCEEDED(m_layoutSinkContext->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source))) && source) {
                if (m_textLayoutSinkCookie != TF_INVALID_COOKIE) {
                    source->UnadviseSink(m_textLayoutSinkCookie);
                }
                if (m_textEditSinkCookie != TF_INVALID_COOKIE) {
                    source->UnadviseSink(m_textEditSinkCookie);
                }
                source->Release();
            }
            m_textLayoutSinkCookie = TF_INVALID_COOKIE;
            m_textEditSinkCookie = TF_INVALID_COOKIE;
        }
        m_layoutSinkContext->Release();
        m_layoutSinkContext = nullptr;
    }
    m_textLayoutSinkCookie = TF_INVALID_COOKIE;
    m_textEditSinkCookie = TF_INVALID_COOKIE;
}

void KeyKeyTextService::initCompartments() {
    if (!m_threadMgr) {
        return;
    }
    ITfCompartmentMgr* compMgr = nullptr;
    if (SUCCEEDED(m_threadMgr->QueryInterface(IID_ITfCompartmentMgr, reinterpret_cast<void**>(&compMgr))) && compMgr) {
        auto adviseComp = [&](REFGUID guid, DWORD& outCookie) {
            ITfCompartment* comp = nullptr;
            if (SUCCEEDED(compMgr->GetCompartment(guid, &comp)) && comp) {
                ITfSource* source = nullptr;
                if (SUCCEEDED(comp->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source))) && source) {
                    DWORD cookie = TF_INVALID_COOKIE;
                    if (SUCCEEDED(source->AdviseSink(IID_ITfCompartmentEventSink,
                                                     static_cast<ITfCompartmentEventSink*>(this),
                                                     &cookie))) {
                        outCookie = cookie;
                    }
                    source->Release();
                }
                comp->Release();
            }
        };
        adviseComp(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, m_openCloseCompSinkCookie);
        adviseComp(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, m_conversionCompSinkCookie);
        compMgr->Release();
    }
    syncCompartmentsFromSession();
}

void KeyKeyTextService::uninitCompartments() {
    if (m_threadMgr &&
        (m_openCloseCompSinkCookie != TF_INVALID_COOKIE || m_conversionCompSinkCookie != TF_INVALID_COOKIE)) {
        ITfCompartmentMgr* compMgr = nullptr;
        if (SUCCEEDED(m_threadMgr->QueryInterface(IID_ITfCompartmentMgr, reinterpret_cast<void**>(&compMgr))) && compMgr) {
            auto unadviseComp = [&](REFGUID guid, DWORD& cookie) {
                if (cookie == TF_INVALID_COOKIE) {
                    return;
                }
                ITfCompartment* comp = nullptr;
                if (SUCCEEDED(compMgr->GetCompartment(guid, &comp)) && comp) {
                    ITfSource* source = nullptr;
                    if (SUCCEEDED(comp->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source))) && source) {
                        source->UnadviseSink(cookie);
                        source->Release();
                    }
                    comp->Release();
                }
                cookie = TF_INVALID_COOKIE;
            };
            unadviseComp(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, m_openCloseCompSinkCookie);
            unadviseComp(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, m_conversionCompSinkCookie);
            compMgr->Release();
        }
    }
    m_openCloseCompSinkCookie = TF_INVALID_COOKIE;
    m_conversionCompSinkCookie = TF_INVALID_COOKIE;
}

void KeyKeyTextService::syncCompartmentsFromSession() {
    if (!m_threadMgr || !m_session || m_updatingCompartments) {
        return;
    }
    struct Guard {
        bool& flag;
        explicit Guard(bool& f) : flag(f) { flag = true; }
        ~Guard() { flag = false; }
    } guard(m_updatingCompartments);

    ITfCompartmentMgr* compMgr = nullptr;
    if (SUCCEEDED(m_threadMgr->QueryInterface(IID_ITfCompartmentMgr, reinterpret_cast<void**>(&compMgr))) && compMgr) {
        const bool isAlpha = m_session->isAlphanumericMode();
        const bool isFull = m_session->isFullWidthMode();

        ITfCompartment* openClose = nullptr;
        if (SUCCEEDED(compMgr->GetCompartment(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, &openClose)) && openClose) {
            const LONG wantOpen = isAlpha ? 0 : 1;
            VARIANT cur;
            VariantInit(&cur);
            bool matches = (SUCCEEDED(openClose->GetValue(&cur)) && cur.vt == VT_I4 && cur.lVal == wantOpen);
            VariantClear(&cur);
            if (!matches) {
                VARIANT var;
                VariantInit(&var);
                var.vt = VT_I4;
                var.lVal = wantOpen;
                openClose->SetValue(m_clientId, &var);
            }
            openClose->Release();
        }

        ITfCompartment* conv = nullptr;
        if (SUCCEEDED(compMgr->GetCompartment(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, &conv)) && conv) {
            const LONG modeBits = (isAlpha ? TF_CONVERSIONMODE_ALPHANUMERIC : TF_CONVERSIONMODE_NATIVE) |
                                  (isFull ? TF_CONVERSIONMODE_FULLSHAPE : 0);
            VARIANT cur;
            VariantInit(&cur);
            LONG curVal = 0;
            bool hasCur = (SUCCEEDED(conv->GetValue(&cur)) && cur.vt == VT_I4);
            if (hasCur) {
                curVal = cur.lVal;
            }
            VariantClear(&cur);
            const LONG wantConv = (curVal & ~(TF_CONVERSIONMODE_NATIVE | TF_CONVERSIONMODE_FULLSHAPE)) | modeBits;
            if (!hasCur || curVal != wantConv) {
                VARIANT var;
                VariantInit(&var);
                var.vt = VT_I4;
                var.lVal = wantConv;
                conv->SetValue(m_clientId, &var);
            }
            conv->Release();
        }
        compMgr->Release();
    }
    if (m_langBarButton) {
        m_langBarButton->notifyUpdate();
    }
    syncFloatingBar(false, false);
}

void KeyKeyTextService::setCompositionContext(ITfContext* context) {
    if (m_compositionContext == context) {
        return;
    }
    if (context) {
        context->AddRef();
    }
    if (m_compositionContext) {
        m_compositionContext->Release();
    }
    m_compositionContext = context;
}

void KeyKeyTextService::setCachedInputScopeContext(ITfContext* context, bool isPassword) {
    if (m_cachedInputScopeContext != context) {
        if (context) {
            context->AddRef();
        }
        if (m_cachedInputScopeContext) {
            m_cachedInputScopeContext->Release();
        }
        m_cachedInputScopeContext = context;
    }
    m_cachedInputScopeIsPassword = context ? isPassword : false;
}

void KeyKeyTextService::clearCachedInputScopeContext() {
    setCachedInputScopeContext(nullptr, false);
}

void KeyKeyTextService::setPendingInputScopeProbeContext(ITfContext* context) {
    if (m_pendingInputScopeProbeContext == context) {
        return;
    }
    if (context) {
        context->AddRef();
    }
    if (m_pendingInputScopeProbeContext) {
        m_pendingInputScopeProbeContext->Release();
    }
    m_pendingInputScopeProbeContext = context;
}

void KeyKeyTextService::invalidateInputScopeCache() {
    ++m_inputScopeGeneration;
    clearCachedInputScopeContext();
    setPendingInputScopeProbeContext(nullptr);
}

void KeyKeyTextService::resetInlineCompositionCache() {
    m_lastInlineComposingText.clear();
    m_lastInlineHighlightRanges.clear();
    m_lastFloatingComposingText.clear();
    m_lastCursorIndex = 0;
}

void KeyKeyTextService::ensureActiveContext(ITfContext* context) {
    if (!context || context == m_activeContext) {
        return;
    }
    const bool switchingAwayFromOtherContext =
        (m_compositionContext != nullptr && m_compositionContext != context) ||
        (m_activeContext != nullptr && m_activeContext != context);
    if (switchingAwayFromOtherContext) {
        m_hasValidCaretRect = false;
    }
    if (switchingAwayFromOtherContext &&
        (m_composition != nullptr ||
         m_usingFloatingInputBuffer ||
         (m_session && (m_session->isComposing() || m_session->isCandidateVisible())))) {
        cleanupCompositionForContextSwitch(m_compositionContext ? m_compositionContext : m_activeContext);
    } else if (m_pendingCommitContext && m_pendingCommitContext != context) {
        ++m_editGeneration;
        m_pendingCommitText.clear();
        m_pendingCommitContext = nullptr;
    }
    unadviseTextLayoutSink();
    invalidateInputScopeCache();
    if (m_activeContext) {
        m_activeContext->Release();
        m_activeContext = nullptr;
    }
    m_activeContext = context;
    m_activeContext->AddRef();
    m_hasExplicitFocusLoss = false;
    adviseTextLayoutSink(m_activeContext);
    primeCaretRectFromContext(m_activeContext);
}

void KeyKeyTextService::cleanupCompositionForContextSwitch(ITfContext* oldContext) {
    ++m_editGeneration;
    m_pendingCommitText.clear();
    m_pendingCommitContext = nullptr;
    m_hasValidCaretRect = false;
    resetInlineCompositionCache();
    m_usingFloatingInputBuffer = false;
    m_lastInputBufferData = {};

    if (m_session) {
        m_session->clearComposition();
        m_session->cancelPendingShiftTap();
    }
    m_candidateWindow.hide();
    m_inputBufferWindow.hide();
    m_punctuationKeyboardWindow.hide();
    m_toolTipWindow.hide();
    m_symbolWindow.hide();
    m_symbolKeyboardNavActive = false;
    endUIElementIfNeeded();

    ITfContext* targetContext = oldContext
        ? oldContext
        : (m_compositionContext ? m_compositionContext : m_activeContext);
    if (targetContext) {
        targetContext->AddRef();
    }
    std::shared_ptr<ITfContext> ctxHolder(targetContext, [](ITfContext* p) {
        if (p) p->Release();
    });

    ITfComposition* staleComp = m_composition;
    m_composition = nullptr;
    setCompositionContext(nullptr);
    if (!staleComp) {
        return;
    }

    std::shared_ptr<ITfComposition> compHolder(staleComp, [](ITfComposition* p) {
        if (p) p->Release();
    });
    if (!ctxHolder || !m_threadMgr) {
        return;
    }

    AddRef();
    std::shared_ptr<KeyKeyTextService> selfHolder(this, [](KeyKeyTextService* p) {
        if (p) p->Release();
    });

    auto finalizeCallback = [selfHolder, ctxHolder, compHolder](TfEditCookie ec) -> HRESULT {
        ITfRange* range = nullptr;
        if (SUCCEEDED(compHolder->GetRange(&range)) && range) {
            selfHolder->clearDisplayAttributes(ec, ctxHolder.get(), range);
            range->Release();
        }
        return compHolder->EndComposition(ec);
    };

    auto* syncSess = new (std::nothrow) KeyKeyEditSession(finalizeCallback);
    if (!syncSess) {
        return;
    }
    HRESULT hrSession = S_OK;
    HRESULT hrReq = ctxHolder->RequestEditSession(m_clientId, syncSess, TF_ES_SYNC | TF_ES_READWRITE, &hrSession);
    syncSess->Release();
    if (hrReq == TF_E_SYNCHRONOUS || (SUCCEEDED(hrReq) && hrSession == TF_E_SYNCHRONOUS)) {
        auto* asyncSess = new (std::nothrow) KeyKeyEditSession(finalizeCallback);
        if (asyncSess) {
            HRESULT hrAsync = S_OK;
            ctxHolder->RequestEditSession(m_clientId, asyncSess, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, &hrAsync);
            asyncSess->Release();
        }
    }
}

bool KeyKeyTextService::queryCompositionCaretRect(TfEditCookie ec,
                                                  ITfContext* context,
                                                  ITfRange* compRange,
                                                  size_t cursorIndex,
                                                  RECT& outRect) {
    if (!context || !compRange) {
        return false;
    }
    ITfContextView* view = nullptr;
    if (FAILED(context->GetActiveView(&view)) || !view) {
        return false;
    }

    bool measured = false;
    RECT rcExt = {};
    BOOL clipped = FALSE;

    ITfRange* caretRange = nullptr;
    if (SUCCEEDED(compRange->Clone(&caretRange)) && caretRange) {
        TF_HALTCOND haltEnd = {};
        haltEnd.pHaltRange = compRange;
        haltEnd.aHaltPos = TF_ANCHOR_END;
        haltEnd.dwFlags = 0;
        caretRange->Collapse(ec, TF_ANCHOR_START);
        LONG shifted = 0;
        caretRange->ShiftStart(ec, static_cast<LONG>(cursorIndex), &shifted, &haltEnd);
        caretRange->Collapse(ec, TF_ANCHOR_START);
        if (SUCCEEDED(view->GetTextExt(ec, caretRange, &rcExt, &clipped)) &&
            (rcExt.right > rcExt.left || rcExt.bottom > rcExt.top)) {
            outRect = rcExt;
            measured = true;
        }
        caretRange->Release();
    }

    if (!measured) {
        rcExt = {};
        clipped = FALSE;
        if (SUCCEEDED(view->GetTextExt(ec, compRange, &rcExt, &clipped)) &&
            (rcExt.right > rcExt.left || rcExt.bottom > rcExt.top)) {
            outRect = rcExt;
            measured = true;
        }
    }

    view->Release();
    return measured;
}

bool KeyKeyTextService::querySelectionCaretRect(TfEditCookie ec,
                                                ITfContext* context,
                                                RECT& outRect) {
    if (!context) {
        return false;
    }
    ITfContextView* view = nullptr;
    if (FAILED(context->GetActiveView(&view)) || !view) {
        return false;
    }
    TF_SELECTION sel = {};
    ULONG fetched = 0;
    bool measured = false;
    if (SUCCEEDED(context->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched)) &&
        fetched > 0 && sel.range) {
        RECT rcExt = {};
        BOOL clipped = FALSE;
        ITfRange* caretRange = nullptr;
        if (SUCCEEDED(sel.range->Clone(&caretRange)) && caretRange) {
            caretRange->Collapse(ec, TF_ANCHOR_END);
            if (SUCCEEDED(view->GetTextExt(ec, caretRange, &rcExt, &clipped)) &&
                (rcExt.right > rcExt.left || rcExt.bottom > rcExt.top)) {
                outRect = rcExt;
                measured = true;
            }
            caretRange->Release();
        }
        if (!measured) {
            rcExt = {};
            clipped = FALSE;
            if (SUCCEEDED(view->GetTextExt(ec, sel.range, &rcExt, &clipped)) &&
                (rcExt.right > rcExt.left || rcExt.bottom > rcExt.top)) {
                outRect = rcExt;
                measured = true;
            }
        }
        sel.range->Release();
    }
    view->Release();
    return measured;
}

void KeyKeyTextService::primeCaretRectFromContext(ITfContext* context) {
    if (!context || m_clientId == TF_CLIENTID_NULL) {
        return;
    }
    RECT measuredRect = {};
    bool measured = false;
    auto* readSess = new (std::nothrow) KeyKeyEditSession([this, context, &measuredRect, &measured](TfEditCookie ec) -> HRESULT {
        measured = querySelectionCaretRect(ec, context, measuredRect);
        return S_OK;
    });
    if (!readSess) {
        return;
    }
    HRESULT hrSess = S_OK;
    HRESULT hrReq = context->RequestEditSession(m_clientId, readSess, TF_ES_SYNC | TF_ES_READ, &hrSess);
    readSess->Release();
    if (SUCCEEDED(hrReq) && SUCCEEDED(hrSess) && measured) {
        m_lastCaretRect = measuredRect;
        m_hasValidCaretRect = true;
    }
}

ITfContext* KeyKeyTextService::getFocusedContext() const {
    if (m_threadMgr) {
        ITfDocumentMgr* docMgr = nullptr;
        if (SUCCEEDED(m_threadMgr->GetFocus(&docMgr)) && docMgr) {
            ITfContext* ctx = nullptr;
            docMgr->GetTop(&ctx);
            docMgr->Release();
            if (ctx) {
                return ctx;
            }
        }
    }
    if (m_activeContext) {
        m_activeContext->AddRef();
        return m_activeContext;
    }
    return nullptr;
}

bool KeyKeyTextService::shouldShowOwnCandidatePopup() const {
    return m_hostWantsUiElementWindow &&
           !IsSecureMode(m_activateFlags) &&
           !IsNonImmersiveGameUiLessMode(m_activateFlags);
}

bool KeyKeyTextService::isOwnPopupHwnd(HWND hwnd) const {
    if (!hwnd) {
        return false;
    }
    return hwnd == m_candidateWindow.hwnd() ||
           hwnd == m_floatingBarWindow.hwnd() ||
           hwnd == m_inputBufferWindow.hwnd() ||
           hwnd == m_punctuationKeyboardWindow.hwnd() ||
           hwnd == m_notifyWindow.hwnd() ||
           hwnd == m_toolTipWindow.hwnd() ||
           hwnd == m_symbolWindow.hwnd();
}

HWND KeyKeyTextService::resolveActiveOwnerHwnd(ITfContext* preferredContext) const {
    auto tryNormalizeHost = [this](HWND raw) -> HWND {
        HWND norm = NormalizePopupOwnerHwnd(raw);
        if (norm && !isOwnPopupHwnd(norm)) {
            return norm;
        }
        return nullptr;
    };
    auto tryContext = [&](ITfContext* ctx) -> HWND {
        if (!ctx) {
            return nullptr;
        }
        ITfContextView* view = nullptr;
        HWND viewHwnd = nullptr;
        if (SUCCEEDED(ctx->GetActiveView(&view)) && view) {
            view->GetWnd(&viewHwnd);
            view->Release();
        }
        return tryNormalizeHost(viewHwnd);
    };

    if (HWND owner = tryContext(preferredContext)) {
        return owner;
    }
    if (HWND owner = tryContext(m_compositionContext)) {
        return owner;
    }
    if (HWND owner = tryContext(m_activeContext)) {
        return owner;
    }
    if (ITfContext* focusedCtx = getFocusedContext()) {
        HWND owner = tryContext(focusedCtx);
        focusedCtx->Release();
        if (owner) {
            return owner;
        }
    }
    if (HWND owner = tryNormalizeHost(GetFocus())) {
        return owner;
    }
    GUITHREADINFO gti = {};
    gti.cbSize = sizeof(gti);
    if (GetGUIThreadInfo(GetCurrentThreadId(), &gti)) {
        if (HWND owner = tryNormalizeHost(gti.hwndFocus)) {
            return owner;
        }
        if (HWND owner = tryNormalizeHost(gti.hwndActive)) {
            return owner;
        }
    }
    return tryNormalizeHost(GetForegroundWindow());
}

RECT KeyKeyTextService::fallbackCaretRect() const {
    GUITHREADINFO gti = {};
    gti.cbSize = sizeof(gti);
    if (GetGUIThreadInfo(GetCurrentThreadId(), &gti) &&
        gti.hwndCaret != nullptr &&
        (gti.rcCaret.right > gti.rcCaret.left || gti.rcCaret.bottom > gti.rcCaret.top)) {
        POINT tl = {gti.rcCaret.left, gti.rcCaret.top};
        POINT br = {gti.rcCaret.right, gti.rcCaret.bottom};
        ClientToScreen(gti.hwndCaret, &tl);
        ClientToScreen(gti.hwndCaret, &br);
        return RECT{
            tl.x,
            tl.y,
            (std::max)(br.x, tl.x + 2),
            (std::max)(br.y, tl.y + 16)
        };
    }
    if (m_hasValidCaretRect) {
        return m_lastCaretRect;
    }
    HWND hostHwnd = GetFocus();
    if (!hostHwnd) {
        hostHwnd = resolveActiveOwnerHwnd();
    }
    if (!hostHwnd) {
        hostHwnd = GetForegroundWindow();
    }
    if (hostHwnd) {
        RECT clientRc = {};
        if (GetClientRect(hostHwnd, &clientRc) &&
            (clientRc.right > clientRc.left) &&
            (clientRc.bottom > clientRc.top)) {
            POINT pt = {
                (std::min)(48L, (std::max)(8L, (clientRc.right - clientRc.left) / 4)),
                (std::min)(80L, (std::max)(16L, (clientRc.bottom - clientRc.top) / 3))
            };
            ClientToScreen(hostHwnd, &pt);
            return RECT{pt.x, pt.y, pt.x + 2, pt.y + 24};
        }
    }
    return m_lastCaretRect;
}

// ---------------------------------------------------------------------------
// ITfThreadMgrEventSink
// ---------------------------------------------------------------------------

STDMETHODIMP KeyKeyTextService::OnInitDocumentMgr(ITfDocumentMgr* /*pdim*/) { return S_OK; }
STDMETHODIMP KeyKeyTextService::OnUninitDocumentMgr(ITfDocumentMgr* /*pdim*/) { return S_OK; }
STDMETHODIMP KeyKeyTextService::OnPushContext(ITfContext* /*pic*/) { return S_OK; }
STDMETHODIMP KeyKeyTextService::OnPopContext(ITfContext* pic) {
    if (pic && pic == m_layoutSinkContext) {
        unadviseTextLayoutSink();
    }
    if (pic && (pic == m_compositionContext || pic == m_activeContext)) {
        m_hasValidCaretRect = false;
    }
    if (pic && pic == m_compositionContext) {
        if (m_composition != nullptr ||
            (m_session && (m_session->isComposing() || m_session->isCandidateVisible()))) {
            cleanupCompositionForContextSwitch(pic);
        } else {
            resetInlineCompositionCache();
            setCompositionContext(nullptr);
        }
    } else if (pic && pic == m_pendingCommitContext) {
        ++m_editGeneration;
        m_pendingCommitText.clear();
        m_pendingCommitContext = nullptr;
    }
    if (pic && (pic == m_cachedInputScopeContext || pic == m_pendingInputScopeProbeContext || pic == m_activeContext)) {
        invalidateInputScopeCache();
    }
    if (pic && pic == m_activeContext) {
        m_hasValidCaretRect = false;
        m_activeContext->Release();
        m_activeContext = getFocusedContext();
        if (m_activeContext == pic) {
            m_activeContext->Release();
            m_activeContext = nullptr;
        }
        if (m_activeContext) {
            adviseTextLayoutSink(m_activeContext);
        }
    }
    return S_OK;
}

STDMETHODIMP KeyKeyTextService::OnSetFocus(ITfDocumentMgr* pdimFocus, ITfDocumentMgr* /*pdimPrevFocus*/) {
    if (m_session) {
        m_session->cancelPendingShiftTap();
    }
    ITfContext* nextContext = nullptr;
    if (pdimFocus) {
        pdimFocus->GetTop(&nextContext);
    }

    if (nextContext != m_activeContext ||
        (m_compositionContext != nullptr && m_compositionContext != nextContext)) {
        m_hasValidCaretRect = false;
        if (m_composition != nullptr ||
            (m_session && (m_session->isComposing() || m_session->isCandidateVisible()))) {
            cleanupCompositionForContextSwitch(m_compositionContext ? m_compositionContext : m_activeContext);
        } else if (m_pendingCommitContext && m_pendingCommitContext != nextContext) {
            ++m_editGeneration;
            m_pendingCommitText.clear();
            m_pendingCommitContext = nullptr;
        }

        unadviseTextLayoutSink();
        invalidateInputScopeCache();
        if (m_activeContext) {
            m_activeContext->Release();
            m_activeContext = nullptr;
        }
        m_activeContext = nextContext;
        if (m_activeContext) {
            m_hasExplicitFocusLoss = false;
            adviseTextLayoutSink(m_activeContext);
            primeCaretRectFromContext(m_activeContext);
        }
    } else if (nextContext) {
        nextContext->Release();
        m_hasExplicitFocusLoss = false;
        primeCaretRectFromContext(m_activeContext);
    }

    if (!pdimFocus) {
        m_hasExplicitFocusLoss = true;
        ++m_editGeneration;
        invalidateInputScopeCache();
        resetInlineCompositionCache();
        m_pendingCommitText.clear();
        m_pendingCommitContext = nullptr;
        m_usingFloatingInputBuffer = false;
        m_lastInputBufferData = {};
        m_candidateWindow.hide();
        m_inputBufferWindow.hide();
        m_punctuationKeyboardWindow.hide();
        m_toolTipWindow.hide();
        m_symbolWindow.hide();
        m_symbolKeyboardNavActive = false;
        const bool sameProcessStillForeground = IsCurrentProcessInputForeground();
        if (!sameProcessStillForeground) {
            m_floatingBarWindow.hide();
        }
        endUIElementIfNeeded();
    } else {
        if (m_runtime && !(m_session && (m_session->isComposing() || m_session->isCandidateVisible()))) {
            m_runtime->checkAndReloadConfigIfNeeded(false);
            syncDynamicPreservedKeys();
        }
        if (m_isProfileActive) {
            syncFloatingBar(true, true);
            if (m_symbolWindowWanted && isSymbolPickerAvailable() && !m_symbolWindow.isVisible()) {
                RECT anchor = {};
                if (m_floatingBarWindow.hwnd() && m_floatingBarWindow.isVisible() && GetWindowRect(m_floatingBarWindow.hwnd(), &anchor)) {
                    if (ensureSymbolWindow()) {
                        auto app = m_runtime->appearanceSettings();
                        m_symbolWindow.show(m_runtime->symbolCategories(), anchor, app.themeMode, app.uiLanguage, app.lastSymbolTablePage);
                        syncFloatingBar(false, false);
                    }
                }
            }
        }
    }
    if (m_langBarButton) {
        m_langBarButton->notifyUpdate();
    }
    return S_OK;
}

// ---------------------------------------------------------------------------
// ITfThreadFocusSink
// ---------------------------------------------------------------------------

STDMETHODIMP KeyKeyTextService::OnSetThreadFocus() {
    if (!m_threadMgr || !m_isProfileActive || m_hasExplicitFocusLoss) {
        return S_OK;
    }
    const bool hasActiveInput = (m_session && (m_session->isComposing() || m_session->isCandidateVisible()));
    if (m_runtime && !hasActiveInput) {
        m_runtime->checkAndReloadConfigIfNeeded(false);
        syncDynamicPreservedKeys();
    }
    syncFloatingBar(true, true);
    if (hasActiveInput) {
        ITfContext* focusedCtx = getFocusedContext();
        if (focusedCtx) {
            const bool matchesTracked =
                (!m_compositionContext || m_compositionContext == focusedCtx) &&
                (!m_activeContext || m_activeContext == focusedCtx);
            if (matchesTracked) {
                primeCaretRectFromContext(focusedCtx);
                const RECT caretRect = m_hasValidCaretRect ? m_lastCaretRect : fallbackCaretRect();
                KeyKeyStepResult snap = m_session->snapshotState();
                if (m_usingFloatingInputBuffer && !snap.composingText.empty()) {
                    updateInputBufferPresentation(snap, caretRect);
                }
                if (snap.candidateVisible && !snap.candidates.empty()) {
                    updateCandidatePresentation(snap, caretRect);
                }
            }
            focusedCtx->Release();
        }
    }
    return S_OK;
}

STDMETHODIMP KeyKeyTextService::OnKillThreadFocus() {
    m_candidateWindow.hide();
    m_inputBufferWindow.hide();
    m_punctuationKeyboardWindow.hide();
    m_toolTipWindow.hide();
    m_symbolWindow.hide();
    m_floatingBarWindow.hide();
    m_symbolKeyboardNavActive = false;
    endUIElementIfNeeded();
    return S_OK;
}

// ---------------------------------------------------------------------------
// ITfActiveLanguageProfileNotifySink
// ---------------------------------------------------------------------------

STDMETHODIMP KeyKeyTextService::OnActivated(REFCLSID clsid, REFGUID guidProfile, BOOL fActivated) {
    const bool isOurProfile =
        (IsEqualCLSID(clsid, CLSID_KeyKeyTextService) != FALSE) &&
        (IsEqualGUID(guidProfile, GUID_KeyKeyProfile) != FALSE);
    // Per Microsoft's ITfActiveLanguageProfileNotifySink / SampleIME contract, this sink has no
    // category filter and also delivers language-change notifications (CLSID_NULL / GUID_NULL / TRUE)
    // plus co-active non-keyboard TIP activations (Voice Typing Win+H, Handwriting/Pen) that do NOT
    // deactivate KeyKey. Act strictly on KeyKey's own profile transitions.
    if (!isOurProfile) {
        return S_OK;
    }

    if (!fActivated) {
        m_isProfileActive = false;
        cleanupForDisabledContext(m_compositionContext ? m_compositionContext : m_activeContext);
        m_candidateWindow.hide();
        m_inputBufferWindow.hide();
        m_punctuationKeyboardWindow.hide();
        m_floatingBarWindow.hide();
        m_symbolWindow.hide();
        m_symbolKeyboardNavActive = false;
        m_toolTipWindow.hide();
        endUIElementIfNeeded();
        if (KeyKeyEngineRuntime::IsEvictionSignaled(g_hInstance)) {
            KeyKeyEngineRuntime::EvictSharedInstance();
        }
        return S_OK;
    }

    m_isProfileActive = true;
    if (m_runtime && !(m_session && (m_session->isComposing() || m_session->isCandidateVisible()))) {
        m_runtime->checkAndReloadConfigIfNeeded(false);
        syncDynamicPreservedKeys();
    }
    // Restore KeyKey's own OPENCLOSE / INPUTMODE_CONVERSION compartment state so a foreign
    // English layout's OPENCLOSE=0 never strands KeyKey in alphanumeric passthrough.
    syncCompartmentsFromSession();
    bool hasFocusedDoc = false;
    if (m_threadMgr) {
        ITfDocumentMgr* focusedDoc = nullptr;
        if (SUCCEEDED(m_threadMgr->GetFocus(&focusedDoc)) && focusedDoc) {
            hasFocusedDoc = true;
            focusedDoc->Release();
        }
    }
    if (hasFocusedDoc || !m_hasExplicitFocusLoss) {
        syncFloatingBar(true, true);
        if (m_symbolWindowWanted && isSymbolPickerAvailable() && !m_symbolWindow.isVisible()) {
            RECT anchor = {};
            if (m_floatingBarWindow.hwnd() && m_floatingBarWindow.isVisible() && GetWindowRect(m_floatingBarWindow.hwnd(), &anchor)) {
                if (ensureSymbolWindow()) {
                    auto app = m_runtime->appearanceSettings();
                    m_symbolWindow.show(m_runtime->symbolCategories(), anchor, app.themeMode, app.uiLanguage, app.lastSymbolTablePage);
                    syncFloatingBar(false, false);
                }
            }
        }
    }
    if (m_langBarButton) {
        m_langBarButton->notifyUpdate();
    }
    return S_OK;
}

// ---------------------------------------------------------------------------
// ITfKeyEventSink
// ---------------------------------------------------------------------------

STDMETHODIMP KeyKeyTextService::OnSetFocus(BOOL fForeground) {
    if (m_session) {
        m_session->cancelPendingShiftTap();
    }
    if (!fForeground) {
        m_candidateWindow.hide();
        m_inputBufferWindow.hide();
        m_punctuationKeyboardWindow.hide();
        m_floatingBarWindow.hide();
        m_symbolWindow.hide();
        m_symbolKeyboardNavActive = false;
        m_toolTipWindow.hide();
        endUIElementIfNeeded();
    } else if (m_isProfileActive) {
        syncFloatingBar(true, false);
        if (m_symbolWindowWanted && isSymbolPickerAvailable() && !m_symbolWindow.isVisible()) {
            RECT anchor = {};
            if (m_floatingBarWindow.hwnd() && m_floatingBarWindow.isVisible() && GetWindowRect(m_floatingBarWindow.hwnd(), &anchor)) {
                if (ensureSymbolWindow()) {
                    auto app = m_runtime->appearanceSettings();
                    m_symbolWindow.show(m_runtime->symbolCategories(), anchor, app.themeMode, app.uiLanguage, app.lastSymbolTablePage);
                    syncFloatingBar(false, false);
                }
            }
        }
    }
    return S_OK;
}

void KeyKeyTextService::cleanupForDisabledContext(ITfContext* context) {
    if (m_session) {
        m_session->cancelPendingShiftTap();
    }
    const bool hasPendingOrActive =
        m_composition != nullptr ||
        m_usingFloatingInputBuffer ||
        !m_pendingCommitText.empty() ||
        (m_session && (m_session->isComposing() || m_session->isCandidateVisible())) ||
        m_candidateWindow.isVisible() ||
        m_inputBufferWindow.isVisible() ||
        m_punctuationKeyboardWindow.isVisible() ||
        m_symbolWindow.isVisible();
    if (hasPendingOrActive) {
        cleanupCompositionForContextSwitch(m_compositionContext ? m_compositionContext : context);
    }
}

bool KeyKeyTextService::isContextDisabledOrPassword(ITfContext* context) {
    if (IsKeyboardDisabledCompartment(m_threadMgr)) {
        return true;
    }
    if (!context) {
        return false;
    }
    if (IsKeyboardDisabledCompartment(context)) {
        return true;
    }

    TF_STATUS status = {};
    if (SUCCEEDED(context->GetStatus(&status)) && (status.dwDynamicFlags & TF_SD_READONLY) != 0) {
        return true;
    }

    // In single-context hosts like Chromium (TSFTextStore), <textarea> and <input type="password">
    // share the same ITfContext* and flip GUID_PROP_INPUTSCOPE dynamically. Moving focus into a
    // password input only triggers OnCompositionTerminated for an active inline TSF composition
    // (`m_composition != nullptr`). When `m_usingFloatingInputBuffer` is active (`m_composition == nullptr`),
    // Chromium has no inline composition to cancel, so we MUST probe GUID_PROP_INPUTSCOPE fresh
    // rather than short-circuiting.
    const bool ownsActiveInlineComposition =
        (m_composition != nullptr) &&
        (m_compositionContext == context);
    if (ownsActiveInlineComposition &&
        !(m_cachedInputScopeContext == context && m_cachedInputScopeIsPassword)) {
        return false;
    }

    ITfReadOnlyProperty* scopeProp = nullptr;
    if (FAILED(context->GetAppProperty(kGUID_PROP_INPUTSCOPE, &scopeProp)) || !scopeProp) {
        ITfProperty* textProp = nullptr;
        if (SUCCEEDED(context->GetProperty(kGUID_PROP_INPUTSCOPE, &textProp)) && textProp) {
            scopeProp = textProp;
        }
    }
    if (!scopeProp) {
        return false;
    }

    auto probeScope = [](TfEditCookie ec, ITfContext* ctx, ITfReadOnlyProperty* prop, bool& outIsPassword) -> bool {
        TF_SELECTION sel = {};
        ULONG fetched = 0;
        if (FAILED(ctx->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched)) || fetched == 0 || !sel.range) {
            return false;
        }
        bool isPwd = false;
        VARIANT var;
        VariantInit(&var);
        if (SUCCEEDED(prop->GetValue(ec, sel.range, &var)) && var.vt == VT_UNKNOWN && var.punkVal) {
            ITfInputScope* inputScope = nullptr;
            if (SUCCEEDED(var.punkVal->QueryInterface(kIID_ITfInputScope, reinterpret_cast<void**>(&inputScope))) && inputScope) {
                InputScope* scopes = nullptr;
                UINT count = 0;
                if (SUCCEEDED(inputScope->GetInputScopes(&scopes, &count)) && scopes) {
                    for (UINT i = 0; i < count; ++i) {
                        if (IsPasswordOrPinInputScope(scopes[i])) {
                            isPwd = true;
                            break;
                        }
                    }
                    CoTaskMemFree(scopes);
                }
                inputScope->Release();
            }
        }
        VariantClear(&var);
        sel.range->Release();
        outIsPassword = isPwd;
        return true;
    };

    bool isPassword = false;
    bool ranSyncRead = false;
    bool evaluated = false;
    auto* readSess = new (std::nothrow) KeyKeyEditSession([context, scopeProp, &isPassword, &ranSyncRead, &evaluated, probeScope](TfEditCookie ec) -> HRESULT {
        ranSyncRead = true;
        evaluated = probeScope(ec, context, scopeProp, isPassword);
        return S_OK;
    });
    HRESULT hrReq = E_OUTOFMEMORY;
    HRESULT hrSession = E_FAIL;
    if (readSess) {
        hrReq = context->RequestEditSession(m_clientId, readSess, TF_ES_SYNC | TF_ES_READ, &hrSession);
        readSess->Release();
    }

    if (SUCCEEDED(hrReq) && SUCCEEDED(hrSession) && ranSyncRead) {
        if (evaluated) {
            setCachedInputScopeContext(context, isPassword);
            if (m_pendingInputScopeProbeContext == context) {
                setPendingInputScopeProbeContext(nullptr);
            }
            scopeProp->Release();
            return isPassword;
        }
        // Synchronous read ran cleanly, but the context had no active selection range yet.
        // Do not misclassify an empty selection as a denied sync lock or spam async probes.
        scopeProp->Release();
        return (m_cachedInputScopeContext == context) ? m_cachedInputScopeIsPassword : false;
    }

    // Synchronous read was denied or deferred: queue at most one in-flight async read per
    // context to refresh the cache, and fail safe (pass-through) until the context is verified.
    if (m_threadMgr && m_pendingInputScopeProbeContext != context) {
        const uint64_t probeGen = m_inputScopeGeneration;
        setPendingInputScopeProbeContext(context);
        context->AddRef();
        scopeProp->AddRef();
        AddRef();
        std::shared_ptr<ITfContext> ctxHolder(context, [](ITfContext* p) { if (p) p->Release(); });
        std::shared_ptr<ITfReadOnlyProperty> propHolder(scopeProp, [](ITfReadOnlyProperty* p) { if (p) p->Release(); });
        std::shared_ptr<KeyKeyTextService> selfHolder(this, [](KeyKeyTextService* p) { if (p) p->Release(); });
        auto* asyncSess = new (std::nothrow) KeyKeyEditSession([selfHolder, ctxHolder, propHolder, probeScope, probeGen](TfEditCookie ec) -> HRESULT {
            if (selfHolder->m_pendingInputScopeProbeContext == ctxHolder.get()) {
                selfHolder->setPendingInputScopeProbeContext(nullptr);
            }
            if (!selfHolder->m_threadMgr ||
                selfHolder->m_hasExplicitFocusLoss ||
                selfHolder->m_inputScopeGeneration != probeGen ||
                (selfHolder->m_activeContext && selfHolder->m_activeContext != ctxHolder.get())) {
                return S_OK;
            }
            bool asyncPwd = false;
            if (probeScope(ec, ctxHolder.get(), propHolder.get(), asyncPwd)) {
                selfHolder->setCachedInputScopeContext(ctxHolder.get(), asyncPwd);
            }
            return S_OK;
        });
        if (asyncSess) {
            HRESULT hrAsync = S_OK;
            HRESULT hrReqAsync = context->RequestEditSession(m_clientId, asyncSess, TF_ES_ASYNCDONTCARE | TF_ES_READ, &hrAsync);
            asyncSess->Release();
            if (FAILED(hrReqAsync) || FAILED(hrAsync)) {
                if (m_pendingInputScopeProbeContext == context) {
                    setPendingInputScopeProbeContext(nullptr);
                }
            }
        } else {
            if (m_pendingInputScopeProbeContext == context) {
                setPendingInputScopeProbeContext(nullptr);
            }
        }
    }
    scopeProp->Release();
    if (m_cachedInputScopeContext == context) {
        return m_cachedInputScopeIsPassword;
    }
    // Never terminate an already-active inline composition on a transient sync-lock refusal (e.g. Chromium
    // TSFTextStore busy during async Blink IPC): a password context could not have started inline composition.
    if (ownsActiveInlineComposition) {
        return false;
    }
    return true;
}

STDMETHODIMP KeyKeyTextService::OnTestKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) {
    if (!pfEaten) {
        return E_INVALIDARG;
    }
    *pfEaten = FALSE;
    if (!m_session || !m_isProfileActive) {
        return S_OK;
    }
    if (pic) {
        ensureActiveContext(pic);
    }
    ITfContext* effCtx = pic ? pic : m_activeContext;
    if (isContextDisabledOrPassword(effCtx)) {
        cleanupForDisabledContext(effCtx);
        return S_OK;
    }
    BYTE keyState[256] = {};
    GetKeyboardState(keyState);
    const bool ctrlDown = (keyState[VK_CONTROL] & 0x80) != 0;
    const bool altDown = (keyState[VK_MENU] & 0x80) != 0;
    const bool winDown = ((keyState[VK_LWIN] & 0x80) != 0) || ((keyState[VK_RWIN] & 0x80) != 0);
    if (m_punctuationKeyboardWindow.isVisible() && !ctrlDown && !altDown && !winDown) {
        if (wParam == VK_ESCAPE) {
            m_session->cancelPendingShiftTap();
            *pfEaten = TRUE;
            return S_OK;
        }
        std::wstring mapped;
        if (PunctuationKeyboardWindow::lookupSymbolForVirtualKey(static_cast<UINT>(wParam), mapped)) {
            m_session->cancelPendingShiftTap();
            *pfEaten = TRUE;
            return S_OK;
        }
    }
    if (m_symbolWindow.isVisible() && m_symbolKeyboardNavActive &&
        !m_session->isComposing() && !m_session->isCandidateVisible()) {
        if (SymbolWindow::isNavigationKey(static_cast<UINT>(wParam), ctrlDown, altDown, winDown)) {
            m_session->cancelPendingShiftTap();
            *pfEaten = TRUE;
            return S_OK;
        }
        if (wParam != VK_SHIFT && wParam != VK_LSHIFT && wParam != VK_RSHIFT &&
            wParam != VK_CONTROL && wParam != VK_LCONTROL && wParam != VK_RCONTROL &&
            wParam != VK_MENU && wParam != VK_LMENU && wParam != VK_RMENU) {
            m_symbolKeyboardNavActive = false;
        }
    }
    if (wParam == VK_OEM_COMMA && ctrlDown && altDown && !winDown && !isPunctuationKeyboardAvailable()) {
        m_session->cancelPendingShiftTap();
        *pfEaten = FALSE;
        return S_OK;
    }
    if (wParam == VK_OEM_PERIOD && ctrlDown && altDown && !winDown && !isSymbolPickerAvailable()) {
        m_session->cancelPendingShiftTap();
        *pfEaten = FALSE;
        return S_OK;
    }
    UINT scanCode = static_cast<UINT>((lParam >> 16) & 0xFF);
    KeyKeyStepResult res = m_session->handleVirtualKey(static_cast<UINT>(wParam), scanCode, keyState, false, true);
    if (wParam == VK_CAPITAL &&
        !res.handled &&
        m_runtime &&
        m_runtime->appearanceSettings().capsLockAlphanumeric) {
        // Returning *pfEaten = FALSE lets Windows toggle the hardware Caps Lock LED, so TSF hosts
        // skip OnKeyDown; commit/clear active composition residue AND sync compartments/tray/bar here.
        KeyKeyStepResult capRes = m_session->handleVirtualKey(static_cast<UINT>(wParam), scanCode, keyState, false, false);
        if (capRes.stateChanged || !capRes.committedText.empty()) {
            applyStepResult(effCtx, capRes);
        } else {
            syncCompartmentsFromSession();
        }
    }
    syncDynamicPreservedKeys();
    *pfEaten = res.handled ? TRUE : FALSE;
    return S_OK;
}

STDMETHODIMP KeyKeyTextService::OnTestKeyUp(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) {
    if (!pfEaten) {
        return E_INVALIDARG;
    }
    *pfEaten = FALSE;
    if (!m_session || !m_isProfileActive) {
        return S_OK;
    }
    ITfContext* effCtx = pic ? pic : m_activeContext;
    if (isContextDisabledOrPassword(effCtx)) {
        cleanupForDisabledContext(effCtx);
        return S_OK;
    }
    BYTE keyState[256] = {};
    GetKeyboardState(keyState);
    if (wParam == VK_CAPITAL && m_runtime && m_runtime->appearanceSettings().capsLockAlphanumeric) {
        syncCompartmentsFromSession();
    }
    UINT scanCode = static_cast<UINT>((lParam >> 16) & 0xFF);
    KeyKeyStepResult res = m_session->handleVirtualKey(static_cast<UINT>(wParam), scanCode, keyState, true, true);
    *pfEaten = res.handled ? TRUE : FALSE;
    return S_OK;
}

STDMETHODIMP KeyKeyTextService::OnKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) {
    if (!pfEaten) {
        return E_INVALIDARG;
    }
    *pfEaten = FALSE;
    if (!m_session || !m_isProfileActive) {
        return S_OK;
    }
    if (pic) {
        ensureActiveContext(pic);
    }
    ITfContext* effCtx = pic ? pic : m_activeContext;
    if (isContextDisabledOrPassword(effCtx)) {
        cleanupForDisabledContext(effCtx);
        return S_OK;
    }
    if (!m_floatingBarWindow.isVisible() && isFloatingBarEnabled()) {
        syncFloatingBar(true, false);
    }
    BYTE keyState[256] = {};
    GetKeyboardState(keyState);
    const bool shiftDown = (keyState[VK_SHIFT] & 0x80) != 0;
    const bool ctrlDown = (keyState[VK_CONTROL] & 0x80) != 0;
    const bool altDown = (keyState[VK_MENU] & 0x80) != 0;
    const bool winDown = ((keyState[VK_LWIN] & 0x80) != 0) || ((keyState[VK_RWIN] & 0x80) != 0);
    if (m_punctuationKeyboardWindow.isVisible() && !ctrlDown && !altDown && !winDown) {
        if (wParam == VK_ESCAPE) {
            m_session->cancelPendingShiftTap();
            m_punctuationKeyboardWindow.hide();
            *pfEaten = TRUE;
            return S_OK;
        }
        std::wstring mapped;
        if (PunctuationKeyboardWindow::lookupSymbolForVirtualKey(static_cast<UINT>(wParam), mapped)) {
            m_session->cancelPendingShiftTap();
            m_punctuationKeyboardWindow.hide();
            *pfEaten = TRUE;
            if (effCtx) {
                KeyKeyStepResult symRes = m_session->commitDirectText(mapped);
                applyStepResult(effCtx, symRes, true);
            }
            return S_OK;
        }
    }
    if (m_symbolWindow.isVisible() && m_symbolKeyboardNavActive &&
        !m_session->isComposing() && !m_session->isCandidateVisible()) {
        if (SymbolWindow::isNavigationKey(static_cast<UINT>(wParam), ctrlDown, altDown, winDown)) {
            m_session->cancelPendingShiftTap();
            std::wstring chosenSym;
            m_symbolWindow.handleNavigationKey(static_cast<UINT>(wParam), shiftDown, chosenSym, altDown);
            if (!m_symbolWindow.isVisible()) {
                m_symbolWindowWanted = false;
                m_symbolKeyboardNavActive = false;
                syncFloatingBar(false, false);
            }
            *pfEaten = TRUE;
            if (!chosenSym.empty() && effCtx) {
                KeyKeyStepResult symRes = m_session->commitDirectText(chosenSym);
                applyStepResult(effCtx, symRes, true);
            }
            return S_OK;
        }
        if (wParam != VK_SHIFT && wParam != VK_LSHIFT && wParam != VK_RSHIFT &&
            wParam != VK_CONTROL && wParam != VK_LCONTROL && wParam != VK_RCONTROL &&
            wParam != VK_MENU && wParam != VK_LMENU && wParam != VK_RMENU) {
            m_symbolKeyboardNavActive = false;
        }
    }
    if (wParam == VK_OEM_COMMA && ctrlDown && altDown && !winDown && !isPunctuationKeyboardAvailable()) {
        m_session->cancelPendingShiftTap();
        *pfEaten = FALSE;
        return S_OK;
    }
    if (wParam == VK_OEM_PERIOD && ctrlDown && altDown && !winDown && !isSymbolPickerAvailable()) {
        m_session->cancelPendingShiftTap();
        *pfEaten = FALSE;
        return S_OK;
    }
    UINT scanCode = static_cast<UINT>((lParam >> 16) & 0xFF);
    KeyKeyStepResult res = m_session->handleVirtualKey(static_cast<UINT>(wParam), scanCode, keyState, false, false);
    syncDynamicPreservedKeys();
    *pfEaten = res.handled ? TRUE : FALSE;
    if (res.handled || res.stateChanged || !res.committedText.empty() ||
        res.openSymbolWindow || res.openPunctuationKeyboard) {
        applyStepResult(effCtx, res);
    }
    return S_OK;
}

STDMETHODIMP KeyKeyTextService::OnKeyUp(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) {
    if (!pfEaten) {
        return E_INVALIDARG;
    }
    *pfEaten = FALSE;
    if (!m_session || !m_isProfileActive) {
        return S_OK;
    }
    ITfContext* effCtx = pic ? pic : m_activeContext;
    if (isContextDisabledOrPassword(effCtx)) {
        cleanupForDisabledContext(effCtx);
        return S_OK;
    }
    BYTE keyState[256] = {};
    GetKeyboardState(keyState);
    UINT scanCode = static_cast<UINT>((lParam >> 16) & 0xFF);
    KeyKeyStepResult res = m_session->handleVirtualKey(static_cast<UINT>(wParam), scanCode, keyState, true, false);
    *pfEaten = res.handled ? TRUE : FALSE;
    if (res.handled || res.stateChanged || !res.committedText.empty()) {
        applyStepResult(effCtx, res);
    }
    return S_OK;
}

STDMETHODIMP KeyKeyTextService::OnPreservedKey(ITfContext* pic, REFGUID rguid, BOOL* pfEaten) {
    if (!pfEaten) {
        return E_INVALIDARG;
    }
    *pfEaten = FALSE;
    if (!m_session || !m_isProfileActive) {
        return S_OK;
    }
    if (pic) {
        ensureActiveContext(pic);
    }
    ITfContext* effCtx = pic ? pic : m_activeContext;
    if (isContextDisabledOrPassword(effCtx)) {
        cleanupForDisabledContext(effCtx);
        return S_OK;
    }
    if (!m_floatingBarWindow.isVisible() && isFloatingBarEnabled()) {
        syncFloatingBar(true, false);
    }
    // Preserved keys (e.g., Shift+Space) bypass OnTestKeyDown; cancel any armed Shift tap so
    // releasing Shift afterward never fires a spurious Chinese/English mode toggle.
    m_session->cancelPendingShiftTap();
    if (IsEqualGUID(rguid, GUID_KeyKeyPreservedKey_FullWidth)) {
        if (m_runtime && !m_runtime->appearanceSettings().shiftSpaceTogglesFullWidth) {
            syncDynamicPreservedKeys();
            *pfEaten = FALSE;
            return S_OK;
        }
        if (m_session->isComposing() || m_session->isCandidateVisible()) {
            *pfEaten = TRUE;
            return S_OK;
        }
        KeyKeyStepResult res = m_session->toggleFullWidthModeWithToast();
        applyStepResult(effCtx, res);
        *pfEaten = TRUE;
    } else if (IsEqualGUID(rguid, GUID_KeyKeyPreservedKey_CycleIM)) {
        if (m_runtime && !(m_session->isComposing() || m_session->isCandidateVisible())) {
            m_runtime->checkAndReloadConfigIfNeeded(false);
            syncDynamicPreservedKeys();
        }
        if (m_runtime && !m_runtime->appearanceSettings().toggleInputMethodWithCtrlBackslash) {
            *pfEaten = FALSE;
            return S_OK;
        }
        KeyKeyStepResult res = m_session->cycleInputMethodWithToast();
        applyStepResult(effCtx, res);
        *pfEaten = TRUE;
    } else if (IsEqualGUID(rguid, GUID_KeyKeyPreservedKey_Symbol)) {
        if (!isPunctuationKeyboardAvailable()) {
            *pfEaten = FALSE;
            return S_OK;
        }
        if (m_punctuationKeyboardWindow.isVisible()) {
            m_punctuationKeyboardWindow.hide();
            *pfEaten = TRUE;
            return S_OK;
        }
        if (m_runtime && !(m_session && (m_session->isComposing() || m_session->isCandidateVisible()))) {
            m_runtime->checkAndReloadConfigIfNeeded(false);
            syncDynamicPreservedKeys();
        }
        KeyKeyStepResult res;
        res.handled = true;
        res.openPunctuationKeyboard = true;
        applyStepResult(effCtx, res);
        *pfEaten = TRUE;
    } else if (IsEqualGUID(rguid, GUID_KeyKeyPreservedKey_SymbolTable)) {
        if (!isSymbolPickerAvailable()) {
            *pfEaten = FALSE;
            return S_OK;
        }
        if (m_symbolWindow.isVisible()) {
            m_symbolWindow.hide();
            m_symbolWindowWanted = false;
            m_symbolKeyboardNavActive = false;
            syncFloatingBar(false, false);
            *pfEaten = TRUE;
            return S_OK;
        }
        if (m_runtime && !(m_session && (m_session->isComposing() || m_session->isCandidateVisible()))) {
            m_runtime->checkAndReloadConfigIfNeeded(false);
            syncDynamicPreservedKeys();
        }
        KeyKeyStepResult res;
        res.handled = true;
        res.openSymbolWindow = true;
        applyStepResult(effCtx, res);
        *pfEaten = TRUE;
    } else if (IsEqualGUID(rguid, GUID_KeyKeyPreservedKey_SimpToggle)) {
        const UINT prevVk = m_simpToggleVk;
        if (m_runtime && !(m_session && (m_session->isComposing() || m_session->isCandidateVisible()))) {
            m_runtime->checkAndReloadConfigIfNeeded(false);
            syncDynamicPreservedKeys();
        }
        if (m_simpToggleVk == 0 || m_simpToggleVk != prevVk) {
            // The shortcut was disabled or changed in Preferences; do not hijack or toggle on the stale shortcut.
            *pfEaten = FALSE;
            return S_OK;
        }
        KeyKeyStepResult res = m_session->toggleSimplifiedChineseWithToast();
        applyStepResult(effCtx, res);
        *pfEaten = TRUE;
    }
    return S_OK;
}

// ---------------------------------------------------------------------------
// ITfCompositionSink
// ---------------------------------------------------------------------------

STDMETHODIMP KeyKeyTextService::OnCompositionTerminated(TfEditCookie ecWrite, ITfComposition* pComposition) {
    const bool isCurrent = (pComposition == nullptr || pComposition == m_composition);
    if (pComposition) {
        ITfRange* range = nullptr;
        if (SUCCEEDED(pComposition->GetRange(&range)) && range) {
            ITfContext* rangeCtx = nullptr;
            if (SUCCEEDED(range->GetContext(&rangeCtx)) && rangeCtx) {
                clearDisplayAttributes(ecWrite, rangeCtx, range);
                rangeCtx->Release();
            } else if (isCurrent && m_activeContext) {
                clearDisplayAttributes(ecWrite, m_activeContext, range);
            }
            range->Release();
        }
    }
    if (!isCurrent) {
        return S_OK;
    }
    ++m_editGeneration;
    m_pendingCommitText.clear();
    m_pendingCommitContext = nullptr;
    if (m_composition) {
        m_composition->Release();
        m_composition = nullptr;
    }
    setCompositionContext(nullptr);
    resetInlineCompositionCache();
    m_usingFloatingInputBuffer = false;
    m_lastInputBufferData = {};
    if (m_session) {
        m_session->clearComposition();
    }
    m_inputBufferWindow.hide();
    m_candidateWindow.hide();
    endUIElementIfNeeded();
    return S_OK;
}

// ---------------------------------------------------------------------------
// ITfTextLayoutSink, ITfTextEditSink & ITfCompartmentEventSink
// ---------------------------------------------------------------------------

STDMETHODIMP KeyKeyTextService::OnEndEdit(ITfContext* pic, TfEditCookie /*ecReadOnly*/, ITfEditRecord* pEditRecord) {
    // Exclude this text service's own TSF write sessions using the canonical ITfContext::InWriteSession
    // check (covering both synchronous and async queued DoEditSession callbacks), falling back to
    // m_inOwnEditSession for minimal mock contexts that return E_NOTIMPL.
    if (pic && m_clientId != TF_CLIENTID_NULL) {
        BOOL inOwnWrite = FALSE;
        if (SUCCEEDED(pic->InWriteSession(m_clientId, &inOwnWrite)) && inOwnWrite) {
            return S_OK;
        }
    }
    // Cancel any armed Shift tap when an external selection/edit occurs (e.g., Shift + Mouse Click
    // text selection within 300ms) so releasing Shift afterward never flips Chinese/English mode.
    if (!m_inOwnEditSession && m_session) {
        BOOL selChanged = FALSE;
        if (!pEditRecord || (SUCCEEDED(pEditRecord->GetSelectionStatus(&selChanged)) && selChanged)) {
            m_session->cancelPendingShiftTap();
        }
    }
    return S_OK;
}

STDMETHODIMP KeyKeyTextService::OnLayoutChange(ITfContext* pic, TfLayoutCode lcode, ITfContextView* /*pView*/) {
    if (lcode != TF_LC_CHANGE || !pic || !m_threadMgr || m_hasExplicitFocusLoss) {
        return S_OK;
    }
    if (!m_composition && !m_usingFloatingInputBuffer && !m_candidateSessionActive) {
        return S_OK;
    }
    if (m_activeContext && m_activeContext != pic) {
        return S_OK;
    }
    if (m_compositionContext && m_compositionContext != pic) {
        return S_OK;
    }

    pic->AddRef();
    AddRef();
    std::shared_ptr<ITfContext> ctxHolder(pic, [](ITfContext* p) {
        if (p) p->Release();
    });
    std::shared_ptr<KeyKeyTextService> selfHolder(this, [](KeyKeyTextService* p) {
        if (p) p->Release();
    });

    auto* readSession = new (std::nothrow) KeyKeyEditSession([selfHolder, ctxHolder](TfEditCookie ec) -> HRESULT {
        if (!selfHolder->m_threadMgr || selfHolder->m_hasExplicitFocusLoss) {
            return S_OK;
        }
        if (!selfHolder->m_composition && !selfHolder->m_usingFloatingInputBuffer && !selfHolder->m_candidateSessionActive) {
            return S_OK;
        }
        if (selfHolder->m_activeContext && selfHolder->m_activeContext != ctxHolder.get()) {
            return S_OK;
        }
        if (selfHolder->m_compositionContext && selfHolder->m_compositionContext != ctxHolder.get()) {
            return S_OK;
        }
        RECT rcExt = {};
        bool measured = false;
        if (selfHolder->m_composition) {
            ITfRange* compRange = nullptr;
            if (SUCCEEDED(selfHolder->m_composition->GetRange(&compRange)) && compRange) {
                measured = selfHolder->queryCompositionCaretRect(
                    ec, ctxHolder.get(), compRange, selfHolder->m_lastCursorIndex, rcExt);
                compRange->Release();
            }
        } else {
            measured = selfHolder->querySelectionCaretRect(ec, ctxHolder.get(), rcExt);
        }

        if (measured) {
            selfHolder->m_lastCaretRect = rcExt;
            selfHolder->m_hasValidCaretRect = true;
            RECT candAnchor = rcExt;
            if (selfHolder->m_usingFloatingInputBuffer &&
                selfHolder->m_inputBufferWindow.isVisible() &&
                !selfHolder->m_lastInputBufferData.composingText.empty() &&
                !IsSecureMode(selfHolder->m_activateFlags) &&
                !IsNonImmersiveGameUiLessMode(selfHolder->m_activateFlags) &&
                selfHolder->ensureInputBufferWindow()) {
                selfHolder->m_inputBufferWindow.updateAndShow(selfHolder->m_lastInputBufferData, rcExt);
                candAnchor = selfHolder->m_inputBufferWindow.cursorAnchorRect();
            }
            if (selfHolder->m_candidateSessionActive &&
                selfHolder->shouldShowOwnCandidatePopup() &&
                !selfHolder->m_lastCandidateWindowData.candidates.empty() &&
                selfHolder->ensureCandidateWindow()) {
                selfHolder->m_candidateWindow.updateAndShow(selfHolder->m_lastCandidateWindowData, candAnchor);
            }
        }
        return S_OK;
    });
    if (readSession) {
        HRESULT hrSession = S_OK;
        pic->RequestEditSession(m_clientId, readSession, TF_ES_ASYNCDONTCARE | TF_ES_READ, &hrSession);
        readSession->Release();
    }
    return S_OK;
}

STDMETHODIMP KeyKeyTextService::OnChange(REFGUID rguid) {
    if (m_updatingCompartments || !m_threadMgr || !m_session || !m_isProfileActive) {
        return S_OK;
    }
    const bool isOpenClose = IsEqualGUID(rguid, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE) != FALSE;
    const bool isConversion = IsEqualGUID(rguid, GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION) != FALSE;
    if (!isOpenClose && !isConversion) {
        return S_OK;
    }

    ITfCompartmentMgr* compMgr = nullptr;
    if (FAILED(m_threadMgr->QueryInterface(IID_ITfCompartmentMgr, reinterpret_cast<void**>(&compMgr))) || !compMgr) {
        return S_OK;
    }
    ITfCompartment* comp = nullptr;
    VARIANT var;
    VariantInit(&var);
    bool gotValue = false;
    if (SUCCEEDED(compMgr->GetCompartment(rguid, &comp)) && comp) {
        gotValue = (SUCCEEDED(comp->GetValue(&var)) && var.vt == VT_I4);
        comp->Release();
    }
    compMgr->Release();

    if (!gotValue) {
        VariantClear(&var);
        return S_OK;
    }

    const LONG val = var.lVal;
    VariantClear(&var);

    bool wantAlpha = m_session->isAlphanumericMode();
    bool wantFull = m_session->isFullWidthMode();
    if (isOpenClose) {
        wantAlpha = (val == 0);
    } else {
        wantAlpha = ((val & TF_CONVERSIONMODE_NATIVE) == 0);
        wantFull = ((val & TF_CONVERSIONMODE_FULLSHAPE) != 0);
    }

    if (wantAlpha == m_session->isAlphanumericMode() && wantFull == m_session->isFullWidthMode()) {
        return S_OK;
    }

    if (wantAlpha && !m_session->isAlphanumericMode() && (m_session->isComposing() || m_composition != nullptr)) {
        ITfContext* ctx = nullptr;
        if (m_activeContext) {
            ctx = m_activeContext;
            ctx->AddRef();
        } else {
            ctx = getFocusedContext();
        }
        KeyKeyStepResult res = m_session->toggleAlphanumericModeWithToast();
        res.statusToastTitle.clear();
        res.statusToastBody.clear();
        m_session->setFullWidthMode(wantFull);
        applyStepResult(ctx, res, true);
        if (ctx) {
            ctx->Release();
        }
    } else {
        m_session->cancelPendingShiftTap();
        m_session->setAlphanumericMode(wantAlpha);
        m_session->setFullWidthMode(wantFull);
        syncCompartmentsFromSession();
    }
    return S_OK;
}

// ---------------------------------------------------------------------------
// Composition & UI Update Pipeline
// ---------------------------------------------------------------------------

void KeyKeyTextService::presentAuxiliaryPopups(const KeyKeyStepResult& step, const RECT& anchorRect) {
    if (!IsSecureMode(m_activateFlags) && !IsNonImmersiveGameUiLessMode(m_activateFlags)) {
        std::string theme = m_runtime ? m_runtime->appearanceSettings().themeMode : "Auto";
        if (step.openPunctuationKeyboard && isPunctuationKeyboardAvailable()) {
            togglePunctuationKeyboard(anchorRect);
        }
        if (step.openSymbolWindow && isSymbolPickerAvailable()) {
            toggleSymbolWindow(nullptr);
        }
        if (!step.statusToastBody.empty() && ensureNotifyWindow()) {
            m_notifyWindow.showToast(step.statusToastTitle, step.statusToastBody, anchorRect, false, theme);
        }
        RECT tipAnchor = (m_usingFloatingInputBuffer && m_inputBufferWindow.isVisible())
            ? m_inputBufferWindow.cursorAnchorRect()
            : anchorRect;
        if (!step.toolTipText.empty() && !m_candidateWindow.isVisible() && !m_symbolWindow.isVisible()) {
            if (ensureToolTipWindow()) {
                m_toolTipWindow.showToast(L"", step.toolTipText, tipAnchor, true, theme);
            }
        } else if (m_candidateWindow.isVisible() || m_symbolWindow.isVisible() || !step.composingText.empty()) {
            m_toolTipWindow.hide();
        }
    }
    syncCompartmentsFromSession();
}

HRESULT KeyKeyTextService::applyStepResult(ITfContext* context, const KeyKeyStepResult& result, bool allowAsyncFallback) {
    if (result.beep && (!m_runtime || m_runtime->appearanceSettings().playSoundOnTypingError)) {
        MessageBeep(MB_OK);
    }

    const bool engineStillComposing = m_session && (m_session->isComposing() || m_session->isCandidateVisible());
    const bool preserveActiveComposition =
        result.committedText.empty() &&
        m_pendingCommitText.empty() &&
        result.composingText.empty() &&
        !result.candidateVisible &&
        engineStillComposing;

    if (preserveActiveComposition && (m_composition != nullptr || m_usingFloatingInputBuffer)) {
        presentAuxiliaryPopups(result, m_hasValidCaretRect ? m_lastCaretRect : fallbackCaretRect());
        m_lastEditHr = S_OK;
        return S_OK;
    }

    KeyKeyStepResult effectiveResult = result;
    if (preserveActiveComposition && m_session) {
        KeyKeyStepResult snap = m_session->snapshotState();
        snap.handled = result.handled;
        snap.stateChanged = result.stateChanged;
        snap.beep = result.beep;
        snap.openSymbolWindow = result.openSymbolWindow;
        snap.openPunctuationKeyboard = result.openPunctuationKeyboard;
        snap.openPreferences = result.openPreferences;
        if (!result.statusToastBody.empty() || !result.statusToastTitle.empty()) {
            snap.statusToastTitle = result.statusToastTitle;
            snap.statusToastBody = result.statusToastBody;
        }
        if (!result.toolTipText.empty()) {
            snap.toolTipText = result.toolTipText;
        }
        effectiveResult = std::move(snap);
    }

    if (context) {
        if (m_layoutSinkContext != context) {
            adviseTextLayoutSink(context);
        }
        if (m_pendingCommitContext && m_pendingCommitContext != context) {
            m_pendingCommitText.clear();
            m_pendingCommitContext = nullptr;
        }
        if (!effectiveResult.committedText.empty()) {
            m_pendingCommitText += effectiveResult.committedText;
            m_pendingCommitContext = context;
        }
    }

    RECT caretRect = fallbackCaretRect();
    const bool preferFloatingInput =
        !IsSecureMode(m_activateFlags) &&
        !IsNonImmersiveGameUiLessMode(m_activateFlags) &&
        m_threadMgr != nullptr &&
        m_runtime != nullptr &&
        m_runtime->appearanceSettings().useFloatingInputBuffer;
    const bool inlineCompositionUnchanged =
        context != nullptr &&
        m_composition != nullptr &&
        !m_usingFloatingInputBuffer &&
        !preferFloatingInput &&
        m_compositionContext == context &&
        m_pendingCommitText.empty() &&
        effectiveResult.committedText.empty() &&
        !effectiveResult.composingText.empty() &&
        effectiveResult.composingText == m_lastInlineComposingText &&
        effectiveResult.cursorIndex == m_lastCursorIndex &&
        effectiveResult.solidHighlightRanges == m_lastInlineHighlightRanges;
    const bool floatingCompositionPagingOnly =
        context != nullptr &&
        m_usingFloatingInputBuffer &&
        m_composition == nullptr &&
        m_compositionContext == context &&
        m_pendingCommitText.empty() &&
        effectiveResult.committedText.empty() &&
        !effectiveResult.composingText.empty() &&
        effectiveResult.composingText == m_lastFloatingComposingText &&
        effectiveResult.cursorIndex == m_lastCursorIndex &&
        m_hasValidCaretRect;

    if (inlineCompositionUnchanged || floatingCompositionPagingOnly) {
        if (inlineCompositionUnchanged && !m_hasValidCaretRect) {
            auto* readSession = new (std::nothrow) KeyKeyEditSession([this, context](TfEditCookie ec) -> HRESULT {
                if (m_composition != nullptr && m_compositionContext == context) {
                    ITfRange* compRange = nullptr;
                    if (SUCCEEDED(m_composition->GetRange(&compRange)) && compRange) {
                        RECT queried = {};
                        if (queryCompositionCaretRect(ec, context, compRange, m_lastCursorIndex, queried)) {
                            m_lastCaretRect = queried;
                            m_hasValidCaretRect = true;
                        }
                        compRange->Release();
                    }
                }
                return S_OK;
            });
            if (readSession) {
                HRESULT hrSession = E_FAIL;
                context->RequestEditSession(m_clientId, readSession, TF_ES_SYNC | TF_ES_READ, &hrSession);
                readSession->Release();
            }
        }
        const RECT displayRect = m_hasValidCaretRect ? m_lastCaretRect : caretRect;
        ++m_editGeneration;
        updateCandidatePresentation(effectiveResult, displayRect);
        presentAuxiliaryPopups(effectiveResult, displayRect);
        m_lastEditHr = S_OK;
        return S_OK;
    }

    const bool needsEdit = context &&
        (!m_pendingCommitText.empty() ||
         !effectiveResult.committedText.empty() ||
         !effectiveResult.composingText.empty() ||
         m_composition != nullptr ||
         m_usingFloatingInputBuffer);

    if (!needsEdit) {
        if (context) {
            ++m_editGeneration;
        }
        updateCandidatePresentation(effectiveResult, caretRect);
        presentAuxiliaryPopups(effectiveResult, caretRect);
        m_lastEditHr = S_OK;
        return S_OK;
    }

    struct EditAttemptState {
        bool executed = false;
        bool asyncPhase = false;
        bool caretRectMeasured = false;
        bool compositionRejected = false;
        RECT caretRect = {};
    };

    const uint64_t stepGen = ++m_editGeneration;
    auto state = std::make_shared<EditAttemptState>();
    state->caretRect = caretRect;

    context->AddRef();
    AddRef();
    std::shared_ptr<ITfContext> ctxHolder(context, [](ITfContext* p) {
        if (p) p->Release();
    });
    std::shared_ptr<KeyKeyTextService> selfHolder(this, [](KeyKeyTextService* p) {
        if (p) p->Release();
    });
    KeyKeyStepResult resultCopy = effectiveResult;

    auto runCallback = [selfHolder, ctxHolder, resultCopy, state, stepGen](TfEditCookie ec) -> HRESULT {
        if (!selfHolder->m_threadMgr || selfHolder->m_hasExplicitFocusLoss) {
            return TF_E_DISCONNECTED;
        }
        if (selfHolder->m_activeContext && selfHolder->m_activeContext != ctxHolder.get()) {
            if (selfHolder->m_pendingCommitContext == ctxHolder.get()) {
                selfHolder->m_pendingCommitText.clear();
                selfHolder->m_pendingCommitContext = nullptr;
            }
            return S_OK;
        }
        if (stepGen != selfHolder->m_editGeneration) {
            return S_OK;
        }
        state->executed = true;
        HRESULT hr = selfHolder->applyCompositionEdit(
            ec, ctxHolder.get(), resultCopy, state->caretRect, state->caretRectMeasured, state->compositionRejected);
        if (state->asyncPhase) {
            if (state->compositionRejected || FAILED(hr)) {
                if (state->compositionRejected || !selfHolder->m_composition) {
                    selfHolder->m_usingFloatingInputBuffer = false;
                    selfHolder->m_lastInputBufferData = {};
                    selfHolder->m_inputBufferWindow.hide();
                    selfHolder->m_candidateWindow.hide();
                    selfHolder->endUIElementIfNeeded();
                }
                selfHolder->m_lastEditHr = FAILED(hr) ? hr : E_FAIL;
                selfHolder->presentAuxiliaryPopups(resultCopy, state->caretRect);
                return selfHolder->m_lastEditHr;
            }
            if (state->caretRectMeasured) {
                selfHolder->m_lastCaretRect = state->caretRect;
                selfHolder->m_hasValidCaretRect = true;
            }
            const RECT displayRect = state->caretRectMeasured
                ? state->caretRect
                : (selfHolder->m_hasValidCaretRect ? selfHolder->m_lastCaretRect : state->caretRect);
            selfHolder->updateCandidatePresentation(resultCopy, displayRect);
            selfHolder->presentAuxiliaryPopups(resultCopy, displayRect);
            selfHolder->m_lastEditHr = S_OK;
        }
        return hr;
    };

    HRESULT hrEditOutcome = E_FAIL;
    auto* session = new (std::nothrow) KeyKeyEditSession(runCallback);
    if (!session) {
        hrEditOutcome = E_OUTOFMEMORY;
    } else {
        HRESULT hrSession = S_OK;
        HRESULT hrReq = context->RequestEditSession(m_clientId, session, TF_ES_SYNC | TF_ES_READWRITE, &hrSession);
        session->Release();

        if (state->executed) {
            HRESULT hrEffective = FAILED(hrReq) ? hrReq : hrSession;
            if (state->compositionRejected) {
                m_usingFloatingInputBuffer = false;
                m_lastInputBufferData = {};
                m_inputBufferWindow.hide();
                m_candidateWindow.hide();
                endUIElementIfNeeded();
                hrEditOutcome = FAILED(hrEffective) ? hrEffective : E_FAIL;
            } else if (FAILED(hrEffective)) {
                if (!m_composition) {
                    m_usingFloatingInputBuffer = false;
                    m_lastInputBufferData = {};
                    m_inputBufferWindow.hide();
                    m_candidateWindow.hide();
                    endUIElementIfNeeded();
                }
                hrEditOutcome = hrEffective;
            } else {
                if (state->caretRectMeasured) {
                    caretRect = state->caretRect;
                    m_lastCaretRect = caretRect;
                    m_hasValidCaretRect = true;
                } else if (m_hasValidCaretRect) {
                    caretRect = m_lastCaretRect;
                }
                updateCandidatePresentation(effectiveResult, caretRect);
                hrEditOutcome = S_OK;
            }
        } else if (hrReq == TF_S_ASYNC || (SUCCEEDED(hrReq) && hrSession == TF_S_ASYNC)) {
            state->asyncPhase = true;
            hrEditOutcome = TF_S_ASYNC;
        } else {
            const HRESULT hrSyncFail = FAILED(hrReq) ? hrReq : (FAILED(hrSession) ? hrSession : E_FAIL);
            const bool permanentlyUnwritable =
                !allowAsyncFallback ||
                !m_threadMgr ||
                hrSyncFail == TF_E_DISCONNECTED ||
                hrSyncFail == TF_E_READONLY;
            bool asyncExecuted = false;

            if (!permanentlyUnwritable) {
                auto asyncState = std::make_shared<EditAttemptState>();
                asyncState->caretRect = caretRect;
                asyncState->asyncPhase = false;
                auto* asyncSession = new (std::nothrow) KeyKeyEditSession(
                    [selfHolder, ctxHolder, resultCopy, asyncState, stepGen](TfEditCookie ec) -> HRESULT {
                        if (!selfHolder->m_threadMgr || selfHolder->m_hasExplicitFocusLoss) {
                            return TF_E_DISCONNECTED;
                        }
                        if (selfHolder->m_activeContext && selfHolder->m_activeContext != ctxHolder.get()) {
                            if (selfHolder->m_pendingCommitContext == ctxHolder.get()) {
                                selfHolder->m_pendingCommitText.clear();
                                selfHolder->m_pendingCommitContext = nullptr;
                            }
                            return S_OK;
                        }
                        if (stepGen != selfHolder->m_editGeneration) {
                            return S_OK;
                        }
                        asyncState->executed = true;
                        HRESULT hr = selfHolder->applyCompositionEdit(
                            ec, ctxHolder.get(), resultCopy, asyncState->caretRect,
                            asyncState->caretRectMeasured, asyncState->compositionRejected);
                        if (asyncState->compositionRejected || FAILED(hr)) {
                            if (asyncState->compositionRejected || !selfHolder->m_composition) {
                                selfHolder->m_usingFloatingInputBuffer = false;
                                selfHolder->m_lastInputBufferData = {};
                                selfHolder->m_inputBufferWindow.hide();
                                selfHolder->m_candidateWindow.hide();
                                selfHolder->endUIElementIfNeeded();
                            }
                            selfHolder->m_lastEditHr = FAILED(hr) ? hr : E_FAIL;
                            if (asyncState->asyncPhase) {
                                selfHolder->presentAuxiliaryPopups(resultCopy, asyncState->caretRect);
                            }
                            return selfHolder->m_lastEditHr;
                        }
                        if (asyncState->caretRectMeasured) {
                            selfHolder->m_lastCaretRect = asyncState->caretRect;
                            selfHolder->m_hasValidCaretRect = true;
                        }
                        const RECT displayRect = asyncState->caretRectMeasured
                            ? asyncState->caretRect
                            : (selfHolder->m_hasValidCaretRect ? selfHolder->m_lastCaretRect : asyncState->caretRect);
                        selfHolder->updateCandidatePresentation(resultCopy, displayRect);
                        selfHolder->m_lastEditHr = S_OK;
                        if (asyncState->asyncPhase) {
                            selfHolder->presentAuxiliaryPopups(resultCopy, displayRect);
                        }
                        return S_OK;
                    });
                if (!asyncSession) {
                    hrEditOutcome = E_OUTOFMEMORY;
                } else {
                    HRESULT hrAsync = S_OK;
                    HRESULT hrReqAsync = context->RequestEditSession(
                        m_clientId, asyncSession, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, &hrAsync);
                    asyncSession->Release();
                    asyncExecuted = asyncState->executed;

                    if (asyncExecuted) {
                        caretRect = m_hasValidCaretRect ? m_lastCaretRect : caretRect;
                        hrEditOutcome = FAILED(hrReqAsync) ? hrReqAsync : m_lastEditHr;
                    } else if (SUCCEEDED(hrReqAsync) && (hrAsync == TF_S_ASYNC || SUCCEEDED(hrAsync))) {
                        asyncState->asyncPhase = true;
                        hrEditOutcome = TF_S_ASYNC;
                    } else {
                        hrEditOutcome = FAILED(hrReqAsync) ? hrReqAsync : hrAsync;
                    }
                }
            } else {
                hrEditOutcome = hrSyncFail;
            }

            if (FAILED(hrEditOutcome) && !state->executed && !asyncExecuted) {
                // Permanently rejected without executing an edit session: reconcile pending commit, engine, and UI.
                m_pendingCommitText.clear();
                m_pendingCommitContext = nullptr;
                resetInlineCompositionCache();
                m_usingFloatingInputBuffer = false;
                m_lastInputBufferData = {};
                if (m_session && !m_composition) {
                    m_session->clearComposition();
                }
                m_inputBufferWindow.hide();
                m_candidateWindow.hide();
                endUIElementIfNeeded();
            }
        }
    }

    if (hrEditOutcome != TF_S_ASYNC) {
        presentAuxiliaryPopups(effectiveResult, caretRect);
    }
    m_lastEditHr = hrEditOutcome;
    return hrEditOutcome;
}

HRESULT KeyKeyTextService::applyCompositionEdit(TfEditCookie ec,
                                                ITfContext* context,
                                                const KeyKeyStepResult& result,
                                                RECT& outCaretRect,
                                                bool& outCaretRectMeasured,
                                                bool& outCompositionRejected) {
    struct OwnEditGuard {
        bool& flag;
        bool prev;
        explicit OwnEditGuard(bool& f) : flag(f), prev(f) { flag = true; }
        ~OwnEditGuard() { flag = prev; }
    } ownEditGuard(m_inOwnEditSession);

    outCaretRectMeasured = false;
    outCompositionRejected = false;

    // Defense-in-depth: never invoke a composition handle belonging to a foreign ITfContext.
    if (m_composition && m_compositionContext && m_compositionContext != context) {
        m_composition->Release();
        m_composition = nullptr;
        setCompositionContext(nullptr);
        resetInlineCompositionCache();
    }

    // 1. Insert committed text (either replacing existing composition or inserting at selection).
    if (!m_pendingCommitText.empty()) {
        if (m_composition) {
            ITfRange* range = nullptr;
            HRESULT hrRange = m_composition->GetRange(&range);
            if (FAILED(hrRange) || !range) {
                if (range) range->Release();
                return FAILED(hrRange) ? hrRange : E_FAIL;
            }
            HRESULT hrSet = range->SetText(
                ec, 0, m_pendingCommitText.c_str(), static_cast<LONG>(m_pendingCommitText.size()));
            if (FAILED(hrSet)) {
                range->Release();
                return hrSet;
            }
            // Text write succeeded: clear pending commit immediately so it is never replayed.
            m_pendingCommitText.clear();
            m_pendingCommitContext = nullptr;

            clearDisplayAttributes(ec, context, range);
            range->Collapse(ec, TF_ANCHOR_END);
            TF_SELECTION sel = {};
            sel.range = range;
            sel.style.ase = TF_AE_NONE;
            sel.style.fInterimChar = FALSE;
            context->SetSelection(ec, 1, &sel);
            range->Release();

            ITfComposition* comp = m_composition;
            m_composition = nullptr;
            setCompositionContext(nullptr);
            resetInlineCompositionCache();
            if (comp) {
                comp->EndComposition(ec);
                comp->Release();
            }
        } else {
            ITfInsertAtSelection* insertAtSel = nullptr;
            HRESULT hrQi = context->QueryInterface(IID_ITfInsertAtSelection, reinterpret_cast<void**>(&insertAtSel));
            if (FAILED(hrQi) || !insertAtSel) {
                if (insertAtSel) insertAtSel->Release();
                return FAILED(hrQi) ? hrQi : E_NOINTERFACE;
            }
            ITfRange* inserted = nullptr;
            HRESULT hrIns = insertAtSel->InsertTextAtSelection(
                ec, 0, m_pendingCommitText.c_str(),
                static_cast<LONG>(m_pendingCommitText.size()), &inserted);
            insertAtSel->Release();
            if (FAILED(hrIns)) {
                if (inserted) inserted->Release();
                return hrIns;
            }
            // Text write succeeded: clear pending commit immediately so it is never replayed.
            m_pendingCommitText.clear();
            m_pendingCommitContext = nullptr;

            if (inserted) {
                inserted->Collapse(ec, TF_ANCHOR_END);
                TF_SELECTION sel = {};
                sel.range = inserted;
                sel.style.ase = TF_AE_NONE;
                sel.style.fInterimChar = FALSE;
                context->SetSelection(ec, 1, &sel);
                inserted->Release();
            }
        }
    }

    // 2. Update or end inline composition (or floating InputBufferWindow when requested / on StartComposition fallback).
    if (result.composingText.empty()) {
        if (m_composition) {
            ITfRange* range = nullptr;
            HRESULT hrRange = m_composition->GetRange(&range);
            if (FAILED(hrRange) || !range) {
                if (range) range->Release();
                return FAILED(hrRange) ? hrRange : E_FAIL;
            }
            HRESULT hrSet = range->SetText(ec, 0, L"", 0);
            if (FAILED(hrSet)) {
                range->Release();
                return hrSet;
            }
            clearDisplayAttributes(ec, context, range);
            range->Release();
            ITfComposition* comp = m_composition;
            m_composition = nullptr;
            setCompositionContext(nullptr);
            if (comp) {
                comp->EndComposition(ec);
                comp->Release();
            }
        }
        if (m_usingFloatingInputBuffer) {
            m_usingFloatingInputBuffer = false;
            setCompositionContext(nullptr);
        }
        resetInlineCompositionCache();
        outCaretRectMeasured = querySelectionCaretRect(ec, context, outCaretRect);
    } else {
        const bool canShowFloating =
            !IsSecureMode(m_activateFlags) &&
            !IsNonImmersiveGameUiLessMode(m_activateFlags) &&
            m_threadMgr != nullptr;
        const bool preferFloating =
            canShowFloating &&
            m_runtime != nullptr &&
            m_runtime->appearanceSettings().useFloatingInputBuffer;

        const bool wantsFloating =
            preferFloating || (m_usingFloatingInputBuffer && canShowFloating);
        if (wantsFloating && ensureInputBufferWindow()) {
            if (m_composition) {
                ITfRange* range = nullptr;
                HRESULT hrInline = m_composition->GetRange(&range);
                if (SUCCEEDED(hrInline) && range) {
                    hrInline = range->SetText(ec, 0, L"", 0);
                    if (SUCCEEDED(hrInline)) {
                        clearDisplayAttributes(ec, context, range);
                    }
                    range->Release();
                } else if (SUCCEEDED(hrInline)) {
                    hrInline = E_FAIL;
                }
                if (SUCCEEDED(hrInline)) {
                    ITfComposition* comp = m_composition;
                    m_composition = nullptr;
                    if (comp) {
                        hrInline = comp->EndComposition(ec);
                        comp->Release();
                    }
                }
                if (FAILED(hrInline)) {
                    m_usingFloatingInputBuffer = false;
                    setCompositionContext(nullptr);
                    return hrInline;
                }
            }
            m_usingFloatingInputBuffer = true;
            setCompositionContext(context);
            m_lastInlineComposingText.clear();
            m_lastInlineHighlightRanges.clear();
            m_lastFloatingComposingText = result.composingText;
            m_lastCursorIndex = result.cursorIndex;
            outCaretRectMeasured = querySelectionCaretRect(ec, context, outCaretRect);
            return S_OK;
        }
        if (m_usingFloatingInputBuffer) {
            m_usingFloatingInputBuffer = false;
            setCompositionContext(nullptr);
            m_inputBufferWindow.hide();
            m_lastInputBufferData = {};
        }

        if (!m_composition) {
            ITfContextComposition* ctxComp = nullptr;
            ITfInsertAtSelection* insertAtSel = nullptr;
            HRESULT hrStart = E_FAIL;
            if (SUCCEEDED(context->QueryInterface(IID_ITfContextComposition, reinterpret_cast<void**>(&ctxComp))) && ctxComp &&
                SUCCEEDED(context->QueryInterface(IID_ITfInsertAtSelection, reinterpret_cast<void**>(&insertAtSel))) && insertAtSel) {
                ITfRange* insertRange = nullptr;
                hrStart = insertAtSel->InsertTextAtSelection(ec, TF_IAS_QUERYONLY, nullptr, 0, &insertRange);
                if (SUCCEEDED(hrStart) && insertRange) {
                    hrStart = ctxComp->StartComposition(ec, insertRange, static_cast<ITfCompositionSink*>(this), &m_composition);
                    insertRange->Release();
                } else if (SUCCEEDED(hrStart)) {
                    hrStart = E_FAIL;
                }
            }
            if (insertAtSel) insertAtSel->Release();
            if (ctxComp) ctxComp->Release();

            if (FAILED(hrStart) || !m_composition) {
                if (m_composition) {
                    m_composition->Release();
                    m_composition = nullptr;
                }
                if (canShowFloating && ensureInputBufferWindow()) {
                    // Host rejected inline StartComposition: preserve engine state and show floating InputBufferWindow!
                    m_usingFloatingInputBuffer = true;
                    setCompositionContext(context);
                    m_lastInlineComposingText.clear();
                    m_lastInlineHighlightRanges.clear();
                    m_lastFloatingComposingText = result.composingText;
                    m_lastCursorIndex = result.cursorIndex;
                    outCaretRectMeasured = querySelectionCaretRect(ec, context, outCaretRect);
                    return S_OK;
                }
                setCompositionContext(nullptr);
                resetInlineCompositionCache();
                if (m_session) {
                    m_session->clearComposition();
                }
                outCompositionRejected = true;
                return FAILED(hrStart) ? hrStart : TF_E_COMPOSITION_REJECTED;
            }
            setCompositionContext(context);
        }

        ITfRange* compRange = nullptr;
        HRESULT hrRange = m_composition->GetRange(&compRange);
        if (FAILED(hrRange) || !compRange) {
            if (compRange) compRange->Release();
            return FAILED(hrRange) ? hrRange : E_FAIL;
        }
        HRESULT hrSet = compRange->SetText(
            ec, 0, result.composingText.c_str(), static_cast<LONG>(result.composingText.size()));
        if (FAILED(hrSet)) {
            resetInlineCompositionCache();
            compRange->Release();
            return hrSet;
        }
        applyDisplayAttributes(ec, context, compRange, result);
        m_lastInlineComposingText = result.composingText;
        m_lastInlineHighlightRanges = result.solidHighlightRanges;
        m_lastFloatingComposingText.clear();
        m_lastCursorIndex = result.cursorIndex;

        // Position caret at exact UTF-16 cursor index within composition.
        ITfRange* caretRange = nullptr;
        if (SUCCEEDED(compRange->Clone(&caretRange)) && caretRange) {
            TF_HALTCOND haltEnd = {};
            haltEnd.pHaltRange = compRange;
            haltEnd.aHaltPos = TF_ANCHOR_END;
            haltEnd.dwFlags = 0;
            caretRange->Collapse(ec, TF_ANCHOR_START);
            LONG shifted = 0;
            caretRange->ShiftStart(ec, static_cast<LONG>(result.cursorIndex), &shifted, &haltEnd);
            caretRange->Collapse(ec, TF_ANCHOR_START);

            TF_SELECTION sel = {};
            sel.range = caretRange;
            sel.style.ase = TF_AE_NONE;
            sel.style.fInterimChar = FALSE;
            context->SetSelection(ec, 1, &sel);
            caretRange->Release();
        }

        // Query exact cursor-range screen coordinates (falling back to compRange; preserves last rect on TS_E_NOLAYOUT).
        outCaretRectMeasured = queryCompositionCaretRect(ec, context, compRange, result.cursorIndex, outCaretRect);
        compRange->Release();
    }
    return S_OK;
}

void KeyKeyTextService::ApplyDisplayAttributesToRange(
    TfEditCookie ec,
    ITfContext* context,
    ITfRange* compRange,
    TfGuidAtom inputAttrAtom,
    TfGuidAtom targetAttrAtom,
    const std::vector<std::pair<size_t, size_t>>& solidHighlightRanges) {
    if (!context || !compRange || inputAttrAtom == TF_INVALID_GUIDATOM) {
        return;
    }
    ITfProperty* attrProp = nullptr;
    if (FAILED(context->GetProperty(GUID_PROP_ATTRIBUTE, &attrProp)) || !attrProp) {
        return;
    }

    // Dotted underline across entire composing buffer.
    VARIANT varInput;
    VariantInit(&varInput);
    varInput.vt = VT_I4;
    varInput.lVal = static_cast<LONG>(inputAttrAtom);
    attrProp->SetValue(ec, compRange, &varInput);

    // Solid underline over active target clause or reading syllable, halted at compRange end.
    if (targetAttrAtom != TF_INVALID_GUIDATOM) {
        VARIANT varTarget;
        VariantInit(&varTarget);
        varTarget.vt = VT_I4;
        varTarget.lVal = static_cast<LONG>(targetAttrAtom);

        TF_HALTCOND haltEnd = {};
        haltEnd.pHaltRange = compRange;
        haltEnd.aHaltPos = TF_ANCHOR_END;
        haltEnd.dwFlags = 0;

        for (const auto& span : solidHighlightRanges) {
            if (span.second == 0) continue;
            ITfRange* sub = nullptr;
            if (SUCCEEDED(compRange->Clone(&sub)) && sub) {
                sub->Collapse(ec, TF_ANCHOR_START);
                LONG shiftedStart = 0;
                sub->ShiftStart(ec, static_cast<LONG>(span.first), &shiftedStart, &haltEnd);
                LONG shiftedEnd = 0;
                sub->ShiftEnd(ec, static_cast<LONG>(span.second), &shiftedEnd, &haltEnd);
                if (shiftedEnd > 0) {
                    attrProp->SetValue(ec, sub, &varTarget);
                }
                sub->Release();
            }
        }
    }

    attrProp->Release();
}

void KeyKeyTextService::applyDisplayAttributes(TfEditCookie ec,
                                               ITfContext* context,
                                               ITfRange* compRange,
                                               const KeyKeyStepResult& result) {
    ApplyDisplayAttributesToRange(
        ec, context, compRange, m_inputAttrAtom, m_targetAttrAtom, result.solidHighlightRanges);
}

void KeyKeyTextService::clearDisplayAttributes(TfEditCookie ec, ITfContext* context, ITfRange* range) {
    if (!context || !range) {
        return;
    }
    ITfProperty* attrProp = nullptr;
    if (SUCCEEDED(context->GetProperty(GUID_PROP_ATTRIBUTE, &attrProp)) && attrProp) {
        attrProp->Clear(ec, range);
        attrProp->Release();
    }
}

void KeyKeyTextService::ensureUIElementCreated() {
    if (!m_uiElement) {
        m_uiElement = new (std::nothrow) KeyKeyCandidateUIElement();
        if (m_uiElement) {
            m_uiElement->setShowCallback([this](bool wantShow) {
                onUiElementShowChanged(wantShow);
            });
            m_uiElement->setBehaviorCallbacks(
                [this](UINT globalIndex) {
                    if (!m_session || !m_session->isCandidateVisible()) return;
                    ITfContext* ctx = getFocusedContext();
                    KeyKeyStepResult res = m_session->highlightCandidateAtGlobalIndex(static_cast<size_t>(globalIndex));
                    applyStepResult(ctx, res, true);
                    if (ctx) ctx->Release();
                },
                [this]() {
                    if (!m_session || !m_session->isCandidateVisible()) return;
                    ITfContext* ctx = getFocusedContext();
                    KeyKeyStepResult res = m_session->selectCandidateAtPageIndex(
                        m_lastCandidateWindowData.highlightedIndex);
                    applyStepResult(ctx, res, true);
                    if (ctx) ctx->Release();
                },
                [this]() {
                    if (!m_session || !m_session->isCandidateVisible()) return;
                    ITfContext* ctx = getFocusedContext();
                    KeyKeyStepResult res = m_session->cancelCandidates();
                    applyStepResult(ctx, res, true);
                    if (ctx) ctx->Release();
                });
        }
    }
}

void KeyKeyTextService::onUiElementShowChanged(bool wantShow) {
    m_hostWantsUiElementWindow = wantShow;
    bool actuallyShown = false;
    if (!wantShow) {
        m_candidateWindow.hide();
    } else if (m_candidateSessionActive &&
               !m_lastCandidateWindowData.candidates.empty() &&
               shouldShowOwnCandidatePopup()) {
        RECT anchor = (m_usingFloatingInputBuffer && m_inputBufferWindow.isVisible())
            ? m_inputBufferWindow.cursorAnchorRect()
            : (m_hasValidCaretRect ? m_lastCaretRect : fallbackCaretRect());
        if (ensureCandidateWindow()) {
            m_candidateWindow.updateAndShow(m_lastCandidateWindowData, anchor);
            actuallyShown = true;
        }
    } else {
        m_candidateWindow.hide();
    }
    if (m_uiElement) {
        m_uiElement->setShownState(actuallyShown);
    }
}

bool KeyKeyTextService::ensureCandidateWindow() {
    if (IsSecureMode(m_activateFlags) || IsNonImmersiveGameUiLessMode(m_activateFlags)) {
        return false;
    }
    const bool hadHwnd = (m_candidateWindow.hwnd() && IsWindow(m_candidateWindow.hwnd()));
    if (!m_candidateWindow.ensureCreated(g_hInstance, resolveActiveOwnerHwnd())) {
        return false;
    }
    if (hadHwnd) {
        return true;
    }
    m_candidateWindow.setCallbacks(
        [this](size_t pageLocalIdx) {
            if (!m_session) return;
            ITfContext* ctx = getFocusedContext();
            if (!ctx) return;
            KeyKeyStepResult res = m_session->selectCandidateAtPageIndex(pageLocalIdx);
            applyStepResult(ctx, res, true);
            ctx->Release();
        },
        [this](bool nextPage) {
            if (!m_session) return;
            ITfContext* ctx = getFocusedContext();
            if (!ctx) return;
            KeyKeyStepResult res = m_session->changeCandidatePage(nextPage);
            applyStepResult(ctx, res, true);
            ctx->Release();
        });
    return true;
}

bool KeyKeyTextService::ensureInputBufferWindow() {
    if (IsSecureMode(m_activateFlags) || IsNonImmersiveGameUiLessMode(m_activateFlags)) {
        return false;
    }
    return m_inputBufferWindow.ensureCreated(g_hInstance, resolveActiveOwnerHwnd());
}

bool KeyKeyTextService::ensurePunctuationKeyboardWindow() {
    if (IsSecureMode(m_activateFlags) || IsNonImmersiveGameUiLessMode(m_activateFlags)) {
        return false;
    }
    const bool hadHwnd = (m_punctuationKeyboardWindow.hwnd() && IsWindow(m_punctuationKeyboardWindow.hwnd()));
    if (!m_punctuationKeyboardWindow.ensureCreated(g_hInstance, resolveActiveOwnerHwnd())) {
        return false;
    }
    if (hadHwnd) {
        return true;
    }
    m_punctuationKeyboardWindow.setOnSymbolSelected([this](const std::wstring& sym) {
        if (!m_session) return;
        ITfContext* ctx = getFocusedContext();
        if (!ctx) return;
        KeyKeyStepResult res = m_session->commitDirectText(sym);
        applyStepResult(ctx, res, true);
        ctx->Release();
    });
    return true;
}

bool KeyKeyTextService::ensureNotifyWindow() {
    if (IsSecureMode(m_activateFlags) || IsNonImmersiveGameUiLessMode(m_activateFlags)) {
        return false;
    }
    return m_notifyWindow.ensureCreated(g_hInstance, resolveActiveOwnerHwnd());
}

bool KeyKeyTextService::ensureToolTipWindow() {
    if (IsSecureMode(m_activateFlags) || IsNonImmersiveGameUiLessMode(m_activateFlags)) {
        return false;
    }
    return m_toolTipWindow.ensureCreated(g_hInstance, resolveActiveOwnerHwnd());
}

bool KeyKeyTextService::ensureSymbolWindow() {
    if (IsSecureMode(m_activateFlags) || IsNonImmersiveGameUiLessMode(m_activateFlags)) {
        return false;
    }
    const bool hadHwnd = (m_symbolWindow.hwnd() && IsWindow(m_symbolWindow.hwnd()));
    if (!m_symbolWindow.ensureCreated(g_hInstance, resolveActiveOwnerHwnd())) {
        return false;
    }
    if (hadHwnd) {
        return true;
    }
    m_symbolWindow.setOnSymbolSelected([this](const std::wstring& sym) {
        m_symbolKeyboardNavActive = false;
        if (!m_session) return;
        ITfContext* ctx = getFocusedContext();
        if (!ctx) return;
        KeyKeyStepResult res = m_session->commitDirectText(sym);
        applyStepResult(ctx, res, true);
        ctx->Release();
    });
    m_symbolWindow.setOnCategoryChanged([this](size_t categoryIndex) {
        persistLoaderPlistKey("LastSymbolTablePage", std::to_string(categoryIndex));
    });
    m_symbolWindow.setOnEditSnippets([this]() {
        launchPreferencesApp(L"/snippets");
    });
    m_symbolWindow.setOnCloseRequested([this]() {
        m_symbolWindowWanted = false;
        m_symbolKeyboardNavActive = false;
        syncFloatingBar(false, false);
    });
    m_symbolWindow.setDropdownMenuRunner([this](HMENU hMenu, POINT screenAnchor) -> UINT {
        return showPopupMenuFromSymbolWindow(hMenu, screenAnchor);
    });
    return true;
}

bool KeyKeyTextService::ensureFloatingBarWindow() {
    if (IsSecureMode(m_activateFlags) || IsNonImmersiveGameUiLessMode(m_activateFlags)) {
        return false;
    }
    const bool hadHwnd = (m_floatingBarWindow.hwnd() && IsWindow(m_floatingBarWindow.hwnd()));
    if (!m_floatingBarWindow.ensureCreated(g_hInstance, resolveActiveOwnerHwnd())) {
        return false;
    }
    if (hadHwnd) {
        return true;
    }
    FloatingBarCallbacks fbCallbacks;
    fbCallbacks.onInputMethodClick = [this](POINT anchor, bool openAbove) {
        if (!m_langBarButton || isSecureMode()) return;
        HMENU hMenu = m_langBarButton->buildInputMethodPopupMenu();
        showPopupMenuFromFloatingBar(hMenu, anchor, openAbove);
    };
    fbCallbacks.onChiEngClick = [this]() {
        toggleAlphanumericFromLangBar();
    };
    fbCallbacks.onWidthClick = [this]() {
        toggleFullWidthFromLangBar();
    };
    fbCallbacks.onTradSimpClick = [this]() {
        toggleSimplifiedFromLangBar();
    };
    fbCallbacks.onSymbolsClick = [this](RECT barRect) {
        toggleSymbolWindow(&barRect, false);
    };
    fbCallbacks.onSettingsClick = [this](POINT anchor, bool openAbove) {
        if (!m_langBarButton || isSecureMode()) return;
        HMENU hMenu = m_langBarButton->buildWin32PopupMenu(true, false);
        showPopupMenuFromFloatingBar(hMenu, anchor, openAbove);
    };
    fbCallbacks.onRightClick = [this](POINT anchor, bool openAbove) {
        if (!m_langBarButton || isSecureMode()) return;
        HMENU hMenu = m_langBarButton->buildWin32PopupMenu(true, false);
        showPopupMenuFromFloatingBar(hMenu, anchor, openAbove);
    };
    fbCallbacks.onToggleMiniMode = [this]() {
        toggleFloatingBarMiniModeFromUi();
    };
    fbCallbacks.onDraggingDelta = [this](int dx, int dy) {
        if (m_symbolWindow.isVisible() && m_symbolWindow.isDockedToBar()) {
            m_symbolWindow.moveByDelta(dx, dy);
        }
    };
    fbCallbacks.onPositionChanged = [this](int x, int y) {
        persistFloatingBarPosition(x, y);
    };
    m_floatingBarWindow.setCallbacks(std::move(fbCallbacks));
    return true;
}

void KeyKeyTextService::updateInputBufferPresentation(const KeyKeyStepResult& result, const RECT& caretRect) {
    if (!m_usingFloatingInputBuffer ||
        result.composingText.empty() ||
        IsSecureMode(m_activateFlags) ||
        IsNonImmersiveGameUiLessMode(m_activateFlags) ||
        !ensureInputBufferWindow()) {
        m_inputBufferWindow.hide();
        m_lastInputBufferData = {};
        return;
    }
    InputBufferWindowData buf;
    buf.composingText = result.composingText;
    buf.cursorIndex = result.cursorIndex;
    buf.readingRangeUtf16 = result.readingRangeUtf16;
    buf.solidHighlightRanges = result.solidHighlightRanges;
    if (m_runtime) {
        auto appearance = m_runtime->appearanceSettings();
        buf.fontSizePt = appearance.candidateFontSize;
        buf.themeMode = appearance.themeMode;
    }
    m_lastInputBufferData = buf;
    m_inputBufferWindow.updateAndShow(buf, caretRect);
}

void KeyKeyTextService::updateCandidatePresentation(const KeyKeyStepResult& result, const RECT& caretRect) {
    updateInputBufferPresentation(result, caretRect);

    if (!result.candidateVisible || result.candidates.empty()) {
        m_candidateWindow.hide();
        endUIElementIfNeeded();
        return;
    }

    RECT effectiveAnchor = (m_usingFloatingInputBuffer && m_inputBufferWindow.isVisible())
        ? m_inputBufferWindow.cursorAnchorRect()
        : caretRect;

    CandidateWindowData data;
    data.candidates = result.candidates;
    data.selectionKeys = result.selectionKeys;
    data.highlightedIndex = result.highlightedCandidateIndex;
    data.currentPage = result.currentPage;
    data.pageCount = result.pageCount;
    data.horizontal = result.candidateHorizontal;
    data.inControl = result.candidateInControl;
    if (m_runtime) {
        auto appearance = m_runtime->appearanceSettings();
        data.fontSizePt = appearance.candidateFontSize;
        data.themeMode = appearance.themeMode;
        data.highlightColor = appearance.highlightColor;
        data.backgroundColor = appearance.backgroundColor;
        data.textColor = appearance.textColor;
    }
    m_lastCandidateWindowData = data;

    // Negotiate UIElement visibility with TSF host (supports fullscreen UILess games).
    ensureUIElementCreated();
    if (m_uiElement) {
        ITfDocumentMgr* docMgr = nullptr;
        if (m_threadMgr) {
            m_threadMgr->GetFocus(&docMgr);
        }
        m_uiElement->setDocumentMgr(docMgr);
        if (docMgr) {
            docMgr->Release();
        }
        m_uiElement->updateCandidates(
            result.allCandidates,
            static_cast<UINT>(result.currentPage),
            static_cast<UINT>(result.candidatesPerPage),
            static_cast<UINT>(result.highlightedCandidateIndex));

        if (!m_candidateSessionActive) {
            m_candidateSessionActive = true;
            m_hostWantsUiElementWindow = true;
            m_uiElement->setShownState(true);
            if (m_threadMgr) {
                ITfUIElementMgr* uiMgr = nullptr;
                if (SUCCEEDED(m_threadMgr->QueryInterface(IID_ITfUIElementMgr, reinterpret_cast<void**>(&uiMgr))) && uiMgr) {
                    BOOL showWindow = TRUE;
                    if (SUCCEEDED(uiMgr->BeginUIElement(static_cast<ITfUIElement*>(m_uiElement), &showWindow, &m_uiElementId))) {
                        m_uiElementActive = true;
                        BOOL elemShown = TRUE;
                        m_uiElement->IsShown(&elemShown);
                        m_hostWantsUiElementWindow = (showWindow != FALSE) && (elemShown != FALSE);
                    }
                    uiMgr->Release();
                }
            }
            const bool showOwnPopupInit = shouldShowOwnCandidatePopup();
            m_uiElement->setShownState(showOwnPopupInit);
        } else if (m_uiElementActive && m_threadMgr) {
            ITfUIElementMgr* uiMgr = nullptr;
            if (SUCCEEDED(m_threadMgr->QueryInterface(IID_ITfUIElementMgr, reinterpret_cast<void**>(&uiMgr))) && uiMgr) {
                uiMgr->UpdateUIElement(m_uiElementId);
                uiMgr->Release();
            }
        }
    }

    const bool showOwnPopup = shouldShowOwnCandidatePopup();
    if (m_uiElement) {
        m_uiElement->setShownState(showOwnPopup);
    }
    if (showOwnPopup && ensureCandidateWindow()) {
        m_candidateWindow.updateAndShow(m_lastCandidateWindowData, effectiveAnchor);
    } else {
        m_candidateWindow.hide();
    }
}

void KeyKeyTextService::toggleSymbolWindow(const RECT* explicitAnchor, bool activateKeyboardNav) {
    if (!isSymbolPickerAvailable()) {
        return;
    }
    if (m_symbolWindow.isVisible()) {
        m_symbolWindow.hide();
        m_symbolWindowWanted = false;
        m_symbolKeyboardNavActive = false;
        syncFloatingBar(false, false);
        return;
    }
    if (m_runtime && !(m_session && (m_session->isComposing() || m_session->isCandidateVisible()))) {
        m_runtime->checkAndReloadConfigIfNeeded(false);
        syncDynamicPreservedKeys();
    }
    RECT anchor = fallbackCaretRect();
    if (explicitAnchor) {
        anchor = *explicitAnchor;
    } else if (m_floatingBarWindow.hwnd() && m_floatingBarWindow.isVisible()) {
        RECT barRc = {};
        if (GetWindowRect(m_floatingBarWindow.hwnd(), &barRc)) {
            anchor = barRc;
        }
    }
    if (!ensureSymbolWindow()) {
        return;
    }
    auto app = m_runtime->appearanceSettings();
    m_symbolWindowWanted = true;
    m_symbolKeyboardNavActive = activateKeyboardNav;
    m_symbolWindow.show(m_runtime->symbolCategories(), anchor, app.themeMode, app.uiLanguage, app.lastSymbolTablePage);
    syncFloatingBar(false, false);
}

void KeyKeyTextService::togglePunctuationKeyboard(const RECT& caretRect) {
    if (!isPunctuationKeyboardAvailable()) {
        return;
    }
    if (m_punctuationKeyboardWindow.isVisible()) {
        m_punctuationKeyboardWindow.hide();
        return;
    }
    if (!ensurePunctuationKeyboardWindow()) {
        return;
    }
    auto app = m_runtime->appearanceSettings();
    m_punctuationKeyboardWindow.show(caretRect, app.keyboardFollowCursor, app.themeMode, app.uiLanguage);
}

void KeyKeyTextService::endUIElementIfNeeded() {
    if (m_uiElementActive && m_threadMgr && m_uiElementId != TF_INVALID_UIELEMENTID) {
        ITfUIElementMgr* uiMgr = nullptr;
        if (SUCCEEDED(m_threadMgr->QueryInterface(IID_ITfUIElementMgr, reinterpret_cast<void**>(&uiMgr))) && uiMgr) {
            uiMgr->EndUIElement(m_uiElementId);
            uiMgr->Release();
        }
    }
    m_uiElementActive = false;
    m_candidateSessionActive = false;
    m_uiElementId = TF_INVALID_UIELEMENTID;
    m_hostWantsUiElementWindow = true;
    m_lastCandidateWindowData = {};
    if (m_uiElement) {
        m_uiElement->setShownState(false);
    }
}

// ---------------------------------------------------------------------------
// ITfDisplayAttributeProvider
// ---------------------------------------------------------------------------

STDMETHODIMP KeyKeyTextService::EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo** ppEnum) {
    if (!ppEnum) {
        return E_INVALIDARG;
    }
    *ppEnum = new (std::nothrow) KeyKeyEnumDisplayAttributeInfo();
    return (*ppEnum != nullptr) ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP KeyKeyTextService::GetDisplayAttributeInfo(REFGUID guid, ITfDisplayAttributeInfo** ppInfo) {
    if (!ppInfo) {
        return E_INVALIDARG;
    }
    *ppInfo = nullptr;
    if (IsEqualGUID(guid, GUID_KeyKeyDisplayAttrInput)) {
        *ppInfo = new (std::nothrow) KeyKeyDisplayAttributeInfo(
            GUID_KeyKeyDisplayAttrInput,
            L"KeyKey Composing Input",
            KeyKeyDisplayAttributeInfo::InputDefaultAttribute());
        return (*ppInfo != nullptr) ? S_OK : E_OUTOFMEMORY;
    }
    if (IsEqualGUID(guid, GUID_KeyKeyDisplayAttrTarget)) {
        *ppInfo = new (std::nothrow) KeyKeyDisplayAttributeInfo(
            GUID_KeyKeyDisplayAttrTarget,
            L"KeyKey Active Target Clause",
            KeyKeyDisplayAttributeInfo::TargetDefaultAttribute());
        return (*ppInfo != nullptr) ? S_OK : E_OUTOFMEMORY;
    }
    return E_INVALIDARG;
}

// ---------------------------------------------------------------------------
// ITfFnConfigure
// ---------------------------------------------------------------------------

STDMETHODIMP KeyKeyTextService::GetDisplayName(BSTR* pbstrName) {
    if (!pbstrName) {
        return E_INVALIDARG;
    }
    std::string lang = uiLanguage();
    const wchar_t* displayName = L"KeyKey \u504F\u597D\u8A2D\u5B9A";
    if (KeyKeyEngineRuntime::IsEnglishUiLocaleTag(lang)) {
        displayName = L"KeyKey Preferences";
    } else if (KeyKeyEngineRuntime::IsSimplifiedChineseUiLocaleTag(lang)) {
        displayName = L"KeyKey \u504F\u597D\u8BBE\u7F6E";
    }
    *pbstrName = SysAllocString(displayName);
    return *pbstrName ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP KeyKeyTextService::Show(HWND /*hwndParent*/, LANGID /*langid*/, REFGUID /*rguidProfile*/) {
    return launchPreferencesApp(L"");
}

// ---------------------------------------------------------------------------
// LangBar Helpers
// ---------------------------------------------------------------------------

std::wstring KeyKeyTextService::currentModeBadgeGlyph() const {
    if (m_session && m_session->isAlphanumericMode()) {
        return L"\u82F1";
    }
    if (!m_runtime) {
        return L"\u7CB5";
    }
    std::string im = m_runtime->primaryInputMethod();
    if (im == "SmartCantonese") {
        return L"\u7CB5";
    }
    if (im.find("simplex") != std::string::npos) {
        return L"\u901F";
    }
    if (im.find("stroke5") != std::string::npos) {
        return L"\u7B46";
    }
    if (im.find("cj") != std::string::npos) {
        return L"\u5009";
    }
    if (im.find("Mandarin") != std::string::npos) {
        return L"\u6CE8";
    }
    std::wstring locName = m_runtime->primaryInputMethodLocalizedName();
    for (wchar_t ch : locName) {
        if ((ch >= 0x3400 && ch <= 0x9FFF) || (ch >= 0xF900 && ch <= 0xFAFF)) {
            return std::wstring(1, ch);
        }
    }
    return L"\u4E2D";
}

std::wstring KeyKeyTextService::currentModeTooltip() const {
    std::wstring name = m_runtime ? m_runtime->primaryInputMethodLocalizedName() : L"KeyKey";
    if (m_session && m_session->isAlphanumericMode()) {
        std::string lang = uiLanguage();
        if (KeyKeyEngineRuntime::IsEnglishUiLocaleTag(lang)) {
            return L"KeyKey - English Mode";
        }
        return L"KeyKey - \u82F1\u6587\u6A21\u5F0F";
    }
    return L"KeyKey - " + name;
}

std::vector<KeyKeyInputMethodInfo> KeyKeyTextService::availableInputMethods() const {
    if (m_runtime && !(m_session && (m_session->isComposing() || m_session->isCandidateVisible()))) {
        m_runtime->checkAndReloadConfigIfNeeded(false);
    }
    return m_runtime ? m_runtime->availableInputMethods() : std::vector<KeyKeyInputMethodInfo>{};
}

std::string KeyKeyTextService::primaryInputMethod() const {
    return m_runtime ? m_runtime->primaryInputMethod() : "";
}

std::string KeyKeyTextService::uiLanguage() const {
    return m_runtime ? m_runtime->appearanceSettings().uiLanguage : "zh-HK";
}

std::string KeyKeyTextService::chineseConverterToggleKey() const {
    if (!m_runtime) {
        return "s";
    }
    return m_runtime->appearanceSettings().chineseConverterToggleKey;
}

bool KeyKeyTextService::isAlphanumericMode() const {
    return m_session && m_session->isAlphanumericMode();
}

bool KeyKeyTextService::isFullWidthMode() const {
    return m_session && m_session->isFullWidthMode();
}

bool KeyKeyTextService::isSimplifiedChineseEnabled() const {
    return m_runtime && m_runtime->isSimplifiedChineseEnabled();
}

bool KeyKeyTextService::isSymbolPickerAvailable() const {
    return !IsSecureMode(m_activateFlags) &&
           !IsNonImmersiveGameUiLessMode(m_activateFlags) &&
           m_runtime != nullptr &&
           m_threadMgr != nullptr &&
           (!m_symbolWindow.hwnd() || IsWindow(m_symbolWindow.hwnd()) != FALSE);
}

bool KeyKeyTextService::isPunctuationKeyboardAvailable() const {
    return !IsSecureMode(m_activateFlags) &&
           !IsNonImmersiveGameUiLessMode(m_activateFlags) &&
           m_runtime != nullptr &&
           m_threadMgr != nullptr &&
           (!m_punctuationKeyboardWindow.hwnd() || IsWindow(m_punctuationKeyboardWindow.hwnd()) != FALSE);
}

bool KeyKeyTextService::isCapsLockAlphanumericMode() const {
    return m_runtime && m_runtime->appearanceSettings().capsLockAlphanumeric;
}

bool KeyKeyTextService::isFloatingBarEnabled() const {
    if (IsSecureMode(m_activateFlags) || IsNonImmersiveGameUiLessMode(m_activateFlags)) {
        return false;
    }
    return !m_runtime || m_runtime->appearanceSettings().showFloatingBar;
}

bool KeyKeyTextService::isFloatingBarMiniMode() const {
    return m_runtime && m_runtime->appearanceSettings().floatingBarMiniMode;
}

FloatingBarState KeyKeyTextService::buildFloatingBarState() const {
    FloatingBarState st;
    st.imDisplayName = m_runtime ? m_runtime->primaryInputMethodLocalizedName() : L"KeyKey";
    st.badgeGlyph = currentModeBadgeGlyph();
    st.isAlphanumeric = isAlphanumericMode();
    st.isFullWidth = isFullWidthMode();
    st.isSimplified = isSimplifiedChineseEnabled();
    st.symbolAvailable = isSymbolPickerAvailable();
    st.symbolWindowOpen = m_symbolWindow.isVisible();
    st.hideChiEngButton = isCapsLockAlphanumericMode();
    if (m_runtime) {
        auto app = m_runtime->appearanceSettings();
        st.transparentStatusBar = app.transparentStatusBar;
        st.miniMode = app.floatingBarMiniMode;
        st.autoHide = app.floatingBarAutoHide;
        st.themeMode = app.themeMode;
        st.uiLanguage = app.uiLanguage;
    }
    return st;
}

void KeyKeyTextService::syncFloatingBar(bool allowShow, bool deferredForWinSpace) {
    if (IsSecureMode(m_activateFlags) || IsNonImmersiveGameUiLessMode(m_activateFlags)) {
        m_floatingBarWindow.hide();
        return;
    }
    if (!isFloatingBarEnabled()) {
        m_floatingBarWindow.hide();
        return;
    }
    const bool wasVisible = m_floatingBarWindow.isVisible();
    if (!wasVisible && !allowShow) {
        return;
    }
    if (!ensureFloatingBarWindow()) {
        return;
    }
    auto app = m_runtime ? m_runtime->appearanceSettings() : KeyKeyAppearanceSettings{};
    FloatingBarState st = buildFloatingBarState();
    if (m_floatingBarWindow.isFadedOut()) {
        // Auto-hidden: stay hidden while typing; updateState() reveals it on a mode/IM change.
        m_floatingBarWindow.updateState(st, app.floatingBarPosX, app.floatingBarPosY);
        return;
    }
    if (m_floatingBarWindow.isVisible()) {
        m_floatingBarWindow.updateState(st, app.floatingBarPosX, app.floatingBarPosY);
    } else if (wasVisible) {
        // Re-show immediately when owner/band rebind recreated the floating bar HWND while visible.
        m_floatingBarWindow.show(st, app.floatingBarPosX, app.floatingBarPosY);
    } else if (allowShow) {
        if (deferredForWinSpace) {
            m_floatingBarWindow.scheduleShowWhenForeground(st, app.floatingBarPosX, app.floatingBarPosY);
        } else {
            m_floatingBarWindow.show(st, app.floatingBarPosX, app.floatingBarPosY);
        }
    }
}

void KeyKeyTextService::persistLoaderPlistKey(const std::string& key, const std::string& value) {
    if (!m_runtime) {
        return;
    }
    std::wstring plistPath = m_runtime->userDirectory() + L"\\com.keykeywin.KeyKey.plist";
    KeyKeyPlistWriter writer(KeyKeyEngineRuntime::WideToUtf8(plistPath), true);
    writer.setString(key, value);
    if (writer.write()) {
        KeyKeyEngineRuntime::SignalConfigReloadForUserDir(m_runtime->userDirectory());
        m_runtime->checkAndReloadConfigIfNeeded(true);
    }
}

void KeyKeyTextService::persistFloatingBarPosition(int x, int y) {
    if (!m_runtime) {
        return;
    }
    std::wstring plistPath = m_runtime->userDirectory() + L"\\com.keykeywin.KeyKey.plist";
    KeyKeyPlistWriter writer(KeyKeyEngineRuntime::WideToUtf8(plistPath), true);
    writer.setString("FloatingBarPosX", std::to_string(x));
    writer.setString("FloatingBarPosY", std::to_string(y));
    if (writer.write()) {
        KeyKeyEngineRuntime::SignalConfigReloadForUserDir(m_runtime->userDirectory());
        m_runtime->checkAndReloadConfigIfNeeded(true);
    }
}

void KeyKeyTextService::toggleFloatingBarVisibilityFromUi() {
    const bool nextShow = !isFloatingBarEnabled();
    persistLoaderPlistKey("ShouldShowFloatingBar", nextShow ? "true" : "false");
    if (nextShow) {
        syncFloatingBar(true, false);
    } else {
        m_floatingBarWindow.hide();
    }
    if (m_langBarButton) {
        m_langBarButton->notifyUpdate();
    }
}

void KeyKeyTextService::toggleFloatingBarMiniModeFromUi() {
    const bool nextMini = !isFloatingBarMiniMode();
    persistLoaderPlistKey("FloatingBarMiniMode", nextMini ? "true" : "false");
    syncFloatingBar(false, false);
}

void KeyKeyTextService::showPopupMenuFromFloatingBar(HMENU hMenu, POINT screenAnchor, bool openAbove) {
    if (!hMenu) {
        return;
    }
    if (!m_langBarButton || isSecureMode()) {
        DestroyMenu(hMenu);
        return;
    }
    struct PopupGuard {
        FloatingBarWindow& bar;
        KeyKeyTextService* svc;
        PopupGuard(FloatingBarWindow& b, KeyKeyTextService* s) : bar(b), svc(s) {
            bar.setInPopupMenu(true);
            svc->AddRef();
        }
        ~PopupGuard() {
            bar.setInPopupMenu(false);
            svc->Release();
        }
    } guard(m_floatingBarWindow, this);

    HWND prevFg = GetForegroundWindow();
    HINSTANCE hInst = g_hInstance ? g_hInstance : GetModuleHandleW(nullptr);
    HWND menuOwner = m_floatingBarWindow.hwnd() ? m_floatingBarWindow.hwnd() : resolveActiveOwnerHwnd();
    HWND menuHwnd = CreateOwnedTopmostPopupWindow(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        L"STATIC",
        L"",
        WS_POPUP,
        screenAnchor.x, screenAnchor.y, 1, 1,
        menuOwner, hInst, nullptr);
    UINT cmd = 0;
    if (menuHwnd) {
        SetForegroundWindow(menuHwnd);
        UINT flags = (openAbove ? TPM_BOTTOMALIGN : TPM_TOPALIGN) |
                     TPM_LEFTALIGN | TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY;
        cmd = static_cast<UINT>(TrackPopupMenuEx(
            hMenu, flags, screenAnchor.x, screenAnchor.y, menuHwnd, nullptr));
        PostMessageW(menuHwnd, WM_NULL, 0, 0);
        DestroyWindow(menuHwnd);
    }
    DestroyMenu(hMenu);

    if (prevFg && IsWindow(prevFg) &&
        (cmd == 0 || !KeyKeyLangBarButton::IsPreferencesLaunchMenuId(cmd))) {
        SetForegroundWindow(prevFg);
    }
    if (cmd != 0 && m_langBarButton) {
        m_langBarButton->executeMenuCommand(cmd);
    }
}

UINT KeyKeyTextService::showPopupMenuFromSymbolWindow(HMENU hMenu, POINT screenAnchor) {
    if (!hMenu) {
        return 0;
    }
    if (isSecureMode() || !m_threadMgr) {
        DestroyMenu(hMenu);
        return 0;
    }
    struct SymbolMenuGuard {
        SymbolWindow& sym;
        FloatingBarWindow& bar;
        KeyKeyTextService* svc;
        SymbolMenuGuard(SymbolWindow& sw, FloatingBarWindow& fb, KeyKeyTextService* s)
            : sym(sw), bar(fb), svc(s) {
            sym.setInDropdownMenu(true);
            bar.setInPopupMenu(true);
            svc->AddRef();
        }
        ~SymbolMenuGuard() {
            sym.setInDropdownMenu(false);
            bar.setInPopupMenu(false);
            svc->Release();
        }
    } guard(m_symbolWindow, m_floatingBarWindow, this);

    HWND prevFg = GetForegroundWindow();
    HINSTANCE hInst = g_hInstance ? g_hInstance : GetModuleHandleW(nullptr);
    HWND menuOwner = m_symbolWindow.hwnd() ? m_symbolWindow.hwnd() : resolveActiveOwnerHwnd();
    HWND menuHwnd = CreateOwnedTopmostPopupWindow(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        L"STATIC",
        L"",
        WS_POPUP,
        screenAnchor.x, screenAnchor.y, 1, 1,
        menuOwner, hInst, nullptr);
    UINT cmd = 0;
    if (menuHwnd) {
        SetForegroundWindow(menuHwnd);
        cmd = static_cast<UINT>(TrackPopupMenuEx(
            hMenu,
            TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTBUTTON,
            screenAnchor.x, screenAnchor.y, menuHwnd, nullptr));
        PostMessageW(menuHwnd, WM_NULL, 0, 0);
        DestroyWindow(menuHwnd);
    }
    DestroyMenu(hMenu);

    if (prevFg && IsWindow(prevFg)) {
        SetForegroundWindow(prevFg);
    }
    return (m_threadMgr && m_isProfileActive) ? cmd : 0;
}

void KeyKeyTextService::toggleAlphanumericFromLangBar() {
    if (!m_session) return;
    ITfContext* ctx = getFocusedContext();
    KeyKeyStepResult res = m_session->toggleAlphanumericModeWithToast();
    applyStepResult(ctx, res);
    if (ctx) ctx->Release();
    syncFloatingBar(false, false);
}

void KeyKeyTextService::toggleFullWidthFromLangBar() {
    if (!m_session) return;
    ITfContext* ctx = getFocusedContext();
    KeyKeyStepResult res = m_session->toggleFullWidthModeWithToast();
    applyStepResult(ctx, res);
    if (ctx) ctx->Release();
    syncFloatingBar(false, false);
}

void KeyKeyTextService::toggleSimplifiedFromLangBar() {
    if (!m_session) return;
    ITfContext* ctx = getFocusedContext();
    KeyKeyStepResult res = m_session->toggleSimplifiedChineseWithToast();
    applyStepResult(ctx, res);
    if (ctx) ctx->Release();
    syncFloatingBar(false, false);
}

void KeyKeyTextService::selectInputMethodFromLangBar(const std::string& identifier) {
    if (!m_runtime || !m_session) return;
    ITfContext* ctx = getFocusedContext();
    KeyKeyStepResult res = m_session->selectInputMethodWithToast(identifier);
    applyStepResult(ctx, res, true);
    if (ctx) ctx->Release();
    syncFloatingBar(false, false);
}

void KeyKeyTextService::openSymbolPopupFromLangBar() {
    toggleSymbolWindow(nullptr);
}

void KeyKeyTextService::openPunctuationKeyboardFromLangBar() {
    togglePunctuationKeyboard(m_hasValidCaretRect ? m_lastCaretRect : fallbackCaretRect());
}

HRESULT KeyKeyTextService::launchPreferencesApp(const std::wstring& arguments) {
    if (IsSecureMode(m_activateFlags)) {
        return E_ACCESSDENIED;
    }
    std::wstring exePath = GetSiblingExePath(g_hInstance, L"KeyKeyPreferences.exe");
    std::wstring exeDir;
    size_t slashPos = exePath.find_last_of(L"\\/");
    if (slashPos != std::wstring::npos && slashPos > 0) {
        exeDir = (slashPos == 2 && exePath[1] == L':')
            ? exePath.substr(0, 3)
            : exePath.substr(0, slashPos);
    }
    SetLastError(ERROR_SUCCESS);
    HINSTANCE hInst = ShellExecuteW(nullptr, L"open", exePath.c_str(),
                                    arguments.empty() ? nullptr : arguments.c_str(),
                                    exeDir.empty() ? nullptr : exeDir.c_str(),
                                    SW_SHOWNORMAL);
    return ShellExecuteStatusToHresult(reinterpret_cast<INT_PTR>(hInst), GetLastError());
}

} // namespace KeyKeyWin
