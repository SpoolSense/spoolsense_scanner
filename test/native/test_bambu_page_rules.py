"""The Bambu settings page must refuse the same printer addresses, with the
same messages, as src/BambuConfigRules.h, and must send nothing for an address
it refuses. Runs the page's own script under node (bambu_page_harness.js
stands in for the browser); skipped where node is not installed."""

import gzip
import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
import unittest

sys.dont_write_bytecode = True

HERE = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))

_spec = importlib.util.spec_from_file_location(
    "gen_gzip_assets", os.path.join(REPO_ROOT, "scripts", "gen_gzip_assets.py"))
gen = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(gen)

OK = ""
FORMAT = "HOST_ERROR_FORMAT"
NOT_AN_IP = "HOST_ERROR_NOT_AN_IP"
LEADING_ZERO = "HOST_ERROR_LEADING_ZERO"

# The same addresses as test_bambu_config_rules.cpp.
CASES = [
    ("192.168.1.82", OK), ("10.0.0.1", OK), ("0.0.0.0", OK), ("255.255.255.255", OK),
    ("printer", OK), ("p3c.local", OK), ("bambu-p3c.lan", OK), ("3dprinter.local", OK),
    ("p1s-01.lan", OK), ("192-168-1-82.lan", OK), ("P1S_Garage", OK), ("192.168.1.8l", OK),
    ("192l168.1.82", NOT_AN_IP), ("192.168.l.82", NOT_AN_IP), ("192.168.1", NOT_AN_IP),
    ("192.168.1.82.5", NOT_AN_IP), ("192.168.1.999", NOT_AN_IP), ("192.168.1.256", NOT_AN_IP),
    ("192..168.1", NOT_AN_IP), ("1921681.82", NOT_AN_IP), ("192.168.1.0082", NOT_AN_IP),
    ("192.168.1.", NOT_AN_IP), (".168.1.82", NOT_AN_IP), ("12345", NOT_AN_IP),
    ("printer.5", NOT_AN_IP), ("192.168.01", NOT_AN_IP), (".", NOT_AN_IP),
    ("192.168.01.82", LEADING_ZERO), ("192.168.1.082", LEADING_ZERO), ("00.0.0.0", LEADING_ZERO),
    ("http://192.168.1.82", FORMAT), ("192.168.1.82:8883", FORMAT), ("192.168.1.82/", FORMAT),
    ("my printer", FORMAT), ("a..b", FORMAT), (".printer", FORMAT), ("printer.", FORMAT),
    ("-printer", FORMAT), ("printer-", FORMAT), ("a" * 64, FORMAT),
]


def header_messages():
    with open(os.path.join(REPO_ROOT, "src", "BambuConfigRules.h"), encoding="utf-8") as fh:
        text = fh.read()
    found = dict(re.findall(r'constexpr char (HOST_ERROR_\w+)\[\] =\s*"([^"]*)";', text))
    found[OK] = ""
    return found


def asset(header, name):
    with open(os.path.join(REPO_ROOT, "src", header), encoding="utf-8") as fh:
        assets = dict(gen.assets_from_text(fh.read(), "0.0.0"))
    return gzip.decompress(assets[name]).decode("utf-8")


def page_script():
    html = asset("BambuConfigHTML.h", "BAMBU_CONFIG_HTML")
    return re.findall(r"<script>(.*?)</script>", html, re.S)[-1]


def page_elements():
    """[[id, starts hidden], ...] for every element of the page that has an id."""
    html = asset("BambuConfigHTML.h", "BAMBU_CONFIG_HTML")
    elements = []
    for tag in re.finditer(r'<[a-z]+[^>]*\bid="([^"]+)"[^>]*>', html):
        classes = re.search(r'class="([^"]*)"', tag.group(0))
        elements.append([tag.group(1), bool(classes) and "hidden" in classes.group(1).split()])
    return elements


def run_page():
    """What the page did in each scenario of bambu_page_harness.js."""
    program = json.dumps({"shared": asset("SharedJS.h", "SHARED_JS"),
                          "page": page_script(), "elements": page_elements()})
    done = subprocess.run(["node", os.path.join(HERE, "bambu_page_harness.js")], input=program,
                          capture_output=True, text=True, timeout=60)
    if done.returncode != 0:
        raise AssertionError("page harness failed:\n" + done.stderr)
    return json.loads(done.stdout)


GOOD = {"enabled": 1, "host": "192.168.1.82", "serial": "01P00A123456789",
        "access_code": "12345678"}
UNCHECKED = dict(GOOD, host="192.168.1.83")


class PageHostRuleTests(unittest.TestCase):
    def test_header_has_the_three_messages(self):
        self.assertEqual(set(header_messages()), {OK, FORMAT, NOT_AN_IP, LEADING_ZERO})

    @unittest.skipUnless(shutil.which("node"), "node is not installed")
    def test_page_gives_the_same_verdict_and_message_as_the_firmware(self):
        script = page_script()
        constants = re.search(r"var HOST_FORMAT = .*?\n\n", script, re.S).group(0)
        function = re.search(r"    function hostProblem\(host\) \{.*?\n    \}\n", script, re.S).group(0)
        program = (constants + function +
                   "console.log(JSON.stringify(%s.map(hostProblem)));"
                   % json.dumps([address for address, _ in CASES]))
        out = subprocess.run(["node", "-e", program], capture_output=True, text=True,
                             timeout=30, check=True).stdout
        messages = header_messages()
        for (address, expected), got in zip(CASES, json.loads(out)):
            self.assertEqual(got, messages[expected], address)


@unittest.skipUnless(shutil.which("node"), "node is not installed")
class PageSaveTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.page = run_page()
        cls.messages = header_messages()

    def test_bad_address_sends_nothing(self):
        got = self.page["badAddress"]
        self.assertEqual(got["posts"], [])
        self.assertEqual(got["hostError"], self.messages[NOT_AN_IP])
        self.assertTrue(got["hostFocused"])
        self.assertFalse(got["anywayOffered"])

    def test_good_address_is_sent_once_with_the_check(self):
        waiting = self.page["goodAddressWaiting"]
        self.assertEqual(waiting["posts"], [GOOD])
        self.assertEqual(waiting["hostError"], "")
        self.assertEqual(self.page["goodAddressSaved"]["posts"], [GOOD])
        self.assertIn("Settings saved", self.page["goodAddressSaved"]["result"])

    def test_form_is_locked_while_the_scanner_checks(self):
        waiting = self.page["goodAddressWaiting"]
        self.assertTrue(waiting["fieldsLocked"])
        self.assertTrue(waiting["saveDisabled"])
        self.assertTrue(self.page["noPrinter"]["fieldsOpen"])

    def test_save_anyway_repeats_the_checked_values(self):
        failed = self.page["noPrinter"]
        self.assertEqual(failed["posts"], [UNCHECKED])
        self.assertTrue(failed["anywayOffered"])
        self.assertIn("No printer answers at 192.168.1.83.", failed["result"])
        self.assertEqual(self.page["savedAnyway"]["posts"],
                         [UNCHECKED, dict(UNCHECKED, skip_check=True)])

    def test_address_edited_during_the_check_is_never_saved_unchecked(self):
        got = self.page["editedDuringCheck"]
        self.assertFalse(got["anywayOffered"])
        self.assertIn("Nothing was saved", got["result"])
        self.assertEqual(self.page["editedDuringCheckThenAnyway"]["posts"], [UNCHECKED])

    def test_address_edited_after_the_failure_is_checked_again(self):
        self.assertFalse(self.page["editedAfterFailure"]["anywayOffered"])
        self.assertEqual(self.page["editedAfterFailure"]["result"], "")
        self.assertEqual(self.page["editedAfterFailureThenAnyway"]["posts"], [UNCHECKED])
        self.assertEqual(self.page["editedAfterFailureThenSave"]["posts"],
                         [UNCHECKED, dict(UNCHECKED, host="192.168.1.99")])

    def test_no_request_ever_skips_the_check_for_other_values(self):
        for name, state in self.page.items():
            for post in state["posts"]:
                if post.get("skip_check"):
                    self.assertEqual({k: v for k, v in post.items() if k != "skip_check"},
                                     UNCHECKED, name)

    def test_plain_refusal_offers_no_save_anyway(self):
        got = self.page["refusedByScanner"]
        self.assertFalse(got["anywayOffered"])
        self.assertEqual(got["result"], "host is required and must be a string")


if __name__ == "__main__":
    unittest.main()
