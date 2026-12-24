<script setup>
import {
  ArrowDownToLine,
  ArrowRight,
  ArrowUp,
  ArrowUpRight,
  Activity,
  Box,
  Check,
  ChevronDown,
  ChevronRight,
  CircleHelp,
  Code2,
  Copy,
  Eye,
  EyeOff,
  FileCode2,
  Layers,
  ListTodo,
  LoaderCircle,
  MessageSquare,
  Network,
  PanelLeftClose,
  Pencil,
  Plus,
  Radio,
  RefreshCw,
  Search,
  Settings2,
  Terminal,
  Trash2,
  Upload,
  X,
} from '@lucide/vue'
defineProps({ name: { type: String, required: true }, size: { type: Number, default: 18 } })
const icons = {
  arrowDown: ArrowDownToLine,
  arrowRight: ArrowRight,
  arrowUp: ArrowUp,
  arrowUpRight: ArrowUpRight,
  activity: Activity,
  box: Box,
  check: Check,
  chevronDown: ChevronDown,
  chevronRight: ChevronRight,
  help: CircleHelp,
  code: Code2,
  copy: Copy,
  eye: Eye,
  eyeOff: EyeOff,
  file: FileCode2,
  layers: Layers,
  tasks: ListTodo,
  loader: LoaderCircle,
  chat: MessageSquare,
  network: Network,
  panel: PanelLeftClose,
  pencil: Pencil,
  plus: Plus,
  radio: Radio,
  refresh: RefreshCw,
  search: Search,
  settings: Settings2,
  terminal: Terminal,
  trash: Trash2,
  upload: Upload,
  close: X,
}
</script>
<template>
  <component
    :is="icons[name] || icons.box"
    :size="size"
    :stroke-width="1.65"
    aria-hidden="true"
    class="ui-icon"
  />
</template>
