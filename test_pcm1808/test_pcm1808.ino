#include <Arduino.h>
#include <esp_idf_version.h>

// ============================================================================
// PROGRAM DIAGNOSTIK / CEK ADC PCM1808 UNTUK ESP32-S3 (FULL-DUPLEX CLOCK MASTER)
// ============================================================================
// Catatan Teknis Arsitektur ESP32-S3:
// Sinyal MCLK (MCK_OUT) pada ESP32-S3 dibangkitkan oleh generator clock TX.
// Oleh karena itu, kita mengalokasikan channel FULL-DUPLEX (TX + RX Master).
// TX bertindak sebagai Clock Master (mengeluarkan MCLK, BCK, WS),
// sedangkan RX bertindak membaca data audio (DOUT) dari PCM1808.
// ============================================================================

// --- DEFINISI PIN ---
#define PIN_PCM1808_SCKI    16  // Pin 6 PCM1808 (MCLK Input ke ADC, 12.288 MHz)
#define PIN_PCM1808_BCK      4  // Pin 8 PCM1808 (Bit Clock)
#define PIN_PCM1808_LRCK     5  // Pin 7 PCM1808 (Left/Right Clock / WS)
#define PIN_PCM1808_DOUT     6  // Pin 9 PCM1808 (Data Output ADC -> ESP32)
#define PIN_DUMMY_TX        15  // Pin TX Dummy (DAC1) agar generator clock TX aktif

#define SAMPLE_RATE         48000
#define BUFFER_SAMPLES      128   // Jumlah frame stereo per pembacaan

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
#include <driver/i2s_std.h>
static i2s_chan_handle_t rx_handle = NULL;
static i2s_chan_handle_t tx_handle = NULL;
#else
#include <driver/i2s.h>
#endif

static bool i2s_ready = false;

// Fungsi untuk menggambar bar VU meter ASCII
void drawBar(const char* label, float peak_db, int32_t raw_peak) {
    const int BAR_WIDTH = 25;
    int filled = 0;
    if (peak_db > -60.0f) {
        filled = (int)((peak_db + 60.0f) / 60.0f * BAR_WIDTH);
        if (filled > BAR_WIDTH) filled = BAR_WIDTH;
    }

    char bar[BAR_WIDTH + 1];
    for (int i = 0; i < BAR_WIDTH; i++) {
        bar[i] = (i < filled) ? '=' : ' ';
    }
    bar[BAR_WIDTH] = '\0';

    Serial.printf("%s [%s] %6.1f dB (Peak: %10d)\n", label, bar, peak_db, raw_peak);
}

void setup() {
    Serial.begin(115200);
    // Tunggu koneksi USB Serial sampai 3 detik
    unsigned long start_wait = millis();
    while (!Serial && (millis() - start_wait < 3000)) {
        delay(10);
    }
    delay(500);

    Serial.println("\n==================================================");
    Serial.println("   ESP32-S3 PCM1808 DIAGNOSTIC (TX+RX DUPLEX CLOCK)  ");
    Serial.println("==================================================");
    Serial.printf("Configuring I2S Master @ %d Hz (32-bit slot, 64 BCLK)...\n", SAMPLE_RATE);
    Serial.printf(" -> SCKI (MCLK) : GPIO %d  (Target: 12.288 MHz)\n", PIN_PCM1808_SCKI);
    Serial.printf(" -> BCK         : GPIO %d  (Target: 3.072 MHz)\n", PIN_PCM1808_BCK);
    Serial.printf(" -> LRCK        : GPIO %d  (Target: 48.000 kHz)\n", PIN_PCM1808_LRCK);
    Serial.printf(" -> DOUT (DIN)  : GPIO %d\n", PIN_PCM1808_DOUT);
    Serial.println("--------------------------------------------------");

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
    // 1. Buat channel DUPLEX (TX + RX) dengan peran MASTER
    // Channel TX diperlukan untuk memompa clock MCLK dan BCLK ke bus fisik.
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = 4;
    chan_cfg.dma_frame_num = BUFFER_SAMPLES;
    chan_cfg.auto_clear = true;

    esp_err_t err = i2s_new_channel(&chan_cfg, &tx_handle, &rx_handle);
    if (err != ESP_OK) {
        Serial.printf("[ERROR] Gagal membuat channel I2S Duplex: 0x%x\n", err);
        return;
    }
    Serial.println("[OK] Step 1: Channel I2S Master Duplex (TX+RX) berhasil dibuat.");

    // 2. Konfigurasi Standar Mode dengan Slot 32-bit
    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE), // mclk_multiple = 256
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = (gpio_num_t)PIN_PCM1808_SCKI,
            .bclk = (gpio_num_t)PIN_PCM1808_BCK,
            .ws   = (gpio_num_t)PIN_PCM1808_LRCK,
            .dout = (gpio_num_t)PIN_DUMMY_TX,
            .din  = (gpio_num_t)PIN_PCM1808_DOUT,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };

    err = i2s_channel_init_std_mode(tx_handle, &std_cfg);
    if (err != ESP_OK) {
        Serial.printf("[ERROR] Gagal init TX channel std mode: 0x%x\n", err);
        return;
    }

    err = i2s_channel_init_std_mode(rx_handle, &std_cfg);
    if (err != ESP_OK) {
        Serial.printf("[ERROR] Gagal init RX channel std mode: 0x%x\n", err);
        return;
    }
    Serial.println("[OK] Step 2: Inisialisasi std mode TX & RX berhasil.");

    // 3. Aktifkan TX terlebih dahulu agar clock mulai memancar, baru aktifkan RX
    err = i2s_channel_enable(tx_handle);
    if (err != ESP_OK) {
        Serial.printf("[ERROR] Gagal mengaktifkan channel TX: 0x%x\n", err);
        return;
    }

    err = i2s_channel_enable(rx_handle);
    if (err != ESP_OK) {
        Serial.printf("[ERROR] Gagal mengaktifkan channel RX: 0x%x\n", err);
        return;
    }
    Serial.println("[OK] Step 3: Generator Clock Master aktif (MCLK, BCK, LRCK aktif memancar!).");

#else
    // Fallback untuk Arduino Core versi lama (ESP-IDF v4)
    i2s_config_t i2s_cfg = {
        .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX | I2S_MODE_RX),
        .sample_rate = SAMPLE_RATE,
        .bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT,
        .channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT,
        .communication_format = I2S_COMM_FORMAT_STAND_I2S,
        .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
        .dma_buf_count = 4,
        .dma_buf_len = BUFFER_SAMPLES,
        .use_apll = true,
        .tx_desc_auto_clear = true,
        .fixed_mclk = SAMPLE_RATE * 256
    };

    i2s_pin_config_t pin_cfg = {
        .mck_io_num = PIN_PCM1808_SCKI,
        .bck_io_num = PIN_PCM1808_BCK,
        .ws_io_num  = PIN_PCM1808_LRCK,
        .data_out_num = PIN_DUMMY_TX,
        .data_in_num  = PIN_PCM1808_DOUT
    };

    esp_err_t err = i2s_driver_install(I2S_NUM_0, &i2s_cfg, 0, NULL);
    if (err != ESP_OK) {
        Serial.printf("[ERROR] i2s_driver_install gagal: 0x%x\n", err);
        return;
    }
    err = i2s_set_pin(I2S_NUM_0, &pin_cfg);
    if (err != ESP_OK) {
        Serial.printf("[ERROR] i2s_set_pin gagal: 0x%x\n", err);
        return;
    }
    Serial.println("[OK] Driver I2S v4 terpasang & aktif.");
#endif

    i2s_ready = true;
    Serial.println("[SIAP] Membaca data audio dari PCM1808...\n");
}

void loop() {
    if (!i2s_ready) {
        Serial.println("⚠ [STOP] I2S belum siap karena inisialisasi di setup() gagal. Periksa log di atas!");
        delay(2000);
        return;
    }

    int32_t rx_buffer[BUFFER_SAMPLES * 2]; // 128 stereo frames (256 samples 32-bit)
    size_t bytes_read = 0;

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
    esp_err_t err = i2s_channel_read(rx_handle, rx_buffer, sizeof(rx_buffer), &bytes_read, pdMS_TO_TICKS(100));
#else
    esp_err_t err = i2s_read(I2S_NUM_0, rx_buffer, sizeof(rx_buffer), &bytes_read, pdMS_TO_TICKS(100));
#endif

    if (err != ESP_OK || bytes_read == 0) {
        Serial.printf("[TIMEOUT/FAIL] Tidak ada data dari PCM1808! Error: 0x%x (bytes: %u)\n", err, (unsigned int)bytes_read);
        delay(500);
        return;
    }

    size_t samples = bytes_read / sizeof(int32_t);
    int32_t max_l = 0;
    int32_t max_r = 0;
    bool all_zeros = true;
    bool all_ones = true;

    for (size_t i = 0; i < samples; i += 2) {
        int32_t l = rx_buffer[i] >> 8;
        int32_t r = rx_buffer[i + 1] >> 8;

        if (rx_buffer[i] != 0 || rx_buffer[i + 1] != 0) all_zeros = false;
        if (rx_buffer[i] != -1 || rx_buffer[i + 1] != -1) all_ones = false;

        int32_t abs_l = abs(l);
        int32_t abs_r = abs(r);

        if (abs_l > max_l) max_l = abs_l;
        if (abs_r > max_r) max_r = abs_r;
    }

    static uint32_t last_print = 0;
    if (millis() - last_print >= 150) {
        last_print = millis();

        if (all_zeros) {
            Serial.println("⚠ [PERINGATAN] Sinyal bernilai 0 mutlak!");
            Serial.println("   Kemungkinan penyebab:");
            Serial.println("   1. Daya VCC (Pin 3 = +5V) atau VDD (Pin 4 = +3.3V) belum terpasang.");
            Serial.println("   2. Pin 10 (MD0) dan Pin 11 (MD1) belum dihubungkan ke GND (Mode Slave).");
            Serial.println("   3. Pin 12 (FMT) belum dihubungkan ke GND (Mode I2S Philips).");
            Serial.println("   4. Kabel DOUT (Pin 9) ke GPIO 9 kendor/salah pin.");
            Serial.println("--------------------------------------------------");
        } else if (all_ones) {
            Serial.println("⚠ [PERINGATAN] Sinyal 0xFFFFFFFF! Pin DOUT (GPIO 9) mengambang/terlepas.");
            Serial.println("--------------------------------------------------");
        } else {
            float db_l = (max_l > 0) ? (20.0f * log10f((float)max_l / 8388607.0f)) : -96.0f;
            float db_r = (max_r > 0) ? (20.0f * log10f((float)max_r / 8388607.0f)) : -96.0f;

            drawBar("Kanal L (VINL)", db_l, max_l);
            drawBar("Kanal R (VINR)", db_r, max_r);
            Serial.printf("Raw Sample [0]: L=0x%08X (%d), R=0x%08X (%d)\n", 
                          rx_buffer[0], (int)(rx_buffer[0] >> 8),
                          rx_buffer[1], (int)(rx_buffer[1] >> 8));
            Serial.println("--------------------------------------------------");
        }
    }
}
