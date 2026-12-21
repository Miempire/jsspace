#include "shell_integration.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <stdlib.h>

#include <string>
#include <string.h>
#include <wchar.h>
#endif

namespace {

#ifdef _WIN32

const wchar_t *kImageExtensions[] = {L"jpg", L"jpeg", L"png", L"gif",
                                     L"webp", L"bmp", L"tif", L"tiff"};
const wchar_t *kVideoExtensions[] = {L"mp4", L"mkv", L"mov", L"webm",
                                     L"avi", L"flv", L"m4v", L"wmv"};
const wchar_t *kMusicExtensions[] = {L"mp3", L"flac", L"wav", L"m4a", L"aac",
                                     L"ogg", L"opus", L"wma", L"ape"};
const wchar_t *kHtmlExtensions[] = {L"html", L"htm"};

struct Verb
{
    const wchar_t *name;   // 注册表子键名
    const wchar_t *title;  // 菜单文字
    const wchar_t *action; // --shell-action 的值
};

const Verb kUploadImage = {L"JSSpaceUploadImage", L"上传图片到静水空间", L"upload-image"};
const Verb kUploadVideo = {L"JSSpaceUploadVideo", L"上传视频到静水空间", L"upload-video"};
const Verb kUploadMusic = {L"JSSpaceUploadMusic", L"上传音乐到静水空间", L"upload-music"};
const Verb kCompressImage = {L"JSSpaceCompressImage", L"压缩图片（静水空间）", L"compress-image"};
const Verb kImportWebpage = {L"JSSpaceImportWebpage", L"导入到静水空间网页", L"import-webpage"};

std::wstring currentExecutable()
{
    wchar_t buffer[MAX_PATH * 4] = {};
    const DWORD length =
        GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(_countof(buffer)));
    if (length == 0 || length >= _countof(buffer)) {
        return std::wstring();
    }
    return buffer;
}

std::wstring classesPath(const wchar_t *ext, const wchar_t *verb)
{
    std::wstring path = L"Software\\Classes\\SystemFileAssociations\\.";
    path += ext;
    path += L"\\shell\\";
    path += verb;
    return path;
}

/// 写入字符串值；内容没变时返回 false，避免每次启动都触发资源管理器刷新。
bool writeValue(HKEY root, const std::wstring &subKey, const wchar_t *name,
                const std::wstring &value)
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, subKey.c_str(), 0, KEY_READ, &key) == ERROR_SUCCESS) {
        wchar_t buffer[2048] = {};
        DWORD size = sizeof(buffer);
        DWORD type = 0;
        const LONG read = RegQueryValueExW(key, name, nullptr, &type,
                                           reinterpret_cast<LPBYTE>(buffer), &size);
        RegCloseKey(key);
        if (read == ERROR_SUCCESS && type == REG_SZ && value == buffer) {
            return false;
        }
    }

    if (RegCreateKeyExW(root, subKey.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &key,
                        nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const DWORD bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
    const LONG result =
        RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE *>(value.c_str()),
                       bytes);
    RegCloseKey(key);
    return result == ERROR_SUCCESS;
}

bool registerVerb(const std::wstring &exe, const wchar_t *ext, const Verb &verb)
{
    const std::wstring base = classesPath(ext, verb.name);
    bool changed = false;
    // 同时写默认值与 MUIVerb：不同版本的资源管理器读取习惯不一致。
    changed |= writeValue(HKEY_CURRENT_USER, base, nullptr, verb.title);
    changed |= writeValue(HKEY_CURRENT_USER, base, L"MUIVerb", verb.title);
    changed |= writeValue(HKEY_CURRENT_USER, base, L"Icon", L"\"" + exe + L"\",0");

    const std::wstring command =
        L"\"" + exe + L"\" --shell-action=" + verb.action + L" \"%1\"";
    changed |= writeValue(HKEY_CURRENT_USER, base + L"\\command", nullptr, command);
    return changed;
}

template <size_t N>
bool registerGroup(const std::wstring &exe, const wchar_t *(&extensions)[N],
                   const Verb *verbs, size_t verbCount)
{
    bool changed = false;
    for (size_t i = 0; i < N; ++i) {
        for (size_t v = 0; v < verbCount; ++v) {
            changed |= registerVerb(exe, extensions[i], verbs[v]);
        }
    }
    return changed;
}

bool removeLegacyVerbs()
{
    bool changed = false;
    for (const wchar_t *ext : kImageExtensions) {
        changed |= SHDeleteKeyW(HKEY_CURRENT_USER, classesPath(ext, kUploadImage.name).c_str())
                   == ERROR_SUCCESS;
        changed |= SHDeleteKeyW(HKEY_CURRENT_USER, classesPath(ext, kCompressImage.name).c_str())
                   == ERROR_SUCCESS;
    }
    for (const wchar_t *ext : kVideoExtensions) {
        changed |= SHDeleteKeyW(HKEY_CURRENT_USER, classesPath(ext, kUploadVideo.name).c_str())
                   == ERROR_SUCCESS;
    }
    for (const wchar_t *ext : kMusicExtensions) {
        changed |= SHDeleteKeyW(HKEY_CURRENT_USER, classesPath(ext, kUploadMusic.name).c_str())
                   == ERROR_SUCCESS;
    }
    for (const wchar_t *ext : kHtmlExtensions) {
        changed |= SHDeleteKeyW(HKEY_CURRENT_USER, classesPath(ext, kImportWebpage.name).c_str())
                   == ERROR_SUCCESS;
    }
    return changed;
}

bool keyExists(HKEY root, const std::wstring &subKey)
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, subKey.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return false;
    }
    RegCloseKey(key);
    return true;
}

/// 稀疏包的注册信息落在当前用户的 AppModel 仓库里，键名形如
/// JSSpace.Shell_1.7.14.0_x64__<发布者哈希>。
bool packageInRepository()
{
    const std::wstring base = L"Software\\Classes\\Local Settings\\Software\\Microsoft\\"
                              L"Windows\\CurrentVersion\\AppModel\\Repository\\Packages";
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, base.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return false;
    }
    bool found = false;
    wchar_t name[256] = {};
    for (DWORD index = 0;; ++index) {
        DWORD size = static_cast<DWORD>(_countof(name));
        const LONG result = RegEnumKeyExW(key, index, name, &size, nullptr, nullptr, nullptr,
                                          nullptr);
        if (result != ERROR_SUCCESS) {
            break;
        }
        if (_wcsnicmp(name, L"JSSpace.Shell_", 14) == 0) {
            found = true;
            break;
        }
    }
    RegCloseKey(key);
    return found;
}

/// 包内 COM 类注册后会出现在 PackagedCom 的 ClassIndex 下，
/// 资源管理器按这个索引加载右键菜单 DLL。
bool packageClassIndexed()
{
    static const wchar_t *kShellClsid = L"{4F3C1D2E-8A6B-4C71-9E52-1B7D3A4C5E01}";
    const std::wstring userPath =
        std::wstring(L"Software\\Classes\\PackagedCom\\ClassIndex\\") + kShellClsid;
    const std::wstring machinePath =
        std::wstring(L"PackagedCom\\ClassIndex\\") + kShellClsid;
    return keyExists(HKEY_CURRENT_USER, userPath) || keyExists(HKEY_CLASSES_ROOT, machinePath);
}

/// Windows 11 新版菜单装好后，由注册脚本在 HKCU\Software\JSSpace 写入这个值。
/// 新版菜单的条目在「显示更多选项」里也会出现，此时不再注册旧版项，避免重复。
/// 光有标记还不够：包可能被系统清理或卸载，必须确认注册仍然存在，
/// 否则会把旧版菜单也删掉，用户就彻底没有右键入口了。
bool shellPackageInstalled()
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\JSSpace", 0, KEY_READ, &key)
        != ERROR_SUCCESS) {
        return false;
    }
    DWORD value = 0;
    DWORD size = sizeof(value);
    DWORD type = 0;
    const LONG result = RegQueryValueExW(key, L"Win11Menu", nullptr, &type,
                                         reinterpret_cast<LPBYTE>(&value), &size);
    RegCloseKey(key);
    if (result != ERROR_SUCCESS || type != REG_DWORD || value == 0) {
        return false;
    }
    return packageInRepository() || packageClassIndexed();
}

void notifyShell()
{
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

#endif // _WIN32

} // namespace

namespace ShellIntegration {

void install()
{
#ifdef _WIN32
    const std::wstring exe = currentExecutable();
    if (exe.empty()) {
        return;
    }

    // MSIX 里的 IExplorerCommand 通过这个值找到客户端主程序。
    writeValue(HKEY_CURRENT_USER, L"Software\\JSSpace", nullptr, exe);

    // 新版菜单已注册时，它同时会出现在「显示更多选项」中，
    // 这里清掉旧版项，避免同一个动作在同一个菜单里出现两次。
    if (shellPackageInstalled()) {
        if (removeLegacyVerbs()) {
            notifyShell();
        }
        return;
    }

    bool changed = false;
    const Verb imageVerbs[] = {kUploadImage, kCompressImage};
    changed |= registerGroup(exe, kImageExtensions, imageVerbs, 2);
    const Verb videoVerbs[] = {kUploadVideo};
    changed |= registerGroup(exe, kVideoExtensions, videoVerbs, 1);
    const Verb musicVerbs[] = {kUploadMusic};
    changed |= registerGroup(exe, kMusicExtensions, musicVerbs, 1);
    const Verb htmlVerbs[] = {kImportWebpage};
    changed |= registerGroup(exe, kHtmlExtensions, htmlVerbs, 1);

    if (changed) {
        notifyShell();
    }
#endif
}

void remove()
{
#ifdef _WIN32
    removeLegacyVerbs();
    SHDeleteKeyW(HKEY_CURRENT_USER, L"Software\\JSSpace");
    notifyShell();
#endif
}

} // namespace ShellIntegration
