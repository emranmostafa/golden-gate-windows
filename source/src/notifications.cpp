// Reads Windows' notifications for the Notification Center, through the documented
// UserNotificationListener (Windows.UI.Notifications.Management). Windows asks for
// and controls the permission: Settings > Privacy & security > Notifications.
//
// mingw-w64 has no header for that namespace, so the few interfaces needed are
// declared here from the Windows metadata; unused methods are only placeholders
// that keep the order. Everything runs on short worker threads, never the UI's:
// the calls go to another process and can take a while.
// (The API's change event only works for packaged apps, so the open Notification
// Center asks again every couple of seconds instead.)
#include "common.h"
#include <roapi.h>
#include <winstring.h>
#include <inspectable.h>
#include <asyncinfo.h>

// Not in an anonymous namespace on purpose: GCC would see that nothing in this
// program implements them, and compile the calls away as impossible (crash at -O2).
namespace winrt_abi {

struct IText : IInspectable {                // IAdaptiveNotificationText
    virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING *v) = 0;
};
template <class T> struct IView : IInspectable {   // IVectorView<T> / the start of IVector<T>
    virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 i, T **v) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32 *n) = 0;
};
struct INoteBinding : IInspectable {             // INotificationBinding
    virtual HRESULT STDMETHODCALLTYPE get_Template(HSTRING *v) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Template(HSTRING v) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Language(HSTRING *v) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Language(HSTRING v) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Hints(IInspectable **v) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetTextElements(IView<IText> **v) = 0;
};
struct IVisual : IInspectable {              // INotificationVisual
    virtual HRESULT STDMETHODCALLTYPE get_Language(HSTRING *v) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Language(HSTRING v) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Bindings(IView<INoteBinding> **v) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetBinding(HSTRING name, INoteBinding **v) = 0;
};
struct INote : IInspectable {                // INotification
    virtual HRESULT STDMETHODCALLTYPE get_ExpirationTime(IInspectable **v) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_ExpirationTime(IInspectable *v) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Visual(IVisual **v) = 0;
};
struct IDisplayInfo : IInspectable {         // IAppDisplayInfo
    virtual HRESULT STDMETHODCALLTYPE get_DisplayName(HSTRING *v) = 0;
};
struct IAppInf : IInspectable {              // IAppInfo
    virtual HRESULT STDMETHODCALLTYPE get_Id(HSTRING *v) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AppUserModelId(HSTRING *v) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DisplayInfo(IDisplayInfo **v) = 0;
};
struct IUserNote : IInspectable {            // IUserNotification
    virtual HRESULT STDMETHODCALLTYPE get_Notification(INote **v) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AppInfo(IAppInf **v) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Id(UINT32 *v) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_CreationTime(INT64 *v) = 0;   // 100 ns since 1601, UTC
};
template <class T> struct IOperation : IInspectable {   // IAsyncOperation<T>
    virtual HRESULT STDMETHODCALLTYPE put_Completed(IUnknown *v) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(IUnknown **v) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(T *v) = 0;
};
struct IListener : IInspectable {            // IUserNotificationListener
    virtual HRESULT STDMETHODCALLTYPE RequestAccessAsync(IOperation<int> **op) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAccessStatus(int *v) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_NotificationChanged(IUnknown *h, INT64 *token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_NotificationChanged(INT64 token) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetNotificationsAsync(UINT32 kinds, IOperation<IView<IUserNote> *> **op) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetNotification(UINT32 id, IUserNote **v) = 0;
    virtual HRESULT STDMETHODCALLTYPE ClearNotifications() = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveNotification(UINT32 id) = 0;
};
struct IListenerStatics : IInspectable {     // IUserNotificationListenerStatics
    virtual HRESULT STDMETHODCALLTYPE get_Current(IListener **v) = 0;
};
}   // namespace winrt_abi

namespace {
using namespace winrt_abi;

const IID IID_ListenerStatics = {0xff6123cf, 0x4386, 0x4aa3, {0xb7, 0x3d, 0xb8, 0x04, 0xe5, 0xb6, 0x3b, 0x23}};

struct HStr {
    HSTRING h = nullptr;
    ~HStr() { WindowsDeleteString(h); }
    std::wstring str() const {
        UINT32 n = 0;
        const wchar_t *p = WindowsGetStringRawBuffer(h, &n);
        return std::wstring(p, n);
    }
};

IListener *Listener() {
    static const wchar_t name[] = L"Windows.UI.Notifications.Management.UserNotificationListener";
    HStr cls;
    IListenerStatics *st = nullptr;
    IListener *l = nullptr;
    if (SUCCEEDED(WindowsCreateString(name, (UINT32)wcslen(name), &cls.h)) &&
        SUCCEEDED(RoGetActivationFactory(cls.h, IID_ListenerStatics, (void **)&st)) && st) {
        st->get_Current(&l);
        st->Release();
    }
    return l;
}

// wait for an operation on this worker thread (5 s at most), then release it
template <class T> bool Await(IOperation<T> *op, T *out) {
    if (!op) return false;
    IAsyncInfo *info = nullptr;
    bool ok = false;
    if (SUCCEEDED(op->QueryInterface(__uuidof(IAsyncInfo), (void **)&info)) && info) {
        AsyncStatus s = (AsyncStatus)0;   // 0 started, 1 completed
        for (int i = 0; i < 1000 && SUCCEEDED(info->get_Status(&s)) && (int)s == 0; i++) Sleep(5);
        ok = (int)s == 1 && SUCCEEDED(op->GetResults(out));
        info->Release();
    }
    op->Release();
    return ok;
}

void ReadTexts(IUserNote *un, NoteInfo &n) {
    INote *note = nullptr;
    IVisual *vis = nullptr;
    IView<INoteBinding> *binds = nullptr;
    INoteBinding *b = nullptr;
    IView<IText> *texts = nullptr;
    if (SUCCEEDED(un->get_Notification(&note)) && note) note->get_Visual(&vis);
    if (vis) vis->get_Bindings(&binds);
    UINT32 cnt = 0;
    if (binds && SUCCEEDED(binds->get_Size(&cnt)) && cnt) binds->GetAt(0, &b);
    if (b) b->GetTextElements(&texts);
    cnt = 0;
    if (texts) texts->get_Size(&cnt);
    for (UINT32 i = 0; i < cnt; i++) {
        IText *t = nullptr;
        if (FAILED(texts->GetAt(i, &t)) || !t) continue;
        HStr s;
        t->get_Text(&s.h);
        t->Release();
        std::wstring v = s.str();
        v.erase(std::remove(v.begin(), v.end(), L'\r'), v.end());
        while (!v.empty() && iswspace(v.back())) v.pop_back();
        if (v.empty()) continue;
        if (n.title.empty()) n.title = v;
        else n.body += (n.body.empty() ? L"" : L"\n") + v;
    }
    SafeRelease(texts); SafeRelease(b); SafeRelease(binds); SafeRelease(vis); SafeRelease(note);
}

DWORD WINAPI FetchThread(LPVOID p) {
    HWND to = (HWND)p;
    auto *out = new NoteList();
    HRESULT init = RoInitialize(RO_INIT_MULTITHREADED);
    if (IListener *l = Listener()) {
        l->GetAccessStatus(&out->access);
        if (out->access == NoteList::Unspecified) {
            IOperation<int> *op = nullptr;
            int got = 0;
            if (SUCCEEDED(l->RequestAccessAsync(&op)) && Await(op, &got)) out->access = got;
        }
        IOperation<IView<IUserNote> *> *op = nullptr;
        IView<IUserNote> *list = nullptr;
        UINT32 cnt = 0;
        if (out->access == NoteList::Allowed && SUCCEEDED(l->GetNotificationsAsync(1 /*Toast*/, &op)) &&
            Await(op, &list) && list) {
            out->ok = true;
            list->get_Size(&cnt);
        }
        for (UINT32 i = 0; i < cnt; i++) {
            IUserNote *un = nullptr;
            if (FAILED(list->GetAt(i, &un)) || !un) continue;
            NoteInfo n;
            un->get_Id(&n.id);
            INT64 t = 0;
            un->get_CreationTime(&t);
            n.time = (ULONGLONG)t;
            IAppInf *ai = nullptr;   // null for an app that has since been uninstalled
            if (SUCCEEDED(un->get_AppInfo(&ai)) && ai) {
                HStr id, name;
                ai->get_AppUserModelId(&id.h);
                n.aumid = id.str();
                IDisplayInfo *di = nullptr;
                if (SUCCEEDED(ai->get_DisplayInfo(&di)) && di) { di->get_DisplayName(&name.h); di->Release(); }
                n.app = name.str();
                ai->Release();
            }
            ReadTexts(un, n);
            un->Release();
            if (n.title.empty()) n.title = n.app;
            if (!n.title.empty()) out->items.push_back(n);
        }
        SafeRelease(list);
        l->Release();
    }
    if (SUCCEEDED(init)) RoUninitialize();
    std::sort(out->items.begin(), out->items.end(), [](const NoteInfo &a, const NoteInfo &b) { return a.time > b.time; });
    if (!PostMessageW(to, WM_GG_NOTES, 0, (LPARAM)out)) delete out;
    return 0;
}

DWORD WINAPI RemoveThread(LPVOID p) {
    std::unique_ptr<std::vector<UINT32>> ids((std::vector<UINT32> *)p);
    HRESULT init = RoInitialize(RO_INIT_MULTITHREADED);
    if (IListener *l = Listener()) {
        for (UINT32 id : *ids) l->RemoveNotification(id);
        l->Release();
    }
    if (SUCCEEDED(init)) RoUninitialize();
    return 0;
}

}   // namespace

// read the notifications in the background; `to` gets WM_GG_NOTES with a NoteList
// it must delete. False if the thread couldn't start (no message will come).
bool NotesFetch(HWND to) {
    HANDLE t = CreateThread(nullptr, 0, FetchThread, to, 0, nullptr);
    if (t) CloseHandle(t);
    return t != nullptr;
}

// remove notifications from Windows' list too
void NotesRemove(const std::vector<UINT32> &ids) {
    if (ids.empty()) return;
    auto *copy = new std::vector<UINT32>(ids);
    HANDLE t = CreateThread(nullptr, 0, RemoveThread, copy, 0, nullptr);
    if (t) CloseHandle(t);
    else delete copy;
}
