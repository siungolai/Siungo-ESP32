/*
 * SPDX-FileCopyrightText: 2023 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef _ESP_CODEC_DEV_DEFAULTS_H_
#define _ESP_CODEC_DEV_DEFAULTS_H_

#include "../interface/audio_codec_if.h"
#include "../interface/audio_codec_ctrl_if.h"
#include "../interface/audio_codec_data_if.h"
#include "../interface/audio_codec_gpio_if.h"

#include "../device/include/es8311_codec.h"

// rlcd-workbench 本地裁剪：这里原本注释掉了 es7210_adc.h。
// 本板确有 ES7210（双麦 ADC），v0.1.5 只做播放所以剪掉省钱。
// M13 第①步（docs/adr/0028，2026-11-05）恢复录音通路，于是把它放开，
// 并把 device/es7210/ 拷回本地库（版本与 es8311 同源，取自官方 07_Audio_Test）。
#include "../device/include/es7210_adc.h"




#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Codec I2C configuration
 */
typedef struct {
    uint8_t port;       /*!< I2C port, this port need pre-installed by other modules */
    uint8_t addr;       /*!< I2C address, default address can be gotten from codec head files */
    void   *bus_handle; /*!< I2C Master bus handle (for IDFv5.3 or higher version) */
} audio_codec_i2c_cfg_t;

/**
 * @brief Codec I2S configuration
 */
typedef struct {
    uint8_t port;      /*!< I2S port, this port need pre-installed by other modules */
    void   *rx_handle; /*!< I2S rx handle, need provide on IDF 5.x */
    void   *tx_handle; /*!< I2S tx handle, need provide on IDF 5.x */
} audio_codec_i2s_cfg_t;

/**
 * @brief Codec SPI configuration
 */
typedef struct {
    uint8_t spi_port;    /*!< SPI port, this port need pre-installed by other modules */
    int16_t cs_pin;      /*!< SPI CS GPIO pin setting */
    int     clock_speed; /*!< SPI clock unit hz (use 10MHZif set to 0)*/
} audio_codec_spi_cfg_t;

/**
 * @brief         Get default codec GPIO interface
 * @return        NULL: Failed
 *                Others: Codec GPIO interface
 */
const audio_codec_gpio_if_t *audio_codec_new_gpio(void);

/**
 * @brief         Get default SPI control interface
 * @return        NULL: Failed
 *                Others: SPI control interface
 */
const audio_codec_ctrl_if_t *audio_codec_new_spi_ctrl(audio_codec_spi_cfg_t *spi_cfg);

/**
 * @brief         Get default I2C control interface
 * @return        NULL: Failed
 *                Others: I2C control interface
 */
const audio_codec_ctrl_if_t *audio_codec_new_i2c_ctrl(audio_codec_i2c_cfg_t *i2c_cfg);

/**
 * @brief         Get default I2S data interface
 * @return        NULL: Failed
 *                Others: I2S data interface    
 */
const audio_codec_data_if_t *audio_codec_new_i2s_data(audio_codec_i2s_cfg_t *i2s_cfg);

#ifdef __cplusplus
}
#endif

#endif
