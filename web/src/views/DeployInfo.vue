<template>
  <div class="deploy-page">
    <!-- 政策句：必须常驻显示，不做可关闭 -->
    <el-alert
      class="policy"
      type="warning"
      :closable="false"
      show-icon
      title="部署入口不唯一 = 无法复现 = DEP-B01 未通过；凭据不得写在命令里"
      description="本页登记现场真实的部署方式：一条入口命令、固定的镜像 tag/digest、NAS 路径与端口。登记不完整时按红字提示处理，不得在验收报告里写成「已通过」。"
    />

    <div class="card top-card">
      <div class="card-h">
        <b>部署与入口</b>
        <span class="sub">DEP-B01 单一部署入口 · DEP-B25 部署入口与状态在系统内可见</span>
        <span class="right">
          <el-select
            v-model="projectId"
            size="small"
            style="width: 280px"
            placeholder="选择项目"
            :disabled="!projects.length"
            aria-label="选择项目"
          >
            <el-option v-for="p in projects" :key="p.id" :label="p.name" :value="p.id" />
          </el-select>
        </span>
      </div>

      <div v-if="current" class="status-row">
        <el-tag size="small" type="primary" effect="plain">部署形态：{{ modeLabel }}</el-tag>
        <el-tag size="small" :type="health.type" effect="plain">健康状态：{{ health.text }}</el-tag>
        <el-tag size="small" :type="gaps.length ? 'warning' : 'success'" effect="plain">
          登记完整度 {{ filledCount }} / 6 项
        </el-tag>
        <span class="hint">数据随项目保存在本机（localStorage），刷新不丢；甲方只读时不可修改。</span>
      </div>
      <div v-else class="hint">还没有项目：先到「项目与候选」新建项目，再回到本页登记部署信息。</div>
    </div>

    <!-- 登录链路诊断：把「后端未启动」拆成可定位的证据；只做诊断请求，不改业务登录 -->
    <div class="card diag-card">
      <div class="card-h">
        <b>登录链路诊断</b>
        <span class="sub">只读诊断 · 不改业务登录 · 对应 DEP-B28 / B30 / B32</span>
        <span class="right">
          <el-tag size="small" :type="diagVerdict.tone" effect="plain">{{ diagVerdict.text }}</el-tag>
          <el-tag v-if="!canWrite" size="small" type="info" effect="plain">甲方只读：按钮禁用</el-tag>
          <el-button size="small" text :disabled="!canWrite || diagBusy" @click="resetDiag">清空结果</el-button>
        </span>
      </div>

      <div class="diag-policy">
        <span class="diag-policy-k">政策</span>
        登录失败不等于后端未启动：必须先区分
        <b>网络 / 反代 / 后端 / 契约 / 账号</b>
        五类原因，再决定查哪一层；本区只发探针请求，不写业务数据。
      </div>

      <div class="diag-grid">
        <!-- 1) 当前 API 基地址 -->
        <section class="diag-sec">
          <div class="diag-h">1 · 当前 API 基地址</div>
          <div class="diag-kv">
            <span class="k">生效基地址</span>
            <span class="v mono strong">{{ diagBase.apiBaseDisplay }}</span>
          </div>
          <div class="diag-kv">
            <span class="k">来源</span>
            <span class="v">{{ diagBase.source }}</span>
          </div>
          <div class="diag-kv">
            <span class="k">location.origin</span>
            <span class="v mono">{{ diagBase.origin || '（无 window.location）' }}</span>
          </div>
          <div class="diag-kv">
            <span class="k">location.protocol</span>
            <span class="v mono">{{ diagBase.protocol || '—' }}</span>
          </div>
          <div class="diag-kv">
            <span class="k">探测基地址</span>
            <el-input
              v-model="probeBaseInput"
              size="small"
              :disabled="!canWrite"
              placeholder="留空 = 同源；也可填 http://NAS_IP:8080 直连后端"
              aria-label="探测基地址"
            />
          </div>
          <div class="diag-url mono">→ {{ healthProbeUrl }}</div>
          <div v-if="diagBase.notes.length" class="diag-note">{{ diagBase.notes.join('；') }}</div>
        </section>

        <!-- 2) 本机残留键 -->
        <section class="diag-sec">
          <div class="diag-h">
            2 · 本机残留（localStorage 含 api 的键）
            <span class="spacer"></span>
            <span class="diag-count">扫描 {{ diagKeys.total || diagKeys.scanned }} 项 · 命中 {{ diagKeys.hits.length }}</span>
          </div>
          <div v-if="diagKeys.error" class="diag-bad">{{ diagKeys.error }}</div>
          <div v-else-if="!diagKeys.hits.length" class="diag-ok">
            未命中：没有残留的 apiBase 覆盖本页请求（部署后仍建议清一次浏览器存储）。
          </div>
          <template v-else>
            <div class="diag-keys">
              <div v-for="h in diagKeys.hits" :key="h.key" class="diag-key">
                <div class="diag-key-h">
                  <span class="mono">{{ h.key }}</span>
                  <el-tag size="small" type="warning" effect="plain">残留</el-tag>
                  <span v-if="h.localAddr" class="diag-bad">指向 localhost / 127.0.0.1</span>
                  <span class="spacer"></span>
                  <span
                    class="diag-mini"
                    :class="{ 'is-off': !canWrite }"
                    role="button"
                    :tabindex="canWrite ? 0 : -1"
                    :title="canWrite ? '把这个值填进探测基地址，复现现场误判' : '甲方只读：不可操作'"
                    @click="useResidual(h)"
                    @keydown.enter="useResidual(h)"
                  >用它探测</span>
                </div>
                <div class="mono diag-key-v">{{ h.value || '（空值）' }}</div>
              </div>
            </div>
            <div class="diag-key-actions">
              <el-button size="small" type="warning" plain :disabled="!canWrite" @click="clearResidual">
                清除并重载
              </el-button>
              <span class="diag-note">
                这些键当前不被 web/src/api/auth.js 读取；历史版本/其他模块若读取，会用旧地址覆盖当前部署地址，导致登录请求根本没发到新后端。
              </span>
            </div>
          </template>
        </section>
      </div>

      <div class="diag-grid two">
        <!-- 3) 健康探测 -->
        <section class="diag-sec">
          <div class="diag-h">
            3 · 健康探测（带耗时）
            <span class="spacer"></span>
            <el-button size="small" :disabled="!canWrite || diagBusy" :loading="diagHealth.busy" @click="runHealthOnce">
              测一次 health
            </el-button>
            <el-button size="small" type="primary" plain :disabled="!canWrite || diagBusy" :loading="diagHealth.busy" @click="runHealthSeries">
              连测 5 次
            </el-button>
          </div>
          <div class="diag-rule">
            判定：<b>&gt; 2500ms</b> 标黄「前端若用 2.5s 超时会误判未启动」；失败标红并显示错误类型
            （TypeError=网络/SSL，404=路径，502=网关，超时=AbortError）。
          </div>

          <div v-if="diagHealth.busy && diagHealth.progress" class="diag-progress">
            正在连续探测 {{ diagHealth.progress }} …
          </div>
          <div v-if="diagHealth.summary" class="diag-sum">
            <el-tag size="small" :type="diagHealth.summary.failed ? 'danger' : 'success'" effect="plain">
              成功 {{ diagHealth.summary.ok }} / {{ diagHealth.summary.count }}
            </el-tag>
            <span>最慢 <b>{{ diagHealth.summary.max }}ms</b></span>
            <span>平均 {{ diagHealth.summary.avg }}ms</span>
            <span :class="{ 'diag-warn': diagHealth.summary.slow }">慢于 2500ms：{{ diagHealth.summary.slow }} 次</span>
          </div>

          <table v-if="diagHealth.rows.length" class="diag-table diag-table-health">
            <thead>
              <tr><th>#</th><th>耗时</th><th>结果</th><th>判定</th></tr>
            </thead>
            <tbody>
              <tr v-for="(row, i) in diagHealth.rows" :key="i">
                <td>{{ i + 1 }}</td>
                <td class="mono" :class="{ 'diag-warn': row.res.elapsedMs > SLOW_HEALTH_MS }">{{ row.res.elapsedMs }}ms</td>
                <td class="mono" :class="{ 'diag-bad': row.res.errorName || row.res.status !== 200 }">
                  {{ row.res.errorName || ('HTTP ' + row.res.status) }}
                </td>
                <td>
                  <el-tag size="small" :type="row.judge.tone" effect="plain">{{ row.judge.catLabel }}</el-tag>
                  <span class="diag-verdict">{{ row.judge.verdict }}</span>
                </td>
              </tr>
            </tbody>
          </table>
          <div v-else-if="!diagHealth.busy" class="diag-empty">
            未测：点「测一次 health」或「连测 5 次」，采集真实耗时与错误类型；不要用一句「后端未启动」代替证据。
          </div>

          <div v-if="diagHealth.last" class="diag-action">
            <b>下一步：</b>{{ diagHealth.last.judge.action }}
          </div>
        </section>

        <!-- 4) 登录请求诊断 -->
        <section class="diag-sec">
          <div class="diag-h">4 · 登录请求诊断（不提交真实密码）</div>
          <div class="diag-formrow">
            <el-input
              v-model="diagLogin.account"
              size="small"
              :disabled="!canWrite"
              placeholder="账号，如 admin（不需要密码）"
              aria-label="账号"
              @keyup.enter="runLoginProbe"
            />
            <el-button size="small" type="primary" plain :disabled="!canWrite || diagBusy" :loading="diagLogin.busy" @click="runLoginProbe">
              只测登录接口连通性
            </el-button>
          </div>
          <div class="diag-note">
            只发 <span class="mono">POST {{ apiPrefix }}/auth/login</span>，body
            <span class="mono">{{ loginProbeBody }}</span>；故意用错误口令，不读取、不保存真实密码。
            注意：这仍是一次失败登录，若后端有「连续失败锁定」，请用测试账号探测。
          </div>

          <div v-if="diagLogin.result" class="diag-result">
            <div class="diag-res-h">
              <el-tag size="small" :type="diagLogin.result.judge.tone" effect="dark">{{ diagLogin.result.judge.catLabel }}</el-tag>
              <span class="mono">{{ diagLogin.result.res.errorName || ('HTTP ' + diagLogin.result.res.status) }}</span>
              <span class="mono">{{ diagLogin.result.res.elapsedMs }}ms</span>
              <span class="spacer"></span>
              <span class="mono diag-url">{{ diagLogin.result.url }}</span>
            </div>
            <div class="diag-verdict2">{{ diagLogin.result.judge.verdict }}</div>
            <div class="diag-action"><b>下一步该查：</b>{{ diagLogin.result.judge.action }}</div>
            <pre class="diag-body mono">{{ bodyText(diagLogin.result.res) }}</pre>
          </div>
          <div v-else-if="!diagLogin.busy" class="diag-empty">
            未测：输入账号后点「只测登录接口连通性」。200 + 账号不存在 → 查注册链路；200 + 密码错误 → 链路通。
          </div>
        </section>
      </div>

      <!-- 5) 契约自检 -->
      <section class="diag-sec diag-full">
        <div class="diag-h">
          5 · 契约自检（编码格式）
          <span class="spacer"></span>
          <el-button size="small" :disabled="!canWrite || diagBusy" :loading="diagContract.busy" @click="runContractProbe">
            测 form-urlencoded 注册
          </el-button>
        </div>
        <div class="diag-rule">
          若 <span class="mono">register</span> 只接受 <span class="mono">application/x-www-form-urlencoded</span>，而前端发 JSON，
          服务端会把 body 当空表单 → 返回「用户名至少 2 个字符」这类驴唇不对马嘴的错误。
          探针名固定 <span class="mono">{{ probeAccount }}</span>（失败无副作用；成功会创建账号，需让后端删除）。
        </div>

        <div v-if="diagContract.rows.length" class="diag-contract">
          <div v-for="row in diagContract.rows" :key="row.kind" class="diag-cmp">
            <div class="diag-cmp-h">
              <b>{{ row.label }}</b>
              <el-tag size="small" :type="row.judge.tone" effect="plain">{{ row.judge.catLabel }}</el-tag>
              <span class="mono">{{ row.res.errorName || ('HTTP ' + row.res.status) }}</span>
              <span class="mono">{{ row.res.elapsedMs }}ms</span>
              <span class="spacer"></span>
              <span class="mono diag-url">{{ row.contentType }}</span>
            </div>
            <div class="diag-cmp-body mono" :title="row.body">{{ row.body }}</div>
            <div class="diag-verdict2">{{ row.judge.verdict }}</div>
            <div class="diag-action">{{ row.judge.action }}</div>
            <pre class="diag-body mono small">{{ bodyText(row.res) }}</pre>
          </div>
        </div>
        <div v-if="diagContract.created.length" class="diag-warnbox">
          已创建探针账号：<span class="mono">{{ diagContract.created.join('、') }}</span> —— 请在后端删除，避免污染账号表。
        </div>
        <div v-else-if="!diagContract.rows.length && !diagContract.busy" class="diag-empty">
          未测：对比「前端当前 JSON」与「form-urlencoded」两次响应，即可判定是编码契约问题，还是账号本身的问题。
        </div>
      </section>

      <!-- 五类判定表（速查，不代替实测） -->
      <section class="diag-sec diag-full">
        <div class="diag-h">五类错误的判定表（诊断速查）</div>
        <div class="diag-cats">
          <div v-for="c in CATEGORY_ROWS" :key="c.cat" class="diag-cat">
            <div class="diag-cat-h">
              <el-tag size="small" :type="c.tone" effect="plain">{{ c.label }}</el-tag>
              <span class="diag-cat-m">{{ c.meaning }}</span>
            </div>
            <div class="diag-cat-e mono">{{ c.evidence }}</div>
            <div class="diag-cat-a">→ {{ c.action }}</div>
          </div>
        </div>
        <div class="diag-foot">
          判定用实测替换猜测：本次证据只覆盖本浏览器 + 当前探测基地址；报告里不得把「未测」写成「通过」，也不得把任意失败统一写成「后端未启动」（DEP-B32）。
        </div>
      </section>
    </div>

    <template v-if="current">
      <!-- 一、部署入口 -->
      <div class="card">
        <div class="card-h">
          <b>部署入口</b>
          <span class="sub">一条命令起全部 · 缺项按红字提示补齐</span>
          <span class="right">
            <el-button v-if="canWrite" size="small" type="primary" plain @click="openEdit">编辑</el-button>
            <el-tag v-else size="small" type="info" effect="plain">甲方只读</el-tag>
          </span>
        </div>

        <div class="entry-box" :class="{ 'is-missing': !deploy.entryCmd }">
          <div class="entry-main">
            <div class="entry-k">入口命令（DEP-B01 唯一入口）</div>
            <div class="entry-v mono">{{ deploy.entryCmd || '未登记入口命令' }}</div>
          </div>
          <el-button
            size="small"
            :disabled="!deploy.entryCmd || !canWrite"
            :title="canWrite ? '复制入口命令' : '甲方只读：不可复制'"
            @click="copyText(deploy.entryCmd, '入口命令')"
          >
            <el-icon><DocumentCopy /></el-icon>复制
          </el-button>
        </div>
        <div v-if="!deploy.entryCmd" class="err-line">未登记入口命令（DEP-B01 不满足）</div>
        <div v-else-if="credHit(deploy.entryCmd)" class="warn-line">
          疑似明文凭据：入口命令里出现 password=/token=/PWD= 等字样。凭据必须走 .env 或环境变量，不能写在命令里。
        </div>

        <div class="kv-grid">
          <div class="kv">
            <span class="k">镜像 tag</span>
            <span class="v mono" :class="{ bad: !deploy.imageTag }">{{ deploy.imageTag || '未登记镜像 tag（DEP-B03 不满足）' }}</span>
          </div>
          <div class="kv">
            <span class="k">镜像 digest</span>
            <span class="v mono" :class="{ bad: !deploy.imageDigest }">{{ deploy.imageDigest || '未登记 digest（DEP-B03 不满足）' }}</span>
          </div>
        </div>

        <div class="kv-grid three">
          <div class="kv">
            <span class="k">NAS 数据路径</span>
            <span class="v mono" :class="{ bad: !deploy.dataPath }">{{ deploy.dataPath || '未登记数据路径（DEP-B04 不满足）' }}</span>
          </div>
          <div class="kv">
            <span class="k">端口</span>
            <span class="v mono" :class="{ bad: !deploy.port }">{{ deploy.port || '未登记端口（DEP-B06 不满足）' }}</span>
          </div>
          <div class="kv">
            <span class="k">访问地址</span>
            <span class="v mono" :class="{ bad: !deploy.url }">{{ deploy.url || '未登记访问地址（DEP-B26 不满足）' }}</span>
          </div>
        </div>

        <div v-if="deploy.notes" class="notes">
          <span class="k">备注</span>{{ deploy.notes }}
        </div>
      </div>

      <!-- 二、部署自检清单 -->
      <div class="card">
        <div class="card-h">
          <b>部署自检清单</b>
          <span class="sub">
            form-baseline.json · form=服务端部署 · level=必备 · 共 {{ items.length }} 条
          </span>
          <span class="right">
            <el-tag size="small" :type="verifiedCount >= items.length && items.length ? 'success' : 'warning'" effect="plain">
              已验证 {{ verifiedCount }} / 必备 {{ items.length }}
            </el-tag>
          </span>
        </div>

        <div class="check-tip">
          勾选 = 人工确认「该条已在 NAS 上验证过」；勾选记录写入本机 localStorage（key:
          <span class="mono">ah.deployChecks.v1</span>，按项目 + 条款存储）。系统不代替人判定，未勾选一律显示「待验证」。
        </div>

        <div v-if="!items.length" class="hint pad">
          基线数据里没有「服务端部署 / 必备」条目（form-baseline.json 缺失或字段不同）；请先在形态基线页确认数据源，本页不伪造条目。
        </div>

        <div v-else class="check-list">
          <div
            v-for="it in items"
            :key="it.id"
            class="check-row"
            :class="{ 'is-on': isChecked(it.id) }"
          >
            <el-checkbox
              :model-value="isChecked(it.id)"
              :disabled="!canWrite"
              :title="canWrite ? '人工确认该条已验证' : '甲方只读：不能修改自检确认'"
              class="check-box"
              @change="(v) => toggleCheck(it, v)"
            />
            <div class="check-main" role="button" tabindex="0" @click="toggleExpand(it.id)" @keydown.enter="toggleExpand(it.id)">
              <div class="check-h">
                <span class="mono check-id">{{ it.id }}</span>
                <b class="check-name">{{ it.name }}</b>
                <el-tag size="small" :type="isChecked(it.id) ? 'success' : 'info'" effect="plain">
                  {{ isChecked(it.id) ? '已验证' : '待验证' }}
                </el-tag>
                <span class="spacer"></span>
                <span class="expand-hint">{{ expanded.has(it.id) ? '收起' : '展开判据' }}</span>
              </div>
              <div class="check-judge">{{ truncate(it.judge, 88) || '数据未提供判据' }}</div>
              <div v-if="expanded.has(it.id)" class="check-full">
                <div class="full-row"><span class="k">判据</span><span>{{ it.judge || '数据未提供' }}</span></div>
                <div class="full-row"><span class="k">证据要求</span><span>{{ it.evidence || '数据未提供' }}</span></div>
                <div class="full-row"><span class="k">确认时间</span><span>{{ checkedAt(it.id) }}</span></div>
              </div>
            </div>
          </div>
        </div>

        <div class="check-foot" :class="{ bad: verifiedCount < items.length }">
          <span>已验证 {{ verifiedCount }} / 必备 {{ items.length }}</span>
          <span v-if="verifiedCount < items.length">
            · 未验证 {{ items.length - verifiedCount }} 项：报告只能写「未验证」，不得写成通过（DEP-B23）
          </span>
          <span v-else>· 全部必备项已人工确认；证据仍需在 NAS 上执行后贴回</span>
        </div>
      </div>

      <!-- 三、快速自检命令 -->
      <div class="card">
        <div class="card-h">
          <b>快速自检命令</b>
          <span class="sub">在 NAS 上执行后把输出贴回证据（DEP-B23 自检入口）</span>
          <span class="right">
            <el-button size="small" :disabled="!canWrite" :title="canWrite ? '复制全部命令' : '甲方只读：不可复制'" @click="copyText(quickCmds, '自检命令')">
              <el-icon><DocumentCopy /></el-icon>复制全部
            </el-button>
          </span>
        </div>
        <pre class="cmds mono">{{ quickCmds }}</pre>
        <div class="hint">
          输出贴回「测试资料与证据」或直接作为本项目的部署证据；命令里不要带
          <span class="mono">password=</span> / <span class="mono">token=</span> / <span class="mono">PWD=</span>，凭据走
          <span class="mono">.env</span> 或环境变量。
        </div>
        <div v-if="credHit(quickCmds)" class="warn-line">
          疑似明文凭据：命令块里出现 password=/token=/PWD= 等字样，请改成环境变量引用后再执行。
        </div>
      </div>
    </template>

    <el-empty v-else description="未选择项目：无法登记部署信息">
      <el-button size="small" type="primary" @click="$router.push('/projects')">去新建项目</el-button>
    </el-empty>

    <!-- 编辑表单 -->
    <el-dialog v-model="editOpen" title="登记部署信息" width="720px" top="7vh">
      <el-form :model="editForm" label-width="110px" size="default">
        <el-form-item label="部署形态">
          <el-select v-model="editForm.mode" style="width: 100%" :disabled="!canWrite">
            <el-option v-for="m in DEPLOY_MODES" :key="m.value" :label="m.label" :value="m.value">
              <span>{{ m.label }}</span>
              <span class="opt-hint">{{ m.hint }}</span>
            </el-option>
          </el-select>
        </el-form-item>
        <el-form-item label="入口命令">
          <el-input
            v-model="editForm.entryCmd"
            type="textarea"
            :rows="3"
            :disabled="!canWrite"
            placeholder="例：docker compose -f deploy/compose.yaml up -d"
          />
        </el-form-item>
        <el-alert
          v-if="credHit(editForm.entryCmd)"
          type="warning"
          :closable="false"
          show-icon
          style="margin: 0 0 12px"
          title="疑似明文凭据：命令里出现 password=/token=/PWD= 等字样"
          description="入口命令会被复制执行并进入证据，凭据必须走 .env 或环境变量，不能写在命令里。"
        />
        <el-form-item label="镜像 tag">
          <el-input v-model="editForm.imageTag" :disabled="!canWrite" placeholder="例：acceptancehub:0.1.0（不要用 latest）" />
        </el-form-item>
        <el-form-item label="镜像 digest">
          <el-input v-model="editForm.imageDigest" :disabled="!canWrite" placeholder="例：sha256:9f2c…（docker inspect 的 RepoDigests）" />
        </el-form-item>
        <el-form-item label="NAS 数据路径">
          <el-input v-model="editForm.dataPath" :disabled="!canWrite" placeholder="例：/volume1/docker/acceptancehub/data" />
        </el-form-item>
        <el-form-item label="端口">
          <el-input v-model="editForm.port" :disabled="!canWrite" placeholder="例：8080" />
        </el-form-item>
        <el-form-item label="访问地址">
          <el-input v-model="editForm.url" :disabled="!canWrite" placeholder="例：http://192.168.1.20:8080" />
        </el-form-item>
        <el-form-item label="备注">
          <el-input v-model="editForm.notes" :disabled="!canWrite" placeholder="现场限制、NAS 型号、反代说明等（可选）" />
        </el-form-item>
      </el-form>
      <div class="hint">
        保存后写入项目 <span class="mono">deploy</span> 字段（本机持久化）；缺字段不会阻止保存，但页面会持续红字提示对应 DEP 条款。
      </div>
      <template #footer>
        <el-button size="small" @click="editOpen = false">取消</el-button>
        <el-button type="primary" size="small" :disabled="!canWrite" @click="saveEdit">保存</el-button>
      </template>
    </el-dialog>
  </div>
</template>

<script setup>
import { computed, onMounted, reactive, ref, watch } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import rawBaseline from '@/data/form-baseline.json'
import { canWrite, logAudit, notify } from '@/stores/app'
import {
  DEPLOY_MODES, baselineItemsForForm, deployGaps, deployModeLabel, deployOf,
  normalizeDeploy, setProjectDeploy, workspace,
} from '@/stores/workspace'
import {
  API_PREFIX, CATEGORY_ROWS, PROBE_ACCOUNT, PROBE_ACCOUNT_JSON, PROBE_PASS, SLOW_HEALTH_MS,
  buildApiUrl, clearApiKeys, probeHealth, probeLogin, probeRegisterForm,
  probeRegisterJson, resolveApiBase, scanApiKeys, summarizeDiag, summarizeHealth,
} from '@/stores/deployDiag'

const props = defineProps({ project: { type: String, default: '' } })

// ---------------- 项目选择 ----------------
const projects = computed(() => workspace.projects)
const projectId = ref('')

const current = computed(() => workspace.projects.find((p) => p.id === projectId.value) || null)
const deploy = computed(() => deployOf(current.value))
const modeLabel = computed(() => deployModeLabel(deploy.value.mode))
const gaps = computed(() => (current.value ? deployGaps(current.value) : []))
const filledCount = computed(() => 6 - gaps.value.length)

function pickDefaultProject() {
  const list = workspace.projects
  if (!list.length) { projectId.value = ''; return }
  if (projectId.value && list.some((p) => p.id === projectId.value)) return
  const withDeploy = list.find((p) => p.deploy && p.deploy.entryCmd)
  if (withDeploy) { projectId.value = withDeploy.id; return }
  if (props.project && list.some((p) => p.id === props.project)) { projectId.value = props.project; return }
  projectId.value = list[0].id
}

watch(() => props.project, pickDefaultProject)
watch(() => workspace.projects.length, pickDefaultProject)
pickDefaultProject()

// ---------------- 部署自检清单（form-baseline.json：form=服务端部署 & level=必备） ----------------
// 用 import 读真实文件；字段缺失/结构异常时降级到 workspace 里已归一化的同形态条目，页面不白屏。
function readRequiredItems() {
  try {
    const arr = Array.isArray(rawBaseline?.items) ? rawBaseline.items : []
    const out = []
    const seen = new Set()
    for (const raw of arr) {
      if (!raw || typeof raw !== 'object') continue
      const form = String(raw.form ?? raw.formKey ?? raw.formName ?? '').trim()
      const level = String(raw.level ?? raw.priority ?? '').trim()
      if (form !== '服务端部署' || level !== '必备') continue
      const id = String(raw.id ?? raw.key ?? raw.code ?? '').trim()
      if (!id || seen.has(id)) continue
      seen.add(id)
      out.push({
        id,
        name: String(raw.name ?? raw.title ?? id).trim(),
        judge: String(raw.judge ?? raw.criteria ?? raw.check ?? '').trim(),
        evidence: String(raw.evidence ?? raw.evidenceRequired ?? '').trim(),
        level: '必备',
      })
    }
    return out
  } catch {
    return []
  }
}

const items = computed(() => {
  const direct = readRequiredItems()
  if (direct.length) return direct
  try {
    return baselineItemsForForm('服务端部署')
      .filter((it) => it.level === '必备')
      .map((it) => ({ id: it.id, name: it.name, judge: it.judge || '', evidence: it.evidence || '', level: '必备' }))
  } catch {
    return []
  }
})

// ---------------- 勾选持久化：ah.deployChecks.v1，按 projectId + itemId 存 ----------------
const CHECKS_KEY = 'ah.deployChecks.v1'

function loadChecks() {
  try {
    const obj = JSON.parse(localStorage.getItem(CHECKS_KEY) || '{}')
    return obj && typeof obj === 'object' && !Array.isArray(obj) ? obj : {}
  } catch {
    return {}
  }
}

const checks = reactive(loadChecks())

function checksOf(pid) {
  const v = checks[pid]
  return v && typeof v === 'object' ? v : {}
}

function isChecked(itemId, pid = projectId.value) {
  return !!checksOf(pid)[itemId]?.checked
}

function checkedAt(itemId) {
  const rec = checksOf(projectId.value)[itemId]
  return rec?.checked ? (rec.at || '已确认') : '未验证'
}

function persistChecks() {
  try {
    localStorage.setItem(CHECKS_KEY, JSON.stringify(checks))
  } catch {
    ElMessage.warning('本机存储不可用：本次勾选不会保留')
  }
}

function nowText() {
  const d = new Date()
  const p = (n) => String(n).padStart(2, '0')
  return `${d.getFullYear()}-${p(d.getMonth() + 1)}-${p(d.getDate())} ${p(d.getHours())}:${p(d.getMinutes())}`
}

function toggleCheck(item, v) {
  if (!canWrite.value) {
    ElMessage.warning('甲方只读：不能修改自检确认')
    return
  }
  const pid = projectId.value
  if (!pid || !item?.id) return
  if (!checks[pid] || typeof checks[pid] !== 'object') checks[pid] = {}
  const next = v === undefined ? !isChecked(item.id) : !!v
  if (next) checks[pid][item.id] = { checked: true, at: nowText() }
  else delete checks[pid][item.id]
  persistChecks()
  logAudit('部署自检确认', `${current.value?.name || pid} · ${item.id}`, next ? '标记已验证' : '取消验证')
}

// 明细展开
const expanded = reactive(new Set())
function toggleExpand(id) {
  if (!id) return
  if (expanded.has(id)) expanded.delete(id)
  else expanded.add(id)
}

const verifiedCount = computed(() => items.value.filter((it) => isChecked(it.id)).length)

const health = computed(() => {
  if (!current.value) return { text: '未选择项目', type: 'info' }
  if (!deploy.value.entryCmd) return { text: '未登记入口（DEP-B01 不满足）', type: 'danger' }
  if (!items.value.length) return { text: '无自检项（数据源缺失）', type: 'info' }
  if (!verifiedCount.value) return { text: '待验证（0 / ' + items.value.length + '）', type: 'warning' }
  if (verifiedCount.value >= items.value.length) return { text: '自检通过（证据待贴回）', type: 'success' }
  return { text: `部分验证（${verifiedCount.value} / ${items.value.length}）`, type: 'warning' }
})

// ---------------- 明文凭据检测 ----------------
const CRED_RE = /(password|passwd|pwd|token|secret|api[_-]?key|access[_-]?key)\s*[=:]/i
function credHit(text) {
  return CRED_RE.test(String(text || ''))
}

// ---------------- 快速自检命令 ----------------
const quickCmds = computed(() => {
  const port = deploy.value.port || '<PORT>'
  const url = deploy.value.url || `http://<NAS_IP>:${port}`
  const dataPath = deploy.value.dataPath || '/volume1/docker/<项目>/data'
  return [
    '# 1) 容器是否在跑、状态是否 healthy',
    'docker ps --format "table {{.Names}}\\t{{.Status}}\\t{{.Ports}}"',
    '# 2) 镜像 tag/digest 与数据卷挂载是否与登记一致',
    'docker inspect <容器名> --format \'{{.Config.Image}} {{.State.Health.Status}} {{json .Mounts}}\'',
    '# 3) 健康检查端点（DEP-B07）',
    `curl -fsS ${url}/health && echo "health OK"`,
    '# 4) NAS 磁盘余量（数据 + 日志目录）',
    `df -h ${dataPath}`,
  ].join('\n')
})

// ---------------- 登录链路诊断（只读探针：不调用业务 login/register，不写业务数据） ----------------
const apiPrefix = API_PREFIX
const probeAccount = PROBE_ACCOUNT
const diagBase = reactive(resolveApiBase())
const probeBaseInput = ref('')
const diagKeys = reactive({ hits: [], scanned: 0, total: 0, error: '' })
const diagHealth = reactive({ busy: false, progress: '', rows: [], summary: null, last: null })
const diagLogin = reactive({ busy: false, account: 'admin', result: null })
const diagContract = reactive({ busy: false, rows: [], created: [] })

const diagBusy = computed(() => diagHealth.busy || diagLogin.busy || diagContract.busy)
const diagVerdict = computed(() => summarizeDiag({ health: diagHealth, login: diagLogin, contract: diagContract }))
const diagProbeBase = computed(() => String(probeBaseInput.value || '').trim() || diagBase.probeBase)
const healthProbeUrl = computed(() => buildApiUrl(diagProbeBase.value, apiPrefix + '/health'))
const loginProbeBody = computed(() => JSON.stringify({ name: diagLogin.account || '账号', pass: PROBE_PASS }))

function guardDiag() {
  if (!canWrite.value) {
    ElMessage.warning('甲方只读：诊断按钮已禁用')
    return false
  }
  return true
}

function refreshDiagKeys() {
  try {
    const r = scanApiKeys()
    diagKeys.hits = r.hits
    diagKeys.scanned = r.scanned
    diagKeys.total = r.total
    diagKeys.error = r.error
  } catch (e) {
    diagKeys.error = '扫描本机存储失败：' + (e?.message || e)
  }
}

onMounted(refreshDiagKeys)

function useResidual(hit) {
  if (!canWrite.value) {
    ElMessage.warning('甲方只读：不可操作')
    return
  }
  probeBaseInput.value = hit?.value || ''
  ElMessage.info('已填入探测基地址，可复现现场「旧地址覆盖」的误判')
}

async function clearResidual() {
  if (!guardDiag()) return
  const keys = diagKeys.hits.map((h) => h.key)
  if (!keys.length) {
    ElMessage.info('没有命中含 api 的本机键')
    return
  }
  try {
    await ElMessageBox.confirm(
      `将删除 ${keys.length} 个含 api 的本机键并重载页面：${keys.join('、')}`,
      '清除残留 API 地址',
      { type: 'warning', confirmButtonText: '清除并重载', cancelButtonText: '取消' },
    )
  } catch {
    return
  }
  const r = clearApiKeys(keys)
  if (r.error) {
    ElMessage.error(r.error)
    return
  }
  logAudit('登录链路诊断', '清除残留 apiBase', r.removed.join(', ') || '无变化')
  ElMessage.success(`已清除 ${r.removed.length} 个键，正在重载…`)
  setTimeout(() => window.location.reload(), 600)
}

async function runHealthOnce() {
  if (!guardDiag() || diagBusy.value) return
  diagHealth.busy = true
  diagHealth.progress = ''
  try {
    const row = await probeHealth(diagProbeBase.value)
    diagHealth.rows = [row]
    diagHealth.last = row
    diagHealth.summary = summarizeHealth(diagHealth.rows)
  } catch (e) {
    ElMessage.error('探测失败：' + (e?.message || e))
  } finally {
    diagHealth.busy = false
  }
}

async function runHealthSeries() {
  if (!guardDiag() || diagBusy.value) return
  diagHealth.busy = true
  diagHealth.rows = []
  diagHealth.summary = null
  diagHealth.last = null
  try {
    for (let i = 1; i <= 5; i++) {
      diagHealth.progress = `${i}/5`
      const row = await probeHealth(diagProbeBase.value)
      diagHealth.rows.push(row)
    }
    diagHealth.summary = summarizeHealth(diagHealth.rows)
    // 「下一步」按最慢的一次给动作：抖动/超时才是被误判成「未启动」的那次
    diagHealth.last = diagHealth.summary?.worst || diagHealth.rows[diagHealth.rows.length - 1] || null
  } catch (e) {
    ElMessage.error('连续探测中断：' + (e?.message || e))
  } finally {
    diagHealth.progress = ''
    diagHealth.busy = false
  }
}

async function runLoginProbe() {
  if (!guardDiag() || diagBusy.value) return
  const account = String(diagLogin.account || '').trim()
  if (!account) {
    ElMessage.warning('先输入账号（不需要密码）')
    return
  }
  diagLogin.busy = true
  diagLogin.result = null
  try {
    diagLogin.result = await probeLogin(diagProbeBase.value, account)
  } catch (e) {
    ElMessage.error('探测失败：' + (e?.message || e))
  } finally {
    diagLogin.busy = false
  }
}

async function runContractProbe() {
  if (!guardDiag() || diagBusy.value) return
  diagContract.busy = true
  diagContract.rows = []
  diagContract.created = []
  try {
    // 先按前端现状发 JSON，再按后端契约发 form-urlencoded，两次响应并排对比
    const jsonRow = await probeRegisterJson(diagProbeBase.value)
    diagContract.rows.push(jsonRow)
    const formRow = await probeRegisterForm(diagProbeBase.value)
    diagContract.rows.push(formRow)
    diagContract.created = diagContract.rows
      .filter((r) => /^注册成功/.test(r.judge.verdict))
      .map((r) => (r.kind === 'json' ? PROBE_ACCOUNT_JSON : PROBE_ACCOUNT))
  } catch (e) {
    ElMessage.error('契约自检失败：' + (e?.message || e))
  } finally {
    diagContract.busy = false
  }
}

function resetDiag() {
  diagHealth.rows = []
  diagHealth.summary = null
  diagHealth.last = null
  diagHealth.progress = ''
  diagLogin.result = null
  diagContract.rows = []
  diagContract.created = []
  refreshDiagKeys()
  ElMessage.info('已清空本次诊断结果')
}

function bodyText(res) {
  if (!res) return ''
  if (res.errorName) return `${res.errorName}${res.errorMessage ? '：' + res.errorMessage : ''}`
  if (res.json) {
    try {
      return JSON.stringify(res.json, null, 2)
    } catch {
      /* 落到原始文本 */
    }
  }
  return res.text || '（空响应）'
}

// ---------------- 编辑表单 ----------------
const editOpen = ref(false)
const editForm = reactive(normalizeDeploy())

function openEdit() {
  if (!canWrite.value) {
    ElMessage.warning('甲方只读：不能修改部署登记')
    return
  }
  Object.assign(editForm, normalizeDeploy(deploy.value))
  editOpen.value = true
}

function saveEdit() {
  if (!canWrite.value) {
    ElMessage.warning('甲方只读：不能修改部署登记')
    return
  }
  const p0 = current.value
  if (!p0) return
  const port = String(editForm.port || '').trim()
  if (port && (!/^\d{1,5}$/.test(port) || Number(port) < 1 || Number(port) > 65535)) {
    ElMessage.warning('端口应为 1–65535 的数字（如 8080）')
    return
  }
  const p = setProjectDeploy(p0.id, editForm)
  if (!p) {
    ElMessage.error('项目不存在或已被删除')
    return
  }
  const g = deployGaps(p)
  logAudit('登记部署信息', p.name, `形态 ${deployModeLabel(p.deploy.mode)}；缺口 ${g.length} 项`)
  notify(
    '部署信息已登记',
    'success',
    `${p.name}：${p.deploy.entryCmd || '未填入口命令'}${g.length ? `；仍缺 ${g.length} 项` : '；登记字段齐全'}`,
    '/deploy',
  )
  editOpen.value = false
  ElMessage.success(g.length ? `已保存；仍缺 ${g.length} 项（见红字提示）` : '已保存，登记字段齐全')
}

// ---------------- 复制 ----------------
async function copyText(text, label = '内容') {
  const val = String(text || '')
  if (!val) {
    ElMessage.warning('没有可复制的内容')
    return
  }
  if (!canWrite.value) {
    ElMessage.warning('甲方只读：不可复制命令')
    return
  }
  try {
    if (navigator.clipboard?.writeText) {
      await navigator.clipboard.writeText(val)
      ElMessage.success(`已复制${label}`)
      return
    }
  } catch {
    /* 无剪贴板权限时退回 execCommand */
  }
  try {
    const ta = document.createElement('textarea')
    ta.value = val
    ta.style.position = 'fixed'
    ta.style.opacity = '0'
    document.body.appendChild(ta)
    ta.select()
    const ok = document.execCommand('copy')
    document.body.removeChild(ta)
    ok ? ElMessage.success(`已复制${label}`) : ElMessage.warning('复制失败，请手动选择文本')
  } catch {
    ElMessage.warning('复制失败，请手动选择文本')
  }
}

function truncate(s, n = 88) {
  const t = String(s || '')
  return t.length > n ? `${t.slice(0, n)}…` : t
}
</script>

<style scoped>
.deploy-page { display: flex; flex-direction: column; }
.policy { margin-bottom: 12px; }
.top-card { margin-bottom: 12px; }
.status-row { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; }
.status-row .hint { margin-left: auto; font-size: 11.5px; }

.entry-box {
  display: flex; align-items: flex-start; gap: 10px;
  padding: 10px 12px; margin-bottom: 8px;
  border: 1px solid #dbe5f3; border-left: 3px solid #2563eb;
  border-radius: 6px; background: #f8fbff;
}
.entry-box.is-missing { border-left-color: #f56c6c; background: #fff8f8; }
.entry-main { flex: 1; min-width: 0; }
.entry-k { font-size: 11.5px; color: var(--ah-text-3); margin-bottom: 4px; }
.entry-v {
  font-size: 16px; line-height: 1.5; font-weight: 600; color: #0f2a52;
  word-break: break-all; white-space: pre-wrap;
}
.entry-box.is-missing .entry-v { color: #c45656; font-weight: 500; }

.err-line { margin: 0 0 8px; font-size: 12px; color: #f56c6c; }
.warn-line {
  margin: 0 0 8px; padding: 6px 10px; font-size: 12px; line-height: 1.6;
  color: #8a5a00; background: #fff8e6; border-left: 3px solid #e6a23c; border-radius: 4px;
}

.kv-grid { display: grid; grid-template-columns: 1fr 1fr; gap: 10px 16px; margin-top: 10px; }
.kv-grid.three { grid-template-columns: 1fr 1fr 1fr; }
.kv { min-width: 0; }
.kv .k { display: block; font-size: 11.5px; color: var(--ah-text-3); margin-bottom: 2px; }
.kv .v { display: block; font-size: 12.5px; color: var(--ah-text); word-break: break-all; }
.kv .v.bad { color: #f56c6c; }
.notes { margin-top: 10px; font-size: 12px; color: var(--ah-text-2); }
.notes .k { display: inline-block; min-width: 40px; color: var(--ah-text-3); margin-right: 6px; }

.check-tip {
  margin-bottom: 8px; padding: 7px 10px; border-radius: 4px;
  background: #f6f8fc; font-size: 11.5px; line-height: 1.65; color: var(--ah-text-2);
}
.check-list { max-height: 360px; overflow-y: auto; border-top: 1px solid #eef2f7; padding-right: 4px; }
.check-row {
  display: flex; align-items: flex-start; gap: 8px;
  padding: 7px 4px; border-bottom: 1px dashed #eef2f7;
}
.check-row.is-on { background: #f6fbf7; }
.check-box { flex: none; margin-top: 1px; }
.check-main { flex: 1; min-width: 0; cursor: pointer; }
.check-h { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; font-size: 13px; }
.check-id { color: var(--ah-text-3); font-size: 11.5px; }
.check-name { font-weight: 600; }
.expand-hint { font-size: 11.5px; color: #2563eb; }
.check-judge { margin-top: 3px; font-size: 12px; line-height: 1.55; color: var(--ah-text-2); }
.check-full { margin-top: 6px; padding: 7px 10px; border-radius: 4px; background: #fafcff; border: 1px dashed #dbe5f3; }
.full-row { display: flex; gap: 8px; font-size: 12px; line-height: 1.65; color: var(--ah-text-2); margin-bottom: 3px; }
.full-row .k { flex: none; width: 64px; color: var(--ah-text-3); }
.check-foot {
  margin-top: 8px; padding: 7px 10px; border-radius: 4px; font-size: 12px; line-height: 1.6;
  background: #f6fbf7; color: #2e6b3a;
}
.check-foot.bad { background: #fff8f8; color: #c45656; }
.pad { padding: 12px 0; }

.cmds {
  margin: 0; padding: 10px 12px; border-radius: 6px; background: #0f1b2d; color: #d7e6ff;
  font-size: 12px; line-height: 1.8; overflow-x: auto; white-space: pre;
}
.opt-hint { margin-left: 8px; font-size: 11.5px; color: var(--ah-text-3); }

/* ================= 登录链路诊断 ================= */
.diag-card { margin-top: 12px; }
.diag-card .card-h { margin-bottom: 8px; }
.diag-policy {
  display: flex; align-items: center; gap: 8px;
  margin: 0 0 8px; padding: 7px 10px;
  border: 1px solid #fde3b3; border-left: 3px solid #e6a23c;
  border-radius: 4px; background: #fffaf0;
  font-size: 12px; line-height: 1.6; color: #8a5a00;
}
.diag-policy-k {
  flex: none; padding: 0 6px; border-radius: 3px;
  background: #e6a23c; color: #fff; font-size: 11px; font-weight: 600;
}
.diag-policy b { color: #8a4b00; }

.diag-grid { display: grid; grid-template-columns: 1fr 1fr; gap: 8px 10px; }
.diag-grid.two { grid-template-columns: 1.02fr 1fr; margin-top: 8px; }
.diag-sec {
  min-width: 0; padding: 8px 10px;
  border: 1px solid #e8eef7; border-radius: 6px; background: #fcfdff;
}
.diag-sec.diag-full { margin-top: 8px; }
.diag-h {
  display: flex; align-items: center; gap: 6px; flex-wrap: wrap;
  font-size: 12.5px; font-weight: 600; color: #0f2a52; margin-bottom: 6px;
}
.diag-h .spacer { flex: 1; }
.diag-count { font-size: 11.5px; font-weight: 400; color: var(--ah-text-3); }

.diag-kv { display: flex; gap: 8px; font-size: 12px; line-height: 1.6; margin-bottom: 2px; }
.diag-kv .k { flex: none; width: 96px; color: var(--ah-text-3); }
.diag-kv .v { min-width: 0; word-break: break-all; color: var(--ah-text); }
.diag-kv .v.strong { font-weight: 600; color: #0f2a52; }
.diag-kv .el-input { flex: 1; }
.diag-url { margin-top: 3px; font-size: 10.5px; color: #2563eb; word-break: break-all; }
.diag-note { margin-top: 4px; font-size: 10.5px; line-height: 1.55; color: var(--ah-text-3); }
.diag-bad { color: #c45656; font-size: 11.5px; }
.diag-ok { color: #2e6b3a; font-size: 11.5px; line-height: 1.6; }
.diag-warn { color: #a26400; font-weight: 600; }

.diag-keys { display: flex; flex-direction: column; gap: 5px; }
.diag-key {
  padding: 5px 8px; border: 1px solid #fde3b3; border-left: 3px solid #e6a23c;
  border-radius: 4px; background: #fffaf0;
}
.diag-key-h { display: flex; align-items: center; gap: 6px; flex-wrap: wrap; font-size: 11.5px; }
.diag-key-h .mono { color: #8a4b00; font-weight: 600; }
.diag-key-v { margin-top: 2px; font-size: 10.5px; color: #6b4a00; word-break: break-all; }
.diag-mini {
  font-size: 11px; color: #2563eb; cursor: pointer; padding: 0 4px;
  border-radius: 3px; background: #eef4ff;
}
.diag-mini:hover { background: #dbe8ff; }
.diag-mini.is-off { color: var(--ah-text-3); background: #f2f4f8; cursor: not-allowed; }
.diag-key-actions { display: flex; align-items: flex-start; gap: 8px; margin-top: 6px; flex-wrap: wrap; }
.diag-key-actions .diag-note { flex: 1; min-width: 180px; margin-top: 0; }

.diag-rule {
  margin-bottom: 6px; padding: 5px 8px; border-radius: 4px;
  background: #f6f8fc; font-size: 11px; line-height: 1.55; color: var(--ah-text-2);
}
.diag-rule b { color: #8a5a00; }
.diag-progress { font-size: 11.5px; color: #2563eb; margin-bottom: 4px; }
.diag-sum {
  display: flex; align-items: center; gap: 10px; flex-wrap: wrap;
  margin-bottom: 4px; font-size: 11.5px; color: var(--ah-text-2);
}
.diag-sum b { color: #0f2a52; }

.diag-table { width: 100%; border-collapse: collapse; table-layout: fixed; font-size: 11px; }
.diag-table th, .diag-table td {
  padding: 3px 5px; text-align: left; vertical-align: top;
  border-bottom: 1px solid #eef2f7; line-height: 1.45;
}
.diag-table th { color: var(--ah-text-3); font-weight: 500; background: #f8fafd; }
.diag-table tbody tr:last-child td { border-bottom: none; }
.diag-table-health th:nth-child(1), .diag-table-health td:nth-child(1) { width: 30px; }
.diag-table-health th:nth-child(2), .diag-table-health td:nth-child(2) { width: 58px; }
.diag-table-health th:nth-child(3), .diag-table-health td:nth-child(3) { width: 76px; }
.diag-verdict { color: var(--ah-text-2); }
.diag-cats { display: grid; grid-template-columns: repeat(5, minmax(0, 1fr)); gap: 6px; }
.diag-cat {
  min-width: 0; padding: 6px 7px; border: 1px solid #e8eef7; border-radius: 5px;
  background: #fff;
}
.diag-cat-h { display: flex; align-items: center; gap: 5px; flex-wrap: wrap; }
.diag-cat-m { font-size: 10px; line-height: 1.3; color: var(--ah-text-3); }
.diag-cat-e { margin-top: 3px; font-size: 10px; line-height: 1.45; color: #334155; word-break: break-word; }
.diag-cat-a { margin-top: 3px; font-size: 10.5px; line-height: 1.45; color: var(--ah-text-2); }

.diag-formrow { display: flex; align-items: center; gap: 8px; }
.diag-formrow .el-input { flex: 1; }
.diag-result { margin-top: 6px; padding: 6px 8px; border-radius: 4px; background: #f8fafd; border: 1px dashed #dbe5f3; }
.diag-res-h { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; font-size: 11px; }
.diag-verdict2 { margin-top: 3px; font-size: 12px; font-weight: 600; color: #0f2a52; line-height: 1.5; }
.diag-action { margin-top: 2px; font-size: 11px; line-height: 1.55; color: var(--ah-text-2); }
.diag-action b { color: #2563eb; }
.diag-body {
  margin: 5px 0 0; padding: 5px 7px; max-height: 48px; overflow: auto;
  border-radius: 4px; background: #0f1b2d; color: #d7e6ff;
  font-size: 10.5px; line-height: 1.5; white-space: pre-wrap; word-break: break-all;
}
.diag-body.small { max-height: 36px; }
.diag-empty { padding: 6px 8px; border-radius: 4px; background: #f8fafd; font-size: 11px; line-height: 1.55; color: var(--ah-text-3); }

.diag-contract { display: grid; grid-template-columns: 1fr 1fr; gap: 8px; }
.diag-cmp { padding: 6px 8px; border: 1px solid #e8eef7; border-radius: 5px; background: #fff; min-width: 0; }
.diag-cmp-h { display: flex; align-items: center; gap: 6px; flex-wrap: wrap; font-size: 11px; }
.diag-cmp-h b { font-size: 11.5px; }
.diag-cmp-body {
  margin-top: 3px; padding: 3px 6px; border-radius: 3px; background: #f6f8fc;
  font-size: 10.5px; color: #334155; line-height: 1.45;
  white-space: nowrap; overflow: hidden; text-overflow: ellipsis;
}
.diag-warnbox {
  margin-top: 6px; padding: 6px 8px; border-radius: 4px;
  border-left: 3px solid #e6a23c; background: #fff8e6;
  font-size: 11px; line-height: 1.55; color: #8a5a00;
}
.diag-foot { margin-top: 4px; font-size: 10.5px; line-height: 1.55; color: var(--ah-text-3); }

@media (max-width: 1200px) {
  .diag-grid, .diag-grid.two, .diag-contract { grid-template-columns: 1fr; }
  .diag-cats { grid-template-columns: repeat(2, minmax(0, 1fr)); }
}
</style>
