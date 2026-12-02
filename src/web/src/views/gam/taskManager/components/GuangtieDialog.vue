<template>
  <el-dialog
    v-model="visible"
    :title="t('guangtie.title')"
    width="min(1100px, calc(100vw - 48px))"
    :close-on-click-modal="false"
    destroy-on-close
    class="ui-admin-dialog ui-scroll-dialog guangtie-dialog"
  >
    <el-alert
      v-if="message"
      :title="message"
      :type="messageType"
      :closable="false"
      show-icon
      class="gt-message"
    />
    <div class="gt-layout">
      <aside class="gt-regions">
        <div class="gt-region-head">
          <strong>{{ t('guangtie.regionTree') }}</strong>
          <el-button link :disabled="regionsLoading" @click="refreshRegions">{{ t('action.refresh') }}</el-button>
        </div>
        <el-input
          v-model="regionFilter"
          :placeholder="t('guangtie.searchRegion')"
          clearable
          size="small"
          class="gt-region-search"
        />
        <el-tree
          ref="treeRef"
          v-loading="regionsLoading"
          :data="regions"
          node-key="indexCode"
          :props="{ label: 'name', children: 'children' }"
          :filter-node-method="filterRegion"
          :empty-text="t('guangtie.emptyRegions')"
          highlight-current
          :expand-on-click-node="false"
          class="gt-tree"
          @current-change="selectRegion"
        />
      </aside>

      <section class="gt-cameras">
        <div class="gt-toolbar">
          <span class="gt-count">{{ t('guangtie.cameraCount', { count: displayCameras.length }) }}</span>
          <el-input
            v-model="cameraFilter"
            :placeholder="t('guangtie.searchCamera')"
            clearable
            size="small"
            class="gt-camera-search"
          />
          <el-checkbox v-model="onlyUnadded">{{ t('guangtie.onlyUnadded') }}</el-checkbox>
          <el-button size="small" :disabled="!regionIndexCode || camerasLoading" @click="refreshCameras">{{ t('action.refresh') }}</el-button>
          <el-button
            size="small"
            type="primary"
            :disabled="importing || selection.length === 0"
            :loading="importing"
            @click="importSelected"
          >
            {{ t('guangtie.importSelected', { count: selection.length }) }}
          </el-button>
        </div>
        <el-empty
          v-if="!regionIndexCode"
          :description="t('guangtie.selectRegionHint')"
          :image-size="96"
          class="gt-placeholder"
        />
        <el-table
          v-else
          ref="tableRef"
          v-loading="camerasLoading"
          :data="pagedCameras"
          row-key="indexCode"
          :empty-text="t('guangtie.emptyCameras')"
          max-height="520"
          class="gt-table"
          @selection-change="handleSelectionChange"
        >
          <el-table-column type="selection" width="42" reserve-selection :selectable="row => !row.added" />
          <el-table-column :label="t('guangtie.columnName')" prop="name" min-width="180" show-overflow-tooltip />
          <el-table-column :label="t('guangtie.columnCode')" prop="indexCode" min-width="150" show-overflow-tooltip />
          <el-table-column :label="t('guangtie.columnRegion')" prop="regionName" min-width="130" show-overflow-tooltip />
          <el-table-column :label="t('guangtie.columnStatus')" min-width="100">
            <template #default="scope">
              <el-tag :type="scope.row.online ? 'success' : 'info'" size="small" effect="plain">
                {{ scope.row.online ? t('guangtie.online') : t('guangtie.offline') }}
              </el-tag>
            </template>
          </el-table-column>
          <el-table-column :label="t('guangtie.columnLocation')" prop="installLocation" min-width="150" show-overflow-tooltip />
          <el-table-column :label="t('field.channelStatus')" width="92">
            <template #default="scope">
              <span v-if="scope.row.added" class="gt-added">{{ t('guangtie.alreadyAdded') }}</span>
              <span v-else class="gt-pending">{{ t('guangtie.notAdded') }}</span>
            </template>
          </el-table-column>
        </el-table>
        <div v-if="regionIndexCode && displayCameras.length > pageSize" class="gt-pagination">
          <el-pagination
            v-model:current-page="pageNo"
            v-model:page-size="pageSize"
            :page-sizes="[50, 100, 200]"
            :total="displayCameras.length"
            layout="total, sizes, prev, pager, next"
            small
            background
          />
        </div>
      </section>
    </div>
    <template #footer>
      <div class="gt-footer">
        <span class="gt-hint">{{ t('guangtie.guardHint') }}</span>
        <el-button size="small" @click="close">{{ t('action.close') }}</el-button>
      </div>
    </template>
  </el-dialog>
</template>

<script setup>
import { computed, nextTick, ref, watch } from 'vue'
import { t } from '@/i18n'
import gam from '@/api/gam'

const emit = defineEmits(['saved'])
const visible = ref(false)
const importing = ref(false)
const regionsLoading = ref(false)
const camerasLoading = ref(false)
const regions = ref([])
const cameras = ref([])
const selection = ref([])
const regionIndexCode = ref('')
const regionFilter = ref('')
const cameraFilter = ref('')
const onlyUnadded = ref(true)
const pageNo = ref(1)
const pageSize = ref(50)
const message = ref('')
const messageType = ref('info')
const treeRef = ref()
const tableRef = ref()
let regionsLoadedAt = 0
let regionRequestSeq = 0
let cameraRequestSeq = 0

const REGION_CACHE_MS = 5 * 60 * 1000

const displayCameras = computed(() => {
  const keyword = cameraFilter.value.trim().toLowerCase()
  return cameras.value.filter(camera => {
    if (onlyUnadded.value && camera.added) return false
    if (!keyword) return true
    return `${camera.name || ''} ${camera.indexCode || ''} ${camera.regionName || ''}`
      .toLowerCase()
      .includes(keyword)
  })
})

const pagedCameras = computed(() => {
  const start = (pageNo.value - 1) * pageSize.value
  return displayCameras.value.slice(start, start + pageSize.value)
})

watch(regionFilter, value => treeRef.value?.filter(value))
watch([cameraFilter, onlyUnadded], () => {
  pageNo.value = 1
})
watch(pageSize, () => {
  pageNo.value = 1
})
watch(
  () => displayCameras.value.length,
  total => {
    const lastPage = Math.max(1, Math.ceil(total / pageSize.value))
    if (pageNo.value > lastPage) pageNo.value = lastPage
  }
)

function errorMessage(error) {
  return error?.resMsg?.[0]?.msgText || error?.message || t('guangtie.requestFailed')
}

function reset() {
  cameras.value = []
  selection.value = []
  regionIndexCode.value = ''
  regionFilter.value = ''
  cameraFilter.value = ''
  onlyUnadded.value = true
  pageNo.value = 1
  message.value = ''
  messageType.value = 'info'
}

function open() {
  visible.value = true
  reset()
  if (!regions.value.length || Date.now() - regionsLoadedAt > REGION_CACHE_MS) {
    loadRegions()
  }
}

function close() {
  visible.value = false
}

function filterRegion(value, data) {
  if (!value) return true
  const keyword = String(value).toLowerCase()
  return `${data.name || ''} ${data.indexCode || ''}`.toLowerCase().includes(keyword)
}

function refreshRegions() {
  loadRegions(true)
}

async function loadRegions(force = false) {
  if (regionsLoading.value && !force) return
  const seq = ++regionRequestSeq
  regionsLoading.value = true
  try {
    const response = await gam.guangtieRegions({})
    if (seq !== regionRequestSeq) return
    regions.value = response.resData?.regions || []
    regionsLoadedAt = Date.now()
    regionIndexCode.value = ''
    cameras.value = []
    selection.value = []
    await nextTick()
    treeRef.value?.setCurrentKey(null)
  } catch (error) {
    if (seq !== regionRequestSeq) return
    messageType.value = 'error'
    message.value = errorMessage(error)
  } finally {
    if (seq === regionRequestSeq) regionsLoading.value = false
  }
}

function refreshCameras() {
  loadCameras()
}

async function loadCameras() {
  if (!regionIndexCode.value) {
    cameras.value = []
    selection.value = []
    return
  }
  const seq = ++cameraRequestSeq
  camerasLoading.value = true
  tableRef.value?.clearSelection()
  selection.value = []
  pageNo.value = 1
  try {
    const response = await gam.guangtieCameras({ regionIndexCode: regionIndexCode.value })
    if (seq !== cameraRequestSeq) return
    cameras.value = response.resData?.list || []
    selection.value = []
  } catch (error) {
    if (seq !== cameraRequestSeq) return
    messageType.value = 'error'
    message.value = errorMessage(error)
  } finally {
    if (seq === cameraRequestSeq) camerasLoading.value = false
  }
}

async function selectRegion(node) {
  regionIndexCode.value = node?.indexCode || ''
  message.value = ''
  if (!regionIndexCode.value) {
    cameraRequestSeq += 1
    cameras.value = []
    selection.value = []
    return
  }
  await loadCameras()
}

function handleSelectionChange(rows) {
  selection.value = rows
}

function reasonText(reason) {
  const key = {
    camera_count_limit: 'reasonLimit',
    already_exists: 'reasonExists',
    platform_not_found: 'reasonNotFound',
    invalid_source: 'reasonInvalidSource',
    invalid_index_code: 'reasonInvalidCode',
    save_failed: 'reasonSaveFailed'
  }[reason]
  return key ? t(`guangtie.${key}`) : reason
}

async function importSelected() {
  if (!selection.value.length || importing.value) return
  importing.value = true
  message.value = ''
  try {
    const response = await gam.guangtieImport({
      indexCodes: selection.value.map(camera => camera.indexCode)
    })
    const added = response.resData?.added || []
    const failed = response.resData?.failed || []
    messageType.value = failed.length ? (added.length ? 'warning' : 'error') : 'success'
    message.value = t('guangtie.importSummary', { added: added.length, failed: failed.length })
    if (failed.length) {
      message.value += ' ' + failed
        .map(item => `${item.indexCode || '-'}: ${reasonText(item.reason)}`)
        .join('; ')
    }
    if (added.length) emit('saved')
    await loadCameras()
  } catch (error) {
    messageType.value = 'error'
    message.value = errorMessage(error)
  } finally {
    importing.value = false
  }
}

defineExpose({ open })
</script>

<style scoped>
.gt-message { margin-bottom: 14px; }
.gt-layout { display: grid; grid-template-columns: 280px minmax(0, 1fr); gap: 16px; min-height: 460px; }
.gt-regions { display: flex; flex-direction: column; min-width: 0; border: 1px solid var(--border-light); border-radius: 6px; padding: 12px; }
.gt-region-head { display: flex; align-items: center; justify-content: space-between; gap: 8px; margin-bottom: 10px; }
.gt-region-search { margin-bottom: 10px; }
.gt-tree { flex: 1; min-height: 0; overflow: auto; }
.gt-cameras { min-width: 0; }
.gt-toolbar { display: flex; align-items: center; flex-wrap: wrap; gap: 10px; margin-bottom: 12px; }
.gt-count { color: var(--text-secondary); font-size: 13px; white-space: nowrap; }
.gt-camera-search { width: 220px; }
.gt-table { width: 100%; }
.gt-placeholder { min-height: 460px; display: flex; align-items: center; justify-content: center; }
.gt-pagination { display: flex; justify-content: flex-end; margin-top: 12px; }
.gt-added { color: var(--theme-success, #216e53); font-size: 12px; }
.gt-pending { color: var(--text-secondary); font-size: 12px; }
.gt-footer { display: flex; align-items: center; justify-content: space-between; gap: 16px; }
.gt-hint { color: var(--text-secondary); font-size: 12px; text-align: left; }
@media (max-width: 820px) {
  .gt-layout { grid-template-columns: 1fr; }
  .gt-regions { max-height: 220px; }
  .gt-camera-search { width: 100%; }
}
</style>
