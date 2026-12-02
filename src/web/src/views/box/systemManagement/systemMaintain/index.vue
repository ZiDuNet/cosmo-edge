<template>
  <div class="system-maintain ui-admin-page">
    <h1 class="settings-heading">{{ t('nav.systemMaintenance') }}</h1>
    <el-tabs v-model="activeTab">
      <el-tab-pane :label="t('systemManage.softwareUpgrade')" name="upgrade">
        <div class="upgrade-container">
          <div class="upgrade-form">
            <div class="form-item">
              <span class="label">{{ t('systemManage.localUpgrade') }}</span>
              <el-input v-model="fileName" :placeholder="t('systemManage.selectUpgradeFile')" readonly class="file-input" size="small" @click="handleClickInput">
              </el-input>
              <el-upload ref="upload" class="upload-btn" action="#" :auto-upload="false" :show-file-list="false" :before-upload="beforeUpload" :on-change="handleFileChange" accept=".tar.gz">
                <el-button size="small">{{ t('systemManage.browse') }}</el-button>
              </el-upload>
              <el-button size="small" type="primary" @click="handleUpgrade" class="ui-secondary-button">{{ t('systemManage.upgrade') }}</el-button>
            </div>

            <div class="tips">
              <p class="tip-item">{{ t('systemManage.upgradeTip1') }}</p>
              <p class="tip-item">{{ t('systemManage.upgradeTip2') }}</p>
            </div>

          </div>
        </div>
      </el-tab-pane>
      <el-tab-pane :label="t('systemManage.restoreSettings')" name="reset">
        <div class="reset-container">
          <el-button type="primary" size="small" @click="handleReset" class="ui-secondary-button">{{ t('systemManage.restoreFactory') }}</el-button>
        </div>
      </el-tab-pane>
      <el-tab-pane :label="t('systemManage.deviceLog')" name="log">
        <div class="reset-container">
          <el-button type="primary" size="small" @click="downloadLog" class="ui-secondary-button">{{ t('systemManage.downloadDeviceLog') }}</el-button>
        </div>
      </el-tab-pane>
      <el-tab-pane label="版本回滚" name="rollback">
        <div class="reset-container rollback-panel">
          <p class="rollback-tip">回滚会恢复到上一次升级前保留的完整版本，并保留故障版本用于排查。设备将自动重启。</p>
          <el-button type="warning" size="small" :loading="rollbackLoading" @click="handleRollback">回滚到上一版本</el-button>
        </div>
      </el-tab-pane>
      <el-tab-pane v-if="authorization.supported" :label="t('systemManage.modelAuthorization')" name="authorization">
        <div class="authorization-container">
          <el-descriptions :column="1" border>
            <el-descriptions-item :label="t('systemManage.authorizationStatus')">
              <el-tag :type="authorization.authorized ? 'success' : 'warning'">
                {{ authorization.authorized ? t('systemManage.authorized') : t('systemManage.notAuthorized') }}
              </el-tag>
            </el-descriptions-item>
          </el-descriptions>
          <div class="authorization-actions">
            <el-button @click="downloadAuthorizationRequest">{{ t('systemManage.downloadAuthorizationRequest') }}</el-button>
            <el-upload action="#" :auto-upload="false" :show-file-list="false" :on-change="handleCertificateChange" accept=".bin">
              <el-button type="primary" class="ui-secondary-button">{{ t('systemManage.uploadAuthorizationFile') }}</el-button>
            </el-upload>
          </div>
        </div>
      </el-tab-pane>
      <el-tab-pane :label="t('systemManage.taskRunningDetail')" name="task">
        <running-detail v-if="activeTab==='task'" />
      </el-tab-pane>
      <el-tab-pane label="推理调度" name="scheduler">
        <div class="scheduler-container">
          <el-alert type="info" :closable="false" show-icon
            title="所有模型共享全局 Worker 预算；超出预算时按最近最少使用驱逐空闲实例，而不是为每个模型各加载一份。" />
          <el-form inline class="scheduler-form">
            <el-form-item label="全局 Worker 上限">
              <el-input-number v-model="scheduler.maxWorkers" :min="1" :max="64" />
            </el-form-item>
            <el-form-item label="单模型上限">
              <el-input-number v-model="scheduler.maxWorkersPerModel" :min="1" :max="64" />
            </el-form-item>
            <el-form-item label="排队超时(ms)">
              <el-input-number v-model="scheduler.queueTimeoutMs" :min="0" :max="60000" :step="100" />
            </el-form-item>
            <el-form-item>
              <el-button @click="loadScheduler">刷新</el-button>
              <el-button type="primary" @click="saveScheduler">保存</el-button>
            </el-form-item>
          </el-form>
          <el-descriptions :column="4" border>
            <el-descriptions-item label="已占用">{{ scheduler.usedWorkers }}</el-descriptions-item>
            <el-descriptions-item label="排队中">{{ scheduler.waitingRequests }}</el-descriptions-item>
            <el-descriptions-item label="累计驱逐">{{ scheduler.evictions }}</el-descriptions-item>
            <el-descriptions-item label="累计超时">{{ scheduler.timeouts }}</el-descriptions-item>
          </el-descriptions>
          <el-table :data="schedulerRows" size="small" class="scheduler-table">
            <el-table-column prop="model" label="模型 / 算法" />
            <el-table-column prop="used" label="占用 Worker" width="140" align="right" />
          </el-table>
        </div>
      </el-tab-pane>
    </el-tabs>
  </div>
</template>

<script setup>
import { ref, computed, watch, onBeforeUnmount, onMounted, getCurrentInstance } from 'vue'
import { ElMessage, ElMessageBox, ElLoading } from 'element-plus'
import RunningDetail from './components/RunningDetail.vue'
import { t } from '@/i18n'
import { formatBytes, normalizeApiError } from '@/utils/apiError'
import { isSupportedUpgradePackageName } from '@/utils/upgradePackage'
import {
  uploadFileInChunks,
  UploadPurpose
} from '@/utils/chunkUpload'

const { proxy } = getCurrentInstance()
const $API = proxy.$API

const activeTab = ref('upgrade')
const uploadFile = ref(null)
const fileName = ref('')
const upload = ref(null)
const checkTimer = ref(null)
const upgradeStatusPollIntervalMs = 5000
const upgradeRecoveryTimeoutMs = 15 * 60 * 1000
let upgradeLoading = null
const authorization = ref({ supported: false, authorized: false, state: 'unsupported' })
const scheduler = ref({
  maxWorkers: 4,
  maxWorkersPerModel: 4,
  queueTimeoutMs: 1500,
  usedWorkers: 0,
  waitingRequests: 0,
  evictions: 0,
  timeouts: 0,
  byModel: {}
})
const schedulerRows = computed(() =>
  Object.entries(scheduler.value.byModel || {}).map(([model, used]) => ({ model, used }))
)

const loadScheduler = async () => {
  try {
    const response = await $API.inferenceScheduler({})
    const data = response?.resData?.resData || response?.resData || {}
    scheduler.value = { ...scheduler.value, ...data }
  } catch (error) {
    ElMessage.error(normalizeApiError(error).message || '读取推理调度配置失败')
  }
}

const saveScheduler = async () => {
  try {
    await $API.inferenceScheduler({
      maxWorkers: scheduler.value.maxWorkers,
      maxWorkersPerModel: scheduler.value.maxWorkersPerModel,
      queueTimeoutMs: scheduler.value.queueTimeoutMs
    })
    ElMessage.success('推理调度配置已保存')
    await loadScheduler()
  } catch (error) {
    ElMessage.error(normalizeApiError(error).message || '保存推理调度配置失败')
  }
}

const refreshAuthorization = async () => {
  try {
    const response = await $API.queryModelAuthorization()
    authorization.value = response?.resData?.resData || response?.resData || authorization.value
  } catch (_) {
    authorization.value = { supported: false, authorized: false, state: 'unsupported' }
  }
}

const downloadAuthorizationRequest = async () => {
  const response = await fetch('/gtw/cwai/System/DownloadModelAuthorizationRequest', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json', token: localStorage.getItem('mtk') || '', mtk: localStorage.getItem('mtk') || '' },
    body: '{}'
  })
  if (!response.ok) throw new Error(t('systemManage.authorizationRequestFailed'))
  const blob = await response.blob()
  const url = URL.createObjectURL(blob)
  const link = document.createElement('a')
  link.href = url
  link.download = 'device-request.cmpr'
  link.click()
  URL.revokeObjectURL(url)
}

const handleCertificateChange = async file => {
  const rawFile = file?.raw || file
  if (!rawFile || rawFile.size !== 236) {
    ElMessage.error(t('systemManage.invalidAuthorizationFile'))
    return
  }
  try {
    const staged = await uploadFileInChunks(rawFile, {
      purpose: UploadPurpose.MODEL_AUTHORIZATION_CERTIFICATE,
      uploadChunk: formData => $API.uploadAtomicModelTemp(formData),
      cancelUpload: data => $API.cancelAtomicModelUpload(data),
      getCapabilities: () => $API.getUploadCapabilities()
    })
    await $API.installModelAuthorization({ uploadId: staged.uploadId })
    ElMessage.success(t('systemManage.authorizationInstalled'))
    await refreshAuthorization()
  } catch (_) {
    ElMessage.error(t('systemManage.authorizationInstallFailed'))
  }
}

onMounted(refreshAuthorization)

const extractDeviceStatus = response =>
  response?.resData?.resData || response?.resData || {}

const checkUpgradeSpace = async cleanupEventMedia => {
  const response = await $API.boxCheckUpgradeSpace({
    packageSizeBytes: uploadFile.value.size,
    cleanupEventMedia
  })
  return extractDeviceStatus(response)
}

const delay = milliseconds =>
  new Promise(resolve => setTimeout(resolve, milliseconds))

const clearCheckTimer = () => {
  if (checkTimer.value) {
    clearTimeout(checkTimer.value)
    checkTimer.value = null
  }
}

const closeUpgradeLoading = () => {
  if (upgradeLoading) {
    upgradeLoading.close()
    upgradeLoading = null
  }
}

const finishUpgradeRecovery = async (loading) => {
  clearCheckTimer()
  loading.setText(t('systemManage.upgradeComplete'))
  await delay(1000)
  closeUpgradeLoading()
  // Element Plus removes the full-screen mask after its leave transition.
  // Let that finish before replacing the document so the login page cannot
  // inherit a stale upgrade mask.
  await delay(400)
  localStorage.removeItem('token')
  localStorage.removeItem('mtk')
  // A hash-only navigation keeps the old document and its module graph alive.
  // Changing the query forces a fresh index.html request after the upgrade.
  window.location.replace(`/?upgrade=${Date.now()}#/boxLogin`)
}

watch(activeTab, (newVal) => {
  if (newVal === 'task') {
    // Task tab logic if needed
  } else if (newVal === 'scheduler') {
    loadScheduler()
  }
}, { immediate: true })

const beforeUpload = (file) => {
  if (!isSupportedUpgradePackageName(file.name)) {
    ElMessage.error(t('systemManage.invalidUpgradeFile'))
    return false
  }
  if (!Number.isSafeInteger(file.size) || file.size <= 0) {
    ElMessage.error(t('api.error.UpLoadDataEmpty'))
    return false
  }
  fileName.value = file.name
  uploadFile.value = file
  return true
}

const handleFileChange = (file) => {
  if (file) {
    const rawFile = file.raw || file
    if (!isSupportedUpgradePackageName(rawFile.name)) {
      ElMessage.error(t('systemManage.invalidUpgradeFile'))
      fileName.value = ''
      uploadFile.value = null
      upload.value?.clearFiles()
      return
    }
    if (!Number.isSafeInteger(rawFile.size) || rawFile.size <= 0) {
      ElMessage.error(t('api.error.UpLoadDataEmpty'))
      fileName.value = ''
      uploadFile.value = null
      upload.value?.clearFiles()
      return
    }
    fileName.value = rawFile.name
    uploadFile.value = rawFile
  }
}

const handleUpgrade = async () => {
  if (!uploadFile.value) {
    ElMessage.warning(t('systemManage.selectUpgradeFile'))
    return
  }

  try {
    await ElMessageBox.confirm(
      t('systemManage.upgradeConfirm', { fileName: fileName.value }),
      t('common.notice'),
      {
        confirmButtonText: t('action.confirm'),
        cancelButtonText: t('action.cancel'),
        type: 'warning'
      }
    )
  } catch (_) {
    return
  }

  let spaceStatus
  try {
    spaceStatus = await checkUpgradeSpace(false)
  } catch (_) {
    ElMessage.error(t('systemManage.upgradeSpaceCheckFailed'))
    return
  }

  if (!spaceStatus.sufficient) {
    try {
      await ElMessageBox.confirm(
        t('systemManage.upgradeSpaceCleanupConfirm', {
          available: formatBytes(spaceStatus.availableBytes),
          required: formatBytes(spaceStatus.requiredBytes),
          reclaimable: formatBytes(spaceStatus.eventMediaBytes)
        }),
        t('common.notice'),
        {
          confirmButtonText: t('action.deleteAndContinue'),
          cancelButtonText: t('action.cancel'),
          type: 'warning'
        }
      )
    } catch (_) {
      return
    }

    try {
      spaceStatus = await checkUpgradeSpace(true)
    } catch (_) {
      ElMessage.error(t('systemManage.upgradeEventCleanupFailed'))
      return
    }
    if (!spaceStatus.sufficient) {
      ElMessage.error(t('systemManage.upgradeSpaceStillInsufficient', {
        available: formatBytes(spaceStatus.availableBytes),
        required: formatBytes(spaceStatus.requiredBytes)
      }))
      return
    }
  }

  clearCheckTimer()
  let baselineBootId = ''
  try {
    const status = await $API.boxCheckDeviceStatus({})
    baselineBootId = String(extractDeviceStatus(status).bootId || '')
  } catch (_) {
    ElMessage.error(t('systemManage.deviceStatusUnavailable'))
    return
  }

  const loading = ElLoading.service({
    lock: true,
    text: t('systemManage.fileTransferring'),
    background: 'rgba(0, 0, 0, 0.7)'
  })
  upgradeLoading = loading
  let stagedUpload
  let upgradeRequestStarted = false
  try {
    stagedUpload = await uploadFileInChunks(uploadFile.value, {
      purpose: UploadPurpose.UPGRADE,
      uploadChunk: formData => $API.uploadAtomicModelTemp(formData),
      cancelUpload: data => $API.cancelAtomicModelUpload(data),
      getCapabilities: () => $API.getUploadCapabilities(),
      onProgress: ({ percent }) => {
        loading.setText(t('systemManage.fileTransferringProgress', { percent }))
      }
    })
    if (!stagedUpload.uploadId) {
      throw new Error(t('validate.missingUploadId'))
    }
    loading.setText(t('systemManage.upgradePreparing'))
    upgradeRequestStarted = true
    await $API.boxSystemUpgrade({
      uploadId: stagedUpload.uploadId
    })
    loading.setText(t('systemManage.upgradeInProgress'))
    checkDeviceStatus(loading, baselineBootId)
  } catch (error) {
    const structuredResponse =
      error?.resCode !== undefined ||
      error?.response?.data?.resCode !== undefined
    if (upgradeRequestStarted && !structuredResponse) {
      loading.setText(t('systemManage.upgradeOutcomeUncertain'))
      checkDeviceStatus(loading, baselineBootId)
      return
    }
    if (stagedUpload?.uploadId) {
      try {
        await $API.cancelAtomicModelUpload({ uploadId: stagedUpload.uploadId })
      } catch (_) {
        // The staging service also expires abandoned sessions by TTL.
      }
    }
    closeUpgradeLoading()
    const fallbackMessage = upgradeRequestStarted
      ? t('systemManage.upgradeFailed')
      : t('systemManage.fileTransferFailed')
    const msg = error?.resMsg?.[0]?.msgText || fallbackMessage
    ElMessage.error(msg)
  }
}

const checkDeviceStatus = (loading, baselineBootId) => {
  const startedAt = Date.now()
  let observedUnavailable = false

  const poll = async () => {
    if (Date.now() - startedAt >= upgradeRecoveryTimeoutMs) {
      clearCheckTimer()
      closeUpgradeLoading()
      ElMessage.warning(t('systemManage.upgradeRecoveryTimeout'))
      return
    }

    try {
      const response = await $API.boxCheckDeviceStatus({})
      const currentBootId = String(extractDeviceStatus(response).bootId || '')
      const rebootConfirmed =
        (currentBootId && currentBootId !== baselineBootId) ||
        (!currentBootId && observedUnavailable)
      if (rebootConfirmed) {
        await finishUpgradeRecovery(loading)
        return
      }
      loading.setText(t('systemManage.waitingForDeviceRestart'))
    } catch (error) {
      const normalized = normalizeApiError(error)
      const authenticationBoundary =
        Number(normalized.status) === 401 ||
        String(normalized.code) === '10005'
      const recoveredAtLoginBoundary =
        observedUnavailable && authenticationBoundary
      if (recoveredAtLoginBoundary) {
        await finishUpgradeRecovery(loading)
        return
      }
      const status = Number(normalized.status)
      const serviceUnavailable =
        (!normalized.status && !normalized.code) ||
        status === 502 ||
        status === 503 ||
        status === 504
      if (serviceUnavailable) {
        observedUnavailable = true
        loading.setText(t('systemManage.deviceRestarting'))
      } else {
        // In particular, do not treat an authentication response by itself as
        // proof of reboot. It is recovery evidence only after an actual
        // network/service outage has been observed.
        loading.setText(t('systemManage.waitingForDeviceRestart'))
      }
    }
    checkTimer.value = setTimeout(poll, upgradeStatusPollIntervalMs)
  }

  checkTimer.value = setTimeout(poll, 1000)
}

const handleClickInput = () => {
  upload.value.$el.querySelector('input').click()
}

const handleReset = () => {
  ElMessageBox.confirm(t('systemManage.restoreFactoryConfirm'), t('common.notice'), {
    confirmButtonText: t('action.confirm'),
    cancelButtonText: t('action.cancel'),
    type: 'warning'
  }).then(() => {
    const params = {
      resetOperation: 1
    }
    $API.boxResetSystem(params).then(() => {
      const loading = ElLoading.service({
        lock: true,
        text: t('systemManage.restoringFactory'),
        background: 'rgba(0, 0, 0, 0.7)'
      })
      setTimeout(() => {
        loading.close()
        window.location.href = '/box/#/boxLogin'
      }, 180000)
    })
  })
}

const downloadLog = () => {
  const params = {
    exportType: 1
  }
  $API.boxExportFile(params).then((res) => {
    const { resData } = res
    if (resData && resData.fileUrl) {
      downloadFile(resData)
    }
  })
}

const rollbackLoading = ref(false)
const handleRollback = async () => {
  try {
    await ElMessageBox.confirm(
      '确定回滚到上一版本？设备会停止推理并重启，期间视频预览不可用。',
      '版本回滚',
      { type: 'warning', confirmButtonText: '回滚', cancelButtonText: '取消' }
    )
    rollbackLoading.value = true
    await $API.boxRollback({})
    ElMessage.success('回滚请求已接受，设备正在重启')
    setTimeout(() => window.location.replace('/box/#/boxLogin'), 15000)
  } catch {
    rollbackLoading.value = false
  }
}

const downloadFile = async (resData) => {
  const response = await fetch(resData.fileUrl)
  if (!response.ok) throw new Error(t('api.fileFetchFailed'))
  const blob = await response.blob()
  const url = window.URL.createObjectURL(blob)
  const link = document.createElement('a')
  link.style.display = 'none'
  link.href = url
  link.download = resData.fileName
  document.body.appendChild(link)
  link.click()
  document.body.removeChild(link)
  window.URL.revokeObjectURL(url)
}

onBeforeUnmount(() => {
  clearCheckTimer()
  closeUpgradeLoading()
})
</script>

<style lang="scss" scoped>
.rollback-panel {
  display: flex;
  flex-direction: column;
  align-items: flex-start;
  gap: 12px;
}

.rollback-tip {
  margin: 0;
  max-width: 680px;
  color: var(--el-text-color-secondary);
  line-height: 1.6;
}

.system-maintain {
  padding: 0;
  background: transparent;

  .settings-heading {
    margin: 0 0 18px;
    font-size: 24px;
    font-weight: 650;
    line-height: 1.4;
    color: var(--text-primary);
  }

  :deep(> .el-tabs > .el-tabs__header) { margin-bottom: 18px; }
  :deep(> .el-tabs > .el-tabs__header .el-tabs__item) { height: 42px; }

  .upgrade-container,
  .authorization-container,
  .reset-container {
    box-sizing: border-box;
    padding: 24px;
    max-width: 960px;
    border: 1px solid var(--border-color);
    border-radius: 6px;
    background: var(--bg-white);
  }

  .authorization-container { max-width: 720px; }
  .authorization-actions { display: flex; flex-wrap: wrap; gap: 12px; margin-top: 20px; }

  .form-item {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 10px;
    margin-bottom: 20px;

    .label {
      flex-shrink: 0;
      color: var(--text-secondary);
    }

    .file-input {
      flex: 1 1 260px;
      max-width: 480px;
      min-width: 0;
      margin-right: 0;
    }

    .upload-btn {
      height: 100%;
      margin-right: 0;
    }
  }

  .tips {
    margin: 0;
    padding: 14px 16px;
    border-left: 2px solid var(--warning-color);
    border-radius: 4px;
    background: var(--bg-subtle);
    color: var(--text-secondary);
    font-size: 13px;
    line-height: 1.7;

    .tip-item {
      margin: 0;
      & + .tip-item { margin-top: 6px; }
    }
  }

  .status-box {
    border: 1px dashed var(--theme-danger, #f00);
    padding: 15px;
    margin-bottom: 20px;

    .status-title {
      font-weight: bold;
      margin-bottom: 10px;
    }

    .status-content {
      color: var(--theme-danger, #f00);
      font-size: 14px;
      line-height: 1.8;
    }
  }

  .reset-container {
    .tips {
      margin-top: 20px;
      color: var(--theme-text-secondary, #666);
      font-size: 14px;
      line-height: 1.8;
    }
  }
  .upgrade-status {
    border: 1px solid var(--border-color);
    padding: 15px;
    margin-top: 20px;

    .status-title {
      font-weight: bold;
      margin-bottom: 10px;
    }

    .status-msg {
      color: var(--primary-color);
    }
  }
}

.task-container {
  padding: 20px;
  .search-form {
    margin-bottom: 20px;
  }

  .refresh-btn {
    margin-bottom: 10px;
  }
}

.scheduler-container {
  padding: 20px;

  .scheduler-form {
    margin: 18px 0;
  }

  .scheduler-table {
    margin-top: 18px;
  }
}
</style>
