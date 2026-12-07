#pragma once
#include <Arduino.h>

// ============================================================================
// AUDIO DSP SPEAKER PROCESSOR (ESP32-S3) - HARDWARE PIN MAPPING
// Berdasarkan PRD Bagian 2 (Hardware & Pin Mapping) dan Bagian 3
// Target Hardware: ESP32-S3 (Dual-Core LX7) + PCM1808 ADC + 2x PCM5102 DAC
// ============================================================================

// ============================================================================
// 1. PINOUT MODUL ADC PCM1808 (14-PIN TSSOP) & I2S AUDIO BUS
// ============================================================================
// Koneksi Sinyal Digital Audio PCM1808 -> ESP32-S3:
#define PCM1808_SCKI_PIN 16 // Pin 6: SCKI (System Clock Input / MCLK dari ESP32-S3)
#define PCM1808_BCK_PIN 4  // Pin 8: BCK  (Bit Clock)
#define PCM1808_LRCK_PIN 5 // Pin 7: LRCK (Left/Right Clock / Word Select)
#define PCM1808_DOUT_PIN 6 // Pin 9: DOUT (Data Output PCM1808 -> Data In ESP32-S3)

// Alias Standar Bus I2S ESP32-S3 (Kompatibilitas Sistem):
#define I2S_BCK_PIN PCM1808_BCK_PIN
#define I2S_LRCK_PIN PCM1808_LRCK_PIN
#define I2S_MCLK_PIN PCM1808_SCKI_PIN
#define I2S_ADC_DATA_PIN PCM1808_DOUT_PIN

// I2S Data Pins ke Dual DAC PCM5102
#define I2S_DAC1_DATA_PIN 7 // Data Out ke DAC1 (PCM5102 #1: Output 1 & 2)
#define I2S_DAC2_DATA_PIN 15  // Data Out ke DAC2 (PCM5102 #2: Output 3 & 4)

// Soft-Mute XSMT PCM5102: -1 = tidak dipakai (XSMT ditarik HIGH di board)
#define DAC1_XSMT_PIN -1
#define DAC2_XSMT_PIN -1


// Alias Kompatibilitas
#define I2S_ADC_BCK_PIN I2S_BCK_PIN
#define I2S_ADC_LRCK_PIN I2S_LRCK_PIN
#define I2S_ADC_MCLK_PIN I2S_MCLK_PIN
#define I2S_DAC_BCK_PIN I2S_BCK_PIN
#define I2S_DAC_LRCK_PIN I2S_LRCK_PIN
#define I2S_TX_BCK_PIN I2S_BCK_PIN
#define I2S_TX_LRCK_PIN I2S_LRCK_PIN
#define I2S_TX_DATA_PIN I2S_DAC1_DATA_PIN
#define I2S_DATA_PIN I2S_DAC1_DATA_PIN
#define I2S_RX_BCK_PIN I2S_BCK_PIN
#define I2S_RX_LRCK_PIN I2S_LRCK_PIN
#define I2S_RX_DATA_PIN I2S_ADC_DATA_PIN

// 2. Layar TFT ST7735 1.8" 128x160 (SPI)
#define TFT_CS_PIN 42   // CS (Chip Select)
#define TFT_DC_PIN 40   // DC / RS (Data / Command)
#define TFT_RST_PIN 41  // RES (Reset)
#define TFT_MOSI_PIN 39 // SDA / MOSI
#define TFT_SCLK_PIN 38 // SCL / SCK
#define TFT_BL_PIN -1    // BLK disambung langsung ke 3.3V; isi nomor GPIO bila ingin dimming PWM


// 3. Kontrol Fisik: Rotary Encoder EC11 + Tombol K0 (SZYTF 12-Pin Header)
#define ENCODER_CLK_PIN 14 // Encoder Fase A (CLK)
#define ENCODER_DT_PIN 13  // Encoder Fase B (DT)
#define ENCODER_SW_PIN 12  // Tombol Push Encoder (Select / Edit)
#define BUTTON_K0_PIN 1    // Tombol Fisik K0 (Back / Exit)

// 4. Parameter Sistem Audio
#define AUDIO_SAMPLE_RATE 48000 // 48.0 kHz Standard Pro Audio / DLMS
#define AUDIO_BLOCK_FRAMES 32   // 32 sampel per blok proses (~0.66 ms @ 48kHz)
#define AUDIO_MAX_DELAY_MS 100.0f // 100 ms delay maksimum
#define AUDIO_MAX_DELAY_SAMP 4800 // 4800 sampel delay buffer (~100 ms @ 48kHz)

// Anti auto-mute PCM5102: chip membisukan output sendiri bila data L & R NOL selama 1024 LRCK (~21 ms)
// dan fitur ini tidak bisa dimatikan; saat bisu/bunyi lagi terdengar "tut" (misalnya saat musik berhenti).
// Solusi dari TI: jangan pernah kirim nol. Tambahkan +-65536 bergantian tiap sampel (1 LSB 16-bit, ~-90 dBFS):
// cukup besar agar terbaca bukan-nol oleh detektor, dan berupa nada 24 kHz yang dibuang filter internal DAC.
#define DAC_ANTI_MUTE_DITHER 65536

// Noise gate input: bila input lebih pelan dari ambang selama HOLD, input ditutup halus.
// Meredam bunyi kecil dari sumber musik (HP / Bluetooth) yang muncul ~1 detik setelah musik berhenti.
#define INPUT_GATE_ENABLE      1        // 0 = matikan gate
#define INPUT_GATE_OPEN_DB     -60.0f   // sinyal di atas ini dianggap "ada musik" (dBFS)
#define INPUT_GATE_SUSTAIN_MS  40       // gate tertutup hanya terbuka bila sinyal bertahan selama ini...
#define INPUT_GATE_INSTANT_DB  -35.0f   // ...atau langsung terbuka bila sinyal sekeras ini (dBFS)
                                        // -> bunyi "tut" pendek & pelan dari sumber tidak bisa membuka gate
#define INPUT_GATE_HOLD_MS     500      // tetap terbuka selama ini setelah sinyal terakhir
#define INPUT_GATE_RELEASE_MS  150      // waktu menutup (fade-out)
#define INPUT_GATE_ATTACK_MS   1        // waktu membuka (fade-in)

// Diagnosa audio ke Serial Monitor (115200): tiap 100 ms cetak level input (sebelum gate), DC offset,
// posisi gate, dan level 4 output — hanya saat ada sinyal di atas -90 dBFS. 0 = matikan.
#define DLMS_AUDIO_DIAG        1

// 5. Konfigurasi Serial Debug
#define SERIAL_DEBUG_BAUD 115200
