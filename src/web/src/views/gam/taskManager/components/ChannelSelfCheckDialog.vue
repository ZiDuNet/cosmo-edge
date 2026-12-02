<template>
  <el-dialog
    v-model="show"
    :title="t('selfCheck.title')"
    width="min(820px, calc(100vw - 48px))"
    class="ui-admin-dialog ui-scroll-dialog channel-self-check-dialog"
    @close="close"
  >
    <div class="self-check-header">
      <div>
        <strong>{{ props.camera?.channelName || '—' }}</strong>
        <span>{{ props.camera?.videoChannelId || '—' }}</span>
      </div>
      <span class="self-check-hint">{{ t('selfCheck.hint') }}</span>
    </div>

    <div class="self-check-toolbar">
      <label for="self-check-model">{{ t('selfCheck.model') }}</label>
      <el-select
        id="self-check-model"
        v-model="algorithmCode"
        clearable
        :placeholder="t('selfCheck.modelPlaceholder')"
        :disabled="running"
      >
        <el-option
          v-for="task in modelOptions"
          :key="task.taskId || task.algorithmId"
          :label="resolveResourceAlgorithmName(task)"
          :value="task.algorithmId"
        />
      </el-select>
      <el-button type="primary" :loading="running" @click="runCheck">
        {{ running ? t('selfCheck.running') : report ? t('selfCheck.rerun') : t('selfCheck.start') }}
      </el-button>
    </div>

    <div v-if="error" class="self-check-error" role="alert">{{ error }}</div>
    <div v-if="running" class="self-check-progress" aria-live="polite">
      <span class="self-check-spinner" aria-hidden="true" />
      <div>
        <strong>{{ t('selfCheck.runningTitle') }}</strong>
        <small>{{ t('selfCheck.runningHint') }}</small>
      </div>
    </div>

    <template v-if="report">
      <div class="self-check-summary" :class="stateClass(report.overall)">
        <strong>{{ stateText(report.overall) }}</strong>
        <span>{{ t('selfCheck.duration', { value: formatMilliseconds(report.durationMs) }) }}</span>
        <span>{{ t('selfCheck.checkId', { value: report.checkId || '—' }) }}</span>
      </div>

      <div class="self-check-stages">
        <div
          v-for="stage in report.stages"
          :key="stage.key"
          class="self-check-stage"
          :class="stateClass(stage.state)"
        >
          <div class="self-check-stage-head">
            <span>{{ stageText(stage.key) }}</span>
            <strong>{{ stateText(stage.state) }}</strong>
          </div>
          <p>{{ reasonText(stage.reason) }}</p>
          <small v-if="stage.detail">{{ stage.detail }}</small>
          <small>{{ formatMilliseconds(stage.durationMs) }}</small>
        </div>
      </div>

      <div class="self-check-metrics">
        <div><span>{{ t('selfCheck.metric.resolution') }}</span><strong>{{ resolution }}</strong></div>
        <div><span>{{ t('selfCheck.metric.pixelFormat') }}</span><strong>{{ report.pixelFormat || '—' }}</strong></div>
        <div><span>{{ t('selfCheck.metric.codec') }}</span><strong>{{ report.codec || '—' }}</strong></div>
        <div><span>{{ t('selfCheck.metric.decoder') }}</span><strong>{{ report.decoderBackend || report.decoder || '—' }}</strong></div>
        <div><span>{{ t('selfCheck.metric.jpeg') }}</span><strong>{{ jpegSize }}</strong></div>
        <div><span>{{ t('selfCheck.metric.inference') }}</span><strong>{{ modelLatency }}</strong></div>
        <div><span>{{ t('selfCheck.metric.targets') }}</span><strong>{{ report.model?.targetCount ?? 0 }}</strong></div>
        <div><span>{{ t('selfCheck.metric.nodes') }}</span><strong>{{ nodeSummary }}</strong></div>
      </div>

      <div v-if="report.model?.algorithmCode" class="self-check-model">
        <div>
          <span>{{ t('selfCheck.model') }}</span>
          <strong>{{ report.model.algorithmName || report.model.algorithmCode }}</strong>
        </div>
        <div>
          <span>{{ t('selfCheck.modelBound') }}</span>
          <strong>{{ report.model.boundToCamera ? t('selfCheck.boolean.yes') : t('selfCheck.boolean.no') }}</strong>
        </div>
        <div>
          <span>{{ t('selfCheck.modelReady') }}</span>
          <strong>{{ report.model.ready ? t('selfCheck.boolean.yes') : t('selfCheck.boolean.no') }}</strong>
        </div>
        <div>
          <span>{{ t('selfCheck.inferenceStatus') }}</span>
          <strong>{{ stateText(report.model.status) }}</strong>
        </div>
      </div>

      <div v-if="report.recommendations?.length" class="self-check-recommendations">
        <strong>{{ t('selfCheck.recommendations') }}</strong>
        <ul>
          <li v-for="item in report.recommendations" :key="item">{{ recommendationText(item) }}</li>
        </ul>
      </div>
    </template>

    <template #footer>
      <el-button @click="close">{{ t('action.close') }}</el-button>
    </template>
  </el-dialog>
</template>

<script setup>
import { computed, getCurrentInstance, ref, watch } from 'vue'
import { t } from '@/i18n'
import { formatMilliseconds } from '@/utils/cameraRuntime'
import { resolveResourceAlgorithmName } from '@/utils/i18nResource'

const props = defineProps({
  visible: {
    type: Boolean,
    default: false
  },
  camera: {
    type: Object,
    default: null
  }
})
const emit = defineEmits(['update:visible'])
const { proxy } = getCurrentInstance()

const show = ref(false)
const running = ref(false)
const algorithmCode = ref('')
const report = ref(null)
const error = ref('')
let runSequence = 0

const modelOptions = computed(() => (props.camera?.taskList || []).filter((task) => task.algorithmId))
const resolution = computed(() => {
  const width = Number(report.value?.width || 0)
  const height = Number(report.value?.height || 0)
  return width > 0 && height > 0 ? `${width} × ${height}` : '—'
})
const jpegSize = computed(() => {
  const bytes = Number(report.value?.jpegBytes || 0)
  if (bytes <= 0) return '—'
  return bytes >= 1024 * 1024 ? `${(bytes / 1024 / 1024).toFixed(1)} MB` : `${(bytes / 1024).toFixed(1)} KB`
})
const modelLatency = computed(() => {
  const value = Number(report.value?.model?.inferenceMs || 0)
  return value > 0 ? formatMilliseconds(value) : '—'
})
const nodeSummary = computed(() => {
  const nodes = Number(report.value?.model?.nodeCount || 0)
  const failed = Number(report.value?.model?.failedNodeCount || 0)
  return nodes > 0 ? `${nodes - failed} / ${nodes}` : '—'
})

const stateClass = (state) => {
  if (state === 'passed' || state === 'healthy') return 'is-passed'
  if (state === 'failed' || state === 'error') return 'is-failed'
  if (state === 'attention') return 'is-attention'
  return 'is-skipped'
}

const stateText = (state) => {
  if (!state) return '—'
  const key = `selfCheck.state.${state}`
  const value = t(key)
  return value === key ? state : value
}

const stageText = (key) => {
  const i18nKey = `selfCheck.stage.${key}`
  const value = t(i18nKey)
  return value === i18nKey ? key : value
}

const reasonText = (reason) => {
  if (!reason) return '—'
  const key = `selfCheck.reason.${reason}`
  const value = t(key)
  return value === key ? reason : value
}

const recommendationText = (recommendation) => {
  const key = `selfCheck.recommendation.${recommendation}`
  const value = t(key)
  return value === key ? recommendation : value
}

const runCheck = async () => {
  const videoChannelId = props.camera?.videoChannelId
  if (!videoChannelId) return
  const sequence = ++runSequence
  running.value = true
  report.value = null
  error.value = ''
  try {
    const response = await proxy.$API.runCameraSelfCheck({
      videoChannelId,
      algorithmCode: algorithmCode.value || '',
      timeoutMs: 10000
    })
    if (sequence !== runSequence) return
    if (!response) throw new Error('self-check request unavailable')
    report.value = response?.resData?.report || null
    if (!report.value) throw new Error(t('selfCheck.emptyResult'))
  } catch (requestError) {
    if (sequence === runSequence) {
      error.value = requestError?.resMsg?.[0]?.msgText || requestError?.message || t('selfCheck.requestFailed')
    }
  } finally {
    if (sequence === runSequence) running.value = false
  }
}

const reset = () => {
  runSequence += 1
  running.value = false
  algorithmCode.value = modelOptions.value[0]?.algorithmId || ''
  report.value = null
  error.value = ''
}

const close = () => {
  show.value = false
  emit('update:visible', false)
}

watch(
  () => props.visible,
  (visible) => {
    show.value = visible
    if (!visible) {
      reset()
      return
    }
    reset()
    queueMicrotask(runCheck)
  }
)
</script>

<style scoped>
.self-check-dialog :deep(.el-dialog__body) { padding-top: 12px; }
.self-check-header { display: flex; align-items: flex-start; justify-content: space-between; gap: 16px; padding-bottom: 12px; }
.self-check-header > div { display: flex; flex-direction: column; gap: 3px; }
.self-check-header strong { color: var(--text-primary); font-size: 15px; }
.self-check-header span { color: var(--text-secondary); font-size: 12px; }
.self-check-hint { max-width: 390px; text-align: right; line-height: 1.6; }
.self-check-toolbar { display: flex; align-items: center; flex-wrap: wrap; gap: 10px; padding: 12px; border: 1px solid var(--border-light); border-radius: 6px; background: var(--bg-subtle, rgba(127, 127, 127, .04)); }
.self-check-toolbar label { color: var(--text-secondary); font-size: 12px; }
.self-check-toolbar :deep(.el-select) { width: min(280px, 100%); }
.self-check-error { margin-top: 12px; padding: 9px 12px; border-radius: 6px; color: var(--el-color-danger); background: rgba(220, 70, 70, .08); font-size: 12px; line-height: 1.6; }
.self-check-progress { display: flex; align-items: center; gap: 12px; margin-top: 14px; padding: 14px; border: 1px solid var(--border-light); border-radius: 6px; }
.self-check-spinner { width: 18px; height: 18px; flex: none; border: 2px solid var(--border-color); border-top-color: var(--primary-color); border-radius: 50%; animation: self-check-spin .8s linear infinite; }
@keyframes self-check-spin { to { transform: rotate(360deg); } }
.self-check-progress div { display: flex; flex-direction: column; gap: 3px; }
.self-check-progress small { color: var(--text-secondary); font-size: 12px; }
.self-check-summary { display: flex; align-items: center; flex-wrap: wrap; gap: 8px 16px; margin-top: 14px; padding: 10px 12px; border-left: 3px solid currentColor; border-radius: 6px; font-size: 12px; }
.self-check-summary strong { font-size: 14px; }
.self-check-summary span { color: var(--text-secondary); }
.self-check-stages { display: grid; grid-template-columns: repeat(4, minmax(0, 1fr)); gap: 8px; margin-top: 10px; }
.self-check-stage { min-width: 0; padding: 10px; border: 1px solid var(--border-light); border-left-width: 3px; border-radius: 6px; }
.self-check-stage-head { display: flex; align-items: center; justify-content: space-between; gap: 8px; }
.self-check-stage-head span { color: var(--text-secondary); font-size: 12px; }
.self-check-stage-head strong { font-size: 12px; }
.self-check-stage p { margin: 6px 0 4px; overflow: hidden; color: var(--text-primary); font-size: 12px; text-overflow: ellipsis; white-space: nowrap; }
.self-check-stage small { display: block; overflow: hidden; color: var(--text-secondary); font-size: 11px; text-overflow: ellipsis; white-space: nowrap; }
.self-check-metrics { display: grid; grid-template-columns: repeat(4, minmax(0, 1fr)); gap: 1px; margin-top: 10px; overflow: hidden; border: 1px solid var(--border-light); border-radius: 6px; background: var(--border-light); }
.self-check-metrics > div { display: flex; flex-direction: column; gap: 2px; padding: 8px 10px; background: var(--bg-white, #fff); }
.self-check-metrics span, .self-check-model span { color: var(--text-secondary); font-size: 11px; }
.self-check-metrics strong, .self-check-model strong { font-size: 13px; font-variant-numeric: tabular-nums; }
.self-check-model { display: grid; grid-template-columns: repeat(4, minmax(0, 1fr)); gap: 12px; margin-top: 10px; padding: 10px 12px; border: 1px solid var(--border-light); border-radius: 6px; }
.self-check-model > div { display: flex; flex-direction: column; gap: 3px; min-width: 0; }
.self-check-model strong { overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.self-check-recommendations { margin-top: 10px; padding: 10px 12px; border-radius: 6px; background: var(--bg-subtle, rgba(127, 127, 127, .04)); }
.self-check-recommendations strong { font-size: 12px; }
.self-check-recommendations ul { margin: 6px 0 0; padding-left: 18px; color: var(--text-secondary); font-size: 12px; line-height: 1.7; }
.is-passed { color: var(--theme-success, #2f9e6f); }
.is-failed { color: var(--el-color-danger); }
.is-attention { color: var(--el-color-warning); }
.is-skipped { color: var(--text-secondary); }
.is-passed.self-check-stage, .is-failed.self-check-stage, .is-attention.self-check-stage, .is-skipped.self-check-stage { border-left-color: currentColor; }
.is-passed.self-check-summary { background: rgba(47, 158, 111, .08); }
.is-failed.self-check-summary { background: rgba(220, 70, 70, .08); }
.is-attention.self-check-summary { background: rgba(230, 162, 60, .08); }
@media (max-width: 720px) {
  .self-check-stages, .self-check-metrics, .self-check-model { grid-template-columns: repeat(2, minmax(0, 1fr)); }
  .self-check-hint { text-align: left; }
  .self-check-header { flex-direction: column; }
}
</style>
