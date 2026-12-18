#!/usr/bin/env python3
from pathlib import Path
from runpy import run_path
import unittest

analyze = run_path(str(Path(__file__).with_name("analyze-uml-video.py")))["analyze"]


class TraceTest(unittest.TestCase):
    def test_missing_submit_is_distinct_from_missing_feedback(self):
        startup, steady = analyze([
            "UML-Frame 5 1 1 0 123 2 3 4", "UML-Viz 8 2 0 123 6",
            "UML-Present 8 2 7 8 12 16", "UML-Frame 5 1 2 10000000 124 3 4 5",
            "UML-Frame 5 1 3 10020000 125 5 6 7", "UML-Frame 5 1 4 10040000 126 8 9 10",
            "UML-Viz 8 3 10040000 126 12",
        ])
        self.assertEqual(startup["post_to_feedback"]["p99_us"], 10)
        self.assertEqual(steady["longest_no_submit"], 2)
        self.assertEqual(steady["unresolved_feedback"], 1)

    def test_reused_token_and_out_of_order_feedback(self):
        summary, = analyze([
            "UML-Frame 5 1 1 0 123 2 3 4", "UML-Viz 8 2 0 123 6",
            "UML-Viz 8 2 0 124 7", "UML-Present 8 2 8 9 12 16",
            "UML-Frame 5 1 2 1000 125 3 4 5", "UML-Viz 8 4 1000 125 12",
            "UML-Present 8 4 10 11 12 16",
        ])
        self.assertEqual(summary["unresolved_feedback"], 1)
        self.assertEqual(summary["missing_or_unordered_timing"], 1)
        self.assertNotIn("feedback", summary)


if __name__ == "__main__":
    unittest.main()
