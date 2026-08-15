#!/usr/bin/env python3
"""Resolve and execute a SEGGER command-line tool."""

import argparse
import json
import os
import pathlib
import sys

from devtools import find_jlink_executable

# Single-server discipline for `gdbserver` (docs/DEBUG_TOOLING.md: the probe
# is single-writer — `pkill -f JLinkGDBServer` before a new client). The lock
# holds the running server's PID + port so a second invocation refuses to
# start a competing server, and a stale lock (dead PID) steps the port up.
GDB_LOCK_PATH = "/tmp/kin-gdbserver.lock"
GDB_DEFAULT_PORT = 2331


def pid_alive(pid):
    """True when a process with this PID exists (signal-0 probe)."""
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    except OSError:
        return False
    return True


def read_gdb_lock(path=GDB_LOCK_PATH):
    """Return (pid, port) from the lockfile, or None when absent/corrupt."""
    try:
        data = json.loads(pathlib.Path(path).read_text())
        return (int(data["pid"]), int(data["port"]))
    except Exception:
        return None


def write_gdb_lock(pid, port, path=GDB_LOCK_PATH):
    pathlib.Path(path).write_text(json.dumps({"pid": pid, "port": port}))


def extract_port(arguments):
    """The -port value in the tool's arguments (either spelling), or None."""
    for i, arg in enumerate(arguments):
        if arg == "-port" and i + 1 < len(arguments):
            try:
                return int(arguments[i + 1])
            except ValueError:
                return None
        if arg.startswith("-port") and arg[5:].isdigit():
            return int(arg[5:])
    return None


def set_port(arguments, port):
    """Replace the existing -port argument, or append one; returns a new list."""
    out = []
    replaced = False
    i = 0
    while i < len(arguments):
        arg = arguments[i]
        if arg == "-port" and i + 1 < len(arguments):
            out.extend(["-port", str(port)])
            replaced = True
            i += 2
            continue
        if arg.startswith("-port") and arg[5:].isdigit():
            out.append(f"-port{port}")
            replaced = True
            i += 1
            continue
        out.append(arg)
        i += 1
    if not replaced:
        out.extend(["-port", str(port)])
    return out


def choose_gdb_port(lock, explicit_port, alive=pid_alive):
    """Decide the port for a new gdbserver invocation (pure, testable).

    lock: (pid, port) from the lockfile, or None.
    explicit_port: the user's -port, or None for the 2331 default.
    alive: injectable PID-liveness predicate.

    Returns (port, message, exit_code); message is set only when a live
    server already owns the lock — the second client must not start a second
    server (single-writer probe), it reuses the running server's port after
    pkill'ing it. A stale lock (dead PID) auto-increments past the dead
    server's port so a lingering socket or reused PID cannot collide.
    """
    base = explicit_port if explicit_port is not None else GDB_DEFAULT_PORT
    if lock is None:
        return base, None, None
    pid, port = lock
    if alive(pid):
        message = (
            f"J-Link GDB server already running on port {port} (pid {pid}); "
            f"pkill -f JLinkGDBServer to force a restart"
        )
        return port, message, 1
    if port == base:
        return base + 1, None, None
    return base, None, None


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("tool", choices=("commander", "swo", "gdbserver"))
    parser.add_argument("arguments", nargs=argparse.REMAINDER)
    args = parser.parse_args()

    command_arguments = args.arguments
    if command_arguments and command_arguments[0] == "--":
        command_arguments = command_arguments[1:]

    if args.tool == "gdbserver":
        lock = read_gdb_lock()
        port, message, exit_code = choose_gdb_port(lock, extract_port(command_arguments))
        if message is not None:
            print(f"run_jlink gdbserver: {message}", file=sys.stderr)
            raise SystemExit(exit_code)
        command_arguments = set_port(command_arguments, port)
        # The lock's PID stays valid across execv (the image is replaced, the
        # PID is not); the next invocation sees this server as live, or as a
        # stale lock once it dies and auto-increments past its port.
        write_gdb_lock(os.getpid(), port)

    executable = find_jlink_executable(args.tool)
    os.execv(executable, [str(executable), *command_arguments])


if __name__ == "__main__":
    main()
