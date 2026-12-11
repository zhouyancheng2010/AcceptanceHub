from pathlib import Path
ROOT = Path(__file__).resolve().parents[1]
# -*- coding: utf-8 -*-
"""禁止绝对路径门禁（AGENTS 硬规则）。

规则：项目内的源码/脚本/配置/文档不得出现盘符绝对路径（如盘符绝对路径）。
原因：绝对路径会让项目迁移后全部失效。

允许的情况（不算违规）：
1. URL（http:// https:// file:// 等）
2. 注释里明确标注的“示例/占位”，必须以 `示例:` 开头（避免误伤说明文字）
3. docker volume 的容器内路径（docker 卷名开头的容器路径）
4. 白名单文件 `docs/path-allowlist.txt` 中列出的路径（逐行精确匹配）

用法：
    python scripts/check-relative-paths.py            # 检查全项目
    python scripts/check-relative-paths.py --fix-hint # 只输出修复建议
"""
import argparse
import re
import sys
from pathlib import Path


SCAN_EXT = {".py", ".js", ".cjs", ".mjs", ".ts", ".ps1", ".cmd", ".bat", ".json",
            ".sh", ".yml", ".yaml", ".conf", ".sql",
            ".yml", ".yaml", ".md", ".html", ".nsh", ".toml"}

EXCLUDE_DIRS = {
    ".vs", ".vscode/__pycache__", "__pycache__","node_modules", "dist", "release", "build", ".git", ".cache", "__pycache__",
                "artifacts",
                "chrome-cdp-profile", "profile", "User Data",
                "evidence", "tools", "source", "_archive", "_pipeline", "_fixes",
                "third_party", "models", ".venv", "venv"}

# 构建产物目录（前端打包结果，非源码）
EXCLUDE_PATH_PARTS = {"deploy/nas/web/assets", "package-lock.json"}

ABS_PAT = re.compile(r"(?<![A-Za-z0-9])([A-Za-z]):[\\/]{1,2}([^\s\"'`()<>|]{2,})")
URL_PAT = re.compile(r"^[A-Za-z]+://")
VOLUME_PAT = re.compile(r"^[A-Za-z]:/(data|app|root|home|tmp)(/|$)")

ALLOW_FILE = ROOT / "docs" / "path-allowlist.txt"


def load_allow():
    """白名单格式：
    - 纯片段：所有文件都允许包含该片段
    - `文件相对路径|片段`：仅该文件允许
    """
    if not ALLOW_FILE.exists():
        return [], []
    global_allow, per_file = [], []
    for line in ALLOW_FILE.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        if "|" in line:
            f, frag = line.split("|", 1)
            per_file.append((f.strip(), frag.strip()))
        else:
            global_allow.append(line)
    return global_allow, per_file


def rel(p: Path) -> str:
    return p.relative_to(ROOT).as_posix()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--fix-hint", action="store_true")
    args = ap.parse_args()

    allow, per_file = load_allow()
    violations = []

    for p in sorted(ROOT.rglob("*")):
        if p.is_dir() or p.suffix.lower() not in SCAN_EXT:
            continue
        rp = rel(p) if p.is_relative_to(ROOT) else str(p)
        if any(part in EXCLUDE_DIRS for part in rp.split("/")):
            continue
        # 工具临时产物（评审 agent 的 DOM 转储、Chrome 配置目录）
        if any(part.startswith("tmp-") or part.startswith("build") for part in rp.split("/")):
            continue
        if any(x in rp for x in EXCLUDE_PATH_PARTS):
            continue
        try:
            text = p.read_text(encoding="utf-8", errors="ignore")
        except Exception:
            continue
        for i, line in enumerate(text.splitlines(), 1):
            stripped = line.strip()
            if stripped.startswith(("//", "#")) and "示例:" in stripped:
                continue
            for m in ABS_PAT.finditer(line):
                raw = m.group(0)
                if URL_PAT.match(raw) or VOLUME_PAT.match(raw):
                    continue
                if any(a in raw for a in allow):
                    continue
                if any(a in line for a in allow):
                    continue
                if any(rp == f and frag in line for f, frag in per_file):
                    continue
                violations.append((rp, i, raw[:70]))

    if not violations:
        print("RELATIVE PATHS PASSED")
        return 0

    print(f"RELATIVE PATHS FAILED: {len(violations)} 处绝对路径")
    seen = set()
    for rp, ln, raw in violations:
        key = (rp, raw)
        if key in seen:
            continue
        seen.add(key)
        print(f" - {rp}:{ln}  {raw}")
        if args.fix_hint:
            print(f"   建议：改为基于 __file__/$PSScriptRoot/import.meta.url 的相对路径")
    print("\n规则：源码/脚本/配置/文档不得写盘符路径；确需外部工具路径请走环境变量。")
    return 1


if __name__ == "__main__":
    sys.exit(main())
