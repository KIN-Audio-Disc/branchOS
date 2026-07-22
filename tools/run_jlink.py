#!/usr/bin/env python3
"""Resolve and execute a SEGGER command-line tool."""

import argparse
import os

from devtools import find_jlink_executable


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("tool", choices=("commander", "swo", "gdbserver"))
    parser.add_argument("arguments", nargs=argparse.REMAINDER)
    args = parser.parse_args()

    command_arguments = args.arguments
    if command_arguments and command_arguments[0] == "--":
        command_arguments = command_arguments[1:]
    executable = find_jlink_executable(args.tool)
    os.execv(executable, [str(executable), *command_arguments])


if __name__ == "__main__":
    main()
