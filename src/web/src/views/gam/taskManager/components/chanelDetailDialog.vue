<template>
  <el-dialog v-model="show" :title="t('glossary.cameraDetails')" width="min(880px, calc(100vw - 48px))" @close="emit('update:visible', false)" class="ui-admin-dialog ui-scroll-dialog channel-detail-dialog">
    <dl class="channel-detail-grid">
      <div class="channel-detail-wide"><dt>{{ t('field.channelName') }}</dt><dd class="channel-detail-name">{{ props.detailChannel.channelName || '—' }}</dd></div>
      <div><dt>{{ t('field.channelNo') }}</dt><dd class="channel-detail-code">{{ props.detailChannel.videoChannelId ?? '—' }}</dd></div>
      <div><dt>{{ t('glossary.accessType') }}</dt><dd>{{ props.detailChannel.channelTypeLabel || '—' }}</dd></div>
      <div><dt>{{ t('field.resolution') }}</dt><dd>{{ props.detailChannel.resolution || '—' }}</dd></div>
      <div><dt>{{ t('field.videoCodec') }}</dt><dd>{{ props.detailChannel.codec || '—' }}</dd></div>
      <div><dt>{{ t('glossary.frameRate') }}</dt><dd>{{ props.detailChannel.fps || '—' }}</dd></div>
      <div><dt>{{ t('field.decoder') }}</dt><dd>{{ props.detailChannel.decoder || 'auto' }}</dd></div>
      <div><dt>{{ t('field.decoderBackend') }}</dt><dd>{{ props.detailChannel.decoderBackend || '—' }}</dd></div>
      <div v-if="props.detailChannel.motionGateEnabled"><dt>{{ t('motionGate.runtimeState') }}</dt><dd>{{ motionGateStateText(props.detailChannel.motionGateState) }} · {{ (Number(props.detailChannel.motionGateScore || 0) * 100).toFixed(1) }}% · {{ t('motionGate.skippedFrames') }} {{ props.detailChannel.motionGateSkippedFrames || 0 }}</dd></div>
      <div><dt>{{ t('field.status') }}</dt><dd><span class="channel-detail-status" :class="{ 'is-online': props.detailChannel.channelStatus === 1 }"><i aria-hidden="true" />{{ props.detailChannel.channelStatus === 1 ? t('status.online') : t('status.offline') }}</span></dd></div>
      <div v-if="runtimeStatus" class="channel-detail-wide channel-runtime-section">
        <div class="channel-runtime-heading">
          <dt>{{ t('runtime.title') }}</dt>
          <span class="channel-runtime-overall" :class="runtimeStateClass(runtimeStatus.overall)">{{ runtimeStateText(runtimeStatus.overall) }}</span>
          <span class="channel-runtime-sampled">{{ t('runtime.sampledAt') }} {{ formatAlarmTime(runtimeStatus.sampledAtMs) }}</span>
        </div>
        <div class="channel-runtime-stages">
          <div v-for="item in runtimeStageCards" :key="item.key" class="channel-runtime-stage" :class="runtimeStateClass(item.stage.state)">
            <span class="channel-runtime-stage-label">{{ t(item.labelKey) }}</span>
            <strong>{{ runtimeStateText(item.stage.state) }}</strong>
            <small>{{ runtimeReasonText(item.stage.reason) || '—' }}</small>
          </div>
        </div>
        <div class="channel-runtime-metrics">
          <div><span>{{ t('runtime.metric.sourceFps') }}</span><strong>{{ Number(runtimeStatus.metrics?.sourceFps || 0).toFixed(1) }} fps</strong></div>
          <div><span>{{ t('runtime.metric.lastFrameAge') }}</span><strong>{{ formatFrameAge(runtimeStatus.metrics?.lastFrameAgeMs) }}</strong></div>
          <div><span>{{ t('runtime.metric.inferenceFps') }}</span><strong>{{ Number(runtimeStatus.metrics?.inferenceFps || 0).toFixed(1) }} fps</strong></div>
          <div><span>{{ t('runtime.metric.queueDepth') }}</span><strong>{{ runtimeStatus.metrics?.queueDepth ?? 0 }}</strong></div>
          <div><span>{{ t('runtime.metric.processFps') }}</span><strong>{{ Number(runtimeStatus.metrics?.processFps || 0).toFixed(1) }}/s</strong></div>
          <div><span>{{ t('runtime.metric.discardFps') }}</span><strong>{{ Number(runtimeStatus.metrics?.discardFps || 0).toFixed(2) }}/s</strong></div>
          <div><span>{{ t('runtime.metric.nodeDuration') }}</span><strong>{{ formatMilliseconds(runtimeStatus.metrics?.averageNodeDurationMs) }}</strong></div>
          <div><span>{{ t('runtime.metric.reconnectCount') }}</span><strong>{{ runtimeStatus.metrics?.reconnectCount ?? 0 }}</strong></div>
        </div>
        <div v-if="runtimeStatus.tasks?.length" class="channel-runtime-tasks">
          <div class="channel-runtime-task channel-runtime-task-head">
            <span>{{ t('runtime.task.algorithm') }}</span>
            <span>{{ t('runtime.task.state') }}</span>
            <span>{{ t('runtime.task.fps') }}</span>
            <span>{{ t('runtime.task.queue') }}</span>
            <span>{{ t('runtime.task.duration') }}</span>
          </div>
          <div v-for="item in runtimeStatus.tasks" :key="item.taskId || item.algorithmId" class="channel-runtime-task">
            <span :title="`${item.algorithmName || item.algorithmId || ''} ${item.taskId || ''}`">{{ item.algorithmName || item.algorithmId || '—' }}</span>
            <span class="channel-runtime-task-state" :class="runtimeStateClass(item.runtimeState)">{{ runtimeStateText(item.runtimeState) }}</span>
            <span>{{ Number(item.fps || 0).toFixed(1) }}</span>
            <span>{{ item.queueDepth ?? 0 }}</span>
            <span>{{ formatMilliseconds(item.averageNodeDurationMs) }}</span>
          </div>
        </div>
        <div class="channel-runtime-alarm">
          <span>{{ t('runtime.lastAlarm') }}</span>
          <strong v-if="runtimeStatus.lastAlarm?.eventId">{{ formatAlarmTime(runtimeStatus.lastAlarm.timestamp) }}</strong>
          <strong v-else>—</strong>
          <code v-if="runtimeStatus.lastAlarm?.eventId">{{ runtimeStatus.lastAlarm.eventId }}</code>
        </div>
      </div>
      <div class="channel-detail-wide"><dt>{{ t('glossary.streamAddress') }}</dt><dd class="channel-detail-code">{{ props.detailChannel.url || '—' }}</dd></div>
      <div class="channel-detail-wide"><dt>{{ t('glossary.algorithmService') }}</dt><dd>
        <div v-for="(item, idx) in props.detailChannel.algorithms" :key="idx" class="channel-detail-task">
          <span>{{ resolveResourceAlgorithmName(item) }}</span>
          <span class="channel-detail-status" :class="{ 'is-online': item.status === 1 }">{{ item.status === 1 ? t('status.running') : item.statusText }}</span>
          <span v-if="item.workday" class="channel-detail-schedule">{{ item.workday }}</span>
        </div>
        <span v-if="!props.detailChannel.algorithms?.length">—</span>
      </dd></div>
      <div v-if="cameraStatusReason(props.detailChannel)" class="channel-detail-wide"><dt>{{ t('cameraDiagnostics.reason') }}</dt><dd class="channel-error">{{ cameraStatusReason(props.detailChannel) }}</dd></div>
    </dl>
    <template #footer><el-button @click="show = false">{{ t('action.close') }}</el-button></template>
  </el-dialog>
</template>

<script setup>
import { computed, ref, watch } from 'vue'
import { t } from '@/i18n'
import { cameraStatusReason } from '@/utils/cameraStatus'
import {
  formatAlarmTime,
  formatFrameAge,
  formatMilliseconds,
  runtimeReasonText,
  runtimeStageDefinitions,
  runtimeStateClass,
  runtimeStateText
} from '@/utils/cameraRuntime'
import { resolveResourceAlgorithmName } from '@/utils/i18nResource'

const props = defineProps({
  visible: {
    type: Boolean,
    default: false
  },
  detailChannel: {
    type: Object,
    default: () => ({})
  },
  runtimeStatus: {
    type: Object,
    default: null
  }
})

const emit = defineEmits(['update:visible'])
const show = ref(false)
const motionGateStateText = (state) => {
  switch (state) {
    case 'warmup':
      return t('motionGate.state.warmup')
    case 'active':
      return t('motionGate.state.active')
    case 'idle':
      return t('motionGate.state.idle')
    case 'bypassed':
      return t('motionGate.state.bypassed')
    default:
      return t('motionGate.state.disabled')
  }
}
const runtimeStageCards = computed(() =>
  runtimeStageDefinitions.map((item) => ({
    ...item,
    stage: props.runtimeStatus?.[item.key] || {}
  }))
)

watch(() => props.visible, (val) => {
  show.value = val
})
</script>

<style scoped>
.channel-detail-grid { display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 0 24px; margin: 0; }
.channel-detail-grid > div { padding: 12px 0; min-width: 0; border-bottom: 1px solid var(--border-light); }
.channel-detail-grid > div:last-child { border-bottom: 0; }
.channel-detail-grid dt { margin: 0 0 6px; color: var(--text-secondary); font-size: 12px; line-height: 18px; }
.channel-detail-grid dd { margin: 0; color: var(--text-primary); font-size: 13px; line-height: 21px; overflow-wrap: anywhere; }
.channel-detail-wide { grid-column: 1 / -1; }
.channel-detail-grid .channel-detail-name { font-size: 16px; font-weight: 600; }
.channel-detail-code { font-family: ui-monospace, SFMono-Regular, Consolas, monospace; font-variant-numeric: tabular-nums; }
.channel-detail-status { display: inline-flex; align-items: center; gap: 6px; color: var(--text-secondary); font-size: 12px; }
.channel-detail-status.is-online { color: var(--theme-success, var(--el-color-success)); }
.channel-detail-status i { width: 6px; height: 6px; border-radius: 50%; background: currentColor; }
.channel-detail-task { display: flex; align-items: baseline; flex-wrap: wrap; gap: 4px 12px; padding: 4px 0; }
.channel-detail-schedule { color: var(--text-secondary); font-size: 12px; }
.channel-runtime-section { padding-top: 14px; }
.channel-runtime-heading { display: flex; align-items: center; flex-wrap: wrap; gap: 8px 12px; margin-bottom: 10px; }
.channel-runtime-heading dt { margin: 0; }
.channel-runtime-overall { padding: 2px 8px; border-radius: 10px; font-size: 12px; font-weight: 600; }
.channel-runtime-sampled { margin-left: auto; color: var(--text-secondary); font-size: 11px; }
.channel-runtime-stages { display: grid; grid-template-columns: repeat(4, minmax(0, 1fr)); gap: 8px; }
.channel-runtime-stage { min-width: 0; padding: 9px 10px; border: 1px solid var(--border-light); border-left-width: 3px; border-radius: 6px; background: var(--bg-subtle, rgba(127, 127, 127, 0.04)); }
.channel-runtime-stage span, .channel-runtime-stage small { display: block; color: var(--text-secondary); font-size: 11px; line-height: 17px; }
.channel-runtime-stage strong { display: block; margin: 1px 0 3px; font-size: 13px; }
.channel-runtime-stage small { overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.channel-runtime-metrics { display: grid; grid-template-columns: repeat(4, minmax(0, 1fr)); gap: 1px; margin-top: 10px; overflow: hidden; border: 1px solid var(--border-light); border-radius: 6px; background: var(--border-light); }
.channel-runtime-metrics > div { display: flex; flex-direction: column; gap: 2px; padding: 8px 10px; background: var(--bg-white, #fff); }
.channel-runtime-metrics span { color: var(--text-secondary); font-size: 11px; }
.channel-runtime-metrics strong { font-size: 13px; font-variant-numeric: tabular-nums; }
.channel-runtime-tasks { margin-top: 10px; border: 1px solid var(--border-light); border-radius: 6px; overflow: hidden; }
.channel-runtime-task { display: grid; grid-template-columns: minmax(0, 2.2fr) 0.9fr 0.7fr 0.7fr 0.9fr; gap: 8px; align-items: center; padding: 7px 10px; font-size: 12px; border-top: 1px solid var(--border-light); }
.channel-runtime-task:first-child { border-top: 0; }
.channel-runtime-task span { overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.channel-runtime-task-head { color: var(--text-secondary); background: var(--bg-subtle, rgba(127, 127, 127, 0.05)); font-size: 11px; }
.channel-runtime-task-state { font-weight: 600; }
.channel-runtime-alarm { display: flex; align-items: center; flex-wrap: wrap; gap: 8px; margin-top: 10px; color: var(--text-secondary); font-size: 12px; }
.channel-runtime-alarm strong { color: var(--text-primary); }
.channel-runtime-alarm code { color: var(--text-secondary); font-size: 11px; }
.is-ok { color: var(--theme-success, #2f9e6f); }
.is-warning { color: var(--el-color-warning); }
.is-error { color: var(--el-color-danger); }
.is-idle { color: var(--text-secondary); }
.channel-runtime-stage.is-ok { border-left-color: var(--theme-success, #2f9e6f); }
.channel-runtime-stage.is-warning { border-left-color: var(--el-color-warning); }
.channel-runtime-stage.is-error { border-left-color: var(--el-color-danger); }
.channel-runtime-stage.is-idle { border-left-color: var(--border-color); }
@media (max-width: 600px) { .channel-detail-grid { grid-template-columns: minmax(0, 1fr); } }
@media (max-width: 720px) { .channel-runtime-stages, .channel-runtime-metrics { grid-template-columns: repeat(2, minmax(0, 1fr)); } }
.channel-error {
  color: var(--el-color-danger);
  font-size: 12px;
  line-height: 1.5;
  overflow-wrap: anywhere;
}
</style>
