#include "DoorController.h"

DoorController::DoorController(MotorDriver& motor, CurrentSensor& currentSensor) 
    : _motor(motor), _currentSensor(currentSensor) {
    _currentState = DOOR_IDLE;
    _movementStartTime = 0;
    _lastUpdate = millis();
    _activeSpeed = 0;
    _lastWallButtonState = HIGH;
    _lastWallButtonDebounceTime = 0;
    _lastLimitOpenState = false;
    _lastLimitCloseState = false;
    _lastDirectionWasOpening = true; // default to opening on first midway toggle
    _positionPercent = 50.0f; // default middle position fallback
    
    // Defaults
    _avgOpenTimeMs = DEFAULT_TRAVEL_TIME_MS;
    _avgCloseTimeMs = DEFAULT_TRAVEL_TIME_MS;
    _deltaI = DEFAULT_DELTA_I_MA;
    _motorInverted = false;
    _learningCycle = 0;
    _lastCurrentSampleTime = 0;
    
    memset(_profileOpen, 0, sizeof(_profileOpen));
    memset(_profileClose, 0, sizeof(_profileClose));
    memset(_learnProfileOpenAccum, 0, sizeof(_learnProfileOpenAccum));
    memset(_learnProfileCloseAccum, 0, sizeof(_learnProfileCloseAccum));
}

void DoorController::begin() {
    _motor.begin();
    
    // Set up hardware inputs with pull-up resistors
    pinMode(PIN_LIMIT_OPEN, INPUT_PULLUP);
    pinMode(PIN_LIMIT_CLOSE, INPUT_PULLUP);
    pinMode(PIN_WALL_BUTTON, INPUT_PULLUP);
    pinMode(PIN_SAFETY_SENSOR, INPUT_PULLUP);
    
    loadCalibrationFromNVS();
    _motor.setInverted(_motorInverted);
    
    // Safety check: if limits are active, set initial state
    if (isOpenLimitPressed()) {
        _currentState = DOOR_OPEN;
    } else if (isCloseLimitPressed()) {
        _currentState = DOOR_CLOSED;
    } else {
        _currentState = DOOR_STOPPED_MIDWAY;
    }
}

bool DoorController::isLearning() const {
    return (_currentState == DOOR_LEARNING_START ||
            _currentState == DOOR_LEARNING_OPENING ||
            _currentState == DOOR_LEARNING_CLOSING ||
            _currentState == DOOR_LEARNING_REOPENING);
}

float DoorController::getActiveCurrent() const {
    // If the door is stationary and motor is off, current is physically 0
    if (_currentState == DOOR_IDLE || _currentState == DOOR_OPEN || 
        _currentState == DOOR_CLOSED || _currentState == DOOR_STOPPED_MIDWAY) {
        return 0.0f;
    }
    return _currentSensor.getCurrentmA();
}


int DoorController::getPositionPercent() const {
    return (int)_positionPercent;
}

void DoorController::update() {
    _currentSensor.update();
    
    // Diagnostyka pinów (tymczasowy podgląd co 500ms)
    static unsigned long lastDebugPrint = 0;
    if (millis() - lastDebugPrint > 500) {
        lastDebugPrint = millis();
        Serial.printf("[DIAG] GP16(Gora): %d | GP13(Slot2): %d | GP19(Slot3): %d | GP18(Foto): %d\n",
                      digitalRead(PIN_LIMIT_OPEN), digitalRead(13), digitalRead(19), digitalRead(PIN_SAFETY_SENSOR));
    }
    
    // Log limit switch changes to Serial
    bool currentLimitOpen = isOpenLimitPressed();
    if (currentLimitOpen != _lastLimitOpenState) {
        _lastLimitOpenState = currentLimitOpen;
        Serial.print("Krańcówka GÓRA (OPEN): ");
        Serial.println(currentLimitOpen ? "AKTYWNA (WCIŚNIĘTA / LOW)" : "ZWOLNIONA (HIGH)");
    }

    bool currentLimitClose = isCloseLimitPressed();
    if (currentLimitClose != _lastLimitCloseState) {
        _lastLimitCloseState = currentLimitClose;
        Serial.print("Krańcówka DÓŁ (CLOSE): ");
        Serial.println(currentLimitClose ? "AKTYWNA (WCIŚNIĘTA / LOW)" : "ZWOLNIONA (HIGH)");
    }
    
    unsigned long now = millis();
    unsigned long dt = now - _lastUpdate;
    _lastUpdate = now;
    
    // Aktualizacja szacowanej pozycji bramy w locie z uwzględnieniem aktualnej prędkości
    float speedFactor = (float)abs(_activeSpeed) / 100.0f;
    if (_currentState == DOOR_OPENING || _currentState == DOOR_LEARNING_OPENING || _currentState == DOOR_LEARNING_REOPENING) {
        _positionPercent += (float)dt * 100.0f * speedFactor / (float)_avgOpenTimeMs;
        if (_positionPercent > 100.0f) _positionPercent = 100.0f;
    } else if (_currentState == DOOR_CLOSING || _currentState == DOOR_LEARNING_CLOSING) {
        _positionPercent -= (float)dt * 100.0f * speedFactor / (float)_avgCloseTimeMs;
        if (_positionPercent < 0.0f) _positionPercent = 0.0f;
    } else if (_currentState == DOOR_OPEN) {
        _positionPercent = 100.0f;
    } else if (_currentState == DOOR_CLOSED) {
        _positionPercent = 0.0f;
    }
    
    // Obsługa przycisku ściennego (chwilowy, active LOW, z debouncingiem)
    bool reading = digitalRead(PIN_WALL_BUTTON);
    if (reading != _lastWallButtonState) {
        if (now - _lastWallButtonDebounceTime > 50) {
            _lastWallButtonState = reading;
            if (reading == LOW) {
                toggle("Przycisk ścienny");
            }
        }
    } else {
        _lastWallButtonDebounceTime = now;
    }
    
    if (isLearning()) {
        handleLearning();
        return;
    }

    // Safety checks for limits
    if (_currentState == DOOR_OPENING && isOpenLimitPressed()) {
        commandStop("Krańcówka");
        _currentState = DOOR_OPEN;
        finishRunAndProfile(true);
        addEventLog("Brama otwarta (Osiągnięto krańcówkę GÓRA)");
    } 
    else if (_currentState == DOOR_CLOSING && isCloseLimitPressed()) {
        commandStop("Krańcówka");
        _currentState = DOOR_CLOSED;
        finishRunAndProfile(false);
        addEventLog("Brama zamknięta (Osiągnięto krańcówkę DÓŁ)");
    }
    
    // Safe timeout fallback in case limits fail to trigger (mnożnik 2x ze względu na wolniejsze strefy start/stop)
    if (_currentState == DOOR_OPENING && (now - _movementStartTime > _avgOpenTimeMs * 2 + 5000)) {
        commandStop("Zabezpieczenie limitu czasu");
        _currentState = DOOR_STOPPED_MIDWAY;
        finishRunAndProfile(true);
        addEventLog("Zatrzymano (Przekroczono limit czasu otwierania)");
    }
    else if (_currentState == DOOR_CLOSING && (now - _movementStartTime > _avgCloseTimeMs * 2 + 5000)) {
        commandStop("Zabezpieczenie limitu czasu");
        _currentState = DOOR_STOPPED_MIDWAY;
        finishRunAndProfile(false);
        addEventLog("Zatrzymano (Przekroczono limit czasu zamykania)");
    }

    // Overcurrent check and speed processing
    if (_currentState == DOOR_OPENING) {
        processMovement(true);
        checkOvercurrent(true);
        
        // Record current profile of this run
        if (now - _lastCurrentSampleTime >= 100) {
            _tempCurrents.push_back((uint16_t)_currentSensor.getCurrentmA());
            _lastCurrentSampleTime = now;
        }
    } 
    else if (_currentState == DOOR_CLOSING) {
        // Sprawdzenie bariery bezpieczeństwa
        if (isSafetyTriggered()) {
            addEventLog("!!! BEZPIECZEŃSTWO !!! Przerwana linia fotokomórki! Auto-rewers!");
            commandStop("Bariera bezpieczeństwa");
            delay(300); // krótka przerwa ochronna dla silnika przed nagłą zmianą kierunku
            commandOpen("Automatyczny rewers bezpieczeństwa");
            return;
        }

        processMovement(false);
        checkOvercurrent(false);
        
        // Record current profile of this run
        if (now - _lastCurrentSampleTime >= 100) {
            _tempCurrents.push_back((uint16_t)_currentSensor.getCurrentmA());
            _lastCurrentSampleTime = now;
        }
    }
}

void DoorController::processMovement(bool opening) {
    float slowSpeed = SLOW_SPEED_PERCENT;
    float fullSpeed = 100.0f;
    float speed = slowSpeed;
    
    // Definiowanie stref przejścia (ramp)
    float rampStartUp = 10.0f;    // Początek przyspieszania (od dołu)
    float rampEndUp = 20.0f;      // Koniec przyspieszania
    float rampStartDown = 80.0f;  // Początek zwalniania
    float rampEndDown = 90.0f;    // Koniec zwalniania (od góry)
    
    float pos = _positionPercent;
    
    if (pos < rampStartUp) {
        speed = slowSpeed;
    } else if (pos >= rampStartUp && pos < rampEndUp) {
        // Liniowa rampa w górę (przejście z 30 do 100)
        float ratio = (pos - rampStartUp) / (rampEndUp - rampStartUp);
        speed = slowSpeed + ratio * (fullSpeed - slowSpeed);
    } else if (pos >= rampEndUp && pos <= rampStartDown) {
        speed = fullSpeed;
    } else if (pos > rampStartDown && pos <= rampEndDown) {
        // Liniowa rampa w dół (przejście ze 100 do 30)
        float ratio = (pos - rampStartDown) / (rampEndDown - rampStartDown);
        speed = fullSpeed - ratio * (fullSpeed - slowSpeed);
    } else {
        speed = slowSpeed;
    }
    
    _activeSpeed = opening ? (int)speed : -(int)speed;
    _motor.setSpeed(_activeSpeed);
}

void DoorController::checkOvercurrent(bool opening) {
    unsigned long elapsed = millis() - _movementStartTime;
    
    // Ignore inrush current in the first 500ms
    if (elapsed < 500) return;
    
    int pct = (int)_positionPercent;
    if (pct >= 100) pct = 99;
    if (pct < 0) pct = 0;
    
    int segmentIdx = pct / 2; // Map 0-99% to 0-49 segment index
    
    uint16_t baseline = opening ? _profileOpen[segmentIdx] : _profileClose[segmentIdx];
    float activeCurrent = _currentSensor.getCurrentmA();
    
    // If we have no baseline recorded yet, use a safety fallback (5.0 Amperes)
    if (baseline == 0) {
        baseline = 2500; // default baseline assumption
    }
    
    if (activeCurrent > (baseline + _deltaI)) {
        Serial.print("!!! OVERCURRENT SAFETY TRIGGERED !!! Position %: ");
        Serial.print(pct);
        Serial.print(", Current: ");
        Serial.print(activeCurrent);
        Serial.print(" mA, Baseline: ");
        Serial.print(baseline);
        Serial.print(" mA, Max Allowed: ");
        Serial.println(baseline + _deltaI);
        
        commandStop("Zabezpieczenie przeciążeniowe");
        _currentState = DOOR_STOPPED_MIDWAY;
        
        // Visual indicator in Web UI - store the current profile that caused trigger
        finishRunAndProfile(opening);
        
        addEventLog("!!! PRZECIĄŻENIE !!! Awaryjne zatrzymanie (Prąd: " + String((int)activeCurrent) + " mA, Próg: " + String(baseline + _deltaI) + " mA)");
    }
}

void DoorController::finishRunAndProfile(bool opening) {
    _motor.stop();
    _activeSpeed = 0;
    
    // Keep record of last run currents for UI graphing
    _lastRunCurrents = _tempCurrents;
    _tempCurrents.clear();
    
    // Zapisz pozycję do pamięci NVS przy każdym zatrzymaniu silnika
    _prefs.begin("calib", false);
    _prefs.putFloat("last_pos", _positionPercent);
    _prefs.end();
}

void DoorController::commandOpen(const String& source) {
    if (isLearning()) return;
    if (_currentState == DOOR_OPENING || _currentState == DOOR_OPEN) return;
    
    if (_currentState == DOOR_CLOSING) {
        commandStop("Zmiana kierunku");
        delay(500); // 0.5s protection delay for motor & H-bridge
    }
    
    _currentState = DOOR_OPENING;
    _movementStartTime = millis();
    _lastUpdate = millis();
    _lastCurrentSampleTime = millis();
    _tempCurrents.clear();
    _lastDirectionWasOpening = true;
    
    addEventLog("Otwieranie bramy (Źródło: " + source + ")");
}

void DoorController::commandClose(const String& source) {
    if (isLearning()) return;
    if (_currentState == DOOR_CLOSING || _currentState == DOOR_CLOSED) return;
    
    if (_currentState == DOOR_OPENING) {
        commandStop("Zmiana kierunku");
        delay(500); // 0.5s protection delay for motor & H-bridge
    }
    
    _currentState = DOOR_CLOSING;
    _movementStartTime = millis();
    _lastUpdate = millis();
    _lastCurrentSampleTime = millis();
    _tempCurrents.clear();
    _lastDirectionWasOpening = false;
    
    addEventLog("Zamykanie bramy (Źródło: " + source + ")");
}

void DoorController::commandStop(const String& source) {
    if (isLearning()) {
        _motor.stop();
        _activeSpeed = 0;
        _currentState = DOOR_STOPPED_MIDWAY;
        _tempCurrents.clear();
        addEventLog("Zatrzymano naukę bramy (Zatrzymanie ręczne)");
        return;
    }
    
    if (_currentState == DOOR_OPENING || _currentState == DOOR_CLOSING) {
        _motor.stop();
        _activeSpeed = 0;
        bool wasOpening = (_currentState == DOOR_OPENING);
        _currentState = DOOR_STOPPED_MIDWAY;
        finishRunAndProfile(wasOpening);
        addEventLog("Zatrzymanie bramy (Źródło: " + source + ")");
    } else {
        // Jeśli brama stoi (np. w połowie drogi, w stanie IDLE lub na krańcówce),
        // ponowne naciśnięcie STOP powoduje zawsze ruch do góry (otwieranie).
        commandOpen(source);
    }
}

void DoorController::toggle(const String& source) {
    if (isLearning()) {
        commandStop(source);
        return;
    }
    
    if (_currentState == DOOR_OPENING || _currentState == DOOR_CLOSING) {
        commandStop(source);
    } else if (_currentState == DOOR_OPEN) {
        commandClose(source);
    } else if (_currentState == DOOR_CLOSED) {
        commandOpen(source);
    } else {
        if (_lastDirectionWasOpening) {
            commandClose(source);
        } else {
            commandOpen(source);
        }
    }
}

void DoorController::startLearning() {
    Serial.println("Starting Door Self-Learning sequence...");
    _currentState = DOOR_LEARNING_START;
    _learningCycle = 0;
    _tempCurrents.clear();
    
    memset(_learnProfileOpenAccum, 0, sizeof(_learnProfileOpenAccum));
    memset(_learnProfileCloseAccum, 0, sizeof(_learnProfileCloseAccum));
}

void DoorController::saveSettings(bool invert, uint16_t deltaI) {
    _motorInverted = invert;
    _deltaI = deltaI;
    _motor.setInverted(_motorInverted);
    
    _prefs.begin("calib", false);
    _prefs.putBool("invert", _motorInverted);
    _prefs.putUShort("delta_i", _deltaI);
    _prefs.end();
    
    Serial.println("Settings saved to NVS.");
}

bool DoorController::isOpenLimitPressed() const {
    // Krańcówka wciśnięta = stan HIGH na pinie
    return (digitalRead(PIN_LIMIT_OPEN) == HIGH);
}

bool DoorController::isCloseLimitPressed() const {
    // Krańcówka wciśnięta = stan HIGH na pinie (zwarcie do GND przy PULL-UP)
    return (digitalRead(PIN_LIMIT_CLOSE) == HIGH);
}

bool DoorController::isSafetyTriggered() const {
    // Pętla NC (Normally Closed): stan HIGH oznacza przerwanie obwodu (brak przejścia do GND)
    return (digitalRead(PIN_SAFETY_SENSOR) == LOW);
}

// Helper to resample collected currents vector into 50 segment profile array
static void resampleCurrents(const std::vector<uint16_t>& source, uint32_t* accumTarget) {
    int M = source.size();
    if (M == 0) return;
    for (int i = 0; i < 50; i++) {
        int start_idx = i * M / 50;
        int end_idx = (i + 1) * M / 50;
        if (end_idx <= start_idx) end_idx = start_idx + 1;
        if (end_idx > M) end_idx = M;
        
        long sum = 0;
        int count = 0;
        for (int j = start_idx; j < end_idx; j++) {
            sum += source[j];
            count++;
        }
        accumTarget[i] += (count > 0) ? (sum / count) : 0;
    }
}

void DoorController::handleLearning() {
    unsigned long now = millis();
    
    switch (_currentState) {
        case DOOR_LEARNING_START:
            _currentState = DOOR_LEARNING_OPENING;
            _movementStartTime = now;
            _activeSpeed = LEARN_SPEED_PERCENT;
            _motor.setSpeed(_activeSpeed);
            Serial.println("Learning: Opening to point zero...");
            break;
            
        case DOOR_LEARNING_OPENING:
            // Constant learning speed
            _activeSpeed = LEARN_SPEED_PERCENT;
            _motor.setSpeed(_activeSpeed);
            
            if (isOpenLimitPressed()) {
                _motor.stop();
                _activeSpeed = 0;
                Serial.println("Learning: Top limit reached (point zero). Pausing 2s...");
                
                // Non-blocking pause during learning transition
                delay(2000); 
                
                _currentState = DOOR_LEARNING_CLOSING;
                _movementStartTime = millis();
                _lastCurrentSampleTime = millis();
                _tempCurrents.clear();
                
                _activeSpeed = -LEARN_SPEED_PERCENT;
                _motor.setSpeed(_activeSpeed);
                Serial.print("Learning Cycle "); Serial.print(_learningCycle + 1); Serial.println(": Closing...");
            }
            break;
            
        case DOOR_LEARNING_CLOSING:
            if (isSafetyTriggered()) {
                commandStop("Bariera bezpieczeństwa");
                _currentState = DOOR_STOPPED_MIDWAY;
                addEventLog("!!! BEZPIECZEŃSTWO !!! Przerwana linia fotokomórki podczas uczenia! Anulowano.");
                return;
            }

            _activeSpeed = -LEARN_SPEED_PERCENT;
            _motor.setSpeed(_activeSpeed);
            
            // Record current profile
            if (now - _lastCurrentSampleTime >= 100) {
                _tempCurrents.push_back((uint16_t)_currentSensor.getCurrentmA());
                _lastCurrentSampleTime = now;
            }
            
            if (isCloseLimitPressed()) {
                _motor.stop();
                _activeSpeed = 0;
                
                uint32_t duration = millis() - _movementStartTime;
                _learnCloseTimes[_learningCycle] = duration;
                
                Serial.print("Learning Cycle "); Serial.print(_learningCycle + 1);
                Serial.print(" Closed in "); Serial.print(duration); Serial.println(" ms.");
                
                // Save current profile to close accumulator
                resampleCurrents(_tempCurrents, _learnProfileCloseAccum);
                _tempCurrents.clear();
                
                delay(2000); // short pause
                
                _currentState = DOOR_LEARNING_REOPENING;
                _movementStartTime = millis();
                _lastCurrentSampleTime = millis();
                
                _activeSpeed = LEARN_SPEED_PERCENT;
                _motor.setSpeed(_activeSpeed);
                Serial.print("Learning Cycle "); Serial.print(_learningCycle + 1); Serial.println(": Opening...");
            }
            break;
            
        case DOOR_LEARNING_REOPENING:
            _activeSpeed = LEARN_SPEED_PERCENT;
            _motor.setSpeed(_activeSpeed);
            
            // Record current profile
            if (now - _lastCurrentSampleTime >= 100) {
                _tempCurrents.push_back((uint16_t)_currentSensor.getCurrentmA());
                _lastCurrentSampleTime = now;
            }
            
            if (isOpenLimitPressed()) {
                _motor.stop();
                _activeSpeed = 0;
                
                uint32_t duration = millis() - _movementStartTime;
                _learnOpenTimes[_learningCycle] = duration;
                
                Serial.print("Learning Cycle "); Serial.print(_learningCycle + 1);
                Serial.print(" Opened in "); Serial.print(duration); Serial.println(" ms.");
                
                // Save current profile to open accumulator
                resampleCurrents(_tempCurrents, _learnProfileOpenAccum);
                _tempCurrents.clear();
                
                _learningCycle++;
                
                if (_learningCycle < 3) {
                    delay(2000);
                    _currentState = DOOR_LEARNING_CLOSING;
                    _movementStartTime = millis();
                    _lastCurrentSampleTime = millis();
                    
                    _activeSpeed = -LEARN_SPEED_PERCENT;
                    _motor.setSpeed(_activeSpeed);
                    Serial.print("Learning Cycle "); Serial.print(_learningCycle + 1); Serial.println(": Closing...");
                } else {
                    // Learning is finished!
                    _avgOpenTimeMs = (_learnOpenTimes[0] + _learnOpenTimes[1] + _learnOpenTimes[2]) / 3;
                    _avgCloseTimeMs = (_learnCloseTimes[0] + _learnCloseTimes[1] + _learnCloseTimes[2]) / 3;
                    
                    // Average the current profiles
                    for (int i = 0; i < 50; i++) {
                        _profileOpen[i] = _learnProfileOpenAccum[i] / 3;
                        _profileClose[i] = _learnProfileCloseAccum[i] / 3;
                    }
                    
                    saveCalibrationToNVS();
                    _currentState = DOOR_OPEN;
                    
                    Serial.println(">>> Learning Completed Successfully! <<<");
                    Serial.print("Avg Open Time: "); Serial.print(_avgOpenTimeMs); Serial.println(" ms");
                    Serial.print("Avg Close Time: "); Serial.print(_avgCloseTimeMs); Serial.println(" ms");
                }
            }
            break;
            
        default:
            break;
    }
}

void DoorController::saveCalibrationToNVS() {
    _prefs.begin("calib", false);
    _prefs.putUInt("avg_open", _avgOpenTimeMs);
    _prefs.putUInt("avg_close", _avgCloseTimeMs);
    _prefs.putBytes("prof_open", _profileOpen, sizeof(_profileOpen));
    _prefs.putBytes("prof_close", _profileClose, sizeof(_profileClose));
    _prefs.end();
    Serial.println("Calibration profile saved to NVS.");
}

void DoorController::loadCalibrationFromNVS() {
    _prefs.begin("calib", false); // read-write to automatically create namespace if not found

    _motorInverted = _prefs.getBool("invert", false);
    _deltaI = _prefs.getUShort("delta_i", DEFAULT_DELTA_I_MA);
    _avgOpenTimeMs = _prefs.getUInt("avg_open", DEFAULT_TRAVEL_TIME_MS);
    _avgCloseTimeMs = _prefs.getUInt("avg_close", DEFAULT_TRAVEL_TIME_MS);
    
    // Load profiles or keep them zero if not found
    size_t readLenOpen = _prefs.getBytes("prof_open", _profileOpen, sizeof(_profileOpen));
    size_t readLenClose = _prefs.getBytes("prof_close", _profileClose, sizeof(_profileClose));
    _positionPercent = _prefs.getFloat("last_pos", 50.0f);
    
    _prefs.end();
    
    if (readLenOpen == 0) {
        memset(_profileOpen, 0, sizeof(_profileOpen));
    }
    if (readLenClose == 0) {
        memset(_profileClose, 0, sizeof(_profileClose));
    }
    
    // Korekta pozycji na podstawie krańcówek przy starcie
    if (isOpenLimitPressed()) {
        _positionPercent = 100.0f;
    } else if (isCloseLimitPressed()) {
        _positionPercent = 0.0f;
    }
    
    Serial.println("Loaded settings from NVS.");
    Serial.print("Motor Inverted: "); Serial.println(_motorInverted);
    Serial.print("Safety Delta I: "); Serial.print(_deltaI); Serial.println(" mA");
    Serial.print("Avg Open Time: "); Serial.print(_avgOpenTimeMs); Serial.println(" ms");
    Serial.print("Avg Close Time: "); Serial.print(_avgCloseTimeMs); Serial.println(" ms");
}

void DoorController::addEventLog(const String& message) {
    EventLog el;
    
    // Format timestamp using NTP local time or fallback to uptime
    time_t now;
    struct tm timeinfo;
    time(&now);
    localtime_r(&now, &timeinfo);
    char buf[64];
    if (now > 100000000) {
        strftime(buf, sizeof(buf), "%d.%m %H:%M:%S", &timeinfo);
        el.timeStr = String(buf);
    } else {
        unsigned long secs = millis() / 1000;
        unsigned long mins = secs / 60;
        unsigned long hours = mins / 60;
        snprintf(buf, sizeof(buf), "%02lu:%02lu:%02lu", hours % 24, mins % 60, secs % 60);
        el.timeStr = String(buf);
    }
    el.message = message;
    
    _eventLogs.insert(_eventLogs.begin(), el); // Prepend to show newest first
    if (_eventLogs.size() > 20) {
        _eventLogs.pop_back();
    }
    
    Serial.print("[EVENT] [");
    Serial.print(el.timeStr);
    Serial.print("] ");
    Serial.println(message);
}

