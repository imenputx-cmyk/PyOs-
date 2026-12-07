#!/usr/bin/env python3
"""ag-test icin yanki (echo) sunucusu: TCP 7777 ve UDP 7778, gelen her seyi geri gonderir.
QEMU'nun "user" aginda PyOs 10.0.2.2'ye baglaninca bilgisayarin 127.0.0.1'ine gelir."""
import socket, sys, threading, time

def tcp():
    s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(('127.0.0.1', 7777)); s.listen()
    while True:
        c, _ = s.accept()
        def serve(c=c):
            with c:
                while (d := c.recv(65536)): c.sendall(d)
        threading.Thread(target=serve, daemon=True).start()

def udp():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind(('127.0.0.1', 7778))
    while True:
        d, a = s.recvfrom(65536); s.sendto(d, a)

threading.Thread(target=tcp, daemon=True).start()
threading.Thread(target=udp, daemon=True).start()
time.sleep(float(sys.argv[1]) if len(sys.argv) > 1 else 3600)
