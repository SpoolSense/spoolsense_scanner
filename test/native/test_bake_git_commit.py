"""Tests for scripts/bake_git_commit.py, loaded by path without PlatformIO."""

import hashlib
import importlib.util
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.dont_write_bytecode = True

HERE = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
SCRIPT_PATH = os.path.join(REPO_ROOT, "scripts", "bake_git_commit.py")

_spec = importlib.util.spec_from_file_location("bake_git_commit", SCRIPT_PATH)
bake_git_commit = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(bake_git_commit)

COMMIT_RE = bake_git_commit.COMMIT_RE


def git_available():
    return shutil.which("git") is not None


def clean_git_env(**overrides):
    """Environment for fixture git commands, ignoring any inherited GIT_* var."""
    env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
    env.update(overrides)
    return env


def file_digest(path):
    with open(path, "rb") as fh:
        return hashlib.sha256(fh.read()).hexdigest()


class SanitizeCommitTests(unittest.TestCase):
    def test_strips_trailing_newline(self):
        self.assertEqual(bake_git_commit.sanitize_commit("6a4252f\n"), "6a4252f")

    def test_full_length_hex_kept(self):
        forty = "a" * 40
        self.assertEqual(bake_git_commit.sanitize_commit(forty), forty)

    def test_too_long_hex_rejected(self):
        self.assertEqual(bake_git_commit.sanitize_commit("a" * 41), "unknown")

    def test_empty_and_none(self):
        self.assertEqual(bake_git_commit.sanitize_commit(""), "unknown")
        self.assertEqual(bake_git_commit.sanitize_commit(None), "unknown")

    def test_embedded_quote_rejected(self):
        self.assertEqual(bake_git_commit.sanitize_commit('6a4"252f'), "unknown")

    def test_error_text_rejected(self):
        self.assertEqual(
            bake_git_commit.sanitize_commit("fatal: not a git repository"), "unknown")

    def test_uppercase_hex_rejected(self):
        self.assertEqual(bake_git_commit.sanitize_commit("6A4252F"), "unknown")

    def test_too_short_rejected(self):
        self.assertEqual(bake_git_commit.sanitize_commit("abc"), "unknown")

    def test_four_char_hex_kept(self):
        self.assertEqual(bake_git_commit.sanitize_commit("abcd"), "abcd")


class ReadCommitTests(unittest.TestCase):
    def test_missing_git_binary_returns_unknown(self):
        self.assertEqual(
            bake_git_commit.read_commit(HERE, git="spoolsense-no-such-git"),
            "unknown")

    def test_git_env_drops_only_the_redirect_overrides(self):
        overrides = {name: os.sep + "elsewhere" for name in
                     ("GIT_DIR", "GIT_WORK_TREE", "GIT_COMMON_DIR",
                      "GIT_OBJECT_DIRECTORY")}
        overrides["GIT_MARKER_KEPT"] = "kept"
        with mock.patch.dict(os.environ, overrides):
            env = bake_git_commit.git_env()
        for name in ("GIT_DIR", "GIT_WORK_TREE", "GIT_COMMON_DIR",
                     "GIT_OBJECT_DIRECTORY"):
            self.assertNotIn(name, env)
        self.assertEqual(env.get("GIT_MARKER_KEPT"), "kept")
        self.assertEqual(env.get("PATH"), os.environ.get("PATH"))

    def test_temp_dir_outside_repo_returns_unknown(self):
        if not git_available():
            self.skipTest("git is not installed")
        with tempfile.TemporaryDirectory() as tmp:
            probe = subprocess.run(
                ["git", "-C", tmp, "rev-parse", "HEAD"],
                capture_output=True, text=True, check=False)
            if probe.returncode == 0:
                self.skipTest("temp dir happens to sit inside a repo")
            self.assertEqual(bake_git_commit.read_commit(tmp), "unknown")

    def test_repo_root_yields_valid_commit(self):
        if not git_available():
            self.skipTest("git is not installed")
        if not os.path.exists(os.path.join(REPO_ROOT, ".git")):
            self.skipTest("no git HEAD available (not a checkout)")
        commit = bake_git_commit.read_commit(REPO_ROOT)
        self.assertRegex(commit, COMMIT_RE)

    def _git(self, repo, *args):
        return subprocess.run(
            ["git", "-C", repo] + list(args), capture_output=True, text=True,
            check=True, env=clean_git_env()).stdout.strip()

    def _make_temp_repo(self, parent, name="outer-repo", message="seed"):
        repo = os.path.join(parent, name)
        os.makedirs(repo)
        subprocess.run(["git", "-C", repo, "init", "-q"], check=True,
                       env=clean_git_env())
        subprocess.run(
            ["git", "-C", repo, "-c", "user.email=test@example.invalid",
             "-c", "user.name=Test", "commit", "-q", "--allow-empty",
             "-m", message], check=True, env=clean_git_env())
        return repo

    def test_standalone_repo_yields_valid_commit(self):
        if not git_available():
            self.skipTest("git is not installed")
        with tempfile.TemporaryDirectory() as tmp:
            repo = self._make_temp_repo(tmp)
            self.assertRegex(bake_git_commit.read_commit(repo), COMMIT_RE)

    def test_read_commit_ignores_inherited_git_dir(self):
        if not git_available():
            self.skipTest("git is not installed")
        with tempfile.TemporaryDirectory() as tmp:
            other = self._make_temp_repo(tmp, name="other-repo", message="alpha")
            repo = self._make_temp_repo(tmp, name="own-repo", message="beta")
            other_head = self._git(other, "rev-parse", "HEAD")
            own_commit = bake_git_commit.read_commit(repo)
            self.assertRegex(own_commit, COMMIT_RE)
            self.assertNotIn(own_commit, other_head)
            with mock.patch.dict(os.environ,
                                 {"GIT_DIR": os.path.join(other, ".git")}):
                probe = subprocess.run(
                    ["git", "-C", repo, "rev-parse", "--short=7", "HEAD"],
                    capture_output=True, text=True, check=False)
                if probe.stdout.strip() == own_commit:
                    self.skipTest("git does not honour an inherited GIT_DIR here")
                baked = bake_git_commit.read_commit(repo)
            self.assertEqual(baked, own_commit)

    def test_fixture_ignores_inherited_git_dir(self):
        # A fixture command must never touch a repository named by GIT_DIR.
        if not git_available():
            self.skipTest("git is not installed")
        with tempfile.TemporaryDirectory() as tmp:
            target = self._make_temp_repo(tmp, name="existing-repo",
                                          message="alpha")
            with open(os.path.join(target, "staged.txt"), "w",
                      encoding="utf-8") as fh:
                fh.write("staged\n")
            self._git(target, "add", "staged.txt")
            head_before = self._git(target, "rev-parse", "HEAD")
            staged_before = self._git(target, "ls-files", "--stage")
            index_before = file_digest(os.path.join(target, ".git", "index"))
            with mock.patch.dict(os.environ,
                                 {"GIT_DIR": os.path.join(target, ".git")}):
                fresh = self._make_temp_repo(tmp, name="fresh-repo",
                                             message="beta")
            self.assertEqual(self._git(target, "rev-parse", "HEAD"), head_before)
            self.assertEqual(self._git(target, "ls-files", "--stage"),
                             staged_before)
            self.assertEqual(
                file_digest(os.path.join(target, ".git", "index")),
                index_before)
            self.assertRegex(self._git(fresh, "rev-parse", "HEAD"), r"^[0-9a-f]{40}$")
            self.assertRegex(bake_git_commit.read_commit(fresh), COMMIT_RE)

    def test_nested_archive_inside_repo_returns_unknown(self):
        # A source archive extracted inside another checkout: git searches
        # parent directories, so the outer commit must be rejected.
        if not git_available():
            self.skipTest("git is not installed")
        with tempfile.TemporaryDirectory() as tmp:
            repo = self._make_temp_repo(tmp)
            archive = os.path.join(repo, "extracted-source")
            os.makedirs(archive)
            probe = subprocess.run(
                ["git", "-C", archive, "rev-parse", "--short=7", "HEAD"],
                capture_output=True, text=True, check=False)
            if probe.returncode != 0:
                self.skipTest("git does not search parent directories here")
            self.assertRegex(probe.stdout.strip(), COMMIT_RE)
            self.assertEqual(bake_git_commit.read_commit(archive), "unknown")


class RenderHeaderTests(unittest.TestCase):
    def test_exact_header_text(self):
        self.assertEqual(
            bake_git_commit.render_header("6a4252f"),
            '#pragma once\n'
            '// Generated by scripts/bake_git_commit.py. Do not edit.\n'
            '#define FW_GIT_COMMIT "6a4252f"\n')


class WriteIfChangedTests(unittest.TestCase):
    def test_write_only_when_content_changes(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "Header.h")
            content = bake_git_commit.render_header("6a4252f")

            self.assertTrue(bake_git_commit.write_if_changed(path, content))

            old = 1000000
            os.utime(path, (old, old))
            mtime_before = os.stat(path).st_mtime_ns
            self.assertFalse(bake_git_commit.write_if_changed(path, content))
            self.assertEqual(os.stat(path).st_mtime_ns, mtime_before)

            other = bake_git_commit.render_header("0000000")
            self.assertTrue(bake_git_commit.write_if_changed(path, other))
            with open(path, "r", encoding="utf-8") as fh:
                self.assertEqual(fh.read(), other)
            self.assertFalse(os.path.exists(path + ".tmp"))


class BakeTests(unittest.TestCase):
    def test_bake_without_git_writes_unknown(self):
        with tempfile.TemporaryDirectory() as tmp:
            commit = bake_git_commit.bake(tmp, git="spoolsense-no-such-git")
            self.assertEqual(commit, "unknown")
            header = os.path.join(tmp, "src", "gen", "FirmwareBuildCommit.h")
            with open(header, "r", encoding="utf-8") as fh:
                self.assertIn('#define FW_GIT_COMMIT "unknown"', fh.read())

    def test_bake_twice_leaves_header_untouched(self):
        # The no-recompile contract end to end: a second bake with the same
        # commit must not rewrite the generated header.
        with tempfile.TemporaryDirectory() as tmp:
            bake_git_commit.bake(tmp, git="spoolsense-no-such-git")
            header = os.path.join(tmp, "src", "gen", "FirmwareBuildCommit.h")
            mtime_before = os.stat(header).st_mtime_ns
            self.assertEqual(
                bake_git_commit.bake(tmp, git="spoolsense-no-such-git"),
                "unknown")
            self.assertEqual(os.stat(header).st_mtime_ns, mtime_before)
            self.assertFalse(os.path.exists(header + ".tmp"))


class SingleIncluderTests(unittest.TestCase):
    def _scan_src(self):
        src_root = os.path.join(REPO_ROOT, "src")
        includers = []
        mentions = []
        for dirpath, dirnames, filenames in os.walk(src_root):
            rel_dir = os.path.relpath(dirpath, REPO_ROOT)
            if rel_dir == os.path.join("src", "gen"):
                dirnames[:] = []
                continue
            for name in filenames:
                path = os.path.join(dirpath, name)
                try:
                    with open(path, "r", encoding="utf-8", errors="ignore") as fh:
                        text = fh.read()
                except OSError:
                    continue
                rel = os.path.relpath(path, REPO_ROOT)
                if "gen/FirmwareBuildCommit.h" in text:
                    includers.append(rel)
                if "FW_GIT_COMMIT" in text:
                    mentions.append(rel)
        return includers, mentions

    def test_exactly_one_includer_and_no_other_mentions(self):
        includers, mentions = self._scan_src()
        expected = os.path.join("src", "FirmwareBuildInfo.cpp")
        self.assertEqual(includers, [expected])
        self.assertEqual(mentions, [expected])

    def test_platformio_ini_has_hook_and_no_define(self):
        with open(os.path.join(REPO_ROOT, "platformio.ini"),
                  "r", encoding="utf-8") as fh:
            text = fh.read()
        self.assertNotIn("FW_GIT_COMMIT", text)
        self.assertIn("pre:scripts/bake_git_commit.py", text)


if __name__ == "__main__":
    unittest.main()
