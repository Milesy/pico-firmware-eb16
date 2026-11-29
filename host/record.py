#!/usr/bin/env python3
"""Records from the EB16 bus recorder into a file.

Start this before switching the sampler on. Stop it with Ctrl-C, or give a
duration. Needs pyserial (see requirements.txt).

Exit status: 0 the recording is complete; 1 it is incomplete; 2 nothing could
be recorded.
"""
import argparse
import os
import signal
import sys
import time

from recording import HEADER, Recording

RASPBERRY_PI_USB_ID = 0x2E8A
ANSWER_S = 3.0    # for the recorder to answer a command
SILENCE_S = 5.0   # it sends a status each second while recording
END_S = 60.0      # for what is queued, and the final summary, after "stop"


class CannotRecord(Exception):
    pass


class Lines:
    """Splits what arrives on a port into lines."""

    def __init__(self, port):
        self.port = port
        self.buffer = b""

    def read(self):
        """The complete lines that have arrived; waits only briefly."""
        self.buffer += self.port.read(65536)
        *lines, self.buffer = self.buffer.split(b"\n")
        return [raw.decode("ascii", errors="replace").rstrip("\r")
                for raw in lines]


def start_recorder(port, lines, clock):
    """Sends "start". Returns the lines from the header on."""
    for attempt in (1, 2):
        port.write(b"\nstart\n")
        deadline = clock() + ANSWER_S
        while clock() < deadline:
            got = lines.read()
            for index, line in enumerate(got):
                if line.startswith(HEADER):
                    return got[index:]
                if line == "# refused: already recording" and attempt == 1:
                    # Left running by an earlier session: stop it first.
                    port.write(b"stop\n")
                    wait_for(lines, "# end ", clock, END_S)
                    break
            else:
                continue
            break
        else:
            break
    raise CannotRecord("no recorder answered; is the recorder firmware on the "
                       "Pico, and is this the right port?")


def wait_for(lines, start, clock, seconds):
    deadline = clock() + seconds
    while clock() < deadline:
        if any(line.startswith(start) for line in lines.read()):
            return
    raise CannotRecord(f"the recorder did not send '{start.strip()}'")


def record(port, path, duration=None, stop_requested=lambda: False,
           say=print, clock=time.monotonic):
    """Makes one recording from `port` into the new file `path`.

    `port` has read(size), returning what has arrived (possibly nothing) after
    at most a short wait, and write(data). Returns the exit status.
    """
    if os.path.lexists(path):
        raise CannotRecord(f"{path} already exists; it has been left as it is")

    lines = Lines(port)
    try:
        pending = start_recorder(port, lines, clock)
    except OSError as error:
        raise CannotRecord(f"cannot talk to the recorder: {error}") from error

    recording = Recording()
    try:
        # "x": never over an existing file.
        out = open(path, "x", encoding="ascii", errors="replace", newline="\n")
    except OSError as error:
        port.write(b"stop\n")
        raise CannotRecord(f"cannot create {path}: {error}") from error

    with out:
        armed = refused = False
        armed_at = last_heard = clock()
        stop_sent_at = None
        problem = None
        try:
            while True:
                for line in pending:
                    out.write(line + "\n")
                    recording.add(line)
                    if line == "# armed":
                        armed = True
                        armed_at = clock()
                        say("Armed: switch the sampler on now. "
                            + (f"Recording for {duration:g} s."
                               if duration else "Press Ctrl-C to stop."))
                    elif line.startswith("# refused: ") and not armed:
                        refused = True
                        problem = line[len("# refused: "):]
                    elif line.startswith("# event "):
                        say(line[2:])
                    elif line.startswith("# pin") and "UNSAFE" in line:
                        say(line[2:])
                # What has arrived is safe even if this program is killed.
                out.flush()
                if recording.summary is not None or refused:
                    break

                now = clock()
                if stop_sent_at is None:
                    if armed and (stop_requested()
                                  or (duration and now - armed_at >= duration)):
                        port.write(b"stop\n")
                        stop_sent_at = now
                        say("Stopping.")
                    elif not armed and now - armed_at > ANSWER_S:
                        problem = "the recorder did not arm"
                        break
                    elif now - last_heard > SILENCE_S:
                        problem = "the recorder stopped sending"
                        break
                elif now - stop_sent_at > END_S:
                    problem = "no final summary after stopping"
                    break

                pending = lines.read()
                if pending:
                    last_heard = clock()
        except OSError as error:
            problem = f"the connection failed: {error}"
        except KeyboardInterrupt:
            problem = "interrupted before the recorder had finished"

        if refused:
            out.write("# host complete=0 reason=refused\n")
            say(f"The recorder refused to record: {problem}. Its report is in "
                f"{path}.")
            return 2

        reasons = recording.incomplete_reasons()
        if problem:
            reasons.insert(0, problem)
        warnings = recording.count_warnings()
        for warning in warnings:
            out.write(f"# host warning: {warning}\n")
        for reason in reasons:
            out.write(f"# host incomplete: {reason}\n")
        out.write(f"# host complete={0 if reasons else 1}\n")

    say(f"Saved {path}")
    for line in recording.counts_report():
        say("  " + line)
    for warning in warnings:
        say("WARNING: " + warning)
    if reasons:
        say("The recording is INCOMPLETE:")
        for reason in reasons:
            say("  " + reason)
        return 1
    say("The recording is complete.")
    return 0


def find_port():
    from serial.tools import list_ports

    found = [p.device for p in list_ports.comports()
             if p.vid == RASPBERRY_PI_USB_ID]
    if len(found) != 1:
        raise CannotRecord(
            "no recorder found on USB" if not found else
            f"several Pico serial ports ({', '.join(found)}): give --port")
    return found[0]


def main(argv=None):
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("output", help="the new file to record into")
    parser.add_argument("--duration", type=float, metavar="SECONDS",
                        help="stop this long after arming (default: Ctrl-C)")
    parser.add_argument("--port", help="the recorder's serial port")
    args = parser.parse_args(argv)

    stop = []

    def request_stop(*_):
        if stop:  # a second time: give up waiting
            raise KeyboardInterrupt
        stop.append(True)

    try:
        if os.path.lexists(args.output):
            raise CannotRecord(
                f"{args.output} already exists; it has been left as it is")
        try:
            import serial
        except ImportError:
            raise CannotRecord(
                "pyserial is not installed: see requirements.txt") from None
        try:
            port = serial.Serial(args.port or find_port(), timeout=0.05,
                                 write_timeout=ANSWER_S)
        except (OSError, serial.SerialException) as error:
            raise CannotRecord(f"cannot open the port: {error}") from error
        signal.signal(signal.SIGINT, request_stop)
        signal.signal(signal.SIGTERM, request_stop)
        with port:
            port.reset_input_buffer()

            class Reader:  # whatever has arrived, without waiting for more
                def read(self, size):
                    return port.read(min(size, port.in_waiting or 1))

                def write(self, data):
                    port.write(data)

            return record(Reader(), args.output, args.duration,
                          lambda: bool(stop))
    except CannotRecord as error:
        print(f"Nothing recorded: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
