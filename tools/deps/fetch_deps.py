#!/usr/bin/env python3
"""fetch_deps.py — 按需拉取第三方源码到本地（供 mini_tree_register 使用）。

不依赖 CMake FetchContent：由本脚本自己 clone，失败会给出明确错误，已存在则跳过。

用法：
    python3 tools/deps/fetch_deps.py <url> [<url> ...] [选项]

    # 默认放到当前工作目录的 lib/<name> 下
    python3 tools/deps/fetch_deps.py https://github.com/FreeRTOS/FreeRTOS-Kernel.git

    # 指定位置（Linux 可写 ~/deps、/opt/deps；Windows 可写 D:/deps）
    python3 tools/deps/fetch_deps.py https://github.com/... --dest ~/deps

    # 指定分支 / 标签 / commit
    python3 tools/deps/fetch_deps.py https://github.com/... --ref v1.2.3
    python3 tools/deps/fetch_deps.py https://github.com/.../archive.git#v1.2.3

选项：
    --dest DIR   源码根目录；默认 <当前目录>/lib
    --name NAME  目标子目录名；默认从 URL 推导（仅单个 URL 时可用）
    --ref REF    分支 / 标签 / commit（仅单个 URL 时可用；批量请写成 <url>#<ref>）
    --force      目标已存在时删除后重新拉取
    --dry-run    只打印计划，不落盘

成功时向 stdout 输出目标绝对路径（供 CMake 读取），其余信息走 stderr。
退出码：0 成功或已存在；2 失败。
"""
from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

_GIT_URL_RE = re.compile(r"^(https?://|git://|ssh://|git@|file://)")
_SHA_RE = re.compile(r"^[0-9a-fA-F]{7,40}$")
_LOCK_STALE_SECONDS = 2 * 60 * 60


class FetchError(RuntimeError):
    """拉取失败；main() 会打印并返回非零退出码。"""


def _log(message: str) -> None:
    print(message, file=sys.stderr)


def _split_ref(url: str) -> tuple[str, str | None]:
    if "#" not in url:
        return url, None
    base, ref = url.rsplit("#", 1)
    return base, (ref or None)


def _default_name(url: str) -> str:
    base = url.rstrip("/\\")
    if base.endswith(".git"):
        base = base[:-4]
    name = re.split(r"[/\\:]", base)[-1]
    if not name:
        raise FetchError(f"无法从 URL 推导目录名：{url}，请用 --name 指定")
    return name


def _safe_name(name: str) -> str:
    cleaned = re.sub(r"[^A-Za-z0-9._-]", "_", name)
    if cleaned in ("", ".", ".."):
        raise FetchError(f"非法的目录名：{name!r}")
    return cleaned


def _resolve_dest(raw: str | None) -> Path:
    dest = Path(os.path.expanduser(raw)) if raw else Path.cwd() / "lib"
    if not dest.is_absolute():
        dest = (Path.cwd() / dest).resolve()
    return dest


def _canon_remote(url: str) -> str:
    """把 ssh / https / git@ 等写法归一化，用于判断是否同一个仓库。"""
    value = url.strip().rstrip("/")
    if value.endswith(".git"):
        value = value[:-4]
    value = re.sub(r"^ssh://git@", "https://", value)
    value = re.sub(r"^git@([^:]+):", r"https://\1/", value)
    return value.lower()


def _git_origin(target: Path) -> str | None:
    proc = subprocess.run(
        ["git", "-C", str(target), "config", "--get", "remote.origin.url"],
        capture_output=True,
        encoding="utf-8",
        errors="replace",
    )
    if proc.returncode != 0:
        return None
    return proc.stdout.strip() or None


def _existing_state(target: Path, url: str) -> str:
    """返回 absent / match / mismatch / not-empty。"""
    if not target.exists():
        return "absent"
    if not target.is_dir():
        return "not-empty"
    try:
        if not any(target.iterdir()):
            return "absent"
    except OSError as exc:
        raise FetchError(f"无法读取 {target}: {exc}") from exc

    if (target / ".git").exists():
        origin = _git_origin(target)
        if origin and _canon_remote(origin) == _canon_remote(url):
            return "match"
        return "mismatch"
    return "not-empty"


def _remove(path: Path) -> None:
    if path.is_dir() and not path.is_symlink():
        shutil.rmtree(path)
    else:
        path.unlink()


def _run(cmd: list[str]) -> None:
    env = dict(os.environ, GIT_TERMINAL_PROMPT="0")
    proc = subprocess.run(
        cmd, capture_output=True, encoding="utf-8", errors="replace", env=env
    )
    if proc.returncode != 0:
        detail = (proc.stderr or proc.stdout).strip()
        raise FetchError(f"命令失败：{' '.join(cmd)}\n{detail}")


def _git_clone(url: str, ref: str | None, target: Path) -> None:
    if shutil.which("git") is None:
        raise FetchError("找不到 git，请先安装 git 并加入 PATH")

    if ref and _SHA_RE.fullmatch(ref):
        _run(["git", "init", "--quiet", str(target)])
        _run(["git", "-C", str(target), "remote", "add", "origin", url])
        try:
            _run(["git", "-C", str(target), "fetch", "--quiet", "--depth", "1", "origin", ref])
        except FetchError:
            # 某些服务器不允许按 commit 浅拉取，退回完整 fetch。
            _run(["git", "-C", str(target), "fetch", "--quiet", "origin", ref])
        _run(["git", "-C", str(target), "checkout", "--quiet", "--detach", "FETCH_HEAD"])
        return

    cmd = ["git", "clone", "--quiet", "--depth", "1"]
    if ref:
        cmd += ["--single-branch", "--branch", ref]
    cmd += [url, str(target)]
    _run(cmd)


class _Lock:
    """简单的跨进程锁；进程异常退出留下的旧锁会在 2 小时后视为过期。"""

    def __init__(self, path: Path) -> None:
        self.path = path
        self._fd: int | None = None

    def __enter__(self) -> "_Lock":
        try:
            self._fd = os.open(str(self.path), os.O_CREAT | os.O_EXCL | os.O_WRONLY)
            os.write(self._fd, str(os.getpid()).encode())
        except FileExistsError:
            try:
                age = time.time() - self.path.stat().st_mtime
            except OSError:
                age = _LOCK_STALE_SECONDS + 1
            if age > _LOCK_STALE_SECONDS:
                self.path.unlink(missing_ok=True)
                return self.__enter__()
            raise FetchError(
                f"另一个拉取进程正在使用 {self.path}；确认没有进程后删除该文件再重试"
            ) from None
        return self

    def __exit__(self, *exc_info: object) -> None:
        if self._fd is not None:
            os.close(self._fd)
            self._fd = None
        self.path.unlink(missing_ok=True)


def _fetch_one(
    raw_url: str,
    dest: Path,
    name: str | None,
    ref: str | None,
    force: bool,
    dry_run: bool,
) -> Path:
    url, frag_ref = _split_ref(raw_url)
    ref = ref or frag_ref

    if not _GIT_URL_RE.match(url):
        raise FetchError(
            f"不支持的 URL：{url}\n"
            "  需要 git 地址（https:// / ssh:// / git@ / git:// / file://）"
        )

    target = dest / _safe_name(name or _default_name(url))

    if dry_run:
        state = _existing_state(target, url)
        if state == "match" and not force:
            _log(f"[dry-run] 跳过 {target}（已存在）")
        else:
            suffix = f" @ {ref}" if ref else ""
            _log(f"[dry-run] 将 clone {url}{suffix} -> {target}")
        return target

    dest.mkdir(parents=True, exist_ok=True)
    with _Lock(dest / f".{target.name}.lock"):
        state = _existing_state(target, url)
        if force and state != "absent":
            _log(f"删除已存在的 {target}")
            _remove(target)
            state = "absent"

        if state == "match":
            _log(f"跳过 {target.name}：已存在")
            return target
        if state == "mismatch":
            other = _git_origin(target) or "未知来源"
            raise FetchError(
                f"{target} 已存在，但来源是 {other}\n"
                f"  期望：{url}\n"
                "  确认无误后可加 --force 覆盖，或换 --dest / --name"
            )
        if state == "not-empty":
            raise FetchError(
                f"{target} 已存在且不是 git 仓库\n"
                "  用 --force 覆盖，或换 --dest / --name"
            )
        if target.exists():  # 空目录
            target.rmdir()

        tmp = Path(tempfile.mkdtemp(prefix=f".{target.name}.", dir=str(dest)))
        try:
            _git_clone(url, ref, tmp)
            if target.exists():
                # 极小概率的竞态：别的进程刚好拉完。
                if _existing_state(target, url) == "match":
                    _log(f"跳过 {target.name}：已存在")
                    return target
                raise FetchError(f"{target} 在拉取期间被其他进程占用")
            os.replace(tmp, target)
        except BaseException:
            shutil.rmtree(tmp, ignore_errors=True)
            raise

    _log(f"完成 {target.name} -> {target}")
    return target


def _parse_args(argv: list[str] | None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        prog="fetch_deps.py",
        description="拉取 git 源码到本地目录（替代 CMake FetchContent）",
    )
    parser.add_argument("urls", nargs="+", metavar="URL", help="git 仓库地址，可带 #ref")
    parser.add_argument("--dest", metavar="DIR", help="源码根目录，默认 <mini-tree>/lib")
    parser.add_argument("--name", metavar="NAME", help="目标子目录名（仅单个 URL）")
    parser.add_argument("--ref", metavar="REF", help="分支/标签/commit（仅单个 URL）")
    parser.add_argument("--force", action="store_true", help="已存在时删除后重拉")
    parser.add_argument("--dry-run", action="store_true", help="只打印计划")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = _parse_args(argv)
    if len(args.urls) > 1 and (args.name or args.ref):
        _log("error: --name / --ref 只能和单个 URL 一起用；批量请写成 <url>#<ref>")
        return 2

    dest = _resolve_dest(args.dest)
    failed = 0
    for raw_url in args.urls:
        try:
            target = _fetch_one(
                raw_url, dest, args.name, args.ref, args.force, args.dry_run
            )
        except FetchError as exc:
            _log(f"error: {exc}")
            failed += 1
            continue
        print(target.resolve())

    return 2 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
