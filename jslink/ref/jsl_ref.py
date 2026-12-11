#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
JSL v1 reference implementation —— 服务端 / 客户端 / UDP 中继
-------------------------------------------------------------
与 Go 版 (cmd/jsl) 逐字节同构，用来验证协议与做快速部署。

用法：
  # 服务端（部署在 NAT 后面的机器上，监听内网 5616）
  python jsl_ref.py server --listen 0.0.0.0:5616 --upstream 127.0.0.1:5617 \
      --udp-upstream 127.0.0.1:5620 --psk <64位hex>

  # 客户端（和 xray 同机，给 xray 提供一个"本地明文入口"）
  python jsl_ref.py client --listen 127.0.0.1:15616 --udp-listen 127.0.0.1:15617 \
      --server 103.236.96.124:39520 --psk <64位hex>

  # 生成 PSK
  python jsl_ref.py genpsk
"""

import argparse
import hashlib
import hmac
import os
import socket
import struct
import sys
import threading
import time

from cryptography.hazmat.primitives.ciphers.aead import AESGCM

MAGIC = b"JSL1"
VERSION = 1
HS_HELLO = 0x01
HS_ACK = 0x02

T_DATA = 0x10
T_FIN = 0x11
T_PING = 0x12
T_PONG = 0x13

INFO_HS = b"jsl/v1/hs"
INFO_C2S = b"jsl/v1/c2s"
INFO_S2C = b"jsl/v1/s2c"
INFO_UDP = b"jsl/v1/udp"

TS_WINDOW = 180          # 秒
ZERO_NONCE = b"\x00" * 12


# ---------------------------------------------------------------- crypto
def hkdf(secret: bytes, salt: bytes, info: bytes, length: int = 32) -> bytes:
    if not salt:
        salt = b"\x00" * 32
    prk = hmac.new(salt, secret, hashlib.sha256).digest()
    okm, block, i = b"", b"", 1
    while len(okm) < length:
        block = hmac.new(prk, block + info + bytes([i]), hashlib.sha256).digest()
        okm += block
        i += 1
    return okm[:length]


def seal(psk: bytes, plaintext: bytes, info: bytes) -> bytes:
    nonce = os.urandom(12)
    return nonce + AESGCM(hkdf(psk, nonce, info)).encrypt(ZERO_NONCE, plaintext, None)


def unseal(psk: bytes, packet: bytes, info: bytes) -> bytes:
    if len(packet) < 28:
        raise ValueError("short packet")
    nonce, ct = packet[:12], packet[12:]
    return AESGCM(hkdf(psk, nonce, info)).decrypt(ZERO_NONCE, ct, None)


def build_hello(psk: bytes, cnonce: bytes, pad: int = 0) -> bytes:
    pl = (MAGIC + bytes([VERSION, HS_HELLO]) + struct.pack("!H", pad)
          + struct.pack("!Q", int(time.time())) + cnonce + os.urandom(pad))
    return seal(psk, pl, INFO_HS)


def build_ack(psk: bytes, snonce: bytes, pad: int = 0) -> bytes:
    pl = (MAGIC + bytes([VERSION, HS_ACK]) + struct.pack("!H", pad)
          + struct.pack("!Q", int(time.time())) + snonce + os.urandom(pad))
    return seal(psk, pl, INFO_HS)


def parse_hs(psk: bytes, packet: bytes):
    """-> (type, nonce, ts)  失败抛异常"""
    pl = unseal(psk, packet, INFO_HS)
    if len(pl) < 28 or pl[:4] != MAGIC or pl[4] != VERSION:
        raise ValueError("bad handshake")
    typ = pl[5]
    pad = struct.unpack("!H", pl[6:8])[0]
    ts = struct.unpack("!Q", pl[8:16])[0]
    nonce = pl[16:28]
    if pad > len(pl) - 28 or len(pl) != 28 + pad:
        raise ValueError("bad padding")
    if abs(time.time() - ts) > TS_WINDOW:
        raise ValueError("ts out of window")
    return typ, nonce, ts


# ---------------------------------------------------------------- stream
def recv_exact(sock: socket.socket, n: int) -> bytes:
    buf = bytearray()
    while len(buf) < n:
        chunk = sock.recv(n - len(buf))
        if not chunk:
            raise ConnectionError("eof")
        buf += chunk
    return bytes(buf)


def read_record(sock: socket.socket) -> bytes:
    n = struct.unpack("!H", recv_exact(sock, 2))[0]
    return recv_exact(sock, n)


def write_record(sock: socket.socket, body: bytes) -> None:
    sock.sendall(struct.pack("!H", len(body)) + body)


def read_record_lenient(sock: socket.socket, timeout: float = 1.5):
    """尽力读一个记录：返回 (body_or_None, 已经吃掉的字节)。

    探测流量（GET / ...）第二个字节当长度会得到一个巨大的 n，永远读不满；
    超时后把这些字节原样交给诱饵站点重放，连接看起来就像一台正常的 Web 服务。
    """
    sock.settimeout(timeout)
    buf = b""
    try:
        while len(buf) < 2:
            c = sock.recv(2 - len(buf))
            if not c:
                return None, buf
            buf += c
        n = struct.unpack("!H", buf[:2])[0]
        if n == 0 or n > 65535:
            return None, buf
        while len(buf) < 2 + n:
            c = sock.recv(min(65536, 2 + n - len(buf)))
            if not c:
                break
            buf += c
        if len(buf) < 2 + n:
            return None, buf
        return buf[2:], buf
    except (socket.timeout, TimeoutError, OSError):
        return None, buf


class Session:
    """握手完成后的对称数据通道"""

    def __init__(self, sock: socket.socket, psk: bytes, cnonce: bytes,
                 snonce: bytes, is_client: bool, pad_max: int = 0):
        self.sock = sock
        self.pad_max = pad_max
        if is_client:
            self.send_key = hkdf(psk, cnonce, INFO_C2S)
            self.recv_key = hkdf(psk, snonce, INFO_S2C)
        else:
            self.send_key = hkdf(psk, snonce, INFO_S2C)
            self.recv_key = hkdf(psk, cnonce, INFO_C2S)
        self.send_aead = AESGCM(self.send_key)
        self.recv_aead = AESGCM(self.recv_key)
        self.send_seq = 0
        self.recv_seq = 0

    @staticmethod
    def _nonce(seq: int) -> bytes:
        return b"\x00" * 4 + struct.pack("!Q", seq)

    def send_frame(self, typ: int, payload: bytes = b"") -> None:
        self.send_seq += 1
        pad = os.urandom(int.from_bytes(os.urandom(1), "big") % (self.pad_max + 1)) if self.pad_max else b""
        pl = bytes([typ, len(pad)]) + pad + payload
        ct = self.send_aead.encrypt(self._nonce(self.send_seq), pl, None)
        write_record(self.sock, ct)

    def recv_frame(self):
        ct = read_record(self.sock)
        self.recv_seq += 1
        pl = self.recv_aead.decrypt(self._nonce(self.recv_seq), ct, None)
        if len(pl) < 2:
            raise ValueError("bad frame")
        typ, padlen = pl[0], pl[1]
        if padlen > len(pl) - 2:
            raise ValueError("bad pad")
        return typ, pl[2 + padlen:]


# ---------------------------------------------------------------- TCP 转发
def pump_raw_to_frames(src: socket.socket, sess: Session) -> None:
    try:
        while True:
            data = src.recv(16384)
            if not data:
                sess.send_frame(T_FIN)
                return
            sess.send_frame(T_DATA, data)
    except Exception:
        try:
            sess.send_frame(T_FIN)
        except Exception:
            pass


def pump_frames_to_raw(sess: Session, dst: socket.socket) -> None:
    try:
        while True:
            typ, payload = sess.recv_frame()
            if typ == T_DATA:
                dst.sendall(payload)
            elif typ == T_FIN:
                try:
                    dst.shutdown(socket.SHUT_WR)
                except Exception:
                    pass
                return
            elif typ == T_PING:
                sess.send_frame(T_PONG)
    except Exception:
        return


def splice(a: socket.socket, b: socket.socket) -> None:
    def one_way(x, y):
        try:
            while True:
                d = x.recv(16384)
                if not d:
                    break
                y.sendall(d)
        except Exception:
            pass
        try:
            y.shutdown(socket.SHUT_WR)
        except Exception:
            pass

    t = threading.Thread(target=one_way, args=(a, b), daemon=True)
    t.start()
    one_way(b, a)
    t.join(timeout=1)


# ---------------------------------------------------------------- server
class Server:
    def __init__(self, args):
        self.psk = bytes.fromhex(args.psk)
        self.upstream = parse_addr(args.upstream)
        self.udp_upstream = parse_addr(args.udp_upstream)
        self.lure = parse_addr(args.lure) if args.lure else None
        self.pad_max = args.pad_max

    def handle(self, conn: socket.socket, addr):
        try:
            conn.settimeout(1.5)
            body, consumed = read_record_lenient(conn, 1.5)
            if body is None:
                self.on_probe(conn, addr, consumed)
                return
            try:
                typ, cnonce, _ = parse_hs(self.psk, body)
                if typ != HS_HELLO:
                    raise ValueError("not hello")
            except Exception:
                self.on_probe(conn, addr, consumed)
                return
            conn.settimeout(None)

            snonce = os.urandom(12)
            write_record(conn, build_ack(self.psk, snonce))
            sess = Session(conn, self.psk, cnonce, snonce, is_client=False, pad_max=self.pad_max)

            upstream = socket.create_connection(self.upstream, timeout=10)
            print(f"[+] tunnel {addr[0]}:{addr[1]} -> {self.upstream}", flush=True)
            threading.Thread(target=pump_frames_to_raw, args=(sess, upstream), daemon=True).start()
            pump_raw_to_frames(upstream, sess)
            upstream.close()
            conn.close()
        except Exception as e:
            import traceback
            traceback.print_exc()
            print(f"[!] {addr} {e}", flush=True)
            try:
                conn.close()
            except Exception:
                pass

    def on_probe(self, conn: socket.socket, addr, replay: bytes = b""):
        """不认识的流量：有诱饵站点就原样重放过去，否则静默关闭"""
        if self.lure:
            try:
                lure = socket.create_connection(self.lure, timeout=5)
                print(f"[~] probe {addr[0]}:{addr[1]} -> lure {self.lure} ({len(replay)}B replayed)", flush=True)
                if replay:
                    lure.sendall(replay)
                conn.settimeout(None)
                splice(conn, lure)
                return
            except Exception:
                pass
        time.sleep(0.2 + int.from_bytes(os.urandom(1), "big") / 1000.0)
        print(f"[~] probe {addr[0]}:{addr[1]} dropped", flush=True)
        try:
            conn.close()
        except Exception:
            pass

    def udp_loop(self):
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.bind(parse_addr(self.udp_listen))
        flows = {}
        lock = threading.Lock()

        def reply_loop(key, up, cli):
            while True:
                try:
                    data, _ = up.recvfrom(65535)
                except Exception:
                    break
                try:
                    s.sendto(seal(self.psk, b"JSLU" + struct.pack("!I", key) + struct.pack("!Q", 0) + data,
                                  INFO_UDP), cli)
                except Exception:
                    break
            with lock:
                flows.pop((key, cli), None)
            try:
                up.close()
            except Exception:
                pass

        while True:
            data, cli = s.recvfrom(65535)
            try:
                pl = unseal(self.psk, data, INFO_UDP)
            except Exception:
                continue
            if len(pl) < 16 or pl[:4] != b"JSLU":
                continue
            flow = struct.unpack("!I", pl[4:8])[0]
            payload = pl[16:]
            key = (flow, cli)
            with lock:
                st = flows.get(key)
                if st is None:
                    up = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                    up.connect(self.udp_upstream)
                    flows[key] = up
                    threading.Thread(target=reply_loop, args=(flow, up, cli), daemon=True).start()
                else:
                    up = st
            try:
                up.send(payload)
            except Exception:
                pass

    def run(self):
        self.udp_listen = self.args_udp_listen
        threading.Thread(target=self.udp_loop, daemon=True).start()
        srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        srv.bind(parse_addr(self.args_listen))
        srv.listen(128)
        print(f"[*] JSL server on {self.args_listen}  tcp->{self.upstream}  udp->{self.udp_upstream}", flush=True)
        while True:
            conn, addr = srv.accept()
            threading.Thread(target=self.handle, args=(conn, addr), daemon=True).start()


# ---------------------------------------------------------------- client
class Client:
    def __init__(self, args):
        self.psk = bytes.fromhex(args.psk)
        self.server = parse_addr(args.server)
        self.pad_max = args.pad_max
        self.flows = {}
        self.flow_lock = threading.Lock()
        self.udp_target = None

    def handle(self, conn: socket.socket, addr):
        try:
            up = socket.create_connection(self.server, timeout=10)
            cnonce = os.urandom(12)
            write_record(up, build_hello(self.psk, cnonce, 0))
            typ, snonce, _ = parse_hs(self.psk, read_record(up))
            if typ != HS_ACK:
                raise ValueError("bad ack")
            sess = Session(up, self.psk, cnonce, snonce, is_client=True, pad_max=self.pad_max)
            print(f"[+] local {addr[0]}:{addr[1]} -> {self.server}", flush=True)
            threading.Thread(target=pump_raw_to_frames, args=(conn, sess), daemon=True).start()
            pump_frames_to_raw(sess, conn)
            conn.close()
            up.close()
        except Exception as e:
            print(f"[!] {addr} {e}", flush=True)
            try:
                conn.close()
            except Exception:
                pass

    def udp_loop(self):
        local = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        local.bind(parse_addr(self.udp_listen))
        srv = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        srv.connect(self.server)
        next_flow = [1]

        def reply_loop():
            while True:
                try:
                    data, _ = srv.recvfrom(65535)
                except Exception:
                    break
                try:
                    pl = unseal(self.psk, data, INFO_UDP)
                    flow = struct.unpack("!I", pl[4:8])[0]
                    with self.flow_lock:
                        dst = self.flows.get(flow)
                    if dst:
                        local.sendto(pl[16:], dst)
                except Exception:
                    continue

        threading.Thread(target=reply_loop, daemon=True).start()

        while True:
            data, src = local.recvfrom(65535)
            flow = self.udp_target.get(src)
            if flow is None:
                flow = next_flow[0]
                next_flow[0] += 1
                self.udp_target[src] = flow
                with self.flow_lock:
                    self.flows[flow] = src
            pkt = b"JSLU" + struct.pack("!I", flow) + struct.pack("!Q", 0) + data
            try:
                srv.send(seal(self.psk, pkt, INFO_UDP))
            except Exception:
                pass

    def run(self):
        self.udp_listen = self.args_udp_listen
        self.udp_target = {}
        threading.Thread(target=self.udp_loop, daemon=True).start()
        srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        srv.bind(parse_addr(self.args_listen))
        srv.listen(128)
        print(f"[*] JSL client on {self.args_listen} -> {self.server}", flush=True)
        while True:
            conn, addr = srv.accept()
            threading.Thread(target=self.handle, args=(conn, addr), daemon=True).start()


# ---------------------------------------------------------------- helpers
def parse_addr(s: str):
    host, _, port = s.rpartition(":")
    return (host or "0.0.0.0", int(port))


def main():
    ap = argparse.ArgumentParser(description="JSL v1 reference")
    sub = ap.add_subparsers(dest="mode", required=True)

    s = sub.add_parser("server")
    s.add_argument("--listen", default="0.0.0.0:5616")
    s.add_argument("--upstream", default="127.0.0.1:5617")
    s.add_argument("--udp-upstream", default="127.0.0.1:5620")
    s.add_argument("--lure", default="", help="未识别流量转发到的诱饵站点 host:port")
    s.add_argument("--pad-max", type=int, default=0)
    s.add_argument("--psk", required=True)

    c = sub.add_parser("client")
    c.add_argument("--listen", default="127.0.0.1:15616")
    c.add_argument("--udp-listen", default="127.0.0.1:15617")
    c.add_argument("--server", default="103.236.96.124:39520")
    c.add_argument("--pad-max", type=int, default=0)
    c.add_argument("--psk", required=True)

    sub.add_parser("genpsk")

    args = ap.parse_args()
    if args.mode == "genpsk":
        print(os.urandom(32).hex())
        return

    if args.mode == "server":
        srv = Server(args)
        srv.args_listen = args.listen
        srv.args_udp_listen = args.listen          # 同端口同时收 TCP / UDP
        srv.run()
    else:
        cli = Client(args)
        cli.args_listen = args.listen
        cli.args_udp_listen = args.udp_listen
        cli.run()


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        print("\nbye")
