// Arduino Nano ATmega328P (5V): DHT11, soil DO, flame DO, LED, active buzzer, 16x2 I2C LCD.
// Added: one 5V relay module on D6 for a separately powered DC water pump.
// ESP32-CAM GPIO13 TX -> Nano D10 RX; Nano D11 TX -> divider -> ESP32-CAM GPIO14 RX.
#include <Arduino.h>
#include <SoftwareSerial.h>
#include <DHT.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <math.h>

const uint8_t DHT_PIN = 2;
const uint8_t SOIL_PIN = 3;
const uint8_t FLAME_PIN = 4;
const uint8_t LED_PIN = 5;
const uint8_t RELAY_PIN = 6;
const uint8_t BUZZER_PIN = 7; // Active buzzer module, preferably via a transistor if needed
SoftwareSerial espLink(10, 11); // RX, TX
DHT dht(DHT_PIN, DHT11);
LiquidCrystal_I2C lcd(0x27, 16, 2); // Try 0x3F only if your backpack uses that address

float temperature = NAN, humidity = NAN;
bool validDht = false;
bool ledOn = false, buzzerOn = false, alertsEnabled = true;
int soilRaw = HIGH, flameRaw = HIGH;
int soilDryLevel = LOW, flameActiveLevel = LOW; // observed sensor: LOW=DRY, HIGH=WET
// Pump safety: 5-second watering pulses, 30-second cooldown, 2-second dry confirmation.
// Most relay modules are active LOW; change these two levels if your module is active HIGH.
const uint8_t RELAY_ON_LEVEL = HIGH, RELAY_OFF_LEVEL = LOW; // observed inverted control; VERIFY COM+NO and relay LED
// AUTO max 10 seconds, manual ON max 5 seconds; wet reading resets AUTO safety lockout.
uint8_t pumpMode = 2; // 0=AUTO, 1=manual ON, 2=OFF; default OFF
bool pumpOn = false, pumpEverRun = false;
unsigned long pumpStarted = 0, pumpStopped = 0, drySince = 0;

// mode: 0=AUTO, 1=manual ON, 2=manual OFF
uint8_t lightMode = 0;
unsigned long lastDht = 0, lastSense = 0, lastSend = 0, lastLCD = 0, lastDebug = 0;
int lastSentFlame = -1, lastSentSoil = -1, lastSentBuzzer = -1;
uint8_t flameCandidate = HIGH; unsigned long flameCandidateSince = 0;
unsigned long lastClockSyncMs = 0;
unsigned long syncedEpoch = 0;
bool timeValid = false;
char inputLine[48]; uint8_t inputLen = 0;
char aiResult[17] = "NO AI RESULT";
bool hasAI = false;

void updateClockAndOutputs() {
  // Epoch is UTC seconds; add +05:30 to get time of day in India.
  // If never synced, AUTO remains OFF (safe default).
  if (timeValid && millis() - lastClockSyncMs > 6UL * 3600UL * 1000UL) timeValid = false;
  if (lightMode == 1) ledOn = true;
  else if (lightMode == 2) ledOn = false;
  else if (!timeValid) ledOn = false;
  else {
    unsigned long epoch = syncedEpoch + (millis() - lastClockSyncMs) / 1000UL;
    unsigned long daySec = (epoch + 19800UL) % 86400UL;
    ledOn = daySec >= (18UL * 3600UL + 30UL * 60UL) || daySec < 6UL * 3600UL;
  }
  digitalWrite(LED_PIN, ledOn ? HIGH : LOW);

  // Short non-blocking beeps only while fire is indicated.
  const bool flameDetected = flameRaw == flameActiveLevel;
  buzzerOn = alertsEnabled && flameDetected && (millis() % 900UL < 180UL);
  digitalWrite(BUZZER_PIN, buzzerOn ? HIGH : LOW);
}

// Relay 1 on Nano D6. Set relay polarity for the actual board, and ALWAYS use COM+NO.
// AUTO: dry starts after 2s stable; wet stops immediately.
// Safety: 10s maximum continuous run; lockout until soil becomes wet.
// Manual ON is a 5s test, then returns to OFF.
static bool autoSafetyLockout = false;
void updatePump() {
  const unsigned long now = millis();
  const bool dry = (soilRaw == soilDryLevel);
  if (!dry) { drySince = 0; autoSafetyLockout = false; }
  else if (!drySince) drySince = now;
  const bool dryConfirmed = drySince && now - drySince >= 2000UL;
  bool requested = false;
  if (pumpMode == 1) requested = true;
  if (pumpMode == 0 && dryConfirmed && !autoSafetyLockout) requested = true;
  if (pumpMode == 0 && !dry) requested = false;
  if (pumpOn && now - pumpStarted >= (pumpMode == 1 ? 5000UL : 10000UL)) {
    requested = false;
    if (pumpMode == 1) pumpMode = 2;
    else autoSafetyLockout = true;
  }
  if (requested && !pumpOn) { pumpOn = true; pumpStarted = now; }
  else if (!requested && pumpOn) { pumpOn = false; pumpStopped = now; pumpEverRun = true; }
  digitalWrite(RELAY_PIN, pumpOn ? RELAY_ON_LEVEL : RELAY_OFF_LEVEL);
}

void handleCommand(const char* cmd) {
  if (strncmp(cmd,"R,",2)==0) {
    if (cmd[2]=='A') pumpMode=0;
    else if (cmd[2]=='1') pumpMode=1;
    else if (cmd[2]=='0') pumpMode=2;
  } else if (strncmp(cmd,"L,",2)==0) {
    if (cmd[2]=='A') lightMode=0;
    else if (cmd[2]=='1') lightMode=1;
    else if (cmd[2]=='0') lightMode=2;
  } else if (strncmp(cmd,"P,S,",4)==0 && (cmd[4]=='0'||cmd[4]=='1')) {
    soilDryLevel = cmd[4]-'0';
  } else if (strncmp(cmd,"P,F,",4)==0 && (cmd[4]=='0'||cmd[4]=='1')) {
    flameActiveLevel = cmd[4]-'0';
  } else if (strncmp(cmd,"B,",2)==0 && (cmd[2]=='0'||cmd[2]=='1')) {
    alertsEnabled = cmd[2]=='1';
  } else if (strncmp(cmd,"A,",2)==0) {
    strncpy(aiResult, cmd+2, 16); aiResult[16] = 0; hasAI = true;
  } else if (strncmp(cmd,"T,",2)==0) {
    unsigned long x = strtoul(cmd+2, nullptr, 10);
    if (x > 1700000000UL) {
      syncedEpoch=x;
      lastClockSyncMs=millis();
      timeValid=true;
    }
  }
}

void pollCommands() {
  while (espLink.available()) {
    char c = (char)espLink.read();
    if (c=='\r') continue;
    if (c=='\n') {
      inputLine[inputLen]=0;
      handleCommand(inputLine);
      inputLen=0;
    } else if (inputLen < sizeof(inputLine)-1) {
      inputLine[inputLen++]=c;
    } else inputLen=0;
  }
}

void sendSensors() {
  // S,temp,hum,soilRaw,flameRaw,ledOn,buzzerOn,dhtOK,timeValid,mode\n
  espLink.print(F("S,"));
  espLink.print(validDht?temperature:0.0f,1);espLink.print(',');
  espLink.print(validDht?humidity:0.0f,1);espLink.print(',');
  espLink.print(soilRaw);espLink.print(',');
  espLink.print(flameRaw);espLink.print(',');
  espLink.print(ledOn?1:0);espLink.print(',');
  espLink.print(buzzerOn?1:0);espLink.print(',');
  espLink.print(validDht?1:0);espLink.print(',');
  espLink.print(timeValid?1:0);espLink.print(',');
  espLink.print(lightMode);espLink.print(',');
  espLink.print(pumpOn?1:0);espLink.print(',');espLink.println(pumpMode);
}

void updateLCD() {
  static uint8_t lcdPage = 0;
  lcdPage = (lcdPage + 1) % (hasAI ? 3 : 2);
  // Overwrite both lines to avoid LCD flickering caused by lcd.clear().
  lcd.setCursor(0,0); lcd.print(F("                "));
  lcd.setCursor(0,1); lcd.print(F("                "));
  if (lcdPage == 0) {
    lcd.setCursor(0,0);
    lcd.print(F("TEMP:"));
    if (validDht) lcd.print(temperature,1); else lcd.print(F("--"));
    lcd.print(F("C"));
    lcd.setCursor(0,1);
    lcd.print(F("HUM :"));
    if (validDht) lcd.print(humidity,1); else lcd.print(F("--"));
    lcd.print(F("%"));
  } else if (lcdPage == 1) {
    lcd.setCursor(0,0);
    lcd.print(F("SOIL:"));lcd.print(soilRaw==soilDryLevel?F("DRY"):F("WET"));
    lcd.setCursor(0,1);
    lcd.print(F("FIRE:"));lcd.print(flameRaw==flameActiveLevel?F("YES"):F("NO"));
    lcd.print(F(" L:"));lcd.print(ledOn?F("1"):F("0"));
  } else {
    lcd.setCursor(0,0); lcd.print(F("AI PLANT RESULT:"));
    lcd.setCursor(0,1); lcd.print(aiResult);
  }
}

void setup() {
  Serial.begin(115200);
  espLink.begin(9600);
  pinMode(SOIL_PIN, INPUT_PULLUP);
  pinMode(FLAME_PIN, INPUT_PULLUP);
  digitalWrite(RELAY_PIN, RELAY_OFF_LEVEL); pinMode(RELAY_PIN, OUTPUT);
  pinMode(LED_PIN, OUTPUT); digitalWrite(LED_PIN, LOW);
  pinMode(BUZZER_PIN, OUTPUT); digitalWrite(BUZZER_PIN, LOW);
  dht.begin();
  Wire.begin();
  lcd.init(); lcd.backlight();
  lcd.setCursor(0,0);lcd.print(F("SMART GREENHOUSE"));
  lcd.setCursor(0,1);lcd.print(F("NANO SENSORS"));
  Serial.println(F("[NANO] DHT D2 | SOIL D3 | FLAME D4 | LED D5 | BUZZER D7 | LCD A4/A5"));
  Serial.println(F("[NANO] ESP32 link D10 RX D11 TX 9600 baud | relay D6"));
}

void loop() {
  pollCommands();
  unsigned long now = millis();
  if (now-lastSense >= 40) {
    lastSense=now;
    soilRaw=digitalRead(SOIL_PIN);
    // Very short confirmation to reject noise, without delaying fire indication.
    int raw = digitalRead(FLAME_PIN);
    if (raw != flameCandidate) {flameCandidate=raw;flameCandidateSince=now;}
    if (now-flameCandidateSince >= 25UL) flameRaw=flameCandidate;
  }
  if (now-lastDht >= 2500UL) {
    lastDht=now;
    float h = dht.readHumidity(), t = dht.readTemperature();
    if (!isnan(h) && !isnan(t)) {humidity=h;temperature=t;validDht=true;}
    else validDht=false;
  }
  updateClockAndOutputs();
  updatePump();
  // Priority TX on flame/soil/buzzer changes; periodic state report every 350 ms.
  // Local buzzer is driven above, independent of ESP32, Wi-Fi and laptop.
  bool changed = flameRaw!=lastSentFlame || soilRaw!=lastSentSoil || (int)buzzerOn!=lastSentBuzzer;
  if ((changed && now-lastSend >= 80UL) || now-lastSend >= 350UL) {
    lastSend=now;sendSensors();
    lastSentFlame=flameRaw;lastSentSoil=soilRaw;lastSentBuzzer=buzzerOn;
  }
  if (now-lastLCD >= 2000UL) {lastLCD=now;updateLCD();}
  // Visible diagnostics on NANO USB Serial Monitor (115200 baud).
  // DHT11 is intentionally sampled every 2.5 s; soil/flame every 40 ms.
  if (now-lastDebug >= 2000UL) {
    lastDebug=now;
    Serial.print(F("[NANO] Temp="));
    if(validDht) Serial.print(temperature,1); else Serial.print(F("INVALID"));
    Serial.print(F("C Hum="));
    if(validDht) Serial.print(humidity,1); else Serial.print(F("INVALID"));
    Serial.print(F("% Soil=")); Serial.print(soilRaw==soilDryLevel?F("DRY"):F("WET"));
    Serial.print(F(" Flame=")); Serial.print(flameRaw==flameActiveLevel?F("YES"):F("NO"));
    Serial.print(F(" LED=")); Serial.print(ledOn?F("ON"):F("OFF"));
    Serial.print(F(" Buzzer=")); Serial.print(buzzerOn?F("ON"):F("OFF"));
    Serial.print(F(" Pump=")); Serial.println(pumpOn?F("ON"):F("OFF"));
  }
  delay(2);
}
