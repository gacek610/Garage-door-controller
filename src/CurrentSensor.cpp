#include "CurrentSensor.h"

CurrentSensor::CurrentSensor() : _voltageZeroMiliwolty(2500), _currentmA(0.0f), _lastUpdate(0), _isCalibratedFromNVS(false) {}

CurrentSensor::~CurrentSensor() {}

void CurrentSensor::begin() {
    pinMode(PIN_ACS712, INPUT);
    
    // Configure bit width (12 bits: 0 - 4095)
    analogReadResolution(12);
    
    // Load calibration from NVS
    Preferences prefs;
    prefs.begin("sensor", true); // read-only
    _voltageZeroMiliwolty = prefs.getUInt("zero_mv", 0);
    prefs.end();
    
    if (_voltageZeroMiliwolty == 0) {
        Serial.println("No saved calibration found. Performing initial calibration...");
        calibrateZero();
    } else {
        _isCalibratedFromNVS = true;
        Serial.print("Loaded zero offset from NVS: ");
        Serial.print(_voltageZeroMiliwolty);
        Serial.println(" mV");
    }
    
    Serial.println("Current Sensor initialized.");
}

void CurrentSensor::calibrateZero() {
    Serial.println("Calibrating ACS712 current sensor zero offset...");
    uint32_t sumaMiliwoltow = 0;
    const int samples = 200;
    for (int i = 0; i < samples; i++) {
        sumaMiliwoltow += analogReadMilliVolts(PIN_ACS712);
        delay(5);
    }
    _voltageZeroMiliwolty = sumaMiliwoltow / samples;
    _currentmA = 0.0f;
    _isCalibratedFromNVS = true;
    
    // Save to NVS
    Preferences prefs;
    prefs.begin("sensor", false); // read-write
    prefs.putUInt("zero_mv", _voltageZeroMiliwolty);
    prefs.end();
    
    Serial.print("ACS712 Zero Voltage Offset Calibrated & Saved: ");
    Serial.print(_voltageZeroMiliwolty);
    Serial.println(" mV");
}

void CurrentSensor::update() {
    unsigned long now = millis();
    if (now - _lastUpdate >= UPDATE_INTERVAL_MS) {
        // 1. Oversampling for smooth result (15 samples over ~0.2ms)
        uint32_t sumaMiliwoltow = 0;
        const int numSamples = 15;
        const int sampleDelayUs = 10;
        
        for (int i = 0; i < numSamples; i++) {
            sumaMiliwoltow += analogReadMilliVolts(PIN_ACS712);
            delayMicroseconds(sampleDelayUs);
        }
        uint32_t aktualneNapiecieMiliwolty = sumaMiliwoltow / numSamples;
        
        // 2. Absolute difference in millivolts
        int32_t roznicaMiliwoltow = abs((int32_t)_voltageZeroMiliwolty - (int32_t)aktualneNapiecieMiliwolty);
        
        // 3. Eliminate negative noise and apply soft deadband
        float rawmA = 0.0f;
        int32_t deadbandMv = 15;
        if (roznicaMiliwoltow > deadbandMv) {
            rawmA = (float)(roznicaMiliwoltow - deadbandMv) * ACS712_MILLIAMPS_PER_MV;
        }
        
        // 4. Low-pass filter (Exponential Moving Average)
        // Faster reaction coefficient (0.25) to match the 50ms sampling rate
        _currentmA = (_currentmA * 0.75f) + (rawmA * 0.25f);
        
        
        
        _lastUpdate = now;
    }
}

float CurrentSensor::getCurrentmA() const {
    return _currentmA;
}
