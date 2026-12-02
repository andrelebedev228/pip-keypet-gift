/* A smaller I2S setup than the BSP's: after BLE and the AI stack there is not enough DMA-capable internal RAM for
   6 x 240-frame descriptors on both directions. The codecs are the same ES8311/ES7210, the pins are the BSP's. */
#include "board.h"
#include "bsp/esp-bsp.h"
#include "driver/i2s_std.h"
#include "esp_codec_dev_defaults.h"
#include "esp_log.h"

static const char *TAG = "audio_io";
static i2s_chan_handle_t tx, rx;
static const audio_codec_data_if_t *data_if;

#define I2S_GPIO_CFG {.mclk = BSP_I2S_MCLK, .bclk = BSP_I2S_SCLK, .ws = BSP_I2S_LCLK, .dout = BSP_I2S_DOUT, .din = BSP_I2S_DSIN}

static bool audio_start(void)
{
    if (data_if) return true;
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(CONFIG_BSP_I2S_NUM, I2S_ROLE_MASTER);
    cc.dma_desc_num = 3; /* the defaults (6) are too much DMA RAM next to BLE */
    cc.dma_frame_num = 160;
    cc.auto_clear = true;
    esp_err_t e = i2s_new_channel(&cc, &tx, &rx);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "i2s_new_channel: %s", esp_err_to_name(e));
        return false;
    }
    const i2s_std_config_t std = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000),
        .slot_cfg = I2S_STD_PHILIP_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = I2S_GPIO_CFG,
    };
    if (i2s_channel_init_std_mode(tx, &std) != ESP_OK || i2s_channel_enable(tx) != ESP_OK ||
        i2s_channel_init_std_mode(rx, &std) != ESP_OK || i2s_channel_enable(rx) != ESP_OK) {
        ESP_LOGE(TAG, "i2s channel init failed");
        return false;
    }
    audio_codec_i2s_cfg_t ic = {.port = CONFIG_BSP_I2S_NUM, .rx_handle = rx, .tx_handle = tx};
    data_if = audio_codec_new_i2s_data(&ic);
    if (!data_if) ESP_LOGE(TAG, "i2s data interface failed");
    return data_if != NULL;
}

esp_codec_dev_handle_t audio_out_init(void)
{
    if (!audio_start()) return NULL;
    const audio_codec_gpio_if_t *gpio = audio_codec_new_gpio();
    audio_codec_i2c_cfg_t ic = {.port = BSP_I2C_NUM, .addr = ES8311_CODEC_DEFAULT_ADDR, .bus_handle = bsp_i2c_get_handle()};
    const audio_codec_ctrl_if_t *ctrl = audio_codec_new_i2c_ctrl(&ic);
    if (!gpio || !ctrl) return NULL;
    esp_codec_dev_hw_gain_t gain = {.pa_voltage = 5.0, .codec_dac_voltage = 3.3};
    es8311_codec_cfg_t cfg = {
        .ctrl_if = ctrl, .gpio_if = gpio, .codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC, .pa_pin = BSP_POWER_AMP_IO,
        .pa_reverted = false, .master_mode = false, .use_mclk = true, .digital_mic = false, .invert_mclk = false,
        .invert_sclk = false, .hw_gain = gain,
    };
    const audio_codec_if_t *dev = es8311_codec_new(&cfg);
    if (!dev) return NULL;
    esp_codec_dev_cfg_t dc = {.dev_type = ESP_CODEC_DEV_TYPE_OUT, .codec_if = dev, .data_if = data_if};
    return esp_codec_dev_new(&dc);
}

esp_codec_dev_handle_t audio_in_init(void)
{
    if (!audio_start()) return NULL;
    audio_codec_i2c_cfg_t ic = {.port = BSP_I2C_NUM, .addr = ES7210_CODEC_DEFAULT_ADDR, .bus_handle = bsp_i2c_get_handle()};
    const audio_codec_ctrl_if_t *ctrl = audio_codec_new_i2c_ctrl(&ic);
    if (!ctrl) return NULL;
    es7210_codec_cfg_t cfg = {.ctrl_if = ctrl};
    const audio_codec_if_t *dev = es7210_codec_new(&cfg);
    if (!dev) return NULL;
    esp_codec_dev_cfg_t dc = {.dev_type = ESP_CODEC_DEV_TYPE_IN, .codec_if = dev, .data_if = data_if};
    return esp_codec_dev_new(&dc);
}
