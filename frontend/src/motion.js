import { animate } from 'motion-v'

// Motion drives the effects. Bound values are IDs/primitives, so polling the
// same resource never replays an entrance or remounts an editor.
function motionDirective(keyframes, duration, animateOnMount) {
  const states = new WeakMap()
  const play = (el, binding) => {
    const state = states.get(el)
    state?.animation?.cancel()
    if (!state || state.preference.matches || binding.value === false || !el.getClientRects().length) return
    state.animation = animate(el, keyframes, { duration: duration / 1000, ease: [0.22, 1, 0.36, 1] })
  }
  return {
    mounted(el, binding) {
      const preference = window.matchMedia('(prefers-reduced-motion: reduce)')
      const state = { preference, animation: null, stop: () => state.animation?.complete() }
      preference.addEventListener('change', state.stop)
      states.set(el, state)
      if (animateOnMount) play(el, binding)
    },
    updated(el, binding) {
      if (!binding.modifiers.once && !Object.is(binding.value, binding.oldValue)) play(el, binding)
    },
    beforeUnmount(el) {
      const state = states.get(el)
      state?.stop()
      state?.preference.removeEventListener('change', state.stop)
      states.delete(el)
    },
  }
}

export const vReveal = motionDirective(
  { opacity: [0.35, 1], transform: ['translateY(7px)', 'translateY(0)'] },
  240,
  true,
)

export const vFeedback = motionDirective(
  { opacity: [0.45, 1], transform: ['translateY(3px)', 'translateY(0)'] },
  200,
  false,
)
