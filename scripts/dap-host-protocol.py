"""Private Unix-socket MPD protocol used by host test drivers."""
import socket
import time


def until(check, timeout=25):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        value = check()
        if value:
            return value
        time.sleep(0.1)
    raise RuntimeError("No expected result before timeout")


def protocol(endpoint, command):
    with socket.socket(socket.AF_UNIX) as stream:
        stream.settimeout(3)
        stream.connect(str(endpoint))
        with stream.makefile("rb") as lines:
            if not lines.readline().startswith(b"OK MPD "):
                raise RuntimeError("Missing MPD greeting")
            stream.sendall((command + "\n").encode())
            result = []
            for line in lines:
                line = line.decode().rstrip("\n")
                if line == "OK":
                    return result
                if line.startswith("ACK"):
                    raise RuntimeError(line)
                result.append(line)
    raise RuntimeError("MPD disconnected")


