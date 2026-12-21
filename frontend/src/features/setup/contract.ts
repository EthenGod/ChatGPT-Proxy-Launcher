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
export interface ListedProgram extends ProgramEntry { id: string; status: ProgramStatus; verification?: string; revision?: string; icon?: string; display?: ProgramDisplay }
export interface ProgramList { entries: ListedProgram[]; incomplete: boolean }
export interface ChatRouteOptions { remove: boolean; port: number; rtc: boolean; quic: boolean }
export const chatRouteId = 'io.github.ethengod.chatroute'
export interface Validation {
  valid: boolean; arguments: string; errors: Partial<Record<keyof SetupOptions, MessageKey>>; detail?: string; nativeError?: number
}
export interface Detection { port: string | null; source: string; message: string }
interface SetupActions {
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
  openProgramLink?(id: string, field: ProgramLink, url: string, requireVerified?: boolean): Promise<void>
  configureChatRoute?(options: ChatRouteOptions): Promise<void>
  openLocation(location: 'startup' | 'deployment' | 'windows' | 'conflict' | 'program-conflict'): Promise<void>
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
