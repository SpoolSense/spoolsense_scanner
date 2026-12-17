"""The Bambu settings page must refuse the same printer addresses, with the
same messages, as src/BambuConfigRules.h. Runs the page's own hostProblem()
under node; skipped where node is not installed."""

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


def page_script():
    with open(os.path.join(REPO_ROOT, "src", "BambuConfigHTML.h"), encoding="utf-8") as fh:
        assets = dict(gen.assets_from_text(fh.read(), "0.0.0"))
    html = gzip.decompress(assets["BAMBU_CONFIG_HTML"]).decode("utf-8")
    return re.findall(r"<script>(.*?)</script>", html, re.S)[-1]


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


if __name__ == "__main__":
    unittest.main()
