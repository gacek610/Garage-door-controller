#ifndef DOOR_CONTROLLER_H
#define DOOR_CONTROLLER_H

#include <Arduino.h>
#include <Preferences.h>
#include <vector>
#include "MotorDriver.h"
#include "CurrentSensor.h"
#include "config.h"

enum DoorState {
    DOOR_IDLE,
    DOOR_OPENING,
    DOOR_CLOSING,
    DOOR_OPEN,
    DOOR_CLOSED,
    DOOR_STOPPED_MIDWAY,
    
    // Learning states
    DOOR_LEARNING_START,
    DOOR_LEARNING_OPENING,
    DOOR_LEARNING_CLOSING,
    DOOR_LEARNING_REOPENING
};

struct EventLog {
    String timeStr;
    String message;
};

class DoorController {
public:
    DoorController(MotorDriver& motor, CurrentSensor& currentSensor);
    void begin();
    void update();
    void commandOpen(const String& source = "Web");
    void commandClose(const String& source = "Web");
    void commandStop(const String& source = "Web");
    void toggle(const String& source = "Web"); // Cycle: Open -> Stop -> Close -> Stop
    
    // Learning / Calibration Control
    void startLearning();
    
    // Settings configuration
    void saveSettings(bool invert, uint16_t deltaI);

    // Getters
    DoorState getState() const { return _currentState; }
    bool isLearning() const;
    int getLearningCycle() const { return _learningCycle; }
    uint32_t getAvgOpenTime() const { return _avgOpenTimeMs; }
    uint32_t getAvgCloseTime() const { return _avgCloseTimeMs; }
    uint16_t getDeltaI() const { return _deltaI; }
    bool isMotorInverted() const { return _motorInverted; }
    const uint16_t* getProfileOpen() const { return _profileOpen; }

    const uint16_t* getProfileClose() const { return _profileClose; }
    
    int getPositionPercent() const;
    int getActiveSpeed() const { return _activeSpeed; }
    float getActiveCurrent() const;
    bool isLimitOpenPressed() const { return isOpenLimitPressed(); }
    bool isLimitClosePressed() const { return isCloseLimitPressed(); }
    bool isSafetyTriggered() const;
    const std::vector<uint16_t>& getLastRunCurrents() const { return _lastRunCurrents; }

    // Event History Logs
    void addEventLog(const String& message);
    const std::vector<EventLog>& getEventLogs() const { return _eventLogs; }


private:
    MotorDriver& _motor;
    CurrentSensor& _currentSensor;
    DoorState _currentState;
    
    unsigned long _movementStartTime;
    unsigned long _lastUpdate;
    int _activeSpeed;


    // Calibration settings (NVS)
    uint32_t _avgOpenTimeMs;
    uint32_t _avgCloseTimeMs;
    uint16_t _deltaI; // mA
    bool _motorInverted;
    uint16_t _profileOpen[50];
    uint16_t _profileClose[50];


    // Learning tracking
    int _learningCycle; // 0, 1, or 2
    uint32_t _learnOpenTimes[3];
    uint32_t _learnCloseTimes[3];
    unsigned long _lastCurrentSampleTime;
    std::vector<uint16_t> _tempCurrents;
    std::vector<uint16_t> _lastRunCurrents;
    
    // Arrays to accumulate profiles across learning cycles before averaging
    uint32_t _learnProfileOpenAccum[50];
    uint32_t _learnProfileCloseAccum[50];

    Preferences _prefs;

    void processMovement(bool opening);
    bool isOpenLimitPressed() const;
    bool isCloseLimitPressed() const;
    
    void handleLearning();
    void finishRunAndProfile(bool opening);
    void checkOvercurrent(bool opening);
    
    std::vector<EventLog> _eventLogs;
    bool _lastWallButtonState;
    unsigned long _lastWallButtonDebounceTime;
    bool _lastLimitOpenState;
    bool _lastLimitCloseState;
    bool _lastDirectionWasOpening;
    float _positionPercent;

    void saveCalibrationToNVS();
    void loadCalibrationFromNVS();
};

#endif
