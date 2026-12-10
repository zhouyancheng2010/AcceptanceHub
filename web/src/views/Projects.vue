<template>
  <div>
    <el-alert
      v-if="workspace.source === 'local'"
      class="offline-bar"
      type="warning"
      :closable="false"
      show-icon
      title="后端不可用：本地演示数据，写操作已禁用"
      style="margin-bottom: 12px"
    />

    <div class="status-line">
      <el-tag :type="workspace.source === 'api' ? 'success' : 'warning'" effect="plain" size="small">
        数据来源：{{ workspace.source === 'api' ? '服务端' : '本地演示' }}
      </el-tag>
      <span class="status-meta">项目 {{ projects.length }} 个 · 候选 {{ candidates.length }} 个</span>
      <el-button size="small" :loading="workspace.loading" @click="refreshWorkspace">
        刷新
      </el-button>
      <span v-if="workspace.error" class="status-err">{{ workspace.error }}</span>
    </div>

    <div class="card">
      <div class="card-h">
        <b>项目列表</b>
        <span class="sub">{{ projects.length }} 个 · 单人模式下默认「我」为验收方</span>
        <span class="right">
          <el-button type="primary" size="small" :disabled="!canEdit" @click="openProjectDlg">
            <el-icon><Plus /></el-icon>新建项目
          </el-button>
        </span>
      </div>
      <el-table :data="projects" size="default">
        <el-table-column label="项目" min-width="220">
          <template #default="{ row }">
            <div style="font-weight: 600">{{ row.name }}</div>
            <div class="muted" style="font-size: 12px">{{ row.kind }}</div>
          </template>
        </el-table-column>
        <el-table-column prop="stage" label="阶段" width="90">
          <template #default="{ row }">
            <el-tag size="small" :type="row.stage === '交付中' ? 'warning' : 'info'" effect="plain">{{ row.stage }}</el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="candidate" label="当前候选" width="100" />
        <el-table-column label="覆盖率" width="150">
          <template #default="{ row }">
            <el-progress :percentage="Math.round(row.coverage * 100)" :stroke-width="8" :show-text="false" />
            <span class="muted" style="font-size: 12px">{{ Math.round(row.coverage * 100) }}%</span>
          </template>
        </el-table-column>
        <el-table-column label="P0" width="70" align="center">
          <template #default="{ row }">
            <el-tag v-if="row.p0" size="small" type="danger">{{ row.p0 }}</el-tag>
            <span v-else class="muted">0</span>
          </template>
        </el-table-column>
        <el-table-column label="能力" width="92" align="center">
          <template #default="{ row }">
            <el-button
              link
              size="small"
              :type="row.capabilities?.length ? 'primary' : 'info'"
              :title="row.capabilities?.length ? '查看已选能力（按域分组）' : '未选择能力，建议在新建时从矩阵套用'"
              @click.stop="openCapDrawer(row)"
            >
              {{ row.capabilities?.length || 0 }} 条
            </el-button>
          </template>
        </el-table-column>
        <el-table-column label="结论" width="90">
          <template #default="{ row }">
            <el-tag size="small" :type="row.blocking ? 'danger' : row.stage === '规划中' ? 'info' : 'success'" effect="plain">
              {{ row.blocking ? '阻塞' : row.stage === '规划中' ? '未体检' : '可推进' }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column label="接入 / 证据等级" width="180">
          <template #default="{ row }">
            <div>
              <el-tag v-for="m in (row.accessModes || [])" :key="m" size="small" effect="plain" style="margin-right: 4px">{{ m }}</el-tag>
              <span v-if="!(row.accessModes || []).length" class="muted" style="font-size: 12px">未登记</span>
            </div>
            <div class="muted" style="font-size: 11.5px; margin-top: 3px">
              最高 {{ capabilityBoundary(row).level }} · {{ capabilityBoundary(row).levelName }}
            </div>
          </template>
        </el-table-column>
        <el-table-column label="扩展包" width="176">
          <template #default="{ row }">
            <div class="pack-tags">
              <el-tag
                v-for="p in packTags(row)"
                :key="p.id"
                size="small"
                :type="p.id === CORE_PACK ? 'info' : 'primary'"
                effect="plain"
                class="pack-tag"
                :title="`${p.name}：点击查看该包下的能力`"
                @click.stop="openPackDrawer(row, p.id)"
              >
                {{ p.short }}
              </el-tag>
              <span v-if="!packTags(row).length" class="muted" style="font-size: 12px">—</span>
            </div>
            <div class="pack-tags-sub">
              <el-button v-if="canEdit" link size="small" type="primary" @click.stop="openPackEdit(row)">调整</el-button>
              <span class="muted" style="font-size: 11.5px">共 {{ packTags(row).length }} 个包</span>
            </div>
          </template>
        </el-table-column>
        <el-table-column label="基线" width="112" align="center">
          <template #default="{ row }">
            <el-button
              link
              size="small"
              :type="baselineCoverage(row).missing.length ? 'warning' : 'primary'"
              :title="baselineCellTitle(row)"
              @click.stop="openBaselineDrawer(row)"
            >
              {{ baselineCoverage(row).checked }} / {{ baselineCoverage(row).required }}
            </el-button>
            <div v-if="baselineCoverage(row).missing.length" class="base-miss">
              缺 {{ baselineCoverage(row).missing.length }}
            </div>
            <div v-else-if="baselineCoverage(row).required" class="muted" style="font-size: 11px">已齐</div>
          </template>
        </el-table-column>
        <el-table-column prop="note" label="说明" min-width="180" show-overflow-tooltip />
        <el-table-column label="操作" width="150" v-if="canWrite">
          <template #default="{ row }">
            <el-button size="small" text type="primary" :disabled="!canEdit" @click.stop="copyAsTemplate(row)">复制</el-button>
            <el-tooltip content="服务端 append-only，不支持删除" placement="top">
              <span class="disabled-wrap">
                <el-button size="small" text type="danger" disabled>删除</el-button>
              </span>
            </el-tooltip>
          </template>
        </el-table-column>
      </el-table>
    </div>

    <div class="card">
      <el-tabs v-model="tab">
        <el-tab-pane label="候选版本" name="cand">
          <div class="row" style="margin-bottom: 10px">
            <span class="spacer"></span>
            <el-button size="small" type="primary" v-if="canWrite" :disabled="!canEdit" @click="openCandidateDlg">
              <el-icon><Plus /></el-icon>登记候选版本
            </el-button>
          </div>
          <div class="hint" style="margin-bottom: 10px">
            一切证据的锚点：没有候选版本号，不接受任何结论。旧证据不删除，只标记「被取代」。
          </div>
          <el-table :data="candidates" size="small">
            <el-table-column prop="id" label="候选ID" width="110" />
            <el-table-column prop="version" label="版本" width="80" />
            <el-table-column label="状态" width="100">
              <template #default="{ row }">
                <el-tag size="small" :type="row.status === '冻结' ? 'success' : row.status === '草稿' ? 'info' : 'warning'" effect="plain">
                  {{ row.status }}
                </el-tag>
              </template>
            </el-table-column>
            <el-table-column label="SHA256" min-width="240">
              <template #default="{ row }"><span class="mono">{{ (row.sha || '').slice(0, 32) }}…</span></template>
            </el-table-column>
            <el-table-column prop="builtAt" label="构建时间" width="140" />
            <el-table-column prop="env" label="环境指纹" min-width="200" show-overflow-tooltip />
            <el-table-column prop="note" label="备注" min-width="180" show-overflow-tooltip />
            <el-table-column label="操作" width="150" v-if="canWrite">
              <template #default="{ row }">
                <el-button
                  v-if="row.status === '草稿'"
                  size="small"
                  text
                  type="primary"
                  :disabled="!canEdit"
                  @click.stop="doFreeze(row)"
                >
                  冻结
                </el-button>
                <el-tooltip content="服务端 append-only，不支持删除" placement="top">
                  <span class="disabled-wrap">
                    <el-button size="small" text type="danger" disabled>作废</el-button>
                  </span>
                </el-tooltip>
              </template>
            </el-table-column>
          </el-table>
        </el-tab-pane>

        <el-tab-pane label="接入方式" name="onboard">
          <el-table :data="onboard" size="small">
            <el-table-column prop="way" label="接入路径" width="140" />
            <el-table-column prop="input" label="需要提供" min-width="240" />
            <el-table-column prop="can" label="能验什么" min-width="240" />
            <el-table-column prop="limit" label="限制" min-width="200" />
          </el-table>
          <div class="hint" style="margin-top: 10px">
            无源码项目（客户只给安装包）只跑 4 类探测器，报告首页必须标注「实现层未验证」。
          </div>
        </el-tab-pane>
      </el-tabs>
    </div>

    <el-dialog v-model="dialog" title="新建项目" width="980px" top="5vh">
      <div class="dlg-body">
      <el-alert
        v-if="createError"
        type="error"
        :closable="false"
        show-icon
        :title="createError"
        style="margin-bottom: 12px"
      />
      <el-form :model="form" label-width="96px" size="default">
        <el-form-item label="项目 ID" required>
          <el-input
            v-model="form.id"
            maxlength="16"
            placeholder="大写字母开头，2–16 位，如 ENG / ACC-2"
            style="max-width: 320px"
            @input="form.id = String(form.id || '').toUpperCase()"
          />
          <div class="hint" style="font-size: 11.5px">
            落库主键，保存后不可改：大写字母开头，2–16 位，仅大写字母/数字/下划线/连字符。
          </div>
        </el-form-item>
        <el-form-item label="项目名称"><el-input v-model="form.name" placeholder="如：EngRise 英语备考系统" /></el-form-item>
        <el-form-item label="产品形态">
          <el-select v-model="form.kind" style="width: 100%">
            <el-option label="Web 后台" value="Web 后台" />
            <el-option label="桌面端" value="桌面端" />
            <el-option label="服务端 API" value="服务端 API" />
            <el-option label="服务端部署（Docker / NAS）" value="服务端部署" />
            <el-option label="CLI 工具" value="CLI 工具" />
            <el-option label="移动 App" value="移动 App" />
            <el-option label="桌面端 + Web" value="桌面端 + Web" />
          </el-select>
        </el-form-item>
        <el-form-item label="行业">
          <el-select v-model="form.industry" style="width: 100%">
            <el-option label="教育" value="教育" />
            <el-option label="通用工具" value="通用工具" />
            <el-option label="政企 OA" value="政企 OA" />
          </el-select>
        </el-form-item>
        <el-form-item label="标准包">
          <el-select v-model="form.packs" multiple style="width: 100%">
            <el-option label="企业级开发标准 V1.0.0" value="PACK-CORP-1.0.0" />
            <el-option label="行业通用功能任务矩阵 V0.1" value="PACK-IND-0.1" />
          </el-select>
        </el-form-item>
        <el-form-item label="接入方式">
          <div style="width: 100%">
            <el-checkbox-group v-model="form.accessModes" :disabled="!canEdit">
              <el-checkbox v-for="m in ACCESS_MODES" :key="m.value" :value="m.value">{{ m.label }}</el-checkbox>
            </el-checkbox-group>
            <div class="hint" style="font-size: 11.5px">
              最高证据等级 {{ boundary.level }} · {{ boundary.levelName }}；含 B 会计入「有安装包」事实。
            </div>
          </div>
        </el-form-item>
        <el-form-item label="服务端部署">
          <div class="dep-pick">
            <div class="dep-head">
              <b>部署登记（极简）</b>
              <span class="hint">
                只有「服务端部署」形态需要填；这里只登记入口命令 / 端口 / 数据路径，镜像 digest、访问地址等完整字段到「部署与入口」页补。
              </span>
              <span class="spacer"></span>
              <el-tag size="small" :type="form.kind === '服务端部署' ? 'primary' : 'info'" effect="plain">
                {{ form.kind === '服务端部署' ? '当前形态需登记' : '非服务端部署，可留空' }}
              </el-tag>
            </div>
            <div class="dep-grid">
              <el-select v-model="deployForm.mode" :disabled="!canEdit" style="width: 100%" aria-label="部署形态">
                <el-option v-for="m in DEPLOY_MODES" :key="m.value" :label="m.label" :value="m.value" />
              </el-select>
              <el-input v-model="deployForm.entryCmd" :disabled="!canEdit" placeholder="入口命令，如 docker compose -f deploy/compose.yaml up -d" />
              <el-input v-model="deployForm.port" :disabled="!canEdit" placeholder="端口，如 8080" style="max-width: 140px" />
              <el-input v-model="deployForm.dataPath" :disabled="!canEdit" placeholder="NAS 数据路径，如 /volume1/docker/acceptancehub/data" />
            </div>
            <div v-if="credHit(deployForm.entryCmd)" class="dep-warn">
              疑似明文凭据：入口命令里出现 password=/token=/PWD= 等字样，凭据必须走 .env 或环境变量。
            </div>
            <div class="hint" style="font-size: 11.5px; margin-top: 4px">
              入口命令必须唯一：部署入口不唯一 = 无法复现 = DEP-B01 未通过；凭据不得写在命令里。
            </div>
          </div>
        </el-form-item>
        <el-form-item label="扩展包">
          <div class="pack-pick">
            <div class="pack-head">
              <b>按项目开关</b>
              <span class="hint">核心包恒开；其余命中事实即推荐，可手动覆盖（关掉=本次不背这个包，避免 P0 泛滥）</span>
            </div>
            <div class="fact-grid">
              <el-checkbox
                v-for="f in FACTS"
                :key="f.id"
                class="fact-box"
                :model-value="factValue(f.id)"
                :disabled="!canEdit"
                @change="(v) => setFact(f.id, v)"
              >
                <span class="fact-label">{{ f.label }}</span>
                <span class="fact-hint">{{ f.hint }}</span>
              </el-checkbox>
            </div>
            <div class="pack-rec">
              <span>推荐启用：</span>
              <b>{{ recPacks.enabled.join(' + ') }}</b>
              <span class="hint" style="margin-left: 6px">共 {{ recPacks.enabled.length }} 个包 · 当前已选 {{ chosenPacks.length }} 个</span>
              <el-button
                v-if="hasPackOverride && canEdit"
                link
                size="small"
                type="primary"
                style="margin-left: auto"
                @click="resetPackChoice"
              >
                恢复推荐
              </el-button>
            </div>
            <div class="pack-list">
              <div
                v-for="p in PACKS"
                :key="p.id"
                class="pack-row"
                :class="{ 'is-on': packOn(p.id), 'is-core': p.id === CORE_PACK }"
              >
                <el-switch
                  :model-value="packOn(p.id)"
                  size="small"
                  :disabled="!canEdit || p.id === CORE_PACK"
                  @change="(v) => setPackOn(p.id, v)"
                />
                <div class="pack-main">
                  <div class="pack-name">
                    {{ p.name }}
                    <el-tag v-if="recPacks.enabled.includes(p.id)" size="small" type="success" effect="plain">
                      {{ p.id === CORE_PACK ? '恒开' : '推荐' }}
                    </el-tag>
                    <el-tag v-if="p.id === CORE_PACK" size="small" type="info" effect="plain">锁定</el-tag>
                    <span v-if="recPacks.reasons[p.id]" class="pack-why">
                      命中：{{ recPacks.reasons[p.id].join('、') }}
                    </span>
                  </div>
                  <div class="pack-sub">{{ p.id === CORE_PACK ? p.desc : '触发：' + packTrigger(p) }}</div>
                </div>
                <div class="pack-stat">
                  <span>{{ packStat(p.id).total }} 条</span>
                  <span class="pack-p0">P0 {{ packStat(p.id).p0 }}</span>
                </div>
              </div>
            </div>
          </div>
        </el-form-item>
        <el-form-item label="形态基线">
          <div class="base-pick">
            <div class="base-head">
              <b>形态基线</b>
              <span v-if="baselineForm" class="hint">
                {{ baselineForm }} 共 {{ baselineItems.length }} 项，其中必备 {{ baselineMustCount }} 项
              </span>
              <span v-else class="hint warn-text">该形态暂无基线</span>
              <span class="spacer"></span>
              <el-tag size="small" :type="baselineSelected.length ? 'primary' : 'info'" effect="plain">
                已选 {{ baselineSelected.length }} / 共 {{ baselineItems.length }}
              </el-tag>
            </div>
            <div class="base-actions">
              <el-button size="small" :disabled="!canEdit || !baselineItems.length" @click="selectBaselineRequired">全选必备</el-button>
              <el-button size="small" :disabled="!canEdit || !baselineItems.length" @click="selectBaselineRecommended">全选推荐</el-button>
              <el-button size="small" :disabled="!canEdit || !baselineSelected.length" @click="clearBaseline">清空</el-button>
              <span class="hint">缺失项会在项目列表「基线」列标黄，可登记为缺口。</span>
            </div>
            <div v-if="baselineItems.length" class="base-list">
              <div v-for="g in baselineGroups" :key="g.level" class="base-group">
                <div class="base-group-h">
                  <el-tag size="small" :type="levelTagType(g.level)" effect="plain">{{ g.level }}</el-tag>
                  <span class="hint">{{ g.items.length }} 项 · 已选 {{ baselineSelectedIn(g) }}</span>
                </div>
                <el-checkbox-group v-model="baselineSelected" :disabled="!canEdit" class="base-checks">
                  <el-checkbox
                    v-for="it in g.items"
                    :key="it.id"
                    :value="it.id"
                    :title="it.why || '数据未提供「为什么必须有」'"
                    class="base-check"
                  >
                    <span class="base-name">{{ it.name }}</span>
                    <span class="base-meta">{{ it.id }}<template v-if="it.why"> · {{ it.why }}</template></span>
                  </el-checkbox>
                </el-checkbox-group>
              </div>
            </div>
            <div v-else class="hint" style="padding: 8px 0">
              当前产品形态「{{ form.kind }}」在基线数据里匹配不到；可先创建项目，之后到「形态基线」页查看全部形态。
            </div>
          </div>
        </el-form-item>
        <el-form-item label="应覆盖能力">
          <div class="cap-pick">
            <div class="cap-head">
              <span>来自通用角色能力矩阵 · 共推荐 <b>{{ recommendedP0.length }}</b> 条 P0 能力</span>
              <span class="spacer"></span>
              <el-tag size="small" type="primary" effect="plain">已选 {{ selected.length }} 条</el-tag>
            </div>
            <div class="cap-actions">
              <el-button size="small" type="primary" plain :disabled="!canEdit" @click="selectAllP0">全选 P0</el-button>
              <el-button size="small" :disabled="!canEdit" @click="selectGeneralP0">只选 P0 且通用</el-button>
              <el-button size="small" :disabled="!canEdit" @click="clearP0">清空</el-button>
              <span class="hint">适用性：通用 + 与「{{ form.kind }}」匹配 + 已启用的扩展包</span>
            </div>
            <div class="cap-list">
              <el-collapse v-model="openDomains" class="cap-collapse">
                <el-collapse-item v-for="g in recommendedGroups" :key="g.domain" :name="g.domain">
                  <template #title>
                    <span class="cap-domain">{{ g.domain }}</span>
                    <span class="hint" style="margin-left: 8px">{{ g.items.length }} 条 · 已选 {{ selectedIn(g) }}</span>
                  </template>
                  <el-checkbox-group v-model="selected" :disabled="!canEdit" class="cap-checks">
                    <el-checkbox
                      v-for="it in g.items"
                      :key="it.id"
                      :value="it.id"
                      class="cap-check"
                      :title="`证据要求：${it.evidence}`"
                    >
                      <span class="cap-name">{{ it.name }}</span>
                      <span class="cap-meta">{{ it.id }} · {{ it.role }} · 判定：{{ it.method }} · 证据：{{ it.evidence }}</span>
                    </el-checkbox>
                  </el-checkbox-group>
                </el-collapse-item>
              </el-collapse>
            </div>
            <div v-if="!recommendedP0.length" class="hint" style="padding: 12px 0">
              当前产品形态下没有适用的 P0 能力，可稍后在项目「能力」列查看。
            </div>
          </div>
        </el-form-item>
      </el-form>
      <div class="hint">
        创建后必须完成「项目绑定」（选包 + 裁剪）才能生成能力矩阵；绑定冻结后换版本要走变更单。已选能力与扩展包会保存到项目上，可在列表「能力」「扩展包」列随时查看。
      </div>
      </div>
      <template #footer>
        <el-button size="small" @click="dialog = false">取消</el-button>
        <el-button type="primary" size="small" :disabled="!canEdit" @click="createProject">创建并进入绑定</el-button>
      </template>
    </el-dialog>
    <el-dialog v-model="candDlg" title="登记候选版本" width="520px">
      <el-alert type="info" :closable="false" show-icon style="margin-bottom: 12px"
        title="没有候选版本就没有证据锚点：同一个版本号不能对应两个不同的包。" />
      <el-alert
        v-if="candError"
        type="error"
        :closable="false"
        show-icon
        :title="candError"
        style="margin-bottom: 12px"
      />
      <el-form label-width="96px" size="default">
        <el-form-item label="所属项目" required>
          <el-select v-model="candForm.project" style="width: 100%">
            <el-option v-for="p in projects" :key="p.id" :label="`${p.name}（${p.id}）`" :value="p.id" />
          </el-select>
        </el-form-item>
        <el-form-item label="版本号" required>
          <el-input v-model="candForm.version" placeholder="如 1.0.1（必须与旧版本区分）" />
        </el-form-item>
        <el-form-item label="SHA256" required>
          <el-input v-model="candForm.sha" maxlength="64" placeholder="64 位十六进制，如 a91f4c2e…" />
          <div class="hint" :class="{ 'warn-text': candForm.sha && !shaValid }" style="font-size: 11.5px">
            {{ candForm.sha && !shaValid ? `SHA256 必须是 64 位十六进制（当前 ${(candForm.sha || '').length} 位）` : '前端先校验 64 位十六进制，服务端会再校验一次。' }}
          </div>
        </el-form-item>
        <el-form-item label="环境"><el-input v-model="candForm.env" /></el-form-item>
        <el-form-item label="备注"><el-input v-model="candForm.note" /></el-form-item>
      </el-form>
      <template #footer>
        <el-button size="small" @click="candDlg = false">取消</el-button>
        <el-button type="primary" size="small" :disabled="!canEdit || !shaValid" @click="createCandidate">登记</el-button>
      </template>
    </el-dialog>

    <el-drawer v-model="capDrawer" :title="capTitle" size="640px">
      <template v-if="capGroups.length">
        <div class="hint" style="margin-bottom: 12px">
          共 {{ capTotal }} 条已选能力，按「能力域」分组；级别、判定方式与证据要求来自通用角色能力矩阵。
        </div>
        <div v-for="g in capGroups" :key="g.domain" class="cap-domain-block">
          <div class="cap-domain-h">
            <b>{{ g.domain }}</b>
            <el-tag size="small" effect="plain">{{ g.items.length }} 条</el-tag>
          </div>
          <el-table :data="g.items" size="small" border>
            <el-table-column prop="name" label="能力条目" min-width="230" show-overflow-tooltip />
            <el-table-column label="级别" width="64" align="center">
              <template #default="{ row }">
                <el-tag size="small" :type="row.level === 'P0' ? 'danger' : row.level === 'P1' ? 'warning' : 'info'" effect="plain">
                  {{ row.level }}
                </el-tag>
              </template>
            </el-table-column>
            <el-table-column prop="method" label="判定方式" width="84" />
            <el-table-column prop="evidence" label="证据要求" min-width="180" show-overflow-tooltip />
          </el-table>
        </div>
      </template>
      <el-empty v-else description="未选择能力，建议在新建时从矩阵套用">
        <el-button v-if="canEdit" size="small" type="primary" @click="capDrawer = false; openProjectDlg()">
          去新建项目
        </el-button>
      </el-empty>
    </el-drawer>

    <el-drawer v-model="packDrawer" :title="packDrawerTitle" size="700px">
      <template v-if="packGroups.length">
        <div class="hint" style="margin-bottom: 12px">
          {{ packDrawerProject?.name }} 启用的「{{ packDrawerPack }}」包共 {{ packItemCount }} 条，按能力域分组；
          未启用该包时这些条目不计入 P0，但报告「未验证项」里要写明原因。
        </div>
        <div v-for="g in packGroups" :key="g.domain" class="cap-domain-block">
          <div class="cap-domain-h">
            <b>{{ g.domain }}</b>
            <el-tag size="small" effect="plain">{{ g.items.length }} 条</el-tag>
          </div>
          <el-table :data="g.items" size="small" border>
            <el-table-column prop="name" label="能力条目" min-width="230" show-overflow-tooltip />
            <el-table-column label="级别" width="64" align="center">
              <template #default="{ row }">
                <el-tag size="small" :type="row.level === 'P0' ? 'danger' : row.level === 'P1' ? 'warning' : 'info'" effect="plain">
                  {{ row.level }}
                </el-tag>
              </template>
            </el-table-column>
            <el-table-column prop="method" label="判定方式" width="84" />
            <el-table-column prop="evidence" label="证据要求" min-width="180" show-overflow-tooltip />
          </el-table>
        </div>
      </template>
      <el-empty v-else :description="packEmptyText" />
    </el-drawer>

    <el-drawer v-model="baseDrawer" :title="baseDrawerTitle" size="720px">
      <template v-if="baseProject">
        <div class="hint" style="margin-bottom: 10px">
          形态：<b>{{ baseCoverage.form || '未匹配' }}</b> · 已选 {{ baseCoverage.checked }} / {{ baseCoverage.required }}
          · 缺失 <span :class="{ 'warn-text': baseCoverage.missing.length }">{{ baseCoverage.missing.length }}</span> 项
        </div>
        <div class="base-drawer-actions">
          <el-button v-if="canEdit" size="small" :type="baseEdit ? 'info' : 'primary'" plain @click="toggleBaseEdit">
            {{ baseEdit ? '收起调整' : '调整基线' }}
          </el-button>
          <span class="hint">基线缺失不是「高级功能」，是形态天生该有的；缺失即缺口。</span>
        </div>
        <div v-if="baseEdit" class="base-edit">
          <div v-for="g in baseEditGroups" :key="g.level" class="base-group">
            <div class="base-group-h">
              <el-tag size="small" :type="levelTagType(g.level)" effect="plain">{{ g.level }}</el-tag>
              <span class="hint">{{ g.items.length }} 项</span>
            </div>
            <el-checkbox-group v-model="baseEditIds" :disabled="!canEdit" class="base-checks">
              <el-checkbox
                v-for="it in g.items"
                :key="it.id"
                :value="it.id"
                :title="it.why || '数据未提供「为什么必须有」'"
                class="base-check"
              >
                <span class="base-name">{{ it.name }}</span>
                <span class="base-meta">{{ it.id }}</span>
              </el-checkbox>
            </el-checkbox-group>
          </div>
          <div style="text-align: right; margin-top: 8px">
            <el-button size="small" type="primary" :disabled="!canEdit" @click="saveBaseEdit">保存基线</el-button>
          </div>
        </div>
        <template v-if="baseCoverage.missing.length">
          <div class="hint" style="margin: 12px 0 6px">未勾选项（{{ baseCoverage.missing.length }}）</div>
          <div v-for="it in baseCoverage.missing" :key="it.id" class="miss-row">
            <div class="miss-h">
              <el-tag size="small" :type="levelTagType(it.level)" effect="plain">{{ it.level }}</el-tag>
              <b>{{ it.name }}</b>
              <span class="mono muted">{{ it.id }}</span>
            </div>
            <div class="miss-q"><span class="miss-k">为什么必须有</span>{{ it.why || '数据未提供' }}</div>
            <div class="miss-q"><span class="miss-k">判据</span>{{ it.judge || '数据未提供' }}</div>
          </div>
        </template>
        <el-empty v-else description="该形态基线已全部勾选" :image-size="80" />
      </template>
    </el-drawer>

    <el-dialog v-model="packEditDlg" title="调整扩展包" width="620px">
      <div class="hint" style="margin-bottom: 10px">
        {{ packEditProject?.name || '项目' }}：核心包恒开；其余按事实推荐，可手动覆盖。关掉某个包 = 本次验收不检查该包，需在报告里写明理由。
      </div>
      <div class="pack-list">
        <div v-for="p in PACKS" :key="p.id" class="pack-row" :class="{ 'is-on': packEditIds.includes(p.id) }">
          <el-switch
            :model-value="packEditIds.includes(p.id)"
            size="small"
            :disabled="!canEdit || p.id === CORE_PACK"
            @change="(v) => toggleEditPack(p.id, v)"
          />
          <div class="pack-main">
            <div class="pack-name">{{ p.name }}</div>
            <div class="pack-sub">{{ p.id === CORE_PACK ? p.desc : '触发：' + packTrigger(p) }}</div>
          </div>
          <div class="pack-stat">
            <span>{{ packStat(p.id).total }} 条</span>
            <span class="pack-p0">P0 {{ packStat(p.id).p0 }}</span>
          </div>
        </div>
      </div>
      <template #footer>
        <el-button size="small" @click="packEditDlg = false">取消</el-button>
        <el-button type="primary" size="small" :disabled="!canEdit" @click="savePackEdit">保存</el-button>
      </template>
    </el-dialog>
  </div>
</template>

<script setup>
import { computed, onMounted, reactive, ref, watch } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import matrix from '@/data/role-matrix.json'
import { canWrite, effectiveRole, logAudit, notify } from '@/stores/app'
import { CORE_PACK, FACTS, PACKS, enabledPacks, packShort, recommendPacks } from '@/stores/rolepacks'
import { ACCESS_MODES, DEPLOY_MODES, capabilityBoundary, normalizeDeploy, projectFacts } from '@/stores/workspace'
import {
  SHA256_RE, addCandidate, addProject, baselineCoverage, baselineItemsForForm,
  baselineItemsForProject, cloneProject, countCapabilities, freezeCandidate,
  groupBaselineByLevel, loadWorkspace, matchBaselineForm, normalizeBaselineIds,
  saveProjectProfile, workspace,
} from '@/stores/workspace'

const projects = workspace.projects
const candidates = workspace.candidates

// 写权限 = 角色可写 + 数据源必须是服务端；离线演示时所有写按钮置灰（提示见顶部黄条）
// BB-01：项目/候选的写权限只给 admin 与 qs（黑盒/白盒/开发/甲方一律只读）。
// 服务端已强制 403，这里收敛 UI，避免"能打开表单但提交必失败"的误导。
const canEditRole = computed(() => ['admin', 'qs'].includes(effectiveRole.value))
const canEdit = computed(() => canEditRole.value && canWrite.value && workspace.source === 'api')

const tab = ref('cand')
const dialog = ref(false)
const form = reactive({
  id: '',
  name: '',
  kind: 'Web 后台',
  industry: '通用工具',
  packs: ['PACK-CORP-1.0.0'],
  accessModes: ['B', 'C'],
})
const createError = ref('')

// ---------------- 服务端部署：新建时的极简登记（DEP-B01 入口 / DEP-B06 端口 / DEP-B04 路径） ----------------
// 完整字段（镜像 tag/digest、访问地址、备注）在「部署与入口」页维护；这里只填现场最关键的三项。
const deployForm = reactive({ mode: 'docker-nas', entryCmd: '', port: '', dataPath: '' })
const CRED_RE = /(password|passwd|pwd|token|secret|api[_-]?key|access[_-]?key)\s*[=:]/i

function credHit(text) {
  return CRED_RE.test(String(text || ''))
}

function resetDeployForm() {
  const d = normalizeDeploy()
  deployForm.mode = d.mode
  deployForm.entryCmd = ''
  deployForm.port = ''
  deployForm.dataPath = ''
}

const boundary = computed(() => capabilityBoundary({ accessModes: form.accessModes }))
const candDlg = ref(false)
const candForm = reactive({ project: '', version: '', sha: '', env: 'Windows 11 / Chrome', note: '' })
const candError = ref('')

// ---------------- 数据源：API 优先 + 本地兜底 ----------------
async function refreshWorkspace() {
  await loadWorkspace()
  if (workspace.source === 'local') {
    ElMessage.warning(workspace.error || '后端不可用：已切换到本地演示数据')
  } else {
    ElMessage.success(`已从服务端刷新：项目 ${projects.length} 个 · 候选 ${candidates.length} 个`)
  }
}

onMounted(() => {
  loadWorkspace()
})

function openProjectDlg() {
  if (!canEdit.value) {
    ElMessage.warning(workspace.source === 'local' ? '后端不可用：本地演示模式下写操作已禁用' : '甲方只读：不能新建项目')
    return
  }
  createError.value = ''
  if (!form.id) form.id = suggestProjectId()
  dialog.value = true
}

/** 由项目名称猜一个合法 ID：大写字母开头，2–16 位；用户可改 */
function suggestProjectId() {
  const ascii = String(form.name || '')
    .toUpperCase()
    .replace(/[^A-Z0-9]/g, '')
  if (ascii.length >= 2) return ascii.slice(0, 12)
  return ''
}

function openCandidateDlg() {
  if (!canEdit.value) {
    ElMessage.warning(workspace.source === 'local' ? '后端不可用：本地演示模式下写操作已禁用' : '甲方只读：不能登记候选版本')
    return
  }
  candError.value = ''
  if (!candForm.project || !projects.some((p) => p.id === candForm.project)) {
    candForm.project = projects[0]?.id || ''
  }
  candDlg.value = true
}

// ---------------- 通用角色能力矩阵：P0 推荐与选择 ----------------
// 产品形态 → 可匹配的 scope 关键词；scope 为空或含「通用」的一律视为适用
const KIND_SCOPES = {
  'Web 后台': ['Web'],
  '桌面端': ['桌面端'],
  '服务端 API': ['服务端'],
  '桌面端 + Web': ['桌面端', 'Web'],
}

function scopeMatches(scope, kind) {
  const s = String(scope || '').trim()
  if (!s || s.includes('通用')) return true
  const tokens = KIND_SCOPES[kind] || String(kind || '').split(/[\s+/]+/).filter(Boolean)
  return tokens.some((t) => s.includes(t))
}

const matrixById = new Map(matrix.items.map((it) => [it.id, it]))
// 应覆盖能力跟着「已启用的扩展包」走：关掉的包不推荐它的 P0，避免 P0 一刀切（核心包恒开）
function packAllows(it) {
  if (!it.pack) return true
  const known = PACKS.find((p) => samePack(p.id, it.pack))
  if (!known) return true
  return chosenPacks.value.includes(known.id)
}
const recommendedP0 = computed(() =>
  matrix.items.filter((it) => it.level === 'P0' && scopeMatches(it.scope, form.kind) && packAllows(it)),
)
const recommendedIds = computed(() => recommendedP0.value.map((it) => it.id))
const generalP0Ids = computed(() =>
  recommendedP0.value
    .filter((it) => !String(it.scope || '').trim() || String(it.scope).includes('通用'))
    .map((it) => it.id),
)

const selected = ref([])
const openDomains = ref([])

/** 按矩阵的 8 个能力域顺序分组；未知域追加在末尾，保证老数据也能展示 */
function groupByDomain(items) {
  const buckets = new Map()
  for (const it of items) {
    if (!buckets.has(it.domain)) buckets.set(it.domain, [])
    buckets.get(it.domain).push(it)
  }
  const groups = []
  for (const d of matrix.domains) {
    if (buckets.has(d)) groups.push({ domain: d, items: buckets.get(d) })
  }
  for (const [d, list] of buckets) {
    if (!matrix.domains.includes(d)) groups.push({ domain: d, items: list })
  }
  return groups
}

const recommendedGroups = computed(() => groupByDomain(recommendedP0.value))

function selectedIn(group) {
  return group.items.filter((it) => selected.value.includes(it.id)).length
}

function selectAllP0() {
  selected.value = [...recommendedIds.value]
}

function selectGeneralP0() {
  selected.value = [...generalP0Ids.value]
}

function clearP0() {
  selected.value = []
}

// 切换产品形态后剔除不再适用的已选项，避免把不匹配的 P0 写进项目
watch(
  () => form.kind,
  () => {
    const allowed = new Set(recommendedIds.value)
    selected.value = selected.value.filter((id) => allowed.has(id))
  },
)

// 打开对话框时默认展开第一个有 P0 的能力域，避免一屏空白
watch(dialog, (open) => {
  if (!open) return
  if (!openDomains.value.length && recommendedGroups.value.length) {
    openDomains.value = [recommendedGroups.value[0].domain]
  }
})

// ---------------- 扩展包（R9–R12）：事实 → 推荐 → 用户最终选择 ----------------
// 勾选状态：undefined = 跟随推导（如项目名含「相册」自动判个人信息），true/false = 用户显式决定
const factBox = reactive({})
const packOverride = reactive({}) // 包开关的用户覆盖；undefined = 跟随推荐

const derivedFacts = computed(() => projectFacts({
  name: form.name,
  kind: form.kind,
  form: form.industry,
  accessModes: form.accessModes,
}))

function factValue(id) {
  const v = factBox[id]
  return v === undefined || v === null ? !!derivedFacts.value[id] : !!v
}

function setFact(id, v) {
  if (!canEdit.value) return
  factBox[id] = !!v
}

const dialogFacts = computed(() => {
  const f = { ...derivedFacts.value }
  for (const item of FACTS) f[item.id] = factValue(item.id)
  return f
})

// 推荐结果兜底：facts 结构脏 / 规则表缺项 / rolepacks 异常时，至少保留「核心」恒开，不白屏
const recPacks = computed(() => {
  try {
    const r = recommendPacks(dialogFacts.value)
    const enabled = Array.isArray(r?.enabled) && r.enabled.length ? r.enabled : [CORE_PACK]
    const reasons = r?.reasons && typeof r.reasons === 'object' ? r.reasons : {}
    return { enabled, reasons }
  } catch {
    return { enabled: [CORE_PACK], reasons: { [CORE_PACK]: ['所有项目必开'] } }
  }
})

/** 包的触发条件展示：新包缺 trigger 时退回 desc，再缺则显示占位，不出现 undefined */
function packTrigger(p) {
  return p?.trigger || p?.desc || '未登记触发条件'
}

function packOn(id) {
  if (id === CORE_PACK) return true
  if (typeof packOverride[id] === 'boolean') return packOverride[id]
  return recPacks.value.enabled.includes(id)
}

function setPackOn(id, v) {
  if (id === CORE_PACK || !canEdit.value) return
  packOverride[id] = !!v
}

const chosenPacks = computed(() => PACKS.filter((p) => packOn(p.id)).map((p) => p.id))
const hasPackOverride = computed(() =>
  Object.keys(packOverride).some((k) => typeof packOverride[k] === 'boolean'),
)

// 关掉某个包时，把它名下的 P0 从「应覆盖能力」已选里剔除，避免“包关了能力还留着”
watch(chosenPacks, () => {
  const allowed = new Set(recommendedIds.value)
  selected.value = selected.value.filter((id) => allowed.has(id))
})

function resetPackChoice() {
  for (const k of Object.keys(packOverride)) delete packOverride[k]
}

function resetPackForm() {
  for (const k of Object.keys(factBox)) delete factBox[k]
  for (const k of Object.keys(packOverride)) delete packOverride[k]
}

watch(dialog, (open) => { if (open) resetPackForm() })
watch(dialog, (open) => { if (open) resetDeployForm() })
watch(dialog, (open) => { if (open) { createError.value = '' } })

// ---------------- 形态基线（Form Baseline）----------------
// 形态取「产品形态」下拉值：桌面端→Windows桌面、Web 后台→Web后台、服务端 API→服务端API、CLI→CLI工具、移动端/App→移动App
const baselineForm = computed(() => matchBaselineForm(form.kind))
const baselineItems = computed(() => baselineItemsForForm(baselineForm.value))
const baselineMustCount = computed(() => baselineItems.value.filter((it) => it.level === '必备').length)
const baselineGroups = computed(() => groupBaselineByLevel(baselineItems.value))
const baselineSelected = ref([])

function defaultBaselineIds() {
  return baselineItems.value.filter((it) => it.default).map((it) => it.id)
}

function resetBaselineSelection() {
  baselineSelected.value = defaultBaselineIds()
}

function selectBaselineRequired() {
  if (!canEdit.value) return
  baselineSelected.value = baselineItems.value.filter((it) => it.level === '必备').map((it) => it.id)
}

function selectBaselineRecommended() {
  if (!canEdit.value) return
  baselineSelected.value = baselineItems.value
    .filter((it) => it.level === '必备' || it.level === '推荐')
    .map((it) => it.id)
}

function clearBaseline() {
  if (!canEdit.value) return
  baselineSelected.value = []
}

function baselineSelectedIn(group) {
  return group.items.filter((it) => baselineSelected.value.includes(it.id)).length
}

function levelTagType(level) {
  return level === '必备' ? 'danger' : level === '推荐' ? 'warning' : 'info'
}

// 切换形态/打开对话框：按新形态的 default=true 重置勾选，避免把上一个形态的 ID 带过去
watch(() => form.kind, resetBaselineSelection)
watch(dialog, (open) => { if (open) resetBaselineSelection() })

// 列表「基线」列与缺失项抽屉
const baseDrawer = ref(false)
const baseProject = ref(null)
const baseEdit = ref(false)
const baseEditIds = ref([])

const baseDrawerTitle = computed(() => `${baseProject.value?.name || '项目'} · 形态基线`)
const baseCoverage = computed(() => (
  baseProject.value
    ? baselineCoverage(baseProject.value)
    : { checked: 0, required: 0, missing: [], form: '' }
))
const baseEditGroups = computed(() => (
  baseProject.value ? groupBaselineByLevel(baselineItemsForProject(baseProject.value)) : []
))

function baselineCellTitle(row) {
  const c = baselineCoverage(row)
  if (!c.required) return '该形态暂无基线'
  return `已选 ${c.checked}/${c.required}，缺失 ${c.missing.length} 项；点击查看未勾选项`
}

function openBaselineDrawer(row) {
  baseProject.value = row
  baseEdit.value = false
  baseEditIds.value = normalizeBaselineIds(row?.baseline)
  baseDrawer.value = true
}

function toggleBaseEdit() {
  if (!canEdit.value) return
  baseEdit.value = !baseEdit.value
  baseEditIds.value = normalizeBaselineIds(baseProject.value?.baseline)
}

async function saveBaseEdit() {
  if (!canEdit.value) {
    ElMessage.warning('甲方只读：不能修改基线')
    return
  }
  const row = baseProject.value
  if (!row) return
  // 只提交该形态下真实存在的条目 id（服务端还会按 ^[A-Z]{2,6}-B\d{2,3}$ 再校验一次）
  const items = baselineItemsForProject(row)
  const valid = new Set(items.map((it) => it.id))
  const ids = items.length
    ? normalizeBaselineIds(baseEditIds.value).filter((id) => valid.has(id))
    : []
  // 落服务端：失败显示 error + fixes[0]，不假装保存成功
  const r = await saveProjectProfile(row.id, { baseline: ids })
  if (!r.ok) {
    ElMessage.error(errorText(r))
    return
  }
  const p = r.project || r.data
  const c = baselineCoverage(p)
  logAudit('调整基线', p.name, `基线 ${c.checked}/${c.required}`)
  notify('形态基线已更新', 'success', `${p.name}：已选 ${c.checked}/${c.required}，缺失 ${c.missing.length} 项`, '/projects')
  baseEdit.value = false
  ElMessage.success(`已保存到服务端：${c.checked}/${c.required}`)
}

// 包统计：优先 items[].pack（真实条目），其次 packs 汇总；两者都没有则显示「—」并降级，不报错
function normPack(v) {
  return String(v || '').replace(/\s+/g, '').replace(/包$/, '')
}

function rToken(v) {
  const m = String(v || '').match(/R\d+/)
  return m ? m[0] : ''
}

function samePack(a, b) {
  const x = normPack(a)
  const y = normPack(b)
  if (!x || !y) return false
  if (x === y) return true
  const rx = rToken(x)
  return !!rx && rx === rToken(y)
}

const packItemsMap = computed(() => {
  const items = Array.isArray(matrix.items) ? matrix.items : []
  const map = {}
  for (const p of PACKS) map[p.id] = items.filter((it) => samePack(it.pack, p.id))
  return map
})

function packMetaFromMatrix(packId) {
  // packs 兼容两种形态：对象（{ 包ID: {total,p0} }）或数组（[{id,total,p0}]）
  const raw = matrix.packs
  const list = Array.isArray(raw)
    ? raw
    : (raw && typeof raw === 'object' ? Object.entries(raw).map(([id, v]) => ({ id, ...(v || {}) })) : [])
  const hit = list.find((x) => samePack(x?.id ?? x?.pack ?? x?.name, packId))
  if (!hit) return null
  const total = hit.total ?? hit.count ?? hit.items ?? hit.abilities ?? (Array.isArray(hit.ids) ? hit.ids.length : null)
  const p0 = hit.p0 ?? hit.P0 ?? hit.p0Count ?? (Array.isArray(hit.p0Ids) ? hit.p0Ids.length : null)
  if (total == null && p0 == null) return null
  return { total: total ?? '—', p0: p0 ?? '—' }
}

const packStatMap = computed(() => {
  const map = {}
  for (const p of PACKS) {
    const items = packItemsMap.value[p.id] || []
    if (items.length) {
      map[p.id] = { total: items.length, p0: items.filter((it) => it.level === 'P0').length }
      continue
    }
    map[p.id] = packMetaFromMatrix(p.id) || { total: '—', p0: '—' }
  }
  return map
})

function packStat(id) {
  return packStatMap.value[id] || { total: '—', p0: '—' }
}

const hasMatrixPackData = computed(() =>
  PACKS.some((p) => (packItemsMap.value[p.id] || []).length > 0) ||
  (Array.isArray(matrix.packs) && matrix.packs.length > 0),
)

function packTags(row) {
  return enabledPacks(row).map((p) => ({ id: p.id, short: packShort(p.id), name: p.name }))
}

// 列表「扩展包」列：点标签看该包下的能力（按域分组）
const packDrawer = ref(false)
const packDrawerProject = ref(null)
const packDrawerPack = ref(CORE_PACK)
const packDrawerTitle = computed(() => `${packDrawerProject.value?.name || '项目'} · ${packDrawerPack.value} 包能力`)
const packItemCount = computed(() => (packItemsMap.value[packDrawerPack.value] || []).length)
const packGroups = computed(() => groupByDomain(packItemsMap.value[packDrawerPack.value] || []))
const packEmptyText = computed(() =>
  hasMatrixPackData.value
    ? '该包下暂无能力条目'
    : 'role-matrix.json 尚无 packs / items[].pack 字段：矩阵补上后此处自动出现能力条目',
)

function openPackDrawer(row, packId) {
  packDrawerProject.value = row
  packDrawerPack.value = packId
  packDrawer.value = true
}

// 项目级调整（写 project.packs，可覆盖推荐值）
const packEditDlg = ref(false)
const packEditProject = ref(null)
const packEditIds = ref([CORE_PACK])

function openPackEdit(row) {
  if (!canEdit.value) return
  packEditProject.value = row
  packEditIds.value = enabledPacks(row).map((p) => p.id)
  packEditDlg.value = true
}

function toggleEditPack(id, v) {
  if (id === CORE_PACK) return
  const set = new Set(packEditIds.value)
  if (v) set.add(id)
  else set.delete(id)
  packEditIds.value = PACKS.map((p) => p.id).filter((x) => x === CORE_PACK || set.has(x))
}

async function savePackEdit() {
  const row = packEditProject.value
  if (!row) return
  // 落服务端：扩展包是画像的一部分，刷新后必须还在（原缺陷：只活在前端内存）
  const r = await saveProjectProfile(row.id, { packs: packEditIds.value })
  if (!r.ok) {
    ElMessage.error(errorText(r))
    return
  }
  const p = r.project || r.data
  logAudit('调整扩展包', p.name, '包：' + p.packs.join('+'))
  notify('扩展包已更新', 'success', `${p.name}：${p.packs.join(' + ')}`, '/projects')
  packEditDlg.value = false
  ElMessage.success('已保存到服务端：' + p.packs.join(' + '))
}

const capDrawer = ref(false)
const capProject = ref(null)
const capTitle = computed(() => `${capProject.value?.name || '项目'} · 已选能力`)
const capTotal = computed(() => countCapabilities(capProject.value))
const capGroups = computed(() => {
  const ids = capProject.value?.capabilities || []
  return groupByDomain(ids.map((id) => matrixById.get(id)).filter(Boolean))
})

function openCapDrawer(row) {
  capProject.value = row
  capDrawer.value = true
}

// 候选 SHA256 前端校验：64 位十六进制（服务端仍会再校验一次）
const shaValid = computed(() => SHA256_RE.test(String(candForm.sha || '').trim()))

/** 统一错误文案：error + fixes[0]（契约要求可执行下一步） */
function errorText(r) {
  return [r?.error || '操作失败', r?.fixes?.[0]].filter(Boolean).join('；')
}

async function createProject() {
  createError.value = ''
  if (!canEdit.value) {
    ElMessage.warning(workspace.source === 'local' ? '后端不可用：本地演示模式下写操作已禁用' : '甲方只读：不能新建项目')
    return
  }
  const id = String(form.id || '').trim().toUpperCase()
  if (!id) {
    createError.value = '项目 ID 不能为空（大写字母开头，2–16 位，如 ENG）'
    ElMessage.warning(createError.value)
    return
  }
  if (!/^[A-Z][A-Z0-9_-]{1,15}$/.test(id)) {
    createError.value = '项目 ID 必须大写字母开头、2–16 位，仅大写字母/数字/下划线/连字符（如 ENG / ACC-2）'
    ElMessage.warning(createError.value)
    return
  }
  if (!form.name.trim()) {
    createError.value = '项目名称不能为空'
    ElMessage.warning(createError.value)
    return
  }
  const depPort = String(deployForm.port || '').trim()
  if (depPort && (!/^\d{1,5}$/.test(depPort) || Number(depPort) < 1 || Number(depPort) > 65535)) {
    createError.value = '部署端口应为 1–65535 的数字（如 8080）'
    ElMessage.warning(createError.value)
    return
  }
  const caps = [...selected.value]
  const packs = [...chosenPacks.value]
  const baseline = baselineItems.value.length ? [...baselineSelected.value] : []
  const r = await addProject({
    id,
    name: form.name.trim(),
    kind: form.kind,
    // p.form 存映射后的基线形态（如 桌面端 → Windows桌面）；原始下拉值保留在 kind
    form: baselineForm.value || form.kind,
    industry: form.industry,
    owner: '我',
    accessModes: [...form.accessModes],
    capabilities: caps,
    packs,
    baseline,
    // 服务端部署：入口命令 / 端口 / 数据路径（其余字段到「部署与入口」页补）
    deploy: {
      mode: deployForm.mode,
      entryCmd: deployForm.entryCmd,
      port: deployForm.port,
      dataPath: deployForm.dataPath,
    },
  })
  if (!r.ok) {
    createError.value = errorText(r)
    ElMessage.error(createError.value)
    return
  }
  // 项目已落库但画像 PUT 失败：不回滚，但必须说清楚（否则刷新后四项配置会“消失”）
  if (r.profileWarning) ElMessage.warning(r.profileWarning)
  const p = r.project || r.data
  logAudit('新建项目', p.name, `ID ${p.id}；基线 ${baseline.length}/${baselineItems.value.length}；包：${packs.join('+')}`)
  notify('项目已创建', 'success', `${p.name}（${p.id}），包 ${packs.join(' + ')}，已选能力 ${caps.length} 条，基线 ${baseline.length}/${baselineItems.value.length}；下一步：登记候选版本`, '/projects')
  dialog.value = false
  form.id = ''
  form.name = ''
  selected.value = []
  openDomains.value = []
  resetPackForm()
  resetBaselineSelection()
  resetDeployForm()
  ElMessage.success(`已在服务端创建：${p.id}${caps.length ? `，已写入 ${caps.length} 条能力` : ''}，基线 ${baseline.length}/${baselineItems.value.length}`)
}

async function copyAsTemplate(row) {
  let name = ''
  try {
    const r = await ElMessageBox.prompt(`以「${row.name}」为模板复制项目，请输入新项目名称：`, '复制为模板', {
      confirmButtonText: '复制',
      cancelButtonText: '取消',
      inputValue: `${row.name} - 副本`,
      inputPattern: /\S/,
      inputErrorMessage: '项目名称不能为空',
    })
    name = String(r.value || '').trim()
  } catch { return }
  if (!name) { ElMessage.warning('请填写项目名称'); return }
  const r = await cloneProject(row.id, { name })
  if (!r.ok) { ElMessage.error(errorText(r)); return }
  const p = r.project || r.data
  logAudit('复制项目', p.name, `复制自 ${row.id}；候选版本不复制（sha256 全局唯一）`)
  notify('项目已复制', 'success', `${p.name}（${p.id}）；候选版本需新构建后重新登记`, '/projects')
  ElMessage.success('已复制到服务端；候选版本需新构建后重新登记（同一 SHA256 全局只能登记一次）')
}

async function createCandidate() {
  candError.value = ''
  if (!canEdit.value) {
    ElMessage.warning(workspace.source === 'local' ? '后端不可用：本地演示模式下写操作已禁用' : '甲方只读：不能登记候选版本')
    return
  }
  if (!candForm.project) {
    candError.value = '请先选择所属项目'
    ElMessage.warning(candError.value)
    return
  }
  if (!candForm.version.trim()) {
    candError.value = '版本号不能为空'
    ElMessage.warning(candError.value)
    return
  }
  if (!shaValid.value) {
    candError.value = `SHA256 必须是 64 位十六进制（当前 ${(candForm.sha || '').trim().length} 位）`
    ElMessage.error(candError.value)
    return
  }
  const r = await addCandidate({
    project: candForm.project,
    version: candForm.version.trim(),
    sha: candForm.sha.trim(),
    env: candForm.env,
    note: candForm.note,
  })
  if (!r.ok) {
    candError.value = errorText(r)
    ElMessage.error(candError.value)
    return
  }
  logAudit('登记候选版本', r.candidate.version, 'sha=' + candForm.sha.trim().slice(0, 12) + '…')
  notify('候选版本已登记', 'success', r.candidate.version + '，请冻结后再派单', '/projects')
  candDlg.value = false
  candForm.version = ''
  candForm.sha = ''
  candForm.note = ''
  ElMessage.success('已登记到服务端')
}

async function doFreeze(row) {
  if (!canEdit.value) {
    ElMessage.warning('后端不可用：本地演示模式下写操作已禁用')
    return
  }
  const r = await freezeCandidate(row.id)
  if (!r.ok) {
    ElMessage.error(errorText(r))
    return
  }
  logAudit('冻结候选版本', row.version, row.sha ? row.sha.slice(0, 12) + '…' : '')
  ElMessage.success('已冻结：此后任何改动都必须换新版本')
}

const onboard = [
  { way: '源码仓', input: '仓库地址 + 构建脚本', can: '实现 + 产物 + 运行态', limit: '需要能构建' },
  { way: '安装包', input: 'EXE / MSI / zip', can: '安装态、卸载残留、服务注册、产物', limit: '看不见源码' },
  { way: '运行实例', input: '地址 + 账号', can: '界面、接口、行为', limit: '需要能访问' },
  { way: '离线探测器', input: '单文件探测器 + 回传证据包', can: '与在线一致（取证离线）', limit: '需人工回传' },
]
</script>

<style scoped>
.cap-pick {
  width: 100%;
  border: 1px solid var(--ah-border);
  border-radius: 8px;
  padding: 10px 12px;
  background: #fafcff;
}
.cap-head { display: flex; align-items: center; gap: 8px; margin-bottom: 8px; font-size: 12.5px; }
.cap-actions { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; margin-bottom: 8px; }
.cap-actions .hint { margin-left: auto; }
.cap-list { max-height: 360px; overflow-y: auto; padding-right: 4px; border-top: 1px solid #eef2f7; }
.cap-collapse { border-top: none; }
.cap-collapse :deep(.el-collapse-item__header) { height: 34px; line-height: 34px; font-size: 12.5px; }
.cap-collapse :deep(.el-collapse-item__content) { padding-bottom: 8px; }
.cap-domain { font-weight: 600; color: var(--ah-text); }
.cap-checks { display: flex; flex-direction: column; gap: 2px; }
.cap-check { display: flex; align-items: flex-start; width: 100%; height: auto; margin-right: 0; padding: 3px 0; }
.cap-check :deep(.el-checkbox__label) { white-space: normal; line-height: 1.45; padding-left: 8px; }
.cap-check :deep(.el-checkbox__input) { margin-top: 2px; }
.cap-name { display: block; color: var(--ah-text); font-size: 12.5px; }
.cap-meta { display: block; color: var(--ah-text-3); font-size: 11px; line-height: 1.5; }
.cap-domain-block { margin-bottom: 14px; }
.cap-domain-h { display: flex; align-items: center; gap: 8px; margin-bottom: 6px; }
.cap-domain-h b { font-size: 13px; }
/* 新建对话框：内容区可滚动，保证「扩展包」区在首屏可见 */
.dlg-body { max-height: 80vh; overflow-y: auto; padding-right: 6px; }
/* 扩展包：事实勾选 + 推荐 + 包开关 */
.pack-pick {
  width: 100%;
  border: 1px solid var(--ah-border);
  border-radius: 8px;
  padding: 10px 12px;
  background: #fafcff;
}
.pack-head { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; margin-bottom: 8px; font-size: 12.5px; }
.pack-head .hint { font-size: 11.5px; }
.fact-grid { display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 0 12px; }
.fact-box { display: flex; align-items: flex-start; width: 100%; height: auto; margin-right: 0; padding: 2px 0; }
.fact-box :deep(.el-checkbox__label) { white-space: normal; line-height: 1.35; padding-left: 8px; }
.fact-box :deep(.el-checkbox__input) { margin-top: 2px; }
.fact-label { display: block; font-size: 12.5px; color: var(--ah-text); }
.fact-hint { display: block; font-size: 11px; color: var(--ah-text-3); }
.pack-rec {
  display: flex; align-items: center; gap: 4px; flex-wrap: wrap;
  margin: 8px 0 6px; padding: 6px 10px;
  background: #fff8e6; border: 1px solid #ffe2a8; border-radius: 6px;
  font-size: 12.5px;
}
.pack-rec b { color: #b26a00; }
.pack-list { border-top: 1px solid #eef2f7; }
.pack-row {
  display: flex; align-items: flex-start; gap: 10px;
  padding: 7px 2px; border-bottom: 1px dashed #eef2f7;
}
.pack-row.is-core { background: #f7f9fc; }
.pack-main { flex: 1; min-width: 0; }
.pack-name {
  display: flex; align-items: center; gap: 6px; flex-wrap: wrap;
  font-size: 12.5px; font-weight: 600; color: var(--ah-text);
}
.pack-why { font-weight: 400; font-size: 11px; color: #b26a00; }
.pack-sub { font-size: 11px; color: var(--ah-text-3); line-height: 1.45; margin-top: 1px; }
.pack-stat { width: 104px; flex: none; text-align: right; font-size: 11.5px; color: var(--ah-text-3); line-height: 1.5; }
.pack-stat .pack-p0 { display: block; color: #c45656; }
.pack-tags { display: flex; flex-wrap: wrap; gap: 3px; }
.pack-tag { cursor: pointer; }
.pack-tags-sub { display: flex; align-items: center; gap: 8px; margin-top: 3px; }
/* 形态基线：新建对话框 */
.base-pick {
  width: 100%;
  border: 1px solid var(--ah-border);
  border-radius: 8px;
  padding: 10px 12px;
  background: #fafcff;
}
.base-head { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; margin-bottom: 8px; font-size: 12.5px; }
.base-head .hint { font-size: 11.5px; }
.base-actions { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; margin-bottom: 6px; }
.base-actions .hint { margin-left: auto; font-size: 11.5px; }
.base-list { max-height: 250px; overflow-y: auto; padding-right: 4px; border-top: 1px solid #eef2f7; }
.base-group { padding-top: 6px; }
.base-group-h { display: flex; align-items: center; gap: 8px; margin-bottom: 2px; }
.base-checks { display: flex; flex-direction: column; gap: 0; }
.base-check { display: flex; align-items: flex-start; width: 100%; height: auto; margin-right: 0; padding: 2px 0; }
.base-check :deep(.el-checkbox__label) { white-space: normal; line-height: 1.45; padding-left: 8px; }
.base-check :deep(.el-checkbox__input) { margin-top: 2px; }
.base-name { display: block; color: var(--ah-text); font-size: 12.5px; }
.base-meta { display: block; color: var(--ah-text-3); font-size: 11px; line-height: 1.5; }
.base-miss { font-size: 11px; color: #b26a00; line-height: 1.4; }
.warn-text { color: #b26a00; }
/* 形态基线：抽屉 */
.base-drawer-actions { display: flex; align-items: center; gap: 10px; flex-wrap: wrap; }
.base-drawer-actions .hint { font-size: 11.5px; }
.base-edit { margin: 10px 0 4px; padding: 8px 10px; border: 1px dashed #d9e2ef; border-radius: 6px; background: #fafcff; max-height: 300px; overflow-y: auto; }
.miss-row { padding: 8px 0; border-bottom: 1px dashed #eef2f7; }
.miss-h { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; font-size: 13px; }
.miss-q { margin-top: 4px; font-size: 12px; color: var(--ah-text-2); line-height: 1.55; }
.miss-k { display: inline-block; min-width: 76px; color: var(--ah-text-3); }
/* 服务端部署：新建对话框极简登记 */
.dep-pick {
  width: 100%;
  border: 1px solid var(--ah-border);
  border-radius: 8px;
  padding: 10px 12px;
  background: #fafcff;
}
.dep-head { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; margin-bottom: 8px; font-size: 12.5px; }
.dep-head .hint { font-size: 11.5px; flex: 1; min-width: 180px; }
.dep-grid { display: grid; grid-template-columns: 210px 1fr 140px 1fr; gap: 8px; align-items: center; }
.dep-warn {
  margin-top: 8px; padding: 6px 10px; font-size: 11.5px; line-height: 1.6;
  color: #8a5a00; background: #fff8e6; border-left: 3px solid #e6a23c; border-radius: 4px;
}
/* 顶部数据源状态行：来源 / 项目数 / 候选数 / 刷新 */
.status-line {
  display: flex; align-items: center; gap: 10px; flex-wrap: wrap;
  margin-bottom: 12px; padding: 8px 12px;
  background: #fff; border: 1px solid var(--ah-border); border-radius: 8px;
  font-size: 12.5px;
}
.status-meta { color: var(--ah-text-2); }
.status-err { color: #b26a00; font-size: 12px; line-height: 1.5; }
/* append-only 删除按钮：disabled 的 el-button 不派发鼠标事件，用 span 承接 tooltip */
.disabled-wrap { display: inline-block; cursor: not-allowed; }
.disabled-wrap :deep(.el-button) { pointer-events: none; }
</style>
