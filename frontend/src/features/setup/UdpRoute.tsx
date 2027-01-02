import { useEffect, useState } from 'react'
import { AlertCircle, CheckCircle2, CircleX, RefreshCw, Server } from 'lucide-react'
import { Button, ChoiceMenu, Hint, TextField, Toggle } from '../../components/controls'
import type { translator } from '../../i18n'
import type { SetupService, UdpNode, UdpReport } from './contract'

type Props = {
  value: string; port: number; disabled: boolean; service: SetupService; t: ReturnType<typeof translator>
  onChange: (value: string) => void; onBusy: (busy: boolean) => void
}
type Test = 'baseline' | 'backup'
type Report = Exclude<UdpReport, { error: string }>
type Action = 'loading' | Test

export const defaultUdpRoute = 'uot1'
export const validUdpRoute = (value: string) => !value || /^(?:uot[12]|(?:node|uot[12])-[a-f0-9]{64})$/.test(value)
const modes = ['uot1', 'uot2', 'node', 'native'] as const
const probes = [
  ['stun', 'STUN / UDP 3478'], ['binding443', 'STUN / UDP 443'],
  ['quic', 'ChatGPT / QUIC'], ['tls', 'ChatGPT / TLS'],
] as const
const name = (n: UdpNode) => n.name + ' (' + n.source + ' / ' + n.protocol.toUpperCase() + ')'

export function UdpSwitches({ rtc, quic, disabled, onChange }: {
  rtc: boolean; quic: boolean; disabled: boolean; onChange: (key: 'rtc' | 'quic', on: boolean) => void
}) {
  return <div className="udp-switches">
    <Toggle label="WebRTC" checked={rtc} disabled={disabled} onChange={on => onChange('rtc', on)} />
    <Toggle label="QUIC" checked={quic} disabled={disabled} onChange={on => onChange('quic', on)} />
  </div>
}

function Results({ baseline, backup, fallback, t }: {
  baseline?: Report; backup?: Report; fallback: boolean; t: Props['t']
}) {
  if (!baseline && !backup) return null
  const cell = (key: typeof probes[number][0], report?: Report) => {
    if (!report) return <td>—</td>
    const delay = report[key]
    const partial = key === 'quic' && report.quicReply
    const Icon = delay !== null ? CheckCircle2 : partial ? AlertCircle : CircleX
    return <td><span data-result={delay !== null ? 'ok' : partial ? 'partial' : 'failed'}>
      <Icon size={14} aria-hidden />
      {delay !== null ? delay + ' ms' : t(partial ? 'ui.udp.reply' : 'ui.udp.fail')}
    </span></td>
  }
  return <table className="udp-results">
    <thead><tr><th scope="col">{t(baseline?.sample || backup?.sample ? 'ui.udp.sample' : 'ui.udp.probe')}</th>
      <th scope="col">{t('ui.udp.baseline')}</th>{fallback && <th scope="col">{t('ui.udp.backup')}</th>}</tr></thead>
    <tbody>{probes.map(([key, title]) => <tr key={key}>
      <th scope="row">{title}</th>{cell(key, baseline)}{fallback && cell(key, backup)}
    </tr>)}</tbody>
  </table>
}

export function UdpRoute({ value, port, service, disabled, t, onChange, onBusy }: Props) {
  const [nodes, setNodes] = useState<UdpNode[]>()
  const [filter, setFilter] = useState('')
  const [pending, setPending] = useState<Action>()
  const [reports, setReports] = useState<Partial<Record<Test, Report>>>({})
  const [error, setError] = useState<string>()
  const mode = value ? value.slice(0, 4) : 'native'
  const id = value.slice(5)
  const fallback = mode !== 'native'
  const uot = mode.startsWith('uot')
  const locked = disabled || !!pending
  const canTest = !locked && service.testChatRouteUdp && Number.isInteger(port) && port >= 1 && port <= 65535
  const eligible = (n: UdpNode) => uot ? n.uot : n.udp
  const list = nodes?.filter(eligible) ?? []
  const selected = list.find(n => n.id === id)
  const search = filter.trim().toLowerCase()
  const shown = (search ? list.filter(n => name(n).toLowerCase().includes(search)) : list).slice(0, 100)
  const noMatch = !!search && !shown.length
  if (selected && !shown.includes(selected)) shown.unshift(selected)
  useEffect(() => { setReports({}); setError(undefined) }, [port])
  const change = (policy: string) => {
    setError(undefined)
    setReports(({ baseline }) => ({ baseline }))
    onChange(policy)
  }
  const run = async (action: Action) => {
    if (locked) return
    setPending(action)
    setError(undefined)
    onBusy(true)
    try {
      if (action === 'loading') {
        const entries = await service.chatRouteNodes!()
        setNodes(entries)
        setFilter('')
        if (id) {
          setReports(({ baseline }) => ({ baseline }))
          if (!entries.some(n => n.id === id && eligible(n))) {
            // A removed node must never silently switch to the current proxy.
            onChange(mode + '-')
            setError('missing')
          }
        }
      } else {
        setReports(current => ({ ...current, [action]: undefined }))
        const report = await service.testChatRouteUdp!(port, action === 'baseline' ? '' : value)
        if ('error' in report) setError(report.error)
        else setReports(current => ({ ...current, [action]: report }))
      }
    } catch {
      setError('core')
    } finally {
      setPending(undefined)
      onBusy(false)
    }
  }
  const follow = uot && !value.endsWith('-')
  const readLabel = t(nodes ? 'ui.udp.refresh' : 'ui.udp.read')
  return <div className="udp-route">
    <div className="setting-row choice-row">
      <span>{t('ui.udp.strategy')}</span>
      <ChoiceMenu label={t('ui.udp.strategy')} showHint={false} disabled={locked} value={mode}
        items={modes.map(key => ({ value: key, label: t(`ui.udp.${key}`) }))}
        onChange={next => {
          setFilter('')
          const keep = id && (!nodes || (next === 'node' ? selected?.udp : selected?.uot))
          change(next === 'native' ? '' : keep ? next + '-' + id : next === 'node' ? 'node-' : next)
        }} />
    </div>
    {fallback && <>
      <p className="program-advice">{t(uot ? 'ui.udp.hint' : 'ui.udp.nodehint')}</p>
      {list.length > 10 && <TextField label={t('ui.udp.search')} value={filter} maxLength={100}
        disabled={locked} onChange={e => setFilter(e.currentTarget.value)} />}
      <div className="udp-target">
        {nodes ? <ChoiceMenu label={t('ui.udp.target')} showHint={false} disabled={locked || (!list.length && !uot)}
          value={id || (follow ? '' : 'choose')}
          items={[
            ...(!id && !follow ? [{ value: 'choose', label: t('ui.udp.choose') }] : []),
            ...(uot ? [{ value: '', label: t('ui.udp.follow') }] : []),
            ...shown.map(n => ({ value: n.id, label: name(n) })),
          ]}
          onChange={next => { if (next !== 'choose') change(next ? mode + '-' + next : mode) }} />
          : <span><Server size={15} aria-hidden />{t(id ? 'ui.udp.saved' : follow ? 'ui.udp.follow' : 'ui.udp.choose')}</span>}
        <Hint label={readLabel}><Button className={nodes ? 'icon-button' : 'text-button'}
          aria-label={readLabel} disabled={locked || !service.chatRouteNodes} onClick={() => void run('loading')}>
          <RefreshCw size={15} aria-hidden />{!nodes && readLabel}
        </Button></Hint>
      </div>
      {nodes && (!list.length || noMatch) && <p className="program-advice">{t(noMatch ? 'ui.udp.nomatch' : 'ui.udp.empty')}</p>}
    </>}
    <div className="udp-actions">
      <Button className="control-button" disabled={!canTest}
        onClick={() => void run('baseline')}>{t('ui.udp.current')}</Button>
      {fallback && <Button className="control-button" disabled={!canTest || !validUdpRoute(value)}
        onClick={() => void run('backup')}>{t('ui.udp.test')}</Button>}
    </div>
    <p className="program-advice">{t('ui.udp.note')}</p>
    <div role="status" aria-live="polite">
      {pending && t(pending === 'loading' ? 'ui.udp.loading' : 'ui.udp.testing')}
      {error && <p className="field-error">{t(error === 'engine' ? 'ui.udp.engine' : error === 'missing' ? 'ui.udp.missing'
        : error === 'elevated' ? 'ui.udp.elevated' : 'ui.udp.error')}</p>}
      <Results {...reports} fallback={fallback} t={t} />
    </div>
  </div>
}
