<div align="center">

<img src="docs/images/lcd_boot.png" alt="Layar boot DLMS SHA240 PRO" width="360">

# 🔊 DLMS SHA240 PRO

### Audio DSP Speaker Processor 2 In / 4 Out berbasis ESP32-S3

Crossover, PEQ, limiter, delay & routing — diatur langsung dari layar LCD dan rotary encoder, atau lewat WiFi dari HP / laptop.

![ESP32-S3](https://img.shields.io/badge/MCU-ESP32--S3-E7352C?style=for-the-badge&logo=espressif&logoColor=white)
![Arduino](https://img.shields.io/badge/Arduino-ESP32%20Core%203.x-00878F?style=for-the-badge&logo=arduino&logoColor=white)
![Audio](https://img.shields.io/badge/Audio-48kHz%20%2F%2032--bit-FF8C00?style=for-the-badge&logo=soundcharts&logoColor=white)
![Channels](https://img.shields.io/badge/I%2FO-2%20In%20%2F%204%20Out-8A2BE2?style=for-the-badge)

**[✨ Fitur](#-fitur-utama)** · **[🖥️ Tampilan](#️-tampilan-lcd)** · **[🔌 Wiring](#-wiring-hardware)** · **[🎛️ Kontrol](#️-cara-pakai-kontrol-fisik)** · **[📶 Web](#-kontrol-lewat-wifi)** · **[⚙️ Upload](#️-compile--upload)** · **[🛠️ Troubleshooting](#️-troubleshooting)**

</div>

---

## ✨ Fitur Utama

| | Fitur | Keterangan |
|:-:|---|---|
| 🎚️ | **Routing 2×4** | Tiap output bisa ambil In A, In B, A+B (mono sum) atau Off |
| 🔀 | **Crossover HPF / LPF** | Butterworth (6–48 dB/okt), Linkwitz-Riley (12/24/36/48), Bessel (12/18/24) |
| 📈 | **Parametric EQ** | 4 band per input + 8 band per output — tipe Peak, Low Shelf, Notch |
| 🛡️ | **Peak Limiter** | Lookahead 32 sampel, threshold −40…0 dBFS, attack & release bisa diatur |
| ⏱️ | **Delay / Time Align** | 0–100 ms per output, tampil juga dalam meter (kompensasi suhu udara) |
| 🔄 | **Polarity** | Normal 0° / Invert 180° tanpa bunyi klik |
| 🔗 | **Mode Output** | Mode 1 *Pair* (Out 1-2 & 3-4 terhubung) atau Mode 2 *4-Way* individual |
| 🎵 | **Pink Noise / Sine** | Generator sinyal uji untuk tuning, level & output bisa dipilih |
| 💾 | **10 Slot Preset** | Muat, simpan, **ganti nama** — tersimpan di flash (LittleFS) dengan CRC32 |
| 🖥️ | **LCD Berwarna** | Meter LED 6 kanal, menu berwarna, editor PEQ & crossover 3 langkah |
| 📶 | **Web Dashboard** | Responsif untuk HP & desktop, sinkron 2 arah dengan LCD |
| 🔄 | **Update Firmware OTA** | Upload file `.bin` dari web lewat WiFi — tanpa bongkar box & kabel USB (wajib PIN) |
| 🗂️ | **Backup & Restore** | Semua preset disimpan ke satu file `.json` di HP/laptop dan bisa dikembalikan kapan saja |
| 🔇 | **Noise Gate Input** | Input ditutup bila di bawah −60 dBFS selama 0,5 dtk; terbuka lagi hanya bila sinyal bertahan ≥40 ms atau di atas −35 dBFS — bunyi *tut* pendek dari sumber tidak lolos |
| 🔕 | **Anti Auto-Mute DAC** | Dither ±65536 (24 kHz, tak terdengar) agar PCM5102 tidak bisu-sendiri lalu berbunyi "tut" |
| ⏱️ | **Uptime di Home** | Lama alat menyala (jam:menit:detik) + nama **SHAWIR** di pojok bawah, tetap tampil saat terkunci |
| 🔒 | **Keamanan** | Kunci layar, kunci otomatis 10 menit, Factory Reset pakai kode PIN |
| ⚡ | **Hemat CPU** | DSP diproses per blok 32 sampel di Core 1, UI & web di Core 0 |

---

## 🖥️ Tampilan LCD

<table>
  <tr>
    <td align="center"><img src="docs/images/lcd_home.png" width="240"><br><b>🏠 Home</b><br><sub>Meter LED 6 kanal, peak dB, uptime</sub></td>
    <td align="center"><img src="docs/images/lcd_menu.png" width="240"><br><b>📋 Menu</b><br><sub>11 menu berwarna</sub></td>
    <td align="center"><img src="docs/images/lcd_home_locked.png" width="240"><br><b>🔒 Terkunci</b><br><sub>Kanal tidak bisa dipilih, uptime tetap tampil</sub></td>
  </tr>
  <tr>
    <td align="center"><img src="docs/images/lcd_peq1_kanal.png" width="240"><br><b>📈 PEQ — Langkah 1</b><br><sub>Pilih kanal</sub></td>
    <td align="center"><img src="docs/images/lcd_peq2_band.png" width="240"><br><b>📈 PEQ — Langkah 2</b><br><sub>Pilih band di kurva</sub></td>
    <td align="center"><img src="docs/images/lcd_xo2_filter.png" width="240"><br><b>🔀 Crossover</b><br><sub>Kurva HPF / LPF</sub></td>
  </tr>
  <tr>
    <td align="center"><img src="docs/images/lcd_routing.png" width="240"><br><b>🎚️ Routing & Gain</b></td>
    <td align="center"><img src="docs/images/lcd_noise.png" width="240"><br><b>🎵 Pink Noise</b></td>
    <td align="center"><img src="docs/images/lcd_preset_nama.png" width="240"><br><b>✏️ Ganti Nama Preset</b></td>
  </tr>
</table>

---

## 🧩 Spesifikasi

| Komponen | Detail |
|---|---|
| 🧠 **MCU** | ESP32-S3 Dual-Core Xtensa LX7 @ 240 MHz |
| 🎙️ **ADC** | PCM1808 stereo (In A & In B), 24-bit dalam slot I2S 32-bit |
| 🔈 **DAC** | 2× PCM5102 — DAC1 = Out 1/2, DAC2 = Out 3/4 |
| 🎼 **Format audio** | 48 kHz, I2S Philips 32-bit, proses internal float 32-bit |
| ⏲️ **Clock** | ESP32-S3 sebagai **master**: MCLK 12.288 MHz, BCK 3.072 MHz, LRCK 48 kHz |
| 📦 **Blok proses** | 32 sampel (~0.67 ms) |
| 🖼️ **Layar** | TFT ST7735 1.8" 160×128, framebuffer penuh (tanpa kedip) |
| 🕹️ **Kontrol** | Rotary encoder EC11 + tombol K0 |
| 🧵 **Task** | Core 1: audio (prioritas tertinggi) · Core 0: LCD, encoder, web |

---

## 🔌 Wiring Hardware

### 🎧 Audio I2S

| Fungsi | GPIO | Ke |
|---|:-:|---|
| MCLK / SCKI | `16` | PCM1808 pin 6 (SCKI) |
| BCK (bersama) | `4` | PCM1808 pin 8 + BCK kedua PCM5102 |
| LRCK (bersama) | `5` | PCM1808 pin 7 + LRCK kedua PCM5102 |
| Data ADC | `6` | PCM1808 pin 9 (DOUT) |
| Data DAC1 | `7` | DIN PCM5102 #1 (Out 1 & 2) |
| Data DAC2 | `15` | DIN PCM5102 #2 (Out 3 & 4) |

> [!IMPORTANT]
> **XSMT PCM5102 wajib ke 3.3V** (jumper 3 = **H** di modul ungu, atau resistor 10k ke 3.3V). Pin XSMT yang mengambang menyebabkan **desis** atau suara putus-putus.
> Jumper lain di PCM5102: FLT, DEMP, FMT = **L**. Pada PCM1808: **FMT0, FMT1, MD0, MD1 ke GND** (I2S, mode slave).

### 🖥️ Layar TFT ST7735

| Fungsi | GPIO |
|---|:-:|
| CS | `42` |
| DC / RS | `40` |
| RST | `41` |
| MOSI / SDA | `39` |
| SCLK / SCK | `38` |
| BLK | 3.3V langsung *(atau isi `TFT_BL_PIN` untuk dimming PWM)* |

### 🕹️ Encoder & Tombol

| Fungsi | GPIO |
|---|:-:|
| Encoder CLK (A) | `14` |
| Encoder DT (B) | `13` |
| Encoder SW | `12` |
| Tombol K0 | `1` |

Semua pin bisa diubah di [`DLMS_NEW/hal_pins.h`](DLMS_NEW/hal_pins.h).

---

## 🎛️ Cara Pakai Kontrol Fisik

### 🏠 Di layar Home

| Aksi | Fungsi |
|---|---|
| 🔄 Putar | Pilih kanal (In A, In B, Out 1–4) |
| 👆 Klik SW | Edit gain kanal → putar untuk ubah → SW = OK, K0 = batal |
| ✋ Tahan SW 1 dtk | Mute / unmute kanal |
| 👆 Klik K0 | Buka menu |
| ✋ Tahan K0 3 dtk | **Kunci layar** |
| ✋ Tahan K0 4 dtk *(saat terkunci)* | **Buka kunci** |

### 📋 Di dalam menu

| Aksi | Fungsi |
|---|---|
| 🔄 Putar pelan | Langkah halus |
| ⚡ Putar cepat | Langkah besar (akselerasi otomatis) |
| 🔄 Putar sambil tahan K0 | Langkah sangat halus (fine tune) |
| 👆 Klik SW | Masuk / edit / OK |
| 👆 Klik K0 | Kembali satu langkah / batal |
| ✋ Tahan K0 1 dtk | Langsung ke Home |

> [!TIP]
> Frekuensi naik **logaritmik** (1 klik ≈ 1/24 oktaf), jadi 20 Hz → 20 kHz cukup beberapa putaran cepat.

### 📈 PEQ & 🔀 Crossover — 3 langkah

```
PEQ        :  1) Pilih kanal  →  2) Pilih band di kurva  →  3) Edit Frekuensi / Gain / Q / Tipe / Status
Crossover  :  1) Pilih output →  2) Pilih HPF atau LPF   →  3) Edit Status / Frekuensi / Tipe / Slope
```

- **Tahan SW** di langkah 2 = ON/OFF atau bypass cepat
- Status band PEQ: 🟢 **AKTIF** (mengubah suara) · 🔵 **FLAT** (ON tapi 0 dB) · 🟠 **BYPASS** · ⚪ **OFF**

### 💾 Preset

Menu → Preset → pilih slot → **SW** → `Muat preset` · `Simpan ke slot` · `Ganti nama` · `Batal`

✏️ **Ganti nama** (maks 12 huruf): putar = ganti huruf, SW = huruf berikutnya, K0 = mundur, **tahan SW = simpan**.

### 🔒 Keamanan

- ⏰ **Kunci otomatis**: 10 menit tanpa aktivitas → kembali ke Home dan layar terkunci
- 🔢 **Factory Reset**: Menu → Setup → Reset Sistem → masukkan kode PIN **`0000`** (angka dimulai dari 5, harus diputar)

---

## 📶 Kontrol lewat WiFi

> [!NOTE]
> **WiFi selalu MATI setiap alat dinyalakan.** Pancaran WiFi bisa terdengar sebagai bunyi *"tu-tu-tu"* di output, jadi WiFi hanya dinyalakan saat dibutuhkan dan otomatis mati lagi setelah alat dicabut / dinyalakan ulang.

1. 📟 Di LCD: **Menu → Setup → Mode WiFi → AP** (tekan SW, putar ke AP, tekan SW)
2. 📱 Sambungkan HP / laptop ke WiFi **`DLMS-DSP-SHAWIR`** — password **`0987654321`**
3. 🌐 Buka **http://192.168.4.1**

**Isi dashboard web:**
- 📊 Meter level 6 kanal real-time (warna sama dengan LCD)
- 🎚️ Gain, mute, polarity, routing per kanal
- 🔀 Crossover + tombol Quick 2-Way / 3-Way / 4-Way
- 📈 PEQ dengan kurva respons & slider frekuensi logaritmik
- 🛡️ Limiter & ⏱️ Delay
- 💾 Muat / simpan / ganti nama preset
- 🔴 Tombol **MUTE ALL** di header
- 🗂️ **Backup / Restore** semua preset (tab Preset)
- 🔄 **Update firmware OTA** (tab Setup)
- 🔢 Factory Reset juga meminta kode PIN

Tampilan web otomatis menyesuaikan layar HP (meter tetap 1 baris, tab 3×2) maupun desktop.

---

## ⚙️ Compile & Upload

### 📚 Library

| Library | Versi diuji |
|---|---|
| ESP32 Arduino Core | 3.3.0 |
| Adafruit GFX Library | 1.12.6 |
| Adafruit ST7735 and ST7789 Library | 1.11.0 |
| ArduinoJson | 7.4.3 |

### 🧰 Setting board (Arduino IDE)

| Opsi | Nilai |
|---|---|
| Board | **ESP32S3 Dev Module** |
| Flash Size | 4MB (atau sesuai modul) |
| Partition Scheme | Default (ada partisi SPIFFS/LittleFS untuk preset) |
| CPU Frequency | 240 MHz |
| Upload Speed | 921600 |

### ▶️ Langkah

1. Buka `DLMS_NEW/DLMS_NEW.ino` di Arduino IDE
2. Pilih board & port, lalu klik **Upload**
3. Boot pertama menampilkan animasi loading oranye lalu masuk Home

```bash
# Atau dengan Arduino CLI
arduino-cli compile --fqbn esp32:esp32:esp32s3 DLMS_NEW
arduino-cli upload -p /dev/cu.usbmodem* --fqbn esp32:esp32:esp32s3 DLMS_NEW
```

---

### 🔄 Update firmware lewat WiFi (OTA)

1. Arduino IDE → **Sketch → Export Compiled Binary**
2. Ambil file **`DLMS_NEW.ino.bin`** dari folder `build/` sketch *(bukan `merged`, `bootloader`, atau `partitions`)*
3. Nyalakan WiFi alat, buka web → tab **Setup** → **Update Firmware (OTA)**
4. Pilih file, isi kode PIN **`0000`**, klik **Upload & Update** — progress bar tampil
5. Audio diam selama proses, lalu alat **restart otomatis** dengan firmware baru (WiFi mati lagi setelah restart)

> [!WARNING]
> Jangan cabut daya saat update berjalan. Kalau gagal di tengah jalan, firmware lama tetap dipakai (ESP32 punya dua partisi aplikasi).
> Firmware saat ini ±1.18 MB dari kapasitas partisi 1.25 MB (Partition Scheme *Default*).

### 🗂️ Backup & Restore preset

- **⬇ Backup** (tab Preset) → mengunduh `dlms-backup-YYYY-MM-DD.json` berisi slot 1–10
- **⬆ Restore** → pilih file backup → preset dengan nomor slot yang sama ditimpa, slot aktif langsung dimuat ulang
- Setiap preset dicek ukuran & CRC32; file dari versi firmware yang struktur presetnya berbeda akan ditolak

---

## 🛠️ Troubleshooting

| Gejala | Penyebab | Solusi |
|---|---|---|
| 🔇 Desis / suara putus-putus | Pin **XSMT** PCM5102 mengambang | Sambungkan XSMT ke 3.3V (jumper 3 = H) |
| 📳 Bunyi *"tu-tu-tu"* saat diam | Pancaran **WiFi** masuk ke catu daya | Matikan WiFi (default sudah Off) · tambah kapasitor 470–1000 µF dekat ESP32 |
| 🔉 Bunyi *"tut"* kecil saat musik berhenti | Auto-mute PCM5102 (data nol ≥21 ms) atau sumber (HP/Bluetooth) mematikan penguatnya ±1 dtk setelah pause | Sudah diatasi: dither anti auto-mute + noise gate input. Atur `INPUT_GATE_INSTANT_DB` / `INPUT_GATE_SUSTAIN_MS` di `hal_pins.h` bila perlu |
| 🔁 Reboot *Guru Meditation (ipc1)* | Interrupt encoder dipasang saat I2S jalan | Sudah diperbaiki: encoder diinisialisasi sebelum I2S |
| ⚠️ `phy_init ... failed (0x1105)` | NVS penuh oleh sisa sketch lain | Sudah otomatis: NVS dikosongkan saat boot bila penuh |
| 🔈 Suara sangat kecil | Preset lama dari firmware sebelumnya | Factory Reset (PIN `0000`) |

---

## 📁 Struktur Proyek

```
📦 DLMS-SHA240-PRO
├── 📂 DLMS_NEW/
│   ├── 📄 DLMS_NEW.ino          Sketch utama, task FreeRTOS, urutan boot
│   ├── 📄 hal_pins.h            Definisi pin & parameter audio
│   ├── 📄 dsp_types.h           Struktur preset, setup & meter
│   ├── 📄 biquad.h              Biquad DF-II-T + kaskade crossover
│   ├── 📄 dsp_engine.*          Engine DSP (routing, PEQ, crossover, delay, limiter)
│   ├── 📄 i2s_duplex.*          Driver I2S master (ADC + DAC1) & slave (DAC2)
│   ├── 📄 storage_manager.*     Preset LittleFS, CRC32, simpan otomatis
│   ├── 📄 rotary_encoder.*      Encoder EC11 & tombol K0
│   ├── 📄 tft_display.*         Semua layar LCD & navigasi
│   ├── 📄 web_server_dsp.*      WiFi, REST API JSON
│   └── 📄 web_ui.h              Halaman web (HTML/CSS/JS tertanam)
├── 📂 test_pcm1808/             Sketch diagnosa ADC PCM1808
├── 📂 docs/images/              Gambar tampilan LCD
└── 📄 README.md
```

---

<div align="center">

### 👤 Pembuat

**MUSHAWIR ODEGOA**

[![GitHub](https://img.shields.io/badge/GitHub-Shawir1312-181717?style=for-the-badge&logo=github)](https://github.com/Shawir1312)

*DLMS SHA240 PRO — Speaker Processor 2 In / 4 Out · ESP32-S3*

</div>
