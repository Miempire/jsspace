#include "media_session.h"

#include <QMetaObject>

// Windows SDK 提供 ABI 头文件且 CMake 已链接 WindowsApp 时启用 SMTC。
#if defined(_WIN32) && defined(JSSPACE_HAS_SMTC)
#define JSSPACE_SMTC_READY 1
#endif

#ifdef JSSPACE_SMTC_READY
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <roapi.h>
#include <wrl/client.h>
#include <wrl/implements.h>
#include <wrl/wrappers/corewrappers.h>

#include <eventtoken.h>
#include <windows.foundation.h>
#include <windows.media.h>
#include <systemmediatransportcontrolsinterop.h>

#include <QPointer>

using Microsoft::WRL::ComPtr;
#endif

#ifdef JSSPACE_SMTC_READY
namespace {

/// 系统音量浮层 / 媒体键上的上一首、下一首、播放暂停按钮回调。
/// SMTC 事件在系统线程池线程上触发，这里通过队列调用转发回界面线程再发信号。
class ButtonPressedHandler
    : public Microsoft::WRL::RuntimeClass<
          Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
          ABI::Windows::Foundation::ITypedEventHandler<
              ABI::Windows::Media::SystemMediaTransportControls *,
              ABI::Windows::Media::SystemMediaTransportControlsButtonPressedEventArgs *>>
{
public:
    explicit ButtonPressedHandler(MediaSession *session)
        : m_session(session)
    {
    }

    // SDK 的 ITypedEventHandler 特化把运行时类参数折叠成默认接口
    // （AggregateType<RuntimeClass*, IDefaultInterface*>），因此覆盖的签名必须用接口类型。
    HRESULT STDMETHODCALLTYPE Invoke(
        ABI::Windows::Media::ISystemMediaTransportControls *sender,
        ABI::Windows::Media::ISystemMediaTransportControlsButtonPressedEventArgs *args) override
    {
        Q_UNUSED(sender);
        if (!args) {
            return S_OK;
        }
        ABI::Windows::Media::SystemMediaTransportControlsButton button =
            ABI::Windows::Media::SystemMediaTransportControlsButton_Play;
        if (FAILED(args->get_Button(&button))) {
            return S_OK;
        }
        MediaSession *session = m_session;
        if (!session) {
            return S_OK;
        }
        // 以会话对象为上下文投递到界面线程；对象销毁后该调用自动丢弃。
        QMetaObject::invokeMethod(
            session,
            [session, button]() {
                switch (button) {
                case ABI::Windows::Media::SystemMediaTransportControlsButton_Play:
                case ABI::Windows::Media::SystemMediaTransportControlsButton_Pause:
                    emit session->toggleRequested();
                    break;
                case ABI::Windows::Media::SystemMediaTransportControlsButton_Next:
                    emit session->nextRequested();
                    break;
                case ABI::Windows::Media::SystemMediaTransportControlsButton_Previous:
                    emit session->previousRequested();
                    break;
                case ABI::Windows::Media::SystemMediaTransportControlsButton_Stop:
                    emit session->toggleRequested();
                    break;
                default:
                    break;
                }
            },
            Qt::QueuedConnection);
        return S_OK;
    }

private:
    QPointer<MediaSession> m_session;
};

} // namespace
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
    ComPtr<ABI::Windows::Media::ISystemMediaTransportControls> controls;
    ComPtr<ButtonPressedHandler> buttonHandler;
    EventRegistrationToken buttonToken{};
#endif
};

MediaSession::MediaSession(QObject *parent)
    : QObject(parent)
    , m_impl(std::make_unique<Impl>())
{
}

MediaSession::~MediaSession()
{
#ifdef JSSPACE_SMTC_READY
    if (m_impl && m_impl->controls) {
        try {
            if (m_impl->buttonHandler) {
                m_impl->controls->remove_ButtonPressed(m_impl->buttonToken);
                m_impl->buttonHandler.Reset();
            }
            m_impl->controls->put_PlaybackStatus(
                ABI::Windows::Media::MediaPlaybackStatus_Closed);
            ComPtr<ABI::Windows::Media::ISystemMediaTransportControlsDisplayUpdater>
                updater;
            if (SUCCEEDED(m_impl->controls->get_DisplayUpdater(&updater)) && updater) {
                updater->ClearAll();
                updater->Update();
            }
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
    // WinRT 需要线程初始化 COM；同模式重复初始化会返回 S_FALSE。
    const HRESULT init = RoInitialize(RO_INIT_SINGLETHREADED);
    if (FAILED(init) && init != RPC_E_CHANGED_MODE) {
        return;
    }
    try {
        Microsoft::WRL::Wrappers::HStringReference className(
            L"Windows.Media.SystemMediaTransportControls");
        // 该互操作接口由 interop 头文件声明在全局命名空间，而非 ABI 命名空间。
        ComPtr<ISystemMediaTransportControlsInterop> interop;
        HRESULT hr = RoGetActivationFactory(
            className.Get(), IID_PPV_ARGS(&interop));
        if (FAILED(hr) || !interop) {
            return;
        }
        ComPtr<ABI::Windows::Media::ISystemMediaTransportControls> controls;
        hr = interop->GetForWindow(reinterpret_cast<HWND>(nativeHandle),
                                   IID_PPV_ARGS(&controls));
        if (FAILED(hr) || !controls) {
            return;
        }
        controls->put_IsEnabled(TRUE);
        controls->put_IsPlayEnabled(TRUE);
        controls->put_IsPauseEnabled(TRUE);
        controls->put_IsNextEnabled(TRUE);
        controls->put_IsPreviousEnabled(TRUE);
        controls->put_PlaybackStatus(ABI::Windows::Media::MediaPlaybackStatus_Closed);
        // 注册按钮回调，音量浮层/媒体键上的上一首、下一首、播放暂停才会真正转发进页面。
        ComPtr<ButtonPressedHandler> handler = Microsoft::WRL::Make<ButtonPressedHandler>(this);
        if (handler) {
            EventRegistrationToken token{};
            if (SUCCEEDED(controls->add_ButtonPressed(handler.Get(), &token))) {
                m_impl->buttonHandler = handler;
                m_impl->buttonToken = token;
            }
        }
        m_impl->controls = controls;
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
    if (!m_impl->ready || !m_impl->controls) {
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
        ComPtr<ABI::Windows::Media::ISystemMediaTransportControlsDisplayUpdater>
            updater;
        if (FAILED(m_impl->controls->get_DisplayUpdater(&updater)) || !updater) {
            return;
        }
        if (!active) {
            m_impl->controls->put_PlaybackStatus(
                ABI::Windows::Media::MediaPlaybackStatus_Closed);
            updater->ClearAll();
            updater->Update();
            return;
        }
        Microsoft::WRL::Wrappers::HString htitle;
        Microsoft::WRL::Wrappers::HString hartist;
        htitle.Set(title.toStdWString().c_str());
        hartist.Set(artist.toStdWString().c_str());
        if (video) {
            updater->put_Type(ABI::Windows::Media::MediaPlaybackType_Video);
            ComPtr<ABI::Windows::Media::IVideoDisplayProperties> props;
            if (SUCCEEDED(updater->get_VideoProperties(&props)) && props) {
                props->put_Title(htitle.Get());
                // 视频没有独立的作者字段，作者放在副标题里展示。
                props->put_Subtitle(hartist.Get());
            }
        } else {
            updater->put_Type(ABI::Windows::Media::MediaPlaybackType_Music);
            ComPtr<ABI::Windows::Media::IMusicDisplayProperties> props;
            if (SUCCEEDED(updater->get_MusicProperties(&props)) && props) {
                props->put_Title(htitle.Get());
                props->put_Artist(hartist.Get());
            }
        }
        updater->Update();
        m_impl->controls->put_PlaybackStatus(
            playing ? ABI::Windows::Media::MediaPlaybackStatus_Playing
                    : ABI::Windows::Media::MediaPlaybackStatus_Paused);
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
