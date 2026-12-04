import Cocoa
import FlutterMacOS

/// macOS 主窗口：给桌面端一个接近 Windows 客户端的初始尺寸，并限制最小尺寸，
/// 避免在 15 英寸 Retina 屏幕上以手机般的窄窗口打开。
class MainFlutterWindow: NSWindowController {
  override func awakeFromNib() {
    let flutterViewController = FlutterViewController()
    self.contentViewController = flutterViewController

    if let window = self.window {
      let visible = NSScreen.main?.visibleFrame ?? NSRect(x: 0, y: 0, width: 1440, height: 900)
      let width = min(1280, visible.width * 0.92)
      let height = min(820, visible.height * 0.92)
      let frame = NSRect(
        x: visible.midX - width / 2,
        y: visible.midY - height / 2,
        width: width,
        height: height
      )
      window.setFrame(frame, display: true)
      window.contentMinSize = NSSize(width: 960, height: 640)
      window.title = "静水空间"
    }

    RegisterGeneratedPlugins(registry: flutterViewController)
    super.awakeFromNib()
  }
}
