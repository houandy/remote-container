#include <Arduino.h>
#include <IRremoteESP8266.h>
#include <IRrecv.h>
#include <IRsend.h>
#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <PubSubClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <user_interface.h>
#include <EEPROM.h>

// ===================== 配置常量 =====================
// AP配网配置
#define AP_SSID_PREFIX "ESP-IR-"
#define AP_PASSWORD     "12345678"
#define AP_PORT         80
// 配置存储地址
#define CONFIG_ADDR     0
#define CONFIG_VERSION  1
// 功耗控制配置（核心）
#define ACTIVE_TIMEOUT_TV_SETTOP  1800000  // 电视/机顶盒普通操作：30分钟
#define ACTIVE_TIMEOUT_SHUTDOWN   300000   // 关机操作：5分钟
#define ACTIVE_TIMEOUT_LEARN      300000   // 学习模式：5分钟
#define ACTIVE_TIMEOUT_OTHER      10000    // 其他设备：10秒
#define IDLE_TIMEOUT              10000    // 基础空闲超时
#define SLEEP_MODE                WIFI_LIGHT_SLEEP

// ===================== 配置结构体 =====================
typedef struct {
  uint8_t version;
  char wifi_ssid[32];
  char wifi_pwd[64];
  char mqtt_broker[32];
  uint16_t mqtt_port;
  char esp_id[16];
  char mqtt_user[16];
  char mqtt_pwd[32];
  char ca_cert[1024];
} DeviceConfig;

// ===================== 全局变量 =====================
// 红外模块
IRrecv irrecv(14);  // D5
IRsend irsend(12);  // D6
decode_results irResults;
// 网络模块
WiFiClientSecure wifiClient;
PubSubClient mqttClient(wifiClient);
ESP8266WebServer apServer(AP_PORT);
// 配置相关
DeviceConfig deviceConfig;
bool configValid = false;
// 功耗控制（核心）
unsigned long lastActiveTime = 0;
bool isActive = false;
bool isShutdownMode = false;
bool isLearnMode = false;
String current_device_type = "other";
// 指令缓存
String currentCmdId = "";

// ===================== 配置存储函数 =====================
// 从EEPROM读取配置
bool loadConfig() {
  EEPROM.begin(sizeof(DeviceConfig));
  EEPROM.get(CONFIG_ADDR, deviceConfig);
  EEPROM.end();

  if (deviceConfig.version != CONFIG_VERSION || strlen(deviceConfig.wifi_ssid) == 0) {
    Serial.println("配置无效/未初始化，进入AP配网模式");
    return false;
  }

  Serial.println("配置加载成功：");
  Serial.print("WiFi SSID: "); Serial.println(deviceConfig.wifi_ssid);
  Serial.print("MQTT Broker: "); Serial.println(deviceConfig.mqtt_broker);
  Serial.print("ESP ID: "); Serial.println(deviceConfig.esp_id);
  return true;
}

// 保存配置到EEPROM
void saveConfig() {
  deviceConfig.version = CONFIG_VERSION;
  EEPROM.begin(sizeof(DeviceConfig));
  EEPROM.put(CONFIG_ADDR, deviceConfig);
  EEPROM.commit();
  EEPROM.end();
  Serial.println("配置已保存到EEPROM");
}

// ===================== AP配网函数 =====================
// 启动AP配网
void startAPConfig() {
  String apSsid = AP_SSID_PREFIX + String(ESP.getChipId(), HEX);
  WiFi.mode(WIFI_AP);
  WiFi.softAP(apSsid.c_str(), AP_PASSWORD);
  IPAddress apIp = WiFi.softAPIP();
  
  Serial.println("=================== AP配网模式 ===================");
  Serial.print("AP热点名称："); Serial.println(apSsid);
  Serial.print("AP密码："); Serial.println(AP_PASSWORD);
  Serial.print("配置地址："); Serial.println(apIp);
  Serial.println("================================================");

  apServer.on("/", handleAPIndex);
  apServer.on("/save", handleSaveConfig);
  apServer.begin();
  Serial.println("AP配网服务器启动成功");
}

// AP配网首页
void handleAPIndex() {
  String html = "<!DOCTYPE html><html><head><meta charset='UTF-8'>";
  html += "<title>ESP红外终端配置</title>";
  html += "<style>body{max-width:500px;margin:0 auto;padding:20px;font-family:Arial;}";
  html += ".form-group{margin:15px 0;}label{display:block;margin-bottom:5px;}";
  html += "input{width:100%;padding:8px;box-sizing:border-box;}";
  html += ".btn{background:#007bff;color:white;border:none;padding:10px 20px;cursor:pointer;margin-top:20px;}</style></head>";
  html += "<body><h1>ESP红外终端配置</h1>";
  html += "<form action='/save' method='POST'>";
  
  // WiFi配置
  html += "<div class='form-group'><label>WiFi名称(SSID)：</label>";
  html += "<input type='text' name='wifi_ssid' required></div>";
  html += "<div class='form-group'><label>WiFi密码：</label>";
  html += "<input type='password' name='wifi_pwd'></div>";
  
  // MQTT配置
  html += "<div class='form-group'><label>MQTT服务器IP：</label>";
  html += "<input type='text' name='mqtt_broker' required></div>";
  html += "<div class='form-group'><label>MQTT端口：</label>";
  html += "<input type='number' name='mqtt_port' value='8883' required></div>";
  
  // 设备配置
  html += "<div class='form-group'><label>ESP设备ID：</label>";
  html += "<input type='text' name='esp_id' required placeholder='如：esp_tv_001'></div>";
  html += "<div class='form-group'><label>MQTT用户名：</label>";
  html += "<input type='text' name='mqtt_user' required></div>";
  html += "<div class='form-group'><label>MQTT密码：</label>";
  html += "<input type='password' name='mqtt_pwd' required></div>";
  
  // CA证书
  html += "<div class='form-group'><label>CA证书（可选）：</label>";
  html += "<textarea name='ca_cert' rows='10' style='width:100%;box-sizing:border-box;'></textarea></div>";
  
  html += "<button type='submit' class='btn'>保存配置并重启</button>";
  html += "</form></body></html>";
  
  apServer.send(200, "text/html", html);
}

// 保存AP配置
void handleSaveConfig() {
  strncpy(deviceConfig.wifi_ssid, apServer.arg("wifi_ssid").c_str(), 31);
  strncpy(deviceConfig.wifi_pwd, apServer.arg("wifi_pwd").c_str(), 63);
  strncpy(deviceConfig.mqtt_broker, apServer.arg("mqtt_broker").c_str(), 31);
  deviceConfig.mqtt_port = apServer.arg("mqtt_port").toInt();
  strncpy(deviceConfig.esp_id, apServer.arg("esp_id").c_str(), 15);
  strncpy(deviceConfig.mqtt_user, apServer.arg("mqtt_user").c_str(), 15);
  strncpy(deviceConfig.mqtt_pwd, apServer.arg("mqtt_pwd").c_str(), 31);
  strncpy(deviceConfig.ca_cert, apServer.arg("ca_cert").c_str(), 1023);

  saveConfig();
  
  String html = "<html><body><h1>配置保存成功！</h1>";
  html += "<p>ESP将重启并连接WiFi，请等待...</p>";
  html += "</body></html>";
  apServer.send(200, "text/html", html);
  
  delay(2000);
  ESP.restart();
}

// ===================== 功耗控制核心函数 =====================
/**
 * @brief 更新活跃状态（核心：每次操作刷新计时器）
 * @param active 是否活跃
 * @param isShutdown 是否是关机指令
 * @param isLearn 是否是学习模式
 * @param device_type 操作对象（tv/settop/air/other）
 */
void updateActiveStatus(bool active, bool isShutdown, bool isLearn, String device_type) {
  isActive = active;
  current_device_type = device_type;
  isShutdownMode = isShutdown;
  isLearnMode = isLearn;

  // 核心：每次操作都刷新计时器（重置为当前时间）
  lastActiveTime = millis();

  // 调试信息
  Serial.print("【功耗策略更新】");
  if (isLearnMode) {
    Serial.println("学习模式 → 5分钟活跃（计时器已刷新）");
  } else if (isShutdownMode) {
    Serial.println("关机操作 → 5分钟活跃（计时器已刷新）");
  } else if (device_type == "tv" || device_type == "settop") {
    Serial.println("电视/机顶盒普通操作 → 30分钟活跃（计时器已刷新）");
  } else {
    Serial.println("其他设备操作 → 10秒活跃（计时器已刷新）");
  }
}

/**
 * @brief 检查空闲超时（精准策略）
 */
void checkIdleTimeout() {
  if (!isActive) return;

  unsigned long currentTime = millis();
  unsigned long elapsedTime = currentTime - lastActiveTime;
  unsigned long timeout = 0;

  // 动态选择超时阈值
  if (isLearnMode) {
    timeout = ACTIVE_TIMEOUT_LEARN;
  } else if (isShutdownMode) {
    timeout = ACTIVE_TIMEOUT_SHUTDOWN;
  } else if (current_device_type == "tv" || current_device_type == "settop") {
    timeout = ACTIVE_TIMEOUT_TV_SETTOP;
  } else {
    timeout = ACTIVE_TIMEOUT_OTHER;
  }

  // 超时判断
  if (elapsedTime >= timeout) {
    Serial.print("【功耗策略】超时（已活跃");
    Serial.print(elapsedTime / 1000);
    Serial.print("秒，阈值");
    Serial.print(timeout / 1000);
    Serial.println("秒）→ 进入Light Sleep模式");

    // 重置所有标记
    isShutdownMode = false;
    isLearnMode = false;
    current_device_type = "other";

    enterSleepMode();
  }
}

// ===================== MQTT回调函数 =====================
void onMqttMessage(char* topic, byte* payload, unsigned int length) {
  String payloadStr = "";
  for (unsigned int i = 0; i < length; i++) {
    payloadStr += (char)payload[i];
  }
  
  Serial.print("收到MQTT指令：");
  Serial.println(payloadStr);

  StaticJsonDocument<384> doc;
  DeserializationError error = deserializeJson(doc, payloadStr);
  if (error) {
    Serial.print("解析指令失败：");
    Serial.println(error.c_str());
    return;
  }

  // 解析核心参数（控制中心统一下发）
  currentCmdId = doc["cmd_id"].as<String>();
  String cmd = doc["cmd"].as<String>();
  String device_type = doc["device_type"].as<String>();
  String cmd_type = doc["cmd_type"].as<String>();

  // 判断模式标记
  bool isShutdown = (cmd_type == "shutdown");
  bool isLearn = cmd.startsWith("learn,");

  // 核心：更新活跃状态，每次操作刷新计时器
  updateActiveStatus(true, isShutdown, isLearn, device_type);

  // 执行指令
  if (cmd.startsWith("learn,")) {
    int keyIndex = cmd.substring(6).toInt();
    learnIRCode(keyIndex);
  } else if (cmd.startsWith("send,")) {
    int keyIndex = cmd.substring(6).toInt();
    sendIRCode(keyIndex);
  } else if (cmd == "sleep") {
    enterSleepMode();
  } else if (cmd.startsWith("macro,")) {
    String macroCmd = cmd.substring(6);
    executeMacroCommand(macroCmd);
  }
}

// ===================== 红外操作函数 =====================
// 学习红外码
void learnIRCode(int keyIndex) {
  Serial.print("开始学习红外码，索引：");
  Serial.println(keyIndex);

  unsigned long startTime = millis();
  uint64_t irCode = 0;
  String protocol = "NEC";

  while (millis() - startTime < 5000) {
    if (irrecv.decode(&irResults)) {
      irCode = irResults.value;
      switch (irResults.decode_type) {
        case NEC:  protocol = "NEC";  break;
        case RC5:  protocol = "RC5";  break;
        case SONY: protocol = "SONY"; break;
        case RC6:  protocol = "RC6";  break;
        default:   protocol = "UNKNOWN"; break;
      }
      irrecv.resume();
      break;
    }
    delay(100);
    // 保持活跃
    updateActiveStatus(true, false, true, current_device_type);
  }

  // 上报结果
  if (irCode != 0) {
    Serial.print("学习成功：0x");
    Serial.println(String(irCode, HEX));
    String payload = String("{\"cmd_id\":\"") + currentCmdId + "\",\"status\":\"success\",\"ir_code\":\"" + 
                     String(irCode, HEX) + "\",\"protocol\":\"" + protocol + "\"}";
    publishESPResponse(payload);
  } else {
    Serial.println("学习失败：未检测到红外信号");
    String payload = String("{\"cmd_id\":\"") + currentCmdId + "\",\"status\":\"failed\"}";
    publishESPResponse(payload);
  }
  
  publishESPStatus("active");
}

// 发射红外码
void sendIRCode(int keyIndex) {
  Serial.print("发射红外码，索引：");
  Serial.println(keyIndex);

  String url = "http://" + String(deviceConfig.mqtt_broker) + ":5000/api/get_ir_code?esp_id=" + 
               String(deviceConfig.esp_id) + "&key_index=" + String(keyIndex);

  WiFiClient client;
  HTTPClient http;
  http.begin(client, url);

  int httpCode = http.GET();
  if (httpCode == HTTP_CODE_OK) {
    String response = http.getString();
    StaticJsonDocument<256> doc;
    DeserializationError error = deserializeJson(doc, response);
    
    if (!error && doc["status"] == "ok") {
      String irCode = doc["ir_code"].as<String>();
      String protocol = doc["protocol"].as<String>();
      uint64_t code = strtoul(irCode.c_str(), NULL, 16);

      // 按协议发射
      if (protocol == "NEC")  irsend.sendNEC(code, 32);
      if (protocol == "RC5")  irsend.sendRC5(code, 14);
      if (protocol == "SONY") irsend.sendSony(code, 12);
      if (protocol == "RC6")  irsend.sendRC6(code, 24);
      if (protocol == "UNKNOWN") irsend.sendNEC(code, 32);

      Serial.print("发射成功：0x");
      Serial.println(irCode);
      String payload = String("{\"cmd_id\":\"") + currentCmdId + "\",\"status\":\"success\"}";
      publishESPResponse(payload);
    } else {
      Serial.println("获取红外码失败");
      String payload = String("{\"cmd_id\":\"") + currentCmdId + "\",\"status\":\"failed\"}";
      publishESPResponse(payload);
    }
  } else {
    Serial.print("HTTP请求失败，错误码：");
    Serial.println(httpCode);
    String payload = String("{\"cmd_id\":\"") + currentCmdId + "\",\"status\":\"failed\"}";
    publishESPResponse(payload);
  }

  http.end();
  publishESPStatus("active");
}

// 执行宏指令
void executeMacroCommand(String macroCmd) {
  Serial.print("执行宏指令：");
  Serial.println(macroCmd);

  int start = 0;
  int end = macroCmd.indexOf(';');
  while (end != -1) {
    String cmd = macroCmd.substring(start, end);
    executeSingleMacro(cmd);
    start = end + 1;
    end = macroCmd.indexOf(';', start);
  }

  String cmd = macroCmd.substring(start);
  executeSingleMacro(cmd);

  String payload = String("{\"cmd_id\":\"") + currentCmdId + "\",\"status\":\"success\"}";
  publishESPResponse(payload);
  publishESPStatus("active");
}

void executeSingleMacro(String cmd) {
  cmd.trim();
  if (cmd.startsWith("send,")) {
    int index = cmd.substring(5).toInt();
    sendIRCode(index);
    delay(100);
  } else if (cmd.startsWith("delay,")) {
    int ms = cmd.substring(6).toInt();
    delay(ms);
  } else if (cmd.startsWith("learn,")) {
    int index = cmd.substring(6).toInt();
    learnIRCode(index);
  }
}

// ===================== 网络初始化函数 =====================
// WiFi初始化
void initWiFi() {
  Serial.print("连接WiFi：");
  Serial.println(deviceConfig.wifi_ssid);

  WiFi.mode(WIFI_STA);
  WiFi.persistent(true);
  WiFi.setAutoReconnect(true);
  WiFi.begin(deviceConfig.wifi_ssid, deviceConfig.wifi_pwd);

  int retry = 0;
  while (WiFi.status() != WL_CONNECTED && retry < 30) {
    delay(500);
    Serial.print(".");
    retry++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\nWiFi连接成功！");
    Serial.print("IP地址：");
    Serial.println(WiFi.localIP().toString());
  } else {
    Serial.println("\nWiFi连接失败，进入AP配网模式");
    startAPConfig();
    while (true) {
      apServer.handleClient();
      delay(100);
    }
  }
}

// MQTT初始化
void initMQTT() {
  if (strlen(deviceConfig.ca_cert) > 0) {
    wifiClient.setCACert(deviceConfig.ca_cert);
  }

  mqttClient.setServer(deviceConfig.mqtt_broker, deviceConfig.mqtt_port);
  mqttClient.setCallback(onMqttMessage);
  mqttClient.setBufferSize(1024);

  reconnectMQTT();
}

// MQTT重连
void reconnectMQTT() {
  while (!mqttClient.connected()) {
    Serial.print("连接MQTT服务器：");
    Serial.println(deviceConfig.mqtt_broker);

    if (mqttClient.connect(deviceConfig.esp_id, deviceConfig.mqtt_user, deviceConfig.mqtt_pwd)) {
      Serial.println("MQTT连接成功（加密）");
      String cmdTopic = "esp/" + String(deviceConfig.esp_id) + "/cmd";
      mqttClient.subscribe(cmdTopic.c_str());
      publishESPStatus("active");
    } else {
      Serial.print("MQTT连接失败，错误码：");
      Serial.println(mqttClient.state());
      delay(5000);
    }
  }
}

// ===================== 休眠与发布函数 =====================
// 进入Light Sleep模式
void enterSleepMode() {
  Serial.println("进入Light Sleep模式，等待WiFi唤醒...");
  publishESPStatus("sleep");
  delay(100);

  irrecv.disableIRIn();
  digitalWrite(LED_BUILTIN, HIGH);

  wifi_set_sleep_type(SLEEP_MODE);
  wifi_set_listen_interval(500);
  ESP.deepSleep(0, WAKE_RF_DEFAULT);
  delay(1000);
}

// 发布ESP状态
void publishESPStatus(String status) {
  String topic = "esp/" + String(deviceConfig.esp_id) + "/status";
  mqttClient.publish(topic.c_str(), status.c_str(), true);
}

// 发布指令响应
void publishESPResponse(String payload) {
  String topic = "esp/" + String(deviceConfig.esp_id) + "/response";
  mqttClient.publish(topic.c_str(), payload.c_str(), true);
}

// ===================== 主函数 =====================
void setup() {
  Serial.begin(115200);
  delay(100);
  Serial.println("\n=== ESP红外终端启动 ===");

  // 初始化红外模块
  irrecv.enableIRIn();
  irsend.begin();

  // 加载配置
  configValid = loadConfig();
  if (!configValid) {
    startAPConfig();
    while (true) {
      apServer.handleClient();
      delay(100);
    }
  }

  // 初始化网络
  initWiFi();
  initMQTT();

  // 初始化功耗状态
  lastActiveTime = millis();
  isActive = true;
  publishESPStatus("active");
}

void loop() {
  // AP配网模式
  if (!configValid) {
    apServer.handleClient();
    delay(100);
    return;
  }

  // 保持MQTT连接
  if (!mqttClient.connected()) {
    reconnectMQTT();
  }
  mqttClient.loop();

  // 功耗控制
  checkIdleTimeout();

  // 红外接收
  if (isActive && irrecv.decode(&irResults)) {
    irrecv.resume();
  }

  delay(10);
}
