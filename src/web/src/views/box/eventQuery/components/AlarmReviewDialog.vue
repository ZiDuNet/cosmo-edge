<template>
  <el-dialog
    v-model="show"
    :title="t('event.review.title')"
    width="min(640px, calc(100vw - 48px))"
    class="ui-admin-dialog"
    @close="close"
  >
    <template v-if="event">
      <div class="alarm-review-summary">
        <el-image
          v-if="event.fullPicture || event.detectedPicture"
          :src="event.fullPicture || event.detectedPicture"
          :preview-src-list="[event.fullPicture || event.detectedPicture].filter(Boolean)"
          fit="cover"
          class="alarm-review-image"
        />
        <div class="alarm-review-fields">
          <div><span>{{ t('event.alarmType') }}</span><strong>{{ event.algorithmName || event.algorithmCode || '—' }}</strong></div>
          <div><span>{{ t('field.channelName') }}</span><strong>{{ event.channelName || event.videoChannelId || '—' }}</strong></div>
          <div><span>{{ t('event.areaName') }}</span><strong>{{ event.areaName || '—' }}</strong></div>
          <div><span>{{ t('event.alarmTime') }}</span><strong>{{ eventTime }}</strong></div>
        </div>
      </div>

      <div v-if="event.reviewedAt > 0" class="alarm-review-previous">
        <span>{{ t('event.review.current') }}</span>
        <strong>{{ label(event.reviewStatus) }}</strong>
        <small v-if="event.reviewedBy">{{ t('event.review.operator') }}: {{ event.reviewedBy }}</small>
        <small v-if="event.reviewNote">{{ event.reviewNote }}</small>
      </div>

      <el-form label-position="top" class="alarm-review-form">
        <el-form-item :label="t('event.review.decision')">
          <el-radio-group v-model="status">
            <el-radio-button :value="1">{{ t('event.review.confirmed') }}</el-radio-button>
            <el-radio-button :value="2">{{ t('event.review.falsePositive') }}</el-radio-button>
            <el-radio-button :value="3">{{ t('event.review.ignored') }}</el-radio-button>
          </el-radio-group>
        </el-form-item>
        <el-form-item :label="t('event.review.note')">
          <el-input
            v-model="note"
            type="textarea"
            :rows="4"
            maxlength="500"
            show-word-limit
            :placeholder="t('event.review.notePlaceholder')"
          />
        </el-form-item>
      </el-form>
    </template>

    <template #footer>
      <el-button @click="close">{{ t('action.cancel') }}</el-button>
      <el-button type="primary" :loading="saving" :disabled="!event" @click="save">
        {{ t('event.review.save') }}
      </el-button>
    </template>
  </el-dialog>
</template>

<script setup>
import { computed, getCurrentInstance, ref, watch } from 'vue'
import moment from 'moment'
import { t } from '@/i18n'

const props = defineProps({
  visible: {
    type: Boolean,
    default: false
  },
  event: {
    type: Object,
    default: null
  }
})
const emit = defineEmits(['update:visible', 'saved'])
const { proxy } = getCurrentInstance()

const show = ref(false)
const saving = ref(false)
const status = ref(1)
const note = ref('')

const eventTime = computed(() =>
  props.event?.timestamp ? moment(props.event.timestamp).format('YYYY-MM-DD HH:mm:ss') : '—'
)

const label = value => {
  if (Number(value) === 1) return t('event.review.confirmed')
  if (Number(value) === 2) return t('event.review.falsePositive')
  if (Number(value) === 3) return t('event.review.ignored')
  return t('event.review.pending')
}

const reset = () => {
  const current = Number(props.event?.reviewStatus || 0)
  status.value = current >= 1 && current <= 3 ? current : 1
  note.value = props.event?.reviewNote || ''
  saving.value = false
}

const close = () => {
  show.value = false
  emit('update:visible', false)
}

const save = async () => {
  if (!props.event?.id || saving.value) return
  saving.value = true
  try {
    const response = await proxy.$API.boxSetEventReview({
      eventId: props.event.id,
      reviewStatus: status.value,
      reviewNote: note.value.trim(),
      operatorName: localStorage.getItem('account') || ''
    })
    const result = response?.resData || {}
    emit('saved', {
      id: props.event.id,
      reviewStatus: Number(result.reviewStatus || status.value),
      reviewNote: result.reviewNote ?? note.value.trim(),
      reviewedBy: result.reviewedBy || localStorage.getItem('account') || '',
      reviewedAt: Number(result.reviewedAt || Date.now())
    })
    proxy.$message.success(t('event.review.saved'))
    close()
  } catch (error) {
    proxy.$message.error(error?.resMsg?.[0]?.msgText || t('event.review.saveFailed'))
  } finally {
    saving.value = false
  }
}

watch(
  () => props.visible,
  visible => {
    show.value = visible
    if (visible) reset()
  }
)
</script>

<style scoped>
.alarm-review-summary {
  display: flex;
  gap: 16px;
  align-items: stretch;
}

.alarm-review-image {
  width: 180px;
  min-height: 120px;
  border-radius: 8px;
  background: var(--theme-surface-soft, #f5f7fa);
}

.alarm-review-fields {
  display: grid;
  flex: 1;
  grid-template-columns: repeat(2, minmax(0, 1fr));
  gap: 10px 16px;
  align-content: start;
}

.alarm-review-fields div {
  display: flex;
  flex-direction: column;
  gap: 4px;
  min-width: 0;
}

.alarm-review-fields span,
.alarm-review-previous span {
  color: var(--theme-text-secondary, #909399);
  font-size: 12px;
}

.alarm-review-fields strong {
  overflow: hidden;
  color: var(--theme-text, #303133);
  text-overflow: ellipsis;
  white-space: nowrap;
}

.alarm-review-previous {
  display: flex;
  flex-wrap: wrap;
  gap: 8px 12px;
  align-items: center;
  margin-top: 16px;
  padding: 10px 12px;
  border-radius: 8px;
  background: var(--theme-surface-soft, #f5f7fa);
}

.alarm-review-previous small {
  color: var(--theme-text-secondary, #909399);
}

.alarm-review-form {
  margin-top: 16px;
}

@media (max-width: 640px) {
  .alarm-review-summary {
    flex-direction: column;
  }

  .alarm-review-image {
    width: 100%;
    height: 160px;
  }

  .alarm-review-fields {
    grid-template-columns: 1fr;
  }
}
</style>
