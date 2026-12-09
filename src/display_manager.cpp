#include "display_manager.h"

#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Arduino.h>
#include <Wire.h>
#include <math.h>
#include <stdio.h>

namespace agrotech
{
namespace
{

const uint8_t OledSdaPin = 21;
const uint8_t OledSclPin = 22;
const int ScreenWidth = 128;
#ifndef OLED_HEIGHT
#define OLED_HEIGHT 32
#endif
const int ScreenHeight = OLED_HEIGHT;
const int OledReset = -1;
const unsigned long DisplayCycleSeconds = 24;
const unsigned long SensorPageSeconds = 18;
const unsigned long NetworkPageSeconds = 4;

Adafruit_SSD1306 display(ScreenWidth, ScreenHeight, &Wire, OledReset);

} // namespace

void DisplayManager::begin()
{
  Wire.begin(OledSdaPin, OledSclPin);
  Wire.setClock(100000);
  delay(100);

  uint8_t displayAddress = 0;

  Serial.printf("Scanning I2C OLED at SDA=%u, SCL=%u...\n",
                OledSdaPin, OledSclPin);
  for (uint8_t address = 1; address < 127; ++address)
  {
    Wire.beginTransmission(address);
    const uint8_t result = Wire.endTransmission();
    if (result == 0)
    {
      Serial.printf("I2C device found at 0x%02X\n", address);
      if (address == 0x3C || address == 0x3D)
        displayAddress = address;
    }
  }

  if (displayAddress == 0)
  {
    Serial.println("No SSD1306 I2C display found at 0x3C or 0x3D.");
    Serial.println("Check OLED VCC/GND/SDA/SCL wiring and power.");
    return;
  }

  ready_ = display.begin(SSD1306_SWITCHCAPVCC, displayAddress, false, false);
  if (!ready_)
  {
    Serial.println("SSD1306 display initialization failed.");
    display.ssd1306_command(SSD1306_DISPLAYOFF);
    delay(100);
    display.ssd1306_command(SSD1306_DISPLAYON);
    return;
  }

  display.ssd1306_command(SSD1306_DISPLAYOFF);
  delay(50);
  display.ssd1306_command(SSD1306_DISPLAYON);
  display.dim(false);
  display.ssd1306_command(SSD1306_NORMALDISPLAY);
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  display.println("AGROTECH");
  display.println("Starting...");
  display.display();
  delay(100);
  display.display();
  lastUpdate_ = millis();
  Serial.printf("SSD1306 %dx%d display ready at 0x%02X.\n",
                ScreenWidth, ScreenHeight, displayAddress);
}

void DisplayManager::printTemperature(const char *label, float temperature)
{
  display.print(label);
  if (isnan(temperature))
  {
    display.println("--");
    return;
  }

  display.print(temperature, 1);
  display.println(" C");
}

void DisplayManager::update(const SensorReadings &readings,
                            const RelayController &relays,
                            const char *networkPath, bool mqttConnected,
                            bool bluetoothConnected, uint32_t pairingPasskey,
                            bool bluetoothEnabled, const char *gprsStatus)
{
  if (!ready_ || millis() - lastUpdate_ < 1000)
    return;

  lastUpdate_ = millis();
  const unsigned long cyclePosition = (millis() / 1000) % DisplayCycleSeconds;
  const uint8_t page = cyclePosition < SensorPageSeconds
                           ? 0
                           : cyclePosition < SensorPageSeconds + NetworkPageSeconds
                                 ? 1
                                 : 2;
  display.clearDisplay();
  display.setCursor(0, 0);

  if (page == 0)
  {
    display.print("DHT T:");
    if (isnan(readings.dhtTemperature))
      display.print("--");
    else
      display.print(readings.dhtTemperature, 1);
    display.print("C H:");
    if (isnan(readings.humidity))
      display.println("--");
    else
    {
      display.print(readings.humidity, 0);
      display.println("%");
    }

    printTemperature("DS1: ", readings.ds18b20_1);
    printTemperature("DS2: ", readings.ds18b20_2);
    display.print("MQ:");
    if (isnan(readings.mq137Voltage))
      display.print("--");
    else
      display.print(readings.mq137Voltage, 2);
    display.print("V NH3:");
    if (isnan(readings.nh3Ppm))
      display.println("--ppm");
    else
    {
      display.print(readings.nh3Ppm, 1);
      display.println("ppm");
    }
  }
  else if (page == 1)
  {
    display.print("Net: ");
    display.println(networkPath == nullptr ? "offline" : networkPath);
    display.print("GPRS: ");
    display.println(gprsStatus == nullptr ? "unknown" : gprsStatus);
    display.print("MQ: ");
    display.println(mqttConnected ? "connected" : "offline");
    display.print("R1:");
    display.print(relays.state(0) ? "ON" : "OFF");
    display.print(" R2:");
    display.println(relays.state(1) ? "ON" : "OFF");
    display.print("R3:");
    display.print(relays.state(2) ? "ON" : "OFF");
    display.print(" R4:");
    display.println(relays.state(3) ? "ON" : "OFF");
  }
  else
  {
    if (!bluetoothEnabled)
    {
      display.println("Bluetooth disabled");
      display.println("RAM diagnostic");
      display.display();
      return;
    }

    display.println("Bluetooth pairing");
    char passkeyText[7];
    snprintf(passkeyText, sizeof(passkeyText), "%06lu",
             static_cast<unsigned long>(pairingPasskey));
    display.print("Passkey: ");
    display.println(passkeyText);
    display.print("Phone: ");
    display.println(bluetoothConnected ? "connected" : "waiting");
  }

  display.display();
}

} // namespace agrotech
