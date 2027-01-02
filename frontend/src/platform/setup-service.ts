import { nativeRecord, parseOptions, parseSnapshot } from './types'
import { isAdapted } from '../features/setup/contract'
import type { DesktopSetupService, SaveResult, Validation, ProgramEntry, ListedProgram, ProgramList, SourceProof, VerificationReport, VerificationStatus, ProgramForm, ProgramResult, UpdateInfo, LocalUpdateResult, ProgramDisplay, Detection } from '../features/setup/contract'
import type { MessageKey } from '../i18n'
import catalog from '../../../locales/zh-CN.json'

const messageKey = (value: unknown): value is MessageKey => typeof value === 'string' && Object.hasOwn(catalog.strings, value)
function parseDisplay(input: unknown): ProgramDisplay | undefined {
  if (!input || typeof input !== 'object' || Array.isArray(input)) return
  const data = nativeRecord(input)
  if (typeof data.version !== 'string' || !/^\d+\.\d+\.\d+$/.test(data.version)) return
  const text = (value: unknown, limit: number) => typeof value === 'string' && value.trim()
    && value.length <= limit && !/[\x00-\x1f\x7f-\x9f\u2028-\u202e\u2066-\u2069]/.test(value) ? value : undefined
  const labels = (source: Record<string, unknown>) => ({
    displayName: text(source.displayName, 80), description: text(source.description, 512),
  })
  const display: ProgramDisplay = { version: data.version, developer: text(data.developer, 100), ...labels(data) }
  if (data.icon === 'builtin:network' || data.icon === 'builtin:app' || data.icon === 'builtin:terminal') display.icon = data.icon
  for (const field of ['projectUrl', 'issuesUrl'] as const) {
    const url = text(data[field], 1024)
    if (url && /^https:\/\/(?:[a-zA-Z0-9-]+\.)+[a-zA-Z]+(?:[/?#][!-~]*)?$/.test(url) && !/[\\"><^{}|]/.test(url)) display[field] = url
  }
  if (data.translations && typeof data.translations === 'object' && !Array.isArray(data.translations)) {
    const translations = nativeRecord(data.translations)
    display.translations = {}
    for (const locale of ['zh-CN', 'en-US', 'ja-JP']) {
      const item = translations[locale]
      if (item && typeof item === 'object' && !Array.isArray(item)) display.translations[locale] = labels(nativeRecord(item))
    }
  }
  return display
}
export function parseProgramList(value: unknown): ProgramList {
  const list = nativeRecord(value)
  if (typeof list.incomplete !== 'boolean' || !Array.isArray(list.entries)) throw new Error('Invalid program list')
  const ids = new Set<string>()
  // Only native, bounded PNGs reach an image element. A bad optional icon leaves the row usable.
  const icons = Array.isArray(list.icons) ? list.icons.map(data =>
    typeof data === 'string' && data.length <= 21848 && /^iVBORw0KGgo[A-Za-z0-9+/]*={0,2}$/.test(data)
      ? 'data:image/png;base64,' + data : undefined) : []
  const entries = list.entries.map((item): ListedProgram => {
    const row = nativeRecord(item)
    if (typeof row.id !== 'string' || !row.id || ids.has(row.id) || typeof row.name !== 'string' || !row.name
      || typeof row.path !== 'string' || typeof row.arguments !== 'string'
      || typeof row.status !== 'string' || !['ordinary', 'adapted', 'adapted-disabled', 'disabled', 'invalid', 'unavailable', 'dependency-blocked'].includes(row.status)) throw new Error('Invalid program entry')
    ids.add(row.id)
    const icon = typeof row.icon === 'number' && Number.isInteger(row.icon) ? icons[row.icon] : undefined
    const display = row.status === 'ordinary' ? undefined : parseDisplay(row.display)
    const verification = isAdapted(row.status)
      && typeof row.verification === 'string' && /^https:\/\/github\.com\/EthenGod\/ChatGPT-Launcher-Verified-Programs\/blob\/[a-f0-9]{40}\/catalog\.json$/.test(row.verification)
      ? row.verification : undefined
    const candidate = isAdapted(row.status) && !verification && typeof row.candidate === 'string' && /^[a-f0-9]{64}$/.test(row.candidate)
      ? row.candidate : undefined
    const revision = typeof row.revision === 'string' && /^(?:reg:[0-9a-f]{64}|(?:on|off):\d{1,20}:\d{1,20}:\d{1,20})$/.test(row.revision) ? row.revision : undefined
    return { id: row.id, name: row.name, path: row.path, arguments: row.arguments, status: row.status as ListedProgram['status'],
      ...(icon && { icon }), ...(display && { display }), ...(revision && { revision }), ...(verification && { verification, verificationKind: 'program' }), ...(candidate && { candidate }) }
  })
  return { entries, incomplete: list.incomplete }
}
export function parseSaveResult(value: unknown): SaveResult {
  const result = nativeRecord(value)
  if (typeof result.commit !== 'string' || !['not-started', 'saved', 'rolled-back', 'rollback-incomplete'].includes(result.commit)
    || !messageKey(result.message) || typeof result.detail !== 'string'
    || !Array.isArray(result.tasks) || result.tasks.some(t => t !== 'startup' && t !== 'restart')
    || !Array.isArray(result.warnings) || result.warnings.some(k => !messageKey(k))
    || typeof result.conflictDirectory !== 'string'
    || !Number.isInteger(result.nativeError) || Number(result.nativeError) < 0 || Number(result.nativeError) > 0xffffffff) throw new Error('Invalid save result')
  return { ...(value as SaveResult), options: result.options === null ? null : parseOptions(result.options) }
}

// Host calls are deliberately named. Only the host may attach a window handle.
export type SetupCommand =
  | 'read_setup_state' | 'validate_setup' | 'save_setup' | 'detect_setup_port'
  | 'choose_setup_directory' | 'add_setup_program' | 'list_setup_programs'
  | 'configure_chatroute' | 'program_settings' | 'choose_setting_file' | 'set_program_enabled'
  | 'chatroute_nodes' | 'test_chatroute_udp'
  | 'verify_program_source' | 'verification_settings' | 'open_program_link'
  | 'query_update' | 'local_update' | 'setup_feedback' | 'open_setup_location' | 'set_setup_preferences'

export type SetupTransport = <T>(command: SetupCommand, args?: Record<string, unknown>) => Promise<T>

/** Keep local operations in order. Source and update checks have their own bounded workers. */
export function createSetupService(invoke: SetupTransport): DesktopSetupService {
  let tail = Promise.resolve()
  const call = <T,>(command: SetupCommand, args?: Record<string, unknown>, signal?: AbortSignal): Promise<T> => {
    const job = tail.then(() => {
      if (signal?.aborted) throw signal.reason
      return invoke<T>(command, args)
    })
    // Closing waits for completion. Keeping the reply here also retains the last list of PNGs.
    tail = job.then(() => {}, () => {})
    return job
  }
  return {
    native: true,
    settled: () => tail,
    load: async () => parseSnapshot(await call('read_setup_state')),
    validate: (options, signal) => call<Validation>('validate_setup', { options }, signal),
    detectPort: async (protocol, host) => {
      const result = await call<Detection>('detect_setup_port', { protocol, host })
      if (typeof result.port !== 'string' || typeof result.source !== 'string' || typeof result.message !== 'string') throw new Error('Invalid detection result')
      return { ...result, port: result.port || null }
    },
    save: async (options, mcp) => parseSaveResult(await call('save_setup', mcp ? { options, mcp } : { options })),
    chooseDirectory: async initial => (await call<{ path: string }>('choose_setup_directory', { initial })).path || null,
    selectProgram: async () => (await call<{ entry: ProgramEntry | null }>('add_setup_program')).entry,
    configureChatRoute: options => call<void>('configure_chatroute', { ...options }),
    chatRouteNodes: () => call('chatroute_nodes'),
    testChatRouteUdp: (port, udpRoute) => call('test_chatroute_udp', { port, udpRoute }),
    listPrograms: async () => parseProgramList(await call('list_setup_programs')),
    checkUpdate: (manual, preview) => invoke<UpdateInfo>('query_update', { request: { manual, preview } }),
    openRelease: tag => call<void>('local_update', { request: { tag } }),
    retryUpdate: () => call('local_update', { request: { retry: true } }),
    updateInstalled: (directory, from) => call<LocalUpdateResult>('local_update', { request: { directory, from } }),
    readProgramSettings: async (id, revision) => {
      const form = await call<ProgramForm>('program_settings', { request: { id, revision } })
      return form.fields?.length ? form : undefined
    },
    writeProgramSettings: (id, revision, manifest, values, restart) =>
      call<ProgramResult>('program_settings', { request: { id, revision, manifest, values, restart } }),
    chooseSettingFile: async () => (await call<{ path: string }>('choose_setting_file')).path || undefined,
    setProgramEnabled: (key, revision, enabled) => call<void>('set_program_enabled', { key, revision, enabled }),
    verificationSettings: (action, options) => action === 'test'
      ? invoke<VerificationReport>('verification_settings', { request: { action, options } })
      : call<VerificationReport>('verification_settings', { request: { action, options } }),
    reviewSources: async (candidates, review) => {
      const { status } = nativeRecord(await invoke('verify_program_source', { candidates, fresh: true, review }))
      return (['confirmed', 'conflict', 'limited', 'offline', 'withdrawn'].includes(String(status))
        ? status : 'invalid') as VerificationStatus
    },
    verifySources: async (candidates, fresh) => {
      const { proofs } = nativeRecord(await invoke('verify_program_source', { candidates, fresh }))
      if (!Array.isArray(proofs) || proofs.length > candidates.length) return []
      const pending = new Map(candidates.map(({ id, candidate }) => [id, candidate]))
      const matches: SourceProof[] = []
      for (const proof of proofs) {
        const { id, candidate, verification, verificationKind, sourceProof, remainingMs, directory, review, signedIndex } = nativeRecord(proof)
        if (typeof id !== 'string' || typeof candidate !== 'string' || pending.get(id) !== candidate
          || !/^[a-f0-9]{64}$/.test(candidate) || (verificationKind !== 'source' && verificationKind !== 'project' && verificationKind !== 'directory')
          || typeof sourceProof !== 'string' || !/^[a-f0-9]{64}$/.test(sourceProof) || typeof verification !== 'string'
          || !/^https:\/\/github\.com\/[a-zA-Z0-9-]+\/[a-zA-Z0-9_.-]+\/releases\/tag\/[a-zA-Z0-9_.-]+$/.test(verification)
          || verification.includes('..') || typeof remainingMs !== 'number' || !Number.isInteger(remainingMs)
          || remainingMs <= 0 || remainingMs > 300_000) return []
        pending.delete(id)
        const item: SourceProof = { id, candidate, verification, verificationKind, sourceProof, remainingMs }
        if (signedIndex !== undefined) {
          if (signedIndex !== true || verificationKind === 'directory') return []
          item.signedIndex = true
        }
        if (verificationKind === 'directory') {
          if (typeof directory !== 'string' || !/^[a-zA-Z0-9-]{1,39}\/[a-zA-Z0-9_.-]{1,100}$/.test(directory)
            || directory.includes('..') || (review !== undefined && (typeof review !== 'string' || !/^[a-f0-9]{64}$/.test(review)))) return []
          item.directory = directory
          if (typeof review === 'string') item.review = review
        } else if (directory !== undefined || review !== undefined) return []
        matches.push(item)
      }
      return matches
    },
    openProgramLink: (id, field, url, requireVerified, proof) =>
      call<void>('open_program_link', { id, field, url, requireVerified: !!requireVerified, ...(proof && { proof }) }),
    feedback: operation => call('setup_feedback', { operation }),
    openLocation: location => call<void>('open_setup_location', { location }),
    setPreferences: (dark, language) => call('set_setup_preferences', { dark, language }),
  }
}
