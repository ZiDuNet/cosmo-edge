<template>
  <div class="notification-center" @click.stop>
    <button
      class="notification-bell"
      :class="{ 'is-active': panelOpen }"
      :aria-label="t('notifications.title')"
      @click="togglePanel"
    >
      <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8">
        <path stroke-linecap="round" stroke-linejoin="round" d="M15 17h5l-1.4-1.4A2 2 0 0118 14.2V10a6 6 0 10-12 0v4.2c0 .5-.2 1-.6 1.4L4 17h5m6 0a3 3 0 11-6 0" />
      </svg>
      <span v-if="unreadCount > 0" class="notification-badge">{{ unreadCount > 99 ? '99+' : unreadCount }}</span>
    </button>

    <transition name="notify-drop">
      <div v-if="panelOpen" class="notification-panel">
        <div class="panel-head">
          <div class="panel-title">
            {{ t('notifications.title') }}
            <span v-if="notifications.length" class="panel-count">{{ notifications.length }}</span>
          </div>
          <div class="panel-actions">
            <button class="text-btn" :disabled="!unreadCount" @click="markAllRead">{{ t('notifications.markAllRead') }}</button>
            <button class="text-btn danger" :disabled="!notifications.length" @click="clearAll">{{ t('notifications.clear') }}</button>
          </div>
        </div>

        <div v-if="!notifications.length" class="panel-empty">
          <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.5">
            <path stroke-linecap="round" stroke-linejoin="round" d="M9 12h6m-6 4h6m2 5H7a2 2 0 01-2-2V5a2 2 0 012-2h5.6a2 2 0 011.4.6l3.4 3.4a2 2 0 01.6 1.4V19a2 2 0 01-2 2z" />
          </svg>
          <span>{{ t('notifications.empty') }}</span>
        </div>

        <div v-else class="panel-list">
          <div
            v-for="item in notifications"
            :key="item.eventKey"
            class="notify-item"
            :class="{ unread: !item.read, ['level-' + item.level]: true }"
            @click="openDetail(item)"
          >
            <span class="level-dot"></span>
            <div class="notify-body">
              <div class="notify-title">{{ item.algorithmName }}</div>
              <div class="notify-meta">
                <span v-if="item.channelName">{{ item.channelName }}</span>
                <span v-if="item.areaName">{{ item.areaName }}</span>
              </div>
              <div class="notify-time">{{ formatTime(item.timestamp) }}</div>
            </div>
            <img v-if="item.detectedPicture" class="notify-thumb" :src="item.detectedPicture" alt="" loading="lazy" @error="onThumbError" />
          </div>
        </div>
      </div>
    </transition>

    <!-- 浮层提醒：自动消失 -->
    <div class="notify-toasts">
      <transition-group name="toast">
        <div
          v-for="toast in toasts"
          :key="toast.eventKey"
          class="notify-toast"
          :class="'level-' + toast.level"
          @click="openDetail(toast)"
        >
          <img v-if="toast.detectedPicture" :src="toast.detectedPicture" alt="" @error="onThumbError" />
          <div class="toast-body">
            <div class="toast-title">{{ toast.algorithmName }}</div>
            <div class="toast-meta">{{ toast.channelName || t('notifications.unknownChannel') }}<template v-if="toast.areaName"> · {{ toast.areaName }}</template></div>
            <div class="toast-time">{{ formatTime(toast.timestamp) }}</div>
          </div>
          <button class="toast-close" :aria-label="t('notifications.close')" @click.stop="dismissToast(toast)">×</button>
        </div>
      </transition-group>
    </div>

    <el-dialog
      v-model="detailVisible"
      :title="t('notifications.detailTitle')"
      width="min(760px, calc(100vw - 48px))"
      class="ui-admin-dialog notify-detail-dialog"
      append-to-body
    >
      <div v-if="current" class="notify-detail">
        <div class="detail-media">
          <el-image
            v-if="current.detectedPicture || current.fullPicture"
            :src="current.detectedPicture || current.fullPicture"
            :preview-src-list="previewImages"
            fit="contain"
            class="detail-image"
          />
          <div v-else class="detail-no-image">{{ t('notifications.noImage') }}</div>
        </div>
        <div class="detail-fields">
          <div class="detail-row"><span>{{ t('notifications.algorithm') }}</span><b>{{ current.algorithmName || '—' }}</b></div>
          <div class="detail-row"><span>{{ t('notifications.channel') }}</span><b>{{ current.channelName || current.videoChannelId || '—' }}</b></div>
          <div class="detail-row"><span>{{ t('notifications.area') }}</span><b>{{ current.areaName || '—' }}</b></div>
          <div class="detail-row"><span>{{ t('notifications.time') }}</span><b>{{ formatTime(current.timestamp, true) }}</b></div>
          <div class="detail-row"><span>{{ t('notifications.eventId') }}</span><b class="mono">{{ current.messageId || current.eventKey }}</b></div>
        </div>
        <div v-if="current.video" class="detail-video">
          <a :href="current.video" target="_blank" rel="noopener">{{ t('notifications.openVideo') }}</a>
        </div>
      </div>
      <template #footer>
        <el-button @click="detailVisible = false">{{ t('action.close') }}</el-button>
      </template>
    </el-dialog>
  </div>
</template>

<script setup>
import { computed, onMounted, onBeforeUnmount, ref } from 'vue'
import { t } from '@/i18n'
import API from '@/api'

const TOAST_TTL = 6000
const RECONNECT_MS = 5000
const PAGE_SIZE = 50

const notifications = ref([])
const toasts = ref([])
const panelOpen = ref(false)
const detailVisible = ref(false)
const current = ref(null)
const serverUnread = ref(0)
const localUnread = ref(0)
const loading = ref(false)
const loaded = ref(false)
const total = ref(0)

let socket = null
let reconnectTimer = null
let healthTimer = null
let disposed = false
const seenKeys = new Set()
const toastTimers = new Map()
const lastChannelStatus = new Map()

const unreadCount = computed(() => serverUnread.value + localUnread.value)
const previewImages = computed(() => {
  if (!current.value) return []
  return [current.value.detectedPicture, current.value.fullPicture].filter(Boolean)
})

const normalizeEvent = (data = {}) => {
  const timestamp = Number(data.timestamp || data.eventTime || data.time || Date.now()) || Date.now()
  const algorithmName = data.algorithmName || data.eventName || data.eventMsg || t('notifications.unknownAlgorithm')
  const channelName = data.channelName || data.cameraName || data.videoChannelName || ''
  const eventKey = String(data.messageId || data.id || `${timestamp}_${algorithmName}_${channelName}_${data.areaName || ''}`)
  const levelValue = Number(data.eventLevel || data.level || 1)
  return {
    ...data,
    eventKey,
    messageId: data.messageId || data.id || eventKey,
    timestamp,
    algorithmName,
    channelName,
    areaName: data.areaName || '',
    fullPicture: data.fullPicture || data.picture || data.imageUrl || '',
    detectedPicture: data.detectedPicture || data.capturePicture || data.detectPicture || '',
    video: data.video || data.alarmVideoPath || '',
    level: levelValue >= 3 ? 'critical' : levelValue >= 2 ? 'warning' : 'info',
    read: Boolean(data.read || data.readAt),
    local: Boolean(data.local)
  }
}

const loadNotifications = async () => {
  if (loading.value || disposed) return
  loading.value = true
  try {
    const response = await API.notificationPage({ pageNum: 1, pageSize: PAGE_SIZE, unreadOnly: false })
    const data = response?.resData || {}
    const rows = Array.isArray(data.rows) ? data.rows.map(normalizeEvent) : []
    notifications.value = rows
    serverUnread.value = Number(data.unread || 0)
    localUnread.value = 0
    total.value = Number(data.total || rows.length)
    loaded.value = true
    seenKeys.clear()
    rows.forEach(row => seenKeys.add(String(row.eventKey)))
  } catch {
  } finally {
    loading.value = false
  }
}

const refreshUnread = async () => {
  try {
    const response = await API.notificationUnread()
    serverUnread.value = Number(response?.resData?.count || 0)
  } catch {}
}

const formatTime = (value, full = false) => {
  const date = new Date(Number(value))
  if (Number.isNaN(date.getTime())) return '—'
  const pad = n => String(n).padStart(2, '0')
  const ymd = `${date.getFullYear()}-${pad(date.getMonth() + 1)}-${pad(date.getDate())}`
  const hms = `${pad(date.getHours())}:${pad(date.getMinutes())}:${pad(date.getSeconds())}`
  return full ? `${ymd} ${hms}` : hms
}

const pushToast = (item) => {
  toasts.value.unshift(item)
  if (toasts.value.length > 3) {
    const dropped = toasts.value.pop()
    if (dropped) clearToastTimer(dropped.eventKey)
  }
  const timer = setTimeout(() => dismissToast(item), TOAST_TTL)
  toastTimers.set(item.eventKey, timer)
}

const clearToastTimer = (key) => {
  const timer = toastTimers.get(key)
  if (timer) {
    clearTimeout(timer)
    toastTimers.delete(key)
  }
}

const dismissToast = (item) => {
  clearToastTimer(item.eventKey)
  toasts.value = toasts.value.filter(row => row.eventKey !== item.eventKey)
}

const receive = (data) => {
  const item = normalizeEvent(data)
  if (!item.eventKey || seenKeys.has(item.eventKey)) return
  seenKeys.add(item.eventKey)
  notifications.value.unshift(item)
  if (notifications.value.length > PAGE_SIZE) {
    notifications.value.length = PAGE_SIZE
  }
  total.value += 1
  if (!item.read) {
    if (item.local) localUnread.value += 1
    else serverUnread.value += 1
  }
  pushToast(item)
}

const connect = () => {
  if (disposed) return
  let wsUrl = ''
  try {
    wsUrl = API.bigScreenWs()
  } catch {}
  if (!wsUrl) {
    scheduleReconnect()
    return
  }
  try {
    socket = new WebSocket(wsUrl)
    socket.onmessage = (event) => {
      try {
        const payload = JSON.parse(event.data)
        const rows = Array.isArray(payload) ? payload : (Array.isArray(payload?.resData) ? payload.resData : [payload])
        rows.forEach(receive)
      } catch {}
    }
    socket.onclose = () => {
      socket = null
      scheduleReconnect()
    }
    socket.onerror = () => {
      try { socket?.close() } catch {}
    }
  } catch {
    scheduleReconnect()
  }
}

const scheduleReconnect = () => {
  if (disposed || reconnectTimer) return
  reconnectTimer = setTimeout(() => {
    reconnectTimer = null
    connect()
  }, RECONNECT_MS)
}

const togglePanel = () => {
  panelOpen.value = !panelOpen.value
  if (panelOpen.value) {
    loadNotifications()
  }
}

const markAllRead = async () => {
  try {
    await API.notificationMarkAllRead()
  } catch {
    return
  }
  serverUnread.value = 0
  localUnread.value = 0
  notifications.value = notifications.value.map(item => ({ ...item, read: true }))
}

const clearAll = async () => {
  try {
    await API.notificationClear()
  } catch {
    return
  }
  notifications.value = []
  total.value = 0
  serverUnread.value = 0
  localUnread.value = 0
  seenKeys.clear()
  toasts.value.forEach(dismissToast)
}

const openDetail = async (item) => {
  current.value = item
  detailVisible.value = true
  panelOpen.value = false
  dismissToast(item)
  if (!item.read) {
    item.read = true
    if (item.local) {
      localUnread.value = Math.max(0, localUnread.value - 1)
    } else {
      serverUnread.value = Math.max(0, serverUnread.value - 1)
      try {
        await API.notificationMarkRead([item.eventKey])
      } catch {}
    }
  }
}

const onThumbError = (event) => {
  if (event?.target) event.target.style.visibility = 'hidden'
}

const closeOnOutside = () => {
  panelOpen.value = false
}

const channelIsOnline = (status) => [1, 2, 3].includes(Number(status))

const pollChannelHealth = async () => {
  if (disposed || document.hidden) return
  try {
    const res = await API.getChannelList({ pageNum: 1, pageSize: 1000, channelStatus: -1 })
    const rows = res?.resData?.rows || []
    if (!lastChannelStatus.size) {
      rows.forEach(row => lastChannelStatus.set(
        String(row.videoChannelId),
        Number(row.channelType) === 3 ? 1 : Number(row.channelStatus)
      ))
      return
    }
    rows.forEach((row) => {
      const id = String(row.videoChannelId)
      // Local video files have no live transport, so their offline flag is
      // not a stream-health signal.
      if (Number(row.channelType) === 3) {
        lastChannelStatus.set(id, 1)
        return
      }
      const current = Number(row.channelStatus)
      const previous = lastChannelStatus.get(id)
      lastChannelStatus.set(id, current)
      if (previous === undefined) return
      const wasOnline = channelIsOnline(previous)
      const isOnline = channelIsOnline(current)
      if (wasOnline && !isOnline) {
        receive({
          messageId: `channel-offline-${id}-${Date.now()}`,
          timestamp: Date.now(),
          algorithmName: t('notifications.channelOffline'),
          channelName: row.channelName || id,
          videoChannelId: id,
          eventLevel: 2,
          local: true
        })
      } else if (!wasOnline && isOnline) {
        receive({
          messageId: `channel-online-${id}-${Date.now()}`,
          timestamp: Date.now(),
          algorithmName: t('notifications.channelRecovered'),
          channelName: row.channelName || id,
          videoChannelId: id,
          eventLevel: 1,
          local: true
        })
      }
    })
  } catch {}
}

onMounted(() => {
  loadNotifications()
  refreshUnread()
  connect()
  setTimeout(pollChannelHealth, 5000)
  healthTimer = setInterval(pollChannelHealth, 60000)
  document.addEventListener('click', closeOnOutside)
})

onBeforeUnmount(() => {
  disposed = true
  if (reconnectTimer) {
    clearTimeout(reconnectTimer)
    reconnectTimer = null
  }
  if (healthTimer) {
    clearInterval(healthTimer)
    healthTimer = null
  }
  toastTimers.forEach(timer => clearTimeout(timer))
  toastTimers.clear()
  try { socket?.close() } catch {}
  socket = null
  document.removeEventListener('click', closeOnOutside)
})
</script>

<style scoped lang="scss">
.notification-center {
  position: relative;
  display: flex;
  align-items: center;
}

.notification-bell {
  position: relative;
  width: 32px;
  height: 32px;
  border: 0;
  border-radius: 6px;
  background: none;
  color: var(--secondary-color, var(--text-secondary));
  cursor: pointer;
  display: flex;
  align-items: center;
  justify-content: center;
  transition: background 0.15s ease, color 0.15s ease;
}

.notification-bell:hover,
.notification-bell.is-active {
  background: var(--bg-subtle, rgba(127, 127, 127, 0.12));
  color: var(--text-primary);
}

.notification-bell svg {
  width: 19px;
  height: 19px;
}

.notification-badge {
  position: absolute;
  top: 1px;
  right: 0;
  min-width: 16px;
  height: 16px;
  padding: 0 4px;
  border-radius: 8px;
  background: #e5484d;
  color: #fff;
  font-size: 10px;
  line-height: 16px;
  text-align: center;
  font-weight: 600;
}

.notification-panel {
  position: absolute;
  top: 42px;
  right: -80px;
  width: 360px;
  max-height: 70vh;
  display: flex;
  flex-direction: column;
  background: var(--bg-white, var(--card-bg, #fff));
  border: 1px solid var(--border-color, rgba(127, 127, 127, 0.2));
  border-radius: 10px;
  box-shadow: 0 12px 36px rgba(0, 0, 0, 0.18);
  z-index: 3000;
  overflow: hidden;
}

.panel-head {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 12px 14px;
  border-bottom: 1px solid var(--border-color, rgba(127, 127, 127, 0.16));
}

.panel-title {
  font-size: 14px;
  font-weight: 600;
  color: var(--text-primary);
  display: flex;
  align-items: center;
  gap: 8px;
}

.panel-count {
  font-size: 11px;
  font-weight: 500;
  color: var(--text-secondary);
  background: var(--bg-subtle, rgba(127, 127, 127, 0.12));
  border-radius: 8px;
  padding: 1px 7px;
}

.panel-actions {
  display: flex;
  gap: 10px;
}

.text-btn {
  border: 0;
  background: none;
  color: var(--theme-primary, #216e53);
  font-size: 12px;
  cursor: pointer;
  padding: 0;
}

.text-btn.danger { color: #d9534f; }
.text-btn:disabled { opacity: 0.4; cursor: not-allowed; }

.panel-empty {
  padding: 44px 0;
  display: flex;
  flex-direction: column;
  align-items: center;
  gap: 10px;
  color: var(--text-secondary);
  font-size: 13px;
}

.panel-empty svg { width: 34px; height: 34px; opacity: 0.5; }

.panel-list {
  overflow-y: auto;
  padding: 6px;
}

.notify-item {
  display: flex;
  gap: 10px;
  align-items: flex-start;
  padding: 10px;
  border-radius: 8px;
  cursor: pointer;
  transition: background 0.15s ease;
}

.notify-item:hover { background: var(--bg-subtle, rgba(127, 127, 127, 0.08)); }
.notify-item.unread { background: rgba(33, 110, 83, 0.06); }

.level-dot {
  width: 7px;
  height: 7px;
  border-radius: 50%;
  margin-top: 6px;
  flex: none;
  background: #7a8699;
}

.level-warning .level-dot { background: #f0a020; }
.level-critical .level-dot { background: #e5484d; }

.notify-body { flex: 1; min-width: 0; }
.notify-title {
  font-size: 13px;
  font-weight: 600;
  color: var(--text-primary);
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
.notify-meta {
  margin-top: 2px;
  font-size: 12px;
  color: var(--text-secondary);
  display: flex;
  gap: 8px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
.notify-time { margin-top: 3px; font-size: 11px; color: var(--text-secondary); opacity: 0.75; }

.notify-thumb {
  width: 54px;
  height: 40px;
  border-radius: 5px;
  object-fit: cover;
  flex: none;
  background: var(--bg-subtle, #eee);
}

.notify-toasts {
  position: fixed;
  top: 64px;
  right: 18px;
  z-index: 4000;
  display: flex;
  flex-direction: column;
  gap: 10px;
  pointer-events: none;
}

.notify-toast {
  pointer-events: auto;
  width: 320px;
  display: flex;
  gap: 10px;
  padding: 10px;
  border-radius: 9px;
  background: var(--bg-white, #fff);
  border: 1px solid var(--border-color, rgba(127, 127, 127, 0.2));
  border-left: 3px solid #7a8699;
  box-shadow: 0 10px 28px rgba(0, 0, 0, 0.18);
  cursor: pointer;
}
.notify-toast.level-warning { border-left-color: #f0a020; }
.notify-toast.level-critical { border-left-color: #e5484d; }
.notify-toast img { width: 58px; height: 44px; border-radius: 5px; object-fit: cover; background: var(--bg-subtle, #eee); }
.toast-body { flex: 1; min-width: 0; }
.toast-title { font-size: 13px; font-weight: 600; color: var(--text-primary); overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.toast-meta { margin-top: 2px; font-size: 12px; color: var(--text-secondary); overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.toast-time { margin-top: 2px; font-size: 11px; color: var(--text-secondary); opacity: 0.75; }
.toast-close { border: 0; background: none; color: var(--text-secondary); font-size: 16px; line-height: 1; cursor: pointer; padding: 0 2px; }

.notify-detail { display: flex; flex-direction: column; gap: 14px; }
.detail-media {
  background: var(--bg-subtle, #f3f5f7);
  border-radius: 8px;
  min-height: 260px;
  display: flex;
  align-items: center;
  justify-content: center;
  overflow: hidden;
}
.detail-image { max-height: 380px; width: 100%; }
.detail-no-image { color: var(--text-secondary); font-size: 13px; }
.detail-fields { display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 8px 22px; }
.detail-row { display: flex; gap: 8px; font-size: 13px; color: var(--text-secondary); }
.detail-row b { color: var(--text-primary); font-weight: 500; min-width: 0; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.detail-row .mono { font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-size: 12px; }
.detail-video a { color: var(--theme-primary, #216e53); font-size: 13px; }

.notify-drop-enter-active, .notify-drop-leave-active { transition: opacity 0.16s ease, transform 0.16s ease; }
.notify-drop-enter-from, .notify-drop-leave-to { opacity: 0; transform: translateY(-6px); }
.toast-enter-active, .toast-leave-active { transition: opacity 0.2s ease, transform 0.2s ease; }
.toast-enter-from, .toast-leave-to { opacity: 0; transform: translateX(24px); }

@media (max-width: 640px) {
  .notification-panel { right: -140px; width: calc(100vw - 32px); }
  .notify-toasts { right: 10px; left: 10px; }
  .notify-toast { width: auto; }
  .detail-fields { grid-template-columns: 1fr; }
}
</style>
