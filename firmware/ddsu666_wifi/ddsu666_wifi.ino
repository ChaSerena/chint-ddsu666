#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <esp_system.h>
#include <math.h>
#include "config.h"
#include "rtu.h"
#include "page.h"
#include "sample.h"

HardwareSerial meterSerial(1);
WebServer server(80);
Preferences prefs;
uint8_t meterAddress = INITIAL_ADDRESS;
unsigned meterBaud = INITIAL_BAUD;
String csrfToken;
String lastError = "waiting_for_meter";
uint32_t nextPoll = 0, nextReconnect = 0;
float baseline = NAN;
bool nvsReady = false;

Sample samples[] = {
  {"voltage",   0x2000, VOLTAGE_RATIO, NAN, 0, false},
  {"current",   0x2002, CURRENT_RATIO, NAN, 0, false},
  {"power",     0x2004, 1000 * VOLTAGE_RATIO * CURRENT_RATIO, NAN, 0, false},
  {"reactive",  0x2006, 1000 * VOLTAGE_RATIO * CURRENT_RATIO, NAN, 0, false},
  {"pf",        0x200a, 1, NAN, 0, false},
  {"frequency", 0x200e, 1, NAN, 0, false},
  {"import",    0x4000, ENERGY_RATIO, NAN, 0, false},
  {"export",    0x400a, ENERGY_RATIO, NAN, 0, false},
};
constexpr size_t SAMPLE_COUNT = sizeof(samples) / sizeof(samples[0]);
size_t pollIndex = 0;

bool baudAllowed(unsigned b) { return b == 1200 || b == 2400 || b == 4800 || b == 9600; }
void openMeter() {
  meterSerial.end();
  meterSerial.begin(meterBaud, SERIAL_FORMAT, RS485_RX, RS485_TX);
  if (RS485_DE >= 0) digitalWrite(RS485_DE, LOW);
}
void invalidateSamples() {
  for (auto &s : samples) { s.ok = false; s.value = NAN; }
  pollIndex = 0; nextPoll = millis();
}
bool saveConnection() {
  if (!nvsReady) return false;
  // One packed NVS value avoids a partially saved address/baud pair.
  uint32_t connection = (meterBaud << 8) | meterAddress;
  return prefs.putUInt("connection", connection) == sizeof(connection);
}

// Exactly one request at a time. No automatic retry of destructive writes.
bool exchange(const uint8_t *tx, size_t txLen, uint8_t *rx, size_t &rxLen) {
  const uint32_t silentMs = (44000UL + meterBaud - 1) / meterBaud + 1;
  delay(silentMs); // >= 3.5 serial characters, including low baud rates
  while (meterSerial.available()) meterSerial.read();
  if (RS485_DE >= 0) digitalWrite(RS485_DE, HIGH);
  delayMicroseconds(30);
  meterSerial.write(tx, txLen);
  meterSerial.flush(true); // Wait TX only; do not erase a quick reply.
  if (RS485_DE >= 0) digitalWrite(RS485_DE, LOW);

  rxLen = 0;
  size_t expected = 0;
  uint32_t started = millis(), lastByte = started;
  while (millis() - started < 500) {
    while (meterSerial.available()) {
      int b = meterSerial.read();
      if (rxLen >= 64) { lastError = "response_too_long"; return false; }
      rx[rxLen++] = uint8_t(b); lastByte = millis();
      if (rxLen == 2 && (rx[1] & 0x80)) expected = 5;
      else if (rxLen == 2 && rx[1] == 0x10) expected = 8;
      else if (rxLen == 3 && rx[1] == 3) expected = 5 + rx[2];
    }
    if (expected && rxLen >= expected) break;
    if (rxLen && millis() - lastByte > silentMs + 5) break;
    delay(1);
  }
  if (!rxLen) { lastError = "timeout"; return false; }
  if (!rtu::valid(rx, rxLen)) { lastError = "bad_crc_or_incomplete_frame"; return false; }
  if (rx[0] != tx[0]) { lastError = "wrong_slave_address"; return false; }
  if (rx[1] == uint8_t(tx[1] | 0x80) && rxLen == 5) {
    lastError = "modbus_exception_" + String(rx[2]); return false;
  }
  return true;
}
bool readWords(uint16_t reg, uint16_t count, uint8_t *data) {
  if (count < 1 || count > 2) return false;
  uint8_t tx[8], rx[64]; size_t n;
  rtu::readFrame(tx, meterAddress, reg, count);
  if (!exchange(tx, sizeof(tx), rx, n)) return false;
  if (!rtu::readReply(rx, n, meterAddress, count)) { lastError = "invalid_read_reply"; return false; }
  memcpy(data, rx + 3, count * 2); lastError = "ok"; return true;
}
bool readWord(uint16_t reg, uint16_t &value) {
  uint8_t data[2];
  if (!readWords(reg, 1, data)) return false;
  value = rtu::word(data); return true;
}
bool writeWord(uint16_t reg, uint16_t value) {
  if (!METER_WRITES_ENABLED || (reg != 0x0002 && reg != 0x0006 && reg != 0x000c)) {
    lastError = "write_disabled_or_register_denied"; return false;
  }
  uint8_t tx[11], rx[64]; size_t n;
  rtu::writeFrame(tx, meterAddress, reg, value);
  if (!exchange(tx, sizeof(tx), rx, n)) return false;
  if (!rtu::writeReply(rx, n, meterAddress, reg)) { lastError = "invalid_write_reply"; return false; }
  lastError = "write_acknowledged"; return true;
}
bool fresh(const Sample &s) { return s.ok && millis() - s.at < 10000; }
bool pollSample(size_t index) {
  auto &s = samples[index]; uint8_t data[4];
  if (!readWords(s.reg, 2, data)) { s.ok = false; return false; }
  float f = rtu::fp32(data, SWAP_FLOAT_WORDS) * s.scale;
  bool valid = isfinite(f);
  if (index == 0 || index == 1 || index == 6 || index == 7) valid &= f >= 0;
  if (index == 4) valid &= f >= -1.001f && f <= 1.001f;
  if (!valid) { s.ok = false; lastError = "invalid_float_check_word_order"; return false; }
  s.value = f; s.at = millis(); s.ok = true;
  return true;
}

bool authorize(bool mutation = false) {
  if (!server.authenticate(WEB_USER, WEB_PASSWORD)) {
    server.requestAuthentication(BASIC_AUTH, "DDSU666"); return false;
  }
  server.sendHeader("Cache-Control", "no-store");
  if (mutation && server.header("X-CSRF-Token") != csrfToken) {
    server.send(403, "text/plain; charset=utf-8", "请求令牌无效，请刷新网页。"); return false;
  }
  return true;
}
bool allowWrite() {
  if (!METER_WRITES_ENABLED) {
    server.send(403, "text/plain; charset=utf-8", "电表写入关闭。请核对实物协议后修改 config.h。"); return false;
  }
  return true;
}
bool parseNumber(const String &text, unsigned &value) {
  if (text.isEmpty() || text.length() > 6) return false;
  value = 0;
  for (size_t i = 0; i < text.length(); ++i) {
    if (text[i] < '0' || text[i] > '9') return false;
    value = value * 10 + unsigned(text[i] - '0');
  }
  return true;
}
void reply(int code, const String &message) { server.send(code, "text/plain; charset=utf-8", message); }
void dataPage() {
  if (!authorize()) return;
  String out = "{\"token\":\"" + csrfToken + "\",\"address\":" + String(meterAddress) +
    ",\"baud\":" + String(meterBaud) + ",\"format\":\"8N1\",\"writes\":" +
    (METER_WRITES_ENABLED ? "true" : "false") + ",\"last_error\":\"" + lastError + "\"";
  for (const auto &s : samples) {
    out += ",\""; out += s.key; out += "\":";
    out += fresh(s) ? String(s.value, 6) : String("null");
  }
  const auto &energy = samples[6];
  out += ",\"session\":";
  out += fresh(energy) && isfinite(baseline) && energy.value >= baseline ? String(energy.value - baseline, 6) : String("null");
  out += "}";
  server.send(200, "application/json; charset=utf-8", out);
}
void baselineReset() {
  if (!authorize(true)) return;
  // Obtain a new energy read before recording a persistent baseline.
  if (!pollSample(6)) { reply(503, "无法读取当前电能，未清零统计：" + lastError); return; }
  float proposed = samples[6].value;
  if (!nvsReady || prefs.putFloat("baseline", proposed) != sizeof(float)) {
    reply(500, "统计起点保存失败，未修改统计。"); return;
  }
  baseline = proposed; reply(200, "已重新开始统计正向电能，电表累计值保持不变。");
}
void hostChange() {
  if (!authorize(true)) return;
  unsigned addr, baud;
  if (!parseNumber(server.arg("address"), addr) || addr < 1 || addr > 247 ||
      !parseNumber(server.arg("baud"), baud) || !baudAllowed(baud)) {
    reply(400, "地址须为 1～247；波特率须为 1200/2400/4800/9600。"); return;
  }
  meterAddress = addr; meterBaud = baud; openMeter(); invalidateSamples();
  bool saved = saveConnection();
  reply(saved ? 200 : 500, saved ? "已保存 ESP32 通信设置，开始读取；未向电表写入。" :
    "网关当前设置已改变，但持久保存失败；重启后需重新设置。");
}
void meterChange() {
  if (!authorize(true) || !allowWrite()) return;
  String kind = server.arg("kind"); unsigned value;
  if (!parseNumber(server.arg("value"), value) ||
      !((kind == "address" && value >= 1 && value <= 247) ||
        (kind == "baud" && (value == 2400 || value == 4800 || value == 9600)))) {
    reply(400, "支持地址 1～247，或波特率 2400/4800/9600，每次修改一个参数。"); return;
  }
  if ((kind == "address" && value == meterAddress) || (kind == "baud" && value == meterBaud)) {
    reply(200, "与当前参数相同，未发送写入。"); return;
  }
  uint16_t reg = kind == "address" ? 0x0006 : 0x000c;
  uint16_t desired = kind == "address" ? value : (value == 2400 ? 1 : value == 4800 ? 2 : 3);
  uint16_t previous;
  if (!readWord(reg, previous)) { reply(503, "修改前读取失败，未发送写入：" + lastError); return; }
  uint16_t expectedOld = kind == "address" ? meterAddress :
    (meterBaud == 1200 ? 0 : meterBaud == 2400 ? 1 : meterBaud == 4800 ? 2 : 3);
  if (previous != expectedOld) { reply(409, "寄存器读数与当前通信参数不一致，未发送写入。请核对版本。"); return; }
  uint8_t oldAddress = meterAddress; unsigned oldBaud = meterBaud;
  bool ack = writeWord(reg, desired);
  String writeResult = lastError;
  // Parameter changes can make the write acknowledgement disappear.
  // Probe the desired connection even on timeout; never repeat the write.
  if (!ack && writeResult.startsWith("modbus_exception_")) {
    reply(503, "电表拒绝写入：" + writeResult); return;
  }
  if (kind == "address") meterAddress = value; else meterBaud = value;
  openMeter(); delay(700);
  uint16_t actual = 0; bool verified = false;
  for (int i = 0; i < 3 && !verified; ++i) {
    verified = readWord(reg, actual) && actual == desired;
    if (!verified) delay(150);
  }
  invalidateSamples();
  if (verified) {
    bool saved = saveConnection();
    reply(saved ? 200 : 500, saved ? "新参数读取核验通过，已保存网关设置。" :
      "新参数核验通过，但保存网关设置失败；重启后请手动恢复网关参数。"); return;
  }
  meterAddress = oldAddress; meterBaud = oldBaud; openMeter();
  reply(503, "新参数未核验通过，电表状态不确定。网关恢复旧参数，未再次写入。请查看电表 LCD，使用 ESP32 通信设置恢复连接。写入结果：" + writeResult);
}
void meterClear() {
  if (!authorize(true) || !allowWrite()) return;
  if (server.arg("confirm") != "CLEAR") { reply(400, "缺少清零确认。"); return; }
  uint16_t version;
  if (!readWord(0x0001, version)) { reply(503, "电表通信失败，未发送清零：" + lastError); return; }
  // Invalidate the baseline before a possibly destructive, ambiguous command.
  if (!nvsReady || prefs.putFloat("baseline", NAN) != sizeof(float)) {
    reply(500, "统计状态保存失败，未发送清零。"); return;
  }
  baseline = NAN;
  bool ack = writeWord(0x0002, 1); String result = lastError;
  invalidateSamples();
  reply(ack ? 200 : 503, ack ?
    "已收到电表清零命令应答。请核对 LCD 和随后更新的电能值；统计起点已取消，需重新开始统计。" :
    "清零命令未取得有效应答，结果不确定。请核对 LCD，勿立即重复清零。统计起点已取消。原因：" + result);
}

void setup() {
  Serial.begin(115200);
  if (String(WIFI_SSID) == "CHANGE_ME" || String(WEB_PASSWORD) == "CHANGE_ME_TO_A_LONG_PASSWORD" || strlen(WEB_PASSWORD) < 12) {
    Serial.println("Edit Wi-Fi credentials and a web password of at least 12 characters in config.h, then upload.");
    while (true) delay(1000);
  }
  if (RS485_DE >= 0) { pinMode(RS485_DE, OUTPUT); digitalWrite(RS485_DE, LOW); }
  nvsReady = prefs.begin("ddsu666", false);
  if (nvsReady) {
    uint32_t c = prefs.getUInt("connection", (INITIAL_BAUD << 8) | INITIAL_ADDRESS);
    uint8_t a = c & 0xff; unsigned b = c >> 8;
    if (a >= 1 && a <= 247 && baudAllowed(b)) { meterAddress = a; meterBaud = b; }
    baseline = prefs.getFloat("baseline", NAN);
  }
  openMeter();
  char token[33];
  snprintf(token, sizeof(token), "%08lx%08lx%08lx%08lx", (unsigned long)esp_random(),
    (unsigned long)esp_random(), (unsigned long)esp_random(), (unsigned long)esp_random());
  csrfToken = token;
  const char *headers[] = {"X-CSRF-Token"}; server.collectHeaders(headers, 1);
  server.on("/", HTTP_GET, []() { if (authorize()) server.send_P(200, "text/html; charset=utf-8", PAGE); });
  server.on("/api/data", HTTP_GET, dataPage);
  server.on("/api/baseline", HTTP_POST, baselineReset);
  server.on("/api/host", HTTP_POST, hostChange);
  server.on("/api/meter", HTTP_POST, meterChange);
  server.on("/api/clear", HTTP_POST, meterClear);
  server.onNotFound([]() { if (authorize()) reply(404, "接口不存在。"); });
  server.begin();
  WiFi.mode(WIFI_STA); WiFi.setAutoReconnect(true); WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.printf("Meter: address=%u baud=%u 8N1 writes=%s\n", meterAddress, meterBaud,
    METER_WRITES_ENABLED ? "enabled" : "disabled");
}
void loop() {
  server.handleClient();
  static bool connected = false;
  bool nowConnected = WiFi.status() == WL_CONNECTED;
  if (nowConnected && !connected) {
    Serial.print("Open http://"); Serial.println(WiFi.localIP());
  }
  connected = nowConnected;
  if (!nowConnected && int32_t(millis() - nextReconnect) >= 0) {
    nextReconnect = millis() + 30000; WiFi.reconnect();
  }
  if (int32_t(millis() - nextPoll) >= 0) {
    pollSample(pollIndex); pollIndex = (pollIndex + 1) % SAMPLE_COUNT;
    nextPoll = millis() + 250;
  }
  delay(1);
}
