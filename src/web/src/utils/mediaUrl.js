const configuredOrigin = (import.meta.env.VITE_STREAM_MEDIA_ORIGIN || '').replace(/\/+$/, '')

export function buildMediaUrl(path) {
  if (!path) {
    return ''
  }
  if (/^https?:\/\//i.test(path)) {
    return path
  }
  const origin = configuredOrigin || window.location.origin
  return `${origin}${path.startsWith('/') ? '' : '/'}${path}`
}

export function buildDirectMediaUrl(path, port) {
  if (!path) {
    return ''
  }
  if (/^https?:\/\//i.test(path)) {
    return path
  }
  const scheme = window.location.protocol === 'https:' ? 'https' : 'http'
  return `${scheme}://${window.location.hostname}:${port || 8080}${path.startsWith('/') ? '' : '/'}${path}`
}
