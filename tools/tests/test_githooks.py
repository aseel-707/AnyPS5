import os
import shutil
import stat
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check_conventions

REPO_ROOT = Path(__file__).resolve().parents[2]
HOOKS_DIR = REPO_ROOT / ".githooks"


def clean_git_env():
    env = {key: value for key, value in os.environ.items() if not key.startswith(("GIT_CONFIG", "GITHUB_"))}
    env.update(GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1")
    return env


def run_git(repo, *arguments, env=None, check=True):
    return subprocess.run(
        [
            "git",
            "-C",
            str(repo),
            "-c",
            "user.name=Hook Test",
            "-c",
            "user.email=test@example.com",
            "-c",
            "commit.gpgsign=false",
            *arguments,
        ],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        env=env if env is not None else clean_git_env(),
        check=check,
    )


def copy_hooks_and_checker(repo):
    hooks = repo / ".githooks"
    hooks.mkdir(parents=True, exist_ok=True)
    for name in ("pre-push", "commit-msg"):
        src = HOOKS_DIR / name
        dst = hooks / name
        shutil.copy2(src, dst)
        if os.name != "nt":
            dst.chmod(dst.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    tools_dir = repo / "tools"
    tools_dir.mkdir(parents=True, exist_ok=True)
    for src in (REPO_ROOT / "tools").glob("*.py"):
        shutil.copy2(src, tools_dir / src.name)


def init_repo_with_remote(base_dir):
    remote = base_dir / "remote.git"
    work = base_dir / "work"
    remote.mkdir()
    work.mkdir()
    run_git(remote, "init", "--bare", "-q", "-b", "main")
    run_git(work, "init", "-q", "-b", "main")
    copy_hooks_and_checker(work)
    shutil.copy2(REPO_ROOT / ".gitattributes", work / ".gitattributes")
    run_git(work, "add", ".")
    run_git(work, "commit", "-qm", "chore: initial commit")
    run_git(work, "remote", "add", "origin", str(remote))
    run_git(work, "push", "-q", "-u", "origin", "main")
    run_git(work, "config", "core.hooksPath", ".githooks")
    return work, remote


@unittest.skipIf(shutil.which("git") is None, "git is not installed")
class GitHookMetadataTests(unittest.TestCase):
    def test_hooks_are_tracked_with_executable_mode_and_lf_line_endings(self):
        result = run_git(REPO_ROOT, "ls-files", "-s", "--", ".githooks/pre-push", ".githooks/commit-msg")
        modes = {}
        for line in result.stdout.splitlines():
            meta, _, path = line.partition("\t")
            modes[path] = meta.split()[0]
        self.assertEqual(
            modes,
            {
                ".githooks/commit-msg": "100755",
                ".githooks/pre-push": "100755",
            },
        )
        for name in ("commit-msg", "pre-push"):
            raw = (HOOKS_DIR / name).read_bytes()
            self.assertTrue(raw.startswith(b"#!/bin/sh\n"), name)
            self.assertNotIn(b"\r\n", raw, name)

    def test_gitattributes_enforces_lf_for_githooks(self):
        result = run_git(REPO_ROOT, "check-attr", "eol", "--", ".githooks/pre-push", ".githooks/commit-msg")
        lines = [line.strip() for line in result.stdout.splitlines() if line.strip()]
        self.assertEqual(len(lines), 2, result.stdout)
        for line in lines:
            self.assertTrue(line.endswith("eol: lf"), line)


@unittest.skipIf(shutil.which("git") is None, "git is not installed")
class CommitMsgHookTests(unittest.TestCase):
    VALID_SUBJECTS = (
        "feat: add native hooks",
        "fix(tools): handle empty stdin",
        "docs(contributing): document core.hooksPath",
        "refactor!: drop legacy helper",
        "chore(ci): update config",
        "revert: revert previous commit",
    )
    INVALID_SUBJECTS = (
        "update hooks",
        "feat:no space after colon",
        "feat:   ",
        "FEAT: uppercase type",
        "unknown(tools): unsupported type",
        "feat(): empty scope",
        "",
    )

    def test_valid_and_invalid_subjects_match_check_conventions_pattern(self):
        with tempfile.TemporaryDirectory() as directory:
            work, _ = init_repo_with_remote(Path(directory))
            for subject in self.VALID_SUBJECTS:
                with self.subTest(valid=subject):
                    self.assertIsNotNone(check_conventions.CONVENTIONAL.match(subject))
                    result = run_git(work, "commit", "--allow-empty", "-m", subject, check=False)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            for subject in self.INVALID_SUBJECTS:
                with self.subTest(invalid=subject):
                    self.assertIsNone(check_conventions.CONVENTIONAL.match(subject))
                    args = ["commit", "--allow-empty", "--allow-empty-message", "-m", subject]
                    result = run_git(work, *args, check=False)
                    self.assertNotEqual(result.returncode, 0, subject)
                    self.assertIn("Conventional Commits", result.stderr)

    def test_merge_commits_are_allowed(self):
        with tempfile.TemporaryDirectory() as directory:
            work, _ = init_repo_with_remote(Path(directory))
            run_git(work, "checkout", "-q", "-b", "feature")
            (work / "feature.txt").write_text("feature\n", encoding="utf-8")
            run_git(work, "add", "feature.txt")
            run_git(work, "commit", "-qm", "feat: add feature file")
            run_git(work, "checkout", "-q", "main")
            (work / "main.txt").write_text("main\n", encoding="utf-8")
            run_git(work, "add", "main.txt")
            run_git(work, "commit", "-qm", "chore: add main file")
            merge = run_git(work, "merge", "--no-ff", "feature", "-m", "Merge branch 'feature' into main", check=False)
            self.assertEqual(merge.returncode, 0, merge.stdout + merge.stderr)
            direct_merge_msg = run_git(
                work,
                "commit",
                "--allow-empty",
                "-m",
                "Merge branch 'main' into feature",
                check=False,
            )
            self.assertEqual(direct_merge_msg.returncode, 0, direct_merge_msg.stdout + direct_merge_msg.stderr)


@unittest.skipIf(shutil.which("git") is None, "git is not installed")
class PrePushHookTests(unittest.TestCase):
    def test_clean_branch_push_succeeds(self):
        with tempfile.TemporaryDirectory() as directory:
            work, _ = init_repo_with_remote(Path(directory))
            run_git(work, "checkout", "-q", "-b", "feat/clean")
            (work / "clean.txt").write_text("ok\n", encoding="utf-8")
            run_git(work, "add", "clean.txt")
            run_git(work, "commit", "-qm", "feat: add clean file")
            result = run_git(work, "push", "-u", "origin", "feat/clean", check=False)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_convention_violation_blocks_push(self):
        with tempfile.TemporaryDirectory() as directory:
            work, _ = init_repo_with_remote(Path(directory))
            run_git(work, "checkout", "-q", "-b", "feat/violation")
            (work / "tools" / "sample.py").write_text("x = 1 # disallowed comment\n", encoding="utf-8")
            run_git(work, "add", "tools/sample.py")
            run_git(work, "commit", "-qm", "feat(tools): add sample")
            result = run_git(work, "push", "-u", "origin", "feat/violation", check=False)
            self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
            output = result.stdout + result.stderr
            self.assertIn("[comment]", output)

    def test_remote_branch_deletion_skips_convention_checks(self):
        with tempfile.TemporaryDirectory() as directory:
            work, _ = init_repo_with_remote(Path(directory))
            run_git(work, "checkout", "-q", "-b", "feat/delete-me")
            (work / "ok.txt").write_text("ok\n", encoding="utf-8")
            run_git(work, "add", "ok.txt")
            run_git(work, "commit", "-qm", "feat: add branch to delete")
            run_git(work, "push", "-q", "-u", "origin", "feat/delete-me")
            (work / "tools" / "bad.py").write_text("x = 1 # comment that fails check_conventions\n", encoding="utf-8")
            run_git(work, "add", "tools/bad.py")
            run_git(work, "commit", "-qm", "feat(tools): local unpushed violation")
            delete = run_git(work, "push", "--delete", "origin", "feat/delete-me", check=False)
            self.assertEqual(delete.returncode, 0, delete.stdout + delete.stderr)

    @unittest.skipIf(os.name == "nt", "POSIX PATH isolation test")
    def test_missing_python3_fails_with_clear_error(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            work, _ = init_repo_with_remote(base)
            run_git(work, "checkout", "-q", "-b", "feat/no-python")
            (work / "ok.txt").write_text("ok\n", encoding="utf-8")
            run_git(work, "add", "ok.txt")
            run_git(work, "commit", "-qm", "feat: test missing python3")
            fake_bin = base / "bin"
            fake_bin.mkdir()
            for tool in ("git", "sh"):
                resolved = shutil.which(tool)
                if resolved:
                    os.symlink(resolved, fake_bin / tool)
            env = clean_git_env()
            env["PATH"] = str(fake_bin)
            result = subprocess.run(
                [str(fake_bin / "sh"), str(work / ".githooks" / "pre-push"), "origin", "remote"],
                cwd=work,
                input="refs/heads/feat/no-python 1111111111111111111111111111111111111111 refs/heads/feat/no-python 0000000000000000000000000000000000000000\n",
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                env=env,
            )
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("python3", result.stderr)

    def test_githooks_pass_check_conventions(self):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory) / "repo"
            work.mkdir()
            run_git(work, "init", "-q", "-b", "main")
            (work / "README.md").write_text("# Test\n", encoding="utf-8")
            run_git(work, "add", "README.md")
            run_git(work, "commit", "-qm", "chore: base")
            run_git(work, "update-ref", "refs/remotes/origin/main", "HEAD")
            copy_hooks_and_checker(work)
            shutil.copy2(REPO_ROOT / ".gitattributes", work / ".gitattributes")
            run_git(work, "add", ".githooks", ".gitattributes")
            run_git(work, "commit", "-qm", "chore(hooks): add versioned git hooks")
            result = subprocess.run(
                [sys.executable, "-I", str(REPO_ROOT / "tools" / "check_conventions.py"), "--base", "origin/main"],
                cwd=work,
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                env=clean_git_env(),
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn("All conventions checks passed.", result.stdout)


if __name__ == "__main__":
    unittest.main()
