#ifndef MOTOR_DRIVER_H
#define MOTOR_DRIVER_H

#include <Arduino.h>

class MotorDriver {
public:
    MotorDriver(uint8_t r_pwm, uint8_t l_pwm, uint8_t r_en, uint8_t l_en);
    void begin();
    
    // Speed: -100 (Full Close) to 100 (Full Open), 0 for Stop
    void setSpeed(int speed);
    void stop();

    // Direction configuration
    void setInverted(bool inverted);
    bool isInverted() const { return _inverted; }

private:
    uint8_t _r_pwm;
    uint8_t _l_pwm;
    uint8_t _r_en;
    uint8_t _l_en;
    bool _inverted;


    // ESP32 PWM Channel config
    const int freq = 5000;
    const int resolution = 8;
    const int channel_r = 0;
    const int channel_l = 1;
};

#endif
