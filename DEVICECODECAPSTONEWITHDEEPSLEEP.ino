#include <WiFi.h>
#include <WiFiManager.h>
#include <HTTPClient.h>
#include <HardwareSerial.h>

#define IN3        18
#define IN4        19
#define ledPin     2
#define redLED     4
#define BUZZER_PIN 23
#define UNIT_NO    "A-002"

// RFID Reader setup
#define RDM6300_RX_PIN 16
#define RDM6300_TX_PIN 17
HardwareSerial rfidSerial(2);

const int wakeupPin = 32;
RTC_DATA_ATTR int bootCount = 0;
RTC_DATA_ATTR bool wifiConfigured = false;
unsigned long wakeupTime = 0;
const unsigned long RFID_TIMEOUT = 8000; // 8 seconds timeout

String rfidBuffer = "";
String lastValidTag = "";
unsigned long lastTagTime = 0;
const unsigned long TAG_DEBOUNCE = 1500;

const int pwmFreq = 1000;
const int pwmResolution = 8;

HTTPClient http;

// ===== BUZZER FUNCTIONS (Optimized) =====
void playCardScanned() {
  digitalWrite(BUZZER_PIN, HIGH);
  delay(80);
  digitalWrite(BUZZER_PIN, LOW);
}

void playSuccess() {
  for (int i = 0; i < 2; i++) {
    digitalWrite(BUZZER_PIN, HIGH);
    delay(100);
    digitalWrite(BUZZER_PIN, LOW);
    delay(80);
  }
}

void playFail() {
  for (int i = 0; i < 3; i++) {
    digitalWrite(BUZZER_PIN, HIGH);
    delay(60);
    digitalWrite(BUZZER_PIN, LOW);
    delay(60);
  }
}

void playOpen() {
  digitalWrite(BUZZER_PIN, HIGH);
  delay(200);
  digitalWrite(BUZZER_PIN, LOW);
  delay(80);
  
  for (int i = 0; i < 2; i++) {
    digitalWrite(BUZZER_PIN, HIGH);
    delay(100);
    digitalWrite(BUZZER_PIN, LOW);
    delay(60);
  }
}

void playError() {
  for (int i = 0; i < 3; i++) {
    digitalWrite(BUZZER_PIN, HIGH);
    delay(80);
    digitalWrite(BUZZER_PIN, LOW);
    delay(100);
  }
}

void setupMotorPWM() {
  ledcAttach(IN3, pwmFreq, pwmResolution);
  ledcAttach(IN4, pwmFreq, pwmResolution);
  ledcWrite(IN3, 0);
  ledcWrite(IN4, 0);
}

void stopMotor() {
  ledcWrite(IN3, 0);
  ledcWrite(IN4, 0);
}

void unlockLock() {
  playOpen();
  digitalWrite(ledPin, HIGH);
  
  // Unlock
  ledcWrite(IN3, 220);
  ledcWrite(IN4, 0);
  delay(1200);
  
  stopMotor();
  delay(2500);
  
  // Lock
  ledcWrite(IN3, 0);
  ledcWrite(IN4, 220);
  delay(1200);
  
  stopMotor();
  digitalWrite(ledPin, LOW);
}

void goToDeepSleep() {
  digitalWrite(ledPin, LOW);
  digitalWrite(redLED, LOW);
  digitalWrite(BUZZER_PIN, LOW);
  stopMotor();
  rfidSerial.end();
  
  esp_sleep_enable_ext0_wakeup((gpio_num_t)wakeupPin, LOW);
  esp_deep_sleep_start();
}

void setup() {
  Serial.begin(115200);
  bootCount++;
  wakeupTime = millis();
  
  // Fast pin initialization
  pinMode(ledPin, OUTPUT);
  pinMode(redLED, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(IN3, OUTPUT);
  pinMode(IN4, OUTPUT);
  pinMode(wakeupPin, INPUT_PULLUP);
  
  setupMotorPWM();
  
  // Minimal startup indication
  digitalWrite(ledPin, HIGH);
  digitalWrite(BUZZER_PIN, HIGH);
  delay(150);
  digitalWrite(ledPin, LOW);
  digitalWrite(BUZZER_PIN, LOW);
  delay(50);
  digitalWrite(ledPin, HIGH);
  digitalWrite(BUZZER_PIN, HIGH);
  delay(150);
  digitalWrite(ledPin, LOW);
  digitalWrite(BUZZER_PIN, LOW);
  
  // Start RFID reader IMMEDIATELY
  rfidSerial.begin(9600, SERIAL_8N1, RDM6300_RX_PIN, RDM6300_TX_PIN);
  Serial.println("RFID Ready - Boot #" + String(bootCount));

  // Fast WiFi connection
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  
  if (!wifiConfigured) {
    WiFiManager wm;
    wm.setConfigPortalTimeout(20);
    wm.setConnectTimeout(15);
    
    if (!wm.autoConnect("Connect_To_Lock")) {
      Serial.println("WiFi Failed - Sleep");
      playError();
      goToDeepSleep();
    }
    wifiConfigured = true;
  } else {
    WiFi.begin();
    int attempts = 0;
    while (WiFi.status() != WL_CONNECTED && attempts < 20) {
      delay(500);
      attempts++;
    }
    
    if (WiFi.status() != WL_CONNECTED) {
      Serial.println("Fast reconnect failed");
      wifiConfigured = false;
      goToDeepSleep();
    }
  }

  Serial.println("WiFi: " + WiFi.localIP().toString());
  Serial.println("Ready for scan - Unit: " + String(UNIT_NO));
  
  // Quick visual confirmation
  digitalWrite(ledPin, HIGH);
  delay(100);
  digitalWrite(ledPin, LOW);
}

String readRFIDTag() {
  String tagID = "";
  
  while (rfidSerial.available() > 0) {
    char c = rfidSerial.read();
    rfidBuffer += c;
    
    if (rfidBuffer.length() > 20) {
      rfidBuffer = rfidBuffer.substring(rfidBuffer.length() - 20);
    }
  }
  
  if (rfidBuffer.length() >= 14) {
    int stxIndex = rfidBuffer.indexOf('\x02');
    if (stxIndex >= 0 && (rfidBuffer.length() - stxIndex) >= 14) {
      String rawTag = rfidBuffer.substring(stxIndex + 1, stxIndex + 11);
      
      if (rfidBuffer.charAt(stxIndex + 13) == '\x03') {
        bool validHex = true;
        for (int i = 0; i < rawTag.length(); i++) {
          char c = rawTag.charAt(i);
          if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f'))) {
            validHex = false;
            break;
          }
        }
        
        if (validHex && rawTag.length() == 10) {
          tagID = rawTag;
          tagID.toUpperCase();
        }
      }
    }
    rfidBuffer = "";
  }
  
  return tagID;
}

void handleRFIDScan(String tagID) {
  playCardScanned();
  
  // Debounce check
  if (tagID == lastValidTag && (millis() - lastTagTime) < TAG_DEBOUNCE) {
    return;
  }
  
  lastValidTag = tagID;
  lastTagTime = millis();
  
  // Check card authorization
  checkCardAuthorization(tagID);
  
  delay(1000);
  goToDeepSleep();
}

void checkCardAuthorization(String tagID) {
  String serverUrl = "https://ryc-dormitelle.com/esp32_handler.php?tag=" + tagID + "&unit=" + String(UNIT_NO);

  http.begin(serverUrl);
  http.setTimeout(5000); // Fast timeout

  int httpCode = http.GET();

  if (httpCode == 200) {
    String response = http.getString();
    response.trim();

    if (response == "FOUND") {
      Serial.println("ACCESS GRANTED");
      playSuccess();
      delay(100);
      
      digitalWrite(ledPin, HIGH);
      unlockLock();
      digitalWrite(ledPin, LOW);
      
    } else {
      Serial.println("ACCESS DENIED: " + response);
      playFail();
      digitalWrite(redLED, HIGH);
      delay(800);
      digitalWrite(redLED, LOW);
    }
  } else {
    Serial.println("HTTP Error: " + String(httpCode));
    playError();
    digitalWrite(redLED, HIGH);
    delay(500);
    digitalWrite(redLED, LOW);
  }

  http.end();
}

void loop() {
  // Timeout check
  if (millis() - wakeupTime > RFID_TIMEOUT) {
    Serial.println("Timeout - Sleep");
    goToDeepSleep();
  }

  // Read RFID
  String tagID = readRFIDTag();
  
  if (tagID.length() == 10) {
    Serial.println("Tag: " + tagID);

    if (WiFi.status() == WL_CONNECTED) {
      handleRFIDScan(tagID);
    } else {
      playError();
      digitalWrite(redLED, HIGH);
      delay(500);
      digitalWrite(redLED, LOW);
      goToDeepSleep();
    }
  }
  
  delay(20); // Fast polling
}