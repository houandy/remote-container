// 配置
const CONTROL_CENTER_URL = 'http://192.168.3.100:5000';
let currentCodeData = {};

// 页面加载初始化
window.onload = function() {
    loadCodeList();
    loadESPStatus();
    bindEvents();
    setInterval(loadESPStatus, 30000);
};

// 绑定所有事件
function bindEvents() {
    document.getElementById('learn_btn').addEventListener('click', learnIRCode);
    document.getElementById('send_btn').addEventListener('click', sendIRCode);
    document.getElementById('save_btn').addEventListener('click', saveIRCode);
    document.getElementById('filter_btn').addEventListener('click', loadCodeList);
    document.getElementById('import_irext_btn').addEventListener('click', importIRExtCode);
    document.getElementById('refresh_status_btn').addEventListener('click', loadESPStatus);
    document.getElementById('esp_id').addEventListener('change', function() {
        loadCodeList();
        loadESPStatus();
    });
}

// 获取当前选中的ESP ID
function getCurrentESPId() {
    return document.getElementById('esp_id').value;
}

// 加载码库列表
function loadCodeList() {
    const esp_id = getCurrentESPId();
    const category = document.getElementById('category_filter').value.trim();
    let url = `${CONTROL_CENTER_URL}/api/get_code_list?esp_id=${esp_id}`;
    if (category) {
        url += `&category=${encodeURIComponent(category)}`;
    }

    fetch(url)
        .then(res => res.json())
        .then(data => {
            if (data.status === 'ok') {
                renderCodeTable(data.code_list);
            } else {
                showStatus('加载码库失败：' + data.msg, 'error');
            }
        })
        .catch(err => {
            showStatus('网络错误：加载码库失败', 'error');
            console.error(err);
        });
}

// 渲染码库表格
function renderCodeTable(codeList) {
    const tbody = document.getElementById('code_table_body');
    tbody.innerHTML = '';

    if (codeList.length === 0) {
        const tr = document.createElement('tr');
        tr.innerHTML = '<td colspan="8" style="text-align:center;">暂无码库数据</td>';
        tbody.appendChild(tr);
        return;
    }

    codeList.forEach(item => {
        // 转换显示名称
        const deviceTypeText = {
            "tv": "电视", "settop": "机顶盒", "air": "空调", "other": "其他"
        }[item.device_type] || "其他";
        const cmdTypeText = {
            "normal": "普通", "shutdown": "关机"
        }[item.cmd_type] || "普通";
        
        const tr = document.createElement('tr');
        tr.innerHTML = `
            <td>${item.key_index}</td>
            <td>${item.key_name}</td>
            <td>${item.category}</td>
            <td>${deviceTypeText}</td>
            <td>${cmdTypeText}</td>
            <td>${item.ir_code}</td>
            <td>${item.protocol}</td>
            <td>
                <button class="btn btn-small btn-success" onclick="editCode(${JSON.stringify(item)})">编辑</button>
                <button class="btn btn-small btn-danger" onclick="deleteCode(${item.key_index})">删除</button>
                <button class="btn btn-small btn-primary" onclick="sendIRCodeByIndex(${item.key_index})">发射</button>
            </td>
        `;
        tbody.appendChild(tr);
    });
}

// 学习红外码
function learnIRCode() {
    const esp_id = getCurrentESPId();
    const key_index = document.getElementById('key_index').value;
    
    showStatus('正在发送学习指令，请在5秒内按下遥控器按键...', 'info');
    
    fetch(`${CONTROL_CENTER_URL}/api/send_command`, {
        method: 'POST',
        headers: {'Content-Type': 'application/x-www-form-urlencoded'},
        body: `esp_id=${esp_id}&cmd=learn,${key_index}`
    })
    .then(res => res.json())
    .then(data => {
        if (data.status === 'ok') {
            showStatus('学习指令发送成功，等待红外信号...', 'success');
            setTimeout(() => {
                loadCodeList();
                showStatus('学习完成，已更新码库', 'success');
            }, 6000);
        } else {
            showStatus('学习指令发送失败：' + data.msg, 'error');
        }
    })
    .catch(err => {
        showStatus('网络错误：学习指令发送失败', 'error');
        console.error(err);
    });
}

// 发射红外码
function sendIRCode() {
    const key_index = document.getElementById('key_index').value;
    sendIRCodeByIndex(key_index);
}

// 按索引发射红外码
function sendIRCodeByIndex(index) {
    const esp_id = getCurrentESPId();
    
    showStatus(`正在发送发射指令，索引：${index}`, 'info');
    
    fetch(`${CONTROL_CENTER_URL}/api/send_command`, {
        method: 'POST',
        headers: {'Content-Type': 'application/x-www-form-urlencoded'},
        body: `esp_id=${esp_id}&cmd=send,${index}`
    })
    .then(res => res.json())
    .then(data => {
        if (data.status === 'ok') {
            showStatus(`发射指令发送成功，索引：${index}`, 'success');
        } else {
            showStatus('发射指令发送失败：' + data.msg, 'error');
        }
    })
    .catch(err => {
        showStatus('网络错误：发射指令发送失败', 'error');
        console.error(err);
    });
}

// 保存红外码库
function saveIRCode() {
    const esp_id = getCurrentESPId();
    const key_index = document.getElementById('key_index').value;
    const key_name = document.getElementById('key_name').value.trim() || '未命名';
    const category = document.getElementById('category').value.trim() || '默认分类';
    const device_type = document.getElementById('device_type').value;
    const cmd_type = document.getElementById('cmd_type').value;
    const ir_code = prompt('请输入红外码（16进制）：', currentCodeData.ir_code || '');
    
    if (!ir_code) return;
    
    showStatus('正在保存码库数据...', 'info');
    
    fetch(`${CONTROL_CENTER_URL}/api/manage_code`, {
        method: 'POST',
        headers: {'Content-Type': 'application/x-www-form-urlencoded'},
        body: `action=add&esp_id=${esp_id}&key_index=${key_index}&ir_code=${ir_code}&key_name=${key_name}&category=${category}&device_type=${device_type}&cmd_type=${cmd_type}`
    })
    .then(res => res.json())
    .then(data => {
        if (data.status === 'ok') {
            showStatus('码库保存成功', 'success');
            loadCodeList();
        } else {
            showStatus('码库保存失败：' + data.msg, 'error');
        }
    })
    .catch(err => {
        showStatus('网络错误：码库保存失败', 'error');
        console.error(err);
    });
}

// 编辑码库
function editCode(item) {
    currentCodeData = item;
    document.getElementById('key_index').value = item.key_index;
    document.getElementById('key_name').value = item.key_name;
    document.getElementById('category').value = item.category;
    document.getElementById('device_type').value = item.device_type;
    document.getElementById('cmd_type').value = item.cmd_type;
    showStatus(`已加载码库数据：${item.key_name}`, 'info');
}

// 删除码库
function deleteCode(key_index) {
    if (!confirm(`确定删除索引${key_index}的码库数据吗？`)) return;
    
    const esp_id = getCurrentESPId();
    
    fetch(`${CONTROL_CENTER_URL}/api/manage_code`, {
        method: 'POST',
        headers: {'Content-Type': 'application/x-www-form-urlencoded'},
        body: `action=delete&esp_id=${esp_id}&key_index=${key_index}`
    })
    .then(res => res.json())
    .then(data => {
        if (data.status === 'ok') {
            showStatus('码库删除成功', 'success');
            loadCodeList();
        } else {
            showStatus('码库删除失败：' + data.msg, 'error');
        }
    })
    .catch(err => {
        showStatus('网络错误：码库删除失败', 'error');
        console.error(err);
    });
}

// 导入IRext码库
function importIRExtCode() {
    const vendor = prompt('请输入设备厂商（如：小米）：');
    const model = prompt('请输入设备型号（如：电视4A）：');
    if (!vendor || !model) return;
    
    // 示例码库，实际可替换为IRext开源数据
    const codeList = [
        {"key_name": "电源", "ir_code": "0x00FF00FF", "protocol": "NEC", "device_type": "tv"},
        {"key_name": "音量+", "ir_code": "0x00FF01FE", "protocol": "NEC", "device_type": "tv"},
        {"key_name": "音量-", "ir_code": "0x00FF02FD", "protocol": "NEC", "device_type": "tv"},
        {"key_name": "关机", "ir_code": "0x00FF03FC", "protocol": "NEC", "device_type": "tv", "cmd_type": "shutdown"},
        {"key_name": "确认", "ir_code": "0x00FF04FB", "protocol": "NEC", "device_type": "settop"}
    ];
    
    fetch(`${CONTROL_CENTER_URL}/api/import_irext`, {
        method: 'POST',
        headers: {'Content-Type': 'application/x-www-form-urlencoded'},
        body: `vendor=${vendor}&model=${model}&code_list=${JSON.stringify(codeList)}`
    })
    .then(res => res.json())
    .then(data => {
        if (data.status === 'ok') {
            showStatus('IRext码库导入成功', 'success');
        } else {
            showStatus('IRext码库导入失败：' + data.msg, 'error');
        }
    })
    .catch(err => {
        showStatus('网络错误：IRext码库导入失败', 'error');
        console.error(err);
    });
}

// 加载ESP状态
function loadESPStatus() {
    const esp_id = getCurrentESPId();
    
    fetch(`${CONTROL_CENTER_URL}/api/get_esp_status?esp_id=${esp_id}`)
        .then(res => res.json())
        .then(data => {
            if (data.status === 'ok') {
                const statusBadge = document.getElementById('esp_status');
                statusBadge.textContent = data.esp_status || '未知';
                statusBadge.className = `status-badge ${data.esp_status || 'error'}`;
                
                fetch(`${CONTROL_CENTER_URL}/api/get_esp_status`)
                    .then(res => res.json())
                    .then(allData => {
                        if (allData.status === 'ok') {
                            renderESPStatusList(allData.status_list);
                        }
                    });
            }
        })
        .catch(err => {
            console.error('加载ESP状态失败：', err);
        });
}

// 渲染ESP状态列表
function renderESPStatusList(statusList) {
    const statusDiv = document.getElementById('esp_status_list');
    statusDiv.innerHTML = '';
    
    statusList.forEach(item => {
        const itemDiv = document.createElement('div');
        itemDiv.className = 'status-item';
        itemDiv.innerHTML = `
            <span><strong>${item.esp_id}</strong></span>
            <span>状态：${item.status} | 最后活跃：${item.last_active_time}</span>
        `;
        statusDiv.appendChild(itemDiv);
    });
}

// 显示操作状态
function showStatus(msg, type) {
    const statusEl = document.getElementById('op_status');
    statusEl.textContent = msg;
    statusEl.className = `status ${type}`;
    
    setTimeout(() => {
        statusEl.textContent = '';
        statusEl.className = 'status';
    }, 5000);
}
