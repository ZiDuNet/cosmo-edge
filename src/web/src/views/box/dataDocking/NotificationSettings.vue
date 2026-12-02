<template>
  <div class="notification-settings">
    <div class="settings-head">
      <div>
        <h2>{{ t('notificationSettings.title') }}</h2>
        <p>{{ t('notificationSettings.subtitle') }}</p>
      </div>
      <el-button size="small" :loading="loading" @click="loadAll">{{ t('notificationSettings.refresh') }}</el-button>
    </div>

    <div class="overview-row">
      <div class="overview-card">
        <span>{{ t('notificationSettings.totalAlarm') }}</span>
        <strong>{{ review.total }}</strong>
        <small>{{ t('notificationSettings.todayAlarm', { n: overview.today?.alarms ?? 0 }) }}</small>
      </div>
      <div class="overview-card">
        <span>{{ t('notificationSettings.pendingReview') }}</span>
        <strong class="warning-value">{{ review.pending }}</strong>
        <small>{{ t('notificationSettings.reviewHint') }}</small>
      </div>
      <div class="overview-card">
        <span>{{ t('notificationSettings.confirmed') }}</span>
        <strong>{{ review.confirmed }}</strong>
        <small>{{ t('notificationSettings.confirmedHint') }}</small>
      </div>
      <div class="overview-card" :class="{ 'is-danger': review.falsePositive > 0 }">
        <span>{{ t('notificationSettings.falsePositiveIgnored') }}</span>
        <strong>{{ review.falsePositive + review.ignored }}</strong>
        <small>{{ t('notificationSettings.falsePositiveHint', { fp: review.falsePositive, ignored: review.ignored }) }}</small>
      </div>
      <div class="overview-card">
        <span>{{ t('notificationSettings.deliveryRate') }}</span>
        <strong>{{ deliveryRate }}<small>%</small></strong>
        <small>{{ t('notificationSettings.deliverySuccess') }} {{ deliveryCounts.success ?? 0 }}</small>
      </div>
      <div class="overview-card">
        <span>{{ t('notificationSettings.enabledChannels') }}</span>
        <strong>{{ overview.channels?.enabled ?? 0 }}<small>/{{ overview.channels?.total ?? 0 }}</small></strong>
        <small>{{ t('notificationSettings.taskPolicies') }} {{ overview.policies?.total ?? 0 }}</small>
      </div>
    </div>

    <div class="dashboard-panel">
      <div class="dashboard-head">
        <div>
          <h3>{{ t('notificationSettings.trendTitle') }}</h3>
          <p>{{ t('notificationSettings.trendSubtitle') }}</p>
        </div>
        <div class="trend-range" role="group" :aria-label="t('notificationSettings.trendRange')">
          <button
            v-for="range in trendRanges"
            :key="range"
            type="button"
            :class="{ active: trendDays === range }"
            @click="changeTrendRange(range)"
          >
            {{ t('notificationSettings.trendDays', { n: range }) }}
          </button>
        </div>
      </div>
      <div ref="trendChartRef" class="trend-chart"></div>
    </div>

    <el-tabs v-model="activeTab" class="settings-tabs">
      <el-tab-pane :label="t('notificationSettings.channelsTab')" name="channels">
        <div class="tab-toolbar">
          <el-button type="primary" size="small" @click="openChannelDialog()">{{ t('notificationSettings.addChannel') }}</el-button>
        </div>
        <el-table :data="channels" size="small" class="settings-table">
          <el-table-column prop="name" :label="t('notificationSettings.name')" min-width="140" show-overflow-tooltip />
          <el-table-column :label="t('notificationSettings.type')" width="115">
            <template #default="{ row }">
              <el-tag size="small" effect="plain">{{ channelTypeLabel(row.type) }}</el-tag>
            </template>
          </el-table-column>
          <el-table-column :label="t('notificationSettings.categories')" min-width="160">
            <template #default="{ row }">
              <span v-if="!row.categories?.length">{{ t('notificationSettings.allCategories') }}</span>
              <el-tag v-for="category in row.categories" :key="category" size="small" class="category-tag">{{ category }}</el-tag>
            </template>
          </el-table-column>
          <el-table-column :label="t('notificationSettings.minLevel')" width="90">
            <template #default="{ row }">{{ levelLabel(row.minLevel) }}</template>
          </el-table-column>
          <el-table-column :label="t('notificationSettings.cooldown')" width="95">
            <template #default="{ row }">{{ row.cooldownSeconds }}s</template>
          </el-table-column>
          <el-table-column :label="t('field.status')" width="80">
            <template #default="{ row }">
              <el-tag size="small" :type="row.enabled ? 'success' : 'info'">
                {{ row.enabled ? t('common.enabled') : t('common.disabled') }}
              </el-tag>
            </template>
          </el-table-column>
          <el-table-column :label="t('field.actions')" width="120" fixed="right">
            <template #default="{ row }">
              <el-button link type="primary" size="small" @click="openChannelDialog(row)">{{ t('action.edit') }}</el-button>
              <el-button link type="danger" size="small" @click="removeChannel(row)">{{ t('action.delete') }}</el-button>
            </template>
          </el-table-column>
        </el-table>
      </el-tab-pane>

      <el-tab-pane :label="t('notificationSettings.policiesTab')" name="policies">
        <div class="tab-toolbar">
          <el-button type="primary" size="small" @click="openPolicyDialog()">{{ t('notificationSettings.addPolicy') }}</el-button>
        </div>
        <el-table :data="policies" size="small" class="settings-table">
          <el-table-column prop="taskId" :label="t('notificationSettings.task')" min-width="240" show-overflow-tooltip />
          <el-table-column :label="t('notificationSettings.targetChannels')" min-width="180">
            <template #default="{ row }">
              <span v-if="!row.channelIds?.length">{{ t('notificationSettings.allEnabledChannels') }}</span>
              <span v-else>{{ channelNames(row.channelIds) }}</span>
            </template>
          </el-table-column>
          <el-table-column :label="t('notificationSettings.minLevel')" width="90">
            <template #default="{ row }">{{ levelLabel(row.minLevel) }}</template>
          </el-table-column>
          <el-table-column :label="t('notificationSettings.cooldown')" width="95">
            <template #default="{ row }">{{ row.cooldownSeconds }}s</template>
          </el-table-column>
          <el-table-column :label="t('field.status')" width="80">
            <template #default="{ row }">
              <el-tag size="small" :type="row.enabled ? 'success' : 'info'">
                {{ row.enabled ? t('common.enabled') : t('common.disabled') }}
              </el-tag>
            </template>
          </el-table-column>
          <el-table-column :label="t('field.actions')" width="120" fixed="right">
            <template #default="{ row }">
              <el-button link type="primary" size="small" @click="openPolicyDialog(row)">{{ t('action.edit') }}</el-button>
              <el-button link type="danger" size="small" @click="removePolicy(row)">{{ t('action.delete') }}</el-button>
            </template>
          </el-table-column>
        </el-table>
      </el-tab-pane>

      <el-tab-pane :label="t('notificationSettings.deliveriesTab')" name="deliveries">
        <div class="tab-toolbar delivery-filters">
          <el-select v-model="deliveryFilter.channelId" clearable size="small" :placeholder="t('notificationSettings.targetChannels')" style="width: 190px">
            <el-option v-for="channel in channels" :key="channel.id" :label="channel.name" :value="channel.id" />
          </el-select>
          <el-select v-model="deliveryFilter.status" clearable size="small" :placeholder="t('field.status')" style="width: 130px">
            <el-option v-for="status in deliveryStatuses" :key="status" :label="deliveryStatusLabel(status)" :value="status" />
          </el-select>
          <el-button size="small" :loading="deliveryLoading" @click="loadDeliveries">{{ t('notificationSettings.refresh') }}</el-button>
        </div>
        <el-table v-loading="deliveryLoading" :data="deliveries" size="small" class="settings-table">
          <el-table-column prop="eventId" :label="t('notificationSettings.eventId')" min-width="250" show-overflow-tooltip />
          <el-table-column prop="channelName" :label="t('notificationSettings.channel')" min-width="130" show-overflow-tooltip />
          <el-table-column :label="t('field.status')" width="100">
            <template #default="{ row }">
              <el-tag size="small" :type="deliveryStatusType(row.status)">{{ deliveryStatusLabel(row.status) }}</el-tag>
            </template>
          </el-table-column>
          <el-table-column prop="attempts" :label="t('notificationSettings.attempts')" width="75" />
          <el-table-column prop="lastError" :label="t('notificationSettings.lastError')" min-width="220" show-overflow-tooltip />
          <el-table-column :label="t('notificationSettings.time')" width="170">
            <template #default="{ row }">{{ formatTime(row.updatedAt) }}</template>
          </el-table-column>
        </el-table>
        <el-pagination
          v-model:current-page="deliveryFilter.pageNum"
          :page-size="deliveryFilter.pageSize"
          :total="deliveryTotal"
          layout="prev, pager, next, total"
          class="settings-pagination"
          @current-change="loadDeliveries"
        />
      </el-tab-pane>
    </el-tabs>

    <el-dialog v-model="channelDialog.visible" :title="channelDialog.form.id ? t('notificationSettings.editChannel') : t('notificationSettings.addChannel')" width="560px" class="ui-admin-dialog">
      <el-form label-position="top">
        <div class="form-grid">
          <el-form-item :label="t('notificationSettings.name')" required>
            <el-input v-model="channelDialog.form.name" maxlength="64" />
          </el-form-item>
          <el-form-item :label="t('notificationSettings.type')">
            <el-select v-model="channelDialog.form.type" style="width: 100%">
              <el-option label="DingTalk" value="dingtalk" />
              <el-option label="WeCom" value="wecom" />
              <el-option :label="t('notificationSettings.webhook')" value="webhook" />
            </el-select>
          </el-form-item>
        </div>
        <el-form-item :label="t('notificationSettings.url')" required>
          <el-input v-model="channelDialog.form.url" placeholder="https://..." maxlength="1024" />
        </el-form-item>
        <el-form-item :label="t('notificationSettings.secret')">
          <el-input
            v-model="channelDialog.form.secret"
            show-password
            maxlength="1024"
            :placeholder="channelDialog.form.hasSecret ? t('notificationSettings.secretKeepHint') : t('notificationSettings.secretHint')"
          />
        </el-form-item>
        <div class="form-grid">
          <el-form-item :label="t('notificationSettings.minLevel')">
            <el-select v-model="channelDialog.form.minLevel" style="width: 100%">
              <el-option :label="t('notificationSettings.levelInfo')" :value="1" />
              <el-option :label="t('notificationSettings.levelWarning')" :value="2" />
              <el-option :label="t('notificationSettings.levelCritical')" :value="3" />
            </el-select>
          </el-form-item>
          <el-form-item :label="t('notificationSettings.cooldown')">
            <el-input-number v-model="channelDialog.form.cooldownSeconds" :min="0" :max="86400" controls-position="right" style="width: 100%" />
          </el-form-item>
        </div>
        <el-form-item :label="t('notificationSettings.categories')">
          <el-select v-model="channelDialog.form.categories" multiple filterable allow-create default-first-option style="width: 100%" :placeholder="t('notificationSettings.allCategories')" />
          <div class="form-hint">{{ t('notificationSettings.categoriesHint') }}</div>
        </el-form-item>
        <el-form-item>
          <el-switch v-model="channelDialog.form.enabled" :active-text="t('notificationSettings.enabled')" />
        </el-form-item>
      </el-form>
      <template #footer>
        <el-button @click="channelDialog.visible = false">{{ t('action.cancel') }}</el-button>
        <el-button type="primary" :loading="saving" @click="saveChannel">{{ t('action.save') }}</el-button>
      </template>
    </el-dialog>

    <el-dialog v-model="policyDialog.visible" :title="t('notificationSettings.policyDialog')" width="560px" class="ui-admin-dialog">
      <el-form label-position="top">
        <el-form-item :label="t('notificationSettings.task')" required>
          <el-select v-model="policyDialog.form.taskId" filterable allow-create default-first-option style="width: 100%" :placeholder="t('notificationSettings.selectTask')">
            <el-option v-for="task in taskOptions" :key="task.value" :label="task.label" :value="task.value" />
          </el-select>
        </el-form-item>
        <el-form-item :label="t('notificationSettings.targetChannels')">
          <el-select v-model="policyDialog.form.channelIds" multiple clearable style="width: 100%" :placeholder="t('notificationSettings.allEnabledChannels')">
            <el-option v-for="channel in channels" :key="channel.id" :label="channel.name" :value="channel.id" :disabled="!channel.enabled" />
          </el-select>
        </el-form-item>
        <div class="form-grid">
          <el-form-item :label="t('notificationSettings.minLevel')">
            <el-select v-model="policyDialog.form.minLevel" style="width: 100%">
              <el-option :label="t('notificationSettings.levelInfo')" :value="1" />
              <el-option :label="t('notificationSettings.levelWarning')" :value="2" />
              <el-option :label="t('notificationSettings.levelCritical')" :value="3" />
            </el-select>
          </el-form-item>
          <el-form-item :label="t('notificationSettings.cooldown')">
            <el-input-number v-model="policyDialog.form.cooldownSeconds" :min="0" :max="86400" controls-position="right" style="width: 100%" />
          </el-form-item>
        </div>
        <el-form-item>
          <el-switch v-model="policyDialog.form.enabled" :active-text="t('notificationSettings.enabled')" />
        </el-form-item>
      </el-form>
      <template #footer>
        <el-button @click="policyDialog.visible = false">{{ t('action.cancel') }}</el-button>
        <el-button type="primary" :loading="saving" @click="savePolicy">{{ t('action.save') }}</el-button>
      </template>
    </el-dialog>
  </div>
</template>

<script setup>
import { computed, nextTick, onBeforeUnmount, onMounted, reactive, ref } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import * as echarts from 'echarts'
import { t } from '@/i18n'
import API from '@/api'

const loading = ref(false)
const saving = ref(false)
const deliveryLoading = ref(false)
const activeTab = ref('channels')
const channels = ref([])
const policies = ref([])
const deliveries = ref([])
const deliveryTotal = ref(0)
const deliveryCounts = ref({})
const overview = ref({})
const taskOptions = ref([])
const deliveryStatuses = ['pending', 'success', 'failed', 'retrying', 'skipped']
const trendDays = ref(7)
const trendRanges = [7, 14, 30]
const trendChartRef = ref(null)
let trendChart = null
let trendResizeObserver = null

const review = computed(() => ({
  total: 0,
  pending: 0,
  confirmed: 0,
  falsePositive: 0,
  ignored: 0,
  ...(overview.value.review || {})
}))
const deliveryRate = computed(() => {
  const success = Number(deliveryCounts.value.success || 0)
  const failed = Number(deliveryCounts.value.failed || 0)
  if (success + failed === 0) return '--'
  const value = Number(overview.value.deliveries?.successRate)
  return Number.isFinite(value) ? value.toFixed(value >= 99.95 ? 0 : 1) : '--'
})

const channelDialog = reactive({
  visible: false,
  form: {}
})
const policyDialog = reactive({
  visible: false,
  form: {}
})
const deliveryFilter = reactive({
  pageNum: 1,
  pageSize: 30,
  channelId: '',
  status: ''
})

const emptyChannel = () => ({
  id: '',
  name: '',
  type: 'dingtalk',
  url: '',
  secret: '',
  enabled: true,
  categories: [],
  minLevel: 1,
  cooldownSeconds: 60
})

const emptyPolicy = () => ({
  taskId: '',
  enabled: true,
  channelIds: [],
  minLevel: 1,
  cooldownSeconds: 0
})

const channelTypeLabel = (type) => ({
  dingtalk: 'DingTalk',
  wecom: 'WeCom',
  webhook: t('notificationSettings.webhook')
}[type] || type)

const levelLabel = (level) => t(`notificationSettings.level${Number(level) >= 3 ? 'Critical' : Number(level) >= 2 ? 'Warning' : 'Info'}`)
const deliveryStatusLabel = (status) => t(`notificationSettings.delivery_${status}`)
const deliveryStatusType = (status) => ({ success: 'success', failed: 'danger', pending: 'info', retrying: 'warning', skipped: 'info' }[status] || 'info')
const channelNames = (ids) => ids.map(id => channels.value.find(channel => channel.id === id)?.name || id).join('、')
const formatTime = (value) => value ? new Date(Number(value)).toLocaleString() : '—'

const loadAll = async () => {
  loading.value = true
  try {
    const [channelRes, policyRes, overviewRes] = await Promise.all([
      API.notificationChannels(),
      API.notificationPolicies(),
      API.notificationOverview({ days: trendDays.value })
    ])
    channels.value = channelRes?.resData?.rows || []
    policies.value = policyRes?.resData?.rows || []
    overview.value = overviewRes?.resData || {}
    deliveryCounts.value = overview.value.deliveries?.counts || {}
    await Promise.all([loadDeliveries(), loadTaskOptions()])
    await nextTick()
    renderTrend()
  } finally {
    loading.value = false
  }
}

const changeTrendRange = async (days) => {
  if (trendDays.value === days) return
  trendDays.value = days
  const response = await API.notificationOverview({ days })
  overview.value = response?.resData || {}
  await nextTick()
  renderTrend()
}

const renderTrend = () => {
  if (!trendChartRef.value || !overview.value) return
  if (!trendChart) {
    trendChart = echarts.init(trendChartRef.value)
  }
  const trend = overview.value.trend || []
  const textColor = getComputedStyle(document.documentElement).getPropertyValue('--text-secondary').trim() || '#7a8494'
  const splitColor = getComputedStyle(document.documentElement).getPropertyValue('--border-color').trim() || '#e8ebf0'
  trendChart.setOption({
    animationDuration: 240,
    color: ['#409eff', '#52c41a', '#faad14', '#f56c6c'],
    tooltip: { trigger: 'axis' },
    legend: {
      top: 0,
      right: 0,
      textStyle: { color: textColor },
      data: [
        t('notificationSettings.trendAlarms'),
        t('notificationSettings.trendInbox'),
        t('notificationSettings.trendDelivered'),
        t('notificationSettings.trendFailed')
      ]
    },
    grid: { left: 12, right: 16, top: 40, bottom: 8, containLabel: true },
    xAxis: {
      type: 'category',
      boundaryGap: true,
      data: trend.map(item => item.date.slice(5)),
      axisLine: { lineStyle: { color: splitColor } },
      axisTick: { show: false },
      axisLabel: { color: textColor }
    },
    yAxis: {
      type: 'value',
      minInterval: 1,
      axisLabel: { color: textColor },
      splitLine: { lineStyle: { color: splitColor, type: 'dashed' } }
    },
    series: [
      {
        name: t('notificationSettings.trendAlarms'),
        type: 'bar',
        barMaxWidth: 24,
        data: trend.map(item => Number(item.alarms || 0))
      },
      {
        name: t('notificationSettings.trendInbox'),
        type: 'line',
        smooth: true,
        symbolSize: 5,
        data: trend.map(item => Number(item.inbox || 0))
      },
      {
        name: t('notificationSettings.trendDelivered'),
        type: 'line',
        smooth: true,
        symbolSize: 5,
        data: trend.map(item => Number(item.delivered || 0))
      },
      {
        name: t('notificationSettings.trendFailed'),
        type: 'line',
        smooth: true,
        symbolSize: 5,
        data: trend.map(item => Number(item.failed || 0))
      }
    ]
  }, true)
}

const loadTaskOptions = async () => {
  try {
    const response = await API.getChannelList({ pageNum: 1, pageSize: 1000, channelStatus: -1 })
    const rows = response?.resData?.rows || []
    const options = []
    rows.forEach((channel) => {
      ;(channel.taskList || []).forEach((task) => {
        const value = task.taskId
        if (!value) return
        options.push({
          value,
          label: `${channel.channelName || channel.videoChannelId} · ${task.algorithmName || task.algorithmId || value}`
        })
      })
    })
    const unique = new Map(options.map(item => [item.value, item]))
    taskOptions.value = [...unique.values()].sort((a, b) => a.label.localeCompare(b.label))
  } catch {
    taskOptions.value = []
  }
}

const loadDeliveries = async () => {
  deliveryLoading.value = true
  try {
    const response = await API.notificationDeliveries(deliveryFilter)
    deliveries.value = response?.resData?.rows || []
    deliveryTotal.value = Number(response?.resData?.total || 0)
    deliveryCounts.value = response?.resData?.counts || {}
  } finally {
    deliveryLoading.value = false
  }
}

const openChannelDialog = (row) => {
  channelDialog.form = row ? { ...row, categories: [...(row.categories || [])] } : emptyChannel()
  channelDialog.visible = true
}

const saveChannel = async () => {
  const form = channelDialog.form
  if (!form.name?.trim() || !form.url?.trim()) {
    ElMessage.warning(t('notificationSettings.nameUrlRequired'))
    return
  }
  saving.value = true
  try {
    await API.notificationSaveChannel({ ...form, name: form.name.trim(), url: form.url.trim() })
    ElMessage.success(t('common.operationSucceeded'))
    channelDialog.visible = false
    await loadAll()
  } finally {
    saving.value = false
  }
}

const removeChannel = async (row) => {
  try {
    await ElMessageBox.confirm(t('notificationSettings.deleteChannelConfirm', { name: row.name }), t('common.notice'), { type: 'warning' })
    await API.notificationDeleteChannel(row.id)
    ElMessage.success(t('common.operationSucceeded'))
    await loadAll()
  } catch {}
}

const openPolicyDialog = (row) => {
  policyDialog.form = row ? { ...row, channelIds: [...(row.channelIds || [])] } : emptyPolicy()
  policyDialog.visible = true
}

const savePolicy = async () => {
  if (!policyDialog.form.taskId) {
    ElMessage.warning(t('notificationSettings.selectTask'))
    return
  }
  saving.value = true
  try {
    await API.notificationSavePolicy(policyDialog.form)
    ElMessage.success(t('common.operationSucceeded'))
    policyDialog.visible = false
    await loadAll()
  } finally {
    saving.value = false
  }
}

const removePolicy = async (row) => {
  try {
    await ElMessageBox.confirm(t('notificationSettings.deletePolicyConfirm'), t('common.notice'), { type: 'warning' })
    await API.notificationDeletePolicy(row.taskId)
    ElMessage.success(t('common.operationSucceeded'))
    await loadAll()
  } catch {}
}

onMounted(async () => {
  await loadAll()
  trendResizeObserver = new ResizeObserver(() => trendChart?.resize())
  if (trendChartRef.value) trendResizeObserver.observe(trendChartRef.value)
})

onBeforeUnmount(() => {
  trendResizeObserver?.disconnect()
  trendResizeObserver = null
  trendChart?.dispose()
  trendChart = null
})
</script>

<style scoped lang="scss">
.notification-settings { padding: 18px 0 4px; }
.settings-head { display: flex; align-items: flex-start; justify-content: space-between; gap: 16px; }
.settings-head h2 { margin: 0; font-size: 17px; color: var(--text-primary); }
.settings-head p { margin: 6px 0 0; font-size: 12px; color: var(--text-secondary); }
.overview-row { display: grid; grid-template-columns: repeat(6, minmax(0, 1fr)); gap: 10px; margin: 16px 0 12px; }
.overview-card { min-height: 82px; border: 1px solid var(--border-color); border-radius: 8px; padding: 11px 13px; background: var(--bg-secondary); display: flex; flex-direction: column; justify-content: center; gap: 5px; }
.overview-card span { color: var(--text-secondary); font-size: 12px; }
.overview-card strong { color: var(--text-primary); font-size: 22px; line-height: 1.1; }
.overview-card strong small { color: var(--text-secondary); font-size: 12px; font-weight: 400; }
.overview-card > small { color: var(--text-secondary); font-size: 11px; font-weight: 400; line-height: 1.35; }
.overview-card .warning-value { color: var(--warning-color, #e6a23c); }
.overview-card.is-danger strong { color: var(--danger-color, #d9534f); }
.dashboard-panel { border: 1px solid var(--border-color); border-radius: 8px; padding: 14px 16px 8px; margin-bottom: 10px; background: var(--bg-secondary); }
.dashboard-head { display: flex; align-items: flex-start; justify-content: space-between; gap: 16px; }
.dashboard-head h3 { margin: 0; color: var(--text-primary); font-size: 14px; }
.dashboard-head p { margin: 5px 0 0; color: var(--text-secondary); font-size: 11px; }
.trend-range { display: inline-flex; padding: 2px; border: 1px solid var(--border-color); border-radius: 7px; background: var(--bg-white); }
.trend-range button { border: 0; border-radius: 5px; padding: 4px 9px; color: var(--text-secondary); background: transparent; font-size: 11px; cursor: pointer; }
.trend-range button.active { color: var(--primary-color); background: var(--el-color-primary-light-9); }
.trend-chart { width: 100%; height: 250px; margin-top: 8px; }
.settings-tabs { margin-top: 8px; }
.tab-toolbar { display: flex; align-items: center; gap: 10px; margin-bottom: 10px; }
.delivery-filters { justify-content: flex-end; }
.settings-table { width: 100%; }
.category-tag { margin: 2px 4px 2px 0; }
.settings-pagination { margin-top: 12px; justify-content: flex-end; }
.form-grid { display: grid; grid-template-columns: 1fr 1fr; gap: 0 16px; }
.form-hint { color: var(--text-secondary); font-size: 11px; line-height: 1.5; margin-top: 5px; }
@media (max-width: 860px) {
  .overview-row { grid-template-columns: repeat(2, minmax(0, 1fr)); }
  .dashboard-head { flex-direction: column; }
  .form-grid { grid-template-columns: 1fr; }
}
</style>
