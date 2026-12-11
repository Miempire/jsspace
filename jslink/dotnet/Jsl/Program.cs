// JSL v1 —— .NET 10 实现（服务端 / 客户端 / genpsk）
//
// 构建：
//   dotnet publish dotnet/Jsl/Jsl.csproj -c Release -r linux-x64 --self-contained false -o out/linux
//   dotnet publish dotnet/Jsl/Jsl.csproj -c Release -r win-x64   --self-contained false -o out/win
// 运行：
//   ./jsl server --listen 0.0.0.0:5616 --upstream 127.0.0.1:5617 --udp-upstream 127.0.0.1:5620 --lure 127.0.0.1:8080 --pad-max 96 --psk <hex>
//   ./jsl client --listen 127.0.0.1:15616 --udp-listen 127.0.0.1:15617 --server 103.236.96.124:39520 --psk <hex>
//   ./jsl genpsk

using System.Buffers.Binary;
using System.Collections.Concurrent;
using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;
using Microsoft.Extensions.DependencyInjection;
using Microsoft.Extensions.Hosting;

namespace Jsl;

internal static class Program
{
    // ---------------- 常量 ----------------
    const byte Version = 1;
    const byte HsHello = 0x01;
    const byte HsAck = 0x02;

    const byte TData = 0x10;
    const byte TFin = 0x11;
    const byte TPing = 0x12;
    const byte TPong = 0x13;
    /// 握手后第一帧：告诉服务端这次要连哪里（服务端按白名单校验）
    const byte TTarget = 0x14;

    const string InfoHs = "jsl/v1/hs";
    const string InfoC2S = "jsl/v1/c2s";
    const string InfoS2C = "jsl/v1/s2c";
    const string InfoUdp = "jsl/v1/udp";

    const long TsWindow = 180;
    const int MaxRecord = 65535;

    static readonly byte[] Magic = "JSL1"u8.ToArray();
    static readonly byte[] ZeroNonce = new byte[12];

    // ---------------- crypto ----------------
    static byte[] Hkdf(byte[] ikm, byte[]? salt, string info)
        => HKDF.DeriveKey(HashAlgorithmName.SHA256, ikm, 32, salt, Encoding.ASCII.GetBytes(info));

    static byte[] SealPacket(byte[] psk, ReadOnlySpan<byte> plaintext, string info)
    {
        var nonce = new byte[12];
        RandomNumberGenerator.Fill(nonce);
        using var gcm = new AesGcm(Hkdf(psk, nonce, info), 16);
        var ct = new byte[plaintext.Length];
        var tag = new byte[16];
        gcm.Encrypt(ZeroNonce, plaintext, ct, tag);
        var outBuf = new byte[12 + ct.Length + 16];
        nonce.CopyTo(outBuf, 0);
        ct.CopyTo(outBuf, 12);
        tag.CopyTo(outBuf, 12 + ct.Length);
        return outBuf;
    }

    static byte[] UnsealPacket(byte[] psk, ReadOnlySpan<byte> packet, string info)
    {
        if (packet.Length < 28) throw new CryptographicException("short packet");
        var nonce = packet[..12].ToArray();
        using var gcm = new AesGcm(Hkdf(psk, nonce, info), 16);
        var body = packet[12..];
        var ct = body[..^16].ToArray();
        var tag = body[^16..].ToArray();
        var pt = new byte[ct.Length];
        gcm.Decrypt(ZeroNonce, ct, tag, pt);
        return pt;
    }

    static byte[] BuildHandshake(byte[] psk, byte type, ReadOnlySpan<byte> nonce, int pad = 0)
    {
        var pl = new byte[28 + pad];
        Magic.CopyTo(pl, 0);
        pl[4] = Version;
        pl[5] = type;
        BinaryPrimitives.WriteUInt16BigEndian(pl.AsSpan(6), (ushort)pad);
        BinaryPrimitives.WriteUInt64BigEndian(pl.AsSpan(8), (ulong)DateTimeOffset.UtcNow.ToUnixTimeSeconds());
        nonce.CopyTo(pl.AsSpan(16));
        if (pad > 0) RandomNumberGenerator.Fill(pl.AsSpan(28, pad));
        return SealPacket(psk, pl, InfoHs);
    }

    static (byte Type, byte[] Nonce) ParseHandshake(byte[] psk, ReadOnlySpan<byte> packet)
    {
        var pl = UnsealPacket(psk, packet, InfoHs);
        if (pl.Length < 28 || !pl.AsSpan(0, 4).SequenceEqual(Magic) || pl[4] != Version)
            throw new CryptographicException("bad handshake");
        int pad = BinaryPrimitives.ReadUInt16BigEndian(pl.AsSpan(6));
        long ts = (long)BinaryPrimitives.ReadUInt64BigEndian(pl.AsSpan(8));
        if (pl.Length != 28 + pad) throw new CryptographicException("bad padding");
        if (Math.Abs(DateTimeOffset.UtcNow.ToUnixTimeSeconds() - ts) > TsWindow)
            throw new CryptographicException("ts out of window");
        return (pl[5], pl.AsSpan(16, 12).ToArray());
    }

    // ---------------- 记录层 ----------------
    static async Task WriteRecordAsync(Stream s, ReadOnlyMemory<byte> body, CancellationToken ct)
    {
        var hdr = new byte[2];
        BinaryPrimitives.WriteUInt16BigEndian(hdr, (ushort)body.Length);
        await s.WriteAsync(hdr, ct);
        await s.WriteAsync(body, ct);
    }

    static async Task<byte[]> ReadRecordAsync(Stream s, CancellationToken ct)
    {
        var hdr = new byte[2];
        await s.ReadExactlyAsync(hdr, ct);
        int n = BinaryPrimitives.ReadUInt16BigEndian(hdr);
        if (n is 0 or > MaxRecord) throw new InvalidDataException("bad record length");
        var body = new byte[n];
        await s.ReadExactlyAsync(body, ct);
        return body;
    }

    sealed class Session : IDisposable
    {
        public Stream Stream { get; }
        readonly AesGcm _snd;
        readonly AesGcm _rcv;
        readonly int _padMax;
        ulong _sndSeq;
        ulong _rcvSeq;

        public Session(Stream stream, byte[] psk, byte[] cnonce, byte[] snonce, bool isClient, int padMax)
        {
            Stream = stream;
            _padMax = padMax;
            var sk = isClient ? Hkdf(psk, cnonce, InfoC2S) : Hkdf(psk, snonce, InfoS2C);
            var rk = isClient ? Hkdf(psk, snonce, InfoS2C) : Hkdf(psk, cnonce, InfoC2S);
            _snd = new AesGcm(sk, 16);
            _rcv = new AesGcm(rk, 16);
        }

        public async Task SendFrameAsync(byte type, ReadOnlyMemory<byte> payload, CancellationToken token)
        {
            int pad = _padMax > 0 ? RandomNumberGenerator.GetInt32(_padMax + 1) : 0;
            var pl = new byte[2 + pad + payload.Length];
            pl[0] = type;
            pl[1] = (byte)pad;
            if (pad > 0) RandomNumberGenerator.Fill(pl.AsSpan(2, pad));
            payload.CopyTo(pl.AsMemory(2 + pad));

            _sndSeq++;
            Span<byte> nonce = stackalloc byte[12];
            BinaryPrimitives.WriteUInt64BigEndian(nonce[4..], _sndSeq);

            var cipher = new byte[pl.Length];
            var tag = new byte[16];
            _snd.Encrypt(nonce, pl, cipher, tag);

            var body = new byte[cipher.Length + 16];
            cipher.CopyTo(body, 0);
            tag.CopyTo(body, cipher.Length);
            await WriteRecordAsync(Stream, body, token);
        }

        public async Task<(byte Type, byte[] Payload)> RecvFrameAsync(CancellationToken token)
        {
            var body = await ReadRecordAsync(Stream, token);
            if (body.Length < 16) throw new InvalidDataException("short frame");
            _rcvSeq++;
            Span<byte> nonce = stackalloc byte[12];
            BinaryPrimitives.WriteUInt64BigEndian(nonce[4..], _rcvSeq);
            var ct = body.AsSpan(0, body.Length - 16).ToArray();
            var tag = body.AsSpan(body.Length - 16).ToArray();
            var pl = new byte[ct.Length];
            _rcv.Decrypt(nonce, ct, tag, pl);
            if (pl.Length < 2) throw new InvalidDataException("bad frame");
            int pad = pl[1];
            if (2 + pad > pl.Length) throw new InvalidDataException("bad frame pad");
            return (pl[0], pl.AsSpan(2 + pad).ToArray());
        }

        public void Dispose()
        {
            _snd.Dispose();
            _rcv.Dispose();
        }
    }

    // ---------------- 泵 ----------------
    static async Task RawToFramesAsync(Stream src, Session s, CancellationToken ct)
    {
        var buf = new byte[16384];
        try
        {
            while (true)
            {
                int n = await src.ReadAsync(buf, ct);
                if (n > 0) await s.SendFrameAsync(TData, buf.AsMemory(0, n), ct);
                if (n == 0) { await s.SendFrameAsync(TFin, ReadOnlyMemory<byte>.Empty, ct); return; }
            }
        }
        catch
        {
            try { await s.SendFrameAsync(TFin, ReadOnlyMemory<byte>.Empty, CancellationToken.None); } catch { }
        }
    }

    static async Task FramesToRawAsync(Session s, Stream dst, CancellationToken ct)
    {
        try
        {
            while (true)
            {
                var (type, payload) = await s.RecvFrameAsync(ct);
                switch (type)
                {
                    case TData:
                        await dst.WriteAsync(payload, ct);
                        break;
                    case TFin:
                        if (dst is NetworkStream ns && ns.Socket != null) ns.Socket.Shutdown(SocketShutdown.Send);
                        return;
                    case TPing:
                        await s.SendFrameAsync(TPong, ReadOnlyMemory<byte>.Empty, ct);
                        break;
                }
            }
        }
        catch { }
    }

    static async Task SpliceAsync(TcpClient a, TcpClient b)
    {
        using var linked = CancellationTokenSource.CreateLinkedTokenSource(CancellationToken.None);
        var ab = PipeAsync(a.GetStream(), b.GetStream(), linked.Token);
        var ba = PipeAsync(b.GetStream(), a.GetStream(), linked.Token);
        await Task.WhenAny(ab, ba);
        linked.Cancel();
        try { await Task.WhenAll(ab, ba); } catch { }
    }

    static async Task PipeAsync(Stream src, Stream dst, CancellationToken ct)
    {
        var buf = new byte[16384];
        try
        {
            while (true)
            {
                int n = await src.ReadAsync(buf, ct);
                if (n == 0) break;
                await dst.WriteAsync(buf.AsMemory(0, n), ct);
            }
        }
        catch { }
        if (dst is NetworkStream ns && ns.Socket != null)
        {
            try { ns.Socket.Shutdown(SocketShutdown.Send); } catch { }
        }
    }

    // ---------------- 服务端 ----------------
    sealed record ServerOpts(string Listen, string Upstream, string UdpUpstream, string? Lure, int PadMax, byte[] Psk, string[] Allow);

    static async Task HandleTcpAsync(TcpClient conn, ServerOpts o)
    {
        using (conn)
        {
            var stream = conn.GetStream();
            var replay = new List<byte>(128);
            byte[] cnonce;

            using (var cts = new CancellationTokenSource(TimeSpan.FromMilliseconds(1500)))
            {
                var head = new byte[2];
                if (!await TryReadAsync(stream, head, replay, cts.Token))
                {
                    await OnProbeAsync(conn, o, replay);
                    return;
                }
                int n = BinaryPrimitives.ReadUInt16BigEndian(head);
                if (n is 0 or > MaxRecord)
                {
                    await OnProbeAsync(conn, o, replay);
                    return;
                }
                // 先把已到达的字节全收下来：探测流量通常远短于 n，超时即判定为非本协议
                var body = new byte[n];
                int got = 0;
                try
                {
                    while (got < n)
                    {
                        int r = await stream.ReadAsync(body.AsMemory(got, n - got), cts.Token);
                        if (r == 0) break;
                        got += r;
                    }
                }
                catch (OperationCanceledException) { }
                replay.AddRange(body.AsSpan(0, got).ToArray());

                if (got < n)
                {
                    await OnProbeAsync(conn, o, replay);
                    return;
                }
                try
                {
                    var (type, nonce) = ParseHandshake(o.Psk, body);
                    if (type != HsHello) throw new CryptographicException("not hello");
                    cnonce = nonce;
                }
                catch
                {
                    await OnProbeAsync(conn, o, replay);
                    return;
                }
            }

            var snonce = new byte[12];
            RandomNumberGenerator.Fill(snonce);
            await WriteRecordAsync(stream, BuildHandshake(o.Psk, HsAck, snonce), CancellationToken.None);

            using var sess = new Session(stream, o.Psk, cnonce, snonce, isClient: false, o.PadMax);

            // 握手后先看第一帧：TARGET 表示要连指定目标（按白名单校验），否则当普通数据。
            string target = o.Upstream;
            byte[]? firstData = null;
            try
            {
                using var tmo = new CancellationTokenSource(TimeSpan.FromSeconds(10));
                var (ftype, fpayload) = await sess.RecvFrameAsync(tmo.Token);
                if (ftype == TTarget)
                {
                    target = Encoding.ASCII.GetString(fpayload).Trim();
                    if (o.Allow.Length > 0 && !o.Allow.Contains(target, StringComparer.OrdinalIgnoreCase))
                    {
                        Console.WriteLine($"[!] target not allowed: {target}");
                        return;
                    }
                }
                else if (ftype == TData)
                {
                    firstData = fpayload;
                }
            }
            catch { return; }

            using var up = new TcpClient();
            try
            {
                await up.ConnectAsync(ParseEndpoint(target));
            }
            catch
            {
                return;
            }
            Console.WriteLine($"[+] tunnel {conn.Client.RemoteEndPoint} -> {target}");
            if (firstData is { Length: > 0 })
            {
                await up.GetStream().WriteAsync(firstData);
            }

            using var linked = new CancellationTokenSource();
            var down = FramesToRawAsync(sess, up.GetStream(), linked.Token);
            await RawToFramesAsync(up.GetStream(), sess, linked.Token);
            linked.Cancel();
            try { await down; } catch { }
        }
    }

    static async Task<bool> TryReadAsync(Stream s, byte[] buf, List<byte> replay, CancellationToken token)
    {
        int got = 0;
        try
        {
            while (got < buf.Length)
            {
                int r = await s.ReadAsync(buf.AsMemory(got), token);
                if (r == 0) break;
                got += r;
            }
        }
        catch (OperationCanceledException) { }
        replay.AddRange(buf.AsSpan(0, got).ToArray());
        return got == buf.Length;
    }

    static async Task OnProbeAsync(TcpClient conn, ServerOpts o, List<byte> replay)
    {
        if (!string.IsNullOrEmpty(o.Lure))
        {
            try
            {
                using var lure = new TcpClient();
                await lure.ConnectAsync(ParseEndpoint(o.Lure));
                if (replay.Count > 0) await lure.GetStream().WriteAsync(replay.ToArray());
                Console.WriteLine($"[~] probe {conn.Client.RemoteEndPoint} -> lure {o.Lure} ({replay.Count}B replayed)");
                await SpliceAsync(conn, lure);
                return;
            }
            catch { }
        }
        await Task.Delay(150 + RandomNumberGenerator.GetInt32(260));
        Console.WriteLine($"[~] probe {conn.Client.RemoteEndPoint} dropped");
    }

    static async Task RunServerAsync(ServerOpts o, CancellationToken ct)
    {
        var udpTask = Task.Run(() => UdpServerLoopAsync(o, ct), ct);
        var ln = new TcpListener(ParseEndpoint(o.Listen));
        ln.Start(512);
        Console.WriteLine($"[*] JSL server (net10) on {o.Listen}  tcp->{o.Upstream}  udp->{o.UdpUpstream}");
        while (!ct.IsCancellationRequested)
        {
            TcpClient c;
            try { c = await ln.AcceptTcpClientAsync(ct); }
            catch (OperationCanceledException) { break; }
            _ = Task.Run(() => HandleTcpAsync(c, o), ct);
        }
        ln.Stop();
        await udpTask;
    }

    sealed class UdpFlow
    {
        public required UdpClient Up;
        public required IPEndPoint Client;
        public required uint Flow;
        public required byte[] Psk;
    }

    static async Task UdpServerLoopAsync(ServerOpts o, CancellationToken ct)
    {
        using var sock = new UdpClient(ParseEndpoint(o.Listen));
        var flows = new ConcurrentDictionary<string, UdpFlow>();
        var buf = new byte[65535];
        while (!ct.IsCancellationRequested)
        {
            UdpReceiveResult res;
            try { res = await sock.ReceiveAsync(ct); }
            catch (OperationCanceledException) { break; }
            catch { continue; }

            byte[] pl;
            try { pl = UnsealPacket(o.Psk, res.Buffer, InfoUdp); }
            catch { continue; }
            if (pl.Length < 16 || !pl.AsSpan(0, 4).SequenceEqual("JSLU"u8)) continue;

            uint flowId = BinaryPrimitives.ReadUInt32BigEndian(pl.AsSpan(4));
            var payload = pl.AsSpan(16).ToArray();
            var key = $"{flowId}|{res.RemoteEndPoint}";

            var flow = flows.GetOrAdd(key, k =>
            {
                var up = new UdpClient();
                up.Connect(ParseEndpoint(o.UdpUpstream));
                var f = new UdpFlow { Up = up, Client = res.RemoteEndPoint, Flow = flowId, Psk = o.Psk };
                _ = Task.Run(() => UdpReplyLoopAsync(sock, f, key, flows, ct), ct);
                return f;
            });
            try { await flow.Up.SendAsync(payload, ct); } catch { }
        }
    }

    static async Task UdpReplyLoopAsync(UdpClient sock, UdpFlow f, string key,
                                        ConcurrentDictionary<string, UdpFlow> flows, CancellationToken ct)
    {
        try
        {
            while (!ct.IsCancellationRequested)
            {
                var res = await f.Up.ReceiveAsync(ct);
                var pl = new byte[16 + res.Buffer.Length];
                "JSLU"u8.CopyTo(pl);
                BinaryPrimitives.WriteUInt32BigEndian(pl.AsSpan(4), f.Flow);
                res.Buffer.CopyTo(pl, 16);
                var packet = SealPacket(f.Psk, pl, InfoUdp);
                await sock.SendAsync(packet, f.Client, ct);
            }
        }
        catch { }
        finally
        {
            flows.TryRemove(key, out _);
            f.Up.Dispose();
        }
    }

    // ---------------- 客户端 ----------------
    sealed record ClientOpts(string Listen, string UdpListen, string ServerAddr, int PadMax, byte[] Psk, string? Target);

    static async Task HandleLocalAsync(TcpClient conn, ClientOpts o)
    {
        using (conn)
        {
            await RunTunnelAsync(conn.GetStream(), o);
        }
    }

    /// 本地连接的隧道主体：握手 + 双向转发（proxy 模式先吃掉 HTTP CONNECT 头再调它）
    static async Task RunTunnelAsync(Stream localStream, ClientOpts o, string? targetOverride = null, byte[]? preamble = null)
    {
        using var up = new TcpClient();
        try { await up.ConnectAsync(ParseEndpoint(o.ServerAddr)); }
        catch { return; }

        var cnonce = new byte[12];
        RandomNumberGenerator.Fill(cnonce);
        var upStream = up.GetStream();
        await WriteRecordAsync(upStream, BuildHandshake(o.Psk, HsHello, cnonce), CancellationToken.None);

        byte[] snonce;
        try
        {
            using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(8));
            var first = await ReadRecordAsync(upStream, cts.Token);
            var (type, nonce) = ParseHandshake(o.Psk, first);
            if (type != HsAck) throw new CryptographicException("bad ack");
            snonce = nonce;
        }
        catch { return; }

        using var sess = new Session(upStream, o.Psk, cnonce, snonce, isClient: true, o.PadMax);

        // 告诉服务端这次要连哪里；服务端按白名单放行
        var target = targetOverride ?? o.Target;
        if (!string.IsNullOrWhiteSpace(target))
        {
            await sess.SendFrameAsync(TTarget, Encoding.ASCII.GetBytes(target!), CancellationToken.None);
        }
        if (preamble is { Length: > 0 })
        {
            await sess.SendFrameAsync(TData, preamble, CancellationToken.None);
        }

        using var linked = new CancellationTokenSource();
        var down = FramesToRawAsync(sess, localStream, linked.Token);
        await RawToFramesAsync(localStream, sess, linked.Token);
        linked.Cancel();
        try { await down; } catch { }
    }

    static bool s_proxyMode;

    /// 本地 HTTP CONNECT 代理：只给客户端访问自家服务用。
    /// 客户端发 CONNECT 后，字节流整条塞进隧道，服务端连到固定目标（--upstream）。
    static async Task HandleConnectProxyAsync(TcpClient conn, ClientOpts o)
    {
        using (conn)
        {
            var stream = conn.GetStream();
            var buf = new byte[8192];
            int total = 0;
            using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(10));
            try
            {
                while (total < buf.Length)
                {
                    int n = await stream.ReadAsync(buf.AsMemory(total), cts.Token);
                    if (n == 0) return;
                    total += n;
                    if (Encoding.ASCII.GetString(buf, 0, total).Contains("\r\n\r\n")) break;
                }
            }
            catch { return; }

            var req = Encoding.ASCII.GetString(buf, 0, total);
            if (!req.StartsWith("CONNECT ", StringComparison.OrdinalIgnoreCase))
            {
                // 普通 HTTP 代理请求：GET http://host:port/path HTTP/1.1
                // 改写成 origin-form 后送进隧道（Host 头原样保留，服务端按 vhost 分发）
                var mm = System.Text.RegularExpressions.Regex.Match(req,
                    @"^(?<m>[A-Za-z]+)\s+https?://[^/\s]*(?<p>/[^\s]*)?\s+HTTP/(?<v>[\d.]+)\r\n",
                    System.Text.RegularExpressions.RegexOptions.IgnoreCase);
                if (!mm.Success)
                {
                    await stream.WriteAsync(Encoding.ASCII.GetBytes("HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n"));
                    return;
                }
                var pathPart = (mm.Groups["p"].Success && mm.Groups["p"].Value.Length > 0) ? mm.Groups["p"].Value : "/";
                var rest = req.Substring(req.IndexOf("\r\n"));
                var rewritten = mm.Groups["m"].Value + " " + pathPart + " HTTP/" + mm.Groups["v"].Value + rest;
                await RunTunnelAsync(stream, o, null, Encoding.ASCII.GetBytes(rewritten));
                return;
            }
            await stream.WriteAsync(Encoding.ASCII.GetBytes("HTTP/1.1 200 Connection Established\r\n\r\n"));

            // CONNECT host:port —— 只有没配 target 时才用，配了就一律走固定目标
            string? asked = null;
            var m = System.Text.RegularExpressions.Regex.Match(req, @"^CONNECT\s+(\S+):(\d+)", System.Text.RegularExpressions.RegexOptions.IgnoreCase);
            if (m.Success) asked = m.Groups[1].Value + ":" + m.Groups[2].Value;

            await RunTunnelAsync(stream, o, string.IsNullOrWhiteSpace(o.Target) ? asked : null);
        }
    }

    static async Task RunClientAsync(ClientOpts o, CancellationToken ct)
    {
        var udpTask = Task.Run(() => UdpClientLoopAsync(o, ct), ct);
        var ln = new TcpListener(ParseEndpoint(o.Listen));
        ln.Start(512);
        Console.WriteLine($"[*] JSL client (net10) on {o.Listen} -> {o.ServerAddr}");
        while (!ct.IsCancellationRequested)
        {
            TcpClient c;
            try { c = await ln.AcceptTcpClientAsync(ct); }
            catch (OperationCanceledException) { break; }
            _ = Task.Run(() => s_proxyMode ? HandleConnectProxyAsync(c, o) : HandleLocalAsync(c, o), ct);
        }
        ln.Stop();
        await udpTask;
    }

    static async Task UdpClientLoopAsync(ClientOpts o, CancellationToken ct)
    {
        using var local = new UdpClient(ParseEndpoint(o.UdpListen));
        using var remote = new UdpClient();
        remote.Connect(ParseEndpoint(o.ServerAddr));

        var flows = new ConcurrentDictionary<string, uint>();
        var reverse = new ConcurrentDictionary<uint, IPEndPoint>();
        uint next = 0;

        _ = Task.Run(async () =>
        {
            while (!ct.IsCancellationRequested)
            {
                UdpReceiveResult res;
                try { res = await remote.ReceiveAsync(ct); } catch { return; }
                byte[] pl;
                try { pl = UnsealPacket(o.Psk, res.Buffer, InfoUdp); } catch { continue; }
                if (pl.Length < 16) continue;
                uint id = BinaryPrimitives.ReadUInt32BigEndian(pl.AsSpan(4));
                if (reverse.TryGetValue(id, out var dst))
                    await local.SendAsync(pl.AsSpan(16).ToArray(), dst, ct);
            }
        }, ct);

        while (!ct.IsCancellationRequested)
        {
            UdpReceiveResult res;
            try { res = await local.ReceiveAsync(ct); } catch { break; }
            uint id = flows.GetOrAdd(res.RemoteEndPoint.ToString(), _ =>
            {
                uint v = Interlocked.Increment(ref next);
                reverse[v] = res.RemoteEndPoint;
                return v;
            });
            var pl = new byte[16 + res.Buffer.Length];
            "JSLU"u8.CopyTo(pl);
            BinaryPrimitives.WriteUInt32BigEndian(pl.AsSpan(4), id);
            res.Buffer.CopyTo(pl, 16);
            try { await remote.SendAsync(SealPacket(o.Psk, pl, InfoUdp), ct); } catch { }
        }
    }

    // ---------------- helpers ----------------
    static IPEndPoint ParseEndpoint(string s)
    {
        int i = s.LastIndexOf(':');
        if (i <= 0) throw new ArgumentException($"bad endpoint: {s}");
        var host = s[..i];
        var port = int.Parse(s[(i + 1)..]);
        if (host is "0.0.0.0" or "*") return new IPEndPoint(IPAddress.Any, port);
        if (host is "::" ) return new IPEndPoint(IPAddress.IPv6Any, port);
        if (IPAddress.TryParse(host, out var ip)) return new IPEndPoint(ip, port);
        var addrs = Dns.GetHostAddresses(host);
        if (addrs.Length == 0) throw new ArgumentException($"cannot resolve {host}");
        return new IPEndPoint(addrs[0], port);
    }

    static string[] SplitList(string s)
        => string.IsNullOrWhiteSpace(s)
            ? Array.Empty<string>()
            : s.Split(new[] { ',', ';', ' ' }, StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries);

    static byte[] ParsePsk(string hex)
    {
        var b = Convert.FromHexString(hex);
        if (b.Length < 16) throw new ArgumentException("psk too short");
        return b;
    }

    static (string Key, string Value) NextArg(string[] a, ref int i)
    {
        var k = a[i];
        if (i + 1 >= a.Length) throw new ArgumentException($"missing value for {k}");
        var v = a[++i];
        return (k, v);
    }

    /// <summary>把 --config 的 key=value 展开成前置命令行参数；后面写的命令行参数覆盖同名键。</summary>
    static string[] ExpandConfig(string[] args)
    {
        int idx = Array.IndexOf(args, "--config");
        if (idx < 0 || idx + 1 >= args.Length) return args;
        var path = args[idx + 1];
        if (!File.Exists(path))
        {
            Console.Error.WriteLine($"config not found: {path}");
            return args;
        }
        var extra = new List<string>();
        foreach (var raw in File.ReadAllLines(path))
        {
            var line = raw.Trim();
            if (line.Length == 0 || line[0] == '#' || line[0] == ';') continue;
            int eq = line.IndexOf('=');
            if (eq <= 0) continue;
            extra.Add("--" + line[..eq].Trim());
            extra.Add(line[(eq + 1)..].Trim());
        }
        var list = new List<string>(args[..idx]);
        list.AddRange(extra);
        for (int i = idx + 2; i < args.Length; i++) list.Add(args[i]);
        return list.ToArray();
    }

    sealed class JslWorker : BackgroundService
    {
        readonly ServerOpts _opts;
        public JslWorker(ServerOpts opts) => _opts = opts;

        protected override Task ExecuteAsync(CancellationToken stoppingToken)
            => RunServerAsync(_opts, stoppingToken);
    }

    static async Task<int> Main(string[] args)
    {
        if (args.Length == 0)
        {
            Console.WriteLine("usage: jsl server|client|service|genpsk ...");
            return 2;
        }
        args = ExpandConfig(args);
        using var cts = new CancellationTokenSource();
        Console.CancelKeyPress += (_, e) => { e.Cancel = true; cts.Cancel(); };

        switch (args[0])
        {
            case "genpsk":
                Console.WriteLine(Convert.ToHexString(RandomNumberGenerator.GetBytes(32)).ToLowerInvariant());
                return 0;

            case "service":
            {
                string listen = "0.0.0.0:5616", upstream = "127.0.0.1:5617", udpUp = "127.0.0.1:5620", lure = "";
                int pad = 0; string psk = ""; string? logPath = null; string allow = "";
                for (int i = 1; i < args.Length; i++)
                {
                    switch (args[i])
                    {
                        case "--listen": listen = args[++i]; break;
                        case "--upstream": upstream = args[++i]; break;
                        case "--udp-upstream": udpUp = args[++i]; break;
                        case "--lure": lure = args[++i]; break;
                        case "--pad-max": pad = int.Parse(args[++i]); break;
                        case "--psk": psk = args[++i]; break;
                        case "--allow": allow = args[++i]; break;
                        case "--log": logPath = args[++i]; break;
                        default: break;
                    }
                }
                if (psk.Length == 0)
                {
                    Console.Error.WriteLine("--psk required (via --config or command line)");
                    return 2;
                }
                if (logPath != null)
                {
                    try
                    {
                        var sw = new StreamWriter(logPath, append: true) { AutoFlush = true };
                        Console.SetOut(sw);
                        Console.SetError(sw);
                    }
                    catch { }
                }
                var sopts = new ServerOpts(listen, upstream, udpUp, lure.Length == 0 ? null : lure, pad, ParsePsk(psk), SplitList(allow));
                // 交给 Microsoft.Extensions.Hosting 的 Windows 服务宿主：
                // 在 SCM 下自动接管服务生命周期，在控制台里跑就是普通前台程序。
                var builder = Host.CreateApplicationBuilder(new HostApplicationBuilderSettings
                {
                    Args = Array.Empty<string>(),
                    ContentRootPath = AppContext.BaseDirectory,
                });
                builder.Services.AddWindowsService(o => o.ServiceName = "JSL");
                builder.Services.AddSingleton(sopts);
                builder.Services.AddHostedService<JslWorker>();
                builder.Build().Run();
                return 0;
            }

            case "server":
            {
                string listen = "0.0.0.0:5616", upstream = "127.0.0.1:5617", udpUp = "127.0.0.1:5620", lure = "";
                int pad = 0; string psk = ""; string allow = "";
                var a = args;
                for (int i = 1; i < a.Length; i++)
                {
                    switch (a[i])
                    {
                        case "--listen": listen = a[++i]; break;
                        case "--upstream": upstream = a[++i]; break;
                        case "--udp-upstream": udpUp = a[++i]; break;
                        case "--lure": lure = a[++i]; break;
                        case "--allow": allow = a[++i]; break;
                        case "--pad-max": pad = int.Parse(a[++i]); break;
                        case "--psk": psk = a[++i]; break;
                        default: Console.Error.WriteLine($"unknown arg {a[i]}"); return 2;
                    }
                }
                if (psk.Length == 0) { Console.Error.WriteLine("--psk required"); return 2; }
                await RunServerAsync(new ServerOpts(listen, upstream, udpUp, lure.Length == 0 ? null : lure, pad, ParsePsk(psk), SplitList(allow)), cts.Token);
                return 0;
            }

            case "proxy":
                s_proxyMode = true;
                goto case "client";

            case "client":
            {
                string listen = "127.0.0.1:15616", udpListen = "127.0.0.1:15617", srv = "103.236.96.124:39520";
                int pad = 0; string psk = ""; string target = "";
                var a = args;
                for (int i = 1; i < a.Length; i++)
                {
                    switch (a[i])
                    {
                        case "--listen": listen = a[++i]; break;
                        case "--udp-listen": udpListen = a[++i]; break;
                        case "--server": srv = a[++i]; break;
                        case "--target": target = a[++i]; break;
                        case "--pad-max": pad = int.Parse(a[++i]); break;
                        case "--psk": psk = a[++i]; break;
                        default: Console.Error.WriteLine($"unknown arg {a[i]}"); return 2;
                    }
                }
                if (psk.Length == 0) { Console.Error.WriteLine("--psk required"); return 2; }
                await RunClientAsync(new ClientOpts(listen, udpListen, srv, pad, ParsePsk(psk), target.Length == 0 ? null : target), cts.Token);
                return 0;
            }

            default:
                Console.WriteLine("usage: jsl server|client|genpsk ...");
                return 2;
        }
    }
}
