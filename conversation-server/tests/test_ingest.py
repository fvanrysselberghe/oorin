import asyncio
import json
import unittest

from websockets.asyncio.client import connect

from server.app import start


ALICE = {"id": "alice", "name": "Alice"}


def balloon(text: str, revision: int, *, final: bool = False) -> dict:
    return {
        "type": "balloon",
        "balloon": {
            "id": "alice-1",
            "speaker": ALICE,
            "timestamp": "2026-12-25T12:00:01.234+00:00",
            "revision": revision,
            "text": text,
            "final": final,
        },
    }


async def send(writer: asyncio.StreamWriter, message: dict) -> None:
    writer.write((json.dumps(message) + "\n").encode())
    await writer.drain()


class IngestTests(unittest.IsolatedAsyncioTestCase):
    async def test_ingest_opens_updates_and_ends_session(self) -> None:
        running = await start(port=0, ingest_port=0, feed=False)
        self.addAsyncCleanup(running.close)
        assert running.ingest_port is not None

        reader, writer = await asyncio.open_connection(
            "127.0.0.1", running.ingest_port
        )
        await send(
            writer,
            {
                "type": "session_start",
                "session_id": "live-test",
                "started_at": "2026-12-25T12:00:00.000+00:00",
            },
        )
        await send(writer, balloon("Hallo", 1))
        await send(writer, balloon("Hallo wereld.", 2))
        await send(writer, balloon("Hallo wereld.", 3, final=True))
        await send(
            writer,
            {
                "type": "session_end",
                "session_id": "live-test",
                "ended_at": "2026-12-25T12:00:10.000+00:00",
            },
        )
        writer.close()
        await writer.wait_closed()
        await asyncio.sleep(0.05)

        self.assertEqual(running.session.id, "live-test")
        self.assertEqual(
            running.session.started_at, "2026-12-25T12:00:00.000+00:00"
        )
        self.assertEqual(running.session.ended_at, "2026-12-25T12:00:10.000+00:00")
        value = running.session.balloons["alice-1"]
        self.assertEqual(value.revision, 3)
        self.assertEqual(value.text, "Hallo wereld.")
        self.assertTrue(value.final)

        async with connect(f"ws://127.0.0.1:{running.port}/ws") as websocket:
            hello = json.loads(await asyncio.wait_for(websocket.recv(), 2))
            self.assertEqual(hello["session"]["id"], "live-test")
            self.assertIsNotNone(hello["session"]["ended_at"])
            self.assertEqual([b["id"] for b in hello["balloons"]], ["alice-1"])
            self.assertTrue(hello["balloons"][0]["final"])
            self.assertEqual(hello["balloons"][0]["revision"], 3)

            message = json.loads(await asyncio.wait_for(websocket.recv(), 2))
            self.assertEqual(message["type"], "session_end")

    async def test_live_viewer_receives_ingest_update(self) -> None:
        running = await start(port=0, ingest_port=0, feed=False)
        self.addAsyncCleanup(running.close)
        assert running.ingest_port is not None

        async with connect(f"ws://127.0.0.1:{running.port}/ws") as websocket:
            hello = json.loads(await asyncio.wait_for(websocket.recv(), 2))
            self.assertEqual(hello["type"], "hello")

            reader, writer = await asyncio.open_connection(
                "127.0.0.1", running.ingest_port
            )
            await send(
                writer,
                {
                    "type": "session_start",
                    "session_id": "live-stream",
                    "started_at": "2026-12-25T12:00:00.000+00:00",
                },
            )
            await send(writer, balloon("Hallo", 1))

            message = json.loads(await asyncio.wait_for(websocket.recv(), 2))
            self.assertEqual(message["type"], "balloon")
            self.assertEqual(message["session_id"], "live-stream")
            self.assertEqual(message["balloon"]["text"], "Hallo")
            self.assertEqual(message["balloon"]["revision"], 1)

            await send(
                writer,
                {
                    "type": "session_end",
                    "session_id": "live-stream",
                    "ended_at": "2026-12-25T12:00:10.000+00:00",
                },
            )
            message = json.loads(await asyncio.wait_for(websocket.recv(), 2))
            self.assertEqual(message["type"], "session_end")

            writer.close()
            await writer.wait_closed()

    async def test_stale_revision_is_ignored(self) -> None:
        running = await start(port=0, ingest_port=0, feed=False)
        self.addAsyncCleanup(running.close)
        assert running.ingest_port is not None

        reader, writer = await asyncio.open_connection(
            "127.0.0.1", running.ingest_port
        )
        await send(writer, balloon("Nieuw.", 5, final=True))
        await send(writer, balloon("Oud.", 2))
        writer.close()
        await writer.wait_closed()
        await asyncio.sleep(0.05)

        value = running.session.balloons["alice-1"]
        self.assertEqual(value.revision, 5)
        self.assertEqual(value.text, "Nieuw.")
        self.assertTrue(value.final)

    async def test_malformed_line_closes_the_ingest_connection(self) -> None:
        running = await start(port=0, ingest_port=0, feed=False)
        self.addAsyncCleanup(running.close)
        assert running.ingest_port is not None

        reader, writer = await asyncio.open_connection(
            "127.0.0.1", running.ingest_port
        )
        writer.write(b"not json\n")
        await writer.drain()
        data = await asyncio.wait_for(reader.read(), 2)
        self.assertEqual(data, b"")
        writer.close()
        await writer.wait_closed()


if __name__ == "__main__":
    unittest.main()
