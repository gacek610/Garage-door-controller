#include <Arduino.h>
#include "config.h"
#include "MotorDriver.h"
#include "DoorController.h"
#include "WebNetworkManager.h"
#include "RemoteHandler.h"
#include "CurrentSensor.h"

// Instantiate Global Objects

MotorDriver motor(MOTOR_R_PWM, MOTOR_L_PWM, MOTOR_R_EN, MOTOR_L_EN);
CurrentSensor currentSensor;
DoorController door(motor, currentSensor);
RemoteHandler remote(door);
WebNetworkManager network(door, remote, currentSensor);


void setup() {
    Serial.begin(115200);
    Serial.println("--- Garage Door Controller Starting ---");

    // Initialize Components
    door.begin();
    remote.begin();
    currentSensor.begin();
    network.begin(); // Network last to have all components ready

    Serial.println("System Ready.");
}

void loop() {
    // Update Control Loops
    door.update();
    network.update();
    remote.update();
    
    // Small delay to prevent watchdog starvation if loops are tight
    delay(10); 
}

