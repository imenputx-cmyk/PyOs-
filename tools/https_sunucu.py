#!/usr/bin/env python3
"""https_sunucu.py - indir'in HTTPS testi icin yerel HTTPS sunucusu.

Kullanim: https_sunucu.py klasor sertifika_zinciri.pem anahtar.pem port"""
import http.server, ssl, sys, functools
d, cert, key, port = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4])
h = functools.partial(http.server.SimpleHTTPRequestHandler, directory=d)
srv = http.server.ThreadingHTTPServer(('127.0.0.1', port), h)
ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain(cert, key)
srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
srv.serve_forever()
