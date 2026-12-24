export interface DeviceInfo {
  node_id: number
  name: string
  online: boolean
  last_led: number | null
}

export interface ReadingRow {
  seq: number
  received_at: number
  temp_c: number | null
  humidity_pct: number | null
  door_state: 'closed' | 'open' | 'error' | null
  led_state: number | null
}

export interface ReadingsSummary {
  node_id: number
  latest: ReadingRow | null
  last_valid_temp: { received_at: number; temp_c: number } | null
  last_valid_hum: { received_at: number; humidity_pct: number } | null
  start_ms: number
  end_ms: number
  stats: {
    total: number
    failed: number
    out_of_range: number
    temp_min: number | null
    temp_max: number | null
    temp_mean: number | null
    hum_mean: number | null
  }
  series: ReadingRow[]
}

export interface ControlLog {
  id: number
  seq: number
  attempts: number
  cmd: number
  status: 'pending' | 'success' | 'unsupported' | 'failed' | 'timeout' | string
  created_at: number
}

async function fetchJson<T>(url: string, init?: RequestInit): Promise<T> {
  const res = await fetch(url, { cache: 'no-store', ...init })
  if (!res.ok) {
    const body = await res.json().catch(() => null)
    const msg = body?.detail || body?.message || `请求失败 (${res.status})`
    throw new Error(String(msg))
  }
  return res.json() as Promise<T>
}

export const api = {
  devices: () => fetchJson<{ items: DeviceInfo[] }>('/api/devices'),
  readings: (nodeId: number, minutes: number) =>
    fetchJson<ReadingsSummary>(`/api/readings?node_id=${nodeId}&minutes=${minutes}&limit=1`),
  controls: (nodeId: number) =>
    fetchJson<{ items: ControlLog[] }>(`/api/controls?node_id=${nodeId}&limit=5`),
  sendControl: (nodeId: number, cmd: number) =>
    fetchJson<ControlLog>(`/api/devices/${nodeId}/control`, {
      method: 'POST',
      headers: { 'content-type': 'application/json' },
      body: JSON.stringify({ cmd })
    })
}
