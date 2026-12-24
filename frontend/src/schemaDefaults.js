/*
 * 根据 DDSService/TypeAdapter 返回的 schema 生成 JSON 默认样本。
 * 后端返回的顶层对象包含 version、type_name、fields；字段本身才使用
 * kind/element/dimensions 等结构描述，因此这里先统一成 struct 根节点。
 */

export function normalizeSchema(schema) {
  if (!schema || typeof schema !== 'object') return null
  if (schema.kind) return schema
  if (Array.isArray(schema.fields)) return { kind: 'struct', fields: schema.fields }
  return null
}

export function defaultValue(schema) {
  const normalized = normalizeSchema(schema)
  if (!normalized) return null
  if (normalized.kind === 'struct') {
    return Object.fromEntries(
      (normalized.fields ?? []).map((field) => [field.name, defaultValue(field.schema)]),
    )
  }
  if (normalized.kind === 'array') {
    const dimensions = normalized.dimensions ?? []
    const buildArray = (depth) =>
      Array.from({ length: Number(dimensions[depth] ?? 0) }, () =>
        depth + 1 < dimensions.length
          ? buildArray(depth + 1)
          : defaultValue(normalized.element),
      )
    return buildArray(0)
  }
  if (normalized.kind === 'sequence') return []
  if (normalized.kind === 'enum') return normalized.values?.[0] ?? 0
  if (normalized.kind === 'boolean') return false
  if (normalized.kind === 'string' || normalized.kind === 'char') return ''
  if (normalized.kind === 'float' || normalized.kind === 'double') return 0.0
  return 0
}

export function sampleForType(adapters, typeName) {
  const adapter = (adapters ?? []).find((item) => item.type_name === typeName && item.schema)
  if (!adapter?.schema) return ''
  try {
    return JSON.stringify(defaultValue(adapter.schema), null, 2)
  } catch {
    return ''
  }
}
