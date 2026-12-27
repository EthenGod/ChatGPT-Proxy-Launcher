import { memo, useEffect, useRef, useState } from 'react'
import { Collapsible } from '@base-ui/react/collapsible'
import { ArrowRight, ArrowUpRight, Check, ChevronDown, CircleAlert, CircleCheck, Copy, Download, LoaderCircle, RefreshCw } from 'lucide-react'
import { Button, ChoiceMenu } from '../../components/controls'
import { observeTextReflow } from '../../components/textReflow'
import type { translator } from '../../i18n'
import type { SetupSnapshot } from '../../platform/types'
import type { SetupService, UpdateInfo } from './contract'

interface Props {
  service: SetupService; snapshot: SetupSnapshot; t: ReturnType<typeof translator>
  locked: boolean; operation: 'install' | 'retry' | null; install: () => void; retry: () => void
}

export function canUpdateInstalled(state: SetupSnapshot) {
  return state.hasSettings && state.validArguments && (state.deployed
    ? state.versionOrder === -1 && !!state.deployedVersion : !state.deployedVersion)
}

export const SetupUpdates = memo(function SetupUpdates({ service, snapshot, t, locked, operation, install, retry }: Props) {
  const [expanded, setExpanded] = useState<boolean>()
  const [result, setResult] = useState<UpdateInfo>()
  const [preview, setPreview] = useState(false)
  const [pending, setPending] = useState(false)
  const [action, setAction] = useState<'idle' | 'busy' | 'copied' | 'failed'>('idle')
  const current = useRef(0)
  const { deployed, deployedVersion, setupVersion, pendingUpdate } = snapshot
  const canInstall = !!service.updateInstalled && canUpdateInstalled(snapshot)
  const deployment = deployed ? deployedVersion
    ? t(service.updateInstalled ? 'ui.update.installed' : 'setup.state.version', { version: deployedVersion })
    : t('setup.state.unknownversion')
    : t(canInstall ? 'ui.update.missing' : snapshot.hasSettings ? 'setup.state.missing' : 'setup.state.absent')

  async function check(manual: boolean, channel?: boolean) {
    if (!service.checkUpdate) return
    const id = ++current.current
    if (manual) setExpanded(true)
    if (channel !== undefined) setPreview(channel)
    setPending(true)
    setAction('idle')
    try {
      const data = await service.checkUpdate(manual, channel)
      if (id !== current.current) return
      setPreview(data.preview)
      setResult(data)
    } catch {
      if (id === current.current) setResult({ status: 'failed', preview: channel ?? preview })
    } finally { if (id === current.current) setPending(false) }
  }
  useEffect(() => {
    if (!service.checkUpdate) return
    const frame = requestAnimationFrame(() => void check(false))
    return () => { cancelAnimationFrame(frame); ++current.current }
  }, [service])

  // A refresh invalidates the old download action, including late clipboard results.
  const release = !pending && result?.tag && (result.status === 'important' || result.status === 'available') ? result : undefined
  async function visit() {
    if (!release?.tag || action === 'busy') return
    const id = current.current
    setAction('busy')
    try {
      if (release.command) await navigator.clipboard.writeText(release.command)
      else if (service.openRelease) await service.openRelease(release.tag)
      else throw new Error()
      if (id === current.current) setAction(release.command ? 'copied' : 'idle')
    } catch { if (id === current.current) setAction('failed') }
  }

  const open = expanded ?? !!release
  const checking = pending || !result
  const latest = !checking && result.status === 'ok'
  const recommendation = release?.tag && t(release.status === 'important' ? 'ui.update.important' : 'ui.update.available', { tag: release.tag })
  return <Collapsible.Root className="setup-updates" open={open} onOpenChange={setExpanded}>
    <div className="update-summary">
      <div className="deployment-status" id="launcher-target">
        <span className={`status-dot ${deployed ? 'is-deployed' : ''}`} />
        <span ref={observeTextReflow}>{deployment}</span>
        {canInstall && <><ArrowRight size={13} aria-hidden="true" /><span dir="ltr">v{setupVersion}</span></>}
      </div>
      {canInstall && <Button className="control-button local-update" disabled={locked} onClick={install}
        aria-busy={operation === 'install'} aria-describedby="launcher-target">
        {operation === 'install' && <LoaderCircle size={14} className="spinner" />}
        {t(deployed ? 'ui.update.now' : 'ui.update.repair')}
      </Button>}
      {service.checkUpdate && <Collapsible.Trigger className="text-button update-trigger" disabled={locked}>
        <span data-motion-text>{!open && recommendation ? recommendation : t('ui.update.title')}</span><ChevronDown size={14} aria-hidden="true" />
      </Collapsible.Trigger>}
    </div>
    {service.checkUpdate && <Collapsible.Panel className="disclosure-panel">
      <div className="update-body settings-card">
        <div className="update-row">
          <div className="update-result" role="status">
            {checking ? <LoaderCircle size={16} className="spinner" /> : release ? <Download size={16} /> :
              latest ? <CircleCheck size={16} className="update-ok" /> : <CircleAlert size={16} />}
            <span>{checking ? t('ui.update.checking') : recommendation || t(latest ? 'ui.update.ok' :
              result.status === 'limit' ? 'ui.update.limit' : 'ui.update.failed')}</span>
          </div>
          <div className="update-actions">
            <ChoiceMenu label={t('ui.update.scope')} value={preview ? 'preview' : 'stable'} disabled={checking || locked}
              items={[{ value: 'stable', label: t('ui.update.stable') }, { value: 'preview', label: t('ui.update.preview') }]}
              onChange={value => void check(true, value === 'preview')} />
            <Button className="control-button" disabled={checking || locked} onClick={() => void check(true)}>
              <RefreshCw size={14} />{t('ui.update.check')}
            </Button>
          </div>
        </div>
        {release && <>
          {release.command && <code dir="ltr">{release.command}</code>}
          <div className="update-row">
            <span>{release.command ? t('ui.update.ps') : t('ui.update.download')}</span>
            <Button className="control-button" disabled={locked || action === 'busy'} onClick={() => void visit()}>
              {release.command ? action === 'copied' ? <Check size={14} /> : <Copy size={14} /> : <ArrowUpRight size={14} />}
              {t(release.command ? action === 'copied' ? 'ui.update.copied' : 'ui.update.copy' : 'ui.update.github')}
            </Button>
          </div>
          {action === 'failed' && <span role="status">{t(release.command ? 'ui.update.copyfailed' : 'ui.update.openfailed')}</span>}
        </>}
      </div>
    </Collapsible.Panel>}
    {deployed && pendingUpdate && <div className="update-row update-retry">
      <span role="status">{t('ui.update.pending')}</span>
      {service.retryUpdate && <Button className="control-button" disabled={locked} onClick={retry}>
        {operation === 'retry' && <LoaderCircle size={14} className="spinner" />}{t('ui.update.retry')}
      </Button>}
    </div>}
    {snapshot.repairFailed && <p className="program-advice">{t('ui.update.repairfailed')}</p>}
  </Collapsible.Root>
})
