<template>
  <div class="model-repo-page ui-admin-page">
    <div class="repo-page-heading">
      <div>
        <h1>{{ t('nav.modelRepository') }}</h1>
        <p>{{ t('glossary.modelRepositorySubtitle') }}</p>
      </div>
      <div class="header-actions">
        <el-button @click="$router.push('/cloudModel')">
          <el-icon><MagicStick /></el-icon> AI 大模型工作台
        </el-button>
        <el-button @click="openCloudModelDialog()">
          <el-icon><Connection /></el-icon> {{ t('cloudModel.accessCloud') }}
        </el-button>
        <el-button @click="openProviderManager">
          {{ t('cloudModel.providerManage') }}
        </el-button>
        <el-button type="primary" @click="addClick">
          <el-icon><Plus /></el-icon> {{ t('action.addModel') }}
        </el-button>
        <el-button @click="importModelClick">
          <el-icon><Upload /></el-icon> {{ t('action.importModel') }}
        </el-button>
      </div>
    </div>

    <div class="repo-toolbar">
      <div class="search-box">
        <el-input
          v-model="searchKeyword"
          :placeholder="t('glossary.searchModelPlaceholder')"
          :prefix-icon="SearchIcon"
          clearable
          @input="handleSearch"
        />
      </div>
      <div class="type-tabs">
      <button
        v-for="tab in modelTypeTabs"
        :key="tab.value"
        class="type-tab"
        type="button"
        :class="{ active: activeTypeTab === tab.value }"
        :aria-pressed="activeTypeTab === tab.value"
        @click="switchTypeTab(tab.value)"
      >
        {{ tab.label }}
        <span class="tab-count">{{ tab.count }}</span>
      </button>
      </div>
    </div>
    <div class="source-tabs" role="group" :aria-label="t('cloudModel.sourceFilter')">
      <button
        v-for="tab in modelSourceTabs"
        :key="tab.value"
        class="source-tab"
        type="button"
        :class="{ active: activeSourceTab === tab.value }"
        :aria-pressed="activeSourceTab === tab.value"
        @click="switchSourceTab(tab.value)"
      >
        {{ tab.label }}
        <span class="tab-count">{{ tab.count }}</span>
      </button>
    </div>

    <!-- 卡片网格 -->
    <div class="model-grid">
      <div
        v-for="model in filteredModels"
        :key="model.modelCode"
        class="model-card"
      >
        <div class="card-top">
          <div class="repo-model-icon" aria-hidden="true"><AlgorithmTypeIcon :type="getModelIconType(model)" /></div>
          <div class="card-info">
            <div class="card-title" :title="getModelDisplay(model).title">{{ getModelDisplay(model).title }}</div>
            <div v-if="getModelDisplay(model).subtitle" class="card-subtitle" :title="getModelDisplay(model).subtitle">{{ getModelDisplay(model).subtitle }}</div>
            <div class="card-tags">
              <span class="model-type-tag">{{ getModelTypeLabel(model) }}</span>
              <span v-if="model.source === 'cloud'" class="cloud-source-tag">
                {{ t('cloudModel.cloudBadge') }}<template v-if="model.providerName"> · {{ model.providerName }}</template>
              </span>
            </div>
            <div v-if="getModelDisplay(model).description" class="card-description" :title="getModelDisplay(model).description">{{ getModelDisplay(model).description }}</div>
          </div>
        </div>
        <dl class="model-metadata">
          <div>
            <dt>{{ t('field.modelId') }}</dt>
            <dd :title="String(model.modelCode)">{{ model.modelCode }}</dd>
          </div>
          <div>
            <dt>{{ t('glossary.versionNo') }}</dt>
            <dd :title="model.version || '—'">{{ model.version || '—' }}</dd>
          </div>
          <div v-if="model.source === 'cloud'">
            <dt>{{ t('cloudModel.remoteModel') }}</dt>
            <dd :title="model.remoteModel || '—'">{{ model.remoteModel || '—' }}</dd>
          </div>
          <div v-if="model.source === 'cloud'">
            <dt>{{ t('cloudModel.status') }}</dt>
            <dd :class="['cloud-status', model.cloudStatus]">{{ cloudStatusText(model) }}</dd>
          </div>
        </dl>
        <div class="card-footer">
          <span class="alg-count">{{ t('glossary.linkedSceneTasks', { n: getModelAlgCount(model.modelCode) }) }}</span>
          <div class="card-actions">
            <el-button link size="small" @click="detailClick(model)" class="ui-action ui-action-view">{{ t('action.details') }}</el-button>
            <el-button link size="small" @click="editConfigClick(model)" class="ui-action ui-action-settings">{{ t('action.configure') }}</el-button>
          </div>
        </div>
      </div>
    </div>

    <!-- 分页（仅"全部"Tab时显示） -->
    <div class="pagination-container" v-show="!activeTypeTab">
      <el-pagination
        @size-change="handleSizeChange"
        @current-change="handleCurrentChange"
        :current-page="pageData.pageNum"
        :page-sizes="[12, 24, 48]"
        :page-size="pageData.pageSize"
        :total="matchingModels.length"
        layout="total, sizes, prev, pager, next, jumper"
      />
    </div>

    <!-- 添加模型对话框 -->
    <el-dialog :title="addModelDialogTitle" v-model="uploadAlgorithmicVisible" width="500px" center @close="uploadAlgorithmicClosed" class="ui-admin-dialog">
      <el-form ref="addModelFormRef" :model="addModelForm" :rules="addModelRules" :label-width="currentLocale === 'en-US' ? '180px' : '120px'" size="small">
        <el-form-item :label="t('glossary.mainType')" prop="modelMainType">
          <el-select v-model="addModelForm.modelMainType" :placeholder="t('validate.selectMainType')" class="form-content" @change="handleModelMainTypeChange">
            <el-option v-for="group in modelTypeGroups" :key="group.value" :label="group.label" :value="group.value"></el-option>
          </el-select>
        </el-form-item>
        <el-form-item :label="t('glossary.subType')" prop="modelType">
          <el-select v-model="addModelForm.modelType" :placeholder="t('validate.selectSubType')" class="form-content" :disabled="!addModelForm.modelMainType" @change="handleModelTypeChange">
            <el-option v-for="item in currentSubModelTypes" :key="item.value" :label="item.label" :value="item.value"></el-option>
          </el-select>
        </el-form-item>
        <el-form-item :label="t('field.modelName')" prop="modelName">
          <el-input v-model="addModelForm.modelName" class="form-content" :placeholder="t('validate.enterModelName')"></el-input>
        </el-form-item>
        <el-form-item :label="t('glossary.modelDesc')" prop="description">
          <el-input v-model="addModelForm.description" class="form-content" type="textarea" :rows="3" :placeholder="t('validate.enterModelDesc')"></el-input>
        </el-form-item>
        <el-form-item v-if="showPreprocessOptions" :label="t('glossary.normalization')" prop="normalizationMode">
          <el-select v-model="addModelForm.normalizationMode" :placeholder="t('validate.selectNormalization')" class="form-content">
            <el-option label="0-1" value="0-1"></el-option>
            <el-option label="-1-1" value="-1-1"></el-option>
            <el-option :label="t('glossary.normNone')" value="none"></el-option>
          </el-select>
        </el-form-item>
        <el-form-item v-if="showPreprocessOptions" :label="t('glossary.colorChannel')" prop="colorChannel">
          <el-select v-model="addModelForm.colorChannel" :placeholder="t('validate.selectColorChannel')" class="form-content">
            <el-option label="RGB" value="rgb"></el-option>
            <el-option label="BGR" value="bgr"></el-option>
          </el-select>
        </el-form-item>
        <!-- 普通类型或 RKLLM 语言模型：单个主模型文件上传 -->
        <el-form-item v-if="addModelForm.modelType !== 'sam2'" :label="t('glossary.modelFile')" prop="modelFile">
          <el-upload ref="uploadModelFileRef" action="#" :file-list="addModelForm.modelFileList" :limit="1" :auto-upload="false" :accept="addModelPrimaryFileExtension" :on-change="handleModelFileChange" :on-remove="handleModelFileRemove">
            <el-button size="small" type="primary" class="ui-secondary-button">{{ t('action.browse') }}</el-button>
            <template #tip>
              <div class="upload-warn">{{ t('glossary.selectModelFileTip', { ext: addModelPrimaryFileExtension }) }}</div>
            </template>
          </el-upload>
        </el-form-item>
        <el-form-item v-if="isRkllm && addModelForm.modelType === 'qwen3_5'" label="vision.rknn" prop="visionFile">
          <el-upload ref="uploadVisionFileRef" action="#" :file-list="addModelForm.visionFileList" :limit="1" :auto-upload="false" accept=".rknn" :on-change="handleVisionFileChange" :on-remove="handleVisionFileRemove">
            <el-button size="small" type="primary" class="ui-secondary-button">{{ t('action.browse') }}</el-button>
            <template #tip>
              <div class="upload-warn">RKNN Qwen3.5 {{ t('glossary.selectModelFileTip', { ext: '.rknn' }) }}</div>
            </template>
          </el-upload>
        </el-form-item>
        <!-- SAM2类型：两个模型文件上传 -->
        <el-form-item v-if="addModelForm.modelType === 'sam2'" label="Encoder" prop="encoderFile">
          <el-upload ref="uploadEncoderFileRef" action="#" :file-list="addModelForm.encoderFileList" :limit="1" :auto-upload="false" :accept="modelFileAccept" :on-change="handleEncoderFileChange" :on-remove="handleEncoderFileRemove">
            <el-button size="small" type="primary" class="ui-secondary-button">{{ t('action.browse') }}</el-button>
            <template #tip>
              <div class="upload-warn">{{ t('glossary.selectEncoderTip', { ext: modelFileExtension }) }}</div>
            </template>
          </el-upload>
        </el-form-item>
        <el-form-item v-if="addModelForm.modelType === 'sam2'" label="Decoder" prop="decoderFile">
          <el-upload ref="uploadDecoderFileRef" action="#" :file-list="addModelForm.decoderFileList" :limit="1" :auto-upload="false" :accept="modelFileAccept" :on-change="handleDecoderFileChange" :on-remove="handleDecoderFileRemove">
            <el-button size="small" type="primary" class="ui-secondary-button">{{ t('action.browse') }}</el-button>
            <template #tip>
              <div class="upload-warn">{{ t('glossary.selectDecoderTip', { ext: modelFileExtension }) }}</div>
            </template>
          </el-upload>
        </el-form-item>
        <!-- dino 模型：vocab.txt -->
        <el-form-item v-if="addModelForm.modelType === 'dino'" label="vocab.txt" prop="vocabFile">
          <el-upload ref="uploadVocabFileRef" action="#" :file-list="addModelForm.vocabFileList" :limit="1" :auto-upload="false" accept=".txt" :on-change="handleVocabFileChange" :on-remove="handleVocabFileRemove">
            <el-button size="small" type="primary" class="ui-secondary-button">{{ t('action.browse') }}</el-button>
            <template #tip>
              <div class="upload-warn">{{ t('glossary.vocabTip') }}</div>
            </template>
          </el-upload>
        </el-form-item>
        <el-form-item v-if="addModelForm.modelType === 'ocr'" :label="t('glossary.characterTable')" prop="characterTableFile">
          <el-upload ref="uploadCharacterTableFileRef" action="#" :file-list="addModelForm.characterTableFileList" :limit="1" :auto-upload="false" accept=".txt" :on-change="handleCharacterTableFileChange" :on-remove="handleCharacterTableFileRemove">
            <el-button size="small" type="primary" class="ui-secondary-button">{{ t('action.browse') }}</el-button>
            <template #tip>
              <div class="upload-warn">{{ t('glossary.characterTableTip') }}</div>
            </template>
          </el-upload>
        </el-form-item>
        <!-- qwen3vl/qwen3_5 模型：tokenizer.json -->
        <el-form-item v-if="addModelForm.modelType === 'qwen3vl' || addModelForm.modelType === 'qwen3_5'" label="tokenizer.json" prop="tokenizerFile">
          <el-upload ref="uploadTokenizerFileRef" action="#" :file-list="addModelForm.tokenizerFileList" :limit="1" :auto-upload="false" accept=".json" :on-change="handleTokenizerFileChange" :on-remove="handleTokenizerFileRemove">
            <el-button size="small" type="primary" class="ui-secondary-button">{{ t('action.browse') }}</el-button>
            <template #tip>
              <div class="upload-warn">{{ t('glossary.tokenizerTip') }}</div>
            </template>
          </el-upload>
        </el-form-item>
      </el-form>
      <template #footer>
        <div class="dialog-footer">
          <el-button type="primary" size="small" @click="sureAddModel" :loading="addModelLoading">{{ t('action.confirm') }}</el-button>
          <el-button size="small" @click="uploadAlgorithmicVisible = false">{{ t('action.cancel') }}</el-button>
        </div>
      </template>
    </el-dialog>

    <el-dialog :title="t('glossary.modelDetail')" v-model="modelDetailDialogVisible" width="620px" @close="modelDetailDialogVisible = false" class="ui-admin-dialog">
      <div class="detail-header">
        <div class="detail-icon"><AlgorithmTypeIcon :type="getModelIconType(detailModel)" /></div>
        <div class="detail-title-area">
          <h3>{{ detailModelDisplay.title }}</h3>
          <div v-if="detailModelDisplay.subtitle" class="detail-subtitle">{{ detailModelDisplay.subtitle }}</div>
          <div class="detail-badges">
            <span class="model-type-tag">{{ getModelTypeLabel(detailModel) }}</span>
            <span class="alg-count-badge">{{ t('glossary.linkedSceneTasks', { n: getModelAlgCount(detailModel.modelCode) }) }}</span>
          </div>
        </div>
      </div>

      <div class="detail-section">
        <div class="detail-row"><span class="detail-label">{{ t('field.modelId') }}</span><span>{{ detailModel.modelCode }}</span></div>
        <div class="detail-row"><span class="detail-label">{{ t('glossary.versionNo') }}</span><span>{{ detailModel.version }}</span></div>
        <div class="detail-row"><span class="detail-label">{{ t('glossary.modelDesc') }}</span><span>{{ detailModelDisplay.description || detailModel.description || '—' }}</span></div>
        <div v-if="detailModel.source === 'cloud'" class="detail-row"><span class="detail-label">{{ t('cloudModel.provider') }}</span><span>{{ detailModel.providerName || '—' }}</span></div>
        <div v-if="detailModel.source === 'cloud'" class="detail-row"><span class="detail-label">{{ t('cloudModel.remoteModel') }}</span><span>{{ detailModel.remoteModel || '—' }}</span></div>
        <div v-if="detailModel.source === 'cloud'" class="detail-row"><span class="detail-label">{{ t('cloudModel.status') }}</span><span :class="['cloud-status', detailModel.cloudStatus]">{{ cloudStatusText(detailModel) }}</span></div>
        <div class="detail-row"><span class="detail-label">{{ t('field.updateTime') }}</span><span>{{ detailModel.updateTime || '—' }}</span></div>
      </div>

      <el-collapse class="detail-collapse">
        <el-collapse-item :title="t('glossary.techParams')">
          <div class="detail-row"><span class="detail-label">{{ t('glossary.inputCount') }}</span><span>{{ detailModel.inputCount || 1 }}</span></div>
          <div class="detail-row"><span class="detail-label">{{ t('glossary.inputDim') }}</span><span>{{ detailModel.inputDim || '—' }}</span></div>
          <div class="detail-row"><span class="detail-label">{{ t('glossary.outputCount') }}</span><span>{{ detailModel.outputCount || 1 }}</span></div>
          <div class="detail-row"><span class="detail-label">{{ t('glossary.outputDim') }}</span><span>{{ detailModel.outputDim || '—' }}</span></div>
        </el-collapse-item>
      </el-collapse>

      <div class="detail-section" v-if="modelLabelData.length > 0">
        <h4 class="section-title">{{ t('glossary.algorithmLabels') }}</h4>
        <el-table :data="modelLabelData" size="small" border>
          <el-table-column prop="class_name" :label="t('glossary.classId')" />
          <el-table-column prop="threshold" :label="t('field.threshold')">
            <template #default="scope">
              <span v-if="scope.row.threshold">{{ Array.isArray(scope.row.threshold) ? scope.row.threshold.join('，') : scope.row.threshold }}</span>
            </template>
          </el-table-column>
        </el-table>
      </div>

      <div class="detail-section" v-if="getModelUsageTasks(detailModel.modelCode).length > 0">
        <h4 class="section-title">{{ t('glossary.linkedTasks') }}</h4>
        <div v-for="task in getModelUsageTasks(detailModel.modelCode)" :key="task.algCode" class="usage-task-item">
          <span class="task-dot" :class="task.running ? 'running' : 'stopped'">●</span>
          <span class="task-name">{{ task.algName }}</span>
          <span class="task-status-text">{{ task.running ? t('status.running') : t('status.stopped') }}</span>
        </div>
      </div>

      <template #footer>
        <el-button @click="editFromDetail">{{ t('action.editModel') }}</el-button>
        <el-button v-if="detailModel.isExportable" type="danger" plain @click="deleteFromDetail" class="ui-action ui-action-delete">{{ t('action.delete') }}</el-button>
        <el-button type="primary" @click="modelDetailDialogVisible = false" class="ui-secondary-button">{{ t('action.close') }}</el-button>
      </template>
    </el-dialog>

    <!-- 修改模型对话框 -->
    <el-dialog :title="editModelDialogTitle" v-model="editModelDialogVisible" width="500px" center @close="editModelDialogVisible = false" class="ui-admin-dialog">
      <el-form ref="editModelFormRef" :model="editModelForm" :rules="editModelRules" :label-width="currentLocale === 'en-US' ? '180px' : '120px'" size="small">
        <el-form-item label="model code" prop="modelCode">
          <el-input v-model="editModelForm.modelCode" class="form-content" disabled></el-input>
        </el-form-item>
        <el-form-item :label="t('field.modelName')" prop="modelName">
          <el-input v-model="editModelForm.modelName" class="form-content" :placeholder="t('validate.enterModelName')"></el-input>
        </el-form-item>
        <el-form-item :label="t('glossary.modelDesc')" prop="description">
          <el-input v-model="editModelForm.description" class="form-content" type="textarea" :rows="3" :placeholder="t('validate.enterModelDesc')"></el-input>
        </el-form-item>
      </el-form>
      <template #footer>
        <div class="dialog-footer">
          <el-button type="primary" size="small" @click="sureEditModel" :loading="editModelLoading">{{ t('action.confirm') }}</el-button>
          <el-button size="small" @click="editModelDialogVisible = false">{{ t('action.cancel') }}</el-button>
        </div>
      </template>
    </el-dialog>

    <!-- 删除模型确认对话框 -->
    <el-dialog :title="t('glossary.deleteConfirmTitle')" v-model="deleteModelDialogVisible" width="500px" center @close="deleteModelDialogVisible = false" class="ui-admin-dialog">
      <div style="text-align: center; padding: 20px 0;">
        <p style="font-size: 16px; margin-bottom: 10px;">{{ t('glossary.deleteModelConfirm', { name: deleteModelInfo.modelName, code: deleteModelInfo.modelCode }) }}</p>
        <p style="color: var(--theme-danger, #f56c6c); font-size: 14px;">{{ t('glossary.deleteModelWarn') }}</p>
      </div>
      <template #footer>
        <div class="dialog-footer">
          <el-button type="danger" size="small" @click="sureDeleteModel" :loading="deleteModelLoading">{{ t('action.confirmDelete') }}</el-button>
          <el-button size="small" @click="deleteModelDialogVisible = false">{{ t('action.cancel') }}</el-button>
        </div>
      </template>
    </el-dialog>

    <!-- 导入模型对话框 -->
    <el-dialog :title="t('action.importModel')" v-model="importModelDialogVisible" width="500px" center @close="importModelDialogClosed" class="ui-admin-dialog">
      <div>
        <div class="upload-div">{{ t('glossary.selectModelPackage') }}</div>
        <div style="display: flex; align-items: center; padding: 0 20px;">
          <el-input v-model="importModelFileName" disabled :placeholder="t('validate.selectFile')" size="small" style="flex: 1; margin-right: 10px;" />
          <el-upload ref="importModelUploadRef" action="#" :show-file-list="false" :auto-upload="false" accept=".tar.gz,.tgz,.zip" :on-change="handleImportFileChange">
            <el-button size="small">{{ t('action.browse') }}</el-button>
          </el-upload>
        </div>
        <div class="upload-warn" style="margin-left: 20px;">{{ t('glossary.importModelTip', { modelFile: importedModelFileName }) }}</div>
      </div>
      <template #footer>
        <div class="dialog-footer">
          <el-button type="primary" size="small" @click="sureImportModel" :loading="importModelLoading">{{ t('action.confirm') }}</el-button>
          <el-button size="small" @click="importModelDialogVisible = false">{{ t('action.cancel') }}</el-button>
        </div>
      </template>
    </el-dialog>

    <!-- 云端模型 -->
    <el-dialog
      :title="cloudModelForm.atomic_code ? t('cloudModel.editTitle') : t('cloudModel.addTitle')"
      v-model="cloudModelDialogVisible"
      width="760px"
      top="6vh"
      class="ui-admin-dialog"
      @close="resetCloudModelForm"
    >
      <div class="cloud-dialog-hint">{{ t('cloudModel.dialogHint') }}</div>
      <el-form :model="cloudModelForm" label-width="150px" size="small" class="cloud-form">
        <div class="cloud-form-grid">
          <el-form-item :label="t('cloudModel.name')" required>
            <el-input v-model="cloudModelForm.atomic_name" :placeholder="t('cloudModel.namePlaceholder')" />
          </el-form-item>
          <el-form-item label="Model Code" required>
            <el-input v-model="cloudModelForm.atomic_code" :disabled="cloudModelEditing" placeholder="cloud-qwen3vl-plus" />
          </el-form-item>
          <el-form-item :label="t('cloudModel.provider')" required>
            <el-select v-model="cloudModelForm.provider_ref" :placeholder="t('cloudModel.providerPlaceholder')" style="width: 100%">
              <el-option v-for="provider in cloudProviders" :key="provider.id" :label="provider.name" :value="provider.id" />
            </el-select>
          </el-form-item>
          <el-form-item :label="t('cloudModel.remoteModel')" required>
            <div class="inline-field">
              <el-select
                v-model="cloudModelForm.remote_model"
                filterable
                allow-create
                default-first-option
                :loading="cloudRemoteModelsLoading"
                :placeholder="t('cloudModel.remoteModelPlaceholder')"
                style="flex: 1"
              >
                <el-option v-for="id in cloudRemoteModels" :key="id" :label="id" :value="id" />
              </el-select>
              <el-button :loading="cloudRemoteModelsLoading" @click="loadRemoteModels">{{ t('cloudModel.pullModels') }}</el-button>
            </div>
          </el-form-item>
          <el-form-item :label="t('cloudModel.modelType')" required>
            <el-select v-model="cloudModelForm.model_type" style="width: 100%">
              <el-option label="qwen3vl" value="qwen3vl" />
              <el-option label="qwen3_5" value="qwen3_5" />
              <el-option label="laya_v" value="laya_v" />
            </el-select>
          </el-form-item>
          <el-form-item :label="t('cloudModel.maxImages')">
            <el-input-number v-model="cloudModelForm.max_images" :min="1" :max="16" controls-position="right" />
          </el-form-item>
          <el-form-item :label="t('cloudModel.timeout')">
            <el-input-number v-model="cloudModelForm.timeout_ms" :min="1000" :max="600000" :step="1000" controls-position="right" />
            <span class="field-unit">ms</span>
          </el-form-item>
          <el-form-item :label="t('cloudModel.maxTokens')">
            <el-input-number v-model="cloudModelForm.max_tokens" :min="1" :max="131072" controls-position="right" />
          </el-form-item>
          <el-form-item label="Temperature">
            <el-input-number v-model="cloudModelForm.temperature" :min="0" :max="2" :step="0.1" controls-position="right" />
          </el-form-item>
          <el-form-item label="Top P">
            <el-input-number v-model="cloudModelForm.top_p" :min="0" :max="1" :step="0.05" controls-position="right" />
          </el-form-item>
        </div>
        <el-form-item :label="t('cloudModel.capabilities')">
          <el-checkbox v-model="cloudModelForm.vision">{{ t('cloudModel.capVision') }}</el-checkbox>
          <el-checkbox v-model="cloudModelForm.json_output">{{ t('cloudModel.capJson') }}</el-checkbox>
          <el-checkbox v-model="cloudModelForm.multi_image">{{ t('cloudModel.capMultiImage') }}</el-checkbox>
          <el-checkbox v-model="cloudModelForm.enabled">{{ t('cloudModel.enabled') }}</el-checkbox>
        </el-form-item>
        <el-form-item :label="t('glossary.modelDesc')">
          <el-input v-model="cloudModelForm.description" type="textarea" :rows="2" :placeholder="t('cloudModel.descriptionPlaceholder')" />
        </el-form-item>
      </el-form>
      <div v-if="cloudModelTestResult" class="cloud-test-result" :class="{ ok: cloudModelTestResult.ok, error: !cloudModelTestResult.ok }">
        {{ cloudModelTestResult.ok ? t('cloudModel.testSuccess') : t('cloudModel.testFailed') }} · {{ cloudModelTestResult.latency_ms || 0 }} ms
        <span v-if="cloudModelTestResult.error"> · {{ cloudModelTestResult.error }}</span>
      </div>
      <template #footer>
        <div class="dialog-footer">
          <el-button @click="openProviderManager">{{ t('cloudModel.providerManage') }}</el-button>
          <el-button :loading="cloudModelSaving" @click="saveCloudModel(false)">{{ t('action.confirm') }}</el-button>
          <el-button type="primary" :loading="cloudModelSaving || cloudModelTesting" @click="saveCloudModel(true)">{{ t('cloudModel.saveAndTest') }}</el-button>
          <el-button @click="cloudModelDialogVisible = false">{{ t('action.cancel') }}</el-button>
        </div>
      </template>
    </el-dialog>

    <!-- Provider 管理 -->
    <el-dialog v-model="providerManagerVisible" :title="t('cloudModel.providerManage')" width="820px" top="6vh" class="ui-admin-dialog">
      <div class="provider-toolbar">
        <div class="cloud-dialog-hint">{{ t('cloudModel.providerHint') }}</div>
        <el-button type="primary" size="small" @click="openProviderForm()">{{ t('cloudModel.addProvider') }}</el-button>
      </div>
      <div v-if="cloudProviderMetrics || cloudSchedulerMetrics" class="provider-metrics">
        <span>{{ t('cloudModel.metricCalls') }}: {{ cloudProviderMetrics?.total || 0 }}</span>
        <span>{{ t('cloudModel.metricSuccessRate') }}: {{ formatPercent(cloudProviderMetrics?.success_rate) }}</span>
        <span>{{ t('cloudModel.metricP95') }}: {{ cloudProviderMetrics?.p95_ms || 0 }} ms</span>
        <span>{{ t('cloudModel.metricQueue') }}: {{ cloudSchedulerMetrics?.queue || 0 }} / {{ cloudSchedulerMetrics?.max_queue || 0 }}</span>
        <span>{{ t('cloudModel.metricActive') }}: {{ cloudSchedulerMetrics?.active || 0 }} / {{ cloudSchedulerMetrics?.threads || 0 }}</span>
        <span>{{ t('cloudModel.metricDropped') }}: {{ cloudSchedulerMetrics?.dropped || 0 }}</span>
      </div>
      <el-table :data="cloudProviders" size="small" border>
        <el-table-column prop="name" :label="t('cloudModel.providerName')" min-width="120" />
        <el-table-column prop="base_url" label="Base URL" min-width="220" show-overflow-tooltip />
        <el-table-column :label="t('cloudModel.apiKey')" width="130">
          <template #default="scope">{{ scope.row.api_key_mask || t('cloudModel.noKey') }}</template>
        </el-table-column>
        <el-table-column :label="t('cloudModel.status')" width="110">
          <template #default="scope">
            <span :class="['cloud-status', scope.row.status]">{{ providerStatusText(scope.row) }}</span>
          </template>
        </el-table-column>
        <el-table-column :label="t('field.actions')" width="230" fixed="right">
          <template #default="scope">
            <el-button link size="small" @click="openProviderForm(scope.row)">{{ t('action.edit') }}</el-button>
            <el-button link size="small" :loading="providerTestingId === scope.row.id" @click="testProvider(scope.row)">{{ t('cloudModel.test') }}</el-button>
            <el-button link size="small" type="danger" @click="removeProvider(scope.row)">{{ t('action.delete') }}</el-button>
          </template>
        </el-table-column>
      </el-table>
      <div v-if="providerListError" class="cloud-test-result error">{{ providerListError }}</div>
    </el-dialog>

    <!-- Provider 编辑 -->
    <el-dialog v-model="providerFormVisible" :title="providerForm.id ? t('cloudModel.editProvider') : t('cloudModel.addProvider')" width="640px" class="ui-admin-dialog">
      <el-form :model="providerForm" label-width="150px" size="small">
        <el-form-item :label="t('cloudModel.providerId')" required>
          <el-input v-model="providerForm.id" :disabled="providerFormEditing" placeholder="aliyun-bailian" />
        </el-form-item>
        <el-form-item :label="t('cloudModel.providerName')" required>
          <el-input v-model="providerForm.name" :placeholder="t('cloudModel.providerNamePlaceholder')" />
        </el-form-item>
        <el-form-item label="Base URL" required>
          <el-input v-model="providerForm.base_url" placeholder="https://example.com/v1" />
        </el-form-item>
        <el-form-item label="Endpoint">
          <el-input v-model="providerForm.endpoint" placeholder="/chat/completions" />
        </el-form-item>
        <el-form-item :label="t('cloudModel.apiKey')">
          <el-input v-model="providerForm.api_key" type="password" show-password :placeholder="providerForm.api_key_mask || t('cloudModel.apiKeyPlaceholder')" />
          <div class="field-hint">{{ t('cloudModel.apiKeyHint') }}</div>
        </el-form-item>
        <el-form-item :label="t('cloudModel.proxy')">
          <el-input v-model="providerForm.proxy" placeholder="http://127.0.0.1:7890" />
          <div class="field-hint">{{ t('cloudModel.proxyHint') }}</div>
        </el-form-item>
        <el-form-item :label="t('cloudModel.customHeaders')">
          <el-input v-model="providerForm.headersText" type="textarea" :rows="3" :placeholder="t('cloudModel.customHeadersPlaceholder')" />
          <div class="field-hint">{{ t('cloudModel.customHeadersHint') }}</div>
        </el-form-item>
        <div class="cloud-form-grid">
          <el-form-item :label="t('cloudModel.timeout')">
            <el-input-number v-model="providerForm.timeout_ms" :min="1000" :max="600000" :step="1000" controls-position="right" />
            <span class="field-unit">ms</span>
          </el-form-item>
          <el-form-item :label="t('cloudModel.maxConcurrency')">
            <el-input-number v-model="providerForm.max_concurrency" :min="1" :max="64" controls-position="right" />
          </el-form-item>
          <el-form-item :label="t('cloudModel.rateLimit')">
            <el-input-number v-model="providerForm.rate_limit_per_min" :min="0" :max="100000" controls-position="right" />
          </el-form-item>
          <el-form-item :label="t('cloudModel.enabled')">
            <el-switch v-model="providerForm.enabled" />
          </el-form-item>
          <el-form-item :label="t('cloudModel.tlsVerify')">
            <el-switch v-model="providerForm.tls_verify" />
          </el-form-item>
        </div>
      </el-form>
      <div v-if="providerTestResult" class="cloud-test-result" :class="{ ok: providerTestResult.ok, error: !providerTestResult.ok }">
        {{ providerTestResult.ok ? t('cloudModel.testSuccess') : t('cloudModel.testFailed') }} · {{ providerTestResult.latency_ms || 0 }} ms
        <span v-if="providerTestResult.error"> · {{ providerTestResult.error }}</span>
        <div v-if="providerTestResult.models?.length">{{ t('cloudModel.modelsFound', { n: providerTestResult.models.length }) }}</div>
      </div>
      <template #footer>
        <div class="dialog-footer">
          <el-button :loading="providerTesting" @click="testProviderForm">{{ t('cloudModel.testConnection') }}</el-button>
          <el-button type="primary" :loading="providerSaving" @click="saveProvider">{{ t('action.confirm') }}</el-button>
          <el-button @click="providerFormVisible = false">{{ t('action.cancel') }}</el-button>
        </div>
      </template>
    </el-dialog>
  </div>
</template>

<script setup>
import {
  ref,
  computed,
  reactive,
  onMounted,
  onUnmounted,
  nextTick,
  getCurrentInstance
} from 'vue'
import { useRoute, useRouter } from 'vue-router'
import { Search, Plus, Upload, Connection, MagicStick } from '@element-plus/icons-vue'
import { ElMessageBox } from 'element-plus'
import { t, localeColon, currentLocale } from '@/i18n'
import { resolvePresetModelDisplay } from '@/utils/presetModelDisplay'
import AlgorithmTypeIcon from './AlgorithmTypeIcon.vue'
import {
  uploadFileInChunks,
  UploadPurpose
} from '@/utils/chunkUpload'

const SearchIcon = Search

const { proxy } = getCurrentInstance()
const router = useRouter()
const route = useRoute()
const getModelDisplay = (model) => resolvePresetModelDisplay(model, currentLocale.value)

// ── 搜索与筛选 ──
const searchKeyword = ref('')
const handleSearch = () => { pageData.pageNum = 1 }

const activeTypeTab = ref('')
const switchTypeTab = (val) => {
  activeTypeTab.value = val
  pageData.pageNum = 1
}

const activeSourceTab = ref('')
const switchSourceTab = (val) => {
  activeSourceTab.value = val
  pageData.pageNum = 1
}

const foundationModelIcons = new Map([
  ['dino', 'text-detection'],
  ['sam2', 'segmentation'],
  ['qwen3vl', 'multimodal'],
  ['qwen3_5', 'multimodal'],
  ['laya_v', 'multimodal']
])

const getModelType = (model) => model.modelType?.trim().toLowerCase() || ''

const getModelTypeCategory = (type) => {
  if (type.includes('classify')) return 'classify'
  if (type.includes('_det') || type === 'detector' || type === 'yolo26_person_attributes') return 'detect'
  if (type === 'keypoints' || type === 'feature' || type === 'ocr') return type
  if (foundationModelIcons.has(type)) return 'foundation'
  return ''
}

const getModelMainType = (model) => {
  const category = getModelTypeCategory(getModelType(model))
  if (category) return category

  const name = model.modelName || ''
  if (/dino|sam2|qwen/i.test(name)) return 'foundation'
  if (/yolo|det/i.test(name)) return 'detect'
  if (/classif/i.test(name)) return 'classify'
  if (/keypoint|pose/i.test(name)) return 'keypoints'
  if (/feature|embed/i.test(name)) return 'feature'
  return 'other'
}

const matchingModels = computed(() => {
  const keyword = searchKeyword.value.trim().toLowerCase()
  return allModels.value.filter(model => {
    const matchesKeyword = !keyword || [getModelDisplay(model).searchText, model.modelName, model.modelCode]
      .some(value => String(value || '').toLowerCase().includes(keyword))
    const matchesSource = !activeSourceTab.value || (model.source || 'local') === activeSourceTab.value
    return matchesKeyword && matchesSource && (!activeTypeTab.value || getModelMainType(model) === activeTypeTab.value)
  })
})
const filteredModels = computed(() => {
  if (activeTypeTab.value) return matchingModels.value
  const start = (pageData.pageNum - 1) * pageData.pageSize
  return matchingModels.value.slice(start, start + pageData.pageSize)
})

const modelTypeTabs = computed(() => {
  const counts = { detect: 0, classify: 0, keypoints: 0, feature: 0, ocr: 0, foundation: 0, other: 0 }
  for (const model of allModels.value) counts[getModelMainType(model)] += 1
  return [
    { label: t('common.all'), value: '', count: allModels.value.length },
    { label: t('glossary.modelTypeDetect'), value: 'detect', count: counts.detect },
    { label: t('glossary.modelTypeClassify'), value: 'classify', count: counts.classify },
    { label: t('glossary.modelTypeKeypoints'), value: 'keypoints', count: counts.keypoints },
    { label: t('glossary.modelTypeFeature'), value: 'feature', count: counts.feature },
    { label: t('glossary.modelTypeOcr'), value: 'ocr', count: counts.ocr },
    { label: t('glossary.modelTypeFoundation'), value: 'foundation', count: counts.foundation }
  ]
})

const modelSourceTabs = computed(() => {
  const local = allModels.value.filter(model => (model.source || 'local') !== 'cloud').length
  const cloud = allModels.value.filter(model => model.source === 'cloud').length
  return [
    { label: t('cloudModel.sourceAll'), value: '', count: allModels.value.length },
    { label: t('cloudModel.sourceLocal'), value: 'local', count: local },
    { label: t('cloudModel.sourceCloud'), value: 'cloud', count: cloud }
  ]
})

const getModelTypeLabel = (model) => getModelType(model) || getModelMainType(model)
const getModelIconType = (model) => {
  const type = getModelType(model)
  return foundationModelIcons.get(type) || getModelTypeCategory(type) || 'other'
}

// ── 模型使用状态（通过 algorithmInquire 获取算法列表中的 models 字段关联） ──
const modelUsageMap = ref({})
const loadAlgUsage = () => {
  const params = { pageNum: 1, pageSize: 999 }
  proxy.$API.algorithmInquire && proxy.$API.algorithmInquire(params).then(res => {
    const rows = res?.resData?.rows || []
    const usageMap = {}
    rows.forEach(alg => {
      const models = alg.models || []
      const isRunning = alg.runningStatus && String(alg.runningStatus) !== '0'
      models.forEach(m => {
        const code = m.modelCode || m.atomicCode
        if (!code) return
        if (!usageMap[code]) {
          usageMap[code] = { inUse: false, tasks: [] }
        }
        usageMap[code].tasks.push({
          algCode: alg.algorithmId,
          algName: alg.algorithmName,
          running: !!isRunning
        })
        if (isRunning) {
          usageMap[code].inUse = true
        }
      })
    })
    modelUsageMap.value = usageMap
  }).catch(() => {})
}
const getModelUsageTasks = (modelCode) => {
  if (!modelCode) return []
  return modelUsageMap.value[modelCode]?.tasks || []
}
const getModelAlgCount = (modelCode) => {
  if (!modelCode) return 0
  return modelUsageMap.value[modelCode]?.tasks?.length || 0
}

// ── 详情弹窗内操作 ──
const editFromDetail = () => {
  modelDetailDialogVisible.value = false
  if (detailModel.value.source === 'cloud') openCloudModelDialog(detailModel.value)
  else editClick(detailModel.value)
}
const deleteFromDetail = () => {
  modelDetailDialogVisible.value = false
  deleteClick(detailModel.value)
}

// ── 原有数据 ──
const allModels = ref([])

// ── 云端模型与 Provider ──
const cloudProviders = ref([])
const cloudProviderMetrics = ref(null)
const cloudSchedulerMetrics = ref(null)
const providerManagerVisible = ref(false)
const providerListError = ref('')
const providerFormVisible = ref(false)
const providerFormEditing = ref(false)
const providerSaving = ref(false)
const providerTesting = ref(false)
const providerTestingId = ref('')
const providerTestResult = ref(null)
const providerForm = reactive({
  id: '',
  name: '',
  base_url: '',
  endpoint: '/chat/completions',
  api_key: '',
  api_key_mask: '',
  proxy: '',
  headersText: '',
  tls_verify: true,
  timeout_ms: 60000,
  max_concurrency: 4,
  rate_limit_per_min: 0,
  enabled: true
})

const cloudModelDialogVisible = ref(false)
const cloudModelEditing = ref(false)
const cloudModelSaving = ref(false)
const cloudModelTesting = ref(false)
const cloudRemoteModels = ref([])
const cloudRemoteModelsLoading = ref(false)
const cloudModelTestResult = ref(null)
const cloudModelForm = reactive({
  atomic_code: '',
  atomic_name: '',
  model_type: 'qwen3vl',
  description: '',
  provider_ref: '',
  remote_model: '',
  vision: true,
  json_output: true,
  multi_image: true,
  max_images: 4,
  timeout_ms: 60000,
  max_tokens: 1024,
  temperature: 0.2,
  top_p: 0.8,
  enabled: true
})

const cloudStatusText = (model) => {
  const status = model?.cloudStatus || 'unchecked'
  if (status === 'available') return t('cloudModel.statusAvailable')
  if (status === 'error') return t('cloudModel.statusError')
  if (status === 'disabled') return t('cloudModel.statusDisabled')
  return t('cloudModel.statusUnchecked')
}

const providerStatusText = (provider) => {
  if (provider.last_error) return t('cloudModel.statusError')
  if (provider.status === 'available') return t('cloudModel.statusAvailable')
  return t('cloudModel.statusUnchecked')
}

const formatPercent = value => {
  const number = Number(value)
  return Number.isFinite(number) && number > 0 ? `${(number * 100).toFixed(1)}%` : '0%'
}

const parseHeaderLines = text => {
  const headers = {}
  String(text || '').split(/\r?\n/).forEach(line => {
    const trimmed = line.trim()
    if (!trimmed || trimmed.startsWith('#')) return
    const separator = trimmed.indexOf(':')
    if (separator <= 0) return
    const key = trimmed.slice(0, separator).trim()
    const value = trimmed.slice(separator + 1).trim()
    if (key && value) headers[key] = value
  })
  return headers
}

const formatHeaderLines = headers => {
  if (!headers) return ''
  if (Array.isArray(headers)) {
    return headers
      .map(item => Array.isArray(item) ? `${item[0]}: ${item[1]}` : item && typeof item === 'object' ? `${item.key || item.name}: ${item.value || ''}` : '')
      .filter(Boolean)
      .join('\n')
  }
  if (typeof headers === 'object') {
    return Object.entries(headers).map(([key, value]) => `${key}: ${value}`).join('\n')
  }
  return ''
}

const resetCloudModelForm = () => {
  cloudModelEditing.value = false
  cloudModelTestResult.value = null
  cloudRemoteModels.value = []
  Object.assign(cloudModelForm, {
    atomic_code: '',
    atomic_name: '',
    model_type: 'qwen3vl',
    description: '',
    provider_ref: cloudProviders.value[0]?.id || '',
    remote_model: '',
    vision: true,
    json_output: true,
    multi_image: true,
    max_images: 4,
    timeout_ms: 60000,
    max_tokens: 1024,
    temperature: 0.2,
    top_p: 0.8,
    enabled: true
  })
}

const loadCloudProviders = async () => {
  providerListError.value = ''
  if (!proxy.$API.cloudProviderList) return []
  try {
    const response = await proxy.$API.cloudProviderList()
    cloudProviders.value = response?.resData?.list || []
    cloudProviderMetrics.value = response?.resData?.metrics || null
    if (response?.resData?.scheduler) cloudSchedulerMetrics.value = response.resData.scheduler
  } catch (error) {
    providerListError.value = error?.resMsg?.[0]?.msgText || error?.message || t('api.networkError')
  }
  return cloudProviders.value
}

const openCloudModelDialog = async (model = null) => {
  resetCloudModelForm()
  await loadCloudProviders()
  if (model) {
    cloudModelEditing.value = true
    let full = null
    const code = model.modelCode || model.atomic_code || ''
    if (code && proxy.$API.cloudModelList) {
      try {
        const response = await proxy.$API.cloudModelList()
        full = (response?.resData?.list || []).find((item) => item.atomic_code === code) || null
      } catch (error) {
        // The paged summary remains usable when the detail request fails.
      }
    }
    Object.assign(cloudModelForm, {
      atomic_code: code,
      atomic_name: full?.atomic_name || model.modelName || model.atomic_name || '',
      model_type: full?.model_type || model.modelType || model.model_type || 'qwen3vl',
      description: full?.description ?? model.description ?? '',
      provider_ref: full?.provider_ref || model.providerId || model.provider_ref || '',
      remote_model: full?.remote_model || model.remoteModel || model.remote_model || '',
      vision: full?.capabilities?.vision !== false,
      json_output: full?.capabilities?.json !== false,
      multi_image: full?.capabilities?.multi_image !== false,
      max_images: full?.capabilities?.max_images || 4,
      timeout_ms: full?.defaults?.timeout_ms || 60000,
      max_tokens: full?.defaults?.max_tokens || 1024,
      temperature: full?.defaults?.temperature ?? 0.2,
      top_p: full?.defaults?.top_p ?? 0.8,
      enabled: full?.enabled !== false && model.enabled !== false
    })
  }
  cloudModelDialogVisible.value = true
}

const loadRemoteModels = async () => {
  if (!cloudModelForm.provider_ref) {
    proxy.$message.warning(t('cloudModel.selectProviderFirst'))
    return
  }
  cloudRemoteModelsLoading.value = true
  try {
    const response = await proxy.$API.listCloudProviderModels({ id: cloudModelForm.provider_ref })
    const result = response?.resData || {}
    cloudRemoteModels.value = result.models || []
    if (result.ok) {
      proxy.$message.success(t('cloudModel.modelsFound', { n: cloudRemoteModels.value.length }))
    } else {
      proxy.$message.error(result.error || t('cloudModel.testFailed'))
    }
  } catch (error) {
    // request interceptor shows the server message
  } finally {
    cloudRemoteModelsLoading.value = false
  }
}

const saveCloudModel = async (testAfter = false) => {
  if (!cloudModelForm.atomic_name.trim()) {
    proxy.$message.warning(t('cloudModel.nameRequired'))
    return
  }
  if (!cloudModelForm.provider_ref) {
    proxy.$message.warning(t('cloudModel.providerRequired'))
    return
  }
  if (!cloudModelForm.remote_model.trim()) {
    proxy.$message.warning(t('cloudModel.remoteModelRequired'))
    return
  }
  if (!cloudModelForm.atomic_code.trim()) {
    cloudModelForm.atomic_code = `cloud-${Date.now().toString(36)}`
  }
  cloudModelSaving.value = true
  cloudModelTestResult.value = null
  try {
    const response = await proxy.$API.saveCloudModel({
      atomic_code: cloudModelForm.atomic_code.trim(),
      atomic_name: cloudModelForm.atomic_name.trim(),
      model_type: cloudModelForm.model_type,
      description: cloudModelForm.description.trim(),
      provider_ref: cloudModelForm.provider_ref,
      remote_model: cloudModelForm.remote_model.trim(),
      capabilities: {
        vision: cloudModelForm.vision,
        text: false,
        json: cloudModelForm.json_output,
        multi_image: cloudModelForm.multi_image,
        max_images: cloudModelForm.max_images
      },
      defaults: {
        timeout_ms: cloudModelForm.timeout_ms,
        max_tokens: cloudModelForm.max_tokens,
        temperature: cloudModelForm.temperature,
        top_p: cloudModelForm.top_p
      },
      enabled: cloudModelForm.enabled
    })
    if (response?.resCode === 1) {
      cloudModelEditing.value = true
      proxy.$message.success(t('cloudModel.saveSuccess'))
      refreshModelRepository()
      if (testAfter) {
        await testCloudModel(cloudModelForm.atomic_code)
      } else {
        cloudModelDialogVisible.value = false
      }
    }
  } catch (error) {
    // request interceptor shows the server message
  } finally {
    cloudModelSaving.value = false
  }
}

const testCloudModel = async (code) => {
  if (!code) return
  cloudModelTesting.value = true
  try {
    const response = await proxy.$API.testCloudModel({ atomic_code: code })
    cloudModelTestResult.value = response?.resData || { ok: false, error: t('cloudModel.testFailed') }
    refreshModelRepository()
  } catch (error) {
    cloudModelTestResult.value = { ok: false, error: error?.message || t('cloudModel.testFailed') }
  } finally {
    cloudModelTesting.value = false
  }
}

const openProviderManager = async () => {
  if (proxy.$API.cloudProviderList) {
    await loadCloudProviders()
  }
  providerManagerVisible.value = true
}

const openProviderForm = (provider = null) => {
  providerTestResult.value = null
  providerFormEditing.value = !!provider
  Object.assign(providerForm, {
    id: provider?.id || '',
    name: provider?.name || '',
    base_url: provider?.base_url || '',
    endpoint: provider?.endpoint || '/chat/completions',
    api_key: '',
    api_key_mask: provider?.api_key_mask || '',
    proxy: provider?.proxy || '',
    headersText: formatHeaderLines(provider?.headers),
    tls_verify: provider?.tls_verify !== false,
    timeout_ms: provider?.timeout_ms || 60000,
    max_concurrency: provider?.max_concurrency || 4,
    rate_limit_per_min: provider?.rate_limit_per_min || 0,
    enabled: provider?.enabled !== false
  })
  providerFormVisible.value = true
}

const saveProvider = async () => {
  if (!providerForm.id.trim() || !providerForm.name.trim() || !providerForm.base_url.trim()) {
    proxy.$message.warning(t('cloudModel.providerFieldsRequired'))
    return
  }
  providerSaving.value = true
  try {
    const response = await proxy.$API.saveCloudProvider({
      id: providerForm.id.trim(),
      name: providerForm.name.trim(),
      base_url: providerForm.base_url.trim(),
      endpoint: providerForm.endpoint,
      proxy: providerForm.proxy.trim(),
      headers: parseHeaderLines(providerForm.headersText),
      tls_verify: providerForm.tls_verify,
      timeout_ms: providerForm.timeout_ms,
      max_concurrency: providerForm.max_concurrency,
      rate_limit_per_min: providerForm.rate_limit_per_min,
      enabled: providerForm.enabled,
      api_key: providerForm.api_key || ''
    })
    if (response?.resCode === 1) {
      proxy.$message.success(t('cloudModel.saveSuccess'))
      providerFormVisible.value = false
      await loadCloudProviders()
    }
  } catch (error) {
    // request interceptor shows the server message
  } finally {
    providerSaving.value = false
  }
}

const testProviderForm = async () => {
  providerTesting.value = true
  providerTestResult.value = null
  try {
    const response = await proxy.$API.testCloudProviderConfig({
      ...providerForm,
      headers: parseHeaderLines(providerForm.headersText),
      proxy: providerForm.proxy.trim()
    })
    providerTestResult.value = response?.resData || { ok: false, error: t('cloudModel.testFailed') }
  } catch (error) {
    providerTestResult.value = { ok: false, error: error?.message || t('cloudModel.testFailed') }
  } finally {
    providerTesting.value = false
  }
}

const testProvider = async (provider) => {
  providerTestingId.value = provider.id
  try {
    const response = await proxy.$API.testCloudProvider({ id: provider.id })
    const result = response?.resData || {}
    if (result.ok) proxy.$message.success(t('cloudModel.testSuccess'))
    else proxy.$message.error(result.error || t('cloudModel.testFailed'))
    await loadCloudProviders()
  } catch (error) {
    // request interceptor shows the server message
  } finally {
    providerTestingId.value = ''
  }
}

const removeProvider = async (provider) => {
  try {
    await ElMessageBox.confirm(t('cloudModel.deleteProviderConfirm', { name: provider.name }), t('common.notice'), {
      type: 'warning'
    })
    const response = await proxy.$API.deleteCloudProvider({ id: provider.id })
    if (response?.resCode === 1) {
      proxy.$message.success(t('validate.deleteSucceeded'))
      await loadCloudProviders()
    }
  } catch (error) {
    if (error !== 'cancel') {
      // request interceptor shows the server message
    }
  }
}

const pageData = reactive({
  pageNum: 1,
  pageSize: 12
})

const uploadAlgorithmicVisible = ref(false)
const modelDetailDialogVisible = ref(false)
const detailModel = ref({})
const detailModelDisplay = computed(() => getModelDisplay(detailModel.value))
const modelLabelData = ref([])
const isX86 = ref(false)
const isRknn = ref(false)
const isRkllm = ref(false)
const modelFileAccept = computed(() =>
  isRknn.value
    ? '.rknn'
    : (isX86.value ? '.onnx' : '.bmodel,.nn')
)
const modelFileExtensions = computed(() => modelFileAccept.value.split(','))
const modelFileExtension = computed(() => modelFileExtensions.value[0])
const isModelFile = (name) =>
  modelFileExtensions.value.some((ext) => name.toLowerCase().endsWith(ext))
const addModelPrimaryFileExtension = computed(() =>
  isRkllm.value && addModelForm.modelType === 'qwen3_5'
    ? '.rkllm'
    : modelFileAccept.value
)
const importedModelFileName = computed(() =>
  isRknn.value ? 'model.rknn' : (isX86.value ? 'model.onnx' : 'model.nn')
)
const addModelDialogTitle = computed(() => addModelMode.value === 'edit' ? t('action.editModel') : t('action.addModel'))
const addModelMode = ref('add')

const addModelFormRef = ref(null)
const editModelFormRef = ref(null)
const uploadModelFileRef = ref(null)
const uploadEncoderFileRef = ref(null)
const uploadDecoderFileRef = ref(null)
const uploadVocabFileRef = ref(null)
const uploadCharacterTableFileRef = ref(null)
const uploadTokenizerFileRef = ref(null)
const uploadVisionFileRef = ref(null)

const addModelForm = reactive({
  modelMainType: '',
  modelName: '',
  modelType: '',
  description: '',
  modelFile: '',
  modelFileList: [],
  encoderFile: '',
  encoderFileList: [],
  decoderFile: '',
  decoderFileList: [],
  vocabFile: '',
  vocabFileList: [],
  characterTableFile: '',
  characterTableFileList: [],
  tokenizerFile: '',
  tokenizerFileList: [],
  visionFile: '',
  visionFileList: [],
  normalizationMode: '0-1',
  colorChannel: 'rgb'
})

const modelTypeGroups = computed(() => {
  const groups = [
  {
    label: t('glossary.detectAlg'),
    value: 'detect',
    children: [
      { label: 'yolov5_det（原始特征图输出）', value: 'yolov5_det' },
      { label: 'yolov8_det（原始 [1,4+类别数,N]）', value: 'yolov8_det' },
      { label: 'yolov9_det（原始 [1,4+类别数,N]）', value: 'yolov9_det' },
      { label: 'yolov11_det（原始 [1,4+类别数,N]）', value: 'yolov11_det' },
      { label: 'yolov12_det（原始 [1,4+类别数,N]）', value: 'yolov12_det' },
      { label: 'yolo26_det（端到端 [1,N,6]）', value: 'yolo26_det' },
      { label: 'yolo26_obb_det（旋转框 [1,N,7]）', value: 'yolo26_obb_det' },
      { label: 'dfine_det（3 个输出）', value: 'dfine_det' }
    ]
  },
  {
    label: t('glossary.classifyAlg'),
    value: 'classify',
    children: [{ label: 'classify（[1,类别数]）', value: 'classify' }]
  },
  {
    label: t('glossary.keypointsAlg'),
    value: 'keypoints',
    children: [{ label: 'keypoints（[1,2×点数]，车牌为 8）', value: 'keypoints' }]
  },
  {
    label: t('glossary.featureAlg'),
    value: 'feature',
    children: [{ label: 'feature', value: 'feature' }]
  },
  {
    label: t('glossary.ocrAlg'),
    value: 'ocr',
    children: [{ label: 'ocr（[1,T,字符数]，需字符表）', value: 'ocr' }]
  },
  {
    label: t('glossary.foundationAlg'),
    value: 'foundation',
    children: [
      { label: 'dino', value: 'dino' },
      { label: 'sam2', value: 'sam2' },
      { label: 'qwen3vl', value: 'qwen3vl' },
      { label: 'qwen3_5', value: 'qwen3_5' }
    ]
  }
  ]
  if (!isRknn.value) return groups
  const supported = new Set(['yolov8_det', 'classify'])
  if (isRkllm.value) supported.add('qwen3_5')
  return groups
    .map(group => ({ ...group, children: group.children.filter(item => supported.has(item.value)) }))
    .filter(group => group.children.length > 0)
})

const currentSubModelTypes = computed(() => {
  return (
    modelTypeGroups.value.find(
      (item) => item.value === addModelForm.modelMainType
    )?.children || []
  )
})

const showPreprocessOptions = computed(() => {
  return !!addModelForm.modelMainType && addModelForm.modelMainType !== 'foundation'
})

const addModelRules = {
  modelName: [
    { required: true, message: t('validate.enterModelName'), trigger: 'blur' },
    {
      validator: function (rule, value, callback) {
        if (!value) {
          callback()
          return
        }
        if (/_/.test(value)) {
          callback(new Error(t('validate.nameNoUnderscore')))
          return
        }
        callback()
      },
      trigger: 'change'
    }
  ],
  modelType: [{ required: true, message: t('validate.selectModelType'), trigger: 'blur' }],
  modelFile: [
    {
      validator: (rule, value, callback) => {
        if (addModelForm.modelType === 'sam2') {
          callback()
          return
        }
        if (
          !addModelForm.modelFileList ||
          addModelForm.modelFileList.length === 0
        ) {
          callback(new Error(t('validate.uploadModelFile')))
        } else {
          callback()
        }
      },
      trigger: 'change'
    }
  ],
  encoderFile: [
    {
      validator: (rule, value, callback) => {
        if (addModelForm.modelType !== 'sam2') {
          callback()
          return
        }
        if (
          !addModelForm.encoderFileList ||
          addModelForm.encoderFileList.length === 0
        ) {
          callback(new Error(t('validate.uploadEncoderFile')))
        } else {
          callback()
        }
      },
      trigger: 'change'
    }
  ],
  decoderFile: [
    {
      validator: (rule, value, callback) => {
        if (addModelForm.modelType !== 'sam2') {
          callback()
          return
        }
        if (
          !addModelForm.decoderFileList ||
          addModelForm.decoderFileList.length === 0
        ) {
          callback(new Error(t('validate.uploadDecoderFile')))
        } else {
          callback()
        }
      },
      trigger: 'change'
    }
  ],
  vocabFile: [
    {
      validator: (rule, value, callback) => {
        if (addModelForm.modelType !== 'dino') {
          callback()
          return
        }
        if (
          !addModelForm.vocabFileList ||
          addModelForm.vocabFileList.length === 0
        ) {
          callback(new Error(t('validate.uploadVocabFile')))
        } else {
          callback()
        }
      },
      trigger: 'change'
    }
  ],
  characterTableFile: [
    {
      validator: (rule, value, callback) => {
        if (addModelForm.modelType !== 'ocr') {
          callback()
          return
        }
        if (!addModelForm.characterTableFileList || addModelForm.characterTableFileList.length === 0) {
          callback(new Error(t('validate.uploadCharacterTableFile')))
        } else {
          callback()
        }
      },
      trigger: 'change'
    }
  ],
  tokenizerFile: [
    {
      validator: (rule, value, callback) => {
        if (addModelForm.modelType !== 'qwen3vl' && addModelForm.modelType !== 'qwen3_5') {
          callback()
          return
        }
        if (
          !addModelForm.tokenizerFileList ||
          addModelForm.tokenizerFileList.length === 0
        ) {
          callback(new Error(t('validate.uploadTokenizerFile')))
        } else {
          callback()
        }
      },
      trigger: 'change'
    }
  ],
  visionFile: [
    {
      validator: (rule, value, callback) => {
        if (!isRkllm.value || addModelForm.modelType !== 'qwen3_5') {
          callback()
          return
        }
        if (!addModelForm.visionFileList || addModelForm.visionFileList.length === 0) {
          callback(new Error('RKNN Qwen3.5 需要上传 vision.rknn'))
        } else {
          callback()
        }
      },
      trigger: 'change'
    }
  ]
}

const addModelLoading = ref(false)

const editModelDialogVisible = ref(false)
const editModelDialogTitle = computed(() => t('action.editModel'))
const editModelForm = reactive({
  modelCode: '',
  modelName: '',
  description: ''
})
const editModelRules = {
  modelName: [{ required: true, message: t('validate.enterModelName'), trigger: 'blur' }]
}
const editModelLoading = ref(false)

const deleteModelDialogVisible = ref(false)
const deleteModelInfo = reactive({})
const deleteModelLoading = ref(false)

const importModelDialogVisible = ref(false)
const importModelFileName = ref('')
const importModelFile = ref(null)
const importModelLoading = ref(false)
const importModelUploadRef = ref(null)

let repositoryRequest = 0
const init = async () => {
  const request = ++repositoryRequest
  const models = []
  let pageNum = 1
  let total = 0
  try {
    do {
      const res = await proxy.$API.getAtomicModelPage({ pageNum, pageSize: 100, modelName: '', modelCode: '', gpuCode: '' })
      if (request !== repositoryRequest) return
      const rows = res.resData?.rows || []
      models.push(...rows)
      total = Number(res.resData?.total) || 0
      if (!rows.length) break
      pageNum += 1
    } while (models.length < total)
    allModels.value = models
    pageData.pageNum = Math.min(pageData.pageNum, Math.max(1, Math.ceil(matchingModels.value.length / pageData.pageSize)))
  } catch {
    // The request interceptor displays server and network errors.
  }
}
onUnmounted(() => { repositoryRequest += 1 })

const refreshModelRepository = () => {
  init()
  loadAlgUsage()
}

const searchList = () => {
  pageData.pageNum = 1
  refreshModelRepository()
}

const detailClick = (obj) => {
  detailModel.value = obj
  modelLabelData.value = obj.label ? JSON.parse(obj.label) : []
  modelDetailDialogVisible.value = true
}

const editConfigClick = (row) => {
  if (row.source === 'cloud') {
    openCloudModelDialog(row)
    return
  }
  router.push({
    path: '/gam/modelConfig',
    query: {
      modelCode: row.modelCode,
      modelName: row.modelName
    }
  })
}

const handleModelMainTypeChange = () => {
  addModelForm.modelType = ''
  handleModelTypeChange()
  nextTick(() => {
    addModelFormRef.value && addModelFormRef.value.clearValidate()
  })
}

const editClick = (obj) => {
  editModelDialogVisible.value = true
  editModelForm.modelCode = obj.modelCode
  editModelForm.modelName = obj.modelName || ''
  editModelForm.description = obj.description || ''
  nextTick(() => {
    editModelFormRef.value && editModelFormRef.value.clearValidate()
  })
}

const sureEditModel = () => {
  editModelFormRef.value.validate((valid) => {
    if (!valid) return
    editModelLoading.value = true
    const updateParams = {
      modelCode: editModelForm.modelCode,
      modelName: editModelForm.modelName,
      description: editModelForm.description || ''
    }
    proxy.$API
      .updateAtomicModel(updateParams)
      .then((res) => {
        if (res.resCode === 1) {
          proxy.$message.success(t('validate.editSucceeded'))
          editModelDialogVisible.value = false
          refreshModelRepository()
        } else {
          const msg =
            res.resMsg && res.resMsg[0] ? res.resMsg[0].msgText : t('validate.editFailed')
          proxy.$message.error(msg)
        }
        editModelLoading.value = false
      })
      .catch((err) => {
        editModelLoading.value = false
      })
  })
}

const deleteClick = (obj) => {
  deleteModelInfo.modelCode = obj.modelCode
  deleteModelInfo.modelName = obj.modelName
  deleteModelInfo.source = obj.source
  deleteModelDialogVisible.value = true
}

const sureDeleteModel = () => {
  deleteModelLoading.value = true
  if (deleteModelInfo.source === 'cloud') {
    proxy.$API.deleteCloudModel({ atomic_code: deleteModelInfo.modelCode })
      .then((res) => {
        if (res?.resCode === 1) {
          proxy.$message.success(t('validate.deleteSucceeded'))
          deleteModelDialogVisible.value = false
          pageData.pageNum = 1
          refreshModelRepository()
        }
      })
      .catch(() => {})
      .finally(() => { deleteModelLoading.value = false })
    return
  }
  const deleteParams = {
    modelCode: deleteModelInfo.modelCode
  }
  proxy.$API
    .deleteAtomicModel(deleteParams)
    .then((res) => {
      if (res.resCode === 1) {
        proxy.$message.success(t('validate.deleteSucceeded'))
        deleteModelDialogVisible.value = false
        pageData.pageNum = 1
        refreshModelRepository()
      } else {
        const msg =
          res.resMsg && res.resMsg[0] ? res.resMsg[0].msgText : t('validate.deleteFailed')
        proxy.$message.error(msg)
      }
      deleteModelLoading.value = false
    })
    .catch((err) => {
      deleteModelLoading.value = false
    })
}

const handleCurrentChange = (page) => {
  pageData.pageNum = page
}
const handleSizeChange = (pageSize) => {
  pageData.pageSize = pageSize
  pageData.pageNum = 1
}

const addClick = () => {
  addModelMode.value = 'add'
  uploadAlgorithmicVisible.value = true
  addModelForm.modelCode = ''
  addModelForm.modelName = ''
  addModelForm.modelType = ''
  addModelForm.description = ''
  addModelForm.modelFile = ''
  addModelForm.modelFileList = []
  nextTick(() => {
    addModelFormRef.value && addModelFormRef.value.clearValidate()
    uploadModelFileRef.value && uploadModelFileRef.value.clearFiles()
  })
}

const importModelClick = () => {
  importModelFileName.value = ''
  importModelFile.value = null
  importModelDialogVisible.value = true
}

const handleImportFileChange = (file) => {
  const rawFile = file.raw || file
  const name = rawFile.name || ''
  if (!name.match(/\.(tar\.gz|tgz|zip)$/i)) {
    proxy.$message.warning(t('validate.selectTarGzOrZip'))
    return
  }
  if (!Number.isSafeInteger(rawFile.size) || rawFile.size <= 0) {
    proxy.$message.warning(t('api.error.UpLoadDataEmpty'))
    return
  }
  importModelFileName.value = name
  importModelFile.value = rawFile
}

const importModelDialogClosed = () => {
  importModelFileName.value = ''
  importModelFile.value = null
}

const sureImportModel = async () => {
  if (!importModelFile.value) {
    proxy.$message.warning(t('validate.selectFile'))
    return
  }
  let stagedUpload
  let consumerSucceeded = false
  try {
    importModelLoading.value = true
    stagedUpload = await uploadSingleFile(
      importModelFile.value,
      UploadPurpose.MODEL_ARCHIVE
    )
    const res = await proxy.$API.importModel({ uploadId: stagedUpload.uploadId })
    if (res && res.resCode === 1) {
      consumerSucceeded = true
      proxy.$message.success(t('validate.importSucceeded'))
      importModelDialogVisible.value = false
      searchList()
      // 延迟二次刷新，等待后端完成文件处理
      setTimeout(() => { searchList() }, 1500)
    } else {
      const msg = (res?.resMsg && res.resMsg[0]?.msgText) || t('validate.importFailed')
      proxy.$message.error(msg)
    }
  } catch (err) {
    // axios interceptor already shows error toast for resCode!=1 responses,
    // only show additional message for network/upload errors
    if (err && !err.resCode && err.resCode !== 0) {
      proxy.$message.error(t('validate.importFailed') + localeColon + (err.message || t('validate.networkError')))
    }
  } finally {
    if (stagedUpload && !consumerSucceeded) {
      await cancelStagedUploads([stagedUpload])
    }
    importModelLoading.value = false
  }
}

const uploadAlgorithmicClosed = () => {
  addModelForm.modelFileList = []
  addModelForm.modelFile = ''
  addModelForm.encoderFileList = []
  addModelForm.encoderFile = ''
  addModelForm.decoderFileList = []
  addModelForm.decoderFile = ''
  addModelForm.vocabFileList = []
  addModelForm.vocabFile = ''
  addModelForm.characterTableFileList = []
  addModelForm.characterTableFile = ''
  addModelForm.tokenizerFileList = []
  addModelForm.tokenizerFile = ''
  addModelForm.visionFileList = []
  addModelForm.visionFile = ''
  addModelForm.normalizationMode = '0-1'
  addModelForm.colorChannel = 'rgb'
  addModelFormRef.value && addModelFormRef.value.resetFields()
  uploadCharacterTableFileRef.value && uploadCharacterTableFileRef.value.clearFiles()
  uploadVisionFileRef.value && uploadVisionFileRef.value.clearFiles()
}

const handleModelTypeChange = () => {
  addModelForm.modelFileList = []
  addModelForm.modelFile = ''
  addModelForm.encoderFileList = []
  addModelForm.encoderFile = ''
  addModelForm.decoderFileList = []
  addModelForm.decoderFile = ''
  addModelForm.vocabFileList = []
  addModelForm.vocabFile = ''
  addModelForm.characterTableFileList = []
  addModelForm.characterTableFile = ''
  addModelForm.tokenizerFileList = []
  addModelForm.tokenizerFile = ''
  addModelForm.visionFileList = []
  addModelForm.visionFile = ''
  addModelForm.normalizationMode = '0-1'
  addModelForm.colorChannel = 'rgb'
  nextTick(() => {
    uploadModelFileRef.value && uploadModelFileRef.value.clearFiles()
    uploadEncoderFileRef.value && uploadEncoderFileRef.value.clearFiles()
    uploadDecoderFileRef.value && uploadDecoderFileRef.value.clearFiles()
    uploadVocabFileRef.value && uploadVocabFileRef.value.clearFiles()
    uploadCharacterTableFileRef.value && uploadCharacterTableFileRef.value.clearFiles()
    uploadTokenizerFileRef.value && uploadTokenizerFileRef.value.clearFiles()
    uploadVisionFileRef.value && uploadVisionFileRef.value.clearFiles()
  })
}

const handleModelFileChange = (file, fileList) => {
  addModelForm.modelFileList =
    fileList.length > 0 ? [fileList[fileList.length - 1]] : []
  addModelForm.modelFile =
    addModelForm.modelFileList.length > 0 ? 'file_selected' : ''
}
const handleModelFileRemove = (file, fileList) => {
  addModelForm.modelFileList = fileList || []
  addModelForm.modelFile =
    fileList && fileList.length > 0 ? 'file_selected' : ''
  addModelFormRef.value && addModelFormRef.value.validateField('modelFile')
}
const handleEncoderFileChange = (file, fileList) => {
  addModelForm.encoderFileList =
    fileList.length > 0 ? [fileList[fileList.length - 1]] : []
  addModelForm.encoderFile =
    addModelForm.encoderFileList.length > 0 ? 'file_selected' : ''
}
const handleEncoderFileRemove = (file, fileList) => {
  addModelForm.encoderFileList = fileList || []
  addModelForm.encoderFile =
    fileList && fileList.length > 0 ? 'file_selected' : ''
  addModelFormRef.value && addModelFormRef.value.validateField('encoderFile')
}
const handleDecoderFileChange = (file, fileList) => {
  addModelForm.decoderFileList =
    fileList.length > 0 ? [fileList[fileList.length - 1]] : []
  addModelForm.decoderFile =
    addModelForm.decoderFileList.length > 0 ? 'file_selected' : ''
}
const handleDecoderFileRemove = (file, fileList) => {
  addModelForm.decoderFileList = fileList || []
  addModelForm.decoderFile =
    fileList && fileList.length > 0 ? 'file_selected' : ''
  addModelFormRef.value && addModelFormRef.value.validateField('decoderFile')
}
const handleVocabFileChange = (file, fileList) => {
  addModelForm.vocabFileList =
    fileList.length > 0 ? [fileList[fileList.length - 1]] : []
  addModelForm.vocabFile =
    addModelForm.vocabFileList.length > 0 ? 'file_selected' : ''
  addModelFormRef.value && addModelFormRef.value.validateField('vocabFile')
}
const handleVocabFileRemove = (file, fileList) => {
  addModelForm.vocabFileList = fileList || []
  addModelForm.vocabFile =
    fileList && fileList.length > 0 ? 'file_selected' : ''
  addModelFormRef.value && addModelFormRef.value.validateField('vocabFile')
}
const handleCharacterTableFileChange = (file, fileList) => {
  addModelForm.characterTableFileList =
    fileList.length > 0 ? [fileList[fileList.length - 1]] : []
  addModelForm.characterTableFile =
    addModelForm.characterTableFileList.length > 0 ? 'file_selected' : ''
  addModelFormRef.value && addModelFormRef.value.validateField('characterTableFile')
}
const handleCharacterTableFileRemove = (file, fileList) => {
  addModelForm.characterTableFileList = fileList || []
  addModelForm.characterTableFile =
    fileList && fileList.length > 0 ? 'file_selected' : ''
  addModelFormRef.value && addModelFormRef.value.validateField('characterTableFile')
}
const handleTokenizerFileChange = (file, fileList) => {
  addModelForm.tokenizerFileList =
    fileList.length > 0 ? [fileList[fileList.length - 1]] : []
  addModelForm.tokenizerFile =
    addModelForm.tokenizerFileList.length > 0 ? 'file_selected' : ''
  addModelFormRef.value && addModelFormRef.value.validateField('tokenizerFile')
}
const handleTokenizerFileRemove = (file, fileList) => {
  addModelForm.tokenizerFileList = fileList || []
  addModelForm.tokenizerFile =
    fileList && fileList.length > 0 ? 'file_selected' : ''
  addModelFormRef.value && addModelFormRef.value.validateField('tokenizerFile')
}
const handleVisionFileChange = (file, fileList) => {
  addModelForm.visionFileList =
    fileList.length > 0 ? [fileList[fileList.length - 1]] : []
  addModelForm.visionFile =
    addModelForm.visionFileList.length > 0 ? 'file_selected' : ''
  addModelFormRef.value && addModelFormRef.value.validateField('visionFile')
}
const handleVisionFileRemove = (file, fileList) => {
  addModelForm.visionFileList = fileList || []
  addModelForm.visionFile =
    fileList && fileList.length > 0 ? 'file_selected' : ''
  addModelFormRef.value && addModelFormRef.value.validateField('visionFile')
}

const uploadSingleFile = async (file, purpose = UploadPurpose.MODEL_COMPONENT) => {
  const result = await uploadFileInChunks(file, {
    purpose,
    uploadChunk: formData => proxy.$API.uploadAtomicModelTemp(formData),
    cancelUpload: data => proxy.$API.cancelAtomicModelUpload(data),
    getCapabilities: () => proxy.$API.getUploadCapabilities()
  })
  if (!result.uploadId) {
    throw new Error(t('validate.missingUploadId'))
  }
  return result
}

const assertModelComponentFileSize = (file) => {
  const size = Number(file?.size)
  if (!Number.isSafeInteger(size) || size <= 0) {
    throw new RangeError(t('api.error.UpLoadDataEmpty'))
  }
}

const cancelStagedUploads = async (uploads) => {
  await Promise.all(
    uploads
      .filter(upload => upload?.uploadId)
      .map(upload =>
        proxy.$API
          .cancelAtomicModelUpload({ uploadId: upload.uploadId })
          .catch(() => undefined)
      )
  )
}

const sureAddModel = async () => {
  const stagedUploads = []
  let consumerSucceeded = false
  const stageForAdd = async (file) => {
    assertModelComponentFileSize(file)
    const upload = await uploadSingleFile(file)
    stagedUploads.push(upload)
    return upload.uploadId
  }
  try {
    const valid = await new Promise((resolve) => {
      addModelFormRef.value.validate((isValid) => {
        resolve(isValid)
      })
    })
    if (!valid) return
    const isSam2 = addModelForm.modelType === 'sam2'
    if (isSam2) {
      if (
        !addModelForm.encoderFileList ||
        addModelForm.encoderFileList.length === 0
      ) {
        proxy.$message.warning(t('validate.uploadEncoderFile'))
        return
      }
      if (
        !addModelForm.decoderFileList ||
        addModelForm.decoderFileList.length === 0
      ) {
        proxy.$message.warning(t('validate.uploadDecoderFile'))
        return
      }
      const encoderFile =
        addModelForm.encoderFileList[0].raw || addModelForm.encoderFileList[0]
      const decoderFile =
        addModelForm.decoderFileList[0].raw || addModelForm.decoderFileList[0]
      if (!isModelFile(encoderFile.name)) {
        proxy.$message.warning(t('validate.encoderFormatError', { ext: modelFileExtension.value }))
        return
      }
      if (!isModelFile(decoderFile.name)) {
        proxy.$message.warning(t('validate.decoderFormatError', { ext: modelFileExtension.value }))
        return
      }
    } else if (isRkllm.value && addModelForm.modelType === 'qwen3_5') {
      if (
        !addModelForm.modelFileList ||
        addModelForm.modelFileList.length === 0
      ) {
        proxy.$message.warning(t('validate.uploadModelFile'))
        return
      }
      if (
        !addModelForm.visionFileList ||
        addModelForm.visionFileList.length === 0
      ) {
        proxy.$message.warning('RKNN Qwen3.5 需要上传 vision.rknn')
        return
      }
      const languageFile =
        addModelForm.modelFileList[0].raw || addModelForm.modelFileList[0]
      const visionFile =
        addModelForm.visionFileList[0].raw || addModelForm.visionFileList[0]
      if (!languageFile.name || !languageFile.name.toLowerCase().endsWith('.rkllm')) {
        proxy.$message.warning(t('validate.uploadFormatError', { ext: '.rkllm' }))
        return
      }
      if (!visionFile.name || !visionFile.name.toLowerCase().endsWith('.rknn')) {
        proxy.$message.warning(t('validate.uploadFormatError', { ext: '.rknn' }))
        return
      }
    } else if (isRkllm.value && addModelForm.modelType === 'qwen3_5') {
      const languageFile =
        addModelForm.modelFileList[0].raw || addModelForm.modelFileList[0]
      const visionFile =
        addModelForm.visionFileList[0].raw || addModelForm.visionFileList[0]
      const languageUploadId = await stageForAdd(languageFile)
      const visionUploadId = await stageForAdd(visionFile)
      addModelParams.bmodelFiles = [
        { role: 'language', uploadId: languageUploadId },
        { role: 'vision', uploadId: visionUploadId }
      ]
    } else {
      if (
        !addModelForm.modelFileList ||
        addModelForm.modelFileList.length === 0
      ) {
        proxy.$message.warning(t('validate.uploadModelFile'))
        return
      }
      const file =
        addModelForm.modelFileList[0].raw || addModelForm.modelFileList[0]
      if (!isModelFile(file.name)) {
        proxy.$message.warning(t('validate.uploadFormatError', { ext: modelFileExtension.value }))
        return
      }
    }
    addModelLoading.value = true
    const addModelParams = {
      modelCode: String(addModelForm.modelCode).trim(),
      modelName: (addModelForm.modelName || '').trim(),
      modelType: (addModelForm.modelType || '').trim(),
      description: (addModelForm.description || '').trim()
    }
    if (showPreprocessOptions.value) {
      addModelParams.normalizationMode = addModelForm.normalizationMode || '0-1'
      addModelParams.colorChannel = addModelForm.colorChannel || 'rgb'
    }
    if (isSam2) {
      const encoderFile =
        addModelForm.encoderFileList[0].raw || addModelForm.encoderFileList[0]
      const decoderFile =
        addModelForm.decoderFileList[0].raw || addModelForm.decoderFileList[0]
      const encoderUploadId = await stageForAdd(encoderFile)
      const decoderUploadId = await stageForAdd(decoderFile)
      addModelParams.bmodelFiles = [
        { role: 'encoder', uploadId: encoderUploadId },
        { role: 'decoder', uploadId: decoderUploadId }
      ]
    } else {
      const file =
        addModelForm.modelFileList[0].raw || addModelForm.modelFileList[0]
      const uploadId = await stageForAdd(file)
      addModelParams.bmodelFiles = [{ role: 'main', uploadId }]
    }
    if (addModelForm.modelType === 'dino') {
      if (
        !addModelForm.vocabFileList ||
        addModelForm.vocabFileList.length === 0
      ) {
        proxy.$message.warning(t('validate.dinoRequiresVocab'))
        addModelLoading.value = false
        return
      }
      const vocabFile =
        addModelForm.vocabFileList[0].raw || addModelForm.vocabFileList[0]
      if (!vocabFile.name || !vocabFile.name.toLowerCase().endsWith('.txt')) {
        proxy.$message.warning(t('validate.vocabFormatError'))
        addModelLoading.value = false
        return
      }
      addModelParams.vocabUploadId = await stageForAdd(vocabFile)
    }
    if (addModelForm.modelType === 'ocr') {
      if (!addModelForm.characterTableFileList || addModelForm.characterTableFileList.length === 0) {
        proxy.$message.warning(t('validate.ocrRequiresCharacterTable'))
        addModelLoading.value = false
        return
      }
      const characterTableFile =
        addModelForm.characterTableFileList[0].raw || addModelForm.characterTableFileList[0]
      if (!characterTableFile.name || !characterTableFile.name.toLowerCase().endsWith('.txt')) {
        proxy.$message.warning(t('validate.characterTableFormatError'))
        addModelLoading.value = false
        return
      }
      addModelParams.characterTableUploadId = await stageForAdd(characterTableFile)
      if (!addModelParams.characterTableUploadId) {
        proxy.$message.error(t('validate.characterTableUploadFailed'))
        addModelLoading.value = false
        return
      }
    }
    if (addModelForm.modelType === 'qwen3vl' || addModelForm.modelType === 'qwen3_5') {
      if (
        !addModelForm.tokenizerFileList ||
        addModelForm.tokenizerFileList.length === 0
      ) {
        proxy.$message.warning(t('validate.modelRequiresTokenizer'))
        addModelLoading.value = false
        return
      }
      const tokenizerFile =
        addModelForm.tokenizerFileList[0].raw ||
        addModelForm.tokenizerFileList[0]
      if (
        !tokenizerFile.name ||
        !tokenizerFile.name.toLowerCase().endsWith('.json')
      ) {
        proxy.$message.warning(t('validate.tokenizerFormatError'))
        addModelLoading.value = false
        return
      }
      addModelParams.tokenizerUploadId = await stageForAdd(tokenizerFile)
      if (!addModelParams.tokenizerUploadId) {
        proxy.$message.error(t('validate.tokenizerUploadFailed'))
        addModelLoading.value = false
        return
      }
    }
    const res = await proxy.$API.addAtomicModel(addModelParams)
    if (!res) {
      proxy.$message.error(t('validate.addNoResponse'))
      addModelLoading.value = false
      return
    }
    const d = res
    if (d.resCode === 1) {
      consumerSucceeded = true
      proxy.$message.success(t('common.addSucceeded'))
      uploadAlgorithmicVisible.value = false
      pageData.pageNum = 1
      refreshModelRepository()
      // 延迟二次刷新，等待后端完成文件处理
      setTimeout(() => { refreshModelRepository() }, 1500)
    } else {
      const msg = (d.resMsg && d.resMsg[0] && d.resMsg[0].msgText) || t('common.addFailed')
      proxy.$message.error(msg)
    }
  } catch (err) {
    if (err instanceof RangeError) {
      proxy.$message.error(err.message || t('validate.uploadFailed'))
    }
    // The request interceptor owns server and network error messages.
  } finally {
    if (!consumerSucceeded) {
      await cancelStagedUploads(stagedUploads)
    }
    addModelLoading.value = false
  }
}

onMounted(() => {
  // Detect if platform is X86
  if (proxy.$API.queryDeviceInfo) {
    proxy.$API.queryDeviceInfo().then(res => {
      const devInfoList = res?.resData?.devInfoList || []
      const deviceTypeItem = devInfoList.find(item => item.key === 'deviceType')
      const acceleratorBackendItem = devInfoList.find(item => item.key === 'acceleratorBackend')
      const rkllmAvailableItem = devInfoList.find(item => item.key === 'rkllmAvailable')
      const acceleratorBackend = acceleratorBackendItem?.value?.toLowerCase() || ''
      const deviceType = deviceTypeItem?.value?.toLowerCase() || ''
      isX86.value = acceleratorBackend === 'onnx_runtime' || deviceType.includes('x86')
      // Prefer the backend capability reported by new engines. Device-name
      // fallbacks keep compatibility with older releases without adding a
      // list of Rockchip chip names to the frontend.
      isRknn.value = acceleratorBackend === 'rknn' ||
        deviceType.includes('rk3576') || deviceType.includes('rockchip')
      isRkllm.value = rkllmAvailableItem?.value?.toLowerCase() === 'true'
    }).catch(() => {})
  }
  refreshModelRepository()
  if (route.query.cloud === 'provider') {
    nextTick(() => openProviderManager())
  } else if (route.query.cloud === 'model') {
    nextTick(() => openCloudModelDialog())
  }
})


</script>

<style lang="scss" scoped>
.model-repo-page {
  padding: 0 0 24px;
  min-height: 100%;
}

.model-repo-page.ui-admin-page {
  .repo-page-heading {
    display: flex;
    align-items: center;
    justify-content: space-between;
    flex-wrap: wrap;
    gap: 16px;
    margin-bottom: 20px;

    h1 { margin: 0; font-size: 24px; line-height: 32px; font-weight: 650; letter-spacing: -0.4px; }
    p { margin: 4px 0 0; color: var(--text-secondary); font-size: 13px; }
  }

  .header-actions { display: flex; flex-wrap: wrap; gap: 8px; }
  .header-actions .el-button + .el-button { margin-left: 0; }
  .repo-toolbar {
    display: flex;
    flex-wrap: wrap;
    align-items: flex-end;
    gap: 12px 24px;
    margin-bottom: 16px;
  }
  .search-box { width: 280px; max-width: 100%; flex-shrink: 0; }
  .type-tabs {
    display: flex;
    flex: 1 1 560px;
    flex-wrap: wrap;
    align-items: center;
    gap: 0 8px;
    border-bottom: 1px solid var(--border-color);
  }
  .type-tab {
    min-height: 38px;
    padding: 7px 11px;
    margin-bottom: -1px;
    border: 0;
    border-bottom: 2px solid transparent;
    border-radius: 0;
    background: transparent;
    color: var(--text-secondary);
    font: inherit;
    font-size: 13px;
    white-space: nowrap;
    cursor: pointer;
    transition: color 0.15s, border-color 0.15s;

    &:hover { color: var(--text-primary); background: var(--bg-hover); }
    &:focus-visible { outline: 2px solid var(--focus-ring, var(--primary-color)); outline-offset: 2px; }
    &.active { color: var(--primary-color); background: transparent; border-bottom-color: var(--primary-color); font-weight: 600; }
  }
  .tab-count { margin-left: 5px; color: inherit; background: transparent; font-size: 12px; font-weight: 400; }
  .source-tabs {
    display: flex;
    flex-wrap: wrap;
    gap: 6px;
    margin: -4px 0 16px;
  }
  .source-tab {
    display: inline-flex;
    align-items: center;
    min-height: 30px;
    padding: 4px 11px;
    border: 1px solid var(--border-color);
    border-radius: 15px;
    background: var(--bg-panel);
    color: var(--text-secondary);
    font: inherit;
    font-size: 12px;
    cursor: pointer;
    &:hover { border-color: var(--border-hover); color: var(--text-primary); }
    &:focus-visible { outline: 2px solid var(--focus-ring, var(--primary-color)); outline-offset: 2px; }
    &.active { border-color: var(--primary-color); background: var(--primary-color); color: #fff; }
    &.active .tab-count { color: #fff; }
  }

  .model-grid {
    display: grid;
    grid-template-columns: repeat(3, minmax(0, 1fr));
    gap: 14px;
    padding: 0;
  }
  .model-card {
    display: flex;
    flex-direction: column;
    min-width: 0;
    padding: 14px 16px 8px;
    background: var(--bg-panel);
    border: 1px solid var(--border-color);
    border-radius: 7px;
    box-shadow: none;
    transition: border-color 0.15s;

    &:hover { transform: none; border-color: var(--border-hover); box-shadow: none; }
  }
  .card-top { display: flex; align-items: flex-start; gap: 12px; min-width: 0; min-height: 54px; margin-bottom: 10px; }
  .repo-model-icon {
    display: flex;
    justify-content: center;
    align-items: center;
    width: 36px;
    height: 40px;
    flex: 0 0 36px;
    color: var(--secondary-color);
    background: transparent;
  }
  .repo-model-icon :deep(svg) { width: 28px; height: 28px; }
  .card-info { min-width: 0; flex: 1; }
  .card-title {
    margin: 0 0 4px;
    color: var(--text-primary);
    display: -webkit-box;
    -webkit-box-orient: vertical;
    -webkit-line-clamp: 2;
    font-size: 16px;
    line-height: 22px;
    font-weight: 600;
    overflow: hidden;
    overflow-wrap: anywhere;
  }
  .card-tags { margin-bottom: 0; }
  .card-subtitle {
    margin-bottom: 4px;
    color: var(--text-secondary);
    font-size: 12px;
    line-height: 18px;
    white-space: nowrap;
    overflow: hidden;
    text-overflow: ellipsis;
  }
  .card-description {
    margin-top: 5px;
    color: var(--text-secondary);
    display: -webkit-box;
    -webkit-box-orient: vertical;
    -webkit-line-clamp: 2;
    font-size: 12px;
    line-height: 18px;
    overflow: hidden;
    overflow-wrap: anywhere;
  }
  .model-type-tag { padding: 0; background: transparent; color: var(--text-secondary); font-size: 12px; line-height: 18px; }
  .cloud-source-tag {
    margin-left: 8px;
    padding: 1px 6px;
    border-radius: 4px;
    color: var(--primary-color);
    background: var(--bg-subtle);
    font-size: 11px;
    line-height: 16px;
  }
  .cloud-status {
    color: var(--text-secondary);
    &.available { color: var(--success-color); }
    &.error { color: var(--danger-color, #f56c6c); }
    &.disabled { color: var(--text-secondary); }
  }
  .model-metadata {
    display: grid;
    grid-template-columns: minmax(0, 1fr) minmax(0, 1fr);
    margin: 0 0 9px;
    padding-top: 9px;
    border-top: 1px solid var(--border-light);
    > div { min-width: 0; }
    > div + div { margin-left: 14px; padding-left: 14px; border-left: 1px solid var(--border-light); }
    dt { color: var(--text-secondary); font-size: 12px; line-height: 18px; }
    dd { margin: 2px 0 0; color: var(--secondary-color); font-size: 13px; line-height: 20px; font-variant-numeric: tabular-nums; overflow-wrap: anywhere; }
  }
  .card-footer {
    display: flex;
    align-items: center;
    justify-content: space-between;
    flex-wrap: wrap;
    gap: 4px 12px;
    padding-top: 8px;
    margin-top: auto;
    border-top: 1px solid var(--border-light);
  }
  .alg-count { color: var(--text-secondary); font-size: 12px; line-height: 20px; }
  .card-actions { display: flex; gap: 8px; margin-left: auto; }
  .pagination-container { display: flex; justify-content: flex-end; padding: 20px 0 0; overflow-x: auto; }

  @media (max-width: 1200px) {
    .model-grid { grid-template-columns: repeat(2, minmax(0, 1fr)); }
  }
  @media (max-width: 760px) {
    .model-grid { grid-template-columns: minmax(0, 1fr); }
    .type-tabs { flex-basis: 100%; gap: 0 4px; }
    .type-tab { padding-inline: 8px; }
    .source-tabs { margin-top: 0; }
    .repo-page-heading { align-items: flex-start; }
  }
}

.alg-count-badge {
  color: var(--text-secondary);
  background: var(--bg-subtle);
  border-radius: 4px;
  padding: 2px 7px;
  font-size: 12px;
}

.model-type-tag { color: var(--text-secondary); font-size: 12px; }

// ── 增强详情弹窗 ──
.detail-header {
  display: flex;
  align-items: center;
  gap: 16px;
  margin-bottom: 20px;
  padding-bottom: 16px;
  border-bottom: 1px solid var(--border-light);
}
.detail-icon {
  width: 44px;
  height: 44px;
  border-radius: 6px;
  color: var(--secondary-color);
  background: var(--bg-subtle);
  display: flex;
  align-items: center;
  justify-content: center;
  flex-shrink: 0;
  :deep(svg) { width: 28px; height: 28px; }
}
.detail-title-area {
  min-width: 0;
  h3 { margin: 0 0 6px; font-size: 18px; color: var(--text-primary); }
}
.detail-subtitle {
  margin-bottom: 6px;
  color: var(--text-secondary);
  font-size: 12px;
  line-height: 18px;
  overflow-wrap: anywhere;
}
.detail-badges {
  display: flex;
  align-items: center;
  gap: 10px;
}
.detail-section {
  margin-bottom: 16px;
}
.detail-row {
  display: flex;
  padding: 8px 0;
  font-size: 14px;
  border-bottom: 1px solid var(--theme-border-light, #fafafa);
}
.detail-label {
  width: 90px;
  flex-shrink: 0;
  color: var(--text-secondary);
}
.section-title {
  font-size: 14px;
  font-weight: 600;
  color: var(--theme-text, #374151);
  margin: 12px 0 8px;
}
.detail-collapse {
  margin-bottom: 16px;
  :deep(.el-collapse-item__header) {
    font-size: 14px;
    font-weight: 600;
    color: var(--theme-text, #374151);
  }
}

// ── 使用状态 ──
.usage-task-item {
  display: flex;
  align-items: center;
  gap: 8px;
  padding: 6px 0;
  font-size: 13px;
}
.task-dot {
  font-size: 10px;
  &.running { color: var(--success-color); }
  &.stopped { color: var(--text-secondary); }
}
.task-name { flex: 1; }
.task-status-text {
  font-size: 12px;
  color: var(--text-secondary);
}

// ── 弹窗通用 ──
.upload-div {
  margin-left: 20px;
  margin-bottom: 10px;
}
.upload-warn {
  margin-top: 5px;
  color: var(--primary-color);
  font-size: 12px;
}
.form-content {
  width: calc(100% - 50px);
}

.cloud-dialog-hint {
  margin: 0 0 14px;
  color: var(--text-secondary);
  font-size: 12px;
  line-height: 1.6;
}
.cloud-form-grid {
  display: grid;
  grid-template-columns: repeat(2, minmax(0, 1fr));
  gap: 0 18px;
}
.inline-field { display: flex; gap: 8px; width: 100%; }
.field-unit { margin-left: 8px; color: var(--text-secondary); font-size: 12px; }
.field-hint { margin-top: 4px; color: var(--text-secondary); font-size: 12px; line-height: 1.5; }
.provider-toolbar {
  display: flex;
  align-items: flex-start;
  justify-content: space-between;
  gap: 16px;
  .cloud-dialog-hint { margin-bottom: 10px; }
}
.provider-metrics {
  display: flex;
  flex-wrap: wrap;
  gap: 6px 16px;
  margin: -2px 0 12px;
  padding: 8px 10px;
  border-radius: 6px;
  background: var(--bg-subtle);
  color: var(--text-secondary);
  font-size: 12px;
  line-height: 1.6;
}
.cloud-test-result {
  margin-top: 8px;
  padding: 8px 10px;
  border-radius: 4px;
  font-size: 12px;
  line-height: 1.6;
  color: var(--text-secondary);
  background: var(--bg-subtle);
  overflow-wrap: anywhere;
  &.ok { color: var(--success-color); }
  &.error { color: var(--danger-color, #f56c6c); }
}
@media (max-width: 820px) {
  .cloud-form-grid { grid-template-columns: minmax(0, 1fr); }
}
</style>
