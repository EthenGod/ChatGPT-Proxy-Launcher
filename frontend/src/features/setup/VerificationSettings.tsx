import { useEffect, useRef, useState } from 'react'
import { Button, ChoiceMenu, TextField, Toggle } from '../../components/controls'
import type { translator } from '../../i18n'
import type { SetupService, VerificationOptions, VerificationAction, VerificationReport } from './contract'

const defaults: VerificationOptions = { mode: 'github', seconds: 12, catalog: '', id: '', key: '', url: '', later: false }
type Props = { service: SetupService; locked: boolean; t: ReturnType<typeof translator>; onChanged: (clear: boolean, tested?: boolean) => void }

export function VerificationSettings({ service, locked, t, onChanged }: Props) {
  const [options, setOptions] = useState(defaults)
  const [ids, setIds] = useState<string[]>([])
  const [hasIndex, setHasIndex] = useState(false)
  const [trusted, setTrusted] = useState(false)
  const [pending, setPending] = useState<VerificationAction>()
  const [result, setResult] = useState<{ action: VerificationAction; report: VerificationReport }>()
  const current = useRef(0)
  const busy = locked || !!pending
  const mirror = options.mode === 'mirror'
  const external = !mirror && options.mode !== 'github'
  const valid = Number.isInteger(options.seconds) && options.seconds >= 3 && options.seconds <= 30 &&
    (!mirror || (hasIndex && options.url.startsWith('https://'))) &&
    (!external || (ids.includes(options.id) && /^[a-fA-F0-9]{128}$/.test(options.key) &&
      /^[a-zA-Z0-9-]+\/[a-zA-Z0-9_.-]+$/.test(options.catalog) &&
      (options.mode !== 'custom' || options.url.startsWith('https://'))))
  function change(update: Partial<VerificationOptions>) {
    if (update.id !== undefined || update.key !== undefined || update.catalog !== undefined) setTrusted(false)
    setOptions(previous => ({ ...previous, ...update }))
    setResult(undefined)
  }
  async function perform(action: VerificationAction) {
    if (!service.verificationSettings) return
    const id = ++current.current
    setPending(action)
    setResult(undefined)
    const report = await service.verificationSettings(action, action === 'read' || action === 'clear' ? undefined : options)
      .catch((): VerificationReport => ({ status: 'invalid', programs: [] }))
    if (report.invalidated) onChanged(report.status !== 'ok', true)
    else if (report.status === 'ok' && (action === 'save' || action === 'clear')) onChanged(action === 'clear')
    if (id !== current.current) return
    setPending(undefined)
    if (action === 'read') {
      setHasIndex(report.officialIndex === true)
      setIds(report.programs)
      if (report.options) {
        setOptions({ ...report.options, id: report.options.id || report.programs[0] || '' })
        setTrusted(report.options.mode !== 'github' && report.options.mode !== 'mirror')
      }
    }
    if (action !== 'read' || report.status !== 'ok') setResult({ action, report })
  }
  useEffect(() => {
    void perform('read')
    return () => { current.current++ }
  }, [service])
  return <div className="program-settings verification-settings" id="verification-settings">
    <div className="setting-row"><span>{t('ui.verify.issuer')}</span>
      <ChoiceMenu label={t('ui.verify.issuer')} disabled={busy} value={external ? 'external' : options.mode}
        items={[{ value: 'github', label: t('ui.verify.official') },
          ...(hasIndex ? [{ value: 'mirror', label: t('ui.verify.mirror') }] : []),
          ...(ids.length ? [{ value: 'external', label: t('ui.verify.external') }] : [])]}
        onChange={value => change({ ...defaults, seconds: options.seconds, id: ids[0] ?? '',
          mode: value === 'external' ? 'raw' : value === 'mirror' ? 'mirror' : 'github' })} />
    </div>
    {mirror && <TextField label={t('ui.verify.base')} autoComplete="off" spellCheck={false} maxLength={480}
      dir="ltr" disabled={busy} value={options.url} onChange={e => change({ url: e.target.value.trim() })} />}
    {mirror && <>
      <Toggle label={t('ui.verify.origin')} checked={options.later} disabled={busy} onChange={later => change({ later })} />
      {!options.later && <p className="program-advice">{t('ui.verify.pending')}</p>}
    </>}
    {external && <>
      <div className="setting-row"><span>{t('ui.verify.program')}</span>
        <ChoiceMenu label={t('ui.verify.program')} disabled={busy || !ids.length} value={options.id}
          items={ids.map(id => ({ value: id, label: id }))} onChange={id => change({ id })} />
      </div>
      <TextField label={t('ui.verify.catalog')} dir="ltr" autoComplete="off" spellCheck={false}
        maxLength={140} disabled={busy} value={options.catalog} onChange={e => change({ catalog: e.target.value.trim() })} />
      <TextField label={t('ui.verify.key')} dir="ltr" autoComplete="off" spellCheck={false}
        disabled={busy} value={options.key} onChange={e => change({ key: e.target.value.trim() })} />
      <div className="setting-row"><span>{t('ui.verify.server')}</span>
        <ChoiceMenu label={t('ui.verify.server')} value={options.mode} disabled={busy}
          items={[{ value: 'raw', label: 'GitHub Raw' }, { value: 'cdn', label: 'jsDelivr' },
            { value: 'custom', label: t('ui.verify.custom') }]}
          onChange={value => change({ mode: value as VerificationOptions['mode'] })} />
      </div>
      {options.mode === 'custom' && <TextField label={t('ui.verify.url')} autoComplete="off" spellCheck={false}
        dir="ltr" disabled={busy} value={options.url} onChange={e => change({ url: e.target.value.trim() })} />}
      {options.mode === 'cdn' && <p className="program-advice">{t('ui.verify.cdn')}</p>}
      <Toggle label={t('ui.verify.later')} checked={options.later} disabled={busy} onChange={later => change({ later })} />
      <Toggle label={t('ui.verify.trust')} checked={trusted} disabled={busy || !valid} onChange={setTrusted} />
    </>}
    <TextField inputMode="numeric" label={t('ui.verify.seconds')} disabled={busy} maxLength={2} value={options.seconds || ''}
      onChange={e => { if (/^\d{0,2}$/.test(e.target.value)) change({ seconds: Number(e.target.value) }) }} />
    <div className="program-settings-actions">
      <Button className="text-button" disabled={busy} onClick={() => change({ ...defaults, id: ids[0] ?? '' })}>{t('setup.action.reset')}</Button>
      <Button className="control-button" disabled={busy} onClick={() => void perform('clear')}>{t('ui.verify.clear')}</Button>
      <Button className="control-button" disabled={busy || !valid || (mirror && !options.later)} onClick={() => void perform('test')}>{t('ui.verify.test')}</Button>
      <Button className="control-button" disabled={busy || !valid || (external && !trusted)} onClick={() => void perform('save')}>{t('ui.verify.save')}</Button>
    </div>
    {(pending === 'test' || result) && <div role="status" className="program-advice">
      {!result ? t('ui.verify.wait') : result.report.status !== 'ok' ? t(`ui.verify.${result.report.status}`) :
        result.action === 'clear' ? t('ui.verify.cleared') : result.action === 'save' ? t('setup.action.saved') :
        t('ui.verify.ok', { ms: String(result.report.ms) })}
      {result?.report.status === 'ok' && result.report.issuedAt && <div>{t('ui.verify.issued',
        { time: new Date(result.report.issuedAt * 1000).toLocaleString() })}</div>}
    </div>}
  </div>
}
