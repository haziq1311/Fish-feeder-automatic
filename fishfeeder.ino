#include "HX711.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <UniversalTelegramBot.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include "time.h"

// ==================== DEVICE CONFIGURATION ====================
const String FEEDER_SERIAL = "YOUR_FEEDER_ID";   // e.g. "FEEDER001"
const String POND_SERIAL   = "YOUR_POND_ID";      // e.g. "POND001"

// ==================== PIN CONFIGURATION ====================
#define DT_PIN          21    // HX711 data pin
#define SCK_PIN         22    // HX711 clock pin
const int ledPin        = 27; // Feeder relay control
const int vibrate_Pin   = 33; // Vibration sensor

// ==================== LOAD CELL SETTINGS ====================
HX711 scale;
float calibration_factor = -35.4292;  // Adjust during calibration
const int STABLE_SAMPLES = 10;        // Samples for stable reading

// ==================== WI-FI CREDENTIALS ====================
const char* ssid     = "YOUR_WIFI_SSID";
const char* password = "YOUR_WIFI_PASSWORD";

// ==================== TELEGRAM CONFIG ====================
#define BOTtoken  "YOUR_TELEGRAM_BOT_TOKEN"
#define CHAT_ID   "YOUR_TELEGRAM_CHAT_ID"
WiFiClientSecure secureClient;
UniversalTelegramBot bot(BOTtoken, secureClient);

// ==================== MQTT CONFIG ====================
const char* mqtt_server = "YOUR_MQTT_SERVER";   // e.g. "mqtt.yourserver.com"
const int   mqtt_port   = 1883;
WiFiClient wifiClient;
PubSubClient mqttClient(wifiClient);

unsigned long lastMQTTReconnectAttempt  = 0;
const unsigned long MQTT_RECONNECT_INTERVAL = 5000;
bool mqttConnected = false;

// MQTT Topic definitions
String cmdTopic    = "KMS/DEVICE/FEEDER/" + FEEDER_SERIAL + "/CMD";
String feedTopic   = "KMS/DEVICE/FEEDER/" + FEEDER_SERIAL + "/FEED";
String statusTopic = "KMS/STATUS/FEEDER";

// ==================== FEEDER CONTROL ====================
float TARGET_WEIGHT = 200.0;
bool isFeeding      = false;
float initialWeight = 0;
unsigned long feedStartTime = 0;
const unsigned long FEED_TIMEOUT = 30000; // 30-second timeout

// ==================== TIMING CONTROL ====================
unsigned long lastBotUpdate       = 0;
const int botRequestDelay         = 1000;
unsigned long lastWeightPrint     = 0;
const int weightPrintInterval     = 2000;
unsigned long lastStatusUpdate    = 0;
const int statusUpdateInterval    = 30000;
unsigned long lastScheduleCheck   = 0;
const int scheduleCheckInterval   = 60000;
unsigned long lastWeightSave      = 0;
const int weightSaveInterval      = 30000;

// ==================== CALIBRATION CONTROL ====================
int calibrationState  = 0;
String calInputString = "";

// ==================== SCHEDULE MANAGEMENT ====================
#define MAX_SCHEDULES 5
struct Schedule {
  int hour;
  int minute;
  float weight;
  bool enabled;
};

Schedule feedingSchedules[MAX_SCHEDULES];
Preferences prefs;

// ==================== NTP TIME CONFIG ====================
const char* ntpServer       = "pool.ntp.org";
const long  gmtOffset_sec   = 8 * 3600;  // UTC+8 (Malaysia)
const int   daylightOffset_sec = 0;

// ==================== FUNCTION PROTOTYPES ====================
void sendStatusUpdate(String action = "", String pond = POND_SERIAL, float target = TARGET_WEIGHT);
void reconnectMQTT();
void mqttCallback(char* topic, byte* payload, unsigned int length);
void handleNewMessages(int numNewMessages);
void startFeeding();
void checkFeedingProgress();
void stopFeeding(bool success);
float getStableWeight();
void handleSerialInput();
void loadConfigFromEEPROM();
void saveConfigToEEPROM();
void loadSchedulesFromEEPROM();
void saveSchedulesToEEPROM();
void checkScheduledFeeding();
bool addSchedule(int hour, int minute, float weight, bool enabled = true);
bool deleteSchedule(int index);
void listSchedules();
void saveCurrentWeightToEEPROM();
float loadCurrentWeightFromEEPROM();
void resetTargetWeight();
void printMQTTState();

// ==================== SETUP FUNCTION ====================
void setup() {
  Serial.begin(115200);
  Serial.println("\nStarting AutoFeeder...");
  Serial.setTimeout(50);

  pinMode(ledPin, OUTPUT);
  pinMode(vibrate_Pin, INPUT);
  digitalWrite(ledPin, LOW);

  loadConfigFromEEPROM();
  loadSchedulesFromEEPROM();

  float lastWeight = loadCurrentWeightFromEEPROM();
  Serial.print("Last known weight: ");
  Serial.print(lastWeight, 1);
  Serial.println("g");

  scale.begin(DT_PIN, SCK_PIN);

  if (lastWeight > 10.0) {
    long raw_reading = scale.read_average(10);
    long new_offset  = raw_reading - (lastWeight * calibration_factor);
    scale.set_offset(new_offset);
    Serial.println("Restored weight from EEPROM");
  } else {
    scale.tare(10);
    Serial.println("Load cell tared");
  }

  scale.set_scale(calibration_factor);
  Serial.println("Load cell initialized");

  if (TARGET_WEIGHT < 1.0) resetTargetWeight();

  WiFi.begin(ssid, password);
  Serial.print("Connecting to WiFi");
  unsigned long wifiStart = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - wifiStart < 15000) {
    delay(500);
    Serial.print(".");
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\nWiFi connected! IP: " + WiFi.localIP().toString());
    configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);
    struct tm timeinfo;
    if (getLocalTime(&timeinfo)) {
      Serial.print("Time synchronized: ");
      Serial.println(&timeinfo, "%A, %B %d %Y %H:%M:%S");
    }
  } else {
    Serial.println("\nWiFi connection failed!");
  }

  #ifdef ESP32
    secureClient.setCACert(TELEGRAM_CERTIFICATE_ROOT);
  #endif

  mqttClient.setServer(mqtt_server, mqtt_port);
  mqttClient.setCallback(mqttCallback);

  bot.sendMessage(CHAT_ID, "🔌 AutoFeeder connected and ready!", "");

  Serial.println("\nSerial commands:");
  Serial.println("t - Tare scale");
  Serial.println("c - Start calibration");
  Serial.println("x - Cancel calibration");
  Serial.println("s - Show schedules");
  Serial.println("a - Add new schedule");
  Serial.println("d# - Delete schedule by index");
  Serial.println("w - Save current weight to EEPROM");
  Serial.println("r - Reset target weight to 200g");
}

// ==================== MAIN LOOP ====================
void loop() {
  unsigned long currentMillis = millis();

  handleSerialInput();

  if (currentMillis - lastBotUpdate > botRequestDelay) {
    int numNewMessages = bot.getUpdates(bot.last_message_received + 1);
    if (numNewMessages) handleNewMessages(numNewMessages);
    lastBotUpdate = currentMillis;
  }

  if (!mqttClient.connected()) {
    if (currentMillis - lastMQTTReconnectAttempt > MQTT_RECONNECT_INTERVAL) {
      lastMQTTReconnectAttempt = currentMillis;
      reconnectMQTT();
    }
  } else {
    if (!mqttConnected) {
      mqttConnected = true;
      Serial.println("MQTT connected successfully!");
    }
    mqttClient.loop();
  }

  if (currentMillis - lastWeightPrint > weightPrintInterval) {
    float weight = getStableWeight();
    Serial.print("Current weight: ");
    Serial.print(weight, 1);
    Serial.println("g");
    lastWeightPrint = currentMillis;
  }

  if (currentMillis - lastStatusUpdate > statusUpdateInterval) {
    sendStatusUpdate();
    lastStatusUpdate = currentMillis;
  }

  if (currentMillis - lastScheduleCheck > scheduleCheckInterval) {
    checkScheduledFeeding();
    lastScheduleCheck = currentMillis;
  }

  if (currentMillis - lastWeightSave > weightSaveInterval) {
    saveCurrentWeightToEEPROM();
    lastWeightSave = currentMillis;
  }

  if (isFeeding) checkFeedingProgress();
}

// ==================== TARGET WEIGHT RESET ====================
void resetTargetWeight() {
  TARGET_WEIGHT = 200.0;
  saveConfigToEEPROM();
  Serial.println("Target weight reset to 200g");
}

// ==================== WEIGHT PERSISTENCE ====================
void saveCurrentWeightToEEPROM() {
  float currentWeight = getStableWeight();
  prefs.begin("feeder", false);
  prefs.putFloat("last_weight", currentWeight);
  prefs.putLong("last_weight_time", millis() / 1000);
  prefs.end();
  Serial.print("Weight saved: ");
  Serial.print(currentWeight, 1);
  Serial.println("g");
}

float loadCurrentWeightFromEEPROM() {
  prefs.begin("feeder", true);
  float weight = prefs.getFloat("last_weight", 0.0);
  unsigned long savedTime = prefs.getLong("last_weight_time", 0);
  prefs.end();
  if (savedTime > 0) {
    unsigned long hoursSinceSave = ((millis() / 1000) - savedTime) / 3600;
    Serial.print("Weight saved ");
    Serial.print(hoursSinceSave);
    Serial.println(" hours ago");
  }
  return weight;
}

// ==================== EEPROM CONFIG ====================
void loadConfigFromEEPROM() {
  prefs.begin("feeder", true);
  calibration_factor = prefs.getFloat("cal_factor", -35.4292);
  TARGET_WEIGHT      = prefs.getFloat("target_weight", 200.0);
  prefs.end();
  Serial.println("Config loaded from EEPROM");
}

void saveConfigToEEPROM() {
  prefs.begin("feeder", false);
  prefs.putFloat("cal_factor", calibration_factor);
  prefs.putFloat("target_weight", TARGET_WEIGHT);
  prefs.end();
  Serial.println("Config saved to EEPROM");
}

// ==================== SCHEDULE MANAGEMENT ====================
void loadSchedulesFromEEPROM() {
  prefs.begin("schedules", true);
  for (int i = 0; i < MAX_SCHEDULES; i++) {
    String key = "s" + String(i);
    String scheduleStr = prefs.getString(key.c_str(), "");
    if (scheduleStr != "") {
      int c1 = scheduleStr.indexOf(':');
      int c2 = scheduleStr.indexOf(':', c1 + 1);
      int c3 = scheduleStr.indexOf(':', c2 + 1);
      if (c1 != -1 && c2 != -1 && c3 != -1) {
        feedingSchedules[i].hour    = scheduleStr.substring(0, c1).toInt();
        feedingSchedules[i].minute  = scheduleStr.substring(c1 + 1, c2).toInt();
        feedingSchedules[i].weight  = scheduleStr.substring(c2 + 1, c3).toFloat();
        feedingSchedules[i].enabled = scheduleStr.substring(c3 + 1).toInt() == 1;
      }
    } else {
      feedingSchedules[i] = {-1, -1, 0.0, false};
    }
  }
  prefs.end();
  Serial.println("Schedules loaded from EEPROM");
}

void saveSchedulesToEEPROM() {
  prefs.begin("schedules", false);
  for (int i = 0; i < MAX_SCHEDULES; i++) {
    String key = "s" + String(i);
    if (feedingSchedules[i].hour >= 0) {
      String s = String(feedingSchedules[i].hour) + ":" +
                 String(feedingSchedules[i].minute) + ":" +
                 String(feedingSchedules[i].weight) + ":" +
                 (feedingSchedules[i].enabled ? "1" : "0");
      prefs.putString(key.c_str(), s);
    } else {
      prefs.remove(key.c_str());
    }
  }
  prefs.end();
  Serial.println("Schedules saved to EEPROM");
}

bool addSchedule(int hour, int minute, float weight, bool enabled) {
  for (int i = 0; i < MAX_SCHEDULES; i++) {
    if (feedingSchedules[i].hour < 0) {
      feedingSchedules[i] = {hour, minute, weight, enabled};
      saveSchedulesToEEPROM();
      return true;
    }
  }
  return false;
}

bool deleteSchedule(int index) {
  if (index >= 0 && index < MAX_SCHEDULES) {
    feedingSchedules[index] = {-1, -1, 0.0, false};
    saveSchedulesToEEPROM();
    return true;
  }
  return false;
}

void listSchedules() {
  Serial.println("\nFeeding Schedules:");
  Serial.println("ID | Time  | Weight | Status");
  Serial.println("------------------------------");
  for (int i = 0; i < MAX_SCHEDULES; i++) {
    if (feedingSchedules[i].hour >= 0) {
      Serial.printf("%d  | %02d:%02d | %5dg | %s\n",
                    i,
                    feedingSchedules[i].hour,
                    feedingSchedules[i].minute,
                    (int)feedingSchedules[i].weight,
                    feedingSchedules[i].enabled ? "Enabled" : "Disabled");
    }
  }
}

void checkScheduledFeeding() {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo)) return;

  int currentHour   = timeinfo.tm_hour;
  int currentMinute = timeinfo.tm_min;

  for (int i = 0; i < MAX_SCHEDULES; i++) {
    if (feedingSchedules[i].enabled &&
        feedingSchedules[i].hour   == currentHour &&
        feedingSchedules[i].minute == currentMinute) {

      static int lastTriggeredHour   = -1;
      static int lastTriggeredMinute = -1;

      if (lastTriggeredHour != currentHour || lastTriggeredMinute != currentMinute) {
        lastTriggeredHour   = currentHour;
        lastTriggeredMinute = currentMinute;

        TARGET_WEIGHT = feedingSchedules[i].weight;
        startFeeding();
        sendStatusUpdate("scheduled_feeding", POND_SERIAL, TARGET_WEIGHT);

        String message = "⏰ Scheduled feeding started!\n";
        message += "Time: " + String(currentHour) + ":" +
                   (currentMinute < 10 ? "0" : "") + String(currentMinute) + "\n";
        message += "Target: " + String(TARGET_WEIGHT) + "g";
        bot.sendMessage(CHAT_ID, message, "");
      }
    }
  }
}

// ==================== SERIAL COMMAND HANDLER ====================
void handleSerialInput() {
  if (calibrationState == 0) {
    if (Serial.available()) {
      String input = Serial.readStringUntil('\n');
      input.trim();
      if (input == "t") {
        scale.tare(10);
        Serial.println("Tare done.");
        saveCurrentWeightToEEPROM();
      } else if (input == "c") {
        Serial.println("CALIBRATION: Remove all weight and send 't' to tare");
        calibrationState = 1;
      } else if (input == "s") {
        listSchedules();
      } else if (input == "a") {
        Serial.println("Enter schedule (format: hour minute weight)");
        calibrationState = 3;
      } else if (input.startsWith("d")) {
        int index = input.substring(1).toInt();
        deleteSchedule(index) ? Serial.println("Schedule deleted") : Serial.println("Invalid ID");
      } else if (input == "w") {
        saveCurrentWeightToEEPROM();
      } else if (input == "r") {
        resetTargetWeight();
      }
    }
  } else if (calibrationState == 1) {
    if (Serial.available()) {
      String input = Serial.readStringUntil('\n');
      input.trim();
      if (input == "t") {
        scale.tare(10);
        Serial.println("Tare done. Place KNOWN weight and enter grams.");
        calibrationState = 2;
      } else if (input == "x") {
        Serial.println("Calibration cancelled.");
        calibrationState = 0;
      }
    }
  } else if (calibrationState == 2) {
    if (Serial.available()) {
      String input = Serial.readStringUntil('\n');
      input.trim();
      float knownWeight = input.toFloat();
      if (knownWeight > 0) {
        scale.set_scale(1);
        long raw_value = scale.read_average(10);
        long offset    = scale.get_offset();
        calibration_factor = (raw_value - offset) / knownWeight;
        scale.set_scale(calibration_factor);
        prefs.begin("feeder", false);
        prefs.putFloat("cal_factor", calibration_factor);
        prefs.end();
        Serial.print("Calibration complete! Factor: ");
        Serial.println(calibration_factor, 6);
        saveCurrentWeightToEEPROM();
      } else {
        Serial.println("Invalid weight. Calibration cancelled.");
      }
      calibrationState = 0;
    }
  } else if (calibrationState == 3) {
    if (Serial.available()) {
      String input = Serial.readStringUntil('\n');
      input.trim();
      int s1 = input.indexOf(' ');
      int s2 = input.lastIndexOf(' ');
      if (s1 != -1 && s2 != -1 && s1 != s2) {
        int hour     = input.substring(0, s1).toInt();
        int minute   = input.substring(s1 + 1, s2).toInt();
        float weight = input.substring(s2 + 1).toFloat();
        if (hour >= 0 && hour <= 23 && minute >= 0 && minute <= 59 && weight > 0) {
          addSchedule(hour, minute, weight)
            ? Serial.printf("Schedule added: %02d:%02d - %dg\n", hour, minute, (int)weight)
            : Serial.println("Schedule list full!");
        } else {
          Serial.println("Invalid input!");
        }
      }
      calibrationState = 0;
    }
  }
}

// ==================== STATUS UPDATE ====================
void sendStatusUpdate(String action, String pond, float target) {
  if (!mqttClient.connected()) return;

  DynamicJsonDocument doc(256);
  doc["device"]         = FEEDER_SERIAL;
  doc["pond"]           = pond;
  doc["current_weight"] = getStableWeight();
  doc["target_weight"]  = target;
  doc["status"]         = isFeeding ? "feeding" : "idle";
  if (action != "") doc["action"] = action;

  String output;
  serializeJson(doc, output);
  mqttClient.publish(statusTopic.c_str(), output.c_str());
}

// ==================== MQTT FUNCTIONS ====================
void reconnectMQTT() {
  if (mqttClient.connected()) { mqttConnected = true; return; }

  String clientId = "Feeder_" + FEEDER_SERIAL + "_" + String(random(0xffff), HEX);
  if (mqttClient.connect(clientId.c_str())) {
    Serial.println("MQTT connected!");
    mqttConnected = true;
    mqttClient.subscribe(cmdTopic.c_str());
    mqttClient.subscribe(feedTopic.c_str());
    sendStatusUpdate();
  } else {
    mqttConnected = false;
    Serial.print("MQTT failed, rc=");
    Serial.println(mqttClient.state());
  }
}

void mqttCallback(char* topic, byte* payload, unsigned int length) {
  String topicStr = String(topic);
  String message;
  for (unsigned int i = 0; i < length; i++) message += (char)payload[i];

  Serial.println("MQTT [" + topicStr + "]: " + message);

  if (topicStr == cmdTopic) {
    if (message == "1") {
      if (TARGET_WEIGHT < 1.0) resetTargetWeight();
      startFeeding();
      sendStatusUpdate("feeding_started");
    } else if (message == "0") {
      stopFeeding(false);
      sendStatusUpdate("feeding_stopped");
    }
  } else if (topicStr == feedTopic) {
    DynamicJsonDocument doc(256);
    if (deserializeJson(doc, message)) return;
    float weight = doc["palletWeight"] | TARGET_WEIGHT;
    String pond  = doc["pondSerialNumber"] | POND_SERIAL;
    if (weight > 0) {
      TARGET_WEIGHT = weight;
      saveConfigToEEPROM();
      startFeeding();
      sendStatusUpdate("feeding_started", pond, weight);
    }
  }
}

void printMQTTState() {
  Serial.print("MQTT state: ");
  switch (mqttClient.state()) {
    case MQTT_CONNECTION_TIMEOUT:    Serial.println("Timeout"); break;
    case MQTT_CONNECTION_LOST:       Serial.println("Lost"); break;
    case MQTT_CONNECT_FAILED:        Serial.println("Failed"); break;
    case MQTT_DISCONNECTED:          Serial.println("Disconnected"); break;
    case MQTT_CONNECTED:             Serial.println("Connected"); break;
    case MQTT_CONNECT_BAD_PROTOCOL:  Serial.println("Bad protocol"); break;
    case MQTT_CONNECT_BAD_CLIENT_ID: Serial.println("Bad client ID"); break;
    case MQTT_CONNECT_UNAVAILABLE:   Serial.println("Unavailable"); break;
    case MQTT_CONNECT_BAD_CREDENTIALS: Serial.println("Bad credentials"); break;
    case MQTT_CONNECT_UNAUTHORIZED:  Serial.println("Unauthorized"); break;
    default: Serial.println("Unknown"); break;
  }
}

// ==================== TELEGRAM HANDLER ====================
void handleNewMessages(int numNewMessages) {
  for (int i = 0; i < numNewMessages; i++) {
    String chat_id = bot.messages[i].chat_id;
    String text    = bot.messages[i].text;

    if (chat_id != CHAT_ID) {
      bot.sendMessage(chat_id, "⛔ Unauthorized access!", "");
      continue;
    }

    if (text == "/start") {
      String welcome = "🐟 AutoFeeder Control Panel\n\n";
      welcome += "/feed - Start feeding\n";
      welcome += "/stop - Emergency stop\n";
      welcome += "/status - Current status\n";
      welcome += "/set_target [weight] - Set target weight\n";
      welcome += "/schedules - List schedules\n";
      welcome += "/add_schedule [hh:mm weight] - Add schedule\n";
      welcome += "/delete_schedule [id] - Delete schedule\n";
      welcome += "/save_weight - Save current weight\n";
      welcome += "/reset_target - Reset to 200g";
      bot.sendMessage(chat_id, welcome, "");
    } else if (text == "/feed") {
      startFeeding();
      bot.sendMessage(chat_id, "🔄 Feeder activated!", "");
    } else if (text == "/stop") {
      stopFeeding(false);
      bot.sendMessage(chat_id, "⏹ Feeder stopped!", "");
    } else if (text == "/status") {
      String status  = "⚡ System Status\n";
      status += "Weight: " + String(getStableWeight(), 1) + "g\n";
      status += "Target: " + String(TARGET_WEIGHT, 1) + "g\n";
      status += "Feeder: " + String(isFeeding ? "ACTIVE" : "INACTIVE") + "\n";
      status += "MQTT: "   + String(mqttConnected ? "CONNECTED" : "DISCONNECTED");
      bot.sendMessage(chat_id, status, "");
    } else if (text.startsWith("/set_target")) {
      String weightStr = text.substring(11);
      weightStr.trim();
      if (weightStr.toFloat() > 0) {
        TARGET_WEIGHT = weightStr.toFloat();
        saveConfigToEEPROM();
        bot.sendMessage(chat_id, "🎯 Target set to " + weightStr + "g", "");
      } else {
        bot.sendMessage(chat_id, "❌ Invalid weight value", "");
      }
    } else if (text == "/schedules") {
      String list = "⏰ Feeding Schedules:\n\n";
      for (int j = 0; j < MAX_SCHEDULES; j++) {
        if (feedingSchedules[j].hour >= 0) {
          list += "ID: " + String(j) + " | ";
          list += String(feedingSchedules[j].hour) + ":" +
                  (feedingSchedules[j].minute < 10 ? "0" : "") +
                  String(feedingSchedules[j].minute) + " | ";
          list += String(feedingSchedules[j].weight) + "g | ";
          list += String(feedingSchedules[j].enabled ? "ON" : "OFF") + "\n";
        }
      }
      bot.sendMessage(chat_id, list, "");
    } else if (text.startsWith("/add_schedule")) {
      String s  = text.substring(13); s.trim();
      int cp    = s.indexOf(':');
      int sp    = s.indexOf(' ');
      if (cp != -1 && sp != -1) {
        int hour     = s.substring(0, cp).toInt();
        int minute   = s.substring(cp + 1, sp).toInt();
        float weight = s.substring(sp + 1).toFloat();
        if (hour >= 0 && hour <= 23 && minute >= 0 && minute <= 59 && weight > 0) {
          addSchedule(hour, minute, weight)
            ? bot.sendMessage(chat_id, "✅ Schedule added!", "")
            : bot.sendMessage(chat_id, "❌ Schedule list full!", "");
        } else {
          bot.sendMessage(chat_id, "❌ Use: /add_schedule hh:mm weight", "");
        }
      }
    } else if (text.startsWith("/delete_schedule")) {
      int id = text.substring(16).toInt();
      deleteSchedule(id)
        ? bot.sendMessage(chat_id, "✅ Schedule deleted", "")
        : bot.sendMessage(chat_id, "❌ Invalid ID", "");
    } else if (text == "/save_weight") {
      saveCurrentWeightToEEPROM();
      bot.sendMessage(chat_id, "✅ Weight saved to memory", "");
    } else if (text == "/reset_target") {
      resetTargetWeight();
      bot.sendMessage(chat_id, "✅ Target reset to 200g", "");
    } else if (text.toFloat() > 0) {
      TARGET_WEIGHT = text.toFloat();
      saveConfigToEEPROM();
      bot.sendMessage(chat_id, "🎯 Target set to " + text + "g", "");
    } else {
      bot.sendMessage(chat_id, "❌ Unknown command. Use /start for help", "");
    }
  }
}

// ==================== FEEDER CONTROL ====================
void startFeeding() {
  if (isFeeding) { Serial.println("Already feeding!"); return; }
  initialWeight = getStableWeight();
  isFeeding     = true;
  feedStartTime = millis();
  digitalWrite(ledPin, HIGH);
  delay(1000);
  digitalWrite(ledPin, LOW);
  Serial.print("Feeding started. Initial weight: ");
  Serial.print(initialWeight, 1);
  Serial.println("g");
}

void checkFeedingProgress() {
  float dispensed = initialWeight - getStableWeight();
  if (dispensed >= TARGET_WEIGHT) { stopFeeding(true); return; }
  if (millis() - feedStartTime > FEED_TIMEOUT) {
    stopFeeding(false);
    bot.sendMessage(CHAT_ID, "⚠️ Feeder timeout! Check system", "");
  }
}

void stopFeeding(bool success) {
  digitalWrite(ledPin, HIGH);
  delay(1000);
  digitalWrite(ledPin, LOW);
  isFeeding = false;

  float actualDispensed = initialWeight - getStableWeight();
  String status = success ? "✅ COMPLETED: " : "⏹ STOPPED: ";
  status += String(actualDispensed, 1) + "g dispensed";

  Serial.println(status);
  bot.sendMessage(CHAT_ID, status, "");
  saveCurrentWeightToEEPROM();

  if (mqttClient.connected()) {
    DynamicJsonDocument doc(256);
    doc["device"]    = FEEDER_SERIAL;
    doc["pond"]      = POND_SERIAL;
    doc["status"]    = success ? "completed" : "stopped";
    doc["dispensed"] = actualDispensed;
    String output;
    serializeJson(doc, output);
    mqttClient.publish(statusTopic.c_str(), output.c_str());
  }
}

// ==================== WEIGHT SENSOR ====================
float getStableWeight() {
  if (!scale.wait_ready_timeout(300)) {
    Serial.println("HX711 not responding!");
    return 0.0;
  }
  return scale.get_units(STABLE_SAMPLES);
}
