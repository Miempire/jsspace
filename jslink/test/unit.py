import os
import socket
import struct
import sys
import threading
import time
import traceback

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "ref"))
import jsl_ref as J

psk = bytes.fromhex("00" * 32)

print("== handshake plain ==")
try:
    cnonce = os.urandom(12)
    pkt = J.build_hello(psk, cnonce, 0)
    print("  hello len", len(pkt))
    typ, nonce, ts = J.parse_hs(psk, pkt)
    print("  parsed:", hex(typ), nonce == cnonce, ts)
except Exception:
    traceback.print_exc()

print("== ack plain ==")
try:
    snonce = os.urandom(12)
    a = J.build_ack(psk, snonce, 0)
    typ, nonce, ts = J.parse_hs(psk, a)
    print("  parsed:", hex(typ), nonce == snonce)
except Exception:
    traceback.print_exc()

print("== session loopback ==")
try:
    a_sock, b_sock = socket.socketpair()
    cnonce = os.urandom(12)
    snonce = os.urandom(12)
    c = J.Session(a_sock, psk, cnonce, snonce, is_client=True)
    s = J.Session(b_sock, psk, cnonce, snonce, is_client=False)
    c.send_frame(J.T_DATA, b"hello-world")
    typ, payload = s.recv_frame()
    print("  server got:", hex(typ), payload)
    s.send_frame(J.T_DATA, b"reply")
    typ, payload = c.recv_frame()
    print("  client got:", hex(typ), payload)
except Exception:
    traceback.print_exc()

print("== record framing over real TCP ==")
try:
    srv = socket.socket()
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", 0))
    srv.listen(1)
    port = srv.getsockname()[1]
    out = {}

    def server():
        conn, _ = srv.accept()
        try:
            first = J.read_record(conn)
            typ, cn, ts = J.parse_hs(psk, first)
            sn = os.urandom(12)
            J.write_record(conn, J.build_ack(psk, sn, 0))
            sess = J.Session(conn, psk, cn, sn, is_client=False)
            t, p = sess.recv_frame()
            out["got"] = (t, p)
            sess.send_frame(J.T_DATA, b"OK")
        except Exception:
            out["err"] = traceback.format_exc()

    th = threading.Thread(target=server)
    th.start()
    cli = socket.create_connection(("127.0.0.1", port))
    cn = os.urandom(12)
    J.write_record(cli, J.build_hello(psk, cn, 0))
    typ, sn, ts = J.parse_hs(psk, J.read_record(cli))
    sess = J.Session(cli, psk, cn, sn, is_client=True)
    sess.send_frame(J.T_DATA, b"ping")
    t, p = sess.recv_frame()
    th.join(3)
    print("  client got:", hex(t), p, "server side:", out.get("got"), out.get("err", ""))
except Exception:
    traceback.print_exc()
