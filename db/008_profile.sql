-- 008_profile.sql —— 项目画像（扩展包 / 形态基线 / 能力选择 / 部署登记）
--
-- 依据：
--   * docs/企业级开发标准_模版_V1.0.0.md §2（功能与 UI：项目配置必须可持久、刷新不丢）
--   * docs/企业级开发标准_模版_V1.0.0.md §5（测试验收：写操作必须落审计链）
--   * docs/企业级开发标准_模版_V1.0.0.md §13（相对路径；本文件不含任何磁盘路径）
--
-- 背景：这四项原先只活在前端内存里，硬刷新即回默认（黑盒/白盒都登记了该缺陷）。
-- 本迁移把它们落到服务端，接口语义见 server/api_profile.cpp。
--
-- 范围：只新建 project_profile 一张表；不改 001~007 已有表、列与索引。
-- 幂等：IF NOT EXISTS + 可重复执行（服务端每类迁移脚本都会重跑）。
-- 取值约束：
--   * packs_json      : JSON 数组，元素 ∈ {核心,合规与隐私,无障碍,平台生态,独立QA,维护迁移}，且必须含「核心」
--   * baseline_json   : JSON 数组，元素匹配 ^[A-Z]{2,6}-B\d{2,3}$（如 WIN-B01 / WEB-B02）
--   * capabilities_json: JSON 数组，元素为能力条目 key
--   * deploy_json     : JSON 对象（部署形态 / 入口命令 / 端口 / 数据路径 / 访问地址 …）
--   以上语义在应用层强制（api_profile.cpp），避免改表结构时迁移困难；
--   表上只做「非空 + 必须是 JSON 数组/对象形状」的兜底（见 trg_* 触发器）。

PRAGMA foreign_keys = ON;

-- ------------------------------------------------------------------ 项目画像
CREATE TABLE IF NOT EXISTS project_profile (
  project_id        TEXT PRIMARY KEY REFERENCES project(id),
  packs_json        TEXT NOT NULL DEFAULT '[]',        -- 扩展包 id 数组
  baseline_json     TEXT NOT NULL DEFAULT '[]',        -- 形态基线条目 id 数组
  capabilities_json TEXT NOT NULL DEFAULT '[]',        -- 能力条目 key 数组
  deploy_json       TEXT NOT NULL DEFAULT '{}',        -- 部署登记（环境/地址/入口）
  updated_at        TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
  updated_by        TEXT NOT NULL DEFAULT ''
);

-- 兜底：四列必须是非空文本，且形状是 JSON 数组 / 对象。
-- 应用层已经校验过；这里再拦一层，防止手工 UPDATE 写进不可解析的文本。
CREATE TRIGGER IF NOT EXISTS trg_profile_json_shape_ins
BEFORE INSERT ON project_profile
BEGIN
  SELECT RAISE(ABORT, 'project_profile: packs/baseline/capabilities 必须是 JSON 数组文本')
  WHERE substr(NEW.packs_json, 1, 1) <> '['
     OR substr(NEW.baseline_json, 1, 1) <> '['
     OR substr(NEW.capabilities_json, 1, 1) <> '[';
  SELECT RAISE(ABORT, 'project_profile: deploy_json 必须是 JSON 对象文本')
  WHERE substr(NEW.deploy_json, 1, 1) <> '{';
END;

CREATE TRIGGER IF NOT EXISTS trg_profile_json_shape_upd
BEFORE UPDATE ON project_profile
BEGIN
  SELECT RAISE(ABORT, 'project_profile: packs/baseline/capabilities 必须是 JSON 数组文本')
  WHERE substr(NEW.packs_json, 1, 1) <> '['
     OR substr(NEW.baseline_json, 1, 1) <> '['
     OR substr(NEW.capabilities_json, 1, 1) <> '[';
  SELECT RAISE(ABORT, 'project_profile: deploy_json 必须是 JSON 对象文本')
  WHERE substr(NEW.deploy_json, 1, 1) <> '{';
END;

-- 反查「最近被谁改过」（审计/运维用；主键已覆盖按项目查）
CREATE INDEX IF NOT EXISTS idx_profile_updated ON project_profile(updated_at DESC);

-- 文件结束：本迁移不改 001 的 project/candidate，也不给已有表加列。
