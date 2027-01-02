import { useEffect, useRef, useState } from 'react'
import { Button, ChoiceMenu, TextField, Toggle } from '../../components/controls'
import type { MessageKey, translator } from '../../i18n'
import { chatRouteId, type FieldValue, type ListedProgram, type ProgramForm, type SetupService } from './contract'
import { nativeIssue } from './errors'
import { defaultUdpRoute, UdpRoute, UdpSwitches, validUdpRoute } from './UdpRoute'

type Values = ProgramForm['values']
type Props = { program: ListedProgram; service: SetupService; t: ReturnType<typeof translator>; onSaved: (revision: string) => void }

function visibleFields(form: ProgramForm, values: Values) {
  const shown = new Set<string>()
  return form.fields.filter(({ key, when }) => {
    if (when && (!shown.has(when.key) || values[when.key] !== when.equals)) return false
    shown.add(key)
    return true
  })
}

export function ProgramSettings({ program: { id, revision, status }, service, t, onSaved }: Props) {
  const [form, setForm] = useState<ProgramForm>()
  const [values, setValues] = useState<Values>({})
  const [restore, setRestore] = useState<Values>()
  const [busy, setBusy] = useState(false)
  const [message, setMessage] = useState<MessageKey>()
  const savedRevision = useRef('')
  useEffect(() => {
    if (!revision || !service.readProgramSettings) return
    if (savedRevision.current === revision) { savedRevision.current = ''; return }
    savedRevision.current = ''
    let closed = false
    setForm(undefined)
    setMessage(undefined)
    setRestore(undefined)
    void service.readProgramSettings(id, revision).then(result => {
      if (!closed && result) { setForm(result); setValues(result.values) }
    }, error => {
      if (!closed) setMessage(nativeIssue(error).nativeError === 1237 ? 'ui.programs.changed' : 'ui.settings.failed')
    })
    return () => { closed = true }
  }, [id, revision, service])
  const feedback = message && <p role="status" className="program-advice">{t(message)}</p>
  if (!form || !revision || !service.writeProgramSettings) return feedback ?? null
  const fields = visibleFields(form, values)
  const route = id === chatRouteId && fields.some(f => f.key === 'udpRoute' && f.type === 'text')
  const routeUdp = values.rtc === true || values.quic === true
  const grouped = route && ['rtc', 'quic'].every(key => fields.some(f => f.key === key && f.type === 'switch'))
  const invalidRoute = route && routeUdp && !validUdpRoute(String(values.udpRoute))
  const invalid = fields.find(f => f.type === 'number' && (!/^-?\d+$/.test(String(values[f.key])) ||
    Number(values[f.key]) < f.min! || Number(values[f.key]) > f.max!))
  const changed = fields.some(({ key, type }) => {
    const current = values[key], saved = form.values[key]
    if (type === 'number') return Number(current) !== saved
    return Array.isArray(current) && Array.isArray(saved)
      ? current.length !== saved.length || current.some(item => !saved.includes(item)) : current !== saved
  })
  const canRestart = !form.upgrade && status === 'adapted' && form.fields.some(f => f.apply === 'restart')
  const update = (key: string, value: FieldValue) => {
    setMessage(undefined)
    setValues(previous => {
      const updated = { ...previous, [key]: value }
      if (route && !updated.rtc && !updated.quic) updated.udpRoute = ''
      else if (route && !previous.rtc && !previous.quic) {
        updated.udpRoute = form.values.rtc || form.values.quic ? form.values.udpRoute! : defaultUdpRoute
      }
      return updated
    })
  }
  const pick = async (key: string) => {
    setBusy(true)
    try {
      const path = await service.chooseSettingFile?.()
      if (path) update(key, path)
    } catch (error) {
      if (nativeIssue(error).nativeError !== 1223) setMessage('ui.settings.failed')
    } finally { setBusy(false) }
  }
  const save = async (restart: boolean, previous?: Values) => {
    if (busy || (!previous && (invalid || invalidRoute))) return
    setBusy(true)
    setMessage(undefined)
    try {
      const data = previous ?? { ...values }
      if (!previous) for (const f of form.fields) {
        if (!fields.includes(f)) data[f.key] = form.values[f.key]!
        else if (f.type === 'number') data[f.key] = Number(values[f.key])
      }
      const result = await service.writeProgramSettings!(id, revision, form.manifest, data, restart)
      if (!result.revision || !result.state) throw new Error()
      savedRevision.current = result.upgraded ? '' : result.revision
      setRestore(!previous && changed && result.state === 'unconfirmed' ? form.values : undefined)
      setForm({ ...form, values: data })
      setValues(data)
      setMessage(`ui.settings.${result.state}`)
      onSaved(result.revision)
    } catch (error) {
      const code = nativeIssue(error).nativeError
      setMessage(code === 1237 ? 'ui.programs.changed' : code === 1306 ? 'ui.settings.launcher' : code === 10061 ? 'ui.chatroute.proxy'
        : code === 10045 ? 'ui.chatroute.udp' : code === 1062 ? 'ui.chatroute.driver' : 'ui.settings.failed')
    } finally { setBusy(false) }
  }
  const checker = id === 'io.github.ethengod.launcher-update'
  const checked = checker && form.checkedAt ? new Date((form.checkedAt - 11644473600) * 1000) : null
  return <div className="program-settings">
    {fields.map((f, index) => {
      if (grouped && f.key === 'quic') return null
      if (grouped && f.key === 'rtc') return <UdpSwitches key={f.key} rtc={values.rtc === true}
        quic={values.quic === true} disabled={busy} onChange={update} />
      if (route && f.key === 'udpRoute') return routeUdp && <UdpRoute key={f.key} value={String(values.udpRoute)}
        port={invalid ? 0 : Number(values.socksPort)} disabled={busy} service={service} t={t}
        onBusy={setBusy} onChange={policy => update(f.key, policy)} />
      const label = checker && f.key === 'channel' ? t('ui.update.reminders') : checker && f.key === 'hours' ? t('ui.update.interval')
        : id === chatRouteId && f.key === 'socksPort' ? t('ui.chatroute.port') : f.label
      const choices = checker ? f.choices?.map(c => {
        if (f.key === 'hours') {
          if (c.value === '0') return { ...c, label: t('ui.update.every') }
          if (c.value === '72' || c.value === '168') return { ...c, label: t('ui.update.days', { count: String(Number(c.value) / 24) }) }
          return { ...c, label: t('ui.update.hours', { count: c.value }) }
        }
        if (f.key !== 'channel') return c
        const label = c.value === 'important' ? t('ui.update.only') : c.value === 'preview' ? t('ui.update.preview')
          : c.value === 'stable' ? t('ui.update.stable') : c.label
        return { ...c, label }
      }) : f.choices
      const value = values[f.key]!
      const change = (v: FieldValue) => update(f.key, v)
      return <div key={f.key}>
        {f.group && fields[index - 1]?.group !== f.group && <strong>{f.group}</strong>}
        {f.type === 'switch' ? <Toggle label={label} checked={value === true} disabled={busy} onChange={change} />
          : f.type === 'select' ? <div className="setting-row choice-row"><span>{label}</span>
            <ChoiceMenu label={label} showHint={false} value={String(value)} items={choices!} disabled={busy} onChange={change} /></div>
          : f.type === 'multi' ? <div role="group" aria-label={label}>{label}
            {f.choices!.map(c => <Toggle key={c.value} label={c.label} disabled={busy}
              checked={Array.isArray(value) && value.includes(c.value)}
              onChange={on => change(f.choices!.filter(item => item === c ? on : Array.isArray(value) && value.includes(item.value)).map(item => item.value))} />)}</div>
          : <TextField label={label} disabled={busy} maxLength={f.type === 'file' ? 1024 : f.type === 'number' ? 11 : 512}
              value={String(value)} onChange={event => change(event.target.value)}
              error={invalid === f ? t('ui.settings.range', { min: String(f.min), max: String(f.max) }) : undefined}
              suffix={f.type === 'file' && service.chooseSettingFile && <Button className="control-button" disabled={busy}
                onClick={() => void pick(f.key)}>{t('setup.action.browse')}</Button>} />}
        {f.help && <p className="program-advice">{f.help}</p>}
      </div>
    })}
    {checked && Number.isFinite(checked.getTime()) &&
      <p className="program-advice">{t('ui.update.last', { time: checked.toLocaleString(document.documentElement.lang || undefined) })}</p>}
    {checker && !!form.failedChecks && <p className="program-advice">{t('ui.update.delayed')}</p>}
    {form.upgrade && <p className="program-advice">{t('ui.settings.upgrade')}</p>}
    {canRestart && id === chatRouteId && <p className="program-advice">{t('ui.settings.interrupt')}</p>}
    <div className="program-settings-actions">
      {restore && <Button className="control-button" disabled={busy} onClick={() => void save(false, restore)}>{t('ui.settings.restore')}</Button>}
      <Button className="control-button settings-save" disabled={busy || (!changed && !form.upgrade) || !!invalid || invalidRoute} onClick={() => void save(false)}>{t('setup.action.save')}</Button>
      {canRestart && <Button className="control-button" disabled={busy || !!invalid || invalidRoute}
        onClick={() => void save(true)}>{t('ui.settings.restart')}</Button>}
    </div>
    {feedback}
  </div>
}
