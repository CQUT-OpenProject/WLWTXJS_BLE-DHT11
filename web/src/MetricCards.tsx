import {
  BulbFilled,
  BulbOutlined,
  ExclamationCircleOutlined,
  InfoCircleOutlined,
  LockOutlined,
  UnlockOutlined
} from '@ant-design/icons'
import { Popover } from 'antd'
import type { DeviceInfo, ReadingsSummary } from './api'
import { formatClock } from './formatTime'

export function MetricCards({
  device,
  summary,
  minutes
}: {
  device: DeviceInfo | undefined
  summary: ReadingsSummary | null
  minutes: number
}) {
  const latest = summary?.latest ?? null
  const tempValid = latest?.temp_c != null
  const humValid = latest?.humidity_pct != null
  const displayedTemp = tempValid ? latest.temp_c : (summary?.last_valid_temp?.temp_c ?? null)
  const displayedHum = humValid
    ? latest.humidity_pct
    : (summary?.last_valid_hum?.humidity_pct ?? null)

  const doorMeta =
    latest?.door_state === 'open'
      ? { label: '已打开', tone: 'warning', icon: <UnlockOutlined /> }
      : latest?.door_state === 'closed'
        ? { label: '已关闭', tone: 'neutral', icon: <LockOutlined /> }
        : latest?.door_state === 'error'
          ? { label: '传感器异常', tone: 'danger', icon: <ExclamationCircleOutlined /> }
          : { label: '暂无数据', tone: 'neutral', icon: <LockOutlined /> }

  const ledValue = device?.last_led ?? latest?.led_state ?? null
  const ledMeta =
    ledValue === 1
      ? { label: '已点亮', tone: 'info', icon: <BulbFilled /> }
      : ledValue === 0
        ? { label: '已熄灭', tone: 'neutral', icon: <BulbOutlined /> }
        : { label: '状态未知', tone: 'neutral', icon: <BulbOutlined /> }

  const tempFoot = tempValid
    ? `${formatClock(latest.received_at)} 更新`
    : latest
      ? summary?.last_valid_temp
        ? `读取失败，上次 ${formatClock(summary.last_valid_temp.received_at)}`
        : '读取失败'
      : '等待数据'

  const humFoot = humValid
    ? `${formatClock(latest.received_at)} 更新`
    : latest
      ? summary?.last_valid_hum
        ? `读取失败，上次 ${formatClock(summary.last_valid_hum.received_at)}`
        : '读取失败'
      : '等待数据'

  const min = summary?.stats.temp_min
  const max = summary?.stats.temp_max
  const range = min != null && max != null
  const position =
    range && displayedTemp != null && min !== max ? (100 * (displayedTemp - min)) / (max - min) : 50
  return (
    <section className="telemetry-surface" aria-label="设备监测指标">
      <div className="telemetry-pane-temp">
        <div className="hero-temp-header">
          <span className="metric-label">{tempValid ? '最近温度' : '上次有效温度'}</span>
          {!tempValid && (
            <span className={`zone-chip tone-${latest ? 'warning' : 'neutral'}`}>
              {latest ? '读取失败' : '等待采样'}
            </span>
          )}
        </div>
        <div className={`hero-temp-reading tabular-nums ${tempValid ? '' : 'is-stale'}`}>
          {displayedTemp != null ? (
            <>
              <span className="hero-temp-value">{displayedTemp.toFixed(1)}</span>
              <span className="hero-temp-unit">°C</span>
            </>
          ) : (
            <span className="hero-temp-empty">暂无</span>
          )}
        </div>
        <div className="temp-gauge">
          <div className="temp-gauge-track" aria-hidden="true">
            {range && <span className="temp-gauge-thumb" style={{ left: position + '%' }} />}
          </div>
          <div className="gauge-caption tabular-nums">
            {range ? (
              <>
                <span>{min.toFixed(1)}°C</span>
                <span>近 {minutes} 分钟实测范围</span>
                <span>{max.toFixed(1)}°C</span>
              </>
            ) : (
              <span>近 {minutes} 分钟暂无有效温度</span>
            )}
          </div>
        </div>
        <div className="metric-foot">{tempFoot}</div>
      </div>
      <div className="telemetry-pane-matrix">
        <div className="telemetry-matrix-top">
          <div className="telemetry-cell telemetry-cell-hum">
            <div className="metric-heading">
              <span>相对湿度</span>
              <span className="metric-icon success" aria-hidden="true">
                %
              </span>
            </div>
            <div className="metric-status tabular-nums">
              {displayedHum != null ? displayedHum + ' %RH' : '暂无'}
            </div>
            <div className="metric-foot">{humFoot}</div>
          </div>
          <div
            className={`telemetry-cell ${latest?.door_state === 'open' ? 'is-tint-warm' : latest?.door_state === 'error' ? 'is-tint-danger' : ''}`}
          >
            <div className="metric-heading">
              <span>门磁状态</span>
              <span className={`metric-icon ${doorMeta.tone}`} aria-hidden="true">
                {doorMeta.icon}
              </span>
            </div>
            <div className="metric-status">{doorMeta.label}</div>
            <div className="metric-foot">
              {latest ? formatClock(latest.received_at) + ' 采样' : '等待数据'}
            </div>
          </div>
        </div>
        <div className="telemetry-cell-light">
          <div className="light-card-inner">
            <div className="light-card-main">
              <span className={`metric-icon ${ledMeta.tone}`} aria-hidden="true">
                {ledMeta.icon}
              </span>
              <div>
                <div className="light-card-title-row">
                  <span className="metric-label">灯光状态</span>
                  <span className="light-status-text">{ledMeta.label}</span>
                </div>
                <div className="light-foot-text">
                  {!device?.online
                    ? '设备离线，显示末次状态'
                    : ledValue == null
                      ? '等待上报'
                      : '板载蓝色 LED'}
                </div>
              </div>
            </div>
            {device && (
              <Popover
                title="设备详情"
                trigger="click"
                content={
                  <div className="session-popover">
                    <div>
                      <span>设备名称</span>
                      <code>{device.name}</code>
                    </div>
                    <div>
                      <span>节点编号</span>
                      <code>#{device.node_id}</code>
                    </div>
                    <div>
                      <span>通信方式</span>
                      <code>BLE GATT</code>
                    </div>
                    <div>
                      <span>最近上报序号</span>
                      <code>{latest?.seq ?? '—'}</code>
                    </div>
                  </div>
                }
              >
                <button className="session-info-btn" type="button">
                  <InfoCircleOutlined />
                  设备详情
                </button>
              </Popover>
            )}
          </div>
        </div>
      </div>
    </section>
  )
}
