-- 账号与会话（多端共用）：用户在服务端，不存浏览器
-- 设计要点：
--   1. 密码只存哈希（Argon2id 或 bcrypt cost≥12），绝不存明文/可逆加密
--   2. 登录成功签发令牌，session 表只存令牌哈希
--   3. 邀请码由管理员签发，一次性，带角色范围与有效期
--   4. 甲方（client）为只读角色，同样走服务端账号

CREATE TABLE IF NOT EXISTS app_user (
  id             TEXT PRIMARY KEY,                 -- U-0001
  username       TEXT NOT NULL,                    -- 唯一，忽略大小写
  name           TEXT NOT NULL,                    -- 显示名
  role           TEXT NOT NULL
                 CHECK (role IN ('admin','qs','dev','wb','bb','client')),
  password_hash  TEXT NOT NULL,                    -- Argon2id / bcrypt
  password_algo  TEXT NOT NULL DEFAULT 'argon2id',
  must_change    INTEGER NOT NULL DEFAULT 1,       -- 首登强制改密
  status         TEXT NOT NULL DEFAULT 'active'
                 CHECK (status IN ('active','disabled')),
  created_at     TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
  created_by     TEXT NOT NULL DEFAULT '',
  last_login_at  TEXT NOT NULL DEFAULT '',
  fail_count     INTEGER NOT NULL DEFAULT 0,       -- 连续失败次数
  locked_until   TEXT NOT NULL DEFAULT ''          -- 锁定截止时间
);
CREATE UNIQUE INDEX IF NOT EXISTS uq_user_username ON app_user(lower(username));

-- 邀请码：签字角色与甲方只读角色必须邀请制
CREATE TABLE IF NOT EXISTS invite_code (
  code        TEXT PRIMARY KEY,                    -- AH-2026
  role_scope  TEXT NOT NULL
              CHECK (role_scope IN ('admin','qs','dev','wb','bb','client')),
  issued_by   TEXT NOT NULL REFERENCES app_user(id),
  issued_at   TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
  expires_at  TEXT NOT NULL DEFAULT '',
  used_by     TEXT REFERENCES app_user(id),
  used_at     TEXT NOT NULL DEFAULT ''
);

-- 会话：多端共用同一个账号，各自签发令牌
CREATE TABLE IF NOT EXISTS session (
  id          TEXT PRIMARY KEY,
  user_id     TEXT NOT NULL REFERENCES app_user(id),
  token_hash  TEXT NOT NULL UNIQUE,                -- 只存哈希
  issued_at   TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
  expires_at  TEXT NOT NULL,
  revoked_at  TEXT NOT NULL DEFAULT '',
  client_ip   TEXT NOT NULL DEFAULT '',
  user_agent  TEXT NOT NULL DEFAULT ''
);
CREATE INDEX IF NOT EXISTS idx_session_user ON session(user_id, expires_at);

-- 登录审计（谁、何时、从哪、成功与否）
CREATE TABLE IF NOT EXISTS login_event (
  id         INTEGER PRIMARY KEY AUTOINCREMENT,
  at         TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
  username   TEXT NOT NULL,
  user_id    TEXT REFERENCES app_user(id),
  result     TEXT NOT NULL CHECK (result IN ('ok','bad_password','locked','disabled','unknown_user')),
  client_ip  TEXT NOT NULL DEFAULT '',
  user_agent TEXT NOT NULL DEFAULT ''
);
CREATE INDEX IF NOT EXISTS idx_login_event_at ON login_event(at);
