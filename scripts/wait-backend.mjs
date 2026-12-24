// Only the combined dev command waits. Standalone web development needs no BLE gateway.
import { setTimeout as delay } from 'node:timers/promises'

const deadline = Date.now() + 30000
while (true) {
  try {
    const response = await fetch('http://127.0.0.1:8000/api/meta', {
      signal: AbortSignal.timeout(1000)
    })
    if (response.ok && (await response.json()).service_uuid) break
  } catch {
    // Python may still be loading the Bluetooth and API dependencies.
  }
  if (Date.now() >= deadline) throw new Error('等待本地网关启动超时，请检查后端日志和 8000 端口')
  await delay(200)
}
