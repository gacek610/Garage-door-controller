#include "MotorDriver.h"

MotorDriver::MotorDriver(uint8_t r_pwm, uint8_t l_pwm, uint8_t r_en, uint8_t l_en) 
    : _r_pwm(r_pwm), _l_pwm(l_pwm), _r_en(r_en), _l_en(l_en), _inverted(false) {}

void MotorDriver::begin() {
    pinMode(_r_en, OUTPUT);
    pinMode(_l_en, OUTPUT);
    
    // Enable the driver
    digitalWrite(_r_en, HIGH);
    digitalWrite(_l_en, HIGH);

    // New LEDC API for ESP32 Core 3.x (direct pin-based configuration)
    ledcAttach(_r_pwm, freq, resolution);
    ledcAttach(_l_pwm, freq, resolution);
    
    stop();
}

void MotorDriver::setInverted(bool inverted) {
    _inverted = inverted;
}

void MotorDriver::setSpeed(int speed) {
    // Apply inversion if configured
    if (_inverted) {
        speed = -speed;
    }

    // Constrain speed to -100 to 100
    if (speed > 100) speed = 100;
    if (speed < -100) speed = -100;

    // Convert percent to PWM duty (0-255 for 8-bit)
    int duty = map(abs(speed), 0, 100, 0, 255);

    if (speed > 0) {
        // Open direction
        ledcWrite(_r_pwm, duty);
        ledcWrite(_l_pwm, 0);
    } else if (speed < 0) {
        // Close direction
        ledcWrite(_r_pwm, 0);
        ledcWrite(_l_pwm, duty);
    } else {
        stop();
    }
}

void MotorDriver::stop() {
    ledcWrite(_r_pwm, 0);
    ledcWrite(_l_pwm, 0);
}

