import type { SetupOptions, SetupSnapshot } from '../../platform/types'
import type { MessageKey } from '../../i18n'

export type CommitState = 'not-started' | 'saved' | 'rolled-back' | 'rollback-incomplete'
export interface SaveResult {
  commit: CommitState
  message: MessageKey
  detail?: string
  nativeError?: number
  tasks: Array<'startup' | 'restart'>
  warnings?: MessageKey[]
  options?: SetupOptions | null
  conflictDirectory?: string
}
export interface ProgramEntry { name: string; path: string; arguments: string }
export type ProgramStatus = 'ordinary' | 'adapted' | 'adapted-disabled' | 'disabled' | 'invalid' | 'unavailable' | 'dependency-blocked'
export const isAdapted = (status: string) => status === 'adapted' || status === 'adapted-disabled' || status === 'dependency-blocked'
export type ProgramLink = 'projectUrl' | 'issuesUrl' | 'verification'
export interface ProgramLabels { displayName?: string; description?: string }
export interface ProgramDisplay extends ProgramLabels {
  version: string
  icon?: 'builtin:network' | 'builtin:terminal' | 'builtin:app'
  developer?: string
  projectUrl?: string
  issuesUrl?: string
  translations?: Record<string, ProgramLabels>
}
export interface SourceCandidate { id: string; candidate: string }
export interface VerificationOptions {
  mode: 'github' | 'mirror' | 'raw' | 'cdn' | 'custom'; catalog: string; key: string; id: string
  url: string; later: boolean; seconds: number
}
export type VerificationAction = 'read' | 'save' | 'clear' | 'test'
export type VerificationStatus = 'ok' | 'offline' | 'stale' | 'conflict' | 'limited' | 'invalid' | 'withdrawn' | 'isolated' | 'confirmed'
export interface VerificationReport {
  status: VerificationStatus; programs: string[]; options?: VerificationOptions
  officialIndex?: boolean; ms?: number; issuedAt?: number; expiresAt?: number; invalidated?: boolean
}
export interface SourceProof extends SourceCandidate {
  sourceProof: string; verification: string; verificationKind: 'source' | 'project' | 'directory'; remainingMs: number
  signedIndex?: boolean; directory?: string; review?: string
}
export interface ListedProgram extends ProgramEntry {
  id: string; status: ProgramStatus; verification?: string; candidate?: string; sourceProof?: string
  verificationKind?: 'program' | SourceProof['verificationKind']; signedIndex?: boolean; directory?: string
  revision?: string; icon?: string; display?: ProgramDisplay
}
export interface ProgramList { entries: ListedProgram[]; incomplete: boolean }
export interface ChatRouteOptions { remove: boolean; port: number; rtc: boolean; quic: boolean; udpRoute?: string }
export interface UdpNode { id: string; name: string; source: string; protocol: string; uot: boolean; udp: boolean }
export type UdpReport = { error: string } | {
  tls: number | null; quic: number | null; quicReply: boolean; stun: number | null; binding443: number | null; sample?: boolean
}
export const chatRouteId = 'io.github.ethengod.chatroute'
export interface Validation {
  valid: boolean; arguments: string; errors: Partial<Record<keyof SetupOptions, MessageKey>>; detail?: string; nativeError?: number
}
export interface Detection { port: string | null; source: string; message: string }
export type FieldValue = string | string[] | boolean | number
export interface ProgramField {
  type: 'text' | 'number' | 'file' | 'switch' | 'select' | 'multi'
  key: string; label: string; help?: string; group?: string; apply: 'immediate' | 'restart' | 'next'
  default: FieldValue; min?: number; max?: number; choices?: Array<{ label: string; value: string }>
  when?: { key: string; equals: string | boolean }
}
export interface ProgramForm {
  upgrade?: boolean; manifest: string; fields: ProgramField[]; values: Record<string, FieldValue>
  checkedAt?: number; failedChecks?: number
}
export interface ProgramResult { upgraded?: boolean; revision: string; state: 'pending' | 'next' | 'restarted' | 'applied' | 'unconfirmed' }
export interface UpdateInfo {
  status: 'ok' | 'failed' | 'limit' | 'available' | 'important'
  tag?: string; preview: boolean; command?: string
}
export interface LocalUpdateResult {
  version: string; pendingUpdate?: boolean; checkerFailed?: boolean
}
export type FeedbackOperation = 'status' | 'history' | 'enable' | 'disable'
export interface FeedbackState {
  recording: boolean
  status: 'off' | 'unknown' | 'empty' | 'unavailable' | 'partial' | 'ok'
  history: string
}
interface SetupActions {
  checkUpdate?(manual: boolean, preview?: boolean): Promise<UpdateInfo>
  openRelease?(tag: string): Promise<void>
  retryUpdate?(): Promise<unknown>
  updateInstalled?(directory: string, from: string): Promise<LocalUpdateResult>
  readProgramSettings?(id: string, revision: string): Promise<ProgramForm | undefined>
  writeProgramSettings?(id: string, revision: string, manifest: string, values: ProgramForm['values'], restart: boolean): Promise<ProgramResult>
  chooseSettingFile?(): Promise<string | undefined>
  native?: boolean
  settled?(): Promise<void>
  picker?: {
    directories: string[]
    programs: ProgramEntry[]
    addProgram(entry: ProgramEntry): Promise<void>
  }
  chooseDirectory?(initial: string): Promise<string | null>
  selectProgram?(): Promise<ProgramEntry | null>
  setPreferences?(dark: boolean, language: string): Promise<{ preferences: SetupSnapshot['preferences']; warnings: MessageKey[] }>
  load(): Promise<SetupSnapshot>
  detectPort(protocol: string, host: string): Promise<Detection>
  save(options: SetupOptions, mcp?: SetupSnapshot['mcp']): Promise<SaveResult>
  listPrograms(): Promise<ProgramList>
  setProgramEnabled(key: string, revision: string, enabled: boolean): Promise<void>
  verificationSettings?(action: VerificationAction, options?: VerificationOptions): Promise<VerificationReport>
  verifySources?(candidates: SourceCandidate[], fresh: boolean): Promise<SourceProof[]>
  reviewSources?(candidates: SourceCandidate[], review: string): Promise<VerificationStatus>
  openProgramLink?(id: string, field: ProgramLink, url: string, requireVerified?: boolean, proof?: { candidate: string; sourceProof: string }): Promise<void>
  configureChatRoute?(options: ChatRouteOptions): Promise<void>
  chatRouteNodes?(): Promise<UdpNode[]>
  testChatRouteUdp?(port: number, udpRoute: string): Promise<UdpReport>
  feedback(operation: FeedbackOperation): Promise<FeedbackState>
  openLocation(location: 'startup' | 'deployment' | 'windows' | 'conflict' | 'program-conflict' | 'project' | 'report'): Promise<void>
}
export interface DesktopSetupService extends SetupActions {
  validate(options: SetupOptions, signal?: AbortSignal): Promise<Validation>
}
export interface PreviewSetupService extends SetupActions {
  preview(options: SetupOptions): Validation
}
export type SetupService = DesktopSetupService | PreviewSetupService

export interface WindowHost {
  connect(onClose: () => void): Promise<() => void>
  ready(): Promise<void>
  close(): Promise<void>
  setTheme(dark: boolean): Promise<void>
}
