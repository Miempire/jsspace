import socket
import sys

port = int(sys.argv[1])
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("127.0.0.1", port))
print(f"udp echo on {port}", flush=True)
while True:
    data, addr = s.recvfrom(65535)
    s.sendto(b"ECHO:" + data, addr)
