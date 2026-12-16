//
// KeyKeyTsfTests.cpp
// Automated verification of KeyKeyTSF DLL COM exports, TSF interfaces, DisplayAttributeProvider,
// Virtual-Key routing (Shift tap, CapsLock, idle Space/Tab pass-through, Ctrl+\), UI windows,
// DPI clamping, and taskbar badge icon rendering.
//

#include "../WindowsModern/Core/KeyKeyEngine.h"
#include "../WindowsModern/TSF/ComServer.h"
#include "../WindowsModern/TSF/DisplayAttribute.h"
#include "../WindowsModern/TSF/EditSession.h"
#include "../WindowsModern/TSF/Guids.h"
#include "../WindowsModern/TSF/TextService.h"
#include "../WindowsModern/TSF/CandidateWindow.h"
#include "../WindowsModern/TSF/FloatingBarWindow.h"
#include "../WindowsModern/TSF/InputBufferWindow.h"
#include "../WindowsModern/TSF/NotifyWindow.h"
#include "../WindowsModern/TSF/PunctuationKeyboardWindow.h"
#include "../WindowsModern/TSF/SymbolWindow.h"
#include "../WindowsModern/TSF/LangBarButton.h"
#include "../WindowsModern/TSF/UIElement.h"
#include "../WindowsModern/TSF/ThemeHelper.h"

#include <msctf.h>
#include <ctffunc.h>
#include <inputscope.h>
#include <olectl.h>
#include <wincodec.h>

#include <algorithm>
#include <chrono>
#include <climits>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <new>
#include <set>
#include <string>
#include <vector>

using namespace KeyKeyWin;

namespace {

int g_failures = 0;

void Expect(bool cond, const std::string& label) {
    if (!cond) {
        std::cerr << "[FAIL] " << label << std::endl;
        ++g_failures;
    } else {
        std::cout << "[PASS] " << label << std::endl;
    }
}

using DllGetClassObjectFn = HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, LPVOID*);
using DllCanUnloadNowFn = HRESULT(STDAPICALLTYPE*)();

struct RecordedAttrSpan {
    LONG start;
    LONG end;
    LONG atom;
};

class MockTfRange final : public ITfRange {
public:
    MockTfRange(LONG start, LONG end) : m_start(start), m_end(end) {}

    LONG start() const { return m_start; }
    LONG end() const { return m_end; }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfRange)) {
            *ppv = static_cast<ITfRange*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    STDMETHODIMP_(ULONG) Release() override {
        LONG c = InterlockedDecrement(&m_ref);
        if (c == 0) delete this;
        return static_cast<ULONG>(c);
    }

    STDMETHODIMP GetText(TfEditCookie, DWORD, WCHAR*, ULONG, ULONG* pcch) override {
        if (pcch) *pcch = 0;
        return S_OK;
    }
    STDMETHODIMP SetText(TfEditCookie, DWORD, const WCHAR*, LONG) override { return S_OK; }
    STDMETHODIMP GetFormattedText(TfEditCookie, IDataObject**) override { return E_NOTIMPL; }
    STDMETHODIMP GetEmbedded(TfEditCookie, REFGUID, REFIID, IUnknown**) override { return E_NOTIMPL; }
    STDMETHODIMP InsertEmbedded(TfEditCookie, DWORD, IDataObject*) override { return E_NOTIMPL; }

    STDMETHODIMP ShiftStart(TfEditCookie, LONG cchReq, LONG* pcch, const TF_HALTCOND* pHalt) override {
        LONG target = m_start + cchReq;
        if (pHalt && pHalt->pHaltRange) {
            auto* hr = static_cast<MockTfRange*>(pHalt->pHaltRange);
            LONG limit = (pHalt->aHaltPos == TF_ANCHOR_END) ? hr->m_end : hr->m_start;
            if (cchReq > 0 && target > limit) target = limit;
            if (cchReq < 0 && target < limit) target = limit;
        }
        LONG delta = target - m_start;
        m_start = target;
        if (m_start > m_end) m_end = m_start; // Real TSF ShiftStart drags end forward
        if (pcch) *pcch = delta;
        return S_OK;
    }

    STDMETHODIMP ShiftEnd(TfEditCookie, LONG cchReq, LONG* pcch, const TF_HALTCOND* pHalt) override {
        LONG target = m_end + cchReq;
        if (pHalt && pHalt->pHaltRange) {
            auto* hr = static_cast<MockTfRange*>(pHalt->pHaltRange);
            LONG limit = (pHalt->aHaltPos == TF_ANCHOR_END) ? hr->m_end : hr->m_start;
            if (cchReq > 0 && target > limit) target = limit;
            if (cchReq < 0 && target < limit) target = limit;
        }
        LONG delta = target - m_end;
        m_end = target;
        if (m_end < m_start) m_start = m_end;
        if (pcch) *pcch = delta;
        return S_OK;
    }

    STDMETHODIMP ShiftStartToRange(TfEditCookie, ITfRange*, TfAnchor) override { return E_NOTIMPL; }
    STDMETHODIMP ShiftEndToRange(TfEditCookie, ITfRange*, TfAnchor) override { return E_NOTIMPL; }
    STDMETHODIMP ShiftStartRegion(TfEditCookie, TfShiftDir, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP ShiftEndRegion(TfEditCookie, TfShiftDir, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP IsEmpty(TfEditCookie, BOOL* pfEmpty) override {
        if (pfEmpty) *pfEmpty = (m_start == m_end);
        return S_OK;
    }
    STDMETHODIMP Collapse(TfEditCookie, TfAnchor aPos) override {
        if (aPos == TF_ANCHOR_START) m_end = m_start;
        else m_start = m_end;
        return S_OK;
    }
    STDMETHODIMP IsEqualStart(TfEditCookie, ITfRange*, TfAnchor, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP IsEqualEnd(TfEditCookie, ITfRange*, TfAnchor, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP CompareStart(TfEditCookie, ITfRange*, TfAnchor, LONG*) override { return E_NOTIMPL; }
    STDMETHODIMP CompareEnd(TfEditCookie, ITfRange*, TfAnchor, LONG*) override { return E_NOTIMPL; }
    STDMETHODIMP AdjustForInsert(TfEditCookie, ULONG, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP GetGravity(TfGravity*, TfGravity*) override { return E_NOTIMPL; }
    STDMETHODIMP SetGravity(TfEditCookie, TfGravity, TfGravity) override { return E_NOTIMPL; }
    STDMETHODIMP Clone(ITfRange** ppClone) override {
        if (!ppClone) return E_INVALIDARG;
        *ppClone = new MockTfRange(m_start, m_end);
        return S_OK;
    }
    STDMETHODIMP GetContext(ITfContext**) override { return E_NOTIMPL; }

private:
    volatile LONG m_ref = 1;
    LONG m_start;
    LONG m_end;
};

class MockTfProperty final : public ITfProperty {
public:
    std::vector<RecordedAttrSpan> recorded;

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfReadOnlyProperty) || IsEqualIID(riid, IID_ITfProperty)) {
            *ppv = static_cast<ITfProperty*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    STDMETHODIMP_(ULONG) Release() override { return static_cast<ULONG>(InterlockedDecrement(&m_ref)); }
    LONG refCount() const { return m_ref; }

    STDMETHODIMP GetType(GUID*) override { return E_NOTIMPL; }
    STDMETHODIMP EnumRanges(TfEditCookie, IEnumTfRanges**, ITfRange*) override { return E_NOTIMPL; }
    STDMETHODIMP GetValue(TfEditCookie, ITfRange*, VARIANT*) override { return E_NOTIMPL; }
    STDMETHODIMP GetContext(ITfContext**) override { return E_NOTIMPL; }
    STDMETHODIMP FindRange(TfEditCookie, ITfRange*, ITfRange**, TfAnchor) override { return E_NOTIMPL; }
    STDMETHODIMP SetValueStore(TfEditCookie, ITfRange*, ITfPropertyStore*) override { return E_NOTIMPL; }
    STDMETHODIMP SetValue(TfEditCookie, ITfRange* pRange, const VARIANT* pvarValue) override {
        if (pRange && pvarValue && pvarValue->vt == VT_I4) {
            auto* r = static_cast<MockTfRange*>(pRange);
            recorded.push_back({r->start(), r->end(), pvarValue->lVal});
        }
        return S_OK;
    }
    STDMETHODIMP Clear(TfEditCookie, ITfRange*) override { return S_OK; }

private:
    volatile LONG m_ref = 1;
};

class MockTfContext final : public ITfContext {
public:
    explicit MockTfContext(MockTfProperty* prop) : m_prop(prop) {}

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfContext)) {
            *ppv = static_cast<ITfContext*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    STDMETHODIMP_(ULONG) Release() override { return static_cast<ULONG>(InterlockedDecrement(&m_ref)); }
    LONG refCount() const { return m_ref; }

    STDMETHODIMP RequestEditSession(TfClientId, ITfEditSession*, DWORD, HRESULT*) override { return E_NOTIMPL; }
    STDMETHODIMP InWriteSession(TfClientId, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP GetSelection(TfEditCookie, ULONG, ULONG, TF_SELECTION*, ULONG*) override { return E_NOTIMPL; }
    STDMETHODIMP SetSelection(TfEditCookie, ULONG, const TF_SELECTION*) override { return E_NOTIMPL; }
    STDMETHODIMP GetStart(TfEditCookie, ITfRange**) override { return E_NOTIMPL; }
    STDMETHODIMP GetEnd(TfEditCookie, ITfRange**) override { return E_NOTIMPL; }
    STDMETHODIMP GetActiveView(ITfContextView**) override { return E_NOTIMPL; }
    STDMETHODIMP EnumViews(IEnumTfContextViews**) override { return E_NOTIMPL; }
    STDMETHODIMP GetStatus(TF_STATUS*) override { return E_NOTIMPL; }
    STDMETHODIMP GetProperty(REFGUID guidProp, ITfProperty** ppProp) override {
        if (!ppProp) return E_INVALIDARG;
        if (IsEqualGUID(guidProp, GUID_PROP_ATTRIBUTE) && m_prop) {
            *ppProp = m_prop;
            m_prop->AddRef();
            return S_OK;
        }
        *ppProp = nullptr;
        return E_FAIL;
    }
    STDMETHODIMP GetAppProperty(REFGUID, ITfReadOnlyProperty**) override { return E_NOTIMPL; }
    STDMETHODIMP TrackProperties(const GUID**, ULONG, const GUID**, ULONG, ITfReadOnlyProperty**) override { return E_NOTIMPL; }
    STDMETHODIMP EnumProperties(IEnumTfProperties**) override { return E_NOTIMPL; }
    STDMETHODIMP GetDocumentMgr(ITfDocumentMgr**) override { return E_NOTIMPL; }
    STDMETHODIMP CreateRangeBackup(TfEditCookie, ITfRange*, ITfRangeBackup**) override { return E_NOTIMPL; }

private:
    volatile LONG m_ref = 1;
    MockTfProperty* m_prop;
};

struct EditableDocBackend {
    bool failSetText = false;
    bool failSetSelection = false;
    bool rejectStartCompositionNullOk = false;
    bool blockSyncAndQueueAsync = false;
    bool rejectAllEditSessionsReadOnly = false;
    bool provideActiveView = false;
    bool returnNoLayout = false;
    HWND viewHwnd = nullptr;
    RECT layoutRect = {0, 0, 0, 0};
    LONG lastTextExtStart = -1;
    LONG lastTextExtEnd = -1;
    int getTextExtCount = 0;

    std::wstring currentComposingText;
    std::vector<std::wstring> committedHistory;
    int endCompositionCount = 0;
    int setSelectionCount = 0;
    int setTextCount = 0;
    int readOnlyEditSessionCount = 0;
    std::vector<ITfEditSession*> queuedAsyncSessions;

    ~EditableDocBackend() {
        for (auto* es : queuedAsyncSessions) {
            if (es) es->Release();
        }
        queuedAsyncSessions.clear();
    }

    HRESULT drainOldestAsyncSession(TfEditCookie ec = 1) {
        if (queuedAsyncSessions.empty()) {
            return E_FAIL;
        }
        ITfEditSession* es = queuedAsyncSessions.front();
        queuedAsyncSessions.erase(queuedAsyncSessions.begin());
        HRESULT hr = es->DoEditSession(ec);
        es->Release();
        return hr;
    }
};

class MockEditableRange final : public ITfRange {
public:
    MockEditableRange(EditableDocBackend* backend, LONG start, LONG end, bool isCompositionRange)
        : m_backend(backend), m_start(start), m_end(end), m_isCompositionRange(isCompositionRange) {}

    LONG rangeStart() const { return m_start; }
    LONG rangeEnd() const { return m_end; }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfRange)) {
            *ppv = static_cast<ITfRange*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    STDMETHODIMP_(ULONG) Release() override {
        LONG c = InterlockedDecrement(&m_ref);
        if (c == 0) delete this;
        return static_cast<ULONG>(c);
    }

    STDMETHODIMP GetText(TfEditCookie, DWORD, WCHAR*, ULONG, ULONG* pcch) override {
        if (pcch) *pcch = 0;
        return S_OK;
    }
    STDMETHODIMP SetText(TfEditCookie, DWORD, const WCHAR* pchText, LONG cch) override {
        if (m_backend) {
            ++m_backend->setTextCount;
        }
        if (m_backend && m_backend->failSetText) {
            return E_FAIL;
        }
        std::wstring text = (pchText && cch > 0)
            ? std::wstring(pchText, static_cast<size_t>(cch))
            : (pchText && cch < 0 ? std::wstring(pchText) : std::wstring());
        if (m_backend && m_isCompositionRange) {
            m_backend->currentComposingText = text;
        }
        m_end = m_start + static_cast<LONG>(text.size());
        return S_OK;
    }
    STDMETHODIMP GetFormattedText(TfEditCookie, IDataObject**) override { return E_NOTIMPL; }
    STDMETHODIMP GetEmbedded(TfEditCookie, REFGUID, REFIID, IUnknown**) override { return E_NOTIMPL; }
    STDMETHODIMP InsertEmbedded(TfEditCookie, DWORD, IDataObject*) override { return E_NOTIMPL; }
    STDMETHODIMP ShiftStart(TfEditCookie, LONG cchReq, LONG* pcch, const TF_HALTCOND* pHalt) override {
        LONG target = m_start + cchReq;
        if (pHalt && pHalt->pHaltRange) {
            auto* hr = static_cast<MockEditableRange*>(pHalt->pHaltRange);
            LONG limit = (pHalt->aHaltPos == TF_ANCHOR_END) ? hr->m_end : hr->m_start;
            if (cchReq > 0 && target > limit) target = limit;
            if (cchReq < 0 && target < limit) target = limit;
        }
        LONG delta = target - m_start;
        m_start = target;
        if (m_start > m_end) m_end = m_start;
        if (pcch) *pcch = delta;
        return S_OK;
    }
    STDMETHODIMP ShiftEnd(TfEditCookie, LONG cchReq, LONG* pcch, const TF_HALTCOND* pHalt) override {
        LONG target = m_end + cchReq;
        if (pHalt && pHalt->pHaltRange) {
            auto* hr = static_cast<MockEditableRange*>(pHalt->pHaltRange);
            LONG limit = (pHalt->aHaltPos == TF_ANCHOR_END) ? hr->m_end : hr->m_start;
            if (cchReq > 0 && target > limit) target = limit;
            if (cchReq < 0 && target < limit) target = limit;
        }
        LONG delta = target - m_end;
        m_end = target;
        if (m_end < m_start) m_start = m_end;
        if (pcch) *pcch = delta;
        return S_OK;
    }
    STDMETHODIMP ShiftStartToRange(TfEditCookie, ITfRange*, TfAnchor) override { return E_NOTIMPL; }
    STDMETHODIMP ShiftEndToRange(TfEditCookie, ITfRange*, TfAnchor) override { return E_NOTIMPL; }
    STDMETHODIMP ShiftStartRegion(TfEditCookie, TfShiftDir, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP ShiftEndRegion(TfEditCookie, TfShiftDir, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP IsEmpty(TfEditCookie, BOOL* pfEmpty) override {
        if (pfEmpty) *pfEmpty = (m_start == m_end);
        return S_OK;
    }
    STDMETHODIMP Collapse(TfEditCookie, TfAnchor aPos) override {
        if (aPos == TF_ANCHOR_START) m_end = m_start;
        else m_start = m_end;
        return S_OK;
    }
    STDMETHODIMP IsEqualStart(TfEditCookie, ITfRange*, TfAnchor, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP IsEqualEnd(TfEditCookie, ITfRange*, TfAnchor, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP CompareStart(TfEditCookie, ITfRange*, TfAnchor, LONG*) override { return E_NOTIMPL; }
    STDMETHODIMP CompareEnd(TfEditCookie, ITfRange*, TfAnchor, LONG*) override { return E_NOTIMPL; }
    STDMETHODIMP AdjustForInsert(TfEditCookie, ULONG, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP GetGravity(TfGravity*, TfGravity*) override { return E_NOTIMPL; }
    STDMETHODIMP SetGravity(TfEditCookie, TfGravity, TfGravity) override { return E_NOTIMPL; }
    STDMETHODIMP Clone(ITfRange** ppClone) override {
        if (!ppClone) return E_INVALIDARG;
        *ppClone = new MockEditableRange(m_backend, m_start, m_end, false);
        return S_OK;
    }
    STDMETHODIMP GetContext(ITfContext**) override { return E_NOTIMPL; }

private:
    volatile LONG m_ref = 1;
    EditableDocBackend* m_backend;
    LONG m_start;
    LONG m_end;
    bool m_isCompositionRange;
};

class MockTfComposition final : public ITfComposition {
public:
    explicit MockTfComposition(EditableDocBackend* backend)
        : m_backend(backend), m_range(new MockEditableRange(backend, 0, 0, true)) {}

    ~MockTfComposition() {
        if (m_range) m_range->Release();
    }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfComposition)) {
            *ppv = static_cast<ITfComposition*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    STDMETHODIMP_(ULONG) Release() override {
        LONG c = InterlockedDecrement(&m_ref);
        if (c == 0) delete this;
        return static_cast<ULONG>(c);
    }

    STDMETHODIMP GetRange(ITfRange** ppRange) override {
        if (!ppRange) return E_INVALIDARG;
        *ppRange = m_range;
        m_range->AddRef();
        return S_OK;
    }
    STDMETHODIMP ShiftStart(TfEditCookie, ITfRange*) override { return S_OK; }
    STDMETHODIMP ShiftEnd(TfEditCookie, ITfRange*) override { return S_OK; }
    STDMETHODIMP EndComposition(TfEditCookie) override {
        if (m_backend) {
            if (!m_backend->currentComposingText.empty()) {
                m_backend->committedHistory.push_back(m_backend->currentComposingText);
                m_backend->currentComposingText.clear();
            }
            ++m_backend->endCompositionCount;
        }
        return S_OK;
    }

private:
    volatile LONG m_ref = 1;
    EditableDocBackend* m_backend;
    MockEditableRange* m_range;
};

class MockContextView final : public ITfContextView {
public:
    explicit MockContextView(EditableDocBackend* backend) : m_backend(backend) {}

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfContextView)) {
            *ppv = static_cast<ITfContextView*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    STDMETHODIMP_(ULONG) Release() override {
        LONG c = InterlockedDecrement(&m_ref);
        if (c == 0) delete this;
        return static_cast<ULONG>(c);
    }

    STDMETHODIMP GetRangeFromPoint(TfEditCookie, const POINT*, DWORD, ITfRange**) override { return E_NOTIMPL; }
    STDMETHODIMP GetTextExt(TfEditCookie, ITfRange* pRange, RECT* prc, BOOL* pfClipped) override {
        if (!prc || !pfClipped) return E_INVALIDARG;
        *pfClipped = FALSE;
        if (!m_backend) return E_FAIL;
        ++m_backend->getTextExtCount;
        if (pRange) {
            auto* r = static_cast<MockEditableRange*>(pRange);
            m_backend->lastTextExtStart = r->rangeStart();
            m_backend->lastTextExtEnd = r->rangeEnd();
        }
        if (m_backend->returnNoLayout) {
            *prc = RECT{0, 0, 0, 0};
            return TS_E_NOLAYOUT;
        }
        *prc = m_backend->layoutRect;
        return S_OK;
    }
    STDMETHODIMP GetScreenExt(RECT* prc) override {
        if (!prc) return E_INVALIDARG;
        *prc = RECT{0, 0, 1280, 800};
        return S_OK;
    }
    STDMETHODIMP GetWnd(HWND* phwnd) override {
        if (!phwnd) return E_INVALIDARG;
        *phwnd = m_backend ? m_backend->viewHwnd : nullptr;
        return S_OK;
    }

private:
    volatile LONG m_ref = 1;
    EditableDocBackend* m_backend;
};

class MockTfInputScope final : public ITfInputScope {
public:
    explicit MockTfInputScope(InputScope scope) : m_scope(scope) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, kIID_ITfInputScope)) {
            *ppv = static_cast<ITfInputScope*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    STDMETHODIMP_(ULONG) Release() override {
        LONG c = InterlockedDecrement(&m_ref);
        if (c == 0) delete this;
        return static_cast<ULONG>(c);
    }
    STDMETHODIMP GetInputScopes(InputScope** pprgInputScopes, UINT* pcCount) override {
        if (!pprgInputScopes || !pcCount) return E_INVALIDARG;
        auto* arr = static_cast<InputScope*>(CoTaskMemAlloc(sizeof(InputScope)));
        if (!arr) return E_OUTOFMEMORY;
        arr[0] = m_scope;
        *pprgInputScopes = arr;
        *pcCount = 1;
        return S_OK;
    }
    STDMETHODIMP GetPhrase(BSTR**, UINT*) override { return E_NOTIMPL; }
    STDMETHODIMP GetRegularExpression(BSTR*) override { return E_NOTIMPL; }
    STDMETHODIMP GetSRGS(BSTR*) override { return E_NOTIMPL; }
    STDMETHODIMP GetXML(BSTR*) override { return E_NOTIMPL; }

private:
    volatile LONG m_ref = 1;
    InputScope m_scope;
};

class MockInputScopeProperty final : public ITfProperty {
public:
    InputScope scope = IS_DEFAULT;
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfProperty) ||
            IsEqualIID(riid, IID_ITfReadOnlyProperty)) {
            *ppv = static_cast<ITfProperty*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    STDMETHODIMP_(ULONG) Release() override { return static_cast<ULONG>(InterlockedDecrement(&m_ref)); }
    STDMETHODIMP GetType(GUID* pguid) override {
        if (pguid) *pguid = kGUID_PROP_INPUTSCOPE;
        return S_OK;
    }
    STDMETHODIMP EnumRanges(TfEditCookie, IEnumTfRanges**, ITfRange*) override { return E_NOTIMPL; }
    STDMETHODIMP GetValue(TfEditCookie, ITfRange*, VARIANT* pvarValue) override {
        if (!pvarValue) return E_INVALIDARG;
        VariantInit(pvarValue);
        pvarValue->vt = VT_UNKNOWN;
        pvarValue->punkVal = new MockTfInputScope(scope);
        return S_OK;
    }
    STDMETHODIMP GetContext(ITfContext**) override { return E_NOTIMPL; }
    STDMETHODIMP FindRange(TfEditCookie, ITfRange*, ITfRange**, TfAnchor) override { return E_NOTIMPL; }
    STDMETHODIMP SetValueStore(TfEditCookie, ITfRange*, ITfPropertyStore*) override { return E_NOTIMPL; }
    STDMETHODIMP SetValue(TfEditCookie, ITfRange*, const VARIANT*) override { return E_NOTIMPL; }
    STDMETHODIMP Clear(TfEditCookie, ITfRange*) override { return S_OK; }

private:
    volatile LONG m_ref = 1;
};

class MockIntCompartment final : public ITfCompartment {
public:
    LONG value = 0;
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfCompartment)) {
            *ppv = static_cast<ITfCompartment*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    STDMETHODIMP_(ULONG) Release() override { return static_cast<ULONG>(InterlockedDecrement(&m_ref)); }
    STDMETHODIMP SetValue(TfClientId, const VARIANT* pvarValue) override {
        if (pvarValue && pvarValue->vt == VT_I4) value = pvarValue->lVal;
        return S_OK;
    }
    STDMETHODIMP GetValue(VARIANT* pvarValue) override {
        if (!pvarValue) return E_INVALIDARG;
        VariantInit(pvarValue);
        pvarValue->vt = VT_I4;
        pvarValue->lVal = value;
        return S_OK;
    }

private:
    volatile LONG m_ref = 1;
};

class MockEditableTfContext final
    : public ITfContext
    , public ITfContextComposition
    , public ITfInsertAtSelection
    , public ITfSource
    , public ITfCompartmentMgr {
public:
    EditableDocBackend backend;
    MockTfProperty prop;
    MockInputScopeProperty inputScopeProp;
    MockIntCompartment disabledComp;
    bool exposeInputScope = false;
    bool readOnlyDynamic = false;
    bool emptySelection = false;
    ITfTextLayoutSink* layoutSink = nullptr;
    ITfTextEditSink* textEditSink = nullptr;

    ~MockEditableTfContext() {
        if (layoutSink) {
            layoutSink->Release();
            layoutSink = nullptr;
        }
        if (textEditSink) {
            textEditSink->Release();
            textEditSink = nullptr;
        }
    }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfContext)) {
            *ppv = static_cast<ITfContext*>(this);
        } else if (IsEqualIID(riid, IID_ITfContextComposition)) {
            *ppv = static_cast<ITfContextComposition*>(this);
        } else if (IsEqualIID(riid, IID_ITfInsertAtSelection)) {
            *ppv = static_cast<ITfInsertAtSelection*>(this);
        } else if (IsEqualIID(riid, IID_ITfSource)) {
            *ppv = static_cast<ITfSource*>(this);
        } else if (IsEqualIID(riid, IID_ITfCompartmentMgr)) {
            *ppv = static_cast<ITfCompartmentMgr*>(this);
        } else {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    STDMETHODIMP_(ULONG) Release() override { return static_cast<ULONG>(InterlockedDecrement(&m_ref)); }
    LONG refCount() const { return m_ref; }

    // ITfContext
    TfClientId activeWriteClientId = TF_CLIENTID_NULL;
    STDMETHODIMP RequestEditSession(TfClientId tid, ITfEditSession* pes, DWORD dwFlags, HRESULT* phrSession) override {
        if (!pes || !phrSession) return E_INVALIDARG;
        if ((dwFlags & TF_ES_READWRITE) == TF_ES_READ) {
            ++backend.readOnlyEditSessionCount;
        }
        if (backend.rejectAllEditSessionsReadOnly) {
            *phrSession = TF_E_READONLY;
            return S_OK;
        }
        if ((dwFlags & TF_ES_SYNC) != 0 && backend.blockSyncAndQueueAsync) {
            *phrSession = TF_E_SYNCHRONOUS;
            return S_OK;
        }
        if ((dwFlags & TF_ES_SYNC) == 0 && backend.blockSyncAndQueueAsync) {
            pes->AddRef();
            backend.queuedAsyncSessions.push_back(pes);
            *phrSession = TF_S_ASYNC;
            return S_OK;
        }
        const TfClientId prevWriter = activeWriteClientId;
        if ((dwFlags & TF_ES_READWRITE) == TF_ES_READWRITE) {
            activeWriteClientId = tid;
        }
        *phrSession = pes->DoEditSession(1);
        activeWriteClientId = prevWriter;
        return S_OK;
    }
    STDMETHODIMP InWriteSession(TfClientId tid, BOOL* pfWriteSession) override {
        if (!pfWriteSession) return E_INVALIDARG;
        *pfWriteSession = (activeWriteClientId != TF_CLIENTID_NULL && activeWriteClientId == tid) ? TRUE : FALSE;
        return S_OK;
    }
    STDMETHODIMP GetSelection(TfEditCookie, ULONG, ULONG ulCount, TF_SELECTION* pSelection, ULONG* pcFetched) override {
        if (!pSelection || !pcFetched || ulCount == 0) return E_INVALIDARG;
        if (emptySelection) {
            *pcFetched = 0;
            return S_OK;
        }
        pSelection[0].range = new MockEditableRange(&backend, 0, 0, false);
        pSelection[0].style.ase = TF_AE_NONE;
        pSelection[0].style.fInterimChar = FALSE;
        *pcFetched = 1;
        return S_OK;
    }
    STDMETHODIMP SetSelection(TfEditCookie, ULONG, const TF_SELECTION*) override {
        ++backend.setSelectionCount;
        return backend.failSetSelection ? E_FAIL : S_OK;
    }
    STDMETHODIMP GetStart(TfEditCookie, ITfRange**) override { return E_NOTIMPL; }
    STDMETHODIMP GetEnd(TfEditCookie, ITfRange**) override { return E_NOTIMPL; }
    STDMETHODIMP GetActiveView(ITfContextView** ppView) override {
        if (!ppView) return E_INVALIDARG;
        *ppView = nullptr;
        if (!backend.provideActiveView) {
            return E_NOTIMPL;
        }
        *ppView = new MockContextView(&backend);
        return S_OK;
    }
    STDMETHODIMP EnumViews(IEnumTfContextViews**) override { return E_NOTIMPL; }
    STDMETHODIMP GetStatus(TF_STATUS* pdcs) override {
        if (!pdcs) return E_INVALIDARG;
        ZeroMemory(pdcs, sizeof(*pdcs));
        if (readOnlyDynamic) {
            pdcs->dwDynamicFlags |= TF_SD_READONLY;
        }
        return S_OK;
    }
    STDMETHODIMP GetProperty(REFGUID guidProp, ITfProperty** ppProp) override {
        if (!ppProp) return E_INVALIDARG;
        if (IsEqualGUID(guidProp, GUID_PROP_ATTRIBUTE)) {
            *ppProp = &prop;
            prop.AddRef();
            return S_OK;
        }
        if (exposeInputScope && IsEqualGUID(guidProp, kGUID_PROP_INPUTSCOPE)) {
            *ppProp = &inputScopeProp;
            inputScopeProp.AddRef();
            return S_OK;
        }
        *ppProp = nullptr;
        return E_FAIL;
    }

    // ITfCompartmentMgr
    STDMETHODIMP GetCompartment(REFGUID rguid, ITfCompartment** ppcomp) override {
        if (!ppcomp) return E_INVALIDARG;
        if (IsEqualGUID(rguid, GUID_COMPARTMENT_KEYBOARD_DISABLED)) {
            *ppcomp = &disabledComp;
            disabledComp.AddRef();
            return S_OK;
        }
        *ppcomp = nullptr;
        return E_FAIL;
    }
    STDMETHODIMP ClearCompartment(TfClientId, REFGUID) override { return S_OK; }
    STDMETHODIMP EnumCompartments(IEnumGUID**) override { return E_NOTIMPL; }
    STDMETHODIMP GetAppProperty(REFGUID guidProp, ITfReadOnlyProperty** ppProp) override {
        if (!ppProp) return E_INVALIDARG;
        if (exposeInputScope && IsEqualGUID(guidProp, kGUID_PROP_INPUTSCOPE)) {
            *ppProp = &inputScopeProp;
            inputScopeProp.AddRef();
            return S_OK;
        }
        *ppProp = nullptr;
        return E_FAIL;
    }
    STDMETHODIMP TrackProperties(const GUID**, ULONG, const GUID**, ULONG, ITfReadOnlyProperty**) override { return E_NOTIMPL; }
    STDMETHODIMP EnumProperties(IEnumTfProperties**) override { return E_NOTIMPL; }
    STDMETHODIMP GetDocumentMgr(ITfDocumentMgr**) override { return E_NOTIMPL; }
    STDMETHODIMP CreateRangeBackup(TfEditCookie, ITfRange*, ITfRangeBackup**) override { return E_NOTIMPL; }

    // ITfContextComposition
    STDMETHODIMP StartComposition(TfEditCookie, ITfRange*, ITfCompositionSink*, ITfComposition** ppComposition) override {
        if (!ppComposition) return E_INVALIDARG;
        if (backend.rejectStartCompositionNullOk) {
            *ppComposition = nullptr;
            return S_OK;
        }
        *ppComposition = new MockTfComposition(&backend);
        return S_OK;
    }
    STDMETHODIMP EnumCompositions(IEnumITfCompositionView**) override { return E_NOTIMPL; }
    STDMETHODIMP FindComposition(TfEditCookie, ITfRange*, IEnumITfCompositionView**) override { return E_NOTIMPL; }
    STDMETHODIMP TakeOwnership(TfEditCookie, ITfCompositionView*, ITfCompositionSink*, ITfComposition**) override { return E_NOTIMPL; }

    // ITfInsertAtSelection
    STDMETHODIMP InsertTextAtSelection(TfEditCookie, DWORD dwFlags, const WCHAR* pchText, LONG cch, ITfRange** ppRange) override {
        if ((dwFlags & TF_IAS_QUERYONLY) != 0) {
            if (!ppRange) return E_INVALIDARG;
            *ppRange = new MockEditableRange(&backend, 0, 0, false);
            return S_OK;
        }
        if (backend.failSetText) {
            if (ppRange) *ppRange = nullptr;
            return E_FAIL;
        }
        std::wstring inserted = (pchText && cch > 0) ? std::wstring(pchText, static_cast<size_t>(cch)) : std::wstring();
        backend.committedHistory.push_back(inserted);
        if (ppRange) {
            *ppRange = new MockEditableRange(&backend, 0, static_cast<LONG>(inserted.size()), false);
        }
        return S_OK;
    }
    STDMETHODIMP InsertEmbeddedAtSelection(TfEditCookie, DWORD, IDataObject*, ITfRange**) override { return E_NOTIMPL; }

    // ITfSource
    STDMETHODIMP AdviseSink(REFIID riid, IUnknown* punk, DWORD* pdwCookie) override {
        if (!punk || !pdwCookie) return E_INVALIDARG;
        if (IsEqualIID(riid, IID_ITfTextLayoutSink)) {
            if (layoutSink) {
                layoutSink->Release();
                layoutSink = nullptr;
            }
            HRESULT hr = punk->QueryInterface(IID_ITfTextLayoutSink, reinterpret_cast<void**>(&layoutSink));
            if (SUCCEEDED(hr)) {
                *pdwCookie = 88;
            }
            return hr;
        }
        if (IsEqualIID(riid, IID_ITfTextEditSink)) {
            if (textEditSink) {
                textEditSink->Release();
                textEditSink = nullptr;
            }
            HRESULT hr = punk->QueryInterface(IID_ITfTextEditSink, reinterpret_cast<void**>(&textEditSink));
            if (SUCCEEDED(hr)) {
                *pdwCookie = 89;
            }
            return hr;
        }
        return CONNECT_E_CANNOTCONNECT;
    }
    STDMETHODIMP UnadviseSink(DWORD dwCookie) override {
        if (dwCookie == 88 && layoutSink) {
            layoutSink->Release();
            layoutSink = nullptr;
            return S_OK;
        }
        if (dwCookie == 89 && textEditSink) {
            textEditSink->Release();
            textEditSink = nullptr;
            return S_OK;
        }
        return CONNECT_E_NOCONNECTION;
    }

private:
    volatile LONG m_ref = 1;
};

struct RecordedMenuItem {
    UINT id;
    DWORD flags;
    std::wstring text;
};

class MockTfMenu final : public ITfMenu {
public:
    std::vector<RecordedMenuItem> items;

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfMenu)) {
            *ppv = static_cast<ITfMenu*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    STDMETHODIMP_(ULONG) Release() override { return static_cast<ULONG>(InterlockedDecrement(&m_ref)); }
    LONG refCount() const { return m_ref; }

    STDMETHODIMP AddMenuItem(UINT uId, DWORD dwFlags, HBITMAP, HBITMAP, const WCHAR* pch, ULONG cch, ITfMenu** ppMenu) override {
        if (ppMenu) *ppMenu = nullptr;
        items.push_back({uId, dwFlags, (pch && cch > 0) ? std::wstring(pch, cch) : std::wstring()});
        return S_OK;
    }

private:
    volatile LONG m_ref = 1;
};

class MockThreadMgr final
    : public ITfThreadMgrEx
    , public ITfSource
    , public ITfKeystrokeMgr
    , public ITfLangBarItemMgr
    , public ITfUIElementMgr {
public:
    DWORD activeFlags = 0;
    int threadMgrSinkCount = 0;
    int threadFocusSinkCount = 0;
    int activeProfileSinkCount = 0;
    int keyEventSinkCount = 0;
    ITfThreadFocusSink* threadFocusSink = nullptr;
    std::vector<GUID> preservedKeys;
    std::vector<std::pair<GUID, TF_PRESERVEDKEY>> preservedKeySpecs;
    ITfLangBarItem* activeLangBarItem = nullptr;
    ITfUIElement* activeUIElement = nullptr;
    ITfDocumentMgr* focusedDocMgr = nullptr;
    BOOL initialBeginShow = TRUE;
    int beginUIElementCount = 0;
    int updateUIElementCount = 0;
    int endUIElementCount = 0;

    ~MockThreadMgr() {
        if (threadFocusSink) threadFocusSink->Release();
        if (activeLangBarItem) activeLangBarItem->Release();
        if (activeUIElement) activeUIElement->Release();
    }

    bool hasPreservedKey(REFGUID rguid) const {
        for (const auto& g : preservedKeys) {
            if (IsEqualGUID(g, rguid)) return true;
        }
        return false;
    }

    UINT preservedKeyVk(REFGUID rguid) const {
        for (const auto& kv : preservedKeySpecs) {
            if (IsEqualGUID(kv.first, rguid)) return kv.second.uVKey;
        }
        return 0;
    }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfThreadMgr) || IsEqualIID(riid, IID_ITfThreadMgrEx)) {
            *ppv = static_cast<ITfThreadMgrEx*>(this);
        } else if (IsEqualIID(riid, IID_ITfSource)) {
            *ppv = static_cast<ITfSource*>(this);
        } else if (IsEqualIID(riid, IID_ITfKeystrokeMgr)) {
            *ppv = static_cast<ITfKeystrokeMgr*>(this);
        } else if (IsEqualIID(riid, IID_ITfLangBarItemMgr)) {
            *ppv = static_cast<ITfLangBarItemMgr*>(this);
        } else if (IsEqualIID(riid, IID_ITfUIElementMgr)) {
            *ppv = static_cast<ITfUIElementMgr*>(this);
        } else {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    STDMETHODIMP_(ULONG) Release() override { return static_cast<ULONG>(InterlockedDecrement(&m_ref)); }
    LONG refCount() const { return m_ref; }

    // ITfThreadMgr
    STDMETHODIMP Activate(TfClientId* ptid) override { if (ptid) *ptid = 1; return S_OK; }
    STDMETHODIMP Deactivate() override { return S_OK; }
    STDMETHODIMP CreateDocumentMgr(ITfDocumentMgr**) override { return E_NOTIMPL; }
    STDMETHODIMP EnumDocumentMgrs(IEnumTfDocumentMgrs**) override { return E_NOTIMPL; }
    STDMETHODIMP GetFocus(ITfDocumentMgr** ppdimFocus) override {
        if (!ppdimFocus) return E_INVALIDARG;
        *ppdimFocus = focusedDocMgr;
        if (focusedDocMgr) focusedDocMgr->AddRef();
        return S_OK;
    }
    STDMETHODIMP SetFocus(ITfDocumentMgr*) override { return S_OK; }
    STDMETHODIMP AssociateFocus(HWND, ITfDocumentMgr*, ITfDocumentMgr**) override { return E_NOTIMPL; }
    STDMETHODIMP IsThreadFocus(BOOL* pf) override { if (pf) *pf = TRUE; return S_OK; }
    STDMETHODIMP GetFunctionProvider(REFCLSID, ITfFunctionProvider**) override { return E_NOTIMPL; }
    STDMETHODIMP EnumFunctionProviders(IEnumTfFunctionProviders**) override { return E_NOTIMPL; }
    STDMETHODIMP GetGlobalCompartment(ITfCompartmentMgr**) override { return E_NOTIMPL; }

    // ITfThreadMgrEx
    STDMETHODIMP ActivateEx(TfClientId* ptid, DWORD dwFlags) override {
        if (ptid) *ptid = 1;
        activeFlags = dwFlags;
        return S_OK;
    }
    STDMETHODIMP GetActiveFlags(DWORD* lpdwFlags) override {
        if (!lpdwFlags) return E_INVALIDARG;
        *lpdwFlags = activeFlags;
        return S_OK;
    }

    // ITfSource
    STDMETHODIMP AdviseSink(REFIID riid, IUnknown* punk, DWORD* pdwCookie) override {
        if (!punk || !pdwCookie) return E_INVALIDARG;
        if (IsEqualIID(riid, IID_ITfThreadMgrEventSink)) {
            ++threadMgrSinkCount;
            *pdwCookie = 42;
            return S_OK;
        }
        if (IsEqualIID(riid, IID_ITfActiveLanguageProfileNotifySink)) {
            ++activeProfileSinkCount;
            *pdwCookie = 43;
            return S_OK;
        }
        if (IsEqualIID(riid, IID_ITfThreadFocusSink)) {
            if (threadFocusSink != nullptr) {
                return CONNECT_E_ADVISELIMIT;
            }
            ITfThreadFocusSink* sink = nullptr;
            HRESULT qiHr = punk->QueryInterface(IID_ITfThreadFocusSink, reinterpret_cast<void**>(&sink));
            if (FAILED(qiHr) || !sink) {
                return FAILED(qiHr) ? qiHr : E_NOINTERFACE;
            }
            threadFocusSink = sink;
            ++threadFocusSinkCount;
            *pdwCookie = 44;
            return S_OK;
        }
        return CONNECT_E_CANNOTCONNECT;
    }
    STDMETHODIMP UnadviseSink(DWORD dwCookie) override {
        if (dwCookie == 42 && threadMgrSinkCount > 0) {
            --threadMgrSinkCount;
            return S_OK;
        }
        if (dwCookie == 43 && activeProfileSinkCount > 0) {
            --activeProfileSinkCount;
            return S_OK;
        }
        if (dwCookie == 44 && threadFocusSinkCount > 0) {
            --threadFocusSinkCount;
            if (threadFocusSink) {
                threadFocusSink->Release();
                threadFocusSink = nullptr;
            }
            return S_OK;
        }
        return CONNECT_E_NOCONNECTION;
    }

    // ITfKeystrokeMgr
    STDMETHODIMP AdviseKeyEventSink(TfClientId, ITfKeyEventSink*, BOOL) override {
        ++keyEventSinkCount;
        return S_OK;
    }
    STDMETHODIMP UnadviseKeyEventSink(TfClientId) override {
        if (keyEventSinkCount > 0) --keyEventSinkCount;
        return S_OK;
    }
    STDMETHODIMP GetForeground(CLSID*) override { return E_NOTIMPL; }
    STDMETHODIMP TestKeyDown(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP TestKeyUp(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP KeyDown(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP KeyUp(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP GetPreservedKey(ITfContext*, const TF_PRESERVEDKEY*, GUID*) override { return E_NOTIMPL; }
    STDMETHODIMP IsPreservedKey(REFGUID rguid, const TF_PRESERVEDKEY*, BOOL* pfRegistered) override {
        if (pfRegistered) *pfRegistered = hasPreservedKey(rguid) ? TRUE : FALSE;
        return S_OK;
    }
    STDMETHODIMP PreserveKey(TfClientId, REFGUID rguid, const TF_PRESERVEDKEY* pprekey, const WCHAR*, ULONG) override {
        preservedKeys.push_back(rguid);
        TF_PRESERVEDKEY spec = pprekey ? *pprekey : TF_PRESERVEDKEY{0, 0};
        preservedKeySpecs.push_back(std::make_pair(rguid, spec));
        return S_OK;
    }
    STDMETHODIMP UnpreserveKey(REFGUID rguid, const TF_PRESERVEDKEY* pprekey) override {
        preservedKeys.erase(
            std::remove_if(preservedKeys.begin(), preservedKeys.end(), [&](const GUID& g) {
                return IsEqualGUID(g, rguid) != FALSE;
            }),
            preservedKeys.end());
        preservedKeySpecs.erase(
            std::remove_if(preservedKeySpecs.begin(), preservedKeySpecs.end(), [&](const std::pair<GUID, TF_PRESERVEDKEY>& kv) {
                if (!IsEqualGUID(kv.first, rguid)) return false;
                if (pprekey && (kv.second.uVKey != pprekey->uVKey || kv.second.uModifiers != pprekey->uModifiers)) return false;
                return true;
            }),
            preservedKeySpecs.end());
        return S_OK;
    }
    STDMETHODIMP SetPreservedKeyDescription(REFGUID, const WCHAR*, ULONG) override { return S_OK; }
    STDMETHODIMP GetPreservedKeyDescription(REFGUID, BSTR*) override { return E_NOTIMPL; }
    STDMETHODIMP SimulatePreservedKey(ITfContext*, REFGUID, BOOL*) override { return E_NOTIMPL; }

    // ITfLangBarItemMgr
    STDMETHODIMP EnumItems(IEnumTfLangBarItems**) override { return E_NOTIMPL; }
    STDMETHODIMP GetItem(REFGUID, ITfLangBarItem**) override { return E_NOTIMPL; }
    STDMETHODIMP AddItem(ITfLangBarItem* punk) override {
        if (activeLangBarItem) activeLangBarItem->Release();
        activeLangBarItem = punk;
        if (activeLangBarItem) activeLangBarItem->AddRef();
        return S_OK;
    }
    STDMETHODIMP RemoveItem(ITfLangBarItem* punk) override {
        if (activeLangBarItem == punk && activeLangBarItem) {
            activeLangBarItem->Release();
            activeLangBarItem = nullptr;
        }
        return S_OK;
    }
    STDMETHODIMP AdviseItemSink(ITfLangBarItemSink*, DWORD*, REFGUID) override { return E_NOTIMPL; }
    STDMETHODIMP UnadviseItemSink(DWORD) override { return E_NOTIMPL; }
    STDMETHODIMP GetItemFloatingRect(DWORD, REFGUID, RECT*) override { return E_NOTIMPL; }
    STDMETHODIMP GetItemsStatus(ULONG, const GUID*, DWORD*) override { return E_NOTIMPL; }
    STDMETHODIMP GetItemNum(ULONG*) override { return E_NOTIMPL; }
    STDMETHODIMP GetItems(ULONG, ITfLangBarItem**, TF_LANGBARITEMINFO*, DWORD*, ULONG*) override { return E_NOTIMPL; }
    STDMETHODIMP AdviseItemsSink(ULONG, ITfLangBarItemSink**, const GUID*, DWORD*) override { return E_NOTIMPL; }
    STDMETHODIMP UnadviseItemsSink(ULONG, DWORD*) override { return E_NOTIMPL; }

    // ITfUIElementMgr
    STDMETHODIMP BeginUIElement(ITfUIElement* pElement, BOOL* pbShow, DWORD* pdwUIElementId) override {
        if (!pElement || !pbShow || !pdwUIElementId) return E_INVALIDARG;
        if (activeUIElement) activeUIElement->Release();
        activeUIElement = pElement;
        activeUIElement->AddRef();
        *pbShow = initialBeginShow;
        *pdwUIElementId = 77;
        ++beginUIElementCount;
        return S_OK;
    }
    STDMETHODIMP UpdateUIElement(DWORD) override {
        ++updateUIElementCount;
        return S_OK;
    }
    STDMETHODIMP EndUIElement(DWORD) override {
        ++endUIElementCount;
        if (activeUIElement) {
            activeUIElement->Release();
            activeUIElement = nullptr;
        }
        return S_OK;
    }
    STDMETHODIMP GetUIElement(DWORD, ITfUIElement** ppElement) override {
        if (!ppElement) return E_INVALIDARG;
        *ppElement = activeUIElement;
        if (activeUIElement) activeUIElement->AddRef();
        return activeUIElement ? S_OK : E_FAIL;
    }
    STDMETHODIMP EnumUIElements(IEnumTfUIElements**) override { return E_NOTIMPL; }

private:
    volatile LONG m_ref = 1;
};

class MockSingleContextDocMgr final : public ITfDocumentMgr {
public:
    explicit MockSingleContextDocMgr(ITfContext* ctx) : m_ctx(ctx) {
        if (m_ctx) m_ctx->AddRef();
    }
    ~MockSingleContextDocMgr() {
        if (m_ctx) m_ctx->Release();
    }
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfDocumentMgr)) {
            *ppv = static_cast<ITfDocumentMgr*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    STDMETHODIMP_(ULONG) Release() override { return static_cast<ULONG>(InterlockedDecrement(&m_ref)); }
    STDMETHODIMP CreateContext(TfClientId, DWORD, IUnknown*, ITfContext**, TfEditCookie*) override { return E_NOTIMPL; }
    STDMETHODIMP Push(ITfContext*) override { return E_NOTIMPL; }
    STDMETHODIMP Pop(DWORD) override { return E_NOTIMPL; }
    STDMETHODIMP GetTop(ITfContext** ppic) override {
        if (!ppic) return E_INVALIDARG;
        *ppic = m_ctx;
        if (m_ctx) m_ctx->AddRef();
        return S_OK;
    }
    STDMETHODIMP GetBase(ITfContext** ppic) override { return GetTop(ppic); }
    STDMETHODIMP EnumContexts(IEnumTfContexts**) override { return E_NOTIMPL; }

private:
    volatile LONG m_ref = 1;
    ITfContext* m_ctx = nullptr;
};

bool SaveWicBitmapToPng(IWICImagingFactory* wic, IWICBitmap* bmp, const std::filesystem::path& outPath) {
    if (!wic || !bmp) return false;
    IWICStream* stream = nullptr;
    IWICBitmapEncoder* encoder = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    bool ok = false;
    std::wstring pathW = outPath.wstring();
    if (SUCCEEDED(wic->CreateStream(&stream)) && stream &&
        SUCCEEDED(stream->InitializeFromFilename(pathW.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) && encoder &&
        SUCCEEDED(encoder->Initialize(stream, WICBitmapEncoderNoCache)) &&
        SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) && frame &&
        SUCCEEDED(frame->Initialize(nullptr))) {
        UINT w = 0, h = 0;
        bmp->GetSize(&w, &h);
        WICPixelFormatGUID pf = GUID_WICPixelFormat32bppPBGRA;
        if (SUCCEEDED(frame->SetSize(w, h)) &&
            SUCCEEDED(frame->SetPixelFormat(&pf)) &&
            SUCCEEDED(frame->WriteSource(bmp, nullptr)) &&
            SUCCEEDED(frame->Commit()) &&
            SUCCEEDED(encoder->Commit())) {
            ok = true;
        }
    }
    if (frame) frame->Release();
    if (encoder) encoder->Release();
    if (stream) stream->Release();
    return ok;
}

bool RenderD2DCallbackToPng(IWICImagingFactory* wic,
                            ID2D1Factory* d2d,
                            int widthPx,
                            int heightPx,
                            const std::filesystem::path& outPath,
                            const std::function<void(ID2D1RenderTarget*)>& drawFn) {
    if (!wic || !d2d || widthPx <= 0 || heightPx <= 0) return false;
    IWICBitmap* bmp = nullptr;
    if (FAILED(wic->CreateBitmap(static_cast<UINT>(widthPx),
                                 static_cast<UINT>(heightPx),
                                 GUID_WICPixelFormat32bppPBGRA,
                                 WICBitmapCacheOnDemand,
                                 &bmp)) || !bmp) {
        return false;
    }
    ID2D1RenderTarget* rt = nullptr;
    auto propsDefault = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    HRESULT hr = d2d->CreateWicBitmapRenderTarget(bmp, propsDefault, &rt);
    if (FAILED(hr) || !rt) {
        auto propsSw = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        hr = d2d->CreateWicBitmapRenderTarget(bmp, propsSw, &rt);
    }
    bool ok = false;
    if (SUCCEEDED(hr) && rt) {
        rt->SetDpi(96.0f, 96.0f);
        drawFn(rt);
        rt->Release();
        ok = SaveWicBitmapToPng(wic, bmp, outPath);
    }
    bmp->Release();
    return ok;
}

bool RenderTrayIconsAuditPng(IWICImagingFactory* wic, const std::filesystem::path& outPath) {
    if (!wic) return false;
    const int kWidth = 820;
    const int kHeight = 200;
    IWICBitmap* bmp = nullptr;
    if (FAILED(wic->CreateBitmap(kWidth, kHeight, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bmp)) || !bmp) {
        return false;
    }
    WICRect fullRc = {0, 0, kWidth, kHeight};
    IWICBitmapLock* lock = nullptr;
    bool ok = false;
    if (SUCCEEDED(bmp->Lock(&fullRc, WICBitmapLockWrite, &lock)) && lock) {
        UINT stride = 0, bufSize = 0;
        BYTE* ptr = nullptr;
        if (SUCCEEDED(lock->GetStride(&stride)) && SUCCEEDED(lock->GetDataPointer(&bufSize, &ptr)) && ptr) {
            auto fillRect = [&](int x0, int y0, int x1, int y1, BYTE r, BYTE g, BYTE b) {
                for (int y = y0; y < y1 && y < kHeight; ++y) {
                    DWORD* row = reinterpret_cast<DWORD*>(ptr + static_cast<size_t>(y) * stride);
                    DWORD px = (0xFFu << 24) | (static_cast<DWORD>(r) << 16) | (static_cast<DWORD>(g) << 8) | static_cast<DWORD>(b);
                    for (int x = x0; x < x1 && x < kWidth; ++x) {
                        row[x] = px;
                    }
                }
            };
            // Top half: Windows 11 Light taskbar (#F3F3F3); Bottom half: Windows 11 Dark taskbar (#202020)
            fillRect(0, 0, kWidth, 99, 243, 243, 243);
            fillRect(0, 99, kWidth, 101, 180, 180, 185);
            fillRect(0, 101, kWidth, kHeight, 32, 32, 32);

            const std::vector<std::wstring> glyphs = {
                L"\u7CB5", L"\u901F", L"\u5009", L"\u7B46", L"\u6CE8", L"A", L"\u5168", L"\u7B80"
            };
            const int sizes[3] = {16, 24, 32};
            const int groupX[3] = {18, 224, 492};

            HDC screenDc = GetDC(nullptr);
            for (int rowIdx = 0; rowIdx < 2; ++rowIdx) {
                bool lightBar = (rowIdx == 0);
                int centerY = lightBar ? 50 : 150;
                for (int g = 0; g < 3; ++g) {
                    int sz = sizes[g];
                    int step = sz + 8;
                    for (size_t i = 0; i < glyphs.size(); ++i) {
                        HICON icon = KeyKeyLangBarButton::CreateModeGlyphIconForSize(glyphs[i], lightBar, sz);
                        if (!icon) continue;
                        ICONINFO ii = {};
                        if (GetIconInfo(icon, &ii) && ii.hbmColor) {
                            BITMAPINFO bi = {};
                            bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                            bi.bmiHeader.biWidth = sz;
                            bi.bmiHeader.biHeight = -sz;
                            bi.bmiHeader.biPlanes = 1;
                            bi.bmiHeader.biBitCount = 32;
                            bi.bmiHeader.biCompression = BI_RGB;
                            std::vector<DWORD> iconPixels(static_cast<size_t>(sz) * sz, 0);
                            if (GetDIBits(screenDc, ii.hbmColor, 0, static_cast<UINT>(sz), iconPixels.data(), &bi, DIB_RGB_COLORS) > 0) {
                                int dstX0 = groupX[g] + static_cast<int>(i) * step;
                                int dstY0 = centerY - (sz / 2);
                                for (int iy = 0; iy < sz; ++iy) {
                                    int dy = dstY0 + iy;
                                    if (dy < 0 || dy >= kHeight) continue;
                                    DWORD* dstRow = reinterpret_cast<DWORD*>(ptr + static_cast<size_t>(dy) * stride);
                                    for (int ix = 0; ix < sz; ++ix) {
                                        int dx = dstX0 + ix;
                                        if (dx < 0 || dx >= kWidth) continue;
                                        DWORD sp = iconPixels[static_cast<size_t>(iy) * sz + ix];
                                        BYTE sa = static_cast<BYTE>((sp >> 24) & 0xFF);
                                        if (sa == 0) continue;
                                        BYTE sr = static_cast<BYTE>((sp >> 16) & 0xFF);
                                        BYTE sg = static_cast<BYTE>((sp >> 8) & 0xFF);
                                        BYTE sb = static_cast<BYTE>(sp & 0xFF);
                                        DWORD dp = dstRow[dx];
                                        BYTE dr = static_cast<BYTE>((dp >> 16) & 0xFF);
                                        BYTE dg = static_cast<BYTE>((dp >> 8) & 0xFF);
                                        BYTE db = static_cast<BYTE>(dp & 0xFF);
                                        BYTE inv = static_cast<BYTE>(255 - sa);
                                        BYTE outR = static_cast<BYTE>((std::min)(255, static_cast<int>(sr) + (static_cast<int>(dr) * inv) / 255));
                                        BYTE outG = static_cast<BYTE>((std::min)(255, static_cast<int>(sg) + (static_cast<int>(dg) * inv) / 255));
                                        BYTE outB = static_cast<BYTE>((std::min)(255, static_cast<int>(sb) + (static_cast<int>(db) * inv) / 255));
                                        dstRow[dx] = (0xFFu << 24) | (static_cast<DWORD>(outR) << 16) | (static_cast<DWORD>(outG) << 8) | static_cast<DWORD>(outB);
                                    }
                                }
                            }
                        }
                        if (ii.hbmColor) DeleteObject(ii.hbmColor);
                        if (ii.hbmMask) DeleteObject(ii.hbmMask);
                        DestroyIcon(icon);
                    }
                }
            }
            if (screenDc) ReleaseDC(nullptr, screenDc);
        }
        lock->Release();
        ok = SaveWicBitmapToPng(wic, bmp, outPath);
    }
    bmp->Release();
    return ok;
}

void DumpNativeTsfUiAuditPngs(const std::filesystem::path& auditDir,
                              const std::wstring& dataDir,
                              const std::filesystem::path& tempUser) {
    std::error_code ec;
    std::filesystem::create_directories(auditDir, ec);

    IWICImagingFactory* wic = nullptr;
    ID2D1Factory* d2d = nullptr;
    HRESULT hrWic = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                     IID_IWICImagingFactory, reinterpret_cast<void**>(&wic));
    HRESULT hrD2d = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d);
    Expect(SUCCEEDED(hrWic) && wic != nullptr && SUCCEEDED(hrD2d) && d2d != nullptr,
           "UI Audit: WIC ImagingFactory and Direct2D factory initialized");
    if (!wic || !d2d) {
        if (wic) wic->Release();
        if (d2d) d2d->Release();
        return;
    }

    auto loadRealCategories = [&](const std::string& locale) -> std::vector<KeyKeySymbolCategory> {
        std::filesystem::path cfgDir = tempUser / ("audit_sym_" + locale);
        std::filesystem::create_directories(cfgDir, ec);
        {
            std::ofstream pl(cfgDir / "com.keykeywin.KeyKey.plist", std::ios::binary);
            pl << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
               << "<plist version=\"1.0\"><dict>\n"
               << "  <key>UiLanguage</key><string>" << locale << "</string>\n"
               << "</dict></plist>\n";
        }
        KeyKeyEngineRuntime rt(dataDir, cfgDir.wstring(), locale);
        if (rt.isInitialized()) {
            return rt.symbolCategories();
        }
        return {};
    };

    auto renderCand = [&](const CandidateWindowData& data, UINT dpi, const std::string& filename) {
        CandidateWindow cw;
        int w = 0, h = 0;
        cw.configureForRenderAudit(data, dpi, ScaleByDpi(1200, dpi), w, h);
        bool ok = RenderD2DCallbackToPng(wic, d2d, w, h, auditDir / filename, [&](ID2D1RenderTarget* rt) {
            cw.renderToTarget(rt, static_cast<float>(w), static_cast<float>(h), dpi, true);
        });
        Expect(ok, "UI Audit PNG rendered: " + filename);
    };

    // 1. CandidateWindow PNGs (vertical HK + surrogate 𨋢, horizontal Classic, Associated 200% Dark, OneKey en & zh-CN)
    {
        CandidateWindowData d;
        d.candidates = {L"\u9999\u6E2F\u4EBA", L"\u5C4B\u4F01", L"\U000282E2", L"\u5514\u8A72\u6652", L"\u5572", L"\u4FFE", L"\u7D30\u8DEF"};
        d.selectionKeys = {L'1', L'2', L'3', L'4', L'5', L'6', L'7'};
        d.highlightedIndex = 2; // highlight HKSCS surrogate-pair 𨋢
        d.currentPage = 0;
        d.pageCount = 4;
        d.horizontal = false;
        d.fontSizePt = 14;
        d.themeMode = "Light";
        renderCand(d, 144, "cand_vert_150_light_hk.png");
    }
    {
        CandidateWindowData d;
        d.candidates = {L"\u9999", L"\u6E2F", L"\u7CB5", L"\u8A9E", L"\u5009", L"\u9821", L"\u901F", L"\u6210", L"\u7B46"};
        d.selectionKeys = {L'1', L'2', L'3', L'4', L'5', L'6', L'7', L'8', L'9'};
        d.highlightedIndex = 0;
        d.currentPage = 0;
        d.pageCount = 3;
        d.horizontal = true;
        d.fontSizePt = 14;
        d.themeMode = "Classic";
        renderCand(d, 144, "cand_horiz_150_classic_hk.png");
    }
    {
        CandidateWindowData d;
        d.candidates = {L"\u4EBA", L"\u65E5\u5831", L"\u5927\u5B78", L"\u653F\u5E9C", L"\u7279\u5340", L"\u6A5F\u5834", L"\u91D1\u878D", L"\u7F8E\u98DF", L"\u96FB\u5F71"};
        d.selectionKeys = {L'!', L'@', L'#', L'$', L'%', L'^', L'&', L'*', L'('};
        d.highlightedIndex = 0;
        d.currentPage = 0;
        d.pageCount = 2;
        d.horizontal = true;
        d.fontSizePt = 14;
        d.themeMode = "Dark";
        renderCand(d, 192, "cand_assoc_200_dark_hk.png");
    }
    {
        // One-Key real candidates in English and Simplified Chinese
        for (const auto& pair : std::vector<std::pair<std::string, std::string>>{{"en", "cand_onekey_150_light_en.png"}, {"zh-CN", "cand_onekey_150_light_zhCN.png"}}) {
            std::filesystem::path cfgDir = tempUser / ("audit_ok_" + pair.first);
            std::filesystem::create_directories(cfgDir, ec);
            {
                std::ofstream pl(cfgDir / "com.keykeywin.KeyKey.plist", std::ios::binary);
                pl << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                   << "<plist version=\"1.0\"><dict>\n"
                   << "  <key>UiLanguage</key><string>" << pair.first << "</string>\n"
                   << "  <key>PrimaryInputMethod</key><string>SmartCantonese</string>\n"
                   << "  <key>OneKeyTriggerKey</key><string>&#96;</string>\n"
                   << "</dict></plist>\n";
            }
            KeyKeyEngineRuntime rt(dataDir, cfgDir.wstring(), pair.first);
            if (rt.isInitialized()) {
                auto sess = rt.createSession();
                sess->activate();
                KeyKeyStepResult r = sess->handleOVKey('`', 0);
                CandidateWindowData d;
                d.candidates = r.candidates;
                d.selectionKeys = r.selectionKeys;
                d.highlightedIndex = r.highlightedCandidateIndex;
                d.currentPage = r.currentPage;
                d.pageCount = r.pageCount;
                d.horizontal = false;
                d.fontSizePt = 13;
                d.themeMode = "Light";
                renderCand(d, 144, pair.second);
                sess->deactivate();
            }
        }
    }

    // 2. SymbolWindow PNGs (zh-HK p1 Light, zh-HK European Upper/Lower Dark, en p1 Light, en European Classic, 200% snippets)
    auto renderSym = [&](const std::vector<KeyKeySymbolCategory>& cats, size_t selCat, int selSlot,
                         const std::string& theme, UINT dpi, const std::string& uiLang, const std::string& filename) {
        if (cats.empty()) return;
        SymbolWindow sw;
        int w = 0, h = 0;
        sw.configureForRenderAudit(cats, selCat, selSlot, theme, dpi, w, h, uiLang);
        bool ok = RenderD2DCallbackToPng(wic, d2d, w, h, auditDir / filename, [&](ID2D1RenderTarget* rt) {
            sw.renderToTarget(rt, static_cast<float>(w), static_cast<float>(h), dpi, true);
        });
        Expect(ok, "UI Audit PNG rendered: " + filename);
    };

    auto hkCats = loadRealCategories("zh-HK");
    auto enCats = loadRealCategories("en");
    size_t hkEuroIdx = 0, hkEmojiIdx = 0;
    for (size_t i = 0; i < hkCats.size(); ++i) {
        if (hkCats[i].name.find(L"\u6B50\u8A9E\u5B57\u6BCD\uFF08\u5927\u5BEB") != std::wstring::npos) hkEuroIdx = i;
        if (hkCats[i].name.find(L"\u984F\u6587\u5B57") != std::wstring::npos) hkEmojiIdx = i;
    }
    size_t enEuroIdx = 0;
    for (size_t i = 0; i < enCats.size(); ++i) {
        if (enCats[i].name.find(L"European Language (Uppercase)") != std::wstring::npos) enEuroIdx = i;
    }
    renderSym(hkCats, 0, 0, "Light", 144, "zh-HK", "symbol_150_light_hk_p1.png");
    renderSym(hkCats, hkEuroIdx, 0, "Dark", 144, "zh-HK", "symbol_150_dark_hk_euro.png");
    renderSym(enCats, 0, 0, "Light", 144, "en", "symbol_150_light_en_p1.png");
    renderSym(enCats, enEuroIdx, 0, "Classic", 144, "en", "symbol_150_classic_en_euro.png");
    renderSym(hkCats, hkEmojiIdx, 1, "Light", 192, "zh-HK", "symbol_200_light_hk_snippets.png");

    // 3. NotifyWindow PNGs (mode toast, reverse lookup, 428-DIP clamped extra-long custom title)
    auto renderNotify = [&](const std::wstring& title, const std::wstring& msg, const std::string& theme, UINT dpi, const std::string& filename) {
        NotifyWindow nw;
        int w = 0, h = 0;
        nw.configureForRenderAudit(title, msg, theme, dpi, w, h);
        bool ok = RenderD2DCallbackToPng(wic, d2d, w, h, auditDir / filename, [&](ID2D1RenderTarget* rt) {
            nw.renderToTarget(rt, static_cast<float>(w), static_cast<float>(h), dpi, true);
        });
        Expect(ok, "UI Audit PNG rendered: " + filename);
    };
    renderNotify(L"", L"\u667A\u6167\u7CB5\u8A9E (\u4E2D\u6587)", "Light", 144, "notify_150_light_mode.png");
    renderNotify(L"KeyKey", L"\u8036\u9B6F\u53CD\u67E5 \u9999\u6E2F: h\u0113ung (heung1) \u00B7 g\u00F3ng (gong2)", "Classic", 144, "notify_150_classic_revlookup.png");
    renderNotify(
        L"Custom Ultra-Long Hong Kong Cantonese Classic KeyKey Dictionary Table Input Method Mode v2.1.0",
        L"Added phrase: \u9999\u6E2F\u4EBA\u5C4B\u4F01",
        "Dark",
        144,
        "notify_150_dark_longtitle.png");

    // 4. LangBarButton tray badge strip across 16px (100%), 24px (150%), 32px (200%) on Light & Dark taskbars
    Expect(RenderTrayIconsAuditPng(wic, auditDir / "tray_icons_100_150_200.png"),
           "UI Audit PNG rendered: tray_icons_100_150_200.png");

    // 5. FloatingBarWindow PNGs (Full Light/Dark/Classic/zh-CN long-label ellipsis + Mini 100%/200%)
    auto renderFloatingBar = [&](const FloatingBarState& st,
                                 UINT dpi,
                                 FloatingBarPart hoverPart,
                                 const std::string& filename) {
        FloatingBarWindow fb;
        int w = 0, h = 0;
        fb.configureForRenderAudit(st, dpi, w, h, hoverPart);
        bool ok = RenderD2DCallbackToPng(wic, d2d, w, h, auditDir / filename, [&](ID2D1RenderTarget* rt) {
            fb.renderToTarget(rt, static_cast<float>(w), static_cast<float>(h), dpi, true);
        });
        Expect(ok, "UI Audit PNG rendered: " + filename);
    };
    {
        FloatingBarState st;
        st.imDisplayName = L"\u667A\u6167\u7CB5\u8A9E";
        st.badgeGlyph = L"\u7CB5";
        st.themeMode = "Light";
        st.uiLanguage = "zh_HK";
        renderFloatingBar(st, 144, FloatingBarPart::None, "floating_bar_150_light_hk_full.png");
    }
    {
        FloatingBarState st;
        st.imDisplayName = L"\u901F\u6210\u4E94\u4EE3\uFF08\u9999\u6E2F\uFF09";
        st.badgeGlyph = L"\u901F";
        st.isFullWidth = true;
        st.isSimplified = true;
        st.themeMode = "Dark";
        st.uiLanguage = "zh_HK";
        renderFloatingBar(st, 144, FloatingBarPart::Settings, "floating_bar_150_dark_hk_states.png");
    }
    {
        FloatingBarState st;
        st.imDisplayName = L"Smart Cantonese";
        st.badgeGlyph = L"EN";
        st.isAlphanumeric = true;
        st.themeMode = "Classic";
        st.uiLanguage = "en";
        renderFloatingBar(st, 144, FloatingBarPart::InputMethod, "floating_bar_150_classic_en_alpha.png");
    }
    {
        FloatingBarState st;
        st.imDisplayName = L"\u81EA\u8A02\u9999\u6E2F\u7CB5\u8A9E\u62FC\u97F3\u8F38\u5165\u6CD5\u8D85\u9577\u540D\u7A31\u6E2C\u8A66";
        st.badgeGlyph = L"\u6CDB";
        st.isSimplified = true;
        st.themeMode = "Light";
        st.uiLanguage = "zh_CN";
        renderFloatingBar(st, 144, FloatingBarPart::None, "floating_bar_150_light_zhCN_long.png");
    }
    {
        FloatingBarState st;
        st.imDisplayName = L"\u667A\u6167\u7CB5\u8A9E";
        st.badgeGlyph = L"\u7CB5";
        st.miniMode = true;
        st.themeMode = "Light";
        st.uiLanguage = "zh_HK";
        renderFloatingBar(st, 96, FloatingBarPart::None, "floating_bar_100_light_hk_mini.png");
    }
    {
        FloatingBarState st;
        st.imDisplayName = L"\u667A\u6167\u7CB5\u8A9E";
        st.badgeGlyph = L"\u82F1";
        st.isAlphanumeric = true;
        st.miniMode = true;
        st.themeMode = "Dark";
        st.uiLanguage = "zh_HK";
        renderFloatingBar(st, 192, FloatingBarPart::ChiEng, "floating_bar_200_dark_hk_mini_eng.png");
    }
    {
        FloatingBarState st;
        st.imDisplayName = L"HK";
        st.badgeGlyph = L"\u4E2D";
        st.symbolWindowOpen = true;
        st.hideChiEngButton = true;
        st.themeMode = "Classic";
        st.uiLanguage = "zh_HK";
        renderFloatingBar(st, 144, FloatingBarPart::Symbols, "floating_bar_150_classic_caps_symopen.png");
    }

    // 6. CoreKeyKeyParityV210 PNGs: InputBufferWindow ([ go| ]), 10-key CandidateWindow ([1]..[0] + ▲/▼ + custom colors),
    //    and PunctuationKeyboardWindow (46-key QWERTY)
    {
        InputBufferWindow ib;
        InputBufferWindowData ibd;
        ibd.composingText = L"go";
        ibd.cursorIndex = 2;
        ibd.readingRangeUtf16 = {0, 2};
        ibd.fontSizePt = 15;
        ibd.themeMode = "Light";
        int w = 0, h = 0;
        ib.configureForRenderAudit(ibd, 144, w, h);
        bool ok = RenderD2DCallbackToPng(wic, d2d, w, h, auditDir / "input_buffer_150_light_go.png", [&](ID2D1RenderTarget* rt) {
            ib.renderToTarget(rt, static_cast<float>(w), static_cast<float>(h), 144, true);
        });
        Expect(ok, "UI Audit PNG rendered: input_buffer_150_light_go.png");
    }
    {
        CandidateWindowData d;
        d.candidates = {L"\u500B", L"\u5462", L"\u9AD8", L"\u6B4C", L"\u54E5", L"\u544A", L"\u5BB6", L"\u904E", L"\u679C", L"\u93AC"};
        d.selectionKeys = {L'1', L'2', L'3', L'4', L'5', L'6', L'7', L'8', L'9', L'0'};
        d.highlightedIndex = 0;
        d.currentPage = 0;
        d.pageCount = 2;
        d.horizontal = false;
        d.fontSizePt = 14;
        d.themeMode = "Classic";
        d.inControl = true;
        d.highlightColor = "Purple";
        d.backgroundColor = "Black";
        d.textColor = "White";
        renderCand(d, 144, "cand_vert_10key_150_classic_hk.png");
    }
    {
        PunctuationKeyboardWindow pkw;
        int w = 0, h = 0;
        pkw.configureForRenderAudit("Light", "zh_HK", 144, w, h, 20);
        bool ok = RenderD2DCallbackToPng(wic, d2d, w, h, auditDir / "punct_keyboard_150_light.png", [&](ID2D1RenderTarget* rt) {
            pkw.renderToTarget(rt, static_cast<float>(w), static_cast<float>(h), 144, true);
        });
        Expect(ok, "UI Audit PNG rendered: punct_keyboard_150_light.png");
    }

    d2d->Release();
    wic->Release();
}

} // namespace

int main(int argc, char* argv[]) {
    if (argc < 3) {
        std::cerr << "Usage: KeyKeyTsfTests <path_to_KeyKeyTSF_dll> <cooked_data_dir> [--dump-ui-audit <out_dir>]" << std::endl;
        return 1;
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    std::wstring dllPath = KeyKeyEngineRuntime::Utf8ToWide(argv[1]);
    std::wstring dataDir = KeyKeyEngineRuntime::Utf8ToWide(argv[2]);
    std::filesystem::path uiAuditOutDir;
    for (int i = 3; i < argc; ++i) {
        if (std::string(argv[i]) == "--dump-ui-audit" && i + 1 < argc) {
            uiAuditOutDir = std::filesystem::path(KeyKeyEngineRuntime::Utf8ToWide(argv[++i]));
        }
    }
    std::filesystem::path tempUser = std::filesystem::temp_directory_path() /
        ("KeyKeyTsfTests_" + std::to_string(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(tempUser, ec);
    std::filesystem::create_directories(tempUser, ec);

    SetEnvironmentVariableW(L"KEYKEYWIN_DATA_DIR", dataDir.c_str());
    SetEnvironmentVariableW(L"KEYKEYWIN_USER_DIR", tempUser.wstring().c_str());

    // 1. Load compiled KeyKeyTSF64.dll / KeyKeyTSF32.dll and verify COM class factory + TSF interfaces
    HMODULE hDll = LoadLibraryW(dllPath.c_str());
    Expect(hDll != nullptr, "LoadLibraryW succeeded on TSF DLL");

    if (hDll) {
        auto pGetClassObj = reinterpret_cast<DllGetClassObjectFn>(GetProcAddress(hDll, "DllGetClassObject"));
        auto pCanUnload = reinterpret_cast<DllCanUnloadNowFn>(GetProcAddress(hDll, "DllCanUnloadNow"));
        auto pRegServer = GetProcAddress(hDll, "DllRegisterServer");
        auto pUnregServer = GetProcAddress(hDll, "DllUnregisterServer");

        Expect(pGetClassObj && pCanUnload && pRegServer && pUnregServer,
               "TSF DLL exports DllGetClassObject, DllCanUnloadNow, DllRegisterServer, DllUnregisterServer");

        if (pGetClassObj) {
            IClassFactory* factory = nullptr;
            HRESULT hr = pGetClassObj(CLSID_KeyKeyTextService, IID_IClassFactory, reinterpret_cast<void**>(&factory));
            Expect(SUCCEEDED(hr) && factory != nullptr, "DllGetClassObject returns IClassFactory for CLSID_KeyKeyTextService");

            if (factory) {
                ITfTextInputProcessorEx* tipEx = nullptr;
                hr = factory->CreateInstance(nullptr, IID_ITfTextInputProcessorEx, reinterpret_cast<void**>(&tipEx));
                Expect(SUCCEEDED(hr) && tipEx != nullptr, "CreateInstance returns ITfTextInputProcessorEx");

                if (tipEx) {
                    auto checkQi = [&](REFIID iid, const char* name) {
                        IUnknown* unk = nullptr;
                        HRESULT qhr = tipEx->QueryInterface(iid, reinterpret_cast<void**>(&unk));
                        Expect(SUCCEEDED(qhr) && unk != nullptr, std::string("QueryInterface supports ") + name);
                        if (unk) unk->Release();
                    };

                    checkQi(IID_ITfTextInputProcessor, "ITfTextInputProcessor");
                    checkQi(IID_ITfThreadMgrEventSink, "ITfThreadMgrEventSink");
                    checkQi(IID_ITfActiveLanguageProfileNotifySink, "ITfActiveLanguageProfileNotifySink");
                    checkQi(IID_ITfKeyEventSink, "ITfKeyEventSink");
                    checkQi(IID_ITfCompositionSink, "ITfCompositionSink");
                    checkQi(IID_ITfTextLayoutSink, "ITfTextLayoutSink");
                    checkQi(IID_ITfCompartmentEventSink, "ITfCompartmentEventSink");
                    checkQi(IID_ITfDisplayAttributeProvider, "ITfDisplayAttributeProvider");
                    checkQi(IID_ITfFnConfigure, "ITfFnConfigure");

                    // Verify DisplayAttributeProvider returns both TF_LS_DOT and TF_LS_SOLID
                    ITfDisplayAttributeProvider* dap = nullptr;
                    if (SUCCEEDED(tipEx->QueryInterface(IID_ITfDisplayAttributeProvider, reinterpret_cast<void**>(&dap))) && dap) {
                        IEnumTfDisplayAttributeInfo* en = nullptr;
                        Expect(SUCCEEDED(dap->EnumDisplayAttributeInfo(&en)) && en != nullptr, "EnumDisplayAttributeInfo succeeds");
                        if (en) {
                            ITfDisplayAttributeInfo* items[4] = {};
                            ULONG fetched = 0;
                            en->Next(4, items, &fetched);
                            Expect(fetched == 2, "DisplayAttributeProvider exposes 2 display attributes");
                            if (fetched == 2) {
                                TF_DISPLAYATTRIBUTE da0 = {}, da1 = {};
                                items[0]->GetAttributeInfo(&da0);
                                items[1]->GetAttributeInfo(&da1);
                                Expect(da0.lsStyle == TF_LS_DOT && da1.lsStyle == TF_LS_SOLID,
                                       "Display attributes are TF_LS_DOT (input) and TF_LS_SOLID (target clause)");
                            }
                            for (ULONG i = 0; i < fetched; ++i) items[i]->Release();
                            en->Release();
                        }
                        dap->Release();
                    }

                    ITfFnConfigure* fnCfg = nullptr;
                    if (SUCCEEDED(tipEx->QueryInterface(IID_ITfFnConfigure, reinterpret_cast<void**>(&fnCfg))) && fnCfg) {
                        BSTR cfgName = nullptr;
                        Expect(SUCCEEDED(fnCfg->GetDisplayName(&cfgName)) && cfgName != nullptr &&
                               std::wstring(cfgName) == L"KeyKey \u504F\u597D\u8A2D\u5B9A",
                               "ITfFnConfigure::GetDisplayName returns KeyKey Preferences");
                        if (cfgName) SysFreeString(cfgName);
                        fnCfg->Release();
                    }

                    tipEx->Release();
                }
                factory->Release();
            }

            if (pCanUnload) {
                Expect(pCanUnload() == S_OK, "DllCanUnloadNow returns S_OK once all COM refs released");
            }
        }
        FreeLibrary(hDll);
    }

    // 2. Verify Virtual-Key TSF routing invariants (idle Space/Tab, Shift tap, Shift+Space, Ctrl+\, multi-context)
    {
        KeyKeyEngineRuntime rt(dataDir, tempUser.wstring(), "zh_TW", false);
        Expect(rt.isInitialized(), "Test runtime initialized for virtual-key tests");

        auto s1 = rt.createSession();
        auto s2 = rt.createSession();
        s1->activate();
        s2->activate();

        BYTE idleState[256] = {};
        // Idle half-width Space must pass through (not eaten)
        KeyKeyStepResult r = s1->handleVirtualKey(VK_SPACE, 0, idleState, false, true);
        Expect(!r.handled, "Idle half-width Space passes through to host (eaten=FALSE)");

        // Idle Tab must pass through (not eaten)
        r = s1->handleVirtualKey(VK_TAB, 0, idleState, false, true);
        Expect(!r.handled, "Idle Tab passes through to host (eaten=FALSE)");

        // Idle Ctrl+C must pass through to host
        BYTE ctrlState[256] = {};
        ctrlState[VK_CONTROL] = 0x80;
        r = s1->handleVirtualKey('C', 0, ctrlState, false, true);
        Expect(!r.handled, "Idle Ctrl+C passes through to host (eaten=FALSE)");

        // Shift+Space toggles Full-width mode; idle Space then emits U+3000
        BYTE shiftState[256] = {};
        shiftState[VK_SHIFT] = 0x80;
        r = s1->handleVirtualKey(VK_SPACE, 0, shiftState, false, false);
        Expect(r.handled && s1->isFullWidthMode(), "Shift+Space enables Full-Width mode");
        r = s1->handleVirtualKey(VK_SPACE, 0, idleState, false, false);
        Expect(r.handled && r.committedText == L"\u3000", "Full-Width idle Space emits U+3000");
        // Toggle back to Half-width
        s1->handleVirtualKey(VK_SPACE, 0, shiftState, false, false);
        Expect(!s1->isFullWidthMode(), "Second Shift+Space restores Half-Width mode");

        // Single Shift tap under REAL TSF OnTestKeyDown -> OnTestKeyUp -> OnKeyUp gating:
        // OnTestKeyDown(VK_SHIFT) returns handled=false (so OnKeyDown is NOT called), then
        // OnTestKeyUp(VK_SHIFT) returns handled=true and OnKeyUp toggles Chinese -> English!
        Expect(!s1->isAlphanumericMode(), "Initial mode is Chinese");
        KeyKeyStepResult tDown = s1->handleVirtualKey(VK_SHIFT, 0, shiftState, false, true);
        Expect(!tDown.handled, "TSF OnTestKeyDown(VK_SHIFT) does not eat Shift keydown");
        KeyKeyStepResult tUp = s1->handleVirtualKey(VK_SHIFT, 0, idleState, true, true);
        Expect(tUp.handled, "TSF OnTestKeyUp(VK_SHIFT) eats quick Shift tap release");
        r = s1->handleVirtualKey(VK_SHIFT, 0, idleState, true, false);
        Expect(r.handled && s1->isAlphanumericMode(), "Quick Shift tap under real TSF testOnly gating toggles to English mode");

        // Shift + Right Arrow under TSF OnTestKeyDown must cancel pending Shift tap (no spurious toggle back to Chinese)
        s1->handleVirtualKey(VK_SHIFT, 0, shiftState, false, true);
        KeyKeyStepResult tArrow = s1->handleVirtualKey(VK_RIGHT, 0, shiftState, false, true);
        Expect(!tArrow.handled, "Shift+Right arrow passes through in English mode");
        KeyKeyStepResult tShiftUpAfterArrow = s1->handleVirtualKey(VK_SHIFT, 0, idleState, true, true);
        Expect(!tShiftUpAfterArrow.handled && s1->isAlphanumericMode(),
               "Shift+Right cancels pending Shift tap under OnTestKeyDown");

        // Preserved key (Shift+Space) bypasses OnTestKeyDown(VK_SPACE); releasing Shift afterward must NOT toggle English/Chinese!
        s1->handleVirtualKey(VK_SHIFT, 0, shiftState, false, true);
        KeyKeyStepResult preservedFw = s1->toggleFullWidthModeWithToast();
        Expect(preservedFw.handled && s1->isFullWidthMode(), "Preserved Shift+Space toggles Full-Width mode");
        KeyKeyStepResult tShiftUpAfterPreserved = s1->handleVirtualKey(VK_SHIFT, 0, idleState, true, true);
        Expect(!tShiftUpAfterPreserved.handled && s1->isAlphanumericMode(),
               "Shift release after OnPreservedKey(Shift+Space) does NOT trigger spurious English/Chinese toggle");
        s1->toggleFullWidthModeWithToast(); // Restore half-width mode

        // Verify multi-context isolation (s2 stays Chinese!)
        Expect(!s2->isAlphanumericMode(), "Multi-context isolation: session 2 remains Chinese");

        // Ctrl+\ cycles primary input method
        std::string beforeIm = rt.primaryInputMethod();
        r = s1->handleVirtualKey(VK_OEM_5, 0, ctrlState, false, false);
        Expect(r.handled && rt.primaryInputMethod() != beforeIm, "Ctrl+\\ cycles to next input method");

        s1->deactivate();
        s2->deactivate();
    }

    // 3. Verify Win32/D2D popup windows create with WS_EX_NOACTIVATE, clamp coordinates, and render cleanly
    {
        HINSTANCE hInst = GetModuleHandleW(nullptr);
        CandidateWindow cw;
        Expect(cw.ensureCreated(hInst), "CandidateWindow created cleanly");
        LONG_PTR exStyle = GetWindowLongPtrW(cw.hwnd(), GWL_EXSTYLE);
        Expect((exStyle & WS_EX_NOACTIVATE) != 0 && (exStyle & WS_EX_TOOLWINDOW) != 0,
               "CandidateWindow has WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW");

        CandidateWindowData data;
        data.candidates = {L"\u4F60", L"\u59B3", L"\u64EC"};
        data.selectionKeys = {L'1', L'2', L'3'};
        data.pageCount = 2;
        data.horizontal = true;
        data.themeMode = "Dark";
        RECT caret = {100, 100, 102, 124};
        cw.updateAndShow(data, caret);
        Expect(cw.isVisible(), "CandidateWindow renders horizontal dark Win11 bar without error");
        float cwDpiX = 0.0f, cwDpiY = 0.0f;
        Expect(cw.getRenderTargetDpi(cwDpiX, cwDpiY) && cwDpiX == 96.0f && cwDpiY == 96.0f,
               "CandidateWindow D2D render target locked to 96 DPI (zero HiDPI double-scaling)");
        cw.hide();
        cw.destroy();

        NotifyWindow nw;
        Expect(nw.ensureCreated(hInst), "NotifyWindow created cleanly");
        nw.showToast(L"KeyKey", L"\u4E2D\u6587 / \u534A\u5F62", caret, false, "Classic");
        Expect(nw.isVisible(), "NotifyWindow renders toast without error");
        float nwDpiX = 0.0f, nwDpiY = 0.0f;
        Expect(nw.getRenderTargetDpi(nwDpiX, nwDpiY) && nwDpiX == 96.0f && nwDpiY == 96.0f,
               "NotifyWindow D2D render target locked to 96 DPI (zero HiDPI double-scaling)");
        nw.hide();
        nw.destroy();

        SymbolWindow sw;
        Expect(sw.ensureCreated(hInst), "SymbolWindow created cleanly");
        KeyKeySymbolCategory cat;
        cat.name = L"\u5E38\u7528\u6A19\u9EDE";
        cat.isButtonList = true;
        cat.items = {L"\uFF0C", L"\u3002", L"\u3001"};
        sw.show({cat}, caret, "Light");
        Expect(sw.isVisible(), "SymbolWindow renders symbol picker without error");
        float swDpiX = 0.0f, swDpiY = 0.0f;
        Expect(sw.getRenderTargetDpi(swDpiX, swDpiY) && swDpiX == 96.0f && swDpiY == 96.0f,
               "SymbolWindow D2D render target locked to 96 DPI (zero HiDPI double-scaling)");
        sw.hide();
        sw.destroy();

        // Taskbar mode badge HICON generation for both dark and light taskbars
        HICON darkIcon = KeyKeyLangBarButton::CreateModeGlyphIcon(L"\u6CE8", false);
        HICON lightIcon = KeyKeyLangBarButton::CreateModeGlyphIcon(L"\u82F1", true);
        Expect(darkIcon != nullptr && lightIcon != nullptr, "LangBarButton generates dark & light mode HICON badges");
        if (darkIcon) DestroyIcon(darkIcon);
        if (lightIcon) DestroyIcon(lightIcon);

        auto* langBtn = new KeyKeyLangBarButton(nullptr);
        TF_LANGBARITEMINFO lbInfo = {};
        Expect(SUCCEEDED(langBtn->GetInfo(&lbInfo)) && std::wstring(lbInfo.szDescription) == L"KeyKey Mode",
               "LangBarButton::GetInfo returns KeyKey Mode");
        Expect((lbInfo.dwStyle & TF_LBI_STYLE_BTN_BUTTON) != 0 &&
               (lbInfo.dwStyle & TF_LBI_STYLE_BTN_MENU) == 0 &&
               (lbInfo.dwStyle & TF_LBI_STYLE_SHOWNINTRAY) != 0,
               "LangBarButton::GetInfo exposes TF_LBI_STYLE_BTN_BUTTON | TF_LBI_STYLE_SHOWNINTRAY without conflicting BTN_MENU");
        BSTR lbTip = nullptr;
        Expect(SUCCEEDED(langBtn->GetTooltipString(&lbTip)) && lbTip != nullptr && std::wstring(lbTip) == L"KeyKey",
               "LangBarButton::GetTooltipString fallback returns KeyKey");
        if (lbTip) SysFreeString(lbTip);
        langBtn->Release();

        auto* uiElem = new KeyKeyCandidateUIElement();
        BSTR uiDesc = nullptr;
        Expect(SUCCEEDED(uiElem->GetDescription(&uiDesc)) && uiDesc != nullptr &&
               std::wstring(uiDesc) == L"KeyKey Candidate List",
               "CandidateUIElement::GetDescription returns KeyKey Candidate List");
        if (uiDesc) SysFreeString(uiDesc);
        uiElem->Release();

        // Work-area clamping check
        RECT bottomEdge = {50, 99999, 52, 100020};
        POINT clamped = ClampPopupToMonitorWorkArea(bottomEdge, 200, 180, 6);
        Expect(clamped.y < 99999, "Popup clamping keeps candidate window inside monitor work area");
    }

    // 4. Verify TSF ApplyDisplayAttributesToRange ITfRange::ShiftEnd zero-overshoot & TF_HALTCOND clamping
    {
        MockTfProperty prop;
        MockTfContext ctx(&prop);
        auto* compRange = new MockTfRange(10, 14); // 4-char composition at document offset [10, 14]
        KeyKeyTextService::ApplyDisplayAttributesToRange(
            1, &ctx, compRange, 101, 202, {{2, 2}, {3, 5}});
        compRange->Release();

        Expect(prop.recorded.size() == 3, "ApplyDisplayAttributesToRange records 1 dotted + 2 solid attribute spans");
        if (prop.recorded.size() == 3) {
            Expect(prop.recorded[0].start == 10 && prop.recorded[0].end == 14 && prop.recorded[0].atom == 101,
                   "Dotted input attribute covers exact composition range [10, 14]");
            Expect(prop.recorded[1].start == 12 && prop.recorded[1].end == 14 && prop.recorded[1].atom == 202,
                   "Solid target clause [2, +2] covers exact [12, 14] with zero ShiftEnd overshoot");
            Expect(prop.recorded[2].start == 13 && prop.recorded[2].end == 14 && prop.recorded[2].atom == 202,
                   "Out-of-bounds solid highlight [3, +5] clamps cleanly to [13, 14] via TF_HALTCOND");
        }
    }

    // 5. T1: Verify all TSF category GUIDs match Windows SDK msctf.h / uuid.lib constants
    {
        Expect(IsEqualGUID(kGUID_TFCAT_TIPCAP_UIELEMENTENABLED, GUID_TFCAT_TIPCAP_UIELEMENTENABLED) != FALSE &&
               IsEqualGUID(kGUID_TFCAT_TIPCAP_UIELEMENTENABLED, GUID_TFCAT_TIPCAP_SECUREMODE) == FALSE,
               "kGUID_TFCAT_TIPCAP_UIELEMENTENABLED equals SDK GUID_TFCAT_TIPCAP_UIELEMENTENABLED (49D2F9CF)");
        Expect(IsEqualGUID(kGUID_TFCAT_TIPCAP_INPUTMODECOMPARTMENT, GUID_TFCAT_TIPCAP_INPUTMODECOMPARTMENT) != FALSE &&
               IsEqualGUID(kGUID_TFCAT_TIPCAP_INPUTMODECOMPARTMENT, GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION) == FALSE,
               "kGUID_TFCAT_TIPCAP_INPUTMODECOMPARTMENT equals SDK GUID_TFCAT_TIPCAP_INPUTMODECOMPARTMENT (CCF05DD7)");
        Expect(IsEqualGUID(kGUID_TFCAT_TIP_KEYBOARD, GUID_TFCAT_TIP_KEYBOARD) != FALSE &&
               IsEqualGUID(kGUID_TFCAT_TIPCAP_COMLESS, GUID_TFCAT_TIPCAP_COMLESS) != FALSE &&
               IsEqualGUID(kGUID_TFCAT_DISPLAYATTRIBUTEPROVIDER, GUID_TFCAT_DISPLAYATTRIBUTEPROVIDER) != FALSE &&
               IsEqualGUID(kGUID_TFCAT_TIPCAP_IMMERSIVESUPPORT, GUID_TFCAT_TIPCAP_IMMERSIVESUPPORT) != FALSE &&
               IsEqualGUID(kGUID_TFCAT_TIPCAP_SYSTRAYSUPPORT, GUID_TFCAT_TIPCAP_SYSTRAYSUPPORT) != FALSE,
               "Remaining TSF category GUIDs match Windows SDK definitions");
    }

    // 6. T2 + T9f + T5: Verify repeated popup destroy/recreate class reuse, horizontal candidate wrapping, and 18-category symbol tab paging
    {
        HINSTANCE hInst = GetModuleHandleW(nullptr);
        RECT caret = {120, 120, 122, 144};

        CandidateWindow cw;
        Expect(cw.ensureCreated(hInst) && cw.hwnd() != nullptr, "CandidateWindow cycle 1 creation");
        cw.destroy();
        Expect(cw.ensureCreated(hInst) && cw.hwnd() != nullptr, "CandidateWindow cycle 2 recreation reuses registered class");

        // Horizontal candidate multi-row wrapping within constrained work-area width (T9f)
        CandidateWindowData wrapData;
        wrapData.horizontal = true;
        wrapData.fontSizePt = 28;
        wrapData.maxWorkWidthPx = 420;
        wrapData.pageCount = 2;
        wrapData.currentPage = 0;
        wrapData.candidates = {
            L"\u9999\u6E2F\u4E2D\u74B0", L"\u4E5D\u9F8D\u65FA\u89D2", L"\u9285\u947C\u7063\u7AD9",
            L"\u5C16\u6C99\u5480\u78BC", L"\u6C99\u7530\u65B0\u5E02", L"\u8343\u7063\u5EE3\u5834",
            L"\u5C6F\u9580\u516C\u5712", L"\u8D64\u9C72\u89D2\u6A5F", L"\u555F\u5FB7\u90F5\u8F2A"
        };
        size_t clickedCandIdx = 999;
        cw.setCallbacks([&](size_t idx) { clickedCandIdx = idx; }, nullptr);
        cw.updateAndShow(wrapData, caret);
        RECT cwClient = {};
        GetClientRect(cw.hwnd(), &cwClient);
        int cwWidth = cwClient.right - cwClient.left;
        int cwHeight = cwClient.bottom - cwClient.top;
        Expect(cwWidth <= 420, "Wrapped horizontal CandidateWindow stays within work-area width");
        Expect(cw.itemRects().size() == 9 && cw.itemRects().back().top > cw.itemRects().front().top,
               "Horizontal CandidateWindow wraps overflow candidates onto multiple rows");
        bool allRectsInside = true;
        for (const auto& ir : cw.itemRects()) {
            if (ir.left < 0 || ir.top < 0 || ir.right > cwWidth || ir.bottom > cwHeight) {
                allRectsInside = false;
            }
        }
        Expect(allRectsInside, "Every wrapped horizontal candidate rect fits inside popup client bounds");
        const RECT& lastCandRect = cw.itemRects().back();
        LPARAM candClickPt = MAKELPARAM((lastCandRect.left + lastCandRect.right) / 2,
                                        (lastCandRect.top + lastCandRect.bottom) / 2);
        SendMessageW(cw.hwnd(), WM_LBUTTONUP, 0, candClickPt);
        Expect(clickedCandIdx == 8, "Wrapped horizontal candidate on trailing row is mouse-clickable");
        cw.destroy();

        NotifyWindow nw;
        Expect(nw.ensureCreated(hInst) && nw.hwnd() != nullptr, "NotifyWindow cycle 1 creation");
        nw.destroy();
        Expect(nw.ensureCreated(hInst) && nw.hwnd() != nullptr, "NotifyWindow cycle 2 recreation reuses registered class");
        nw.destroy();

        SymbolWindow sw;
        Expect(sw.ensureCreated(hInst) && sw.hwnd() != nullptr, "SymbolWindow cycle 1 creation");
        sw.destroy();
        Expect(sw.ensureCreated(hInst) && sw.hwnd() != nullptr, "SymbolWindow cycle 2 recreation reuses registered class");

        // 18 symbol categories dropdown + 10x4 grid + Emoji list paging (T5)
        std::vector<KeyKeySymbolCategory> cats(18);
        for (size_t i = 0; i < cats.size(); ++i) {
            cats[i].name = L"\u985E" + std::to_wstring(i + 1);
            cats[i].isButtonList = true;
            cats[i].items = {L"[" + std::to_wstring(i + 1) + L"]"};
        }
        std::wstring chosenSymbol;
        sw.setOnSymbolSelected([&](const std::wstring& sym) { chosenSymbol = sym; });
        sw.show(cats, caret, "Dark");
        Expect(sw.isVisible() && sw.categoryDropdownRect().right > sw.categoryDropdownRect().left,
               "SymbolWindow shows full-width category dropdown for 18 categories");

        sw.selectCategory(17, false);
        Expect(sw.selectedCategory() == 17 && !sw.itemRects().empty(),
               "Selecting 18th category selects category 17 and lays out its items");
        if (!sw.itemRects().empty()) {
            RECT item0 = sw.itemRects()[0];
            SendMessageW(sw.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON,
                         MAKELPARAM((item0.left + item0.right) / 2, (item0.top + item0.bottom) / 2));
            SendMessageW(sw.hwnd(), WM_LBUTTONUP, 0,
                         MAKELPARAM((item0.left + item0.right) / 2, (item0.top + item0.bottom) / 2));
            Expect(chosenSymbol == L"[18]" && sw.isVisible(),
                   "Clicking symbol in 18th category emits expected item and stays open");
        }

        // Built-in cooked KeyKeyLexicon.klm SymbolWindow 10x4 grid & Emoji list paging:
        // - Greek (48 items) pages across 40 items/page (page 2 reaches index 47 = ω)
        // - Hiragana (87 items) pages across 40 items/page (page 3 reaches index 86 = ゞ)
        // - Emoticons (74 items) scrolls in list mode & commits via [Send] button
        KeyKeyEngineRuntime cookedRt(dataDir, (tempUser / "sym_paging").wstring(), "zh_HK", false);
        auto realCats = cookedRt.symbolCategories();
        size_t greekIdx = realCats.size();
        size_t hiraIdx = realCats.size();
        size_t emojiIdx = realCats.size();
        for (size_t i = 0; i < realCats.size(); ++i) {
            if (realCats[i].name == L"\u5E0C\u81D8\u5B57\u6BCD") {
                greekIdx = i;
            } else if (realCats[i].name == L"\u5E73\u5047\u540D") {
                hiraIdx = i;
            } else if (realCats[i].name == L"\u984F\u6587\u5B57") {
                emojiIdx = i;
            }
        }
        Expect(greekIdx < realCats.size() && realCats[greekIdx].items.size() == 48,
               "Cooked KeyKeyLexicon.klm contains 48 Greek symbol buttons");
        Expect(hiraIdx < realCats.size() && realCats[hiraIdx].items.size() == 87,
               "Cooked KeyKeyLexicon.klm contains 87 Hiragana symbol buttons");
        Expect(emojiIdx < realCats.size() && realCats[emojiIdx].items.size() == 74,
               "Cooked KeyKeyLexicon.klm contains 74 canned emoticons");

        if (greekIdx < realCats.size()) {
            chosenSymbol.clear();
            sw.show(realCats, caret, "Light");
            sw.selectCategory(greekIdx, false);
            Expect(sw.selectedCategory() == greekIdx && sw.itemsPerPage() == 40 &&
                   sw.nextItemPageRect().right > sw.nextItemPageRect().left,
                   "Greek category (48 items) renders compact 10x4 grid with pager");
            RECT nextItemBtn = sw.nextItemPageRect();
            SendMessageW(sw.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM((nextItemBtn.left + nextItemBtn.right) / 2, (nextItemBtn.top + nextItemBtn.bottom) / 2));
            SendMessageW(sw.hwnd(), WM_LBUTTONUP, 0, MAKELPARAM((nextItemBtn.left + nextItemBtn.right) / 2, (nextItemBtn.top + nextItemBtn.bottom) / 2));
            const auto& visGreek = sw.visibleItemIndices();
            Expect(visGreek.size() == 8 && visGreek.front() == 40 && visGreek.back() == 47,
                   "Greek page 2 reaches trailing indices 40..47");
            if (!sw.itemRects().empty()) {
                RECT lastGreek = sw.itemRects().back();
                SendMessageW(sw.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM((lastGreek.left + lastGreek.right) / 2, (lastGreek.top + lastGreek.bottom) / 2));
                SendMessageW(sw.hwnd(), WM_LBUTTONUP, 0, MAKELPARAM((lastGreek.left + lastGreek.right) / 2, (lastGreek.top + lastGreek.bottom) / 2));
                Expect(chosenSymbol == L"\u03C9", "Clicking final Greek item emits ω");
            }
        }

        if (hiraIdx < realCats.size()) {
            chosenSymbol.clear();
            sw.show(realCats, caret, "Light");
            sw.selectCategory(hiraIdx, false);
            Expect(sw.selectedCategory() == hiraIdx &&
                   sw.nextItemPageRect().right > sw.nextItemPageRect().left &&
                   sw.itemsPerPage() == 40,
                   "Hiragana category (87 items) displays 10x4 pager with 40 items per page");
            for (int p = 0; p < 2; ++p) {
                RECT nextItemBtn = sw.nextItemPageRect();
                SendMessageW(sw.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM((nextItemBtn.left + nextItemBtn.right) / 2, (nextItemBtn.top + nextItemBtn.bottom) / 2));
                SendMessageW(sw.hwnd(), WM_LBUTTONUP, 0, MAKELPARAM((nextItemBtn.left + nextItemBtn.right) / 2, (nextItemBtn.top + nextItemBtn.bottom) / 2));
            }
            const auto& visHira = sw.visibleItemIndices();
            Expect(visHira.size() == 7 && visHira.front() == 80 && visHira.back() == 86,
                   "Clicking next item page twice in Hiragana reaches trailing items (indices 80..86)");
            if (!sw.itemRects().empty()) {
                RECT lastHira = sw.itemRects().back();
                SendMessageW(sw.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM((lastHira.left + lastHira.right) / 2, (lastHira.top + lastHira.bottom) / 2));
                SendMessageW(sw.hwnd(), WM_LBUTTONUP, 0, MAKELPARAM((lastHira.left + lastHira.right) / 2, (lastHira.top + lastHira.bottom) / 2));
                Expect(chosenSymbol == realCats[hiraIdx].items.back(),
                       "Clicking paged final Hiragana item emits trailing character (ゞ)");
            }
        }

        if (emojiIdx < realCats.size()) {
            chosenSymbol.clear();
            sw.show(realCats, caret, "Dark");
            sw.selectCategory(emojiIdx, false);
            Expect(sw.selectedCategory() == emojiIdx && sw.itemsPerPage() >= 4 &&
                   sw.sendButtonRect().right > sw.sendButtonRect().left,
                   "Emoticons category (74 items) uses scrollable list mode with [Send] button");
            for (int w = 0; w < 30; ++w) {
                SendMessageW(sw.hwnd(), WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(static_cast<short>(-WHEEL_DELTA))), 0);
            }
            const auto& visEmoji = sw.visibleItemIndices();
            Expect(!visEmoji.empty() && visEmoji.back() == 73,
                   "WM_MOUSEWHEEL scrolling reaches final emoticon row (index 73)");
            if (!sw.itemRects().empty()) {
                RECT lastEmoji = sw.itemRects().back();
                SendMessageW(sw.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM((lastEmoji.left + lastEmoji.right) / 2, (lastEmoji.top + lastEmoji.bottom) / 2));
                SendMessageW(sw.hwnd(), WM_LBUTTONUP, 0, MAKELPARAM((lastEmoji.left + lastEmoji.right) / 2, (lastEmoji.top + lastEmoji.bottom) / 2));
                RECT sendBtn = sw.sendButtonRect();
                SendMessageW(sw.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM((sendBtn.left + sendBtn.right) / 2, (sendBtn.top + sendBtn.bottom) / 2));
                SendMessageW(sw.hwnd(), WM_LBUTTONUP, 0, MAKELPARAM((sendBtn.left + sendBtn.right) / 2, (sendBtn.top + sendBtn.bottom) / 2));
                Expect(chosenSymbol == realCats[emojiIdx].items.back(),
                       "Selecting final scrolled emoticon and clicking [Send] emits exact trailing emoticon");
            }
        }

        sw.destroy();
    }

    // 7. T9d & T9e: EditSession bad_alloc handling and DisplayAttribute Skip + SetAttributeInfo persistence
    {
        int badAllocCalls = 0;
        auto* throwingSession = new KeyKeyEditSession([&](TfEditCookie) -> HRESULT {
            ++badAllocCalls;
            throw std::bad_alloc();
        });
        Expect(throwingSession->DoEditSession(1) == E_OUTOFMEMORY && badAllocCalls == 1,
               "KeyKeyEditSession catches std::bad_alloc and returns E_OUTOFMEMORY without retry");
        throwingSession->Release();

        auto* passthroughSession = new KeyKeyEditSession([](TfEditCookie) -> HRESULT {
            return E_ACCESSDENIED;
        });
        Expect(passthroughSession->DoEditSession(1) == E_ACCESSDENIED,
               "KeyKeyEditSession returns callback HRESULT unchanged");
        passthroughSession->Release();

        auto* service = new KeyKeyTextService();
        IEnumTfDisplayAttributeInfo* en = nullptr;
        Expect(SUCCEEDED(service->EnumDisplayAttributeInfo(&en)) && en != nullptr,
               "EnumDisplayAttributeInfo created for Skip tests");
        if (en) {
            Expect(en->Skip(2) == S_OK, "DisplayAttribute Skip(2) from index 0 returns S_OK");
            ITfDisplayAttributeInfo* item = nullptr;
            ULONG fetched = 0;
            Expect(en->Next(1, &item, &fetched) == S_FALSE && fetched == 0,
                   "Next after Skip(2) returns S_FALSE with 0 items");
            en->Reset();
            Expect(en->Skip(1) == S_OK, "DisplayAttribute Skip(1) returns S_OK");
            Expect(en->Skip(ULONG_MAX) == S_FALSE,
                   "DisplayAttribute Skip(ULONG_MAX) from index 1 avoids unsigned overflow and returns S_FALSE");
            Expect(en->Next(1, &item, &fetched) == S_FALSE && fetched == 0,
                   "Index remains at end (2) after Skip(ULONG_MAX)");
            en->Release();
        }

        ITfDisplayAttributeInfo* info1 = nullptr;
        Expect(SUCCEEDED(service->GetDisplayAttributeInfo(GUID_KeyKeyDisplayAttrInput, &info1)) && info1 != nullptr,
               "GetDisplayAttributeInfo returns input attribute");
        if (info1) {
            TF_DISPLAYATTRIBUTE custom = KeyKeyDisplayAttributeInfo::InputDefaultAttribute();
            custom.lsStyle = TF_LS_DASH;
            custom.fBoldLine = TRUE;
            Expect(SUCCEEDED(info1->SetAttributeInfo(&custom)), "SetAttributeInfo succeeds");

            ITfDisplayAttributeInfo* info2 = nullptr;
            Expect(SUCCEEDED(service->GetDisplayAttributeInfo(GUID_KeyKeyDisplayAttrInput, &info2)) && info2 != nullptr,
                   "Fresh GetDisplayAttributeInfo succeeds");
            if (info2) {
                TF_DISPLAYATTRIBUTE readBack = {};
                Expect(SUCCEEDED(info2->GetAttributeInfo(&readBack)) &&
                       readBack.lsStyle == TF_LS_DASH && readBack.fBoldLine == TRUE,
                       "SetAttributeInfo customization persists across fresh GetDisplayAttributeInfo lookups");
                info2->Release();
            }

            IEnumTfDisplayAttributeInfo* enCheck = nullptr;
            if (SUCCEEDED(service->EnumDisplayAttributeInfo(&enCheck)) && enCheck) {
                ITfDisplayAttributeInfo* enumerated[2] = {};
                ULONG fetched = 0;
                if (SUCCEEDED(enCheck->Next(2, enumerated, &fetched)) && fetched == 2) {
                    TF_DISPLAYATTRIBUTE enumAttr0 = {}, enumAttr1 = {};
                    enumerated[0]->GetAttributeInfo(&enumAttr0);
                    enumerated[1]->GetAttributeInfo(&enumAttr1);
                    Expect(enumAttr0.lsStyle == TF_LS_DASH && enumAttr1.lsStyle == TF_LS_SOLID,
                           "SetAttributeInfo customization is visible in EnumDisplayAttributeInfo without affecting target attribute");
                    for (ULONG i = 0; i < fetched; ++i) enumerated[i]->Release();
                }
                enCheck->Release();
            }

            Expect(SUCCEEDED(info1->Reset()), "DisplayAttribute Reset succeeds");
            ITfDisplayAttributeInfo* info3 = nullptr;
            if (SUCCEEDED(service->GetDisplayAttributeInfo(GUID_KeyKeyDisplayAttrInput, &info3)) && info3) {
                TF_DISPLAYATTRIBUTE restored = {};
                Expect(SUCCEEDED(info3->GetAttributeInfo(&restored)) &&
                       restored.lsStyle == TF_LS_DOT && restored.fBoldLine == FALSE,
                       "DisplayAttribute Reset restores default TF_LS_DOT across fresh lookups");
                info3->Release();
            }
            info1->Release();
        }
        service->Release();
    }

    // 8. T8: Verify Registrar growing path helper, same-bitness upgrade rollback, and idempotent/error unregister under HKCU
    {
        std::wstring selfPath;
        Expect(SUCCEEDED(GetModuleFullPath(nullptr, selfPath)) && !selfPath.empty(),
               "GetModuleFullPath retrieves current executable path cleanly");

        std::wstring testSubkey = L"Software\\KeyKeyWin_RegistrarTest_" + std::to_wstring(GetCurrentProcessId());
        HKEY hTestRoot = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, testSubkey.c_str(), 0, nullptr,
                            REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS, nullptr, &hTestRoot, nullptr) == ERROR_SUCCESS) {
            std::wstring priorLongPath = L"C:\\Program Files\\KeyKeyWin\\";
            while (priorLongPath.size() <= MAX_PATH + 40) {
                priorLongPath += L"LongSubdirectorySegment\\";
            }
            priorLongPath += L"KeyKeyTSF64.dll";

            Expect(SUCCEEDED(RegisterTextServiceAtRoot(hTestRoot, priorLongPath, [](const std::wstring&) { return S_OK; })),
                   "RegisterTextServiceAtRoot writes >MAX_PATH InprocServer32 path without truncation");

            // Simulate failed same-bitness upgrade to a different DLL path -> must restore priorLongPath!
            std::wstring brokenUpgradePath = L"D:\\BrokenUpgrade\\KeyKeyTSF64.dll";
            HRESULT hrFailedUpgrade = RegisterTextServiceAtRoot(
                hTestRoot, brokenUpgradePath, [](const std::wstring&) { return E_ACCESSDENIED; });
            Expect(hrFailedUpgrade == E_ACCESSDENIED,
                   "RegisterTextServiceAtRoot propagates TSF registration failure");

            wchar_t guidBuf[64] = {};
            StringFromGUID2(CLSID_KeyKeyTextService, guidBuf, ARRAYSIZE(guidBuf));
            std::wstring inprocSub = std::wstring(L"CLSID\\") + guidBuf + L"\\InprocServer32";
            HKEY hInproc = nullptr;
            std::wstring restoredPath;
            std::wstring restoredModel;
            if (RegOpenKeyExW(hTestRoot, inprocSub.c_str(), 0, KEY_READ, &hInproc) == ERROR_SUCCESS) {
                std::vector<wchar_t> buf(priorLongPath.size() + 16, L'\0');
                DWORD cb = static_cast<DWORD>(buf.size() * sizeof(wchar_t));
                if (RegQueryValueExW(hInproc, nullptr, nullptr, nullptr, reinterpret_cast<LPBYTE>(buf.data()), &cb) == ERROR_SUCCESS) {
                    restoredPath.assign(buf.data());
                }
                wchar_t modelBuf[64] = {};
                DWORD cbModel = sizeof(modelBuf);
                if (RegQueryValueExW(hInproc, L"ThreadingModel", nullptr, nullptr, reinterpret_cast<LPBYTE>(modelBuf), &cbModel) == ERROR_SUCCESS) {
                    restoredModel.assign(modelBuf);
                }
                RegCloseKey(hInproc);
            }
            Expect(restoredPath == priorLongPath && restoredModel == L"Apartment",
                   "Failed same-bitness upgrade restores previous >MAX_PATH InprocServer32 registration intact");

            Expect(FAILED(UnregisterComServerAtRoot(nullptr)),
                   "UnregisterComServerAtRoot propagates substantive cleanup error on invalid registry handle");
            Expect(UnregisterComServerAtRoot(hTestRoot) == S_OK, "First UnregisterComServerAtRoot removes CLSID tree");
            Expect(UnregisterComServerAtRoot(hTestRoot) == S_OK, "Second UnregisterComServerAtRoot treats absent CLSID as S_OK");

            // Verify UnregisterTsfTipTreeAtRoot deletes orphan SOFTWARE\Microsoft\CTF\TIP\{CLSID} skeletons cleanly
            std::wstring tipBase = std::wstring(L"SOFTWARE\\Microsoft\\CTF\\TIP\\") + guidBuf;
            std::wstring tipLang = tipBase + L"\\LanguageProfile\\0x00000c04";
            std::wstring tipCat = tipBase + L"\\Category";
            HKEY hTmp = nullptr;
            LONG langCreateRc = RegCreateKeyExW(hTestRoot, tipLang.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &hTmp, nullptr);
            if (hTmp) {
                RegCloseKey(hTmp);
                hTmp = nullptr;
            }
            LONG catCreateRc = RegCreateKeyExW(hTestRoot, tipCat.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &hTmp, nullptr);
            if (hTmp) {
                RegCloseKey(hTmp);
                hTmp = nullptr;
            }
            Expect(langCreateRc == ERROR_SUCCESS && catCreateRc == ERROR_SUCCESS,
                   "Fixture created populated CTF\\TIP\\{CLSID} LanguageProfile and Category subkeys");
            Expect(FAILED(UnregisterTsfTipTreeAtRoot(nullptr)),
                   "UnregisterTsfTipTreeAtRoot rejects null registry handle");
            Expect(UnregisterTsfTipTreeAtRoot(hTestRoot) == S_OK,
                   "First UnregisterTsfTipTreeAtRoot removes CTF\\TIP\\{CLSID} skeleton tree");
            HKEY hCheckTip = nullptr;
            LONG tipCheckRc = RegOpenKeyExW(hTestRoot, tipBase.c_str(), 0, KEY_READ, &hCheckTip);
            if (hCheckTip) RegCloseKey(hCheckTip);
            Expect(tipCheckRc == ERROR_FILE_NOT_FOUND || tipCheckRc == ERROR_PATH_NOT_FOUND,
                   "CTF\\TIP\\{CLSID} skeleton tree no longer exists after UnregisterTsfTipTreeAtRoot");
            Expect(UnregisterTsfTipTreeAtRoot(hTestRoot) == S_OK,
                   "Second UnregisterTsfTipTreeAtRoot treats absent CTF\\TIP tree as S_OK");

            // Wave 2B B-17: Verify explicit KEY_WOW64_64KEY CTF\TIP\{CLSID} tree creation & removal
            // works cleanly from both x64 and x86 (WOW64) test binaries using a least-privilege KEY_READ root handle.
            HKEY hTip64 = nullptr;
            LONG create64Rc = RegCreateKeyExW(
                hTestRoot, tipLang.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                KEY_WRITE | KEY_WOW64_64KEY, nullptr, &hTip64, nullptr);
            if (hTip64) {
                RegCloseKey(hTip64);
                hTip64 = nullptr;
            }
            Expect(create64Rc == ERROR_SUCCESS,
                   "Wave 2B B-17: Created explicit KEY_WOW64_64KEY CTF\\TIP\\{CLSID} fixture");
            HKEY hTestRootReadOnly = nullptr;
            LONG roRootRc = RegOpenKeyExW(HKEY_CURRENT_USER, testSubkey.c_str(), 0, KEY_READ, &hTestRootReadOnly);
            Expect(roRootRc == ERROR_SUCCESS && hTestRootReadOnly != nullptr,
                   "Wave 2B B-17: Opened least-privilege KEY_READ root handle");
            Expect(UnregisterTsfTipTreeAtRoot(hTestRootReadOnly) == S_OK,
                   "Wave 2B B-17: UnregisterTsfTipTreeAtRoot deletes KEY_WOW64_64KEY CTF\\TIP tree via KEY_READ root handle");
            if (hTestRootReadOnly) RegCloseKey(hTestRootReadOnly);
            HKEY hCheckTip64 = nullptr;
            LONG check64Rc = RegOpenKeyExW(hTestRoot, tipBase.c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &hCheckTip64);
            if (hCheckTip64) RegCloseKey(hCheckTip64);
            Expect(check64Rc == ERROR_FILE_NOT_FOUND || check64Rc == ERROR_PATH_NOT_FOUND,
                   "Wave 2B B-17: KEY_WOW64_64KEY CTF\\TIP tree completely removed (zero residue on x86/x64)");

            // Wave 2B B-18: Verify isolated Classes root registration/unregistration works through a
            // least-privilege KEY_READ parent handle (mirroring TrustedInstaller HKLM\SOFTWARE\Classes)
            // and is unaffected by a separate conflicting shadow Classes root (HKCU\Software\Classes).
            HKEY hMachineSimInit = nullptr;
            HKEY hMachineSimRo = nullptr;
            HKEY hShadowSim = nullptr;
            if (RegCreateKeyExW(hTestRoot, L"MachineClassesSim\\CLSID", 0, nullptr, REG_OPTION_NON_VOLATILE,
                                KEY_WRITE, nullptr, &hMachineSimInit, nullptr) == ERROR_SUCCESS &&
                RegOpenKeyExW(hTestRoot, L"MachineClassesSim", 0, KEY_READ, &hMachineSimRo) == ERROR_SUCCESS &&
                RegCreateKeyExW(hTestRoot, L"ShadowHkcuClassesSim", 0, nullptr, REG_OPTION_NON_VOLATILE,
                                KEY_ALL_ACCESS, nullptr, &hShadowSim, nullptr) == ERROR_SUCCESS) {
                Expect(SUCCEEDED(RegisterTextServiceAtRoot(hShadowSim, L"C:\\Shadow\\StaleKeyKeyTSF.dll",
                                                           [](const std::wstring&) { return S_OK; })),
                       "Wave 2B B-18: Seeded conflicting shadow Classes registration");
                Expect(SUCCEEDED(RegisterTextServiceAtRoot(hMachineSimRo, L"C:\\Program Files\\KeyKeyWin\\runtime-new\\KeyKeyTSF64.dll",
                                                           [](const std::wstring&) { return S_OK; })),
                       "Wave 2B B-18: Machine Classes registration succeeds via KEY_READ parent handle independently of shadow root");
                Expect(UnregisterComServerAtRoot(hMachineSimRo) == S_OK,
                       "Wave 2B B-18: UnregisterComServerAtRoot removes machine Classes CLSID cleanly via KEY_READ parent handle");
                HKEY hShadowCheck = nullptr;
                LONG shadowCheckRc = RegOpenKeyExW(hShadowSim, inprocSub.c_str(), 0, KEY_READ, &hShadowCheck);
                if (hShadowCheck) RegCloseKey(hShadowCheck);
                Expect(shadowCheckRc == ERROR_SUCCESS,
                       "Wave 2B B-18: Explicit machine Classes unregistration leaves unrelated shadow root isolated");
            }
            if (hMachineSimInit) RegCloseKey(hMachineSimInit);
            if (hMachineSimRo) RegCloseKey(hMachineSimRo);
            if (hShadowSim) RegCloseKey(hShadowSim);

            RegCloseKey(hTestRoot);
        }
        RegDeleteTreeW(HKEY_CURRENT_USER, testSubkey.c_str());
    }

    // 9. T6 + T9b + T9c + T4 + T7a/T7b/T7c/T7d + T9a: End-to-end KeyKeyTextService lifecycle & edit-session tests
    {
        MockThreadMgr tm;

        // T6: ActivateEx must fail before advising sinks when KeyKey.db is missing/invalid, and recover once fixed
        std::filesystem::path badDataDir = tempUser / "empty_bad_data";
        std::filesystem::create_directories(badDataDir, ec);
        SetEnvironmentVariableW(L"KEYKEYWIN_DATA_DIR", badDataDir.wstring().c_str());
        {
            auto* badSvc = new KeyKeyTextService();
            HRESULT hrBad = badSvc->ActivateEx(&tm, 1, 0);
            Expect(FAILED(hrBad) && tm.threadMgrSinkCount == 0 && tm.keyEventSinkCount == 0,
                   "ActivateEx fails with E_FAIL before advising sinks when KeyKey.db is missing");
            badSvc->Release();
        }
        SetEnvironmentVariableW(L"KEYKEYWIN_DATA_DIR", dataDir.c_str());

        // T9b & T9c: UILess / Secure mode gating
        {
            auto* uiLessSvc = new KeyKeyTextService();
            Expect(SUCCEEDED(uiLessSvc->ActivateEx(&tm, 1, TF_TMF_UIELEMENTENABLEDONLY)),
                   "ActivateEx succeeds after restoring valid KEYKEYWIN_DATA_DIR (failed runtime was released)");
            Expect(!uiLessSvc->isSymbolPickerAvailable() && !tm.hasPreservedKey(GUID_KeyKeyPreservedKey_Symbol),
                   "UILess mode omits Ctrl+Alt+, preserved key when SymbolWindow is unavailable");

            BYTE savedKeys[256] = {};
            GetKeyboardState(savedKeys);
            BYTE ctrlAltKeys[256] = {};
            ctrlAltKeys[VK_CONTROL] = 0x80;
            ctrlAltKeys[VK_MENU] = 0x80;
            SetKeyboardState(ctrlAltKeys);
            BOOL eaten = TRUE;
            uiLessSvc->OnTestKeyDown(nullptr, VK_OEM_COMMA, 0, &eaten);
            Expect(eaten == FALSE, "UILess OnTestKeyDown does not eat Ctrl+Alt+,");
            eaten = TRUE;
            uiLessSvc->OnKeyDown(nullptr, VK_OEM_COMMA, 0, &eaten);
            Expect(eaten == FALSE, "UILess OnKeyDown does not eat Ctrl+Alt+,");
            SetKeyboardState(savedKeys);

            if (tm.activeLangBarItem) {
                ITfLangBarItemButton* lbBtn = nullptr;
                if (SUCCEEDED(tm.activeLangBarItem->QueryInterface(IID_ITfLangBarItemButton, reinterpret_cast<void**>(&lbBtn))) && lbBtn) {
                    MockTfMenu menu;
                    Expect(SUCCEEDED(lbBtn->InitMenu(&menu)), "LangBarButton::InitMenu succeeds in UILess mode");
                    bool foundGrayedSymbol = false;
                    for (const auto& mi : menu.items) {
                        if (mi.id == 1004) {
                            foundGrayedSymbol = ((mi.flags & TF_LBMENUF_GRAYED) != 0);
                        }
                    }
                    Expect(foundGrayedSymbol, "LangBarButton::InitMenu grays out symbol picker action in UILess mode");
                    lbBtn->Release();
                }
            }
            uiLessSvc->Deactivate();
            uiLessSvc->Release();

            auto* secureSvc = new KeyKeyTextService();
            Expect(SUCCEEDED(secureSvc->ActivateEx(&tm, 1, TF_TMF_SECUREMODE)), "ActivateEx succeeds in secure mode");
            Expect(secureSvc->Show(nullptr, kKeyKeyLangId, GUID_KeyKeyProfile) == E_ACCESSDENIED,
                   "ITfFnConfigure::Show propagates E_ACCESSDENIED failure in secure mode");
            secureSvc->Deactivate();
            secureSvc->Release();
        }

        // Desktop activation + T2 repeated Deactivate/Activate + T4 UIElement::Show(FALSE) + T7a/b/c/d + T9a
        {
            auto* svc = new KeyKeyTextService();
            Expect(SUCCEEDED(svc->ActivateEx(&tm, 1, 0)) && svc->isSymbolPickerAvailable() &&
                   tm.hasPreservedKey(GUID_KeyKeyPreservedKey_Symbol),
                   "Desktop ActivateEx enables symbol picker and registers Ctrl+Alt+, preserved key");
            svc->Deactivate();
            Expect(SUCCEEDED(svc->ActivateEx(&tm, 1, 0)) && svc->isSymbolPickerAvailable(),
                   "Second ActivateEx after Deactivate recreates popup windows cleanly");

            MockEditableTfContext editCtx;

            // T7b: StartComposition returning S_OK with null ITfComposition* automatically falls back
            //      to InputBufferWindow in desktop mode (preserving engine state & candidates) and commits via InsertTextAtSelection!
            editCtx.backend.rejectStartCompositionNullOk = true;
            KeyKeyStepResult rejectedStep;
            rejectedStep.handled = true;
            rejectedStep.composingText = L"\u4F60";
            rejectedStep.readingRangeUtf16 = {0, 1};
            rejectedStep.candidateVisible = true;
            rejectedStep.candidates = {L"\u4F60", L"\u59B3"};
            rejectedStep.allCandidates = rejectedStep.candidates;
            svc->engineSessionForTest()->handleOVKey('u', 0); // prime engine composition ("ㄧ")
            Expect(svc->engineSessionForTest()->isComposing(), "Engine session has active composition before StartComposition fallback");
            HRESULT hrReject = svc->applyStepResultForTest(&editCtx, rejectedStep);
            Expect(SUCCEEDED(hrReject) &&
                   svc->isUsingFloatingInputBufferForTest() &&
                   svc->inputBufferWindowForTest().isVisible() &&
                   svc->engineSessionForTest()->isComposing() &&
                   svc->candidateWindowForTest().isVisible(),
                   "Desktop StartComposition rejection falls back cleanly to InputBufferWindow + CandidateWindow");
            // Commit via floating buffer path -> inserts text at selection and hides InputBufferWindow
            KeyKeyStepResult commitAfterFallback;
            commitAfterFallback.handled = true;
            commitAfterFallback.committedText = L"\u4F60";
            size_t commitsBeforeFallback = editCtx.backend.committedHistory.size();
            Expect(SUCCEEDED(svc->applyStepResultForTest(&editCtx, commitAfterFallback)) &&
                   !svc->isUsingFloatingInputBufferForTest() &&
                   !svc->inputBufferWindowForTest().isVisible() &&
                   editCtx.backend.committedHistory.size() > commitsBeforeFallback &&
                   editCtx.backend.committedHistory.back() == L"\u4F60",
                   "Floating InputBufferWindow fallback commits via InsertTextAtSelection and hides cleanly");
            svc->engineSessionForTest()->clearComposition();
            editCtx.backend.rejectStartCompositionNullOk = false;

            // T4: UIElement::Show(FALSE) hides native CandidateWindow and persists across candidate updates
            KeyKeyStepResult candStep1;
            candStep1.handled = true;
            candStep1.composingText = L"\u4F60";
            candStep1.candidateVisible = true;
            candStep1.candidates = {L"\u4F60", L"\u59B3"};
            candStep1.allCandidates = candStep1.candidates;
            candStep1.candidatesPerPage = 8;
            candStep1.pageCount = 1;
            Expect(SUCCEEDED(svc->applyStepResultForTest(&editCtx, candStep1)) &&
                   svc->candidateWindowForTest().isVisible() &&
                   tm.activeUIElement != nullptr,
                   "Candidate presentation shows native CandidateWindow and begins UIElement");

            Expect(SUCCEEDED(tm.activeUIElement->Show(FALSE)) && !svc->candidateWindowForTest().isVisible(),
                   "ITfUIElement::Show(FALSE) immediately hides native CandidateWindow");

            KeyKeyStepResult candStep2 = candStep1;
            candStep2.candidates = {L"\u4F60", L"\u59B3", L"\u64EC"};
            candStep2.allCandidates = candStep2.candidates;
            candStep2.highlightedCandidateIndex = 1;
            Expect(SUCCEEDED(svc->applyStepResultForTest(&editCtx, candStep2)), "Candidate update step succeeds");
            BOOL uiShown = TRUE;
            tm.activeUIElement->IsShown(&uiShown);
            UINT uiCount = 0;
            svc->candidateUIElementForTest()->GetCount(&uiCount);
            Expect(!svc->candidateWindowForTest().isVisible() && uiShown == FALSE && uiCount == 3,
                   "Subsequent candidate update preserves Show(FALSE) hidden window while publishing updated candidate list");

            Expect(SUCCEEDED(tm.activeUIElement->Show(TRUE)) && svc->candidateWindowForTest().isVisible(),
                   "ITfUIElement::Show(TRUE) re-shows native CandidateWindow with latest candidates");

            // T7d: Non-clearing actions (Shift+Space, Ctrl+Alt+S, Ctrl+Alt+,) mid-composition keep preedit & candidates intact
            for (const auto& im : svc->availableInputMethods()) {
                if (im.identifier.find("SmartMandarin") != std::string::npos) {
                    svc->selectInputMethodFromLangBar(im.identifier);
                    break;
                }
            }
            BYTE plainKeys[256] = {};
            svc->applyStepResultForTest(&editCtx, svc->engineSessionForTest()->handleVirtualKey('S', 0, plainKeys, false, false));
            svc->applyStepResultForTest(&editCtx, svc->engineSessionForTest()->handleVirtualKey('U', 0, plainKeys, false, false));
            svc->applyStepResultForTest(&editCtx, svc->engineSessionForTest()->handleVirtualKey('3', 0, plainKeys, false, false));
            KeyKeyStepResult ovPrime = svc->engineSessionForTest()->handleVirtualKey(VK_DOWN, 0, plainKeys, false, false);
            svc->applyStepResultForTest(&editCtx, ovPrime);
            Expect(svc->engineSessionForTest()->isComposing() &&
                   !editCtx.backend.currentComposingText.empty() &&
                   svc->candidateWindowForTest().isVisible(),
                   "Engine session primed with real SmartMandarin preedit and candidate popup for T7d");
            std::wstring preeditBefore = editCtx.backend.currentComposingText;
            int endCountBefore = editCtx.backend.endCompositionCount;
            BOOL preservedEaten = FALSE;
            svc->OnPreservedKey(&editCtx, GUID_KeyKeyPreservedKey_FullWidth, &preservedEaten);
            Expect(editCtx.backend.currentComposingText == preeditBefore &&
                   editCtx.backend.endCompositionCount == endCountBefore &&
                   svc->candidateWindowForTest().isVisible(),
                   "Shift+Space mid-composition preserves active preedit and candidate popup");
            svc->OnPreservedKey(&editCtx, GUID_KeyKeyPreservedKey_SimpToggle, &preservedEaten);
            Expect(editCtx.backend.currentComposingText == preeditBefore &&
                   editCtx.backend.endCompositionCount == endCountBefore &&
                   svc->candidateWindowForTest().isVisible(),
                   "Ctrl+Alt+S mid-composition preserves active preedit and candidate popup");
            svc->OnPreservedKey(&editCtx, GUID_KeyKeyPreservedKey_SymbolTable, &preservedEaten);
            Expect(editCtx.backend.currentComposingText == preeditBefore &&
                   editCtx.backend.endCompositionCount == endCountBefore &&
                   svc->candidateWindowForTest().isVisible() &&
                   svc->symbolWindowForTest().isVisible(),
                   "Ctrl+Alt+. mid-composition opens SymbolWindow while preserving active preedit and candidate popup");
            svc->OnPreservedKey(&editCtx, GUID_KeyKeyPreservedKey_Symbol, &preservedEaten);
            Expect(svc->punctuationKeyboardWindowForTest().isVisible(),
                   "Ctrl+Alt+, opens PunctuationKeyboardWindow");
            svc->OnPreservedKey(&editCtx, GUID_KeyKeyPreservedKey_Symbol, &preservedEaten);
            Expect(!svc->punctuationKeyboardWindowForTest().isVisible(),
                   "Second Ctrl+Alt+, toggles PunctuationKeyboardWindow closed");
            // Restore modes toggled above
            svc->OnPreservedKey(&editCtx, GUID_KeyKeyPreservedKey_FullWidth, &preservedEaten);
            svc->OnPreservedKey(&editCtx, GUID_KeyKeyPreservedKey_SimpToggle, &preservedEaten);

            // Close symbol popup on first Escape, dismiss candidates on second Escape, cancel preedit on third Escape
            BOOL escEaten = FALSE;
            svc->OnKeyDown(&editCtx, VK_ESCAPE, 0, &escEaten); // closes SymbolWindow
            svc->OnKeyDown(&editCtx, VK_ESCAPE, 0, &escEaten); // closes SmartMandarin candidate list
            svc->OnKeyDown(&editCtx, VK_ESCAPE, 0, &escEaten); // cancels composition preedit
            Expect(!svc->engineSessionForTest()->isComposing() &&
                   editCtx.backend.currentComposingText.empty() &&
                   !svc->candidateWindowForTest().isVisible(),
                   "Actual Escape cancellation still clears inline preedit and hides candidate popup");

            // T3: Verify LangBarButton left-click OnClick toggle and Win32 right-click popup menu builder
            if (tm.activeLangBarItem) {
                ITfLangBarItemButton* lbBtn = nullptr;
                if (SUCCEEDED(tm.activeLangBarItem->QueryInterface(IID_ITfLangBarItemButton, reinterpret_cast<void**>(&lbBtn))) && lbBtn) {
                    bool beforeAlpha = svc->isAlphanumericMode();
                    POINT pt = {};
                    RECT rc = {};
                    Expect(SUCCEEDED(lbBtn->OnClick(TF_LBI_CLK_LEFT, pt, &rc)) &&
                           svc->isAlphanumericMode() != beforeAlpha,
                           "LangBarButton left-click toggles alphanumeric mode cleanly");
                    lbBtn->OnClick(TF_LBI_CLK_LEFT, pt, &rc); // restore Chinese mode

                    auto* concreteBtn = static_cast<KeyKeyLangBarButton*>(lbBtn);
                    HMENU hPopup = concreteBtn->buildWin32PopupMenu();
                    int itemCount = hPopup ? GetMenuItemCount(hPopup) : -1;
                    Expect(hPopup != nullptr && itemCount >= 8,
                           "LangBarButton::buildWin32PopupMenu builds native Win32 tray context menu");
                    if (hPopup) {
                        MENUITEMINFOW prefInfo = {};
                        prefInfo.cbSize = sizeof(prefInfo);
                        prefInfo.fMask = MIIM_ID | MIIM_STATE;
                        Expect(GetMenuItemInfoW(hPopup, 1006, FALSE, &prefInfo) != FALSE,
                               "Win32 tray popup menu contains Preferences entry (ID 1006)");
                        DestroyMenu(hPopup);
                    }
                    lbBtn->Release();
                }
            }

            // Win11 async layout (TS_E_NOLAYOUT -> ITfTextLayoutSink::OnLayoutChange) and cursor-range GetTextExt
            {
                editCtx.backend.provideActiveView = true;
                editCtx.backend.returnNoLayout = false;
                editCtx.backend.layoutRect = RECT{410, 290, 412, 314};
                editCtx.backend.lastTextExtStart = -1;
                editCtx.backend.lastTextExtEnd = -1;

                KeyKeyStepResult cursorStep;
                cursorStep.handled = true;
                cursorStep.composingText = L"\u4F60\u597D\u53F0\u7063";
                cursorStep.cursorIndex = 2;
                cursorStep.candidateVisible = true;
                cursorStep.candidates = {L"\u53F0\u7063", L"\u81FA\u7063"};
                cursorStep.allCandidates = cursorStep.candidates;
                cursorStep.candidatesPerPage = 8;
                cursorStep.pageCount = 1;
                Expect(SUCCEEDED(svc->applyStepResultForTest(&editCtx, cursorStep)),
                       "Async-layout baseline step succeeds");
                Expect(editCtx.backend.lastTextExtStart == 2 && editCtx.backend.lastTextExtEnd == 2,
                       "GetTextExt queries exact caretRange at cursorIndex (2) instead of full compRange (0..4)");
                Expect(svc->hasValidCaretRectForTest() &&
                       svc->lastCaretRectForTest().left == 410 &&
                       svc->lastCaretRectForTest().top == 290,
                       "Measured GetTextExt updates m_lastCaretRect to (410, 290)");
                Expect(editCtx.layoutSink != nullptr,
                       "KeyKeyTextService advises ITfTextLayoutSink on active ITfContext");

                // Simulate Chromium / WinUI 3 returning TS_E_NOLAYOUT during DoEditSession
                editCtx.backend.returnNoLayout = true;
                cursorStep.cursorIndex = 3;
                Expect(SUCCEEDED(svc->applyStepResultForTest(&editCtx, cursorStep)),
                       "TS_E_NOLAYOUT during DoEditSession does not fail edit session");
                Expect(svc->lastCaretRectForTest().left == 410 && svc->lastCaretRectForTest().top == 290,
                       "TS_E_NOLAYOUT preserves last valid caret rect instead of overwriting with (0, 0) fallback");

                // Host finishes async layout and fires ITfTextLayoutSink::OnLayoutChange
                editCtx.backend.returnNoLayout = false;
                editCtx.backend.layoutRect = RECT{620, 440, 622, 464};
                if (editCtx.layoutSink) {
                    Expect(SUCCEEDED(editCtx.layoutSink->OnLayoutChange(&editCtx, TF_LC_CHANGE, nullptr)),
                           "ITfTextLayoutSink::OnLayoutChange succeeds");
                }
                Expect(svc->lastCaretRectForTest().left == 620 && svc->lastCaretRectForTest().top == 440,
                       "OnLayoutChange re-queries caretRange via TF_ES_READ and updates caret rect to (620, 440)");
                RECT candWinRc = {};
                if (svc->candidateWindowForTest().hwnd()) {
                    GetWindowRect(svc->candidateWindowForTest().hwnd(), &candWinRc);
                }
                Expect(svc->candidateWindowForTest().isVisible() && candWinRc.left > 0 && candWinRc.top > 0,
                       "CandidateWindow repositions cleanly on OnLayoutChange without pinning to (0, 0)");

                // Detached foreign composition termination must not clear current active composition or CandidateWindow
                {
                    EditableDocBackend detachedBackend;
                    auto* detachedComp = new MockTfComposition(&detachedBackend);
                    svc->OnCompositionTerminated(1, detachedComp);
                    detachedComp->Release();
                    Expect(svc->hasActiveCompositionForTest() && svc->candidateWindowForTest().isVisible(),
                           "OnCompositionTerminated for detached composition leaves active composition and CandidateWindow intact");
                }

                // Clean up composition before T7a tests below
                KeyKeyStepResult clearLayoutComp;
                clearLayoutComp.handled = true;
                svc->applyStepResultForTest(&editCtx, clearLayoutComp);
                editCtx.backend.provideActiveView = false;
            }

            // Re-establish an active inline composition so T7a tests commit replacement over an active m_composition
            KeyKeyStepResult reopenComp;
            reopenComp.handled = true;
            reopenComp.composingText = L"\u4F60\u597D";
            svc->applyStepResultForTest(&editCtx, reopenComp);
            endCountBefore = editCtx.backend.endCompositionCount;

            // T7a: Failed SetText on commit preserves pending commit and active composition; succeeded SetText never replays on SetSelection failure
            svc->engineSessionForTest()->clearComposition();
            editCtx.backend.failSetText = true;
            KeyKeyStepResult commitStep;
            commitStep.handled = true;
            commitStep.committedText = L"\u4F60\u597D";
            HRESULT hrCommitFail = svc->applyStepResultForTest(&editCtx, commitStep);
            Expect(FAILED(hrCommitFail) &&
                   svc->pendingCommitText() == L"\u4F60\u597D" &&
                   editCtx.backend.endCompositionCount == endCountBefore,
                   "Failed SetText preserves pending commit text without ending active composition");

            editCtx.backend.failSetText = false;
            editCtx.backend.failSetSelection = true;
            KeyKeyStepResult retryFlushStep;
            retryFlushStep.handled = true;
            HRESULT hrFlush = svc->applyStepResultForTest(&editCtx, retryFlushStep);
            Expect(SUCCEEDED(hrFlush) &&
                   svc->pendingCommitText().empty() &&
                   !editCtx.backend.committedHistory.empty() &&
                   editCtx.backend.committedHistory.back() == L"\u4F60\u597D" &&
                   editCtx.backend.endCompositionCount == endCountBefore + 1,
                   "Succeeded SetText marks text committed immediately even when SetSelection fails");
            editCtx.backend.failSetSelection = false;

            size_t commitsBeforeNoop = editCtx.backend.committedHistory.size();
            KeyKeyStepResult postFlushComposing;
            postFlushComposing.handled = true;
            postFlushComposing.composingText = L"\u3108";
            svc->applyStepResultForTest(&editCtx, postFlushComposing);
            KeyKeyStepResult cancelStep;
            cancelStep.handled = true;
            svc->applyStepResultForTest(&editCtx, cancelStep);
            // Note: MockTfComposition::EndComposition records non-empty composingText; cancelStep sets L"" before EndComposition so committedHistory count stays unchanged
            Expect(editCtx.backend.committedHistory.size() == commitsBeforeNoop,
                   "Committed text is never replayed on subsequent edit sessions");

            // T7c: Synchronous write blocked with TF_E_SYNCHRONOUS retains commit (U+3000) and commits via async fallback
            editCtx.backend.blockSyncAndQueueAsync = true;
            KeyKeyStepResult fwSpaceStep;
            fwSpaceStep.handled = true;
            fwSpaceStep.committedText = L"\u3000";
            HRESULT hrDeferred = svc->applyStepResultForTest(&editCtx, fwSpaceStep);
            Expect(hrDeferred == TF_S_ASYNC &&
                   svc->pendingCommitText() == L"\u3000" &&
                   editCtx.backend.queuedAsyncSessions.size() == 1,
                   "TF_E_SYNCHRONOUS retains U+3000 pending commit and queues TF_ES_ASYNCDONTCARE fallback");
            Expect(SUCCEEDED(editCtx.backend.drainOldestAsyncSession()) &&
                   svc->pendingCommitText().empty() &&
                   !editCtx.backend.committedHistory.empty() &&
                   editCtx.backend.committedHistory.back() == L"\u3000",
                   "Draining queued async edit session commits retained U+3000 cleanly");

            // T9a: Superseded deferred async candidate/page callback must not overwrite newer synchronous step
            KeyKeyStepResult staleAsyncStep;
            staleAsyncStep.handled = true;
            staleAsyncStep.composingText = L"\u820A\u9801";
            staleAsyncStep.candidateVisible = true;
            staleAsyncStep.candidates = {L"\u820A"};
            staleAsyncStep.allCandidates = staleAsyncStep.candidates;
            Expect(svc->applyStepResultForTest(&editCtx, staleAsyncStep) == TF_S_ASYNC &&
                   editCtx.backend.queuedAsyncSessions.size() == 1,
                   "Deferred page/composition step queued while synchronous lock is blocked");

            editCtx.backend.blockSyncAndQueueAsync = false;
            KeyKeyStepResult newerSyncStep;
            newerSyncStep.handled = true;
            newerSyncStep.composingText = L"\u65B0\u5B57";
            Expect(SUCCEEDED(svc->applyStepResultForTest(&editCtx, newerSyncStep)) &&
                   editCtx.backend.currentComposingText == L"\u65B0\u5B57",
                   "Newer synchronous edit applies immediately");

            Expect(SUCCEEDED(editCtx.backend.drainOldestAsyncSession()) &&
                   editCtx.backend.currentComposingText == L"\u65B0\u5B57" &&
                   !svc->candidateWindowForTest().isVisible(),
                   "Superseded async edit callback skips stale composition and candidate overwrite");

            svc->Deactivate();
            svc->Release();
        }

        // T9d: m_compositionContext COM ownership, OnPopContext/ensureActiveContext caret reset & context precedence
        {
            auto* svc2 = new KeyKeyTextService();
            Expect(SUCCEEDED(svc2->ActivateEx(&tm, 1, 0)),
                   "ActivateEx succeeds for transient composition context ownership test");

            MockEditableTfContext transientCtx;
            transientCtx.backend.provideActiveView = true;
            transientCtx.backend.layoutRect = RECT{120, 140, 122, 164};

            KeyKeyStepResult transientComp;
            transientComp.handled = true;
            transientComp.composingText = L"\u3105";
            Expect(SUCCEEDED(svc2->applyStepResultForTest(&transientCtx, transientComp)) &&
                   svc2->hasActiveCompositionForTest() &&
                   svc2->hasValidCaretRectForTest() &&
                   transientCtx.refCount() >= 3,
                   "Starting composition on transient context holds owned COM references for m_compositionContext and layout sink");

            Expect(SUCCEEDED(svc2->OnPopContext(&transientCtx)) &&
                   transientCtx.backend.endCompositionCount == 1 &&
                   !svc2->hasActiveCompositionForTest() &&
                   !svc2->hasValidCaretRectForTest() &&
                   transientCtx.refCount() == 1,
                   "OnPopContext ends transient composition, resets caret validity, and releases all COM references cleanly");

            MockEditableTfContext ctxA;
            ctxA.backend.provideActiveView = true;
            ctxA.backend.layoutRect = RECT{210, 230, 212, 254};
            MockEditableTfContext ctxB;

            Expect(SUCCEEDED(svc2->applyStepResultForTest(&ctxA, transientComp)) &&
                   svc2->hasActiveCompositionForTest() &&
                   svc2->hasValidCaretRectForTest() &&
                   ctxA.refCount() >= 3,
                   "Composition on ctxA acquires owned references and valid measured caret rect");

            BOOL eatenSwitch = FALSE;
            Expect(SUCCEEDED(svc2->OnTestKeyDown(&ctxB, 'A', 0, &eatenSwitch)) &&
                   ctxA.backend.endCompositionCount == 1 &&
                   !svc2->hasActiveCompositionForTest() &&
                   !svc2->hasValidCaretRectForTest() &&
                   ctxA.refCount() == 1,
                   "ensureActiveContext switching to ctxB ends ctxA composition via m_compositionContext precedence, resets caret validity, and releases ctxA");

            svc2->Deactivate();
            Expect(ctxB.refCount() == 1, "Deactivate releases remaining active/layout references on ctxB cleanly");
            svc2->Release();
        }
    }

    // 10. Real Windows 11 msctf.dll (CLSID_TF_ThreadMgr) Integration Suite:
    //     Live ActivateEx (forwarding ITfThreadMgr/ITfSource/ITfCompartmentMgr/ITfLangBarItemMgr/ITfUIElementMgr
    //     straight to real msctf.dll while adapting ITfKeystrokeMgr, which msctf.dll restricts to HKLM-registered TIP tokens),
    //     bidirectional OPENCLOSE + INPUTMODE_CONVERSION compartment events, and mid-composition focus switching
    //     across two real msctf.dll ITfDocumentMgr contexts.
    {
        class RealMsctfThreadMgrAdapter final : public ITfThreadMgr, public ITfKeystrokeMgr {
        public:
            explicit RealMsctfThreadMgrAdapter(ITfThreadMgr* inner) : m_inner(inner) {
                if (m_inner) m_inner->AddRef();
            }
            ~RealMsctfThreadMgrAdapter() {
                if (m_inner) m_inner->Release();
            }

            STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
                if (!ppv) return E_INVALIDARG;
                if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfThreadMgr)) {
                    *ppv = static_cast<ITfThreadMgr*>(this);
                    AddRef();
                    return S_OK;
                }
                if (IsEqualIID(riid, IID_ITfKeystrokeMgr)) {
                    *ppv = static_cast<ITfKeystrokeMgr*>(this);
                    AddRef();
                    return S_OK;
                }
                return m_inner ? m_inner->QueryInterface(riid, ppv) : E_NOINTERFACE;
            }
            STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
            STDMETHODIMP_(ULONG) Release() override {
                LONG c = InterlockedDecrement(&m_ref);
                if (c == 0) delete this;
                return static_cast<ULONG>(c);
            }

            // ITfThreadMgr -> direct pass-through to live msctf.dll
            STDMETHODIMP Activate(TfClientId* ptid) override { return m_inner->Activate(ptid); }
            STDMETHODIMP Deactivate() override { return m_inner->Deactivate(); }
            STDMETHODIMP CreateDocumentMgr(ITfDocumentMgr** ppdim) override { return m_inner->CreateDocumentMgr(ppdim); }
            STDMETHODIMP EnumDocumentMgrs(IEnumTfDocumentMgrs** ppEnum) override { return m_inner->EnumDocumentMgrs(ppEnum); }
            STDMETHODIMP GetFocus(ITfDocumentMgr** ppdimFocus) override { return m_inner->GetFocus(ppdimFocus); }
            STDMETHODIMP SetFocus(ITfDocumentMgr* pdimFocus) override { return m_inner->SetFocus(pdimFocus); }
            STDMETHODIMP AssociateFocus(HWND hwnd, ITfDocumentMgr* pdimNew, ITfDocumentMgr** ppdimPrev) override {
                return m_inner->AssociateFocus(hwnd, pdimNew, ppdimPrev);
            }
            STDMETHODIMP IsThreadFocus(BOOL* pfThreadFocus) override { return m_inner->IsThreadFocus(pfThreadFocus); }
            STDMETHODIMP GetFunctionProvider(REFCLSID clsid, ITfFunctionProvider** ppFuncProv) override {
                return m_inner->GetFunctionProvider(clsid, ppFuncProv);
            }
            STDMETHODIMP EnumFunctionProviders(IEnumTfFunctionProviders** ppEnum) override {
                return m_inner->EnumFunctionProviders(ppEnum);
            }
            STDMETHODIMP GetGlobalCompartment(ITfCompartmentMgr** ppCompMgr) override {
                return m_inner->GetGlobalCompartment(ppCompMgr);
            }

            // ITfKeystrokeMgr -> in-process stand-in (live msctf.dll requires HKLM-activated TIP TfClientId)
            STDMETHODIMP AdviseKeyEventSink(TfClientId, ITfKeyEventSink*, BOOL) override { return S_OK; }
            STDMETHODIMP UnadviseKeyEventSink(TfClientId) override { return S_OK; }
            STDMETHODIMP GetForeground(CLSID*) override { return E_NOTIMPL; }
            STDMETHODIMP TestKeyDown(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; }
            STDMETHODIMP TestKeyUp(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; }
            STDMETHODIMP KeyDown(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; }
            STDMETHODIMP KeyUp(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; }
            STDMETHODIMP GetPreservedKey(ITfContext*, const TF_PRESERVEDKEY*, GUID*) override { return E_NOTIMPL; }
            STDMETHODIMP IsPreservedKey(REFGUID, const TF_PRESERVEDKEY*, BOOL* pf) override { if (pf) *pf = FALSE; return S_OK; }
            STDMETHODIMP PreserveKey(TfClientId, REFGUID, const TF_PRESERVEDKEY*, const WCHAR*, ULONG) override { return S_OK; }
            STDMETHODIMP UnpreserveKey(REFGUID, const TF_PRESERVEDKEY*) override { return S_OK; }
            STDMETHODIMP SetPreservedKeyDescription(REFGUID, const WCHAR*, ULONG) override { return S_OK; }
            STDMETHODIMP GetPreservedKeyDescription(REFGUID, BSTR*) override { return E_NOTIMPL; }
            STDMETHODIMP SimulatePreservedKey(ITfContext*, REFGUID, BOOL*) override { return E_NOTIMPL; }

        private:
            volatile LONG m_ref = 1;
            ITfThreadMgr* m_inner = nullptr;
        };

        ITfThreadMgr* realTm = nullptr;
        HRESULT hrTm = CoCreateInstance(CLSID_TF_ThreadMgr, nullptr, CLSCTX_INPROC_SERVER,
                                        IID_ITfThreadMgr, reinterpret_cast<void**>(&realTm));
        Expect(SUCCEEDED(hrTm) && realTm != nullptr, "Real Windows 11 CLSID_TF_ThreadMgr instantiated via msctf.dll");
        if (realTm) {
            TfClientId realTid = TF_CLIENTID_NULL;
            HRESULT hrActTm = realTm->Activate(&realTid);
            Expect(SUCCEEDED(hrActTm) && realTid != TF_CLIENTID_NULL, "Real ITfThreadMgr::Activate succeeded");
            if (SUCCEEDED(hrActTm)) {
                auto* adaptedTm = new RealMsctfThreadMgrAdapter(realTm);
                auto* liveSvc = new KeyKeyTextService();
                HRESULT hrTipAct = liveSvc->ActivateEx(adaptedTm, realTid, 0);
                Expect(SUCCEEDED(hrTipAct), "KeyKeyTextService::ActivateEx succeeded against real Windows 11 msctf.dll");
                {
                    ITfActiveLanguageProfileNotifySink* profSink = nullptr;
                    HRESULT hrProfQi = liveSvc->QueryInterface(IID_ITfActiveLanguageProfileNotifySink, reinterpret_cast<void**>(&profSink));
                    Expect(SUCCEEDED(hrProfQi) && profSink != nullptr && liveSvc->hasActiveProfileSinkForTest(),
                           "KeyKeyTextService implements and advises ITfActiveLanguageProfileNotifySink against live Windows 11 msctf.dll");
                    if (profSink) {
                        profSink->Release();
                    }
                }

                if (SUCCEEDED(hrTipAct)) {
                    // Verify bidirectional OPENCLOSE & INPUTMODE_CONVERSION compartments on real ITfCompartmentMgr
                    ITfCompartmentMgr* compMgr = nullptr;
                    if (SUCCEEDED(realTm->QueryInterface(IID_ITfCompartmentMgr, reinterpret_cast<void**>(&compMgr))) && compMgr) {
                        auto readCompI4 = [&](REFGUID guid, LONG& outVal) -> bool {
                            ITfCompartment* c = nullptr;
                            if (FAILED(compMgr->GetCompartment(guid, &c)) || !c) return false;
                            VARIANT v;
                            VariantInit(&v);
                            bool ok = (SUCCEEDED(c->GetValue(&v)) && v.vt == VT_I4);
                            if (ok) outVal = v.lVal;
                            VariantClear(&v);
                            c->Release();
                            return ok;
                        };
                        auto writeCompI4 = [&](REFGUID guid, LONG val) -> HRESULT {
                            ITfCompartment* c = nullptr;
                            HRESULT hr = compMgr->GetCompartment(guid, &c);
                            if (FAILED(hr) || !c) return FAILED(hr) ? hr : E_FAIL;
                            VARIANT v;
                            VariantInit(&v);
                            v.vt = VT_I4;
                            v.lVal = val;
                            hr = c->SetValue(realTid, &v);
                            c->Release();
                            return hr;
                        };

                        LONG openVal = -1, convVal = -1;
                        Expect(readCompI4(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, openVal) && openVal == 1,
                               "Real msctf.dll OPENCLOSE initialized to 1 (Chinese mode)");
                        Expect(readCompI4(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, convVal) &&
                               (convVal & TF_CONVERSIONMODE_NATIVE) != 0 &&
                               (convVal & TF_CONVERSIONMODE_FULLSHAPE) == 0,
                               "Real msctf.dll INPUTMODE_CONVERSION initialized to TF_CONVERSIONMODE_NATIVE half-width");

                        // Simulate Windows 11 taskbar indicator toggling OPENCLOSE -> 0 (English)
                        Expect(SUCCEEDED(writeCompI4(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, 0)),
                               "External write to real OPENCLOSE=0 succeeds");
                        convVal = -1;
                        Expect(liveSvc->isAlphanumericMode() &&
                               readCompI4(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, convVal) &&
                               (convVal & TF_CONVERSIONMODE_NATIVE) == 0,
                               "ITfCompartmentEventSink syncs external OPENCLOSE=0 into Alphanumeric mode and INPUTMODE_CONVERSION");

                        // Simulate host app setting INPUTMODE_CONVERSION -> NATIVE | FULLSHAPE
                        Expect(SUCCEEDED(writeCompI4(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION,
                                                     TF_CONVERSIONMODE_NATIVE | TF_CONVERSIONMODE_FULLSHAPE)),
                               "External write to real INPUTMODE_CONVERSION=(NATIVE|FULLSHAPE) succeeds");
                        openVal = -1;
                        Expect(!liveSvc->isAlphanumericMode() && liveSvc->isFullWidthMode() &&
                               readCompI4(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, openVal) && openVal == 1,
                               "ITfCompartmentEventSink syncs external INPUTMODE_CONVERSION into Chinese + FullWidth and OPENCLOSE=1");

                        // Restore half-width Chinese for typing check below
                        writeCompI4(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, TF_CONVERSIONMODE_NATIVE);
                        Expect(!liveSvc->isAlphanumericMode() && !liveSvc->isFullWidthMode(),
                               "Restored Chinese half-width mode via real INPUTMODE_CONVERSION");

                        // Verify foreign OPENCLOSE=0 on real msctf.dll while KeyKey profile is deactivated
                        // does NOT flip KeyKey into English mode, and switching back restores OPENCLOSE=1.
                        Expect(SUCCEEDED(liveSvc->OnActivated(CLSID_KeyKeyTextService, GUID_KeyKeyProfile, FALSE)) &&
                               !liveSvc->isProfileActiveForTest(),
                               "Real msctf.dll OnActivated(KeyKey, FALSE) marks profile inactive");
                        Expect(SUCCEEDED(writeCompI4(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, 0)),
                               "Real msctf.dll external OPENCLOSE=0 write while KeyKey inactive succeeds");
                        Expect(!liveSvc->isAlphanumericMode(),
                               "Real msctf.dll foreign OPENCLOSE=0 while inactive does NOT flip KeyKey into English mode");
                        Expect(SUCCEEDED(liveSvc->OnActivated(CLSID_KeyKeyTextService, GUID_KeyKeyProfile, TRUE)) &&
                               liveSvc->isProfileActiveForTest(),
                               "Real msctf.dll OnActivated(KeyKey, TRUE) reactivates profile");
                        openVal = -1;
                        Expect(!liveSvc->isAlphanumericMode() &&
                               readCompI4(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, openVal) && openVal == 1,
                               "Real msctf.dll OnActivated(KeyKey, TRUE) restores OPENCLOSE=1 (Chinese mode)");
                        compMgr->Release();
                    }

                    // Create two real msctf.dll ITfDocumentMgr contexts and verify mid-composition focus switch
                    ITfDocumentMgr* docA = nullptr;
                    ITfDocumentMgr* docB = nullptr;
                    ITfContext* ctxA = nullptr;
                    ITfContext* ctxB = nullptr;
                    TfEditCookie ecA = TF_INVALID_EDIT_COOKIE;
                    TfEditCookie ecB = TF_INVALID_EDIT_COOKIE;

                    auto initSelectionAtStart = [&](ITfContext* ctx) -> bool {
                        if (!ctx) return false;
                        auto* es = new (std::nothrow) KeyKeyEditSession([ctx](TfEditCookie ec) -> HRESULT {
                            ITfRange* startRange = nullptr;
                            HRESULT hr = ctx->GetStart(ec, &startRange);
                            if (FAILED(hr) || !startRange) return FAILED(hr) ? hr : E_FAIL;
                            TF_SELECTION sel = {};
                            sel.range = startRange;
                            sel.style.ase = TF_AE_NONE;
                            sel.style.fInterimChar = FALSE;
                            hr = ctx->SetSelection(ec, 1, &sel);
                            startRange->Release();
                            return hr;
                        });
                        if (!es) return false;
                        HRESULT hrSess = S_OK;
                        HRESULT hrReq = ctx->RequestEditSession(realTid, es, TF_ES_SYNC | TF_ES_READWRITE, &hrSess);
                        es->Release();
                        return SUCCEEDED(hrReq) && SUCCEEDED(hrSess);
                    };

                    auto readAllContextText = [&](ITfContext* ctx) -> std::wstring {
                        std::wstring out;
                        if (!ctx) return out;
                        auto* es = new (std::nothrow) KeyKeyEditSession([ctx, &out](TfEditCookie ec) -> HRESULT {
                            ITfRange* startR = nullptr;
                            ITfRange* endR = nullptr;
                            if (FAILED(ctx->GetStart(ec, &startR)) || !startR) return E_FAIL;
                            if (FAILED(ctx->GetEnd(ec, &endR)) || !endR) {
                                startR->Release();
                                return E_FAIL;
                            }
                            startR->ShiftEndToRange(ec, endR, TF_ANCHOR_END);
                            WCHAR buf[256] = {};
                            ULONG cch = 0;
                            HRESULT hr = startR->GetText(ec, 0, buf, ARRAYSIZE(buf) - 1, &cch);
                            if (SUCCEEDED(hr) && cch > 0) {
                                out.assign(buf, cch);
                            }
                            endR->Release();
                            startR->Release();
                            return hr;
                        });
                        if (es) {
                            HRESULT hrSess = S_OK;
                            ctx->RequestEditSession(realTid, es, TF_ES_SYNC | TF_ES_READ, &hrSess);
                            es->Release();
                        }
                        return out;
                    };

                    bool docsReady = SUCCEEDED(realTm->CreateDocumentMgr(&docA)) && docA &&
                                     SUCCEEDED(realTm->CreateDocumentMgr(&docB)) && docB &&
                                     SUCCEEDED(docA->CreateContext(realTid, 0, nullptr, &ctxA, &ecA)) && ctxA &&
                                     SUCCEEDED(docB->CreateContext(realTid, 0, nullptr, &ctxB, &ecB)) && ctxB &&
                                     SUCCEEDED(docA->Push(ctxA)) &&
                                     SUCCEEDED(docB->Push(ctxB)) &&
                                     initSelectionAtStart(ctxA) &&
                                     initSelectionAtStart(ctxB);
                    Expect(docsReady, "Created and initialized two real msctf.dll ITfDocumentMgr contexts (docA & docB)");

                    if (docsReady) {
                        for (const auto& im : liveSvc->availableInputMethods()) {
                            if (im.identifier.find("SmartMandarin") != std::string::npos) {
                                liveSvc->selectInputMethodFromLangBar(im.identifier);
                                break;
                            }
                        }

                        class MsctfFocusProbeSink final : public ITfThreadMgrEventSink {
                        public:
                            ITfDocumentMgr* lastFocusDoc = nullptr;
                            int focusEvents = 0;

                            STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
                                if (!ppv) return E_INVALIDARG;
                                if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfThreadMgrEventSink)) {
                                    *ppv = static_cast<ITfThreadMgrEventSink*>(this);
                                    AddRef();
                                    return S_OK;
                                }
                                *ppv = nullptr;
                                return E_NOINTERFACE;
                            }
                            STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
                            STDMETHODIMP_(ULONG) Release() override {
                                LONG c = InterlockedDecrement(&m_ref);
                                if (c == 0) delete this;
                                return static_cast<ULONG>(c);
                            }
                            STDMETHODIMP OnInitDocumentMgr(ITfDocumentMgr*) override { return S_OK; }
                            STDMETHODIMP OnUninitDocumentMgr(ITfDocumentMgr*) override { return S_OK; }
                            STDMETHODIMP OnSetFocus(ITfDocumentMgr* pdimFocus, ITfDocumentMgr*) override {
                                lastFocusDoc = pdimFocus;
                                ++focusEvents;
                                return S_OK;
                            }
                            STDMETHODIMP OnPushContext(ITfContext*) override { return S_OK; }
                            STDMETHODIMP OnPopContext(ITfContext*) override { return S_OK; }

                        private:
                            volatile LONG m_ref = 1;
                        };

                        HWND focusHwnd = CreateWindowExW(
                            WS_EX_TOOLWINDOW, L"EDIT", L"", WS_POPUP | WS_VISIBLE,
                            10, 10, 100, 30, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
                        if (focusHwnd) {
                            ::SetFocus(focusHwnd);
                        }

                        auto* probeSink = new MsctfFocusProbeSink();
                        ITfSource* realTmSource = nullptr;
                        DWORD probeCookie = TF_INVALID_COOKIE;
                        if (SUCCEEDED(realTm->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&realTmSource))) && realTmSource) {
                            realTmSource->AdviseSink(IID_ITfThreadMgrEventSink,
                                                     static_cast<ITfThreadMgrEventSink*>(probeSink),
                                                     &probeCookie);
                        }

                        int eventsBeforeA = probeSink->focusEvents;
                        Expect(SUCCEEDED(realTm->SetFocus(docA)), "Real ITfThreadMgr::SetFocus(docA) succeeds");
                        if (probeSink->focusEvents == eventsBeforeA || probeSink->lastFocusDoc != docA) {
                            // Windows foreground lock suppresses msctf.dll OnSetFocus broadcast when another app owns foreground focus.
                            liveSvc->OnSetFocus(docA, nullptr);
                        }
                        BYTE plainKeys[256] = {};
                        liveSvc->applyStepResultForTest(ctxA, liveSvc->engineSessionForTest()->handleVirtualKey('S', 0, plainKeys, false, false));
                        liveSvc->applyStepResultForTest(ctxA, liveSvc->engineSessionForTest()->handleVirtualKey('U', 0, plainKeys, false, false));
                        liveSvc->applyStepResultForTest(ctxA, liveSvc->engineSessionForTest()->handleVirtualKey('3', 0, plainKeys, false, false));
                        Expect(SUCCEEDED(liveSvc->lastEditResult()) && liveSvc->hasActiveCompositionForTest(),
                               "Real msctf.dll ctxA establishes active inline composition (你)");

                        // Switch focus mid-composition from docA -> docB via real msctf.dll
                        int eventsBeforeB = probeSink->focusEvents;
                        Expect(SUCCEEDED(realTm->SetFocus(docB)), "Real ITfThreadMgr::SetFocus(docB) mid-composition succeeds");
                        if (probeSink->focusEvents == eventsBeforeB || probeSink->lastFocusDoc != docB) {
                            liveSvc->OnSetFocus(docB, docA);
                        }
                        Expect(!liveSvc->hasActiveCompositionForTest() &&
                               !liveSvc->engineSessionForTest()->isComposing(),
                               "OnSetFocus(docB) detaches docA composition and clears engine preedit before docB typing");

                        // Type 好 (cl3 + Enter) into real msctf.dll ctxB and verify text store commit
                        liveSvc->applyStepResultForTest(ctxB, liveSvc->engineSessionForTest()->handleVirtualKey('C', 0, plainKeys, false, false));
                        liveSvc->applyStepResultForTest(ctxB, liveSvc->engineSessionForTest()->handleVirtualKey('L', 0, plainKeys, false, false));
                        liveSvc->applyStepResultForTest(ctxB, liveSvc->engineSessionForTest()->handleVirtualKey('3', 0, plainKeys, false, false));
                        liveSvc->applyStepResultForTest(ctxB, liveSvc->engineSessionForTest()->handleVirtualKey(VK_RETURN, 0, plainKeys, false, false));
                        std::wstring ctxBText = readAllContextText(ctxB);
                        Expect(SUCCEEDED(liveSvc->lastEditResult()) && ctxBText == L"\u597D",
                               "Typing in real msctf.dll ctxB after focus switch succeeds cleanly (committed 好, zero TF_E_INVALIDCOOKIE)");

                        realTm->SetFocus(nullptr);
                        if (realTmSource) {
                            if (probeCookie != TF_INVALID_COOKIE) {
                                realTmSource->UnadviseSink(probeCookie);
                            }
                            realTmSource->Release();
                        }
                        probeSink->Release();
                        if (focusHwnd) {
                            DestroyWindow(focusHwnd);
                        }
                    }

                    if (docA) {
                        docA->Pop(TF_POPF_ALL);
                        docA->Release();
                    }
                    if (docB) {
                        docB->Pop(TF_POPF_ALL);
                        docB->Release();
                    }
                    if (ctxA) ctxA->Release();
                    if (ctxB) ctxB->Release();

                    liveSvc->Deactivate();
                }
                liveSvc->Release();
                adaptedTm->Release();
                realTm->Deactivate();
            }
            realTm->Release();
        }
    }

    // 11. Generic Module Management in TSF LangBar menu, disabled Ctrl+\ preserved key, and Space selection badge
    {
        std::filesystem::path genericUser = tempUser / "generic_mgmt_tsf";
        std::filesystem::path genericCinDir = genericUser / "DataTables" / "Generic";
        std::filesystem::create_directories(genericCinDir, ec);
        {
            std::ofstream ofs(genericCinDir / "HK.cin", std::ios::binary);
            ofs << "%gen_inp\n%ename HK\n%cname HK\n%selkey 123456789\n"
                << "%keyname begin\na A\n%keyname end\n"
                << "%chardef begin\na \xE9\xA6\x99\na \xE6\xB8\xAF\n%chardef end\n";
        }
        {
            std::ofstream ofs(genericUser / "com.keykeywin.KeyKey.plist", std::ios::binary);
            ofs << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                << "<plist version=\"1.0\"><dict>\n"
                << "  <key>PrimaryInputMethod</key><string>SmartMandarin</string>\n"
                << "  <key>ToggleInputMethodWithControlBackslash</key><string>false</string>\n"
                << "  <key>ModulesSuppressedFromUI</key><array>\n"
                << "    <string>SmartCantonese</string>\n"
                << "    <string>SmartMandarin</string>\n"
                << "    <string>TraditionalMandarin</string>\n"
                << "    <string>Generic-cj5-hk-cin</string>\n"
                << "    <string>Generic-simplex5-hk-cin</string>\n"
                << "    <string>Generic-cj-cin</string>\n"
                << "    <string>Generic-simplex-cin</string>\n"
                << "    <string>Generic-stroke5-cin</string>\n"
                << "  </array>\n"
                << "</dict></plist>\n";
        }

        SetEnvironmentVariableW(L"KEYKEYWIN_USER_DIR", genericUser.wstring().c_str());
        MockThreadMgr genTm;
        auto* genSvc = new KeyKeyTextService();
        Expect(SUCCEEDED(genSvc->ActivateEx(&genTm, 1, 0)),
               "Section 11: ActivateEx succeeds with custom HK.cin & suppressed built-in modules");
        Expect(genSvc->primaryInputMethod() == "Generic-HK-cin",
               "Section 11: TSF service reconciles primary IM to Generic-HK-cin when built-ins are suppressed");

        BOOL cycleEaten = TRUE;
        Expect(SUCCEEDED(genSvc->OnPreservedKey(nullptr, GUID_KeyKeyPreservedKey_CycleIM, &cycleEaten)) &&
               cycleEaten == FALSE && genSvc->primaryInputMethod() == "Generic-HK-cin",
               "Section 11: OnPreservedKey(Ctrl+\\) passes through (eaten=FALSE) when disabled in preferences");

        if (genTm.activeLangBarItem) {
            ITfLangBarItemButton* lbBtn = nullptr;
            if (SUCCEEDED(genTm.activeLangBarItem->QueryInterface(IID_ITfLangBarItemButton, reinterpret_cast<void**>(&lbBtn))) && lbBtn) {
                MockTfMenu menu;
                Expect(SUCCEEDED(lbBtn->InitMenu(&menu)), "Section 11: LangBarButton::InitMenu succeeds");
                std::vector<RecordedMenuItem> imItems;
                for (const auto& mi : menu.items) {
                    if (mi.id >= 2000) {
                        imItems.push_back(mi);
                    }
                }
                Expect(imItems.size() == 1 &&
                       imItems[0].text == L"HK" &&
                       (imItems[0].flags & TF_LBMENUF_RADIOCHECKED) != 0,
                       "Section 11: LangBar menu shows only unsuppressed HK module (radio-checked)");
                lbBtn->Release();
            }
        }

        // Verify Space selection key badge (' ' -> '␣') renders cleanly in CandidateWindow
        CandidateWindow spaceCw;
        Expect(spaceCw.ensureCreated(GetModuleHandleW(nullptr)), "Section 11: CandidateWindow created for Space key badge");
        CandidateWindowData spData;
        spData.candidates = {L"\u9999", L"\u6E2F"};
        spData.selectionKeys = {L' ', L'1'};
        spData.horizontal = true;
        RECT caret = {100, 100, 102, 124};
        spaceCw.updateAndShow(spData, caret);
        Expect(spaceCw.isVisible(), "Section 11: CandidateWindow renders Space-as-first-selection-key badge cleanly");
        spaceCw.destroy();

        genSvc->Deactivate();
        genSvc->Release();
        SetEnvironmentVariableW(L"KEYKEYWIN_USER_DIR", tempUser.wstring().c_str());
    }

    // 12. SmartCantonese & HK built-in TSF taskbar mode badge glyphs (粵 / 速 / 筆 / 倉 / 簡 / 注)
    {
        std::filesystem::path badgeUser = tempUser / "hk_badges_tsf";
        std::filesystem::create_directories(badgeUser, ec);
        SetEnvironmentVariableW(L"KEYKEYWIN_USER_DIR", badgeUser.wstring().c_str());

        MockThreadMgr badgeTm;
        auto* badgeSvc = new KeyKeyTextService();
        Expect(SUCCEEDED(badgeSvc->ActivateEx(&badgeTm, 1, 0)),
               "Section 12: ActivateEx succeeds for HK mode badge test");

        badgeSvc->selectInputMethodFromLangBar("SmartCantonese");
        Expect(badgeSvc->primaryInputMethod() == "SmartCantonese" &&
               badgeSvc->currentModeBadgeGlyph() == L"\u7CB5",
               "Section 12: SmartCantonese taskbar badge glyph is 粵");

        badgeSvc->selectInputMethodFromLangBar("Generic-simplex5-hk-cin");
        Expect(badgeSvc->currentModeBadgeGlyph() == L"\u901F",
               "Section 12: Quick 5 HK taskbar badge glyph is 速");

        badgeSvc->selectInputMethodFromLangBar("Generic-stroke5-cin");
        Expect(badgeSvc->currentModeBadgeGlyph() == L"\u7B46",
               "Section 12: 5-Stroke taskbar badge glyph is 筆");

        badgeSvc->selectInputMethodFromLangBar("Generic-cj5-hk-cin");
        Expect(badgeSvc->currentModeBadgeGlyph() == L"\u5009",
               "Section 12: Cangjie 5 HK taskbar badge glyph is 倉");

        badgeSvc->selectInputMethodFromLangBar("Generic-cj-cin");
        Expect(badgeSvc->currentModeBadgeGlyph() == L"\u5009",
               "Section 12: Cangjie 3 taskbar badge glyph is 倉");

        badgeSvc->selectInputMethodFromLangBar("Generic-simplex-cin");
        Expect(badgeSvc->currentModeBadgeGlyph() == L"\u901F",
               "Section 12: Quick 3 taskbar badge glyph is 速");

        badgeSvc->selectInputMethodFromLangBar("SmartMandarin");
        Expect(badgeSvc->currentModeBadgeGlyph() == L"\u6CE8",
               "Section 12: SmartMandarin taskbar badge glyph is 注");

        // Verify trilingual LangBar context menu + quick Generic / .cin item (id == 1007)
        if (badgeTm.activeLangBarItem) {
            ITfLangBarItemButton* lbBtn = nullptr;
            if (SUCCEEDED(badgeTm.activeLangBarItem->QueryInterface(IID_ITfLangBarItemButton, reinterpret_cast<void**>(&lbBtn))) && lbBtn) {
                MockTfMenu hkMenu;
                Expect(SUCCEEDED(lbBtn->InitMenu(&hkMenu)), "Section 12: LangBarButton::InitMenu succeeds for zh-HK");
                bool foundGenericHk = false;
                bool foundUpdateHk = false;
                for (const auto& mi : hkMenu.items) {
                    if (mi.id == 1007 && mi.text.find(L".cin") != std::wstring::npos) {
                        foundGenericHk = true;
                    }
                    if (mi.id == 1011 && mi.text == L"\u6AA2\u67E5\u66F4\u65B0...") {
                        foundUpdateHk = true;
                    }
                }
                Expect(foundGenericHk, "Section 12: LangBar menu exposes quick Generic / Import .cin item (id=1007)");
                Expect(foundUpdateHk && KeyKeyLangBarButton::IsPreferencesLaunchMenuId(1011),
                       "Section 12: LangBar menu exposes zh-HK Check for Updates item (id=1011) classified as Preferences launch");
                lbBtn->Release();
            }
        }

        badgeSvc->Deactivate();
        badgeSvc->Release();

        // Verify English UI locale localizes LangBar menu items cleanly (after badgeSvc releases SharedInstance)
        std::filesystem::path enBadgeUser = tempUser / "hk_badges_en_tsf";
        std::filesystem::create_directories(enBadgeUser, ec);
        {
            std::ofstream f(enBadgeUser / "com.keykeywin.KeyKey.plist", std::ios::binary);
            f << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
              << "<plist version=\"1.0\"><dict>"
              << "<key>UiLanguage</key><string>en</string>"
              << "<key>ChineseConverterToggleKey</key><string>k</string>"
              << "</dict></plist>\n";
        }
        SetEnvironmentVariableW(L"KEYKEYWIN_USER_DIR", enBadgeUser.wstring().c_str());
        MockThreadMgr enTm;
        auto* enSvc = new KeyKeyTextService();
        Expect(SUCCEEDED(enSvc->ActivateEx(&enTm, 1, 0)), "Section 12: ActivateEx succeeds for en tray menu test");
        if (enTm.activeLangBarItem) {
            ITfLangBarItemButton* lbBtn = nullptr;
            if (SUCCEEDED(enTm.activeLangBarItem->QueryInterface(IID_ITfLangBarItemButton, reinterpret_cast<void**>(&lbBtn))) && lbBtn) {
                MockTfMenu enMenu;
                Expect(SUCCEEDED(lbBtn->InitMenu(&enMenu)), "Section 12: LangBarButton::InitMenu succeeds for en");
                bool foundEnPrefs = false;
                bool foundEnGeneric = false;
                bool foundEnUpdate = false;
                bool foundDynamicKey = false;
                for (const auto& mi : enMenu.items) {
                    if (mi.id == 1006 && mi.text == L"Preferences...") foundEnPrefs = true;
                    if (mi.id == 1007 && mi.text == L"Generic & Import .cin...") foundEnGeneric = true;
                    if (mi.id == 1011 && mi.text == L"Check for Updates...") foundEnUpdate = true;
                    if (mi.id == 1003 && mi.text.find(L"Ctrl+Alt+K") != std::wstring::npos) foundDynamicKey = true;
                }
                Expect(foundEnPrefs && foundEnGeneric && foundEnUpdate && foundDynamicKey,
                       "Section 12: English LangBar menu localizes items, Check for Updates, and reflects dynamic Ctrl+Alt+K shortcut");
                lbBtn->Release();
            }
        }
        Expect(enTm.preservedKeyVk(GUID_KeyKeyPreservedKey_SimpToggle) == 'K',
               "Section 12b: Initial ActivateEx preserves configured ChineseConverterToggleKey 'K'");

        // 12b. Live hot-reload of ChineseConverterToggleKey: changing plist from 'k' -> 'm' rejects stale
        // OnPreservedKey trigger, unpreserves 'K', preserves 'M', and accepts subsequent toggle on 'M'.
        {
            std::ofstream f(enBadgeUser / "com.keykeywin.KeyKey.plist", std::ios::binary);
            f << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
              << "<plist version=\"1.0\"><dict>"
              << "<key>UiLanguage</key><string>en</string>"
              << "<key>ChineseConverterToggleKey</key><string>m</string>"
              << "</dict></plist>\n";
        }
        KeyKeyEngineRuntime::SignalConfigReloadEvent();
        MockEditableTfContext reloadCtx;
        bool simpBeforeStale = enSvc->isSimplifiedChineseEnabled();
        BOOL staleEaten = TRUE;
        enSvc->OnPreservedKey(&reloadCtx, GUID_KeyKeyPreservedKey_SimpToggle, &staleEaten);
        Expect(staleEaten == FALSE &&
               enSvc->isSimplifiedChineseEnabled() == simpBeforeStale &&
               enTm.preservedKeyVk(GUID_KeyKeyPreservedKey_SimpToggle) == 'M',
               "Section 12b: Stale SimpToggle preserved key returns pfEaten=FALSE, does not toggle, and hot-reloads VK to 'M'");

        BOOL newKeyEaten = FALSE;
        enSvc->OnPreservedKey(&reloadCtx, GUID_KeyKeyPreservedKey_SimpToggle, &newKeyEaten);
        Expect(newKeyEaten == TRUE &&
               enSvc->isSimplifiedChineseEnabled() != simpBeforeStale,
               "Section 12b: Updated SimpToggle preserved key 'M' toggles Simplified Chinese cleanly");

        // 12c. Changing plist from 'm' -> 'z' and regaining document focus immediately re-binds VK to 'Z' before any keystroke.
        {
            std::ofstream f(enBadgeUser / "com.keykeywin.KeyKey.plist", std::ios::binary);
            f << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
              << "<plist version=\"1.0\"><dict>"
              << "<key>UiLanguage</key><string>en</string>"
              << "<key>ChineseConverterToggleKey</key><string>z</string>"
              << "</dict></plist>\n";
        }
        KeyKeyEngineRuntime::SignalConfigReloadEvent();
        class SimpleFocusDocMgr final : public ITfDocumentMgr {
        public:
            explicit SimpleFocusDocMgr(ITfContext* c) : m_ctx(c) {}
            STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
                if (!ppv) return E_INVALIDARG;
                if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfDocumentMgr)) {
                    *ppv = static_cast<ITfDocumentMgr*>(this);
                    AddRef();
                    return S_OK;
                }
                *ppv = nullptr;
                return E_NOINTERFACE;
            }
            STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
            STDMETHODIMP_(ULONG) Release() override { return static_cast<ULONG>(InterlockedDecrement(&m_ref)); }
            STDMETHODIMP CreateContext(TfClientId, DWORD, IUnknown*, ITfContext**, TfEditCookie*) override { return E_NOTIMPL; }
            STDMETHODIMP Push(ITfContext*) override { return E_NOTIMPL; }
            STDMETHODIMP Pop(DWORD) override { return E_NOTIMPL; }
            STDMETHODIMP GetTop(ITfContext** ppic) override {
                if (!ppic) return E_INVALIDARG;
                *ppic = m_ctx;
                if (m_ctx) m_ctx->AddRef();
                return S_OK;
            }
            STDMETHODIMP GetBase(ITfContext** ppic) override { return GetTop(ppic); }
            STDMETHODIMP EnumContexts(IEnumTfContexts**) override { return E_NOTIMPL; }
        private:
            ITfContext* m_ctx = nullptr;
            volatile LONG m_ref = 1;
        };
        SimpleFocusDocMgr focusDoc(&reloadCtx);
        enSvc->OnSetFocus(&focusDoc, nullptr);
        Expect(enTm.preservedKeyVk(GUID_KeyKeyPreservedKey_SimpToggle) == 'Z',
               "Section 12c: OnSetFocus immediately hot-reloads SimpToggle preserved key VK to 'Z' before any keystroke");
        enSvc->OnSetFocus(nullptr, &focusDoc);

        enSvc->Deactivate();
        enSvc->Release();

        SetEnvironmentVariableW(L"KEYKEYWIN_USER_DIR", tempUser.wstring().c_str());
    }

    // 13. Password / Disabled-IME / Read-Only TSF Context Pass-Through (modern browser & WinUI 3 fields)
    {
        std::filesystem::path pwdUser = tempUser / "pwd_guard_tsf";
        std::filesystem::create_directories(pwdUser, ec);
        SetEnvironmentVariableW(L"KEYKEYWIN_USER_DIR", pwdUser.wstring().c_str());

        MockThreadMgr pwdTm;
        auto* pwdSvc = new KeyKeyTextService();
        Expect(SUCCEEDED(pwdSvc->ActivateEx(&pwdTm, 1, 0)),
               "Section 13: ActivateEx succeeds for password/disabled context pass-through test");

        MockEditableTfContext pwdCtx;
        BYTE savedKeys[256] = {};
        GetKeyboardState(savedKeys);
        BYTE plainKeys[256] = {};
        SetKeyboardState(plainKeys);

        // 13a. Normal editable context eats Chinese input key ('A')
        BOOL eaten = FALSE;
        pwdSvc->OnTestKeyDown(&pwdCtx, 'A', 0, &eaten);
        Expect(eaten == TRUE, "Section 13a: Normal editable context eats Chinese keystroke 'A'");

        // 13b. GUID_COMPARTMENT_KEYBOARD_DISABLED == 1 passes keys straight through
        pwdCtx.disabledComp.value = 1;
        eaten = TRUE;
        pwdSvc->OnTestKeyDown(&pwdCtx, 'A', 0, &eaten);
        Expect(eaten == FALSE, "Section 13b: GUID_COMPARTMENT_KEYBOARD_DISABLED passes OnTestKeyDown through");
        eaten = TRUE;
        pwdSvc->OnKeyDown(&pwdCtx, 'A', 0, &eaten);
        Expect(eaten == FALSE, "Section 13b: GUID_COMPARTMENT_KEYBOARD_DISABLED passes OnKeyDown through");
        pwdCtx.disabledComp.value = 0;

        // 13c. TF_SD_READONLY passes keys straight through
        pwdCtx.readOnlyDynamic = true;
        eaten = TRUE;
        pwdSvc->OnTestKeyDown(&pwdCtx, 'A', 0, &eaten);
        Expect(eaten == FALSE, "Section 13c: TF_SD_READONLY context passes OnTestKeyDown through");
        pwdCtx.readOnlyDynamic = false;

        // 13d. GUID_PROP_INPUTSCOPE = IS_PASSWORD / IS_NUMERIC_PIN passes keys straight through
        pwdCtx.exposeInputScope = true;
        pwdCtx.inputScopeProp.scope = IS_PASSWORD;
        eaten = TRUE;
        pwdSvc->OnTestKeyDown(&pwdCtx, 'A', 0, &eaten);
        Expect(eaten == FALSE, "Section 13d: IS_PASSWORD InputScope passes OnTestKeyDown through");
        eaten = TRUE;
        pwdSvc->OnKeyDown(&pwdCtx, 'A', 0, &eaten);
        Expect(eaten == FALSE, "Section 13d: IS_PASSWORD InputScope passes OnKeyDown through");

        pwdCtx.inputScopeProp.scope = IS_NUMERIC_PIN;
        eaten = TRUE;
        pwdSvc->OnTestKeyDown(&pwdCtx, '5', 0, &eaten);
        Expect(eaten == FALSE, "Section 13d: IS_NUMERIC_PIN InputScope passes OnTestKeyDown through");

        // Restoring IS_DEFAULT resumes Chinese input cleanly
        pwdCtx.inputScopeProp.scope = IS_DEFAULT;
        eaten = FALSE;
        pwdSvc->OnTestKeyDown(&pwdCtx, 'A', 0, &eaten);
        Expect(eaten == TRUE, "Section 13d: Restoring IS_DEFAULT resumes Chinese key handling");

        // 13e. Transitioning to disabled context cleans up active composition in OnTestKeyDown alone
        // (matching real TSF where returning *pfEaten=FALSE skips OnKeyDown).
        pwdCtx.exposeInputScope = false;
        eaten = FALSE;
        pwdSvc->OnTestKeyDown(&pwdCtx, 'H', 0, &eaten);
        Expect(eaten == TRUE, "Section 13e: OnTestKeyDown eats 'H' before disabled transition");
        eaten = FALSE;
        pwdSvc->OnKeyDown(&pwdCtx, 'H', 0, &eaten);
        Expect(eaten == TRUE && !pwdCtx.backend.currentComposingText.empty(),
               "Section 13e: OnKeyDown starts active composition before disabled transition");
        int endCountBefore = pwdCtx.backend.endCompositionCount;
        pwdCtx.disabledComp.value = 1;
        eaten = TRUE;
        pwdSvc->OnTestKeyDown(&pwdCtx, 'O', 0, &eaten);
        Expect(eaten == FALSE, "Section 13e: OnTestKeyDown passes key through when context becomes disabled");
        Expect(pwdCtx.backend.endCompositionCount > endCountBefore && pwdCtx.backend.currentComposingText.empty(),
               "Section 13e: OnTestKeyDown terminates stale composition immediately when context becomes disabled");
        pwdCtx.disabledComp.value = 0;

        // 13f. Denied TF_ES_SYNC on GUID_PROP_INPUTSCOPE fails safe while uncached, deduplicates
        // in-flight async probes, and recovers cleanly after async refresh.
        MockEditableTfContext asyncScopeCtx;
        asyncScopeCtx.exposeInputScope = true;
        asyncScopeCtx.inputScopeProp.scope = IS_DEFAULT;
        asyncScopeCtx.backend.blockSyncAndQueueAsync = true;
        eaten = TRUE;
        pwdSvc->OnTestKeyDown(&asyncScopeCtx, 'A', 0, &eaten);
        Expect(eaten == FALSE && asyncScopeCtx.backend.queuedAsyncSessions.size() == 1,
               "Section 13f: Denied TF_ES_SYNC on uncached InputScope context fails safe (pass-through) and queues 1 async probe");
        eaten = TRUE;
        pwdSvc->OnTestKeyDown(&asyncScopeCtx, 'B', 0, &eaten);
        Expect(eaten == FALSE && asyncScopeCtx.backend.queuedAsyncSessions.size() == 1,
               "Section 13f: Repeated keystrokes while async probe is in flight do not queue duplicate probes");
        while (!asyncScopeCtx.backend.queuedAsyncSessions.empty()) {
            asyncScopeCtx.backend.drainOldestAsyncSession();
        }
        eaten = FALSE;
        pwdSvc->OnTestKeyDown(&asyncScopeCtx, 'A', 0, &eaten);
        Expect(eaten == TRUE,
               "Section 13f: Drained async IS_DEFAULT probe caches non-password state and restores Chinese key handling");

        MockEditableTfContext asyncPwdCtx;
        asyncPwdCtx.exposeInputScope = true;
        asyncPwdCtx.inputScopeProp.scope = IS_PASSWORD;
        asyncPwdCtx.backend.blockSyncAndQueueAsync = true;
        eaten = TRUE;
        pwdSvc->OnTestKeyDown(&asyncPwdCtx, 'A', 0, &eaten);
        Expect(eaten == FALSE && asyncPwdCtx.backend.queuedAsyncSessions.size() == 1,
               "Section 13f: Denied TF_ES_SYNC on IS_PASSWORD context fails safe and queues async probe");
        while (!asyncPwdCtx.backend.queuedAsyncSessions.empty()) {
            asyncPwdCtx.backend.drainOldestAsyncSession();
        }
        eaten = TRUE;
        pwdSvc->OnTestKeyDown(&asyncPwdCtx, 'A', 0, &eaten);
        Expect(eaten == FALSE,
               "Section 13f: Drained async IS_PASSWORD probe keeps password field pass-through active");

        // 13g. Succeeded sync read with empty/missing GetSelection must NOT lock out typing or spam async probes
        MockEditableTfContext emptySelCtx;
        emptySelCtx.exposeInputScope = true;
        emptySelCtx.emptySelection = true;
        eaten = FALSE;
        pwdSvc->OnTestKeyDown(&emptySelCtx, 'A', 0, &eaten);
        Expect(eaten == TRUE && emptySelCtx.backend.queuedAsyncSessions.empty(),
               "Section 13g: Succeeded sync InputScope read with empty selection does not block typing or queue async probes");

        // 13h. Stale async callback after OnPopContext is rejected (prevents ABA password-field cache poisoning)
        MockEditableTfContext staleCtx;
        staleCtx.exposeInputScope = true;
        staleCtx.inputScopeProp.scope = IS_DEFAULT;
        staleCtx.backend.blockSyncAndQueueAsync = true;
        eaten = TRUE;
        pwdSvc->OnTestKeyDown(&staleCtx, 'A', 0, &eaten);
        Expect(eaten == FALSE && staleCtx.backend.queuedAsyncSessions.size() == 1,
               "Section 13h: Stale-callback test queues initial async probe");
        pwdSvc->OnPopContext(&staleCtx);
        while (!staleCtx.backend.queuedAsyncSessions.empty()) {
            staleCtx.backend.drainOldestAsyncSession();
        }
        staleCtx.inputScopeProp.scope = IS_PASSWORD;
        eaten = TRUE;
        pwdSvc->OnTestKeyDown(&staleCtx, 'A', 0, &eaten);
        Expect(eaten == FALSE && staleCtx.backend.queuedAsyncSessions.size() == 1,
               "Section 13h: Stale IS_DEFAULT async callback after OnPopContext does not poison cache; re-probed safely");
        while (!staleCtx.backend.queuedAsyncSessions.empty()) {
            staleCtx.backend.drainOldestAsyncSession();
        }

        SetKeyboardState(savedKeys);
        pwdSvc->Deactivate();
        while (!asyncScopeCtx.backend.queuedAsyncSessions.empty()) {
            asyncScopeCtx.backend.drainOldestAsyncSession();
        }
        while (!asyncPwdCtx.backend.queuedAsyncSessions.empty()) {
            asyncPwdCtx.backend.drainOldestAsyncSession();
        }
        pwdSvc->Release();
        Expect(asyncScopeCtx.refCount() == 1 && asyncPwdCtx.refCount() == 1 &&
               emptySelCtx.refCount() == 1 && staleCtx.refCount() == 1,
               "Section 13: All InputScope mock contexts release cleanly with zero COM ref leaks");
        SetEnvironmentVariableW(L"KEYKEYWIN_USER_DIR", tempUser.wstring().c_str());
    }

    // 14. Quiet single-popup lifecycle, keyboard SymbolWindow & toggle, disabled SimpToggle, and CJK .cin tray glyph
    {
        std::filesystem::path uxUser = tempUser / "UxQuietUser";
        std::filesystem::create_directories(uxUser / "DataTables" / "Generic", ec);
        {
            std::ofstream cinF(uxUser / "DataTables" / "Generic" / "dayi_test.cin", std::ios::binary);
            cinF << "%gen_inp\n%ename DayiTest\n%cname \xE5\xA4\xA7\xE6\x98\x93\n%selkey 123456789\n"
                 << "%keyname begin\na \xE4\xBA\xBA\n%keyname end\n%chardef begin\na \xE4\xBA\xBA\n%chardef end\n";
        }
        {
            std::ofstream cinF(uxUser / "DataTables" / "Generic" / "HK.cin", std::ios::binary);
            cinF << "%gen_inp\n%ename HK\n%cname HK\n%selkey 123456789\n"
                 << "%keyname begin\na \xE4\xBA\xBA\n%keyname end\n%chardef begin\na \xE4\xBA\xBA\n%chardef end\n";
        }
        {
            std::ofstream plist(uxUser / "com.keykeywin.KeyKey.plist", std::ios::binary);
            plist << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                  << "<plist version=\"1.0\"><dict>"
                  << "<key>PrimaryInputMethod</key><string>Generic-dayi_test-cin</string>"
                  << "<key>ChineseConverterToggleKey</key><string></string>"
                  << "<key>UiLanguage</key><string>zh-HK</string>"
                  << "</dict></plist>\n";
        }
        SetEnvironmentVariableW(L"KEYKEYWIN_USER_DIR", uxUser.wstring().c_str());

        MockThreadMgr uxTm;
        auto* uxSvc = new KeyKeyTextService();
        Expect(SUCCEEDED(uxSvc->ActivateEx(&uxTm, 44, 0)), "Section 14: ActivateEx succeeds for quiet UX test");

        // 14a. Disabled ChineseConverterToggleKey unpreserves SimpToggle and omits shortcut suffix from tray menu
        Expect(!uxTm.hasPreservedKey(GUID_KeyKeyPreservedKey_SimpToggle) &&
               uxTm.preservedKeyVk(GUID_KeyKeyPreservedKey_SimpToggle) == 0,
               "Section 14a: Empty ChineseConverterToggleKey unpreserves SimpToggle shortcut");
        if (uxTm.activeLangBarItem) {
            ITfLangBarItemButton* lbBtn = nullptr;
            if (SUCCEEDED(uxTm.activeLangBarItem->QueryInterface(IID_ITfLangBarItemButton, reinterpret_cast<void**>(&lbBtn))) && lbBtn) {
                auto* concreteBtn = static_cast<KeyKeyLangBarButton*>(lbBtn);
                HMENU hPopup = concreteBtn->buildWin32PopupMenu();
                if (hPopup) {
                    wchar_t labelBuf[128] = {};
                    GetMenuStringW(hPopup, 1003, labelBuf, 128, MF_BYCOMMAND);
                    std::wstring simpLabel(labelBuf);
                    Expect(!simpLabel.empty() && simpLabel.find(L"Ctrl+Alt+") == std::wstring::npos,
                           "Section 14a: Tray menu omits Ctrl+Alt+ shortcut label when SimpToggle is disabled");
                    DestroyMenu(hPopup);
                }
                lbBtn->Release();
            }
        }

        // 14b. Smart CJK custom-.cin tray glyph (大易 -> 大, ASCII HK -> 中)
        Expect(uxSvc->currentModeBadgeGlyph() == L"\u5927",
               "Section 14b: CJK custom .cin (%cname 大易) displays first CJK character 大 on taskbar tray badge");
        uxSvc->selectInputMethodFromLangBar("Generic-HK-cin");
        Expect(uxSvc->currentModeBadgeGlyph() == L"\u4E2D",
               "Section 14b: ASCII custom .cin (%cname HK) keeps clean 中 on taskbar tray badge");

        // 14c. Separate m_toolTipWindow (cursor-anchored reverse-lookup, hidden while CandidateWindow open)
        //      vs m_notifyWindow (opt-in status toast surviving subsequent typing without premature <50ms kill)
        MockEditableTfContext uxCtx;
        KeyKeyStepResult tipStep;
        tipStep.handled = true;
        tipStep.stateChanged = true;
        tipStep.toolTipText = L"\u53CD\u67E5\u6E2C\u8A66";
        uxSvc->applyStepResultForTest(&uxCtx, tipStep);
        Expect(uxSvc->toolTipWindowForTest().isVisible() && !uxSvc->notifyWindowForTest().isVisible(),
               "Section 14c: Standalone tooltip displays on dedicated m_toolTipWindow when CandidateWindow is hidden");

        KeyKeyStepResult toastStep;
        toastStep.handled = true;
        toastStep.stateChanged = true;
        toastStep.statusToastTitle = L"KeyKey";
        toastStep.statusToastBody = L"\u667A\u6167\u7CB5\u8A9E";
        uxSvc->applyStepResultForTest(&uxCtx, toastStep);
        Expect(uxSvc->notifyWindowForTest().isVisible(),
               "Section 14c: Opt-in status toast displays on m_notifyWindow");

        KeyKeyStepResult candAndTipStep;
        candAndTipStep.handled = true;
        candAndTipStep.stateChanged = true;
        candAndTipStep.composingText = L"go";
        candAndTipStep.candidateVisible = true;
        candAndTipStep.candidates = {L"\u500B", L"\u5462"};
        candAndTipStep.allCandidates = candAndTipStep.candidates;
        candAndTipStep.candidatesPerPage = 10;
        candAndTipStep.pageCount = 1;
        candAndTipStep.toolTipText = L"\u4E0D\u61C9\u540C\u6642\u986F\u793A";
        uxSvc->applyStepResultForTest(&uxCtx, candAndTipStep);
        Expect(uxSvc->candidateWindowForTest().isVisible() &&
               !uxSvc->toolTipWindowForTest().isVisible() &&
               uxSvc->notifyWindowForTest().isVisible(),
               "Section 14c: CandidateWindow suppresses m_toolTipWindow while m_notifyWindow toast survives typing");

        KeyKeyStepResult hideCandStep;
        hideCandStep.handled = true;
        hideCandStep.stateChanged = true;
        uxSvc->applyStepResultForTest(&uxCtx, hideCandStep);
        uxSvc->applyStepResultForTest(&uxCtx, tipStep);
        Expect(uxSvc->toolTipWindowForTest().isVisible(),
               "Section 14c: Reverse-lookup tooltip re-arms when idle and survives non-composing step");
        uxSvc->applyStepResultForTest(&uxCtx, hideCandStep);
        Expect(uxSvc->toolTipWindowForTest().isVisible(),
               "Section 14c: Post-commit reverse-lookup tooltip is NOT prematurely killed by idle step");

        // 14d. Persistent SymbolWindow (Ctrl+Alt+., stays open across multi-symbol Enter commits, Esc closes)
        //      and PunctuationKeyboardWindow (Ctrl+Alt+,, mapped key commits punctuation & closes)
        BYTE savedKeys[256] = {};
        GetKeyboardState(savedKeys);
        BYTE cleanKeys[256] = {};
        SetKeyboardState(cleanKeys);

        BOOL eaten = FALSE;
        uxSvc->OnPreservedKey(&uxCtx, GUID_KeyKeyPreservedKey_Symbol, &eaten);
        Expect(uxSvc->punctuationKeyboardWindowForTest().isVisible(),
               "Section 14d: Ctrl+Alt+, opens PunctuationKeyboardWindow");
        size_t punctHistBefore = uxCtx.backend.committedHistory.size();
        eaten = FALSE;
        uxSvc->OnTestKeyDown(&uxCtx, VK_OEM_COMMA, 0, &eaten);
        Expect(eaten == TRUE, "Section 14d: PunctuationKeyboardWindow claims mapped VK_OEM_COMMA");
        eaten = FALSE;
        uxSvc->OnKeyDown(&uxCtx, VK_OEM_COMMA, 0, &eaten);
        Expect(eaten == TRUE && !uxSvc->punctuationKeyboardWindowForTest().isVisible() &&
               uxCtx.backend.committedHistory.size() > punctHistBefore &&
               uxCtx.backend.committedHistory.back() == L"\uFF0C",
               "Section 14d: PunctuationKeyboardWindow commits full-width '，' and closes cleanly");

        uxSvc->OnPreservedKey(&uxCtx, GUID_KeyKeyPreservedKey_SymbolTable, &eaten);
        Expect(uxSvc->symbolWindowForTest().isVisible() && uxSvc->symbolWindowForTest().selectedSlot() == 0,
               "Section 14d: First Ctrl+Alt+. opens SymbolWindow with slot 0 selected");
        uxSvc->OnPreservedKey(&uxCtx, GUID_KeyKeyPreservedKey_SymbolTable, &eaten);
        Expect(!uxSvc->symbolWindowForTest().isVisible(),
               "Section 14d: Second Ctrl+Alt+. toggles SymbolWindow closed");

        uxSvc->OnPreservedKey(&uxCtx, GUID_KeyKeyPreservedKey_SymbolTable, &eaten);
        Expect(uxSvc->symbolWindowForTest().isVisible(), "Section 14d: Re-open SymbolWindow for keyboard nav");
        eaten = FALSE;
        uxSvc->OnTestKeyDown(&uxCtx, VK_RIGHT, 0, &eaten);
        Expect(eaten == TRUE, "Section 14d: OnTestKeyDown claims VK_RIGHT while SymbolWindow is visible");
        eaten = FALSE;
        uxSvc->OnKeyDown(&uxCtx, VK_RIGHT, 0, &eaten);
        Expect(eaten == TRUE && uxSvc->symbolWindowForTest().selectedSlot() == 1,
               "Section 14d: VK_RIGHT advances active SymbolWindow slot to 1");
        size_t histBefore = uxCtx.backend.committedHistory.size();
        eaten = FALSE;
        uxSvc->OnKeyDown(&uxCtx, VK_RETURN, 0, &eaten);
        Expect(eaten == TRUE && uxSvc->symbolWindowForTest().isVisible() &&
               uxCtx.backend.committedHistory.size() > histBefore &&
               !uxCtx.backend.committedHistory.back().empty(),
               "Section 14d: VK_RETURN commits selected symbol AND keeps persistent SymbolWindow open for multi-insert");
        eaten = FALSE;
        uxSvc->OnKeyDown(&uxCtx, VK_ESCAPE, 0, &eaten);
        Expect(eaten == TRUE && !uxSvc->symbolWindowForTest().isVisible(),
               "Section 14d: VK_ESCAPE closes persistent SymbolWindow cleanly");

        // 14e. Calibrated typing UI sizing (true pt->DIP CandidateWindow, 28pt multi-page footer, native SM_CXSMICON tray icon)
        {
            CandidateWindow sizingCw;
            Expect(sizingCw.ensureCreated(GetModuleHandleW(nullptr)),
                   "Section 14e: CandidateWindow created for pt->DIP sizing verification");
            RECT caret = {200, 200, 202, 224};

            CandidateWindowData d14;
            d14.candidates = {L"\u9999", L"\u97FF", L"\u5411"};
            d14.selectionKeys = {L'1', L'2', L'3'};
            d14.highlightedIndex = 0;
            d14.currentPage = 0;
            d14.pageCount = 1;
            d14.horizontal = false;
            d14.fontSizePt = 14;
            d14.themeMode = "Light";
            sizingCw.updateAndShow(d14, caret);

            UINT sizingDpi = GetWindowDpiSafe(sizingCw.hwnd(), POINT{caret.left, caret.bottom});
            RECT rc14 = {};
            GetWindowRect(sizingCw.hwnd(), &rc14);
            int w14 = rc14.right - rc14.left;
            int rowH14 = sizingCw.itemRects().empty()
                ? 0
                : static_cast<int>(sizingCw.itemRects()[0].bottom - sizingCw.itemRects()[0].top);
            Expect(w14 >= ScaleByDpi(108, sizingDpi) && w14 <= ScaleByDpi(142, sizingDpi),
                   "Section 14e: 14pt single-char vertical CandidateWindow uses sleek compact width (< 156px slab)");
            Expect(rowH14 >= ScaleByDpi(26, sizingDpi),
                   "Section 14e: 14pt CandidateWindow renders true 14pt (18.67px DIP) row height >= 26px@96dpi");

            CandidateWindowData phrase14 = d14;
            phrase14.candidates = {L"\u9999\u6E2F", L"\u7CB5\u8A9E"};
            phrase14.selectionKeys = {L'1', L'2'};
            sizingCw.updateAndShow(phrase14, caret);
            RECT rcP14 = {};
            GetWindowRect(sizingCw.hwnd(), &rcP14);
            int wp14 = rcP14.right - rcP14.left;

            CandidateWindowData phrase28 = phrase14;
            phrase28.fontSizePt = 28;
            sizingCw.updateAndShow(phrase28, caret);
            RECT rcP28 = {};
            GetWindowRect(sizingCw.hwnd(), &rcP28);
            int wp28 = rcP28.right - rcP28.left;
            int rowH28 = sizingCw.itemRects().empty()
                ? 0
                : static_cast<int>(sizingCw.itemRects()[0].bottom - sizingCw.itemRects()[0].top);
            Expect(wp28 > wp14 && rowH28 >= ScaleByDpi(44, sizingDpi) && rowH28 > rowH14,
                   "Section 14e: 28pt CandidateWindow scales both width and row height proportionally without clipping");

            // 28pt single-char multi-page vertical CandidateWindow (e.g. 10/12) widens footer cleanly without wrapping/clipping
            CandidateWindowData singlePaged28 = d14;
            singlePaged28.fontSizePt = 28;
            singlePaged28.currentPage = 9;
            singlePaged28.pageCount = 12;
            sizingCw.updateAndShow(singlePaged28, caret);
            RECT rcPaged28 = {};
            GetWindowRect(sizingCw.hwnd(), &rcPaged28);
            int wPaged28 = rcPaged28.right - rcPaged28.left;
            int pageIndAvailW = (sizingCw.prevPageRect().left - ScaleByDpi(4, sizingDpi)) - ScaleByDpi(10, sizingDpi);
            int footerBoxH = sizingCw.prevPageRect().bottom - sizingCw.prevPageRect().top;
            Expect(wPaged28 >= ScaleByDpi(144, sizingDpi) &&
                   pageIndAvailW >= ScaleByDpi(60, sizingDpi) &&
                   footerBoxH >= ScaleByDpi(30, sizingDpi),
                   "Section 14e: 28pt multi-page single-char vertical CandidateWindow preserves clip-free page indicator width & height");
            sizingCw.destroy();

            // Native-DPI taskbar icon dimension check (matches GetSystemMetricsForDpi(SM_CXSMICON, sysDpi))
            using GetDpiForSystemFn = UINT(WINAPI*)();
            using GetSystemMetricsForDpiFn = int(WINAPI*)(int, UINT);
            HMODULE user32Mod = GetModuleHandleW(L"user32.dll");
            auto fnGetDpiForSystem = user32Mod
                ? reinterpret_cast<GetDpiForSystemFn>(GetProcAddress(user32Mod, "GetDpiForSystem"))
                : nullptr;
            auto fnGetSystemMetricsForDpi = user32Mod
                ? reinterpret_cast<GetSystemMetricsForDpiFn>(GetProcAddress(user32Mod, "GetSystemMetricsForDpi"))
                : nullptr;
            UINT sysDpi = fnGetDpiForSystem ? fnGetDpiForSystem() : 0;
            if (sysDpi < 72) {
                HDC sdc = GetDC(nullptr);
                if (sdc) {
                    sysDpi = static_cast<UINT>(GetDeviceCaps(sdc, LOGPIXELSX));
                    ReleaseDC(nullptr, sdc);
                }
            }
            if (sysDpi < 72) {
                sysDpi = 96;
            }
            int rawSmIcon = fnGetSystemMetricsForDpi
                ? fnGetSystemMetricsForDpi(SM_CXSMICON, sysDpi)
                : GetSystemMetrics(SM_CXSMICON);
            int expectedSmIcon = (std::clamp)(rawSmIcon > 0 ? rawSmIcon : 16, 16, 64);

            if (uxTm.activeLangBarItem) {
                ITfLangBarItemButton* lbBtn = nullptr;
                if (SUCCEEDED(uxTm.activeLangBarItem->QueryInterface(IID_ITfLangBarItemButton, reinterpret_cast<void**>(&lbBtn))) && lbBtn) {
                    HICON hIcon = nullptr;
                    HRESULT hrIcon = lbBtn->GetIcon(&hIcon);
                    bool iconOk = false;
                    if (SUCCEEDED(hrIcon) && hIcon) {
                        ICONINFO ii = {};
                        if (GetIconInfo(hIcon, &ii)) {
                            BITMAP bm = {};
                            if (ii.hbmColor && GetObjectW(ii.hbmColor, sizeof(BITMAP), &bm) == sizeof(BITMAP)) {
                                iconOk = (bm.bmWidth >= 16 && bm.bmWidth <= 64 &&
                                          bm.bmWidth == bm.bmHeight &&
                                          bm.bmWidth == expectedSmIcon);
                            }
                            if (ii.hbmColor) DeleteObject(ii.hbmColor);
                            if (ii.hbmMask) DeleteObject(ii.hbmMask);
                        }
                        DestroyIcon(hIcon);
                    }
                    Expect(iconOk, "Section 14e: LangBarButton::GetIcon renders crisp square HICON at native SM_CXSMICON size");
                    lbBtn->Release();
                }
            }
        }

        SetKeyboardState(savedKeys);
        uxSvc->Deactivate();
        uxSvc->Release();
        SetEnvironmentVariableW(L"KEYKEYWIN_USER_DIR", tempUser.wstring().c_str());
    }

    // 15. VFR-1, VFR-2 & CB-8: {0,0} origin DPI, Shift+1..9 wide badges, non-activating popup drag,
    //     and ITfTextEditSink::OnEndEdit / OnSetFocus pending Shift-tap cancellation.
    {
        // 15a. GetWindowDpiSafe with {0,0} origin anchor and explicit hasFallbackPt=true
        UINT originDpi = GetWindowDpiSafe(nullptr, POINT{0, 0}, true);
        Expect(originDpi >= 96 && originDpi <= 480,
               "Section 15a: GetWindowDpiSafe(nullptr, {0,0}, true) resolves valid primary monitor DPI");

        // 15b. CandidateWindow Shift+1..9 wide badge widening & non-activating drag
        CandidateWindow cw;
        Expect(cw.ensureCreated(GetModuleHandleW(nullptr)), "Section 15b: CandidateWindow created");
        RECT caret = {220, 220, 222, 244};

        CandidateWindowData normalData;
        normalData.candidates = {L"\u9999\u6E2F\u7279\u5225\u884C\u653F\u5340", L"\u5EE3\u6771\u8A71"};
        normalData.selectionKeys = {L'1', L'2'};
        normalData.pageCount = 1;
        normalData.fontSizePt = 14;
        cw.updateAndShow(normalData, caret);
        RECT rcNormal = {};
        GetWindowRect(cw.hwnd(), &rcNormal);

        CandidateWindowData shiftBadgeData = normalData;
        shiftBadgeData.selectionKeys = {L'!', L'@'}; // Associated Phrases -> ⇧1, ⇧2
        size_t draggedClickIdx = 999;
        cw.setCallbacks([&](size_t idx) { draggedClickIdx = idx; }, nullptr);
        cw.updateAndShow(shiftBadgeData, caret);
        RECT rcShift = {};
        GetWindowRect(cw.hwnd(), &rcShift);
        Expect((rcShift.right - rcShift.left) > (rcNormal.right - rcNormal.left),
               "Section 15b: Associated Phrases '!@' (⇧1/⇧2) widens CandidateWindow key box cleanly");

        // Drag CandidateWindow by (+24, +18) and confirm window moved without firing selection callback
        RECT beforeDrag = {};
        GetWindowRect(cw.hwnd(), &beforeDrag);
        SendMessageW(cw.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(10, 10));
        SendMessageW(cw.hwnd(), WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(34, 28));
        SendMessageW(cw.hwnd(), WM_LBUTTONUP, 0, MAKELPARAM(34, 28));
        RECT afterDrag = {};
        GetWindowRect(cw.hwnd(), &afterDrag);
        Expect(afterDrag.left == beforeDrag.left + 24 && afterDrag.top == beforeDrag.top + 18 &&
               draggedClickIdx == 999,
               "Section 15b: CandidateWindow non-activating mouse drag moves popup without accidental selection");
        cw.destroy();

        // 15c. SymbolWindow non-activating mouse drag moves popup without accidental symbol click
        SymbolWindow sw;
        Expect(sw.ensureCreated(GetModuleHandleW(nullptr)), "Section 15c: SymbolWindow created");
        std::vector<KeyKeySymbolCategory> symCats(1);
        symCats[0].name = L"\u5E38\u7528\u6A19\u9EDE";
        symCats[0].isButtonList = true;
        symCats[0].items = {L"\uFF0C", L"\u3002"};
        std::wstring pickedSym;
        sw.setOnSymbolSelected([&](const std::wstring& s) { pickedSym = s; });
        sw.show(symCats, caret, "Light");
        RECT swBefore = {};
        GetWindowRect(sw.hwnd(), &swBefore);
        SendMessageW(sw.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(16, 12));
        SendMessageW(sw.hwnd(), WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(46, 32));
        SendMessageW(sw.hwnd(), WM_LBUTTONUP, 0, MAKELPARAM(46, 32));
        RECT swAfter = {};
        GetWindowRect(sw.hwnd(), &swAfter);
        Expect(swAfter.left == swBefore.left + 30 && swAfter.top == swBefore.top + 20 &&
               pickedSym.empty(),
               "Section 15c: SymbolWindow non-activating mouse drag moves popup without accidental symbol pick");
        sw.destroy();

        // 15d. CB-8 TSF ITfTextEditSink QI + OnEndEdit / OnSetFocus pending Shift-tap cancel
        class MockExternalEditRecord final : public ITfEditRecord {
        public:
            STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
                if (!ppv) return E_INVALIDARG;
                if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditRecord)) {
                    *ppv = static_cast<ITfEditRecord*>(this);
                    AddRef();
                    return S_OK;
                }
                *ppv = nullptr;
                return E_NOINTERFACE;
            }
            STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
            STDMETHODIMP_(ULONG) Release() override { return static_cast<ULONG>(InterlockedDecrement(&m_ref)); }
            STDMETHODIMP GetSelectionStatus(BOOL* pfChanged) override {
                if (pfChanged) *pfChanged = TRUE;
                return S_OK;
            }
            STDMETHODIMP GetTextAndPropertyUpdates(DWORD, const GUID**, ULONG, IEnumTfRanges** ppEnum) override {
                if (ppEnum) *ppEnum = nullptr;
                return E_NOTIMPL;
            }
        private:
            volatile LONG m_ref = 1;
        };

        // Reset plist to default Shift-toggle mode before ActivateEx for Shift-tap / InWriteSession checks
        {
            std::ofstream shiftPlist(tempUser / "com.keykeywin.KeyKey.plist", std::ios::binary);
            shiftPlist << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                       << "<plist version=\"1.0\"><dict>\n"
                       << "  <key>PrimaryInputMethod</key><string>SmartCantonese</string>\n"
                       << "  <key>EnablesCapsLockAsAlphanumericModeToggle</key><string>false</string>\n"
                       << "</dict></plist>\n";
        }
        MockThreadMgr editTm;
        auto* editSvc = new KeyKeyTextService();
        Expect(SUCCEEDED(editSvc->ActivateEx(&editTm, 55, 0)), "Section 15d: ActivateEx succeeds for ITfTextEditSink test");
        MockEditableTfContext editCtx;
        MockSingleContextDocMgr editDocMgr(&editCtx);
        // OnSetFocus(docMgr) must advise IID_ITfTextEditSink directly onto editCtx's ITfSource!
        editSvc->OnSetFocus(&editDocMgr, nullptr);
        Expect(editCtx.textEditSink != nullptr,
               "Section 15d: KeyKeyTextService advises IID_ITfTextEditSink on focused context via ITfSource");

        BYTE savedKeys15[256] = {};
        GetKeyboardState(savedKeys15);
        BYTE shiftDownKeys[256] = {};
        shiftDownKeys[VK_SHIFT] = 0x80;
        SetKeyboardState(shiftDownKeys);
        BOOL eaten = FALSE;
        editSvc->OnKeyDown(&editCtx, VK_SHIFT, 0, &eaten);

        // Simulate external host selection change (Shift+Click in Notepad/Word) before Shift release
        MockExternalEditRecord extRec;
        if (editCtx.textEditSink) {
            // Own write session (InWriteSession == TRUE) must NOT cancel pending Shift tap
            editCtx.activeWriteClientId = 55;
            editCtx.textEditSink->OnEndEdit(&editCtx, 1, &extRec);
            editCtx.activeWriteClientId = TF_CLIENTID_NULL;
        }
        BYTE shiftUpKeys[256] = {};
        SetKeyboardState(shiftUpKeys);
        editSvc->OnKeyUp(&editCtx, VK_SHIFT, 0, &eaten);
        Expect(editSvc->isAlphanumericMode(),
               "Section 15d: Own ITfContext::InWriteSession OnEndEdit preserves pending Shift tap");
        // Return to Chinese mode for external edit check
        SetKeyboardState(shiftDownKeys);
        editSvc->OnKeyDown(&editCtx, VK_SHIFT, 0, &eaten);
        SetKeyboardState(shiftUpKeys);
        editSvc->OnKeyUp(&editCtx, VK_SHIFT, 0, &eaten);
        Expect(!editSvc->isAlphanumericMode(), "Section 15d: Back in Chinese mode before external OnEndEdit check");

        SetKeyboardState(shiftDownKeys);
        editSvc->OnKeyDown(&editCtx, VK_SHIFT, 0, &eaten);
        if (editCtx.textEditSink) {
            editCtx.textEditSink->OnEndEdit(&editCtx, 1, &extRec);
        }
        SetKeyboardState(shiftUpKeys);
        editSvc->OnKeyUp(&editCtx, VK_SHIFT, 0, &eaten);
        Expect(!editSvc->isAlphanumericMode(),
               "Section 15d: External ITfTextEditSink::OnEndEdit cancels pending Shift tap (Shift+Click guard)");

        // Also verify OnSetFocus cancels pending Shift tap
        SetKeyboardState(shiftDownKeys);
        editSvc->OnKeyDown(&editCtx, VK_SHIFT, 0, &eaten);
        editSvc->OnSetFocus(FALSE);
        SetKeyboardState(shiftUpKeys);
        editSvc->OnKeyUp(&editCtx, VK_SHIFT, 0, &eaten);
        Expect(!editSvc->isAlphanumericMode(),
               "Section 15d: OnSetFocus cancels pending Shift tap before Shift release");

        SetKeyboardState(savedKeys15);
        editSvc->Deactivate();
        Expect(editCtx.textEditSink == nullptr,
               "Section 15d: Deactivate cleanly unadvises IID_ITfTextEditSink from focused context");
        editSvc->Release();

        // Verify OnTestKeyDown(VK_CAPITAL) commits active SmartCantonese composition residue even when host skips OnKeyDown
        {
            std::ofstream capPlist(tempUser / "com.keykeywin.KeyKey.plist", std::ios::binary);
            capPlist << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                     << "<plist version=\"1.0\"><dict>\n"
                     << "  <key>PrimaryInputMethod</key><string>SmartCantonese</string>\n"
                     << "  <key>EnablesCapsLockAsAlphanumericModeToggle</key><string>true</string>\n"
                     << "</dict></plist>\n";
        }
        MockThreadMgr capTm;
        auto* capSvc = new KeyKeyTextService();
        Expect(SUCCEEDED(capSvc->ActivateEx(&capTm, 56, 0)), "Section 15d: ActivateEx succeeds for CapsLock OnTestKeyDown test");
        MockEditableTfContext capCtx;
        BYTE plainKeys[256] = {};
        SetKeyboardState(plainKeys);
        capSvc->OnKeyDown(&capCtx, 'H', 0, &eaten);
        capSvc->OnKeyDown(&capCtx, 'O', 0, &eaten);
        capSvc->OnKeyDown(&capCtx, 'U', 0, &eaten);
        size_t commitsBeforeCap = capCtx.backend.committedHistory.size();
        BYTE capsKeys[256] = {};
        capsKeys[VK_CAPITAL] = 0x81;
        SetKeyboardState(capsKeys);
        eaten = TRUE;
        capSvc->OnTestKeyDown(&capCtx, VK_CAPITAL, 0, &eaten);
        Expect(eaten == FALSE && capCtx.backend.committedHistory.size() > commitsBeforeCap &&
               !capCtx.backend.committedHistory.back().empty() &&
               capCtx.backend.currentComposingText.empty(),
               "Section 15d: OnTestKeyDown(VK_CAPITAL) commits active residue and returns *pfEaten=FALSE for OS Caps Lock toggle");
        SetKeyboardState(savedKeys15);
        capSvc->Deactivate();
        capSvc->Release();

        // 15e. Compact Persistent SymbolWindow with full-width 18-category dropdown (`✓`),
        //      10x4 symbol grid, Emoji/User Defined scrollable list + [Send]/[Edit], and Tab cycling
        for (const std::string& loc : std::vector<std::string>{"zh-HK", "zh-CN", "en"}) {
            std::filesystem::path symUser = tempUser / ("sym_tabs_" + loc);
            std::filesystem::create_directories(symUser, ec);
            {
                std::ofstream pl(symUser / "com.keykeywin.KeyKey.plist", std::ios::binary);
                pl << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                   << "<plist version=\"1.0\"><dict><key>UiLanguage</key><string>" << loc << "</string></dict></plist>\n";
            }
            KeyKeyEngineRuntime rt(dataDir, symUser.wstring(), loc);
            Expect(rt.isInitialized(), "Section 15e: Runtime initialized for SymbolWindow dropdown test (" + loc + ")");
            auto cats = rt.symbolCategories();
            Expect(cats.size() == 18, "Section 15e: Exactly 18 deduplicated symbol categories loaded (" + loc + ")");

            SymbolWindow sw;
            Expect(sw.ensureCreated(GetModuleHandleW(nullptr)), "Section 15e: SymbolWindow created (" + loc + ")");
            RECT anchor = {120, 420, 380, 452};
            sw.show(cats, anchor, "Light", loc, 0);

            RECT ddRect = sw.categoryDropdownRect();
            Expect(ddRect.right - ddRect.left >= 180 && ddRect.bottom > ddRect.top,
                   "Section 15e: Full-width category dropdown button sized cleanly (" + loc + ")");
            HMENU hCatMenu = sw.buildCategoryPopupMenu();
            Expect(hCatMenu != nullptr && GetMenuItemCount(hCatMenu) == static_cast<int>(cats.size()),
                   "Section 15e: Category dropdown popup menu contains all 18 categories (" + loc + ")");
            if (hCatMenu) {
                MENUITEMINFOW mi = {};
                mi.cbSize = sizeof(mi);
                mi.fMask = MIIM_STATE;
                bool firstChecked = (GetMenuItemInfoW(hCatMenu, 0, TRUE, &mi) != FALSE) && ((mi.fState & MFS_CHECKED) != 0);
                Expect(firstChecked, "Section 15e: Active category displays checkmark in dropdown menu (" + loc + ")");
                DestroyMenu(hCatMenu);
            }

            // Cycle Tab through every category 0 -> 17 -> 0 and check list-mode [Send]/[Edit] on Emoji/User Defined
            std::set<size_t> visited;
            visited.insert(sw.selectedCategory());
            bool sawListModeControls = false;
            for (size_t step = 0; step < cats.size(); ++step) {
                std::wstring outSym;
                sw.handleNavigationKey(VK_TAB, false, outSym);
                size_t cur = sw.selectedCategory();
                visited.insert(cur);
                if (!cats[cur].isButtonList) {
                    RECT sendR = sw.sendButtonRect();
                    RECT editR = sw.editButtonRect();
                    if (sendR.right > sendR.left && editR.right > editR.left) {
                        sawListModeControls = true;
                    }
                }
            }
            Expect(visited.size() == cats.size(), "Section 15e: Tab cycling reaches all 18 categories (" + loc + ")");
            Expect(sawListModeControls, "Section 15e: Emoji / User Defined list mode exposes [Send] and [Edit...] controls (" + loc + ")");

            // Verify multi-click persistence (clicking an item commits via callback AND keeps window open)
            std::vector<std::wstring> clickedSyms;
            sw.setOnSymbolSelected([&](const std::wstring& s) { clickedSyms.push_back(s); });
            sw.selectCategory(0, false);
            if (sw.itemRects().size() >= 2) {
                RECT r0 = sw.itemRects()[0];
                RECT r1 = sw.itemRects()[1];
                SendMessageW(sw.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM((r0.left + r0.right) / 2, (r0.top + r0.bottom) / 2));
                SendMessageW(sw.hwnd(), WM_LBUTTONUP, 0, MAKELPARAM((r0.left + r0.right) / 2, (r0.top + r0.bottom) / 2));
                SendMessageW(sw.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM((r1.left + r1.right) / 2, (r1.top + r1.bottom) / 2));
                SendMessageW(sw.hwnd(), WM_LBUTTONUP, 0, MAKELPARAM((r1.left + r1.right) / 2, (r1.top + r1.bottom) / 2));
            }
            Expect(clickedSyms.size() == 2 && sw.isVisible(),
                   "Section 15e: Clicking multiple symbols commits each AND keeps persistent SymbolWindow open (" + loc + ")");
            sw.destroy();
        }

        // 15f. Pre-install gap closure TSF regressions:
        //      - Dynamic GUID_KeyKeyPreservedKey_CycleIM (Ctrl+\) UnpreserveKey / PreserveKey sync
        //      - en-HK tray menu & English mode tooltip parity
        //      - WM_MOUSELEAVE clears hover state cleanly on CandidateWindow and SymbolWindow
        {
            std::filesystem::path preUser = tempUser / "pre_install_tsf";
            std::filesystem::create_directories(preUser, ec);
            {
                std::ofstream pl(preUser / "com.keykeywin.KeyKey.plist", std::ios::binary);
                pl << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                   << "<plist version=\"1.0\"><dict>"
                   << "<key>PrimaryInputMethod</key><string>SmartCantonese</string>"
                   << "<key>UiLanguage</key><string>en-HK</string>"
                   << "<key>ToggleInputMethodWithControlBackslash</key><string>true</string>"
                   << "</dict></plist>\n";
            }
            SetEnvironmentVariableW(L"KEYKEYWIN_USER_DIR", preUser.wstring().c_str());

            MockThreadMgr preTm;
            auto* preSvc = new KeyKeyTextService();
            Expect(SUCCEEDED(preSvc->ActivateEx(&preTm, 71, 0)), "Section 15f: ActivateEx succeeds for en-HK & Ctrl+\\ test");
            Expect(preTm.hasPreservedKey(GUID_KeyKeyPreservedKey_CycleIM),
                   "Section 15f: Ctrl+\\ CycleIM preserved when ToggleInputMethodWithControlBackslash=true");
            {
                BSTR dispBstr = nullptr;
                Expect(SUCCEEDED(preSvc->GetDisplayName(&dispBstr)) && dispBstr != nullptr &&
                       std::wstring(dispBstr) == L"KeyKey Preferences",
                       "Section 15f: GetDisplayName localizes en-HK to English");
                if (dispBstr) SysFreeString(dispBstr);
            }

            // Check en-HK tray menu & English mode tooltip parity
            preSvc->toggleAlphanumericFromLangBar();
            Expect(preSvc->currentModeTooltip() == L"KeyKey - English Mode",
                   "Section 15f: en-HK alphanumeric mode tooltip renders English");
            if (preTm.activeLangBarItem) {
                ITfLangBarItemButton* lbBtn = nullptr;
                if (SUCCEEDED(preTm.activeLangBarItem->QueryInterface(IID_ITfLangBarItemButton, reinterpret_cast<void**>(&lbBtn))) && lbBtn) {
                    auto* concreteBtn = static_cast<KeyKeyLangBarButton*>(lbBtn);
                    HMENU hPopup = concreteBtn->buildWin32PopupMenu();
                    bool foundEnPref = false;
                    if (hPopup) {
                        int count = GetMenuItemCount(hPopup);
                        for (int mi = 0; mi < count; ++mi) {
                            wchar_t labelBuf[128] = {};
                            if (GetMenuStringW(hPopup, static_cast<UINT>(mi), labelBuf, ARRAYSIZE(labelBuf), MF_BYPOSITION) > 0 &&
                                std::wstring(labelBuf) == L"Preferences...") {
                                foundEnPref = true;
                                break;
                            }
                        }
                        DestroyMenu(hPopup);
                    }
                    Expect(foundEnPref, "Section 15f: en-HK tray menu localizes items in English");
                    lbBtn->Release();
                }
            }
            preSvc->toggleAlphanumericFromLangBar();

            // Disable Ctrl+\ in plist and switch UiLanguage to zh-SG; verify OnSetFocus dynamically unpreserves CycleIM and localizes GetDisplayName
            {
                std::ofstream pl(preUser / "com.keykeywin.KeyKey.plist", std::ios::binary);
                pl << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                   << "<plist version=\"1.0\"><dict>"
                   << "<key>PrimaryInputMethod</key><string>SmartCantonese</string>"
                   << "<key>UiLanguage</key><string>zh-SG</string>"
                   << "<key>ToggleInputMethodWithControlBackslash</key><string>false</string>"
                   << "</dict></plist>\n";
            }
            KeyKeyEngineRuntime::SignalConfigReloadEvent();
            MockEditableTfContext focusCtx15f;
            MockSingleContextDocMgr focusDoc15f(&focusCtx15f);
            preSvc->OnSetFocus(&focusDoc15f, nullptr);
            Expect(!preTm.hasPreservedKey(GUID_KeyKeyPreservedKey_CycleIM),
                   "Section 15f: Disabling ToggleInputMethodWithControlBackslash dynamically unpreserves Ctrl+\\");
            {
                BSTR dispBstr = nullptr;
                Expect(SUCCEEDED(preSvc->GetDisplayName(&dispBstr)) && dispBstr != nullptr &&
                       std::wstring(dispBstr) == L"KeyKey \u504F\u597D\u8BBE\u7F6E",
                       "Section 15f: GetDisplayName localizes zh-SG to Simplified Chinese");
                if (dispBstr) SysFreeString(dispBstr);
            }
            if (preTm.activeLangBarItem) {
                ITfLangBarItemButton* lbBtn = nullptr;
                if (SUCCEEDED(preTm.activeLangBarItem->QueryInterface(IID_ITfLangBarItemButton, reinterpret_cast<void**>(&lbBtn))) && lbBtn) {
                    auto* concreteBtn = static_cast<KeyKeyLangBarButton*>(lbBtn);
                    HMENU hPopup = concreteBtn->buildWin32PopupMenu();
                    bool foundCnUpdate = false;
                    if (hPopup) {
                        wchar_t labelBuf[128] = {};
                        if (GetMenuStringW(hPopup, 1011, labelBuf, ARRAYSIZE(labelBuf), MF_BYCOMMAND) > 0 &&
                            std::wstring(labelBuf) == L"\u68C0\u67E5\u66F4\u65B0...") {
                            foundCnUpdate = true;
                        }
                        DestroyMenu(hPopup);
                    }
                    Expect(foundCnUpdate, "Section 15f: zh-SG tray menu localizes Check for Updates (id=1011) to Simplified Chinese");
                    lbBtn->Release();
                }
            }

            // Re-enable Ctrl+\ and verify OnSetFocus dynamically re-preserves GUID_KeyKeyPreservedKey_CycleIM
            {
                std::ofstream pl(preUser / "com.keykeywin.KeyKey.plist", std::ios::binary);
                pl << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                   << "<plist version=\"1.0\"><dict>"
                   << "<key>PrimaryInputMethod</key><string>SmartCantonese</string>"
                   << "<key>UiLanguage</key><string>en-HK</string>"
                   << "<key>ToggleInputMethodWithControlBackslash</key><string>true</string>"
                   << "</dict></plist>\n";
            }
            KeyKeyEngineRuntime::SignalConfigReloadEvent();
            preSvc->OnSetFocus(&focusDoc15f, nullptr);
            Expect(preTm.hasPreservedKey(GUID_KeyKeyPreservedKey_CycleIM),
                   "Section 15f: Re-enabling ToggleInputMethodWithControlBackslash dynamically re-preserves Ctrl+\\");

            // Verify WM_MOUSELEAVE clears hover safely on CandidateWindow and SymbolWindow
            CandidateWindow cw;
            Expect(cw.ensureCreated(GetModuleHandleW(nullptr)), "Section 15f: CandidateWindow created for WM_MOUSELEAVE test");
            CandidateWindowData cd;
            cd.candidates = {L"\u9999\u6E2F", L"\u5EE3\u6771\u8A71"};
            cd.selectionKeys = {L'1', L'2'};
            cd.themeMode = "Light";
            RECT caretRc = {140, 140, 142, 160};
            cw.updateAndShow(cd, caretRc);
            Expect(!cw.itemRects().empty(), "Section 15f: CandidateWindow populates itemRects for hover test");
            const RECT& item0 = cw.itemRects()[0];
            int cx0 = (item0.left + item0.right) / 2;
            int cy0 = (item0.top + item0.bottom) / 2;
            SendMessageW(cw.hwnd(), WM_MOUSEMOVE, 0, MAKELPARAM(cx0, cy0));
            Expect(cw.hoverIndex() == 0, "Section 15f: CandidateWindow WM_MOUSEMOVE over item 0 sets hoverIndex == 0");
            SendMessageW(cw.hwnd(), WM_MOUSELEAVE, 0, 0);
            Expect(cw.hoverIndex() == -1 && cw.isVisible(),
                   "Section 15f: CandidateWindow WM_MOUSELEAVE clears hoverIndex back to -1 while staying visible");
            cw.destroy();

            preSvc->OnSetFocus(nullptr, &focusDoc15f);
            preSvc->Deactivate();
            preSvc->Release();
            SetEnvironmentVariableW(L"KEYKEYWIN_USER_DIR", tempUser.wstring().c_str());
        }

        // 15g. Floating Language Bar (FloatingBarWindow) multi-DPI, 4-theme, 3-locale, Normal/Mini Mode,
        //      non-activating MA_NOACTIVATE, hit-testing, click callbacks, sibling dismissal, and plist persistence.
        {
            std::filesystem::path fbUser = tempUser / "floating_bar_tsf";
            std::filesystem::create_directories(fbUser, ec);
            {
                std::ofstream pl(fbUser / "com.keykeywin.KeyKey.plist", std::ios::binary);
                pl << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                   << "<plist version=\"1.0\"><dict>"
                   << "<key>PrimaryInputMethod</key><string>SmartCantonese</string>"
                   << "<key>UiLanguage</key><string>zh-HK</string>"
                   << "<key>ShouldShowFloatingBar</key><string>true</string>"
                   << "</dict></plist>\n";
            }
            SetEnvironmentVariableW(L"KEYKEYWIN_USER_DIR", fbUser.wstring().c_str());

            // Standalone FloatingBarWindow multi-DPI, theme, locale, Normal/Mini layout & non-overlap audit
            FloatingBarWindow fb;
            Expect(fb.ensureCreated(GetModuleHandleW(nullptr)), "Section 15g: FloatingBarWindow created cleanly");
            Expect(SendMessageW(fb.hwnd(), WM_MOUSEACTIVATE, 0, 0) == MA_NOACTIVATE,
                   "Section 15g: FloatingBarWindow WM_MOUSEACTIVATE returns MA_NOACTIVATE (zero focus theft)");

            const UINT dpis[] = {96, 120, 144, 168, 192, 240};
            const char* themes[] = {"Auto", "Dark", "Light", "Classic"};
            const char* locales[] = {"zh_HK", "zh_CN", "en"};

            bool allLayoutsClean = true;
            for (const char* loc : locales) {
                for (const char* theme : themes) {
                    for (bool mini : {false, true}) {
                        FloatingBarState st;
                        st.imDisplayName = (std::string(loc) == "en") ? L"Smart Cantonese" : L"\u667A\u6167\u7CB5\u8A9E";
                        st.badgeGlyph = L"\u7CB5";
                        st.isAlphanumeric = false;
                        st.isFullWidth = false;
                        st.isSimplified = false;
                        st.symbolAvailable = true;
                        st.miniMode = mini;
                        st.themeMode = theme;
                        st.uiLanguage = loc;
                        fb.show(st, 100, 100);
                        fb.forcePaintForTest();

                        for (UINT dpi : dpis) {
                            int w = 0, h = 0;
                            fb.computeLayoutForDpi(dpi, w, h);
                            if (w <= 0 || h <= 0) {
                                allLayoutsClean = false;
                            }
                            std::vector<FloatingBarPart> expectedParts = mini
                                ? std::vector<FloatingBarPart>{FloatingBarPart::Grip, FloatingBarPart::ChiEng, FloatingBarPart::Settings}
                                : std::vector<FloatingBarPart>{
                                    FloatingBarPart::Grip, FloatingBarPart::InputMethod, FloatingBarPart::ChiEng,
                                    FloatingBarPart::TradSimp, FloatingBarPart::Width, FloatingBarPart::Symbols,
                                    FloatingBarPart::Settings};
                            int prevRight = -1;
                            for (FloatingBarPart part : expectedParts) {
                                RECT pr = fb.partRect(part);
                                if (pr.right <= pr.left || pr.bottom <= pr.top ||
                                    pr.left < prevRight || pr.right > w || pr.bottom > h) {
                                    allLayoutsClean = false;
                                }
                                int mx = (pr.left + pr.right) / 2;
                                int my = (pr.top + pr.bottom) / 2;
                                if (fb.hitTest(mx, my) != part) {
                                    allLayoutsClean = false;
                                }
                                prevRight = pr.right;
                            }
                        }
                    }
                }
            }
            Expect(allLayoutsClean,
                   "Section 15g: FloatingBarWindow passes 6 DPI x 4 themes x 3 locales x Normal/Mini non-overlapping layout & Direct2D paint");

            // Verify sibling floating bar dismissal (`kMsgHideSiblingBar`)
            FloatingBarWindow fbSibling;
            Expect(fbSibling.ensureCreated(GetModuleHandleW(nullptr)), "Section 15g: Sibling FloatingBarWindow created");
            FloatingBarState sibSt;
            sibSt.imDisplayName = L"\u667A\u6167\u7CB5\u8A9E";
            sibSt.badgeGlyph = L"\u7CB5";
            fbSibling.show(sibSt, 120, 120);
            Expect(fbSibling.isVisible(), "Section 15g: Sibling FloatingBarWindow visible before primary show");
            fb.show(sibSt, 100, 100);
            MSG msg = {};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            Expect(!fbSibling.isVisible() && fb.isVisible(),
                   "Section 15g: Showing FloatingBarWindow dismisses sibling floating bars via kMsgHideSiblingBar");
            fbSibling.destroy();
            fb.destroy();

            // FloatingBarAutoHide: fade out when idle, stay hidden on unrelated updates, reveal on a
            // mode change or when the cursor returns to the bar's spot, and stand down off-foreground.
            {
                FloatingBarWindow fbAuto;
                Expect(fbAuto.ensureCreated(GetModuleHandleW(nullptr)), "Section 15g: Auto-hide FloatingBarWindow created");
                fbAuto.setForegroundOverrideForTest(1);
                FloatingBarState ah = sibSt;
                fbAuto.show(ah, 200, 200);
                fbAuto.forceAutoHideNowForTest();
                Expect(fbAuto.isVisible() && !fbAuto.isFadedOut(),
                       "Section 15g: Auto-hide off by default keeps the floating bar visible");

                ah.autoHide = true;
                fbAuto.updateState(ah, 200, 200);
                RECT shown = {};
                GetWindowRect(fbAuto.hwnd(), &shown);
                fbAuto.forceAutoHideNowForTest();
                Expect(!fbAuto.isVisible() && fbAuto.isFadedOut(),
                       "Section 15g: Auto-hide fades the idle floating bar out and really hides it");

                fbAuto.updateState(ah, 200, 200);
                Expect(!fbAuto.isVisible() && fbAuto.isFadedOut(),
                       "Section 15g: Unchanged state updates (typing) keep the auto-hidden bar hidden");

                FloatingBarState ahEng = ah;
                ahEng.isAlphanumeric = true;
                fbAuto.updateState(ahEng, 200, 200);
                Expect(fbAuto.isVisible() && !fbAuto.isFadedOut(),
                       "Section 15g: A Chinese/English switch reveals the auto-hidden bar");

                fbAuto.forceAutoHideNowForTest();
                fbAuto.simulateRevealPollForTest(POINT{shown.left - 50, shown.top - 50});
                Expect(!fbAuto.isVisible() && fbAuto.isFadedOut(),
                       "Section 15g: Cursor away from the bar's spot keeps it hidden");
                fbAuto.simulateRevealPollForTest(POINT{(shown.left + shown.right) / 2, (shown.top + shown.bottom) / 2});
                Expect(fbAuto.isVisible() && !fbAuto.isFadedOut(),
                       "Section 15g: Hovering the bar's spot reveals the auto-hidden bar");

                fbAuto.forceAutoHideNowForTest();
                fbAuto.setForegroundOverrideForTest(0);
                fbAuto.simulateRevealPollForTest(POINT{(shown.left + shown.right) / 2, (shown.top + shown.bottom) / 2});
                Expect(!fbAuto.isVisible() && !fbAuto.isFadedOut(),
                       "Section 15g: Losing foreground while auto-hidden stands the bar down fully");
                fbAuto.destroy();
            }

            // End-to-end TextService + FloatingBarWindow callback & tray toggle integration
            MockThreadMgr fbTm;
            auto* fbSvc = new KeyKeyTextService();
            Expect(SUCCEEDED(fbSvc->ActivateEx(&fbTm, 72, 0)), "Section 15g: ActivateEx creates FloatingBarWindow");
            Expect(fbSvc->isFloatingBarEnabled() && fbSvc->floatingBarWindowForTest().hwnd() != nullptr,
                   "Section 15g: Desktop ActivateEx enables and creates FloatingBarWindow");

            // Click ChiEng, Width, TradSimp, Symbols on FloatingBarWindow and verify state flips cleanly
            bool beforeAlpha = fbSvc->isAlphanumericMode();
            fbSvc->floatingBarWindowMutableForTest().simulateClickPart(FloatingBarPart::ChiEng);
            Expect(fbSvc->isAlphanumericMode() != beforeAlpha,
                   "Section 15g: FloatingBar ChiEng click toggles Chinese/English mode");
            fbSvc->floatingBarWindowMutableForTest().simulateClickPart(FloatingBarPart::ChiEng);

            bool beforeWidth = fbSvc->isFullWidthMode();
            fbSvc->floatingBarWindowMutableForTest().simulateClickPart(FloatingBarPart::Width);
            Expect(fbSvc->isFullWidthMode() != beforeWidth,
                   "Section 15g: FloatingBar Width click toggles Half/Full width mode");
            fbSvc->floatingBarWindowMutableForTest().simulateClickPart(FloatingBarPart::Width);

            bool beforeSimp = fbSvc->isSimplifiedChineseEnabled();
            fbSvc->floatingBarWindowMutableForTest().simulateClickPart(FloatingBarPart::TradSimp);
            Expect(fbSvc->isSimplifiedChineseEnabled() != beforeSimp,
                   "Section 15g: FloatingBar TradSimp click toggles Traditional/Simplified output");
            fbSvc->floatingBarWindowMutableForTest().simulateClickPart(FloatingBarPart::TradSimp);

            fbSvc->floatingBarWindowMutableForTest().simulateClickPart(FloatingBarPart::Symbols);
            Expect(fbSvc->symbolWindowForTest().isVisible(),
                   "Section 15g: FloatingBar Symbols click opens SymbolWindow");
            fbSvc->floatingBarWindowMutableForTest().simulateClickPart(FloatingBarPart::Symbols);
            Expect(!fbSvc->symbolWindowForTest().isVisible(),
                   "Section 15g: Second FloatingBar Symbols click toggles SymbolWindow closed");
            fbSvc->floatingBarWindowMutableForTest().simulateClickPart(FloatingBarPart::Symbols);
            Expect(fbSvc->symbolWindowForTest().isVisible(),
                   "Section 15g: Third FloatingBar Symbols click re-opens SymbolWindow before focus loss");
            fbSvc->OnSetFocus(FALSE);
            Expect(!fbSvc->floatingBarWindowForTest().isVisible() && !fbSvc->symbolWindowForTest().isVisible(),
                   "Section 15g: OnSetFocus(FALSE) hides FloatingBarWindow and SymbolWindow");

            // Verify Mini Mode toggle persists to plist, docks flush to right screen edge, AND preserves active Cantonese composition
            Expect(!fbSvc->isFloatingBarMiniMode(), "Section 15g: Mini Mode defaults to false");
            fbSvc->floatingBarWindowMutableForTest().show(fbSvc->floatingBarWindowForTest().state(), -1, -1);
            fbSvc->engineSessionForTest()->handleOVKey('s', 0);
            fbSvc->engineSessionForTest()->handleOVKey('i', 0);
            fbSvc->engineSessionForTest()->handleOVKey('k', 0);
            Expect(fbSvc->engineSessionForTest()->isComposing(), "Section 15g: Active Cantonese composition before Mini Mode toggle");
            fbSvc->toggleFloatingBarMiniModeFromUi();
            {
                KeyKeyPlistWriter verifyMini(KeyKeyEngineRuntime::WideToUtf8((fbUser / "com.keykeywin.KeyKey.plist").wstring()), true);
                RECT miniRc = {};
                bool gotMiniRc = fbSvc->floatingBarWindowForTest().hwnd() &&
                                 GetWindowRect(fbSvc->floatingBarWindowForTest().hwnd(), &miniRc);
                RECT workArea = {};
                MONITORINFO mi = {};
                mi.cbSize = sizeof(mi);
                HMONITOR mon = MonitorFromPoint(POINT{miniRc.left, miniRc.top}, MONITOR_DEFAULTTONEAREST);
                if (mon && GetMonitorInfoW(mon, &mi)) {
                    workArea = mi.rcWork;
                } else {
                    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
                }
                Expect(gotMiniRc && std::abs(miniRc.right - workArea.right) <= 2,
                       "Section 15g: Toggling Full->Mini docks FloatingBarWindow flush to right screen edge");
                Expect(fbSvc->isFloatingBarMiniMode() &&
                       verifyMini.getString("FloatingBarMiniMode") == "true" &&
                       fbSvc->engineSessionForTest()->isComposing(),
                       "Section 15g: toggleFloatingBarMiniModeFromUi persists FloatingBarMiniMode=true and preserves active composition");
            }
            fbSvc->engineSessionForTest()->clearComposition();
            fbSvc->toggleFloatingBarMiniModeFromUi();
            Expect(!fbSvc->isFloatingBarMiniMode(), "Section 15g: toggleFloatingBarMiniModeFromUi restores Normal Mode");

            // Verify every custom Candidate color name exposed in Preferences (including DarkGray & LightGray)
            // parses cleanly in ThemeHelper and luminance-flips default text when Background crosses dark/light.
            {
                const char* allPrefColors[] = {
                    "Purple", "Blue", "Green", "Red", "Orange", "Yellow",
                    "Black", "DarkGray", "LightGray", "White"
                };
                bool allParsed = true;
                for (const char* name : allPrefColors) {
                    D2D1_COLOR_F parsed = {};
                    if (!TryParseCustomColor(name, parsed)) {
                        allParsed = false;
                    }
                }
                Expect(allParsed, "Section 15g: ThemeHelper TryParseCustomColor parses all 10 Preferences color names including DarkGray & LightGray");
                UiPalette darkOnLight = ResolveUiPaletteWithCustomColors("Light", "", "DarkGray", "");
                UiPalette lightOnDark = ResolveUiPaletteWithCustomColors("Dark", "", "LightGray", "");
                Expect(darkOnLight.isDark && darkOnLight.textPrimary.r > 0.8f &&
                       !lightOnDark.isDark && lightOnDark.textPrimary.r < 0.3f,
                       "Section 15g: Custom DarkGray/LightGray backgrounds flip default text luminance for legibility");
            }

            Expect(fbTm.activeLangBarItem != nullptr,
                   "Section 15g: MockThreadMgr registered activeLangBarItem for tray menu checks");
            if (fbTm.activeLangBarItem) {
                ITfLangBarItemButton* lbBtn = nullptr;
                HRESULT qiHr = fbTm.activeLangBarItem->QueryInterface(IID_ITfLangBarItemButton, reinterpret_cast<void**>(&lbBtn));
                Expect(SUCCEEDED(qiHr) && lbBtn != nullptr,
                       "Section 15g: activeLangBarItem implements ITfLangBarItemButton");
                if (SUCCEEDED(qiHr) && lbBtn) {
                    auto* concreteBtn = static_cast<KeyKeyLangBarButton*>(lbBtn);
                    HMENU hTray = concreteBtn->buildWin32PopupMenu(false);
                    HMENU hImMenu = concreteBtn->buildInputMethodPopupMenu();
                    MENUITEMINFOW fbMenuInfo = {};
                    fbMenuInfo.cbSize = sizeof(fbMenuInfo);
                    fbMenuInfo.fMask = MIIM_ID | MIIM_STATE;
                    bool hasShowToggle = hTray && (GetMenuItemInfoW(hTray, 1008, FALSE, &fbMenuInfo) != FALSE) &&
                                         ((fbMenuInfo.fState & MFS_CHECKED) != 0);
                    Expect(hasShowToggle,
                           "Section 15g: Tray popup menu includes checked 'Show Floating Language Bar' (ID 1008)");
                    Expect(hImMenu != nullptr && GetMenuItemCount(hImMenu) >= 3,
                           "Section 15g: FloatingBar InputMethod dropdown menu builds enabled IM list + Import .cin");
                    if (hTray) DestroyMenu(hTray);
                    if (hImMenu) DestroyMenu(hImMenu);
                    // Toggle via tray command ID 1008 -> hides bar & persists ShouldShowFloatingBar=false to plist
                    concreteBtn->executeMenuCommand(1008);
                    {
                        KeyKeyPlistWriter verifyHide(KeyKeyEngineRuntime::WideToUtf8((fbUser / "com.keykeywin.KeyKey.plist").wstring()), true);
                        Expect(!fbSvc->isFloatingBarEnabled() &&
                               !fbSvc->floatingBarWindowForTest().isVisible() &&
                               verifyHide.getString("ShouldShowFloatingBar") == "false",
                               "Section 15g: Tray menu ID 1008 hides FloatingBarWindow and persists ShouldShowFloatingBar=false");
                    }
                    concreteBtn->executeMenuCommand(1008);
                    Expect(fbSvc->isFloatingBarEnabled(),
                           "Section 15g: Tray menu ID 1008 re-enables FloatingBarWindow");
                    lbBtn->Release();
                }
            }

            // Secure mode & UILess mode must never expose FloatingBarWindow
            fbSvc->Deactivate();
            fbSvc->Release();
            auto* secFbSvc = new KeyKeyTextService();
            Expect(SUCCEEDED(secFbSvc->ActivateEx(&fbTm, 73, TF_TMF_SECUREMODE)) &&
                   !secFbSvc->isFloatingBarEnabled() &&
                   secFbSvc->floatingBarWindowForTest().hwnd() == nullptr,
                   "Section 15g: Secure mode suppresses FloatingBarWindow creation");
            secFbSvc->Deactivate();
            secFbSvc->Release();

            // Section 15i: Extended Win+Space (>2.5s) foreground-return wait + same-thread
            // KeyKey -> English (foreign OPENCLOSE=0) -> KeyKey profile switch via ITfActiveLanguageProfileNotifySink
            {
                MockThreadMgr profTm;
                auto* profSvc = new KeyKeyTextService();
                Expect(SUCCEEDED(profSvc->ActivateEx(&profTm, 74, 0)) &&
                       profTm.activeProfileSinkCount == 1 &&
                       profSvc->isProfileActiveForTest(),
                       "Section 15i: ActivateEx advises ITfActiveLanguageProfileNotifySink and starts profile-active");

                // 1. Extended Win+Space (>2.5s = 25 ticks > old 8-tick / 960ms failure cap) deferred FloatingBar reveal
                auto& bar = profSvc->floatingBarWindowMutableForTest();
                bar.hide();
                bar.setForegroundOverrideForTest(0); // Simulate ShellExperienceHost holding foreground during Win+Space
                bar.scheduleShowWhenForeground(bar.state(), 100, 100);
                Expect(!bar.isVisible() && bar.isDeferredShowPendingForTest(),
                       "Section 15i: scheduleShowWhenForeground stays deferred while Win+Space flyout owns foreground");
                for (int tick = 0; tick < 25; ++tick) {
                    SendMessageW(bar.hwnd(), WM_TIMER, FloatingBarWindow::deferredShowTimerIdForTest(), 0);
                }
                Expect(!bar.isVisible() && bar.isDeferredShowPendingForTest(),
                       "Section 15i: FloatingBarWindow still waits cleanly after 25 ticks (2.5s > legacy 960ms timeout)");
                bar.setForegroundOverrideForTest(1); // User releases Win -> host app regains foreground
                SendMessageW(bar.hwnd(), WM_TIMER, FloatingBarWindow::deferredShowTimerIdForTest(), 0);
                Expect(bar.isVisible() && !bar.isDeferredShowPendingForTest(),
                       "Section 15i: FloatingBarWindow reveals immediately once host app regains foreground after >2.5s");

                // 2. Same-thread KeyKey -> English -> KeyKey profile switch + foreign OPENCLOSE=0 isolation
                MockEditableTfContext profCtx;
                profSvc->engineSessionForTest()->handleOVKey('s', 0);
                profSvc->engineSessionForTest()->handleOVKey('i', 0);
                profSvc->engineSessionForTest()->handleOVKey('k', 0);
                Expect(!profSvc->isAlphanumericMode() && profSvc->engineSessionForTest()->isComposing(),
                       "Section 15i: KeyKey starts in Chinese mode with active Cantonese composition");

                // Switch away to English: OnActivated(KeyKey, FALSE)
                Expect(SUCCEEDED(profSvc->OnActivated(CLSID_KeyKeyTextService, GUID_KeyKeyProfile, FALSE)),
                       "Section 15i: OnActivated(KeyKey, FALSE) succeeds");
                Expect(!profSvc->isProfileActiveForTest() &&
                       !bar.isVisible() &&
                       !profSvc->engineSessionForTest()->isComposing(),
                       "Section 15i: Switching away to English hides FloatingBar, clears composition, and marks profile inactive");

                // While inactive, typing keys must pass straight through and foreign OPENCLOSE=0 must NOT strand KeyKey in English
                BOOL eatenWhileInactive = TRUE;
                Expect(SUCCEEDED(profSvc->OnTestKeyDown(&profCtx, 'A', 0, &eatenWhileInactive)) && !eatenWhileInactive,
                       "Section 15i: Inactive KeyKey profile does not eat keystrokes");
                Expect(SUCCEEDED(profSvc->OnChange(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE)) &&
                       !profSvc->isAlphanumericMode(),
                       "Section 15i: Foreign OPENCLOSE compartment event while inactive does not flip KeyKey into English mode");

                // Switch back to KeyKey: OnActivated(KeyKey, TRUE)
                Expect(SUCCEEDED(profSvc->OnActivated(CLSID_KeyKeyTextService, GUID_KeyKeyProfile, TRUE)),
                       "Section 15i: OnActivated(KeyKey, TRUE) succeeds");
                Expect(profSvc->isProfileActiveForTest() &&
                       !profSvc->isAlphanumericMode() &&
                       bar.isVisible(),
                       "Section 15i: Switching back to KeyKey restores Chinese mode and immediately re-shows FloatingBarWindow");

                // Windows 11 language-change notification (CLSID_NULL / GUID_NULL / TRUE) and co-active
                // non-keyboard TIP activations (e.g., Voice Typing Win+H, Handwriting/Pen) must NOT
                // deactivate KeyKey, hide the FloatingBar, or disable Chinese input.
                Expect(SUCCEEDED(profSvc->OnActivated(CLSID_NULL, GUID_NULL, TRUE)),
                       "Section 15i: OnActivated(CLSID_NULL, GUID_NULL, TRUE) language-change notice succeeds");
                Expect(profSvc->isProfileActiveForTest() && bar.isVisible(),
                       "Section 15i: CLSID_NULL language-change notification leaves KeyKey active and FloatingBar visible");
                static const CLSID kFakeSpeechTipClsid =
                    { 0x11111111, 0x2222, 0x3333, { 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb } };
                static const GUID kFakeSpeechProfileGuid =
                    { 0xaaaaaaaa, 0xbbbb, 0xcccc, { 0xdd, 0xee, 0xff, 0x01, 0x02, 0x03, 0x04, 0x05 } };
                Expect(SUCCEEDED(profSvc->OnActivated(kFakeSpeechTipClsid, kFakeSpeechProfileGuid, TRUE)) &&
                       SUCCEEDED(profSvc->OnActivated(kFakeSpeechTipClsid, kFakeSpeechProfileGuid, FALSE)),
                       "Section 15i: Co-active non-keyboard TIP OnActivated(TRUE/FALSE) succeeds");
                Expect(profSvc->isProfileActiveForTest() && bar.isVisible(),
                       "Section 15i: Co-active non-keyboard TIP activation/deactivation leaves KeyKey active and FloatingBar visible");

                // Typing Chinese after switch-back + foreign non-keyboard notices must produce live Cantonese candidates
                BOOL eatenAfterSwitch = FALSE;
                Expect(SUCCEEDED(profSvc->OnTestKeyDown(&profCtx, 'S', 0, &eatenAfterSwitch)) && eatenAfterSwitch,
                       "Section 15i: Active KeyKey profile still handles keystrokes after foreign/CLSID_NULL notices");
                KeyKeyStepResult cStep;
                for (char ch : std::string("sik")) {
                    cStep = profSvc->engineSessionForTest()->handleOVKey(static_cast<int>(ch), 0);
                }
                bool hasCantoCand = cStep.candidateVisible && !cStep.candidates.empty();
                Expect(hasCantoCand,
                       "Section 15i: Typing 'sik' after English -> KeyKey switch produces live Cantonese word-selection candidates");

                bar.setForegroundOverrideForTest(-1);
                profSvc->Deactivate();
                Expect(profTm.activeProfileSinkCount == 0,
                       "Section 15i: Deactivate cleanly unadvises ITfActiveLanguageProfileNotifySink");
                profSvc->Release();
            }

            // Section 15j: Chromium Omnibox (IS_URL) & HTML <textarea> (IS_DEFAULT) VK_SPACE candidate paging:
            // verifies zero redundant compRange->SetText writes, zero per-keystroke input-scope read locks
            // during active composition, resilience to transient TF_E_SYNCHRONOUS refusal mid-composition,
            // and immediate m_runtime release/re-acquisition across Deactivate() -> ActivateEx().
            {
                std::filesystem::path chromeUser = tempUser / "chrome_space_paging_tsf";
                std::filesystem::create_directories(chromeUser, ec);
                {
                    std::ofstream ofs(chromeUser / "com.keykeywin.KeyKey.plist", std::ios::binary);
                    ofs << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                        << "<plist version=\"1.0\"><dict>\n"
                        << "  <key>PrimaryInputMethod</key><string>SmartCantonese</string>\n"
                        << "</dict></plist>\n";
                }
                {
                    std::ofstream ofs(chromeUser / "com.keykeywin.KeyKey.SmartCantonese.plist", std::ios::binary);
                    ofs << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                        << "<plist version=\"1.0\"><dict>\n"
                        << "  <key>RomanizationScheme</key><string>Yale</string>\n"
                        << "  <key>UseSpaceAsFirstCandidateSelectionKey</key><string>false</string>\n"
                        << "</dict></plist>\n";
                }
                SetEnvironmentVariableW(L"KEYKEYWIN_USER_DIR", chromeUser.wstring().c_str());

                MockThreadMgr chromeTm;
                auto* chromeSvc = new KeyKeyTextService();
                Expect(SUCCEEDED(chromeSvc->ActivateEx(&chromeTm, 75, 0)) && chromeSvc->hasRuntimeForTest(),
                       "Section 15j: ActivateEx initializes runtime for Chromium Omnibox/textarea Space paging test");

                BYTE savedKeys[256] = {};
                GetKeyboardState(savedKeys);
                BYTE plainKeys[256] = {};
                SetKeyboardState(plainKeys);

                auto dispatchFullKey = [&](MockEditableTfContext& ctx, WPARAM vk) -> bool {
                    BOOL eatenTestDown = FALSE;
                    BOOL eatenDown = FALSE;
                    BOOL eatenTestUp = FALSE;
                    BOOL eatenUp = FALSE;
                    chromeSvc->OnTestKeyDown(&ctx, vk, 0, &eatenTestDown);
                    if (eatenTestDown) {
                        chromeSvc->OnKeyDown(&ctx, vk, 0, &eatenDown);
                    }
                    chromeSvc->OnTestKeyUp(&ctx, vk, 0, &eatenTestUp);
                    if (eatenTestUp) {
                        chromeSvc->OnKeyUp(&ctx, vk, 0, &eatenUp);
                    }
                    return eatenTestDown != FALSE && eatenDown != FALSE;
                };

                // 15j-1. Chrome Omnibox (IS_URL) 4-phase typing & Space paging
                MockEditableTfContext omniboxCtx;
                omniboxCtx.exposeInputScope = true;
                omniboxCtx.inputScopeProp.scope = IS_URL;
                omniboxCtx.backend.provideActiveView = true;
                omniboxCtx.backend.layoutRect = RECT{120, 64, 122, 88};

                Expect(dispatchFullKey(omniboxCtx, 'S') &&
                       dispatchFullKey(omniboxCtx, 'I') &&
                       dispatchFullKey(omniboxCtx, 'K'),
                       "Section 15j: Typing 'sik' into Chrome Omnibox (IS_URL) eats all 3 keystrokes");
                Expect(chromeSvc->hasActiveCompositionForTest() &&
                       omniboxCtx.backend.currentComposingText == L"\u98DF" &&
                       chromeSvc->lastCandidateWindowDataForTest().currentPage == 0 &&
                       chromeSvc->lastCandidateWindowDataForTest().pageCount >= 3,
                       "Section 15j: 'sik' establishes inline composition '食' on candidate page 0 with >= 3 pages");

                const int setTextBeforeSpace = omniboxCtx.backend.setTextCount;
                const int readLocksBeforeSpace = omniboxCtx.backend.readOnlyEditSessionCount;

                Expect(dispatchFullKey(omniboxCtx, VK_SPACE),
                       "Section 15j: VK_SPACE in Chrome Omnibox is eaten on OnTestKeyDown and OnKeyDown");
                Expect(chromeSvc->hasActiveCompositionForTest() &&
                       omniboxCtx.backend.committedHistory.empty() &&
                       omniboxCtx.backend.currentComposingText == L"\u98DF" &&
                       chromeSvc->lastCandidateWindowDataForTest().currentPage == 1,
                       "Section 15j: VK_SPACE pages 0 -> 1 in Chrome Omnibox without committing candidate #1");
                Expect(omniboxCtx.backend.setTextCount == setTextBeforeSpace,
                       "Section 15j: Candidate-only VK_SPACE page flip performs ZERO redundant compRange->SetText calls");
                Expect(omniboxCtx.backend.readOnlyEditSessionCount == readLocksBeforeSpace,
                       "Section 15j: Active-composition VK_SPACE performs ZERO per-keystroke input-scope read locks");

                // 15j-2. Transient TF_E_SYNCHRONOUS lock refusal mid-composition (e.g. Chrome async Blink IPC)
                omniboxCtx.backend.blockSyncAndQueueAsync = true;
                Expect(dispatchFullKey(omniboxCtx, VK_SPACE),
                       "Section 15j: VK_SPACE still eaten when Chromium transiently refuses sync locks mid-composition");
                Expect(chromeSvc->hasActiveCompositionForTest() &&
                       omniboxCtx.backend.committedHistory.empty() &&
                       omniboxCtx.backend.currentComposingText == L"\u98DF" &&
                       chromeSvc->lastCandidateWindowDataForTest().currentPage == 2,
                       "Section 15j: Transient TF_E_SYNCHRONOUS mid-composition pages 1 -> 2 with zero premature commit");
                omniboxCtx.backend.blockSyncAndQueueAsync = false;

                // 15j-3. Deactivate() releases m_runtime immediately for Cicero hot-swap, and ActivateEx() re-acquires cleanly
                chromeSvc->Deactivate();
                Expect(!chromeSvc->hasRuntimeForTest(),
                       "Section 15j: Deactivate() resets m_runtime immediately so KeyKeyLexicon.klm unmaps on live upgrade");
                Expect(SUCCEEDED(chromeSvc->ActivateEx(&chromeTm, 76, 0)) && chromeSvc->hasRuntimeForTest(),
                       "Section 15j: Re-activating KeyKeyTextService after Deactivate() cleanly re-acquires m_runtime");

                // 15j-4. HTML <textarea> (IS_DEFAULT) 4-phase typing & Space paging after reactivation
                MockEditableTfContext textareaCtx;
                textareaCtx.exposeInputScope = true;
                textareaCtx.inputScopeProp.scope = IS_DEFAULT;
                textareaCtx.backend.provideActiveView = true;
                textareaCtx.backend.layoutRect = RECT{240, 260, 242, 284};
                Expect(dispatchFullKey(textareaCtx, 'S') &&
                       dispatchFullKey(textareaCtx, 'I') &&
                       dispatchFullKey(textareaCtx, 'K'),
                       "Section 15j: Typing 'sik' into HTML <textarea> (IS_DEFAULT) eats all 3 keystrokes");
                const int taSetTextBefore = textareaCtx.backend.setTextCount;
                const int taReadBefore = textareaCtx.backend.readOnlyEditSessionCount;
                Expect(dispatchFullKey(textareaCtx, VK_SPACE) &&
                       chromeSvc->hasActiveCompositionForTest() &&
                       textareaCtx.backend.committedHistory.empty() &&
                       chromeSvc->lastCandidateWindowDataForTest().currentPage == 1 &&
                       textareaCtx.backend.setTextCount == taSetTextBefore &&
                       textareaCtx.backend.readOnlyEditSessionCount == taReadBefore,
                       "Section 15j: HTML <textarea> VK_SPACE pages 0 -> 1 with zero commit, zero SetText, and zero extra read locks");

                SetKeyboardState(savedKeys);
                chromeSvc->Deactivate();
                chromeSvc->Release();
            }

            // Section 16: WinSpaceFastSwitchArchitecture — lazy 6 auxiliary popup HWNDs with preserved
            // Ctrl+Alt+, / Ctrl+Alt+. keys, <15ms warm Deactivate()->ActivateEx() round-trip, and
            // immediate KLM unmapping via Local\KeyKeyWin_EvictRuntimeEvent + DllCanUnloadNow().
            {
                std::filesystem::path fastData = tempUser / "fast_switch_data";
                std::filesystem::path fastUser = tempUser / "fast_switch_user";
                std::filesystem::create_directories(fastData / "Databases", ec);
                std::filesystem::create_directories(fastUser, ec);
                std::filesystem::path srcKlm = std::filesystem::path(dataDir) / "Databases" / "KeyKeyLexicon.klm";
                std::filesystem::path dstKlm = fastData / "Databases" / "KeyKeyLexicon.klm";
                std::filesystem::copy_file(srcKlm, dstKlm, std::filesystem::copy_options::overwrite_existing, ec);
                Expect(!ec && std::filesystem::exists(dstKlm),
                       "Section 16: Isolated KeyKeyLexicon.klm staged for Win+Space fast-switch and eviction test");

                SetEnvironmentVariableW(L"KEYKEYWIN_DATA_DIR", fastData.wstring().c_str());
                SetEnvironmentVariableW(L"KEYKEYWIN_USER_DIR", fastUser.wstring().c_str());
                KeyKeyEngineRuntime::EvictSharedInstance();

                MockThreadMgr fastTm;
                auto* fastSvc = new KeyKeyTextService();
                Expect(SUCCEEDED(fastSvc->ActivateEx(&fastTm, 88, 0)),
                       "Section 16: ActivateEx succeeds for Win+Space fast-switch test");

                // 16a. All 6 auxiliary popup HWNDs stay null (lazy!) at ActivateEx while preserved keys remain active
                Expect(fastSvc->candidateWindowForTest().hwnd() == nullptr &&
                       fastSvc->inputBufferWindowForTest().hwnd() == nullptr &&
                       fastSvc->punctuationKeyboardWindowForTest().hwnd() == nullptr &&
                       fastSvc->notifyWindowForTest().hwnd() == nullptr &&
                       fastSvc->toolTipWindowForTest().hwnd() == nullptr &&
                       fastSvc->symbolWindowForTest().hwnd() == nullptr,
                       "Section 16a: All 6 auxiliary popup HWNDs are created lazily (nullptr right after ActivateEx)");
                Expect(fastSvc->floatingBarWindowForTest().hwnd() != nullptr &&
                       fastSvc->isSymbolPickerAvailable() &&
                       fastSvc->isPunctuationKeyboardAvailable() &&
                       fastTm.hasPreservedKey(GUID_KeyKeyPreservedKey_Symbol) &&
                       fastTm.hasPreservedKey(GUID_KeyKeyPreservedKey_SymbolTable),
                       "Section 16a: FloatingBar HWND, Symbol/Punctuation availability, and Ctrl+Alt+, / . preserved keys stay active with lazy popups");

                // 16b. 5 warm Deactivate() -> ActivateEx() Win+Space round-trips deterministically reuse
                //      the warm process runtime and FloatingBar HWND while keeping all 6 auxiliary popups lazy
                fastSvc->floatingBarWindowMutableForTest().setForegroundOverrideForTest(0); // Simulate Win+Space flyout owning foreground
                const KeyKeyEngineRuntime* initialRuntimePtr = KeyKeyEngineRuntime::SharedInstance(g_hInstance).get();
                const HWND initialFloatingBarHwnd = fastSvc->floatingBarWindowForTest().hwnd();
                Expect(initialRuntimePtr != nullptr && initialFloatingBarHwnd != nullptr,
                       "Section 16b: Pre-loop warm runtime and FloatingBar HWND are active");

                bool sameRuntimeAllCycles = true;
                bool sameFloatingBarHwndAllCycles = true;
                bool lazyPopupsNullAllCycles = true;
                std::vector<double> switchSamplesMs;
                switchSamplesMs.reserve(5);
                for (int i = 0; i < 5; ++i) {
                    auto t0 = std::chrono::steady_clock::now();
                    fastSvc->Deactivate();
                    HRESULT hrRe = fastSvc->ActivateEx(&fastTm, 89 + static_cast<TfClientId>(i), 0);
                    auto t1 = std::chrono::steady_clock::now();
                    Expect(SUCCEEDED(hrRe), "Section 16b: Warm ActivateEx iteration succeeds");
                    switchSamplesMs.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());

                    if (KeyKeyEngineRuntime::SharedInstance(g_hInstance).get() != initialRuntimePtr) {
                        sameRuntimeAllCycles = false;
                    }
                    if (fastSvc->floatingBarWindowForTest().hwnd() != initialFloatingBarHwnd) {
                        sameFloatingBarHwndAllCycles = false;
                    }
                    if (fastSvc->candidateWindowForTest().hwnd() != nullptr ||
                        fastSvc->inputBufferWindowForTest().hwnd() != nullptr ||
                        fastSvc->punctuationKeyboardWindowForTest().hwnd() != nullptr ||
                        fastSvc->notifyWindowForTest().hwnd() != nullptr ||
                        fastSvc->toolTipWindowForTest().hwnd() != nullptr ||
                        fastSvc->symbolWindowForTest().hwnd() != nullptr) {
                        lazyPopupsNullAllCycles = false;
                    }
                }
                double totalSwitchMs = 0.0;
                for (double s : switchSamplesMs) totalSwitchMs += s;
                const double avgSwitchMs = totalSwitchMs / static_cast<double>(switchSamplesMs.size());
                std::sort(switchSamplesMs.begin(), switchSamplesMs.end());
                const double medianSwitchMs = switchSamplesMs[switchSamplesMs.size() / 2];
                std::cout << "  [Section 16b] Warm Deactivate+ActivateEx avg=" << avgSwitchMs
                          << " ms, median=" << medianSwitchMs << " ms" << std::endl;
                Expect(sameRuntimeAllCycles,
                       "Section 16b: Warm Deactivate()->ActivateEx() reuses the exact same cached runtime across all 5 cycles");
                Expect(sameFloatingBarHwndAllCycles,
                       "Section 16b: Warm Deactivate()->ActivateEx() reuses the FloatingBar HWND without destroy/recreate thrashing");
                Expect(lazyPopupsNullAllCycles,
                       "Section 16b: All 6 auxiliary popup HWNDs stay lazily uncreated across all 5 warm switch cycles");
                fastSvc->floatingBarWindowMutableForTest().setForegroundOverrideForTest(-1);

                // 16c. Already-inactive host (Deactivate ran BEFORE eviction event, DllRefCount > 0):
                //      signaling Local\KeyKeyWin_EvictRuntimeEvent + DllCanUnloadNow() unmaps dstKlm immediately
                //      even while fastSvc still retains a COM reference.
                fastSvc->Deactivate();
                Expect(DllCanUnloadNow() == S_FALSE,
                       "Section 16c: DllCanUnloadNow returns S_FALSE while deactivated service is still referenced");

                HANDLE hEvict = CreateEventW(nullptr, TRUE, TRUE, KeyKeyEngineRuntime::kRuntimeEvictEventName);
                Expect(hEvict != nullptr, "Section 16c: Created signaled Local\\KeyKeyWin_EvictRuntimeEvent");
                Expect(DllCanUnloadNow() == S_FALSE,
                       "Section 16c: DllCanUnloadNow returns S_FALSE when DllRefCount > 0 while evicting warm cache on signaled event");

                std::error_code delEc;
                bool removed = std::filesystem::remove(dstKlm, delEc);
                Expect(removed && !delEc && !std::filesystem::exists(dstKlm),
                       "Section 16c: Signaled Local\\KeyKeyWin_EvictRuntimeEvent + DllCanUnloadNow unmaps KeyKeyLexicon.klm immediately even for an already-inactive referenced host");

                fastSvc->Release();
                if (hEvict) {
                    ResetEvent(hEvict);
                    CloseHandle(hEvict);
                }

                // Also verify DllCanUnloadNow() returns S_OK once all COM refs are released
                Expect(DllCanUnloadNow() == S_OK,
                       "Section 16c: DllCanUnloadNow returns S_OK and evicts shared caches when COM refcount reaches 0");

                SetEnvironmentVariableW(L"KEYKEYWIN_DATA_DIR", dataDir.c_str());
            }

            // 17. Wave 1 TSF, Password-Safety, Async-Popup, Direct2D Device-Loss & Mixed-DPI Regressions
            {
                std::filesystem::path w1User = tempUser / "wave1_tsf_user";
                std::filesystem::create_directories(w1User, ec);
                {
                    std::ofstream loaderPlist(w1User / "com.keykeywin.KeyKey.plist", std::ios::binary);
                    loaderPlist << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                                << "<plist version=\"1.0\"><dict>\n"
                                << "  <key>PrimaryInputMethod</key><string>SmartCantonese</string>\n"
                                << "  <key>ShouldShowFloatingBar</key><string>true</string>\n"
                                << "  <key>ShouldUseTransparentStatusBar</key><string>true</string>\n"
                                << "</dict></plist>\n";
                }
                SetEnvironmentVariableW(L"KEYKEYWIN_USER_DIR", w1User.wstring().c_str());
                KeyKeyEngineRuntime::EvictSharedInstance();

                MockThreadMgr w1Tm;
                auto* w1Svc = new KeyKeyTextService();
                Expect(SUCCEEDED(w1Svc->ActivateEx(&w1Tm, 120, 0)),
                       "Section 17: ActivateEx succeeds for Wave 1 TSF regression suite");

                // 17a. B-08: Single-context Chromium floating-buffer password flip (IS_DEFAULT -> IS_PASSWORD)
                //      must NOT keep eating keys when m_composition == nullptr and m_usingFloatingInputBuffer == true.
                {
                    MockEditableTfContext chromeCtx;
                    chromeCtx.exposeInputScope = true;
                    chromeCtx.inputScopeProp.scope = IS_DEFAULT;
                    chromeCtx.backend.rejectStartCompositionNullOk = true; // Force floating input buffer
                    chromeCtx.backend.provideActiveView = true;
                    chromeCtx.backend.layoutRect = RECT{320, 260, 322, 282};
                    MockSingleContextDocMgr chromeDoc(&chromeCtx);
                    w1Svc->OnSetFocus(&chromeDoc, nullptr);

                    BOOL eaten = FALSE;
                    w1Svc->OnTestKeyDown(&chromeCtx, 'G', 0, &eaten);
                    Expect(eaten == TRUE, "Section 17a: 'g' eaten in non-password floating-buffer context");
                    w1Svc->OnKeyDown(&chromeCtx, 'G', 0, &eaten);
                    w1Svc->OnTestKeyDown(&chromeCtx, 'O', 0, &eaten);
                    w1Svc->OnKeyDown(&chromeCtx, 'O', 0, &eaten);
                    Expect(w1Svc->isUsingFloatingInputBufferForTest() &&
                           !w1Svc->hasActiveCompositionForTest() &&
                           w1Svc->inputBufferWindowForTest().isVisible() &&
                           w1Svc->candidateWindowForTest().isVisible(),
                           "Section 17a: Floating input buffer + candidate window active with m_composition == nullptr");

                    // Same ITfContext* flips dynamically to IS_PASSWORD (Chromium SPA / HTML password field focus)
                    chromeCtx.inputScopeProp.scope = IS_PASSWORD;
                    eaten = TRUE;
                    w1Svc->OnTestKeyDown(&chromeCtx, 'A', 0, &eaten);
                    Expect(eaten == FALSE,
                           "Section 17a: Single-context IS_PASSWORD transition immediately passes key through (*pfEaten == FALSE)");
                    Expect(!w1Svc->isUsingFloatingInputBufferForTest() &&
                           !w1Svc->inputBufferWindowForTest().isVisible() &&
                           !w1Svc->candidateWindowForTest().isVisible(),
                           "Section 17a: Password transition hides floating input buffer & candidate window and clears session");
                }

                // 17b. B-07: Null-context OnPreservedKey & OnKeyUp fall back to m_activeContext
                {
                    MockEditableTfContext inlineCtx;
                    inlineCtx.backend.rejectStartCompositionNullOk = false;
                    MockSingleContextDocMgr inlineDoc(&inlineCtx);
                    w1Svc->OnSetFocus(&inlineDoc, nullptr);

                    BOOL eaten = FALSE;
                    w1Svc->OnTestKeyDown(&inlineCtx, 'G', 0, &eaten);
                    w1Svc->OnKeyDown(&inlineCtx, 'G', 0, &eaten);
                    w1Svc->OnTestKeyDown(&inlineCtx, 'O', 0, &eaten);
                    w1Svc->OnKeyDown(&inlineCtx, 'O', 0, &eaten);
                    Expect(w1Svc->hasActiveCompositionForTest(),
                           "Section 17b: Inline composition established before null-context preserved key");

                    eaten = FALSE;
                    w1Svc->OnPreservedKey(nullptr, GUID_KeyKeyPreservedKey_CycleIM, &eaten);
                    Expect(eaten == TRUE && !w1Svc->hasActiveCompositionForTest(),
                           "Section 17b: OnPreservedKey(nullptr, CycleIM) resolves m_activeContext and ends inline composition cleanly");

                    // Switch back to SmartCantonese and ensure Chinese mode after VK_SHIFT tap
                    w1Svc->selectInputMethodFromLangBar("SmartCantonese");
                    eaten = FALSE;
                    w1Svc->OnKeyDown(&inlineCtx, VK_SHIFT, 0, &eaten);
                    eaten = FALSE;
                    w1Svc->OnKeyUp(nullptr, VK_SHIFT, 0, &eaten);
                    Expect(!w1Svc->hasActiveCompositionForTest(),
                           "Section 17b: OnKeyUp(nullptr, VK_SHIFT) completes cleanly via m_activeContext");
                    if (w1Svc->engineSessionForTest()) {
                        w1Svc->engineSessionForTest()->setAlphanumericMode(false);
                    }
                }

                // 17c. B-10, B-11, B-12: Async deferred tooltip, OnCompositionTerminated clearing m_pendingCommitText,
                //      and failed floating-buffer commit hiding popups
                {
                    MockEditableTfContext asyncCtx;
                    asyncCtx.backend.blockSyncAndQueueAsync = true;
                    MockSingleContextDocMgr asyncDoc(&asyncCtx);
                    w1Svc->OnSetFocus(&asyncDoc, nullptr);

                    KeyKeyStepResult asyncStep;
                    asyncStep.handled = true;
                    asyncStep.committedText = L"\u597D"; // 好
                    asyncStep.toolTipText = L"AsyncDeferredTooltip";
                    HRESULT hrAsync = w1Svc->applyStepResultForTest(&asyncCtx, asyncStep);
                    Expect(hrAsync == TF_S_ASYNC &&
                           w1Svc->pendingCommitText() == L"\u597D" &&
                           !w1Svc->toolTipWindowForTest().isVisible(),
                           "Section 17c: TF_S_ASYNC defers auxiliary tooltip until async edit session executes");

                    Expect(!asyncCtx.backend.queuedAsyncSessions.empty() &&
                           SUCCEEDED(asyncCtx.backend.drainOldestAsyncSession()),
                           "Section 17c: Queued async edit session drained cleanly");
                    Expect(w1Svc->pendingCommitText().empty() &&
                           w1Svc->toolTipWindowForTest().isVisible() &&
                           !asyncCtx.backend.committedHistory.empty() &&
                           asyncCtx.backend.committedHistory.back() == L"\u597D",
                           "Section 17c: Async completion commits text, clears pendingCommitText, and reveals deferred tooltip");

                    // Queue a second async commit, then trigger OnCompositionTerminated -> clears pendingCommitText (B-11)
                    KeyKeyStepResult asyncStep2;
                    asyncStep2.handled = true;
                    asyncStep2.committedText = L"\u5F85"; // 待
                    HRESULT hrAsync2 = w1Svc->applyStepResultForTest(&asyncCtx, asyncStep2);
                    Expect(hrAsync2 == TF_S_ASYNC && w1Svc->pendingCommitText() == L"\u5F85",
                           "Section 17c: Second async commit queued before termination");
                    w1Svc->OnCompositionTerminated(1, nullptr);
                    Expect(w1Svc->pendingCommitText().empty(),
                           "Section 17c: OnCompositionTerminated clears stale m_pendingCommitText (B-11)");
                    while (!asyncCtx.backend.queuedAsyncSessions.empty()) {
                        asyncCtx.backend.drainOldestAsyncSession();
                    }

                    // Failed floating-buffer commit must clean up floating input buffer & candidate popups (B-10)
                    MockEditableTfContext failFloatCtx;
                    failFloatCtx.backend.rejectStartCompositionNullOk = true;
                    MockSingleContextDocMgr failFloatDoc(&failFloatCtx);
                    w1Svc->OnSetFocus(&failFloatDoc, nullptr);
                    BOOL eaten = FALSE;
                    w1Svc->OnTestKeyDown(&failFloatCtx, 'G', 0, &eaten);
                    w1Svc->OnKeyDown(&failFloatCtx, 'G', 0, &eaten);
                    Expect(w1Svc->isUsingFloatingInputBufferForTest() &&
                           w1Svc->inputBufferWindowForTest().isVisible(),
                           "Section 17c: Floating buffer visible prior to failed commit");
                    failFloatCtx.backend.failSetText = true;
                    KeyKeyStepResult commitFailStep;
                    commitFailStep.handled = true;
                    commitFailStep.committedText = L"\u9AD8"; // 高
                    HRESULT hrFail = w1Svc->applyStepResultForTest(&failFloatCtx, commitFailStep);
                    Expect(FAILED(hrFail) &&
                           !w1Svc->isUsingFloatingInputBufferForTest() &&
                           !w1Svc->inputBufferWindowForTest().isVisible() &&
                           !w1Svc->candidateWindowForTest().isVisible(),
                           "Section 17c: Failed floating-buffer commit hides InputBufferWindow & CandidateWindow cleanly (B-10)");
                }

                // 17d. B-03: SymbolWindow custom DropdownMenuRunner callback selects category cleanly
                {
                    auto cats = KeyKeyEngineRuntime::SharedInstance(g_hInstance)->symbolCategories();
                    auto& symWin = w1Svc->symbolWindowMutableForTest();
                    symWin.ensureCreated(g_hInstance);
                    bool runnerCalled = false;
                    symWin.setDropdownMenuRunner([&runnerCalled](HMENU hMenu, POINT) -> UINT {
                        runnerCalled = (hMenu != nullptr);
                        if (hMenu) {
                            DestroyMenu(hMenu);
                        }
                        return 102; // category index 2
                    });
                    symWin.show(cats, RECT{200, 200, 202, 224}, "Light", "zh_HK", 0);
                    symWin.triggerCategoryDropdownForTest();
                    Expect(runnerCalled && symWin.selectedCategory() == 2,
                           "Section 17d: SymbolWindow DropdownMenuRunner executes cleanly and selects category 2 (B-03)");
                }

                // 17e. B-13: FloatingBarWindow mouse-leave reset & SymbolWindow/PunctuationKeyboardWindow capture release on hide()
                {
                    auto& fb = w1Svc->floatingBarWindowMutableForTest();
                    fb.setForegroundOverrideForTest(1);
                    FloatingBarState fbState;
                    fbState.imDisplayName = L"\u5EE3\u6771\u8A71";
                    fbState.badgeGlyph = L"\u7CB5";
                    fbState.transparentStatusBar = true;
                    fb.show(fbState, 120, 120);
                    SendMessageW(fb.hwnd(), WM_MOUSEMOVE, 0, MAKELPARAM(10, 10));
                    Expect(fb.isTrackingMouseLeaveForTest(),
                           "Section 17e: FloatingBar tracks mouse leave on WM_MOUSEMOVE");
                    fb.hide();
                    Expect(!fb.isTrackingMouseLeaveForTest(),
                           "Section 17e: FloatingBar::hide() resets m_trackingMouseLeave = false (B-13)");
                    fb.show(fbState, 120, 120);
                    BYTE alpha = 255;
                    DWORD flags = 0;
                    GetLayeredWindowAttributes(fb.hwnd(), nullptr, &alpha, &flags);
                    Expect(!fb.isTrackingMouseLeaveForTest() && alpha < 255,
                           "Section 17e: Re-shown transparent FloatingBar starts translucent without stuck mouse-leave state");
                    fb.setForegroundOverrideForTest(-1);

                    auto& symWin = w1Svc->symbolWindowMutableForTest();
                    SetCapture(symWin.hwnd());
                    symWin.hide();
                    Expect(GetCapture() != symWin.hwnd(),
                           "Section 17e: SymbolWindow::hide() releases Win32 mouse capture (B-13)");

                    auto& puncWin = w1Svc->punctuationKeyboardWindowMutableForTest();
                    puncWin.ensureCreated(g_hInstance);
                    puncWin.show(RECT{200, 200, 202, 224}, false, "Light", "zh_HK");
                    SetCapture(puncWin.hwnd());
                    puncWin.hide();
                    Expect(GetCapture() != puncWin.hwnd(),
                           "Section 17e: PunctuationKeyboardWindow::hide() releases Win32 mouse capture (B-13)");
                }

                // 17f. B-15: Direct2D D2DERR_RECREATE_TARGET bounded single retry across all 6 popup windows
                {
                    auto cats = KeyKeyEngineRuntime::SharedInstance(g_hInstance)->symbolCategories();
                    auto& fb = w1Svc->floatingBarWindowMutableForTest();
                    fb.setForegroundOverrideForTest(1);
                    FloatingBarState fbState;
                    fbState.imDisplayName = L"\u5EE3\u6771\u8A71";
                    fbState.badgeGlyph = L"\u7CB5";
                    fb.show(fbState, 140, 140);
                    fb.forceRecreateTargetOnceForTest();
                    fb.forcePaintForTest();
                    Expect(fb.hasRenderTargetForTest(),
                           "Section 17f: FloatingBarWindow recovers from D2DERR_RECREATE_TARGET in single render retry");

                    auto& cand = w1Svc->candidateWindowMutableForTest();
                    cand.ensureCreated(g_hInstance);
                    CandidateWindowData cdata;
                    cdata.candidates = {L"\u9AD8", L"\u544A"};
                    cdata.selectionKeys = {L'1', L'2'};
                    cand.updateAndShow(cdata, RECT{200, 200, 202, 224});
                    cand.forceRecreateTargetOnceForTest();
                    InvalidateRect(cand.hwnd(), nullptr, FALSE);
                    UpdateWindow(cand.hwnd());
                    Expect(cand.hasRenderTargetForTest(),
                           "Section 17f: CandidateWindow recovers from D2DERR_RECREATE_TARGET in single render retry");

                    auto& notify = w1Svc->notifyWindowMutableForTest();
                    notify.ensureCreated(g_hInstance);
                    notify.showToast(L"KeyKeyWin", L"Device-loss recovery check", RECT{200, 200, 202, 224}, true, "Light");
                    notify.forceRecreateTargetOnceForTest();
                    InvalidateRect(notify.hwnd(), nullptr, FALSE);
                    UpdateWindow(notify.hwnd());
                    Expect(notify.hasRenderTargetForTest(),
                           "Section 17f: NotifyWindow recovers from D2DERR_RECREATE_TARGET in single render retry");

                    auto& ib = w1Svc->inputBufferWindowMutableForTest();
                    ib.ensureCreated(g_hInstance);
                    InputBufferWindowData ibData;
                    ibData.composingText = L"go";
                    ibData.cursorIndex = 2;
                    ib.updateAndShow(ibData, RECT{200, 200, 202, 224});
                    ib.forceRecreateTargetOnceForTest();
                    InvalidateRect(ib.hwnd(), nullptr, FALSE);
                    UpdateWindow(ib.hwnd());
                    Expect(ib.hasRenderTargetForTest(),
                           "Section 17f: InputBufferWindow recovers from D2DERR_RECREATE_TARGET in single render retry");

                    auto& sym = w1Svc->symbolWindowMutableForTest();
                    sym.show(cats, RECT{200, 200, 202, 224}, "Light", "zh_HK", 0);
                    sym.forceRecreateTargetOnceForTest();
                    InvalidateRect(sym.hwnd(), nullptr, FALSE);
                    UpdateWindow(sym.hwnd());
                    Expect(sym.hasRenderTargetForTest(),
                           "Section 17f: SymbolWindow recovers from D2DERR_RECREATE_TARGET in single render retry");

                    auto& punc = w1Svc->punctuationKeyboardWindowMutableForTest();
                    punc.show(RECT{200, 200, 202, 224}, false, "Light", "zh_HK");
                    punc.forceRecreateTargetOnceForTest();
                    InvalidateRect(punc.hwnd(), nullptr, FALSE);
                    UpdateWindow(punc.hwnd());
                    Expect(punc.hasRenderTargetForTest(),
                           "Section 17f: PunctuationKeyboardWindow recovers from D2DERR_RECREATE_TARGET in single render retry");

                    // 17g. B-16: WM_DPICHANGED same-DPI stale rect guard & genuine DPI transition
                    auto verifyDpiGuard = [&](HWND hwnd, UINT curDpi, const char* label, auto getDpiFn) {
                        RECT before = {};
                        GetWindowRect(hwnd, &before);
                        RECT bogus = {10, 10, 42, 42};
                        SendMessageW(hwnd, WM_DPICHANGED, MAKEWPARAM(curDpi, curDpi), reinterpret_cast<LPARAM>(&bogus));
                        RECT afterSame = {};
                        GetWindowRect(hwnd, &afterSame);
                        Expect((afterSame.right - afterSame.left) == (before.right - before.left) &&
                               (afterSame.bottom - afterSame.top) == (before.bottom - before.top),
                               std::string("Section 17g: ") + label + " ignores same-DPI WM_DPICHANGED stale suggested rect (B-16)");

                        UINT targetDpi = (curDpi == 96) ? 144 : 96;
                        RECT suggested = {100, 100, 460, 320};
                        SendMessageW(hwnd, WM_DPICHANGED, MAKEWPARAM(targetDpi, targetDpi), reinterpret_cast<LPARAM>(&suggested));
                        Expect(getDpiFn() == targetDpi,
                               std::string("Section 17g: ") + label + " transitions layoutDpi on genuine WM_DPICHANGED");
                    };
                    verifyDpiGuard(cand.hwnd(), cand.layoutDpiForTest(), "CandidateWindow", [&]() { return cand.layoutDpiForTest(); });
                    verifyDpiGuard(notify.hwnd(), notify.layoutDpiForTest(), "NotifyWindow", [&]() { return notify.layoutDpiForTest(); });
                    verifyDpiGuard(fb.hwnd(), fb.layoutDpiForTest(), "FloatingBarWindow", [&]() { return fb.layoutDpiForTest(); });
                    verifyDpiGuard(sym.hwnd(), sym.layoutDpiForTest(), "SymbolWindow", [&]() { return sym.layoutDpiForTest(); });
                    verifyDpiGuard(ib.hwnd(), ib.layoutDpiForTest(), "InputBufferWindow", [&]() { return ib.layoutDpiForTest(); });
                    verifyDpiGuard(punc.hwnd(), punc.layoutDpiForTest(), "PunctuationKeyboardWindow", [&]() { return punc.layoutDpiForTest(); });

                    fb.setForegroundOverrideForTest(-1);
                }

                w1Svc->Deactivate();
                w1Svc->Release();
                KeyKeyEngineRuntime::EvictSharedInstance();
            }

            // Section 18: Wave 3 B-14, B-19, B-21 regression checks
            {
                // 18a. B-14: Cross-process kMsgHideSiblingBar guard & popup drag clamping
                FloatingBarWindow fbW3;
                Expect(fbW3.ensureCreated(GetModuleHandleW(nullptr)), "Section 18a: FloatingBarWindow created");
                fbW3.setForegroundOverrideForTest(1);
                FloatingBarState stW3;
                stW3.imDisplayName = L"\u667A\u6167\u7CB5\u8A9E";
                stW3.badgeGlyph = L"\u7CB5";
                fbW3.show(stW3, 120, 120);
                Expect(fbW3.isVisible(), "Section 18a: FloatingBarWindow visible");
                SendMessageW(fbW3.hwnd(), FloatingBarWindow::kMsgHideSiblingBar,
                             static_cast<WPARAM>(GetCurrentProcessId() ^ 0x1234u), 0);
                Expect(fbW3.isVisible(),
                       "Section 18a: Stale cross-process kMsgHideSiblingBar ignored while process is foreground (B-14)");
                fbW3.setForegroundOverrideForTest(0);
                SendMessageW(fbW3.hwnd(), FloatingBarWindow::kMsgHideSiblingBar,
                             static_cast<WPARAM>(GetCurrentProcessId() ^ 0x1234u), 0);
                Expect(!fbW3.isVisible(),
                       "Section 18a: Cross-process kMsgHideSiblingBar hides bar once process is not foreground (B-14)");
                fbW3.destroy();

                CandidateWindow candW3;
                Expect(candW3.ensureCreated(GetModuleHandleW(nullptr)), "Section 18a: CandidateWindow created for drag clamp");
                CandidateWindowData cdW3;
                cdW3.candidates = {L"\u9999", L"\u6E2F"};
                cdW3.selectionKeys = {L'1', L'2'};
                cdW3.pageCount = 1;
                RECT anchorW3 = {120, 120, 122, 142};
                candW3.updateAndShow(cdW3, anchorW3);
                SendMessageW(candW3.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(4, 4));
                SendMessageW(candW3.hwnd(), WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(-20000, -20000));
                SendMessageW(candW3.hwnd(), WM_LBUTTONUP, 0, MAKELPARAM(-20000, -20000));
                RECT candAfterDrag = {};
                GetWindowRect(candW3.hwnd(), &candAfterDrag);
                HMONITOR monW3 = MonitorFromPoint(POINT{candAfterDrag.left, candAfterDrag.top}, MONITOR_DEFAULTTONEAREST);
                MONITORINFO miW3 = {};
                miW3.cbSize = sizeof(miW3);
                GetMonitorInfoW(monW3, &miW3);
                Expect(candAfterDrag.left >= miW3.rcWork.left && candAfterDrag.top >= miW3.rcWork.top,
                       "Section 18a: CandidateWindow mouse drag stays clamped inside monitor work area (B-14)");
                candW3.destroy();

                // 18b. B-19: KeyKeyCandidateUIElement empty clamp, GetPageIndex E_INVALIDARG, and ITfCandidateListUIElementBehavior
                auto* uiEl = new KeyKeyCandidateUIElement();
                uiEl->updateCandidates({}, 2, 10, 5);
                UINT uiCnt = 99, uiSel = 99, uiPage = 99;
                Expect(SUCCEEDED(uiEl->GetCount(&uiCnt)) && uiCnt == 0 &&
                           SUCCEEDED(uiEl->GetSelection(&uiSel)) && uiSel == 0 &&
                           SUCCEEDED(uiEl->GetCurrentPage(&uiPage)) && uiPage == 0,
                       "Section 18b: Empty candidate list resets selection and currentPage to 0 (B-19)");

                uiEl->updateCandidates({L"\u4E00", L"\u4E8C", L"\u4E09", L"\u56DB", L"\u4E94"}, 0, 2, 1);
                UINT pageCnt = 0;
                Expect(uiEl->GetPageIndex(nullptr, 0, &pageCnt) == S_OK && pageCnt == 3,
                       "Section 18b: GetPageIndex(nullptr) reports page count 3 with S_OK (B-19)");
                UINT smallPages[2] = {};
                Expect(uiEl->GetPageIndex(smallPages, 2, &pageCnt) == E_INVALIDARG && pageCnt == 3,
                       "Section 18b: GetPageIndex undersized buffer returns E_INVALIDARG (B-19)");
                UINT fullPages[3] = {};
                Expect(uiEl->GetPageIndex(fullPages, 3, &pageCnt) == S_OK &&
                           fullPages[0] == 0 && fullPages[1] == 2 && fullPages[2] == 4,
                       "Section 18b: GetPageIndex populates exact page start indices {0, 2, 4}");

                ITfCandidateListUIElementBehavior* beh = nullptr;
                Expect(SUCCEEDED(uiEl->QueryInterface(IID_ITfCandidateListUIElementBehavior, reinterpret_cast<void**>(&beh))) &&
                           beh != nullptr,
                       "Section 18b: QueryInterface exposes ITfCandidateListUIElementBehavior (B-19)");
                if (beh) {
                    UINT selectedOut = 999;
                    int finalizedCount = 0;
                    int abortedCount = 0;
                    uiEl->setBehaviorCallbacks(
                        [&](UINT idx) { selectedOut = idx; },
                        [&]() { ++finalizedCount; },
                        [&]() { ++abortedCount; });
                    Expect(beh->SetSelection(99) == E_INVALIDARG,
                           "Section 18b: ITfCandidateListUIElementBehavior::SetSelection rejects out-of-range index");
                    Expect(beh->SetSelection(3) == S_OK && selectedOut == 3 &&
                               SUCCEEDED(uiEl->GetSelection(&uiSel)) && uiSel == 3 &&
                               SUCCEEDED(uiEl->GetCurrentPage(&uiPage)) && uiPage == 1,
                           "Section 18b: ITfCandidateListUIElementBehavior::SetSelection updates selection/page & invokes callback");
                    Expect(beh->Finalize() == S_OK && finalizedCount == 1 &&
                               beh->Abort() == S_OK && abortedCount == 1,
                           "Section 18b: ITfCandidateListUIElementBehavior::Finalize & Abort invoke callbacks");
                    beh->Release();
                }
                uiEl->Release();

                // End-to-end KeyKeyTextService + KeyKeyEngineSession UILess behavior test (B-19):
                // Verifies Show(TRUE) keeps IsShown() == FALSE under TF_TMF_UIELEMENTENABLEDONLY,
                // SetSelection(1) highlights without committing, and Finalize() commits ONLY syllable 1 once
                // on multi-syllable SmartCantonese ("heunggong") instead of double-committing both syllables.
                {
                    MockThreadMgr uiLessTm;
                    MockEditableTfContext uiLessCtx;
                    MockSingleContextDocMgr uiLessDoc(&uiLessCtx);
                    uiLessTm.focusedDocMgr = &uiLessDoc;

                    auto* uiLessSvc = new KeyKeyTextService();
                    Expect(SUCCEEDED(uiLessSvc->ActivateEx(&uiLessTm, 1, TF_TMF_UIELEMENTENABLEDONLY)),
                           "Section 18b-e2e: ActivateEx succeeds in TF_TMF_UIELEMENTENABLEDONLY mode");
                    uiLessSvc->selectInputMethodFromLangBar("SmartCantonese");

                    KeyKeyStepResult lastStep;
                    const char* sikfaan = "sikfaan";
                    for (const char* p = sikfaan; *p; ++p) {
                        lastStep = uiLessSvc->engineSessionForTest()->handleOVKey(static_cast<unsigned int>(*p), 0);
                        uiLessSvc->applyStepResultForTest(&uiLessCtx, lastStep);
                    }
                    Expect(uiLessTm.activeUIElement != nullptr && lastStep.candidateVisible &&
                               lastStep.allCandidates.size() >= 2,
                           "Section 18b-e2e: Multi-syllable SmartCantonese opens active UIElement with >= 2 candidates");
                    // Pick unambiguous 1-syllable @C:sik candidate "識" (U+8B58) at global index >= 1
                    // (skipping 2-syllable compound phrases like "食飯" that span both syllables).
                    UINT pickIdx = 1;
                    bool foundTarget = false;
                    for (size_t ci = 1; ci < lastStep.allCandidates.size(); ++ci) {
                        if (lastStep.allCandidates[ci] == L"\u8B58") {
                            pickIdx = static_cast<UINT>(ci);
                            foundTarget = true;
                            break;
                        }
                    }
                    if (!foundTarget) {
                        for (size_t ci = 1; ci < lastStep.allCandidates.size(); ++ci) {
                            if (lastStep.allCandidates[ci].size() == 1) {
                                pickIdx = static_cast<UINT>(ci);
                                break;
                            }
                        }
                    }
                    std::wstring expectedFirstCand = lastStep.allCandidates[pickIdx];

                    BOOL shownUnderUiLess = TRUE;
                    Expect(SUCCEEDED(uiLessTm.activeUIElement->IsShown(&shownUnderUiLess)) && shownUnderUiLess == FALSE &&
                               !uiLessSvc->candidateWindowForTest().isVisible(),
                           "Section 18b-e2e: Initial IsShown() is FALSE and native popup stays hidden under UIElementOnly");
                    Expect(SUCCEEDED(uiLessTm.activeUIElement->Show(TRUE)) &&
                               SUCCEEDED(uiLessTm.activeUIElement->IsShown(&shownUnderUiLess)) &&
                               shownUnderUiLess == FALSE &&
                               !uiLessSvc->candidateWindowForTest().isVisible(),
                           "Section 18b-e2e: Show(TRUE) under UIElementOnly keeps IsShown() == FALSE and native popup hidden");

                    ITfCandidateListUIElementBehavior* liveBeh = nullptr;
                    Expect(SUCCEEDED(uiLessTm.activeUIElement->QueryInterface(
                               IID_ITfCandidateListUIElementBehavior, reinterpret_cast<void**>(&liveBeh))) &&
                               liveBeh != nullptr,
                           "Section 18b-e2e: Active UIElement exposes ITfCandidateListUIElementBehavior");
                    if (liveBeh) {
                        const int updatesBefore = uiLessTm.updateUIElementCount;
                        const size_t commitsBefore = uiLessCtx.backend.committedHistory.size();
                        Expect(liveBeh->SetSelection(pickIdx) == S_OK,
                               "Section 18b-e2e: SetSelection(pickIdx) returns S_OK");
                        UINT liveSel = 9999;
                        Expect(SUCCEEDED(uiLessSvc->candidateUIElementForTest()->GetSelection(&liveSel)) &&
                                   liveSel == pickIdx &&
                                   uiLessTm.updateUIElementCount > updatesBefore &&
                                   uiLessCtx.backend.committedHistory.size() == commitsBefore &&
                                   uiLessSvc->engineSessionForTest()->isCandidateVisible(),
                               "Section 18b-e2e: SetSelection(pickIdx) highlights target index & updates UIElement WITHOUT committing");

                        // Single Finalize() pins syllable 1 once and advances to syllable 2 (no double-commit).
                        Expect(liveBeh->Finalize() == S_OK, "Section 18b-e2e: First Finalize() returns S_OK");
                        KeyKeyStepResult afterFin1 = uiLessSvc->engineSessionForTest()->snapshotState();
                        const bool fin1Ok = (uiLessCtx.backend.committedHistory.size() == commitsBefore &&
                                             afterFin1.candidateVisible &&
                                             afterFin1.composingText.rfind(expectedFirstCand, 0) == 0);
                        if (!fin1Ok) {
                            std::cerr << "[DIAG 18b-e2e fin1] pickIdx=" << pickIdx
                                      << " foundTarget=" << foundTarget
                                      << " commitsDelta=" << (uiLessCtx.backend.committedHistory.size() - commitsBefore)
                                      << " candVis=" << afterFin1.candidateVisible
                                      << " compLen=" << afterFin1.composingText.size()
                                      << " comp0=0x" << std::hex << (afterFin1.composingText.empty() ? 0 : static_cast<unsigned>(afterFin1.composingText[0]))
                                      << " exp0=0x" << (expectedFirstCand.empty() ? 0 : static_cast<unsigned>(expectedFirstCand[0]))
                                      << std::dec << "\n";
                        }
                        Expect(fin1Ok,
                               "Section 18b-e2e: First Finalize() pins selected syllable 1 once and keeps syllable 2 candidates active");

                        // Second Finalize() commits the complete 2-syllable Cantonese phrase cleanly.
                        Expect(liveBeh->Finalize() == S_OK, "Section 18b-e2e: Second Finalize() returns S_OK");
                        const bool fin2Ok = (uiLessCtx.backend.committedHistory.size() == commitsBefore + 1 &&
                                             uiLessCtx.backend.committedHistory.back().rfind(expectedFirstCand, 0) == 0 &&
                                             !uiLessSvc->engineSessionForTest()->isCandidateVisible() &&
                                             uiLessTm.activeUIElement == nullptr &&
                                             uiLessTm.endUIElementCount >= 1);
                        if (!fin2Ok) {
                            std::cerr << "[DIAG 18b-e2e fin2] commitsDelta=" << (uiLessCtx.backend.committedHistory.size() - commitsBefore)
                                      << " candVis=" << uiLessSvc->engineSessionForTest()->isCandidateVisible()
                                      << " activeUI=" << (uiLessTm.activeUIElement != nullptr)
                                      << " endUI=" << uiLessTm.endUIElementCount << "\n";
                        }
                        Expect(fin2Ok,
                               "Section 18b-e2e: Second Finalize() commits full 2-syllable phrase and ends UIElement");
                        liveBeh->Release();
                    }

                    uiLessTm.focusedDocMgr = nullptr;
                    uiLessSvc->Deactivate();
                    uiLessSvc->Release();
                }

                // 18c. B-21: InputBufferWindow caps excessively long preedit to active monitor work area width
                InputBufferWindow ibW3;
                Expect(ibW3.ensureCreated(GetModuleHandleW(nullptr)), "Section 18c: InputBufferWindow created");
                InputBufferWindowData ibdW3;
                ibdW3.composingText.assign(300, L'\u9999');
                ibdW3.cursorIndex = 300;
                ibdW3.readingRangeUtf16 = {0, 300};
                ibdW3.solidHighlightRanges.push_back({0, 150});
                ibdW3.themeMode = "Classic";
                ibdW3.fontSizePt = 20;
                RECT ibAnchor = {80, 80, 82, 104};
                ibW3.updateAndShow(ibdW3, ibAnchor);
                RECT ibWr = {};
                GetWindowRect(ibW3.hwnd(), &ibWr);
                HMONITOR ibMon = MonitorFromPoint(POINT{80, 80}, MONITOR_DEFAULTTONEAREST);
                MONITORINFO ibMi = {};
                ibMi.cbSize = sizeof(ibMi);
                GetMonitorInfoW(ibMon, &ibMi);
                Expect((ibWr.right - ibWr.left) <= (ibMi.rcWork.right - ibMi.rcWork.left) &&
                           ibW3.cursorAnchorRect().left <= ibWr.right,
                       "Section 18c: InputBufferWindow caps 300-char preedit width within monitor work area & keeps cursor in-bounds (B-21)");
                ibW3.destroy();

                // 18d. v1.0.4 Universal 0x0404 Registration Constants + Immersive/UWP/Shell Popup Visibility,
                //      WS_CHILD GA_ROOT Owner Stability, Callback-Preserving Rebind, WM_POINTERACTIVATE,
                //      IME WinEvents, and ITfThreadFocusSink Light-Dismiss.
                {
                    Expect(kKeyKeyLangId == 0x0404 &&
                               (sizeof(kKeyKeyRegisteredLangIds) / sizeof(kKeyKeyRegisteredLangIds[0])) == 1 &&
                               kKeyKeyRegisteredLangIds[0] == 0x0404 &&
                               (sizeof(kKeyKeyRetiredLangIds) / sizeof(kKeyKeyRetiredLangIds[0])) == 1 &&
                               kKeyKeyRetiredLangIds[0] == 0x0C04,
                           "Section 18d: Registrar constants unify active LANGID on 0x0404 and retire 0x0C04");

                    HWND hostFrameA = CreateWindowExW(
                        0, L"STATIC", L"HostFrameA", WS_POPUP, 40, 40, 320, 240,
                        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
                    HWND childEditA = CreateWindowExW(
                        0, L"STATIC", L"ChildEditA", WS_CHILD, 10, 10, 200, 30,
                        hostFrameA, nullptr, GetModuleHandleW(nullptr), nullptr);
                    HWND hostFrameB = CreateWindowExW(
                        0, L"STATIC", L"HostFrameB", WS_POPUP, 100, 100, 320, 240,
                        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
                    Expect(hostFrameA != nullptr && childEditA != nullptr && hostFrameB != nullptr,
                           "Section 18d: Created mock host frames and WS_CHILD edit control");

                    // 18d-1: Immersive host (TF_TMF_IMMERSIVEMODE via ITfThreadMgrEx::GetActiveFlags +
                    //        TF_TMF_UIELEMENTENABLEDONLY in ActivateEx + BeginUIElement pbShow == TRUE).
                    static int s_imeShowEvents = 0;
                    static int s_imeHideEvents = 0;
                    static HWND s_expectedEventHwnd = nullptr;
                    s_imeShowEvents = 0;
                    s_imeHideEvents = 0;
                    s_expectedEventHwnd = nullptr;
                    HWINEVENTHOOK hImeHook = SetWinEventHook(
                        EVENT_OBJECT_IME_SHOW,
                        EVENT_OBJECT_IME_CHANGE,
                        nullptr,
                        [](HWINEVENTHOOK, DWORD ev, HWND hwnd, LONG, LONG, DWORD, DWORD) {
                            if (s_expectedEventHwnd && hwnd == s_expectedEventHwnd) {
                                if (ev == EVENT_OBJECT_IME_SHOW) ++s_imeShowEvents;
                                if (ev == EVENT_OBJECT_IME_HIDE) ++s_imeHideEvents;
                            }
                        },
                        GetCurrentProcessId(),
                        GetCurrentThreadId(),
                        WINEVENT_OUTOFCONTEXT);

                    MockThreadMgr immTm;
                    immTm.activeFlags = 0x40000000 /* TF_TMF_IMMERSIVEMODE */;
                    immTm.initialBeginShow = TRUE;
                    MockEditableTfContext immCtx;
                    immCtx.backend.provideActiveView = true;
                    immCtx.backend.viewHwnd = childEditA;
                    immCtx.backend.layoutRect = RECT{120, 120, 122, 144};
                    MockSingleContextDocMgr immDoc(&immCtx);
                    immTm.focusedDocMgr = &immDoc;

                    auto* immSvc = new KeyKeyTextService();
                    Expect(SUCCEEDED(immSvc->ActivateEx(&immTm, 1, TF_TMF_UIELEMENTENABLEDONLY)),
                           "Section 18d: ActivateEx succeeds in Immersive + UIElementOnly mode");
                    Expect((immSvc->activateFlagsForTest() & 0x40000000) != 0 &&
                               immSvc->hasThreadFocusSinkForTest() &&
                               immTm.threadFocusSinkCount == 1 &&
                               immTm.threadFocusSink != nullptr,
                           "Section 18d: Merged TF_TMF_IMMERSIVEMODE via GetActiveFlags and advised ITfThreadFocusSink");
                    immSvc->selectInputMethodFromLangBar("SmartCantonese");
                    immSvc->floatingBarWindowMutableForTest().setForegroundOverrideForTest(1);

                    // Type "n" then "e" then "i": CandidateWindow must appear, be owned by hostFrameA (GA_ROOT),
                    // and keep the EXACT same HWND across repeated keystrokes (zero owner-mismatch churn).
                    if (auto* immSession = immSvc->engineSessionForTest()) {
                        KeyKeyStepResult stepN = immSession->handleOVKey('n', 0);
                        immSvc->applyStepResultForTest(&immCtx, stepN);
                        HWND candHwnd1 = immSvc->candidateWindowForTest().hwnd();
                        s_expectedEventHwnd = candHwnd1;
                        Expect(candHwnd1 != nullptr &&
                                   immSvc->candidateWindowForTest().isVisible() &&
                                   GetWindow(candHwnd1, GW_OWNER) == hostFrameA,
                               "Section 18d: Immersive host with pbShow==TRUE displays CandidateWindow owned by GA_ROOT hostFrameA");

                        KeyKeyStepResult stepE = immSession->handleOVKey('e', 0);
                        immSvc->applyStepResultForTest(&immCtx, stepE);
                        KeyKeyStepResult stepI = immSession->handleOVKey('i', 0);
                        immSvc->applyStepResultForTest(&immCtx, stepI);
                        Expect(candHwnd1 != nullptr &&
                                   immSvc->candidateWindowForTest().hwnd() == candHwnd1 &&
                                   immSvc->candidateWindowForTest().isVisible() &&
                                   GetWindow(candHwnd1, GW_OWNER) == hostFrameA,
                               "Section 18d: WS_CHILD view normalizes to GA_ROOT so repeated keystrokes reuse same CandidateWindow HWND");

                        // Verify WM_POINTERACTIVATE == PA_NOACTIVATE across all 6 popup classes
                        Expect(candHwnd1 != nullptr && SendMessageW(candHwnd1, WM_POINTERACTIVATE, 0, 0) == PA_NOACTIVATE,
                               "Section 18d: CandidateWindow returns PA_NOACTIVATE on WM_POINTERACTIVATE");
                        HWND fbHwnd = immSvc->floatingBarWindowForTest().hwnd();
                        Expect(fbHwnd != nullptr &&
                                   GetWindow(fbHwnd, GW_OWNER) == hostFrameA &&
                                   SendMessageW(fbHwnd, WM_POINTERACTIVATE, 0, 0) == PA_NOACTIVATE,
                               "Section 18d: FloatingBarWindow owned by hostFrameA and returns PA_NOACTIVATE");
                        InputBufferWindow ibPtrTest;
                        NotifyWindow ntPtrTest;
                        PunctuationKeyboardWindow pkPtrTest;
                        SymbolWindow symPtrTest;
                        Expect(ibPtrTest.ensureCreated(GetModuleHandleW(nullptr), childEditA) &&
                                   GetWindow(ibPtrTest.hwnd(), GW_OWNER) == hostFrameA &&
                                   SendMessageW(ibPtrTest.hwnd(), WM_POINTERACTIVATE, 0, 0) == PA_NOACTIVATE &&
                                   ntPtrTest.ensureCreated(GetModuleHandleW(nullptr), childEditA) &&
                                   GetWindow(ntPtrTest.hwnd(), GW_OWNER) == hostFrameA &&
                                   SendMessageW(ntPtrTest.hwnd(), WM_POINTERACTIVATE, 0, 0) == PA_NOACTIVATE &&
                                   pkPtrTest.ensureCreated(GetModuleHandleW(nullptr), childEditA) &&
                                   GetWindow(pkPtrTest.hwnd(), GW_OWNER) == hostFrameA &&
                                   SendMessageW(pkPtrTest.hwnd(), WM_POINTERACTIVATE, 0, 0) == PA_NOACTIVATE &&
                                   symPtrTest.ensureCreated(GetModuleHandleW(nullptr), childEditA) &&
                                   GetWindow(symPtrTest.hwnd(), GW_OWNER) == hostFrameA &&
                                   SendMessageW(symPtrTest.hwnd(), WM_POINTERACTIVATE, 0, 0) == PA_NOACTIVATE,
                               "Section 18d: InputBuffer, Notify, PunctuationKeyboard, and Symbol popups inherit GA_ROOT owner & PA_NOACTIVATE");
                        ibPtrTest.destroy();
                        ntPtrTest.destroy();
                        pkPtrTest.destroy();
                        symPtrTest.destroy();

                        // Rebind to hostFrameB and verify CandidateWindow recreates HWND owned by hostFrameB
                        // while PRESERVING click callbacks (clicking candidate 0 still commits!).
                        immCtx.backend.viewHwnd = hostFrameB;
                        KeyKeyStepResult stepSnap = immSession->snapshotState();
                        immSvc->applyStepResultForTest(&immCtx, stepSnap);
                        HWND candHwnd2 = immSvc->candidateWindowForTest().hwnd();
                        s_expectedEventHwnd = candHwnd2;
                        Expect(candHwnd2 != nullptr &&
                                   candHwnd2 != candHwnd1 &&
                                   immSvc->candidateWindowForTest().isVisible() &&
                                   GetWindow(candHwnd2, GW_OWNER) == hostFrameB &&
                                   !immSvc->candidateWindowForTest().itemRects().empty(),
                               "Section 18d: Owner change cleanly rebinds CandidateWindow to hostFrameB");

                        // Drain queued initial-show WinEvents before measuring fresh HIDE followed by fresh SHOW.
                        auto pumpWinEvents = []() {
                            MSG evMsg = {};
                            while (PeekMessageW(&evMsg, nullptr, 0, 0, PM_REMOVE)) {
                                TranslateMessage(&evMsg);
                                DispatchMessageW(&evMsg);
                            }
                        };
                        pumpWinEvents();
                        s_imeHideEvents = 0;
                        s_imeShowEvents = 0;
                        immSvc->candidateWindowMutableForTest().hide();
                        pumpWinEvents();
                        const int hidesAfterHide = s_imeHideEvents;
                        const int showsBeforeReShow = s_imeShowEvents;
                        immSvc->candidateWindowMutableForTest().updateAndShow(immSvc->lastCandidateWindowDataForTest(), immCtx.backend.layoutRect);
                        pumpWinEvents();
                        Expect(hidesAfterHide >= 1 && showsBeforeReShow == 0 && s_imeShowEvents >= 1,
                               "Section 18d: CandidateWindow emits fresh EVENT_OBJECT_IME_HIDE then fresh EVENT_OBJECT_IME_SHOW WinEvents");

                        // Click candidate item 0 on rebound candHwnd2 to prove m_onClick callback survived HWND recreation
                        if (candHwnd2 != nullptr && !immSvc->candidateWindowForTest().itemRects().empty()) {
                            const size_t commitsBeforeClick = immCtx.backend.committedHistory.size();
                            RECT item0 = immSvc->candidateWindowForTest().itemRects()[0];
                            LPARAM clickLp = MAKELPARAM((item0.left + item0.right) / 2, (item0.top + item0.bottom) / 2);
                            SendMessageW(candHwnd2, WM_LBUTTONDOWN, MK_LBUTTON, clickLp);
                            SendMessageW(candHwnd2, WM_LBUTTONUP, 0, clickLp);
                            Expect(immCtx.backend.committedHistory.size() > commitsBeforeClick,
                                   "Section 18d: CandidateWindow click callback survived owner-rebind HWND recreation");
                        } else {
                            Expect(false, "Section 18d: Missing candHwnd2 or itemRects before candidate click test");
                        }

                        // ITfThreadFocusSink::OnKillThreadFocus hides popups; OnSetThreadFocus restores FloatingBar and active candidates
                        KeyKeyStepResult stepReopen = immSession->handleOVKey('n', 0);
                        immSvc->applyStepResultForTest(&immCtx, stepReopen);
                        immSvc->floatingBarWindowMutableForTest().show(
                            immSvc->floatingBarWindowForTest().state(), -1, -1);
                        Expect(immSvc->candidateWindowForTest().isVisible() &&
                                   immSvc->floatingBarWindowForTest().isVisible(),
                               "Section 18d: CandidateWindow and FloatingBar visible prior to OnKillThreadFocus");
                        if (immTm.threadFocusSink != nullptr) {
                            Expect(SUCCEEDED(immTm.threadFocusSink->OnKillThreadFocus()) &&
                                       !immSvc->candidateWindowForTest().isVisible() &&
                                       !immSvc->floatingBarWindowForTest().isVisible() &&
                                       immTm.activeUIElement == nullptr,
                                   "Section 18d: ITfThreadFocusSink::OnKillThreadFocus hides all popups and ends UIElement");
                            Expect(SUCCEEDED(immTm.threadFocusSink->OnSetThreadFocus()) &&
                                       immSvc->floatingBarWindowForTest().isVisible() &&
                                       immSvc->candidateWindowForTest().isVisible() &&
                                       immTm.activeUIElement != nullptr,
                                   "Section 18d: ITfThreadFocusSink::OnSetThreadFocus restores FloatingBar and active CandidateWindow cleanly");
                        } else {
                            Expect(false, "Section 18d: Missing ITfThreadFocusSink before focus transition test");
                        }

                        // Owner-close D2D lifetime regression: when an owner window closes in a multi-window process,
                        // Win32 destroys owned popups via WM_NCDESTROY; all popups MUST discard m_renderTarget and
                        // recreate fresh D2D render targets cleanly when subsequently bound to a surviving window.
                        {
                            HWND hostFrameClose = CreateWindowExW(
                                0, L"STATIC", L"HostFrameClose", WS_POPUP, 140, 140, 300, 200,
                                nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
                            Expect(hostFrameClose != nullptr, "Section 18d: Created disposable owner window hostFrameClose");
                            if (hostFrameClose != nullptr) {
                                immCtx.backend.viewHwnd = hostFrameClose;
                                KeyKeyStepResult stepClose = immSession->snapshotState();
                                immSvc->applyStepResultForTest(&immCtx, stepClose);
                                immSvc->floatingBarWindowMutableForTest().ensureCreated(GetModuleHandleW(nullptr), hostFrameClose);
                                immSvc->floatingBarWindowMutableForTest().show(immSvc->floatingBarWindowForTest().state(), -1, -1);
                                immSvc->floatingBarWindowMutableForTest().forcePaintForTest();
                                if (immSvc->candidateWindowForTest().hwnd()) {
                                    UpdateWindow(immSvc->candidateWindowForTest().hwnd());
                                }
                                Expect(immSvc->candidateWindowForTest().hwnd() != nullptr &&
                                           GetWindow(immSvc->candidateWindowForTest().hwnd(), GW_OWNER) == hostFrameClose &&
                                           immSvc->candidateWindowForTest().hasRenderTargetForTest() &&
                                           immSvc->floatingBarWindowForTest().hwnd() != nullptr &&
                                           GetWindow(immSvc->floatingBarWindowForTest().hwnd(), GW_OWNER) == hostFrameClose &&
                                           immSvc->floatingBarWindowForTest().hasRenderTargetForTest(),
                                       "Section 18d: CandidateWindow and FloatingBar hold live D2D render targets owned by hostFrameClose");

                                DestroyWindow(hostFrameClose);
                                Expect(immSvc->candidateWindowForTest().hwnd() == nullptr &&
                                           !immSvc->candidateWindowForTest().hasRenderTargetForTest() &&
                                           immSvc->floatingBarWindowForTest().hwnd() == nullptr &&
                                           !immSvc->floatingBarWindowForTest().hasRenderTargetForTest(),
                                       "Section 18d: Destroying owner window discards D2D render targets in WM_NCDESTROY");

                                immCtx.backend.viewHwnd = hostFrameB;
                                if (immTm.threadFocusSink != nullptr) {
                                    (void)immTm.threadFocusSink->OnSetThreadFocus();
                                } else {
                                    KeyKeyStepResult stepRecover = immSession->snapshotState();
                                    immSvc->applyStepResultForTest(&immCtx, stepRecover);
                                }
                                immSvc->floatingBarWindowMutableForTest().forcePaintForTest();
                                if (immSvc->candidateWindowForTest().hwnd()) {
                                    UpdateWindow(immSvc->candidateWindowForTest().hwnd());
                                }
                                Expect(immSvc->candidateWindowForTest().hwnd() != nullptr &&
                                           GetWindow(immSvc->candidateWindowForTest().hwnd(), GW_OWNER) == hostFrameB &&
                                           immSvc->candidateWindowForTest().hasRenderTargetForTest() &&
                                           immSvc->floatingBarWindowForTest().hwnd() != nullptr &&
                                           GetWindow(immSvc->floatingBarWindowForTest().hwnd(), GW_OWNER) == hostFrameB &&
                                           immSvc->floatingBarWindowForTest().hasRenderTargetForTest(),
                                       "Section 18d: TextService recreates fresh D2D render targets cleanly on hostFrameB after owner destruction");
                            }
                        }
                    } else {
                        Expect(false, "Section 18d: Missing engine session after ActivateEx");
                    }

                    if (hImeHook) {
                        UnhookWinEvent(hImeHook);
                    }
                    immTm.focusedDocMgr = nullptr;
                    immSvc->Deactivate();
                    Expect(immTm.threadFocusSinkCount == 0 && immTm.threadFocusSink == nullptr,
                           "Section 18d: Deactivate cleanly unadvises ITfThreadFocusSink");
                    immSvc->Release();

                    // 18d-2: Immersive host with BeginUIElement pbShow == FALSE still suppresses KeyKey's own popup
                    MockThreadMgr immNoShowTm;
                    immNoShowTm.activeFlags = 0x40000000 /* TF_TMF_IMMERSIVEMODE */;
                    immNoShowTm.initialBeginShow = FALSE;
                    MockEditableTfContext immNoShowCtx;
                    immNoShowCtx.backend.provideActiveView = true;
                    immNoShowCtx.backend.viewHwnd = hostFrameA;
                    immNoShowCtx.backend.layoutRect = RECT{120, 120, 122, 144};
                    MockSingleContextDocMgr immNoShowDoc(&immNoShowCtx);
                    immNoShowTm.focusedDocMgr = &immNoShowDoc;

                    auto* immNoShowSvc = new KeyKeyTextService();
                    Expect(SUCCEEDED(immNoShowSvc->ActivateEx(&immNoShowTm, 1, TF_TMF_UIELEMENTENABLEDONLY)),
                           "Section 18d-2: ActivateEx succeeds in Immersive host with pbShow==FALSE");
                    immNoShowSvc->selectInputMethodFromLangBar("SmartCantonese");
                    if (auto* nsSession = immNoShowSvc->engineSessionForTest()) {
                        KeyKeyStepResult stepNs = nsSession->handleOVKey('n', 0);
                        immNoShowSvc->applyStepResultForTest(&immNoShowCtx, stepNs);
                        BOOL nsShown = TRUE;
                        Expect(immNoShowTm.activeUIElement != nullptr &&
                                   SUCCEEDED(immNoShowTm.activeUIElement->IsShown(&nsShown)) &&
                                   nsShown == FALSE &&
                                   !immNoShowSvc->candidateWindowForTest().isVisible(),
                               "Section 18d-2: Immersive host returning pbShow==FALSE suppresses own CandidateWindow while keeping UIElement active");
                    } else {
                        Expect(false, "Section 18d-2: Missing engine session after ActivateEx");
                    }
                    immNoShowTm.focusedDocMgr = nullptr;
                    immNoShowSvc->Deactivate();
                    immNoShowSvc->Release();

                    DestroyWindow(childEditA);
                    DestroyWindow(hostFrameA);
                    DestroyWindow(hostFrameB);
                }
            }

            SetEnvironmentVariableW(L"KEYKEYWIN_USER_DIR", tempUser.wstring().c_str());
        }
    }

    KeyKeyEngineRuntime::EvictSharedInstance();
    EvictSharedDirect2DFactories();

    if (!uiAuditOutDir.empty()) {
        DumpNativeTsfUiAuditPngs(uiAuditOutDir, dataDir, tempUser);
    }

    std::filesystem::remove_all(tempUser, ec);
    CoUninitialize();

    if (g_failures > 0) {
        std::cerr << "KeyKeyTsfTests FAILED with " << g_failures << " failure(s)." << std::endl;
        return 1;
    }
    std::cout << "All KeyKeyTsfTests PASSED." << std::endl;
    return 0;
}
