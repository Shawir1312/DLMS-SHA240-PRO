#include "i2s_duplex.h"

I2sDuplex i2sDuplex;

I2sDuplex::I2sDuplex()
    : _sampleRate(AUDIO_SAMPLE_RATE),
      _running(false)
{
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
    _txChanDac1 = nullptr;
    _rxChanAdc  = nullptr;
    _txChanDac2 = nullptr;
#else
    _i2sPort0 = 0;
    _i2sPort1 = 1;
#endif
}

I2sDuplex::~I2sDuplex() {
    end();
}

void I2sDuplex::setHardwareMute(bool mute_dac1, bool mute_dac2) {
    // XSMT PCM5102: HIGH = Suara Hidup, LOW = Soft Mute Perangkat Keras
    if (DAC1_XSMT_PIN >= 0) digitalWrite(DAC1_XSMT_PIN, mute_dac1 ? LOW : HIGH);
    if (DAC2_XSMT_PIN >= 0) digitalWrite(DAC2_XSMT_PIN, mute_dac2 ? LOW : HIGH);
}

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
#include <driver/i2s_std.h>
#include <soc/rtc.h>
#include <driver/gpio.h>
#include <esp_rom_gpio.h>
#include <soc/i2s_periph.h>

bool I2sDuplex::begin(uint32_t sample_rate) {
    if (_running) end();
    _sampleRate = (sample_rate > 0) ? sample_rate : AUDIO_SAMPLE_RATE;

    // 1. Inisialisasi pin kontrol Soft-Mute Hardware dalam kondisi MUTE jika pin terdefinisi
    if (DAC1_XSMT_PIN >= 0) {
        pinMode(DAC1_XSMT_PIN, OUTPUT);
        digitalWrite(DAC1_XSMT_PIN, LOW);
    }
    if (DAC2_XSMT_PIN >= 0) {
        pinMode(DAC2_XSMT_PIN, OUTPUT);
        digitalWrite(DAC2_XSMT_PIN, LOW);
    }

    // 2. Konfigurasi I2S1 sebagai SLAVE TX (DAC2 Out 3/4)
    // Sesuai Layout: BCK = GPIO 4, LRCK = GPIO 5, DOUT = GPIO 7 (Berbagi clock dari I2S0 Master)
    i2s_chan_config_t chan_cfg1 = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_SLAVE);
    chan_cfg1.dma_desc_num = 6;
    chan_cfg1.dma_frame_num = AUDIO_BLOCK_FRAMES;
    chan_cfg1.auto_clear = true;

    i2s_chan_handle_t tx_dac2 = NULL;
    esp_err_t err = i2s_new_channel(&chan_cfg1, &tx_dac2, NULL);
    if (err != ESP_OK) {
        Serial.printf("[I2S] Error membuat channel I2S1 Slave: %d\n", err);
        return false;
    }
    _txChanDac2 = (void*)tx_dac2;

    i2s_std_config_t std_cfg1 = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(_sampleRate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = (gpio_num_t)I2S_BCK_PIN,       // GPIO 4 (Clock input dari Bus I2S0)
            .ws   = (gpio_num_t)I2S_LRCK_PIN,      // GPIO 5 (Clock input dari Bus I2S0)
            .dout = (gpio_num_t)I2S_DAC2_DATA_PIN, // GPIO 7 (Output ke DAC2 PCM5102 #2)
            .din  = I2S_GPIO_UNUSED,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };

    err = i2s_channel_init_std_mode(tx_dac2, &std_cfg1);
    if (err != ESP_OK) {
        Serial.printf("[I2S] Error init I2S1 std mode: %d\n", err);
        return false;
    }

    // 3. Konfigurasi I2S0 sebagai MASTER FULL-DUPLEX:
    // - TX: DAC1 Out 1/2 (PCM5102 #1 di GPIO 15)
    // - RX: ADC Input A/B (PCM1808 DOUT di GPIO 6)
    // - Generator Master Clock: MCLK (GPIO 16), BCK (GPIO 4), LRCK (GPIO 5)
    i2s_chan_config_t chan_cfg0 = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg0.dma_desc_num = 6;
    chan_cfg0.dma_frame_num = AUDIO_BLOCK_FRAMES;
    chan_cfg0.auto_clear = true;

    i2s_chan_handle_t tx_dac1 = NULL;
    i2s_chan_handle_t rx_adc  = NULL;
    err = i2s_new_channel(&chan_cfg0, &tx_dac1, &rx_adc);
    if (err != ESP_OK) {
        Serial.printf("[I2S] Error membuat channel I2S0 Master Full-Duplex: %d\n", err);
        return false;
    }
    _txChanDac1 = (void*)tx_dac1;
    _rxChanAdc  = (void*)rx_adc;

    i2s_std_clk_config_t clk_cfg0 = I2S_STD_CLK_DEFAULT_CONFIG(_sampleRate);
    clk_cfg0.mclk_multiple = I2S_MCLK_MULTIPLE_256; // 12.288 MHz untuk PCM1808
    i2s_std_slot_config_t slot_cfg0 = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO);

    i2s_std_gpio_config_t gpio_cfg_duplex = {
        .mclk = (gpio_num_t)I2S_MCLK_PIN,          // GPIO 16 (SCKI MCLK ke PCM1808)
        .bclk = (gpio_num_t)I2S_BCK_PIN,           // GPIO 4  (BCK Master Clock)
        .ws   = (gpio_num_t)I2S_LRCK_PIN,          // GPIO 5  (LRCK Word Select)
        .dout = (gpio_num_t)I2S_DAC1_DATA_PIN,     // GPIO 15 (Output ke DAC1 PCM5102 #1)
        .din  = (gpio_num_t)I2S_ADC_DATA_PIN,      // GPIO 6  (Input dari PCM1808 DOUT)
        .invert_flags = {
            .mclk_inv = false,
            .bclk_inv = false,
            .ws_inv = false,
        },
    };

    i2s_std_config_t std_cfg_duplex = {
        .clk_cfg  = clk_cfg0,
        .slot_cfg = slot_cfg0,
        .gpio_cfg = gpio_cfg_duplex,
    };

    err = i2s_channel_init_std_mode(tx_dac1, &std_cfg_duplex);
    if (err != ESP_OK) {
        Serial.printf("[I2S] Error init I2S0 TX std mode: %d\n", err);
        return false;
    }

    err = i2s_channel_init_std_mode(rx_adc, &std_cfg_duplex);
    if (err != ESP_OK) {
        Serial.printf("[I2S] Error init I2S0 RX std mode: %d\n", err);
        return false;
    }

    // Pin BCK/LRCK kini dikuasai output I2S0; sambungkan lagi sebagai input clock I2S1 slave (DAC2)
    gpio_input_enable((gpio_num_t)I2S_BCK_PIN);
    gpio_input_enable((gpio_num_t)I2S_LRCK_PIN);
    esp_rom_gpio_connect_in_signal(I2S_BCK_PIN, i2s_periph_signal[I2S_NUM_1].s_tx_bck_sig, false);
    esp_rom_gpio_connect_in_signal(I2S_LRCK_PIN, i2s_periph_signal[I2S_NUM_1].s_tx_ws_sig, false);

    // 4. Urutan start: slave & RX dulu (menunggu clock), master TX terakhir -> semua mulai di frame yang sama
    i2s_channel_enable(tx_dac2);
    i2s_channel_enable(rx_adc);
    i2s_channel_enable(tx_dac1);

    // 5. Unmute hardware DAC setelah bus I2S aktif
    delay(20);
    setHardwareMute(false, false);

    _running = true;
    Serial.printf("[I2S] Master Full-Duplex Ready @ %u Hz (32-bit slot, 64 BCLK)\n", _sampleRate);
    Serial.printf("      Master Clocks:   MCLK(SCKI)=GPIO %d | BCK=GPIO %d | LRCK=GPIO %d\n",
                  I2S_MCLK_PIN, I2S_BCK_PIN, I2S_LRCK_PIN);
    Serial.printf("      ADC In (PCM1808): DOUT=GPIO %d (Kanal A & B)\n", I2S_ADC_DATA_PIN);
    Serial.printf("      DAC Out (Dual):   DAC1=GPIO %d (Out 1/2) | DAC2=GPIO %d (Out 3/4)\n",
                  I2S_DAC1_DATA_PIN, I2S_DAC2_DATA_PIN);
    return true;
}

void I2sDuplex::end() {
    if (!_running) return;
    setHardwareMute(true, true);
    delay(10);

    i2s_chan_handle_t tx_dac1 = (i2s_chan_handle_t)_txChanDac1;
    i2s_chan_handle_t rx_adc  = (i2s_chan_handle_t)_rxChanAdc;
    i2s_chan_handle_t tx_dac2 = (i2s_chan_handle_t)_txChanDac2;

    if (tx_dac1) { i2s_channel_disable(tx_dac1); i2s_del_channel(tx_dac1); _txChanDac1 = nullptr; }
    if (rx_adc)  { i2s_channel_disable(rx_adc);  i2s_del_channel(rx_adc);  _rxChanAdc = nullptr; }
    if (tx_dac2) { i2s_channel_disable(tx_dac2); i2s_del_channel(tx_dac2); _txChanDac2 = nullptr; }

    _running = false;
}

void I2sDuplex::flushDmaBuffers() {
    if (!_running) return;
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
    i2s_chan_handle_t tx_dac1 = (i2s_chan_handle_t)_txChanDac1;
    i2s_chan_handle_t rx_adc  = (i2s_chan_handle_t)_rxChanAdc;
    i2s_chan_handle_t tx_dac2 = (i2s_chan_handle_t)_txChanDac2;

    // JANGAN disable/enable kanal I2S di sini: restart bus membuat ADC (RX) dan DAC2 (slave)
    // bisa tersambung lagi di posisi frame yang salah -> desis sampai reboot.
    // Bus tetap jalan terus (sama seperti firmware referensi); data lama di DMA RX
    // otomatis tertimpa, dan TX auto_clear mengirim nol selama audio task berhenti.
    (void)tx_dac1; (void)rx_adc; (void)tx_dac2;
    setHardwareMute(false, false);
#endif
}

size_t I2sDuplex::readAdc(int32_t* rx_buffer, size_t frame_count) {
    if (!_running || !rx_buffer || frame_count == 0) return 0;
    i2s_chan_handle_t rx_adc = (i2s_chan_handle_t)_rxChanAdc;
    size_t bytes_read = 0;
    size_t bytes_needed = frame_count * 2 * sizeof(int32_t);
    esp_err_t err = i2s_channel_read(rx_adc, rx_buffer, bytes_needed, &bytes_read, portMAX_DELAY);
    return (err == ESP_OK) ? (bytes_read / (2 * sizeof(int32_t))) : 0;
}

size_t I2sDuplex::writeDac1(const int32_t* tx_buffer, size_t frame_count) {
    if (!_running || !tx_buffer || frame_count == 0) return 0;
    i2s_chan_handle_t tx_dac1 = (i2s_chan_handle_t)_txChanDac1;
    size_t bytes_written = 0;
    size_t bytes_needed = frame_count * 2 * sizeof(int32_t);
    esp_err_t err = i2s_channel_write(tx_dac1, tx_buffer, bytes_needed, &bytes_written, portMAX_DELAY);
    return (err == ESP_OK) ? (bytes_written / (2 * sizeof(int32_t))) : 0;
}

size_t I2sDuplex::writeDac2(const int32_t* tx_buffer, size_t frame_count) {
    if (!_running || !tx_buffer || frame_count == 0) return 0;
    i2s_chan_handle_t tx_dac2 = (i2s_chan_handle_t)_txChanDac2;
    if (!tx_dac2) return frame_count;
    size_t bytes_written = 0;
    size_t bytes_needed = frame_count * 2 * sizeof(int32_t);
    esp_err_t err = i2s_channel_write(tx_dac2, tx_buffer, bytes_needed, &bytes_written, portMAX_DELAY);
    return (err == ESP_OK) ? (bytes_written / (2 * sizeof(int32_t))) : 0;
}

#else
// Fallback implementasi untuk Arduino Core lama (ESP-IDF v4)
#include <driver/i2s.h>

bool I2sDuplex::begin(uint32_t sample_rate) {
    _sampleRate = sample_rate;
    if (DAC1_XSMT_PIN >= 0) {
        pinMode(DAC1_XSMT_PIN, OUTPUT);
        digitalWrite(DAC1_XSMT_PIN, LOW);
    }
    if (DAC2_XSMT_PIN >= 0) {
        pinMode(DAC2_XSMT_PIN, OUTPUT);
        digitalWrite(DAC2_XSMT_PIN, LOW);
    }

    i2s_config_t i2s_cfg0 = {
        .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX | I2S_MODE_RX),
        .sample_rate = (int)_sampleRate,
        .bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT,
        .channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT,
        .communication_format = I2S_COMM_FORMAT_STAND_I2S,
        .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
        .dma_buf_count = 6,
        .dma_buf_len = AUDIO_BLOCK_FRAMES * 2,
        .use_apll = true,
        .tx_desc_auto_clear = true,
        .fixed_mclk = _sampleRate * 256
    };

    i2s_pin_config_t pin_cfg0 = {
        .mck_io_num = I2S_MCLK_PIN,
        .bck_io_num = I2S_BCK_PIN,
        .ws_io_num = I2S_LRCK_PIN,
        .data_out_num = I2S_DAC1_DATA_PIN,
        .data_in_num = I2S_ADC_DATA_PIN
    };

    i2s_driver_install(I2S_NUM_0, &i2s_cfg0, 0, NULL);
    i2s_set_pin(I2S_NUM_0, &pin_cfg0);

    i2s_config_t i2s_cfg1 = {
        .mode = (i2s_mode_t)(I2S_MODE_SLAVE | I2S_MODE_TX),
        .sample_rate = (int)_sampleRate,
        .bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT,
        .channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT,
        .communication_format = I2S_COMM_FORMAT_STAND_I2S,
        .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
        .dma_buf_count = 6,
        .dma_buf_len = AUDIO_BLOCK_FRAMES * 2,
        .use_apll = true,
        .tx_desc_auto_clear = true,
        .fixed_mclk = _sampleRate * 256
    };

    i2s_pin_config_t pin_cfg1 = {
        .mck_io_num = -1,
        .bck_io_num = I2S_BCK_PIN,
        .ws_io_num = I2S_LRCK_PIN,
        .data_out_num = I2S_DAC2_DATA_PIN,
        .data_in_num = -1
    };

    i2s_driver_install(I2S_NUM_1, &i2s_cfg1, 0, NULL);
    i2s_set_pin(I2S_NUM_1, &pin_cfg1);

    delay(20);
    setHardwareMute(false, false);
    _running = true;
    return true;
}

void I2sDuplex::end() {
    if (!_running) return;
    setHardwareMute(true, true);
    i2s_driver_uninstall(I2S_NUM_0);
    i2s_driver_uninstall(I2S_NUM_1);
    _running = false;
}

void I2sDuplex::flushDmaBuffers() {
    // Legacy fallback stub
}

size_t I2sDuplex::readAdc(int32_t* rx_buffer, size_t frame_count) {
    if (!_running || !rx_buffer || frame_count == 0) return 0;
    size_t bytes_read = 0;
    size_t bytes_needed = frame_count * 2 * sizeof(int32_t);
    esp_err_t err = i2s_read(I2S_NUM_0, rx_buffer, bytes_needed, &bytes_read, pdMS_TO_TICKS(50));
    return (err == ESP_OK) ? (bytes_read / (2 * sizeof(int32_t))) : 0;
}

size_t I2sDuplex::writeDac1(const int32_t* tx_buffer, size_t frame_count) {
    if (!_running || !tx_buffer || frame_count == 0) return 0;
    size_t bytes_written = 0;
    size_t bytes_needed = frame_count * 2 * sizeof(int32_t);
    esp_err_t err = i2s_write(I2S_NUM_0, tx_buffer, bytes_needed, &bytes_written, pdMS_TO_TICKS(50));
    return (err == ESP_OK) ? (bytes_written / (2 * sizeof(int32_t))) : 0;
}

size_t I2sDuplex::writeDac2(const int32_t* tx_buffer, size_t frame_count) {
    if (!_running || !tx_buffer || frame_count == 0) return 0;
    size_t bytes_written = 0;
    size_t bytes_needed = frame_count * 2 * sizeof(int32_t);
    esp_err_t err = i2s_write(I2S_NUM_1, tx_buffer, bytes_needed, &bytes_written, pdMS_TO_TICKS(50));
    return (err == ESP_OK) ? (bytes_written / (2 * sizeof(int32_t))) : 0;
}

#endif
