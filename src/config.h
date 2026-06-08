#ifndef CONFIG_H
#define CONFIG_H

#include <Arduino.h>

// Motor Driver Pins (BTS7960)
#define MOTOR_R_PWM 26 //pomarańczowy
#define MOTOR_L_PWM 27 //żółty
#define MOTOR_R_EN  25 ////czerwony
#define MOTOR_L_EN  33 //brązowy

// Hardware Pins
#define PIN_LIMIT_OPEN    16 // Slot 1 (od lewej): Krańcówka GÓRA (RX2 / GPIO16)
#define PIN_WALL_BUTTON   13 // Slot 2 (od lewej): Przycisk ścienny (D19)
#define PIN_LIMIT_CLOSE   19 // Slot 3 (od lewej): Krańcówka DÓŁ (D13)
#define PIN_SAFETY_SENSOR 18 // Slot 4 (od lewej): Fotokomórka NC (D18)
#define PIN_RX            32 // Odbiornik RF 433MHz (D32)
#define PIN_ACS712        34 // Analog Pin for ACS712 current sensor (D34) //pomarańczowy


// Current Sensor Calibration Parameters
#define ACS712_MILLIAMPS_PER_MV 10.0f // Sensitivity for ACS712-20A (100 mV/A) -> 1 mV = 10 mA



// Settings Defaults
#define DEFAULT_TRAVEL_TIME_MS  15000
#define DEFAULT_DELTA_I_MA      1500  // 1.5A overcurrent margin
#define LEARN_SPEED_PERCENT     100    // Speed at which the door runs during self-learning
#define SLOW_SPEED_PERCENT      50    // Speed during the 15% start/end slow-down zones

// WiFi Credentials (default fallback)
#define DEFAULT_WIFI_SSID "SPElektronik"
#define DEFAULT_WIFI_PASS "serwis1234"

#endif

