import { observeTextReflow, observeWrappedRow } from '../../components/textReflow'
import { useCallback, useEffect, useLayoutEffect, useMemo, useRef, useState } from 'react'
import { AlertCircle, ArrowUpRight, Check, CheckCircle2, ChevronDown, CircleHelp, FlaskConical,
  ChevronRight, FolderOpen, Globe2, Heart, Bug, LoaderCircle, Moon, Plus, Search, Sun } from 'lucide-react'
import { Button, ChoiceMenu, Disclosure, DisclosureButton, DisclosurePanel, Hint, Modal, observeAccentMotion, SingleChoice, SwitchControl, TextField, Toggle } from '../../components/controls'
import { ScrollBox } from '../../components/ScrollBox'
import { ErrorDetails } from '../../components/ErrorDetails'
import { NoticeToasts, createNoticeManager, type NoticeData } from '../../components/NoticeToasts'
import { useAppearanceTransition } from '../../components/useAppearanceTransition'
import { languageItems, resolveLanguage, translator, type MessageKey } from '../../i18n'
import type { SetupOptions, SetupSnapshot } from '../../platform/types'
import { nativeIssue, type ConflictLocation, type ErrorInfo } from './errors'
import { portErrorKey, sameOptions, supportsCloudCodex } from './options'
import { useSetupValidation } from './useSetupValidation'
import { ArgumentPreview } from './ArgumentPreview'
import { SetupSkeleton, useDelayedLoading } from './SetupSkeleton'
import { FeedbackDialog } from './FeedbackDialog'
import { UdpRoute, validUdpRoute } from './UdpRoute'
import { SetupStatus, type OperationIssue } from './SetupStatus'
import type { ListedProgram, SaveResult, SetupService, WindowHost } from './contract'
import { canUpdateInstalled, SetupUpdates } from './SetupUpdates'
import { CompanionPrograms, ProgramDetails } from './CompanionPrograms'

type DialogState = 'feedback' | 'project' | 'downgrade' | 'route-add' | 'route-remove' | 'discard' | 'help' | 'directory' | 'program' | 'program-details' | 'result' | 'preview' | 'error' | 'notice' | null
type DetectionPhase = 'idle' | 'pending' | 'scanning' | 'found'
type Operation = 'install' | 'retry' | 'route' | 'save' | 'directory' | 'program' | 'toggle' | 'close'
interface DialogText { title: MessageKey; description?: MessageKey }
const dialogText: Record<Exclude<DialogState, 'help' | 'result' | 'feedback' | null>, DialogText> = {
  project: { title: 'setup.project.title', description: 'setup.project.star' },
  downgrade: { title: 'ui.update.back' },
  'route-add': { title: 'ui.chatroute.add', description: 'ui.chatroute.notice' },
  'route-remove': { title: 'ui.chatroute.remove', description: 'ui.chatroute.unregister' },
  discard: { title: 'setup.dialog.close', description: 'setup.dialog.discard' },
  directory: { title: 'setup.dialog.directory', description: 'ui.picker.preview' },
  program: { title: 'setup.dialog.program', description: 'ui.picker.preview' },
  'program-details': { title: 'ui.programs.details' },
  preview: { title: 'ui.prototype.title', description: 'ui.prototype.description' },
  error: { title: 'ui.error.title' },
  notice: { title: 'ui.notice.label' },
}
const helpTitles = {
  'setup.hint.startup': 'ui.help.startup',
  'ui.help.proxy': 'setup.dialog.proxy',
  'help.codex': 'setup.help.codex',
  'help.cloudcodex': 'setup.help.cloudcodex',
  'ui.mcp.help': 'ui.mcp.title',
  'ui.meetings.help': 'ui.meetings.title',
  'help.fallback': 'setup.help.fallback',
  'setup.hint.directory': 'ui.help.directory',
  'ui.help.programs': 'ui.help.programs.title',
} as const satisfies Partial<Record<MessageKey, MessageKey>>

// The first release that starts ordinary StartupApps entries is v1.0.4.
function supportsStartupApps(version: string, chain = false) {
  const parts = /^(\d+)\.(\d+)\.(\d+)(?:\.\d+)?(?:-[\w.-]+)?$/.exec(version)
  if (!parts) return false
  const major = Number(parts[1]), minor = Number(parts[2]), patch = Number(parts[3])
  return major > 1 || (major === 1 && (minor > 0 || (!chain && patch >= 4)))
}

const protocols = ['http', 'https', 'socks5'].map(value => ({ value, label: value.toUpperCase() }))

export function SetupPage({ service, host, scenarioControls, onLanguageChange, showPrograms = false }: {
  service: SetupService; host: WindowHost; scenarioControls?: React.ReactNode; onLanguageChange?: (language: string) => void; showPrograms?: boolean
}) {
  const [snapshot, setSnapshot] = useState<SetupSnapshot | null>(null)
  const [options, setOptions] = useState<SetupOptions | null>(null)
  const [mcpDraft, setMcpDraft] = useState<SetupSnapshot['mcp']>()
  const [language, setLanguage] = useState('auto')
  const [dark, setDark] = useState(true)
  const requestedDark = useRef(true)
  const transitionAppearance = useAppearanceTransition()
  const [loading, setLoading] = useState(true)
  const [loadError, setLoadError] = useState<{ message: MessageKey; issue: ErrorInfo } | null>(null)
  const [error, setError] = useState<ErrorInfo | null>(null)
  const [noticeManager] = useState(createNoticeManager)
  const [selectedNotice, setSelectedNotice] = useState<NoticeData | null>(null)
  const [preferenceWarnings, setPreferenceWarnings] = useState<MessageKey[]>([])
  const preferenceRevision = useRef(0)
  const requestedLanguage = useRef('auto')
  const [operation, setOperation] = useState<Operation | null>(null)
  const activeOperation = useRef<Operation | null>(null)
  const busy = operation !== null
  const saving = operation === 'save'
  const adding = operation === 'program'
  const [detectionPhase, setDetectionPhase] = useState<DetectionPhase>('idle')
  const detecting = detectionPhase === 'pending' || detectionPhase === 'scanning'
  const appearanceLocked = busy || loading || detecting || !!loadError
  const [advanced, setAdvanced] = useState(showPrograms)
  const revealPrograms = useRef(showPrograms)
  const [inspectedProgram, setInspectedProgram] = useState<ListedProgram | null>(null)
  // A focus refresh can finish while the user is reading a verified program's details.
  const checkInspectedProgram = useCallback((entries: ListedProgram[]) => {
    setInspectedProgram(previous => {
      if (!previous || (!previous.revision?.startsWith('reg:') && !previous.verification && !previous.candidate)) return previous
      const row = entries.find(entry => entry.id === previous.id)
      if (!row || row.revision !== previous.revision || row.status !== previous.status) return null
      // Saving can move a managed package to a new directory. Accept the freshly
      // checked row only for the exact revision returned by that save.
      if (previous.candidate && row.candidate !== previous.candidate) return null
      if (previous.verification && !previous.candidate && (row.verification !== previous.verification ||
        row.path !== previous.path || row.display?.version !== previous.display?.version)) return null
      return row
    })
  }, [])
  const [result, setResult] = useState<SaveResult | null>(null)
  const [notice, setNotice] = useState<OperationIssue | null>(null)
  const [routePort, setRoutePort] = useState('')
  const [routeRtc, setRouteRtc] = useState(false)
  const [routeQuic, setRouteQuic] = useState(false)
  const [udpRoute, setUdpRoute] = useState('')
  const [checkingUdp, setCheckingUdp] = useState(false)
  const routeUdp = routeRtc || routeQuic
  const [routeError, setRouteError] = useState<MessageKey>()
  const [programRevision, setProgramRevision] = useState(0)
  const [dialog, setDialog] = useState<DialogState>(null)
  const [dialogOpen, setDialogOpen] = useState(false)
  const [help, setHelp] = useState<keyof typeof helpTitles>('ui.help.proxy')
  const [selection, setSelection] = useState('')
  const [closed, setClosed] = useState(false)
  const alive = useRef(true)
  const openingLocation = useRef(false)
  const [projectFailed, setProjectFailed] = useState(false)
  const focusAfterSave = useRef(false)
  const detectRevision = useRef(0)
  const loadRevision = useRef(0)
  const savedWithoutSnapshot = useRef(false)
  const closeRequest = useRef<() => void>(() => {})
  const focusReturn = useRef<HTMLElement | null>(null)
  const cancelButton = useRef<HTMLButtonElement | null>(null)
  const saveButton = useRef<HTMLButtonElement | null>(null)
  const doneButton = useRef<HTMLButtonElement | null>(null)
  const preview = useRef<HTMLPreElement | null>(null)
  const defaultDirectory = snapshot?.defaultDirectory ?? ''
  const samplePrograms = service.picker?.programs ?? []
  const resolved = resolveLanguage(language, service.native ? snapshot?.preferences.resolvedLanguage : undefined)
  const t = useMemo(() => translator(resolved), [resolved])
  const mcp = mcpDraft ?? snapshot?.mcp
  const local = !!options?.proxy && !!mcp?.local
  const meetings = !!options?.proxy && options.protocol === 'http' && !!mcp?.meetings
  const proxyChanged = options?.proxy !== snapshot?.options.proxy || options?.protocol !== snapshot?.options.protocol
  const mcpChange = mcp?.revision && (mcpDraft || proxyChanged) && (local !== snapshot?.mcp?.local || meetings !== snapshot?.mcp?.meetings)
    ? { local, meetings, revision: mcp.revision } : undefined
  const dirty = !!mcpChange || (!!options && !!snapshot && !sameOptions(options, snapshot.options))
  const { validation, previewValue, resetValidation } = useSetupValidation(service, options, resolved, busy || loading || closed)
  const locked = busy || loading || result?.commit === 'rollback-incomplete'

  function notify(message: MessageKey, values: Record<string, string> = {}, detail: NoticeData['detail'] = '', type = 'info', problem?: ErrorInfo, fullDetail?: NoticeData['fullDetail']) {
    noticeManager.add({ id: 'activity', type, timeout: problem ? 5000 : 3500,
      data: { message, values, detail, error: problem, fullDetail } })
  }
  function reportFailure(message: MessageKey, cause: unknown, conflictLocation?: ConflictLocation) {
    const problem = nativeIssue(cause, conflictLocation)
    setNotice({ message, error: problem }); notify(message, {}, '', 'error', problem)
  }

  const openDialog = useCallback((next: Exclude<DialogState, null>) => {
    focusReturn.current = document.activeElement as HTMLElement | null
    setDialog(next); setDialogOpen(true)
  }, [])
  const inspectProgram = useCallback((program: ListedProgram) => {
    setInspectedProgram(program)
    openDialog('program-details')
  }, [openDialog])
  function showError(problem: ErrorInfo) {
    setError(problem); openDialog('error')
  }
  // A second click or native close event can arrive before React paints disabled controls.
  function beginOperation(next: Operation) {
    if (activeOperation.current) return false
    activeOperation.current = next
    setOperation(next)
    return true
  }
  function finishOperation(restoreFocus?: HTMLElement | null) {
    activeOperation.current = null
    if (!alive.current) return
    setOperation(null)
    if (restoreFocus) requestAnimationFrame(() => {
      if (alive.current && !activeOperation.current && restoreFocus.isConnected) restoreFocus.focus()
    })
  }
  async function close() {
    if (!beginOperation('close')) return
    const revision = loadRevision.current
    const sameWindow = () => alive.current && revision === loadRevision.current
    try {
      await service.settled?.()
      if (sameWindow()) await host.close()
      if (sameWindow()) {
        setDialogOpen(false)
        setClosed(true)
        return
      }
    } catch (cause) {
      if (sameWindow()) reportFailure('ui.close.failed', cause)
    }
    finishOperation()
  }
  closeRequest.current = () => {
    if (activeOperation.current || openingLocation.current) return
    if (dialogOpen) { if (dialog !== 'discard') setDialogOpen(false); return }
    if (dirty) openDialog('discard')
    else void close()
  }
  const load = useCallback(async () => {
    const revision = ++loadRevision.current
    savedWithoutSnapshot.current = false
    ++detectRevision.current; setDetectionPhase('idle')
    setLoading(true)
    try {
      const data = await service.load()
      if (!alive.current || revision !== loadRevision.current) return
      setLoadError(null)
      resetValidation()
      setSnapshot(data); setOptions({ ...data.options }); setMcpDraft(undefined); setLanguage(data.preferences.language)
      requestedLanguage.current = data.preferences.language
      setError(null); setPreferenceWarnings([])
      setDark(data.preferences.dark); setResult(null); setNotice(null)
    } catch (cause) { if (alive.current && revision === loadRevision.current) setLoadError({ message: 'ui.load.failed', issue: nativeIssue(cause, 'conflict') }) }
    finally { if (alive.current && revision === loadRevision.current) setLoading(false) }
  }, [service, resetValidation])
  useEffect(() => {
    alive.current = true
    let active = true
    let disconnect: (() => void) | undefined
    // Capture also covers Base UI portals and keyboard context-menu requests.
    const preventBrowserMenu = (event: MouseEvent) => event.preventDefault()
    window.addEventListener('contextmenu', preventBrowserMenu, true)
    setLoading(true)
    void host.connect(() => { if (active) closeRequest.current() }).then(async remove => {
      if (!active) return remove()
      disconnect = remove
      await host.ready()
      if (active) await load()
    }).catch(cause => {
      if (!active) return
      setLoadError({ message: 'setup.error.webviewstart', issue: nativeIssue(cause) }); setLoading(false)
    })
    return () => {
      active = false
      alive.current = false
      ++detectRevision.current
      ++loadRevision.current
      disconnect?.()
      window.removeEventListener('contextmenu', preventBrowserMenu, true)
    }
  }, [host, load])
  useLayoutEffect(() => {
    document.documentElement.classList.toggle('dark', dark)
    document.documentElement.classList.toggle('light', !dark)
    document.documentElement.lang = resolved
    onLanguageChange?.(resolved)
  }, [dark, resolved, onLanguageChange])
  useLayoutEffect(() => { requestedDark.current = dark }, [dark])
  useEffect(() => {
    let current = true
    void host.setTheme(dark).catch(cause => { if (current) reportFailure('ui.theme.failed', cause) })
    return () => { current = false }
  }, [dark, host])
  useEffect(() => {
    const beforeUnload = (event: BeforeUnloadEvent) => {
      if (activeOperation.current !== 'close' && (dirty || activeOperation.current)) {
        event.preventDefault(); event.returnValue = ''
      }
    }
    window.addEventListener('beforeunload', beforeUnload)
    return () => window.removeEventListener('beforeunload', beforeUnload)
  }, [dirty])

  // These timers affect the glyph only. The request, result and retry have no minimum duration.
  useEffect(() => {
    if (detectionPhase !== 'pending' && detectionPhase !== 'found') return
    const revision = detectRevision.current
    const next = detectionPhase === 'pending' ? 'scanning' : 'idle'
    const timer = window.setTimeout(() => {
      if (revision === detectRevision.current) setDetectionPhase(current => current === detectionPhase ? next : current)
    }, detectionPhase === 'pending' ? 180 : 800)
    return () => window.clearTimeout(timer)
  }, [detectionPhase])

  async function preferences(nextDark: boolean, nextLanguage: string) {
    if (!service.setPreferences) return
    const revision = ++preferenceRevision.current
    try {
      const reply = await service.setPreferences(nextDark, nextLanguage)
      if (!alive.current || revision !== preferenceRevision.current) return
      const apply = () => {
        setSnapshot(current => current ? { ...current, preferences: reply.preferences } : current)
        setLanguage(reply.preferences.language)
      }
      if (reply.preferences.language !== language || reply.preferences.resolvedLanguage !== resolved) transitionAppearance('language', apply)
      else apply()
      setPreferenceWarnings(reply.warnings)
      // Native notices include the OS error details. Refresh only their text,
      // without replacing edits or the baseline for unsaved changes.
      if (snapshot?.notice && reply.preferences.resolvedLanguage !== resolved) {
        const previous = snapshot.notice
        try {
          const refreshed = await service.load()
          if (alive.current && revision === preferenceRevision.current) {
            setSnapshot(current => current?.notice === previous ? { ...current, notice: refreshed.notice } : current)
          }
        } catch (cause) {
          if (alive.current && revision === preferenceRevision.current) reportFailure('ui.load.failed', cause)
        }
      }
    } catch { if (alive.current && revision === preferenceRevision.current) setPreferenceWarnings(['setup.language.unsaved', 'setup.status.themeunsaved']) }
  }
  function changeLanguage(value: string) {
    requestedLanguage.current = value
    if (!service.setPreferences) transitionAppearance('language', () => setLanguage(value))
    void preferences(requestedDark.current, value)
  }
  async function chooseDirectory() {
    if (!options || locked) return
    if (!service.chooseDirectory) { setSelection(options.directory); openDialog('directory'); return }
    if (!beginOperation('directory')) return
    const trigger = document.activeElement as HTMLElement | null
    setError(null)
    try {
      const path = await service.chooseDirectory(options.directory)
      if (alive.current && path && path !== options.directory) {
        setOptions(current => current ? { ...current, directory: path } : current)
        setResult(null)
      }
    } catch (cause) { if (alive.current) reportFailure('setup.error.directory', cause) }
    finally { finishOperation(trigger) }
  }
  function programAdded(path: string) {
    setProgramRevision(previous => previous + 1)
    const ready = snapshot?.deployed && (savedWithoutSnapshot.current || supportsStartupApps(snapshot.deployedVersion))
    notify(ready ? 'setup.status.added' : 'setup.status.addeddeploy', {}, '', 'success', undefined, path)
    setError(null)
    setNotice(null)
  }
  const setProgramEnabled = useCallback(async (key: string, revision: string, enabled: boolean) => {
    if (locked || !beginOperation('toggle')) return
    try {
      await service.setProgramEnabled(key, revision, enabled)
      if (alive.current) setNotice(null)
    } catch (cause) {
      if (!alive.current) return
      const code = nativeIssue(cause).nativeError
      reportFailure(code === 1237 ? 'ui.programs.changed' : code === 1306 ? 'ui.settings.launcher' : code === 5002 ? 'ui.programs.dependencyerror'
        : code === 183 || code === 80 ? 'ui.programs.conflict' : 'ui.programs.failedtoggle', cause)
    } finally {
      if (alive.current) setProgramRevision(previous => previous + 1)
      finishOperation()
    }
  }, [locked, service])
  function openRoute(registered: boolean) {
    setRoutePort(options && /^(127\.0\.0\.1|localhost)$/i.test(options.host) ? options.port : '')
    setRouteRtc(false)
    setRouteQuic(false)
    setUdpRoute('')
    setRouteError(undefined)
    openDialog(registered ? 'route-remove' : 'route-add')
  }
  async function configureRoute(remove: boolean) {
    if (!service.configureChatRoute || locked || checkingUdp || (!remove && (portErrorKey(routePort) ||
      (routeUdp && !validUdpRoute(udpRoute)))) || !beginOperation('route')) return
    setRouteError(undefined)
    try {
      await service.configureChatRoute({ remove, port: remove ? 0 : Number(routePort), rtc: !remove && routeRtc, quic: !remove && routeQuic,
        ...(!remove && routeUdp && udpRoute ? { udpRoute } : {}) })
      if (!alive.current) return
      setDialogOpen(false)
      setSnapshot(current => current && { ...current, chatRoute: !remove })
      setProgramRevision(previous => previous + 1)
      const ready = snapshot?.deployed && (savedWithoutSnapshot.current || supportsStartupApps(snapshot.deployedVersion, true))
      notify(remove ? 'ui.chatroute.removed' : ready ? 'setup.status.added' : 'setup.status.addeddeploy', {}, '', 'success')
    } catch (cause) {
      if (!alive.current) return
      const code = nativeIssue(cause).nativeError
      setRouteError(code === 1062 ? 'ui.chatroute.driver' : code === 10061 ? 'ui.chatroute.proxy'
        : code === 10045 ? 'ui.chatroute.udp' : code === 183 || code === 1237 ? 'ui.chatroute.conflict' : 'ui.chatroute.failed')
    } finally { finishOperation() }
  }
  async function chooseProgram() {
    if (locked) return
    if (!service.selectProgram) { setSelection(samplePrograms[0]?.path ?? ''); openDialog('program'); return }
    if (!beginOperation('program')) return
    const trigger = document.activeElement as HTMLElement | null
    try {
      const entry = await service.selectProgram()
      if (alive.current && entry) programAdded(entry.path)
    } catch (cause) { if (alive.current) reportFailure('setup.error.add', cause, 'program-conflict') }
    finally { finishOperation(trigger) }
  }

  function update<K extends keyof SetupOptions>(key: K, value: SetupOptions[K]) {
    if (!options || locked || activeOperation.current || options[key] === value) return
    if (['host', 'port', 'protocol', 'proxy'].includes(key)) { ++detectRevision.current; setDetectionPhase('idle'); noticeManager.close('activity') }
    setOptions({ ...options, [key]: value }); setResult(null); setNotice(null); setError(null)
  }
  function changeMcp(key: 'local' | 'meetings', enabled: boolean) {
    if (!mcp?.revision || locked || activeOperation.current) return
    setMcpDraft({ ...mcp, [key]: enabled }); setResult(null); setNotice(null); setError(null)
  }
  function changeProxy(enabled: boolean) {
    if (!options || locked || activeOperation.current || enabled === options.proxy) return
    update('proxy', enabled)
    if (enabled) void detect({ ...options, proxy: true })
  }
  async function detect(input = options) {
    if (!input || detecting || locked || activeOperation.current || !input.proxy) return
    const revision = ++detectRevision.current
    setDetectionPhase('pending'); setNotice(null); setResult(null)
    let found = false
    try {
      const detection = await service.detectPort(input.protocol, input.host)
      if (!alive.current || revision !== detectRevision.current || activeOperation.current) return
      const port = detection.port
      if (port) {
        found = true
        setOptions(current => current && current.port !== port ? { ...current, port } : current)
      }
      setError(null)
      notify(detection.port ? 'ui.detect.port' : 'ui.detect.empty', { port: detection.port ?? '' },
        detection.port && detection.source ? { message: 'ui.detect.source', values: { source: detection.source } } : detection.message,
        detection.port ? 'success' : 'info', undefined, detection.message)
    } catch (cause) { if (alive.current && revision === detectRevision.current && !activeOperation.current) reportFailure('ui.detect.failed', cause) }
    finally { if (alive.current && revision === detectRevision.current) setDetectionPhase(found ? 'found' : 'idle') }
  }
  const retryUpdate = useCallback(async () => {
    if (!service.retryUpdate || locked || !snapshot?.pendingUpdate || !beginOperation('retry')) return
    try {
      await service.retryUpdate()
      if (!alive.current) return
      setNotice(previous => previous?.message === 'ui.update.pending' ? null : previous)
      setResult(previous => previous?.warnings?.includes('ui.update.pending')
        ? { ...previous, warnings: previous.warnings.filter(key => key !== 'ui.update.pending') } : previous)
      setSnapshot(current => current && { ...current, pendingUpdate: false })
      setProgramRevision(value => value + 1)
      notify('ui.update.added')
    } catch (cause) { if (alive.current) reportFailure('ui.update.pending', cause) }
    finally { finishOperation() }
  }, [service, locked, snapshot])
  const updateInstalled = useCallback(async () => {
    if (!service.updateInstalled || locked || !snapshot || !canUpdateInstalled(snapshot) || !beginOperation('install')) return
    try {
      const updated = await service.updateInstalled(snapshot.options.directory, snapshot.deployedVersion)
      if (!alive.current) return
      setNotice(previous => previous?.message === 'ui.update.changed' || previous?.message === 'ui.update.localfailed' ? null : previous)
      setSnapshot(current => current && { ...current, deployed: true, deployedVersion: updated.version, versionOrder: 0, pendingUpdate: updated.pendingUpdate })
      setProgramRevision(value => value + 1)
      if (updated.checkerFailed && !updated.pendingUpdate) notify('ui.update.pending', {}, '', 'error')
      else notify('ui.update.local', { version: updated.version })
    } catch (cause) {
      if (alive.current) reportFailure(nativeIssue(cause).nativeError === 1237 ? 'ui.update.changed' : 'ui.update.localfailed', cause)
    } finally { finishOperation() }
  }, [service, locked, snapshot])
  async function save(confirmed = false) {
    if (!options || !snapshot || !validation?.valid || locked || (snapshot.deployed && !dirty && result?.commit === 'saved')) return
    if (snapshot.versionOrder === 1 && !confirmed) { openDialog('downgrade'); return }
    if (!beginOperation('save')) return
    if (confirmed) setDialogOpen(false)
    focusAfterSave.current = true; ++detectRevision.current; setDetectionPhase('idle'); setNotice(null); setResult(null)
    noticeManager.close('activity')
    const submitted = { ...options }
    const revision = loadRevision.current
    const currentPage = () => alive.current && revision === loadRevision.current
    try {
      const request = confirmed ? { ...submitted, downgradeFrom: snapshot.deployedVersion, downgradeTarget: snapshot.options.directory } : submitted
      const saved = mcpChange ? await service.save(request, mcpChange) : await service.save(request)
      if (!currentPage()) return
      setResult(saved); setError(null)
      if (saved.commit === 'saved') {
        setProgramRevision(value => value + 1)
        setMcpDraft(undefined)
        try {
          const state = await service.load()
          if (!currentPage()) return
          savedWithoutSnapshot.current = false
          const restored = saved.warnings?.includes('setup.status.envunsaved')
            ? { ...state.options, codexEnv: (saved.options ?? submitted).codexEnv } : state.options
          setSnapshot({ ...state, options: restored }); setOptions({ ...restored })
        } catch (cause) {
          if (!currentPage()) return
          savedWithoutSnapshot.current = true
          const committed = saved.options ?? submitted
          setOptions(committed)
          setSnapshot(current => current && { ...current, mcp: mcpChange ? { ...mcpChange, revision: '' } : current.mcp, options: committed, deployed: true, hasSettings: true,
            validArguments: true, notice: '', deployedVersion: '', versionOrder: undefined,
            pendingUpdate: false, repairFailed: false })
          reportFailure('ui.save.refreshfailed', cause)
        }
        if (saved.tasks.length || saved.warnings?.length) {
          focusReturn.current = doneButton.current
          setDialog('result'); setDialogOpen(true)
        }
      }
    } catch (cause) {
      // A lost response cannot establish whether writes happened.
      if (currentPage()) setResult({ commit: 'rollback-incomplete', message: 'ui.save.unknown', tasks: [], ...nativeIssue(cause) })
    } finally { finishOperation() }
  }
  useEffect(() => {
    if (!busy && result && !dialogOpen && focusAfterSave.current) {
      focusAfterSave.current = false
      const target = result.commit === 'saved' ? doneButton : saveButton
      target.current?.focus()
    }
  }, [busy, result, dialogOpen])
  async function addProgram() {
    const picker = service.picker
    const entry = picker?.programs.find(program => program.path === selection)
    if (!picker || !entry || !beginOperation('program')) return
    try {
      await picker.addProgram(entry)
      if (!alive.current) return
      programAdded(entry.path)
      setDialogOpen(false)
    } catch (cause) { if (alive.current) reportFailure('setup.error.add', cause, 'program-conflict') }
    finally { finishOperation() }
  }
  async function openLocation(location: Parameters<SetupService['openLocation']>[0]) {
    if (activeOperation.current || openingLocation.current) return
    openingLocation.current = true
    const project = location === 'project'
    if (project) { setProjectFailed(false); openDialog('project') }
    try {
      await service.openLocation(location)
      if (alive.current && !service.native && !project) notify('ui.location.preview')
    } catch (cause) {
      if (!alive.current) return
      if (project) setProjectFailed(true)
      else reportFailure('setup.error.openfolder', cause)
    } finally { openingLocation.current = false }
  }
  const errorDetails = (issue: ErrorInfo) => <ErrorDetails error={issue} t={t} disabled={busy} onOpenConflict={openLocation} />
  const helpButton = (key: keyof typeof helpTitles, hint?: MessageKey) => {
    const label = t(helpTitles[key])
    return <Hint label={hint ? t(hint) : label}><Button className="icon-button help-button" aria-label={label} onClick={() => { setHelp(key); openDialog('help') }} disabled={busy}><CircleHelp size={16} /></Button></Hint>
  }
  const portError = options?.proxy ? portErrorKey(options.port) : undefined
  const invalidInput = !!portError || previewValue?.valid === false
  const firstRead = loading && !snapshot && !loadError
  const checking = !!options && !validation && !portError && !busy && !loading && !closed
  const showLoading = useDelayedLoading(firstRead)
  const showChecking = useDelayedLoading(checking)
  let previewText = ''
  if (portError) previewText = t(portError)
  else if (previewValue?.valid) previewText = previewValue.arguments || t('ui.arguments.empty')
  else if (previewValue) previewText = previewValue.detail || t(Object.values(previewValue.errors)[0] ?? 'setup.preview.invalid')
  const generatedArguments = !invalidInput && previewValue?.valid ? previewValue.arguments : null
  const fieldError = (key: keyof SetupOptions) => key === 'port' && portError ? t(portError)
    : previewValue?.errors[key] ? t(previewValue.errors[key]) : undefined
  const validationDetails = previewValue && !previewValue.valid && previewValue.nativeError ? previewValue : null
  const saved = !saving && result?.commit === 'saved' && !dirty
  const discard = dialog === 'discard'
  const routeOpen = dialog === 'route-add' || dialog === 'route-remove'
  const removing = dialog === 'route-remove'
  const pickerOpen = dialog === 'directory' || dialog === 'program'
  let text: DialogText | undefined
  if (dialog === 'help') text = { title: helpTitles[help], description: help }
  else if (dialog === 'result') text = { title: saved ? 'ui.save.followup' : 'setup.error.saving', description: saved ? undefined : result?.message }
  else if (dialog && dialog !== 'feedback') text = dialogText[dialog]
  const dialogTitle = text ? t(text.title) : ''
  const dialogVariant = dialog === 'help' || routeOpen ? 'help' : dialog === 'result' && saved ? 'saved' : undefined
  const noticeDetail = selectedNotice?.fullDetail || selectedNotice?.detail

  if (closed && !service.native) return <div className="prototype-closed"><CheckCircle2 size={24} /><h1 ref={observeTextReflow}>{t('ui.closed')}</h1><p ref={observeTextReflow}>{t('ui.prototype.description')}</p>
    <Button className="button primary-button" onClick={() => { finishOperation(); setClosed(false); void load() }}>{t('ui.reopen')}</Button></div>

  return <div className={`setup-shell ${service.native ? 'native-shell' : ''}`}>
    {!service.native && <div className="prototype-bar"><Button className="prototype-label" onClick={() => openDialog('preview')} disabled={busy}><FlaskConical size={13} />{t('ui.prototype.title')}</Button><fieldset disabled={busy}>{scenarioControls}</fieldset></div>}
    <ScrollBox persistent className="settings-scroll" contentClassName="settings-content" label={t('common.launcher')} render={<main role="main" aria-busy={loading} />}>
      <header className="settings-header"><div ref={observeWrappedRow} className="heading-block"><h1 ref={observeTextReflow}>{t('common.launcher')}</h1>
        {snapshot ? <span className="version-badge">{t('setup.version', { version: snapshot.setupVersion })}</span>
          : firstRead && <span data-skeleton-wait={!showLoading || undefined} className="skeleton-bar skeleton-version" aria-hidden="true" />}</div>
        <div className="header-actions">
          <Hint label={t('setup.project.hint')}><Button ref={observeAccentMotion} className="icon-button project-button" aria-label={t('setup.project.hint')}
            aria-haspopup="dialog" disabled={busy || loading} onClick={() => void openLocation('project')}>
            <Heart size={18} aria-hidden="true" />
          </Button></Hint>
          <Hint label={t('feedback.title')}><Button className="icon-button report-button" aria-label={t('feedback.title')}
            aria-haspopup="dialog" disabled={busy || loading} onClick={() => openDialog('feedback')}>
            <Bug size={18} aria-hidden="true" />
          </Button></Hint>
          <div className="appearance-controls" data-detect-pending={detectionPhase === 'pending' || undefined}><ChoiceMenu label={t('ui.language')} value={language} onChange={changeLanguage} changeAfterClose disabled={appearanceLocked}
            items={[{ value: 'auto', label: t('setup.language.system') }, ...languageItems]} icon={<Globe2 size={16} />} variant="icon" />
            <Hint label={t(dark ? 'setup.theme.light' : 'setup.theme.dark')}><Button className="icon-button" onClick={() => {
              const next = !requestedDark.current; requestedDark.current = next
              transitionAppearance('theme', () => setDark(next)); void preferences(next, requestedLanguage.current)
            }} disabled={appearanceLocked} aria-label={t(dark ? 'setup.theme.light' : 'setup.theme.dark')}>{dark ? <Sun size={16} /> : <Moon size={16} />}</Button></Hint>
          </div>
        </div>
      </header>
      {firstRead ? <SetupSkeleton visible={showLoading} />
        : loadError ? <div className="load-state error-state" role="alert"><AlertCircle size={20} /><p ref={observeTextReflow}>{t(loadError.message)}</p>{errorDetails(loadError.issue)}
          {loadError.message === 'ui.load.failed' && <Button className="button secondary-button" disabled={busy || loading} onClick={() => void load()}>{t('ui.retry')}</Button>}</div>
        : options && snapshot && <>
          <SetupUpdates service={service} snapshot={snapshot} t={t} locked={locked}
            operation={operation === 'install' || operation === 'retry' ? operation : null}
            retry={retryUpdate} install={updateInstalled} />
          {snapshot.notice && <p ref={observeTextReflow} className="secondary small" role="status">{snapshot.notice}</p>}
          <section className="settings-section" aria-labelledby="startup-title"><h2 ref={observeTextReflow} id="startup-title">{t('setup.section.startup')}</h2><div className="settings-card">
            <Toggle label={t('ui.startup')} checked={options.startup} disabled={locked} onChange={value => update('startup', value)} help={helpButton('setup.hint.startup')} />
            <Toggle label={t('ui.desktop')} checked={options.desktop} disabled={locked} onChange={value => update('desktop', value)} />
            <Toggle label={t('ui.silent')} badge={t('ui.unavailable')} checked={options.silent} disabled onChange={() => {}} />
          </div></section>
          <section className="settings-section" aria-labelledby="proxy-title"><Disclosure open={options.proxy}>
            <div className="section-heading"><h2 ref={observeTextReflow} id="proxy-title">{t('ui.proxy')}</h2>{helpButton('ui.help.proxy')}
              <SwitchControl id="proxy-enabled" label={t('setup.option.proxy')} controls={options.proxy ? 'proxy-details' : undefined} checked={options.proxy} disabled={locked} onChange={changeProxy} /></div>
            <DisclosurePanel id="proxy-details">
              <div className="settings-card proxy-card">
                <div className="connection-fields">
                  <div className="connection-protocol-row">
                    <div className="field protocol-field"><span id="protocol-label" data-motion-text>{t('setup.label.protocol')}</span>
                      <SingleChoice segmented labelledBy="protocol-label" items={protocols} value={options.protocol}
                        disabled={locked} onChange={value => update('protocol', value)} />
                    </div>
                  </div>
                  <div className="connection-endpoints">
                    <TextField id="proxy-host" label={t('setup.label.host')} value={options.host} onChange={event => update('host', event.target.value)} disabled={locked} error={fieldError('host')} autoComplete="off" spellCheck={false} />
                    <TextField id="proxy-port" className="port-field" label={t('setup.label.port')} value={options.port} onChange={event => update('port', event.target.value)} disabled={locked} error={fieldError('port')} errorDescriptionId="validation-message" inputMode="numeric" maxLength={5} autoComplete="off"
                      suffix={<Hint label={t(detecting ? 'ui.detect.running' : 'ui.detect')}>
                        <Button className="input-action" aria-label={t(detecting ? 'ui.detect.running' : 'ui.detect')} aria-busy={detecting}
                          disabled={locked || detecting} keepFocus={detecting && !locked} onClick={() => void detect()}>
                          <span className="detect-glyph" data-phase={detectionPhase} aria-hidden="true">
                            <Search className="detect-search" size={16} /><LoaderCircle className="detect-progress" size={16} /><Check className="detect-check" size={16} />
                          </span>
                        </Button></Hint>} />
                  </div>
                </div>
                <Toggle label={t('setup.option.codex')} checked={options.codexEnv} disabled={locked} onChange={value => update('codexEnv', value)} help={helpButton('help.codex')} />
                <Toggle className="cloud-codex-row" label={t('setup.option.cloudcodex')} checked={options.cloudCodex} disabled={locked || !supportsCloudCodex(options)}
                  onChange={value => update('cloudCodex', value)} help={helpButton('help.cloudcodex')} />
                <Toggle className="mcp-local-row" label={t('ui.mcp.label')} checked={local} disabled={locked || !mcp?.revision}
                  onChange={value => changeMcp('local', value)} help={helpButton('ui.mcp.help', mcp?.revision ? 'ui.mcp.hint' : 'ui.mcp.unavailable')} />
                <Toggle className="mcp-meetings-row" label={t('ui.meetings.label')} badge={t('ui.experimental')} checked={meetings}
                  disabled={locked || !mcp?.revision || options.protocol !== 'http'} onChange={value => changeMcp('meetings', value)}
                  help={helpButton('ui.meetings.help', !mcp?.revision ? 'ui.mcp.unavailable' : options.protocol !== 'http' ? 'ui.meetings.http' : 'ui.meetings.hint')} />
                {service.configureChatRoute && snapshot.chatRoute !== undefined && <div className="setting-row chatroute-row" ref={observeWrappedRow}>
                  <div className="setting-label"><span ref={observeTextReflow} data-motion-text>{t('ui.chatroute.label')}</span>
                    <span className="setting-badge"><span data-motion-text>{t('ui.experimental')}</span></span></div>
                  <Button className="control-button" aria-haspopup="dialog" disabled={locked || detecting}
                    onClick={() => openRoute(!!snapshot.chatRoute)}>{!snapshot.chatRoute && <Plus size={15} aria-hidden="true" />}
                    {t(snapshot.chatRoute ? 'ui.chatroute.remove' : 'ui.chatroute.add')}</Button>
                </div>}
              </div>
            </DisclosurePanel></Disclosure></section>
          <section className="settings-section" aria-labelledby="preview-title" aria-busy={checking}><div className="preview-heading"><h2 ref={observeTextReflow} id="preview-title">{t('setup.section.preview')}</h2>
              <div className="preview-actions">{showChecking && !validationDetails && <span className="preview-checking" data-motion-text>{t('ui.arguments.checking')}</span>}
                <div className="preview-details" data-visible={!!validationDetails || undefined} inert={!validationDetails} aria-hidden={!validationDetails || undefined}>
                  <Button className="text-button" onClick={() => { if (validationDetails) showError(validationDetails) }}>
                    {t('ui.details')}<ChevronRight size={12} aria-hidden="true" />
                  </Button>
                </div>
              </div>
            </div>
            <ArgumentPreview fieldRef={preview} label={t('setup.section.preview')} value={generatedArguments} text={previewText}
              invalid={invalidInput} skeleton={showChecking && !previewValue} />
          </section>
          <Disclosure className="advanced-section" open={advanced} onChange={setAdvanced}>
            <DisclosureButton className="advanced-trigger" disabled={busy}><span data-motion-text>{t('setup.section.advanced')}</span><ChevronDown size={16} /></DisclosureButton>
            <DisclosurePanel className="advanced-panel">
              <div className="settings-card advanced-card">
                <TextField label={t('setup.label.directory')} value={options.directory} onChange={event => update('directory', event.target.value)} disabled={locked} error={fieldError('directory')} spellCheck={false}
                  labelActions={<>{helpButton('setup.hint.directory')}<Button className="text-button field-reset" disabled={locked || options.directory === defaultDirectory} onClick={() => update('directory', defaultDirectory)}>{t('setup.action.reset')}</Button></>}
                  suffix={<Hint label={t('setup.action.browse')}><Button className="input-action" aria-label={t('setup.action.browse')} disabled={locked} onClick={() => void chooseDirectory()}><FolderOpen size={16} /></Button></Hint>} />
                <TextField label={t('ui.bypass')} value={options.bypass} onChange={event => update('bypass', event.target.value)} disabled={locked} error={fieldError('bypass')} placeholder="localhost;*.example.com" spellCheck={false} />
                <TextField label={t('ui.extra')} value={options.extra} onChange={event => update('extra', event.target.value)} disabled={locked} error={fieldError('extra')} spellCheck={false} />
                <div className="fallback-field field">
                  <div className="field-heading"><span ref={observeTextReflow}>{t('setup.label.fallback')}</span>{helpButton('help.fallback')}</div>
                  <ChoiceMenu label={t('setup.label.fallback')} disabled={locked} value={options.fallback}
                    items={[
                      { value: 'stop', label: t('setup.fallback.stop') },
                      { value: 'app-id', label: t('setup.fallback.appid') },
                      { value: 'direct', label: t('setup.fallback.direct') },
                    ]}
                    onChange={value => { if (value === 'app-id' || value === 'direct' || value === 'stop') update('fallback', value) }} />
                  <span className="fallback-hint" ref={observeTextReflow} aria-live="polite">{t(options.fallback === 'direct'
                    ? 'setup.fallback.directhint' : options.fallback === 'stop' ? 'setup.fallback.stophint' : 'setup.fallback.appidhint')}</span>
                </div>
                <CompanionPrograms service={service} language={resolved} active={advanced} revision={programRevision} locked={locked}
                  onRefresh={checkInspectedProgram}
                  help={helpButton('ui.help.programs')} t={t} reveal={revealPrograms} onAdd={() => void chooseProgram()} onOpen={() => void openLocation('startup')}
                  onEnabled={setProgramEnabled} onDetails={inspectProgram} onError={showError} />
              </div>
            </DisclosurePanel>
          </Disclosure>
        </>}
    </ScrollBox>
    <footer className="settings-footer">
      <ScrollBox className="status-scroll" label={t('ui.status')}><SetupStatus t={t} result={result} issue={notice}
        warnings={preferenceWarnings} active={!busy && !loading && !loadError} showSkeleton={firstRead && showLoading}
        loadingText={loading ? 'setup.preview.loading' : showChecking ? 'ui.arguments.checking' : undefined} invalid={invalidInput}
        warnBeforeSave={!!options?.proxy && options.codexEnv} onResult={() => openDialog('result')} onIssue={showError}
        onShowInput={() => { preview.current?.focus({ preventScroll: true }); preview.current?.scrollIntoView({ block: 'nearest' }) }} /></ScrollBox>
      <div className="footer-actions"><Button ref={doneButton} className={`button ${saved ? 'primary-button' : 'secondary-button'}`} disabled={busy} onClick={() => closeRequest.current()}>{t(saved ? 'common.done' : 'common.close')}</Button>
        {dirty && <span className="sr-only" id="unsaved-status">{t('setup.status.unsaved')}</span>}
        {!saved && !loadError && <span className="save-slot" data-deploy-label={t('setup.action.deploy')}>
          {firstRead ? <span data-skeleton-wait={!showLoading || undefined} className="skeleton-bar skeleton-save" aria-hidden="true" />
            : <Button ref={saveButton} className="button primary-button save-button" aria-busy={saving || undefined} data-edited={dirty && !busy || undefined}
              data-validating={!locked && checking && previewValue?.valid || undefined} aria-describedby={dirty ? 'unsaved-status' : undefined}
              disabled={locked || !validation?.valid} onClick={() => void save()}>
              {saving && <LoaderCircle size={16} className="spinner" aria-hidden="true" />}{t(saving ? 'setup.status.saving' : snapshot?.hasSettings ? 'setup.action.save' : 'setup.action.deploy')}
            </Button>}
        </span>}</div>
      <NoticeToasts manager={noticeManager} t={t} onOpen={item => { setSelectedNotice(item); openDialog('notice'); focusReturn.current = doneButton.current }} />
    </footer>
    {/* Keep both roots mounted while closed so Base UI can animate the first open. */}
    <FeedbackDialog open={dialogOpen && dialog === 'feedback'} focusReturn={focusReturn} service={service} t={t}
      onClose={() => setDialogOpen(false)} deployed={snapshot?.deployedVersion}
      errors={{ load: loadError?.issue, save: result, operation: notice?.error, validation: validationDetails, details: error }} />
    <Modal open={dialogOpen && dialog !== 'feedback'} title={dialogTitle} variant={dialogVariant} focusReturn={focusReturn} initialFocus={discard || routeOpen || dialog === 'downgrade' ? cancelButton : undefined} onClose={() => { if (!activeOperation.current) setDialogOpen(false) }}
      description={text?.description && t(text.description)}
      actions={discard ? <><Button ref={cancelButton} className="button secondary-button" disabled={busy} onClick={() => setDialogOpen(false)}>{t('ui.keepediting')}</Button><Button className="button danger-button" disabled={busy} onClick={() => void close()}>{t('ui.discard')}</Button></>
        : dialog === 'downgrade' ? <><Button ref={cancelButton} className="button secondary-button" disabled={busy} onClick={() => setDialogOpen(false)}>{t('download.cancel')}</Button>
          <Button className="button danger-button" disabled={busy} onClick={() => void save(true)}>{t('ui.update.back')}</Button></>
        : routeOpen ? <><Button ref={cancelButton} className="button secondary-button" disabled={busy} onClick={() => setDialogOpen(false)}>{t('download.cancel')}</Button>
          <Button className={removing ? 'button danger-button' : 'button primary-button'} aria-busy={busy}
            disabled={busy || checkingUdp || (!removing && (!!portErrorKey(routePort) || (routeUdp && !validUdpRoute(udpRoute))))} onClick={() => void configureRoute(removing)}>
            {busy && <LoaderCircle size={16} className="spinner" aria-hidden="true" />}{t(removing ? 'ui.chatroute.stop' : 'ui.chatroute.confirm')}
          </Button></>
        : pickerOpen ? <><Button className="button secondary-button" disabled={busy} onClick={() => setDialogOpen(false)}>{t('download.cancel')}</Button>
          <Button className="button primary-button" disabled={busy || !selection} onClick={() => { if (dialog === 'program') void addProgram(); else { update('directory', selection); setDialogOpen(false) } }}>{adding && <LoaderCircle size={16} className="spinner" />}{t(adding ? 'ui.adding' : 'ui.select')}</Button></>
          : <Button className="button primary-button" onClick={() => setDialogOpen(false)}>{t('ui.understood')}</Button>}>
      {dialog === 'project' && (projectFailed || !service.native) && <div className="project-address" role="status">
        <p>{t(projectFailed ? 'setup.project.failed' : 'ui.location.preview')}</p>
        <code>https://github.com/EthenGod/ChatGPT-Proxy-Launcher</code>
      </div>}
      {dialog === 'downgrade' && snapshot && <p>{t('ui.update.confirm', { from: snapshot.deployedVersion, to: snapshot.setupVersion })}</p>}
      {dialog === 'route-add' && <div className="chatroute-options">
        <TextField label={t('ui.chatroute.port')} inputMode="numeric" value={routePort} disabled={busy || checkingUdp}
          error={routePort && portErrorKey(routePort) ? t('ui.invalid.port') : undefined}
          onChange={event => { setRoutePort(event.currentTarget.value); setRouteError(undefined) }} />
        <Toggle label="WebRTC" checked={routeRtc} disabled={busy || checkingUdp}
          onChange={value => { setRouteRtc(value); if (!value && !routeQuic) setUdpRoute(''); setRouteError(undefined) }} />
        <Toggle label="QUIC" checked={routeQuic} disabled={busy || checkingUdp}
          onChange={value => { setRouteQuic(value); if (!value && !routeRtc) setUdpRoute(''); setRouteError(undefined) }} />
        {routeUdp && service.testChatRouteUdp && <UdpRoute value={udpRoute} port={portErrorKey(routePort) ? 0 : Number(routePort)}
          disabled={busy || checkingUdp} service={service} t={t} onBusy={setCheckingUdp}
          onChange={value => { setUdpRoute(value); setRouteError(undefined) }} />}
      </div>}
      {routeOpen && routeError && <p className="field-error" role="alert" ref={observeTextReflow}>{t(routeError)}</p>}
      {pickerOpen && <SingleChoice value={selection} onChange={setSelection} disabled={busy} label={dialogTitle}
        items={dialog === 'program' ? samplePrograms.map(({ path, name }) => ({ value: path, label: name }))
          : (service.picker?.directories ?? []).map(path => ({ value: path, label: path }))} />}
      {dialog === 'program-details' && (inspectedProgram
        ? <ProgramDetails key={inspectedProgram.id} program={inspectedProgram} t={t} service={service}
          onSaved={revision => {
            setInspectedProgram(current => current?.id === inspectedProgram.id && current.revision === inspectedProgram.revision
              ? { ...current, revision, verification: undefined, verificationKind: undefined, candidate: undefined, sourceProof: undefined } : current)
            setProgramRevision(previous => previous + 1)
          }}
          onChanged={() => {
            setInspectedProgram(current => current === inspectedProgram ? null : current)
            setProgramRevision(previous => previous + 1)
          }} />
        : <p className="program-advice" role="status">{t('ui.programs.changed')}</p>)}
      {dialog === 'result' && result && <>
        {result.warnings?.map(key => <p ref={observeTextReflow} key={key}>{t(key)}</p>)}
        {!saved || !!result.nativeError || !!result.conflictDirectory ? errorDetails(result) : result.detail && <p ref={observeTextReflow} className="error-detail">{result.detail}</p>}
        {result.commit === 'rollback-incomplete' && <p ref={observeTextReflow}>{t('ui.recovery')}</p>}
        {result.tasks.map(task => <div className="followup" key={task}><p ref={observeTextReflow}>{t(task === 'startup' ? 'ui.task.startup' : 'ui.task.restart')}</p>{task === 'startup' && <Button className="control-button" onClick={() => void openLocation('windows')}>{t('ui.openstartup')}<ArrowUpRight size={14} /></Button>}</div>)}
      </>}
      {dialog === 'error' && error && errorDetails(error)}
      {dialog === 'notice' && selectedNotice && <div className="notice-detail">
        <p ref={observeTextReflow} className="notice-summary">{t(selectedNotice.message, selectedNotice.values)}</p>
        {noticeDetail && <p ref={observeTextReflow}>{typeof noticeDetail === 'string' ? noticeDetail : t(noticeDetail.message, noticeDetail.values)}</p>}
        {selectedNotice.error && errorDetails(selectedNotice.error)}
      </div>}
    </Modal>
  </div>
}
