import tempfile
import unittest
from pathlib import Path

from measure import budget, latency, trace


class MeasurementTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.path = Path(folder.name) / "data.csv"

    def test_irregular_intervals(self):
        self.path.write_text("seconds,mA\n2,1\n3,5\n6,3\n", encoding="utf-8-sig")
        self.assertEqual(trace(self.path), (3.75, 5, 4, 3))

    def test_bad_traces(self):
        for data in ("", "0,1", "0,1\n0,3", "0,1\n1,nan", "0,-1\n1,3"):
            self.path.write_text("seconds,mA\n" + data)
            with self.assertRaises(ValueError):
                trace(self.path)

    def test_daily_profile(self):
        self.assertEqual(budget([1, 3, 2], 30, 0.8), (33, 289, 1238))
        for minutes, usable in [(961, 1), (-1, 1), (0, 0), (1, 1.1)]:
            with self.assertRaises(ValueError):
                budget([1, 3, 2], minutes, usable)

    def test_frame_uncertainty(self):
        self.path.write_text("case,fps,start,end\nidle-knob,60,1,30\n"
                             "idle-switch,60,10,40\nactive-knob,60,0,32\n"
                             "active-switch,60000/1001,0,1\nactive-switch,60,0,30\n")
        self.assertEqual([r[-1] for r in latency(self.path)],
                         ["within", "recheck", "over", "recheck"])

    def test_missing_observations(self):
        self.path.write_text("case,fps,start,end\nidle-knob,60,1,2\n")
        with self.assertRaises(ValueError):
            list(latency(self.path))


if __name__ == "__main__":
    unittest.main()
