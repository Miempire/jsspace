JSLink 服务端（Windows x64）
============================

一、这是什么
  jsl.exe 把 Xray 的流量包进一个没有 HTTP/HTTPS 特征的私有协议（JSL v1），
  监听内网 5616（TCP+UDP），你的 NAT 把它映射成 103.236.96.124:39520。

  客户端 -> 103.236.96.124:39520 -> 本机 5616 -> jsl -> 127.0.0.1:5617 (Xray) -> 互联网

二、部署（三步，全部用 .cmd，不受执行策略限制）

  1) 整个文件夹放到 C:\jsl
     （路径不要有中文，避免老版本 PowerShell 的编码问题）

  2) 起 Xray（如果已经在跑就跳过）
        双击  xray\run-xray.cmd
     它会在后台拉起 xray，并显示 5617/TCP、5620/UDP 是否在监听。

  3) 装服务
        双击  install.cmd
     会自动请求管理员权限，然后：
       - 复制文件到 C:\jsl
       - jsl.conf 里没有 PSK 时自动生成并【打印出来】→ 客户端要填同一个
       - 注册 Windows 服务 JSL（开机自启、崩溃自动重启）
       - 放行 5616 的 TCP 与 UDP 入站
       - 启动并检查监听；起不来会打印 jsl.log 和事件日志，不会干等

三、关于"未对文件进行数字签名"
  Windows 默认执行策略会拦 .ps1。三种解法，任选：
    1) 用 .cmd（推荐）：run-xray.cmd / install.cmd / uninstall.cmd
    2) 显式放行这一次：
         powershell -ExecutionPolicy Bypass -File .\install-service.ps1
    3) 解开下载文件的锁定（仍然需要 1 或 2）：
         Get-ChildItem -Recurse | Unblock-File

四、验证
  Get-Service JSL
  Get-NetTCPConnection -LocalPort 5616 -State Listen
  Get-NetUDPEndpoint  -LocalPort 5616
  Get-Content C:\jsl\jsl.log -Tail 20

  主动探测应该看到诱饵站页面（或 0 字节）：
    curl.exe -sS -m 5 http://127.0.0.1:5616/

五、前台调试（不装服务）
  cd C:\jsl
  .\jsl.exe server --config .\jsl.conf
  .\jsl.exe server --config .\jsl.conf --listen 0.0.0.0:5616   # 命令行覆盖 conf

六、换 PSK / 换端口
  PSK：  .\jsl.exe genpsk  -> 改 jsl.conf 的 psk=  ->  Restart-Service JSL
  端口： 改 jsl.conf 的 listen=  ->  双击 install.cmd 重装（会自动删旧服务）

七、卸载
  双击  uninstall.cmd
