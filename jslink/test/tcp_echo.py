import socket
import sys
import threading

port = int(sys.argv[1])
s = socket.socket()
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(("127.0.0.1", port))
s.listen(16)
print(f"tcp echo on {port}", flush=True)


def handle(c):
    try:
        while True:
            d = c.recv(65535)
            if not d:
                break
            c.sendall(b"TCPECHO:" + d)
    except Exception:
        pass
    finally:
        try:
            c.close()
        except Exception:
            pass


while True:
    c, _ = s.accept()
    threading.Thread(target=handle, args=(c,), daemon=True).start()
