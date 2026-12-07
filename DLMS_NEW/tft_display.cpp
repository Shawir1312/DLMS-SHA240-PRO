#include "tft_display.h"
#include <SPI.h>
#include <WiFi.h>
#include <math.h>
#include <esp_timer.h>
#include "dsp_engine.h"
#include "storage_manager.h"
#include "web_server_dsp.h"

TftDisplay tftDisplay;

// Hardware SPI ST7735: 27 MHz fast hardware SPI
static Adafruit_ST7735 tft(&SPI, TFT_CS_PIN, TFT_DC_PIN, TFT_RST_PIN);

// 160x128 16-Bit RGB565 Full Framebuffer Sprite (40 KB di SRAM)
static GFXcanvas16 canvas(160, 128);

// Warna RGB888 -> RGB565 (dihitung saat compile)
static constexpr uint16_t RGB(uint8_t r, uint8_t g, uint8_t b) {
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

// Campur dua warna RGB565: t = 255 -> warna a penuh, t = 0 -> warna b penuh
static uint16_t blend565(uint16_t a, uint16_t b, uint8_t t) {
    uint16_t r  = (((a >> 11) & 31) * t + ((b >> 11) & 31) * (255 - t)) / 255;
    uint16_t g  = (((a >> 5) & 63) * t + ((b >> 5) & 63) * (255 - t)) / 255;
    uint16_t bl = ((a & 31) * t + (b & 31) * (255 - t)) / 255;
    return (uint16_t)((r << 11) | (g << 5) | bl);
}

// ============================================================================
// PALET WARNA MODERN CYBER DASHBOARD (RGB565)
// Disesuaikan persis dengan referensi visual gambar UI LCD
// ============================================================================
#define COLOR_BG          0x0842 // Deep Navy-Black Background (#070b12)
#define COLOR_CARD_BG     RGB(13, 21, 34) // Dark Card Background (#0d1522) — nilai lama 0x0CE4 tampil hijau
#define COLOR_CARD_BORDER 0x1967 // Subtle Dark Border Frame (#1a2638)
#define COLOR_CYAN        0x06BF // Vibrant Electric Cyan (#00d2ff)
#define COLOR_CYAN_DIM    0x0333 // Muted Tech Cyan
#define COLOR_WHITE       0xFFFF // Crisp Pure White (#ffffff)
#define COLOR_GRAY        0x63B2 // Slate Silver Text (#64748b)
#define COLOR_DARK_GRAY   0x31E7 // Very Muted Frame (#334155)

// Aksen Warna Kanal Sesuai Gambar
#define COLOR_CH_INA      RGB(0, 214, 190)   // Teal
#define COLOR_CH_INB      RGB(176, 120, 255) // Violet
#define COLOR_CH_SUB      0xFB6D // Coral Pink/Red (#f87171)
#define COLOR_CH_LOW      0xFE60 // Amber/Yellow (#fbbf24)
#define COLOR_CH_MID      0x36A9 // Neon Emerald Green (#34d399)
#define COLOR_CH_HIGH     0x3DFE // Sky Cyan/Blue (#38bdf8)

// Warna Meter & Badges
#define COLOR_METER_BG    0x1105 // Dark Unlit Bar (#121927)
#define COLOR_METER_GRN   0x164A // Bright Neon Green (#10b981)
#define COLOR_METER_YEL   0xFE60 // Warning Yellow (#f59e0b)
#define COLOR_METER_RED   0xF800 // Peak Clip Crimson (#ef4444)
#define COLOR_MUTE_BADGE  0xF9A7 // Coral MUTE Pill (#ef4444)
#define COLOR_LIM_BADGE   0xFE60 // Yellow LIM Indicator
#define COLOR_ALERT_RED   0xF800 // Alert Red Indicator
#define COLOR_ORANGE      RGB(255, 140, 0)
#define COLOR_MAGENTA     RGB(255, 64, 200)
#define COLOR_HDR_LEFT    RGB(10, 40, 110)   // Gradien header: biru tua
#define COLOR_HDR_RIGHT   RGB(110, 20, 120)  // -> ungu
#define COLOR_FOOTER_BG   RGB(12, 18, 34)

// Bar gradien horizontal (header modern)
static void drawGradientBar(int16_t y, int16_t h, uint16_t cLeft, uint16_t cRight) {
    for (int16_t x = 0; x < 160; x++) {
        canvas.drawFastVLine(x, y, h, blend565(cRight, cLeft, (uint8_t)(x * 255 / 159)));
    }
}

// ----------------------------------------------------------------------------
// Baris daftar SERAGAM untuk semua menu:
// [strip warna] Label ........................ Nilai
// Dipilih = latar diwarnai + bingkai warna aksen; Diedit = bingkai & nilai hijau dengan panah < >
// ----------------------------------------------------------------------------
static void drawRow(int16_t y, int16_t h, uint16_t accent, const char* label, const char* value,
                    bool sel, bool editing, bool dim = false, uint16_t valueCol = 0) {
    canvas.fillRoundRect(2, y, 156, h, 4, sel ? blend565(accent, COLOR_BG, 45) : COLOR_CARD_BG);
    canvas.drawRoundRect(2, y, 156, h, 4, editing ? COLOR_METER_GRN : (sel ? accent : COLOR_CARD_BORDER));
    canvas.fillRoundRect(5, y + 3, 3, h - 6, 1, dim ? COLOR_DARK_GRAY : accent);

    int16_t ty = y + (h - 8) / 2;
    canvas.setTextSize(1);
    canvas.setTextColor(dim ? COLOR_GRAY : COLOR_WHITE);
    canvas.setCursor(12, ty);
    canvas.print(label);

    if (value && value[0]) {
        int16_t w = (int16_t)strlen(value) * 6;
        int16_t vx = (editing ? 146 : 153) - w;
        uint16_t vc = editing ? COLOR_METER_GRN : (dim ? COLOR_GRAY : (valueCol ? valueCol : blend565(COLOR_WHITE, accent, 110)));
        if (editing) {
            // panah kiri/kanan: tanda nilai sedang diputar
            canvas.fillTriangle(vx - 8, ty + 3, vx - 4, ty, vx - 4, ty + 6, COLOR_METER_GRN);
            canvas.fillTriangle(153, ty + 3, 149, ty, 149, ty + 6, COLOR_METER_GRN);
        }
        canvas.setTextColor(vc);
        canvas.setCursor(vx, ty);
        canvas.print(value);
    }
}

// Daftar output untuk menu per-kanal: Mode 1 (Pair) = 2 baris (OUT 1-2, OUT 3-4), Mode 2 = 4 baris
static int outRowCount(bool pair) { return pair ? 2 : 4; }
static int outRowChannel(bool pair, int row) { return pair ? row * 2 : row; }
static void outRowLabel(char* b, size_t n, bool pair, int row) {
    if (pair) snprintf(b, n, "OUT %s", row == 0 ? "1-2" : "3-4");
    else snprintf(b, n, "OUT %d", row + 1);
}
static uint16_t outColor(int ch) {
    const uint16_t c[4] = {COLOR_CH_SUB, COLOR_CH_LOW, COLOR_CH_MID, COLOR_CH_HIGH};
    return c[ch & 3];
}

// Huruf yang bisa dipilih untuk nama preset (spasi di depan = hapus huruf)
static const char kNameChars[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.";
static int nameCharIndex(char c) {
    const char* p = strchr(kNameChars, c);
    return (p && c) ? (int)(p - kNameChars) : 0;
}

static void fmtFreq(char* buf, size_t n, float f) {
    if (f >= 1000.0f) snprintf(buf, n, "%.2f kHz", f / 1000.0f);
    else snprintf(buf, n, "%d Hz", (int)lroundf(f));
}


TftDisplay::TftDisplay()
    : _currentScreen(SCREEN_HOME),
      _isInitialized(false),
      _inEditMode(false),
      _screenLocked(false),
      _k0HoldStartTime(0),
      _k0HoldHandled(false),
      _lockProgressSec(0),
      _brightnessPct(90),
      _lastActivityTime(0),
      _isDimmed(false),
      _toastEndTime(0),
      _homeSelectedCh(2), // Default: OUT 1
      _menuIndex(0),      // Default: Mode Out
      _subItemIndex(0),
      _modeOptionSel(0),  // 0 = Mode 1 (Pair), 1 = Mode 2 (Individual)
      _peqTarget(2),      // Default: OUT 1
      _peqBand(0),        // Band 1
      _peqEditField(0),   // Default: Freq
      _peqLevel(0),       // Mulai dari pilih kanal
      _xoverCh(0),        // Default: OUT 1
      _xoverEditField(0), // Default: Status
      _xoverLevel(0),
      _xoverFilter(0),
      _routingRow(2),     // Default: OUT 1
      _routingEditCol(0),
      _presetSlotSel(1),
      _presetActionActive(false),
      _presetActionChoice(0),
      _renameActive(false),
      _copyActive(false),
      _copyTarget(1),
      _renamePos(0),
      _resetConfirmActive(false),
      _resetConfirmTime(0),
      _pinActive(false),
      _pinPos(0),
      _toneOn(false),
      _toneType(1),          // default Pink Noise
      _toneLevelDb(-20.0f),  // aman: -20 dBFS
      _toneTarget(-1),       // semua output
      _toneFreq(1000.0f),
      _originalFloatVal(0.0f),
      _originalIntVal(0)
{
    _toastMsg[0] = '\0';
    for (int i = 0; i < 4; i++) _pinDigits[i] = 5;
    memset(_renameBuf, 0, sizeof(_renameBuf));
    for (int i = 0; i < 6; i++) _clipUntil[i] = 0;
    for (int i = 0; i < 6; i++) {
        _peakHoldDb[i] = -60.0f;
        _peakHoldTime[i] = 0;
    }
}

void TftDisplay::begin() {
    // 1. Hardware Reset ST7735 agar keluar dari status sleep/freeze
    pinMode(TFT_RST_PIN, OUTPUT);
    digitalWrite(TFT_RST_PIN, LOW);
    delay(20);
    digitalWrite(TFT_RST_PIN, HIGH);
    delay(50);

    // 2. Inisialisasi SPI Hardware eksplisit dengan pin konfigurasi
    SPI.begin(TFT_SCLK_PIN, -1, TFT_MOSI_PIN, TFT_CS_PIN);

    // 3. Inisialisasi Layar ST7735
    tft.initR(INITR_BLACKTAB);
    tft.setRotation(1); // Landscape 160 x 128
    tft.fillScreen(COLOR_BG);

    // 4. Inisialisasi Backlight (nyalakan penuh dulu, lalu aktifkan PWM)
    if (TFT_BL_PIN >= 0) {
        pinMode(TFT_BL_PIN, OUTPUT);
        digitalWrite(TFT_BL_PIN, HIGH);
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
        ledcAttach(TFT_BL_PIN, 5000, 8);
        ledcWrite(TFT_BL_PIN, (uint32_t)(_brightnessPct * 255 / 100));
#else
        ledcSetup(0, 5000, 8);
        ledcAttachPin(TFT_BL_PIN, 0);
        ledcWrite(0, (uint32_t)(_brightnessPct * 255 / 100));
#endif
    }

    _isInitialized = true;
    _lastActivityTime = millis();
}

void TftDisplay::setBrightness(uint8_t pct) {
    if (pct > 100) pct = 100;
    if (pct < 10) pct = 10;
    _brightnessPct = pct;
    if (TFT_BL_PIN < 0) return; // backlight tidak dikendalikan GPIO
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
    ledcWrite(TFT_BL_PIN, (uint32_t)(pct * 255 / 100));
#else
    ledcWrite(0, (uint32_t)(pct * 255 / 100));
#endif
}

void TftDisplay::resetUserActivityTimer() {
    _lastActivityTime = millis();
    if (_isDimmed) {
        _isDimmed = false;
        setBrightness(_brightnessPct);
    }
}

void TftDisplay::showToast(const char* message, uint16_t duration_ms) {
    if (!message) return;
    strncpy(_toastMsg, message, sizeof(_toastMsg) - 1);
    _toastMsg[sizeof(_toastMsg) - 1] = '\0';
    _toastEndTime = millis() + duration_ms;
}

void TftDisplay::setScreen(ScreenMode mode) {
    _currentScreen = mode;
    _inEditMode = false;
    _subItemIndex = 0;
    resetUserActivityTimer();
}

void TftDisplay::toggleScreenLock() {
    _screenLocked = !_screenLocked;
    showToast(_screenLocked ? "Layar Terkunci" : "Kunci Terbuka", 1500);
}

// ============================================================================
// HELPER DRAWING: ICONS & BARS
// ============================================================================

void TftDisplay::drawArrowBack(int16_t x, int16_t y, uint16_t col) {
    // Gambar panah kembali '<' kecil
    canvas.drawLine(x + 3, y, x, y + 3, col);
    canvas.drawLine(x, y + 3, x + 3, y + 6, col);
    canvas.drawLine(x + 4, y, x + 1, y + 3, col);
    canvas.drawLine(x + 1, y + 3, x + 4, y + 6, col);
}

void TftDisplay::drawWifiIcon(int16_t x, int16_t y, uint16_t col) {
    // Gambar ikon WiFi 3 baris lengkung
    canvas.drawPixel(x + 3, y + 5, col);
    canvas.drawFastHLine(x + 2, y + 3, 3, col);
    canvas.drawFastHLine(x + 1, y + 1, 5, col);
}

void TftDisplay::drawMenuIcon(int16_t x, int16_t y, uint8_t idx, uint16_t col) {
    switch (idx) {
        case 0: // Mode Out (Pair icon ⚇)
            canvas.drawCircle(x + 2, y + 4, 2, col);
            canvas.drawCircle(x + 6, y + 4, 2, col);
            canvas.drawFastHLine(x + 4, y + 4, 1, col);
            break;
        case 1: // ⇄ Routing
            canvas.drawFastHLine(x, y + 2, 7, col);
            canvas.drawPixel(x + 6, y + 1, col);
            canvas.drawPixel(x + 6, y + 3, col);
            canvas.drawFastHLine(x + 2, y + 6, 7, col);
            canvas.drawPixel(x + 2, y + 5, col);
            canvas.drawPixel(x + 2, y + 7, col);
            break;
        case 2: // ∿ Crossover Curve
            canvas.drawPixel(x, y + 7, col);
            canvas.drawPixel(x + 1, y + 6, col);
            canvas.drawPixel(x + 2, y + 3, col);
            canvas.drawPixel(x + 3, y + 1, col);
            canvas.drawPixel(x + 4, y + 1, col);
            canvas.drawPixel(x + 5, y + 3, col);
            canvas.drawPixel(x + 6, y + 6, col);
            canvas.drawPixel(x + 7, y + 7, col);
            break;
        case 3: // ☷ PEQ Sliders
            canvas.drawFastVLine(x + 1, y, 8, col);
            canvas.drawFastVLine(x + 4, y, 8, col);
            canvas.drawFastVLine(x + 7, y, 8, col);
            canvas.drawFastHLine(x, y + 2, 3, col);
            canvas.drawFastHLine(x + 3, y + 5, 3, col);
            canvas.drawFastHLine(x + 6, y + 3, 3, col);
            break;
        case 4: // ⎍ Limiter
            canvas.drawFastHLine(x, y + 4, 3, col);
            canvas.drawFastVLine(x + 2, y + 2, 3, col);
            canvas.drawFastHLine(x + 2, y + 2, 4, col);
            canvas.drawFastVLine(x + 6, y + 2, 5, col);
            canvas.drawFastHLine(x + 6, y + 7, 3, col);
            break;
        case 5: // ◷ Delay Clock
            canvas.drawCircle(x + 4, y + 4, 4, col);
            canvas.drawFastVLine(x + 4, y + 2, 3, col);
            canvas.drawFastHLine(x + 4, y + 4, 3, col);
            break;
        case 6: // ⊘ Polarity Phase
            canvas.drawCircle(x + 4, y + 4, 4, col);
            canvas.drawLine(x + 2, y + 6, x + 6, y + 2, col);
            break;
        case 7: // 🔖 Preset Bookmark
            canvas.drawRect(x + 1, y, 6, 8, col);
            canvas.drawPixel(x + 4, y + 5, COLOR_BG);
            break;
        case 8: // ☼ Setup Sun/Gear
            canvas.drawCircle(x + 4, y + 4, 2, col);
            canvas.drawFastVLine(x + 4, y, 2, col);
            canvas.drawFastVLine(x + 4, y + 7, 2, col);
            canvas.drawFastHLine(x, y + 4, 2, col);
            canvas.drawFastHLine(x + 7, y + 4, 2, col);
            break;
        case 9: { // Pink Noise: gelombang acak
            static const int8_t ny[9] = {4, 1, 6, 2, 7, 3, 5, 0, 4};
            for (int k = 0; k < 8; k++) canvas.drawLine(x + k, y + ny[k], x + k + 1, y + ny[k + 1], col);
            break;
        }
        case 10: // Tentang: lingkaran "i"
            canvas.drawCircle(x + 4, y + 4, 4, col);
            canvas.drawPixel(x + 4, y + 2, col);
            canvas.drawFastVLine(x + 4, y + 4, 3, col);
            break;
    }
}

void TftDisplay::renderHeaderBar(const char* title, const char* rightTag, uint16_t titleCol, bool showBackArrow) {
    drawGradientBar(0, 12, COLOR_HDR_LEFT, COLOR_HDR_RIGHT);
    if (showBackArrow) {
        drawArrowBack(4, 3, COLOR_CYAN);
    }
    canvas.setTextSize(1);
    canvas.setTextColor(titleCol);
    canvas.setCursor(showBackArrow ? 14 : 4, 2);
    canvas.print(title);

    if (rightTag && strlen(rightTag) > 0) {
        canvas.setTextColor(RGB(200, 180, 255));
        int16_t tagLen = strlen(rightTag);
        canvas.setCursor(156 - tagLen * 6, 2);
        canvas.print(rightTag);
    }
}

void TftDisplay::renderFooterBar(const char* hint1, const char* hint2, const char* hint3) {
    canvas.fillRect(0, 116, 160, 12, COLOR_FOOTER_BG);
    canvas.drawFastHLine(0, 116, 160, blend565(COLOR_HDR_RIGHT, COLOR_BG, 160));
    canvas.setTextSize(1);

    if (hint1 && strlen(hint1) > 0) {
        canvas.setTextColor(COLOR_CYAN);
        canvas.setCursor(2, 119);
        canvas.print(hint1);
    }
    if (hint2 && strlen(hint2) > 0) {
        canvas.setTextColor(COLOR_CH_LOW);
        int16_t len2 = strlen(hint2);
        int16_t x2 = 80 - (len2 * 6) / 2;
        if (x2 < 50) x2 = 50;
        canvas.setCursor(x2, 119);
        canvas.print(hint2);
    }
    if (hint3 && strlen(hint3) > 0) {
        canvas.setTextColor(COLOR_CH_INB);
        int16_t len3 = strlen(hint3);
        int16_t x3 = 158 - (len3 * 6);
        if (x3 < 112) x3 = 112;
        canvas.setCursor(x3, 119);
        canvas.print(hint3);
    }
}

// ============================================================================
// 1. LAYAR UTAMA (HOME) — PERSIS GAMBAR 1
// ============================================================================
void TftDisplay::renderHomeScreen() {
    const DspPreset& cfg = dspEngine.getConfig();
    VuMeterData m = dspEngine.getMeterData();
    uint32_t now = millis();

    // 1. Header gradien biru -> ungu: [P01] Nama preset ... [M1] WiFi CPU%
    drawGradientBar(0, 12, COLOR_HDR_LEFT, COLOR_HDR_RIGHT);
    canvas.setTextSize(1);
    if (_screenLocked) {
        canvas.fillRoundRect(2, 2, 28, 9, 2, COLOR_ALERT_RED);
        canvas.setTextColor(COLOR_WHITE);
        canvas.setCursor(5, 3);
        canvas.print("LOCK");
    } else {
        canvas.fillRoundRect(2, 2, 26, 9, 2, COLOR_CYAN);
        canvas.setTextColor(COLOR_BG);
        canvas.setCursor(4, 3);
        canvas.printf("P%02d", storageManager.getCurrentSlot());
    }

    if (_toneOn && ((now / 500) % 2 == 0)) {
        // Generator sinyal aktif: badge berkedip menggantikan nama preset
        canvas.fillRoundRect(33, 2, 36, 9, 2, COLOR_MAGENTA);
        canvas.setTextColor(COLOR_WHITE);
        canvas.setCursor(36, 3);
        canvas.print(_toneType == 1 ? "NOISE" : "SINE");
    } else {
        char nm[11];
        strncpy(nm, cfg.name, 10);
        nm[10] = '\0';
        canvas.setTextColor(COLOR_WHITE);
        canvas.setCursor(33, 3);
        canvas.print(nm);
    }

    canvas.fillRoundRect(98, 2, 16, 9, 2, COLOR_CH_LOW);
    canvas.setTextColor(COLOR_BG);
    canvas.setCursor(100, 3);
    canvas.print(cfg.setup.out_mode == 0 ? "M1" : "M2");

    drawWifiIcon(118, 3, (cfg.setup.wifi_mode != DSP_WIFI_OFF) ? COLOR_WHITE : COLOR_GRAY);
    int cpu = (int)m.cpu_usage_pct;
    canvas.setTextColor(cpu < 50 ? COLOR_METER_GRN : (cpu < 80 ? COLOR_CH_LOW : COLOR_METER_RED));
    canvas.setCursor(134, 3);
    canvas.printf("%2d%%", cpu);

    // 2. Enam kartu kanal berwarna dengan meter LED bersegmen
    static const char* chNames[6] = {"InA", "InB", "O1", "O2", "O3", "O4"};
    const uint16_t chColors[6] = {COLOR_CH_INA, COLOR_CH_INB, COLOR_CH_SUB, COLOR_CH_LOW, COLOR_CH_MID, COLOR_CH_HIGH};
    const int SEGS = 15;          // 15 segmen x 4 dB = -60..0 dBFS
    const int16_t segBottom = 85; // tepi bawah segmen terbawah

    // Kelompok INPUT (2 kartu) dan OUTPUT (4 kartu) dipisah garis
    static const int16_t colX[6] = {1, 27, 57, 83, 109, 135};
    for (int16_t yy = 16; yy < 112; yy += 4) canvas.drawFastVLine(54, yy, 2, RGB(60, 70, 100));

    for (int i = 0; i < 6; i++) {
        int16_t cx = colX[i];
        uint16_t col = chColors[i];
        bool isSel = !_screenLocked && (_homeSelectedCh == i); // terkunci: tidak ada kanal yang dipilih

        float db, gain;
        bool mute, lim = false;
        if (i < 2) {
            db = m.in_peak_db[i];
            gain = cfg.in[i].gain_db;
            mute = cfg.in[i].mute;
        } else {
            int o = i - 2;
            db = m.out_peak_db[o];
            gain = cfg.out[o].gain_db;
            mute = cfg.out[o].mute || cfg.master_mute;
            lim = m.limiter_active[o];
        }

        // Peak hold 1 detik lalu turun perlahan
        if (db >= _peakHoldDb[i]) {
            _peakHoldDb[i] = db;
            _peakHoldTime[i] = now;
        } else if (now - _peakHoldTime[i] > 1000) {
            _peakHoldDb[i] -= 1.5f;
            if (_peakHoldDb[i] < -60.0f) _peakHoldDb[i] = -60.0f;
        }

        // Kartu kanal: latar diwarnai tipis sesuai warna kanal, bingkai menyala bila dipilih
        canvas.fillRoundRect(cx, 14, 24, 100, 4, blend565(col, COLOR_BG, isSel ? 40 : 20));
        if (isSel) {
            uint16_t frame = _inEditMode ? COLOR_METER_GRN : col;
            canvas.drawRoundRect(cx, 14, 24, 100, 4, frame);
            canvas.drawRoundRect(cx + 1, 15, 22, 98, 3, blend565(frame, COLOR_BG, 90));
        }

        // Badge atas: MUTE (merah) / LIM (kuning)
        if (mute) {
            canvas.fillRoundRect(cx + 2, 17, 20, 8, 2, COLOR_MUTE_BADGE);
            canvas.setTextColor(COLOR_WHITE);
            canvas.setCursor(cx + 3, 17);
            canvas.print("MUT");
        } else if (lim) {
            canvas.fillRoundRect(cx + 2, 17, 20, 8, 2, COLOR_LIM_BADGE);
            canvas.setTextColor(COLOR_BG);
            canvas.setCursor(cx + 3, 17);
            canvas.print("LIM");
        } else {
            // Angka level puncak (dBFS) di atas meter
            char pk[6];
            if (_peakHoldDb[i] <= -59.5f) snprintf(pk, sizeof(pk), "--");
            else snprintf(pk, sizeof(pk), "%d", (int)lroundf(_peakHoldDb[i]));
            canvas.setTextColor(_peakHoldDb[i] > -3.0f ? COLOR_METER_RED : (_peakHoldDb[i] > -12.0f ? COLOR_METER_YEL : blend565(col, COLOR_BG, 170)));
            canvas.setCursor(cx + 12 - (int16_t)strlen(pk) * 3, 17);
            canvas.print(pk);
        }

        // Meter LED: bawah = warna kanal, -12 dB kuning, -4 dB oranye, 0 dB merah
        int16_t bx = cx + 6;
        int holdSeg = (int)((_peakHoldDb[i] + 60.0f) / 4.0f) - 1;
        for (int k = 0; k < SEGS; k++) {
            uint16_t segCol = (k >= 14) ? COLOR_METER_RED : (k >= 13) ? COLOR_ORANGE : (k >= 11) ? COLOR_METER_YEL : col;
            bool lit = !mute && (db > -60.0f + k * 4.0f);
            int16_t sy = segBottom - (k + 1) * 4 + 1;
            uint16_t c = lit ? segCol : blend565(mute ? COLOR_MUTE_BADGE : segCol, COLOR_BG, 40);
            if (!mute && k == holdSeg && _peakHoldDb[i] > -56.0f) c = COLOR_WHITE;
            canvas.fillRect(bx, sy, 12, 3, c);
        }

        // Label kanal berbentuk pill
        int16_t nameLen = strlen(chNames[i]);
        if (isSel) {
            canvas.fillRoundRect(cx + 1, 89, 22, 10, 3, col);
            canvas.setTextColor(COLOR_BG);
        } else {
            canvas.drawRoundRect(cx + 1, 89, 22, 10, 3, col);
            canvas.setTextColor(col);
        }
        canvas.setCursor(cx + 12 - (nameLen * 6) / 2, 90);
        canvas.print(chNames[i]);

        // Gain kanal (maks 4 karakter agar muat di kartu)
        char gBuf[8];
        if (fabsf(gain) < 0.05f) snprintf(gBuf, sizeof(gBuf), "0.0");
        else if (fabsf(gain) >= 9.95f) snprintf(gBuf, sizeof(gBuf), "%+d", (int)lroundf(gain));
        else snprintf(gBuf, sizeof(gBuf), "%+.1f", gain);
        canvas.setTextColor(isSel ? (_inEditMode ? COLOR_METER_GRN : COLOR_WHITE) : (_screenLocked ? COLOR_DARK_GRAY : COLOR_GRAY));
        canvas.setCursor(cx + 12 - ((int16_t)strlen(gBuf) * 6) / 2, 103);
        canvas.print(gBuf);
    }

    // 3. Footer status: [SHAWIR]  petunjuk / gembok  [jam] uptime  — tampil juga saat terkunci
    canvas.fillRect(0, 116, 160, 12, COLOR_FOOTER_BG);
    canvas.drawFastHLine(0, 116, 160, blend565(_screenLocked ? COLOR_ALERT_RED : COLOR_HDR_RIGHT, COLOR_BG, 160));

    canvas.setTextColor(COLOR_ORANGE);
    canvas.setCursor(2, 119);
    canvas.print("SHAWIR");

    if (_screenLocked) {
        // Gembok + cara membuka
        canvas.drawRoundRect(46, 118, 7, 6, 2, COLOR_MUTE_BADGE);
        canvas.fillRect(45, 121, 9, 6, COLOR_MUTE_BADGE);
        canvas.setTextColor(COLOR_MUTE_BADGE);
        canvas.setCursor(57, 119);
        canvas.print("K0 4dtk");
    } else {
        const char* hint = _inEditMode ? "SW:OK" : "K0:Menu";
        canvas.setTextColor(_inEditMode ? COLOR_METER_GRN : COLOR_CYAN);
        canvas.setCursor(74 - (int16_t)strlen(hint) * 3, 119);
        canvas.print(hint);
    }

    // Uptime jam:menit:detik (jam bisa > 99)
    uint32_t up = (uint32_t)(esp_timer_get_time() / 1000000ULL);
    char upBuf[12];
    snprintf(upBuf, sizeof(upBuf), "%lu:%02lu:%02lu",
             (unsigned long)(up / 3600), (unsigned long)((up / 60) % 60), (unsigned long)(up % 60));
    int16_t ux = 158 - (int16_t)strlen(upBuf) * 6;
    // Ikon jam kecil
    canvas.drawCircle(ux - 6, 122, 3, COLOR_GRAY);
    canvas.drawFastVLine(ux - 6, 120, 3, COLOR_GRAY);
    canvas.drawFastHLine(ux - 6, 122, 2, COLOR_GRAY);
    canvas.setTextColor(COLOR_WHITE);
    canvas.setCursor(ux, 119);
    canvas.print(upBuf);
}

// ============================================================================
// 2. LAYAR ROUTING & GAIN — PERSIS GAMBAR 2
// ============================================================================
void TftDisplay::renderRoutingScreen() {
    renderHeaderBar("Routing & Gain", "dB", COLOR_WHITE, true);
    const DspPreset& cfg = dspEngine.getConfig();
    const char* rowNames[6]  = {"In A", "In B", "Out 1", "Out 2", "Out 3", "Out 4"};
    const uint16_t rowColors[6] = {COLOR_CH_INA, COLOR_CH_INB, COLOR_CH_SUB, COLOR_CH_LOW, COLOR_CH_MID, COLOR_CH_HIGH};
    const char* srcLabels[4] = {"A", "B", "A+B", "OFF"};

    for (int r = 0; r < 6; r++) {
        int16_t y = 14 + r * 17;
        bool sel = (_routingRow == r);
        bool editing = sel && _inEditMode;
        uint16_t col = rowColors[r];
        drawRow(y, 16, col, rowNames[r], "", sel, editing);

        // Sumber sinyal (pill)
        bool isOff = (r >= 2 && cfg.out[r - 2].source == ROUTING_OFF);
        const char* src = (r == 0) ? "ADC-L" : (r == 1) ? "ADC-R" : srcLabels[cfg.out[r - 2].source & 3];
        canvas.fillRoundRect(46, y + 3, 32, 10, 3, editing ? COLOR_METER_GRN : (isOff ? COLOR_DARK_GRAY : blend565(col, COLOR_BG, 110)));
        canvas.setTextColor(editing ? COLOR_BG : COLOR_WHITE);
        canvas.setCursor(62 - (int16_t)strlen(src) * 3, y + 4);
        canvas.print(src);

        // Bar gain -60..+12 dB
        float gain = (r < 2) ? cfg.in[r].gain_db : cfg.out[r - 2].gain_db;
        canvas.fillRoundRect(82, y + 6, 34, 4, 2, COLOR_METER_BG);
        if (!isOff) {
            float g = (gain + 60.0f) / 72.0f;
            if (g < 0.0f) g = 0.0f;
            if (g > 1.0f) g = 1.0f;
            int16_t w = (int16_t)(34 * g);
            if (w > 0) canvas.fillRoundRect(82, y + 6, w, 4, 2, col);
        }
        canvas.setTextColor(isOff ? COLOR_DARK_GRAY : COLOR_WHITE);
        canvas.setCursor(119, y + 4);
        if (fabsf(gain) >= 9.95f) canvas.printf("%+d", (int)lroundf(gain));
        else canvas.printf("%+.1f", gain);

        // Mute
        bool muted = (r < 2) ? cfg.in[r].mute : (cfg.out[r - 2].mute || cfg.master_mute);
        canvas.fillRoundRect(145, y + 3, 11, 10, 2, muted ? COLOR_MUTE_BADGE : COLOR_METER_BG);
        canvas.setTextColor(muted ? COLOR_WHITE : COLOR_DARK_GRAY);
        canvas.setCursor(148, y + 4);
        canvas.print("M");
    }
    renderFooterBar(_inEditMode ? "O:Sumber" : "O:Pilih", _inEditMode ? "SW:OK" : "SW:Sumber", "K0:Back");
}

// ============================================================================
// 3. LAYAR MENU UTAMA — GRID 2 KOLOM DENGAN SCROLLING 9 ITEM
// ============================================================================
void TftDisplay::renderMainMenu() {
    const int N = 11;
    char indexTag[8];
    snprintf(indexTag, sizeof(indexTag), "%d/%d", _menuIndex + 1, N);
    renderHeaderBar("Menu", indexTag, COLOR_WHITE, true);

    const char* titles[N]    = {"Mode Out", "Routing", "Crossover", "PEQ", "Limiter", "Delay",
                                "Polarity", "Preset", "Setup", "PinkNoise", "Tentang"};
    // Maks 9 karakter agar muat di kartu 76 px
    const char* subTitles[N] = {"Mode 1/2", "Gain&Rute", "HPF & LPF", "Equalizer", "Proteksi",
                                "Penundaan", "0/180 deg", "10 Slot", "Sistem", "Tes suara", "Info alat"};
    const uint16_t colors[N] = {COLOR_CYAN, COLOR_CH_INA, COLOR_CH_SUB, COLOR_CH_INB, COLOR_CH_LOW, COLOR_CH_HIGH,
                                COLOR_CH_MID, COLOR_ORANGE, RGB(200, 210, 230), COLOR_MAGENTA, RGB(120, 200, 255)};

    const int16_t cardW = 76, cardH = 23, yStart = 14;
    const int totalRows = (N + 1) / 2;
    int scrollRow = (_menuIndex / 2) - 3;              // baris terpilih tetap terlihat (4 baris tampil)
    if (scrollRow < 0) scrollRow = 0;
    if (scrollRow > totalRows - 4) scrollRow = totalRows - 4;

    for (int i = 0; i < N; i++) {
        int16_t row = (i / 2) - scrollRow;
        if (row < 0 || row >= 4) continue;
        int16_t x = 2 + (i % 2) * 80;
        int16_t y = yStart + row * 25;
        bool isSel = (_menuIndex == i);
        uint16_t col = colors[i];

        if (isSel) {
            canvas.fillRoundRect(x, y, cardW, cardH, 4, blend565(col, COLOR_BG, 70));
            canvas.drawRoundRect(x, y, cardW, cardH, 4, col);
        } else {
            canvas.fillRoundRect(x, y, cardW, cardH, 4, COLOR_CARD_BG);
            canvas.drawRoundRect(x, y, cardW, cardH, 4, blend565(col, COLOR_BG, 70));
        }
        // Strip warna di kiri kartu
        canvas.fillRoundRect(x + 2, y + 3, 3, cardH - 6, 1, col);

        drawMenuIcon(x + 8, y + 7, i, isSel ? COLOR_WHITE : col);

        canvas.setTextSize(1);
        canvas.setTextColor(isSel ? COLOR_WHITE : col);
        canvas.setCursor(x + 20, y + 3);
        canvas.print(titles[i]);
        canvas.setTextColor(isSel ? blend565(COLOR_WHITE, col, 160) : COLOR_GRAY);
        canvas.setCursor(x + 20, y + 13);
        canvas.print(subTitles[i]);
    }

    renderFooterBar("O:Pilih", "SW:Buka", "K0:Home");
}

// ============================================================================
// 3B. LAYAR PILIHAN MODE OUTPUT (MODE 1: PAIR VS MODE 2: INDIVIDUAL)
// ============================================================================
void TftDisplay::renderModeSelectScreen() {
    renderHeaderBar("Mode Output", "", COLOR_WHITE, true);
    const DspPreset& cfg = dspEngine.getConfig();
    const char* titles[2] = {"MODE 1  PAIR", "MODE 2  4-WAY"};
    const char* line1[2]  = {"Out 1-2 & 3-4 terhubung", "Out 1..4 mandiri"};
    const char* line2[2]  = {"Stereo Sub + Mid/High", "Sistem 3-Way / 4-Way"};
    const uint16_t cols[2] = {COLOR_CYAN, COLOR_CH_INB};

    for (int i = 0; i < 2; i++) {
        int16_t y = 15 + i * 50;
        bool sel = (_modeOptionSel == i);
        bool act = (cfg.setup.out_mode == i);
        uint16_t c = cols[i];
        canvas.fillRoundRect(2, y, 156, 46, 5, sel ? blend565(c, COLOR_BG, 50) : COLOR_CARD_BG);
        canvas.drawRoundRect(2, y, 156, 46, 5, sel ? c : COLOR_CARD_BORDER);
        canvas.fillRoundRect(5, y + 4, 3, 38, 1, c);
        canvas.setTextColor(sel ? COLOR_WHITE : c);
        canvas.setCursor(12, y + 5);
        canvas.print(titles[i]);
        if (act) {
            canvas.fillRoundRect(118, y + 4, 36, 10, 3, COLOR_METER_GRN);
            canvas.setTextColor(COLOR_BG);
            canvas.setCursor(121, y + 5);
            canvas.print("AKTIF");
        }
        canvas.setTextColor(COLOR_GRAY);
        canvas.setCursor(12, y + 19);
        canvas.print(line1[i]);
        canvas.setTextColor(blend565(COLOR_WHITE, c, 90));
        canvas.setCursor(12, y + 31);
        canvas.print(line2[i]);
    }
    renderFooterBar("O:Pilih", "SW:Pakai", "K0:Back");
}

// ============================================================================
// 4. LAYAR CROSSOVER LENGKAP — HPF & LPF INDIVIDUAL DENGAN TYPE & SLOPE
// ============================================================================
// Slope yang valid per tipe filter (sesuai CrossoverCascade::configure)
static int validSlopes(uint8_t type, const uint8_t** list) {
    static const uint8_t bw[6]  = {6, 12, 18, 24, 36, 48};
    static const uint8_t lr[4]  = {12, 24, 36, 48};
    static const uint8_t bes[3] = {12, 18, 24};
    if (type == FILTER_LINKWITZ_RILEY) { *list = lr; return 4; }
    if (type == FILTER_BESSEL) { *list = bes; return 3; }
    *list = bw;
    return 6;
}
// Geser slope ke nilai valid terdekat (dipakai saat tipe filter diganti)
static uint8_t fixSlope(uint8_t type, uint8_t slope) {
    const uint8_t* l;
    int n = validSlopes(type, &l);
    uint8_t best = l[0];
    for (int i = 0; i < n; i++) if (abs((int)l[i] - (int)slope) < abs((int)best - (int)slope)) best = l[i];
    return best;
}

#define COLOR_HPF COLOR_CYAN
#define COLOR_LPF COLOR_ORANGE

// Kurva crossover (HPF x LPF) dengan area terisi dan penanda frekuensi potong
static void drawXoverCurve(const OutputChannelConfig& oc, int highlight, int16_t gx, int16_t gy, int16_t gw, int16_t gh) {
    canvas.fillRoundRect(gx, gy, gw, gh, 3, COLOR_METER_BG);
    canvas.drawRoundRect(gx, gy, gw, gh, 3, COLOR_CARD_BORDER);
    const float decades[3] = {100.0f, 1000.0f, 10000.0f};
    for (int d = 0; d < 3; d++) {
        int16_t x = gx + 1 + (int16_t)(log10f(decades[d] / 20.0f) / 3.0f * (gw - 2));
        canvas.drawFastVLine(x, gy + 1, gh - 2, RGB(22, 32, 52));
    }
    const float fs = 48000.0f;
    CrossoverCascade hpf, lpf;
    hpf.configure(true, oc.hpf.enabled, oc.hpf.freq, fs, oc.hpf.type, oc.hpf.slope);
    lpf.configure(false, oc.lpf.enabled, oc.lpf.freq, fs, oc.lpf.type, oc.lpf.slope);

    // 0 dB di 1/4 tinggi dari atas, -40 dB di dasar
    int16_t top = gy + 3, bottom = gy + gh - 3;
    int16_t zeroY = top + (bottom - top) / 6;
    canvas.drawFastHLine(gx + 1, zeroY, gw - 2, RGB(40, 55, 80));
    const uint16_t fillCol = blend565(COLOR_CH_MID, COLOR_METER_BG, 60);
    int16_t prevX = -1, prevY = 0;
    for (int16_t px = 0; px <= gw - 3; px += 2) {
        float f = 20.0f * powf(1000.0f, (float)px / (float)(gw - 3));
        float mag = hpf.getMagnitudeDb(f, fs) + lpf.getMagnitudeDb(f, fs);
        if (isnan(mag) || isinf(mag) || mag < -40.0f) mag = -40.0f;
        if (mag > 3.0f) mag = 3.0f;
        int16_t y = zeroY - (int16_t)(mag / 40.0f * (float)(bottom - zeroY)); // 0 dB = zeroY, -40 dB = dasar
        if (y < top) y = top;
        if (y > bottom) y = bottom;
        int16_t x = gx + 1 + px;
        canvas.drawFastVLine(x, y, bottom - y + 1, fillCol);
        canvas.drawFastVLine(x + 1, y, bottom - y + 1, fillCol);
        if (prevX >= 0) canvas.drawLine(prevX, prevY, x, y, COLOR_CH_MID);
        prevX = x;
        prevY = y;
    }
    // Penanda frekuensi potong
    const XoverFilterConfig* fl[2] = {&oc.hpf, &oc.lpf};
    const uint16_t fc[2] = {COLOR_HPF, COLOR_LPF};
    for (int i = 0; i < 2; i++) {
        if (!fl[i]->enabled) continue;
        float f = fl[i]->freq < 20.0f ? 20.0f : fl[i]->freq;
        int16_t x = gx + 1 + (int16_t)(log10f(f / 20.0f) / 3.0f * (gw - 2));
        bool hl = (highlight == i);
        canvas.drawFastVLine(x, top, bottom - top, blend565(fc[i], COLOR_METER_BG, hl ? 200 : 90));
        canvas.fillCircle(x, zeroY + 4, hl ? 4 : 2, fc[i]);
    }
}

void TftDisplay::renderCrossoverScreen() {
    const DspPreset& cfg = dspEngine.getConfig();
    bool pair = (cfg.setup.out_mode == 0);
    int rows = outRowCount(pair);
    if (_xoverCh < 0 || _xoverCh >= rows) _xoverCh = 0;
    static const char* typeShort[3] = {"BW", "LR", "Bessel"};
    static const char* typeLong[3]  = {"Butterworth", "Linkwitz-R", "Bessel"};

    // ---------------- LANGKAH 1: PILIH OUTPUT ----------------
    if (_xoverLevel == 0) {
        renderHeaderBar("Crossover", "Pilih Output", COLOR_WHITE, true);
        int16_t cardH = pair ? 46 : 47;
        for (int r = 0; r < rows; r++) {
            int ch = outRowChannel(pair, r);
            const OutputChannelConfig& oc = cfg.out[ch];
            int16_t x = pair ? 2 : (2 + (r % 2) * 80);
            int16_t w = pair ? 156 : 76;
            int16_t y = pair ? (15 + r * 50) : (15 + (r / 2) * 50);
            bool sel = (_xoverCh == r);
            uint16_t col = outColor(ch);
            char label[12], buf[16];
            outRowLabel(label, sizeof(label), pair, r);

            canvas.fillRoundRect(x, y, w, cardH, 5, sel ? blend565(col, COLOR_BG, 60) : COLOR_CARD_BG);
            canvas.drawRoundRect(x, y, w, cardH, 5, sel ? col : blend565(col, COLOR_BG, 80));
            canvas.fillRoundRect(x + 3, y + 4, 3, cardH - 8, 1, col);
            canvas.setTextColor(sel ? COLOR_WHITE : col);
            canvas.setCursor(x + 10, y + 5);
            canvas.print(label);

            const XoverFilterConfig* fl[2] = {&oc.hpf, &oc.lpf};
            for (int i = 0; i < 2; i++) {
                canvas.setTextColor(fl[i]->enabled ? (i == 0 ? COLOR_HPF : COLOR_LPF) : COLOR_GRAY);
                canvas.setCursor(x + 10, y + 18 + i * 12);
                if (fl[i]->enabled) {
                    // format ringkas agar muat di kartu 76 px: 80Hz / 2.5k
                    if (fl[i]->freq >= 1000.0f) snprintf(buf, sizeof(buf), "%.1fk", fl[i]->freq / 1000.0f);
                    else snprintf(buf, sizeof(buf), "%dHz", (int)lroundf(fl[i]->freq));
                    canvas.printf("%s %s", i == 0 ? "HP" : "LP", buf);
                } else {
                    canvas.print(i == 0 ? "HP OFF" : "LP OFF");
                }
            }
        }
        renderFooterBar("O:Output", "SW:Buka", "K0:Menu");
        return;
    }

    int ch = outRowChannel(pair, _xoverCh);
    const OutputChannelConfig& oc = cfg.out[ch];
    char label[12], hdr[24];
    outRowLabel(label, sizeof(label), pair, _xoverCh);

    // ---------------- LANGKAH 2: PILIH HPF / LPF ----------------
    if (_xoverLevel == 1) {
        snprintf(hdr, sizeof(hdr), "XO %s", label);
        renderHeaderBar(hdr, "HPF / LPF", outColor(ch), true);
        drawXoverCurve(oc, _xoverFilter, 2, 14, 156, 56);

        const XoverFilterConfig* fl[2] = {&oc.hpf, &oc.lpf};
        const char* names[2] = {"HPF", "LPF"};
        const uint16_t fc[2] = {COLOR_HPF, COLOR_LPF};
        for (int i = 0; i < 2; i++) {
            int16_t x = 2 + i * 80;
            bool sel = (_xoverFilter == i);
            const XoverFilterConfig& f = *fl[i];
            char buf[16];
            canvas.fillRoundRect(x, 73, 76, 41, 5, sel ? blend565(fc[i], COLOR_BG, 55) : COLOR_CARD_BG);
            canvas.drawRoundRect(x, 73, 76, 41, 5, sel ? fc[i] : COLOR_CARD_BORDER);
            canvas.setTextColor(sel ? COLOR_WHITE : fc[i]);
            canvas.setCursor(x + 6, 77);
            canvas.print(names[i]);
            canvas.fillRoundRect(x + 46, 76, 26, 10, 3, f.enabled ? COLOR_METER_GRN : COLOR_DARK_GRAY);
            canvas.setTextColor(f.enabled ? COLOR_BG : COLOR_WHITE);
            canvas.setCursor(x + (f.enabled ? 53 : 50), 77);
            canvas.print(f.enabled ? "ON" : "OFF");
            fmtFreq(buf, sizeof(buf), f.freq);
            canvas.setTextColor(f.enabled ? COLOR_WHITE : COLOR_GRAY);
            canvas.setCursor(x + 6, 90);
            canvas.print(buf);
            canvas.setTextColor(f.enabled ? blend565(COLOR_WHITE, fc[i], 120) : COLOR_DARK_GRAY);
            canvas.setCursor(x + 6, 102);
            canvas.printf("%s %ddB", typeShort[f.type % 3], f.slope);
        }
        renderFooterBar("O:Pilih", "SW:Edit", "K0:Back");
        return;
    }

    // ---------------- LANGKAH 3: EDIT FILTER ----------------
    const XoverFilterConfig& f = (_xoverFilter == 0) ? oc.hpf : oc.lpf;
    uint16_t fcol = (_xoverFilter == 0) ? COLOR_HPF : COLOR_LPF;
    snprintf(hdr, sizeof(hdr), "%s %s", label, _xoverFilter == 0 ? "HPF" : "LPF");
    renderHeaderBar(hdr, "", outColor(ch), true);
    drawXoverCurve(oc, _xoverFilter, 2, 14, 156, 30);

    char vals[4][16];
    snprintf(vals[0], sizeof(vals[0]), "%s", f.enabled ? "ON" : "OFF");
    fmtFreq(vals[1], sizeof(vals[1]), f.freq);
    snprintf(vals[2], sizeof(vals[2]), "%s", typeLong[f.type % 3]);
    snprintf(vals[3], sizeof(vals[3]), "%d dB/okt", f.slope);
    const char* labels[4] = {"Status", "Frekuensi", "Tipe", "Slope"};
    for (int r = 0; r < 4; r++) {
        bool sel = (_xoverEditField == r);
        uint16_t vcol = (r == 0) ? (f.enabled ? COLOR_METER_GRN : COLOR_GRAY) : 0;
        drawRow(47 + r * 17, 15, fcol, labels[r], vals[r], sel, sel && _inEditMode, r > 0 && !f.enabled, vcol);
    }
    if (_inEditMode) renderFooterBar("O:Ubah", "SW:OK", "K0:Batal");
    else renderFooterBar("O:Pilih", _xoverEditField == 0 ? "SW:ON/OFF" : "SW:Ubah", "K0:Back");
}

// Warna per band PEQ (1..8)
static const uint16_t kBandColors[8] = {
    RGB(255, 90, 90), RGB(255, 140, 0), RGB(255, 210, 0), RGB(60, 220, 110),
    RGB(0, 214, 190), RGB(60, 170, 255), RGB(176, 120, 255), RGB(255, 64, 200)};

static bool peqBandActive(const PeqBandConfig& p) { return p.enabled && !p.bypass; }
// Band benar-benar mengubah suara? (aktif DAN gain bukan 0 dB, atau tipe Notch)
static bool peqBandEffective(const PeqBandConfig& p) {
    return peqBandActive(p) && (p.type == PEQ_NOTCH || fabsf(p.gain_db) >= 0.05f);
}
// Status yang jujur: AKTIF hanya bila band memang mengubah suara
static const char* peqStatusText(const PeqBandConfig& p) {
    if (!p.enabled) return "OFF";
    if (p.bypass) return "BYPASS";
    return peqBandEffective(p) ? "AKTIF" : "FLAT";
}
static uint16_t peqStatusColor(const PeqBandConfig& p) {
    if (!p.enabled) return COLOR_GRAY;
    if (p.bypass) return COLOR_ORANGE;
    return peqBandEffective(p) ? COLOR_METER_GRN : COLOR_CH_HIGH;
}

// Kurva respons PEQ + titik band (dipakai langkah 2 & 3)
static void drawPeqCurve(const PeqBandConfig* bands, int numBands, int selBand,
                         int16_t gx, int16_t gy, int16_t gw, int16_t gh) {
    canvas.fillRoundRect(gx, gy, gw, gh, 3, COLOR_METER_BG);
    canvas.drawRoundRect(gx, gy, gw, gh, 3, COLOR_CARD_BORDER);
    const float decades[3] = {100.0f, 1000.0f, 10000.0f};
    for (int d = 0; d < 3; d++) {
        int16_t x = gx + 1 + (int16_t)(log10f(decades[d] / 20.0f) / 3.0f * (gw - 2));
        canvas.drawFastVLine(x, gy + 1, gh - 2, RGB(22, 32, 52));
    }
    int16_t zeroY = gy + gh / 2;
    for (int x = gx + 2; x < gx + gw - 2; x += 4) canvas.drawFastHLine(x, zeroY, 2, RGB(40, 55, 80));

    const float fs = 48000.0f;
    Biquad bqs[8];
    bool any = false;
    for (int b = 0; b < numBands; b++) {
        const PeqBandConfig& p = bands[b];
        if (!peqBandActive(p)) continue;
        any = true;
        if (p.type == PEQ_LOW_SHELF) bqs[b].setLowShelf(p.freq, fs, p.gain_db, p.q);
        else if (p.type == PEQ_HIGH_SHELF) bqs[b].setHighShelf(p.freq, fs, p.gain_db, p.q);
        else if (p.type == PEQ_NOTCH) bqs[b].setNotch(p.freq, fs, p.q);
        else bqs[b].setPeaking(p.freq, fs, p.gain_db, p.q);
    }

    const float range = (float)(gh / 2 - 3);           // +-15 dB penuh tinggi grafik
    const uint16_t lineCol = COLOR_CYAN, fillCol = blend565(COLOR_CYAN, COLOR_METER_BG, 55);
    int16_t prevX = -1, prevY = zeroY;
    for (int16_t px = 0; px <= gw - 3; px += 2) {
        float totalDb = 0.0f;
        if (any) {
            float f = 20.0f * powf(1000.0f, (float)px / (float)(gw - 3));
            for (int b = 0; b < numBands; b++) {
                if (peqBandActive(bands[b])) totalDb += bqs[b].getMagnitudeDb(f, fs);
            }
            if (isnan(totalDb) || isinf(totalDb)) totalDb = 0.0f;
            if (totalDb < -15.0f) totalDb = -15.0f;
            if (totalDb > 15.0f) totalDb = 15.0f;
        }
        int16_t x = gx + 1 + px;
        int16_t y = zeroY - (int16_t)(totalDb / 15.0f * range);
        // Isi area antara kurva dan garis 0 dB
        if (y != zeroY) {
            canvas.drawFastVLine(x, (y < zeroY) ? y : zeroY, abs(y - zeroY), fillCol);
            canvas.drawFastVLine(x + 1, (y < zeroY) ? y : zeroY, abs(y - zeroY), fillCol);
        }
        if (prevX >= 0) canvas.drawLine(prevX, prevY, x, y, lineCol);
        prevX = x;
        prevY = y;
    }

    // Titik band: aktif = berwarna, mati/bypass = abu-abu, dipilih = besar dengan nomor
    for (int b = 0; b < numBands; b++) {
        const PeqBandConfig& p = bands[b];
        float pf = (p.freq < 20.0f) ? 20.0f : p.freq;
        int16_t nx = gx + 1 + (int16_t)(log10f(pf / 20.0f) / 3.0f * (gw - 2));
        float g = peqBandActive(p) ? p.gain_db : 0.0f;
        if (p.type == PEQ_NOTCH) g = 0.0f;
        if (g < -15.0f) g = -15.0f;
        if (g > 15.0f) g = 15.0f;
        int16_t ny = zeroY - (int16_t)(g / 15.0f * range);
        uint16_t bc = peqBandEffective(p) ? kBandColors[b] : COLOR_DARK_GRAY;
        if (b == selBand) {
            canvas.fillCircle(nx, ny, 5, bc);
            canvas.drawCircle(nx, ny, 6, COLOR_WHITE);
            canvas.setTextColor(COLOR_BG);
            canvas.setCursor(nx - 2, ny - 3);
            canvas.print(b + 1);
        } else {
            canvas.fillCircle(nx, ny, 2, bc);
        }
    }
}

void TftDisplay::renderPeqScreen() {
    const DspPreset& cfg = dspEngine.getConfig();
    bool isPairMode = (cfg.setup.out_mode == 0);
    int maxTargets = isPairMode ? 4 : 6;
    if (_peqTarget < 0) _peqTarget = 0;
    if (_peqTarget >= maxTargets) _peqTarget = maxTargets - 1;

    static const char* pairNames[4] = {"IN A", "IN B", "OUT 1-2", "OUT 3-4"};
    static const char* indNames[6]  = {"IN A", "IN B", "OUT 1", "OUT 2", "OUT 3", "OUT 4"};
    const uint16_t pairCols[4] = {COLOR_CH_INA, COLOR_CH_INB, COLOR_CH_SUB, COLOR_CH_MID};
    const uint16_t indCols[6]  = {COLOR_CH_INA, COLOR_CH_INB, COLOR_CH_SUB, COLOR_CH_LOW, COLOR_CH_MID, COLOR_CH_HIGH};
    auto targetName = [&](int t) { return isPairMode ? pairNames[t] : indNames[t]; };
    auto targetCol  = [&](int t) { return isPairMode ? pairCols[t] : indCols[t]; };
    auto targetBands = [&](int t, int& n) -> const PeqBandConfig* {
        if (t < 2) { n = 4; return cfg.in[t].peq; }
        n = 8;
        return cfg.out[isPairMode ? (t - 2) * 2 : (t - 2)].peq;
    };

    // ---------------- LANGKAH 1: PILIH KANAL ----------------
    if (_peqLevel == 0) {
        renderHeaderBar("PEQ", "Pilih Kanal", COLOR_WHITE, true);
        for (int t = 0; t < maxTargets; t++) {
            int16_t x = 2 + (t % 2) * 80;
            int16_t y = 15 + (t / 2) * 33;
            bool isSel = (_peqTarget == t);
            uint16_t col = targetCol(t);
            int n;
            const PeqBandConfig* bands = targetBands(t, n);
            int active = 0;
            for (int b = 0; b < n; b++) if (peqBandEffective(bands[b])) active++;

            canvas.fillRoundRect(x, y, 76, 30, 5, isSel ? blend565(col, COLOR_BG, 60) : COLOR_CARD_BG);
            canvas.drawRoundRect(x, y, 76, 30, 5, isSel ? col : blend565(col, COLOR_BG, 80));
            canvas.fillRoundRect(x + 3, y + 4, 3, 22, 1, col);
            canvas.setTextColor(isSel ? COLOR_WHITE : col);
            canvas.setCursor(x + 10, y + 6);
            canvas.print(targetName(t));
            canvas.setTextColor(active ? COLOR_CH_LOW : COLOR_GRAY);
            canvas.setCursor(x + 10, y + 18);
            if (active) canvas.printf("Aktif: %d", active);
            else canvas.print("Flat");
        }
        renderFooterBar("O:Kanal", "SW:Buka", "K0:Menu");
        return;
    }

    int numBands;
    const PeqBandConfig* bands = targetBands(_peqTarget, numBands);
    if (_peqBand < 0) _peqBand = 0;
    if (_peqBand >= numBands) _peqBand = numBands - 1;
    const PeqBandConfig& p = bands[_peqBand];
    uint16_t bandCol = kBandColors[_peqBand];
    static const char* typeNames[4] = {"Peak", "Low Shelf", "High Shelf", "Notch"};
    const char* status = peqStatusText(p);

    char hdr[24], tag[12], fbuf[16];
    snprintf(hdr, sizeof(hdr), "PEQ %s", targetName(_peqTarget));
    snprintf(tag, sizeof(tag), "Band %d/%d", _peqBand + 1, numBands);
    renderHeaderBar(hdr, tag, targetCol(_peqTarget), true);

    // ---------------- LANGKAH 2: PILIH BAND ----------------
    if (_peqLevel == 1) {
        drawPeqCurve(bands, numBands, _peqBand, 2, 14, 156, 54);

        // Chip nomor band berwarna
        int16_t chipW = (numBands == 8) ? 17 : 36;
        int16_t chipGap = (numBands == 8) ? 19 : 39;
        int16_t x0 = 2 + (156 - (numBands - 1) * chipGap - chipW) / 2;
        for (int b = 0; b < numBands; b++) {
            int16_t x = x0 + b * chipGap;
            bool sel = (b == _peqBand);
            uint16_t bc = peqBandEffective(bands[b]) ? kBandColors[b] : COLOR_DARK_GRAY;
            if (sel) canvas.fillRoundRect(x, 71, chipW, 11, 3, bc);
            else canvas.drawRoundRect(x, 71, chipW, 11, 3, bc);
            canvas.setTextColor(sel ? COLOR_BG : bc);
            canvas.setCursor(x + chipW / 2 - 2, 73);
            canvas.print(b + 1);
        }

        // Ringkasan band terpilih
        canvas.fillRoundRect(2, 85, 156, 29, 4, blend565(bandCol, COLOR_BG, 35));
        canvas.drawRoundRect(2, 85, 156, 29, 4, bandCol);
        canvas.setTextColor(COLOR_WHITE);
        canvas.setCursor(7, 89);
        canvas.printf("Band %d  %s", _peqBand + 1, typeNames[p.type & 3]);
        uint16_t stCol = peqStatusColor(p);
        int16_t sw = (int16_t)strlen(status) * 6 + 6;
        canvas.fillRoundRect(153 - sw, 88, sw, 10, 3, stCol);
        canvas.setTextColor(COLOR_BG);
        canvas.setCursor(156 - sw, 89);
        canvas.print(status);
        fmtFreq(fbuf, sizeof(fbuf), p.freq);
        canvas.setTextColor(blend565(COLOR_WHITE, bandCol, 150));
        canvas.setCursor(7, 102);
        if (p.type == PEQ_NOTCH) canvas.printf("%s  Q %.1f", fbuf, p.q);
        else canvas.printf("%s %+.1fdB Q%.1f", fbuf, p.gain_db, p.q);

        renderFooterBar("O:Band", "SW:Edit", "K0:Kanal");
        return;
    }

    // ---------------- LANGKAH 3: EDIT BAND ----------------
    drawPeqCurve(bands, numBands, _peqBand, 2, 14, 156, 30);
    char vals[5][16];
    fmtFreq(vals[0], sizeof(vals[0]), p.freq);
    if (p.type == PEQ_NOTCH) snprintf(vals[1], sizeof(vals[1]), "-");
    else snprintf(vals[1], sizeof(vals[1]), "%+.1f dB", p.gain_db);
    snprintf(vals[2], sizeof(vals[2]), "%.2f", p.q);
    snprintf(vals[3], sizeof(vals[3]), "%s", typeNames[p.type & 3]);
    snprintf(vals[4], sizeof(vals[4]), "%s", status);
    const char* labels[5] = {"Frekuensi", "Gain", "Q (lebar)", "Tipe", "Status"};
    for (int r = 0; r < 5; r++) {
        bool sel = (_peqEditField == r);
        bool dim = (r == 1 && p.type == PEQ_NOTCH);
        uint16_t vcol = 0;
        if (r == 4) vcol = peqStatusColor(p);
        drawRow(46 + r * 14, 13, bandCol, labels[r], vals[r], sel, sel && _inEditMode, dim, vcol);
    }

    if (_inEditMode) renderFooterBar("O:Ubah", "SW:OK", "K0:Batal");
    else renderFooterBar("O:Pilih", _peqEditField == 4 ? "SW:Ganti" : "SW:Ubah", "K0:Band");
}

// ============================================================================
// 6. LAYAR LAINNYA (LIMITER, DELAY, POLARITY, PRESET, SETUP)
// ============================================================================
void TftDisplay::renderLimiterScreen() {
    renderHeaderBar("Limiter", "Proteksi", COLOR_WHITE, true);
    const DspPreset& cfg = dspEngine.getConfig();
    VuMeterData m = dspEngine.getMeterData();
    bool pair = (cfg.setup.out_mode == 0);

    for (int r = 0; r < outRowCount(pair); r++) {
        int ch = outRowChannel(pair, r);
        int16_t y = 15 + r * 23;
        const LimiterConfig& lim = cfg.out[ch].limiter;
        char label[12], val[16];
        outRowLabel(label, sizeof(label), pair, r);
        if (lim.enabled) snprintf(val, sizeof(val), "%+.1f dB", lim.threshold_db);
        else snprintf(val, sizeof(val), "OFF");
        bool sel = (_subItemIndex == r);
        drawRow(y, 21, outColor(ch), label, val, sel, sel && _inEditMode, !lim.enabled);

        // Meter gain reduction (kuning) di dasar baris
        canvas.fillRect(12, y + 16, 140, 2, COLOR_METER_BG);
        float gr = m.limiter_gr_db[ch];
        if (gr < 0.0f) {
            int16_t gw = (int16_t)((-gr / 20.0f) * 140);
            if (gw > 140) gw = 140;
            canvas.fillRect(12, y + 16, gw, 2, COLOR_LIM_BADGE);
        }
    }
    canvas.setTextColor(COLOR_GRAY);
    canvas.setCursor(80 - 25 * 3, 107);
    canvas.print("Tahan SW = Limiter ON/OFF");
    renderFooterBar(_inEditMode ? "O:Ubah" : "O:Pilih", _inEditMode ? "SW:OK" : "SW:Edit", _inEditMode ? "K0:Batal" : "K0:Back");
}

void TftDisplay::renderDelayScreen() {
    renderHeaderBar("Delay", "Time Align", COLOR_WHITE, true);
    const DspPreset& cfg = dspEngine.getConfig();
    bool pair = (cfg.setup.out_mode == 0);

    for (int r = 0; r < outRowCount(pair); r++) {
        int ch = outRowChannel(pair, r);
        int16_t y = 15 + r * 23;
        const DelayConfig& d = cfg.out[ch].delay;
        float c = 331.3f + 0.606f * d.temp_c;
        char label[12], val[20];
        outRowLabel(label, sizeof(label), pair, r);
        snprintf(val, sizeof(val), "%.2fms %.2fm", d.delay_ms, d.delay_ms * 0.001f * c);
        bool sel = (_subItemIndex == r);
        drawRow(y, 21, outColor(ch), label, val, sel, sel && _inEditMode, false, d.delay_ms > 0.0f ? 0 : COLOR_GRAY);
    }
    canvas.setTextColor(COLOR_GRAY);
    canvas.setCursor(80 - 21 * 3, 107);
    canvas.print("Tahan SW = reset 0 ms");
    renderFooterBar(_inEditMode ? "O:Ubah" : "O:Pilih", _inEditMode ? "SW:OK" : "SW:Edit", _inEditMode ? "K0:Batal" : "K0:Back");
}

// ============================================================================
// LAYAR PINK NOISE / GENERATOR SINYAL UJI
// ============================================================================
void TftDisplay::applyTone() {
    dspEngine.setTestSignal(_toneOn, _toneType, _toneFreq, _toneLevelDb, _toneTarget);
}

void TftDisplay::renderPinkNoiseScreen() {
    renderHeaderBar("Pink Noise", "Sinyal Uji", COLOR_WHITE, true);

    const char* labels[5] = {"Status", "Sinyal", "Level", "Output", "Frekuensi"};
    const uint16_t rowCol[5] = {COLOR_METER_GRN, COLOR_MAGENTA, COLOR_CH_LOW, COLOR_CH_HIGH, COLOR_CH_INB};
    for (int r = 0; r < 5; r++) {
        int16_t y = 15 + r * 20;
        bool isSel = (_subItemIndex == r);
        bool editing = isSel && _inEditMode;
        bool disabled = (r == 4 && _toneType == 1); // frekuensi hanya untuk sine

        canvas.fillRoundRect(2, y, 156, 18, 4, isSel ? blend565(rowCol[r], COLOR_BG, 50) : COLOR_CARD_BG);
        canvas.drawRoundRect(2, y, 156, 18, 4, editing ? COLOR_METER_GRN : (isSel ? rowCol[r] : COLOR_CARD_BORDER));
        canvas.fillRoundRect(5, y + 4, 3, 10, 1, disabled ? COLOR_DARK_GRAY : rowCol[r]);

        canvas.setTextSize(1);
        canvas.setTextColor(disabled ? COLOR_DARK_GRAY : COLOR_WHITE);
        canvas.setCursor(12, y + 5);
        canvas.print(labels[r]);

        canvas.setTextColor(editing ? COLOR_METER_GRN : (disabled ? COLOR_DARK_GRAY : rowCol[r]));
        canvas.setCursor(78, y + 5);
        switch (r) {
            case 0:
                canvas.fillRoundRect(110, y + 3, 40, 12, 3, _toneOn ? COLOR_METER_GRN : COLOR_DARK_GRAY);
                canvas.setTextColor(_toneOn ? COLOR_BG : COLOR_WHITE);
                canvas.setCursor(_toneOn ? 124 : 121, y + 5);
                canvas.print(_toneOn ? "ON" : "OFF");
                break;
            case 1: canvas.print(_toneType == 1 ? "Pink Noise" : "Sine"); break;
            case 2: {
                canvas.printf("%+.0f dB", _toneLevelDb);
                // Bar level -60..0 dB
                int16_t w = (int16_t)((_toneLevelDb + 60.0f) / 60.0f * 30.0f);
                canvas.drawRect(124, y + 6, 30, 6, COLOR_DARK_GRAY);
                if (w > 0) canvas.fillRect(124, y + 6, w, 6, editing ? COLOR_METER_GRN : COLOR_CH_LOW);
                break;
            }
            case 3:
                if (_toneTarget < 0) canvas.print("Semua Out");
                else canvas.printf("Out %d", _toneTarget + 1);
                break;
            case 4:
                if (disabled) canvas.print("-");
                else if (_toneFreq >= 1000.0f) canvas.printf("%.2f kHz", _toneFreq / 1000.0f);
                else canvas.printf("%d Hz", (int)_toneFreq);
                break;
        }
    }

    renderFooterBar(_inEditMode ? "O:Ubah" : "O:Pilih", _inEditMode ? "SW:OK" : "SW:Ubah", "K0:Back");
}

// ============================================================================
// LAYAR TENTANG PERANGKAT
// ============================================================================
void TftDisplay::renderAboutScreen() {
    renderHeaderBar("Tentang Perangkat", "", COLOR_WHITE, true);
    canvas.setTextSize(1);

    // Kartu judul dengan gradien
    for (int16_t yy = 14; yy < 42; yy++) {
        canvas.drawFastHLine(4, yy, 152, blend565(RGB(20, 70, 140), RGB(90, 20, 110), (uint8_t)((yy - 14) * 255 / 27)));
    }
    canvas.drawRoundRect(3, 13, 154, 30, 4, COLOR_CYAN);
    canvas.setTextColor(COLOR_WHITE);
    canvas.setCursor(80 - 14 * 3, 18);
    canvas.print("DLMS AUDIO DSP");
    canvas.setTextColor(RGB(170, 230, 255));
    canvas.setCursor(80 - 21 * 3, 30);
    canvas.print("Processor 2 In/4 Out");

    // Pembuat
    canvas.setTextColor(COLOR_GRAY);
    canvas.setCursor(6, 47);
    canvas.print("Pembuat");
    canvas.setTextColor(COLOR_ORANGE);
    canvas.setCursor(6, 57);
    canvas.print("MUSHAWIR ODEGOA");
    canvas.drawFastHLine(6, 67, 148, COLOR_CARD_BORDER);

    // Info teknis
    uint32_t up = (uint32_t)(esp_timer_get_time() / 1000000ULL);
    char upBuf[16];
    snprintf(upBuf, sizeof(upBuf), "%02lu:%02lu:%02lu",
             (unsigned long)(up / 3600), (unsigned long)((up / 60) % 60), (unsigned long)(up % 60));
    const char* keys[4] = {"Firmware", "Chip", "Audio", "Uptime"};
    const char* vals[4] = {"v1.0", "ESP32-S3", "48kHz 32bit", upBuf};
    const uint16_t kc[4] = {COLOR_CH_INA, COLOR_CH_HIGH, COLOR_CH_MID, COLOR_CH_LOW};
    for (int i = 0; i < 4; i++) {
        int16_t y = 71 + i * 11;
        canvas.setTextColor(kc[i]);
        canvas.setCursor(6, y);
        canvas.print(keys[i]);
        canvas.setTextColor(COLOR_WHITE);
        canvas.setCursor(66, y);
        canvas.print(vals[i]);
    }

    renderFooterBar("", "", "K0:Back");
}

void TftDisplay::renderPolarityScreen() {
    renderHeaderBar("Polarity", "Fase 0/180", COLOR_WHITE, true);
    const DspPreset& cfg = dspEngine.getConfig();
    bool pair = (cfg.setup.out_mode == 0);

    for (int r = 0; r < outRowCount(pair); r++) {
        int ch = outRowChannel(pair, r);
        bool inv = cfg.out[ch].polarity_invert;
        char label[12];
        outRowLabel(label, sizeof(label), pair, r);
        drawRow(15 + r * 23, 21, outColor(ch), label, inv ? "INVERT 180" : "NORMAL 0",
                _subItemIndex == r, false, false, inv ? COLOR_ORANGE : COLOR_METER_GRN);
    }
    renderFooterBar("O:Pilih", "SW:Balik", "K0:Back");
}

void TftDisplay::renderPresetScreen() {
    char tag[12];
    snprintf(tag, sizeof(tag), "Slot %d/10", _presetSlotSel);
    renderHeaderBar("Preset", tag, COLOR_WHITE, true);

    // Jendela 5 baris (slot 1..10)
    int topSlot = _presetSlotSel - 2;
    if (topSlot < 1) topSlot = 1;
    if (topSlot > 6) topSlot = 6;
    for (int i = 0; i < 5; i++) {
        uint8_t slot = topSlot + i;
        char slotName[16], label[20];
        storageManager.getSlotName(slot, slotName, sizeof(slotName));
        slotName[12] = '\0';
        snprintf(label, sizeof(label), "%02d %s", slot, slotName);
        bool active = (slot == storageManager.getCurrentSlot());
        drawRow(15 + i * 20, 18, active ? COLOR_METER_GRN : COLOR_ORANGE, label, active ? "AKTIF" : "",
                _presetSlotSel == slot, false, false, COLOR_METER_GRN);
    }

    // Dialog aksi slot: daftar Muat / Simpan / Ganti nama / Batal
    if (_presetActionActive) {
        char slotName[16], title[24];
        storageManager.getSlotName(_presetSlotSel, slotName, sizeof(slotName));
        slotName[12] = '\0';
        canvas.fillRoundRect(6, 16, 148, 97, 6, COLOR_BG);
        canvas.drawRoundRect(6, 16, 148, 97, 6, COLOR_ORANGE);
        snprintf(title, sizeof(title), "%02d %s", _presetSlotSel, slotName);
        canvas.setTextColor(COLOR_WHITE);
        canvas.setCursor(80 - (int16_t)strlen(title) * 3, 21);
        canvas.print(title);
        const char* acts[5] = {"Muat preset", "Simpan ke slot", "Ganti nama", "Salin ke slot", "Batal"};
        const uint16_t ac[5] = {COLOR_CYAN, COLOR_METER_GRN, COLOR_ORANGE, COLOR_CH_INB, COLOR_GRAY};
        for (int i = 0; i < 5; i++) {
            int16_t y = 31 + i * 16;
            bool sel = (_presetActionChoice == i);
            canvas.fillRoundRect(12, y, 136, 14, 4, sel ? blend565(ac[i], COLOR_BG, 70) : COLOR_CARD_BG);
            canvas.drawRoundRect(12, y, 136, 14, 4, sel ? ac[i] : COLOR_CARD_BORDER);
            canvas.fillRoundRect(15, y + 3, 3, 8, 1, ac[i]);
            canvas.setTextColor(sel ? COLOR_WHITE : ac[i]);
            canvas.setCursor(22, y + 3);
            canvas.print(acts[i]);
        }
        renderFooterBar("O:Pilih", "SW:OK", "K0:Batal");
        return;
    }

    // Dialog salin preset: pilih slot tujuan
    if (_copyActive) {
        char src[16], dst[16], buf[24];
        storageManager.getSlotName(_presetSlotSel, src, sizeof(src));
        storageManager.getSlotName(_copyTarget, dst, sizeof(dst));
        src[12] = '\0';
        dst[12] = '\0';
        canvas.fillRoundRect(6, 18, 148, 94, 6, COLOR_BG);
        canvas.drawRoundRect(6, 18, 148, 94, 6, COLOR_CH_INB);
        canvas.setTextColor(COLOR_WHITE);
        snprintf(buf, sizeof(buf), "Salin Slot %02d", _presetSlotSel);
        canvas.setCursor(80 - (int16_t)strlen(buf) * 3, 23);
        canvas.print(buf);
        canvas.setTextColor(COLOR_GRAY);
        canvas.setCursor(80 - (int16_t)strlen(src) * 3, 34);
        canvas.print(src);
        canvas.setTextColor(COLOR_CH_INB);
        canvas.setCursor(80 - 8 * 3, 46);
        canvas.print("ke slot:");
        canvas.setTextSize(2);
        canvas.setTextColor(COLOR_ORANGE);
        snprintf(buf, sizeof(buf), "< %02d >", _copyTarget);
        canvas.setCursor(80 - (int16_t)strlen(buf) * 6, 58);
        canvas.print(buf);
        canvas.setTextSize(1);
        canvas.setTextColor(COLOR_WHITE);
        canvas.setCursor(80 - (int16_t)strlen(dst) * 3, 78);
        canvas.print(dst);
        canvas.setTextColor(COLOR_MUTE_BADGE);
        canvas.setCursor(80 - 22 * 3, 94);
        canvas.print("Isi slot tujuan ditimpa");
        renderFooterBar("O:Slot", "SW:Salin", "K0:Batal");
        return;
    }

    // Editor nama preset
    if (_renameActive) {
        canvas.fillRoundRect(4, 20, 152, 88, 6, COLOR_BG);
        canvas.drawRoundRect(4, 20, 152, 88, 6, COLOR_ORANGE);
        canvas.setTextColor(COLOR_WHITE);
        char title[20];
        snprintf(title, sizeof(title), "Nama Slot %02d", _presetSlotSel);
        canvas.setCursor(80 - (int16_t)strlen(title) * 3, 25);
        canvas.print(title);

        // 12 kotak huruf, kotak aktif berbingkai hijau
        for (int i = 0; i < 12; i++) {
            int16_t x = 8 + i * 12;
            bool cur = (i == _renamePos);
            char c = _renameBuf[i] ? _renameBuf[i] : ' ';
            canvas.fillRoundRect(x, 38, 11, 16, 2, cur ? RGB(60, 40, 10) : COLOR_CARD_BG);
            if (cur) canvas.drawRoundRect(x, 38, 11, 16, 2, COLOR_METER_GRN);
            canvas.setTextColor(cur ? COLOR_METER_GRN : COLOR_WHITE);
            canvas.setCursor(x + 3, 42);
            canvas.print(c == ' ' ? '_' : c);
        }
        // Pratinjau huruf sebelum / sesudah (membantu tahu arah putar)
        int ci = nameCharIndex(_renameBuf[_renamePos]);
        int n = (int)strlen(kNameChars);
        canvas.setTextSize(2);
        for (int k = -2; k <= 2; k++) {
            char c = kNameChars[((ci + k) % n + n) % n];
            canvas.setTextColor(k == 0 ? COLOR_ORANGE : (abs(k) == 1 ? COLOR_GRAY : COLOR_DARK_GRAY));
            canvas.setCursor(80 + k * 22 - 6, 62);
            canvas.print(c == ' ' ? '_' : c);
        }
        canvas.setTextSize(1);
        canvas.setTextColor(COLOR_GRAY);
        canvas.setCursor(80 - 21 * 3, 86);
        canvas.print("SW=lanjut  K0=mundur");
        canvas.setTextColor(COLOR_METER_GRN);
        canvas.setCursor(80 - 16 * 3, 96);
        canvas.print("Tahan SW: SIMPAN");
        renderFooterBar("O:Huruf", "SW:Lanjut", "K0:Back");
        return;
    }

    renderFooterBar("O:Slot", "SW:Aksi", "K0:Menu");
}


void TftDisplay::renderSetupScreen() {
    renderHeaderBar("Setup", "WiFi dan Web", COLOR_WHITE, true);
    const DspPreset& cfg = dspEngine.getConfig();

    // 1. Box Status WiFi (y = 13..41, h = 28)
    canvas.fillRoundRect(2, 13, 156, 28, 3, COLOR_CARD_BG);
    canvas.drawRoundRect(2, 13, 156, 28, 3, 0x03EF);

    drawWifiIcon(6, 17, (cfg.setup.wifi_mode != DSP_WIFI_OFF) ? COLOR_CYAN : COLOR_GRAY);

    canvas.setTextSize(1);
    if (cfg.setup.wifi_mode == DSP_WIFI_OFF) {
        canvas.setTextColor(COLOR_GRAY);
        canvas.setCursor(26, 16); canvas.print("WiFi Nonaktif");
        canvas.setCursor(26, 27); canvas.print("Radio Off");
    } else if (cfg.setup.wifi_mode == DSP_WIFI_STA) {
        canvas.setTextColor(COLOR_WHITE);
        canvas.setCursor(26, 15);
        bool staConn = (webServerDsp.getWifiMode() == DSP_WIFI_STA && WiFi.getMode() == WIFI_STA && WiFi.status() == WL_CONNECTED);
        canvas.print(staConn ? "STA Terhubung" : "STA Mencari...");
        canvas.setTextColor(COLOR_CYAN);
        canvas.setCursor(26, 23);
        canvas.print(staConn ? WiFi.SSID().c_str() : (strlen(cfg.setup.wifi_ssid) > 0 ? cfg.setup.wifi_ssid : "Belum diatur"));
        canvas.setTextColor(COLOR_GRAY);
        canvas.setCursor(26, 31);
        canvas.print(webServerDsp.getIpAddress().c_str());

        if (staConn) {
            canvas.setTextColor(COLOR_METER_GRN);
            canvas.setCursor(118, 16); canvas.printf("%ddBm", WiFi.RSSI());
        }
    } else { // DSP_WIFI_AP
        canvas.setTextColor(COLOR_CYAN);
        canvas.setCursor(26, 15); canvas.printf("AP: %s", webServerDsp.getSsid().c_str());
        canvas.setTextColor(COLOR_WHITE);
        canvas.setCursor(26, 23); canvas.printf("Pass: %s", webServerDsp.getPassword().c_str());
        canvas.setTextColor(COLOR_GRAY);
        canvas.setCursor(26, 31); canvas.printf("IP: %s", webServerDsp.getIpAddress().c_str());

        // Klien count
        canvas.setTextColor(COLOR_METER_GRN);
        canvas.setCursor(144, 16); canvas.printf("%d", webServerDsp.getClientCount());
        canvas.setTextColor(COLOR_GRAY);
        canvas.setCursor(126, 26); canvas.print("klien");
    }

    // Baris 0: Mode WiFi (pill Off / AP / Station)
    drawRow(44, 16, COLOR_CYAN, "Mode WiFi", "", _subItemIndex == 0, _subItemIndex == 0 && _inEditMode);
    const char* wifiModes[3] = {"Off", "AP", "STA"};
    for (int md = 0; md < 3; md++) {
        int16_t mx = 82 + md * 25;
        bool on = (cfg.setup.wifi_mode == md);
        canvas.fillRoundRect(mx, 47, 23, 10, 3, on ? COLOR_CYAN : COLOR_METER_BG);
        canvas.setTextColor(on ? COLOR_BG : COLOR_GRAY);
        canvas.setCursor(mx + 12 - (int16_t)strlen(wifiModes[md]) * 3, 48);
        canvas.print(wifiModes[md]);
    }
    // Baris 1-3
    drawRow(62, 16, COLOR_CH_HIGH, "Akses web", cfg.setup.web_access == 0 ? "Penuh" : "Lihat saja",
            _subItemIndex == 1, _subItemIndex == 1 && _inEditMode);
    drawRow(80, 16, COLOR_CH_INB, "Password web", "admin123", _subItemIndex == 2, false);
    drawRow(98, 16, COLOR_ALERT_RED, "Reset Sistem", "Kode PIN", _subItemIndex == 3, false, false, COLOR_MUTE_BADGE);

    if (_pinActive) {
        renderFooterBar("O:Angka", "SW:OK", "K0:Batal");
        // Dialog kode Factory Reset
        canvas.fillRoundRect(12, 26, 136, 72, 6, RGB(40, 8, 20));
        canvas.drawRoundRect(12, 26, 136, 72, 6, COLOR_ALERT_RED);
        canvas.drawRoundRect(13, 27, 134, 70, 5, blend565(COLOR_ALERT_RED, COLOR_BG, 90));
        canvas.setTextColor(COLOR_WHITE);
        canvas.setCursor(80 - 12 * 3, 32);
        canvas.print("FACTORY RESET");
        canvas.setTextColor(RGB(255, 170, 170));
        canvas.setCursor(80 - 17 * 3, 43);
        canvas.print("Masukkan kode PIN");
        for (int i = 0; i < 4; i++) {
            int16_t bx = 33 + i * 25;
            bool cur = (i == _pinPos);
            canvas.fillRoundRect(bx, 55, 20, 24, 4, cur ? RGB(80, 20, 40) : COLOR_CARD_BG);
            canvas.drawRoundRect(bx, 55, 20, 24, 4, cur ? COLOR_METER_GRN : COLOR_DARK_GRAY);
            canvas.setTextSize(2);
            canvas.setTextColor(cur ? COLOR_WHITE : COLOR_GRAY);
            canvas.setCursor(bx + 5, 60);
            if (i < _pinPos) canvas.print("*");
            else if (cur) canvas.print(_pinDigits[i]);
            else canvas.print("-");
            canvas.setTextSize(1);
        }
        canvas.setTextColor(COLOR_GRAY);
        canvas.setCursor(80 - 19 * 3, 85);
        canvas.print("Putar angka, SW=OK");
        return;
    }

    renderFooterBar(_inEditMode ? "O:Ubah" : "O:Pilih", _inEditMode ? "SW:Simpan" : "SW:Edit", _inEditMode ? "K0:Batal" : "K0:Menu");
}

void TftDisplay::renderToast() {
    if (millis() < _toastEndTime && strlen(_toastMsg) > 0) {
        int16_t tw = 130;
        int16_t th = 20;
        int16_t tx = (160 - tw) / 2;
        int16_t ty = (128 - th) / 2;

        canvas.fillRoundRect(tx, ty, tw, th, 4, 0x0123);
        canvas.drawRoundRect(tx, ty, tw, th, 4, COLOR_CYAN);

        canvas.setTextSize(1);
        canvas.setTextColor(COLOR_WHITE);
        canvas.setCursor(tx + 8, ty + 6);
        canvas.print(_toastMsg);
    }
}

// ============================================================================
// BOOT SCREEN FUTURISTIK PERSIS GAMBAR REFERENSI UI MENU LCD AUDIO DSP
// ============================================================================
void TftDisplay::drawBootScreen(uint8_t progress, const char* statusMsg) {
    if (!_isInitialized) return;
    if (progress > 100) progress = 100;

    canvas.fillScreen(COLOR_BG);

    // Palet boot oranye, senada dengan box DLMS
    const uint16_t ACC       = RGB(255, 140, 0);   // oranye utama
    const uint16_t ACC_LIGHT = RGB(255, 196, 70);  // oranye muda (garis progress, tweeter)
    const uint16_t ACC_SHADE = RGB(110, 45, 0);    // bayangan 3D judul
    const uint16_t ACC_DEEP  = RGB(70, 28, 0);     // bayangan pita
    const uint16_t ACC_BAR   = RGB(32, 14, 0);     // latar progress bar
    const uint16_t ACC_LINE  = RGB(60, 32, 10);    // garis perspektif
    const uint16_t ACC_CORE  = RGB(45, 18, 0);     // pusat woofer

    // 1. Outer Border Futuristik dengan Chamfer Kanan-Atas & Aksen Garis
    // Garis bingkai luar (Cyan 2px)
    canvas.drawFastHLine(3, 3, 140, ACC);
    canvas.drawFastHLine(4, 4, 138, ACC);
    
    // Diagonal Chamfer di sudut kanan atas
    canvas.drawLine(143, 3, 156, 16, ACC);
    canvas.drawLine(142, 4, 155, 17, ACC);
    
    // Segitiga Chamfer Solid di sudut kanan atas (seperti badge sci-fi di gambar)
    canvas.fillTriangle(145, 3, 156, 3, 156, 14, ACC);

    // Garis kanan, bawah, kiri
    canvas.drawFastVLine(156, 15, 110, ACC);
    canvas.drawFastVLine(155, 16, 108, ACC);
    canvas.drawFastHLine(3, 124, 154, ACC);
    canvas.drawFastHLine(4, 123, 152, ACC);
    canvas.drawFastVLine(3, 3, 122, ACC);
    canvas.drawFastVLine(4, 4, 120, ACC);

    // 3 Garis miring /// di sudut kiri bawah
    for (int i = 0; i < 3; i++) {
        int xOffset = i * 4;
        canvas.drawLine(10 + xOffset, 120, 18 + xOffset, 112, ACC);
        canvas.drawLine(11 + xOffset, 120, 19 + xOffset, 112, ACC);
    }

    // 2. Header Bar: 3 Garis Miring + LOADING + Persentase
    // 3 strip miring di sebelah kiri tulisan LOADING
    for (int i = 0; i < 3; i++) {
        int sx = 18 + i * 5;
        canvas.drawLine(sx, 16, sx + 3, 10, ACC);
        canvas.drawLine(sx + 1, 16, sx + 4, 10, ACC);
    }

    // Tulisan LOADING (Cyan tebal)
    canvas.setTextSize(1);
    canvas.setTextColor(ACC);
    canvas.setCursor(36, 10);
    canvas.print("LOADING");

    // Persentase (Putih tebal di kanan)
    char pctBuf[8];
    snprintf(pctBuf, sizeof(pctBuf), "%u%%", progress);
    int16_t pctLen = strlen(pctBuf);
    int16_t pctX = 142 - (pctLen * 6);
    canvas.setTextColor(COLOR_WHITE);
    canvas.setCursor(pctX, 10);
    canvas.print(pctBuf);
    canvas.setCursor(pctX + 1, 10);
    canvas.print(pctBuf);

    // 3. Futuristic Progress Bar (Parallelogram dengan Striped Hazard Pattern)
    int16_t barY = 20;
    int16_t barH = 7;
    int16_t barX1 = 19;
    int16_t barX2 = 141;

    // Bingkai miring (Parallelogram)
    canvas.drawLine(barX1, barY + barH, barX1 + 3, barY, ACC);
    canvas.drawLine(barX1 + 3, barY, barX2, barY, ACC);
    canvas.drawLine(barX2, barY, barX2 - 3, barY + barH, ACC);
    canvas.drawLine(barX2 - 3, barY + barH, barX1, barY + barH, ACC);

    // Latar belakang bar gelap
    for (int py = 1; py < barH; py++) {
        int sx = barX1 + 1 + (3 * (barH - py)) / barH;
        int ex = barX2 - 1 - (3 * py) / barH;
        if (ex > sx) canvas.drawFastHLine(sx, barY + py, ex - sx, ACC_BAR);
    }

    // Isi bar bergaris diagonal oranye
    int16_t totalInnerW = barX2 - barX1 - 5;
    int16_t fillW = (int16_t)((progress * totalInnerW) / 100);
    if (fillW > totalInnerW) fillW = totalInnerW;

    for (int px = 0; px < fillW; px++) {
        for (int py = 1; py < barH; py++) {
            int sx = barX1 + 2 + px + (3 * (barH - py)) / barH;
            if (sx < barX2 - 2) {
                uint16_t col = (((px + py) / 4) % 2 == 0) ? ACC : ACC_LIGHT;
                canvas.drawPixel(sx, barY + py, col);
            }
        }
    }

    // 4. Center Graphic: Speaker Cabinet dengan Tweeter, Woofer & Gelombang Suara
    // Garis perspektif lantai / horizon maya di background
    canvas.drawFastHLine(10, 52, 140, ACC_LINE);
    canvas.drawLine(10, 52, 22, 75, ACC_LINE);
    canvas.drawLine(150, 52, 138, 75, ACC_LINE);

    // Titik partikel cyber di sekitar speaker
    canvas.fillCircle(18, 48, 2, ACC);
    canvas.fillCircle(14, 62, 1, ACC);
    canvas.fillCircle(27, 54, 1, ACC);
    canvas.fillCircle(142, 47, 2, ACC);
    canvas.fillCircle(150, 57, 1, ACC);
    canvas.fillCircle(137, 70, 2, ACC);
    canvas.fillCircle(128, 85, 1, ACC);
    canvas.fillCircle(28, 88, 1, ACC);

    // Kotak Speaker (Rounded Box)
    int16_t spkX = 66, spkY = 34, spkW = 28, spkH = 37;
    canvas.fillRoundRect(spkX, spkY, spkW, spkH, 4, 0x0821);
    canvas.drawRoundRect(spkX, spkY, spkW, spkH, 4, ACC);
    canvas.drawRoundRect(spkX + 1, spkY + 1, spkW - 2, spkH - 2, 3, ACC);

    // Tweeter Atas
    canvas.drawCircle(80, 43, 4, ACC);
    canvas.fillCircle(80, 43, 2, ACC_LIGHT);
    canvas.drawPixel(80, 43, COLOR_WHITE);

    // Woofer Bawah (Lingkaran konsentris)
    canvas.drawCircle(80, 58, 9, ACC);
    canvas.drawCircle(80, 58, 6, ACC_LIGHT);
    canvas.fillCircle(80, 58, 3, ACC_CORE);
    canvas.drawCircle(80, 58, 3, ACC);
    canvas.drawPixel(78, 56, COLOR_WHITE); // Highlight kilauan

    // Gelombang Suara Melengkung (Arcs di kiri & kanan)
    // Kiri Inner Arc
    canvas.drawLine(59, 48, 57, 54, ACC);
    canvas.drawLine(57, 54, 59, 60, ACC);
    canvas.drawLine(60, 48, 58, 54, ACC);
    canvas.drawLine(58, 54, 60, 60, ACC);

    // Kiri Outer Arc
    canvas.drawLine(54, 45, 51, 54, ACC);
    canvas.drawLine(51, 54, 54, 63, ACC);
    canvas.drawLine(55, 45, 52, 54, ACC);
    canvas.drawLine(52, 54, 55, 63, ACC);

    // Kanan Inner Arc
    canvas.drawLine(101, 48, 103, 54, ACC);
    canvas.drawLine(103, 54, 101, 60, ACC);
    canvas.drawLine(100, 48, 102, 54, ACC);
    canvas.drawLine(102, 54, 100, 60, ACC);

    // Kanan Outer Arc
    canvas.drawLine(106, 45, 109, 54, ACC);
    canvas.drawLine(109, 54, 106, 63, ACC);
    canvas.drawLine(105, 45, 108, 54, ACC);
    canvas.drawLine(108, 54, 105, 63, ACC);

    // 5. Typography Utama: SHAWIR DLMS (Besar, Bold, 3D Drop-Shadow)
    const char* titleText = "SHAWIR DLMS";
    canvas.setTextSize(2);
    // 3D Drop Shadow Biru Tua
    canvas.setTextColor(ACC_SHADE);
    canvas.setCursor(16, 79);
    canvas.print(titleText);
    canvas.setCursor(15, 78);
    canvas.print(titleText);
    // Teks utama oranye
    canvas.setTextColor(ACC);
    canvas.setCursor(14, 77);
    canvas.print(titleText);

    // 6. Angled Banner Ribbon: SOFGAM SS
    int16_t rY = 96;
    int16_t rH = 13;
    int16_t rW = 106;

    // Drop shadow ribbon gelap di bawahnya
    for (int ly = 0; ly < 2; ly++) {
        canvas.drawFastHLine(26, rY + rH + ly, rW, ACC_DEEP);
    }

    // Parallelogram Cyan Solid
    for (int ly = 0; ly <= rH; ly++) {
        int sx = 28 - (ly * 4) / rH;
        canvas.drawFastHLine(sx, rY + ly, rW, ACC);
    }

    // Teks SOFGAM SS di dalam banner (Warna Gelap, Bold)
    const char* subBannerText = "SOFGAM SS";
    int16_t subLen = strlen(subBannerText);
    int16_t subX = 80 - (subLen * 6) / 2;
    canvas.setTextSize(1);
    canvas.setTextColor(0x0821); // Gelap kontras
    canvas.setCursor(subX, 99);
    canvas.print(subBannerText);
    canvas.setCursor(subX + 1, 99);
    canvas.print(subBannerText);

    // 7. Status Console Teks di Baris Bawah
    if (statusMsg && strlen(statusMsg) > 0) {
        // Maks 20 karakter agar tetap di dalam bingkai (x 30..150)
        char statBuf[21];
        snprintf(statBuf, sizeof(statBuf), "> %s", statusMsg);
        canvas.setTextSize(1);
        canvas.setTextWrap(false);
        canvas.setTextColor(COLOR_WHITE);
        canvas.setCursor(30, 114);
        canvas.print(statBuf);
    }

    // Push seluruh frame sprite ke LCD ST7735 secara instan (Flicker-Free)
    tft.drawRGBBitmap(0, 0, canvas.getBuffer(), 160, 128);
}

void TftDisplay::update() {
    if (!_isInitialized) return;

    canvas.fillScreen(COLOR_BG);

    switch (_currentScreen) {
        case SCREEN_BOOT:        drawBootScreen(100, "Sistem siap!"); return;
        case SCREEN_HOME:        renderHomeScreen(); break;
        case SCREEN_MAIN_MENU:   renderMainMenu(); break;
        case SCREEN_MODE_SELECT: renderModeSelectScreen(); break;
        case SCREEN_ROUTING:     renderRoutingScreen(); break;
        case SCREEN_CROSSOVER:   renderCrossoverScreen(); break;
        case SCREEN_PEQ:         renderPeqScreen(); break;
        case SCREEN_LIMITER:     renderLimiterScreen(); break;
        case SCREEN_DELAY:       renderDelayScreen(); break;
        case SCREEN_POLARITY:    renderPolarityScreen(); break;
        case SCREEN_PRESET:      renderPresetScreen(); break;
        case SCREEN_SETUP:       renderSetupScreen(); break;
        case SCREEN_PINK_NOISE:  renderPinkNoiseScreen(); break;
        case SCREEN_ABOUT:       renderAboutScreen(); break;
        default:                 renderHomeScreen(); break;
    }

    renderToast();
    tft.drawRGBBitmap(0, 0, canvas.getBuffer(), 160, 128);
}

// ============================================================================
// LOGIKA NAVIGASI ROTARY ENCODER & K0
// ============================================================================
// Akselerasi encoder untuk EDIT NILAI: putar pelan = langkah halus, putar cepat = langkah besar.
// (Navigasi menu tetap 1 klik = 1 item agar pilihan tidak meloncat.)
static int16_t accelDelta(int16_t d, bool enabled) {
    if (!enabled) return d;
    int16_t a = (d < 0) ? -d : d;   // jumlah klik dalam 1 frame UI (~67 ms)
    if (a >= 4) return d * 8;
    if (a >= 2) return d * 3;
    return d;
}

// Frekuensi naik/turun secara logaritmik: 1 klik = 1/24 oktaf (~3%), K0 ditahan = 1/96 oktaf.
// 20 Hz..20 kHz cukup ~240 klik pelan, atau beberapa putaran cepat (sebelumnya ratusan klik linear).
// Salinan nilai sebelum edit, untuk K0 = Batal di PEQ & Crossover
static PeqBandConfig s_origPeq;
static XoverFilterConfig s_origHpf, s_origLpf;

static float stepFreq(float f, int16_t d, bool fine) {
    f *= powf(2.0f, (float)d / (fine ? 96.0f : 24.0f));
    if (f < 20.0f) f = 20.0f;
    if (f > 20000.0f) f = 20000.0f;
    return f;
}

void TftDisplay::handleNavigation(int16_t delta, ButtonEvent swEv, ButtonEvent k0Ev, bool k0Held, bool swHeld) {
    if (delta != 0 || swEv != BTN_NONE || k0Ev != BTN_NONE || k0Held || swHeld) {
        resetUserActivityTimer();
    }

    // --- KUNCI OTOMATIS: 10 menit tanpa aktivitas -> kembali ke Home & kunci layar ---
    if (!_screenLocked && (millis() - _lastActivityTime) >= 600000UL) {
        _pinActive = false;
        _presetActionActive = false;
        _renameActive = false;
        _copyActive = false;
        _resetConfirmActive = false;
        setScreen(SCREEN_HOME);
        _screenLocked = true;
        showToast("Terkunci otomatis", 2000);
        return;
    }

    // --- LOGIKA KUNCI / BUKA LAYAR VIA TOMBOL FISIK K0 ---
    // Di Home Screen: Tahan K0 3 detik untuk KUNCI layar
    // Saat Layar Terkunci: Tahan K0 4 detik untuk BUKA kunci
    if (k0Held) {
        if (_k0HoldStartTime == 0) {
            _k0HoldStartTime = millis();
            _k0HoldHandled = false;
            _lockProgressSec = 0;
        }

        uint32_t holdTime = millis() - _k0HoldStartTime;

        if (!_screenLocked) {
            // Penguncian diaktifkan dari layar HOME
            if (_currentScreen == SCREEN_HOME) {
                if (holdTime >= 1000 && holdTime < 2000 && _lockProgressSec != 1) {
                    _lockProgressSec = 1;
                    showToast("Kunci: Tahan 2s...", 600);
                } else if (holdTime >= 2000 && holdTime < 3000 && _lockProgressSec != 2) {
                    _lockProgressSec = 2;
                    showToast("Kunci: Tahan 1s...", 600);
                } else if (holdTime >= 3000 && !_k0HoldHandled) {
                    _screenLocked = true;
                    _k0HoldHandled = true;
                    _inEditMode = false;
                    showToast("Layar Terkunci!", 2000);
                }
            }
        } else {
            // Membuka kunci layar: butuh tahan K0 selama 4 detik penuh
            if (holdTime >= 1000 && holdTime < 2000 && _lockProgressSec != 1) {
                _lockProgressSec = 1;
                showToast("Buka: Tahan 3s...", 600);
            } else if (holdTime >= 2000 && holdTime < 3000 && _lockProgressSec != 2) {
                _lockProgressSec = 2;
                showToast("Buka: Tahan 2s...", 600);
            } else if (holdTime >= 3000 && holdTime < 4000 && _lockProgressSec != 3) {
                _lockProgressSec = 3;
                showToast("Buka: Tahan 1s...", 600);
            } else if (holdTime >= 4000 && !_k0HoldHandled) {
                _screenLocked = false;
                _k0HoldHandled = true;
                showToast("Kunci Terbuka!", 2000);
            }
        }
    } else {
        // Tombol K0 dilepas
        _k0HoldStartTime = 0;
        _lockProgressSec = 0;
        if (_k0HoldHandled) {
            // Buang sisa event klik atau long press K0 setelah aksi hold lock/unlock selesai
            k0Ev = BTN_NONE;
            _k0HoldHandled = false;
        }
    }

    // Jika layar terkunci, blokir seluruh input navigasi & setting!
    if (_screenLocked) {
        if (!_k0HoldHandled && (delta != 0 || swEv == BTN_CLICK || swEv == BTN_LONG_PRESS_1S || k0Ev == BTN_CLICK)) {
            showToast("Terkunci! Tahan K0 4s", 1200);
        }
        return;
    }

    // Jika di sub-menu (bukan Home), K0 long-press 1s kembali langsung ke Home
    if (k0Ev == BTN_LONG_PRESS_1S && _currentScreen != SCREEN_HOME) {
        setScreen(SCREEN_HOME);
        return;
    }

    const DspPreset& cfg = dspEngine.getConfig();
    const int16_t vd = accelDelta(delta, cfg.setup.encoder_accel); // delta untuk edit nilai

    switch (_currentScreen) {
        case SCREEN_HOME: {
            if (_inEditMode) {
                float step = k0Held ? 0.1f : 0.5f;
                if (_homeSelectedCh < 2) {
                    float new_gain = cfg.in[_homeSelectedCh].gain_db + vd * step;
                    dspEngine.setInputGain(_homeSelectedCh, new_gain);
                } else {
                    int out_idx = _homeSelectedCh - 2;
                    float new_gain = cfg.out[out_idx].gain_db + vd * step;
                    dspEngine.setOutputGain(out_idx, new_gain);
                }
                if (delta != 0) storageManager.markConfigChanged();

                if (swEv == BTN_CLICK) {
                    _inEditMode = false;
                } else if (k0Ev == BTN_CLICK) {
                    // K0 = Batal: kembalikan nilai sebelum edit
                    if (_homeSelectedCh < 2) dspEngine.setInputGain(_homeSelectedCh, _originalFloatVal);
                    else dspEngine.setOutputGain(_homeSelectedCh - 2, _originalFloatVal);
                    _inEditMode = false;
                }
            } else {
                if (delta != 0) {
                    _homeSelectedCh += delta;
                    if (_homeSelectedCh < 0) _homeSelectedCh = 0;
                    if (_homeSelectedCh > 5) _homeSelectedCh = 5;
                }

                if (swEv == BTN_CLICK) {
                    _inEditMode = true;
                    _originalFloatVal = (_homeSelectedCh < 2) ? cfg.in[_homeSelectedCh].gain_db : cfg.out[_homeSelectedCh - 2].gain_db;
                } else if (swEv == BTN_LONG_PRESS_1S) {
                    // PUSH LAMA = MUTE KANAL YANG SEDANG DIPILIH!
                    if (_homeSelectedCh < 2) {
                        bool nextMute = !cfg.in[_homeSelectedCh].mute;
                        dspEngine.setInputMute(_homeSelectedCh, nextMute);
                        showToast(nextMute ? "In A/B MUTED" : "In A/B UNMUTED", 1200);
                    } else {
                        int out_idx = _homeSelectedCh - 2;
                        bool nextMute = !cfg.out[out_idx].mute;
                        dspEngine.setOutputMute(out_idx, nextMute);
                        showToast(nextMute ? "Out MUTED" : "Out UNMUTED", 1200);
                    }
                    storageManager.markConfigChanged();
                } else if (k0Ev == BTN_CLICK) {
                    setScreen(SCREEN_MAIN_MENU);
                }
            }
            break;
        }

        case SCREEN_MAIN_MENU: {
            if (delta != 0) {
                _menuIndex += delta;
                if (_menuIndex < 0) _menuIndex = 0;
                if (_menuIndex > 10) _menuIndex = 10;
            }

            if (swEv == BTN_CLICK) {
                switch (_menuIndex) {
                    case 0: setScreen(SCREEN_MODE_SELECT); break;
                    case 1: setScreen(SCREEN_ROUTING); break;
                    case 2: setScreen(SCREEN_CROSSOVER); _xoverLevel = 0; break;
                    case 3: setScreen(SCREEN_PEQ); _peqLevel = 0; break;
                    case 4: setScreen(SCREEN_LIMITER); break;
                    case 5: setScreen(SCREEN_DELAY); break;
                    case 6: setScreen(SCREEN_POLARITY); break;
                    case 7: setScreen(SCREEN_PRESET); break;
                    case 8: setScreen(SCREEN_SETUP); break;
                    case 9: setScreen(SCREEN_PINK_NOISE); break;
                    case 10: setScreen(SCREEN_ABOUT); break;
                }
            } else if (k0Ev == BTN_CLICK) {
                setScreen(SCREEN_HOME);
            }
            break;
        }

        case SCREEN_MODE_SELECT: {
            if (delta != 0) {
                _modeOptionSel += delta;
                if (_modeOptionSel < 0) _modeOptionSel = 0;
                if (_modeOptionSel > 1) _modeOptionSel = 1;
            }

            if (swEv == BTN_CLICK) {
                dspEngine.setOutMode((uint8_t)_modeOptionSel);
                storageManager.markConfigChanged();
                if (_modeOptionSel == 0) {
                    showToast("Mode 1: Stereo Pair Aktif!");
                } else {
                    showToast("Mode 2: 4-Way Indiv Aktif!");
                }
            } else if (k0Ev == BTN_CLICK) {
                setScreen(SCREEN_MAIN_MENU);
            }
            break;
        }

        case SCREEN_ROUTING: {
            if (_inEditMode) {
                if (_routingRow >= 2) {
                    int out_idx = _routingRow - 2;
                    int src = (int)cfg.out[out_idx].source + delta;
                    if (src < 0) src = 0; if (src > 3) src = 3;
                    dspEngine.setOutputSource(out_idx, (uint8_t)src);
                    storageManager.markConfigChanged();
                }
                if (swEv == BTN_CLICK) {
                    _inEditMode = false;
                } else if (k0Ev == BTN_CLICK) {
                    _inEditMode = false;
                }
            } else {
                if (delta != 0) {
                    _routingRow += delta;
                    if (_routingRow < 0) _routingRow = 0;
                    if (_routingRow > 5) _routingRow = 5;
                }
                if (swEv == BTN_CLICK) {
                    if (_routingRow >= 2) _inEditMode = true;
                } else if (k0Ev == BTN_CLICK) {
                    setScreen(SCREEN_MAIN_MENU);
                }
            }
            break;
        }

        case SCREEN_CROSSOVER: {
            // 3 langkah: 1) pilih output  2) pilih HPF/LPF (Tahan SW = ON/OFF)  3) edit Status/Frek/Tipe/Slope
            bool pair = (cfg.setup.out_mode == 0);
            int rows = outRowCount(pair);
            if (_xoverCh < 0 || _xoverCh >= rows) _xoverCh = 0;
            int ch = outRowChannel(pair, _xoverCh);
            XoverFilterConfig f = (_xoverFilter == 0) ? cfg.out[ch].hpf : cfg.out[ch].lpf;
            auto applyFilter = [&](const XoverFilterConfig& x) {
                if (_xoverFilter == 0) dspEngine.setOutputHpf(ch, x.enabled, x.freq, x.type, x.slope);
                else dspEngine.setOutputLpf(ch, x.enabled, x.freq, x.type, x.slope);
                storageManager.markConfigChanged();
            };
            auto toggleFilter = [&]() {
                f.enabled = !f.enabled;
                applyFilter(f);
                showToast(f.enabled ? "Filter ON" : "Filter OFF", 900);
            };

            if (_xoverLevel == 0) {
                if (delta != 0) {
                    _xoverCh += delta;
                    if (_xoverCh < 0) _xoverCh = 0;
                    if (_xoverCh >= rows) _xoverCh = rows - 1;
                }
                if (swEv == BTN_CLICK) _xoverLevel = 1;
                else if (k0Ev == BTN_CLICK) setScreen(SCREEN_MAIN_MENU);
            } else if (_xoverLevel == 1) {
                if (delta != 0) _xoverFilter = (delta > 0) ? 1 : 0;
                if (swEv == BTN_CLICK) {
                    _xoverLevel = 2;
                    _xoverEditField = f.enabled ? 1 : 0; // langsung ke Frekuensi bila filter sudah ON
                    _inEditMode = false;
                } else if (swEv == BTN_LONG_PRESS_1S) {
                    toggleFilter();
                } else if (k0Ev == BTN_CLICK) {
                    _xoverLevel = 0;
                }
            } else {
                if (_inEditMode) {
                    if (delta != 0) {
                        if (_xoverEditField == 1) {
                            f.freq = stepFreq(f.freq, vd, k0Held);
                        } else if (_xoverEditField == 2) {
                            int t = (int)f.type + delta;
                            if (t < 0) t = 0;
                            if (t > 2) t = 2;
                            f.type = (uint8_t)t;
                            f.slope = fixSlope(f.type, f.slope);
                        } else if (_xoverEditField == 3) {
                            const uint8_t* l;
                            int n = validSlopes(f.type, &l);
                            int idx = 0;
                            for (int i = 0; i < n; i++) if (l[i] == f.slope) idx = i;
                            idx += delta;
                            if (idx < 0) idx = 0;
                            if (idx >= n) idx = n - 1;
                            f.slope = l[idx];
                        }
                        f.enabled = true; // mengubah nilai otomatis menyalakan filter
                        applyFilter(f);
                    }
                    if (swEv == BTN_CLICK) {
                        _inEditMode = false;
                    } else if (k0Ev == BTN_CLICK) {
                        applyFilter(_xoverFilter == 0 ? s_origHpf : s_origLpf); // batal
                        _inEditMode = false;
                    }
                } else {
                    if (delta != 0) {
                        _xoverEditField += delta;
                        if (_xoverEditField < 0) _xoverEditField = 0;
                        if (_xoverEditField > 3) _xoverEditField = 3;
                    }
                    if (swEv == BTN_CLICK) {
                        if (_xoverEditField == 0) {
                            toggleFilter();
                        } else {
                            s_origHpf = cfg.out[ch].hpf;
                            s_origLpf = cfg.out[ch].lpf;
                            _inEditMode = true;
                        }
                    } else if (k0Ev == BTN_CLICK) {
                        _xoverLevel = 1;
                    }
                }
            }
            break;
        }

        case SCREEN_PEQ: {
            // 3 langkah sederhana:
            //  1) Pilih kanal  : Putar = kanal, SW = buka, K0 = menu
            //  2) Pilih band   : Putar = band (titik di kurva), SW = edit, Tahan SW = bypass cepat, K0 = kanal
            //  3) Edit band    : Putar = pilih baris, SW = ubah (putar), SW = OK, K0 = batal / kembali
            bool isPairMode = (cfg.setup.out_mode == 0);
            int maxTargets = isPairMode ? 4 : 6;
            if (_peqTarget < 0) _peqTarget = 0;
            if (_peqTarget >= maxTargets) _peqTarget = maxTargets - 1;

            bool isInput = (_peqTarget < 2);
            uint8_t in_ch = _peqTarget;
            uint8_t out_ch = isPairMode ? ((_peqTarget - 2) * 2) : (_peqTarget - 2);
            int numBands = isInput ? 4 : 8;
            if (_peqBand < 0) _peqBand = 0;
            if (_peqBand >= numBands) _peqBand = numBands - 1;
            uint8_t b = _peqBand;

            PeqBandConfig p = isInput ? cfg.in[in_ch].peq[b] : cfg.out[out_ch].peq[b];
            auto applyBand = [&](const PeqBandConfig& q) {
                if (isInput) dspEngine.setInputPeq(in_ch, b, q.enabled, q.type, q.freq, q.gain_db, q.q, q.bypass);
                else dspEngine.setOutputPeq(out_ch, b, q.enabled, q.type, q.freq, q.gain_db, q.q, q.bypass);
                storageManager.markConfigChanged();
            };
            auto toggleBand = [&]() {
                if (!p.enabled || p.bypass) { p.enabled = true; p.bypass = false; }
                else p.bypass = true;
                applyBand(p);
                showToast(p.bypass ? "Band BYPASS" : (peqBandEffective(p) ? "Band AKTIF" : "Band ON (0 dB)"), 900);
            };

            if (_peqLevel == 0) {
                if (delta != 0) {
                    _peqTarget += delta;
                    if (_peqTarget < 0) _peqTarget = 0;
                    if (_peqTarget >= maxTargets) _peqTarget = maxTargets - 1;
                }
                if (swEv == BTN_CLICK) {
                    _peqLevel = 1;
                    int maxB = (_peqTarget < 2) ? 4 : 8;
                    if (_peqBand >= maxB) _peqBand = 0;
                } else if (k0Ev == BTN_CLICK) {
                    setScreen(SCREEN_MAIN_MENU);
                }
            } else if (_peqLevel == 1) {
                if (delta != 0) {
                    _peqBand += delta;
                    if (_peqBand < 0) _peqBand = 0;
                    if (_peqBand >= numBands) _peqBand = numBands - 1;
                }
                if (swEv == BTN_CLICK) {
                    _peqLevel = 2;
                    _peqEditField = 0;
                    _inEditMode = false;
                } else if (swEv == BTN_LONG_PRESS_1S) {
                    toggleBand();
                } else if (k0Ev == BTN_CLICK) {
                    _peqLevel = 0;
                }
            } else {
                if (_inEditMode) {
                    if (delta != 0) {
                        switch (_peqEditField) {
                            case 0: p.freq = stepFreq(p.freq, vd, k0Held); break;
                            case 1:
                                p.gain_db += vd * (k0Held ? 0.1f : 0.5f);
                                if (p.gain_db < -15.0f) p.gain_db = -15.0f;
                                if (p.gain_db > 15.0f) p.gain_db = 15.0f;
                                break;
                            case 2:
                                p.q += vd * (k0Held ? 0.02f : 0.1f);
                                if (p.q < 0.1f) p.q = 0.1f;
                                if (p.q > 20.0f) p.q = 20.0f;
                                break;
                            case 3: {
                                // Pilihan tipe: Peak, Low Shelf, Notch (High Shelf dihapus)
                                static const uint8_t order[3] = {PEQ_PEAKING, PEQ_LOW_SHELF, PEQ_NOTCH};
                                int idx = (p.type == PEQ_NOTCH) ? 2 : (p.type == PEQ_PEAKING ? 0 : 1);
                                idx += delta;
                                if (idx < 0) idx = 0;
                                if (idx > 2) idx = 2;
                                p.type = order[idx];
                                break;
                            }
                        }
                        // Mengubah nilai otomatis mengaktifkan band
                        p.enabled = true;
                        p.bypass = false;
                        applyBand(p);
                    }
                    if (swEv == BTN_CLICK) {
                        _inEditMode = false;
                    } else if (k0Ev == BTN_CLICK) {
                        applyBand(s_origPeq); // batal: kembalikan nilai sebelum diubah
                        _inEditMode = false;
                    }
                } else {
                    if (delta != 0) {
                        _peqEditField += delta;
                        if (_peqEditField < 0) _peqEditField = 0;
                        if (_peqEditField > 4) _peqEditField = 4;
                    }
                    if (swEv == BTN_CLICK) {
                        if (_peqEditField == 4) {
                            toggleBand();
                        } else if (_peqEditField == 1 && p.type == PEQ_NOTCH) {
                            showToast("Notch tanpa gain", 1000);
                        } else {
                            s_origPeq = p;
                            _inEditMode = true;
                        }
                    } else if (k0Ev == BTN_CLICK) {
                        _peqLevel = 1;
                    }
                }
            }
            break;
        }

        case SCREEN_LIMITER: {
            // Pola sama dengan menu lain: Putar = pilih kanal, SW = edit, Putar = ubah, SW = selesai, K0 = batal
            bool pair = (cfg.setup.out_mode == 0);
            int maxRow = outRowCount(pair) - 1;   // Mode Pair: 2 baris (OUT 1-2, OUT 3-4)
            if (_subItemIndex < 0 || _subItemIndex > maxRow) _subItemIndex = 0;
            int ch = outRowChannel(pair, _subItemIndex);
            const LimiterConfig& lim = cfg.out[ch].limiter;
            if (_inEditMode) {
                if (delta != 0) {
                    float th = lim.threshold_db + vd * (k0Held ? 0.1f : 0.5f);
                    if (th < -40.0f) th = -40.0f; if (th > 0.0f) th = 0.0f;
                    dspEngine.setOutputLimiter(ch, lim.enabled, th, lim.attack_ms, lim.release_ms);
                    storageManager.markConfigChanged();
                }
                if (swEv == BTN_CLICK) {
                    _inEditMode = false;
                } else if (k0Ev == BTN_CLICK) {
                    dspEngine.setOutputLimiter(ch, lim.enabled, _originalFloatVal, lim.attack_ms, lim.release_ms);
                    _inEditMode = false;
                }
            } else {
                if (delta != 0) {
                    _subItemIndex += delta;
                    if (_subItemIndex < 0) _subItemIndex = 0;
                    if (_subItemIndex > maxRow) _subItemIndex = maxRow;
                }
                if (swEv == BTN_CLICK) {
                    _originalFloatVal = lim.threshold_db;
                    _inEditMode = true;
                } else if (swEv == BTN_LONG_PRESS_1S) {
                    // Tahan SW = Limiter ON/OFF
                    bool nowOn = !lim.enabled;
                    dspEngine.setOutputLimiter(ch, nowOn, lim.threshold_db, lim.attack_ms, lim.release_ms);
                    storageManager.markConfigChanged();
                    showToast(nowOn ? "Limiter ON" : "Limiter OFF", 1000);
                } else if (k0Ev == BTN_CLICK) {
                    setScreen(SCREEN_MAIN_MENU);
                }
            }
            break;
        }

        case SCREEN_DELAY: {
            bool pair = (cfg.setup.out_mode == 0);
            int maxRow = outRowCount(pair) - 1;   // Mode Pair: 2 baris (OUT 1-2, OUT 3-4)
            if (_subItemIndex < 0 || _subItemIndex > maxRow) _subItemIndex = 0;
            int ch = outRowChannel(pair, _subItemIndex);
            const DelayConfig& dl = cfg.out[ch].delay;
            if (_inEditMode) {
                if (delta != 0) {
                    float d = dl.delay_ms + vd * (k0Held ? 0.05f : 0.5f);
                    if (d < 0.0f) d = 0.0f; if (d > 100.0f) d = 100.0f;
                    dspEngine.setOutputDelay(ch, d, dl.unit, dl.temp_c);
                    storageManager.markConfigChanged();
                }
                if (swEv == BTN_CLICK) {
                    _inEditMode = false;
                } else if (k0Ev == BTN_CLICK) {
                    dspEngine.setOutputDelay(ch, _originalFloatVal, dl.unit, dl.temp_c);
                    _inEditMode = false;
                }
            } else {
                if (delta != 0) {
                    _subItemIndex += delta;
                    if (_subItemIndex < 0) _subItemIndex = 0;
                    if (_subItemIndex > maxRow) _subItemIndex = maxRow;
                }
                if (swEv == BTN_CLICK) {
                    _originalFloatVal = dl.delay_ms;
                    _inEditMode = true;
                } else if (swEv == BTN_LONG_PRESS_1S) {
                    // Tahan SW = reset delay ke 0 ms
                    dspEngine.setOutputDelay(ch, 0.0f, dl.unit, dl.temp_c);
                    storageManager.markConfigChanged();
                    showToast("Delay = 0 ms", 1000);
                } else if (k0Ev == BTN_CLICK) {
                    setScreen(SCREEN_MAIN_MENU);
                }
            }
            break;
        }

        case SCREEN_POLARITY: {
            bool pair = (cfg.setup.out_mode == 0);
            int maxRow = outRowCount(pair) - 1;
            if (delta != 0) {
                _subItemIndex += delta;
                if (_subItemIndex < 0) _subItemIndex = 0;
                if (_subItemIndex > maxRow) _subItemIndex = maxRow;
            }
            if (_subItemIndex > maxRow) _subItemIndex = maxRow;
            if (swEv == BTN_CLICK) {
                int ch = outRowChannel(pair, _subItemIndex);
                dspEngine.setOutputPolarity(ch, !cfg.out[ch].polarity_invert);
                storageManager.markConfigChanged();
            } else if (k0Ev == BTN_CLICK) {
                storageManager.markConfigChanged();
                setScreen(SCREEN_MAIN_MENU);
            }
            break;
        }

        case SCREEN_PRESET: {
            if (_renameActive) {
                // Editor nama: Putar = ganti huruf, SW = huruf berikutnya, Tahan SW = simpan, K0 = mundur / batal
                const int nChars = (int)strlen(kNameChars);
                if (delta != 0) {
                    int ci = nameCharIndex(_renameBuf[_renamePos]) + delta;
                    ci %= nChars;
                    if (ci < 0) ci += nChars;
                    _renameBuf[_renamePos] = kNameChars[ci];
                }
                if (swEv == BTN_CLICK) {
                    if (_renamePos < 11) {
                        _renamePos++;
                        if (_renameBuf[_renamePos] == '\0') _renameBuf[_renamePos] = ' ';
                    } else {
                        showToast("Tahan SW = Simpan", 1000);
                    }
                } else if (swEv == BTN_LONG_PRESS_1S) {
                    // Rapikan: buang spasi di belakang, lalu simpan
                    char name[13];
                    strncpy(name, _renameBuf, 12);
                    name[12] = '\0';
                    int len = (int)strlen(name);
                    while (len > 0 && name[len - 1] == ' ') name[--len] = '\0';
                    const char* start = name;
                    while (*start == ' ') start++;
                    if (!*start) {
                        showToast("Nama kosong!", 1200);
                    } else if (storageManager.renamePreset(_presetSlotSel, start)) {
                        showToast("Nama tersimpan!", 1200);
                        _renameActive = false;
                    } else {
                        showToast("Gagal ganti nama!", 1200);
                    }
                } else if (k0Ev == BTN_CLICK) {
                    if (_renamePos > 0) _renamePos--;
                    else { _renameActive = false; showToast("Batal", 800); }
                }
                break;
            }
            if (_copyActive) {
                // Pilih slot tujuan: Putar = slot, SW = salin, K0 = batal
                if (delta != 0) {
                    int t = _copyTarget;
                    int steps = (delta > 0) ? delta : -delta;
                    int dir = (delta > 0) ? 1 : -1;
                    for (int k = 0; k < steps; k++) {
                        t += dir;
                        if (t > 10) t = 1;
                        if (t < 1) t = 10;
                        if (t == _presetSlotSel) {            // lewati slot sumber
                            t += dir;
                            if (t > 10) t = 1;
                            if (t < 1) t = 10;
                        }
                    }
                    _copyTarget = (int8_t)t;
                }
                if (swEv == BTN_CLICK) {
                    bool ok = storageManager.copyPreset(_presetSlotSel, _copyTarget);
                    char msg[24];
                    if (ok) snprintf(msg, sizeof(msg), "Disalin ke Slot %02d", _copyTarget);
                    else snprintf(msg, sizeof(msg), "Gagal menyalin!");
                    showToast(msg, 1500);
                    _copyActive = false;
                } else if (k0Ev == BTN_CLICK) {
                    _copyActive = false;
                }
                break;
            }
            if (_presetActionActive) {
                if (delta != 0) {
                    _presetActionChoice += delta;
                    if (_presetActionChoice < 0) _presetActionChoice = 0;
                    if (_presetActionChoice > 4) _presetActionChoice = 4;
                }
                if (swEv == BTN_CLICK) {
                    if (_presetActionChoice == 0) {
                        // 1. Muat preset ke DSP
                        static DspPreset loaded;
                        dspEngine.setMasterMute(true);
                        delay(25);
                        bool ok = storageManager.loadPreset(_presetSlotSel, loaded);
                        if (ok) {
                            dspEngine.setConfig(loaded);
                            storageManager.setCurrentSlot(_presetSlotSel);
                        }
                        delay(25);
                        dspEngine.setMasterMute(false);
                        showToast(ok ? "Preset Dimuat!" : "Gagal Memuat!");
                        _presetActionActive = false;
                    } else if (_presetActionChoice == 1) {
                        // 2. Simpan DSP aktif ke slot
                        dspEngine.setMasterMute(true);
                        delay(25);
                        bool ok = storageManager.savePreset(_presetSlotSel, dspEngine.getConfig());
                        delay(25);
                        dspEngine.setMasterMute(false);
                        if (ok) storageManager.setCurrentSlot(_presetSlotSel);
                        showToast(ok ? "Tersimpan ke Slot!" : "Gagal Menyimpan!");
                        _presetActionActive = false;
                    } else if (_presetActionChoice == 2) {
                        // 3. Ganti nama: buka editor dengan nama sekarang
                        char cur[16];
                        storageManager.getSlotName(_presetSlotSel, cur, sizeof(cur));
                        memset(_renameBuf, 0, sizeof(_renameBuf));
                        strncpy(_renameBuf, cur, 12);
                        _renamePos = 0;
                        _renameActive = true;
                        _presetActionActive = false;
                    } else if (_presetActionChoice == 3) {
                        // 4. Salin ke slot lain
                        _copyTarget = (int8_t)((_presetSlotSel % 10) + 1);
                        _copyActive = true;
                        _presetActionActive = false;
                    } else {
                        _presetActionActive = false;
                    }
                } else if (k0Ev == BTN_CLICK) {
                    _presetActionActive = false;
                }
            } else {
                if (delta != 0) {
                    _presetSlotSel += delta;
                    if (_presetSlotSel < 1) _presetSlotSel = 1;
                    if (_presetSlotSel > 10) _presetSlotSel = 10;
                }
                if (swEv == BTN_CLICK) {
                    _presetActionActive = true;
                    _presetActionChoice = 0;
                } else if (k0Ev == BTN_CLICK) {
                    setScreen(SCREEN_MAIN_MENU);
                }
            }
            break;
        }

        case SCREEN_SETUP: {
            if (_pinActive) {
                // Dialog kode: Putar = ganti angka, SW = angka berikutnya, K0 = mundur/batal
                if (delta != 0) {
                    int d = (_pinDigits[_pinPos] + delta) % 10;
                    if (d < 0) d += 10;
                    _pinDigits[_pinPos] = (int8_t)d;
                }
                if (swEv == BTN_CLICK) {
                    if (_pinPos < 3) {
                        _pinPos++;
                    } else {
                        bool ok = true;
                        for (int i = 0; i < 4; i++) if (_pinDigits[i] != 0) ok = false; // kode 0000
                        _pinActive = false;
                        if (ok) {
                            storageManager.factoryReset();
                            dspEngine.setConfig(StorageManager::getFactoryPreset());
                            webServerDsp.setWifiMode(DSP_WIFI_OFF);
                            showToast("Factory Reset Selesai!", 2000);
                        } else {
                            showToast("Kode salah!", 1500);
                        }
                    }
                } else if (k0Ev == BTN_CLICK) {
                    if (_pinPos > 0) _pinPos--;
                    else { _pinActive = false; showToast("Reset dibatalkan", 1000); }
                }
                break;
            }
            if (_inEditMode) {
                if (delta != 0) {
                    if (_subItemIndex == 0) {
                        // Ubah Mode WiFi (0: Off, 1: AP, 2: Station) — HANYA ubah di memori saat scrolling!
                        SetupConfig su = cfg.setup;
                        int m = (int)su.wifi_mode + delta;
                        if (m < 0) m = 0; if (m > 2) m = 2;
                        su.wifi_mode = (uint8_t)m;
                        dspEngine.setSetup(su);
                        storageManager.markConfigChanged();
                    } else if (_subItemIndex == 1) {
                        // Ubah Akses Web (0: Penuh, 1: Read-Only)
                        SetupConfig su = cfg.setup;
                        su.web_access = (delta > 0);
                        dspEngine.setSetup(su);
                        storageManager.markConfigChanged();
                    }
                }
                if (swEv == BTN_CLICK) {
                    _inEditMode = false;
                    // Terapkan mode WiFi hanya saat user menekan konfirmasi!
                    if (_subItemIndex == 0) {
                        webServerDsp.setWifiMode(cfg.setup.wifi_mode);
                        // WiFi hanya menyala sampai alat dimatikan (boot berikutnya selalu Off)
                        showToast(cfg.setup.wifi_mode == DSP_WIFI_OFF ? "WiFi OFF" : "WiFi ON s/d alat mati", 1800);
                    } else {
                        storageManager.markConfigChanged();
                        showToast("Pengaturan Disimpan!");
                    }
                } else if (k0Ev == BTN_CLICK) {
                    _inEditMode = false;
                }
            } else {
                if (delta != 0) {
                    _subItemIndex += delta;
                    if (_subItemIndex < 0) _subItemIndex = 0;
                    if (_subItemIndex > 3) _subItemIndex = 3;
                    _resetConfirmActive = false;
                }

                if (swEv == BTN_CLICK) {
                    if (_subItemIndex == 0 || _subItemIndex == 1) {
                        _inEditMode = true;
                    } else if (_subItemIndex == 2) {
                        showToast("Pass: admin123", 2000);
                    } else if (_subItemIndex == 3) {
                        // Factory Reset wajib memasukkan kode 4 digit (0000)
                        _pinActive = true;
                        _pinPos = 0;
                        for (int i = 0; i < 4; i++) _pinDigits[i] = 5; // mulai dari 5: harus diputar ke 0
                    }
                } else if (k0Ev == BTN_CLICK) {
                    _resetConfirmActive = false;
                    setScreen(SCREEN_MAIN_MENU);
                }
            }
            break;
        }

        case SCREEN_PINK_NOISE: {
            if (_inEditMode) {
                if (delta != 0) {
                    if (_subItemIndex == 2) {
                        _toneLevelDb += vd * 1.0f;
                        if (_toneLevelDb < -60.0f) _toneLevelDb = -60.0f;
                        if (_toneLevelDb > 0.0f) _toneLevelDb = 0.0f;
                    } else if (_subItemIndex == 3) {
                        int t = _toneTarget + delta;   // -1 = semua, 0..3
                        if (t < -1) t = -1;
                        if (t > 3) t = 3;
                        _toneTarget = (int8_t)t;
                    } else if (_subItemIndex == 4) {
                        _toneFreq = stepFreq(_toneFreq, vd, k0Held);
                    }
                    applyTone();
                }
                if (swEv == BTN_CLICK || k0Ev == BTN_CLICK) _inEditMode = false;
            } else {
                if (delta != 0) {
                    _subItemIndex += delta;
                    if (_subItemIndex < 0) _subItemIndex = 0;
                    if (_subItemIndex > 4) _subItemIndex = 4;
                }
                if (swEv == BTN_CLICK) {
                    if (_subItemIndex == 0) {
                        _toneOn = !_toneOn;
                        applyTone();
                        showToast(_toneOn ? "Sinyal uji ON" : "Sinyal uji OFF", 1000);
                    } else if (_subItemIndex == 1) {
                        _toneType = (_toneType == 1) ? 0 : 1;
                        applyTone();
                    } else if (_subItemIndex == 4 && _toneType == 1) {
                        showToast("Frek hanya utk Sine", 1200);
                    } else {
                        _inEditMode = true;
                    }
                } else if (k0Ev == BTN_CLICK) {
                    setScreen(SCREEN_MAIN_MENU);
                }
            }
            break;
        }

        case SCREEN_ABOUT: {
            if (k0Ev == BTN_CLICK || swEv == BTN_CLICK) setScreen(SCREEN_MAIN_MENU);
            break;
        }

        default:
            break;
    }
}

