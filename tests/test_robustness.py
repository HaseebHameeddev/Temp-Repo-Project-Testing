#!/usr/bin/env python3
"""Feeds bad input to the server, then checks it survives and exits cleanly."""
import os, signal, socket, struct, subprocess, sys, time

PORT = 5600
cmd = ["./chatcore", str(PORT)]
if os.getenv("VALGRIND"):
    cmd = ["valgrind", "--leak-check=full", "--show-leak-kinds=all",
           "--errors-for-leak-kinds=all", "--track-fds=yes",
           "--error-exitcode=99"] + cmd

class Client:
    def __init__(self):
        self.s = socket.create_connection(("127.0.0.1", PORT), timeout=10)
        self.f = self.s.makefile("rb")
    def send(self, data):
        self.s.sendall(data)
    def expect(self, want):
        got = self.f.readline().decode(errors="replace").rstrip("\n")
        assert got == want, f"expected {want!r}, got {got!r}"
    def close(self):
        self.f.close()
        self.s.close()

def run():
    a, b = Client(), Client()
    for data, reply in [
        (b"\n", "ERR empty command"),
        (b"MSG hi\n", "ERR set NICK first"),
        (b"NICK\n", "ERR invalid nick"),
        (b"NICK " + b"x" * 21 + b"\n", "ERR invalid nick"),
        (b"A" * 5000 + b"\n", "ERR invalid or too long line"),
        (b"\x00\x01\x02\n", "ERR invalid or too long line"),
        (b"NICK ali\r\n", "OK nick ali"),
        (b"HELLO\n", "ERR unknown command"),
        (b"MSG hi\n", "ERR not in a room"),
        (b"JOIN ../x\n", "ERR invalid room"),
        (b"DM\n", "ERR usage: DM nick text"),
        (b"DM ghost hi\n", "ERR no such user"),
        (b"JOIN os\n", "EVENT JOIN os ali"),
        (b"MSG \n", "ERR empty message"),
    ]:
        a.send(data)
        a.expect(reply)

    b.send(b"NICK ali\n");  b.expect("ERR nick in use")
    b.send(b"NICK sara\n"); b.expect("OK nick sara")
    b.send(b"JOIN os\n");   b.expect("EVENT JOIN os sara")
    a.expect("EVENT JOIN os sara")
    b.send(b"MS"); time.sleep(0.1); b.send(b"G split packet\n")
    a.expect("MSG os sara split packet")
    b.expect("MSG os sara split packet")

    # abrupt disconnect (TCP reset) with half a command pending
    b.send(b"MSG half")
    b.s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
    b.close()
    a.expect("EVENT LEAVE os sara")

    for _ in range(100):               # connect and leave immediately
        Client().close()
    a.send(b"WHO\n"); a.expect("USER ali"); a.expect("OK end")
    # "a" stays connected so that shutdown with a live client is tested too
    return a

for bad in ["abc", "0", "70000", ""]:
    r = subprocess.run(["./chatcore", bad], capture_output=True, timeout=10)
    assert r.returncode == 1, f"bad port {bad!r} accepted"

server = subprocess.Popen(cmd, stdout=subprocess.PIPE)
try:
    assert b"listening" in server.stdout.readline(), "server did not start"
    client = run()
    second = subprocess.run(["./chatcore", str(PORT)], capture_output=True, timeout=10)
    assert second.returncode == 1, "port already in use was not reported"
    server.send_signal(signal.SIGTERM)
    code = server.wait(timeout=30)
    client.close()
    assert code == 0, f"server exit code {code}"
    print("PASS: all robustness checks")
finally:
    if server.poll() is None:
        server.kill()
        server.wait()
