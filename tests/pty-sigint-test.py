#!/usr/bin/env python3

import os
import pty
import select
import signal
import sys
import time


def read_until(master, chunks, timeout):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        readable, _, _ = select.select([master], [], [], 0.05)
        if not readable:
            continue
        try:
            data = os.read(master, 65536)
        except OSError:
            return False
        if not data:
            return False
        chunks.append(data)
        return True
    return False


def main():
    if len(sys.argv) < 2:
        raise SystemExit("usage: pty-sigint-test.py COMMAND [ARG...]")

    master, slave = pty.openpty()
    pid = os.fork()
    if pid == 0:
        os.close(master)
        os.setsid()
        os.dup2(slave, 1)
        os.dup2(slave, 2)
        os.close(slave)
        try:
            os.execvp(sys.argv[1], sys.argv[1:])
        except OSError as error:
            print(error, file=sys.stderr)
            os._exit(127)

    os.close(slave)
    chunks = []
    if not read_until(master, chunks, 10):
        os.kill(pid, signal.SIGKILL)
        os.waitpid(pid, 0)
        raise SystemExit("jq produced no output before the timeout")

    os.kill(pid, signal.SIGINT)
    while read_until(master, chunks, 0.2):
        pass
    _, status = os.waitpid(pid, 0)
    output = b"".join(chunks)

    if not output.endswith(b"\x1b[0m"):
        print(f"missing color reset; output tail: {output[-32:]!r}", file=sys.stderr)
        return 1
    if not os.WIFSIGNALED(status) or os.WTERMSIG(status) != signal.SIGINT:
        print(f"unexpected child status: {status}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
