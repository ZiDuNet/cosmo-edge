import defaultLogo from '@/assets/logo.png'

export const DEFAULT_LOGO = defaultLogo

/**
 * Normalize a persisted/API logo URL and fall back to the bundled asset when
 * the value is empty, stale, or points at a different origin after a reverse
 * proxy / hostname change.
 */
export function resolveLogoUrl(raw) {
  if (typeof raw !== 'string') return DEFAULT_LOGO
  const value = raw.trim()
  if (!value) return DEFAULT_LOGO
  if (value.startsWith('data:') || value.startsWith('blob:')) return value

  try {
    const resolved = new URL(value, window.location.origin)
    if (resolved.origin !== window.location.origin) return DEFAULT_LOGO
    return `${resolved.pathname}${resolved.search}${resolved.hash}`
  } catch {
    return DEFAULT_LOGO
  }
}

export function persistLogoUrl(raw) {
  const resolved = resolveLogoUrl(raw)
  if (resolved === DEFAULT_LOGO) {
    localStorage.removeItem('logoUrl')
  } else {
    localStorage.setItem('logoUrl', resolved)
  }
  return resolved
}

export function applyFavicon(raw) {
  const resolved = resolveLogoUrl(raw)
  const href = /^(data|blob):/.test(resolved)
    ? resolved
    : `${resolved}${resolved.includes('?') ? '&' : '?'}v=${Date.now()}`
  let link = document.querySelector("link[rel*='icon']")
  if (!link) {
    link = document.createElement('link')
    link.rel = 'icon'
    document.head.appendChild(link)
  }
  link.type = resolved.endsWith('.svg') ? 'image/svg+xml' : 'image/png'
  link.href = href
}
