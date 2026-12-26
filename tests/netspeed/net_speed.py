#!/usr/bin/env python3
"""Server of the NetSpeed test: sends UDP packets to the Mac, and prints what it received.

Usage: net_speed.py [SIZE:PACKETS_PER_SECOND ...]
    SIZE is the UDP payload in bytes, header included.

It waits for NetSpeed to say hello, runs each phase for SECONDS, asks for
the counts and prints them.
"""

import os
import socket
import struct
import sys
import time

PORT = 47000
MAGIC = 0x4E53
END, BYE = 0x7FFF, 0x7FFE
SECONDS = float(os.environ.get("SECONDS_PER_PHASE", 3))
SHARE = int(os.environ.get("SHARE", 0))  # 1: the Mac calls WaitNextEvent while it receives
WAIT = float(os.environ.get("WAIT", 600))
DEFAULT = ["200:60", "500:60", "978:60", "978:120", "978:240", "978:480", "1400:60", "2900:60", "5800:60"]


def main():
    # The first phase has nearly no packets: it tells what a free processor counts
    phases = [(64, 2)] + [tuple(int(x) for x in p.split(":")) for p in sys.argv[1:] or DEFAULT]
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("", PORT))  # from the emulator, or from a real Mac
    # The Mac says hello every 2 seconds. An emulator that is still running
    # faster than real time says it more often: wait until it has slowed down.
    s.settimeout(WAIT)
    last = 0
    print(f"waiting for NetSpeed on port {PORT}", flush=True)
    while True:
        try:
            _, mac = s.recvfrom(2000)
        except socket.timeout:
            sys.exit("NetSpeed didn't call. Is the address right? Does the firewall let Python receive?")
        now = time.monotonic()
        if last and now - last > 1.5:
            break
        last = now
    print(f"hello from {mac}", flush=True)

    sent = []
    for i, (size, rate) in enumerate(phases):
        start, n = time.monotonic(), 0
        while n < rate * SECONDS:
            s.sendto(struct.pack(">HHlH", MAGIC, i, n, SHARE).ljust(size, b"x"), mac)
            n += 1
            time.sleep(max(0, start + n / rate - time.monotonic()))
        sent.append((n, time.monotonic() - start))
        time.sleep(0.7)  # let late packets arrive

    s.settimeout(1)
    report = b""
    for _ in range(15):
        s.sendto(struct.pack(">HHlH", MAGIC, END, 0, 0), mac)
        try:
            while not report:
                d, _ = s.recvfrom(4000)
                if len(d) > 100:
                    report = d
        except socket.timeout:
            continue
        break
    s.sendto(struct.pack(">HHlH", MAGIC, BYE, 0, 0), mac)
    if not report:
        sys.exit("no report from the Mac")

    order = "in order" if struct.unpack(">H", report[2:4])[0] == END else "SOME OUT OF ORDER"
    counts = [struct.unpack(">8l", report[8 + 32 * i:40 + 32 * i]) for i in range(len(phases))]
    # What the main loop of the Mac counts per tick
    free = [idle / max(1, last - first) for _, _, first, last, _, _, idle, _ in counts]
    print(f"packets {order}")
    print("  size  asked/s  sent  received   lost  KB/s  longest gap  processor used")
    for (size, rate), (n, took), count, idle in list(zip(phases, sent, counts, free))[1:]:
        got, size_sum, first, last, gap, _, _, error = count
        used = 100 * (1 - idle / free[0]) if free[0] else 0
        print(f"{size:6} {rate:8} {n:5} {got:9} {100 * (n - got) / n:5.1f}% {size_sum * 60 / max(1, last - first) / 1024:5.0f}"
              f" {gap:6} ticks {used:12.0f}%" + (f"  MacTCP error {error}" if error else ""))


if __name__ == "__main__":
    main()
