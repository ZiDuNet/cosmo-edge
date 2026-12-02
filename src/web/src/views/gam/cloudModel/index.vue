<template>
  <div class="cloud-workbench ui-admin-page">
    <div class="cw-head">
      <div>
        <h1>AI 大模型</h1>
        <p>云端视觉大模型的接入、巡检、自动标注与告警复核工作台</p>
      </div>
      <div class="cw-head-actions">
        <el-button :loading="loading" @click="refreshAll">
          <el-icon><Refresh /></el-icon> 刷新
        </el-button>
        <el-button @click="openModelRepo('provider')">Provider 管理</el-button>
        <el-button type="primary" @click="openModelRepo('model')">接入云端模型</el-button>
      </div>
    </div>

    <el-tabs v-model="activeTab" class="cw-tabs" @tab-change="onTabChange">
      <el-tab-pane label="概览" name="overview">
        <div class="cw-metric-grid">
          <div v-for="card in metricCards" :key="card.label" class="cw-metric-card">
            <div class="cw-metric-label">{{ card.label }}</div>
            <div class="cw-metric-value">{{ card.value }}</div>
            <div class="cw-metric-hint">{{ card.hint }}</div>
          </div>
        </div>

        <div class="cw-two-col">
          <section class="cw-panel">
            <div class="cw-panel-head">
              <div>
                <h2>云端模型状态</h2>
                <p>模型仓库中的云端条目与真实连通性</p>
              </div>
              <el-button link type="primary" @click="testActiveModel">测试连接</el-button>
            </div>
            <div v-if="!cloudModels.length" class="cw-empty">
              还没有云端模型。先配置 Provider，再接入一个视觉模型。
            </div>
            <div v-else class="cw-model-list">
              <div v-for="model in cloudModels" :key="model.atomic_code" class="cw-model-row">
                <div class="cw-model-main">
                  <strong>{{ model.atomic_name || model.atomic_code }}</strong>
                  <span>{{ model.provider_name || model.provider_ref }} · {{ model.remote_model }}</span>
                </div>
                <el-tag :type="model.enabled === false ? 'info' : model.status === 'available' ? 'success' : 'warning'" size="small">
                  {{ model.enabled === false ? '已禁用' : model.status === 'available' ? '可用' : model.status === 'error' ? '异常' : '未测试' }}
                </el-tag>
              </div>
            </div>
            <div v-if="modelTestResult" class="cw-test-result" :class="{ ok: modelTestResult.ok, bad: !modelTestResult.ok }">
              {{ modelTestResult.ok ? '连接成功' : '连接失败' }} · {{ modelTestResult.latency_ms || 0 }} ms
              <span v-if="modelTestResult.error"> · {{ modelTestResult.error }}</span>
            </div>
          </section>

          <section class="cw-panel">
            <div class="cw-panel-head">
              <div>
                <h2>能力入口</h2>
                <p>当前版本已经打通的能力</p>
              </div>
            </div>
            <div class="cw-capability-grid">
              <button class="cw-capability" type="button" @click="activeTab = 'infer'">
                <el-icon><MagicStick /></el-icon>
                <strong>单帧分析</strong>
                <span>选摄像头或上传图片，直接调用云模型</span>
              </button>
              <button class="cw-capability" type="button" @click="activeTab = 'patrol'">
                <el-icon><Timer /></el-icon>
                <strong>周期巡检</strong>
                <span>按分钟周期抓帧、描述并留痕</span>
              </button>
              <button class="cw-capability" type="button" @click="activeTab = 'annotation'">
                <el-icon><Collection /></el-icon>
                <strong>自动标注</strong>
                <span>旁路采样，人工审核后形成数据池</span>
              </button>
              <button class="cw-capability" type="button" @click="activeTab = 'reviews'">
                <el-icon><DataAnalysis /></el-icon>
                <strong>告警复核</strong>
                <span>查看云端对告警的确认、误报与不确定结果</span>
              </button>
            </div>
          </section>
        </div>

        <section class="cw-panel">
          <div class="cw-panel-head">
            <div>
              <h2>最近巡检结果</h2>
              <p>周期巡检不会产生告警，只写入时间线</p>
            </div>
            <el-button link type="primary" @click="activeTab = 'patrol'">查看全部</el-button>
          </div>
          <el-table :data="recentPatrolResults" size="small" empty-text="暂无巡检结果">
            <el-table-column prop="timestamp" label="时间" width="170">
              <template #default="{ row }">{{ formatTime(row.timestamp) }}</template>
            </el-table-column>
            <el-table-column prop="task_name" label="任务" min-width="150" show-overflow-tooltip />
            <el-table-column prop="camera_name" label="摄像头" min-width="150" show-overflow-tooltip />
            <el-table-column prop="decision" label="判定" width="100">
              <template #default="{ row }">{{ decisionText(row.decision) }}</template>
            </el-table-column>
            <el-table-column prop="description" label="画面描述" min-width="280" show-overflow-tooltip />
            <el-table-column prop="latency_ms" label="耗时" width="90">
              <template #default="{ row }">{{ row.latency_ms || 0 }} ms</template>
            </el-table-column>
          </el-table>
        </section>
      </el-tab-pane>

      <el-tab-pane label="单帧分析" name="infer">
        <div class="cw-two-col cw-infer-layout">
          <section class="cw-panel">
            <div class="cw-panel-head">
              <div>
                <h2>选择输入</h2>
                <p>摄像头抓帧或上传图片，调用云端视觉模型</p>
              </div>
            </div>
            <el-form label-position="top" class="cw-form">
              <el-form-item label="云端模型">
                <el-select v-model="inferForm.atomic_code" placeholder="选择云端模型" style="width: 100%">
                  <el-option v-for="model in cloudModels" :key="model.atomic_code" :label="model.atomic_name || model.atomic_code" :value="model.atomic_code" />
                </el-select>
              </el-form-item>
              <el-form-item label="摄像头">
                <el-select v-model="inferForm.camera_id" filterable clearable placeholder="选择摄像头抓帧" style="width: 100%" @change="onInferCameraChange">
                  <el-option v-for="camera in cameras" :key="camera.videoChannelId" :label="camera.channelName" :value="camera.videoChannelId" />
                </el-select>
              </el-form-item>
              <el-form-item label="或选择最近告警">
                <el-select v-model="inferForm.event_id" filterable clearable placeholder="用告警抓拍图分析" style="width: 100%" @change="onInferEventChange">
                  <el-option
                    v-for="event in recentEvents"
                    :key="event.id"
                    :label="`${formatTime(event.timestamp)} · ${event.channelName || '—'} · ${event.algorithmName || '告警'}`"
                    :value="event.id"
                  />
                </el-select>
              </el-form-item>
              <div v-if="inferPreview" class="cw-infer-preview">
                <img :src="inferPreview" alt="告警抓拍" />
              </div>
              <el-form-item label="或上传图片">
                <el-upload :auto-upload="false" :show-file-list="false" accept="image/*" :on-change="onInferFile">
                  <el-button>选择图片</el-button>
                  <span v-if="inferFileName" class="cw-file-name">{{ inferFileName }}</span>
                </el-upload>
              </el-form-item>
              <el-form-item label="提示词">
                <el-input v-model="inferForm.prompt" type="textarea" :rows="3" placeholder="例如：描述画面内容，判断是否存在未戴安全帽的人员。" />
              </el-form-item>
              <el-button type="primary" :loading="inferLoading" :disabled="!inferForm.atomic_code || (!inferForm.camera_id && !inferForm.image_base64 && !inferForm.image_url)" @click="runInfer">
                开始分析
              </el-button>
            </el-form>
          </section>

          <section class="cw-panel">
            <div class="cw-panel-head">
              <div>
                <h2>分析结果</h2>
                <p>结构化输出，可直接用于复核、巡检和标注</p>
              </div>
            </div>
            <div v-if="!inferResult" class="cw-empty">还没有分析结果</div>
            <template v-else>
              <el-alert
                :type="inferResult.ok ? 'success' : 'error'"
                :title="inferResult.ok ? '云端推理成功' : '云端推理失败'"
                :description="inferResult.error || `耗时 ${inferResult.latency_ms || 0} ms`"
                :closable="false"
                show-icon
              />
              <div class="cw-result-grid">
                <div><span>判定</span><strong>{{ decisionText(inferResult.structured?.decision) }}</strong></div>
                <div><span>类别</span><strong>{{ inferResult.structured?.category || '—' }}</strong></div>
                <div><span>严重度</span><strong>{{ severityText(inferResult.structured?.severity) }}</strong></div>
                <div><span>置信度</span><strong>{{ confidenceText(inferResult.structured?.confidence) }}</strong></div>
              </div>
              <div class="cw-description">{{ inferResult.structured?.description || inferResult.raw_text || '—' }}</div>
              <div v-if="(inferResult.structured?.suggestions || []).length" class="cw-suggestions">
                <div v-for="item in inferResult.structured.suggestions" :key="item">· {{ item }}</div>
              </div>
              <el-collapse>
                <el-collapse-item title="查看原始结构化 JSON" name="raw">
                  <pre class="cw-json">{{ JSON.stringify(inferResult.structured, null, 2) }}</pre>
                </el-collapse-item>
              </el-collapse>
            </template>
          </section>
        </div>
      </el-tab-pane>

      <el-tab-pane label="周期巡检" name="patrol">
        <section class="cw-panel">
          <div class="cw-panel-head">
            <div>
              <h2>巡检任务</h2>
              <p>按分钟周期抓帧并记录画面描述，不产生告警</p>
            </div>
            <el-button type="primary" @click="goToSceneTasks()">去任务编排创建</el-button>
          </div>
          <el-alert type="info" :closable="false" show-icon class="cw-migrate-alert"
            title="周期巡检已收敛到任务编排：请在「任务编排」中使用「24小时巡检」模板创建任务；本页仅查看历史结果与手动测试。" />
          <el-table :data="patrolTasks" size="small" empty-text="暂无巡检任务">
            <el-table-column prop="name" label="任务名称" min-width="160" show-overflow-tooltip />
            <el-table-column prop="camera_name" label="摄像头" min-width="160" show-overflow-tooltip />
            <el-table-column label="模型" min-width="170" show-overflow-tooltip>
              <template #default="{ row }">{{ modelLabel(row.atomic_code) }}</template>
            </el-table-column>
            <el-table-column prop="interval_minutes" label="周期" width="90">
              <template #default="{ row }">{{ row.interval_minutes }} 分钟</template>
            </el-table-column>
            <el-table-column prop="last_run_at" label="最近运行" width="170">
              <template #default="{ row }">{{ row.last_run_at ? formatTime(row.last_run_at) : '—' }}</template>
            </el-table-column>
            <el-table-column prop="last_status" label="状态" width="100">
              <template #default="{ row }">
                <el-tag size="small" :type="row.last_status === 'success' ? 'success' : row.last_status === 'failed' ? 'danger' : 'info'">
                  {{ row.last_status === 'success' ? '成功' : row.last_status === 'failed' ? '失败' : '待运行' }}
                </el-tag>
              </template>
            </el-table-column>
            <el-table-column label="操作" width="230" fixed="right">
              <template #default="{ row }">
                <el-button link type="primary" :loading="runningId === row.id" @click="runPatrol(row)">立即执行</el-button>
                <el-button link @click="showPatrolResults(row)">结果</el-button>
                <el-button link @click="openPatrolDialog(row)">编辑</el-button>
                <el-button link type="danger" @click="removePatrol(row)">删除</el-button>
              </template>
            </el-table-column>
          </el-table>
        </section>
      </el-tab-pane>

      <el-tab-pane label="自动标注" name="annotation">
        <section class="cw-panel">
          <div class="cw-panel-head">
            <div>
              <h2>标注项目</h2>
              <p>旁路采集画面，云端给出描述和标签，人工审核后进入数据池</p>
            </div>
            <el-button type="primary" @click="goToSceneTasks()">去任务编排创建</el-button>
          </div>
          <el-alert type="info" :closable="false" show-icon class="cw-migrate-alert"
            title="自动标注已收敛到任务编排：请在「任务编排」中使用「自动预标注」模板创建任务；本页仅查看样本与手动采集。" />
          <el-table :data="annotationProjects" size="small" empty-text="暂无标注项目">
            <el-table-column prop="name" label="项目名称" min-width="160" show-overflow-tooltip />
            <el-table-column prop="camera_name" label="摄像头" min-width="160" show-overflow-tooltip />
            <el-table-column prop="interval_minutes" label="周期" width="90">
              <template #default="{ row }">{{ row.interval_minutes }} 分钟</template>
            </el-table-column>
            <el-table-column label="样本" width="200">
              <template #default="{ row }">
                {{ row.sample_count || 0 }} 张 · 待审 {{ row.pending_count || 0 }} · 通过 {{ row.approved_count || 0 }}
              </template>
            </el-table-column>
            <el-table-column prop="last_capture_at" label="最近采集" width="170">
              <template #default="{ row }">{{ row.last_capture_at ? formatTime(row.last_capture_at) : '—' }}</template>
            </el-table-column>
            <el-table-column label="操作" width="250" fixed="right">
              <template #default="{ row }">
                <el-button link type="primary" :loading="capturingId === row.id" @click="captureNow(row)">立即采集</el-button>
                <el-button link @click="showSamples(row)">样本</el-button>
                <el-button link @click="openAnnotationDialog(row)">编辑</el-button>
                <el-button link type="danger" @click="removeAnnotation(row)">删除</el-button>
              </template>
            </el-table-column>
          </el-table>
        </section>
      </el-tab-pane>

      <el-tab-pane label="告警复核" name="reviews">
        <section class="cw-panel">
          <div class="cw-panel-head">
            <div>
              <h2>云端复核记录</h2>
              <p>来自告警事件的 VLM 结构化结果，按最近 7 天统计</p>
            </div>
            <el-button :loading="reviewLoading" @click="loadReviews">刷新</el-button>
          </div>
          <div class="cw-review-stats">
            <div><span>已复核</span><strong>{{ reviewStats.total }}</strong></div>
            <div><span>确认有效</span><strong>{{ reviewStats.yes }}</strong></div>
            <div><span>确认误报</span><strong>{{ reviewStats.no }}</strong></div>
            <div><span>不确定</span><strong>{{ reviewStats.uncertain }}</strong></div>
            <div><span>需人工复核</span><strong>{{ reviewStats.human }}</strong></div>
          </div>
          <el-table :data="reviewRows" size="small" v-loading="reviewLoading">
            <template #empty>
              <div class="cw-empty">
                <p>还没有告警触发云端复核。到「场景任务」里编辑告警节点，开启「大模型审核」并选择云端模型后，新告警会自动出现在这里。</p>
                <el-button size="small" @click="$router.push('/gam/countManagement')">去配置场景任务</el-button>
              </div>
            </template>
            <el-table-column prop="timestamp" label="时间" width="170">
              <template #default="{ row }">{{ formatTime(row.timestamp) }}</template>
            </el-table-column>
            <el-table-column prop="channelName" label="通道" min-width="150" show-overflow-tooltip />
            <el-table-column prop="algorithmName" label="算法" min-width="130" show-overflow-tooltip />
            <el-table-column label="判定" width="100">
              <template #default="{ row }">{{ decisionText(row.vlm?.decision) }}</template>
            </el-table-column>
            <el-table-column label="置信度" width="90">
              <template #default="{ row }">{{ confidenceText(row.vlm?.confidence) }}</template>
            </el-table-column>
            <el-table-column label="人工复核" width="100">
              <template #default="{ row }">
                <el-tag size="small" :type="reviewStatusType(row.reviewStatus)">{{ reviewStatusText(row.reviewStatus) }}</el-tag>
              </template>
            </el-table-column>
            <el-table-column label="AI 描述" min-width="280" show-overflow-tooltip>
              <template #default="{ row }">{{ row.vlm?.description || row.vlm?.answer || '—' }}</template>
            </el-table-column>
            <el-table-column label="操作" width="90" fixed="right">
              <template #default="{ row }">
                <el-button link type="primary" @click="openReview(row)">详情</el-button>
              </template>
            </el-table-column>
          </el-table>
        </section>
      </el-tab-pane>
    </el-tabs>

    <el-dialog v-model="patrolDialogVisible" :title="patrolForm.id ? '编辑巡检任务' : '新增巡检任务'" width="560px">
      <el-form label-width="110px">
        <el-form-item label="任务名称" required>
          <el-input v-model="patrolForm.name" placeholder="例如：夜间施工面巡检" />
        </el-form-item>
        <el-form-item label="摄像头" required>
          <el-select v-model="patrolForm.camera_id" filterable style="width: 100%" @change="onPatrolCameraChange">
            <el-option v-for="camera in cameras" :key="camera.videoChannelId" :label="camera.channelName" :value="camera.videoChannelId" />
          </el-select>
        </el-form-item>
        <el-form-item label="云端模型" required>
          <el-select v-model="patrolForm.atomic_code" style="width: 100%">
            <el-option v-for="model in cloudModels" :key="model.atomic_code" :label="model.atomic_name || model.atomic_code" :value="model.atomic_code" />
          </el-select>
        </el-form-item>
        <el-form-item label="巡检周期">
          <el-input-number v-model="patrolForm.interval_minutes" :min="1" :max="1440" />
          <span class="cw-unit">分钟</span>
        </el-form-item>
        <el-form-item label="提示词">
          <el-input v-model="patrolForm.prompt" type="textarea" :rows="3" placeholder="例如：描述画面施工状态，指出积水、未戴安全帽、人员闯入等异常。" />
        </el-form-item>
        <el-form-item label="启用">
          <el-switch v-model="patrolForm.enabled" />
        </el-form-item>
      </el-form>
      <template #footer>
        <el-button @click="patrolDialogVisible = false">取消</el-button>
        <el-button type="primary" :loading="patrolSaving" @click="savePatrol">保存</el-button>
      </template>
    </el-dialog>

    <el-drawer v-model="patrolResultVisible" title="巡检结果" size="720px">
      <el-table :data="patrolResults" size="small" empty-text="暂无结果">
        <el-table-column prop="timestamp" label="时间" width="170">
          <template #default="{ row }">{{ formatTime(row.timestamp) }}</template>
        </el-table-column>
        <el-table-column prop="decision" label="判定" width="90">
          <template #default="{ row }">{{ decisionText(row.decision) }}</template>
        </el-table-column>
        <el-table-column prop="description" label="描述" min-width="300" show-overflow-tooltip />
        <el-table-column prop="latency_ms" label="耗时" width="90">
          <template #default="{ row }">{{ row.latency_ms }} ms</template>
        </el-table-column>
      </el-table>
    </el-drawer>

    <el-dialog v-model="annotationDialogVisible" :title="annotationForm.id ? '编辑标注项目' : '新建标注项目'" width="560px">
      <el-form label-width="110px">
        <el-form-item label="项目名称" required>
          <el-input v-model="annotationForm.name" placeholder="例如：安全帽底库采集" />
        </el-form-item>
        <el-form-item label="摄像头" required>
          <el-select v-model="annotationForm.camera_id" filterable style="width: 100%" @change="onAnnotationCameraChange">
            <el-option v-for="camera in cameras" :key="camera.videoChannelId" :label="camera.channelName" :value="camera.videoChannelId" />
          </el-select>
        </el-form-item>
        <el-form-item label="云端模型">
          <el-select v-model="annotationForm.atomic_code" clearable style="width: 100%">
            <el-option v-for="model in cloudModels" :key="model.atomic_code" :label="model.atomic_name || model.atomic_code" :value="model.atomic_code" />
          </el-select>
        </el-form-item>
        <el-form-item label="采集周期">
          <el-input-number v-model="annotationForm.interval_minutes" :min="1" :max="1440" />
          <span class="cw-unit">分钟</span>
        </el-form-item>
        <el-form-item label="提示词">
          <el-input v-model="annotationForm.prompt" type="textarea" :rows="3" placeholder="例如：识别画面中的人员、安全帽、车辆和施工物料。" />
        </el-form-item>
        <el-form-item label="自动采集">
          <el-switch v-model="annotationForm.enabled" />
        </el-form-item>
      </el-form>
      <template #footer>
        <el-button @click="annotationDialogVisible = false">取消</el-button>
        <el-button type="primary" :loading="annotationSaving" @click="saveAnnotation">保存</el-button>
      </template>
    </el-dialog>

    <el-drawer v-model="samplesVisible" title="标注样本" size="80%">
      <div class="cw-sample-toolbar">
        <el-radio-group v-model="sampleStatus" size="small" @change="loadSamples">
          <el-radio-button label="">全部</el-radio-button>
          <el-radio-button label="pending">待审核</el-radio-button>
          <el-radio-button label="approved">通过</el-radio-button>
          <el-radio-button label="rejected">驳回</el-radio-button>
        </el-radio-group>
        <el-button size="small" :loading="samplesLoading" @click="loadSamples">刷新</el-button>
      </div>
      <div v-if="!samples.length" class="cw-empty">暂无样本</div>
      <div v-else class="cw-sample-grid">
        <div v-for="sample in samples" :key="sample.id" class="cw-sample-card">
          <el-image :src="sample.image_url" fit="cover" class="cw-sample-image" :preview-src-list="[sample.image_url]" />
          <div class="cw-sample-body">
            <div class="cw-sample-time">{{ formatTime(sample.timestamp) }}</div>
            <div class="cw-sample-desc">{{ sample.description || '未生成描述' }}</div>
            <div v-if="(sample.labels || []).length" class="cw-sample-labels">
              <el-tag v-for="label in sample.labels" :key="label" size="small">{{ label }}</el-tag>
            </div>
            <div class="cw-sample-actions">
              <el-button size="small" type="success" :disabled="sample.status === 'approved'" @click="reviewSample(sample, 'approved')">通过</el-button>
              <el-button size="small" type="danger" :disabled="sample.status === 'rejected'" @click="reviewSample(sample, 'rejected')">驳回</el-button>
            </div>
          </div>
        </div>
      </div>
    </el-drawer>

    <el-dialog v-model="reviewVisible" title="云端复核详情" width="760px">
      <VlmResults v-if="currentReview?.results?.length" :results="currentReview.results" show-frame :event-id="currentReview.id" />
      <el-empty v-else description="该事件没有结构化复核结果" />
      <div v-if="currentReview?.id" class="cw-human-review">
        <div class="cw-human-review-title">人工复核结论</div>
        <el-radio-group v-model="humanStatus">
          <el-radio-button :value="1">确认有效</el-radio-button>
          <el-radio-button :value="2">确认误报</el-radio-button>
          <el-radio-button :value="3">忽略</el-radio-button>
        </el-radio-group>
        <el-input v-model="humanNote" type="textarea" :rows="3" maxlength="500" show-word-limit placeholder="补充人工判断依据，可选" />
      </div>
      <template #footer>
        <el-button @click="reviewVisible = false">关闭</el-button>
        <el-button v-if="currentReview?.id" type="primary" :loading="humanSaving" @click="saveHumanReview">保存人工结论</el-button>
      </template>
    </el-dialog>
  </div>
</template>

<script setup>
import { computed, getCurrentInstance, onMounted, reactive, ref } from 'vue'
import { useRouter } from 'vue-router'
import { Collection, DataAnalysis, MagicStick, Refresh, Timer } from '@element-plus/icons-vue'
import VlmResults from '@/components/VlmResults.vue'

const { proxy } = getCurrentInstance()
const router = useRouter()

const activeTab = ref('overview')

const goToSceneTasks = () => {
  router.push({ path: '/gam/countManagement' })
}

const loading = ref(false)
const providers = ref([])
const cloudModels = ref([])
const cameras = ref([])
const metrics = ref({})
const patrolTasks = ref([])
const recentPatrolResults = ref([])
const annotationProjects = ref([])
const modelTestResult = ref(null)

const metricCards = computed(() => [
  { label: 'Provider', value: providers.value.length, hint: providers.value.filter(item => item.enabled).length + ' 个启用' },
  { label: '云端模型', value: cloudModels.value.length, hint: cloudModels.value.filter(item => item.status === 'available').length + ' 个可用' },
  { label: '调用总数', value: metrics.value.total || 0, hint: '成功率 ' + successRate() },
  { label: 'P95 延迟', value: (metrics.value.p95_ms || 0) + ' ms', hint: '最近 ' + (metrics.value.recent_calls || 0) + ' 次' },
  { label: '调度队列', value: metrics.value.scheduler?.queue || 0, hint: '并发 ' + (metrics.value.scheduler?.active || 0) + ' / 线程 ' + (metrics.value.scheduler?.threads || 0) },
  { label: '待审样本', value: annotationProjects.value.reduce((sum, item) => sum + (item.pending_count || 0), 0), hint: annotationProjects.value.length + ' 个标注项目' }
])

const successRate = () => {
  const rate = Number(metrics.value.success_rate)
  return Number.isFinite(rate) ? (rate * 100).toFixed(1) + '%' : '—'
}

const formatTime = (value) => {
  if (!value) return '—'
  const numeric = Number(value)
  const date = new Date(numeric > 0 && numeric < 100000000000 ? numeric * 1000 : numeric)
  if (Number.isNaN(date.getTime())) return String(value)
  return date.toLocaleString('zh-CN', { hour12: false })
}

const decisionText = (value) => ({ yes: '发现异常', no: '未见异常', uncertain: '不确定' }[value] || '—')
const severityText = (value) => ({ low: '低', medium: '中', high: '高', critical: '严重' }[value] || value || '—')
const confidenceText = (value) => {
  const number = Number(value)
  return Number.isFinite(number) ? (number * 100).toFixed(0) + '%' : '—'
}
const modelLabel = (code) => {
  const model = cloudModels.value.find(item => item.atomic_code === code)
  if (!model) return code || '—'
  return model.atomic_name || model.remote_model || code
}
const reviewStatusText = (status) => ({ 1: '已确认', 2: '误报', 3: '已忽略' }[Number(status)] || '待复核')
const reviewStatusType = (status) => ({ 1: 'success', 2: 'danger', 3: 'info' }[Number(status)] || 'warning')

const refreshAll = async () => {
  loading.value = true
  try {
    const settle = (promise) => promise.catch(() => null)
    const [providerRes, modelRes, metricRes, cameraRes, patrolRes, annotationRes, overviewRes] = await Promise.all([
      proxy.$API.cloudProviderList(),
      proxy.$API.cloudModelList(),
      proxy.$API.cloudModelMetrics(),
      proxy.$API.getChannelList({ pageNum: 1, pageSize: 500 }),
      proxy.$API.cloudPatrolList(),
      proxy.$API.cloudAnnotationList(),
      proxy.$API.cloudStudioOverview()
    ].map(settle))
    providers.value = providerRes?.resData?.list || []
    cloudModels.value = modelRes?.resData?.list || []
    metrics.value = metricRes?.resData || {}
    cameras.value = cameraRes?.resData?.rows || []
    patrolTasks.value = patrolRes?.resData?.list || []
    annotationProjects.value = annotationRes?.resData?.list || []
    recentPatrolResults.value = overviewRes?.resData?.recent_patrol_results || []
  } catch {
  } finally {
    loading.value = false
  }
}

const openModelRepo = (tab) => {
  router.push({ path: '/gam/atomicModel', query: { cloud: tab } })
}

const testActiveModel = async () => {
  const model = cloudModels.value.find(item => item.status !== 'available') || cloudModels.value[0]
  if (!model) return
  modelTestResult.value = null
  try {
    const res = await proxy.$API.testCloudModel({ atomic_code: model.atomic_code })
    modelTestResult.value = res?.resData || { ok: false, error: '测试失败' }
    await refreshAll()
  } catch {
    modelTestResult.value = { ok: false, error: '测试请求失败' }
  }
}

const inferForm = reactive({ atomic_code: '', camera_id: '', event_id: '', prompt: '描述画面内容，判断是否存在异常，并给出类别、严重度、置信度和处置建议。', image_base64: '', image_url: '' })
const inferFileName = ref('')
const inferLoading = ref(false)
const inferResult = ref(null)
const recentEvents = ref([])
const inferPreview = computed(() => {
  if (inferForm.image_url) return inferForm.image_url
  if (inferForm.image_base64) return `data:image/jpeg;base64,${inferForm.image_base64}`
  return ''
})

const loadRecentEvents = async () => {
  try {
    const end = Date.now()
    const begin = end - 24 * 3600 * 1000
    const res = await proxy.$API.boxQueryEvent({ timeBegin: begin, timeEnd: end, pageNum: 1, pageSize: 100 })
    recentEvents.value = (res?.resData?.rows || []).filter(item => item.detectedPicture || item.fullPicture)
  } catch {
    recentEvents.value = []
  }
}

const onInferCameraChange = () => {
  inferForm.event_id = ''
  inferForm.image_url = ''
  inferForm.image_base64 = ''
  inferFileName.value = ''
}

const onInferEventChange = (eventId) => {
  const event = recentEvents.value.find(item => item.id === eventId)
  inferForm.camera_id = ''
  inferForm.image_base64 = ''
  inferFileName.value = ''
  inferForm.image_url = event ? (event.detectedPicture || event.fullPicture || '') : ''
}

const onInferFile = (file) => {
  const raw = file?.raw
  if (!raw) return
  inferFileName.value = raw.name
  const reader = new FileReader()
  reader.onload = () => {
    inferForm.image_base64 = String(reader.result || '').split(',')[1] || ''
    inferForm.camera_id = ''
    inferForm.event_id = ''
    inferForm.image_url = ''
  }
  reader.readAsDataURL(raw)
}

const runInfer = async () => {
  inferLoading.value = true
  inferResult.value = null
  try {
    const res = await proxy.$API.cloudInfer({
      atomic_code: inferForm.atomic_code,
      camera_id: inferForm.image_base64 || inferForm.image_url ? '' : inferForm.camera_id,
      image_url: inferForm.image_url,
      image_base64: inferForm.image_base64,
      prompt: inferForm.prompt,
      wait_ms: 60000
    })
    inferResult.value = res?.resData || { ok: false, error: '分析失败' }
  } catch {
    inferResult.value = { ok: false, error: '分析请求失败' }
  } finally {
    inferLoading.value = false
  }
}

const patrolDialogVisible = ref(false)
const patrolSaving = ref(false)
const patrolForm = reactive({ id: '', name: '', camera_id: '', camera_name: '', atomic_code: '', prompt: '描述画面内容，并指出是否存在异常。', interval_minutes: 60, enabled: true })

const openPatrolDialog = (row) => {
  Object.assign(patrolForm, row || {
    id: '', name: '', camera_id: '', camera_name: '', atomic_code: cloudModels.value[0]?.atomic_code || '',
    prompt: '描述画面内容，并指出是否存在未戴安全帽、人员闯入、积水、烟火等异常。', interval_minutes: 60, enabled: true
  })
  patrolDialogVisible.value = true
}

const onPatrolCameraChange = (value) => {
  patrolForm.camera_name = cameras.value.find(item => item.videoChannelId === value)?.channelName || ''
}

const savePatrol = async () => {
  if (!patrolForm.name || !patrolForm.camera_id || !patrolForm.atomic_code) {
    proxy.$message.warning('请填写任务名称、摄像头和模型')
    return
  }
  patrolSaving.value = true
  try {
    await proxy.$API.saveCloudPatrol({ ...patrolForm })
    proxy.$message.success('巡检任务已保存')
    patrolDialogVisible.value = false
    await refreshAll()
  } finally {
    patrolSaving.value = false
  }
}

const runningId = ref('')
const runPatrol = async (row) => {
  runningId.value = row.id
  try {
    const res = await proxy.$API.runCloudPatrol({ id: row.id })
    const result = res?.resData || {}
    if (result.ok) proxy.$message.success('巡检完成')
    else proxy.$message.error(result.error || '巡检失败')
    await refreshAll()
  } finally {
    runningId.value = ''
  }
}

const removePatrol = async (row) => {
  await proxy.$confirm(`删除巡检任务「${row.name}」？`, '提示', { type: 'warning' })
  await proxy.$API.deleteCloudPatrol({ id: row.id })
  proxy.$message.success('已删除')
  await refreshAll()
}

const patrolResultVisible = ref(false)
const patrolResults = ref([])
const showPatrolResults = async (row) => {
  const res = await proxy.$API.cloudPatrolResults({ task_id: row.id, limit: 100 })
  patrolResults.value = res?.resData?.list || []
  patrolResultVisible.value = true
}

const annotationDialogVisible = ref(false)
const annotationSaving = ref(false)
const annotationForm = reactive({ id: '', name: '', camera_id: '', camera_name: '', atomic_code: '', prompt: '识别画面中的人员、车辆、安全帽和施工物料。', interval_minutes: 5, enabled: false })

const openAnnotationDialog = (row) => {
  Object.assign(annotationForm, row || {
    id: '', name: '', camera_id: '', camera_name: '', atomic_code: cloudModels.value[0]?.atomic_code || '',
    prompt: '识别画面中的人员、车辆、安全帽和施工物料。', interval_minutes: 5, enabled: false
  })
  annotationDialogVisible.value = true
}

const onAnnotationCameraChange = (value) => {
  annotationForm.camera_name = cameras.value.find(item => item.videoChannelId === value)?.channelName || ''
}

const saveAnnotation = async () => {
  if (!annotationForm.name || !annotationForm.camera_id) {
    proxy.$message.warning('请填写项目名称和摄像头')
    return
  }
  annotationSaving.value = true
  try {
    await proxy.$API.saveCloudAnnotation({ ...annotationForm })
    proxy.$message.success('标注项目已保存')
    annotationDialogVisible.value = false
    await refreshAll()
  } finally {
    annotationSaving.value = false
  }
}

const capturingId = ref('')
const captureNow = async (row) => {
  capturingId.value = row.id
  try {
    const res = await proxy.$API.captureCloudAnnotation({ id: row.id })
    if (res?.resData?.image_url) proxy.$message.success('已采集一张样本')
    else proxy.$message.warning('采集失败，请检查摄像头状态')
    await refreshAll()
  } finally {
    capturingId.value = ''
  }
}

const removeAnnotation = async (row) => {
  await proxy.$confirm(`删除标注项目「${row.name}」及其样本？`, '提示', { type: 'warning' })
  await proxy.$API.deleteCloudAnnotation({ id: row.id })
  proxy.$message.success('已删除')
  await refreshAll()
}

const samplesVisible = ref(false)
const samplesLoading = ref(false)
const samples = ref([])
const sampleStatus = ref('')
const currentProject = ref(null)

const showSamples = async (row) => {
  currentProject.value = row
  samplesVisible.value = true
  await loadSamples()
}

const loadSamples = async () => {
  if (!currentProject.value) return
  samplesLoading.value = true
  try {
    const res = await proxy.$API.cloudAnnotationSamples({
      project_id: currentProject.value.id,
      status: sampleStatus.value,
      limit: 200
    })
    samples.value = res?.resData?.list || []
  } finally {
    samplesLoading.value = false
  }
}

const reviewSample = async (sample, status) => {
  await proxy.$API.reviewCloudAnnotation({
    project_id: currentProject.value.id,
    sample_id: sample.id,
    status
  })
  proxy.$message.success(status === 'approved' ? '已通过' : '已驳回')
  await loadSamples()
  await refreshAll()
}

const reviewLoading = ref(false)
const reviewRows = ref([])
const reviewStats = reactive({ total: 0, yes: 0, no: 0, uncertain: 0, human: 0 })
const reviewVisible = ref(false)
const currentReview = ref(null)
const humanStatus = ref(1)
const humanNote = ref('')
const humanSaving = ref(false)

const loadReviews = async () => {
  reviewLoading.value = true
  try {
    const end = Date.now()
    const begin = end - 7 * 24 * 3600 * 1000
    const res = await proxy.$API.boxQueryEvent({ timeBegin: begin, timeEnd: end, pageNum: 1, pageSize: 200 })
    const rows = res?.resData?.rows || []
    const parsed = []
    for (const row of rows) {
      let property = {}
      try { property = typeof row.property === 'string' ? JSON.parse(row.property) : (row.property || {}) } catch {}
      const results = Array.isArray(property.vlmResults) ? property.vlmResults : []
      if (!results.length) continue
      const vlm = results[0] || {}
      parsed.push({ ...row, results, vlm })
    }
    reviewRows.value = parsed
    Object.assign(reviewStats, {
      total: parsed.length,
      yes: parsed.filter(item => item.vlm.decision === 'yes').length,
      no: parsed.filter(item => item.vlm.decision === 'no').length,
      uncertain: parsed.filter(item => item.vlm.decision === 'uncertain').length,
      human: parsed.filter(item => item.vlm.needHumanReview).length
    })
  } finally {
    reviewLoading.value = false
  }
}

const openReview = (row) => {
  currentReview.value = row
  const current = Number(row?.reviewStatus || 0)
  humanStatus.value = current >= 1 && current <= 3 ? current : 1
  humanNote.value = row?.reviewNote || ''
  reviewVisible.value = true
}

const saveHumanReview = async () => {
  if (!currentReview.value?.id || humanSaving.value) return
  humanSaving.value = true
  try {
    const res = await proxy.$API.boxSetEventReview({
      eventId: currentReview.value.id,
      reviewStatus: humanStatus.value,
      reviewNote: humanNote.value.trim(),
      operatorName: localStorage.getItem('account') || ''
    })
    const result = res?.resData || {}
    currentReview.value.reviewStatus = Number(result.reviewStatus || humanStatus.value)
    currentReview.value.reviewNote = result.reviewNote ?? humanNote.value.trim()
    currentReview.value.reviewedBy = result.reviewedBy || localStorage.getItem('account') || ''
    currentReview.value.reviewedAt = Number(result.reviewedAt || Date.now())
    const row = reviewRows.value.find(item => item.id === currentReview.value.id)
    if (row) Object.assign(row, currentReview.value)
    proxy.$message.success('人工复核结论已保存')
  } catch (error) {
    proxy.$message.error(error?.resMsg?.[0]?.msgText || '保存失败')
  } finally {
    humanSaving.value = false
  }
}

const onTabChange = (name) => {
  if (name === 'reviews') loadReviews()
  if (name === 'overview') refreshAll()
  if (name === 'infer') loadRecentEvents()
}

onMounted(() => {
  refreshAll()
  loadRecentEvents()
})
</script>

<style scoped lang="scss">
.cloud-workbench { padding: 0 0 28px; }
.cw-head { display: flex; align-items: flex-start; justify-content: space-between; gap: 20px; margin-bottom: 18px; }
.cw-head h1 { margin: 0; font-size: 24px; font-weight: 650; letter-spacing: -0.4px; }
.cw-head p { margin: 6px 0 0; color: var(--text-secondary); font-size: 13px; }
.cw-head-actions { display: flex; gap: 8px; flex-wrap: wrap; }
.cw-tabs :deep(.el-tabs__header) { margin-bottom: 18px; }
.cw-metric-grid { display: grid; grid-template-columns: repeat(6, minmax(0, 1fr)); gap: 12px; margin-bottom: 16px; }
.cw-metric-card { padding: 16px; border-radius: 10px; border: 1px solid var(--el-border-color-lighter); background: var(--el-bg-color); }
.cw-metric-label { color: var(--text-secondary); font-size: 12px; }
.cw-metric-value { margin: 8px 0 4px; font-size: 24px; font-weight: 650; }
.cw-metric-hint { color: var(--text-secondary); font-size: 12px; }
.cw-two-col { display: grid; grid-template-columns: minmax(0, 1fr) minmax(0, 1fr); gap: 16px; margin-bottom: 16px; }
.cw-panel { padding: 18px; border-radius: 12px; border: 1px solid var(--el-border-color-lighter); background: var(--el-bg-color); margin-bottom: 16px; }
.cw-panel-head { display: flex; align-items: flex-start; justify-content: space-between; gap: 16px; margin-bottom: 14px; }
.cw-panel-head h2 { margin: 0; font-size: 16px; }
.cw-panel-head p { margin: 4px 0 0; color: var(--text-secondary); font-size: 12px; }
.cw-migrate-alert { margin: 0 0 14px; }
.cw-empty { padding: 28px; text-align: center; color: var(--text-secondary); font-size: 13px; }
.cw-empty p { margin: 0 0 12px; line-height: 1.7; }
.cw-human-review { margin-top: 16px; padding-top: 16px; border-top: 1px solid var(--el-border-color-lighter); }
.cw-human-review-title { margin-bottom: 10px; font-size: 14px; font-weight: 600; }
.cw-human-review :deep(.el-textarea) { margin-top: 12px; }
.cw-infer-preview { margin: -4px 0 12px; }
.cw-infer-preview img { width: 100%; max-height: 180px; object-fit: contain; border-radius: 8px; background: var(--el-fill-color-lighter); }
.cw-model-list { display: flex; flex-direction: column; gap: 8px; }
.cw-model-row { display: flex; align-items: center; justify-content: space-between; gap: 12px; padding: 10px 12px; border-radius: 8px; background: var(--el-fill-color-lighter); }
.cw-model-main { display: flex; flex-direction: column; gap: 3px; min-width: 0; }
.cw-model-main span { color: var(--text-secondary); font-size: 12px; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.cw-test-result { margin-top: 12px; padding: 10px 12px; border-radius: 8px; font-size: 12px; }
.cw-test-result.ok { background: var(--el-color-success-light-9); color: var(--el-color-success); }
.cw-test-result.bad { background: var(--el-color-danger-light-9); color: var(--el-color-danger); }
.cw-capability-grid { display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 10px; }
.cw-capability { display: flex; flex-direction: column; align-items: flex-start; gap: 6px; padding: 14px; border-radius: 10px; border: 1px solid var(--el-border-color-lighter); background: var(--el-fill-color-blank); text-align: left; cursor: pointer; }
.cw-capability:hover { border-color: var(--el-color-primary); }
.cw-capability .el-icon { font-size: 20px; color: var(--el-color-primary); }
.cw-capability strong { font-size: 14px; }
.cw-capability span { color: var(--text-secondary); font-size: 12px; line-height: 1.5; }
.cw-infer-layout { align-items: start; }
.cw-form :deep(.el-form-item) { margin-bottom: 16px; }
.cw-file-name { margin-left: 10px; color: var(--text-secondary); font-size: 12px; }
.cw-result-grid { display: grid; grid-template-columns: repeat(4, minmax(0, 1fr)); gap: 10px; margin: 14px 0; }
.cw-result-grid div { padding: 10px; border-radius: 8px; background: var(--el-fill-color-lighter); }
.cw-result-grid span { display: block; color: var(--text-secondary); font-size: 12px; margin-bottom: 4px; }
.cw-result-grid strong { font-size: 14px; }
.cw-description { padding: 12px; border-radius: 8px; background: var(--el-fill-color-lighter); font-size: 13px; line-height: 1.7; }
.cw-suggestions { margin-top: 10px; color: var(--text-secondary); font-size: 13px; line-height: 1.8; }
.cw-json { margin: 0; max-height: 320px; overflow: auto; font-size: 12px; line-height: 1.6; }
.cw-unit { margin-left: 8px; color: var(--text-secondary); font-size: 12px; }
.cw-sample-toolbar { display: flex; align-items: center; justify-content: space-between; margin-bottom: 14px; }
.cw-sample-grid { display: grid; grid-template-columns: repeat(auto-fill, minmax(240px, 1fr)); gap: 14px; }
.cw-sample-card { border: 1px solid var(--el-border-color-lighter); border-radius: 10px; overflow: hidden; background: var(--el-bg-color); }
.cw-sample-image { width: 100%; height: 150px; display: block; background: #000; }
.cw-sample-body { padding: 10px; }
.cw-sample-time { color: var(--text-secondary); font-size: 12px; }
.cw-sample-desc { margin: 6px 0; font-size: 13px; line-height: 1.5; min-height: 40px; }
.cw-sample-labels { display: flex; flex-wrap: wrap; gap: 4px; margin-bottom: 8px; }
.cw-sample-actions { display: flex; gap: 8px; }
.cw-review-stats { display: grid; grid-template-columns: repeat(5, minmax(0, 1fr)); gap: 10px; margin-bottom: 14px; }
.cw-review-stats div { padding: 12px; border-radius: 8px; background: var(--el-fill-color-lighter); }
.cw-review-stats span { display: block; color: var(--text-secondary); font-size: 12px; }
.cw-review-stats strong { display: block; margin-top: 5px; font-size: 20px; }
@media (max-width: 1200px) {
  .cw-metric-grid { grid-template-columns: repeat(3, minmax(0, 1fr)); }
  .cw-two-col { grid-template-columns: 1fr; }
}
@media (max-width: 720px) {
  .cw-metric-grid, .cw-capability-grid, .cw-result-grid, .cw-review-stats { grid-template-columns: repeat(2, minmax(0, 1fr)); }
  .cw-head { flex-direction: column; }
}
</style>
