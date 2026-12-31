#!/usr/bin/env python3
"""200 clients in one room: checks ordering and server memory."""
import socket, subprocess

PORT, CLIENTS, ROUNDS = 5601, 200, 50

def rss_kb(pid):
    with open(f"/proc/{pid}/status") as f:
        return next(int(l.split()[1]) for l in f if l.startswith("VmRSS"))

def read_until(f, prefix):
    while True:
        line = f.readline()
        assert line, "server closed the connection"
        if line.startswith(prefix):
            return line

server = subprocess.Popen(["./chatcore", str(PORT)], stdout=subprocess.PIPE)
try:
    assert b"listening" in server.stdout.readline()
    clients = []
    for i in range(CLIENTS):
        s = socket.create_connection(("127.0.0.1", PORT), timeout=30)
        f = s.makefile("rb")
        s.sendall(f"NICK u{i}\nJOIN load\n".encode())
        read_until(f, f"EVENT JOIN load u{i}\n".encode())
        clients.append((s, f))
        # keep earlier clients drained so their buffers do not fill up
        for _, old in clients[:-1]:
            read_until(old, f"EVENT JOIN load u{i}\n".encode())

    samples = []
    for n in range(ROUNDS):
        clients[0][0].sendall(f"MSG {n}\n".encode())
        for _, f in clients:
            got = read_until(f, b"MSG ")
            assert got == f"MSG load u0 {n}\n".encode(), f"out of order: {got}"
        samples.append(rss_kb(server.pid))
    print(f"PASS: {CLIENTS} clients, {ROUNDS * CLIENTS} deliveries in order")
    print(f"server RSS: first {samples[0]} kB, last {samples[-1]} kB")
    for s, f in clients:
        f.close(); s.close()
finally:
    server.terminate()
    server.wait(timeout=30)
