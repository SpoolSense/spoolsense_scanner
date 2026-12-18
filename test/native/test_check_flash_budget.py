"""Tests for scripts/check_flash_budget.py and the partition tables it reads."""

import csv
import importlib.util
import os
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True

HERE = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
SCRIPT_PATH = os.path.join(REPO_ROOT, "scripts", "check_flash_budget.py")
REPO_INI = os.path.join(REPO_ROOT, "platformio.ini")

_spec = importlib.util.spec_from_file_location("check_flash_budget", SCRIPT_PATH)
budget = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(budget)

FLASH_16MB = 0x1000000


def read_table(name):
    """{partition name: (type, subtype, offset, size)} from a table in the repo."""
    rows = {}
    with open(os.path.join(REPO_ROOT, name)) as fh:
        for row in csv.reader(fh):
            if len(row) < 5 or row[0].lstrip().startswith("#"):
                continue
            cells = [c.strip() for c in row]
            rows[cells[0]] = (cells[1], cells[2], int(cells[3], 0), int(cells[4], 0))
    return rows


class PartitionsForEnvTests(unittest.TestCase):
    def resolve(self, ini_text, env):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "platformio.ini")
            with open(path, "w") as fh:
                fh.write(ini_text)
            return budget.partitions_csv_for(env, path)

    def test_own_table(self):
        ini = "[env:a]\nboard_build.partitions = a.csv\n"
        self.assertEqual(self.resolve(ini, "a"), "a.csv")

    def test_inherited_through_extends(self):
        ini = ("[env:a]\nboard_build.partitions = a.csv\n"
               "[env:b]\nextends = env:a\n"
               "[env:c]\nextends = env:b\n")
        self.assertEqual(self.resolve(ini, "c"), "a.csv")

    def test_own_table_beats_the_inherited_one(self):
        ini = ("[env:a]\nboard_build.partitions = a.csv\n"
               "[env:b]\nextends = env:a\nboard_build.partitions = b.csv\n")
        self.assertEqual(self.resolve(ini, "b"), "b.csv")

    def test_first_parent_with_a_table_wins(self):
        ini = ("[base]\nboard = x\n"
               "[env:a]\nboard_build.partitions = a.csv\n"
               "[env:b]\nextends = base, env:a\n")
        self.assertEqual(self.resolve(ini, "b"), "a.csv")

    def test_shared_env_section_is_the_fallback(self):
        ini = "[env]\nboard_build.partitions = shared.csv\n[env:a]\nboard = x\n"
        self.assertEqual(self.resolve(ini, "a"), "shared.csv")

    def test_default_table_without_any_setting(self):
        self.assertEqual(self.resolve("[env:a]\nboard = x\n", "a"), "partitions.csv")

    def test_extends_cycle_ends(self):
        ini = "[env:a]\nextends = env:b\n[env:b]\nextends = env:a\n"
        self.assertEqual(self.resolve(ini, "a"), "partitions.csv")


class RepoTableTests(unittest.TestCase):
    def test_existing_envs_keep_their_tables(self):
        expected = {
            "esp32dev": "partitions.csv",
            "esp32s3zero": "partitions.csv",
            "esp32c3": "partitions.csv",
            "esp32s3devkitc": "partitions.csv",
            "seeed_xiao_esp32c6": "partitions.csv",
            "esp32c6": "partitions_8mb.csv",
            "esp32c5": "partitions_8mb.csv",
        }
        for env, table in expected.items():
            self.assertEqual(budget.partitions_csv_for(env, REPO_INI), table, env)

    def test_bambu_env_has_its_own_table(self):
        table = budget.partitions_csv_for("esp32s3devkitc_bambu", REPO_INI)
        self.assertEqual(table, "partitions_16mb_bambu.csv")
        size = budget.app_partition_size(os.path.join(REPO_ROOT, table))
        self.assertGreater(size, budget.app_partition_size(
            os.path.join(REPO_ROOT, "partitions.csv")))

    def test_bambu_table_keeps_nvs_and_otadata_where_they_are(self):
        plain = read_table("partitions.csv")
        bambu = read_table("partitions_16mb_bambu.csv")
        self.assertEqual(bambu["nvs"], plain["nvs"])
        self.assertEqual(bambu["otadata"], plain["otadata"])

    def test_bambu_table_is_the_released_layout(self):
        """Frozen from the first release: OTA cannot move or resize any of these."""
        self.assertEqual(read_table("partitions_16mb_bambu.csv"), {
            "nvs":      ("data", "nvs",      0x9000,   0x5000),
            "otadata":  ("data", "ota",      0xE000,   0x2000),
            "app0":     ("app",  "ota_0",    0x10000,  0x600000),
            "app1":     ("app",  "ota_1",    0x610000, 0x600000),
            "coredump": ("data", "coredump", 0xC10000, 0x10000),
            "spiffs":   ("data", "spiffs",   0xC20000, 0x3E0000),
        })

    def test_bambu_table_fills_the_flash_without_gap_or_overlap(self):
        bambu = read_table("partitions_16mb_bambu.csv")
        spans = sorted((offset, offset + size) for _, _, offset, size in bambu.values())
        for (_, end), (start, _) in zip(spans, spans[1:]):
            self.assertEqual(end, start)
        self.assertEqual(spans[-1][1], FLASH_16MB)
        for name in ("app0", "app1"):
            self.assertEqual(bambu[name][2] % 0x10000, 0, name)


if __name__ == "__main__":
    unittest.main()
