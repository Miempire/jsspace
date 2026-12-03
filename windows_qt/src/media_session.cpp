#include "media_session.h"

#include <QMetaObject>

#include <cstdint>
#include <string>
#include <type_traits>

// 仅在 CMake 找到 Windows SDK 的 C++/WinRT 头文件并链接 WindowsApp 时启用 SMTC。
#if defined(_WIN32) && defined(JSSPACE_HAS_SMTC) && defined(__has_include)
#if __has_include(<winrt/Windows.Media.h>)
#define JSSPACE_SMTC_READY 1
#endif
#endif

#ifdef JSSPACE_SMTC_READY
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.h>
#endif

struct MediaSession::Impl
{
    bool ready = false;
    bool storedActive = false;
    bool storedPlaying = false;
    bool storedVideo = false;
    QString storedTitle;
    QString storedArtist;
#ifdef JSSPACE_SMTC_READY
    winrt::Windows::Media::SystemMediaTransportControls controls{nullptr};
    winrt::event_token buttonToken{};
#endif
};

#ifdef JSSPACE_SMTC_READY
namespace {

/// 不同版本 SDK 对 HWND 的投影类型略有差异，这里按可调用性自动适配。
template <typename Interop>
auto smtcForWindow(Interop const &interop, HWND hwnd)
{
    using Fn = decltype(&Interop::GetForWindow);
    if constexpr (std::is_invocable_v<Fn, Interop, HWND>) {
        return interop.GetForWindow(hwnd);
    } else if constexpr (std::is_invocable_v<Fn, Interop, void *>) {
        return interop.GetForWindow(reinterpret_cast<void *>(hwnd));
    } else {
        return interop.GetForWindow(static_cast<std::uint64_t>(
            reinterpret_cast<std::uintptr_t>(hwnd)));
    }
}

} // namespace
#endif

MediaSession::MediaSession(QObject *parent)
    : QObject(parent)
    , m_impl(std::make_unique<Impl>())
{
}

MediaSession::~MediaSession()
{
#ifdef JSSPACE_SMTC_READY
    if (m_impl && m_impl->ready) {
        try {
            m_impl->controls.ButtonPressed(m_impl->buttonToken);
            m_impl->controls.PlaybackStatus(
                winrt::Windows::Media::MediaPlaybackStatus::Closed);
            auto updater = m_impl->controls.DisplayUpdater();
            updater.ClearAll();
            updater.Update();
        } catch (...) {
            // 退出阶段系统接口不可用时忽略，避免影响关闭流程。
        }
    }
#endif
}

void MediaSession::initialize(void *nativeHandle)
{
#ifdef JSSPACE_SMTC_READY
    if (!nativeHandle || m_impl->ready) {
        return;
    }
    // C++/WinRT 要求线程已初始化 COM；主线程通常已是 STA，重复初始化会被忽略。
    try {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
    } catch (...) {
    }
    try {
        const auto interop = winrt::get_activation_factory<
            winrt::Windows::Media::SystemMediaTransportControls,
            winrt::Windows::Media::ISystemMediaTransportControlsInterop>();
        auto controls = smtcForWindow(interop, reinterpret_cast<HWND>(nativeHandle));
        if (!controls) {
            return;
        }
        controls.IsEnabled(true);
        controls.IsPlayEnabled(true);
        controls.IsPauseEnabled(true);
        controls.IsNextEnabled(true);
        controls.IsPreviousEnabled(true);
        controls.PlaybackStatus(winrt::Windows::Media::MediaPlaybackStatus::Closed);
        m_impl->controls = controls;
        // 系统媒体键回调用 WinRT 线程触发，统一切回 Qt 主线程处理。
        m_impl->buttonToken = m_impl->controls.ButtonPressed(
            [this](winrt::Windows::Media::SystemMediaTransportControls const &,
                   winrt::Windows::Media::
                       SystemMediaTransportControlsButtonPressedEventArgs const &args) {
                const auto button = args.Button();
                QMetaObject::invokeMethod(
                    this,
                    [this, button]() {
                        using Button =
                            winrt::Windows::Media::SystemMediaTransportControlsButton;
                        switch (button) {
                        case Button::Play:
                        case Button::Pause:
                        case Button::Stop:
                            emit toggleRequested();
                            break;
                        case Button::Next:
                            emit nextRequested();
                            break;
                        case Button::Previous:
                            emit previousRequested();
                            break;
                        default:
                            break;
                        }
                    },
                    Qt::QueuedConnection);
            });
        m_impl->ready = true;
    } catch (...) {
        m_impl->ready = false;
    }
#else
    Q_UNUSED(nativeHandle);
#endif
}

void MediaSession::update(const QString &title, const QString &artist, bool playing,
                          bool active, bool video)
{
#ifdef JSSPACE_SMTC_READY
    if (!m_impl->ready) {
        return;
    }
    // 播放进度每 700ms 轮询一次，元数据未变时无需重复提交。
    if (m_impl->storedActive == active && m_impl->storedPlaying == playing
        && m_impl->storedVideo == video && m_impl->storedTitle == title
        && m_impl->storedArtist == artist) {
        return;
    }
    m_impl->storedActive = active;
    m_impl->storedPlaying = playing;
    m_impl->storedVideo = video;
    m_impl->storedTitle = title;
    m_impl->storedArtist = artist;

    try {
        using namespace winrt::Windows::Media;
        auto updater = m_impl->controls.DisplayUpdater();
        if (!active) {
            m_impl->controls.PlaybackStatus(MediaPlaybackStatus::Closed);
            updater.ClearAll();
            updater.Update();
            return;
        }
        const winrt::hstring htitle(title.toStdWString());
        const winrt::hstring hartist(artist.toStdWString());
        if (video) {
            updater.Type(MediaPlaybackType::Video);
            auto props = updater.VideoProperties();
            props.Title(htitle);
            // 视频没有独立的作者字段，作者放在副标题里展示。
            props.Subtitle(hartist);
        } else {
            updater.Type(MediaPlaybackType::Music);
            auto props = updater.MusicProperties();
            props.Title(htitle);
            props.Artist(hartist);
        }
        updater.Update();
        m_impl->controls.PlaybackStatus(playing ? MediaPlaybackStatus::Playing
                                                : MediaPlaybackStatus::Paused);
    } catch (...) {
        // 系统媒体控制不可用时静默降级，不影响客户端其它功能。
    }
#else
    Q_UNUSED(title);
    Q_UNUSED(artist);
    Q_UNUSED(playing);
    Q_UNUSED(active);
    Q_UNUSED(video);
#endif
}
