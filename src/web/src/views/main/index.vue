<script>
export default {
  name: 'MainLayout'
}
</script>

<script setup>
import { computed, reactive, ref, watch, onMounted, onBeforeUnmount, getCurrentInstance } from 'vue'
import { useRouter, useRoute } from 'vue-router'
import { SwitchButton, Menu, House, View, Document, VideoCamera, Connection, Cpu, Picture, Headset, Iphone, Link, Setting, DataBoard, Monitor, Box, MagicStick } from '@element-plus/icons-vue'
import EventBus from '@/components/eventBus.js'
import OnboardingGuide from '@/components/OnboardingGuide.vue'
import ThemeSwitcher from '@/components/ThemeSwitcher.vue'
import NotificationCenter from '@/components/NotificationCenter.vue'
import menuData from './menu.js'
import md5 from 'js-md5'
import { currentLocale, localeOptions, setLocale, t, tShort } from '@/i18n'
import { DEFAULT_LOGO, applyFavicon, persistLogoUrl, resolveLogoUrl } from '@/utils/branding'

const router = useRouter()
const route = useRoute()
const { proxy } = getCurrentInstance()

const isCollapse = ref(false)
const activeMenu = ref('/home')
const openedMenus = ref([])
const username = computed(() => localStorage.getItem('account') || t('common.admin'))
const userMenuOpen = ref(false)
const changePwdVisible = ref(false)
const changePwdForm = ref({
  oldPassword: '',
  newPassword: '',
  confirmPassword: ''
})
const DEFAULT_PLATFORM_NAME = computed(() => t('system.defaultPlatformName'))
const normalizePlatformName = (name) => {
  const defaults = ['智能终端管理平台', '智能终端管理系统', '智能盒子', '边缘智能中枢', 'Edge Intelligence Box', 'Edge Intelligence Hub']
  if (!name || defaults.includes(name)) {
    return DEFAULT_PLATFORM_NAME.value
  }
  return name
}
const platformName = ref(normalizePlatformName(localStorage.getItem('platformName') || window.getGlobalConfig?.()?.platformName))
const logoSrc = ref(resolveLogoUrl(localStorage.getItem('logoUrl')))
const handleLogoError = () => {
  logoSrc.value = DEFAULT_LOGO
  localStorage.removeItem('logoUrl')
}
const rebooting = ref(false)
const rebootSeconds = ref(60)
let rebootTimer = null

// ── 顶部全局实时指标 ──
const runtimeMetrics = reactive({
  rxBps: null,
  txBps: null,
  decodeFps: null,
  inferenceFps: null,
  processedFps: null,
  previewStreams: 0
})
let runtimeMetricsTimer = null
let runtimeMetricsBaseline = null

const asCounter = (value) => {
  const numeric = Number(value)
  return Number.isFinite(numeric) && numeric >= 0 ? numeric : 0
}

const formatByteRate = (value) => {
  if (!Number.isFinite(value)) return '--'
  if (value < 1024) return `${Math.round(value)} B/s`
  if (value < 1024 * 1024) return `${(value / 1024).toFixed(1)} KB/s`
  if (value < 1024 * 1024 * 1024) return `${(value / (1024 * 1024)).toFixed(1)} MB/s`
  return `${(value / (1024 * 1024 * 1024)).toFixed(2)} GB/s`
}

const formatFrameRate = (value) => {
  if (!Number.isFinite(value)) return '--'
  return value >= 100 ? `${Math.round(value)}` : value.toFixed(1)
}

const formattedMetrics = computed(() => ({
  rx: formatByteRate(runtimeMetrics.rxBps),
  tx: formatByteRate(runtimeMetrics.txBps),
  decode: formatFrameRate(runtimeMetrics.decodeFps),
  inference: formatFrameRate(runtimeMetrics.inferenceFps),
  processed: formatFrameRate(runtimeMetrics.processedFps)
}))

const refreshRuntimeMetrics = () => {
  if (document.hidden) return
  proxy.$API.queryRuntimeMetrics().then((res) => {
    const data = res?.resData
    if (!data) return

    const sample = {
      sampledAtMs: asCounter(data.sampledAtMs) || Date.now(),
      rx: asCounter(data.networkRxBytes),
      tx: asCounter(data.networkTxBytes),
      decoded: asCounter(data.decodedFrames),
      inference: asCounter(data.inferenceFrames),
      processed: asCounter(data.processedFrames)
    }
    runtimeMetrics.previewStreams = asCounter(data.activePreviewStreams)

    const previous = runtimeMetricsBaseline
    runtimeMetricsBaseline = sample
    if (!previous) return

    const seconds = (sample.sampledAtMs - previous.sampledAtMs) / 1000
    if (seconds <= 0.5 || seconds > 15) {
      runtimeMetrics.rxBps = null
      runtimeMetrics.txBps = null
      runtimeMetrics.decodeFps = null
      runtimeMetrics.inferenceFps = null
      runtimeMetrics.processedFps = null
      return
    }

    const rate = (current, before) => {
      if (current < before) return null
      return (current - before) / seconds
    }
    runtimeMetrics.rxBps = rate(sample.rx, previous.rx)
    runtimeMetrics.txBps = rate(sample.tx, previous.tx)
    runtimeMetrics.decodeFps = rate(sample.decoded, previous.decoded)
    runtimeMetrics.inferenceFps = rate(sample.inference, previous.inference)
    runtimeMetrics.processedFps = rate(sample.processed, previous.processed)
  }).catch(() => {})
}

// 按 section 分组菜单
const sectionLabels = { core: '', access: 'nav.sectionAccess', task: 'nav.sectionTask', event: 'nav.sectionEvent', resource: 'nav.sectionResource', system: 'nav.sectionSystem' }
const sectionOrder = ['core', 'access', 'task', 'event', 'resource', 'system']
const currentRole = ref(localStorage.getItem('role') || 'admin')
const visibleMenu = (items) => items
  .filter(item => !item.adminOnly || currentRole.value === 'admin')
  .map(item => ({
    ...item,
    children: item.children
      ? item.children.filter(child => !child.adminOnly || currentRole.value === 'admin')
      : item.children
  }))
const sectionedMenu = sectionOrder.map(section => ({
  section,
  label: sectionLabels[section],
  items: visibleMenu(menuData.filter(item => (item.section || 'core') === section))
}))

const currentLanguage = currentLocale
const changeLanguage = (locale) => {
  setLocale(locale)
}

// When locale changes, re-evaluate the default platform name for sidebar + title
watch(currentLocale, () => {
  // Only update if using the default (not a user-customized system name)
  const stored = localStorage.getItem('platformName')
  const normalized = normalizePlatformName(stored || window.getGlobalConfig?.()?.platformName)
  platformName.value = normalized
  document.title = normalized
})
const menuTitle = (item) => {
  return item.titleKey ? tShort(item.titleKey, 'sidebar.menu') : ''
}

// 根据当前路由初始化激活菜单和展开的父菜单
const initMenuState = () => {
  const currentPath = route.path
  activeMenu.value = currentPath
  
  // 查找并展开包含当前路由的父菜单
  menuData.forEach(item => {
    if (item.children && item.children.length > 0) {
      const hasActiveChild = item.children.some(child => child.index === currentPath)
      if (hasActiveChild && !openedMenus.value.includes(item.index)) {
        openedMenus.value.push(item.index)
      }
    }
  })
}

// 记录进入编排页前侧边栏的原始状态
let sidebarStateBeforeArrange = null

// 监听路由变化，同步菜单状态
watch(() => route.path, (newPath, oldPath) => {
  activeMenu.value = newPath
  
  // 自动展开包含当前路由的父菜单
  menuData.forEach(item => {
    if (item.children && item.children.length > 0) {
      const hasActiveChild = item.children.some(child => child.index === newPath)
      if (hasActiveChild && !openedMenus.value.includes(item.index)) {
        openedMenus.value.push(item.index)
      }
    }
  })

  // 进入编排页面时自动收起侧边栏，增大画幅
  const isArrangePage = newPath.includes('/arrangeDetail')
  const wasArrangePage = oldPath && oldPath.includes('/arrangeDetail')

  if (isArrangePage && !wasArrangePage) {
    sidebarStateBeforeArrange = isCollapse.value
    if (!isCollapse.value) {
      isCollapse.value = true
      EventBus.$emit('layout:resize')
    }
  } else if (!isArrangePage && wasArrangePage && sidebarStateBeforeArrange !== null) {
    // 离开编排页时恢复侧边栏原始状态
    isCollapse.value = sidebarStateBeforeArrange
    sidebarStateBeforeArrange = null
    EventBus.$emit('layout:resize')
  }
})

// 切换侧边栏折叠状态
const toggleCollapse = () => {
  isCollapse.value = !isCollapse.value
  EventBus.$emit('layout:resize')
}

// 处理菜单点击
const handleMenuClick = (item) => {
  if (item.children && item.children.length > 0) {
    // 有子菜单，切换展开/收起
    const index = openedMenus.value.indexOf(item.index)
    if (index > -1) {
      openedMenus.value.splice(index, 1)
    } else {
      openedMenus.value.push(item.index)
    }
  } else {
    // 无子菜单，直接跳转
    activeMenu.value = item.index
    router.push(item.index)
  }
}

// 处理子菜单点击
const handleSubMenuClick = (subItem) => {
  activeMenu.value = subItem.index
  router.push(subItem.index)
}

// 判断菜单是否展开
const isMenuOpen = (index) => {
  return openedMenus.value.includes(index)
}

// 判断菜单是否激活
const isMenuActive = (index) => {
  return activeMenu.value === index || activeMenu.value.startsWith(index + '/')
}

// 菜单图标映射到 Element Plus 图标组件
const iconMap = {
  'el-icon-s-home': House,
  'el-icon-data-board': DataBoard,
  'el-icon-monitor': Monitor,
  'el-icon-box': Box,
  'el-icon-magic-stick': MagicStick,
  'el-icon-view': View,
  'el-icon-document': Document,
  'el-icon-video-camera': VideoCamera,
  'el-icon-connection': Connection,
  'el-icon-cpu': Cpu,
  'el-icon-picture-outline': Picture,
  'el-icon-headset': Headset,
  'el-icon-mobile': Iphone,
  'el-icon-link': Link,
  'el-icon-setting': Setting
}
const getIconComp = (icon) => iconMap[icon] || Menu

const handleSidebarCollapse = () => {
  if (!isCollapse.value) {
    isCollapse.value = true
    EventBus.$emit('layout:resize')
  }
}

const handleSidebarExpand = () => {
  if (isCollapse.value) {
    isCollapse.value = false
    EventBus.$emit('layout:resize')
  }
}

// 组件挂载时初始化菜单状态
onMounted(() => {
  initMenuState()
  document.addEventListener('click', handleGlobalClick)
  getSystemConfig()
  refreshRuntimeMetrics()
  runtimeMetricsTimer = setInterval(refreshRuntimeMetrics, 3000)

  // 如果初始路由就是编排页，立即收起侧边栏
  if (route.path.includes('/arrangeDetail')) {
    sidebarStateBeforeArrange = false
    isCollapse.value = true
  }

  // 子页面可通过事件控制侧边栏收起/展开
  EventBus.$on('sidebar:collapse', handleSidebarCollapse)
  EventBus.$on('sidebar:expand', handleSidebarExpand)
})

onBeforeUnmount(() => {
  document.removeEventListener('click', handleGlobalClick)
  if (rebootTimer) {
    clearInterval(rebootTimer)
    rebootTimer = null
  }
  if (runtimeMetricsTimer) {
    clearInterval(runtimeMetricsTimer)
    runtimeMetricsTimer = null
  }
  EventBus.$off('sidebar:collapse', handleSidebarCollapse)
  EventBus.$off('sidebar:expand', handleSidebarExpand)
})

const toggleUserMenu = (e) => {
  userMenuOpen.value = !userMenuOpen.value
  e?.stopPropagation?.()
}

const handleGlobalClick = () => {
  userMenuOpen.value = false
}

const handleLogout = () => {
  userMenuOpen.value = false
  localStorage.removeItem('mtk')
  localStorage.removeItem('token')
  localStorage.removeItem('account')
  localStorage.removeItem('platformType')
  localStorage.removeItem('runMode')
  localStorage.removeItem('playedCameraList')
  localStorage.removeItem('dialog')
  router.replace('/boxLogin')
}

const openChangePwd = (e) => {
  e?.stopPropagation?.()
  userMenuOpen.value = false
  changePwdVisible.value = true
}

const handleResetOnboarding = async (e) => {
  e?.stopPropagation?.()
  userMenuOpen.value = false
  try {
    await proxy.$API.resetOnboarding({})
    localStorage.removeItem('onboarding_completed')
    localStorage.setItem('onboarding_active', 'true')
    proxy.$message.success(t('onboarding.resetSucceeded'))
  } catch {
    proxy.$message.error(t('onboarding.resetFailed'))
  }
}

const submitChangePwd = () => {
  if (!changePwdForm.value.oldPassword || !changePwdForm.value.newPassword) {
    proxy.$message.warning(t('validate.oldNewPasswordRequired'))
    return
  }
  if (changePwdForm.value.newPassword !== changePwdForm.value.confirmPassword) {
    proxy.$message.warning(t('validate.passwordMismatch'))
    return
  }
  const params = {
    passwdOld: md5(changePwdForm.value.oldPassword),
    passwdNew: md5(changePwdForm.value.newPassword),
    mtk: localStorage.getItem('mtk') || ''
  }
  proxy.$API.boxModifyPassword(params).then(() => {
    proxy.$message.success(t('system.passwordChangedLoginAgain'))
    changePwdVisible.value = false
    handleLogout()
  })
}

const getSystemConfig = async () => {
  try {
    const res = await proxy.$API.boxGetLogo({})
    const { resData } = res || {}
    if (resData?.logoUrl) {
      logoSrc.value = persistLogoUrl(resData.logoUrl)
      applyFavicon(logoSrc.value)
    } else {
      logoSrc.value = DEFAULT_LOGO
      localStorage.removeItem('logoUrl')
      applyFavicon(DEFAULT_LOGO)
    }
    if (resData?.systemName) {
      const name = normalizePlatformName(resData.systemName)
      platformName.value = name
      localStorage.setItem('platformName', name)
      document.title = name
    }
  } catch (e) {
    // 忽略获取失败，使用本地缓存或默认值
  }
}

const handleReboot = () => {
  proxy.$confirm(t('system.rebootConfirm'), t('common.notice'), {
    type: 'warning',
    confirmButtonText: t('action.reboot'),
    cancelButtonText: t('action.cancel')
  }).then(() => {
    proxy.$API.boxResetSystem({ resetOperation: 0 }).then(() => {
      rebooting.value = true
      rebootSeconds.value = 60
      if (rebootTimer) clearInterval(rebootTimer)
      rebootTimer = setInterval(() => {
        if (rebootSeconds.value > 0) {
          rebootSeconds.value -= 1
        } else {
          clearInterval(rebootTimer)
          rebootTimer = null
          localStorage.removeItem('token')
          localStorage.removeItem('mtk')
          window.location.hash = '#/boxLogin'
        }
      }, 1000)
    })
  })
}
</script>

<template>
  <div class="main-container">
    <!-- 侧边栏 -->
    <aside class="sidebar" :class="{ 'is-collapse': isCollapse }">
      <div class="sidebar-header">
        <div class="logo">
          <img class="logo-image" :src="logoSrc" alt="logo" @error="handleLogoError" />
          <span v-show="!isCollapse" class="logo-text">{{ platformName }}</span>
        </div>
        <button class="collapse-btn" @click="toggleCollapse">
          <svg v-if="!isCollapse" viewBox="0 0 24 24" fill="none" stroke="currentColor">
            <path stroke-linecap="round" stroke-linejoin="round" stroke-width="2" d="M11 19l-7-7 7-7m8 14l-7-7 7-7" />
          </svg>
          <svg v-else viewBox="0 0 24 24" fill="none" stroke="currentColor">
            <path stroke-linecap="round" stroke-linejoin="round" stroke-width="2" d="M13 5l7 7-7 7M5 5l7 7-7 7" />
          </svg>
        </button>
      </div>

      <nav class="menu-container">
        <template v-for="(group, gi) in sectionedMenu" :key="group.section">
          <!-- 分区标签 -->
          <div v-if="group.label && !isCollapse" class="menu-section-label">{{ t(group.label) }}</div>
          <div v-if="gi > 0" class="menu-section-divider"></div>

          <template v-for="item in group.items" :key="item.index">
            <div
              v-if="!item.hidden"
              class="menu-item-wrapper"
              :id="'onboarding-menu-' + item.index.replace(/\//g, '-').replace(/^-/, '')"
            >
              <!-- 主菜单项 -->
              <div
                class="menu-item"
                :class="{ 
                  'is-active': isMenuActive(item.index) && !item.children,
                  'has-children': item.children && item.children.length > 0
                }"
                @click="handleMenuClick(item)"
              >
                <el-icon class="menu-icon">
                  <component :is="getIconComp(item.icon)" />
                </el-icon>
                <span v-show="!isCollapse" class="menu-title">{{ menuTitle(item) }}</span>
                <svg
                  v-if="item.children && item.children.length > 0 && !isCollapse"
                  class="menu-arrow"
                  :class="{ 'is-open': isMenuOpen(item.index) }"
                  viewBox="0 0 24 24"
                  fill="none"
                  stroke="currentColor"
                >
                  <path stroke-linecap="round" stroke-linejoin="round" stroke-width="2" d="M19 9l-7 7-7-7" />
                </svg>
              </div>

              <!-- 子菜单 -->
              <transition name="submenu">
                <div
                  v-if="item.children && item.children.length > 0 && isMenuOpen(item.index) && !isCollapse"
                  class="submenu-container"
                >
                  <template v-for="subItem in item.children" :key="subItem.index">
                    <div
                      v-if="!subItem.hidden"
                      class="submenu-item"
                      :class="{ 'is-active': activeMenu === subItem.index }"
                      @click.stop="handleSubMenuClick(subItem)"
                    >
                      <span class="submenu-title">{{ menuTitle(subItem) }}</span>
                    </div>
                  </template>
                </div>
              </transition>
            </div>
          </template>
        </template>
      </nav>
    </aside>

    <!-- 主内容区 -->
    <div class="main-content">
      <header class="main-header">
        <div class="header-left">
          <div class="global-metrics">
            <span
              class="metric-chip metric-network"
              :title="`${t('metrics.downloadTitle')} / ${t('metrics.uploadTitle')}`"
            >
              <span class="metric-arrow metric-down">↓</span>
              <span class="metric-value">{{ formattedMetrics.rx }}</span>
              <span class="metric-arrow metric-up">↑</span>
              <span class="metric-value">{{ formattedMetrics.tx }}</span>
            </span>
            <span class="metric-chip metric-decode" :title="t('metrics.decodeTitle')">
              <span class="metric-label">{{ t('metrics.decode') }}</span>
              <span class="metric-value">{{ formattedMetrics.decode }}</span>
              <span class="metric-unit">FPS</span>
            </span>
            <span class="metric-chip metric-inference" :title="t('metrics.inferenceTitle')">
              <span class="metric-label">{{ t('metrics.inference') }}</span>
              <span class="metric-value">{{ formattedMetrics.inference }}</span>
              <span class="metric-unit">FPS</span>
            </span>
            <span class="metric-chip metric-processed" :title="t('metrics.processedTitle')">
              <span class="metric-label">{{ t('metrics.processed') }}</span>
              <span class="metric-value">{{ formattedMetrics.processed }}</span>
              <span class="metric-unit">{{ t('metrics.imagesPerSecond') }}</span>
            </span>
            <span class="metric-chip metric-streams" :title="t('metrics.streamsTitle')">
              <span class="metric-label">{{ t('metrics.streams') }}</span>
              <span class="metric-value">{{ runtimeMetrics.previewStreams }}</span>
            </span>
          </div>
        </div>
        <div class="header-right">
          <NotificationCenter />
          <ThemeSwitcher />
          <button class="header-btn" @click="handleReboot">
              <el-icon><SwitchButton /></el-icon>
          </button>
          <el-select
            v-model="currentLanguage"
            class="locale-select"
            size="small"
            @change="changeLanguage"
          >
            <el-option
              v-for="item in localeOptions"
              :key="item.value"
              :label="item.label || t(item.labelKey)"
              :value="item.value"
            />
          </el-select>
          <div class="user-info" @click.stop="toggleUserMenu">
            <div class="avatar">
              <svg viewBox="0 0 24 24" fill="none" stroke="currentColor">
                <path stroke-linecap="round" stroke-linejoin="round" stroke-width="2" d="M16 7a4 4 0 11-8 0 4 4 0 018 0zM12 14a7 7 0 00-7 7h14a7 7 0 00-7-7z" />
              </svg>
            </div>
            <span class="username">{{ username }}</span>
            <svg class="user-caret" viewBox="0 0 24 24" fill="none" stroke="currentColor">
              <path stroke-linecap="round" stroke-linejoin="round" stroke-width="2" d="M19 9l-7 7-7-7" />
            </svg>
            <div v-if="userMenuOpen" class="user-dropdown" @click.stop>
              <div class="dropdown-item" @click="openChangePwd">{{ t('action.changePassword') }}</div>
              <div class="dropdown-item" @click="handleResetOnboarding">{{ t('action.resetOnboarding') }}</div>
              <div class="dropdown-divider"></div>
              <div class="dropdown-item danger" @click="handleLogout">{{ t('action.logout') }}</div>
            </div>
          </div>
        </div>
      </header>

      <main class="content-area" id="content-area">
        <router-view v-slot="{ Component }">
          <keep-alive include="ImageAnalysis">
            <component :is="Component" />
          </keep-alive>
        </router-view>
        <!-- Onboarding guide overlay -->
        <OnboardingGuide ref="onboardingGuideRef" />
      </main>
      <div v-if="rebooting" class="reboot-mask">
        <div class="reboot-dialog">
          <div class="reboot-title">{{ t('system.rebooting') }}</div>
          <div class="reboot-sub">{{ t('system.remainingSeconds', { n: rebootSeconds }) }}</div>
          <div class="reboot-spinner"></div>
        </div>
      </div>

      <el-dialog v-model="changePwdVisible" :title="t('action.changePassword')" width="420px" center>
        <el-form :label-width="currentLocale === 'en-US' ? '180px' : '90px'" size="small">
          <el-form-item :label="t('field.oldPassword')">
            <el-input v-model="changePwdForm.oldPassword" type="password" show-password></el-input>
          </el-form-item>
          <el-form-item :label="t('field.newPassword')">
            <el-input v-model="changePwdForm.newPassword" type="password" show-password></el-input>
          </el-form-item>
          <el-form-item :label="t('field.confirmPassword')">
            <el-input v-model="changePwdForm.confirmPassword" type="password" show-password></el-input>
          </el-form-item>
        </el-form>
        <template #footer>
          <span class="dialog-footer">
            <el-button @click="changePwdVisible = false" size="small">{{ t('action.cancel') }}</el-button>
            <el-button type="primary" @click="submitChangePwd" size="small">{{ t('action.save') }}</el-button>
          </span>
        </template>
      </el-dialog>
    </div>
  </div>
</template>

<style lang="scss" scoped>
.main-container {
  display: flex;
  height: 100vh;
  background: var(--bg-primary);
  color: var(--text-primary);
}

.sidebar {
  width: 216px;
  flex-shrink: 0;
  background: var(--nav-bg);
  color: var(--nav-text);
  border-right: 1px solid var(--nav-border);
  transition: width .2s ease;
  display: flex;
  flex-direction: column;
}

.sidebar.is-collapse {
  width: 62px;
}

.sidebar.is-collapse .menu-title, .sidebar.is-collapse .submenu-container, .sidebar.is-collapse .menu-arrow {
  display: none;
}

.sidebar-header {
  height: 56px;
  flex-shrink: 0;
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 4px;
  padding: 0 12px;
  border-bottom: 1px solid var(--nav-border);
}

.logo {
  display: flex;
  align-items: center;
  gap: 8px;
  flex: 1;
  min-width: 0;
}

.logo-icon {
  width: 28px;
  height: 28px;
  color: var(--primary-color);
  flex-shrink: 0;
}

.logo-image {
  width: 30px;
  height: 30px;
  border-radius: 6px;
  object-fit: contain;
  background: var(--nav-logo-bg);
  flex-shrink: 0;
}

.logo-text {
  font-size: 14px;
  font-weight: 650;
  color: var(--nav-brand-text);
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}

.collapse-btn {
  width: 24px;
  height: 28px;
  border: 0;
  background: none;
  color: var(--nav-icon);
  border-radius: 5px;
  cursor: pointer;
  display: flex;
  align-items: center;
  justify-content: center;
  flex-shrink: 0;
}

.collapse-btn svg {
  width: 13px;
  height: 13px;
}

.collapse-btn:hover {
  background: var(--nav-hover-bg);
  color: var(--nav-hover-text);
}

.sidebar.is-collapse .sidebar-header {
  padding: 0 8px;
  justify-content: center;
  gap: 0;
}

.sidebar.is-collapse .logo {
  display: none;
}

.sidebar.is-collapse .collapse-btn {
  width: 36px;
}

.menu-container {
  flex: 1;
  overflow-y: auto;
  overflow-x: hidden;
  padding: 12px 10px 20px;
}

.menu-container::-webkit-scrollbar {
  width: 4px;
}

.menu-container::-webkit-scrollbar-thumb {
  background: var(--nav-scrollbar);
  border-radius: 2px;
}

.menu-section-label {
  font-size: 11px;
  font-weight: 500;
  color: var(--nav-muted);
  letter-spacing: .4px;
  padding: 13px 12px 5px;
}

.menu-section-divider {
  display: none;
}

.menu-item-wrapper {
  margin-bottom: 3px;
}

.menu-item {
  display: flex;
  align-items: center;
  min-height: 38px;
  padding: 9px 11px;
  border-radius: 6px;
  cursor: pointer;
  transition: background .15s, color .15s;
  position: relative;
  gap: 10px;
}

.menu-item:hover {
  background: var(--nav-hover-bg);
}

.menu-item.is-active {
  background: var(--nav-active-bg);
  box-shadow: var(--nav-active-shadow);
  color: var(--nav-active-text);
}

.menu-item.is-active .menu-icon, .menu-item.is-active .menu-title {
  color: var(--nav-active-text);
}

.menu-item.is-active .menu-title {
  font-weight: 600;
}

.menu-icon {
  width: 18px;
  height: 18px;
  font-size: 18px;
  flex-shrink: 0;
  display: flex;
  align-items: center;
  justify-content: center;
  color: var(--nav-icon);
}

.menu-title {
  flex: 1;
  font-size: 13px;
  font-weight: 400;
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
  color: var(--nav-text);
}

.menu-arrow {
  width: 13px;
  height: 13px;
  transition: transform .2s ease;
  flex-shrink: 0;
  color: var(--nav-icon);
}

.menu-arrow.is-open {
  transform: rotate(180deg);
}

.submenu-container {
  margin: 3px 0 4px 20px;
  overflow: hidden;
  border-left: 1px solid var(--nav-border);
  padding-left: 8px;
}

.submenu-item {
  padding: 8px 10px;
  border-radius: 5px;
  cursor: pointer;
  transition: background .15s;
  margin-bottom: 2px;
}

.submenu-item:hover {
  background: var(--nav-hover-bg);
}

.submenu-item.is-active {
  background: var(--nav-active-bg);
}

.submenu-item.is-active .submenu-title {
  color: var(--nav-active-text);
  font-weight: 500;
}

.submenu-title {
  font-size: 12px;
  color: var(--nav-text);
}

.submenu-enter-active, .submenu-leave-active {
  transition: opacity .15s, transform .15s;
}

.submenu-enter-from, .submenu-leave-to {
  opacity: 0;
  transform: translateY(-4px);
}

.main-content {
  flex: 1;
  min-width: 0;
  display: flex;
  flex-direction: column;
  overflow: hidden;
}

.main-header {
  height: 56px;
  flex-shrink: 0;
  background: var(--bg-shell, var(--bg-white));
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 0 24px;
  border-bottom: 1px solid var(--border-color);
  z-index: 10;
}

.header-left {
  display: flex;
  align-items: center;
  flex: 1;
  min-width: 0;
}

.global-metrics {
  display: flex;
  align-items: center;
  gap: 6px;
  min-width: 0;
  overflow: hidden;
}

.metric-chip {
  display: inline-flex;
  align-items: center;
  gap: 5px;
  flex-shrink: 0;
  padding: 4px 8px;
  border: 1px solid var(--border-color);
  border-radius: 6px;
  background: var(--bg-primary);
  font-size: 12px;
  line-height: 1;
  white-space: nowrap;
}

.metric-network {
  gap: 3px;
}

.metric-label {
  color: var(--text-secondary);
}

.metric-value {
  color: var(--text-primary);
  font-weight: 600;
  font-variant-numeric: tabular-nums;
}

.metric-unit {
  color: var(--text-secondary);
  font-size: 10px;
  font-weight: 500;
}

.metric-arrow {
  font-size: 11px;
  font-weight: 700;
}

.metric-down {
  color: var(--success-color);
}

.metric-up {
  color: var(--primary-color);
}

.page-title {
  font-size: 20px;
  font-weight: 600;
  color: var(--text-primary);
  margin: 0;
}

.header-right {
  display: flex;
  align-items: center;
  gap: 18px;
}

.header-btn {
  width: 32px;
  height: 32px;
  border: 0;
  background: none;
  color: var(--secondary-color);
  border-radius: 5px;
  cursor: pointer;
  display: flex;
  align-items: center;
  justify-content: center;
}

.header-btn .el-icon {
  font-size: 18px;
}

.header-btn:hover {
  background: var(--bg-primary);
  color: var(--primary-color);
}

.locale-select {
  width: 106px;
}

.locale-select :deep(.el-select__wrapper) {
  box-shadow: none;
  background: transparent;
  padding-left: 0;
}

.user-info {
  display: flex;
  align-items: center;
  gap: 8px;
  padding: 6px 0 6px 16px;
  border-left: 1px solid var(--border-color);
  cursor: pointer;
  position: relative;
}

.avatar {
  width: 28px;
  height: 28px;
  background: var(--primary-soft-bg);
  border: 1px solid var(--theme-selected-border, #dedaf6);
  color: var(--primary-color);
  border-radius: 50%;
  display: flex;
  align-items: center;
  justify-content: center;
}

.avatar svg {
  width: 17px;
  height: 17px;
}

.username {
  font-size: 13px;
  font-weight: 500;
  color: var(--text-primary);
}

.user-caret {
  width: 14px;
  height: 14px;
  color: var(--text-secondary);
}

.user-dropdown {
  position: absolute;
  right: 0;
  top: 46px;
  background: var(--bg-white);
  border: 1px solid var(--border-color);
  border-radius: 8px;
  box-shadow: 0 6px 20px #20222d14;
  padding: 6px 0;
  min-width: 160px;
  z-index: 2000;
}

.dropdown-item {
  padding: 9px 14px;
  font-size: 13px;
  color: var(--text-primary);
  cursor: pointer;
}

.dropdown-item:hover {
  background: var(--bg-primary);
}

.dropdown-item.danger {
  color: var(--danger-color);
}

.dropdown-divider {
  height: 1px;
  background: var(--border-light);
  margin: 5px 0;
}

.content-area {
  flex: 1;
  min-height: 0;
  padding: 20px 24px;
  background: var(--bg-primary);
  overflow: auto;
}

.collapse-btn:focus-visible, .header-btn:focus-visible {
  outline: 2px solid var(--primary-color);
  outline-offset: 2px;
}

.reboot-mask {
  position: fixed;
  inset: 0;
  background: rgba(20, 24, 36, .5);
  display: flex;
  align-items: center;
  justify-content: center;
  z-index: 3000;
}

.reboot-dialog {
  width: 320px;
  padding: 24px 20px;
  background: var(--bg-white);
  border: 1px solid var(--border-color);
  border-radius: 8px;
  text-align: center;
  box-shadow: 0 12px 40px #20222d26;
}

.reboot-title {
  font-size: 18px;
  font-weight: 600;
  color: var(--text-primary);
}

.reboot-sub {
  margin-top: 8px;
  font-size: 14px;
  color: var(--text-secondary);
}

.reboot-spinner {
  margin: 14px auto 0;
  width: 24px;
  height: 24px;
  border: 3px solid var(--border-color);
  border-top-color: var(--primary-color);
  border-radius: 50%;
  animation: spin 1s linear infinite;
}

@keyframes spin {
  to {
    transform: rotate(360deg);
  }
}

@media (max-width: 1440px) {
  .metric-label {
    display: none;
  }
}

@media (max-width: 1200px) {
  .metric-streams {
    display: none;
  }
}

@media (max-width: 980px) {
  .metric-processed {
    display: none;
  }
}

@media (max-width: 820px) {
  .global-metrics {
    display: none;
  }
}

@media (max-width: 768px) {
  .main-header {
    padding: 0 16px;
  }
  .header-right {
    gap: 10px;
  }
  .username {
    display: none;
  }
  .content-area {
    padding: 20px 16px;
  }
}

@media (prefers-reduced-motion: reduce) {
  .sidebar, .menu-arrow, .submenu-enter-active, .submenu-leave-active {
    transition: none;
  }
}
</style>
