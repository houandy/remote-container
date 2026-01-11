import json
import sqlite3
import time
import uuid
import os
from datetime import datetime
from flask import Flask, request, jsonify, send_from_directory
from flask_cors import CORS
import paho.mqtt.client as mqtt
import ssl

# ===================== 核心配置 =====================
APP = Flask(__name__, static_folder='web', static_url_path='')
CORS(APP)
DB_NAME = 'ir_remote.db'
# MQTT加密配置
MQTT_BROKER = '192.168.3.100'       # 控制中心局域网IP
MQTT_PORT = 8883                    # MQTT加密端口
MQTT_USER = 'mqtt_admin'            # MQTT管理员账号
MQTT_PASS = 'Admin@123456'          # MQTT管理员密码
MQTT_CA_CERT = './mqtt_broker/ca.crt'  # CA证书路径
# ESP设备列表（唯一账号密码）
ESP_DEVICES = {
    "esp_tv_001": {"password": "TV@888888", "active_timeout": 1800},
    "esp_stb_001": {"password": "STB@888888", "active_timeout": 1800},
    "esp_ac_001": {"password": "AC@888888", "active_timeout": 600}
}
# 全局变量：ESP活跃状态
ESP_ACTIVE_STATUS = {}

# ===================== 数据库初始化 =====================
def init_db():
    conn = sqlite3.connect(DB_NAME)
    c = conn.cursor()
    # 1. 红外码表（核心：device_type/cmd_type字段）
    c.execute('''CREATE TABLE IF NOT EXISTS ir_codes
                 (id INTEGER PRIMARY KEY AUTOINCREMENT,
                  esp_id TEXT NOT NULL,
                  key_index INTEGER NOT NULL,
                  ir_code TEXT NOT NULL,
                  key_name TEXT DEFAULT '未命名',
                  category TEXT DEFAULT '默认分类',
                  protocol TEXT DEFAULT 'NEC',
                  vendor TEXT DEFAULT '通用',
                  model TEXT DEFAULT '通用',
                  device_type TEXT DEFAULT 'other',  # tv/settop/air/other
                  cmd_type TEXT DEFAULT 'normal',    # shutdown/normal
                  create_time TEXT NOT NULL,
                  update_time TEXT NOT NULL,
                  UNIQUE(esp_id, key_index))''')
    # 2. ESP指令表
    c.execute('''CREATE TABLE IF NOT EXISTS esp_commands
                 (id INTEGER PRIMARY KEY AUTOINCREMENT,
                  cmd_id TEXT UNIQUE NOT NULL,
                  esp_id TEXT NOT NULL,
                  cmd TEXT NOT NULL,
                  status INTEGER DEFAULT 0,  # 0:待下发 1:已下发 2:成功 3:失败
                  retry_count INTEGER DEFAULT 0,
                  max_retry INTEGER DEFAULT 3,
                  create_time TEXT NOT NULL,
                  update_time TEXT NOT NULL)''')
    # 3. ESP状态表
    c.execute('''CREATE TABLE IF NOT EXISTS esp_status
                 (esp_id TEXT PRIMARY KEY NOT NULL,
                  status TEXT DEFAULT 'sleep',
                  last_active_time TEXT NOT NULL,
                  active_timeout INTEGER DEFAULT 1800)''')
    # 4. IRExt码库表
    c.execute('''CREATE TABLE IF NOT EXISTS irext_codes
                 (id INTEGER PRIMARY KEY AUTOINCREMENT,
                  vendor TEXT NOT NULL,
                  model TEXT NOT NULL,
                  key_name TEXT NOT NULL,
                  ir_code TEXT NOT NULL,
                  protocol TEXT NOT NULL,
                  device_type TEXT DEFAULT 'tv',
                  cmd_type TEXT DEFAULT 'normal',
                  UNIQUE(vendor, model, key_name))''')
    conn.commit()
    conn.close()

# ===================== MQTT客户端 =====================
mqtt_client = mqtt.Client()
mqtt_client.username_pw_set(MQTT_USER, MQTT_PASS)
# 配置SSL加密
mqtt_client.tls_set(ca_certs=MQTT_CA_CERT, certfile=None, keyfile=None,
                    cert_reqs=ssl.CERT_REQUIRED, tls_version=ssl.PROTOCOL_TLSv1_2)
mqtt_client.tls_insecure_set(False)

# MQTT连接回调
def on_mqtt_connect(client, userdata, flags, rc):
    if rc == 0:
        print("MQTT加密连接成功")
        client.subscribe("esp/+/status")
        client.subscribe("esp/+/response")
    else:
        print(f"MQTT连接失败，错误码：{rc}")

# MQTT消息回调
def on_mqtt_message(client, userdata, msg):
    topic = msg.topic
    payload = msg.payload.decode('utf-8')
    print(f"收到MQTT消息：{topic} -> {payload}")
    
    if topic.startswith("esp/") and topic.endswith("/status"):
        esp_id = topic.split("/")[1]
        handle_esp_status(esp_id, payload)
    elif topic.startswith("esp/") and topic.endswith("/response"):
        esp_id = topic.split("/")[1]
        handle_esp_response(esp_id, payload)

# 处理ESP状态上报
def handle_esp_status(esp_id, status):
    global ESP_ACTIVE_STATUS
    conn = sqlite3.connect(DB_NAME)
    c = conn.cursor()
    now = datetime.now().strftime('%Y-%m-%d %H:%M:%S')
    c.execute('''INSERT OR REPLACE INTO esp_status 
                 (esp_id, status, last_active_time, active_timeout)
                 VALUES (?, ?, ?, ?)''', 
              (esp_id, status, now, ESP_DEVICES.get(esp_id, {}).get("active_timeout", 1800)))
    conn.commit()
    conn.close()
    if status == "active":
        ESP_ACTIVE_STATUS[esp_id] = datetime.now()
    elif status == "sleep":
        ESP_ACTIVE_STATUS.pop(esp_id, None)

# 处理ESP指令响应
def handle_esp_response(esp_id, payload):
    try:
        data = json.loads(payload)
        cmd_id = data.get("cmd_id")
        status = data.get("status")
        conn = sqlite3.connect(DB_NAME)
        c = conn.cursor()
        now = datetime.now().strftime('%Y-%m-%d %H:%M:%S')
        cmd_status = 2 if status == "success" else 3
        c.execute('''UPDATE esp_commands 
                     SET status=?, update_time=? 
                     WHERE cmd_id=? AND esp_id=?''', 
                  (cmd_status, now, cmd_id, esp_id))
        conn.commit()
        conn.close()
    except Exception as e:
        print(f"解析ESP响应失败：{e}")

# 初始化MQTT
mqtt_client.on_connect = on_mqtt_connect
mqtt_client.on_message = on_mqtt_message
mqtt_client.connect(MQTT_BROKER, MQTT_PORT, 60)
mqtt_client.loop_start()

# ===================== 核心业务函数 =====================
# 发送MQTT指令（核心：携带device_type/cmd_type）
def send_mqtt_command(esp_id, cmd):
    if esp_id not in ESP_DEVICES:
        return {"status": "error", "msg": "ESP设备不存在"}
    
    # 解析指令，获取设备类型和指令类型
    device_type = "other"
    cmd_type = "normal"
    if cmd.startswith("send,"):
        key_index = cmd.split(",")[1]
        conn = sqlite3.connect(DB_NAME)
        c = conn.cursor()
        c.execute('''SELECT device_type, cmd_type FROM ir_codes 
                     WHERE esp_id=? AND key_index=?''', (esp_id, key_index))
        result = c.fetchone()
        conn.close()
        if result:
            device_type = result[0]
            cmd_type = result[1]
    
    # 生成指令ID
    cmd_id = str(uuid.uuid4())[:8]
    now = datetime.now().strftime('%Y-%m-%d %H:%M:%S')
    # 保存指令到数据库
    conn = sqlite3.connect(DB_NAME)
    c = conn.cursor()
    c.execute('''INSERT INTO esp_commands 
                 (cmd_id, esp_id, cmd, create_time, update_time)
                 VALUES (?, ?, ?, ?, ?)''', 
              (cmd_id, esp_id, cmd, now, now))
    conn.commit()
    conn.close()
    
    # 构造MQTT指令
    topic = f"esp/{esp_id}/cmd"
    payload = json.dumps({
        "cmd_id": cmd_id,
        "cmd": cmd,
        "device_type": device_type,
        "cmd_type": cmd_type
    })
    
    # 重传机制
    retry_count = 0
    max_retry = 3
    while retry_count < max_retry:
        result = mqtt_client.publish(topic, payload, qos=1)
        if result.rc == mqtt.MQTT_ERR_SUCCESS:
            handle_esp_status(esp_id, "active")
            return {"status": "ok", "msg": "指令发送成功", "cmd_id": cmd_id}
        retry_count += 1
        time.sleep(2)
    
    # 更新指令状态为失败
    conn = sqlite3.connect(DB_NAME)
    c = conn.cursor()
    c.execute('''UPDATE esp_commands 
                 SET status=3, retry_count=?, update_time=? 
                 WHERE cmd_id=?''', 
              (retry_count, now, cmd_id))
    conn.commit()
    conn.close()
    return {"status": "error", "msg": "指令发送失败，已重试3次"}

# 导入IRext码库
def import_irext_codes(vendor, model, code_list):
    conn = sqlite3.connect(DB_NAME)
    c = conn.cursor()
    now = datetime.now().strftime('%Y-%m-%d %H:%M:%S')
    for code in code_list:
        cmd_type = "shutdown" if any(keyword in code["key_name"].lower() 
                                    for keyword in ["poweroff", "关机", "关闭"]) else "normal"
        device_type = code.get("device_type", "tv")
        c.execute('''INSERT OR REPLACE INTO irext_codes
                     (vendor, model, key_name, ir_code, protocol, device_type, cmd_type)
                     VALUES (?, ?, ?, ?, ?, ?, ?)''', 
                  (vendor, model, code["key_name"], code["ir_code"], 
                   code["protocol"], device_type, cmd_type))
    conn.commit()
    conn.close()
    return {"status": "ok", "msg": f"成功导入{len(code_list)}条IRext码库数据"}

# 动态功耗检查
def check_esp_active_status():
    global ESP_ACTIVE_STATUS
    now = datetime.now()
    for esp_id, active_time in list(ESP_ACTIVE_STATUS.items()):
        timeout = ESP_DEVICES.get(esp_id, {}).get("active_timeout", 1800)
        if (now - active_time).total_seconds() > timeout:
            send_mqtt_command(esp_id, "sleep")
            ESP_ACTIVE_STATUS.pop(esp_id, None)
    APP.after_request(lambda r: (check_esp_active_status(), r)[1])

# ===================== API接口 =====================
# 静态网页入口
@APP.route('/')
def index():
    return send_from_directory(APP.static_folder, 'index.html')

# 下发红外指令
@APP.route('/api/send_command', methods=['POST'])
def api_send_command():
    data = request.form
    esp_id = data.get('esp_id')
    cmd = data.get('cmd')
    if not all([esp_id, cmd]):
        return jsonify({"status": "error", "msg": "缺少参数"})
    result = send_mqtt_command(esp_id, cmd)
    return jsonify(result)

# 红外码库管理
@APP.route('/api/manage_code', methods=['POST'])
def api_manage_code():
    data = request.form
    action = data.get('action')
    esp_id = data.get('esp_id')
    key_index = data.get('key_index')
    
    if not all([action, esp_id, key_index]):
        return jsonify({"status": "error", "msg": "缺少参数"})
    
    conn = sqlite3.connect(DB_NAME)
    c = conn.cursor()
    now = datetime.now().strftime('%Y-%m-%d %H:%M:%S')
    
    try:
        if action == "add" or action == "edit":
            ir_code = data.get('ir_code')
            key_name = data.get('key_name', '未命名')
            category = data.get('category', '默认分类')
            protocol = data.get('protocol', 'NEC')
            vendor = data.get('vendor', '通用')
            model = data.get('model', '通用')
            device_type = data.get('device_type', 'other')
            cmd_type = data.get('cmd_type', 'normal')
            
            c.execute('''INSERT OR REPLACE INTO ir_codes
                         (esp_id, key_index, ir_code, key_name, category, 
                          protocol, vendor, model, device_type, cmd_type,
                          create_time, update_time)
                         VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)''', 
                      (esp_id, key_index, ir_code, key_name, category, 
                       protocol, vendor, model, device_type, cmd_type,
                       now, now))
            msg = "码库添加成功" if action == "add" else "码库编辑成功"
        
        elif action == "delete":
            c.execute('DELETE FROM ir_codes WHERE esp_id=? AND key_index=?', 
                      (esp_id, key_index))
            msg = "码库删除成功"
        
        conn.commit()
        return jsonify({"status": "ok", "msg": msg})
    
    except Exception as e:
        conn.rollback()
        return jsonify({"status": "error", "msg": f"操作失败：{str(e)}"})
    finally:
        conn.close()

# 获取码库列表
@APP.route('/api/get_code_list', methods=['GET'])
def api_get_code_list():
    esp_id = request.args.get('esp_id')
    category = request.args.get('category', '')
    if not esp_id:
        return jsonify({"status": "error", "msg": "缺少esp_id参数"})
    
    conn = sqlite3.connect(DB_NAME)
    c = conn.cursor()
    if category:
        c.execute('''SELECT key_index, ir_code, key_name, category, protocol, 
                     vendor, model, device_type, cmd_type 
                     FROM ir_codes WHERE esp_id=? AND category=? ORDER BY key_index''', 
                  (esp_id, category))
    else:
        c.execute('''SELECT key_index, ir_code, key_name, category, protocol, 
                     vendor, model, device_type, cmd_type 
                     FROM ir_codes WHERE esp_id=? ORDER BY key_index''', (esp_id,))
    
    results = c.fetchall()
    conn.close()
    
    code_list = [{
        "key_index": r[0], "ir_code": r[1], "key_name": r[2],
        "category": r[3], "protocol": r[4], "vendor": r[5], "model": r[6],
        "device_type": r[7], "cmd_type": r[8]
    } for r in results]
    return jsonify({"status": "ok", "code_list": code_list})

# 获取单个红外码
@APP.route('/api/get_ir_code', methods=['GET'])
def api_get_ir_code():
    esp_id = request.args.get('esp_id')
    key_index = request.args.get('key_index')
    
    if not all([esp_id, key_index]):
        return jsonify({"status": "error", "msg": "缺少参数"})
    
    conn = sqlite3.connect(DB_NAME)
    c = conn.cursor()
    c.execute('''SELECT ir_code, protocol, device_type, cmd_type FROM ir_codes 
                 WHERE esp_id=? AND key_index=?''', (esp_id, key_index))
    result = c.fetchone()
    conn.close()
    
    if result:
        return jsonify({
            "status": "ok",
            "ir_code": result[0],
            "protocol": result[1],
            "device_type": result[2],
            "cmd_type": result[3]
        })
    else:
        return jsonify({"status": "error", "msg": "红外码不存在"})

# 导入IRext码库
@APP.route('/api/import_irext', methods=['POST'])
def api_import_irext():
    data = request.form
    vendor = data.get('vendor')
    model = data.get('model')
    code_list = json.loads(data.get('code_list', '[]'))
    
    if not all([vendor, model]):
        return jsonify({"status": "error", "msg": "缺少厂商/型号参数"})
    
    result = import_irext_codes(vendor, model, code_list)
    return jsonify(result)

# 获取ESP状态
@APP.route('/api/get_esp_status', methods=['GET'])
def api_get_esp_status():
    esp_id = request.args.get('esp_id')
    if not esp_id:
        conn = sqlite3.connect(DB_NAME)
        c = conn.cursor()
        c.execute('SELECT esp_id, status, last_active_time FROM esp_status')
        results = c.fetchall()
        conn.close()
        status_list = [{
            "esp_id": r[0], "status": r[1], "last_active_time": r[2]
        } for r in results]
        return jsonify({"status": "ok", "status_list": status_list})
    else:
        conn = sqlite3.connect(DB_NAME)
        c = conn.cursor()
        c.execute('SELECT status, last_active_time FROM esp_status WHERE esp_id=?', (esp_id,))
        result = c.fetchone()
        conn.close()
        if result:
            return jsonify({
                "status": "ok", 
                "esp_status": result[0], 
                "last_active_time": result[1]
            })
        else:
            return jsonify({"status": "error", "msg": "ESP设备不存在"})

# ===================== 主程序入口 =====================
if __name__ == '__main__':
    init_db()
    check_esp_active_status()
    print(f"控制中心启动成功！")
    print(f"HTTP服务：http://{MQTT_BROKER}:5000")
    print(f"MQTT加密服务：tls://{MQTT_BROKER}:{MQTT_PORT}")
    APP.run(host='0.0.0.0', port=5000, debug=True)
