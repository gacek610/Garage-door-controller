#include "RemoteHandler.h"

RemoteHandler::RemoteHandler(DoorController& controller) 
    : _controller(controller), _pairingMode(false), _pairingRemoteIdx(-1), _pairingButtonIdx(-1), _pairingStartTime(0) {}

void RemoteHandler::begin() {
    pinMode(PIN_RX, INPUT_PULLUP);
    _mySwitch = RCSwitch();
    _mySwitch.enableReceive(PIN_RX);
    Serial.print("Remote Receiver listening on Pin ");
    Serial.println(PIN_RX);
    
    loadRemotes();
}

void RemoteHandler::update() {
    // Handle pairing timeout (30 seconds)
    if (_pairingMode && (millis() - _pairingStartTime > 30000)) {
        _pairingMode = false;
        _pairingRemoteIdx = -1;
        _pairingButtonIdx = -1;
        Serial.println("Pairing mode timeout");
        _controller.addEventLog("Przekroczono limit czasu parowania pilota");
    }

    if (_mySwitch.available()) {
        unsigned long value = _mySwitch.getReceivedValue();
        
        if (value != 0) {
            if (_pairingMode && _pairingRemoteIdx != -1 && _pairingButtonIdx != -1) {
                // Ensure index is safe
                if (_pairingRemoteIdx >= 0 && _pairingRemoteIdx < (int)_remotes.size() && _pairingButtonIdx >= 0 && _pairingButtonIdx < 4) {
                    _remotes[_pairingRemoteIdx].buttonCodes[_pairingButtonIdx] = value;
                    saveAllRemotes();
                    
                    String actionName = "";
                    if (_pairingButtonIdx == 0) actionName = "Otwórz";
                    else if (_pairingButtonIdx == 1) actionName = "Zamknij";
                    else if (_pairingButtonIdx == 2) actionName = "Stop";
                    else if (_pairingButtonIdx == 3) actionName = "Krok";
                    
                    _controller.addEventLog("Sparowano przycisk " + String(_pairingButtonIdx + 1) + " (" + actionName + ") pilota '" + _remotes[_pairingRemoteIdx].name + "' -> Kod: " + String(value));
                }
                
                // Exit pairing mode
                _pairingMode = false;
                _pairingRemoteIdx = -1;
                _pairingButtonIdx = -1;
            } else {
                // Normal operation: check if code is bound to any button of any remote
                bool found = false;
                for (size_t i = 0; i < _remotes.size(); i++) {
                    for (int j = 0; j < 4; j++) {
                        if (_remotes[i].buttonCodes[j] == value) {
                            found = true;
                            if (millis() - _lastTriggerTime > DEBOUNCE_DELAY) {
                                _lastTriggerTime = millis();
                                if (j == 0) {
                                    _controller.commandOpen("Pilot '" + _remotes[i].name + "'");
                                } else if (j == 1) {
                                    _controller.commandClose("Pilot '" + _remotes[i].name + "'");
                                } else if (j == 2) {
                                    _controller.commandStop("Pilot '" + _remotes[i].name + "'");
                                } else if (j == 3) {
                                    _controller.toggle("Pilot '" + _remotes[i].name + "'");
                                }
                            } else {
                                Serial.println("RF Trigger ignored (Debounce active)");
                            }
                            break;
                        }
                    }
                }
            }
        }
        _mySwitch.resetAvailable();
    }
}

void RemoteHandler::startPairing(int rIdx, int bIdx) {
    if (rIdx >= 0 && rIdx < (int)_remotes.size() && bIdx >= 0 && bIdx < 4) {
        _pairingRemoteIdx = rIdx;
        _pairingButtonIdx = bIdx;
        _pairingStartTime = millis();
        _pairingMode = true;
        
        String actionName = "";
        if (bIdx == 0) actionName = "Otwórz";
        else if (bIdx == 1) actionName = "Zamknij";
        else if (bIdx == 2) actionName = "Stop";
        else if (bIdx == 3) actionName = "Krok";
        
        _controller.addEventLog("Uruchomiono parowanie: Pilot '" + _remotes[rIdx].name + "', przycisk: " + actionName);
    }
}

void RemoteHandler::cancelPairing() {
    if (_pairingMode) {
        _pairingMode = false;
        _pairingRemoteIdx = -1;
        _pairingButtonIdx = -1;
        _controller.addEventLog("Anulowano parowanie pilota");
    }
}

void RemoteHandler::createRemote(String name) {
    SavedRemote r;
    r.name = name;
    r.buttonCodes[0] = 0;
    r.buttonCodes[1] = 0;
    r.buttonCodes[2] = 0;
    r.buttonCodes[3] = 0;
    _remotes.push_back(r);
    saveAllRemotes();
    _controller.addEventLog("Utworzono nowy pilot: '" + name + "'");
}

void RemoteHandler::removeRemote(int idx) {
    if (idx >= 0 && idx < (int)_remotes.size()) {
        String deletedName = _remotes[idx].name;
        _remotes.erase(_remotes.begin() + idx);
        saveAllRemotes();
        _controller.addEventLog("Usunięto pilot: '" + deletedName + "'");
    }
}

void RemoteHandler::renameRemote(int idx, String newName) {
    if (idx >= 0 && idx < (int)_remotes.size()) {
        String oldName = _remotes[idx].name;
        _remotes[idx].name = newName;
        saveAllRemotes();
        _controller.addEventLog("Zmieniono nazwę pilota z '" + oldName + "' na '" + newName + "'");
    }
}

void RemoteHandler::loadRemotes() {
    _prefs.begin("remotes", false);
    int count = _prefs.getInt("count", 0);
    _remotes.clear();
    for (int i = 0; i < count; i++) {
        SavedRemote r;
        String prefix = "r" + String(i) + "_";
        r.name = _prefs.getString((prefix + "name").c_str(), "Pilot " + String(i));
        r.buttonCodes[0] = _prefs.getUInt((prefix + "b0").c_str(), 0);
        r.buttonCodes[1] = _prefs.getUInt((prefix + "b1").c_str(), 0);
        r.buttonCodes[2] = _prefs.getUInt((prefix + "b2").c_str(), 0);
        r.buttonCodes[3] = _prefs.getUInt((prefix + "b3").c_str(), 0);
        _remotes.push_back(r);
    }
    _prefs.end();
    
    Serial.print("Loaded ");
    Serial.print(_remotes.size());
    Serial.println(" remotes from Preferences");
}

void RemoteHandler::saveAllRemotes() {
    _prefs.begin("remotes", false);
    _prefs.clear(); // Clear all keys under the "remotes" namespace to ensure clean serialization
    int count = _remotes.size();
    _prefs.putInt("count", count);
    for (int i = 0; i < count; i++) {
        const auto& r = _remotes[i];
        String prefix = "r" + String(i) + "_";
        _prefs.putString((prefix + "name").c_str(), r.name);
        _prefs.putUInt((prefix + "b0").c_str(), r.buttonCodes[0]);
        _prefs.putUInt((prefix + "b1").c_str(), r.buttonCodes[1]);
        _prefs.putUInt((prefix + "b2").c_str(), r.buttonCodes[2]);
        _prefs.putUInt((prefix + "b3").c_str(), r.buttonCodes[3]);
    }
    _prefs.end();
    Serial.println("Saved all remotes to Preferences");
}

