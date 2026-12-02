<template>
  <div v-if="results.length" class="vlm-results">
    <div class="vlm-heading">{{ $t('vlmResults.title') }}</div>
    <div v-if="eventId">{{ $t('vlmResults.eventId') }}: {{ eventId }}</div>
    <div v-for="(result, index) in results" :key="`${result.nodeId}:${result.targetId}:${index}`" class="vlm-answer">
      <div v-if="result.provider || result.modelName" class="vlm-model">
        {{ $t('vlmResults.model') }}: {{ [result.provider, result.modelName].filter(Boolean).join(' / ') }}
      </div>
      <div class="vlm-badges">
        <span v-if="result.status" :class="['vlm-decision', result.status]">{{ decisionText(result.status) }}</span>
        <span v-if="result.severity" :class="['vlm-severity', result.severity]">{{ severityText(result.severity) }}</span>
        <span v-if="hasConfidence(result)" class="vlm-confidence">
          {{ $t('vlmResults.confidence') }} {{ (result.confidence * 100).toFixed(0) }}%
        </span>
        <span v-if="result.needHumanReview" class="vlm-review">{{ $t('vlmResults.needHumanReview') }}</span>
      </div>
      <div v-if="result.category">{{ $t('vlmResults.category') }}: {{ result.category }}</div>
      <div>{{ $t('vlmResults.question') }}: {{ result.question || '-' }}</div>
      <div class="answer-text">
        {{ $t('vlmResults.answer') }}: {{ result.description || result.answer || $t('vlmResults.emptyAnswer') }}
      </div>
      <ul v-if="result.suggestions?.length" class="vlm-suggestions">
        <li v-for="(suggestion, suggestionIndex) in result.suggestions" :key="suggestionIndex">{{ suggestion }}</li>
      </ul>
      <div>{{ $t('vlmResults.duration') }}: {{ formatDuration(result.durationMs) }}</div>
      <div v-if="result.promptTokens || result.completionTokens">
        {{ $t('vlmResults.tokens') }}: {{ result.promptTokens || 0 }} / {{ result.completionTokens || 0 }}
      </div>
      <div v-if="result.batchSize > 1">{{ $t('vlmResults.batchSize') }}: {{ result.batchSize }}</div>
      <template v-if="showFrame">
        <div>{{ $t('vlmResults.frameIndex') }}: {{ result.frameIndex || '-' }}</div>
        <div>{{ $t('vlmResults.frameTimestamp') }}: {{ result.timestamp || '-' }}</div>
      </template>
    </div>
  </div>
</template>

<script setup>
import { useI18n } from 'vue-i18n'

defineProps({
  results: { type: Array, default: () => [] },
  showFrame: { type: Boolean, default: false },
  eventId: { type: String, default: '' }
})
const { t } = useI18n()
const formatDuration = value => typeof value === 'number' && Number.isFinite(value) && value >= 0 ? `${value.toFixed(1)} ms` : '-'
const hasConfidence = result => typeof result?.confidence === 'number' && Number.isFinite(result.confidence)
const decisionText = status => t(`vlmResults.decision_${status || 'uncertain'}`)
const severityText = severity => t(`vlmResults.severity_${severity || 'medium'}`)
</script>

<style scoped>
.vlm-results { margin: 10px 0; overflow-wrap: anywhere; }
.vlm-heading { font-weight: 600; }
.vlm-answer { padding: 8px 0; line-height: 1.7; font-size: 13px; border-top: 1px dashed var(--el-border-color-lighter); }
.vlm-answer:first-of-type { border-top: 0; }
.vlm-model { color: var(--el-text-color-secondary); }
.vlm-badges { display: flex; flex-wrap: wrap; gap: 6px; margin: 2px 0 4px; }
.vlm-decision, .vlm-severity, .vlm-confidence, .vlm-review {
  display: inline-block; padding: 0 7px; border-radius: 9px; font-size: 12px; line-height: 19px;
}
.vlm-decision.confirmed { color: #1a7f37; background: #e8f5ec; }
.vlm-decision.rejected { color: #9a3412; background: #fdeee7; }
.vlm-decision.uncertain { color: #8a6100; background: #fff6dc; }
.vlm-decision.failed { color: #b42318; background: #fdecec; }
.vlm-decision.timeout, .vlm-decision.skipped { color: #8a6100; background: #fff6dc; }
.vlm-severity.low { color: #1a7f37; background: #eef8f1; }
.vlm-severity.medium { color: #8a6100; background: #fff6dc; }
.vlm-severity.high { color: #9a3412; background: #fdeee7; }
.vlm-severity.critical { color: #fff; background: #b42318; }
.vlm-confidence { color: var(--el-text-color-secondary); background: var(--el-fill-color-light); }
.vlm-review { color: #8a6100; background: #fff6dc; }
.answer-text { font-weight: 600; white-space: pre-wrap; }
.vlm-suggestions { margin: 4px 0 0; padding-left: 20px; color: var(--el-text-color-regular); }
</style>
