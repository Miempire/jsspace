#pragma once

/// Windows 文件资源管理器右键菜单（注册表部分）。
///
/// 所有键都写在 HKCU 下，不需要管理员权限：
/// - 旧版菜单（Windows 10 以及 Windows 11 的「显示更多选项」）；
/// - Windows 11 新版一级菜单由 MSIX 稀疏包提供，见 shell/package/AppxManifest.xml。
namespace ShellIntegration {

/// 写入右键菜单项，并记录当前程序路径供 MSIX 命令读取。
/// 只在内容变化时写注册表并通知资源管理器刷新。
void install();

/// 移除右键菜单项（卸载时调用，可在 QApplication 之前执行）。
void remove();

} // namespace ShellIntegration
