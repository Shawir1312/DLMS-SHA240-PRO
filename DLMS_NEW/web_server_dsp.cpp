#include "web_server_dsp.h"
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <ArduinoJson.h>
#include <Update.h>
#include <mbedtls/base64.h>
#include "web_ui.h"
#include "dsp_engine.h"
#include "storage_manager.h"

WebServerDsp webServerDsp;

static WebServer server(80);
static DNSServer dnsServer;
static const byte DNS_PORT = 53;

// Waktu terakhir halaman web dipakai (diperbarui oleh request halaman / meter / config)
static volatile uint32_t s_lastWebUse = 0;
static inline void touchWebUse() { s_lastWebUse = millis(); }

// Izin mengubah dari web:
//  - Akses web "Lihat saja" (atur dari LCD Setup) -> semua perubahan ditolak (403)
//  - Selain itu wajib header X-Auth = password web (default admin123) -> salah = 401
static const char* webWriteDenied() {
    const SetupConfig& su = dspEngine.getConfig().setup;
    if (su.web_access != 0) return "readonly";
    if (server.header("X-Auth") != String(su.web_password)) return "auth";
    return nullptr;
}
static bool canWrite() {
    touchWebUse();
    const char* why = webWriteDenied();
    if (!why) return true;
    if (why[0] == 'r') server.send(403, "application/json", "{\"status\":\"error\",\"code\":\"readonly\",\"msg\":\"Mode Lihat saja: ubah setting dari LCD\"}");
    else server.send(401, "application/json", "{\"status\":\"error\",\"code\":\"auth\",\"msg\":\"Password web salah\"}");
    return false;
}

// Balasan OK + versi config terbaru: web tahu perubahan ini miliknya sendiri (tidak perlu reload penuh)
static void sendOk() {
    char buf[48];
    snprintf(buf, sizeof(buf), "{\"status\":\"ok\",\"ver\":%lu}", (unsigned long)dspEngine.getConfigVersion());
    server.send(200, "application/json", buf);
}

static void webServerTask(void* param) {
    while (1) {
        webServerDsp.loop();
        vTaskDelay(pdMS_TO_TICKS(1)); // Ultra low latency untuk respon Web UI responsif & instan
    }
}

WebServerDsp::WebServerDsp()
    : _isRunning(false),
      _wifiMode(DSP_WIFI_OFF),
      _isApMode(true),
      _apSsid("DLMS-DSP-SHAWIR"),
      _apPass("0987654321")
{
}

bool WebServerDsp::begin() {
    // 1. Matikan persistensi WiFi agar tidak terganggu data stale NVS
    WiFi.persistent(false);

    // 2. Daftarkan rute Web Server REST API
    setupRoutes();

    // 3. Jalankan Web Task di Core 0 (prioritas 1)
    xTaskCreatePinnedToCore(webServerTask, "web_task", 8192, NULL, 1, NULL, 0);

    // 4. WiFi SELALU MATI saat alat dinyalakan (pancaran WiFi menimbulkan bunyi "tu-tu-tu" di audio).
    //    Nyalakan hanya saat perlu lewat Menu -> Setup -> Mode WiFi; setelah alat dimatikan, kembali Off.
    setWifiMode(DSP_WIFI_OFF);
    SetupConfig su = dspEngine.getConfig().setup;
    su.wifi_mode = DSP_WIFI_OFF;
    dspEngine.setSetup(su);

    return true;
}

void WebServerDsp::loop() {
    if (!_isRunning) return;
    if (_wifiMode == DSP_WIFI_OFF) return;

#if WIFI_IDLE_OFF_MIN > 0
    // WiFi mati otomatis bila web tidak dipakai (halaman yang terbuka terus mengambil meter = tetap dipakai)
    if (millis() - s_lastWebUse > (uint32_t)WIFI_IDLE_OFF_MIN * 60000UL) {
        Serial.printf("[WiFi] Tidak dipakai %d menit -> WiFi dimatikan\n", WIFI_IDLE_OFF_MIN);
        setWifiMode(DSP_WIFI_OFF);
        SetupConfig su = dspEngine.getConfig().setup;
        su.wifi_mode = DSP_WIFI_OFF;
        dspEngine.setSetup(su);
        return;
    }
#endif

    if (_wifiMode == DSP_WIFI_AP && _isApMode) {
        dnsServer.processNextRequest();
        server.handleClient();
    } else if (_wifiMode == DSP_WIFI_STA) {
        if (WiFi.status() == WL_CONNECTED) {
            server.handleClient();
        }
    }
}

String WebServerDsp::getIpAddress() const {
    if (_wifiMode == DSP_WIFI_OFF || WiFi.getMode() == WIFI_OFF) return "0.0.0.0";
    if (_wifiMode == DSP_WIFI_STA) {
        return (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString() : "STA Mencari...";
    }
    return "192.168.4.1";
}

uint8_t WebServerDsp::getClientCount() const {
    if (_wifiMode == DSP_WIFI_OFF || WiFi.getMode() == WIFI_OFF) return 0;
    if (_wifiMode == DSP_WIFI_STA) return (WiFi.status() == WL_CONNECTED) ? 1 : 0;
    return WiFi.softAPgetStationNum();
}

bool WebServerDsp::isWifiEnabled() const {
    return (_wifiMode != DSP_WIFI_OFF && WiFi.getMode() != WIFI_OFF);
}

void WebServerDsp::setWifiMode(uint8_t mode) {
    _isRunning = false;
    vTaskDelay(pdMS_TO_TICKS(20)); // Tunggu webServerTask menyelesaikan iterasi aktif

    if (mode == DSP_WIFI_OFF) {
        dnsServer.stop();
        server.stop();
        WiFi.disconnect(true);
        WiFi.mode(WIFI_OFF);
        _wifiMode = DSP_WIFI_OFF;
        _isApMode = false;
        Serial.println("[WiFi] Mode OFF: Radio nonaktif");
    } else if (mode == DSP_WIFI_STA) {
        dnsServer.stop();
        server.stop();
        WiFi.softAPdisconnect(true);
        WiFi.mode(WIFI_STA);
        _wifiMode = DSP_WIFI_STA;
        _isApMode = false;

        const DspPreset& cfg = dspEngine.getConfig();
        if (strlen(cfg.setup.wifi_ssid) > 0) {
            WiFi.begin(cfg.setup.wifi_ssid, cfg.setup.wifi_pass);
            Serial.printf("[WiFi] Mode Station: Menghubungkan ke %s\n", cfg.setup.wifi_ssid);
        } else {
            Serial.println("[WiFi] Mode Station aktif (SSID belum diset)");
        }
        server.begin();
        touchWebUse(); // hitung waktu tidak dipakai mulai dari WiFi menyala
        _isRunning = true;
    } else { // DSP_WIFI_AP (mode == 1)
        WiFi.disconnect(true);
        WiFi.mode(WIFI_AP);
        IPAddress apIP(192, 168, 4, 1);
        IPAddress netMsk(255, 255, 255, 0);
        WiFi.softAPConfig(apIP, apIP, netMsk);

        // Enkripsi WPA2 SoftAP dengan password bawaan 0987654321
        WiFi.softAP(_apSsid.c_str(), _apPass.c_str(), 1, 0, 4);
        WiFi.setTxPower(WIFI_POWER_19_5dBm);

        dnsServer.setErrorReplyCode(DNSReplyCode::NoError);
        dnsServer.start(DNS_PORT, "*", apIP);
        server.begin();

        _wifiMode = DSP_WIFI_AP;
        _isApMode = true;
        touchWebUse(); // hitung waktu tidak dipakai mulai dari WiFi menyala
        _isRunning = true;
        Serial.printf("[WiFi] Mode SoftAP Aktif: SSID=\"%s\", Pass=\"%s\", IP=http://192.168.4.1\n", _apSsid.c_str(), _apPass.c_str());
    }
}

void WebServerDsp::setupRoutes() {
    static const char* hdrKeys[] = {"X-Auth"};
    server.collectHeaders(hdrKeys, 1);

    // Cek password tanpa mengubah apa pun (dipakai web sebelum backup / OTA)
    server.on("/api/auth", HTTP_POST, []() {
        if (!canWrite()) return;
        sendOk();
    });

    // 1. Halaman Utama Web UI
    server.on("/", HTTP_GET, []() {
        touchWebUse();
        server.send_P(200, "text/html", INDEX_HTML);
    });

    // 2. High-speed Real-time VU Meter Telemetry API (10 Hz)
    server.on("/api/meter", HTTP_GET, []() {
        touchWebUse();
        JsonDocument doc;
        VuMeterData m = dspEngine.getMeterData();

        doc["cpu"] = round(m.cpu_usage_pct);
        doc["uptime"] = m.uptime_sec;
        doc["ver"] = dspEngine.getConfigVersion();

        JsonArray inP = doc["in_peak"].to<JsonArray>();
        inP.add(round(m.in_peak_db[0] * 10.0f) / 10.0f);
        inP.add(round(m.in_peak_db[1] * 10.0f) / 10.0f);

        JsonArray outP = doc["out_peak"].to<JsonArray>();
        for (int i = 0; i < 4; i++) {
            outP.add(round(m.out_peak_db[i] * 10.0f) / 10.0f);
        }

        JsonArray grArr = doc["limiter_gr"].to<JsonArray>();
        for (int i = 0; i < 4; i++) {
            grArr.add(round(m.limiter_gr_db[i] * 10.0f) / 10.0f);
        }

        String json;
        serializeJson(doc, json);
        server.send(200, "application/json", json);
    });

    // 3. Ambil Full Konfigurasi DspPreset
    server.on("/api/config", HTTP_GET, []() {
        touchWebUse();
        JsonDocument doc;
        const DspPreset& cfg = dspEngine.getConfig();

        doc["name"] = cfg.name;
        doc["current_slot"] = storageManager.getCurrentSlot();
        doc["master_mute"] = cfg.master_mute;

        // Setup & Mode
        JsonObject setupObj = doc["setup"].to<JsonObject>();
        setupObj["out_mode"] = cfg.setup.out_mode;
        setupObj["wifi_mode"] = cfg.setup.wifi_mode;
        setupObj["wifi_ssid"] = cfg.setup.wifi_ssid;
        setupObj["web_access"] = cfg.setup.web_access;
        setupObj["brightness_pct"] = cfg.setup.brightness_pct;
        setupObj["theme"] = cfg.setup.theme;

        // Inputs
        JsonArray inArr = doc["in"].to<JsonArray>();
        for (int i = 0; i < 2; i++) {
            JsonObject inObj = inArr.add<JsonObject>();
            inObj["name"] = (i == 0) ? "IN A" : "IN B";
            inObj["gain_db"] = cfg.in[i].gain_db;
            inObj["mute"] = cfg.in[i].mute;
            JsonArray peqArr = inObj["peq"].to<JsonArray>();
            for (int b = 0; b < 4; b++) {
                JsonObject p = peqArr.add<JsonObject>();
                p["enabled"] = cfg.in[i].peq[b].enabled;
                p["type"] = cfg.in[i].peq[b].type;
                p["freq"] = cfg.in[i].peq[b].freq;
                p["gain_db"] = cfg.in[i].peq[b].gain_db;
                p["q"] = cfg.in[i].peq[b].q;
                p["bypass"] = cfg.in[i].peq[b].bypass;
            }
        }

        // Outputs
        JsonArray outArr = doc["out"].to<JsonArray>();
        for (int i = 0; i < 4; i++) {
            JsonObject outObj = outArr.add<JsonObject>();
            outObj["name"] = cfg.out[i].name;
            outObj["source"] = cfg.out[i].source;
            outObj["gain_db"] = cfg.out[i].gain_db;
            outObj["mute"] = cfg.out[i].mute;
            outObj["polarity_invert"] = cfg.out[i].polarity_invert;

            JsonObject hpf = outObj["hpf"].to<JsonObject>();
            hpf["enabled"] = cfg.out[i].hpf.enabled;
            hpf["freq"] = cfg.out[i].hpf.freq;
            hpf["type"] = cfg.out[i].hpf.type;
            hpf["slope"] = cfg.out[i].hpf.slope;

            JsonObject lpf = outObj["lpf"].to<JsonObject>();
            lpf["enabled"] = cfg.out[i].lpf.enabled;
            lpf["freq"] = cfg.out[i].lpf.freq;
            lpf["type"] = cfg.out[i].lpf.type;
            lpf["slope"] = cfg.out[i].lpf.slope;

            JsonArray peqArr = outObj["peq"].to<JsonArray>();
            for (int b = 0; b < 8; b++) {
                JsonObject p = peqArr.add<JsonObject>();
                p["enabled"] = cfg.out[i].peq[b].enabled;
                p["type"] = cfg.out[i].peq[b].type;
                p["freq"] = cfg.out[i].peq[b].freq;
                p["gain_db"] = cfg.out[i].peq[b].gain_db;
                p["q"] = cfg.out[i].peq[b].q;
                p["bypass"] = cfg.out[i].peq[b].bypass;
            }

            JsonObject lim = outObj["limiter"].to<JsonObject>();
            lim["enabled"] = cfg.out[i].limiter.enabled;
            lim["threshold_db"] = cfg.out[i].limiter.threshold_db;
            lim["attack_ms"] = cfg.out[i].limiter.attack_ms;
            lim["release_ms"] = cfg.out[i].limiter.release_ms;

            JsonObject dly = outObj["delay"].to<JsonObject>();
            dly["delay_ms"] = cfg.out[i].delay.delay_ms;
            dly["unit"] = cfg.out[i].delay.unit;
            dly["temp_c"] = cfg.out[i].delay.temp_c;
        }

        String json;
        serializeJson(doc, json);
        server.send(200, "application/json", json);
    });

    // 4. Update Master Mute
    server.on("/api/master_mute", HTTP_POST, []() {
        if (!canWrite()) return;
        if (!server.hasArg("plain")) { server.send(400, "text/plain", "Missing body"); return; }
        JsonDocument doc;
        deserializeJson(doc, server.arg("plain"));
        bool m = doc["mute"] | false;
        dspEngine.setMasterMute(m);
        storageManager.markConfigChanged();
        sendOk();
    });

    // 5. Update Channel (In A/B & Out 1..4: Gain, Mute, Polarity, Routing, Name)
    server.on("/api/channel", HTTP_POST, []() {
        if (!canWrite()) return;
        if (!server.hasArg("plain")) { server.send(400, "text/plain", "Missing body"); return; }
        JsonDocument doc;
        deserializeJson(doc, server.arg("plain"));
        String type = doc["type"] | "out";
        uint8_t ch = doc["channel"] | 0;

        if (type == "in" && ch < 2) {
            if (doc.containsKey("gain_db")) dspEngine.setInputGain(ch, doc["gain_db"]);
            if (doc.containsKey("mute")) dspEngine.setInputMute(ch, doc["mute"]);
        } else if (type == "out" && ch < 4) {
            if (doc.containsKey("gain_db")) dspEngine.setOutputGain(ch, doc["gain_db"]);
            if (doc.containsKey("mute")) dspEngine.setOutputMute(ch, doc["mute"]);
            if (doc.containsKey("polarity_invert")) dspEngine.setOutputPolarity(ch, doc["polarity_invert"]);
            if (doc.containsKey("source")) dspEngine.setOutputSource(ch, doc["source"]);
        }
        storageManager.markConfigChanged();
        sendOk();
    });

    // 6. Update Output Mode (Mode 1: Stereo Pair 1-2 & 3-4 Linked vs Mode 2: 4-Way Individual)
    server.on("/api/mode", HTTP_POST, []() {
        if (!canWrite()) return;
        if (!server.hasArg("plain")) { server.send(400, "text/plain", "Missing body"); return; }
        JsonDocument doc;
        deserializeJson(doc, server.arg("plain"));
        uint8_t m = doc["out_mode"] | 0;
        dspEngine.setOutMode(m); // tanpa reset filter/delay -> tanpa glitch
        storageManager.markConfigChanged();
        sendOk();
    });

    // 7. Update PEQ Band (Input 0..1 atau Output 0..3)
    server.on("/api/peq", HTTP_POST, []() {
        if (!canWrite()) return;
        if (!server.hasArg("plain")) { server.send(400, "text/plain", "Missing body"); return; }
        JsonDocument doc;
        deserializeJson(doc, server.arg("plain"));
        uint8_t target = doc["target"] | 0;
        uint8_t band = doc["band"] | 0;
        JsonObject p = doc["config"];

        bool en = p["enabled"] | true;
        uint8_t type = p["type"] | 0;
        float freq = p["freq"] | 1000.0f;
        float gain = p["gain_db"] | 0.0f;
        float q = p["q"] | 1.0f;
        bool byp = p["bypass"] | false;

        if (target < 2) {
            dspEngine.setInputPeq(target, band, en, type, freq, gain, q, byp);
        } else {
            dspEngine.setOutputPeq(target - 2, band, en, type, freq, gain, q, byp);
        }
        storageManager.markConfigChanged();
        sendOk();
    });

    // 8. Update Crossover HPF / LPF (Lengkap On/Off, Freq, Tipe, Slope)
    server.on("/api/xover", HTTP_POST, []() {
        if (!canWrite()) return;
        if (!server.hasArg("plain")) { server.send(400, "text/plain", "Missing body"); return; }
        JsonDocument doc;
        deserializeJson(doc, server.arg("plain"));
        uint8_t ch = doc["channel"] | 0;
        String typeStr = doc["type"] | "hpf";
        JsonObject c = doc["config"];

        bool en = c["enabled"] | false;
        float freq = c["freq"] | 100.0f;
        uint8_t ft = c["type"] | 1;
        uint8_t slope = c["slope"] | 24;

        if (typeStr == "hpf") {
            dspEngine.setOutputHpf(ch, en, freq, ft, slope);
        } else {
            dspEngine.setOutputLpf(ch, en, freq, ft, slope);
        }
        storageManager.markConfigChanged();
        sendOk();
    });

    // 9. Quick Crossover (2-Way, 3-Way, 4-Way)
    server.on("/api/quick_xover", HTTP_POST, []() {
        if (!canWrite()) return;
        if (!server.hasArg("plain")) { server.send(400, "text/plain", "Missing body"); return; }
        JsonDocument doc;
        deserializeJson(doc, server.arg("plain"));
        uint8_t type = doc["type"] | 2;
        static DspPreset cfg;
        cfg = dspEngine.getConfig();
        storageManager.applyQuickCrossover(cfg, type);
        dspEngine.setConfig(cfg);
        storageManager.markConfigChanged();
        sendOk();
    });

    // 10. Update Limiter (Lengkap On/Off, Threshold, Attack, Release)
    server.on("/api/limiter", HTTP_POST, []() {
        if (!canWrite()) return;
        if (!server.hasArg("plain")) { server.send(400, "text/plain", "Missing body"); return; }
        JsonDocument doc;
        deserializeJson(doc, server.arg("plain"));
        uint8_t ch = doc["channel"] | 0;
        bool en = doc["enabled"] | true;
        float th = doc["threshold_db"] | 0.0f;
        float att = doc["attack_ms"] | 1.0f;
        float rel = doc["release_ms"] | 200.0f;
        dspEngine.setOutputLimiter(ch, en, th, att, rel);
        storageManager.markConfigChanged();
        sendOk();
    });

    // 11. Update Delay (Lengkap ms, unit, suhu udara)
    server.on("/api/delay", HTTP_POST, []() {
        if (!canWrite()) return;
        if (!server.hasArg("plain")) { server.send(400, "text/plain", "Missing body"); return; }
        JsonDocument doc;
        deserializeJson(doc, server.arg("plain"));
        uint8_t ch = doc["channel"] | 0;
        float d = doc["delay_ms"] | 0.0f;
        uint8_t unit = doc["unit"] | 0;
        float temp = doc["temp_c"] | 20.0f;
        dspEngine.setOutputDelay(ch, d, unit, temp);
        storageManager.markConfigChanged();
        sendOk();
    });

    // 12. Daftar Lengkap Slot Preset (Slot 0..10)
    server.on("/api/presets", HTTP_GET, []() {
        JsonDocument doc;
        doc["current_slot"] = storageManager.getCurrentSlot();
        JsonArray arr = doc["presets"].to<JsonArray>();
        char nameBuf[32];
        for (uint8_t s = 0; s <= 10; s++) {
            JsonObject p = arr.add<JsonObject>();
            p["slot"] = s;
            storageManager.getSlotName(s, nameBuf, sizeof(nameBuf));
            p["name"] = nameBuf;
            p["is_current"] = (s == storageManager.getCurrentSlot());
            p["is_factory"] = (s == 0);
        }
        String json;
        serializeJson(doc, json);
        server.send(200, "application/json", json);
    });

    // 13. Preset Load & Save & Rename
    server.on("/api/preset/load", HTTP_POST, []() {
        if (!canWrite()) return;
        if (!server.hasArg("plain")) { server.send(400, "text/plain", "Missing body"); return; }
        JsonDocument doc;
        deserializeJson(doc, server.arg("plain"));
        uint8_t slot = doc["slot"] | 1;
        static DspPreset p;
        dspEngine.setMasterMute(true);
        delay(25);
        bool ok = storageManager.loadPreset(slot, p);
        if (ok) {
            dspEngine.setConfig(p);
            storageManager.setCurrentSlot(slot);
        }
        delay(25);
        dspEngine.setMasterMute(false);
        if (ok) {
            sendOk();
        } else {
            server.send(404, "application/json", "{\"status\":\"error\",\"msg\":\"Gagal memuat preset\"}");
        }
    });

    server.on("/api/preset/save", HTTP_POST, []() {
        if (!canWrite()) return;
        if (!server.hasArg("plain")) { server.send(400, "text/plain", "Missing body"); return; }
        JsonDocument doc;
        deserializeJson(doc, server.arg("plain"));
        uint8_t slot = doc["slot"] | 1;
        dspEngine.setMasterMute(true);
        delay(25);
        bool ok = storageManager.savePreset(slot, dspEngine.getConfig());
        delay(25);
        dspEngine.setMasterMute(false);
        if (ok) {
            sendOk();
        } else {
            server.send(500, "application/json", "{\"status\":\"error\",\"msg\":\"Gagal menyimpan preset\"}");
        }
    });

    server.on("/api/preset/rename", HTTP_POST, []() {
        if (!canWrite()) return;
        if (!server.hasArg("plain")) { server.send(400, "text/plain", "Missing body"); return; }
        JsonDocument doc;
        deserializeJson(doc, server.arg("plain"));
        uint8_t slot = doc["slot"] | 1;
        const char* name = doc["name"] | "";
        if (!name[0]) {
            server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"Nama kosong\"}");
            return;
        }
        if (storageManager.renamePreset(slot, name)) {
            sendOk();
        } else {
            server.send(500, "application/json", "{\"status\":\"error\",\"msg\":\"Gagal ganti nama\"}");
        }
    });

    // 13b. Salin preset ke slot lain (slot tujuan ditimpa, slot aktif tidak berubah)
    server.on("/api/preset/copy", HTTP_POST, []() {
        if (!canWrite()) return;
        if (!server.hasArg("plain")) { server.send(400, "text/plain", "Missing body"); return; }
        JsonDocument doc;
        deserializeJson(doc, server.arg("plain"));
        int src = doc["src"] | -1;
        int dst = doc["dst"] | -1;
        if (src < 0 || src > StorageManager::MAX_USER_PRESETS || dst < 1 || dst > StorageManager::MAX_USER_PRESETS || src == dst) {
            server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"Nomor slot tidak valid\"}");
            return;
        }
        if (storageManager.copyPreset((uint8_t)src, (uint8_t)dst)) sendOk();
        else server.send(500, "application/json", "{\"status\":\"error\",\"msg\":\"Gagal menyalin preset\"}");
    });

    // 14. Setup & WiFi Remote Configuration
    server.on("/api/setup", HTTP_POST, []() {
        if (!canWrite()) return;
        if (!server.hasArg("plain")) { server.send(400, "text/plain", "Missing body"); return; }
        JsonDocument doc;
        deserializeJson(doc, server.arg("plain"));
        SetupConfig su = dspEngine.getConfig().setup;

        if (doc.containsKey("wifi_ssid")) {
            strlcpy(su.wifi_ssid, doc["wifi_ssid"] | "", sizeof(su.wifi_ssid));
        }
        if (doc.containsKey("wifi_pass")) {
            strlcpy(su.wifi_pass, doc["wifi_pass"] | "", sizeof(su.wifi_pass));
        }
        if (doc.containsKey("web_access")) {
            su.web_access = doc["web_access"];
        }
        uint8_t newWifiMode = su.wifi_mode;
        bool wifiModeChanged = false;
        if (doc.containsKey("wifi_mode")) {
            newWifiMode = doc["wifi_mode"];
            if (newWifiMode > 2) newWifiMode = DSP_WIFI_AP;
            if (newWifiMode != su.wifi_mode) {
                su.wifi_mode = newWifiMode;
                wifiModeChanged = true;
            }
        }

        dspEngine.setSetup(su); // hanya setup, audio tidak terganggu
        storageManager.markConfigChanged();
        storageManager.saveCurrentImmediately();

        sendOk();

        if (wifiModeChanged) {
            webServerDsp.setWifiMode(newWifiMode);
        }
    });

    // 15a. BACKUP semua preset (slot 1..10) -> file JSON
    //      Isi tiap slot = struct DspPreset mentah (base64) + CRC32 bawaan, jadi restore bisa memvalidasi
    server.on("/api/backup", HTTP_GET, []() {
        if (!canWrite()) return;
        storageManager.saveCurrentImmediately(); // isi slot aktif yang paling baru
        static DspPreset p;
        static char b64[((sizeof(DspPreset) + 2) / 3) * 4 + 4];
        String out;
        out.reserve(sizeof(b64) * StorageManager::MAX_USER_PRESETS + 256);
        out += "{\"type\":\"dlms-backup\",\"version\":1,\"preset_size\":";
        out += (unsigned)sizeof(DspPreset);
        out += ",\"current_slot\":";
        out += storageManager.getCurrentSlot();
        out += ",\"slots\":[";
        bool first = true;
        for (uint8_t slot = 1; slot <= StorageManager::MAX_USER_PRESETS; slot++) {
            if (!storageManager.loadPreset(slot, p)) continue; // slot kosong dilewati
            size_t olen = 0;
            if (mbedtls_base64_encode((unsigned char*)b64, sizeof(b64), &olen, (const unsigned char*)&p, sizeof(DspPreset)) != 0) continue;
            b64[olen] = '\0';
            if (!first) out += ',';
            first = false;
            out += "{\"slot\":";
            out += slot;
            out += ",\"data\":\"";
            out += b64;
            out += "\"}";
        }
        out += "]}";
        server.sendHeader("Content-Disposition", "attachment; filename=\"dlms-backup.json\"");
        server.send(200, "application/json", out);
    });

    // 15b. RESTORE dari file backup: hanya preset yang lolos cek ukuran, magic & CRC yang ditulis
    server.on("/api/restore", HTTP_POST, []() {
        if (!canWrite()) return;
        if (!server.hasArg("plain")) { server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"Data kosong\"}"); return; }
        String body = server.arg("plain");
        if (body.indexOf("\"dlms-backup\"") < 0) {
            server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"Bukan file backup DLMS\"}");
            return;
        }
        int ps = body.indexOf("\"preset_size\":");
        if (ps < 0 || (size_t)body.substring(ps + 14).toInt() != sizeof(DspPreset)) {
            server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"Backup dari versi firmware lain\"}");
            return;
        }
        static DspPreset p;
        int restored = 0, rejected = 0, pos = 0;
        while (true) {
            int s = body.indexOf("\"slot\":", pos);
            if (s < 0) break;
            int slot = body.substring(s + 7).toInt();
            int d = body.indexOf("\"data\":\"", s);
            if (d < 0) break;
            d += 8;
            int e = body.indexOf('"', d);
            if (e < 0) break;
            pos = e + 1;
            size_t olen = 0;
            bool ok = slot >= 1 && slot <= StorageManager::MAX_USER_PRESETS &&
                      mbedtls_base64_decode((unsigned char*)&p, sizeof(DspPreset), &olen,
                                            (const unsigned char*)body.c_str() + d, e - d) == 0 &&
                      olen == sizeof(DspPreset) && p.magic == 0x444C4D53 &&
                      p.crc32 == StorageManager::calculateCrc32(p);
            if (ok && storageManager.writeSlotKeepCurrent((uint8_t)slot, p)) restored++;
            else rejected++;
        }
        // Muat ulang slot aktif ke DSP agar langsung terpakai
        static DspPreset cur;
        dspEngine.setMasterMute(true);
        delay(25);
        if (storageManager.loadPreset(storageManager.getCurrentSlot(), cur)) dspEngine.setConfig(cur);
        // WiFi tetap seperti sekarang (halaman web jangan sampai putus)
        SetupConfig su = dspEngine.getConfig().setup;
        su.wifi_mode = webServerDsp.getWifiMode();
        dspEngine.setSetup(su);
        delay(25);
        dspEngine.setMasterMute(false);

        char buf[96];
        snprintf(buf, sizeof(buf), "{\"status\":\"%s\",\"restored\":%d,\"rejected\":%d,\"ver\":%lu}",
                 restored > 0 ? "ok" : "error", restored, rejected, (unsigned long)dspEngine.getConfigVersion());
        server.send(restored > 0 ? 200 : 400, "application/json", buf);
    });

    // 15c. UPDATE FIRMWARE (OTA) — upload file .bin, wajib kode PIN yang sama dengan Factory Reset
    static bool s_otaOk = false;
    static String s_otaErr;
    server.on("/api/ota", HTTP_POST, []() {
        // Dipanggil setelah upload selesai
        if (s_otaOk) {
            server.send(200, "application/json", "{\"status\":\"ok\"}");
            delay(800);
            ESP.restart();
        }
        if (Update.isRunning()) Update.abort();
        g_dspStorageBusy = false;
        dspEngine.setMasterMute(false);
        String msg = s_otaErr.length() ? s_otaErr : String("Upload gagal");
        msg.replace("\"", "'");
        server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"" + msg + "\"}");
    }, []() {
        HTTPUpload& up = server.upload();
        if (up.status == UPLOAD_FILE_START) {
            s_otaOk = false;
            s_otaErr = "";
            const char* why = webWriteDenied();
            if (why) { s_otaErr = (why[0] == 'r') ? "Mode Lihat saja" : "Password web salah"; return; }
            if (server.arg("pin") != "0000") { s_otaErr = "Kode PIN salah"; return; }
            // Audio diam selama flash ditulis (mencegah bunyi aneh di speaker)
            dspEngine.setMasterMute(true);
            g_dspStorageBusy = true;
            Serial.printf("[OTA] Mulai: %s\n", up.filename.c_str());
            if (!Update.begin(UPDATE_SIZE_UNKNOWN)) s_otaErr = Update.errorString();
        } else if (up.status == UPLOAD_FILE_WRITE) {
            if (s_otaErr.length() == 0 && Update.write(up.buf, up.currentSize) != up.currentSize) {
                s_otaErr = Update.errorString();
            }
        } else if (up.status == UPLOAD_FILE_END) {
            if (s_otaErr.length() == 0) {
                if (Update.end(true)) {
                    s_otaOk = true;
                    Serial.printf("[OTA] Selesai: %u byte, restart...\n", (unsigned)up.totalSize);
                } else {
                    s_otaErr = Update.errorString();
                }
            }
        } else if (up.status == UPLOAD_FILE_ABORTED) {
            s_otaErr = "Upload terputus";
        }
    });

    // 15. Factory Reset
    server.on("/api/factory_reset", HTTP_POST, []() {
        if (!canWrite()) return;
        // Wajib kode PIN yang sama dengan menu LCD (0000)
        JsonDocument doc;
        deserializeJson(doc, server.arg("plain"));
        const char* code = doc["code"] | "";
        if (strcmp(code, "0000") != 0) {
            server.send(403, "application/json", "{\"status\":\"error\",\"msg\":\"Kode PIN salah\"}");
            return;
        }
        storageManager.factoryReset();
        dspEngine.setConfig(StorageManager::getFactoryPreset());
        // Reset dari web: WiFi tetap menyala agar halaman tidak putus; status di menu disamakan
        SetupConfig su = dspEngine.getConfig().setup;
        su.wifi_mode = webServerDsp.getWifiMode();
        dspEngine.setSetup(su);
        sendOk();
    });

    // Captive Portal Endpoints
    server.on("/generate_204", HTTP_GET, []() { server.send_P(200, "text/html", INDEX_HTML); });
    server.on("/hotspot-detect.html", HTTP_GET, []() { server.send_P(200, "text/html", INDEX_HTML); });
    server.on("/canonical.html", HTTP_GET, []() { server.send_P(200, "text/html", INDEX_HTML); });
    server.on("/connecttest.txt", HTTP_GET, []() { server.send(200, "text/plain", "Microsoft Connect Test"); });
    server.on("/ncsi.txt", HTTP_GET, []() { server.send(200, "text/plain", "Microsoft NCSI"); });

    server.onNotFound([]() {
        server.send_P(200, "text/html", INDEX_HTML);
    });
}
