#include "board.h"
#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_gc9a01.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_log.h"

static const char *TAG = "board";

// Pins (same as the vendor's reference design for this ball)
#define PIN_POWER_HOLD  GPIO_NUM_3
#define PIN_BL          GPIO_NUM_42
#define PIN_SCLK        GPIO_NUM_4
#define PIN_MOSI        GPIO_NUM_2
#define PIN_CS          GPIO_NUM_5
#define PIN_DC          GPIO_NUM_47
#define PIN_RST         GPIO_NUM_38
#define PIN_TP_SDA      GPIO_NUM_11
#define PIN_TP_SCL      GPIO_NUM_7
#define PIN_TP_RST      GPIO_NUM_6
#define PIN_TP_INT      GPIO_NUM_12
#define PIN_BOOT        GPIO_NUM_0
#define PIN_CHARGING    GPIO_NUM_41
#define PIN_I2S_MCLK    GPIO_NUM_16
#define PIN_I2S_WS      GPIO_NUM_45
#define PIN_I2S_BCLK    GPIO_NUM_9
#define PIN_I2S_DOUT    GPIO_NUM_8
#define PIN_PA          GPIO_NUM_46
#define PIN_CODEC_SDA   GPIO_NUM_15
#define PIN_CODEC_SCL   GPIO_NUM_14

#define LINES 40
#define SAMPLE_RATE 16000

static esp_lcd_panel_handle_t panel;
static uint16_t *dma_buf[2];
static SemaphoreHandle_t dma_free;
static i2c_master_dev_handle_t touch_dev, codec_dev;
static adc_oneshot_unit_handle_t adc;
static i2s_chan_handle_t i2s_tx;
static volatile bool alarm_on;
static volatile int alarm_volume = 60, test_volume;
static volatile int64_t test_until;
static bool audio_ok;

static bool IRAM_ATTR on_trans_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *e, void *ctx)
{
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(dma_free, &woken);
    return woken == pdTRUE;
}

static void lcd_init(void)
{
    spi_bus_config_t bus = GC9A01_PANEL_BUS_SPI_CONFIG(PIN_SCLK, PIN_MOSI, 240 * LINES * 2);
    ESP_ERROR_CHECK(spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_CH_AUTO));
    esp_lcd_panel_io_handle_t io;
    esp_lcd_panel_io_spi_config_t ioc = GC9A01_PANEL_IO_SPI_CONFIG(PIN_CS, PIN_DC, on_trans_done, NULL);
    ioc.pclk_hz = 40 * 1000 * 1000;
    ioc.trans_queue_depth = 4;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(SPI3_HOST, &ioc, &io));
    esp_lcd_panel_dev_config_t pc = {
        .reset_gpio_num = PIN_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_gc9a01(io, &pc, &panel));
    esp_lcd_panel_reset(panel);
    esp_lcd_panel_init(panel);
    esp_lcd_panel_invert_color(panel, true);
    esp_lcd_panel_mirror(panel, true, false);
    // vendor tuning for this glass
    const uint8_t r62[] = { 0x18, 0x0D, 0x71, 0xED, 0x70, 0x70, 0x18, 0x0F, 0x71, 0xEF, 0x70, 0x70 };
    const uint8_t r63[] = { 0x18, 0x11, 0x71, 0xF1, 0x70, 0x70, 0x18, 0x13, 0x71, 0xF3, 0x70, 0x70 };
    const uint8_t r36[] = { 0x48 }, rc3[] = { 0x1F }, rc4[] = { 0x1F };
    esp_lcd_panel_io_tx_param(io, 0x62, r62, sizeof(r62));
    esp_lcd_panel_io_tx_param(io, 0x63, r63, sizeof(r63));
    esp_lcd_panel_io_tx_param(io, 0x36, r36, 1);
    esp_lcd_panel_io_tx_param(io, 0xC3, rc3, 1);
    esp_lcd_panel_io_tx_param(io, 0xC4, rc4, 1);
    for (int i = 0; i < 2; i++) dma_buf[i] = heap_caps_malloc(240 * LINES * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    dma_free = xSemaphoreCreateCounting(2, 2);
}

static int64_t copy_us_total;
int64_t board_lcd_copy_us(void) { return copy_us_total; }

void board_lcd_flush(const uint16_t *fb)
{
#ifdef MINEUR_QEMU
    return;  // the emulator has no screen
#endif
    static bool on = false;
    for (int y = 0, k = 0; y < 240; y += LINES, k ^= 1) {
        xSemaphoreTake(dma_free, portMAX_DELAY);
        const uint16_t *src = fb + y * 240;
        uint16_t *dst = dma_buf[k];
        int64_t c0 = esp_timer_get_time();
        for (int i = 0; i < 240 * LINES; i++) dst[i] = __builtin_bswap16(src[i]);
        copy_us_total += esp_timer_get_time() - c0;
        esp_lcd_panel_draw_bitmap(panel, 0, y, 240, y + LINES, dst);
    }
    if (!on) {
        // wait for the first frame before lighting the glass
        for (int i = 0; i < 2; i++) xSemaphoreTake(dma_free, portMAX_DELAY);
        for (int i = 0; i < 2; i++) xSemaphoreGive(dma_free);
        esp_lcd_panel_disp_on_off(panel, true);
        on = true;
    }
}

void board_backlight(int pct)
{
#ifdef MINEUR_QEMU
    return;
#endif
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    // perceptual curve with a floor, so even 1 % stays readable in a dark room
    uint32_t duty = pct ? 20 + (uint32_t)(1003.0f * powf(pct / 100.0f, 2.0f)) : 0;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

static void backlight_init(void)
{
    ledc_timer_config_t t = { .speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_10_BIT,
                              .timer_num = LEDC_TIMER_0, .freq_hz = 20000, .clk_cfg = LEDC_AUTO_CLK };
    ledc_timer_config(&t);
    ledc_channel_config_t c = { .gpio_num = PIN_BL, .speed_mode = LEDC_LOW_SPEED_MODE, .channel = LEDC_CHANNEL_0,
                                .timer_sel = LEDC_TIMER_0, .duty = 0, .flags.output_invert = 1 };
    ledc_channel_config(&c);
}

// ------------------------------------------------------------ touch

static bool touch_read(int *x, int *y)
{
    if (!touch_dev) return false;
    uint8_t reg = 0x02, b[5];
    if (i2c_master_transmit_receive(touch_dev, &reg, 1, b, 5, 20) != ESP_OK) return false;
    if (b[0] == 0xFF) return false;
    *x = ((b[1] & 0x0F) << 8) | b[2];
    *y = ((b[3] & 0x0F) << 8) | b[4];
    return (b[0] & 0x0F) > 0;
}

static void touch_init(void)
{
    i2c_master_bus_config_t bc = { .i2c_port = I2C_NUM_1, .sda_io_num = PIN_TP_SDA, .scl_io_num = PIN_TP_SCL,
                                   .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
                                   .flags.enable_internal_pullup = 1 };
    i2c_master_bus_handle_t bus;
    if (i2c_new_master_bus(&bc, &bus) != ESP_OK) return;
    gpio_config_t o = { .pin_bit_mask = 1ULL << PIN_TP_RST, .mode = GPIO_MODE_OUTPUT };
    gpio_config(&o);
    gpio_config_t in = { .pin_bit_mask = 1ULL << PIN_TP_INT, .mode = GPIO_MODE_INPUT, .pull_up_en = 1 };
    gpio_config(&in);
    gpio_set_level(PIN_TP_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(5));
    gpio_set_level(PIN_TP_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(50));
    if (i2c_master_probe(bus, 0x15, 50) != ESP_OK) {
        ESP_LOGW(TAG, "no touch controller");
        return;
    }
    i2c_device_config_t dc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x15, .scl_speed_hz = 400000 };
    i2c_master_bus_add_device(bus, &dc, &touch_dev);
}

bool board_touch_read(int *x, int *y)
{
    if (board_boot_button()) {
        *x = 120;
        *y = 120;
        return true;
    }
    return touch_read(x, y);
}

bool board_boot_button(void)
{
#ifdef MINEUR_QEMU
    return false;
#endif
    return gpio_get_level(PIN_BOOT) == 0;
}

// ------------------------------------------------------------ battery

int board_battery_percent(void)
{
    if (!adc) return -1;
    int raw = 0, v;
    for (int i = 0; i < 4; i++) {
        if (adc_oneshot_read(adc, ADC_CHANNEL_0, &v) != ESP_OK) return -1;
        raw += v;
    }
    raw /= 4;
    // vendor calibration points (ADC counts at 12 dB attenuation)
    static const int pts[6][2] = { { 1980, 0 }, { 2081, 20 }, { 2163, 40 }, { 2250, 60 }, { 2340, 80 }, { 2480, 100 } };
    if (raw < pts[0][0]) return 0;
    if (raw >= pts[5][0]) return 100;
    for (int i = 0; i < 5; i++)
        if (raw < pts[i + 1][0]) return pts[i][1] + (raw - pts[i][0]) * (pts[i + 1][1] - pts[i][1]) / (pts[i + 1][0] - pts[i][0]);
    return 100;
}

bool board_charging(void) { return gpio_get_level(PIN_CHARGING) == 1; }

// ------------------------------------------------------------ audio (ES8311)

static void cw(uint8_t reg, uint8_t val)
{
    uint8_t b[2] = { reg, val };
    i2c_master_transmit(codec_dev, b, 2, 50);
}

static void codec_start(void)
{
    // register sequence from Espressif's esp_codec_dev ES8311 driver:
    // slave mode, MCLK = 256 x 16 kHz, I2S 16-bit, DAC only
    static const uint8_t seq[][2] = {
        { 0x0D, 0xFA }, { 0x44, 0x08 }, { 0x44, 0x08 }, { 0x01, 0x30 }, { 0x02, 0x00 }, { 0x03, 0x10 },
        { 0x16, 0x24 }, { 0x04, 0x10 }, { 0x05, 0x00 }, { 0x0B, 0x00 }, { 0x0C, 0x00 }, { 0x10, 0x1F },
        { 0x11, 0x7F }, { 0x00, 0x80 }, { 0x01, 0x3F }, { 0x06, 0x03 }, { 0x13, 0x10 }, { 0x1B, 0x0A },
        { 0x1C, 0x6A }, { 0x44, 0x08 }, { 0x02, 0x00 }, { 0x05, 0x00 }, { 0x03, 0x10 }, { 0x04, 0x20 },
        { 0x07, 0x00 }, { 0x08, 0xFF }, { 0x09, 0x0C }, { 0x0A, 0x0C }, { 0x17, 0xBF }, { 0x0E, 0x02 },
        { 0x12, 0x00 }, { 0x14, 0x1A }, { 0x0D, 0x01 }, { 0x15, 0x40 }, { 0x37, 0x08 }, { 0x45, 0x00 },
        { 0x31, 0x00 }, { 0x32, 0xA0 },
    };
    for (size_t i = 0; i < sizeof(seq) / 2; i++) cw(seq[i][0], seq[i][1]);
}

static void codec_stop(void)
{
    cw(0x32, 0x00);
    cw(0x31, 0x60);   // mute
    cw(0x12, 0x02);   // DAC off
    cw(0x0D, 0xFA);   // power down
}

static void audio_init(void)
{
    i2c_master_bus_config_t bc = { .i2c_port = I2C_NUM_0, .sda_io_num = PIN_CODEC_SDA, .scl_io_num = PIN_CODEC_SCL,
                                   .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
                                   .flags.enable_internal_pullup = 1 };
    i2c_master_bus_handle_t bus;
    if (i2c_new_master_bus(&bc, &bus) != ESP_OK) return;
    if (i2c_master_probe(bus, 0x18, 50) != ESP_OK) {
        ESP_LOGW(TAG, "no audio codec");
        return;
    }
    i2c_device_config_t dc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x18, .scl_speed_hz = 100000 };
    if (i2c_master_bus_add_device(bus, &dc, &codec_dev) != ESP_OK) return;
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    cc.auto_clear = true;
    if (i2s_new_channel(&cc, &i2s_tx, NULL) != ESP_OK) return;
    i2s_std_config_t sc = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = { .mclk = PIN_I2S_MCLK, .bclk = PIN_I2S_BCLK, .ws = PIN_I2S_WS, .dout = PIN_I2S_DOUT,
                      .din = I2S_GPIO_UNUSED },
    };
    sc.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    if (i2s_channel_init_std_mode(i2s_tx, &sc) != ESP_OK) return;
    gpio_config_t o = { .pin_bit_mask = 1ULL << PIN_PA, .mode = GPIO_MODE_OUTPUT };
    gpio_config(&o);
    gpio_set_level(PIN_PA, 0);
    audio_ok = true;
}

static void audio_task(void *arg)
{
    // soft four-note chime, repeated; volume rises over the first minute
    static const float notes[] = { 523.25f, 659.25f, 783.99f, 1046.5f };
    int16_t *buf = malloc(512 * 2 * sizeof(int16_t));
    for (;;) {
        while (!alarm_on && esp_timer_get_time() >= test_until) vTaskDelay(pdMS_TO_TICKS(50));
        i2s_channel_enable(i2s_tx);
        codec_start();
        gpio_set_level(PIN_PA, 1);
        int64_t t0 = esp_timer_get_time();
        uint32_t n = 0;
        while (alarm_on || esp_timer_get_time() < test_until) {
            float elapsed = (esp_timer_get_time() - t0) / 1e6f;
            float vol;
            if (alarm_on) vol = alarm_volume / 100.0f * 0.9f * (0.15f + 0.85f * fminf(1.0f, elapsed / 60.0f));
            else vol = test_volume / 100.0f * 0.9f;  // test: straight at the chosen volume
            for (int i = 0; i < 512; i++, n++) {
                float t = (float)(n % (SAMPLE_RATE * 3)) / SAMPLE_RATE;  // 3 s pattern
                int k = (int)(t / 0.35f);
                float s = 0;
                if (k < 4) {
                    float tt = t - k * 0.35f;
                    float env = fminf(1.0f, tt / 0.01f) * expf(-tt * 3.5f);
                    float ph = 2.0f * (float)M_PI * notes[k] * tt;
                    s = env * (sinf(ph) + 0.25f * sinf(2 * ph));
                }
                int16_t v = (int16_t)(s * vol * 26000.0f);
                buf[2 * i] = v;
                buf[2 * i + 1] = v;
            }
            size_t wr;
            i2s_channel_write(i2s_tx, buf, 512 * 2 * sizeof(int16_t), &wr, portMAX_DELAY);
        }
        gpio_set_level(PIN_PA, 0);
        codec_stop();
        i2s_channel_disable(i2s_tx);
    }
}

void board_audio_alarm(bool on, int volume)
{
    alarm_volume = volume < 0 ? 0 : volume > 100 ? 100 : volume;
    alarm_on = on && audio_ok;
}

void board_audio_test(int volume, int ms)
{
    if (!audio_ok) return;
    test_volume = volume < 0 ? 0 : volume > 100 ? 100 : volume;
    test_until = esp_timer_get_time() + (int64_t)ms * 1000;
}

// ------------------------------------------------------------ init

void board_init(void)
{
#ifdef MINEUR_QEMU
    gpio_config_t q = { .pin_bit_mask = (1ULL << PIN_BOOT), .mode = GPIO_MODE_INPUT };
    gpio_config(&q);
    return;
#endif
    // keep the battery switch latched on
    rtc_gpio_hold_dis(PIN_POWER_HOLD);
    rtc_gpio_init(PIN_POWER_HOLD);
    rtc_gpio_set_direction(PIN_POWER_HOLD, RTC_GPIO_MODE_OUTPUT_ONLY);
    rtc_gpio_set_level(PIN_POWER_HOLD, 1);
    rtc_gpio_hold_en(PIN_POWER_HOLD);  // stays high through a restart, so the battery switch does not drop

    backlight_init();
    lcd_init();
    touch_init();

    gpio_config_t in = { .pin_bit_mask = (1ULL << PIN_BOOT) | (1ULL << PIN_CHARGING), .mode = GPIO_MODE_INPUT,
                         .pull_up_en = 0 };
    gpio_config(&in);
    gpio_set_pull_mode(PIN_BOOT, GPIO_PULLUP_ONLY);

    adc_oneshot_unit_init_cfg_t ac = { .unit_id = ADC_UNIT_1 };
    if (adc_oneshot_new_unit(&ac, &adc) == ESP_OK) {
        adc_oneshot_chan_cfg_t ch = { .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12 };
        adc_oneshot_config_channel(adc, ADC_CHANNEL_0, &ch);
    } else {
        adc = NULL;
    }
    audio_init();
    if (audio_ok) xTaskCreatePinnedToCore(audio_task, "audio", 4096, NULL, 5, NULL, 0);
}
