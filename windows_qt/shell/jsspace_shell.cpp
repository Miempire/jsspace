// 资源管理器右键菜单的 IExplorerCommand 实现（Windows 11 新版一级菜单）。
//
// 这个 DLL 不链接 Qt，会被放进一个带自签名证书的 MSIX 包，
// 由资源管理器按包清单里的 COM 注册加载。执行动作时通过
// HKCU\Software\JSSpace 里记录的路径启动客户端，并带上 --shell-action 参数。

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <objbase.h>

#include <new>
#include <string>
#include <string.h>
#include <wchar.h>

namespace {

const wchar_t *kImageExtensions[] = {L"jpg", L"jpeg", L"png", L"gif",
                                     L"webp", L"bmp", L"tif", L"tiff"};
const wchar_t *kVideoExtensions[] = {L"mp4", L"mkv", L"mov", L"webm",
                                     L"avi", L"flv", L"m4v", L"wmv"};
const wchar_t *kMusicExtensions[] = {L"mp3", L"flac", L"wav", L"m4a", L"aac",
                                     L"ogg", L"opus", L"wma", L"ape"};
const wchar_t *kHtmlExtensions[] = {L"html", L"htm"};

struct CommandInfo
{
    const GUID *clsid;
    const wchar_t *kind;
    const wchar_t *title;
};

const GUID kClsidUploadImage = {0x4f3c1d2e, 0x8a6b, 0x4c71,
                                {0x9e, 0x52, 0x1b, 0x7d, 0x3a, 0x4c, 0x5e, 0x01}};
const GUID kClsidUploadVideo = {0x4f3c1d2e, 0x8a6b, 0x4c71,
                                {0x9e, 0x52, 0x1b, 0x7d, 0x3a, 0x4c, 0x5e, 0x02}};
const GUID kClsidCompressImage = {0x4f3c1d2e, 0x8a6b, 0x4c71,
                                  {0x9e, 0x52, 0x1b, 0x7d, 0x3a, 0x4c, 0x5e, 0x03}};
const GUID kClsidImportWebpage = {0x4f3c1d2e, 0x8a6b, 0x4c71,
                                  {0x9e, 0x52, 0x1b, 0x7d, 0x3a, 0x4c, 0x5e, 0x04}};
const GUID kClsidUploadMusic = {0x4f3c1d2e, 0x8a6b, 0x4c71,
                                {0x9e, 0x52, 0x1b, 0x7d, 0x3a, 0x4c, 0x5e, 0x05}};

const CommandInfo kCommands[] = {
    {&kClsidUploadImage, L"upload-image", L"上传图片到静水空间"},
    {&kClsidUploadVideo, L"upload-video", L"上传视频到静水空间"},
    {&kClsidUploadMusic, L"upload-music", L"上传音乐到静水空间"},
    {&kClsidCompressImage, L"compress-image", L"压缩图片（静水空间）"},
    {&kClsidImportWebpage, L"import-webpage", L"导入到静水空间网页"},
};

const CommandInfo *findCommand(REFCLSID clsid)
{
    for (const CommandInfo &command : kCommands) {
        if (IsEqualGUID(*command.clsid, clsid)) {
            return &command;
        }
    }
    return nullptr;
}

/// 客户端写入 HKCU\Software\JSSpace 的默认值就是主程序完整路径。
std::wstring installPath()
{
    wchar_t buffer[MAX_PATH * 4] = {};
    DWORD bytes = static_cast<DWORD>(sizeof(buffer) - sizeof(wchar_t));
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\JSSpace", 0, KEY_READ, &key)
        == ERROR_SUCCESS) {
        RegQueryValueExW(key, nullptr, nullptr, nullptr, reinterpret_cast<LPBYTE>(buffer),
                         &bytes);
        RegCloseKey(key);
    }
    return buffer;
}

template <size_t N>
bool hasExtension(const std::wstring &path, const wchar_t *(&extensions)[N])
{
    const wchar_t *dot = wcsrchr(path.c_str(), L'.');
    if (!dot) {
        return false;
    }
    for (size_t i = 0; i < N; ++i) {
        if (_wcsicmp(dot + 1, extensions[i]) == 0) {
            return true;
        }
    }
    return false;
}

bool supports(const CommandInfo &command, const std::wstring &path)
{
    if (command.clsid == &kClsidUploadImage || command.clsid == &kClsidCompressImage) {
        return hasExtension(path, kImageExtensions);
    }
    if (command.clsid == &kClsidUploadVideo) {
        return hasExtension(path, kVideoExtensions);
    }
    if (command.clsid == &kClsidUploadMusic) {
        return hasExtension(path, kMusicExtensions);
    }
    if (command.clsid == &kClsidImportWebpage) {
        return hasExtension(path, kHtmlExtensions);
    }
    return false;
}

/// 只检查选区里的第一个文件；右键菜单通常针对同一类文件。
bool selectionSupports(const CommandInfo &command, IShellItemArray *items)
{
    if (!items) {
        return true;
    }
    IShellItem *item = nullptr;
    if (FAILED(items->GetItemAt(0, &item)) || !item) {
        return true;
    }
    bool result = true;
    PWSTR path = nullptr;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
        result = supports(command, path);
        CoTaskMemFree(path);
    }
    item->Release();
    return result;
}

LONG g_objectCount = 0;
LONG g_serverLocks = 0;

class ShellCommand final : public IExplorerCommand
{
public:
    explicit ShellCommand(const CommandInfo &info)
        : info_(info)
    {
        InterlockedIncrement(&g_objectCount);
    }

    IFACEMETHODIMP QueryInterface(REFIID riid, void **ppv) override
    {
        if (!ppv) {
            return E_POINTER;
        }
        if (riid == IID_IUnknown || riid == IID_IExplorerCommand) {
            *ppv = static_cast<IExplorerCommand *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override
    {
        return InterlockedIncrement(&ref_);
    }

    IFACEMETHODIMP_(ULONG) Release() override
    {
        const ULONG count = InterlockedDecrement(&ref_);
        if (count == 0) {
            delete this;
        }
        return count;
    }

    IFACEMETHODIMP GetTitle(IShellItemArray *, LPWSTR *name) override
    {
        return name ? SHStrDupW(info_.title, name) : E_POINTER;
    }

    IFACEMETHODIMP GetIcon(IShellItemArray *, LPWSTR *icon) override
    {
        if (!icon) {
            return E_POINTER;
        }
        const std::wstring exe = installPath();
        return exe.empty() ? E_FAIL : SHStrDupW(exe.c_str(), icon);
    }

    IFACEMETHODIMP GetToolTip(IShellItemArray *, LPWSTR *tip) override
    {
        if (tip) {
            *tip = nullptr;
        }
        return E_NOTIMPL;
    }

    IFACEMETHODIMP GetCanonicalName(GUID *guid) override
    {
        if (!guid) {
            return E_POINTER;
        }
        *guid = *info_.clsid;
        return S_OK;
    }

    IFACEMETHODIMP GetState(IShellItemArray *items, BOOL, EXPCMDSTATE *state) override
    {
        if (!state) {
            return E_POINTER;
        }
        *state = selectionSupports(info_, items) ? ECS_ENABLED : ECS_HIDDEN;
        return S_OK;
    }

    IFACEMETHODIMP Invoke(IShellItemArray *items, IBindCtx *) override
    {
        if (!items) {
            return E_INVALIDARG;
        }
        const std::wstring exe = installPath();
        if (exe.empty()) {
            return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        }

        DWORD count = 0;
        if (FAILED(items->GetCount(&count))) {
            return E_FAIL;
        }
        for (DWORD i = 0; i < count; ++i) {
            IShellItem *item = nullptr;
            if (FAILED(items->GetItemAt(i, &item)) || !item) {
                continue;
            }
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                const std::wstring file = path;
                CoTaskMemFree(path);
                if (supports(info_, file)) {
                    std::wstring arguments = L"--shell-action=";
                    arguments += info_.kind;
                    arguments += L" \"";
                    arguments += file;
                    arguments += L"\"";
                    ShellExecuteW(nullptr, L"open", exe.c_str(), arguments.c_str(), nullptr,
                                  SW_SHOWNORMAL);
                }
            }
            item->Release();
        }
        return S_OK;
    }

    IFACEMETHODIMP GetFlags(EXPCMDFLAGS *flags) override
    {
        if (!flags) {
            return E_POINTER;
        }
        *flags = static_cast<EXPCMDFLAGS>(0);
        return S_OK;
    }

    IFACEMETHODIMP EnumSubCommands(IEnumExplorerCommand **commands) override
    {
        if (commands) {
            *commands = nullptr;
        }
        return E_NOTIMPL;
    }

private:
    ~ShellCommand()
    {
        InterlockedDecrement(&g_objectCount);
    }

    const CommandInfo &info_;
    LONG ref_ = 1;
};

class ClassFactory final : public IClassFactory
{
public:
    explicit ClassFactory(const CommandInfo *info)
        : info_(info)
    {
    }

    IFACEMETHODIMP QueryInterface(REFIID riid, void **ppv) override
    {
        if (!ppv) {
            return E_POINTER;
        }
        if (riid == IID_IUnknown || riid == IID_IClassFactory) {
            *ppv = static_cast<IClassFactory *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override
    {
        return InterlockedIncrement(&ref_);
    }

    IFACEMETHODIMP_(ULONG) Release() override
    {
        const ULONG count = InterlockedDecrement(&ref_);
        if (count == 0) {
            delete this;
        }
        return count;
    }

    IFACEMETHODIMP CreateInstance(IUnknown *outer, REFIID riid, void **ppv) override
    {
        if (outer) {
            return CLASS_E_NOAGGREGATION;
        }
        if (!ppv) {
            return E_POINTER;
        }
        auto *command = new (std::nothrow) ShellCommand(*info_);
        if (!command) {
            return E_OUTOFMEMORY;
        }
        const HRESULT result = command->QueryInterface(riid, ppv);
        command->Release();
        return result;
    }

    IFACEMETHODIMP LockServer(BOOL lock) override
    {
        if (lock) {
            InterlockedIncrement(&g_serverLocks);
        } else {
            InterlockedDecrement(&g_serverLocks);
        }
        return S_OK;
    }

private:
    ~ClassFactory() = default;

    const CommandInfo *info_ = nullptr;
    LONG ref_ = 1;
};

} // namespace

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}

extern "C" __declspec(dllexport) HRESULT __stdcall DllGetClassObject(REFCLSID clsid,
                                                                     REFIID riid, void **ppv)
{
    if (!ppv) {
        return E_POINTER;
    }
    const CommandInfo *info = findCommand(clsid);
    if (!info) {
        return CLASS_E_CLASSNOTAVAILABLE;
    }
    auto *factory = new (std::nothrow) ClassFactory(info);
    if (!factory) {
        return E_OUTOFMEMORY;
    }
    const HRESULT result = factory->QueryInterface(riid, ppv);
    factory->Release();
    return result;
}

extern "C" __declspec(dllexport) HRESULT __stdcall DllCanUnloadNow()
{
    return (g_serverLocks == 0 && g_objectCount == 0) ? S_OK : S_FALSE;
}
