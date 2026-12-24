#pragma once

#include <stdbool.h>
#include <stdint.h>

bool board_io_init(void);
bool board_read_dht11(uint8_t frame[5]);
int board_read_opto(void);
bool board_led_set(bool on);
bool board_led_get(void);
