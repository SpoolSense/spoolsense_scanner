"""Tests for scripts/gen_gzip_assets.py, loaded by path without PlatformIO."""

import gzip
import importlib.util
import os
import sys
import unittest

sys.dont_write_bytecode = True

HERE = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
SCRIPT_PATH = os.path.join(REPO_ROOT, "scripts", "gen_gzip_assets.py")

_spec = importlib.util.spec_from_file_location("gen_gzip_assets", SCRIPT_PATH)
gen = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(gen)

VERSION = "9.9.9"


def assets(text):
    return [(name, gzip.decompress(gz).decode("utf-8"))
            for name, gz in gen.assets_from_text(text, VERSION)]


class PlainAssetTests(unittest.TestCase):
    def test_literals_and_version_are_joined(self):
        text = ('const char PAGE[] PROGMEM = R"x(<a href="/c?v=)x" '
                'FIRMWARE_VERSION R"x(">)x";\n')
        self.assertEqual(assets(text), [("PAGE", '<a href="/c?v=9.9.9">')])

    def test_hash_inside_a_literal_is_content(self):
        text = 'const char PAGE[] PROGMEM = R"x(\n#ifdef NOT_A_DIRECTIVE\n)x";\n'
        self.assertEqual(assets(text), [("PAGE", "\n#ifdef NOT_A_DIRECTIVE\n")])

    def test_missing_semicolon_fails(self):
        with self.assertRaises(ValueError):
            assets('const char PAGE[] PROGMEM = R"x(a)x"\n')


class VariantTests(unittest.TestCase):
    TEXT = ('const char PAGE[] PROGMEM = R"x(one)x"\n'
            "#ifdef SPOOLSENSE_BAMBU\n"
            'R"x( bambu)x"\n'
            "#endif\n"
            'R"x( two)x";\n')

    def test_plain_asset_leaves_the_wrapped_part_out(self):
        self.assertEqual(assets(self.TEXT)[0], ("PAGE", "one two"))

    def test_variant_follows_with_the_wrapped_part(self):
        self.assertEqual(assets(self.TEXT)[1], ("PAGE_BAMBU", "one bambu two"))
        self.assertEqual(len(assets(self.TEXT)), 2)

    def test_splitting_a_literal_does_not_change_the_plain_asset(self):
        whole = 'const char PAGE[] PROGMEM = R"x(one two)x";\n'
        self.assertEqual(gen.assets_from_text(whole, VERSION)[0],
                         gen.assets_from_text(self.TEXT, VERSION)[0])

    def test_unknown_flag_fails(self):
        with self.assertRaises(ValueError):
            assets(self.TEXT.replace("SPOOLSENSE_BAMBU", "BOARD_ESP32_C3"))

    def test_unclosed_block_fails(self):
        with self.assertRaises(ValueError):
            assets(self.TEXT.replace("#endif\n", ""))

    def test_nested_block_fails(self):
        with self.assertRaises(ValueError):
            assets(self.TEXT.replace(
                'R"x( bambu)x"\n', '#ifdef SPOOLSENSE_BAMBU\nR"x( bambu)x"\n#endif\n'))

    def test_endif_without_ifdef_fails(self):
        with self.assertRaises(ValueError):
            assets('const char PAGE[] PROGMEM = R"x(a)x"\n#endif\n;\n')

    def test_other_directives_fail(self):
        for directive in ("#ifndef SPOOLSENSE_BAMBU", "#if defined(SPOOLSENSE_BAMBU)", "#else"):
            with self.assertRaises(ValueError):
                assets(self.TEXT.replace("#ifdef SPOOLSENSE_BAMBU", directive))


class RepoAssetTests(unittest.TestCase):
    """The pages every build serves must not pick up Bambu direct mode content."""

    @classmethod
    def setUpClass(cls):
        cls.assets = {name: gzip.decompress(gz).decode("utf-8")
                      for name, gz in gen.collect_assets(VERSION)}

    def test_bambu_only_assets_exist(self):
        self.assertIn("BAMBU_CONFIG_HTML", self.assets)
        self.assertIn("LANDING_HTML_BAMBU", self.assets)

    def test_shared_assets_do_not_mention_the_bambu_page(self):
        for name, content in self.assets.items():
            if name in ("BAMBU_CONFIG_HTML", "LANDING_HTML_BAMBU"):
                continue
            self.assertNotIn("/bambu", content, name)

    def test_bambu_landing_page_is_the_landing_page_plus_one_link(self):
        plain = self.assets["LANDING_HTML"]
        bambu = self.assets["LANDING_HTML_BAMBU"]
        self.assertEqual(bambu.count('href="/bambu"'), 1)
        start = bambu.index("\n\n      <a href=\"/bambu\"")
        end = bambu.index("</a>", start) + len("</a>")
        self.assertEqual(bambu[:start] + bambu[end:], plain)


if __name__ == "__main__":
    unittest.main()
