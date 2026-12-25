#include "board_io.h"

#include "driver/gpio.h"
#include "driver/pinctrl.h"
#include "platform_core.h"
#include "soc_osal.h"
#include "systick.h"

#if defined(__has_include) && __has_include("board.local.h")
#include "board.local.h"
#endif

/* 与 CZXT_Coldchain-Tracker 默认接线一致；板载蓝灯由 SDK CONFIG_BLINKY_PIN=2 确认。 */
#ifndef DHT11_PIN
#define DHT11_PIN GPIO_12
#endif
#ifndef OPTO_PIN
#define OPTO_PIN GPIO_11
#endif
#ifndef LED_PIN
#define LED_PIN GPIO_02
#endif
#ifndef LED_ACTIVE_LEVEL
#define LED_ACTIVE_LEVEL 1
#endif

#define DHT11_START_US         18000u
#define DHT11_EDGE_TIMEOUT_US  120u
#define DHT11_BIT_THRESHOLD_US 45u

static bool g_led_on = false;

static bool input_pin(pin_t pin, pin_pull_t pull)
{
    return uapi_pin_set_mode(pin, PIN_MODE_0) == ERRCODE_SUCC &&
           uapi_pin_set_pull(pin, pull) == ERRCODE_SUCC &&
           uapi_gpio_set_dir(pin, GPIO_DIRECTION_INPUT) == ERRCODE_SUCC;
}

static gpio_level_t led_level_for(bool on)
{
    bool active_high = (LED_ACTIVE_LEVEL != 0);
    return (on == active_high) ? GPIO_LEVEL_HIGH : GPIO_LEVEL_LOW;
}

bool board_io_init(void)
{
    uapi_pin_init();
    uapi_gpio_init();
    if (!input_pin(DHT11_PIN, PIN_PULL_TYPE_UP) ||
        !input_pin(OPTO_PIN, PIN_PULL_TYPE_DISABLE)) {
        return false;
    }
    if (uapi_pin_set_mode(LED_PIN, PIN_MODE_0) != ERRCODE_SUCC ||
        uapi_gpio_set_dir(LED_PIN, GPIO_DIRECTION_OUTPUT) != ERRCODE_SUCC) {
        return false;
    }
    return board_led_set(false);
}

static bool wait_level(pin_t pin, gpio_level_t expected)
{
    /* 掉线或信号卡住时及时退出，避免长时间关中断。 */
    uint64_t deadline = uapi_systick_get_us() + DHT11_EDGE_TIMEOUT_US;
    while (uapi_gpio_get_val(pin) != expected) {
        if (uapi_systick_get_us() >= deadline) {
            return false;
        }
    }
    return true;
}

/* 复用自 CZXT_Coldchain-Tracker/firmware/src/board/board_inputs.c */
bool board_read_dht11(uint8_t frame[5])
{
    for (unsigned i = 0; i < 5u; ++i) {
        frame[i] = 0u;
    }
    if (uapi_gpio_set_dir(DHT11_PIN, GPIO_DIRECTION_OUTPUT) != ERRCODE_SUCC ||
        uapi_gpio_set_val(DHT11_PIN, GPIO_LEVEL_LOW) != ERRCODE_SUCC) {
        return false;
    }
    /* 18 ms 起始拉低位于关中断之外，避免长时间阻塞 BLE 协议栈。 */
    uapi_systick_delay_us(DHT11_START_US);
    if (uapi_gpio_set_dir(DHT11_PIN, GPIO_DIRECTION_INPUT) != ERRCODE_SUCC) {
        return false;
    }

    /* 只在读取应答和数据脉冲时关中断，避免测量高电平脉宽时被打断。 */
    unsigned key = osal_irq_lock();
    bool success = false;
    if (!wait_level(DHT11_PIN, GPIO_LEVEL_LOW) ||
        !wait_level(DHT11_PIN, GPIO_LEVEL_HIGH) ||
        !wait_level(DHT11_PIN, GPIO_LEVEL_LOW)) {
        goto done;
    }
    /* 传感器发 5 字节，高位先到。同一个阈值区分短脉冲 0 与长脉冲 1。 */
    for (unsigned bit = 0; bit < 40u; ++bit) {
        if (!wait_level(DHT11_PIN, GPIO_LEVEL_HIGH)) {
            goto done;
        }
        uint64_t started = uapi_systick_get_us();
        if (!wait_level(DHT11_PIN, GPIO_LEVEL_LOW)) {
            goto done;
        }
        bool one = (uapi_systick_get_us() - started) >= DHT11_BIT_THRESHOLD_US;
        frame[bit / 8u] = (uint8_t)((frame[bit / 8u] << 1) | (one ? 1u : 0u));
    }
    success = true;
done:
    /* 成功和边沿超时共用这个出口，都要恢复中断。 */
    osal_irq_restore(key);
    return success;
}

int board_read_opto(void)
{
    return (int)uapi_gpio_get_val(OPTO_PIN);
}

bool board_led_set(bool on)
{
    if (uapi_gpio_set_val(LED_PIN, led_level_for(on)) != ERRCODE_SUCC) {
        return false;
    }
    g_led_on = on;
    return true;
}

bool board_led_get(void)
{
    /* 用于上报和 ACK 的灯态是最后一次成功写入的状态。 */
    return g_led_on;
}
