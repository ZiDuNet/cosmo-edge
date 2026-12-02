<template>
  <div class="page model-config-page ui-admin-page flow-theme">
    <div class="header">
      <div class="title">
        <div class="title-row">
          <h1 class="model-name">{{ modelDisplay.title }}</h1>
          <span class="model-code">{{ t('field.modelId') }}{{ localeColon }}{{ modelCode }}</span>
        </div>
        <div v-if="modelDisplay.subtitle" class="model-subtitle">{{ modelDisplay.subtitle }}</div>
        <div class="tags">
          <el-tag size="small" type="info">{{ modelType }}</el-tag>
          <el-tag size="small" type="info">{{ chipType }}</el-tag>
          <el-tag size="small" type="info">{{ version }}</el-tag>
        </div>
      </div>
      <div class="actions">
        <el-button type="primary" :disabled="!configReady || engineBlocked" @click="handleSave">
          {{ t('action.save') }}
        </el-button>
        <el-tooltip :content="t('common.presetModelNotExportable')" :disabled="isExportable" placement="top">
          <span>
            <el-button :disabled="!configReady || !isExportable" @click="handleExport">{{ t('action.export') }}</el-button>
          </span>
        </el-tooltip>
        <el-button @click="handleReset">{{ t('action.restoreDefault') }}</el-button>
        <el-button @click="goBack">{{ t('action.goBack') }}</el-button>
      </div>
    </div>

    <div class="config-body">
      <el-alert v-if="configError" :title="t('common.modelConfigLoadFailed')" type="error" :closable="false" show-icon />
      <el-card class="card" shadow="never">
        <template #header>
          <div class="card-header">
            <span>推理运行时</span>
            <span class="title-span-tip">仅影响该模型；auto 会按本机可用设备自动选择，并在缺失时回退 CPU。</span>
          </div>
        </template>
        <div v-if="hostSummary" class="host-summary">
          <el-tag size="small" type="info">{{ hostSummary.arch }}</el-tag>
          <el-tag size="small" type="info">{{ hostSummary.cpu }}</el-tag>
          <el-tag v-for="chip in hostSummary.accelerators" :key="chip" size="small" type="success">
            {{ chip }}
          </el-tag>
          <span v-if="!hostSummary.accelerators.length" class="host-summary-muted">未检测到 GPU / NPU，仅 CPU 可用</span>
        </div>
        <el-form label-width="120px" class="runtime-form">
          <el-form-item label="推理引擎">
            <el-select v-model="inferEngine" style="width: 380px">
              <el-option label="自动（推荐）" value="auto" />
              <el-option
                v-for="item in engineOptions"
                :key="item.value"
                :label="engineLabel(item.label, item.value)"
                :value="item.value"
                :disabled="engineDisabled(item.value)"
              />
            </el-select>
            <div v-if="unavailableEngines.length" class="engine-availability">
              本机不可选：{{ unavailableEngines.map(item => `${item.label}（${item.reason}）`).join('；') }}
            </div>
            <el-alert
              v-if="engineBlocked"
              class="engine-blocked"
              type="error"
              :closable="false"
              show-icon
              :title="`当前模型选择的 ${inferEngine} 在本机不可用，请改选自动或其他可用引擎后再保存。`"
            />
          </el-form-item>
        </el-form>
      </el-card>
      <ParamsConfig
        v-model="paramsConfig"
        :model-type="modelType"
        :labels="labels"
        @update:labels="labels = $event"
      />

      <el-card class="card" shadow="never">
        <template #header>
          <div class="card-header" @click="showOther = !showOther">
            <span>
              <span>{{ t('glossary.inputOutputNodes') }}</span>
              <span class="title-span-tip">{{ t('glossary.viewEditNodeDef') }}</span>
            </span>
            <el-icon :class="['collapse-icon', { rotated: showOther }]">
              <ArrowDown />
            </el-icon>
          </div>
        </template>
        <div v-show="showOther">
          <ConfigFLow :flow-data="flowData" />
        </div>
      </el-card>
    </div>
  </div>
</template>

<script setup>
import { ref, computed, onMounted, onBeforeUnmount, getCurrentInstance } from 'vue'
import { useRoute, useRouter } from 'vue-router'
import { ArrowDown } from '@element-plus/icons-vue'
import { t, localeColon, currentLocale } from '@/i18n'
import { resolvePresetModelDisplay } from '@/utils/presetModelDisplay'
import ConfigFLow from './configFLow.vue'
import ParamsConfig from './ParamsConfig.vue'

const route = useRoute()
const router = useRouter()
const { proxy } = getCurrentInstance()

const raw = ref(null)
const modelName = ref('')
const modelCode = ref('')
const modelType = ref('')
const chipType = ref('')
const version = ref('')
const inferEngine = ref('auto')
const engineBlocked = computed(() => {
  if (!inferEngine.value || inferEngine.value === 'auto') return false
  const status = backendStatus.value[inferEngine.value]
  return !!status && !status.available
})
const isExportable = ref(true)
const modelDisplay = computed(() => resolvePresetModelDisplay({
  modelName: modelName.value,
  modelCode: modelCode.value,
  isExportable: isExportable.value,
  description: raw.value?.models?.[0]?.description || ''
}, currentLocale.value))
const configReady = ref(false)
const configError = ref(false)
const defaultConfigJson = ref('')
const showOther = ref(false)
const flowData = ref({})
const paramsConfig = ref({})
const labels = ref([])
const maxLabelCount = 80
const backendStatus = ref({})
const hostPlatform = ref({})
const acceleratorTelemetry = ref({})
const hardwareItems = ref([])
let telemetryTimer = null

const formatMiB = (value) => {
  if (!Number.isFinite(value) || value <= 0) return '--'
  return value >= 1024 ? `${(value / 1024).toFixed(2)} GiB` : `${value.toFixed(0)} MiB`
}

const ENGINE_OPTIONS = [
  { value: 'cpu', label: 'CPU' },
  { value: 'cuda', label: 'CUDA' },
  { value: 'tensorrt', label: 'TensorRT' },
  { value: 'rocm', label: 'ROCm' },
  { value: 'migraphx', label: 'MIGraphX' },
  { value: 'vitisai', label: 'VitisAI' },
  { value: 'openvino', label: 'OpenVINO' },
  { value: 'rknn', label: 'RKNN' },
  { value: 'bmrt', label: 'BMRT' }
]
const engineOptions = ENGINE_OPTIONS

const hostSummary = computed(() => {
  const host = hostPlatform.value || {}
  if (!host.architecture && !host.cpuModel) return null
  const vendorMap = {
    genuineintel: 'Intel',
    authenticamd: 'AMD',
    arm: 'ARM',
    rockchip: 'Rockchip',
    hygon: 'Hygon',
    kunpeng: 'Kunpeng'
  }
  const cpuVendor = vendorMap[String(host.cpuVendor || '').toLowerCase()] ||
    (String(host.cpuVendor || '').toLowerCase().includes('intel') ? 'Intel' :
      String(host.cpuVendor || '').toLowerCase().includes('amd') ? 'AMD' :
        String(host.cpuVendor || '').toLowerCase().includes('rockchip') ? 'Rockchip' : host.cpuVendor)
  const accelerator = acceleratorTelemetry.value || {}
  const acceleratorVendor = String(accelerator.acceleratorVendor || '').toLowerCase()
  const acceleratorUtil = accelerator.gpuusageAvailable && accelerator.acceleratorType === 'gpu'
    ? `${Math.round(Number(accelerator.gpuusage || 0) * 100)}%`
    : ''
  const totalMb = Number(accelerator.gpumemtotal || 0)
  const availableMb = Number(accelerator.gpumemavailable || 0)
  const memoryText = totalMb > 0
    ? `${formatMiB(totalMb - availableMb)} / ${formatMiB(totalMb)}`
    : ''
  const gpuSuffix = (vendor) => {
    if (acceleratorVendor !== vendor || accelerator.acceleratorType !== 'gpu') return ''
    return [acceleratorUtil, memoryText].filter(Boolean).join(' · ')
  }
  const accelerators = []
  if (host.nvidiaGpu) accelerators.push(['NVIDIA GPU', gpuSuffix('nvidia')].filter(Boolean).join(' · '))
  if (host.amdGpu) accelerators.push(['AMD GPU', gpuSuffix('amd')].filter(Boolean).join(' · '))
  if (host.amdNpu) accelerators.push('AMD XDNA NPU')
  if (host.intelGpu) accelerators.push(['Intel GPU', gpuSuffix('intel')].filter(Boolean).join(' · '))
  if (host.intelNpu) accelerators.push('Intel NPU')
  if (host.rockchipNpu) accelerators.push('Rockchip NPU')
  if (host.sophonTpu) accelerators.push('Sophon TPU')
  return {
    arch: host.architecture || '-',
    cpu: [cpuVendor, host.cpuModel].filter(Boolean).join(' · ') || 'CPU',
    accelerators
  }
})

const cpuUsageText = computed(() => {
  const item = hardwareItems.value.find((row) => row?.key === 'cpuUtilization')
  return item && item.available !== 0 ? `${Number(item.usedPercent || 0)}%` : ''
})

const engineTelemetry = (value) => {
  const host = hostPlatform.value || {}
  const accelerator = acceleratorTelemetry.value || {}
  const acceleratorUtil = accelerator.gpuusageAvailable && accelerator.acceleratorType === 'gpu'
    ? `${Math.round(Number(accelerator.gpuusage || 0) * 100)}%`
    : '--'
  if (value === 'cpu' || value === 'openvino') {
    return cpuUsageText.value ? `CPU ${cpuUsageText.value}` : ''
  }
  if (value === 'cuda' || value === 'tensorrt') {
    return host.nvidiaGpu ? `GPU ${acceleratorUtil}` : ''
  }
  if (value === 'rocm' || value === 'migraphx') {
    return host.amdGpu ? `GPU ${acceleratorUtil}` : ''
  }
  if (value === 'vitisai') {
    return host.amdNpu ? 'NPU 可用' : ''
  }
  if (value === 'rknn') {
    return host.rockchipNpu ? 'NPU 可用' : ''
  }
  if (value === 'bmrt') {
    return host.sophonTpu ? 'TPU 可用' : ''
  }
  return ''
}

const engineLabel = (label, value) => {
  const status = backendStatus.value[value]
  if (!status) return label
  if (!status.available) return `${label}（不可用）`
  const telemetry = engineTelemetry(value)
  return telemetry ? `${label} · ${telemetry}` : label
}

const engineDisabled = (value) => {
  const status = backendStatus.value[value]
  return !!status && !status.available
}

const unavailableEngines = computed(() => ENGINE_OPTIONS
  .filter((item) => backendStatus.value[item.value] && !backendStatus.value[item.value].available)
  .map((item) => ({ label: item.label, reason: backendStatus.value[item.value].detail || '缺少运行时' })))

const isGenerationModel = (type) => ['qwen3vl', 'qwen3_5'].includes(String(type || '').toLowerCase())

const parseModelConfig = (text) => {
  const cfg = JSON.parse(text)
  if (!cfg || Array.isArray(cfg) || typeof cfg !== 'object' ||
      !Array.isArray(cfg.models) || !cfg.models.length ||
      !cfg.models[0] || Array.isArray(cfg.models[0]) || typeof cfg.models[0] !== 'object') {
    throw new Error('Invalid model configuration')
  }
  return cfg
}

const hydrate = (cfg) => {
  raw.value = cfg
  const m = cfg?.models?.[0] || {}
  modelName.value = m?.name || ''
  modelCode.value = cfg?.algorithm_code || ''
  modelType.value = cfg?.model_type || ''
  chipType.value = cfg?.chip_type || ''
  version.value = cfg?.version || ''
  inferEngine.value = cfg?.infer_engine || cfg?.infer_device || 'auto'

  if (isGenerationModel(cfg?.model_type)) {
    paramsConfig.value = JSON.parse(JSON.stringify(cfg?.config?.generation || {}))
  } else {
    paramsConfig.value = JSON.parse(JSON.stringify(m?.params || {}))
  }

  labels.value = (cfg?.labels || []).slice(0, maxLabelCount).map((item) => ({
    id: item?.id != null ? String(item.id) : '',
    name: item?.name || '',
    threshold: Array.isArray(item?.threshold) ? [...item.threshold] : [0.25, 0.25]
  }))

  flowData.value = {
    inputs: JSON.parse(JSON.stringify(m?.inputs || [])),
    outputs: JSON.parse(JSON.stringify(m?.outputs || []))
  }
  configReady.value = true
  configError.value = false
}

const collect = () => {
  const cfg = JSON.parse(JSON.stringify(raw.value || {}))
  cfg.infer_engine = inferEngine.value === 'auto' ? '' : inferEngine.value
  if (cfg.infer_engine === '') {
    delete cfg.infer_engine
  }
  if (!cfg.models || !cfg.models.length) {
    cfg.models = [{}]
  }

  const m = cfg.models[0]
  if (isGenerationModel(cfg.model_type)) {
    if (!cfg.config) cfg.config = {}
    cfg.config.generation = JSON.parse(JSON.stringify(paramsConfig.value || {}))
  } else {
    m.params = JSON.parse(JSON.stringify(paramsConfig.value || {}))
  }

  m.inputs = JSON.parse(JSON.stringify(flowData.value?.inputs || []))
  m.outputs = JSON.parse(JSON.stringify(flowData.value?.outputs || []))
  cfg.labels = labels.value.slice(0, maxLabelCount).map((item) => ({
    id: item?.id != null ? String(item.id) : '',
    name: item?.name || '',
    threshold: Array.isArray(item?.threshold) ? [...item.threshold] : [0.25, 0.25]
  }))

  return cfg
}

const handleSave = () => {
  if (!configReady.value) return
  if (engineBlocked.value) {
    proxy.$message.error(`推理引擎 ${inferEngine.value} 在本机不可用，请先改选可用引擎`)
    return
  }
  const cfg = collect()
  const params = {
    modelCode: modelCode.value,
    configJson: JSON.stringify(cfg)
  }
  proxy.$API.saveModelConfig(params).then(() => {
    raw.value = cfg
    proxy.$message.success(t('common.operationSucceeded'))
  })
}

const handleExport = () => {
  if (!configReady.value || !isExportable.value) return
  const cfg = collect()
  const saveParams = {
    modelCode: modelCode.value,
    configJson: JSON.stringify(cfg)
  }
  proxy.$API.saveModelConfig(saveParams).then(() => {
    raw.value = cfg
    const fileName = `${modelName.value || 'model'}_${modelCode.value}.tar.gz`
    const params = {
      modelCode: modelCode.value,
      modelName: modelName.value
    }
    const x = new XMLHttpRequest()
    x.open('post', proxy.$API.exportModelConfig(), true)
    x.responseType = 'blob'
    x.setRequestHeader('Content-Type', 'application/json;charset=UTF-8')
    x.setRequestHeader('token', localStorage.getItem('token'))
    x.setRequestHeader('lang', localStorage.getItem('language'))
    x.setRequestHeader('mtk', localStorage.getItem('token'))
    x.onload = function () {
      if (this.status === 200) {
        const blob = this.response
        const a = document.createElement('a')
        const url = window.URL.createObjectURL(blob)
        a.href = url
        a.download = fileName
        a.click()
        window.URL.revokeObjectURL(url)
      } else {
        proxy.$message.error(t('common.exportFailed'))
      }
    }
    x.onerror = function () {
      proxy.$message.error(t('common.exportNetworkError'))
    }
    x.send(JSON.stringify(params))
  }).catch(() => {
    proxy.$message.error(t('common.saveFailedCannotExport'))
  })
}

const handleReset = () => {
  proxy.$confirm(t('validate.confirmResetDefault'), t('common.notice'), {
    type: 'warning'
  }).then(() => {
    const text = defaultConfigJson.value
    if (!text) {
      proxy.$message.warning(t('common.noDefaultConfig'))
      return
    }
    try {
      hydrate(parseModelConfig(text))
      proxy.$message.success(t('common.defaultRestored'))
    } catch {
      proxy.$message.error(t('validate.editFailed'))
    }
  })
}

const goBack = () => {
  router.back()
}

const queryModelConfig = () => {
  const routeModelCode = route.query?.modelCode || ''
  proxy.$API.getModelConfig({ modelCode: routeModelCode }).then((res) => {
    const { resData } = res || {}
    const text = resData?.configJson || ''
    isExportable.value = resData?.isExportable !== false
    defaultConfigJson.value = resData?.defaultConfigJson || ''
    try {
      hydrate(parseModelConfig(text))
    } catch {
      configError.value = true
    }
  }).catch(() => {
    configError.value = true
  })
}

const queryHardwareTelemetry = () => {
  if (!proxy.$API.queryHardwareResource) return
  proxy.$API.queryHardwareResource().then((res) => {
    const data = res?.resData || {}
    acceleratorTelemetry.value = data.accelerator || {}
    hardwareItems.value = data.itemList || []
  }).catch(() => {})
}

onMounted(() => {
  queryModelConfig()
  proxy.$API.getInferenceBackends().then((res) => {
    const rows = res?.resData?.backends || []
    hostPlatform.value = res?.resData?.host || {}
    const map = {}
    rows.forEach((row) => {
      if (row && row.device) map[row.device] = row
    })
    backendStatus.value = map
  }).catch(() => {})
  queryHardwareTelemetry()
  telemetryTimer = setInterval(queryHardwareTelemetry, 5000)
})

onBeforeUnmount(() => {
  if (telemetryTimer) {
    clearInterval(telemetryTimer)
    telemetryTimer = null
  }
})
</script>

<style lang="scss" src="../arrangeDetail/flow/flow-palette.scss"></style>

<style scoped lang="scss">
.page {
  height: 100%;
  min-height: 0;
  overflow: hidden;
  display: flex;
  flex-direction: column;
}

.header {
  display: flex;
  align-items: flex-start;
  justify-content: space-between;
  padding: 0 0 18px;
  flex-wrap: wrap;
  flex-shrink: 0;
  gap: 14px 20px;
}

.title {
  display: flex;
  flex-direction: column;
  gap: 8px;
  min-width: 0;
}

.title-span-tip {
  margin-left: 8px;
  font-size: 12px;
  color: var(--text-secondary);
}

.engine-availability {
  margin-top: 6px;
  font-size: 12px;
  line-height: 18px;
  color: var(--el-color-warning);
  max-width: 640px;
}

.engine-blocked {
  margin-top: 10px;
  max-width: 720px;
}

.host-summary {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 8px;
  margin: 0 0 16px;
  padding: 10px 12px;
  border: 1px solid var(--border-color);
  border-radius: 8px;
  background: var(--bg-soft, var(--el-fill-color-lighter));
}

.host-summary-muted {
  color: var(--text-secondary);
  font-size: 12px;
}

.title-row {
  display: flex;
  align-items: baseline;
  flex-wrap: wrap;
  gap: 4px 12px;
}

.model-name {
  color: var(--text-primary);
  margin: 0;
  font-size: 24px;
  line-height: 32px;
  font-weight: 650;
  letter-spacing: -0.4px;
  overflow-wrap: anywhere;
}

.model-code {
  color: var(--text-secondary);
  font-size: 13px;
}

.model-subtitle {
  color: var(--text-secondary);
  font-size: 13px;
  line-height: 20px;
  overflow-wrap: anywhere;
}

.tags {
  display: flex;
  gap: 6px;
  flex-wrap: wrap;
}

.actions {
  display: flex;
  gap: 8px;
  align-items: center;
  flex-wrap: wrap;

  :deep(.el-button + .el-button) {
    margin-left: 0;
  }
}

.config-body {
  flex: 1;
  min-height: 0;
  overflow-y: auto;
  overflow-x: hidden;
  -webkit-overflow-scrolling: touch;
}

.card {
  margin-top: 14px;
  border-radius: 7px;
  border-color: var(--border-color);
  box-shadow: none;

  :deep(.el-card__header) {
    padding: 14px 18px;
    background: var(--bg-subtle);
    border-bottom-color: var(--border-light);
    color: var(--text-primary);
  }
}

:deep(.el-card__header) {
  cursor: pointer;
}

:deep(.el-card__body) {
  padding: 0 !important;
}

.card-header {
  font-size: 14px;
  font-weight: 600;
  display: flex;
  align-items: center;
  justify-content: space-between;
}

.collapse-icon {
  cursor: pointer;
  transition: transform 0.2s ease;
}

.collapse-icon.rotated {
  transform: rotate(180deg);
}
</style>
