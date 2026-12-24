import { useId } from 'react'
import { formatClock } from './formatTime'
import {
  Area,
  CartesianGrid,
  ComposedChart,
  Line,
  ResponsiveContainer,
  Tooltip,
  XAxis,
  YAxis
} from 'recharts'
import type { ReadingRow, ReadingsSummary } from './api'

const timeFormat = new Intl.DateTimeFormat('zh-CN', {
  hour: '2-digit',
  minute: '2-digit',
  second: '2-digit',
  hourCycle: 'h23'
})
const shortTimeFormat = new Intl.DateTimeFormat('zh-CN', {
  hour: '2-digit',
  minute: '2-digit',
  hourCycle: 'h23'
})
const dateFormat = new Intl.DateTimeFormat('zh-CN', { month: '2-digit', day: '2-digit' })

function TimeTick({
  x = 0,
  y = 0,
  payload,
  dark,
  showSeconds
}: {
  x?: number
  y?: number
  payload?: { value: number }
  dark: boolean
  showSeconds: boolean
}) {
  if (!payload) return null
  const time = (showSeconds ? timeFormat : shortTimeFormat).format(payload.value)
  const date = dateFormat.format(payload.value)
  const primary = dark ? '#b8bec9' : '#4a5360'
  const secondary = dark ? '#7e8694' : '#737c8a'
  return (
    <text x={x} y={y} textAnchor="middle" fontSize={11} fill={primary}>
      <tspan x={x} dy={12}>
        {time}
      </tspan>
      <tspan x={x} dy={14} fill={secondary}>
        {date}
      </tspan>
    </text>
  )
}

export default function SensorChart({
  summary,
  dark
}: {
  summary: ReadingsSummary
  dark: boolean
}) {
  const { start_ms: start, end_ms: end, series, stats } = summary
  const gradientId = useId()
  const duration = end - start
  const xTicks = Array.from({ length: 5 }, (_, i) => start + (i * duration) / 4)
  const low = Math.round((stats.temp_min ?? 0) * 10)
  const high = Math.round((stats.temp_max ?? 10) * 10)
  const center = Math.round((low + high) / 2)
  const step = Math.ceil((high - low + 6) / 4)
  const ticks = Array.from({ length: 5 }, (_, i) => (center + (i - 2) * step) / 10)
  const grid = dark ? 'rgb(255 255 255 / 9%)' : 'rgb(0 0 0 / 7%)'
  const data: ReadingRow[] = []
  // Do not draw a line across a missed 3 s report or a disconnected interval.
  for (const row of series) {
    const previous = data.at(-1)
    if (previous && row.received_at - previous.received_at > 4500) {
      data.push({
        ...previous,
        received_at: previous.received_at + 3000,
        temp_c: null,
        humidity_pct: null
      })
    }
    data.push(row)
  }
  return (
    <div className="chart-frame" role="group" aria-label={`温湿度趋势，共 ${series.length} 次上报`}>
      <ResponsiveContainer width="100%" height={270}>
        <ComposedChart
          data={data}
          margin={{ top: 12, left: 6, right: 0, bottom: 0 }}
          accessibilityLayer
        >
          <defs>
            <linearGradient id={gradientId} x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="var(--accent)" stopOpacity={dark ? 0.24 : 0.16} />
              <stop offset="100%" stopColor="var(--accent)" stopOpacity={0.01} />
            </linearGradient>
          </defs>
          <CartesianGrid vertical={false} stroke={grid} yAxisId="temp" />
          <XAxis
            dataKey="received_at"
            type="number"
            scale="time"
            domain={[start, end]}
            ticks={xTicks}
            padding={{ left: 20, right: 14 }}
            interval="preserveStartEnd"
            tickLine={false}
            axisLine={false}
            height={44}
            minTickGap={16}
            tick={<TimeTick dark={dark} showSeconds={duration <= 15 * 60000} />}
          />
          <YAxis
            yAxisId="temp"
            orientation="right"
            domain={[ticks[0], ticks[4]]}
            ticks={ticks}
            tickFormatter={(v) => Number(v).toFixed(1) + '°'}
            width={43}
            tickLine={false}
            axisLine={false}
            tick={{ fill: 'var(--accent)', fontSize: 11 }}
          />
          <YAxis
            yAxisId="hum"
            orientation="right"
            domain={[0, 100]}
            ticks={[0, 25, 50, 75, 100]}
            width={41}
            unit="%"
            tickLine={false}
            axisLine={false}
            tick={{ fill: 'var(--humidity)', fontSize: 11 }}
          />
          <Tooltip
            cursor={{ stroke: 'var(--border)' }}
            content={({ active, payload, label }) => {
              const row: ReadingRow | undefined = payload?.[0]?.payload
              if (!active || !row) return null
              return (
                <div className="chart-tooltip tabular-nums">
                  <div className="chart-tooltip-time">
                    {dateFormat.format(Number(label))} {formatClock(row.received_at)}
                  </div>
                  <div className="chart-tooltip-row">
                    <strong>
                      {row.temp_c == null ? '温度缺测' : row.temp_c.toFixed(1) + ' °C'}
                    </strong>
                    <strong>
                      {row.humidity_pct == null ? '湿度缺测' : row.humidity_pct + ' %RH'}
                    </strong>
                  </div>
                </div>
              )
            }}
          />
          <Area
            yAxisId="temp"
            dataKey="temp_c"
            type="linear"
            baseValue={ticks[0]}
            stroke="none"
            fill={`url(#${gradientId})`}
            isAnimationActive={false}
            connectNulls={false}
            tooltipType="none"
          />
          {(['temp', 'hum'] as const).map((key) => {
            const temp = key === 'temp'
            const color = temp ? 'var(--accent)' : 'var(--humidity)'
            return (
              <Line
                key={key}
                yAxisId={key}
                type="linear"
                dataKey={temp ? 'temp_c' : 'humidity_pct'}
                name={temp ? '温度' : '湿度'}
                stroke={color}
                strokeWidth={2.25}
                isAnimationActive={false}
                connectNulls={false}
                dot={series.length <= 90 ? { r: 2, strokeWidth: 0, fill: color } : false}
                activeDot={{ r: 4.5, fill: color, stroke: 'var(--surface)', strokeWidth: 2 }}
              />
            )
          })}
        </ComposedChart>
      </ResponsiveContainer>
    </div>
  )
}
