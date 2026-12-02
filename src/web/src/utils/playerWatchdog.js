// Playback watchdog for live preview.
//
// A stalled MSE/flv pipeline does not always emit an error.  Watching only
// currentTime can also produce false positives because the browser may pause
// briefly while rebuffering.  Mirror the legacy wall player: treat the stream
// as healthy while any of decoded-frame count, currentTime, or
// requestVideoFrameCallback continues to advance.
export function attachPlayerWatchdog(video, onStall, options = {}) {
  if (!video || typeof onStall !== 'function') {
    return { stop() {}, reset() {} }
  }

  const stallMs = options.stallMs || 12000
  const graceMs = options.graceMs || 15000
  const interval = options.interval || 1000

  let stopped = false
  let fired = false
  let timer = null
  let lastProgressAt = Date.now()
  let startedAt = Date.now()
  let lastTime = null
  let lastFrames = -1
  let frameCallbackId = null
  let frameCallbackPending = false

  const readDecodedFrames = () => {
    try {
      const quality = video.getVideoPlaybackQuality?.()
      if (quality && typeof quality.totalVideoFrames === 'number') {
        return quality.totalVideoFrames
      }
      if (typeof video.webkitDecodedFrameCount === 'number') {
        return video.webkitDecodedFrameCount
      }
      if (typeof video.mozDecodedFrames === 'number') {
        return video.mozDecodedFrames
      }
    } catch {
      // Playback quality metrics are best-effort.
    }
    return -1
  }

  const disarmFrameCallback = () => {
    if (frameCallbackId === null) return
    try {
      video.cancelVideoFrameCallback?.(frameCallbackId)
    } catch {
      // The element may have been replaced by the player.
    }
    frameCallbackId = null
    frameCallbackPending = false
  }

  const armFrameCallback = () => {
    if (stopped || frameCallbackPending || !video.requestVideoFrameCallback) return
    frameCallbackPending = true
    try {
      frameCallbackId = video.requestVideoFrameCallback(() => {
        frameCallbackPending = false
        frameCallbackId = null
        if (stopped) return
        lastProgressAt = Date.now()
        armFrameCallback()
      })
    } catch {
      frameCallbackPending = false
      frameCallbackId = null
    }
  }

  const fire = (reason) => {
    if (stopped || fired) return
    fired = true
    stop()
    onStall(reason)
  }

  const sample = () => {
    if (stopped) return
    if (document.hidden) {
      lastProgressAt = Date.now()
      return
    }
    if (video.error?.code || video.ended) {
      fire('ended')
      return
    }

    const now = Date.now()
    let progressed = false
    const currentTime = Number(video.currentTime) || 0
    if (lastTime !== null && currentTime > lastTime + 0.005) {
      progressed = true
    }
    lastTime = currentTime

    const frames = readDecodedFrames()
    if (frames >= 0 && lastFrames >= 0 && frames > lastFrames) {
      progressed = true
    }
    if (frames >= 0) lastFrames = frames
    if (progressed) lastProgressAt = now

    if (now - startedAt < graceMs) return

    const idle = now - lastProgressAt
    if (idle > 3000 && video.paused) {
      // A transient pause is common after a source reconnect.  Resume before
      // declaring the pipeline dead.
      try {
        const playing = video.play()
        if (playing?.catch) playing.catch(() => {})
      } catch {
        // The next sample will decide.
      }
      armFrameCallback()
    }
    if (idle > stallMs) {
      fire('stalled')
    }
  }

  const stop = () => {
    stopped = true
    if (timer) {
      clearInterval(timer)
      timer = null
    }
    disarmFrameCallback()
  }

  const reset = () => {
    startedAt = Date.now()
    lastProgressAt = startedAt
    lastTime = null
    lastFrames = -1
    fired = false
  }

  armFrameCallback()
  timer = setInterval(sample, interval)
  return { stop, reset }
}
