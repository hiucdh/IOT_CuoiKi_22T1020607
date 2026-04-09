#if defined(ESP8266)
#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#elif defined(ESP32)
#include <WiFi.h>
#include <HTTPClient.h>
#endif
#include <ArduinoJson.h>
#include <PubSubClient.h>
#include <U8g2lib.h>
#include <WiFiClientSecure.h>
#include <Wire.h>
#include <DHT.h> // Cảm biến nhiệt độ, độ ẩm

#if defined(ESP32)

#define DHTPIN 15          // Chân nối DHT22 (Nhiệt độ & Độ ẩm chuồng trại)
#define DHTTYPE DHT22
#define GAS_PIN 34         // Chân Analog đọc nồng độ khí (Amoniac/NH3) mô phỏng bằng Biến trở
#define FAN_PIN 12         // Chân điều khiển Quạt thông gió (Dùng LED đỏ mô phỏng)
#define LAMP_PIN 14        // Chân điều khiển Đèn sưởi (Dùng LED xanh mô phỏng)

// Dùng cấu hình giả lập I2C mềm trên đúng 2 chân D1 D2 (GPIO 5, 4) của NodeMCU
U8G2_SSD1306_128X64_NONAME_F_SW_I2C display(U8G2_R0, /* clock=*/5, /* data=*/4, /* reset=*/U8X8_PIN_NONE);

#else
// Cấu hình tương thích cho ESP8266
#define DHTPIN 14
#define DHTTYPE DHT22
#define GAS_PIN A0
#define FAN_PIN 12
#define LAMP_PIN 13
U8G2_SSD1306_128X64_NONAME_F_HW_I2C display(U8G2_R0, U8X8_PIN_NONE);
#endif

// Khởi tạo cảm biến DHT
DHT dht(DHTPIN, DHTTYPE);

WiFiClientSecure espClient;
PubSubClient client(espClient);

// --- Cấu hình WiFi cho Wokwi & MQTT HiveMQ ---
const char *ssid = "Wokwi-GUEST";
const char *password = "";
const char *mqtt_server = "a7d304decd5746a081095148094f52ce.s1.eu.hivemq.cloud";
const char *mqtt_user = "hihihehe";
const char *mqtt_pass = "Hieu@123456";
const int mqtt_port = 8883;

unsigned long lastMsg = 0;
bool isAutoMode = true; // Chế độ mặc định: Tự động

void showOLED(String text1, String text2 = "") {
  display.clearBuffer();
  display.setFont(u8g2_font_ncenB08_tr);
  display.drawStr(5, 25, text1.c_str());
  if (text2 != "") {
    display.drawStr(5, 50, text2.c_str());
  }
  display.sendBuffer();
}

void setup_wifi() {
  delay(10);
  Serial.println("\nDang ket noi WiFi...");
  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWiFi connected");
  showOLED("WiFi: Connected", WiFi.localIP().toString());
}

void callback(char *topic, byte *payload, unsigned int length) {
  String msg = "";
  for (int i = 0; i < length; i++)
    msg += (char)payload[i];

  Serial.println("Topic: " + String(topic) + " | Message: " + msg);

  // Điều khiển chế độ
  if (String(topic) == "/farm/mode") {
    if (msg == "AUTO") {
      isAutoMode = true;
      Serial.println("Chuyen trang thai: AUTO");
    } else if (msg == "MANUAL") {
      isAutoMode = false;
      Serial.println("Chuyen trang thai: MANUAL");
    }
  } 
  // Điều khiển thủ công nếu đang ở MANUAL
  else if (!isAutoMode) {
    if (String(topic) == "/farm/fan") {
      if (msg == "ON") digitalWrite(FAN_PIN, HIGH);
      else if (msg == "OFF") digitalWrite(FAN_PIN, LOW);
    } else if (String(topic) == "/farm/lamp") {
      if (msg == "ON") digitalWrite(LAMP_PIN, HIGH);
      else if (msg == "OFF") digitalWrite(LAMP_PIN, LOW);
    }
  }
}

void reconnect() {
  while (!client.connected()) {
    Serial.print("Attempting MQTT connection...");
    String clientId = "ESP32FarmClient-";
    clientId += String(random(0xffff), HEX);

    if (client.connect(clientId.c_str(), mqtt_user, mqtt_pass)) {
      Serial.println("connected");
      // Đăng ký nhận lệnh từ các topic
      client.subscribe("/farm/mode");
      client.subscribe("/farm/fan");
      client.subscribe("/farm/lamp");
      showOLED("MQTT: Connected");
    } else {
      Serial.print("failed, rc=");
      Serial.println(client.state());
      delay(5000);
    }
  }
}

void setup() {
  Serial.begin(115200);

  pinMode(FAN_PIN, OUTPUT);
  pinMode(LAMP_PIN, OUTPUT);
  
  // Khởi tạo OLED
#if defined(ESP32)
#else
  Wire.begin(D2, D1); // ESP8266 NodeMCU dùng D2(SDA) và D1(SCL)
#endif
  display.begin();

  dht.begin();
  setup_wifi();

  espClient.setInsecure();
  client.setServer(mqtt_server, mqtt_port);
  client.setCallback(callback);
  client.setKeepAlive(120);

  showOLED("Farm Mon System", "Ready!");
}

void loop() {
  delay(10); 
  if (!client.connected())
    reconnect();
  client.loop();

  // Đọc dữ liệu môi trường mỗi 3 giây
  unsigned long now = millis();
  if (now - lastMsg > 3000) {
    lastMsg = now;
    
    float t = dht.readTemperature();
    float h = dht.readHumidity();
    int gasLevel = analogRead(GAS_PIN); // Mức khí độc mô phỏng
    
    if (isnan(t) || isnan(h)) {
      Serial.println("Loi doc cam bien DHT!");
      return;
    }

    // Publish dữ liệu
    client.publish("/farm/sensor/temp", String(t, 1).c_str());
    client.publish("/farm/sensor/hum", String(h, 1).c_str());
    client.publish("/farm/sensor/gas", String(gasLevel).c_str());
    
    // Logic điều khiển thông gió & sưởi tự động
    if (isAutoMode) {
      bool needFan = false;
      bool needLamp = false;

      // Nếu nhiệt độ > 30 độ C hoặc Nồng độ khí (đã convert qua Analog) > 2000 -> Bật quạt
      if (t > 30.0 || gasLevel > 2000) {
        needFan = true;
      }
      // Nếu nhiệt độ < 20 độ C -> Bật đèn sưởi
      if (t < 20.0) {
        needLamp = true;
      }

      digitalWrite(FAN_PIN, needFan ? HIGH : LOW);
      digitalWrite(LAMP_PIN, needLamp ? HIGH : LOW);
    }

    // Hiển thị trạng thái lên OLED
    String line1 = "T:" + String(t, 1) + "C H:" + String(h, 1) + "%";
    String line2 = "Fan:" + String(digitalRead(FAN_PIN) ? "ON" : "OFF") + " Gas:" + String(gasLevel);
    showOLED(line1, line2);
  }
}