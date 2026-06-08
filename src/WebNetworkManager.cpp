#include "WebNetworkManager.h"
#include <WiFi.h>

WebNetworkManager::WebNetworkManager(DoorController& controller, RemoteHandler& remote, CurrentSensor& currentSensor) 
    : _controller(controller), _remote(remote), _currentSensor(currentSensor), _server(80), _configModeActive(false) {}

void WebNetworkManager::begin() {
    // Read the boot mode from Preferences
    Preferences settings;
    settings.begin("settings", false);
    _configModeActive = settings.getBool("config_mode", false);
    
    // Check if physical BOOT button (GPIO 0) is held LOW during boot
    pinMode(0, INPUT_PULLUP);
    delay(10);
    if (digitalRead(0) == LOW) {
        _configModeActive = true;
        settings.putBool("config_mode", true);
        Serial.println("BOOT button pressed! Entering Configuration Mode.");
    }
    settings.end();

    _wifiPrefs.begin("wifi_creds", true); // read-only
    String ssid = _wifiPrefs.getString("ssid", DEFAULT_WIFI_SSID);
    String pass = _wifiPrefs.getString("pass", DEFAULT_WIFI_PASS);
    _wifiPrefs.end();

    if (_configModeActive) {
        Serial.println("Booting in CONFIGURATION MODE (WiFi AP Active)...");
        WiFi.disconnect();
        WiFi.mode(WIFI_AP);
        WiFi.softAP("Brama_Konfiguracja", "12345678");
        Serial.print("Configuration Hotspot Active. IP: ");
        Serial.println(WiFi.softAPIP());
    } else {
        Serial.print("Connecting to WiFi Station: ");
        Serial.println(ssid);
        WiFi.mode(WIFI_STA);
        WiFi.begin(ssid.c_str(), pass.c_str());
        
        int retries = 0;
        while (WiFi.status() != WL_CONNECTED && retries < 60) { // 30 seconds timeout
            delay(500);
            Serial.print(".");
            if (retries > 0 && retries % 10 == 0) {
                Serial.printf(" [Status: %d] ", WiFi.status());
            }
            retries++;
        }

        if (WiFi.status() == WL_CONNECTED) {
            Serial.println("\nWiFi Connected!");
            Serial.print("IP Address: ");
            Serial.println(WiFi.localIP());
            
            // Calibrate only on first boot if no calibration is saved
            if (!_currentSensor.isCalibratedFromNVS()) {
                delay(1000);
                _currentSensor.calibrateZero();
            }
        } else {
            Serial.println("\nWiFi Connection Failed! Falling back to CONFIGURATION MODE...");
            WiFi.disconnect();
            WiFi.mode(WIFI_AP);
            WiFi.softAP("Brama_Konfiguracja", "12345678");
            _configModeActive = true;
            
            Serial.print("Hotspot Active (Fallback). IP: ");
            Serial.println(WiFi.softAPIP());
        }
    }

    // --- NTP Setup (Time) ---
    configTime(3600, 3600, "pool.ntp.org");

    // --- OTA Setup ---
    ArduinoOTA.setHostname("garage-door-controller");
    ArduinoOTA.onStart([]() { Serial.println("Start updating"); });
    ArduinoOTA.onEnd([]() { Serial.println("\nEnd"); });
    ArduinoOTA.onError([](ota_error_t error) { Serial.printf("Error[%u]\n", error); });
    ArduinoOTA.begin();

    // --- Web Server Setup ---
    _server.on("/", HTTP_GET, std::bind(&WebNetworkManager::handleRoot, this));
    _server.on("/open", HTTP_GET, std::bind(&WebNetworkManager::handleOpen, this));
    _server.on("/close", HTTP_GET, std::bind(&WebNetworkManager::handleClose, this));
    _server.on("/stop", HTTP_GET, std::bind(&WebNetworkManager::handleStop, this));
    
    // Learning
    _server.on("/start_learning", HTTP_GET, std::bind(&WebNetworkManager::handleStartLearning, this));
    
    // Settings configuration
    _server.on("/save_config", HTTP_POST, std::bind(&WebNetworkManager::handleSaveConfig, this));
    
    // Remote Management
    _server.on("/create_remote", HTTP_GET, std::bind(&WebNetworkManager::handleCreateRemote, this));
    _server.on("/pair", HTTP_GET, std::bind(&WebNetworkManager::handleStartPairing, this));
    _server.on("/cancel_pairing", HTTP_GET, std::bind(&WebNetworkManager::handleCancelPairing, this));
    _server.on("/delete_remote", HTTP_GET, std::bind(&WebNetworkManager::handleRemoveRemote, this));
    _server.on("/rename_remote", HTTP_GET, std::bind(&WebNetworkManager::handleRenameRemote, this));
    
    // API & Mode Control
    _server.on("/api/status", HTTP_GET, std::bind(&WebNetworkManager::handleGetStatusJson, this));
    _server.on("/api/logs", HTTP_GET, std::bind(&WebNetworkManager::handleGetLogsJson, this));
    _server.on("/calibrate_zero", HTTP_GET, std::bind(&WebNetworkManager::handleCalibrateZero, this));
    _server.on("/set_mode", HTTP_GET, std::bind(&WebNetworkManager::handleSetMode, this));
    
    _server.begin();
}

void WebNetworkManager::update() {
    ArduinoOTA.handle();
    _server.handleClient();
}

void WebNetworkManager::handleRoot() {
    _server.send(200, "text/html", getHTML());
}

void WebNetworkManager::handleOpen() {
    _controller.commandOpen();
    _server.sendHeader("Location", "/");
    _server.send(303);
}

void WebNetworkManager::handleClose() {
    _controller.commandClose();
    _server.sendHeader("Location", "/");
    _server.send(303);
}

void WebNetworkManager::handleStop() {
    _controller.commandStop();
    _server.sendHeader("Location", "/");
    _server.send(303);
}


void WebNetworkManager::handleStartLearning() {
    _controller.startLearning();
    _server.sendHeader("Location", "/");
    _server.send(303);
}

void WebNetworkManager::handleSaveConfig() {
    // 1. General Config Settings
    bool invert = _server.hasArg("motor_invert") && (_server.arg("motor_invert") == "true" || _server.arg("motor_invert") == "1");
    uint16_t deltaI = _server.hasArg("delta_i") ? _server.arg("delta_i").toInt() : DEFAULT_DELTA_I_MA;
    
    _controller.saveSettings(invert, deltaI);

    // 2. WiFi Settings (triggers reboot if changed)
    if (_server.hasArg("wifi_ssid") && _server.hasArg("wifi_pass")) {
        String newSsid = _server.arg("wifi_ssid");
        String newPass = _server.arg("wifi_pass");
        
        _wifiPrefs.begin("wifi_creds", true);
        String oldSsid = _wifiPrefs.getString("ssid", DEFAULT_WIFI_SSID);
        String oldPass = _wifiPrefs.getString("pass", DEFAULT_WIFI_PASS);
        _wifiPrefs.end();

        if (newSsid.length() > 0 && (newSsid != oldSsid || newPass != oldPass)) {
            _wifiPrefs.begin("wifi_creds", false);
            _wifiPrefs.putString("ssid", newSsid);
            _wifiPrefs.putString("pass", newPass);
            _wifiPrefs.end();
            
            // Clear config mode so we boot into normal mode next time
            Preferences settings;
            settings.begin("settings", false);
            settings.putBool("config_mode", false);
            settings.end();
            
            String response = "<html><head><meta charset='UTF-8'><meta http-equiv='refresh' content='5;url=/'></head><body style='font-family:sans-serif; text-align:center; padding-top:50px; background:#0b0f19; color:white;'>";
            response += "<h2>Zapisano nowe dane WiFi! Restartowanie sterownika...</h2>";
            response += "<p>SSID: " + newSsid + "</p>";
            response += "<p>Sterownik spróbuje połączyć się z nową siecią za 5 sekund.</p></body></html>";
            _server.send(200, "text/html", response);
            
            Serial.println("New WiFi details saved. Rebooting...");
            delay(1500);
            ESP.restart();
            return;
        }
    }

    _server.sendHeader("Location", "/");
    _server.send(303);
}

void WebNetworkManager::handleCreateRemote() {
    if (_server.hasArg("name")) {
        _remote.createRemote(_server.arg("name"));
    }
    _server.sendHeader("Location", "/");
    _server.send(303);
}

void WebNetworkManager::handleStartPairing() {
    if (_server.hasArg("rIdx") && _server.hasArg("bIdx")) {
        int rIdx = _server.arg("rIdx").toInt();
        int bIdx = _server.arg("bIdx").toInt();
        _remote.startPairing(rIdx, bIdx);
        _server.send(200, "text/plain", "OK");
    } else {
        _server.send(400, "text/plain", "Missing args");
    }
}

void WebNetworkManager::handleCancelPairing() {
    _remote.cancelPairing();
    _server.send(200, "text/plain", "OK");
}

void WebNetworkManager::handleRemoveRemote() {
    if (_server.hasArg("rIdx")) {
        int rIdx = _server.arg("rIdx").toInt();
        _remote.removeRemote(rIdx);
    }
    _server.sendHeader("Location", "/");
    _server.send(303);
}

void WebNetworkManager::handleRenameRemote() {
    if (_server.hasArg("rIdx") && _server.hasArg("name")) {
        int rIdx = _server.arg("rIdx").toInt();
        _remote.renameRemote(rIdx, _server.arg("name"));
    }
    _server.sendHeader("Location", "/");
    _server.send(303);
}

void WebNetworkManager::handleGetStatusJson() {
    String stateStr;
    DoorState s = _controller.getState();
    switch(s) {
        case DOOR_IDLE: stateStr = "BEZCZYNNA"; break;
        case DOOR_OPENING: stateStr = "OTWIERANIE"; break;
        case DOOR_CLOSING: stateStr = "ZAMYKANIE"; break;
        case DOOR_OPEN: stateStr = "OTWARTA"; break;
        case DOOR_CLOSED: stateStr = "ZAMKNIĘTA"; break;
        case DOOR_STOPPED_MIDWAY: stateStr = "ZATRZYMANA"; break;
        case DOOR_LEARNING_START: stateStr = "ROZPOCZĘCIE KALIBRACJI"; break;
        case DOOR_LEARNING_OPENING: stateStr = "KALIBRACJA (OTWIERANIE)"; break;
        case DOOR_LEARNING_CLOSING: stateStr = "KALIBRACJA (ZAMYKANIE)"; break;
        case DOOR_LEARNING_REOPENING: stateStr = "KALIBRACJA (OD-OTWIERANIE)"; break;
    }

    String json = "{";
    json += "\"state\":\"" + String(s) + "\",";
    json += "\"stateStr\":\"" + stateStr + "\",";
    json += "\"wifiRSSI\":" + String(WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0) + ",";
    json += "\"wifiSSID\":\"" + (WiFi.status() == WL_CONNECTED ? WiFi.SSID() : "") + "\",";
    json += "\"isLearning\":" + String(_controller.isLearning() ? "true" : "false") + ",";
    json += "\"learningCycle\":" + String(_controller.getLearningCycle()) + ",";
    json += "\"speed\":" + String(_controller.getActiveSpeed()) + ",";
    json += "\"currentmA\":" + String((int)_controller.getActiveCurrent()) + ",";
    json += "\"position\":" + String(_controller.getPositionPercent()) + ",";
    json += "\"limitOpen\":" + String(_controller.isLimitOpenPressed() ? "true" : "false") + ",";
    json += "\"limitClose\":" + String(_controller.isLimitClosePressed() ? "true" : "false") + ",";
    json += "\"safetyTriggered\":" + String(_controller.isSafetyTriggered() ? "true" : "false") + ",";
    json += "\"rawGP16\":" + String(digitalRead(16)) + ",";
    json += "\"rawGP13\":" + String(digitalRead(13)) + ",";
    json += "\"rawGP19\":" + String(digitalRead(19)) + ",";
    json += "\"rawGP18\":" + String(digitalRead(18)) + ",";
    json += "\"avgOpenTime\":" + String(_controller.getAvgOpenTime()) + ",";
    json += "\"avgCloseTime\":" + String(_controller.getAvgCloseTime()) + ",";
    json += "\"deltaI\":" + String(_controller.getDeltaI()) + ",";
    json += "\"motorInverted\":" + String(_controller.isMotorInverted() ? "true" : "false") + ",";
    json += "\"configMode\":" + String(_configModeActive ? "true" : "false") + ",";
    json += "\"pairingMode\":" + String(_remote.isPairing() ? "true" : "false") + ",";
    json += "\"pairingRemoteIdx\":" + String(_remote.getPairingRemoteIdx()) + ",";
    json += "\"pairingButtonIdx\":" + String(_remote.getPairingButtonIdx()) + ",";
    
    // Remotes list
    json += "\"remotes\":[";
    const auto& remotes = _remote.getRemotes();
    for (size_t i = 0; i < remotes.size(); i++) {
        json += "{";
        json += "\"name\":\"" + remotes[i].name + "\",";
        json += "\"b0\":" + String(remotes[i].buttonCodes[0]) + ",";
        json += "\"b1\":" + String(remotes[i].buttonCodes[1]) + ",";
        json += "\"b2\":" + String(remotes[i].buttonCodes[2]) + ",";
        json += "\"b3\":" + String(remotes[i].buttonCodes[3]);
        json += "}";
        if (i < remotes.size() - 1) json += ",";
    }
    json += "],";

    // Arrays
    json += "\"lastRunCurrents\":[";
    const auto& lastRun = _controller.getLastRunCurrents();
    for (size_t i = 0; i < lastRun.size(); i++) {
        json += String(lastRun[i]);
        if (i < lastRun.size() - 1) json += ",";
    }
    json += "],";
    
    json += "\"profileOpen\":[";
    const uint16_t* profOpen = _controller.getProfileOpen();
    for (int i = 0; i < 50; i++) {
        json += String(profOpen[i]);
        if (i < 49) json += ",";
    }
    json += "],";
    
    json += "\"profileClose\":[";
    const uint16_t* profClose = _controller.getProfileClose();
    for (int i = 0; i < 50; i++) {
        json += String(profClose[i]);
        if (i < 49) json += ",";
    }
    json += "]";
    json += "}";
    
    _server.send(200, "application/json", json);
}

void WebNetworkManager::handleGetLogsJson() {
    String json = "[";
    const auto& logs = _controller.getEventLogs();
    for (size_t i = 0; i < logs.size(); i++) {
        json += "{\"time\":\"" + logs[i].timeStr + "\",\"msg\":\"" + logs[i].message + "\"}";
        if (i < logs.size() - 1) json += ",";
    }
    json += "]";
    _server.send(200, "application/json", json);
}

void WebNetworkManager::handleCalibrateZero() {
    _currentSensor.calibrateZero();
    _server.send(200, "text/plain", "OK");
}

void WebNetworkManager::handleSetMode() {
    if (_server.hasArg("config")) {
        bool target = _server.arg("config") == "1";
        Preferences settings;
        settings.begin("settings", false);
        settings.putBool("config_mode", target);
        settings.end();
        
        String msg = target ? "Uruchamianie w trybie konfiguracji (Hotspot)..." : "Uruchamianie w trybie normalnym...";
        String response = "<html><head><meta charset='UTF-8'><meta http-equiv='refresh' content='4;url=/'></head><body style='font-family:sans-serif; text-align:center; padding-top:50px; background:#0b0f19; color:white;'>";
        response += "<h2>" + msg + " Restartowanie urządzenia...</h2>";
        response += "<p>Proszę czekać...</p></body></html>";
        _server.send(200, "text/html", response);
        
        delay(1000);
        ESP.restart();
    } else {
        _server.send(400, "text/plain", "Missing config parameter");
    }
}

String WebNetworkManager::getHTML() {
    _wifiPrefs.begin("wifi_creds", true);
    String currentSsid = _wifiPrefs.getString("ssid", DEFAULT_WIFI_SSID);
    _wifiPrefs.end();

    String html = R"rawhtml(
<!DOCTYPE html>
<html lang="pl">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>Garaż — Panel Sterowania</title>
    <script src="https://cdn.jsdelivr.net/npm/chart.js"></script>
    <link href="https://fonts.googleapis.com/css2?family=Outfit:wght@300;400;500;600;700&display=swap" rel="stylesheet">
    <style>
        :root {
            --bg-color: #070913;
            --card-bg: rgba(16, 22, 40, 0.65);
            --primary: #5f52ee;
            --primary-hover: #4e40db;
            --primary-glow: rgba(95, 82, 238, 0.4);
            --success: #059669;
            --success-glow: rgba(5, 150, 105, 0.3);
            --danger: #e11d48;
            --danger-glow: rgba(225, 29, 72, 0.3);
            --warning: #d97706;
            --warning-glow: rgba(217, 119, 6, 0.3);
            --text-main: #f3f4f6;
            --text-muted: #9ca3af;
            --border-color: rgba(255, 255, 255, 0.08);
            --neon-blue: #38bdf8;
        }

        * {
            box-sizing: border-box;
            margin: 0;
            padding: 0;
            font-family: 'Outfit', sans-serif;
            -webkit-tap-highlight-color: transparent;
        }

        body {
            background-color: var(--bg-color);
            background-image: 
                radial-gradient(at 0% 0%, rgba(95, 82, 238, 0.15) 0px, transparent 50%),
                radial-gradient(at 100% 100%, rgba(5, 150, 105, 0.1) 0px, transparent 50%),
                radial-gradient(at 50% 50%, rgba(56, 189, 248, 0.05) 0px, transparent 40%);
            color: var(--text-main);
            min-height: 100vh;
            display: flex;
            flex-direction: column;
            align-items: center;
            overflow-x: hidden;
        }

        .container {
            width: 100%;
            max-width: 750px;
            padding: 24px 16px;
            display: flex;
            flex-direction: column;
            gap: 24px;
        }

        header {
            display: flex;
            justify-content: space-between;
            align-items: center;
            padding: 10px 0;
            border-bottom: 1px solid var(--border-color);
            margin-bottom: 8px;
        }

        .header-title h1 {
            font-weight: 700;
            font-size: 1.8rem;
            letter-spacing: -0.5px;
            background: linear-gradient(to right, #a5b4fc, #38bdf8);
            -webkit-background-clip: text;
            -webkit-text-fill-color: transparent;
        }

        .header-title p {
            color: var(--text-muted);
            font-size: 0.9rem;
            margin-top: 2px;
        }

        .mode-badge {
            font-size: 0.8rem;
            font-weight: 700;
            padding: 6px 12px;
            border-radius: 20px;
            letter-spacing: 0.5px;
            text-transform: uppercase;
        }
        
        .mode-normal {
            background: rgba(5, 150, 105, 0.15);
            color: #34d399;
            border: 1px solid rgba(5, 150, 105, 0.3);
        }

        .mode-config {
            background: rgba(217, 119, 6, 0.15);
            color: #fbbf24;
            border: 1px solid rgba(217, 119, 6, 0.3);
            animation: pulse 2s infinite;
        }

        .card {
            background: var(--card-bg);
            backdrop-filter: blur(16px);
            -webkit-backdrop-filter: blur(16px);
            border: 1px solid var(--border-color);
            border-radius: 20px;
            padding: 24px;
            box-shadow: 0 15px 35px rgba(0, 0, 0, 0.4);
            transition: transform 0.3s ease, box-shadow 0.3s ease;
        }

        .card h2 {
            font-size: 1.25rem;
            font-weight: 600;
            color: white;
            margin-bottom: 16px;
            display: flex;
            align-items: center;
            gap: 8px;
        }

        .status-header {
            display: flex;
            align-items: center;
            justify-content: space-between;
            margin-bottom: 16px;
        }

        .status-title {
            font-size: 0.95rem;
            color: var(--text-muted);
            font-weight: 500;
            text-transform: uppercase;
            letter-spacing: 0.5px;
        }

        .status-badge {
            font-weight: 700;
            font-size: 1rem;
            padding: 6px 16px;
            border-radius: 30px;
            text-transform: uppercase;
            letter-spacing: 0.5px;
        }

        .state-idle { background: rgba(156, 163, 175, 0.15); color: #d1d5db; border: 1px solid rgba(156, 163, 175, 0.3); }
        .state-opening { background: rgba(56, 189, 248, 0.15); color: #38bdf8; border: 1px solid rgba(56, 189, 248, 0.4); animation: flash 1.5s infinite; }
        .state-closing { background: rgba(245, 158, 11, 0.15); color: #fbbf24; border: 1px solid rgba(245, 158, 11, 0.4); animation: flash 1.5s infinite; }
        .state-open { background: rgba(5, 150, 105, 0.15); color: #34d399; border: 1px solid rgba(5, 150, 105, 0.4); }
        .state-closed { background: rgba(225, 29, 72, 0.15); color: #fda4af; border: 1px solid rgba(225, 29, 72, 0.4); }
        .state-stopped { background: rgba(168, 85, 247, 0.15); color: #d8b4fe; border: 1px solid rgba(168, 85, 247, 0.4); }
        .state-learning { background: rgba(244, 63, 94, 0.15); color: #f43f5e; border: 1px solid rgba(244, 63, 94, 0.4); animation: flash 1s infinite; }

        @keyframes flash {
            0%, 100% { opacity: 1; }
            50% { opacity: 0.65; }
        }

        @keyframes pulse {
            0% { box-shadow: 0 0 0 0 rgba(217, 119, 6, 0.4); }
            70% { box-shadow: 0 0 0 10px rgba(217, 119, 6, 0); }
            100% { box-shadow: 0 0 0 0 rgba(217, 119, 6, 0); }
        }

        .track-container {
            background: rgba(255, 255, 255, 0.04);
            height: 12px;
            border-radius: 6px;
            position: relative;
            overflow: hidden;
            margin-bottom: 24px;
            border: 1px solid var(--border-color);
        }

        .track-fill {
            height: 100%;
            background: linear-gradient(90deg, var(--primary), var(--neon-blue));
            width: 0%;
            transition: width 0.3s cubic-bezier(0.4, 0, 0.2, 1);
            border-radius: 6px;
            position: relative;
        }

        .metrics-grid {
            display: grid;
            grid-template-columns: repeat(2, 1fr);
            gap: 16px;
            margin-bottom: 24px;
        }

        .metric-card {
            background: rgba(255, 255, 255, 0.02);
            border: 1px solid var(--border-color);
            border-radius: 14px;
            padding: 16px;
            text-align: center;
        }

        .metric-val {
            font-size: 1.6rem;
            font-weight: 700;
            color: white;
            margin-top: 4px;
        }

        .metric-label {
            font-size: 0.8rem;
            color: var(--text-muted);
            text-transform: uppercase;
            letter-spacing: 0.5px;
        }

        .controls-group {
            display: flex;
            gap: 12px;
        }

        .btn-control {
            flex: 1;
            padding: 16px;
            font-size: 1.05rem;
            font-weight: 700;
            border-radius: 14px;
            border: none;
            cursor: pointer;
            transition: all 0.2s cubic-bezier(0.4, 0, 0.2, 1);
            color: white;
            text-align: center;
            text-decoration: none;
            box-shadow: 0 4px 15px rgba(0, 0, 0, 0.2);
        }

        .btn-control:active {
            transform: translateY(1px);
        }

        .btn-open {
            background: linear-gradient(135deg, #10b981, #047857);
            border-bottom: 3px solid #065f46;
        }
        .btn-open:hover {
            box-shadow: 0 0 15px var(--success-glow);
            transform: translateY(-2px);
        }

        .btn-close {
            background: linear-gradient(135deg, #f43f5e, #be123c);
            border-bottom: 3px solid #9f1239;
        }
        .btn-close:hover {
            box-shadow: 0 0 15px var(--danger-glow);
            transform: translateY(-2px);
        }

        .btn-stop {
            background: linear-gradient(135deg, #fbbf24, #d97706);
            border-bottom: 3px solid #b45309;
            color: #070913;
        }
        .btn-stop:hover {
            box-shadow: 0 0 15px var(--warning-glow);
            transform: translateY(-2px);
        }

        .logs-container {
            display: flex;
            flex-direction: column;
            gap: 8px;
            max-height: 380px;
            overflow-y: auto;
            padding-right: 4px;
        }

        .logs-container::-webkit-scrollbar {
            width: 5px;
        }
        .logs-container::-webkit-scrollbar-thumb {
            background: rgba(255, 255, 255, 0.1);
            border-radius: 10px;
        }

        .log-item {
            display: flex;
            justify-content: space-between;
            align-items: center;
            padding: 10px 14px;
            background: rgba(255, 255, 255, 0.02);
            border: 1px solid var(--border-color);
            border-radius: 10px;
            font-size: 0.9rem;
        }

        .log-time {
            color: var(--text-muted);
            font-size: 0.8rem;
            min-width: 100px;
        }

        .log-message {
            flex: 1;
            font-weight: 500;
            padding-left: 10px;
        }

        .log-item.log-danger { border-left: 3px solid var(--danger); background: rgba(225, 29, 72, 0.03); }
        .log-item.log-success { border-left: 3px solid var(--success); background: rgba(5, 150, 105, 0.03); }
        .log-item.log-warning { border-left: 3px solid var(--warning); background: rgba(217, 119, 6, 0.03); }
        .log-item.log-info { border-left: 3px solid var(--primary); background: rgba(95, 82, 238, 0.03); }

        .config-tabs {
            display: flex;
            gap: 8px;
            background: rgba(255, 255, 255, 0.03);
            border: 1px solid var(--border-color);
            border-radius: 12px;
            padding: 4px;
            margin-bottom: 8px;
        }

        .config-tab-btn {
            flex: 1;
            padding: 12px;
            background: transparent;
            border: none;
            color: var(--text-muted);
            font-size: 0.95rem;
            font-weight: 600;
            border-radius: 8px;
            cursor: pointer;
            transition: all 0.2s ease;
        }

        .config-tab-btn.active {
            background: var(--primary);
            color: white;
            box-shadow: 0 4px 15px var(--primary-glow);
        }

        .config-section {
            display: none;
        }

        .config-section.active {
            display: flex;
            flex-direction: column;
            gap: 20px;
        }

        .remote-creation-box {
            display: flex;
            gap: 10px;
            margin-bottom: 8px;
        }

        .form-control {
            flex: 1;
            padding: 12px 16px;
            background: rgba(0, 0, 0, 0.35);
            border: 1px solid var(--border-color);
            border-radius: 10px;
            color: white;
            font-size: 0.95rem;
            outline: none;
            transition: border-color 0.2s ease;
        }

        .form-control:focus {
            border-color: var(--primary);
        }

        .btn-action {
            padding: 12px 20px;
            background: var(--primary);
            color: white;
            font-weight: 600;
            border: none;
            border-radius: 10px;
            cursor: pointer;
            transition: all 0.2s ease;
        }

        .btn-action:hover {
            background: var(--primary-hover);
        }

        .remotes-list {
            display: flex;
            flex-direction: column;
            gap: 16px;
        }

        .remote-card {
            background: rgba(255, 255, 255, 0.02);
            border: 1px solid var(--border-color);
            border-radius: 14px;
            padding: 16px;
        }

        .remote-header {
            display: flex;
            justify-content: space-between;
            align-items: center;
            margin-bottom: 12px;
            border-bottom: 1px solid rgba(255, 255, 255, 0.05);
            padding-bottom: 8px;
        }

        .remote-name {
            font-weight: 600;
            font-size: 1.1rem;
            color: white;
        }

        .remote-delete-link {
            color: var(--danger);
            font-size: 0.85rem;
            text-decoration: none;
            font-weight: 600;
        }

        .remote-delete-link:hover {
            text-decoration: underline;
        }

        .buttons-grid {
            display: grid;
            grid-template-columns: repeat(2, 1fr);
            gap: 10px;
        }

        .button-slot {
            background: rgba(0, 0, 0, 0.2);
            border: 1px solid var(--border-color);
            border-radius: 10px;
            padding: 8px 12px;
            display: flex;
            justify-content: space-between;
            align-items: center;
        }

        .button-info {
            display: flex;
            flex-direction: column;
        }

        .button-label {
            font-size: 0.75rem;
            color: var(--text-muted);
            text-transform: uppercase;
        }

        .button-code {
            font-size: 0.9rem;
            font-weight: 600;
            color: var(--neon-blue);
        }
        
        .button-code.unpaired {
            color: var(--text-muted);
            font-style: italic;
        }

        .btn-pair {
            padding: 6px 12px;
            background: rgba(255, 255, 255, 0.05);
            border: 1px solid var(--border-color);
            color: white;
            border-radius: 6px;
            font-size: 0.8rem;
            font-weight: 600;
            cursor: pointer;
            transition: all 0.2s ease;
        }

        .btn-pair:hover {
            background: var(--primary);
            border-color: var(--primary);
        }

        .btn-pair.pairing {
            background: var(--warning);
            border-color: var(--warning);
            color: #070913;
            animation: flash 1s infinite;
        }

        .modal {
            display: none;
            position: fixed;
            top: 0;
            left: 0;
            right: 0;
            bottom: 0;
            background: rgba(7, 9, 19, 0.85);
            backdrop-filter: blur(8px);
            z-index: 1000;
            align-items: center;
            justify-content: center;
            padding: 16px;
        }

        .modal-content {
            background: rgba(20, 28, 47, 0.95);
            border: 1px solid var(--border-color);
            border-radius: 20px;
            padding: 24px;
            max-width: 400px;
            width: 100%;
            text-align: center;
            box-shadow: 0 20px 40px rgba(0,0,0,0.5);
        }

        .modal h3 {
            margin-bottom: 12px;
            font-size: 1.3rem;
            color: white;
        }

        .modal p {
            color: var(--text-muted);
            font-size: 0.95rem;
            margin-bottom: 20px;
            line-height: 1.5;
        }

        .modal-spinner {
            width: 40px;
            height: 40px;
            border: 4px solid var(--border-color);
            border-top: 4px solid var(--warning);
            border-radius: 50%;
            margin: 0 auto 20px auto;
            animation: spin 1s linear infinite;
        }

        @keyframes spin {
            0% { transform: rotate(0deg); }
            100% { transform: rotate(360deg); }
        }

        .chart-wrapper {
            position: relative;
            width: 100%;
            height: 250px;
            margin-top: 10px;
        }

        .btn-mode-switch {
            width: 100%;
            padding: 16px;
            background: rgba(255, 255, 255, 0.03);
            border: 1px dashed var(--border-color);
            color: var(--text-main);
            font-weight: 600;
            font-size: 0.95rem;
            border-radius: 14px;
            cursor: pointer;
            text-align: center;
            transition: all 0.2s ease;
        }

        .btn-mode-switch:hover {
            background: rgba(255,255,255,0.06);
            border-color: var(--primary);
            color: white;
        }

        .banner-warning {
            background: rgba(217, 119, 6, 0.1);
            border: 1px solid rgba(217, 119, 6, 0.3);
            color: #fbbf24;
            padding: 12px 16px;
            border-radius: 12px;
            font-size: 0.9rem;
            line-height: 1.4;
            margin-bottom: 16px;
        }


    </style>
</head>
<body>
    <div class="container">
        <header>
            <div class="header-title">
                <h1>Brama Garażowa</h1>
                <p>Sterownik ESP32 BTS7960</p>
            </div>
            <div style="display: flex; flex-direction: column; align-items: flex-end; gap: 6px;">
                <span id="mode-indicator" class="mode-badge mode-normal">Tryb Normalny</span>
                <span id="wifi-indicator" style="font-size: 0.8rem; color: var(--text-muted); display: flex; align-items: center;"></span>
            </div>
        </header>

        <!-- Live Hardware Pins Diagnostics -->
        <div class="card" style="padding: 12px 16px; display: flex; justify-content: space-around; gap: 12px; border-color: rgba(56, 189, 248, 0.2); background: rgba(56, 189, 248, 0.03); margin-bottom: 8px;">
            <div style="text-align: center;">
                <div class="metric-label" style="font-size: 0.65rem; color: var(--text-muted);">GP16 (Gora)</div>
                <div id="raw-gp16" style="font-weight: 700; font-size: 1.1rem; color: var(--text-main); margin-top: 2px;">-</div>
            </div>
            <div style="text-align: center;">
                <div class="metric-label" style="font-size: 0.65rem; color: var(--text-muted);">GP13 (Slot 2)</div>
                <div id="raw-gp13" style="font-weight: 700; font-size: 1.1rem; color: var(--text-main); margin-top: 2px;">-</div>
            </div>
            <div style="text-align: center;">
                <div class="metric-label" style="font-size: 0.65rem; color: var(--text-muted);">GP19 (Slot 3)</div>
                <div id="raw-gp19" style="font-weight: 700; font-size: 1.1rem; color: var(--text-main); margin-top: 2px;">-</div>
            </div>
            <div style="text-align: center;">
                <div class="metric-label" style="font-size: 0.65rem; color: var(--text-muted);">GP18 (Foto)</div>
                <div id="raw-gp18" style="font-weight: 700; font-size: 1.1rem; color: var(--text-main); margin-top: 2px;">-</div>
            </div>
        </div>

        <div id="learning-banner" style="display:none;" class="card" style="border-color: var(--danger);">
            <div style="display: flex; justify-content: space-between; align-items: center;">
                <span style="font-weight:700; color:var(--danger); animation: flash 1s infinite;">Trwa samouczenie trasy...</span>
                <span id="learn-cycle" class="mode-badge" style="background:var(--danger);">Cykl: 1/3</span>
            </div>
        </div>

        <div id="page-normal" style="display: none; flex-direction: column; gap: 24px;">
            <div class="card">
                <div class="status-header">
                    <span class="status-title">Status Bramy</span>
                    <span id="status-badge" class="status-badge state-idle">Ładowanie...</span>
                </div>
                
                <div class="track-container">
                    <div id="position-bar" class="track-fill"></div>
                </div>

                <div class="metrics-grid">
                    <div class="metric-card">
                        <div class="metric-label">Prąd silnika</div>
                        <div id="stat-current" class="metric-val">0 mA</div>
                    </div>
                    <div class="metric-card">
                        <div class="metric-label">Obciążenie</div>
                        <div id="stat-load" class="metric-val">0 %</div>
                    </div>
                </div>

                <div class="controls-group">
                    <button class="btn-control btn-open" onclick="runCmd('/open')">OTWÓRZ</button>
                    <button class="btn-control btn-stop" onclick="runCmd('/stop')">STOP</button>
                    <button class="btn-control btn-close" onclick="runCmd('/close')">ZAMKNIJ</button>
                </div>


            </div>

            <div class="card">
                <h2>Historia Zdarzeń</h2>
                <div id="logs-container" class="logs-container">
                    <div style="color:var(--text-muted); text-align:center; padding:20px;">Brak wpisów w historii.</div>
                </div>
            </div>

            <button class="btn-mode-switch" onclick="redirectToMode(1)">Ustawienia i Konfiguracja (Tryb Hotspot)</button>
        </div>

        <div id="page-config" style="display: none; flex-direction: column; gap: 24px;">
            <div class="banner-warning">
                <strong>Tryb Konfiguracyjny Aktywny!</strong><br>
                Uruchomiono lokalny hotspot sieciowy. Możesz dodać/skonfigurować piloty, wykonać autokalibrację lub zmienić parametry silnika.
            </div>

            <!-- Sensor States (Visible in config mode for hardware setup) -->
            <div class="card" style="padding: 16px 20px; display: flex; justify-content: space-around; flex-wrap: wrap; gap: 16px;">
                <div style="display: flex; align-items: center; gap: 8px;">
                    <span class="metric-label" style="margin-bottom: 0; font-size: 0.8rem;">Krańcówka GÓRA:</span>
                    <span id="global-limit-open" style="font-weight: 700; font-size: 0.95rem; color: var(--text-muted);">ZWOLNIONA</span>
                </div>
                <div style="display: flex; align-items: center; gap: 8px;">
                    <span class="metric-label" style="margin-bottom: 0; font-size: 0.8rem;">Krańcówka DÓŁ:</span>
                    <span id="global-limit-close" style="font-weight: 700; font-size: 0.95rem; color: var(--text-muted);">ZWOLNIONA</span>
                </div>
                <div style="display: flex; align-items: center; gap: 8px;">
                    <span class="metric-label" style="margin-bottom: 0; font-size: 0.8rem;">Fotokomórka:</span>
                    <span id="global-safety" style="font-weight: 700; font-size: 0.95rem; color: var(--text-muted);">OK</span>
                </div>
            </div>

            <div class="config-tabs">
                <button class="config-tab-btn active" onclick="switchConfigTab('tab-remotes')">RF Piloty</button>
                <button class="config-tab-btn" onclick="switchConfigTab('tab-motor')">Parametry Silnika</button>
                <button class="config-tab-btn" onclick="switchConfigTab('tab-network')">Sieć WiFi</button>
            </div>

            <div id="tab-remotes" class="config-section active">
                <div class="card">
                    <h2>Dodaj Nowy Pilot RF</h2>
                    <div class="remote-creation-box">
                        <input type="text" id="new-remote-name" class="form-control" placeholder="Nazwa np. Pilot Maciek">
                        <button class="btn-action" onclick="createRemote()">Utwórz</button>
                    </div>
                </div>

                <div class="card">
                    <h2>Zarejestrowane Piloty (433MHz)</h2>
                    <div id="remotes-wrapper" class="remotes-list">
                    </div>
                </div>
            </div>

            <div id="tab-motor" class="config-section">
                <div class="card">
                    <h2>Konfiguracja Obrotów i Samouczenia</h2>
                    <form id="motor-form" onsubmit="saveMotorConfig(event)" style="display:flex; flex-direction:column; gap:16px;">
                        <div>
                            <label class="metric-label" style="display:block; margin-bottom:6px;">Kierunek Obrotów Silnika</label>
                            <select id="config-motor-invert" class="form-control" style="width:100%;">
                                <option value="0">Normalny (R_PWM -> Otwiera, L_PWM -> Zamyka)</option>
                                <option value="1">Odwrócony (R_PWM -> Zamyka, L_PWM -> Otwiera)</option>
                            </select>
                        </div>
                        <div>
                            <label class="metric-label" style="display:block; margin-bottom:6px;">Czułość Przeciążenia Delta I (mA)</label>
                            <input type="number" id="config-delta-i" class="form-control" min="200" max="6000" style="width:100%;">
                            <small style="color:var(--text-muted); font-size:0.75rem; display:block; margin-top:4px;">
                                Bezpieczny margines prądu ponad nauczony profil bramy, wyzwalający wyłączenie silnika.
                            </small>
                        </div>
                        <button type="submit" class="btn-action" style="margin-top:10px;">Zapisz parametry</button>
                    </form>
                </div>

                <div class="card">
                    <h2>Kalibracja i Profil Samouczenia bramy</h2>
                    <div class="metrics-grid">
                        <div class="metric-card">
                            <div class="metric-label">Śr. Czas Otwarcia</div>
                            <div id="cfg-time-open" class="metric-val">0.0s</div>
                        </div>
                        <div class="metric-card">
                            <div class="metric-label">Śr. Czas Zamknięcia</div>
                            <div id="cfg-time-close" class="metric-val">0.0s</div>
                        </div>
                    </div>

                    <div style="display:flex; gap:12px; margin-bottom:20px;">
                        <button class="btn-control btn-open" style="font-size:0.9rem;" onclick="runCmd('/start_learning')">Samouczenie bramy</button>
                        <button class="btn-control btn-stop" style="font-size:0.9rem;" onclick="runCmd('/calibrate_zero')">Kalibruj prąd 0</button>
                    </div>

                    <div class="metric-label" style="margin-top:15px;">Wykres Profilu Prądu (Bezpieczeństwo)</div>
                    <div class="chart-wrapper">
                        <canvas id="currentChart"></canvas>
                    </div>
                </div>
            </div>

            <div id="tab-network" class="config-section">
                <div class="card">
                    <h2>Ustawienia Sieci WiFi Domowej</h2>
                    <p style="color:var(--text-muted); font-size:0.85rem; margin-bottom:14px;">
                        Wprowadź dane sieci WiFi do połączenia w trybie normalnym. Sterownik zrestartuje się po zapisie.
                    </p>
                    <form action="/save_config" method="POST" style="display:flex; flex-direction:column; gap:16px;">
                        <div>
                            <label class="metric-label" style="display:block; margin-bottom:6px;">SSID sieci domowej</label>
                            <input type="text" name="wifi_ssid" value=")rawhtml" + currentSsid + R"rawhtml(" class="form-control" required style="width:100%;">
                        </div>
                        <div>
                            <label class="metric-label" style="display:block; margin-bottom:6px;">Hasło sieci domowej</label>
                            <input type="password" name="wifi_pass" placeholder="Wprowadź hasło (pozostaw puste aby zachować obecne)" class="form-control" style="width:100%;">
                        </div>
                        <button type="submit" class="btn-action" style="background:var(--success);">Połącz i zrestartuj</button>
                    </form>
                </div>
            </div>

            <button class="btn-mode-switch" onclick="redirectToMode(0)">Zakończ konfigurację (Uruchom w Trybie Normalnym)</button>
        </div>
    </div>

    <div id="pairing-modal" class="modal">
        <div class="modal-content">
            <div class="modal-spinner"></div>
            <h3 id="modal-title">Parowanie przycisku...</h3>
            <p>Naciśnij odpowiedni przycisk na pilocie RF 433MHz. Oczekuję na kod sygnału...</p>
            <button class="btn-action" style="background:var(--danger);" onclick="cancelPairing()">Anuluj</button>
        </div>
    </div>

    <script>
        let currentChart = null;
        let configMode = false;
        let isPairingMode = false;

        function getWifiSignalColor(rssi) {
            if (rssi >= -50) return "#10b981";
            if (rssi >= -60) return "#34d399";
            if (rssi >= -70) return "#38bdf8";
            if (rssi >= -80) return "#fbbf24";
            return "#ef4444";
        }

        function redirectToMode(modeVal) {
            window.location.href = '/set_mode?config=' + modeVal;
        }

        function runCmd(url) {
            fetch(url).then(r => console.log('Command:', url));
        }



        function switchConfigTab(tabId) {
            document.querySelectorAll('.config-section').forEach(el => el.classList.remove('active'));
            document.querySelectorAll('.config-tab-btn').forEach(el => el.classList.remove('active'));
            document.getElementById(tabId).classList.add('active');
            
            const btnIdx = tabId === 'tab-remotes' ? 0 : (tabId === 'tab-motor' ? 1 : 2);
            document.querySelectorAll('.config-tab-btn')[btnIdx].classList.add('active');

            if (tabId === 'tab-motor' && currentChart) {
                setTimeout(() => { currentChart.resize(); currentChart.update(); }, 50);
            }
        }

        function createRemote() {
            const input = document.getElementById('new-remote-name');
            if (input.value.trim() === '') return;
            window.location.href = '/create_remote?name=' + encodeURIComponent(input.value);
        }

        function startPairing(rIdx, bIdx) {
            fetch(`/pair?rIdx=${rIdx}&bIdx=${bIdx}`)
                .then(r => {
                    isPairingMode = true;
                    document.getElementById('pairing-modal').style.display = 'flex';
                });
        }

        function cancelPairing() {
            fetch('/cancel_pairing')
                .then(r => {
                    isPairingMode = false;
                    document.getElementById('pairing-modal').style.display = 'none';
                });
        }

        function saveMotorConfig(e) {
            e.preventDefault();
            const invert = document.getElementById('config-motor-invert').value;
            const deltaI = document.getElementById('config-delta-i').value;
            
            const formData = new FormData();
            formData.append('motor_invert', invert);
            formData.append('delta_i', deltaI);

            fetch('/save_config', {
                method: 'POST',
                body: formData
            }).then(r => alert('Ustawienia silnika zostały zapisane.'));
        }

        function initChart() {
            const ctx = document.getElementById('currentChart');
            if (!ctx) return;
            if (typeof Chart === 'undefined') {
                console.warn('Chart.js is not loaded (no internet connection). Skipping chart initialization.');
                return;
            }
            currentChart = new Chart(ctx.getContext('2d'), {
                type: 'line',
                data: {
                    labels: Array.from({length: 50}, (_, i) => (i*2) + '%'),
                    datasets: [
                        {
                            label: 'Profil Otwarcia',
                            data: [],
                            borderColor: 'rgba(52, 211, 153, 0.7)',
                            borderWidth: 2,
                            borderDash: [4, 4],
                            fill: false,
                            tension: 0.3
                        },
                        {
                            label: 'Profil Zamknięcia',
                            data: [],
                            borderColor: 'rgba(239, 68, 68, 0.7)',
                            borderWidth: 2,
                            borderDash: [4, 4],
                            fill: false,
                            tension: 0.3
                        },
                        {
                            label: 'Ostatni Przejazd',
                            data: [],
                            borderColor: 'rgba(95, 82, 238, 1)',
                            backgroundColor: 'rgba(95, 82, 238, 0.05)',
                            borderWidth: 3,
                            fill: true,
                            tension: 0.3
                        }
                    ]
                },
                options: {
                    responsive: true,
                    maintainAspectRatio: false,
                    scales: {
                        y: { beginAtZero: true, grid: { color: 'rgba(255,255,255,0.05)' }, ticks: { color: '#9ca3af' } },
                        x: { grid: { display: false }, ticks: { color: '#9ca3af' } }
                    },
                    plugins: { legend: { labels: { color: '#f3f4f6' } } }
                }
            });
        }

        function loadLogs() {
            if (configMode) return;
            fetch('/api/logs')
                .then(res => res.json())
                .then(logs => {
                    const container = document.getElementById('logs-container');
                    if (logs.length === 0) {
                        container.innerHTML = `<div style="color:var(--text-muted); text-align:center; padding:20px;">Brak wpisów w historii.</div>`;
                        return;
                    }
                    
                    let html = '';
                    logs.forEach(log => {
                        let severityClass = 'log-info';
                        if (log.msg.includes('!!!') || log.msg.includes('Błąd')) {
                            severityClass = 'log-danger';
                        } else if (log.msg.includes('otwarta') || log.msg.includes('zamknięta')) {
                            severityClass = 'log-success';
                        } else if (log.msg.includes('parowanie') || log.msg.includes('Samouczenie')) {
                            severityClass = 'log-warning';
                        }
                        
                        html += `
                            <div class="log-item ${severityClass}">
                                <span class="log-time">${log.time}</span>
                                <span class="log-message">${log.msg}</span>
                            </div>
                        `;
                    });
                    container.innerHTML = html;
                });
        }

        function poll() {
            fetch('/api/status')
                .then(res => res.json())
                .then(data => {
                    configMode = data.configMode;
                    
                    const modeInd = document.getElementById('mode-indicator');
                    const wifiInd = document.getElementById('wifi-indicator');
                    if (configMode) {
                        modeInd.className = 'mode-badge mode-config';
                        modeInd.innerText = 'Konfiguracja';
                        document.getElementById('page-normal').style.display = 'none';
                        document.getElementById('page-config').style.display = 'flex';
                        wifiInd.innerHTML = '📶 AP: Brama_Konfiguracja';
                        wifiInd.style.color = 'var(--warning)';
                    } else {
                        modeInd.className = 'mode-badge mode-normal';
                        modeInd.innerText = 'Normalny';
                        document.getElementById('page-normal').style.display = 'flex';
                        document.getElementById('page-config').style.display = 'none';
                        if (data.wifiSSID) {
                            const color = getWifiSignalColor(data.wifiRSSI);
                            wifiInd.innerHTML = `<span style="display:inline-block; width:8px; height:8px; border-radius:50%; background-color:${color}; margin-right:6px;"></span> ${data.wifiSSID} (${data.wifiRSSI} dBm)`;
                            wifiInd.style.color = 'var(--text-muted)';
                        } else {
                            wifiInd.innerHTML = '📶 Rozłączono';
                            wifiInd.style.color = 'var(--danger)';
                        }
                    }

                    if (data.pairingMode) {
                        document.getElementById('pairing-modal').style.display = 'flex';
                        isPairingMode = true;
                    } else if (isPairingMode) {
                        document.getElementById('pairing-modal').style.display = 'none';
                        isPairingMode = false;
                    }

                    const learnBanner = document.getElementById('learning-banner');
                    if (data.isLearning) {
                        learnBanner.style.display = 'block';
                        document.getElementById('learn-cycle').innerText = 'Cykl: ' + (data.learningCycle + 1) + '/3';
                    } else {
                        learnBanner.style.display = 'none';
                    }

                    // Update raw pin indicators
                    document.getElementById('raw-gp16').innerText = data.rawGP16;
                    document.getElementById('raw-gp13').innerText = data.rawGP13;
                    document.getElementById('raw-gp19').innerText = data.rawGP19;
                    document.getElementById('raw-gp18').innerText = data.rawGP18;

                    // Update global sensor state indicators
                    const globalLimitOpen = document.getElementById('global-limit-open');
                    const globalLimitClose = document.getElementById('global-limit-close');
                    const globalSafety = document.getElementById('global-safety');

                    if (data.limitOpen) {
                        globalLimitOpen.innerText = 'WCIŚNIĘTA';
                        globalLimitOpen.style.color = '#34d399';
                    } else {
                        globalLimitOpen.innerText = 'ZWOLNIONA';
                        globalLimitOpen.style.color = 'var(--text-muted)';
                    }

                    if (data.limitClose) {
                        globalLimitClose.innerText = 'WCIŚNIĘTA';
                        globalLimitClose.style.color = '#34d399';
                    } else {
                        globalLimitClose.innerText = 'ZWOLNIONA';
                        globalLimitClose.style.color = 'var(--text-muted)';
                    }

                    if (data.safetyTriggered) {
                        globalSafety.innerText = 'PRZERWANA';
                        globalSafety.style.color = '#f43f5e';
                    } else {
                        globalSafety.innerText = 'OK';
                        globalSafety.style.color = '#34d399';
                    }

                    if (!configMode) {
                        const badge = document.getElementById('status-badge');
                        badge.innerText = data.stateStr;
                        badge.className = 'status-badge';
                        
                        const s = parseInt(data.state);
                        if (s === 0) badge.classList.add('state-idle');
                        else if (s === 1) badge.classList.add('state-opening');
                        else if (s === 2) badge.classList.add('state-closing');
                        else if (s === 3) badge.classList.add('state-open');
                        else if (s === 4) badge.classList.add('state-closed');
                        else if (s === 5) badge.classList.add('state-stopped');
                        else badge.classList.add('state-learning');

                        document.getElementById('position-bar').style.width = data.position + '%';
                        document.getElementById('stat-current').innerText = data.currentmA + ' mA';
                        document.getElementById('stat-load').innerText = Math.abs(data.speed) + ' %';



                    } else {
                        if (document.activeElement !== document.getElementById('config-delta-i')) {
                            document.getElementById('config-delta-i').value = data.deltaI;
                        }
                        if (document.activeElement !== document.getElementById('config-motor-invert')) {
                            document.getElementById('config-motor-invert').value = data.motorInverted ? "1" : "0"; 
                        }

                        document.getElementById('cfg-time-open').innerText = (data.avgOpenTime / 1000).toFixed(1) + 's';
                        document.getElementById('cfg-time-close').innerText = (data.avgCloseTime / 1000).toFixed(1) + 's';

                        const wrapper = document.getElementById('remotes-wrapper');
                        let remotesHtml = '';
                        if (data.remotes.length === 0) {
                            remotesHtml = `<div style="text-align:center; padding:15px; color:var(--text-muted); font-size:0.9rem;">Brak zarejestrowanych pilotów.</div>`;
                        } else {
                            data.remotes.forEach((rem, rIdx) => {
                                remotesHtml += `
                                    <div class="remote-card">
                                        <div class="remote-header">
                                            <span class="remote-name">${rem.name}</span>
                                            <a href="/delete_remote?rIdx=${rIdx}" class="remote-delete-link">Usuń pilot</a>
                                        </div>
                                        <div class="buttons-grid">
                                            <div class="button-slot">
                                                <div class="button-info">
                                                    <span class="button-label">A: Otwórz</span>
                                                    <span class="button-code ${rem.b0 === 0 ? 'unpaired' : ''}">${rem.b0 === 0 ? 'Brak' : rem.b0}</span>
                                                </div>
                                                <button class="btn-pair ${data.pairingMode && data.pairingRemoteIdx === rIdx && data.pairingButtonIdx === 0 ? 'pairing' : ''}" onclick="startPairing(${rIdx}, 0)">Paruj</button>
                                            </div>
                                            <div class="button-slot">
                                                <div class="button-info">
                                                    <span class="button-label">B: Zamknij</span>
                                                    <span class="button-code ${rem.b1 === 0 ? 'unpaired' : ''}">${rem.b1 === 0 ? 'Brak' : rem.b1}</span>
                                                </div>
                                                <button class="btn-pair ${data.pairingMode && data.pairingRemoteIdx === rIdx && data.pairingButtonIdx === 1 ? 'pairing' : ''}" onclick="startPairing(${rIdx}, 1)">Paruj</button>
                                            </div>
                                            <div class="button-slot">
                                                <div class="button-info">
                                                    <span class="button-label">C: Stop</span>
                                                    <span class="button-code ${rem.b2 === 0 ? 'unpaired' : ''}">${rem.b2 === 0 ? 'Brak' : rem.b2}</span>
                                                </div>
                                                <button class="btn-pair ${data.pairingMode && data.pairingRemoteIdx === rIdx && data.pairingButtonIdx === 2 ? 'pairing' : ''}" onclick="startPairing(${rIdx}, 2)">Paruj</button>
                                            </div>
                                            <div class="button-slot">
                                                <div class="button-info">
                                                    <span class="button-label">D: Krok</span>
                                                    <span class="button-code ${rem.b3 === 0 ? 'unpaired' : ''}">${rem.b3 === 0 ? 'Brak' : rem.b3}</span>
                                                </div>
                                                <button class="btn-pair ${data.pairingMode && data.pairingRemoteIdx === rIdx && data.pairingButtonIdx === 3 ? 'pairing' : ''}" onclick="startPairing(${rIdx}, 3)">Paruj</button>
                                            </div>
                                        </div>
                                    </div>
                                `;
                            });
                        }
                        wrapper.innerHTML = remotesHtml;

                        if (currentChart) {
                            currentChart.data.datasets[0].data = data.profileOpen;
                            currentChart.data.datasets[1].data = data.profileClose;
                            
                            let resampledLastRun = new Array(50).fill(null);
                            if (data.lastRunCurrents.length > 0) {
                                let M = data.lastRunCurrents.length;
                                for (let i = 0; i < 50; i++) {
                                    let idx = Math.floor(i * M / 50);
                                    if (idx >= M) idx = M - 1;
                                    resampledLastRun[i] = data.lastRunCurrents[idx];
                                }
                            }
                            currentChart.data.datasets[2].data = resampledLastRun;
                            currentChart.update('none');
                        }
                    }
                });
        }

        window.onload = function() {
            initChart();
            poll();
            loadLogs();
            
            setInterval(poll, 400);
            setInterval(loadLogs, 2000);
        };
    </script>
</body>
</html>
)rawhtml";

    return html;
}
