/*
** ESP32Cam PhotoTrap with WiFi and Email
**
** Modified version - removed SD card, RTC, updates
** Added: WiFi connection, NTP time sync, relay control, email sending
**
** As a board choose Wemos D1 Mini ESP32 (not ESP32 Cam)
*/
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

// Camera delays and settings
const uint16_t modem_startup_delay = 20000; // 20 seconds for modem to start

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

// Blink RED led to inform about different tasks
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

// Turn on relay (modem power)
void powerOnModem() {
  Serial.println("Powering on modem...");
  digitalWrite(RELAY_PIN, HIGH); // Turn on relay (NO - normally open)
  Serial.printf("Waiting %d seconds for modem to start...\n", modem_startup_delay / 1000);
  delay(modem_startup_delay); // Wait full 20 seconds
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
  strftime(filename, sizeof(filename), "photo_%Y%m%d_%H%M%S.jpg", &timeinfo);
  
  char subject[100];
  strftime(subject, sizeof(subject), "PhotoTrap - %d.%m.%Y %H:%M", &timeinfo);
  
  message.sender.name = "ESP32 PhotoTrap";
  message.sender.email = AUTHOR_EMAIL;
  message.subject = subject;
  message.addRecipient("Recipient", RECIPIENT_EMAIL);
  
  char textMsg[200];
  strftime(textMsg, sizeof(textMsg), "Fotka z fotopasti pořízena dne %d.%m.%Y v %H:%M:%S", &timeinfo);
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

// Calculate seconds until next 10:00 AM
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
  
  Serial.printf("Sleeping for %d seconds (%d hours, %d minutes)\n", 
                sleepSeconds, sleepSeconds / 3600, (sleepSeconds % 3600) / 60);
  
  return sleepSeconds;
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
  
  // Power on modem and wait for it to start
  powerOnModem();
  
  // Connect to WiFi
  if (!connectWiFi()) {
    powerOffModem();
    rebootEspWithReason("WiFi connection failed", 5);
    return;
  }
  
  // Sync time from NTP
  syncTime();
  
  // Take photos (4 photos, keep only the last one)
  camera_fb_t *fb = takePhotos();
  if (!fb) {
    powerOffModem();
    WiFi.disconnect();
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
