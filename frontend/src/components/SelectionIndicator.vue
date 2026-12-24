<script setup>
import { motion, useReducedMotion } from 'motion-v'

defineProps({ layoutId: { type: String, required: true } })
const reduced = useReducedMotion()
</script>

<template>
  <span v-if="reduced" class="selection-indicator" aria-hidden="true"></span>
  <motion.span
    v-else
    :layout-id="layoutId"
    :initial="false"
    :transition="{ type: 'spring', duration: 0.28, bounce: 0 }"
    class="selection-indicator"
    aria-hidden="true"
  />
</template>

<style scoped>
.selection-indicator {
  position: absolute;
  inset: 0;
  z-index: -1;
  display: block;
  pointer-events: none;
  border-radius: inherit;
}
</style>
