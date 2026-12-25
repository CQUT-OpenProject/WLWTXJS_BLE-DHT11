import { BulbFilled, BulbOutlined, ReloadOutlined } from '@ant-design/icons'
import {
  Alert,
  Badge,
  Button,
  Card,
  Col,
  ConfigProvider,
  Empty,
  Layout,
  Row,
  Select,
  Segmented,
  Spin,
  Timeline,
  theme
} from 'antd'
import zhCN from 'antd/locale/zh_CN'
import { lazy, Suspense, useCallback, useEffect, useRef, useState } from 'react'
import { createRoot } from 'react-dom/client'
import { api, type ControlLog, type DeviceInfo, type ReadingsSummary } from './api'
import { formatClock } from './formatTime'
import { MetricCards } from './MetricCards'
import './style.css'

const SensorChart = lazy(() => import('./SensorChart'))
const { Header, Content } = Layout
const fontFamily = 'system-ui, "Microsoft YaHei", sans-serif'

function BrandMark() {
  return (
    <span className="brand-mark" aria-hidden="true">
      <svg viewBox="0 0 20 20" width="16" height="16" fill="none">
        <path
          d="M10 2.5a2 2 0 0 0-2 2v7.05a3.5 3.5 0 1 0 4 0V4.5a2 2 0 0 0-2-2Z"
          stroke="currentColor"
          strokeWidth="1.7"
          strokeLinecap="round"
          strokeLinejoin="round"
        />
        <circle cx="10" cy="14.2" r="1.6" fill="currentColor" />
        <path d="M10 8.2v4.6" stroke="currentColor" strokeWidth="1.7" strokeLinecap="round" />
      </svg>
    </span>
  )
}

type FeedbackTone = 'neutral' | 'info' | 'success' | 'warning' | 'error'

interface ControlFeedback {
  text: string
  tone: FeedbackTone
}

const STATUS_META: Record<string, { label: string; tone: FeedbackTone }> = {
  pending: { label: '等待设备确认', tone: 'info' },
  retry_1: { label: '正在重试', tone: 'warning' },
  retry_2: { label: '正在重试', tone: 'warning' },
  success: { label: '已完成', tone: 'success' },
  unsupported: { label: '设备暂不支持', tone: 'warning' },
  failed: { label: '控制失败', tone: 'error' },
  timeout: { label: '未收到设备确认', tone: 'warning' }
}

function usePrefersDark() {
  const [dark, setDark] = useState(() => window.matchMedia('(prefers-color-scheme: dark)').matches)

  useEffect(() => {
    const query = window.matchMedia('(prefers-color-scheme: dark)')
    const onChange = (event: MediaQueryListEvent) => setDark(event.matches)
    query.addEventListener('change', onChange)
    return () => query.removeEventListener('change', onChange)
  }, [])

  return dark
}

function ConnectionStatus({
  device,
  lastReceivedAt,
  loading
}: {
  device: DeviceInfo | undefined
  lastReceivedAt: number | null | undefined
  loading: boolean
}) {
  const [now, setNow] = useState(() => Date.now())

  useEffect(() => {
    const timer = window.setInterval(() => setNow(Date.now()), 1000)
    return () => window.clearInterval(timer)
  }, [])

  const ageSec =
    lastReceivedAt != null ? Math.max(0, Math.floor((now - lastReceivedAt) / 1000)) : null
  const badgeStatus = loading && !device ? 'processing' : device?.online ? 'success' : 'error'
  const label = loading && !device ? '正在连接' : device?.online ? '已连接' : '设备离线'
  const ageLabel =
    ageSec == null
      ? null
      : ageSec <= 5
        ? '刚刚更新'
        : ageSec < 60
          ? `${ageSec} 秒前更新`
          : ageSec < 3600
            ? `${Math.floor(ageSec / 60)} 分钟前更新`
            : ageSec < 86400
              ? `${Math.floor(ageSec / 3600)} 小时前更新`
              : `${Math.floor(ageSec / 86400)} 天前更新`

  return (
    <div className="sync-pill">
      <Badge status={badgeStatus} />
      <span className="sync-label" aria-live="polite">
        {label}
      </span>
      {ageLabel && <span className="sync-age">{ageLabel}</span>}
    </div>
  )
}

function controlActionLabel(cmd: number) {
  if (cmd === 1) return '打开灯光'
  if (cmd === 2) return '关闭灯光'
  return '控制灯光'
}

function feedbackFromStatus(status: string): ControlFeedback {
  const meta = STATUS_META[status] ?? { label: '操作状态已更新', tone: 'neutral' as const }
  if (status === 'success') return { text: '灯光状态已更新', tone: 'success' }
  if (status === 'pending') return { text: '命令已发送，等待设备确认', tone: 'info' }
  if (status === 'timeout') return { text: '操作未确认，请留意下一次灯光状态上报', tone: 'warning' }
  if (status === 'failed') return { text: '控制失败，请重试', tone: 'error' }
  return { text: meta.label, tone: meta.tone }
}

function App() {
  const dark = usePrefersDark()
  const [devices, setDevices] = useState<DeviceInfo[]>([])
  const [nodeId, setNodeId] = useState<number>(1)
  const [minutes, setMinutes] = useState<number>(10)
  const [summary, setSummary] = useState<ReadingsSummary | null>(null)
  const [controls, setControls] = useState<ControlLog[]>([])
  const [errorMsg, setErrorMsg] = useState<string>('')
  const [loading, setLoading] = useState<boolean>(true)
  const [refreshing, setRefreshing] = useState<boolean>(false)
  const [ctrlAction, setCtrlAction] = useState<'open' | 'close' | null>(null)
  const [ctrlFeedback, setCtrlFeedback] = useState<ControlFeedback | null>(null)

  const requestId = useRef(0)
  const refreshDashboard = useCallback(async (targetNode: number, targetMinutes: number) => {
    // 定时上报、切换节点和手动刷新可能交叠，只采用最近一次请求的结果。
    const id = ++requestId.current
    try {
      const [deviceResponse, readingResponse, controlResponse] = await Promise.all([
        api.devices(),
        api.readings(targetNode, targetMinutes),
        api.controls(targetNode)
      ])
      if (id !== requestId.current) return
      setDevices(deviceResponse.items)
      setSummary(readingResponse)
      setControls(controlResponse.items)
      setErrorMsg('')
    } catch (err) {
      if (id !== requestId.current) return
      setErrorMsg(err instanceof Error ? err.message : '无法连接本地服务')
    } finally {
      if (id === requestId.current) setLoading(false)
    }
  }, [])

  useEffect(() => {
    setCtrlFeedback(null)
    setControls([])
    setSummary(null)
  }, [nodeId])

  useEffect(() => {
    setLoading(true)
    void refreshDashboard(nodeId, minutes)
  }, [refreshDashboard, minutes, nodeId])

  useEffect(() => {
    let socket: WebSocket | null = null
    let retryTimer: number | undefined
    let stopped = false

    const connect = () => {
      const protocol = window.location.protocol === 'https:' ? 'wss:' : 'ws:'
      socket = new WebSocket(`${protocol}//${window.location.host}/ws`)

      socket.onmessage = (event) => {
        if (stopped) return
        try {
          const message = JSON.parse(event.data) as {
            event: string
            data: Record<string, unknown>
          }

          if (message.event === 'reading' && message.data.node_id === nodeId) {
            // 网关发出通知后，从 HTTP 接口读取完整统计和曲线。
            void refreshDashboard(nodeId, minutes)
            return
          }
          if (message.event === 'control_state' && message.data.node_id === nodeId) {
            const status = String(message.data.status ?? '')
            setCtrlFeedback(feedbackFromStatus(status))
            void Promise.all([api.devices(), api.controls(nodeId)])
              .then(([nextDevices, nextControls]) => {
                if (stopped) return
                setDevices(nextDevices.items)
                setControls(nextControls.items)
              })
              .catch(() => {
                // 补刷列表失败时，仍保留已收到的控制反馈。
              })
            return
          }
          if (message.event === 'device_status') {
            void api
              .devices()
              .then((nextDevices) => {
                if (!stopped) setDevices(nextDevices.items)
              })
              .catch(() => {})
          }
        } catch {
          // 跳过格式错误的事件，继续接收后续消息。
        }
      }

      socket.onclose = () => {
        if (!stopped) retryTimer = window.setTimeout(connect, 2000)
      }
    }

    connect()
    return () => {
      // 切换节点或时间窗口时清理旧连接，并忽略旧连接的异步结果。
      stopped = true
      if (retryTimer != null) window.clearTimeout(retryTimer)
      socket?.close()
    }
  }, [refreshDashboard, minutes, nodeId])

  const activeDevice = devices.find((device) => device.node_id === nodeId)
  const ledValue = activeDevice?.last_led ?? summary?.latest?.led_state ?? null

  async function handleRefresh() {
    setRefreshing(true)
    try {
      await refreshDashboard(nodeId, minutes)
    } finally {
      setRefreshing(false)
    }
  }

  async function handleControl(cmd: 1 | 2) {
    const action = cmd === 1 ? '打开' : '关闭'
    setCtrlAction(cmd === 1 ? 'open' : 'close')
    setCtrlFeedback({ text: `正在${action}灯光…`, tone: 'info' })
    try {
      // HTTP 接口在网关收到执行 ACK 或确认等待结束后返回。
      const row = await api.sendControl(nodeId, cmd)
      if (row.status === 'success') {
        setCtrlFeedback({ text: `灯光已${action}`, tone: 'success' })
      } else {
        setCtrlFeedback(feedbackFromStatus(row.status))
      }
      await refreshDashboard(nodeId, minutes)
    } catch {
      setCtrlFeedback({ text: '操作失败，请稍后重试', tone: 'error' })
    } finally {
      setCtrlAction(null)
    }
  }

  const lightOn = ledValue === 1
  const lightOff = ledValue === 0
  const lightLabel = lightOn ? '灯光已点亮' : lightOff ? '灯光已熄灭' : '状态未知'
  const controlDisabled = !activeDevice?.online || ctrlAction != null
  const openDisabled = controlDisabled || lightOn
  const closeDisabled = controlDisabled || lightOff
  const initialFeedback = !activeDevice?.online
    ? { text: '设备离线，暂时无法控制', tone: 'neutral' as const }
    : null
  const visibleFeedback = initialFeedback ?? ctrlFeedback
  const stats = summary?.stats

  return (
    <ConfigProvider
      locale={zhCN}
      theme={{
        algorithm: dark ? theme.darkAlgorithm : theme.defaultAlgorithm,
        token: {
          colorPrimary: dark ? '#5a9aff' : '#165dc8',
          colorSuccess: dark ? '#55c98c' : '#1f8a3b',
          colorWarning: dark ? '#f5b14c' : '#c46b00',
          colorError: dark ? '#fb746c' : '#d93025',
          borderRadius: 12,
          colorBgLayout: dark ? '#000000' : '#f1f4f8',
          colorBgContainer: dark ? '#1c1c1e' : '#ffffff',
          colorBgElevated: dark ? '#2c2c2e' : '#ffffff',
          fontFamily
        },
        components: {
          Layout: {
            bodyBg: dark ? '#000000' : '#f1f4f8',
            headerBg: 'transparent'
          },
          Segmented: {
            trackBg: dark ? '#2c2c2e' : '#e9e9ef',
            itemSelectedBg: dark ? '#3a3a3c' : '#ffffff'
          }
        }
      }}
    >
      <Layout className="app-shell">
        <Header className="topbar">
          <div className="topbar-inner">
            <div className="topbar-leading">
              <div className="topbar-brand-group">
                <BrandMark />
                <span className="topbar-brand">BLE 温湿度监测</span>
              </div>
              {devices.length > 1 && (
                <Select
                  aria-label="选择设备"
                  value={nodeId}
                  disabled={ctrlAction != null}
                  onChange={setNodeId}
                  options={devices.map((d) => ({ value: d.node_id, label: `节点 #${d.node_id}` }))}
                />
              )}
            </div>
            <div className="topbar-trailing">
              <ConnectionStatus
                device={activeDevice}
                lastReceivedAt={summary?.latest?.received_at}
                loading={loading}
              />
              <Button
                type="primary"
                className="topbar-refresh"
                icon={<ReloadOutlined />}
                loading={refreshing}
                onClick={() => void handleRefresh()}
              >
                刷新
              </Button>
            </div>
          </div>
        </Header>
        <Content className="page-content">
          <main className="content-wrap" aria-label="温湿度监测与远程控制">
            {errorMsg && (
              <Alert
                className="notice"
                type="warning"
                showIcon
                title="暂时无法更新设备数据"
                description={errorMsg}
                action={
                  <Button size="small" onClick={() => void handleRefresh()} loading={refreshing}>
                    重试
                  </Button>
                }
              />
            )}

            <MetricCards device={activeDevice} summary={summary} minutes={minutes} />
            <section className="control-strip" aria-label="灯光控制">
              <div className="control-strip-main">
                <div className="control-strip-status">
                  <strong>灯光控制</strong>
                  <span className={`zone-chip tone-${lightOn ? 'info' : 'neutral'}`}>
                    {lightOn ? <BulbFilled /> : <BulbOutlined />} {lightLabel}
                  </span>
                </div>
                <div className="control-strip-actions">
                  <Button
                    type={!lightOn ? 'primary' : 'default'}
                    icon={<BulbFilled />}
                    loading={ctrlAction === 'open'}
                    disabled={openDisabled}
                    onClick={() => void handleControl(1)}
                  >
                    打开灯光
                  </Button>
                  <Button
                    type={lightOn ? 'primary' : 'default'}
                    icon={<BulbOutlined />}
                    loading={ctrlAction === 'close'}
                    disabled={closeDisabled}
                    onClick={() => void handleControl(2)}
                  >
                    关闭灯光
                  </Button>
                </div>
              </div>
              {visibleFeedback && (
                <div className={`control-strip-footer tone-${visibleFeedback.tone}`} role="status">
                  {visibleFeedback.text}
                </div>
              )}
            </section>
            <Row gutter={[16, 16]} className="data-grid">
              <Col xs={24} xl={16}>
                <Card
                  className="panel-card chart-card"
                  variant="borderless"
                  title={
                    <div className="panel-title">
                      <strong>温湿度趋势</strong>
                      <span>
                        {summary
                          ? formatClock(summary.start_ms) + ' – ' + formatClock(summary.end_ms)
                          : '等待采样'}
                      </span>
                    </div>
                  }
                  extra={
                    <Segmented
                      className="duration-segmented"
                      disabled={ctrlAction != null}
                      aria-label="统计时间范围"
                      value={minutes}
                      onChange={setMinutes}
                      options={[3, 10, 30, 60].map((value) => ({ value, label: value + ' 分钟' }))}
                    />
                  }
                >
                  {loading ? (
                    <div className="chart-empty">
                      <Spin />
                    </div>
                  ) : !summary || summary.series.length === 0 ? (
                    <div className="chart-empty">
                      <Empty image={Empty.PRESENTED_IMAGE_SIMPLE} description="暂无温湿度数据" />
                    </div>
                  ) : (
                    <>
                      {stats && (
                        <>
                          <div className="sample-quality-pills">
                            <span className="quality-pill">共 {stats.total} 次上报</span>
                            <span className={`quality-pill ${stats.failed ? 'is-warning' : ''}`}>
                              读取失败 {stats.failed}
                            </span>
                            <span
                              className={`quality-pill ${stats.out_of_range ? 'is-danger' : ''}`}
                            >
                              数据越界 {stats.out_of_range}
                            </span>
                          </div>
                          <div className="temp-summary">
                            {(
                              [
                                ['最低温度', stats.temp_min],
                                ['平均温度', stats.temp_mean],
                                ['最高温度', stats.temp_max],
                                ['平均湿度', stats.hum_mean]
                              ] as const
                            ).map(([label, value]) => (
                              <div key={label}>
                                {label}
                                <strong>
                                  {value == null
                                    ? '—'
                                    : value.toFixed(1) + (label === '平均湿度' ? '%' : '°C')}
                                </strong>
                              </div>
                            ))}
                          </div>
                        </>
                      )}
                      <Suspense
                        fallback={
                          <div className="chart-empty">
                            <Spin />
                          </div>
                        }
                      >
                        <SensorChart summary={summary} dark={dark} />
                      </Suspense>
                      <div className="chart-legend">
                        <span className="legend-item">
                          <i className="legend-dot" />
                          温度 (°C)
                        </span>
                        <span className="legend-item">
                          <i className="legend-dot hum" />
                          相对湿度 (%RH)
                        </span>
                      </div>
                    </>
                  )}
                </Card>
              </Col>

              <Col xs={24} xl={8}>
                <Card
                  className="panel-card event-card"
                  variant="borderless"
                  title={
                    <div className="panel-title">
                      <strong>操作记录</strong>
                      <span>最近 5 次灯光控制</span>
                    </div>
                  }
                >
                  {controls.length === 0 ? (
                    <Empty image={Empty.PRESENTED_IMAGE_SIMPLE} description="暂无操作记录" />
                  ) : (
                    <Timeline
                      className="event-timeline"
                      items={controls.slice(0, 5).map((item) => {
                        const status = STATUS_META[item.status] ?? {
                          label: '状态未知',
                          tone: 'neutral'
                        }
                        const tone = status.tone === 'error' ? 'danger' : status.tone
                        return {
                          key: item.id,
                          color: 'var(--' + tone + ')',
                          content: (
                            <div className="event-entry">
                              <div className="event-entry-top">
                                <span className="event-entry-title">
                                  {item.cmd === 1 ? <BulbFilled /> : <BulbOutlined />}
                                  <strong>{controlActionLabel(item.cmd)}</strong>
                                </span>
                                <span className={`event-value-pill tone-${tone}`}>
                                  {status.label}
                                </span>
                              </div>
                              <div className="event-entry-meta tabular-nums">
                                <time dateTime={new Date(item.created_at).toISOString()}>
                                  {new Date(item.created_at).toLocaleDateString('zh-CN', {
                                    month: '2-digit',
                                    day: '2-digit'
                                  })}{' '}
                                  {formatClock(item.created_at)}
                                </time>
                                <span>序号 {item.seq}</span>
                                {item.attempts > 1 && <span>重试 {item.attempts - 1} 次</span>}
                              </div>
                            </div>
                          )
                        }
                      })}
                    />
                  )}
                </Card>
              </Col>
            </Row>
          </main>
        </Content>
      </Layout>
    </ConfigProvider>
  )
}

createRoot(document.getElementById('root')!).render(<App />)
