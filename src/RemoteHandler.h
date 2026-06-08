#ifndef REMOTE_HANDLER_H
#define REMOTE_HANDLER_H

#include <Arduino.h>
#include <RCSwitch.h>
#include <Preferences.h>
#include <vector>
#include "DoorController.h"
#include "config.h"

struct SavedRemote {
    String name;
    unsigned long buttonCodes[4]; // [0] = Open, [1] = Close, [2] = Stop, [3] = Toggle/Step
};

class RemoteHandler {
public:
    RemoteHandler(DoorController& controller);
    void begin();
    void update();
    
    // Remote Management
    void startPairing(int rIdx, int bIdx);
    void cancelPairing();
    bool isPairing() const { return _pairingMode; }
    int getPairingRemoteIdx() const { return _pairingRemoteIdx; }
    int getPairingButtonIdx() const { return _pairingButtonIdx; }
    
    void createRemote(String name);
    void removeRemote(int idx);
    void renameRemote(int idx, String newName);
    const std::vector<SavedRemote>& getRemotes() const { return _remotes; }

private:
    DoorController& _controller;
    RCSwitch _mySwitch;
    Preferences _prefs;
    
    std::vector<SavedRemote> _remotes;
    bool _pairingMode = false;
    int _pairingRemoteIdx = -1;
    int _pairingButtonIdx = -1;
    unsigned long _pairingStartTime = 0;
    
    // Debouncing
    unsigned long _lastTriggerTime = 0;
    const unsigned long DEBOUNCE_DELAY = 1500; // 1.5 seconds

    void loadRemotes();
    void saveAllRemotes();
};

#endif

