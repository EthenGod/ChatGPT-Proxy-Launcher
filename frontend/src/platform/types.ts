export interface SetupOptions {
  startup: boolean
  silent: boolean
  desktop: boolean
  proxy: boolean
  codexEnv: boolean
  cloudCodex: boolean
  fallback: 'stop' | 'app-id' | 'direct'
  protocol: string
  host: string
  port: string
  bypass: string
  extra: string
  directory: string
}

export const defaultFallback = 'stop'

export interface McpSettings {
  local: boolean
  meetings: boolean
  revision: string
}

export interface SetupSnapshot {
  chatRoute?: boolean
  mcp?: McpSettings
  schemaVersion: 1
  setupVersion: string
  deployedVersion: string
  versionOrder?: -1 | 0 | 1
  pendingUpdate?: boolean
  repairFailed?: boolean
  deployed: boolean
  hasSettings: boolean
  validArguments: boolean
  notice: string
  options: SetupOptions
  preferences: { dark: boolean; language: string; resolvedLanguage: string }
  payloadBytes: number
  defaultDirectory: string
}

export function nativeRecord(value: unknown): Record<string, unknown> {
  if (!value || typeof value !== 'object' || Array.isArray(value)) throw new Error('Invalid native response')
  return value as Record<string, unknown>
}

export function parseOptions(value: unknown): SetupOptions {
  const options: Record<string, unknown> = { cloudCodex: true, fallback: defaultFallback, ...nativeRecord(value) }
  if (options.fallback !== 'app-id' && options.fallback !== 'direct' && options.fallback !== 'stop') throw new Error('Invalid launch fallback')
  for (const key of ['startup', 'silent', 'desktop', 'proxy', 'codexEnv', 'cloudCodex']) {
    if (typeof options[key] !== 'boolean') throw new Error('Invalid native option')
  }
  for (const key of ['protocol', 'host', 'port', 'bypass', 'extra', 'directory']) {
    if (typeof options[key] !== 'string') throw new Error('Invalid native option')
  }
  return options as unknown as SetupOptions
}

/** A malformed/older native response must never become a partially valid form. */
export function parseSnapshot(value: unknown): SetupSnapshot {
  const state = nativeRecord(value)
  if (state.chatRoute !== undefined && typeof state.chatRoute !== 'boolean') throw new Error('Invalid ChatRoute state')
  if (state.versionOrder !== undefined && ![-1, 0, 1].some(order => state.versionOrder === order)) throw new Error('Invalid version order')
  for (const flag of ['pendingUpdate', 'repairFailed']) {
    if (state[flag] !== undefined && typeof state[flag] !== 'boolean') throw new Error('Invalid update state')
  }
  if (state.mcp !== undefined) {
    const mcp = nativeRecord(state.mcp)
    if (typeof mcp.local !== 'boolean' || typeof mcp.meetings !== 'boolean' || typeof mcp.revision !== 'string') {
      throw new Error('Invalid MCP state')
    }
  }
  const preferences = nativeRecord(state.preferences)
  if (state.schemaVersion !== 1 || !Number.isSafeInteger(state.payloadBytes) || Number(state.payloadBytes) <= 0) {
    throw new Error('Unsupported native response')
  }
  for (const key of ['setupVersion', 'deployedVersion', 'notice', 'defaultDirectory']) {
    if (typeof state[key] !== 'string') throw new Error('Invalid native text')
  }
  for (const key of ['deployed', 'hasSettings', 'validArguments']) {
    if (typeof state[key] !== 'boolean') throw new Error('Invalid native state')
  }
  if (typeof preferences.dark !== 'boolean' || typeof preferences.language !== 'string'
    || typeof preferences.resolvedLanguage !== 'string') throw new Error('Invalid native preferences')
  return { ...(value as SetupSnapshot), options: parseOptions(state.options) }
}
