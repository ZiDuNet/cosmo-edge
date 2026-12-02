export default [
  // ── 运行总览 ──────────────
  {
    index: '/home',
    titleKey: 'nav.home',
    icon: 'el-icon-data-board',
    section: 'core',
  },

  // ── 接入与监控 ──────────────
  {
    index: '/videoAccess',
    titleKey: 'nav.videoAccess',
    icon: 'el-icon-video-camera',
    section: 'access'
  },
  {
    index: '/bigScreen/warnningScreen',
    titleKey: 'nav.liveDisplay',
    icon: 'el-icon-view',
    section: 'access',
  },
  {
    index: '/imageAnalysis',
    titleKey: 'nav.imageAnalysis',
    icon: 'el-icon-picture-outline',
    section: 'access',
  },

  // ── 任务编排 ──────────────
  {
    index: '/gam/countManagement',
    titleKey: 'nav.sceneTasks',
    icon: 'el-icon-monitor',
    section: 'task',
  },

  // ── 事件中心 ──────────────
  {
    index: '/eventQuery',
    titleKey: 'nav.eventCenter',
    icon: 'el-icon-document',
    section: 'event',
    children: [
      {
        index: '/eventQuery/alarmRecord',
        titleKey: 'nav.detectionAnalysis',
      },
      {
        index: '/eventQuery/faceBody',
        titleKey: 'nav.faceBody',
      },
      {
        index: '/eventQuery/carStatistics',
        titleKey: 'nav.vehicleAnalysis',
      },
      {
        index: '/eventQuery/trafficStatistics',
        titleKey: 'nav.countingStats',
      },
    ]
  },

  // ── 模型与 AI ──────────────
  {
    index: '/gam/atomicModel',
    titleKey: 'nav.modelRepository',
    icon: 'el-icon-box',
    section: 'resource',
  },
  {
    index: '/cloudModel',
    titleKey: 'nav.cloudModel',
    icon: 'el-icon-magic-stick',
    section: 'resource',
  },
  {
    index: '/basePicManagement',
    titleKey: 'nav.baseLibrary',
    icon: 'el-icon-picture-outline',
    section: 'resource',
    runMode: 1,
    children: [
      {
        index: '/basePicManagement/people',
        titleKey: 'nav.faceLibrary',
      },
      {
        index: '/basePicManagement/workClothes',
        titleKey: 'nav.uniformLibrary'
      },
      {
        index: '/basePicManagement/item',
        titleKey: 'nav.itemLibrary',
        hidden: true
      }
    ]
  },

  // ── 系统与联动 ──────────────
  {
    index: '/dataDocking/index',
    titleKey: 'nav.dataDocking',
    icon: 'el-icon-connection',
    section: 'system',
  },
  {
    index: '/audioManagement/audio',
    titleKey: 'nav.audioManagement',
    icon: 'el-icon-headset',
    section: 'system',
  },
  {
    index: '/peripheralManagement',
    titleKey: 'nav.peripheralManagement',
    icon: 'el-icon-mobile',
    section: 'system',
    runMode: 1,
    children: [
      {
        index: '/peripheralManagement/sound',
        titleKey: 'nav.networkSpeaker'
      }
    ]
  },
  {
    index: '/strategyManagement/linkageStrategy',
    titleKey: 'nav.linkageManagement',
    icon: 'el-icon-link',
    section: 'system',
    runMode: 1
  },
  {
    index: '/systemManagement',
    titleKey: 'nav.systemManagement',
    icon: 'el-icon-setting',
    section: 'system',
    children: [
      {
        index: '/systemManagement/systemConfig',
        titleKey: 'nav.systemSettings'
      },
      {
        index: '/systemManagement/netConfig',
        titleKey: 'nav.networkSettings'
      },
      {
        index: '/systemManagement/systemMaintain',
        titleKey: 'nav.systemMaintenance'
      },
      {
        index: '/systemManagement/customConfig',
        titleKey: 'nav.personalization'
      },
      {
        index: '/systemManagement/userManagement',
        titleKey: 'nav.userManagement',
        adminOnly: true
      }
    ]
  }
]
