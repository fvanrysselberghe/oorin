import unittest

from server.protocol import Speaker
from server.session import Session

ALICE = Speaker("alice", "Alice")


class SessionTests(unittest.IsolatedAsyncioTestCase):
    def test_revisions_track_growth_and_corrections(self) -> None:
        session = Session("s1")
        balloon = session.open_balloon("b1", ALICE, "So the")
        self.assertEqual((balloon.revision, balloon.text, balloon.final), (1, "So the", False))

        balloon = session.update_balloon("b1", "So the thing about real time")
        self.assertEqual(balloon.revision, 2)
        self.assertEqual(balloon.text, "So the thing about real time")

        balloon = session.update_balloon(
            "b1", "So the thing about real-time transcription", final=True
        )
        self.assertEqual(balloon.revision, 3)
        self.assertEqual(balloon.text, "So the thing about real-time transcription")
        self.assertTrue(balloon.final)

    def test_identical_update_does_not_bump_revision(self) -> None:
        session = Session("s1")
        session.open_balloon("b1", ALICE, "Hello")
        balloon = session.update_balloon("b1", "Hello")
        self.assertEqual(balloon.revision, 1)

    def test_final_balloon_rejects_updates(self) -> None:
        session = Session("s1")
        session.open_balloon("b1", ALICE, "Done", final=True)
        with self.assertRaises(ValueError):
            session.update_balloon("b1", "Changed")

    def test_duplicate_and_empty_balloons_are_rejected(self) -> None:
        session = Session("s1")
        session.open_balloon("b1", ALICE, "Hello")
        with self.assertRaises(ValueError):
            session.open_balloon("b1", ALICE, "Again")
        with self.assertRaises(ValueError):
            session.open_balloon("b2", ALICE, "")

    def test_subscriber_gets_snapshot_then_coalesced_dirty_ids(self) -> None:
        session = Session("s1")
        session.open_balloon("b1", ALICE, "Hello")
        subscriber, hello = session.subscribe()

        self.assertEqual(hello["type"], "hello")
        self.assertEqual(hello["protocol"], "transcript-balloons/1")
        self.assertEqual(hello["session"]["id"], "s1")
        self.assertEqual([b["text"] for b in hello["balloons"]], ["Hello"])
        self.assertFalse(subscriber.event.is_set())

        session.update_balloon("b1", "Hello there")
        session.update_balloon("b1", "Hello there, world")
        self.assertTrue(subscriber.event.is_set())
        self.assertEqual(list(subscriber.dirty), ["b1"])
        self.assertEqual(session.balloons["b1"].revision, 3)

        session.unsubscribe(subscriber)
        session.update_balloon("b1", "Hello there, world!")
        self.assertTrue(subscriber.event.is_set())

    def test_unsubscribe_only_stops_updates_for_that_viewer(self) -> None:
        session = Session("s1")
        session.open_balloon("b1", ALICE, "Hello")
        leaving, _ = session.subscribe()
        remaining, _ = session.subscribe()

        session.unsubscribe(leaving)
        session.update_balloon("b1", "Hello there")

        self.assertFalse(leaving.event.is_set())
        self.assertFalse(leaving.dirty)
        self.assertTrue(remaining.event.is_set())
        self.assertEqual(list(remaining.dirty), ["b1"])

    def test_late_subscriber_sees_ended_session(self) -> None:
        session = Session("s1")
        session.open_balloon("b1", ALICE, "Done", final=True)
        session.end()

        subscriber, hello = session.subscribe()
        self.assertTrue(subscriber.ended)
        self.assertTrue(subscriber.event.is_set())
        self.assertIsNotNone(hello["session"]["ended_at"])
        self.assertEqual(hello["balloons"][0]["text"], "Done")
        self.assertTrue(hello["balloons"][0]["final"])


if __name__ == "__main__":
    unittest.main()
