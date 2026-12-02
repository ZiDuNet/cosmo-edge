import { t } from '@/i18n'

const ERROR_STATES = new Set(['offline', 'auth_failed', 'unsupported', 'failed', 'blocked', 'error'])
const WARN_STATES = new Set(['stalled', 'degraded', 'starting', 'inactive', 'attention'])
const OK_STATES = new Set(['online', 'flowing', 'running', 'active', 'healthy'])
const IDLE_STATES = new Set(['idle', 'ended', 'unknown'])

export const runtimeStageDefinitions = [
  { key: 'access', labelKey: 'runtime.stage.access', shortKey: 'runtime.short.access' },
  { key: 'decode', labelKey: 'runtime.stage.decode', shortKey: 'runtime.short.decode' },
  { key: 'inference', labelKey: 'runtime.stage.inference', shortKey: 'runtime.short.inference' },
  { key: 'patrol', labelKey: 'runtime.stage.patrol', shortKey: 'runtime.short.patrol' }
]

export function runtimeStateClass(state) {
  if (ERROR_STATES.has(state)) return 'is-error'
  if (WARN_STATES.has(state)) return 'is-warning'
  if (OK_STATES.has(state)) return 'is-ok'
  if (IDLE_STATES.has(state)) return 'is-idle'
  return 'is-idle'
}

export function runtimeStateText(state) {
  if (!state) return t('runtime.state.unknown')
  const key = `runtime.state.${state}`
  return t(key)
}

export function runtimeReasonText(reason) {
  if (!reason) return ''
  return t(`runtime.reason.${reason}`)
}

export function runtimeStageTitle(stage) {
  const state = runtimeStateText(stage?.state)
  const reason = runtimeReasonText(stage?.reason)
  return reason ? `${state} · ${reason}` : state
}

export function formatFrameAge(ms) {
  const value = Number(ms)
  if (!Number.isFinite(value) || value < 0) return '—'
  if (value < 1000) return `${Math.round(value)} ms`
  return `${(value / 1000).toFixed(value < 10000 ? 1 : 0)} s`
}

export function formatMilliseconds(ms) {
  const value = Number(ms)
  if (!Number.isFinite(value) || value < 0) return '—'
  return `${value.toFixed(value < 10 ? 1 : 0)} ms`
}

export function formatAlarmTime(timestamp) {
  const value = Number(timestamp)
  if (!Number.isFinite(value) || value <= 0) return '—'
  return new Date(value).toLocaleString()
}
