# SJS Labs – Smart Greenhouse AI

ESP32-CAM and Arduino Nano based greenhouse monitoring prototype with a laptop-hosted Flask image-analysis service.

> Developed under **SJS Labs | Projects & Innovation**. This repository documents a prototype project.

## Features
- ESP32-CAM live camera stream and browser dashboard.
- Arduino Nano reads DHT11, soil and flame sensors and controls relay, buzzer and light outputs.
- UART link exchanges sensor and control data between Nano and ESP32-CAM.
- Laptop Flask server accepts plant images for AI-assisted analysis.
- Dashboard includes pump and street-light controls as implemented in firmware.

## Hardware / Components
- AI Thinker ESP32-CAM
- Arduino Nano
- DHT11
- Soil moisture sensor
- Flame sensor
- Relay module and separately powered DC pump
- Buzzer, LED and 16×2 I2C LCD

## Software / Technologies
- Arduino C++
- ESP32 camera web server
- Python 3.10+
- Flask
- OpenRouter-compatible AI API
- HTML/CSS/JavaScript

## Repository contents
See the source folders for firmware and server code. `docs/` contains supplied diagrams or documentation where available.

## Setup
1. Open `Smart_Greenhouse/ESP32CAM_Greenhouse_AI/` in Arduino IDE and install the ESP32 board support.
2. Copy `secrets.example.h` to `secrets.h` in the same folder and enter your Wi-Fi details. Do not commit `secrets.h`.
3. Review the camera board selection and `camera_pins.h`, then upload to the ESP32-CAM.
4. Open `Smart_Greenhouse/Nano_Greenhouse_AI/` and install the DHT, SoftwareSerial and LiquidCrystal_I2C libraries; upload the Nano sketch.
5. Follow the wiring comments in both sketches. Use a level divider from Nano TX to ESP32-CAM RX.
6. In the server folder, install `requirements.txt`, set `OPENROUTER_API_KEY` in your local terminal and run `server.py`.
7. Update the private laptop server URL in the ESP32-CAM sketch for your own network before upload.

## Safety, security and limitations
The firmware controls a pump and other loads. Test with the pump disconnected first, confirm relay polarity and use a separately rated power supply. The AI server requires a private API key. The dashboard and fire indication are prototype features, not certified agricultural or fire-safety equipment.

- Remove or keep private all real credentials, tokens, private network addresses and personal data.
- Verify wiring, voltage levels and actuator behavior before powering the complete prototype.
- This project is an educational / demonstration prototype, not a certified safety system.

## Author
**SJS Labs – Projects & Innovation**
