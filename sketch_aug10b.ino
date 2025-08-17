#include "esp_camera.h"
#include "Arduino.h"
#include "soc/soc.h"           // Disable brownout problems
#include "soc/rtc_cntl_reg.h"  // Disable brownout problems
#include "driver/rtc_io.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <ESP_Mail_Client.h>
#include <time.h>
#include <sys/time.h>
#include <EEPROM.h>

// WiFi credentials
#define WIFI_SSID "Tenda_5BA5A0"
#define WIFI_PASSWORD "asap1215"

// Email configuration
#define SMTP_HOST "smtp.gmail.com"
#define SMTP_PORT 465
#define AUTHOR_EMAIL "meteonadoma@gmail.com"
#define AUTHOR_PASSWORD "yrva xjnw oiyu rzlt"
#define RECIPIENT_EMAIL "ecid046@gmail.com"

// Relay pin for USB LTE/WIFI modem
#define RELAY_PIN 12

// PIR sensor pin
#define PIR_PIN 13

// EEPROM addresses
#define EEPROM_SIZE 20
#define ADDR_SCHEDULED_PHOTOS 0  // 4 bytes (uint32_t)
#define ADDR_ALARM_PHOTOS 4      // 4 bytes (uint32_t)
#define ADDR_ALARM_COUNT 8       // 1 byte (uint8_t)
#define ADDR_LAST_ALARM_TIME 12  // 8 bytes (time_t)

// PIR timing constants
const uint16_t alarm_delays[] = {60, 300, 1500}; // seconds: 1st=60s, 2nd=300s, 3rd+=1500s
const uint8_t PIR_ACTIVE_START_HOUR = 5;  // PIR active from 5:00
const uint8_t PIR_ACTIVE_END_HOUR = 21;   // PIR active until 21:00

// Camera delays and settings
const uint16_t modem_startup_delay = 20000; // 20 seconds for modem to start

// Wake up reasons
enum WakeupReason {
  WAKEUP_SCHEDULED,
  WAKEUP_PIR_ALARM
};

// Global variables
uint32_t scheduledPhotos = 0;
uint32_t alarmPhotos = 0;
uint8_t alarmCount = 0;
time_t lastAlarmTime = 0;
WakeupReason currentWakeupReason;

// Pin definition for CAMERA_MODEL_AI_THINKER
#define PWDN_GPIO_NUM     32
#define RESET_GPIO_NUM    -1
#define XCLK_GPIO_NUM      0
#define SIOD_GPIO_NUM     26
#define SIOC_GPIO_NUM     27
#define Y9_GPIO_NUM       35
#define Y8_GPIO_NUM       34
#define Y7_GPIO_NUM       39
#define Y6_GPIO_NUM       36
#define Y5_GPIO_NUM       21
#define Y4_GPIO_NUM       19
#define Y3_GPIO_NUM       18
#define Y2_GPIO_NUM        5
#define VSYNC_GPIO_NUM    25
#define HREF_GPIO_NUM     23
#define PCLK_GPIO_NUM     22

// Email objects
SMTPSession smtp;
SMTP_Message message;

// Load data from EEPROM
void loadEEPROMData() {
  EEPROM.begin(EEPROM_SIZE);
  
  EEPROM.get(ADDR_SCHEDULED_PHOTOS, scheduledPhotos);
  EEPROM.get(ADDR_ALARM_PHOTOS, alarmPhotos);
  EEPROM.get(ADDR_ALARM_COUNT, alarmCount);
  EEPROM.get(ADDR_LAST_ALARM_TIME, lastAlarmTime);
  
  // Validate data (check for uninitialized EEPROM)
  if (scheduledPhotos == 0xFFFFFFFF) scheduledPhotos = 0;
  if (alarmPhotos == 0xFFFFFFFF) alarmPhotos = 0;
  if (alarmCount == 0xFF) alarmCount = 0;
  if (lastAlarmTime == 0xFFFFFFFFFFFFFFFF) lastAlarmTime = 0;
  
  Serial.printf("Loaded from EEPROM - Scheduled: %d, Alarms: %d, Count: %d\n", 
                scheduledPhotos, alarmPhotos, alarmCount);
}

// Save data to EEPROM
void saveEEPROMData() {
  EEPROM.put(ADDR_SCHEDULED_PHOTOS, scheduledPhotos);
  EEPROM.put(ADDR_ALARM_PHOTOS, alarmPhotos);
  EEPROM.put(ADDR_ALARM_COUNT, alarmCount);
  EEPROM.put(ADDR_LAST_ALARM_TIME, lastAlarmTime);
  EEPROM.commit();
  
  Serial.printf("Saved to EEPROM - Scheduled: %d, Alarms: %d, Count: %d\n", 
                scheduledPhotos, alarmPhotos, alarmCount);
}

// Determine wakeup reason
WakeupReason getWakeupReason() {
  esp_sleep_wakeup_cause_t wakeup_reason = esp_sleep_get_wakeup_cause();
  
  switch(wakeup_reason) {
    case ESP_SLEEP_WAKEUP_EXT0:
      Serial.println("Wakeup caused by PIR sensor");
      return WAKEUP_PIR_ALARM;
    case ESP_SLEEP_WAKEUP_TIMER:
      Serial.println("Wakeup caused by timer (scheduled)");
      return WAKEUP_SCHEDULED;
    default:
      Serial.println("Wakeup caused by reset/power on");
      return WAKEUP_SCHEDULED; // Default to scheduled
  }
}

// Check if PIR should be active based on current time
bool isPIRActiveTime() {
  time_t now;
  struct tm timeinfo;
  time(&now);
  localtime_r(&now, &timeinfo);
  
  int hour = timeinfo.tm_hour;
  bool active = (hour >= PIR_ACTIVE_START_HOUR && hour < PIR_ACTIVE_END_HOUR);
  
  Serial.printf("Current hour: %d, PIR active: %s\n", hour, active ? "YES" : "NO");
  return active;
}

// Check if we should process PIR alarm based on timing rules
bool shouldProcessPIRAlarm() {
  if (!isPIRActiveTime()) {
    Serial.println("PIR not active during this time");
    return false;
  }
  
  time_t now;
  time(&now);
  
  if (lastAlarmTime == 0) {
    Serial.println("First PIR alarm - processing");
    return true;
  }
  
  uint32_t timeSinceLastAlarm = now - lastAlarmTime;
  uint16_t requiredDelay;
  
  if (alarmCount == 0) {
    requiredDelay = alarm_delays[0]; // 60 seconds
  } else if (alarmCount == 1) {
    requiredDelay = alarm_delays[1]; // 300 seconds
  } else {
    requiredDelay = alarm_delays[2]; // 1500 seconds
  }
  
  Serial.printf("Time since last alarm: %u seconds, required delay: %d seconds\n", 
                (uint32_t)timeSinceLastAlarm, requiredDelay);
  
  if (timeSinceLastAlarm >= requiredDelay) {
    Serial.println("Alarm delay period passed - processing PIR alarm");
    return true;
  } else {
    Serial.printf("Still in delay period - %u seconds remaining\n", 
                  (uint32_t)(requiredDelay - timeSinceLastAlarm));
    return false;
  }
}
void blink_red(uint8_t del = 200) {
  digitalWrite(33, LOW);
  delay(del);
  digitalWrite(33, HIGH);
  delay(del);
}

// Reboot with error indication
void rebootEspWithReason(String reason, byte err = 4) {
  Serial.println(reason);
  delay(1000);
  for (byte a = 0; a < err; a++) {
    blink_red(500);
  }
  Serial.println("Going to light sleep...");
  delay(200);
  esp_sleep_enable_timer_wakeup(10000000); // sleep 10 seconds - cool down
  esp_light_sleep_start();
  Serial.println("Light sleep wakeup...");
  delay(200);
  ESP.restart();
}

// Set camera settings
void set_camera_options() {
  sensor_t * s = esp_camera_sensor_get();
  s->set_brightness(s, 0);     // -2 to 2
  s->set_contrast(s, 0);       // -2 to 2
  s->set_saturation(s, 0);     // -2 to 2
  s->set_special_effect(s, 0); // 0 to 6
  s->set_whitebal(s, 1);       // 0 = disable , 1 = enable
  s->set_awb_gain(s, 1);       // 0 = disable , 1 = enable
  s->set_wb_mode(s, 0);        // 0 to 4
  s->set_exposure_ctrl(s, 1);  // 0 = disable , 1 = enable
  s->set_aec2(s, 1);           // Auto EXP DSP 0 = disable , 1 = enable
  s->set_ae_level(s, 0);       // -2 to 2
  s->set_aec_value(s, 300);    // 0 to 1200
  s->set_gain_ctrl(s, 0);      // 0 = disable , 1 = enable
  s->set_agc_gain(s, 0);       // 0 to 30
  s->set_gainceiling(s, (gainceiling_t)0);  // 0 to 6
  s->set_bpc(s, 0);            // 0 = disable , 1 = enable
  s->set_wpc(s, 1);            // 0 = disable , 1 = enable
  s->set_raw_gma(s, 1);        // 0 = disable , 1 = enable
  s->set_lenc(s, 0);           // 0 = disable , 1 = enable
  s->set_hmirror(s, 0);        // 0 = disable , 1 = enable
  s->set_vflip(s, 1);          // 0 = disable , 1 = enable
  s->set_dcw(s, 0);            // 0 = disable , 1 = enable
  s->set_colorbar(s, 0);       // 0 = disable , 1 = enable
}

// Initialize camera
bool initCamera() {
  camera_config_t config;
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;
  config.pin_d0 = Y2_GPIO_NUM;
  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;
  config.pin_xclk = XCLK_GPIO_NUM;
  config.pin_pclk = PCLK_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM;
  config.pin_href = HREF_GPIO_NUM;
  config.pin_sscb_sda = SIOD_GPIO_NUM;
  config.pin_sscb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;
  config.xclk_freq_hz = 20000000;
  config.pixel_format = PIXFORMAT_JPEG;

  if (psramFound()) {
    config.frame_size = FRAMESIZE_UXGA;
    config.jpeg_quality = 5;
    config.fb_count = 1;
  } else {
    config.frame_size = FRAMESIZE_SVGA;
    config.jpeg_quality = 10;
    config.fb_count = 1;
  }

  esp_err_t err = esp_camera_init(&config);
  if (err != ESP_OK) {
    Serial.printf("Camera init failed with error 0x%x", err);
    return false;
  }

  set_camera_options();
  return true;
}

// Power on modem and take photos while waiting
camera_fb_t* powerOnModemAndTakePhotos() {
  Serial.println("Powering on modem...");
  digitalWrite(RELAY_PIN, HIGH); // Turn on relay (NO - normally open)
  
  Serial.println("Taking 4 photos while waiting for modem to start...");
  
  camera_fb_t *fb = nullptr;
  unsigned long startTime = millis();
  
  for (int i = 1; i <= 4; i++) {
    Serial.printf("Taking photo %d/4...\n", i);
    
    // 2 second delay before each photo
    delay(2000);
    
    // Red LED on
    digitalWrite(33, LOW);
    
    // Take photo
    camera_fb_t *current_fb = esp_camera_fb_get();
    
    // Red LED off
    digitalWrite(33, HIGH);
    
    if (!current_fb) {
      Serial.printf("Photo %d capture failed\n", i);
      if (fb) {
        esp_camera_fb_return(fb); // Clean up previous photo if exists
      }
      return nullptr;
    }
    
    Serial.printf("Photo %d taken: %d bytes\n", i, current_fb->len);
    
    // If this is not the last photo, discard it
    if (i < 4) {
      esp_camera_fb_return(current_fb);
      Serial.printf("Photo %d discarded\n", i);
    } else {
      // This is the 4th photo - keep it
      fb = current_fb;
      Serial.println("Photo 4 kept for sending");
    }
  }
  
  // Check how much time has passed and wait for remaining modem startup time if needed
  unsigned long elapsedTime = millis() - startTime;
  Serial.printf("Photos completed in %lu ms\n", elapsedTime);
  
  if (elapsedTime < modem_startup_delay) {
    unsigned long remainingTime = modem_startup_delay - elapsedTime;
    Serial.printf("Waiting additional %lu ms for modem to fully start...\n", remainingTime);
    delay(remainingTime);
  }
  
  Serial.printf("Total modem startup time: %d seconds completed\n", modem_startup_delay / 1000);
  return fb;
}

// Turn off relay (modem power)
void powerOffModem() {
  Serial.println("Powering off modem...");
  digitalWrite(RELAY_PIN, LOW); // Turn off relay
}

// Connect to WiFi
bool connectWiFi() {
  int attempts = 0;
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  
  Serial.print("Connecting to WiFi");
  while (WiFi.status() != WL_CONNECTED && attempts < 30) {
    delay(1000);
    Serial.print(".");
    attempts++;
  }
  
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println();
    Serial.println("WiFi connected!");
    Serial.print("IP address: ");
    Serial.println(WiFi.localIP());
    return true;
  } else {
    Serial.println();
    Serial.println("WiFi connection failed!");
    return false;
  }

}

// Get time from NTP server
void syncTime() {
  Serial.println("Synchronizing time...");
  configTime(1 * 3600, 3600, "pool.ntp.org", "time.nist.gov"); // CET timezone
  
  time_t now = time(nullptr);
  int attempts = 0;
  while (now < 8 * 3600 * 2 && attempts < 15) {
    delay(500);
    Serial.print(".");
    now = time(nullptr);
    attempts++;
  }
  
  Serial.println();
  if (now > 8 * 3600 * 2) {
    Serial.println("Time synchronized!");
    struct tm timeinfo;
    gmtime_r(&now, &timeinfo);
    Serial.printf("Current time: %s", asctime(&timeinfo));
  } else {
    Serial.println("Failed to synchronize time!");
  }
}

// Take multiple photos and return the last one
camera_fb_t* takePhotos() {
  Serial.println("Taking 4 photos with 2 second intervals...");
  
  camera_fb_t *fb = nullptr;
  
  for (int i = 1; i <= 4; i++) {
    Serial.printf("Taking photo %d/4...\n", i);
    
    // 2 second delay before each photo (including first one)
    delay(2000);
    
    // Red LED on
    digitalWrite(33, LOW);
    
    // Take photo
    camera_fb_t *current_fb = esp_camera_fb_get();
    
    // Red LED off
    digitalWrite(33, HIGH);
    
    if (!current_fb) {
      Serial.printf("Photo %d capture failed\n", i);
      if (fb) {
        esp_camera_fb_return(fb); // Clean up previous photo if exists
      }
      return nullptr;
    }
    
    Serial.printf("Photo %d taken: %d bytes\n", i, current_fb->len);
    
    // If this is not the last photo, discard it
    if (i < 4) {
      esp_camera_fb_return(current_fb);
      Serial.printf("Photo %d discarded\n", i);
    } else {
      // This is the 4th photo - keep it
      fb = current_fb;
      Serial.println("Photo 4 kept for sending");
    }
  }
  
  return fb;
}

// Send email with photo attachment
bool sendEmailWithPhoto(camera_fb_t *fb) {
  Serial.println("Preparing email...");
  
  smtp.debug(1);
  smtp.callback(smtpCallback);
  
  Session_Config config;
  config.server.host_name = SMTP_HOST;
  config.server.port = SMTP_PORT;
  config.login.email = AUTHOR_EMAIL;
  config.login.password = AUTHOR_PASSWORD;
  config.login.user_domain = "";
  
  // Get current time for filename
  time_t now;
  struct tm timeinfo;
  time(&now);
  localtime_r(&now, &timeinfo);
  
  char filename[50];
  char subject[100];
  
  if (currentWakeupReason == WAKEUP_PIR_ALARM) {
    strftime(filename, sizeof(filename), "alarm_%Y%m%d_%H%M%S.jpg", &timeinfo);
    snprintf(subject, sizeof(subject), "POPLACH PhotoTrap #%d - %02d.%02d.%04d %02d:%02d", 
             alarmPhotos + 1, timeinfo.tm_mday, timeinfo.tm_mon + 1, 
             timeinfo.tm_year + 1900, timeinfo.tm_hour, timeinfo.tm_min);
  } else {
    strftime(filename, sizeof(filename), "scheduled_%Y%m%d_%H%M%S.jpg", &timeinfo);
    snprintf(subject, sizeof(subject), "Plánované PhotoTrap #%d - %02d.%02d.%04d %02d:%02d", 
             scheduledPhotos + 1, timeinfo.tm_mday, timeinfo.tm_mon + 1, 
             timeinfo.tm_year + 1900, timeinfo.tm_hour, timeinfo.tm_min);
  }
  
  message.sender.name = "ESP32 PhotoTrap";
  message.sender.email = AUTHOR_EMAIL;
  message.subject = subject;
  message.addRecipient("Recipient", RECIPIENT_EMAIL);
  
  char textMsg[200];
  if (currentWakeupReason == WAKEUP_PIR_ALARM) {
    snprintf(textMsg, sizeof(textMsg), 
             "POPLACH! Detekován pohyb dne %02d.%02d.%04d v %02d:%02d:%02d\nCelkem poplachů: %d\nCelkem plánovaných: %d", 
             timeinfo.tm_mday, timeinfo.tm_mon + 1, timeinfo.tm_year + 1900,
             timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec,
             alarmPhotos + 1, scheduledPhotos);
  } else {
    snprintf(textMsg, sizeof(textMsg), 
             "Plánovaná fotka pořízena dne %02d.%02d.%04d v %02d:%02d:%02d\nCelkem plánovaných: %d\nCelkem poplachů: %d", 
             timeinfo.tm_mday, timeinfo.tm_mon + 1, timeinfo.tm_year + 1900,
             timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec,
             scheduledPhotos + 1, alarmPhotos);
  }
  
  message.text.content = textMsg;
  message.text.charSet = "utf-8";
  message.text.transfer_encoding = Content_Transfer_Encoding::enc_7bit;
  
  // Add photo as attachment
  SMTP_Attachment att;
  att.descr.filename = filename;
  att.descr.mime = "image/jpeg";
  att.descr.transfer_encoding = Content_Transfer_Encoding::enc_base64;
  att.blob.data = fb->buf;
  att.blob.size = fb->len;
  
  Serial.printf("Adding attachment: %s, size: %d bytes\n", filename, fb->len);
  message.addAttachment(att);
  
  if (!smtp.connect(&config)) {
    Serial.println("Connection to SMTP server failed");
    return false;
  }
  
  if (!MailClient.sendMail(&smtp, &message)) {
    Serial.println("Error sending email: " + smtp.errorReason());
    return false;
  }
  
  Serial.println("Email sent successfully!");
  return true;
}

// SMTP callback
void smtpCallback(SMTP_Status status) {
  Serial.println(status.info());
  
  if (status.success()) {
    Serial.println("Message sent successfully!");
  }
}

// Calculate seconds until next 10:00 AM (for scheduled wakeup)
uint32_t secondsUntilNext10AM() {
  time_t now;
  struct tm timeinfo;
  time(&now);
  localtime_r(&now, &timeinfo);
  
  Serial.printf("Current time: %02d:%02d:%02d\n", timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);
  
  // Calculate seconds until next 10:00
  int currentSeconds = timeinfo.tm_hour * 3600 + timeinfo.tm_min * 60 + timeinfo.tm_sec;
  int targetSeconds = 10 * 3600; // 10:00 AM
  
  int sleepSeconds;
  if (currentSeconds < targetSeconds) {
    // Same day
    sleepSeconds = targetSeconds - currentSeconds;
  } else {
    // Next day
    sleepSeconds = (24 * 3600) - currentSeconds + targetSeconds;
  }
  
  Serial.printf("Sleeping for %d seconds (%d hours, %d minutes) until next scheduled wakeup\n", 
                sleepSeconds, sleepSeconds / 3600, (sleepSeconds % 3600) / 60);
  
  return sleepSeconds;
}

// Handle PIR alarm processing with repeat logic
void handlePIRAlarm() {
  Serial.println("=== PIR ALARM PROCESSING ===");
  
  time_t now;
  time(&now);
  
  while (true) {
    // Take photo and send email
    camera_fb_t *fb = powerOnModemAndTakePhotos();
    if (!fb) {
      powerOffModem();
      rebootEspWithReason("PIR alarm photo capture failed", 7);
      return;
    }
    
    // Connect to WiFi
    if (!connectWiFi()) {
      esp_camera_fb_return(fb);
      powerOffModem();
      rebootEspWithReason("PIR alarm WiFi connection failed", 5);
      return;
    }
    
    // Sync time from NTP
    syncTime();
    
    // Send email
    bool emailSent = sendEmailWithPhoto(fb);
    esp_camera_fb_return(fb);
    
    if (!emailSent) {
      powerOffModem();
      WiFi.disconnect();
      rebootEspWithReason("PIR alarm email sending failed", 8);
      return;
    }
    
    // Update counters
    alarmPhotos++;
    alarmCount++;
    time(&lastAlarmTime);
    saveEEPROMData();
    
    // Disconnect WiFi and turn off modem
    WiFi.disconnect();
    powerOffModem();
    
    Serial.printf("PIR alarm #%d processed successfully!\n", alarmPhotos);
    
    // Wait for appropriate delay period
    uint16_t waitTime;
    if (alarmCount <= 1) {
      waitTime = alarm_delays[0]; // 60 seconds
    } else if (alarmCount <= 2) {
      waitTime = alarm_delays[1]; // 300 seconds
    } else {
      waitTime = alarm_delays[2]; // 1500 seconds
    }
    
    Serial.printf("Waiting %d seconds before checking PIR again...\n", waitTime);
    
    // Wait and periodically check if we're still in active hours
    for (int i = 0; i < waitTime; i += 10) {
      delay(10000); // Wait 10 seconds at a time
      
      // Check if we're still in PIR active hours
      if (!isPIRActiveTime()) {
        Serial.println("Left PIR active hours during wait - resetting alarm count and going to sleep");
        alarmCount = 0;
        lastAlarmTime = 0;
        saveEEPROMData();
        
        // Go to scheduled sleep
        uint32_t sleepTime = secondsUntilNext10AM();
        esp_sleep_enable_timer_wakeup(sleepTime * 1000000ULL);
        esp_sleep_enable_ext0_wakeup(GPIO_NUM_13, 0);
        
        Serial.println("Going to deep sleep...");
        Serial.flush();
        delay(1000);
        esp_deep_sleep_start();
        return;
      }
    }
    
    // After waiting, check PIR status
    if (digitalRead(PIR_PIN) == HIGH) {
      Serial.println("PIR still active after delay - taking another photo");
      continue; // Take another photo
    } else {
      Serial.println("PIR inactive after delay - resetting alarm count and going to sleep");
      alarmCount = 0;
      lastAlarmTime = 0;
      saveEEPROMData();
      
      // Go to scheduled sleep
      uint32_t sleepTime = secondsUntilNext10AM();
      esp_sleep_enable_timer_wakeup(sleepTime * 1000000ULL);
      esp_sleep_enable_ext0_wakeup(GPIO_NUM_13, 0);
      
      Serial.println("Going to deep sleep...");
      Serial.flush();
      delay(1000);
      esp_deep_sleep_start();
      return;
    }
  }
}

void setup() {
  WRITE_PERI_REG(RTC_CNTL_BROWN_OUT_REG, 0); // Disable brownout detector
  Serial.begin(115200);
  Serial.setDebugOutput(true);
  
  // Disable LittleFS warnings by setting debug level
  esp_log_level_set("esp_littlefs", ESP_LOG_ERROR);
  
  // Initialize pins
  pinMode(33, OUTPUT);        // Red LED
  digitalWrite(33, HIGH);     // LED off
  
  pinMode(RELAY_PIN, OUTPUT); // Relay control
  digitalWrite(RELAY_PIN, LOW); // Relay off initially
  
  Serial.println("ESP32 PhotoTrap starting...");
  
  // Initialize camera
  if (!initCamera()) {
    rebootEspWithReason("Camera init failed", 6);
    return;
  }
  
  // Power on modem and take photos while waiting
  camera_fb_t *fb = powerOnModemAndTakePhotos();
  if (!fb) {
    powerOffModem();
    rebootEspWithReason("Photo capture failed", 7);
    return;
  }
  
  // Send email with photo
  bool emailSent = sendEmailWithPhoto(fb);
  
  // Clean up
  esp_camera_fb_return(fb);
  
  if (!emailSent) {
    powerOffModem();
    WiFi.disconnect();
    rebootEspWithReason("Email sending failed", 8);
    return;
  }
  
  // Disconnect WiFi and turn off modem
  WiFi.disconnect();
  powerOffModem();
  
  Serial.println("Task completed successfully!");
  
  // Calculate sleep time until next 10:00 AM
  uint32_t sleepTime = secondsUntilNext10AM();
  
  // Signal completion
  for (int i = 0; i < 3; i++) {
    blink_red(200);
  }
  
  Serial.println("Going to deep sleep...");
  Serial.flush();
  delay(1000);
  
  // Configure wakeup timer and go to deep sleep
  esp_sleep_enable_timer_wakeup(sleepTime * 1000000ULL); // Convert to microseconds
  esp_deep_sleep_start();
}

void loop() {
  // Never reached due to deep sleep
}