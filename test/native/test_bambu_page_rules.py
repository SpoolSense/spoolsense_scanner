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


def run_page(scenarios=None):
    """What the page did in each scenario of bambu_page_harness.js."""
    program = json.dumps({"shared": asset("SharedJS.h", "SHARED_JS"),
                          "page": page_script(), "elements": page_elements(),
                          "scenarios": scenarios or {}})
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
            if name == "trays":
                continue
            for post in state["posts"]:
                if post.get("skip_check"):
                    self.assertEqual({k: v for k, v in post.items() if k != "skip_check"},
                                     UNCHECKED, name)

    def test_plain_refusal_offers_no_save_anyway(self):
        got = self.page["refusedByScanner"]
        self.assertFalse(got["anywayOffered"])
        self.assertEqual(got["result"], "host is required and must be a string")


def tray(ams, slot, present=True, type="PLA", color="FF6A13", active=False,
         uid="", spoolman_id=-1, grams_left=-1, spool_type=None, spool_color=None, mismatch=None):
    out = {"ams": ams, "slot": slot, "present": present, "type": type, "color": color,
            "active": active, "uid": uid, "spoolman_id": spoolman_id, "grams_left": grams_left}
    if spool_type is not None:
        out.update(spool_type=spool_type, spool_color=spool_color or "", mismatch=mismatch or [])
    return out


def owner_trays(**changes):
    """The owner's printer: AMS 1 with 4 slots, AMS 3P with 7. One slot is
    empty, one has no type, two are linked to scanned spools."""
    trays = [
        tray(0, 1, type="PLA", color="FFFFFF", uid="04A1", grams_left=812),
        tray(0, 2, type="PETG", color="000000"),
        tray(0, 3, present=False, type="", color=""),
        tray(0, 4, type="", color=""),
    ] + [tray(33, n, type="ABS", color="00AE42") for n in range(1, 8)]
    trays[4] = tray(33, 1, type="PLA", color="FF6A13", uid="04B2", grams_left=-1)
    trays[7] = tray(33, 4, type="PLA", color="FF6A13", active=True)
    for index, change in changes.items():
        trays[int(index.lstrip("t"))].update(change)
    return trays


def answer(trays=None, phase="idle", used=(), staged=None, **extra):
    st = {"level": "good", "text": "Connected.", "connected": True, "messages": 5,
          "print": {"phase": phase, "untracked": False, "name": "x", "layer": 3,
                    "total_layers": 80, "unmapped_g": 0,
                    "trays": [{"ams": a, "slot": s, "grams": g} for a, s, g in used]}}
    if trays is not None:
        st["printer_trays"] = trays
        st["staged"] = staged
    st.update(extra)
    return st


def rows(card):
    """[(heading or None, row)] with each row as {slot, type, spool, badge, used, ...}."""
    out = []
    for item in card["list"]:
        if item["cls"] == "tray-unit":
            out.append(("unit", item["text"]))
            continue
        parts = {}
        swatch = None
        for kid in item["kids"]:
            if kid["cls"] == "tray-swatch":
                swatch = kid
            else:
                parts[kid["cls"].replace("tray-", "")] = kid["text"]
        out.append(("row", dict(parts, swatch=swatch, dimmed=item["style"].get("opacity") == "0.5")))
    return out


def row_list(card):
    return [r for kind, r in rows(card) if kind == "row"]


@unittest.skipUnless(shutil.which("node"), "node is not installed")
class PageTrayCardTests(unittest.TestCase):
    PRINTING = [(33, 4, 12.31)]

    @classmethod
    def setUpClass(cls):
        trays = owner_trays()
        untracked = answer(trays, "done", cls.PRINTING)
        untracked["print"]["untracked"] = True
        cls.cards = run_page({
            "noTable": [answer(trays, "no_table", cls.PRINTING)],
            "untracked": [untracked],
            "stagedNoTrays": [answer([], staged={"uid": "04A1", "type": "PLA", "seconds_left": 212})],
            "omitted": [answer(trays, trays_omitted=1), answer(trays, trays_omitted=5), answer(trays)],
            "old": [{"level": "good", "text": "ok", "connected": True}],
            "emptyList": [answer([])],
            "owner": [answer(trays)],
            "tracking": [answer(trays, "tracking", cls.PRINTING)],
            "fetching": [answer(trays, "fetching", cls.PRINTING)],
            "idle": [answer(trays, "idle", cls.PRINTING)],
            "done": [answer(trays, "done", cls.PRINTING)],
            "noGrams": [answer(trays, "tracking", [(0, 1, 5.0)])],
            "otherUnit": [answer(trays, "tracking", [(0, 4, 9.9)])],
            "staged": [answer(trays, staged={"uid": "04A1", "type": "PLA", "seconds_left": 212})],
            "stagedNoType": [answer(trays, staged={"uid": "04A1", "type": "", "seconds_left": 5})],
            "hostile": [answer([tray(0, 1, type="<img src=x onerror=alert(1)>", color="12 34zz")])],
            "badColors": [answer([tray(0, n, color=c) for n, c in
                                  enumerate(["FF6A13;x", "#FF6A13", "FF6A1", "GG0000", "ff6a13"], 1)])],
            "ownerCase": [answer([tray(0, 3, type="PETG", color="FFFFFF", uid="04A1", spool_type="PC-ABS",
                                       spool_color="", mismatch=["material"])])],
            "colorOnly": [answer([tray(0, 1, type="PLA", color="FF0000", uid="04A1", spool_type="PLA",
                                       spool_color="0000FF", mismatch=["color"])])],
            "both": [answer([tray(0, 1, type="PETG", color="FF0000", uid="04A1", spool_type="PLA",
                                  spool_color="0000FF", mismatch=["material", "color"])])],
            "emptyFlagged": [answer([tray(0, 1, present=False, type="", color="", uid="04A1",
                                          spool_type="PLA", spool_color="0000FF",
                                          mismatch=["material", "color"])])],
            "two": [answer([tray(0, 1, uid="a", spool_type="PETG", mismatch=["material"]),
                            tray(0, 2, uid="b", spool_type="PLA", spool_color="00FF00", mismatch=["color"]),
                            tray(0, 3, uid="c", spool_type="PLA")])],
            "stagedAndFlag": [answer([tray(0, 1, uid="a", spool_type="PETG", mismatch=["material"])],
                                     staged={"uid": "x", "type": "PLA", "seconds_left": 5})],
            "hostileSpool": [answer([tray(0, 1, uid="a", spool_type="<img src=x onerror=alert(1)>",
                                          spool_color="12 34zz", mismatch=["material"])])],
            "clean": [answer([tray(0, 1, uid="a", spool_type="PLA", spool_color="00FF00")])],
            "fixed": [answer([tray(0, 1, uid="a", spool_type="PETG", mismatch=["material"])]),
                      answer([tray(0, 1, uid="a", spool_type="PETG")])],
            "twice": [answer(trays), answer(trays[:4])],
            "goneAgain": [answer(trays), {"level": "good", "text": "ok"}],
            "stagedGone": [answer(trays, staged={"uid": "04A1", "type": "PLA", "seconds_left": 9}),
                           answer(trays)],
            "pollFails": [answer(trays, "tracking", cls.PRINTING,
                                 staged={"uid": "04A1", "type": "PLA", "seconds_left": 212}),
                          "network",
                          answer(trays, "tracking", cls.PRINTING,
                                 staged={"uid": "04A1", "type": "PLA", "seconds_left": 200})],
            "linkDown": [answer(trays, staged={"uid": "04A1", "type": "PLA", "seconds_left": 30}, connected=False,
                                level="problem", text="Printer not connected."),
                         answer(trays)],
            # Poll 1 is still out when poll 2 starts and answers first.
            "lateOld": [answer(trays), {"hold": answer(trays[:4])}, {"hold": answer(trays)},
                        {"release": 1}, {"release": 0}],
            "lateFailure": [answer(trays), {"hold": "network"}, {"hold": answer(trays)},
                            {"release": 1}, {"release": 0}],
            "serverError": [answer(trays, staged={"uid": "04A1", "type": "PLA", "seconds_left": 30}),
                            {"status": 500, "body": {"success": False, "error": "did not fit"}},
                            "network"],
        })["trays"]

    def test_card_stays_hidden_without_printer_trays(self):
        self.assertTrue(self.cards["old"][0]["hidden"])
        self.assertTrue(self.cards["emptyList"][0]["hidden"])
        self.assertEqual(self.cards["old"][0]["list"], [])

    def test_owner_printer_headings_and_row_count(self):
        card = self.cards["owner"][0]
        self.assertFalse(card["hidden"])
        self.assertEqual([r for kind, r in rows(card) if kind == "unit"], ["AMS 1", "AMS 3P"])
        self.assertEqual(len(row_list(card)), 11)
        kinds = [kind for kind, _ in rows(card)]
        self.assertEqual(kinds[0], "unit")
        self.assertEqual(kinds[5], "unit")

    def test_owner_printer_row_texts(self):
        got = row_list(self.cards["owner"][0])
        self.assertEqual([(r["slot"], r.get("type"), r["spool"]) for r in got[:5]], [
            ("Slot 1", "PLA", "812 g left"),
            ("Slot 2", "PETG", "No spool scanned"),
            ("Slot 3", None, "Empty"),
            ("Slot 4", "Unknown filament", "No spool scanned"),
            ("Slot 1", "PLA", "Spool linked"),
        ])
        self.assertEqual([r["dimmed"] for r in got[:4]], [False, False, True, False])
        self.assertEqual(got[10]["slot"], "Slot 7")

    def test_swatch_is_always_there_with_a_border(self):
        for r in row_list(self.cards["owner"][0]):
            self.assertIsNotNone(r["swatch"])
            self.assertIn("border:2px solid", r["swatch"]["style"]["cssText"])
        got = row_list(self.cards["owner"][0])
        self.assertEqual(got[0]["swatch"]["style"]["background"], "#FFFFFF")
        self.assertEqual(got[1]["swatch"]["style"]["background"], "#000000")
        self.assertNotIn("background", got[2]["swatch"]["style"])
        self.assertNotIn("background", got[3]["swatch"]["style"])

    def test_printing_badge_and_used_grams_only_on_the_active_tray(self):
        for phase in ("fetching", "tracking"):
            got = row_list(self.cards[phase][0])
            badges = [i for i, r in enumerate(got) if "badge" in r]
            self.assertEqual(badges, [7], phase)
            self.assertEqual(got[7]["badge"], "Printing")
            self.assertEqual(got[7]["used"], "used 12.3 g")
            self.assertEqual([i for i, r in enumerate(got) if "used" in r], [7])

    def test_no_badge_when_idle_or_done(self):
        for phase in ("idle", "done"):
            for r in row_list(self.cards[phase][0]):
                self.assertNotIn("badge", r, phase)
                self.assertNotIn("used", r, phase)

    def test_badge_without_grams_when_the_print_runs_uncounted(self):
        for name in ("noTable", "untracked"):
            got = row_list(self.cards[name][0])
            self.assertEqual([i for i, r in enumerate(got) if "badge" in r], [7], name)
            self.assertEqual([r for r in got if "used" in r], [], name)

    def test_staged_spool_shows_before_the_printer_reports_trays(self):
        card = self.cards["stagedNoTrays"][0]
        self.assertFalse(card["hidden"])
        self.assertEqual(card["staged"], "Scanned PLA spool: put it in a tray now (3:32 left)")
        self.assertEqual(card["list"], [])

    def test_trays_left_out_are_counted(self):
        one, five, none = self.cards["omitted"]
        self.assertEqual(one["omitted"], "1 more tray is not shown")
        self.assertEqual(five["omitted"], "5 more trays are not shown")
        self.assertIsNone(none["omitted"])
        self.assertIsNone(self.cards["owner"][0]["omitted"])

    def test_grams_are_matched_on_unit_and_slot(self):
        got = row_list(self.cards["noGrams"][0])
        self.assertEqual(got[7]["badge"], "Printing")
        self.assertNotIn("used", got[7])
        self.assertNotIn("used", got[0])
        other = row_list(self.cards["otherUnit"][0])
        self.assertEqual(other[7]["badge"], "Printing")
        self.assertEqual([r for r in other if "used" in r], [])

    def test_staged_line_with_a_countdown(self):
        self.assertIsNone(self.cards["owner"][0]["staged"])
        self.assertEqual(self.cards["staged"][0]["staged"],
                         "Scanned PLA spool: put it in a tray now (3:32 left)")
        self.assertEqual(self.cards["stagedNoType"][0]["staged"],
                         "Scanned spool: put it in a tray now (0:05 left)")

    def test_staged_line_goes_when_the_printer_stops_waiting(self):
        self.assertIsNotNone(self.cards["stagedGone"][0]["staged"])
        self.assertIsNone(self.cards["stagedGone"][1]["staged"])

    def test_tray_type_is_text_never_markup(self):
        card = self.cards["hostile"][0]
        got = row_list(card)[0]
        self.assertEqual(got["type"], "<img src=x onerror=alert(1)>")
        self.assertEqual({kid["tag"] for item in card["list"] for kid in item["kids"]}, {"span"})
        self.assertEqual({item["tag"] for item in card["list"]}, {"div"})

    def test_bad_colour_is_never_used_as_a_style(self):
        self.assertNotIn("background", row_list(self.cards["hostile"][0])[0]["swatch"]["style"])
        got = row_list(self.cards["badColors"][0])
        self.assertEqual(["background" in r["swatch"]["style"] for r in got],
                         [False, False, False, False, True])
        self.assertEqual(got[4]["swatch"]["style"]["background"], "#ff6a13")

    def test_next_poll_replaces_the_rows(self):
        first, second = self.cards["twice"]
        self.assertEqual(len(row_list(first)), 11)
        self.assertEqual(len(row_list(second)), 4)
        self.assertEqual([r for kind, r in rows(second) if kind == "unit"], ["AMS 1"])

    def test_card_hides_again_when_the_answer_loses_the_trays(self):
        self.assertFalse(self.cards["goneAgain"][0]["hidden"])
        self.assertTrue(self.cards["goneAgain"][1]["hidden"])


    def test_good_status_shows_no_stale_notice(self):
        card = self.cards["owner"][0]
        self.assertIsNone(card["stale"])
        self.assertEqual(card["link"]["text"], "Connected.")

    def test_failed_poll_says_unavailable_in_words(self):
        before, failed, _ = self.cards["pollFails"]
        self.assertEqual(before["link"]["text"], "Connected.")
        self.assertIn("unavailable", failed["link"]["text"])
        self.assertNotEqual(failed["link"]["color"], before["link"]["color"])
        self.assertEqual(failed["stale"], "! Status unavailable. These trays may be out of date.")

    def test_failed_poll_stops_the_countdown_and_keeps_the_trays(self):
        before, failed, _ = self.cards["pollFails"]
        self.assertIsNotNone(before["staged"])
        self.assertIsNone(failed["staged"])
        self.assertFalse(failed["hidden"])
        self.assertEqual(len(row_list(failed)), len(row_list(before)))

    def test_next_good_poll_takes_the_notice_away(self):
        _, _, after = self.cards["pollFails"]
        self.assertIsNone(after["stale"])
        self.assertEqual(after["link"]["text"], "Connected.")
        self.assertEqual(after["staged"], "Scanned PLA spool: put it in a tray now (3:20 left)")

    def test_trays_from_a_disconnected_printer_are_marked_old(self):
        down, up = self.cards["linkDown"]
        self.assertEqual(down["stale"], "! Printer not connected. These trays may be out of date.")
        self.assertEqual(len(row_list(down)), 11)
        self.assertIsNotNone(down["staged"])
        self.assertIsNone(up["stale"])

    def test_an_older_answer_does_not_replace_a_newer_one(self):
        _, _, _, newer, older = self.cards["lateOld"]
        self.assertEqual(len(row_list(newer)), 11)
        self.assertEqual(len(row_list(older)), 11)

    def test_an_older_failure_does_not_mark_a_newer_answer_old(self):
        _, _, _, newer, older = self.cards["lateFailure"]
        self.assertIsNone(newer["stale"])
        self.assertIsNone(older["stale"])
        self.assertEqual(older["link"]["text"], "Connected.")

    def test_server_error_reads_the_same_as_no_answer(self):
        before, error, network = self.cards["serverError"]
        self.assertIsNone(before["stale"])
        for card in (error, network):
            self.assertIn("unavailable", card["link"]["text"])
            self.assertIsNotNone(card["stale"])
            self.assertIsNone(card["staged"])

    def test_owner_case_gets_a_warning_in_words_with_a_symbol(self):
        card = self.cards["ownerCase"][0]
        got = row_list(card)[0]
        self.assertEqual(got["warn"], "! Check: the printer has PETG set, the spool is PC-ABS")
        self.assertEqual(card["mismatch"], "! 1 tray does not match its spool")
        self.assertNotIn("spool-swatch", got)

    def test_colour_only_and_both(self):
        got = row_list(self.cards["colorOnly"][0])[0]
        self.assertEqual(got["warn"], "! Check: the printer's colour differs from the spool's")
        both = row_list(self.cards["both"][0])[0]["warn"]
        self.assertEqual(self.cards["both"][0]["mismatch"], "! 1 tray does not match its spool")
        self.assertEqual(both, "! Check: the printer has PETG set, the spool is PLA. "
                               "Check: the printer's colour differs from the spool's")

    def test_spool_swatch_sits_next_to_the_printer_swatch_with_labels(self):
        card = self.cards["colorOnly"][0]
        kids = card["list"][1]["kids"]
        self.assertEqual([k["cls"] for k in kids[:3]],
                         ["tray-swatch", "tray-spool-swatch", "tray-swatch-caption"])
        self.assertEqual(kids[1]["style"]["background"], "#0000FF")
        self.assertIn("border:2px solid", kids[1]["style"]["cssText"])
        self.assertEqual((kids[0]["attrs"]["title"], kids[1]["attrs"]["title"]),
                         ("Printer colour", "Spool colour"))
        self.assertEqual(kids[2]["text"], "printer / spool")

    def test_flag_on_a_tray_that_is_not_present_shows_nothing(self):
        card = self.cards["emptyFlagged"][0]
        got = row_list(card)[0]
        self.assertNotIn("warn", got)
        self.assertNotIn("spool-swatch", got)
        self.assertIsNone(card["mismatch"])

    def test_summary_wording_for_one_and_two(self):
        self.assertEqual(self.cards["two"][0]["mismatch"], "! 2 trays do not match their spools")
        self.assertEqual(self.cards["ownerCase"][0]["mismatch"], "! 1 tray does not match its spool")
        self.assertEqual([("warn" in r) for r in row_list(self.cards["two"][0])], [True, True, False])

    def test_staged_line_stays_above_the_summary(self):
        card = self.cards["stagedAndFlag"][0]
        self.assertIsNotNone(card["staged"])
        self.assertIsNotNone(card["mismatch"])
        ids = [i for i, _ in page_elements()]
        self.assertLess(ids.index("trayStaged"), ids.index("trayMismatch"))
        self.assertLess(ids.index("trayMismatch"), ids.index("trayList"))

    def test_hostile_spool_type_is_text_and_bad_spool_colour_is_no_style(self):
        card = self.cards["hostileSpool"][0]
        self.assertIn("<img src=x onerror=alert(1)>", row_list(card)[0]["warn"])
        self.assertEqual({k["tag"] for i in card["list"] for k in i["kids"]}, {"span"})
        self.assertEqual({i["tag"] for i in card["list"]}, {"div"})
        self.assertNotIn("spool-swatch", row_list(card)[0])
        for item in card["list"]:
            for kid in item["kids"]:
                self.assertNotIn("12 34zz", json.dumps(kid["style"]))

    def test_old_json_and_clean_trays_show_nothing_new(self):
        for name in ("owner", "clean"):
            card = self.cards[name][0]
            self.assertIsNone(card["mismatch"], name)
            self.assertTrue(all("warn" not in r for r in row_list(card)), name)
        self.assertTrue(all("spool-swatch" not in r for r in row_list(self.cards["owner"][0])))
        self.assertIn("spool-swatch", row_list(self.cards["clean"][0])[0])

    def test_summary_goes_when_the_mismatch_is_fixed(self):
        a, b = self.cards["fixed"]
        self.assertIsNotNone(a["mismatch"])
        self.assertIsNone(b["mismatch"])


if __name__ == "__main__":
    unittest.main()
