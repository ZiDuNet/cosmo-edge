import { request } from '@/utils/request'
export default {
  // 算法管理分页列表
  algorithmInquire: data => {
    return request({
      url: '/gtw/cwai/algorithm/page',
      method: 'post',
      data
    })
  },
  // 编排动作
  atomicActionList: (data) => {
    return request({
      url: '/gtw/cwai/atomic/action/list',
      method: 'post',
      data
    })
  },
  // 查询原子模型列表接口
  atomicModelList: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/list',
      method: 'post',
      data
    })
  },
  // 编排算法详情接口
  algorithmLayoutDetail: (data) => {
    return request({
      url: '/gtw/cwai/algorithm/layout/detail',
      method: 'post',
      data
    })
  },
  // 保存编排算法
  saveAlgorithmLayout: (data) => {
    return request({
      url: '/gtw/cwai/algorithm/layout/save',
      method: 'post',
      data
    })
  },
  // 列表查询场景算法接口
  algorithmLayoutList: (data) => {
    return request({
      url: '/gtw/cwai/algorithm/layout/list',
      method: 'post',
      data
    })
  },
  // 添加场景算法接口
  addAlgorithmLayout: (data) => {
    return request({
      url: '/gtw/cwai/algorithm/add',
      method: 'post',
      data
    })
  },
  boxUpdateAlgorithmLayout: (data) => {
    return request({
      url: '/gtw/cwai/algorithm/update',
      method: 'post',
      data
    })
  },
  boxDeleteAlgorithmLayout: (data) => {
    return request({
      url: '/gtw/cwai/algorithm/delete',
      method: 'post',
      data
    })
  },
  // 导出编排算法
  exportAlgorithmLayout: () => {
    return '/gtw/cwai/algorithm/layout/export'
  },
  //分页查询原子模型接口 
  getAtomicModelPage: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/page',
      method: 'post',
      data
    })
  },
  syncAlgParamToTaskConfig: (data) => {
    return request({
      url: '/gtw/cwai/task/syncAlgParamToTaskConfig',
      method: 'post',
      data
    })
  },
  exportSingleAlg: () => {
    return '/gtw/cwai/algorithm/layout/exportSingleAlg'
  },
  // 创建图片分析任务
  pTaskCreate: data => {
    return request({
      url: '/gtw/cwai/aihost/PTaskCreate',
      method: 'post',
      data,
      timeout: 120000
    })
  },
  // 取消图片分析任务
  pTaskCancle: data => {
    return request({
      url: '/gtw/cwai/aihost/PTaskCancle',
      method: 'post',
      data,
      timeout: 30000
    })
  },
  // 图片分析接口
  imageAnalysis: data => {
    return request({
      url: '/gtw/cwai/aihost/PTaskDetectPic',
      method: 'post',
      data,
      timeout: 60000
    })
  },
  // 查询原子模型配置接口
  getModelConfig: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/getConfig',
      method: 'post',
      data
    })
  },
  // 查询本机已编译/可用的推理后端
  getInferenceBackends: () => {
    return request({
      url: '/gtw/cwai/System/InferenceBackends',
      method: 'post',
      data: {}
    })
  },
  // 保存原子模型配置接口
  saveModelConfig: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/saveConfig',
      method: 'post',
      data
    })
  },
  // 导出原子模型配置接口
  exportModelConfig: () => {
    return '/gtw/cwai/atomic/model/exportConfig'
  },
  // 上传原子模型配置接口
  uploadAtomicModelTemp: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/uploadTemp',
      method: 'post',
      data,
    })
  },
  cancelAtomicModelUpload: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/cancelUpload',
      method: 'post',
      data,
      silentError: true
    })
  },
  getUploadCapabilities: () => {
    return request({
      url: '/gtw/cwai/atomic/model/uploadCapabilities',
      method: 'post',
      data: {},
      silentError: true
    })
  },
  // 添加原子模型接口
  addAtomicModel: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/add',
      method: 'post',
      data
    })
  },
  // 导入模型接口
  importModel: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/importModel',
      method: 'post',
      data
    })
  },
  // 云端大模型 Provider
  cloudProviderList: () => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/providers/list',
      method: 'post',
      data: {}
    })
  },
  saveCloudProvider: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/providers/save',
      method: 'post',
      data
    })
  },
  deleteCloudProvider: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/providers/delete',
      method: 'post',
      data
    })
  },
  testCloudProvider: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/providers/test',
      method: 'post',
      data
    })
  },
  testCloudProviderConfig: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/providers/testConfig',
      method: 'post',
      data
    })
  },
  listCloudProviderModels: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/providers/models',
      method: 'post',
      data
    })
  },
  cloudModelList: () => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/models/list',
      method: 'post',
      data: {}
    })
  },
  saveCloudModel: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/models/save',
      method: 'post',
      data
    })
  },
  deleteCloudModel: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/models/delete',
      method: 'post',
      data
    })
  },
  testCloudModel: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/models/test',
      method: 'post',
      data
    })
  },
  cloudModelMetrics: () => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/metrics',
      method: 'post',
      data: {},
      silentError: true
    })
  },
  cloudInfer: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/infer',
      method: 'post',
      data,
      timeout: 120000
    })
  },
  cloudStudioOverview: () => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/studio/overview',
      method: 'post',
      data: {},
      silentError: true
    })
  },
  cloudPatrolList: () => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/patrol/list',
      method: 'post',
      data: {}
    })
  },
  saveCloudPatrol: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/patrol/save',
      method: 'post',
      data
    })
  },
  deleteCloudPatrol: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/patrol/delete',
      method: 'post',
      data
    })
  },
  runCloudPatrol: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/patrol/run',
      method: 'post',
      data,
      timeout: 120000
    })
  },
  cloudPatrolResults: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/patrol/results',
      method: 'post',
      data
    })
  },
  cloudAnnotationList: () => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/annotation/list',
      method: 'post',
      data: {}
    })
  },
  saveCloudAnnotation: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/annotation/save',
      method: 'post',
      data
    })
  },
  deleteCloudAnnotation: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/annotation/delete',
      method: 'post',
      data
    })
  },
  captureCloudAnnotation: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/annotation/capture',
      method: 'post',
      data,
      timeout: 120000
    })
  },
  cloudAnnotationSamples: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/annotation/samples',
      method: 'post',
      data
    })
  },
  reviewCloudAnnotation: (data) => {
    return request({
      url: '/gtw/cwai/atomic/model/cloud/annotation/review',
      method: 'post',
      data
    })
  }
}
