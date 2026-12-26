import { useEffect, useRef, useState } from 'react'
import { ArrowUpRight, Copy, RefreshCw } from 'lucide-react'
import { Button, ChoiceMenu } from '../../components/controls'
import type { translator } from '../../i18n'
import type { SetupSnapshot } from '../../platform/types'
import type { SetupService, UpdateInfo } from './contract'

interface Props {
  service: SetupService; snapshot: SetupSnapshot; t: ReturnType<typeof translator>
  locked: boolean; install: () => void; retry?: () => void
}

export function SetupUpdates({ service, snapshot, t, locked, install, retry }: Props) {
  const [open, setOpen] = useState(false)
  const [result, setResult] = useState<UpdateInfo>()
  const [pending, setPending] = useState(false)
  const [copied, setCopied] = useState(false)
  const [failed, setFailed] = useState(false)
  const current = useRef(0)
  async function check(manual: boolean, preview?: boolean) {
    if (!service.checkUpdate) return
    const id = ++current.current
    setPending(true); setFailed(false); setCopied(false)
    try {
      const data = await service.checkUpdate(manual, preview)
      if (id !== current.current) return
      setResult(data)
      if (data.tag) setOpen(true)
    } catch {
      if (id === current.current) setResult(previous => ({ status: 'failed', preview: preview ?? previous?.preview ?? false }))
    } finally { if (id === current.current) setPending(false) }
  }
  useEffect(() => {
    const frame = requestAnimationFrame(() => void check(false))
    return () => { cancelAnimationFrame(frame); ++current.current }
  }, [service])
  async function visit() {
    if (!result?.tag) return
    try {
      if (result.command) {
        await navigator.clipboard.writeText(result.command)
        setCopied(true)
      } else await service.openRelease?.(result.tag)
    } catch { setFailed(true) }
  }
  const canInstall = service.updateInstalled && (snapshot.versionOrder === -1 || (snapshot.hasSettings && !snapshot.deployed))
  return <div className="setup-updates">
    <div className="update-actions">
      <Button className="text-button" aria-expanded={open} onClick={() => setOpen(!open)}>
        {result?.tag ? t(result.status === 'important' ? 'ui.update.important' : 'ui.update.available', { tag: result.tag }) : t('ui.update.check')}
      </Button>
      {snapshot.pendingUpdate && retry && <Button className="control-button" disabled={locked} onClick={retry}>{t('ui.update.retry')}</Button>}
      {canInstall && <Button className="control-button" disabled={locked} onClick={install}>
        {t(snapshot.deployed ? 'ui.update.now' : 'ui.update.repair')}</Button>}
    </div>
    {open && <div className="update-body">
      <div className="update-actions">
        <ChoiceMenu label={t('ui.update.scope')} value={result?.preview ? 'preview' : 'stable'} disabled={pending}
          items={[{ value: 'stable', label: t('ui.update.stable') }, { value: 'preview', label: t('ui.update.preview') }]}
          onChange={value => void check(true, value === 'preview')} />
        <Button className="control-button" disabled={pending} onClick={() => void check(true, result?.preview)}>
          <RefreshCw size={14} className={pending ? 'spinner' : ''} />{t(pending ? 'ui.update.checking' : 'ui.update.check')}
        </Button>
      </div>
      {!pending && result && (!result.tag ? <span role="status">{t(result.status === 'ok' ? 'ui.update.ok' :
        result.status === 'limit' ? 'ui.update.limit' : 'ui.update.failed')}</span> : <>
        {result.command && <><code dir="ltr">{result.command}</code><span>{t('ui.update.ps')}</span></>}
        <Button className="control-button" onClick={() => void visit()}>
          {result.command ? <Copy size={14} /> : <ArrowUpRight size={14} />}
          {t(result.command ? copied ? 'ui.update.copied' : 'ui.update.copy' : 'ui.update.github')}
        </Button>
      </>)}
      {snapshot.pendingUpdate && <span role="status">{t('ui.update.pending')}</span>}
      {!!result?.checkedAt && <span>{t('ui.update.last', { time: new Date((result.checkedAt - 11644473600) * 1000).toLocaleString() })}</span>}
      {!!result?.failedChecks && <span>{t('ui.update.delayed')}</span>}
      {result?.repairFailed && <span>{t('ui.update.repairfailed')}</span>}
      {failed && <span role="status">{t('ui.update.failed')}</span>}
    </div>}
  </div>
}
