#pragma once

// Keep device-specific credentials in the ignored device_config.local.h file.
#if __has_include("device_config.local.h")
#include "device_config.local.h"
#else
#include <stdint.h>

static const char WIFI_SSID[] = "SET_WIFI_SSID";
static const char WIFI_PASSWORD[] = "SET_WIFI_PASSWORD";
static const char MQTT_BROKER_HOST[] = "SET_MQTT_HOST";
static const uint16_t MQTT_BROKER_PORT = 8883;
static const char MQTT_USERNAME[] = "SET_MQTT_USERNAME";
static const char MQTT_PASSWORD[] = "SET_MQTT_PASSWORD";
static const char MQTT_DEVICE_ID[] = "SET_MQTT_DEVICE_ID";
static const char MQTT_ROOT_CA[] = "";
#endif

#ifndef AGROTECH_SIM800L_APN
#define AGROTECH_SIM800L_APN ""
#endif

#ifndef AGROTECH_SMS_TEST_NUMBER
#define AGROTECH_SMS_TEST_NUMBER ""
#endif

#ifndef AGROTECH_SIM800L_TX_PIN
#define AGROTECH_SIM800L_TX_PIN 17
#endif

#ifndef AGROTECH_SIM800L_RX_PIN
#define AGROTECH_SIM800L_RX_PIN 16
#endif

#ifndef AGROTECH_SIM800L_UART_NUM
#define AGROTECH_SIM800L_UART_NUM 2
#endif

#ifndef AGROTECH_SIM800L_BAUD
#define AGROTECH_SIM800L_BAUD 115200
#endif

#ifndef AGROTECH_SIM800L_PWRKEY_PIN
#define AGROTECH_SIM800L_PWRKEY_PIN 18
#endif
