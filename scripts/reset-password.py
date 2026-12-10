#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""重置/创建 AcceptanceHub 账号口令（直连 SQLite，不依赖服务是否在跑）。

口令格式与后端完全一致：pbkdf2-sha256$<iterations>$<salt_hex>$<hash_hex>
  - PBKDF2-HMAC-SHA256，100000 次，16 字节随机盐，32 字节输出

用法：
  python scripts/reset-password.py --db artifacts/dev/accepthub.db --user admin --pass 293930
  python scripts/reset-password.py --db <db> --user admin --pass 293930 --role admin --create
  python scripts/reset-password.py --db <db> --list

安全说明：
  - 这是运维手段，不是「前端忘记密码」。匿名自助重置在内部系统里是安全漏洞，不做。
  - 口令只经命令行参数/环境变量传入，不写日志、不写文件。
"""
import argparse
import hashlib
import os
import secrets
import sqlite3
import sys
from pathlib import Path

ITERATIONS = 100000


def hash_password(pwd: str, iterations: int = ITERATIONS) -> str:
    salt = secrets.token_bytes(16)
    digest = hashlib.pbkdf2_hmac("sha256", pwd.encode("utf-8"), salt, iterations, dklen=32)
    return f"pbkdf2-sha256${iterations}${salt.hex()}${digest.hex()}"


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--db", required=True, help="SQLite 数据库路径（相对或绝对）")
    ap.add_argument("--user", help="用户名")
    ap.add_argument("--pass", dest="pwd", help="新口令（也可用环境变量 AH_NEW_PASS）")
    ap.add_argument("--role", default="", help="创建时指定角色：admin/qs/dev/wb/bb/client")
    ap.add_argument("--create", action="store_true", help="账号不存在时创建")
    ap.add_argument("--list", action="store_true", help="只列账号，不改")
    args = ap.parse_args()

    db = Path(args.db)
    if not db.exists():
        print(f"FAILED: 数据库不存在 {args.db}")
        return 1

    con = sqlite3.connect(str(db))
    con.row_factory = sqlite3.Row

    if args.list:
        rows = con.execute("SELECT username, role, status, COALESCE(last_login_at,'') AS last FROM app_user ORDER BY username").fetchall()
        print(f"{len(rows)} 个账号：")
        for r in rows:
            print(f"  {r['username']:<24} role={r['role']:<7} status={r['status']:<8} last_login={r['last'] or '-'}")
        con.close()
        return 0

    if not args.user:
        print("FAILED: 需要 --user")
        return 1

    pwd = args.pwd or os.environ.get("AH_NEW_PASS", "")
    if len(pwd) < 6:
        print("FAILED: 口令至少 6 位")
        return 1

    row = con.execute("SELECT id, role FROM app_user WHERE username=?", (args.user,)).fetchone()
    ph = hash_password(pwd)

    if row:
        con.execute("UPDATE app_user SET password_hash=?, password_algo='pbkdf2-sha256', must_change=0, "
                    "fail_count=0, locked_until='' WHERE id=?", (ph, row["id"]))
        # 撤销该账号所有令牌（改密后必须重新登录）
        con.execute("UPDATE api_token SET revoked_at=strftime('%Y-%m-%dT%H:%M:%fZ','now') "
                    "WHERE user_id=? AND (revoked_at IS NULL OR revoked_at='')", (row["id"],))
        con.commit()
        con.close()
        print(f"OK: 已重置 {args.user} 的口令（角色 {row['role']}），并撤销其全部令牌")
        return 0

    if not args.create:
        print(f"FAILED: 账号 {args.user} 不存在；加 --create 创建")
        con.close()
        return 1

    import uuid
    uid = "U-" + uuid.uuid4().hex[:12]
    role = args.role or "dev"
    con.execute(
        "INSERT INTO app_user(id, username, name, role, password_hash, password_algo, must_change, status, created_at, created_by) "
        "VALUES(?,?,?,?,?,'pbkdf2-sha256',0,'active',strftime('%Y-%m-%dT%H:%M:%fZ','now'),'scripts/reset-password')",
        (uid, args.user, args.user, role, ph),
    )
    # 若是 admin，顺手绑到已有项目（便于登录后立刻有数据可看）
    if role == "admin":
        proj = con.execute("SELECT id FROM project ORDER BY id LIMIT 1").fetchone()
        if proj:
            con.execute("INSERT OR IGNORE INTO project_member(id, project_id, user_id, role) VALUES(?,?,?,'owner')",
                        ("PM-" + uid, proj["id"], uid))
    con.commit()
    con.close()
    print(f"OK: 已创建 {args.user}（角色 {role}，uid {uid}）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
