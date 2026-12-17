#!/usr/bin/env python3
"""Fail CI when a firmware image nears the OTA app-partition limit.

Usage: check_flash_budget.py <env> [max_percent]

Reads the app0 partition size from the env's partition table (its
board_build.partitions, else the one it inherits) and compares it against
.pio/build/<env>/firmware.bin. An image over the threshold (default 97%)
fails the build — better a red PR than a target that can no longer fit an
OTA update. ESP32-C3 is the tightest board (~96% as of 1.9.0).
"""
import csv
import os
import sys


DEFAULT_PARTITIONS = "partitions.csv"
PARTITIONS_KEY = "board_build.partitions"


def partitions_csv_for(env, ini_path="platformio.ini"):
    """The env's partition table, resolved the way PlatformIO does: its own
    board_build.partitions, else that of the envs it `extends` (first match,
    in order), else the shared [env] section, else the default table."""
    import configparser
    cp = configparser.ConfigParser()
    cp.read(ini_path)

    def lookup(sect, seen):
        if sect in seen or not cp.has_section(sect):
            return None
        seen.add(sect)
        if cp.has_option(sect, PARTITIONS_KEY):
            return cp.get(sect, PARTITIONS_KEY).strip()
        if cp.has_option(sect, "extends"):
            for parent in cp.get(sect, "extends").replace("\n", ",").split(","):
                found = lookup(parent.strip(), seen)
                if found:
                    return found
        return None

    return (lookup("env:%s" % env, set()) or lookup("env", set())
            or DEFAULT_PARTITIONS)


def app_partition_size(csv_path=DEFAULT_PARTITIONS):
    with open(csv_path) as f:
        for row in csv.reader(f):
            if len(row) >= 5 and row[0].strip() == "app0":
                return int(row[4].strip(), 0)
    raise SystemExit("check_flash_budget: app0 not found in %s" % csv_path)


def main():
    if len(sys.argv) < 2:
        raise SystemExit("usage: check_flash_budget.py <env> [max_percent]")
    env = sys.argv[1]
    max_pct = float(sys.argv[2]) if len(sys.argv) > 2 else 97.0

    binary = os.path.join(".pio", "build", env, "firmware.bin")
    if not os.path.isfile(binary):
        raise SystemExit("check_flash_budget: %s not found (build first)" % binary)

    used = os.path.getsize(binary)
    limit = app_partition_size(partitions_csv_for(env))
    pct = used * 100.0 / limit
    print("check_flash_budget: %s firmware.bin %d / %d bytes (%.1f%%, max %.1f%%)"
          % (env, used, limit, pct, max_pct))
    if pct > max_pct:
        raise SystemExit(
            "check_flash_budget: %s exceeds the flash budget — trim the image "
            "or consciously raise the threshold in ci.yml" % env)


if __name__ == "__main__":
    main()
