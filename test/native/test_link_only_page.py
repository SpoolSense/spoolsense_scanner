"""The spool picker's "Link tag (no write)" flow (linkTagOnly in SharedJS.h):
a second click supersedes the first, and a late answer to the first attempt
never overwrites what the second one showed. Every request carries a timeout
signal: a timed-out arm re-enables the button, a timed-out poll keeps polling.
Runs the shared script under node with a stand-in for the browser; skipped
where node is not installed."""

import gzip
import importlib.util
import json
import os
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


def shared_js():
    with open(os.path.join(REPO_ROOT, "src", "SharedJS.h"), encoding="utf-8") as fh:
        assets = dict(gen.assets_from_text(fh.read(), "0.0.0"))
    return gzip.decompress(assets["SHARED_JS"]).decode("utf-8")


# Every fetch waits until the scenario answers it, in the order it chooses.
HARNESS = r"""
'use strict';
const vm = require('vm');
const src = require('fs').readFileSync(0, 'utf8');
const pending = [];
const status = { textContent: '' };
const el = () => ({ textContent: '', style: {}, classList: { add() {}, remove() {}, contains() { return false; } },
                    appendChild() {}, addEventListener() {}, setAttribute() {}, querySelectorAll: () => [] });
const ctx = {
  document: {
    getElementById: id => id === 'linkOnlyStatus' ? status : el(),
    createElement: () => el(), querySelectorAll: () => [], addEventListener() {},
  },
  window: {}, location: { pathname: '/' }, navigator: {}, console,
  setTimeout: fn => { Promise.resolve().then(fn); return 0; }, setInterval() { return 0; }, clearTimeout() {},
  AbortSignal: { timeout: ms => ({ timeoutMs: ms }) },
  fetch: (url, options) => new Promise((resolve, reject) => pending.push({ url,
    method: (options && options.method) || 'GET', signal: options && options.signal,
    answer: body => resolve({ ok: true, status: 200, json: () => Promise.resolve(body) }),
    abort: () => reject(Object.assign(new Error('The operation was aborted.'), { name: 'AbortError' })) })),
};
vm.createContext(ctx);
vm.runInContext(src, ctx);
const tick = async () => { for (let i = 0; i < 20; i++) await new Promise(r => setImmediate(r)); };
const next = method => { const i = pending.findIndex(p => p.method === method); return pending.splice(i, 1)[0]; };

(async () => {
  const btnA = { disabled: false }, btnB = { disabled: false };
  ctx.linkTagOnly(20, btnA);
  await tick();
  next('POST').answer({ success: true, gen: 1 });
  await tick();
  const lateA = next('GET');            // A's poll, answered last
  const aDisabledWhileRunning = btnA.disabled;

  ctx.linkTagOnly(20, btnB);
  await tick();
  next('POST').answer({ success: true, gen: 2 });
  await tick();
  next('GET').answer({ state: 'consumed', spool_id: 20, gen: 2, link_ok: false, uid: '04A2B3C4' });
  await tick();
  const afterB = status.textContent;

  lateA.answer({ state: 'consumed', spool_id: 20, gen: 1, link_ok: true, uid: '04A2B3C4' });
  await tick();
  const final = status.textContent, bEnabled = !btnB.disabled, leftOpen = pending.length;

  // The arm request times out
  const btnC = { disabled: false };
  ctx.linkTagOnly(30, btnC);
  await tick();
  const armC = next('POST');
  const armTimeoutMs = armC.signal && armC.signal.timeoutMs;
  armC.abort();
  await tick();
  const armAbort = { text: status.textContent, enabled: !btnC.disabled, leftOpen: pending.length };

  // A poll times out, the next one answers
  const btnD = { disabled: false };
  ctx.linkTagOnly(31, btnD);
  await tick();
  next('POST').answer({ success: true, gen: 7 });
  await tick();
  const pollD = next('GET');
  const pollTimeoutMs = pollD.signal && pollD.signal.timeoutMs;
  pollD.abort();
  await tick();
  const pollAbort = { polledAgain: pending.some(p => p.method === 'GET'), stillDisabled: btnD.disabled,
                      text: status.textContent };
  next('GET').answer({ state: 'consumed', spool_id: 31, gen: 7, link_ok: true, uid: '04A2B3C4' });
  await tick();
  pollAbort.final = status.textContent;
  pollAbort.enabled = !btnD.disabled;
  pollAbort.leftOpen = pending.length;

  console.log(JSON.stringify({ aDisabledWhileRunning, afterB, final, bEnabled, leftOpen,
                               armTimeoutMs, armAbort, pollTimeoutMs, pollAbort }));
})().catch(e => { console.error(e); process.exit(1); });
"""


@unittest.skipUnless(shutil.which("node"), "node is not installed")
class LinkOnlyAttemptTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        done = subprocess.run(["node", "-e", HARNESS], input=shared_js(), capture_output=True,
                              text=True, timeout=60)
        if done.returncode != 0:
            raise AssertionError("harness failed:\n" + done.stderr)
        cls.got = json.loads(done.stdout)

    def test_button_is_disabled_while_an_attempt_runs(self):
        self.assertTrue(self.got["aDisabledWhileRunning"])
        self.assertTrue(self.got["bEnabled"])

    def test_newer_failure_is_shown(self):
        self.assertIn("Link failed", self.got["afterB"])

    def test_late_success_of_the_older_attempt_does_not_overwrite_it(self):
        self.assertEqual(self.got["final"], self.got["afterB"])
        self.assertEqual(self.got["leftOpen"], 0)

    def test_arm_and_poll_requests_carry_a_timeout(self):
        self.assertEqual(self.got["armTimeoutMs"], 8000)
        self.assertEqual(self.got["pollTimeoutMs"], 8000)

    def test_timed_out_arm_shows_an_error_and_re_enables_the_button(self):
        self.assertIn("Could not arm", self.got["armAbort"]["text"])
        self.assertTrue(self.got["armAbort"]["enabled"])
        self.assertEqual(self.got["armAbort"]["leftOpen"], 0)

    def test_timed_out_poll_keeps_polling(self):
        got = self.got["pollAbort"]
        self.assertTrue(got["polledAgain"])
        self.assertTrue(got["stillDisabled"])
        self.assertIn("Place the tag", got["text"])
        self.assertIn("linked to spool #31", got["final"])
        self.assertTrue(got["enabled"])
        self.assertEqual(got["leftOpen"], 0)


if __name__ == "__main__":
    unittest.main()
