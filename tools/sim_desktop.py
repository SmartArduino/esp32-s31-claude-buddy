#!/usr/bin/env python3
"""Desktop-side simulator for S31 Buddy.

Plays the role of the Claude desktop app's Hardware Buddy bridge over BLE, so the
board can be tested (or filmed) without a real Claude Code session:

  idle -> working -> permission prompt (wait for a tap on the board)
       -> working -> second prompt with a Chinese hint -> idle

Requires:  pip install bleak
Usage:     python tools/sim_desktop.py            # scan for "Claude*" and run once
           python tools/sim_desktop.py --loop     # repeat the scenario (demo video)
           python tools/sim_desktop.py --address AA:BB:CC:DD:EE:FF

The firmware requires an encrypted link by default. On Windows, pair the board
first in Settings > Bluetooth & devices > Add device, typing the code shown on the
LCD; bleak then reuses that bond. Or build with
CONFIG_BUDDY_BLE_REQUIRE_ENCRYPTION=n for bench tests.
"""
import argparse
import asyncio
import json
import time

from bleak import BleakClient, BleakScanner

NUS_RX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"  # desktop -> device (write)
NUS_TX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"  # device -> desktop (notify)


class Link:
    def __init__(self, client: BleakClient):
        self.client = client
        self.buf = b""
        self.inbox: asyncio.Queue = asyncio.Queue()

    def on_notify(self, _handle, data: bytearray):
        self.buf += bytes(data)
        while b"\n" in self.buf:
            line, self.buf = self.buf.split(b"\n", 1)
            if not line.strip():
                continue
            try:
                msg = json.loads(line)
            except json.JSONDecodeError:
                print("  <- (bad json)", line[:80])
                continue
            print("  <-", json.dumps(msg, ensure_ascii=False))
            self.inbox.put_nowait(msg)

    async def send(self, obj):
        data = (json.dumps(obj, ensure_ascii=False, separators=(",", ":")) + "\n").encode()
        chunk = max(20, self.client.mtu_size - 3)
        for i in range(0, len(data), chunk):
            await self.client.write_gatt_char(NUS_RX, data[i:i + chunk], response=True)
        shown = obj if len(data) < 160 else {k: obj[k] for k in list(obj)[:4]}
        print("  ->", json.dumps(shown, ensure_ascii=False))

    async def wait_for(self, predicate, timeout):
        deadline = time.monotonic() + timeout
        while True:
            left = deadline - time.monotonic()
            if left <= 0:
                return None
            try:
                msg = await asyncio.wait_for(self.inbox.get(), left)
            except asyncio.TimeoutError:
                return None
            if predicate(msg):
                return msg


def clock(offset_min=0):
    return time.strftime("%H:%M", time.localtime(time.time() - offset_min * 60))


def snapshot(total, running, waiting, msg, entries, tokens, prompt=None):
    snap = {
        "total": total,
        "running": running,
        "waiting": waiting,
        "msg": msg,
        "entries": entries,
        "tokens": tokens,
        "tokens_today": tokens // 3,
    }
    if prompt:
        snap["prompt"] = prompt
    return snap


async def heartbeat(link: Link, snap, seconds, every=2.0):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        await link.send(snap)
        await asyncio.sleep(min(every, max(0.0, end - time.monotonic())))


async def ask(link: Link, snap, timeout=90):
    """Keep re-sending a snapshot with a prompt until the device decides."""
    prompt_id = snap["prompt"]["id"]
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        await link.send(snap)
        msg = await link.wait_for(
            lambda m: m.get("cmd") == "permission" and m.get("id") == prompt_id, 3.0)
        if msg:
            print(f"  ** device decided: {msg.get('decision')}")
            return msg.get("decision")
    print("  ** no decision (timeout)")
    return None


async def scenario(link: Link):
    tokens = 182_000
    await link.send({"time": [int(time.time()), time.localtime().tm_gmtoff]})
    await link.send({"cmd": "owner", "name": "Maker"})
    await link.send({"cmd": "status"})
    await link.wait_for(lambda m: m.get("ack") == "status", 3)

    await heartbeat(link, snapshot(2, 0, 0, "2 sessions idle",
                                   [f"{clock(3)} tests passed", f"{clock(5)} reading README.md"], tokens), 5)

    work = [f"{clock()} editing src/ui.c", f"{clock(1)} yarn test", f"{clock(3)} tests passed"]
    await heartbeat(link, snapshot(2, 1, 0, "working: refactor UI", work, tokens), 6)
    await link.send({"evt": "turn", "role": "assistant",
                     "content": [{"type": "text", "text": "Refactored the status card. Pushing the branch next."}]})

    for i in range(3):
        tokens += 900
        await heartbeat(link, snapshot(2, 1, 0, "working: refactor UI", work, tokens), 2)

    decision = await ask(link, snapshot(
        2, 0, 1, "approve: Bash", [f"{clock()} git push", *work], tokens,
        prompt={"id": f"req_{int(time.time())}", "tool": "Bash",
                "hint": "git push origin feature/s31-buddy"}))

    after = "push done" if decision == "once" else "push skipped"
    await heartbeat(link, snapshot(2, 1, 0, after, [f"{clock()} {after}", *work], tokens + 400), 6)

    decision = await ask(link, snapshot(
        2, 0, 1, "approve: Bash", [f"{clock()} 清理构建目录", *work], tokens + 800,
        prompt={"id": f"req_{int(time.time())}_2", "tool": "Bash",
                "hint": "rm -rf ./build  # 删除临时构建目录"}))

    await heartbeat(link, snapshot(2, 0, 0, "all done", [f"{clock()} all done", *work], tokens + 1200), 6)
    await heartbeat(link, snapshot(0, 0, 0, "", [], tokens + 1200), 4)


async def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--address", help="BLE address; default: first device named Claude*")
    ap.add_argument("--loop", action="store_true", help="repeat the scenario")
    args = ap.parse_args()

    address = args.address
    if not address:
        print("scanning for Claude* ...")
        dev = await BleakScanner.find_device_by_filter(
            lambda d, ad: (d.name or ad.local_name or "").startswith("Claude"), timeout=15)
        if not dev:
            raise SystemExit("no device advertising a name starting with 'Claude'")
        address = dev.address
        print(f"found {dev.name} at {address}")

    async with BleakClient(address) as client:
        link = Link(client)
        await client.start_notify(NUS_TX, link.on_notify)
        print(f"connected, MTU {client.mtu_size}")
        while True:
            await scenario(link)
            if not args.loop:
                break


if __name__ == "__main__":
    asyncio.run(main())
