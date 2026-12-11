import json
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import json_helpers


class UniqueJsonKeysTests(unittest.TestCase):
    def test_keeps_distinct_keys(self):
        self.assertEqual(json_helpers.unique_json_keys([("a", 1), ("b", 2)]), {"a": 1, "b": 2})

    def test_rejects_duplicate_key_with_expected_message(self):
        with self.assertRaisesRegex(ValueError, "duplicate JSON key 'a'"):
            json_helpers.unique_json_keys([("a", 1), ("a", 2)])

    def test_object_pairs_hook_parses_distinct_and_rejects_nested_duplicates(self):
        parsed = json.loads('{"a": 1, "b": {"c": 2}}', object_pairs_hook=json_helpers.unique_json_keys)
        self.assertEqual(parsed, {"a": 1, "b": {"c": 2}})
        with self.assertRaisesRegex(ValueError, "duplicate JSON key 'c'"):
            json.loads('{"a": 1, "b": {"c": 2, "c": 3}}', object_pairs_hook=json_helpers.unique_json_keys)


if __name__ == "__main__":
    unittest.main()
