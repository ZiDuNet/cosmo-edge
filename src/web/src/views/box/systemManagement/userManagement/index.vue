<template>
  <div class="user-management">
    <div class="page-head">
      <div>
        <h2>用户与权限</h2>
        <p>管理员可维护操作员和只读账户。只读账户不能执行新增、修改、删除等写操作。</p>
      </div>
      <el-button type="primary" @click="openEditor()">新增用户</el-button>
    </div>

    <el-table :data="users" v-loading="loading" border stripe>
      <el-table-column prop="user" label="账户" min-width="180" />
      <el-table-column prop="role" label="角色" width="160">
        <template #default="{ row }">
          <el-tag :type="roleTag(row.role)">{{ roleLabel(row.role) }}</el-tag>
        </template>
      </el-table-column>
      <el-table-column label="操作" width="220" fixed="right">
        <template #default="{ row }">
          <el-button link type="primary" @click="openEditor(row)">编辑</el-button>
          <el-button
            link
            type="danger"
            :disabled="row.user === currentUser"
            @click="removeUser(row)"
          >删除</el-button>
        </template>
      </el-table-column>
    </el-table>

    <el-dialog v-model="editorVisible" :title="editing ? '编辑用户' : '新增用户'" width="460px">
      <el-form label-width="90px">
        <el-form-item label="账户">
          <el-input v-model="form.user" :disabled="editing" maxlength="64" />
        </el-form-item>
        <el-form-item :label="editing ? '重置密码' : '密码'">
          <el-input
            v-model="form.password"
            type="password"
            show-password
            :placeholder="editing ? '留空则不修改' : '请输入密码'"
          />
        </el-form-item>
        <el-form-item label="角色">
          <el-select v-model="form.role" style="width: 100%">
            <el-option label="管理员" value="admin" />
            <el-option label="操作员" value="operator" />
            <el-option label="只读" value="readonly" />
          </el-select>
        </el-form-item>
      </el-form>
      <template #footer>
        <el-button @click="editorVisible = false">取消</el-button>
        <el-button type="primary" :loading="saving" @click="saveUser">保存</el-button>
      </template>
    </el-dialog>
  </div>
</template>

<script setup>
import { getCurrentInstance, onMounted, reactive, ref } from 'vue'
import md5 from 'js-md5'

const { proxy } = getCurrentInstance()
const users = ref([])
const loading = ref(false)
const saving = ref(false)
const editorVisible = ref(false)
const editing = ref(false)
const currentUser = localStorage.getItem('account') || ''
const form = reactive({ user: '', password: '', role: 'operator' })

const roleLabel = (role) => ({ admin: '管理员', operator: '操作员', readonly: '只读' }[role] || role)
const roleTag = (role) => ({ admin: 'danger', operator: 'warning', readonly: 'info' }[role] || 'info')

const loadUsers = async () => {
  loading.value = true
  try {
    const res = await proxy.$API.listUsers()
    users.value = res?.resData?.rows || []
  } finally {
    loading.value = false
  }
}

const openEditor = (row) => {
  editing.value = !!row
  form.user = row?.user || ''
  form.role = row?.role || 'operator'
  form.password = ''
  editorVisible.value = true
}

const saveUser = async () => {
  if (!form.user.trim()) {
    proxy.$message.warning('请输入账户')
    return
  }
  if (!editing.value && !form.password) {
    proxy.$message.warning('请输入密码')
    return
  }
  saving.value = true
  try {
    await proxy.$API.saveUser({
      user: form.user.trim(),
      role: form.role,
      passwd: form.password ? md5(form.password) : ''
    })
    proxy.$message.success('保存成功')
    editorVisible.value = false
    await loadUsers()
  } finally {
    saving.value = false
  }
}

const removeUser = async (row) => {
  try {
    await proxy.$confirm(`确定删除账户 ${row.user}？`, '提示', { type: 'warning' })
    await proxy.$API.deleteUser({ user: row.user })
    proxy.$message.success('已删除')
    await loadUsers()
  } catch {
    // cancelled or rejected by the server
  }
}

onMounted(loadUsers)
</script>

<style scoped>
.user-management { padding: 20px; }
.page-head { display: flex; align-items: flex-start; justify-content: space-between; gap: 20px; margin-bottom: 18px; }
.page-head h2 { margin: 0 0 6px; font-size: 20px; color: var(--el-text-color-primary); }
.page-head p { margin: 0; color: var(--el-text-color-secondary); font-size: 13px; }
</style>
