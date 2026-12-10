#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""本机路径体检（方式 D / 自检）：源码或产物就在本机时，直接用路径扫描。

只读：不修改、不执行被测文件。
产出：文件清单 + 逐文件 SHA256 + 目录清单哈希 + 规则命中（含 file:line）。

用法：
  python scripts/scan-path.py --path . --out artifacts/selfcheck/report.json
  python scripts/scan-path.py --path web/src --rules secrets,net,debug
"""
import argparse
import hashlib
import json
import os
import re
import sys
from pathlib import Path

SKIP_DIRS = {"node_modules", ".git", "dist", "build", "release", ".vite", "__pycache__",
             "artifacts", ".cache", "third_party", "target", "out"}
SKIP_EXT = {".png", ".jpg", ".jpeg", ".gif", ".webp", ".ico", ".woff", ".woff2", ".ttf",
            ".zip", ".7z", ".rar", ".exe", ".dll", ".msi", ".db", ".sqlite", ".pdf",
            ".mp4", ".mp3", ".tar", ".gz", ".xlsx", ".xls", ".obj", ".pdb", ".lib", ".ilk"}
MAX_FILE_BYTES = 2 * 1024 * 1024  # 单文件超过 2MB 只记哈希不扫正文

RULES = {
    "secrets": [
        (r"(?i)(password|passwd|pwd|secret|token|api[_-]?key)\s*[:=]\s*['\"][^'\"\s]{4,}['\"]",
         "高", "疑似硬编码凭据"),
        (r"(?i)eyJ[A-Za-z0-9_\-]{10,}\.[A-Za-z0-9_\-]{10,}\.", "高", "疑似 JWT 硬编码"),
        (r"(?i)-----BEGIN (RSA |EC |OPENSSH )?PRIVATE KEY-----", "高", "私钥文件内容"),
    ],
    "net": [
        (r"http://(?!localhost|127\.0\.0\.1)[a-zA-Z0-9\.\-]+", "中", "明文 HTTP 地址（非本机）"),
        (r"localhost:\d{2,5}|127\.0\.0\.1:\d{2,5}", "低", "硬编码本机地址（部署到其他机器会失效）"),
    ],
    "debug": [
        (r"\bconsole\.(log|debug)\s*\(", "低", "遗留调试输出"),
        (r"\bdebugger\b", "中", "遗留 debugger"),
        (r"\bTODO\b|\bFIXME\b|\bXXX\b", "低", "待办标记（需确认是否有对应工单）"),
    ],
    "error": [
        (r"catch\s*\([^)]*\)\s*\{\s*\}", "中", "空 catch：静默失败，问题会被吞掉"),
        (r"(?i)\beval\s*\(", "高", "eval 执行字符串"),
        (r"v-html\s*=", "中", "v-html（XSS 放大面）"),
        (r"(?i)\b(md5|sha1)\s*\(", "中", "弱哈希算法"),
    ],
}

RULESET_NAMES = {
    "secrets": "硬编码凭据",
    "net": "地址与协议",
    "debug": "调试遗留",
    "error": "错误处理与注入面",
}


def sha256_file(p: Path) -> str:
    h = hashlib.sha256()
    with p.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def is_text(p: Path) -> bool:
    return p.suffix.lower() not in SKIP_EXT


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--path", required=True, help="被测路径（本机绝对或相对）")
    ap.add_argument("--out", default="artifacts/selfcheck/report.json")
    ap.add_argument("--rules", default="secrets,net,debug,error")
    ap.add_argument("--max-files", type=int, default=20000)
    args = ap.parse_args()

    root = Path(args.path).resolve()
    if not root.exists():
        print(f"SCAN FAILED: 路径不存在 {args.path}")
        return 1
    if not root.is_dir():
        print(f"SCAN FAILED: 需要目录，而不是文件 {args.path}")
        return 1

    active = [r.strip() for r in args.rules.split(",") if r.strip() in RULES]
    files, findings, skipped = [], [], {"size": 0, "binary": 0, "dir": 0}
    total_bytes = 0

    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = [d for d in dirnames if d not in SKIP_DIRS]
        for name in sorted(filenames):
            p = Path(dirpath) / name
            if len(files) >= args.max_files:
                break
            if p.is_symlink():
                continue
            size = p.stat().st_size
            rel = p.relative_to(root).as_posix()
            if not is_text(p):
                skipped["binary"] += 1
                continue
            if size > MAX_FILE_BYTES:
                skipped["size"] += 1
                files.append({"path": rel, "size": size, "sha256": sha256_file(p), "scanned": False})
                continue
            digest = sha256_file(p)
            total_bytes += size
            rec = {"path": rel, "size": size, "sha256": digest, "scanned": True}
            files.append(rec)

            try:
                text = p.read_text(encoding="utf-8", errors="ignore")
            except Exception:
                continue
            for rule in active:
                for pattern, sev, desc in RULES[rule]:
                    for m in re.finditer(pattern, text):
                        line_no = text.count("\n", 0, m.start()) + 1
                        snippet = text.splitlines()[line_no - 1][:160] if line_no - 1 < len(text.splitlines()) else ""
                        findings.append({
                            "rule": rule, "severity": sev, "desc": desc,
                            "file": rel, "line": line_no, "snippet": snippet.strip(),
                        })

    manifest_hash = hashlib.sha256(
        "".join(f"{f['sha256']}  {f['path']}\n" for f in sorted(files, key=lambda x: x["path"])).encode()
    ).hexdigest()

    by_sev = {"高": 0, "中": 0, "低": 0}
    for f in findings:
        by_sev[f["severity"]] = by_sev.get(f["severity"], 0) + 1

    report = {
        "mode": "D-path（本机路径自检）",
        "root": str(root),
        "readonly": True,
        "files": len(files),
        "bytes_scanned": total_bytes,
        "skipped": skipped,
        "manifest_sha256": manifest_hash,
        "findings_total": len(findings),
        "findings_by_severity": by_sev,
        "findings_by_rule": {RULESET_NAMES[r]: sum(1 for x in findings if x["rule"] == r) for r in active},
        "findings": findings[:500],
        "file_list": files if len(files) <= 2000 else files[:2000],
    }

    out = Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(report, ensure_ascii=False, indent=1), encoding="utf-8")

    print(f"路径：{root}")
    print(f"文件 {len(files)} 个（扫描 {sum(1 for f in files if f['scanned'])}）· 字节 {total_bytes:,}")
    print(f"清单哈希 manifest_sha256 = {manifest_hash[:24]}…")
    print(f"命中 {len(findings)} 处：高 {by_sev.get('高',0)} / 中 {by_sev.get('中',0)} / 低 {by_sev.get('低',0)}")
    for f in findings[:15]:
        print(f"  [{f['severity']}] {f['file']}:{f['line']}  {f['desc']}  | {f['snippet'][:70]}")
    if len(findings) > 15:
        print(f"  … 其余 {len(findings)-15} 处见报告")
    print(f"报告：{out.as_posix()}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
