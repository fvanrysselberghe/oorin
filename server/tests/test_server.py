import asyncio
import json
import unittest

from websockets.asyncio.client import connect

from server.app import start
from server.protocol import Speaker
from server.script import Beat, Utterance

ALICE = Speaker("alice", "Alice")
BOB = Speaker("bob", "Bob")

SCRIPT = (
    Utterance(
        ALICE,
        (
            Beat(0.4, "So the"),
            Beat(0.1, "So the thing about real time"),
            Beat(0.1, "So the thing about real-time transcription."),
        ),
    ),
    Utterance(BOB, (Beat(0.1, "Right."),)),
)


class ServerTests(unittest.IsolatedAsyncioTestCase):
    async def test_live_updates_upsert_balloons_until_session_end(self) -> None:
        running = await start(port=0, script=SCRIPT, session_id="test-live")
        self.addAsyncCleanup(running.close)

        async with connect(f"ws://127.0.0.1:{running.port}/ws") as websocket:
            hello = json.loads(await asyncio.wait_for(websocket.recv(), 2))
            self.assertEqual(hello["type"], "hello")
            self.assertEqual(hello["protocol"], "transcript-balloons/1")
            self.assertEqual(hello["session"]["id"], "test-live")
            self.assertEqual(hello["balloons"], [])

            updates = []
            while True:
                message = json.loads(await asyncio.wait_for(websocket.recv(), 5))
                if message["type"] == "session_end":
                    self.assertEqual(message["session"]["id"], "test-live")
                    self.assertIsNotNone(message["session"]["ended_at"])
                    break
                self.assertEqual(message["type"], "balloon")
                self.assertEqual(message["session_id"], "test-live")
                updates.append(message["balloon"])

        self.assertTrue(updates)
        self.assertTrue(any(not update["final"] for update in updates))

        by_id = {update["id"]: update for update in updates}
        self.assertEqual(set(by_id), {"b1", "b2"})
        self.assertEqual(by_id["b1"]["speaker"], {"id": "alice", "name": "Alice"})
        self.assertEqual(by_id["b1"]["text"], "So the thing about real-time transcription.")
        self.assertTrue(by_id["b1"]["final"])
        self.assertEqual(by_id["b2"]["speaker"]["id"], "bob")
        self.assertEqual(by_id["b2"]["text"], "Right.")
        self.assertTrue(by_id["b2"]["final"])
        self.assertIsNotNone(by_id["b1"]["timestamp"])

        revisions = [update["revision"] for update in updates if update["id"] == "b1"]
        self.assertEqual(revisions, sorted(set(revisions)))
        self.assertEqual(revisions[0], 1)

    async def test_late_viewer_receives_final_snapshot_and_end(self) -> None:
        running = await start(port=0, script=SCRIPT, speed=20, session_id="test-late")
        self.addAsyncCleanup(running.close)
        await asyncio.wait_for(running.feed, 5)

        async with connect(f"ws://127.0.0.1:{running.port}/ws") as websocket:
            hello = json.loads(await asyncio.wait_for(websocket.recv(), 2))
            self.assertIsNotNone(hello["session"]["ended_at"])
            self.assertEqual([b["id"] for b in hello["balloons"]], ["b1", "b2"])
            self.assertTrue(all(b["final"] for b in hello["balloons"]))
            self.assertEqual(
                [b["text"] for b in hello["balloons"]],
                ["So the thing about real-time transcription.", "Right."],
            )

            message = json.loads(await asyncio.wait_for(websocket.recv(), 2))
            self.assertEqual(message["type"], "session_end")

    async def test_viewer_page_is_served(self) -> None:
        running = await start(port=0, script=SCRIPT, speed=20)
        self.addAsyncCleanup(running.close)

        reader, writer = await asyncio.open_connection("127.0.0.1", running.port)
        writer.write(b"GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
        await writer.drain()
        response = await asyncio.wait_for(reader.read(), 2)
        writer.close()
        await writer.wait_closed()

        self.assertIn(b"200 OK", response)
        self.assertIn(b"text/html", response)
        self.assertRegex(response, rb"\blocation\.host\b")


if __name__ == "__main__":
    unittest.main()
