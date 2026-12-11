#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""检查交付物签名状态（自签名预期为 UnknownError）。

实现说明：把 PowerShell 脚本写成临时 .ps1 再执行，避免 python -c / format 的引号地狱
（之前用内联字符串时 $s.Status 一直被 shell 吃掉，误报"未签名"）。

用法：
  python scripts/check-signatures.py
  python scripts/check-signatures.py --json
退出码：0 = 应签名文件均已签；1 = 有未签名
"""
import glob
import json
import pathlib
import subprocess
import sys
import tempfile

PS_TEMPLATE = r"""
$ErrorActionPreference = 'Stop'
$files = @({files})
$out = @()
foreach ($f in $files) {
  if (-not (Test-Path -LiteralPath $f)) { continue }
  $s = Get-AuthenticodeSignature -FilePath $f
  $thumb = ''
  $subject = ''
  if ($s.SignerCertificate) {
    $thumb = $s.SignerCertificate.Thumbprint
    $subject = $s.SignerCertificate.Subject
  }
  $out += [pscustomobject]@{
    file = (Split-Path $f -Leaf)
    status = [string]$s.Status
    thumbprint = $thumb
    subject = $subject
  }
}
$out | ConvertTo-Json -Compress
"""


def collect_targets():
    t = ["server/build/accepthub-server.exe"]
    t += sorted(glob.glob("artifacts/dist/*.exe"))
    t += sorted(glob.glob("artifacts/dist/*.msi"))
    return [p for p in t if pathlib.Path(p).exists()]


def query(targets):
    files = ",".join("'" + str(t).replace("'", "''") + "'" for t in targets)
    script = PS_TEMPLATE.replace("{files}", files)
    with tempfile.NamedTemporaryFile("w", suffix=".ps1", delete=False, encoding="utf-8") as fh:
        fh.write(script)
        path = fh.name
    try:
        out = subprocess.run(
            ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", path],
            capture_output=True, text=True, encoding="utf-8", errors="replace")
    finally:
        pathlib.Path(path).unlink(missing_ok=True)
    raw = (out.stdout or "").strip()
    if not raw:
        return []
    data = json.loads(raw)
    return data if isinstance(data, list) else [data]


def main() -> int:
    targets = collect_targets()
    rows = query(targets)

    if "--json" in sys.argv:
        # 只输出 JSON（调用方要能直接 json.loads），摘要行留给非 json 模式
        print(json.dumps(rows, ensure_ascii=False))
        return 0 if not [r for r in rows if r["status"] in ("NotSigned", "Unknown", "")] else 1
    else:
        print("签名状态（自签名 → 本机显示 UnknownError 属正常）\n")
        print(f"{'文件':<62} {'状态':<14} 指纹")
        print("-" * 112)
        for r in rows:
            print(f"{r['file']:<62} {r['status']:<14} {r['thumbprint'] or '—'}")

    bad = [r for r in rows if r["status"] in ("NotSigned", "Unknown", "")]
    if bad:
        print(f"\nSIGNATURES FAILED: {len(bad)} 个文件未签名")
        return 1
    print(f"\nSIGNATURES OK（{len(rows)} 个文件均已签名）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
