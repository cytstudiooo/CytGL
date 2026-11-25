// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    board.h
  * @brief   Host stand-in for the projects' BSP/board.h, so that board_key.c
  *          can be compiled and linked into a PC test.
  *
  *  The real board.h includes "main.h" and names the CubeMX GPIO symbols of one
  *  specific STM32 project, none of which exist on a PC. board_key.c itself needs
  *  exactly three macros from it plus HAL_GPIO_ReadPin(), so this file provides
  *  those and nothing else -- which is the same trade the display driver makes in
  *  the other direction (real framework code, replaced peripherals).
  *
  *  The key level is driven by the test through `board_key_test_level`, which the
  *  stubbed HAL_GPIO_ReadPin() below reads. Tests include this file only to set
  *  that variable; the real one is included by board_key.c.
  ******************************************************************************
  */
#ifndef BOARD_H
#define BOARD_H

#include <stdint.h>

/** Opaque stand-in for GPIO_TypeDef. Never dereferenced: the stub
    HAL_GPIO_ReadPin() ignores the port, exactly as a test-only pin would. */
typedef struct board_gpio_port
{
    int unused;
} board_gpio_port_t;

#define BOARD_KEY_PORT ((board_gpio_port_t *)0)
#define BOARD_KEY_PIN ((uint16_t)13u)
#define BOARD_KEY_PRESSED_LEVEL 1

/** Raw level the stubbed HAL_GPIO_ReadPin() reports: 1 = held down. */
extern int board_key_test_level;

int HAL_GPIO_ReadPin(board_gpio_port_t *port, uint16_t pin);

#endif /* BOARD_H */