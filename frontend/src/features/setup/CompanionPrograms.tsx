import { observeTextReflow, observeWrappedRow } from '../../components/textReflow'
import { memo, useEffect, useEffectEvent, useLayoutEffect, useMemo, useReducer, useRef, useState, type ReactNode, type RefObject } from 'react'
import { Tooltip } from '@base-ui/react/tooltip'
import { AppWindow, ArrowUpRight, Network, BadgeCheck, ChevronRight, CircleAlert, FileCode2, FileJson2, FileSymlink, FileTerminal, Folder, FolderOpen, Plus, RefreshCw } from 'lucide-react'
import { Button, Hint, HintPopup, SwitchControl } from '../../components/controls'
import { ScrollBox } from '../../components/ScrollBox'
import type { translator } from '../../i18n'
import { VerificationSettings } from './VerificationSettings'
import { ProgramSettings } from './ProgramSettings'
import { isAdapted } from './contract'
import type { ListedProgram, ProgramLink, ProgramList, SetupService, VerificationStatus } from './contract'
import { useDelayedLoading } from './SetupSkeleton'
import { nativeIssue, type ErrorInfo } from './errors'

type Translate = ReturnType<typeof translator>
const builtinIcons = { 'builtin:network': Network, 'builtin:terminal': FileTerminal, 'builtin:app': AppWindow }
const fileIcons = new Map([['exe', AppWindow], ['lnk', FileSymlink], ['ps1', FileTerminal], ['cmd', FileTerminal], ['bat', FileTerminal], ['json', FileJson2]])

function ProgramHints({ children }: { children: ReactNode }) {
  return <Tooltip.Root<ListedProgram>>{({ payload }) => <>
    {children}
    <HintPopup>{payload && (payload.arguments ? payload.path + '\n' + payload.arguments : payload.path)}</HintPopup>
  </>}</Tooltip.Root>
}

function ProgramIcon({ program }: { program: ListedProgram }) {
  const [failed, setFailed] = useState<string>()
  const image = program.icon && program.icon !== failed ? program.icon : undefined
  const extension = program.path.slice(program.path.lastIndexOf('.') + 1).toLowerCase()
  const Icon = program.display?.icon ? builtinIcons[program.display.icon] : fileIcons.get(extension) ?? FileCode2
  return <span className="program-icon" data-image={image ? '' : undefined} aria-hidden="true">
    {image ? <img src={image} alt="" draggable={false} onError={() => setFailed(image)} /> : <Icon size={16} />}
  </span>
}

type StatusProps = { status: ListedProgram['status']; t: Translate }
function ProgramBadge({ program, t }: { program: ListedProgram; t: Translate }) {
  const adapted = isAdapted(program.status)
  const kind = program.verification && (program.candidate
    ? program.sourceProof && program.verificationKind !== 'program' && program.verificationKind
    : program.verificationKind === 'program' && 'program')
  const level = !adapted ? 'unadapted' : !kind ? 'adapted' : kind === 'source' || kind === 'directory' ? kind : 'verified'
  return <span className="program-badge" data-level={level}>
    {level === 'verified' && <BadgeCheck size={13} aria-hidden="true" />}
    <span data-motion-text>{t(`ui.programs.${level}`)}</span>
  </span>
}
function ProgramState({ status, t }: StatusProps) {
  if (status === 'disabled' || status === 'adapted-disabled') return <span className="program-state" data-motion-text>{t('ui.programs.disabled')}</span>
  if (status === 'ordinary' || status === 'adapted') return null
  const labels = { invalid: 'ui.programs.invalid', unavailable: 'ui.programs.unavailable', 'dependency-blocked': 'ui.programs.dependency' } as const
  return <span className="program-state" data-warning>
    <CircleAlert size={13} aria-hidden="true" /><span ref={observeTextReflow} data-motion-text>{t(labels[status])}</span></span>
}

type DisplayList = ProgramList & { language: string; rows: ListedProgram[] }

function displayRows(entries: ListedProgram[], language: string) {
  if (!entries.some(program => program.display)) return entries
  const rows = entries.map(program => {
    const display = program.display
    if (!display) return program
    const translated = display.translations?.[language]
    return { ...program, name: translated?.displayName ?? display.displayName ?? program.name,
      display: translated?.description == null ? display : { ...display, description: translated.description } }
  })
  if (rows.length < 2) return rows
  const compare = new Intl.Collator(language).compare
  return rows.sort((a, b) => compare(a.name, b.name) || a.id.localeCompare(b.id))
}

type ListLayout = { tops: Map<string, number>; height: number; added: string | undefined }
const listMotion = { duration: 230, easing: 'cubic-bezier(.22,.61,.36,1)' }

function captureListChange(container: HTMLElement, entries: ListedProgram[], afterAdd: boolean): ListLayout {
  const rows = [...container.querySelectorAll<HTMLLIElement>('.program-list > li')]
  const origin = rows[0]?.parentElement?.getBoundingClientRect().top ?? 0
  const tops = new Map(rows.map(row => [row.dataset.programId!, row.getBoundingClientRect().top - origin]))
  const additions = afterAdd ? entries.filter(entry => !tops.has(entry.id)) : []
  return { tops, height: container.getBoundingClientRect().height, added: additions.length === 1 ? additions[0]?.id : undefined }
}

function animateListChange(container: HTMLElement, before: ListLayout) {
  const viewport = container.querySelector<HTMLElement>('.scroll-viewport')
  const rows = [...container.querySelectorAll<HTMLLIElement>('.program-list > li')]
  // An immediate second change starts from the currently painted position.
  container.getAnimations?.({ subtree: true }).filter(animation => animation.id === 'program-layout').forEach(animation => animation.cancel())
  const motion = !!container.animate && !window.matchMedia('(prefers-reduced-motion: reduce)').matches &&
    !document.documentElement.matches('[data-window-resizing], [data-appearance-transition]')
  const height = container.getBoundingClientRect().height
  const positions = rows.map(row => ({ row, top: row.offsetTop }))
  if (motion && Math.abs(before.height - height) > 1) {
    container.animate([{ height: before.height + 'px' }, { height: height + 'px' }], { ...listMotion, id: 'program-layout' })
  }
  for (const { row, top } of positions) {
    const id = row.dataset.programId!
    const delta = (before.tops.get(id) ?? top) - top
    if (motion && Math.abs(delta) > 1) {
      row.animate([{ transform: `translateY(${delta}px)` }, { transform: 'none' }], { ...listMotion, id: 'program-layout' })
    }
    if (viewport && id === before.added) {
      const bottom = top + row.offsetHeight
      const target = top < viewport.scrollTop ? top : bottom - viewport.clientHeight
      if (top < viewport.scrollTop || bottom > viewport.scrollTop + viewport.clientHeight) {
        viewport.scrollTo?.({ top: target, behavior: motion ? 'smooth' : 'instant' })
      }
    }
  }
}

export function ProgramDetails({ program, t, service, onChanged, onSaved }: { onSaved: (revision: string) => void; program: ListedProgram; t: Translate; service: SetupService; onChanged: () => void }) {
  const display = program.display
  const [opening, setOpening] = useState(false)
  const [message, setMessage] = useState('')
  async function visit(field: ProgramLink, url: string) {
    if (opening) return
    if (!service.openProgramLink) { setMessage(t('ui.location.preview')); return }
    setOpening(true)
    setMessage('')
    try {
      if (program.sourceProof && program.candidate) {
        await service.openProgramLink(program.id, field, url, true, { candidate: program.candidate, sourceProof: program.sourceProof })
      } else await service.openProgramLink(program.id, field, url, !!program.verification)
    } catch (cause) {
      if (program.verification && nativeIssue(cause).nativeError === 1237) onChanged()
      else setMessage(t('ui.programs.linkfailed'))
    } finally { setOpening(false) }
  }
  return <div className="program-details">
    <div className="program-identity"><ProgramIcon program={program} /><strong dir="auto">{program.name}</strong><ProgramBadge program={program} t={t} /></div>
    <ProgramState status={program.status} t={t} />
    {display?.description && <p className="program-description" dir="auto" ref={observeTextReflow}>{display.description}</p>}
    {display && <dl className="program-author">
      {display.developer && <div><dt>{t('ui.programs.developer')}</dt><dd dir="auto">{display.developer}</dd></div>}
      <div><dt>{t('ui.programs.version')}</dt><dd>{display.version}</dd></div>
    </dl>}
    {isAdapted(program.status) && program.revision?.startsWith('reg:') &&
      <ProgramSettings program={program} service={service} t={t} onSaved={onSaved} />}
    {program.verification && <p className="program-description" ref={observeTextReflow}>
      {program.signedIndex && t('ui.programs.signedindex')}{program.signedIndex && ' '}
      {program.verificationKind === 'directory' ? t('ui.programs.directorynote', { name: program.directory ?? '' })
        : t(program.verificationKind === 'project' ? 'ui.programs.projectnote'
        : program.sourceProof ? 'ui.programs.sourcenote' : 'ui.programs.programnote')}
    </p>}
    <dl className="program-properties">
      {(['verification', 'projectUrl', 'issuesUrl'] as const).map(field => {
        const url = field === 'verification' ? program.verification : display?.[field]
        return url && <div key={field}><dt>
          <Button className="text-button program-link" disabled={opening} aria-describedby={field} onClick={() => void visit(field, url)}>
            {t(field === 'verification' ? (program.sourceProof ? 'ui.programs.release' : 'ui.programs.verification')
              : field === 'projectUrl' ? 'ui.programs.project' : 'ui.programs.issues')}<ArrowUpRight size={14} aria-hidden="true" />
          </Button></dt><dd id={field} dir="ltr" ref={observeTextReflow}>{url}</dd></div>
      })}
      {display && <div><dt>{t('ui.programs.id')}</dt><dd dir="ltr">{program.id}</dd></div>}
      <div><dt>{t('ui.programs.path')}</dt><dd ref={observeTextReflow} dir="auto">{program.path}</dd></div>
      {program.arguments && <div><dt>{t('ui.arguments')}</dt><dd ref={observeTextReflow} dir="auto">{program.arguments}</dd></div>}
    </dl>
    {message && <p className="program-advice" role="status">{message}</p>}
    {(program.status === 'invalid' || program.status === 'unavailable') && <p ref={observeTextReflow} className="program-advice">
      {t(program.status === 'invalid' ? 'ui.programs.repair.registration' : 'ui.programs.repair.shortcut')}</p>}
  </div>
}

interface ProgramActions {
  onDetails: (program: ListedProgram) => void
  onEnabled: (key: string, revision: string, enabled: boolean) => void
}

// A refresh temporarily locks switches. Keep the heavier tooltip and icon
// stable. React compares every field, including the arguments and evidence
// used when the user opens the details, even when the ID does not change.
const ProgramButton = memo(function ProgramButton({ t, locked, onDetails, ...program }:
  ListedProgram & Pick<ProgramActions, 'onDetails'> & { t: Translate; locked: boolean }) {
  return <Tooltip.Trigger payload={program} delay={500} render={
    <Button className="program-row"
      disabled={locked} aria-haspopup="dialog" onClick={() => onDetails(program)}>
      <ProgramIcon program={program} /><span className="program-title"><span className="program-name" dir="auto">{program.name}</span>
        <ProgramBadge program={program} t={t} /></span>
      <ProgramState status={program.status} t={t} /><ChevronRight className="program-chevron" size={14} aria-hidden="true" />
    </Button>} />
})

// Typing and validation in the form must not rebuild every tooltip and switch.
const ProgramRows = memo(function ProgramRows({ entries, t, locked, disableSwitches, focusSwitch, onDetails, onEnabled }: ProgramActions & {
  entries: ListedProgram[]; t: Translate; locked: boolean; disableSwitches: boolean; focusSwitch: RefObject<string | null>
}) {
  return <ScrollBox className="program-scroll" label={t('ui.programs')}>
    <ProgramHints><ul className="program-list">{entries.map(program => {
      const key = program.revision?.startsWith('reg:') ? program.id : program.name
      return <li key={program.id} data-program-id={program.id} data-switch-key={key}>
        <ProgramButton {...program} t={t} locked={locked} onDetails={onDetails} />
        {program.revision && <SwitchControl label={t('ui.programs.toggle', { name: program.name })}
          checked={program.status !== 'disabled' && program.status !== 'adapted-disabled'}
          disabled={disableSwitches}
          onChange={enabled => {
            focusSwitch.current = key
            if (program.revision) onEnabled(key, program.revision, enabled)
          }} />}
      </li>
    })}</ul></ProgramHints>
  </ScrollBox>
})

export function CompanionPrograms({ service, active, revision, locked, help, t, language, reveal, onAdd, onOpen, onDetails, onRefresh, onEnabled, onError }: ProgramActions & {
  onRefresh: (entries: ListedProgram[]) => void
  service: SetupService; active: boolean; revision: number; locked: boolean; help: ReactNode; t: Translate; language: string
  reveal: RefObject<boolean>; onAdd: () => void; onOpen: () => void; onError: (error: ErrorInfo) => void
}) {
  const [list, setList] = useState<DisplayList | null>(null)
  const [issue, setIssue] = useState<ErrorInfo | null>(null)
  const [pending, setPending] = useState(false)
  const showLoading = useDelayedLoading(active && pending && !issue)
  // Disable immediately. Only fade existing switches if the read actually takes a while.
  const quickRefresh = pending && !!list && !issue && !locked && !showLoading
  const [request, refresh] = useReducer(n => n + 1, 0)
  const forceCheck = useRef(false)
  const [settingsOpen, setSettingsOpen] = useState(false)
  const [reviewStatus, setReviewStatus] = useState<VerificationStatus>()
  const lastReview = useRef<{ key: string; at: number; result: Promise<VerificationStatus> } | null>(null)
  const skipCheck = useRef(false)
  const results = useRef<HTMLDivElement>(null)
  const previousLayout = useRef<ListLayout | null>(null)
  const lastRevision = useRef(revision)
  const focusSwitch = useRef<string | null>(null)
  const entries = useMemo(() => {
    if (!list) return []
    const rows = list.language === language ? list.rows : displayRows(list.entries, language)
    // A failed refresh may keep the previous rows, but cannot confirm their files.
    if (!issue) return rows
    return rows.map(program => {
      if (!program.verification) return program
      const row = { ...program }
      delete row.verification
      delete row.verificationKind
      delete row.sourceProof
      delete row.signedIndex
      return row
    })
  }, [list, language, issue])
  // Reads and proof checks can outlive a language switch. Share the current
  // display order with the dialog without restarting either request.
  const publishList = useEffectEvent((result: ProgramList, readRevision?: number) => {
    const rows = displayRows(result.entries, language)
    if (readRevision !== undefined) {
      const reordered = rows.length !== entries.length || rows.some((row, i) => row.id !== entries[i]?.id)
      previousLayout.current = list && results.current && reordered
        ? captureListChange(results.current, rows, lastRevision.current !== readRevision) : null
      lastRevision.current = readRevision
      setIssue(null)
    }
    setList({ ...result, language, rows })
    onRefresh(rows)
  })
  // The native verifier admits one background request. Keep only the newest refresh waiting behind it.
  const checks = useRef<{ busy: boolean; next?: () => void }>({ busy: false })
  // Keep the previous deadlines running while a replacement list is still being read.
  const expiry = useRef<number | undefined>(undefined)
  useEffect(() => () => window.clearTimeout(expiry.current), [])
  useEffect(() => {
    if (!active) return
    let current = true
    let reviewTimer: number | undefined
    setPending(true)
    setReviewStatus(undefined)
    const queue = checks.current
    async function checkSources(result: ProgramList) {
      if (!service.verifySources || !current) return
      const candidates = result.entries.flatMap(({ id, candidate, verification }) =>
        candidate && !verification ? [{ id, candidate }] : [])
      if (!candidates.length) return
      const fresh = forceCheck.current
      forceCheck.current = false
      const matches = await service.verifySources(candidates, fresh).catch(() => [])
      if (!current || !matches.length) return
      const byId = new Map(matches.map(match => [match.id, match]))
      const received = performance.now()
      // Mixed batches have different deadlines. Expire only the due rows, with one timer and no polling.
      const publish = () => {
        const elapsed = performance.now() - received
        let next = Infinity
        const entries = result.entries.map(row => {
          const proof = byId.get(row.id)
          if (!proof || proof.candidate !== row.candidate || proof.remainingMs <= elapsed) return row
          next = Math.min(next, proof.remainingMs - elapsed)
          return { ...row, ...proof }
        })
        publishList({ ...result, entries })
        if (Number.isFinite(next)) expiry.current = window.setTimeout(publish, Math.ceil(next))
        else setReviewStatus(previous => previous === 'confirmed' ? undefined : previous)
      }
      publish()
      const match = matches.find(item => item.verificationKind === 'directory' && item.review)
      const review = match?.review
      const key = review && match ? review + match.sourceProof + match.candidate : ''
      if (!match || !review || !service.reviewSources) return
      const apply = (status: VerificationStatus) => {
        if (!current || performance.now() - received >= match.remainingMs) return
        setReviewStatus(status)
        if (status !== 'confirmed' && status !== 'limited' && status !== 'offline') {
          byId.delete(match.id)
          window.clearTimeout(expiry.current)
          publish()
        }
      }
      // A focus refresh may finish before an earlier review. Join the same promise so its
      // revocation also removes the newer view of this exact proof.
      const previous = lastReview.current
      if (!fresh && previous?.key === key && performance.now() - previous.at < 60_000) {
        void previous.result.then(apply)
        return
      }
      reviewTimer = window.setTimeout(() => {
        if (!current || !service.reviewSources || performance.now() - received >= match.remainingMs) return
        const result = service.reviewSources([{ id: match.id, candidate: match.candidate }], review)
          .catch((): VerificationStatus => 'offline')
        lastReview.current = { key, at: performance.now(), result }
        void result.then(apply)
      }, 1500)
    }
    void service.listPrograms().then(result => {
      if (!current) return
      window.clearTimeout(expiry.current)
      publishList(result, revision)
      if (skipCheck.current) { skipCheck.current = false; return }
      if (result.incomplete || !service.verifySources || !result.entries.some(row => row.candidate)) return
      const run = () => {
        queue.busy = true
        queue.next = undefined
        void checkSources(result).finally(() => {
          queue.busy = false
          queue.next?.()
        })
      }
      if (queue.busy) queue.next = run
      else run()
    }).catch(cause => {
      if (!current) return
      window.clearTimeout(expiry.current)
      setIssue(nativeIssue(cause))
      onRefresh([])
    }).finally(() => { if (current) setPending(false) })
    return () => {
      current = false
      queue.next = undefined
      window.clearTimeout(reviewTimer)
    }
  }, [service, active, revision, request, onRefresh])
  useEffect(() => {
    if (!active || locked || pending) return
    const resume = () => {
      // WebView2 drops keyboard focus when the refresh disables a switch.
      const focused = document.activeElement
      if (focused?.matches('[role="switch"]') && results.current?.contains(focused)) {
        focusSwitch.current = focused.closest<HTMLElement>('[data-switch-key]')?.dataset.switchKey ?? null
      }
      refresh()
    }
    window.addEventListener('focus', resume)
    return () => window.removeEventListener('focus', resume)
  }, [active, locked, pending])

  const section = useRef<HTMLElement>(null)
  useLayoutEffect(() => {
    if (focusSwitch.current && !pending && !locked && (lastRevision.current === revision || issue)) {
      if (document.activeElement === document.body) {
        const row = Array.from(results.current?.querySelectorAll<HTMLElement>('[data-switch-key]') ?? [])
          .find(item => item.dataset.switchKey === focusSwitch.current)
        row?.querySelector<HTMLElement>('[role=switch]')?.focus({ preventScroll: true })
      }
      focusSwitch.current = null
    }
  }, [locked, pending, list, revision, issue])
  useLayoutEffect(() => {
    if (previousLayout.current && results.current) animateListChange(results.current, previousLayout.current)
    previousLayout.current = null
    if (!reveal.current || (!list && !issue)) return
    reveal.current = false
    section.current?.scrollIntoView?.({ block: 'nearest' })
  }, [reveal, list, issue])

  return <section ref={section} className="programs-group" aria-labelledby="programs-title">
    <div ref={observeWrappedRow} className="programs-heading">
      <div className="programs-label"><h2 ref={observeTextReflow} id="programs-title">{t('ui.programs')}</h2>{help}</div>
      <div className="program-actions">
        {service.verificationSettings && <Button className="text-button" aria-expanded={settingsOpen}
          aria-controls={settingsOpen ? 'verification-settings' : undefined} disabled={locked}
          onClick={() => setSettingsOpen(open => !open)}>{t('ui.verify.title')}</Button>}
        <Hint label={t('ui.programs.refresh')}><Button className="icon-button program-refresh" disabled={locked || pending}
          focusableWhenDisabled={pending && !locked} aria-label={t('ui.programs.refresh')} aria-busy={pending} onClick={() => { forceCheck.current = true; refresh() }}>
          <RefreshCw size={15} style={{ transform: 'rotate(' + request * 180 + 'deg)' }} /></Button></Hint>
        <Hint label={t('setup.action.openstartup')}><Button className="icon-button" disabled={locked} aria-label={t('setup.action.openstartup')} onClick={onOpen}><FolderOpen size={16} /></Button></Hint>
        <Button className="control-button program-add" disabled={locked} onClick={onAdd}><Plus size={15} />{t('setup.action.add')}</Button>
      </div>
    </div>
    {settingsOpen && <VerificationSettings t={t} service={service} locked={locked}
      onChanged={(clear, tested) => {
        window.clearTimeout(expiry.current)
        lastReview.current = null
        setReviewStatus(undefined)
        skipCheck.current = clear
        forceCheck.current = !clear && !tested
        setList(null)
        onRefresh([])
        refresh()
      }} />}
    {reviewStatus && <div className="program-advice" role="status">{t(`ui.verify.${reviewStatus}`)}</div>}
    <span className="sr-only" aria-live="polite">{showLoading && t('ui.programs.loading')}</span>
    <div ref={results} className="program-results" aria-busy={pending} data-refreshing={quickRefresh && lastRevision.current === revision || undefined}>
      {entries.length > 0 && <ProgramRows entries={entries} t={t} locked={locked}
        disableSwitches={locked || pending || !!issue || lastRevision.current !== revision}
        focusSwitch={focusSwitch} onDetails={onDetails} onEnabled={onEnabled} />}
      {!list && !issue && <div className="program-placeholder" data-skeleton-wait={!showLoading || undefined} aria-hidden="true">{[0, 1].map(i => <div key={i}>
        <span className="skeleton-bar program-skeleton-icon" /><span className="skeleton-bar skeleton-label" /></div>)}</div>}
      {list && !entries.length && !issue && !list.incomplete && <p className="program-empty"><Folder size={18} aria-hidden="true" /><span ref={observeTextReflow} data-motion-text>{t('ui.programs.empty')}</span></p>}
      {issue ? <div className="program-message" role="status"><CircleAlert size={15} aria-hidden="true" /><span ref={observeTextReflow} data-motion-text>{t('ui.programs.failed')}</span>
        <Button className="text-button" onClick={() => onError(issue)}>{t('ui.details')}</Button></div>
        : list?.incomplete && <p className="program-message" role="status"><CircleAlert size={15} aria-hidden="true" /><span ref={observeTextReflow} data-motion-text>{t('ui.programs.partial')}</span></p>}
    </div>
  </section>
}
