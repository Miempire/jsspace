JSLink 客户端测试包（Windows x64）
==================================

用途：在一台普通 Windows 电脑上验证服务端是否可用。
      验证通了，再把同样的参数写进 JSSpace 客户端。

一、三样东西
  jsl.exe            私有协议隧道客户端（自包含，不用装 .NET）
  jsl-client.conf    服务器地址 + PSK（已填好）
  xray\xray.exe      Xray 客户端（socks 10888 -> 本地隧道）

二、跑起来
  双击  start.cmd
  它会在后台起：jsl client（127.0.0.1:15616/15617）+ xray（socks 127.0.0.1:10888）

  然后把浏览器/系统代理设成：
    SOCKS5   127.0.0.1:10888   （勾选“代理 DNS”/socks5h）
  打开 https://example.com 能开就是通了。

  停止：双击  stop.cmd

三、命令行验证（不用浏览器）
  curl.exe --socks5-hostname 127.0.0.1:10888 https://example.com/

四、参数（写进 JSSpace 客户端用这两行）
  server = 103.236.96.124:39520
  psk    = 见 jsl-client.conf 里的 psk=

五、换服务器 / 换密钥
  改 jsl-client.conf 里的 server= 和 psk=，重开 start.cmd。

六、本机自检脚本
  powershell -ExecutionPolicy Bypass -File .\verify-server.ps1
