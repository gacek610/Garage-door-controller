#ifndef CURRENT_SENSOR_H
#define CURRENT_SENSOR_H

#include <Arduino.h>
#include <Preferences.h>
#include "config.h"

class CurrentSensor {
public:
    CurrentSensor();
    ~CurrentSensor();
    void begin();
    void update();
    
    // Returns the smoothed current in mA (always positive/absolute motor current)
    float getCurrentmA() const;
    
    // Re-calibrates the zero current voltage level (offset)
    void calibrateZero();

    // Returns whether the calibration was successfully loaded from NVS
    bool isCalibratedFromNVS() const { return _isCalibratedFromNVS; }

private:
    uint32_t _voltageZeroMiliwolty;
    float _currentmA;
    unsigned long _lastUpdate;
    bool _isCalibratedFromNVS;
    
    static const unsigned long UPDATE_INTERVAL_MS = 50; // 20 Hz sampling
};

#endif
