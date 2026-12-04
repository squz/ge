#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""Throttling TCP relay for stream performance checks (🎯T220).

Sits between a stream player and spyder's relay and slows the downstream
(relay → player) direction: a bandwidth cap (token bucket) and/or a fixed
added one-way delay. Upstream (player → relay) passes straight through. The
bounded per-connection queue pushes back on the relay, as a slow real link
would. No root, no pfctl/dummynet.

    stream-throttle.py --listen 127.0.0.1:3240 --target 127.0.0.1:3232 \
        --kbps 4000 --delay-ms 0

Point the player at the listen address (desktop: bin/player --host/--port;
Android over USB: adb reverse tcp:3240 tcp:3240 and stream_addr=127.0.0.1:3240).
"""

import argparse
import asyncio
import sys

CHUNK = 16384
QUEUE_CHUNKS = 32  # ~512 KB in flight inside the relay before it pushes back


def hostport(s):
    host, _, port = s.rpartition(":")
    return host or "127.0.0.1", int(port)


async def pipe_up(reader, writer):
    try:
        while data := await reader.read(CHUNK):
            writer.write(data)
            await writer.drain()
    except (ConnectionError, asyncio.CancelledError):
        pass
    finally:
        writer.close()


async def pipe_down(reader, writer, bits_per_sec, delay_s, stats):
    loop = asyncio.get_running_loop()
    q = asyncio.Queue(maxsize=QUEUE_CHUNKS)

    async def rx():
        try:
            while data := await reader.read(CHUNK):
                await q.put((loop.time() + delay_s, data))
        except (ConnectionError, asyncio.CancelledError):
            pass
        await q.put(None)

    async def tx():
        next_free = loop.time()
        try:
            while (item := await q.get()) is not None:
                due, data = item
                now = loop.time()
                if due > now:
                    await asyncio.sleep(due - now)
                if bits_per_sec > 0:
                    start = max(next_free, loop.time())
                    next_free = start + len(data) * 8 / bits_per_sec
                    wait = start - loop.time()
                    if wait > 0:
                        await asyncio.sleep(wait)
                writer.write(data)
                await writer.drain()
                stats["down"] += len(data)
        except (ConnectionError, asyncio.CancelledError):
            pass
        finally:
            writer.close()

    await asyncio.gather(rx(), tx())


async def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--listen", required=True, help="host:port to accept players on")
    ap.add_argument("--target", required=True, help="host:port of spyder's relay")
    ap.add_argument("--kbps", type=float, default=0, help="downstream cap, kbit/s (0 = none)")
    ap.add_argument("--delay-ms", type=float, default=0, help="added downstream delay")
    args = ap.parse_args()
    th, tp = hostport(args.target)
    stats = {"down": 0}

    async def handle(cr, cw):
        try:
            sr, sw = await asyncio.open_connection(th, tp)
        except OSError as e:
            print(f"stream-throttle: connect {args.target} failed: {e}", flush=True)
            cw.close()
            return
        print(f"stream-throttle: connection from {cw.get_extra_info('peername')}", flush=True)
        await asyncio.gather(
            pipe_up(cr, sw),
            pipe_down(sr, cw, args.kbps * 1000, args.delay_ms / 1000, stats),
        )

    lh, lp = hostport(args.listen)
    server = await asyncio.start_server(handle, lh, lp)
    print(f"stream-throttle: {args.listen} -> {args.target} "
          f"cap={args.kbps or 'none'} kbit/s delay={args.delay_ms} ms", flush=True)

    async def report():
        last = 0
        while True:
            await asyncio.sleep(5)
            d = stats["down"] - last
            last = stats["down"]
            print(f"stream-throttle: downstream {d * 8 / 5 / 1000:.0f} kbit/s", flush=True)

    async with server:
        await asyncio.gather(server.serve_forever(), report())


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        sys.exit(0)
