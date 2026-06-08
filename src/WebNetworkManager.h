#ifndef WEB_NETWORK_MANAGER_H
#define WEB_NETWORK_MANAGER_H

#include <Arduino.h>
#include <WebServer.h>
#include <ArduinoOTA.h>
#include <Preferences.h>
#include "DoorController.h"
#include "RemoteHandler.h"
#include "CurrentSensor.h"
#include "config.h"

class WebNetworkManager {
public:
    WebNetworkManager(DoorController& controller, RemoteHandler& remote, CurrentSensor& currentSensor);
    void begin();
    void update();

private:
    DoorController& _controller;
    RemoteHandler& _remote;
    CurrentSensor& _currentSensor;
    WebServer _server;
    Preferences _wifiPrefs;

    void handleRoot();
    void handleOpen();
    void handleClose();
    void handleStop();
    
    // Learning
    void handleStartLearning();
    
    // Settings configuration
    void handleSaveConfig();
    
    // Remote Management Actions
    void handleCreateRemote();
    void handleStartPairing();
    void handleCancelPairing();
    void handleRemoveRemote();
    void handleRenameRemote();
    
    // APIs for AJAX
    void handleGetStatusJson();
    void handleGetLogsJson();
    void handleCalibrateZero();
    void handleSetMode();

    bool _configModeActive;

    String getHTML();
};

#endif
