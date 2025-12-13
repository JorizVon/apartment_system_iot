#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <time.h>
#include <WiFiManager.h>

#define TINY_GSM_MODEM_SIM7600
#define SerialMon Serial
#define SerialAT Serial1
#include <TinyGsmClient.h>

// --- Pin Definitions ---
#define MODEM_RESET_PIN 18
#define MODEM_PWKEY 21
#define MODEM_POWER_ON 19
#define MODEM_TX 17
#define MODEM_RX 16
#define MODEM_RESET_LEVEL HIGH

// RFID Reader (RDM6300)
#define RDM6300_RX_PIN 27
#define RDM6300_TX_PIN 26
HardwareSerial rfidSerial(2);

// Mode Control
#define MODE_BUTTON 33
#define MODE_LED 32
#define BUZZER 23

// --- Configuration ---
const char* serverURL = "https://ryc-dormitelle.com/apartment_api.php";
const char* rfidServerURL = "https://ryc-dormitelle.com/esp32_handler.php";
String adminPhone = "+639452376418";
const char* ntpServer = "pool.ntp.org";
const long gmtOffset_sec = 28800;
const int daylightOffset_sec = 0;

// --- Timing Constants ---
const unsigned long contractCheckInterval = 60000;
const unsigned long billingCheckInterval = 60000;
const unsigned long visitationCheckInterval = 10000;
const unsigned long reservationCheckInterval = 10000;
const unsigned long wifiCheckInterval = 30000;
const unsigned long startupDelay = 30000;
const unsigned long smsDelay = 3000;
const int httpTimeout = 10000;
const int maxHttpRetries = 2;
const unsigned long BUTTON_DEBOUNCE = 500;
const unsigned long BUTTON_LONG_PRESS = 2000;
const unsigned long LED_BLINK_INTERVAL = 2000; // 1.5 seconds
const unsigned long MODE_BLINK_INTERVAL = 2000; // Mode indicator: Delay between blink cycles (in milliseconds)
const unsigned long MODE_BLINK_DURATION = 100;  // Mode indicator: Duration of each blink ON/OFF (in milliseconds)

// --- Mode Management ---
enum SystemMode {
  MODE_SMS,
  MODE_RFID_REGISTER
};

SystemMode currentMode = MODE_SMS;
bool modeButtonPressed = false;
unsigned long lastButtonPress = 0;
unsigned long buttonPressStart = 0;
String rfidBuffer = "";
String lastValidTag = "";
unsigned long lastTagTime = 0;
const unsigned long TAG_DEBOUNCE = 2000;

// --- Global Variables ---
WiFiManager wifiManager;
TinyGsm modem(SerialAT);
unsigned long lastContractCheck = 0, lastVisitationCheck = 0, lastReservationCheck = 0, lastBillingCheck = 0, lastWiFiCheck = 0;
bool isSystemStartup = true, modemInitialized = false, wifiConnected = false, systemReady = false;
bool smsModuleFailed = false; // Track SMS module failure
int lastVisitationId = 0, lastReservationId = 0;
String lastContractExpiryCheck = "";
String lastBillingDateCheck = "";
unsigned long lastLedBlink = 0;
bool ledState = false;
unsigned long lastModeBlink = 0;
int modeBlinkCount = 0;
bool modeBlinkState = false;

struct SMSMessage { String phoneNumber; String message; String email; String type; int recordId; };
const int MAX_SMS_QUEUE = 20;
SMSMessage smsQueue[MAX_SMS_QUEUE];
int smsQueueSize = 0;

// --- Forward Declarations for Buzzer ---
void playTone(int count, int durationMs, int pauseMs);
void triggerErrorLoop();

void setup() {
    Serial.begin(115200);
    delay(3000);
    Serial.println("\n\n=== APARTMENT MANAGEMENT + RFID REGISTRATION SYSTEM ===");
    Serial.println("Info: Dual-mode system - SMS automation + Card registration");
    Serial.println("=========================================================");
    
    pinMode(MODE_BUTTON, INPUT_PULLUP);
    pinMode(MODE_LED, OUTPUT);
    digitalWrite(MODE_LED, LOW);
    
    // Initialize Buzzer
    pinMode(BUZZER, OUTPUT);
    digitalWrite(BUZZER, LOW);
    
    rfidSerial.begin(9600, SERIAL_8N1, RDM6300_RX_PIN, RDM6300_TX_PIN);
    Serial.println("RFID Reader initialized");
    
    // Start LED blinking during initialization
    Serial.println("Starting initialization - LED will blink until ready...");
    
    // Initialize modem with LED blinking
    initSIM7670G_Fast();
    
    // Initialize WiFi with LED blinking
    wifiManager.setDebugOutput(false);
    Serial.println("Connecting to WiFi...");
    
    while (!wifiConnected) {
        blinkLedDuringInit();
        
        if (wifiManager.autoConnect("ESP32_ApartmentSystem")) {
            wifiConnected = true;
            Serial.println("WiFi connected: " + WiFi.localIP().toString());
            playTone(1, 100, 0); // Short beep on WiFi connect
        } else {
            Serial.println("WiFi connect failed. Retrying...");
            delay(1000);
        }
    }
    
    // Configure time with LED blinking
    Serial.println("Configuring time...");
    configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);
    for (int i = 0; i < 20; i++) {
        blinkLedDuringInit();
        delay(100);
    }
    
    // Fetch admin contact with LED blinking
    Serial.println("Fetching admin contact...");
    fetchAdminContact();
    blinkLedDuringInit();
    
    // Test database connection with LED blinking
    Serial.println("Testing database connection...");
    testDatabaseConnection_Fast();
    blinkLedDuringInit();
    
    // Get last record IDs with LED blinking
    Serial.println("Getting last record IDs...");
    getLastRecordIds_Fast();
    blinkLedDuringInit();
    
    // Wait for modem to be ready
    int modemWaitCount = 0;
    while (!modemInitialized && modemWaitCount < 30) {
        blinkLedDuringInit();
        delay(1000);
        modemWaitCount++;
    }
    
    // Check if modem failed to initialize
    if (!modemInitialized) {
        // TRIGGER ERROR LOOP if modem failed at startup
        Serial.println("\n!!! SMS MODULE INITIALIZATION FAILED !!!");
        triggerErrorLoop(); 
    }
    
    // System ready - do success blink pattern
    systemReady = true;
    digitalWrite(MODE_LED, HIGH);
    delay(200);
    digitalWrite(MODE_LED, LOW);
    delay(200); 
    digitalWrite(MODE_LED, HIGH);
    delay(200);
    digitalWrite(MODE_LED, LOW);
    delay(200);
    digitalWrite(MODE_LED, HIGH);
    delay(200);
    digitalWrite(MODE_LED, LOW);
    
    // Startup success sound
    playTone(2, 100, 100);

    updateModeDisplay();
    Serial.println("\n=== SYSTEM READY ===");
    if (smsModuleFailed) {
        Serial.println("System started in RFID REGISTRATION MODE (SMS module unavailable)");
        Serial.println("Press BOOT button to attempt SMS mode reconnection");
    } else {
        Serial.println("System Initialized! Starting in SMS Mode...");
        Serial.println("Press BOOT button to switch between SMS and RFID Registration modes");
    }
    Serial.println("Hold BOOT button for 2 seconds to clear date checks");
}

void loop() {
    unsigned long currentTime = millis();
    
    // If system is not ready, keep blinking LED
    if (!systemReady) {
        blinkLedDuringInit();
        delay(100);
        return;
    }
    
    // Handle mode indication blinks
    handleModeIndicator();
    
    checkModeButton();
    
    if (isSystemStartup && currentTime >= startupDelay) {
        isSystemStartup = false;
        Serial.println("Startup grace period ended. System is now LIVE!");
    }
    
    if (currentTime - lastWiFiCheck >= wifiCheckInterval) {
        if (WiFi.status() != WL_CONNECTED) {
            Serial.println("WiFi reconnecting...");
            wifiConnected = false;
            systemReady = false;
            WiFi.reconnect();
            
            // Blink LED while reconnecting
            while (WiFi.status() != WL_CONNECTED) {
                blinkLedDuringInit();
                delay(100);
            }
            
            wifiConnected = true;
            systemReady = true;
            Serial.println("WiFi reconnected!");
            playTone(1, 100, 0); // Reconnect beep
            updateModeDisplay();
        }
        lastWiFiCheck = currentTime;
    }
    
    if (currentMode == MODE_SMS) {
        // Only process SMS if modem is initialized
        if (!modemInitialized) {
            // If modem is supposed to be working but isn't, trigger error loop
            triggerErrorLoop();
        } else {
            processSMSQueue();
            
            if (currentTime - lastVisitationCheck >= visitationCheckInterval) { 
                checkNewVisitations_Fast(); 
                lastVisitationCheck = currentTime; 
            }
            if (currentTime - lastReservationCheck >= reservationCheckInterval) { 
                checkNewReservations_Fast(); 
                lastReservationCheck = currentTime; 
            }
            if (currentTime - lastContractCheck >= contractCheckInterval) { 
                checkContractExpirations_Fast(); 
                lastContractCheck = currentTime; 
            }
            if (currentTime - lastBillingCheck >= billingCheckInterval) { 
                checkMonthlyBilling_Fast(); 
                lastBillingCheck = currentTime; 
            }
        }
        
        // Clear RFID buffer in SMS mode to ignore scans
        if (rfidSerial.available() > 0) {
            while (rfidSerial.available() > 0) {
                rfidSerial.read(); // Discard all RFID data
            }
            rfidBuffer = ""; // Clear buffer
        }
    } else {
        // RFID Registration Mode
        handleRFIDRegistration();
    }
    
    delay(100);
}

// ===== BUZZER FUNCTIONS =====

// Helper to play different tones
void playTone(int count, int durationMs, int pauseMs) {
    for (int i = 0; i < count; i++) {
        digitalWrite(BUZZER, HIGH);
        delay(durationMs);
        digitalWrite(BUZZER, LOW);
        if (i < count - 1) {
            delay(pauseMs);
        }
    }
}

// Loop until device changes mode (button press)
void triggerErrorLoop() {
    Serial.println("!!! ERROR: SMS Module Failed. Entering Alarm Loop. !!!");
    Serial.println("Press BUTTON to switch to Card Registration Mode to stop alarm.");
    
    smsModuleFailed = true;
    modemInitialized = false;
    
    while(true) {
        // Rapid alarm beep
        playTone(2, 50, 50); 
        delay(200);
        
        // Blink LED rapidly
        digitalWrite(MODE_LED, !digitalRead(MODE_LED));
        
        // Check for Button Press
        if (digitalRead(MODE_BUTTON) == LOW) {
            delay(50); // Debounce
            if (digitalRead(MODE_BUTTON) == LOW) {
                // User pressed button, switch to RFID mode
                Serial.println("User intervention detected. Switching to RFID Registration Mode.");
                currentMode = MODE_RFID_REGISTER;
                
                // Distinct sound for mode switch confirmation
                playTone(3, 80, 50); 
                
                updateModeDisplay();
                
                // Wait until button is released
                while(digitalRead(MODE_BUTTON) == LOW) { delay(10); }
                
                // Break the infinite loop
                break;
            }
        }
    }
}

// ===== MODE INDICATOR FUNCTION =====
void handleModeIndicator() {
    unsigned long currentTime = millis();
    
    int blinksPerCycle = (currentMode == MODE_SMS) ? 3 : 5;

    // Check if it's time to transition an LED state (ON to OFF, or OFF to ON)
    // This part handles the short MODE_BLINK_DURATION for each pulse
    if (modeBlinkState) { // LED is currently ON
        if (currentTime - lastModeBlink >= MODE_BLINK_DURATION) {
            digitalWrite(MODE_LED, LOW);
            modeBlinkState = false;
            lastModeBlink = currentTime; // Reset timer for the OFF state
        }
    } else { // LED is currently OFF
        // If we haven't completed all blinks for this cycle AND it's been
        // long enough since the last state change (either short OFF or long interval OFF)
        if (modeBlinkCount < blinksPerCycle) { // Still need to do more blinks
            if (currentTime - lastModeBlink >= MODE_BLINK_DURATION) { // Time to turn ON for the next blink
                digitalWrite(MODE_LED, HIGH);
                modeBlinkState = true;
                modeBlinkCount++; // Increment count of blinks (each ON counts as one blink)
                lastModeBlink = currentTime; // Reset timer for the ON state
            }
        } else { // All blinks for this cycle are done, now wait the long interval
            if (currentTime - lastModeBlink >= MODE_BLINK_INTERVAL) {
                // The long delay is over, reset for the next cycle
                modeBlinkCount = 0; 
                lastModeBlink = currentTime; // Prepare for the first blink of the new cycle
                // The LED is already LOW from the last blink's OFF state
            }
        }
    }
}

// ===== LED BLINK FUNCTION =====
void blinkLedDuringInit() {
    unsigned long currentTime = millis();
    if (currentTime - lastLedBlink >= LED_BLINK_INTERVAL) {
        ledState = !ledState;
        digitalWrite(MODE_LED, ledState ? HIGH : LOW);
        lastLedBlink = currentTime;
    }
}

// ===== MODE MANAGEMENT =====
void checkModeButton() {
    bool buttonState = (digitalRead(MODE_BUTTON) == LOW);
    
    if (buttonState && !modeButtonPressed) {
        if (millis() - lastButtonPress > BUTTON_DEBOUNCE) {
            modeButtonPressed = true;
            buttonPressStart = millis();
            lastButtonPress = millis();
        }
    } else if (buttonState && modeButtonPressed) {
        if (millis() - buttonPressStart >= BUTTON_LONG_PRESS) {
            clearDateChecks();
            modeButtonPressed = false;
            while (digitalRead(MODE_BUTTON) == LOW) { delay(10); }
        }
    } else if (!buttonState && modeButtonPressed) {
        if (millis() - buttonPressStart < BUTTON_LONG_PRESS) {
            toggleMode();
        }
        modeButtonPressed = false;
    }
}

void toggleMode() {
    if (currentMode == MODE_SMS) {
        currentMode = MODE_RFID_REGISTER;
        Serial.println("\n=== SWITCHED TO: RFID REGISTRATION MODE ===");
        Serial.println("SMS automation is PAUSED");
        Serial.println("Ready to scan RFID cards for registration");
        Serial.println("Mode Indicator: 3 blinks every 1.5 seconds");
        
        // Buzzer: Switch to RFID Mode (3 fast beeps)
        playTone(3, 80, 50);
        
    } else {
        if (smsModuleFailed && !modemInitialized) {
            Serial.println("\n!!! WARNING: SMS module not available !!!");
            Serial.println("Attempting to reconnect SMS module...");
            initSIM7670G_Fast();
            if (!modemInitialized) {
                Serial.println("SMS reconnection failed. Triggering Error Loop.");
                triggerErrorLoop();
                return; // Will return as RFID mode if user exits loop
            }
            smsModuleFailed = false;
        }
        
        currentMode = MODE_SMS;
        Serial.println("\n=== SWITCHED TO: SMS AUTOMATION MODE ===");
        Serial.println("SMS automation is ACTIVE");
        Serial.println("RFID registration is PAUSED");
        Serial.println("Mode Indicator: 2 blinks every 1.5 seconds");
        
        // Buzzer: Switch to Auto SMS Mode (2 medium beeps)
        playTone(2, 200, 100);
    }
    
    // Reset mode blink counter
    modeBlinkCount = 0;
    modeBlinkState = false;
    lastModeBlink = millis();
    
    updateModeDisplay();
}

void updateModeDisplay() {
    // Reset blink pattern
    modeBlinkCount = 0;
    modeBlinkState = false;
    lastModeBlink = millis();
    digitalWrite(MODE_LED, LOW);
    
    if (currentMode == MODE_SMS) {
        Serial.println("Mode Indicator: 2 blinks every 1.5 seconds (SMS Mode)");
    } else {
        Serial.println("Mode Indicator: 3 blinks every 1.5 seconds (RFID Registration Mode)");
    }
}

void clearDateChecks() {
    lastContractExpiryCheck = "";
    lastBillingDateCheck = "";
    Serial.println("\n=== Date checks cleared - will recheck today ===");
    Serial.println("Contract check: RESET");
    Serial.println("Billing check: RESET");
    
    // Quick confirmation blink pattern
    for (int i = 0; i < 3; i++) {
        digitalWrite(MODE_LED, HIGH);
        delay(200);
        digitalWrite(MODE_LED, LOW);
        delay(200);
    }
    
    // Buzzer: Clear Data Confirmation
    playTone(1, 500, 0);

    // Resume mode indicator
    modeBlinkCount = 0;
    modeBlinkState = false;
    lastModeBlink = millis();
}

// ===== RFID REGISTRATION FUNCTIONS =====
void handleRFIDRegistration() {
    String tagID = readRFIDTag();
    
    if (tagID.length() == 10) {
        if (tagID == lastValidTag && (millis() - lastTagTime) < TAG_DEBOUNCE) {
            return;
        }
        
        lastValidTag = tagID;
        lastTagTime = millis();
        
        Serial.println("RFID Card Detected: " + tagID);
        
        // Quick confirmation blinks
        for (int i = 0; i < 3; i++) {
            digitalWrite(MODE_LED, LOW);
            delay(100);
            digitalWrite(MODE_LED, HIGH);
            delay(100);
        }
        
        stageCardForRegistration(tagID);
        
        // Resume mode indicator
        modeBlinkCount = 0;
        modeBlinkState = false;
        lastModeBlink = millis();
    }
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

void stageCardForRegistration(String tagID) {
    if (WiFi.status() != WL_CONNECTED) {
        Serial.println("WiFi not connected. Cannot stage RFID tag.");
        playTone(3, 200, 100); // Error sound
        return;
    }

    HTTPClient http;
    http.begin(rfidServerURL);
    http.addHeader("Content-Type", "application/x-www-form-urlencoded");
    http.setTimeout(httpTimeout);

    String postData = "register_card=1&tag=" + tagID;

    Serial.println("Sending POST to stage RFID tag...");
    Serial.println("URL: " + String(rfidServerURL));
    Serial.println("Post Data: " + postData);

    int httpCode = http.POST(postData);
    
    String response = http.getString();
    Serial.println("HTTP Response Code: " + String(httpCode));
    Serial.println("Raw Server Response: [" + response + "]");

    if (httpCode == 200) {
        response.trim();

        DynamicJsonDocument doc(512);
        DeserializationError error = deserializeJson(doc, response);

        if (error) {
            Serial.print("JSON parse error: ");
            Serial.println(error.c_str());
            playTone(3, 200, 100); // Error sound
        } else {
            const char* status = doc["status"];
            const char* message = doc["message"];

            if (strcmp(status, "success") == 0) {
                Serial.println("OK: Card successfully staged for registration.");
                // Buzzer: Registration Success (2 Happy short beeps)
                playTone(2, 80, 60);
            } else {
                Serial.println("ERROR from server: " + String(message));
                // Buzzer: Already Registered or Logic Error (1 Long beep)
                playTone(1, 1000, 0);
            }
        }
    } else {
        Serial.println("HTTP Error: " + String(httpCode));
        playTone(3, 200, 100); // Error sound
    }

    http.end();
}

// ===== CORE SMS FUNCTIONS =====
void initSIM7670G_Fast() {
    Serial.println("Initializing SIM7670G...");
    modemInitialized = false;
    
    pinMode(MODEM_POWER_ON, OUTPUT); 
    digitalWrite(MODEM_POWER_ON, HIGH);
    blinkLedDuringInit();
    
    pinMode(MODEM_RESET_PIN, OUTPUT); 
    digitalWrite(MODEM_RESET_PIN, !MODEM_RESET_LEVEL); 
    delay(100);
    blinkLedDuringInit();
    
    digitalWrite(MODEM_RESET_PIN, MODEM_RESET_LEVEL); 
    for (int i = 0; i < 30; i++) {
        blinkLedDuringInit();
        delay(100);
    }
    digitalWrite(MODEM_RESET_PIN, !MODEM_RESET_LEVEL);
    
    pinMode(MODEM_PWKEY, OUTPUT); 
    digitalWrite(MODEM_PWKEY, LOW); 
    delay(100);
    blinkLedDuringInit();
    
    digitalWrite(MODEM_PWKEY, HIGH); 
    for (int i = 0; i < 10; i++) {
        blinkLedDuringInit();
        delay(100);
    }
    digitalWrite(MODEM_PWKEY, LOW);
    
    SerialAT.begin(115200, SERIAL_8N1, MODEM_RX, MODEM_TX); 
    for (int i = 0; i < 50; i++) {
        blinkLedDuringInit();
        delay(100);
    }
    
    Serial.println("Performing full modem reset (AT+CFUN=1,1)..."); 
    SerialAT.println("AT+CFUN=1,1"); 
    for (int i = 0; i < 150; i++) {
        blinkLedDuringInit();
        delay(100);
    }
    
    if (!modem.init()) { 
        Serial.println("Modem init failed!"); 
        return; 
    }
    blinkLedDuringInit();
    
    Serial.println("Modem: " + modem.getModemInfo());
    
    Serial.println("Waiting for network...");
    int networkAttempts = 0;
    while (!modem.waitForNetwork(10000) && networkAttempts < 12) {
        blinkLedDuringInit();
        Serial.print(".");
        networkAttempts++;
    }
    
    if (!modem.isNetworkConnected()) {
        Serial.println("\nNetwork connection failed!");
        return;
    }
    
    Serial.println("\nNetwork connected.");
    blinkLedDuringInit();
    
    modem.sendAT("+CMGF=1");
    if (modem.waitResponse(1000L) != 1) { 
        Serial.println("Failed to set SMS to TEXT mode!"); 
        return; 
    }
    blinkLedDuringInit();
    
    modem.sendAT("+CSCS=\"GSM\""); 
    modem.waitResponse(1000L);
    blinkLedDuringInit();
    
    Serial.println("Signal: " + String(modem.getSignalQuality()) + "/31");
    addToSMSQueue(adminPhone, "RYC System Online. Signal: " + String(modem.getSignalQuality()), "", "System", -1);
    modemInitialized = true;
    Serial.println("Modem initialization complete!");
}

String performHTTPRequest(String postData) {
    if (WiFi.status() != WL_CONNECTED) { Serial.println("HTTP FAIL: WiFi not connected"); return ""; }
    HTTPClient http;
    String response = "";
    http.begin(serverURL);
    http.addHeader("Content-Type", "application/x-www-form-urlencoded");
    http.setTimeout(httpTimeout);
    int httpCode = http.POST(postData);
    if (httpCode > 0) {
        response = http.getString();
        if (httpCode == HTTP_CODE_OK) Serial.println("HTTP 200 - Response: " + String(response.length()) + " chars");
        else Serial.println("HTTP " + String(httpCode) + " - Response Body: " + response);
    } else {
        Serial.println("HTTP Error: " + http.errorToString(httpCode));
    }
    http.end();
    return response;
}

void fetchAdminContact() {
    Serial.println("Fetching admin contact from database...");
    String response = performHTTPRequest("action=get_admin_contact");
    if (!response.isEmpty()) {
        DynamicJsonDocument doc(512);
        if (deserializeJson(doc, response) == DeserializationError::Ok) {
            if (doc.containsKey("admin_contact")) {
                String contact = doc["admin_contact"].as<String>();
                if (contact.length() > 0) {
                    adminPhone = contact;
                    Serial.println("Admin contact updated: " + adminPhone);
                } else {
                    Serial.println("Admin contact empty, using default: " + adminPhone);
                }
            }
        }
    } else {
        Serial.println("Failed to fetch admin contact, using default: " + adminPhone);
    }
}

void addToSMSQueue(String phoneNumber, String message, String email, String type, int recordId) {
    if (isSystemStartup && type != "Test" && type != "System") return;
    if (smsQueueSize >= MAX_SMS_QUEUE) processSMSQueue();
    if (smsQueueSize < MAX_SMS_QUEUE) {
        smsQueue[smsQueueSize++] = {phoneNumber, message, email, type, recordId};
        Serial.println("Added to SMS queue (" + String(smsQueueSize) + "/" + String(MAX_SMS_QUEUE) + "): " + type);
    }
}

void processSMSQueue() {
    if (smsQueueSize == 0 || !modemInitialized) return;
    Serial.println("Processing " + String(smsQueueSize) + " message(s) in queue...");
    for (int i = 0; i < smsQueueSize; i++) {
        SMSMessage& msg = smsQueue[i];
        if (sendSMS_Fast(msg.phoneNumber, msg.message)) {
            logNotificationToDatabase_Fast(msg.email, msg.message, msg.type);
        } else {
            Serial.println("SMS command FAILED. Triggering Error Loop.");
            // Trigger loop until mode is changed
            triggerErrorLoop();
            return; 
        }
        delay(smsDelay);
    }
    smsQueueSize = 0; 
    Serial.println("SMS queue successfully processed and cleared.");
}

bool sendSMS_Fast(String phoneNumber, String message) {
    String sanitizedMessage = sanitizeStringForSMS(message);
    Serial.println(">>> EXACT SMS CONTENT: [" + sanitizedMessage + "]");
    if (sanitizedMessage.length() > 160) Serial.println("WARNING: SMS is over 160 chars! May fail to send.");
    SerialAT.println("AT+CMGS=\"" + phoneNumber + "\"");
    long timeout = millis() + 5000;
    while (millis() < timeout) { if (SerialAT.available() && SerialAT.read() == '>') goto send_body; }
    Serial.println("No SMS prompt '>' from modem."); return false;
send_body:
    delay(100);
    SerialAT.print(sanitizedMessage);
    SerialAT.write(26);
    String response = "";
    timeout = millis() + 30000;
    while (millis() < timeout) {
        if (SerialAT.available()) {
            response += SerialAT.readString();
            if (response.indexOf("+CMGS:") != -1 || response.indexOf("OK") != -1) return true;
            if (response.indexOf("ERROR") != -1) break;
        }
    }
    Serial.println("SMS Response: " + response);
    return false;
}

void checkNewVisitations_Fast() {
    String response = performHTTPRequest("action=check_new_visitations&last_id=" + String(lastVisitationId));
    if (response.isEmpty()) return;
    DynamicJsonDocument doc(2048);
    if (deserializeJson(doc, response) == DeserializationError::Ok) {
        int maxId = lastVisitationId;
        for (JsonObject item : doc["new_visitations"].as<JsonArray>()) {
            int id = item["id"];
            String message = "RYC Alert: New Visitation Request. Unit: " + item["unit_no"].as<String>() + ". Please check the system for details.";
            addToSMSQueue(adminPhone, message, item["email_account"], "Visitation", id);
            if (id > maxId) maxId = id;
        }
        if (maxId > lastVisitationId) lastVisitationId = maxId;
    }
}

void checkNewReservations_Fast() {
    String response = performHTTPRequest("action=check_new_reservations&last_id=" + String(lastReservationId));
    if (response.isEmpty()) return;
    DynamicJsonDocument doc(2048);
    if (deserializeJson(doc, response) == DeserializationError::Ok) {
        int maxId = lastReservationId;
        for (JsonObject item : doc["new_reservations"].as<JsonArray>()) {
            int id = item["reservation_id"];
            String message = "RYC Alert: New Reservation. Name: " + item["full_name"].as<String>() + ", Unit: " + item["unit_no"].as<String>() + ". Check system for details.";
            addToSMSQueue(adminPhone, message, item["email_account"], "Reservation", id);
            if (id > maxId) maxId = id;
        }
        if (maxId > lastReservationId) lastReservationId = maxId;
    }
}

void checkContractExpirations_Fast() {
    String currentDate = getCurrentDate();
    if (lastContractExpiryCheck == currentDate) {
        Serial.println("Contract expiry already checked for " + currentDate);
        return;
    }
    
    String response = performHTTPRequest("action=check_contracts&current_date=" + currentDate);
    if (response.isEmpty()) return;
    DynamicJsonDocument doc(3072);
    if (deserializeJson(doc, response) != DeserializationError::Ok) return;

    bool contractsProcessed = false;
    
    for (JsonObject contract : doc["expiring_soon"].as<JsonArray>()) {
        String fullName = contract["full_name"];
        String unitNo = contract["unit_no"];
        String contactNo = contract["contact_no"];
        String tenantMsg = "RYC Notice: Dear " + fullName + ", your contract for unit " + unitNo + " expires in 3 days. To renew, please contact management. Thank you.";
        String adminMsg = "RYC Alert: Contract for " + fullName + " (Unit " + unitNo + ") expires in 3 days. Check system for tenant details.";
        addToSMSQueue(contactNo, tenantMsg, contract["email_account"], "Contract Expiring", -1);
        addToSMSQueue(adminPhone, adminMsg, "", "Admin Alert", -1);
        contractsProcessed = true;
    }
    
    for (JsonObject contract : doc["expired"].as<JsonArray>()) {
        String fullName = contract["full_name"];
        String unitNo = contract["unit_no"];
        String contactNo = contract["contact_no"];
        String tenantMsg = "RYC Notice: Dear " + fullName + ", your contract has ended today. Your RFID access may be deactivated. Please see management.";
        String adminMsg = "RYC Alert: Contract EXPIRED for " + fullName + " (Unit " + unitNo + "). Please verify unit status and deactivate RFID immediately.";
        addToSMSQueue(contactNo, tenantMsg, contract["email_account"], "Contract Expired", -1);
        addToSMSQueue(adminPhone, adminMsg, "", "Admin Alert", -1);
        updateExpiredContract_Fast(contract["contract_id"], contract["email_account"]);
        contractsProcessed = true;
    }
    
    if (contractsProcessed) {
        lastContractExpiryCheck = currentDate;
        Serial.println("Contract expiry check completed for " + currentDate);
    }
}

void checkMonthlyBilling_Fast() {
    
    String currentDate = getCurrentDate();
    if (lastBillingDateCheck == currentDate) {
        return;
    }
    
    String response = performHTTPRequest("action=check_monthly_billing&current_date=" + currentDate);
    if (response.isEmpty()) return;
    // DEBUG OUTPUT - ADD THESE LINES
    Serial.println("\n========== BILLING DEBUG ==========");
    Serial.println("Today's Date: " + currentDate);
    Serial.println("Response: " + response);
    Serial.println("========== END DEBUG ==========\n");
    
    DynamicJsonDocument doc(6144);
    if (deserializeJson(doc, response) != DeserializationError::Ok) return;

    bool billingProcessed = false;

    // 1. Payment Due in 3 Days (Advance Notice)
    if (doc.containsKey("payment_due_3days")) {
        for (JsonObject item : doc["payment_due_3days"].as<JsonArray>()) {
            String msg = "RYC Reminder: Dear " + item["tenant_name"].as<String>() + 
                        ", your rent of PHP " + item["monthly_rent"].as<String>() + 
                        " for unit " + item["unit_no"].as<String>() + 
                        " is due in 3 days (" + item["due_date"].as<String>() + "). Please prepare payment.";
            addToSMSQueue(item["contact_no"], msg, item["email"], "Payment Due 3 Days", -1);
            billingProcessed = true;
        }
    }

    // 2. Payment Due Today
    if (doc.containsKey("payment_due_today")) {
        for (JsonObject item : doc["payment_due_today"].as<JsonArray>()) {
            String msg = "RYC Payment Due: Dear " + item["tenant_name"].as<String>() + 
                        ", your rent of PHP " + item["monthly_rent"].as<String>() + 
                        " for unit " + item["unit_no"].as<String>() + 
                        " is due today. Please settle promptly to avoid penalties.";
            addToSMSQueue(item["contact_no"], msg, item["email"], "Payment Due", -1);
            billingProcessed = true;
        }
    }
    
    // 3. Billing Period in 3 Days (Advance Notice)
    if (doc.containsKey("billing_period_3days")) {
        for (JsonObject item : doc["billing_period_3days"].as<JsonArray>()) {
            String msg = "RYC Notice: Dear " + item["tenant_name"].as<String>() + 
                        ", your payment for unit " + item["unit_no"].as<String>() + 
                        " is due in 3 days. Next billing will be scheduled for " + 
                        item["next_month_year"].as<String>() + ". Thank you.";
            addToSMSQueue(item["contact_no"], msg, item["email"], "Billing Period 3 Days", -1);
            billingProcessed = true;
        }
    }

    // 4. Billing Period Today (Next Month Notification)
    if (doc.containsKey("billing_period_today")) {
        for (JsonObject item : doc["billing_period_today"].as<JsonArray>()) {
            String msg = "RYC Notice: Dear " + item["tenant_name"].as<String>() + 
                        ", your next billing for unit " + item["unit_no"].as<String>() + 
                        " is scheduled for " + item["next_month_year"].as<String>() + ". Thank you.";
            addToSMSQueue(item["contact_no"], msg, item["email"], "Next Billing Notice", -1);
            billingProcessed = true;
        }
    }
    
// 5. Overdue Payment Reminders
    if (doc.containsKey("overdue_reminders")) {
        for (JsonObject item : doc["overdue_reminders"].as<JsonArray>()) {
            String msg = "RYC Reminder: Your payment for " + item["overdue_month"].as<String>() + 
                        " (Unit " + item["unit_no"].as<String>() + ") is " + 
                        item["days_overdue"].as<String>() + " days overdue. Please settle immediately.";
            addToSMSQueue(item["contact_no"], msg, item["email"], "Overdue Reminder", -1);
            billingProcessed = true;
        }
    }
    
    // 6. Card Deactivations (3 months unpaid)
    if (doc.containsKey("card_deactivations")) {
        for (JsonObject item : doc["card_deactivations"].as<JsonArray>()) {
            String msg = "RYC ALERT: RFID card for Unit " + item["unit_no"].as<String>() + 
                        " has been deactivated due to unpaid rent (" + 
                        item["unpaid_months"].as<String>() + "). Settle balance to reactivate.";
            addToSMSQueue(item["contact_no"], msg, item["email"], "Card Deactivated", -1);
            
            String adminMsg = "RYC: Card deactivated for Unit " + item["unit_no"].as<String>() + 
                            " (" + item["tenant_name"].as<String>() + ") - " ;
            addToSMSQueue(adminPhone, adminMsg, "", "Admin Alert", -1);
            billingProcessed = true;
        }
    }
    
    if (billingProcessed) {
        lastBillingDateCheck = currentDate;
    }
}

// --- Utility Functions ---

String sanitizeStringForSMS(String input) {
  String sanitized = "";
  for (int i = 0; i < input.length(); i++) {
    char c = input.charAt(i);
    if (isAscii(c) && (isalnum(c) || c == ' ' || c == '.' || c == ',' || c == ':' || c == ';' || c == '!' || c == '?' || c == '\'' || c == '"' || c == '(' || c == ')' || c == '+' || c == '-' || c == '/' || c == '=' || c == '|' || c == '@')) {
      sanitized += c;
    }
  }
  return sanitized;
}

void testDatabaseConnection_Fast() {
  String response = performHTTPRequest("action=test_connection");
  if (!response.isEmpty()) Serial.println("Database connection success.");
  else Serial.println("Database connection failed.");
}

void getLastRecordIds_Fast() {
  String response = performHTTPRequest("action=get_last_ids");
  if (!response.isEmpty()) {
    DynamicJsonDocument doc(512);
    if (deserializeJson(doc, response) == DeserializationError::Ok) {
      lastVisitationId = doc["last_visitation_id"] | 0;
      lastReservationId = doc["last_reservation_id"] | 0;
      Serial.println("Retrieved Record IDs: Visitations=" + String(lastVisitationId) + ", Reservations=" + String(lastReservationId));
    }
  }
}

void logNotificationToDatabase_Fast(String email, String message, String messageType) {
  String postData = "action=log_notification&email=" + urlEncode(email) + "&message=" + urlEncode(message) + "&type=" + urlEncode(messageType);
  performHTTPRequest(postData);
}

String urlEncode(String str) {
  String encodedString = "";
  char c, code0, code1;
  for (int i = 0; i < str.length(); i++) {
    c = str.charAt(i);
    if (c == ' ') { encodedString += '+'; }
    else if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') { encodedString += c; }
    else {
      code1 = (c & 0xf) + '0'; if ((c & 0xf) > 9) code1 = (c & 0xf) - 10 + 'A';
      c = (c >> 4) & 0xf;
      code0 = c + '0'; if (c > 9) code0 = c - 10 + 'A';
      encodedString += '%'; encodedString += code0; encodedString += code1;
    }
  }
  return encodedString;
}

void updateExpiredContract_Fast(String contractId, String emailAccount) {
  String postData = "action=update_expired_contract&contract_id=" + contractId + "&email_account=" + urlEncode(emailAccount);
  performHTTPRequest(postData);
}

String getCurrentDate() {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo)) { return ""; }
  char dateString[11];
  strftime(dateString, sizeof(dateString), "%Y-%m-%d", &timeinfo);
  return String(dateString);
}

String getCurrentDateTime() {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo)) { return "Unknown Time"; }
  char dateTimeString[20];
  strftime(dateTimeString, sizeof(dateTimeString), "%Y-%m-%d %H:%M:%S", &timeinfo);
  return String(dateTimeString);
}
