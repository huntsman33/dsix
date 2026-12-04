#!/usr/bin/env python3
"""Types keys into the CLI on a pseudo-terminal, the way the DSi's terminal sends them, and prints what the screen got.
Usage: pty_keys.py COLUMNS CHUNK [CHUNK...] -- PROGRAM [ARGS]  (each CHUNK is a Python string literal, sent 0.3 s apart)"""
import ast, fcntl, os, pty, select, struct, sys, termios, time
i = sys.argv.index('--')
cols, chunks, argv = int(sys.argv[1]), [ast.literal_eval(a) for a in sys.argv[2:i]], sys.argv[i + 1:]
pid, fd = pty.fork()
if pid == 0:
    os.execvp(argv[0], argv)
fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack('HHHH', 24, cols, 0, 0))
out = b''
def drain(t):
    global out
    end = time.time() + t
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.05)
        if r:
            try:
                d = os.read(fd, 4096)
            except OSError:
                return
            if not d:
                return
            out += d
drain(1.0)
for c in chunks:
    os.write(fd, c.encode('latin-1'))
    drain(0.3)
drain(1.0)
try:
    os.kill(pid, 9)
except ProcessLookupError:
    pass
sys.stdout.write(out.decode('latin-1'))
