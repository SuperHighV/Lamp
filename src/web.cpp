#include "web.h"

#include "config.h"
#include "net.h"
#include "state.h"
#include "web_gz.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <Update.h>
#include <WiFi.h>
#include <esp_http_server.h>
#include <stdlib.h>
#include <string.h>

namespace {

httpd_handle_t server = nullptr;
char jsonBuf[8192];
char bodyBuf[2048];
char wsBuf[1600];
int wsFd[4];
int wsCount = 0;
SemaphoreHandle_t wsMu = nullptr;
uint8_t loginFails = 0;
uint32_t loginLock = 0;
uint32_t rebootAt = 0;
bool otaActive = false;

void armReboot() {
    rebootAt = millis() + 500;
    if (rebootAt == 0) rebootAt = 1;
}

int b64val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

int b64decode(const char* in, char* out, int cap) {
    int len = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (int i = 0; in && in[i] && in[i] != '='; i++) {
        int v = b64val(in[i]);
        if (v < 0) continue;
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (len >= cap - 1) return -1;
            out[len++] = (char)((acc >> bits) & 0xFF);
        }
    }
    out[len] = 0;
    return len;
}

struct Session {
    uint32_t token;
    uint32_t born;
    bool used;
};

Session sessions[4];

bool sessionOk(httpd_req_t* req) {
    char buf[180];
    if (httpd_req_get_hdr_value_str(req, "Cookie", buf, sizeof(buf)) != ESP_OK) return false;
    const char* p = strstr(buf, "sid=");
    if (!p) return false;
    uint32_t token = (uint32_t)strtoul(p + 4, nullptr, 16);
    uint32_t now = millis();
    for (Session& s : sessions) {
        if (s.used && s.token == token && (now - s.born) < 7UL * 24UL * 3600UL * 1000UL) return true;
    }
    return false;
}

bool basicOk(httpd_req_t* req) {
    char buf[180];
    if (httpd_req_get_hdr_value_str(req, "Authorization", buf, sizeof(buf)) != ESP_OK) return false;
    if (strncmp(buf, "Basic ", 6) != 0) return false;
    char decoded[96];
    if (b64decode(buf + 6, decoded, sizeof(decoded)) <= 0) return false;
    char* colon = strchr(decoded, ':');
    if (!colon) return false;
    *colon = 0;
    return stateAuthCheck(decoded, colon + 1);
}

bool authOk(httpd_req_t* req) { return sessionOk(req) || basicOk(req); }

void rememberSession(uint32_t token) {
    int slot = 0;
    for (int i = 0; i < 4; i++) {
        if (!sessions[i].used) {
            slot = i;
            break;
        }
        if (sessions[i].born < sessions[slot].born) slot = i;
    }
    sessions[slot].used = true;
    sessions[slot].token = token;
    sessions[slot].born = millis();
}

esp_err_t sendJsonCode(httpd_req_t* req, const char* status) {
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, jsonBuf, HTTPD_RESP_USE_STRLEN);
}

esp_err_t sendOk(httpd_req_t* req) {
    snprintf(jsonBuf, sizeof(jsonBuf), "{\"ok\":true}");
    return sendJsonCode(req, "200 OK");
}

esp_err_t sendErr(httpd_req_t* req, const char* status, const char* err) {
    snprintf(jsonBuf, sizeof(jsonBuf), "{\"err\":\"%s\"}", err);
    return sendJsonCode(req, status);
}

esp_err_t sendGz(httpd_req_t* req, const uint8_t* data, size_t len) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, (const char*)data, len);
}

bool readBody(httpd_req_t* req) {
    int total = req->content_len;
    if (total < 0 || total >= (int)sizeof(bodyBuf)) return false;
    int got = 0;
    while (got < total) {
        int n = httpd_req_recv(req, bodyBuf + got, total - got);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) return false;
        got += n;
    }
    bodyBuf[got] = 0;
    return true;
}

void fillNet(char* ip, int cap) { netIp(ip, cap); }

esp_err_t hRoot(httpd_req_t* req) {
    if (netPortalOpen()) return sendGz(req, SETUP_GZ, SETUP_GZ_LEN);
    return sendGz(req, INDEX_GZ, INDEX_GZ_LEN);
}

esp_err_t hProbe(httpd_req_t* req) {
    wifi_mode_t mode = WiFi.getMode();
    if (mode == WIFI_MODE_AP || mode == WIFI_MODE_APSTA) {
        httpd_resp_set_status(req, "302 Found");
        httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        return httpd_resp_send(req, "", 0);
    }
    return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
}

esp_err_t hLogin(httpd_req_t* req) {
    if (millis() < loginLock) return sendErr(req, "429 Too Many Requests", "locked");
    if (!readBody(req)) return sendErr(req, "400 Bad Request", "bad");
    JsonDocument doc;
    if (deserializeJson(doc, bodyBuf)) return sendErr(req, "400 Bad Request", "bad");
    const char* user = doc["user"] | "";
    const char* pass = doc["pass"] | "";
    if (!stateAuthCheck(user, pass)) {
        if (++loginFails >= 8) {
            loginLock = millis() + 30000;
            loginFails = 0;
            Serial.println("login locked 30s");
        }
        return sendErr(req, "401 Unauthorized", "auth");
    }
    loginFails = 0;
    uint32_t token = esp_random();
    if (token == 0) token = 1;
    rememberSession(token);
    char cookie[72];
    snprintf(cookie, sizeof(cookie), "sid=%08lx; Path=/; HttpOnly; SameSite=Lax", (unsigned long)token);
    httpd_resp_set_hdr(req, "Set-Cookie", cookie);
    Serial.println("login ok");
    return sendOk(req);
}

esp_err_t hLogout(httpd_req_t* req) {
    httpd_resp_set_hdr(req, "Set-Cookie", "sid=; Path=/; Max-Age=0");
    return sendOk(req);
}

esp_err_t hInfo(httpd_req_t* req) {
    char ip[20];
    fillNet(ip, sizeof(ip));
    stateBuildInfoJson(jsonBuf, sizeof(jsonBuf), ip, netHost(), netPhaseName(), ESP.getFreeHeap());
    return sendJsonCode(req, "200 OK");
}

esp_err_t hStateGet(httpd_req_t* req) {
    if (!authOk(req)) return sendErr(req, "401 Unauthorized", "auth");
    char ip[20];
    fillNet(ip, sizeof(ip));
    stateBuildStateJson(jsonBuf, sizeof(jsonBuf), ip, netHost());
    return sendJsonCode(req, "200 OK");
}

esp_err_t hStatePost(httpd_req_t* req) {
    if (!authOk(req)) return sendErr(req, "401 Unauthorized", "auth");
    if (!readBody(req) || !stateApplyStateJson(bodyBuf, (int)strlen(bodyBuf))) {
        return sendErr(req, "400 Bad Request", "bad");
    }
    return hStateGet(req);
}

esp_err_t hEffects(httpd_req_t* req) {
    if (!authOk(req)) return sendErr(req, "401 Unauthorized", "auth");
    stateBuildEffectsJson(jsonBuf, sizeof(jsonBuf));
    return sendJsonCode(req, "200 OK");
}

esp_err_t hPalettes(httpd_req_t* req) {
    if (!authOk(req)) return sendErr(req, "401 Unauthorized", "auth");
    stateBuildPalettesJson(jsonBuf, sizeof(jsonBuf));
    return sendJsonCode(req, "200 OK");
}

esp_err_t hPalettePost(httpd_req_t* req) {
    if (!authOk(req)) return sendErr(req, "401 Unauthorized", "auth");
    if (!readBody(req) || !stateApplyPaletteJson(bodyBuf, (int)strlen(bodyBuf))) {
        return sendErr(req, "400 Bad Request", "bad");
    }
    return hPalettes(req);
}

esp_err_t hPresets(httpd_req_t* req) {
    if (!authOk(req)) return sendErr(req, "401 Unauthorized", "auth");
    stateBuildPresetsJson(jsonBuf, sizeof(jsonBuf));
    return sendJsonCode(req, "200 OK");
}

esp_err_t hPresetPost(httpd_req_t* req) {
    if (!authOk(req)) return sendErr(req, "401 Unauthorized", "auth");
    if (!readBody(req) || !statePresetCommand(bodyBuf, (int)strlen(bodyBuf))) {
        return sendErr(req, "400 Bad Request", "bad");
    }
    return hPresets(req);
}

esp_err_t hConfigGet(httpd_req_t* req) {
    if (!authOk(req)) return sendErr(req, "401 Unauthorized", "auth");
    stateBuildConfigJson(jsonBuf, sizeof(jsonBuf));
    return sendJsonCode(req, "200 OK");
}

esp_err_t hConfigPost(httpd_req_t* req) {
    if (!authOk(req)) return sendErr(req, "401 Unauthorized", "auth");
    if (!readBody(req) || !stateApplyConfigJson(bodyBuf, (int)strlen(bodyBuf))) {
        return sendErr(req, "400 Bad Request", "bad");
    }
    netNoteTz();
    return hConfigGet(req);
}

esp_err_t hSchedGet(httpd_req_t* req) {
    if (!authOk(req)) return sendErr(req, "401 Unauthorized", "auth");
    stateBuildSchedJson(jsonBuf, sizeof(jsonBuf));
    return sendJsonCode(req, "200 OK");
}

esp_err_t hSchedPost(httpd_req_t* req) {
    if (!authOk(req)) return sendErr(req, "401 Unauthorized", "auth");
    if (!readBody(req) || !stateApplySchedJson(bodyBuf, (int)strlen(bodyBuf))) {
        return sendErr(req, "400 Bad Request", "bad");
    }
    return hSchedGet(req);
}

esp_err_t hTime(httpd_req_t* req) {
    if (!authOk(req)) return sendErr(req, "401 Unauthorized", "auth");
    if (!readBody(req)) return sendErr(req, "400 Bad Request", "bad");
    JsonDocument doc;
    if (deserializeJson(doc, bodyBuf)) return sendErr(req, "400 Bad Request", "bad");
    long unixSec = doc["unix"] | 0;
    int off = doc["off"] | stateTzMin();
    stateApplyTime(unixSec, off, !stateTzManual());
    return sendOk(req);
}

bool applyWifiDoc(const JsonDocument& doc) {
    const char* mode = doc["mode"] | "sta";
    if (strcmp(mode, "direct") == 0) {
        stateSetWifi(WIFI_DIRECT, "", "");
        return true;
    }
    const char* ssid = doc["ssid"] | "";
    const char* pass = doc["pass"] | "";
    if (!ssid[0] || strlen(ssid) > 32 || strlen(pass) > 64) return false;
    stateSetWifi(WIFI_STA, ssid, pass);
    return true;
}

esp_err_t hWifi(httpd_req_t* req) {
    if (!authOk(req)) return sendErr(req, "401 Unauthorized", "auth");
    if (!readBody(req)) return sendErr(req, "400 Bad Request", "bad");
    JsonDocument doc;
    if (deserializeJson(doc, bodyBuf) || !applyWifiDoc(doc)) return sendErr(req, "400 Bad Request", "bad");
    snprintf(jsonBuf, sizeof(jsonBuf), "{\"ok\":true,\"host\":\"%s\"}", netHost());
    armReboot();
    return sendJsonCode(req, "200 OK");
}

esp_err_t hScan(httpd_req_t* req) {
    if (!netPortalOpen() && !authOk(req)) return sendErr(req, "401 Unauthorized", "auth");
    if (!netScan(jsonBuf, sizeof(jsonBuf))) return sendErr(req, "500 Internal Server Error", "scan");
    return sendJsonCode(req, "200 OK");
}

esp_err_t hAuth(httpd_req_t* req) {
    if (!authOk(req)) return sendErr(req, "401 Unauthorized", "auth");
    if (!readBody(req)) return sendErr(req, "400 Bad Request", "bad");
    JsonDocument doc;
    if (deserializeJson(doc, bodyBuf)) return sendErr(req, "400 Bad Request", "bad");
    if (!stateSetAuth(doc["user"] | "", doc["pass"] | "")) return sendErr(req, "400 Bad Request", "bad");
    memset(sessions, 0, sizeof(sessions));
    return sendOk(req);
}

esp_err_t hReset(httpd_req_t* req) {
    if (!authOk(req)) return sendErr(req, "401 Unauthorized", "auth");
    stateResetSettings();
    return sendOk(req);
}

esp_err_t hMap(httpd_req_t* req) {
    if (!authOk(req)) return sendErr(req, "401 Unauthorized", "auth");
    FxSnap snap;
    stateFillSnap(snap);
    MapConfig map = snap.map;
    char q[180];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK) {
        char tmp[12];
        if (httpd_query_key_value(q, "w", tmp, sizeof(tmp)) == ESP_OK) map.width = (uint16_t)atoi(tmp);
        if (httpd_query_key_value(q, "h", tmp, sizeof(tmp)) == ESP_OK) map.height = (uint16_t)atoi(tmp);
        if (httpd_query_key_value(q, "major", tmp, sizeof(tmp)) == ESP_OK) map.major = (uint8_t)atoi(tmp);
        if (httpd_query_key_value(q, "serp", tmp, sizeof(tmp)) == ESP_OK) map.serpentine = (uint8_t)atoi(tmp);
        if (httpd_query_key_value(q, "corner", tmp, sizeof(tmp)) == ESP_OK) map.corner = (uint8_t)atoi(tmp);
        if (httpd_query_key_value(q, "rot", tmp, sizeof(tmp)) == ESP_OK) map.rotation = (uint8_t)atoi(tmp);
        if (httpd_query_key_value(q, "mirror", tmp, sizeof(tmp)) == ESP_OK) map.mirror = (uint8_t)atoi(tmp);
    }
    stateBuildMapJson(jsonBuf, sizeof(jsonBuf), map);
    return sendJsonCode(req, "200 OK");
}

esp_err_t hSetupWifi(httpd_req_t* req) {
    if (!netPortalOpen()) return sendErr(req, "403 Forbidden", "closed");
    if (!readBody(req)) return sendErr(req, "400 Bad Request", "bad");
    JsonDocument doc;
    if (deserializeJson(doc, bodyBuf)) return sendErr(req, "400 Bad Request", "bad");
    const char* ssid = doc["ssid"] | "";
    const char* pass = doc["pass"] | "";
    if (!ssid[0] || strlen(ssid) > 32 || strlen(pass) > 64) return sendErr(req, "400 Bad Request", "bad");
    stateSetWifi(WIFI_STA, ssid, pass);
    snprintf(jsonBuf, sizeof(jsonBuf), "{\"ok\":true,\"host\":\"%s\"}", netHost());
    armReboot();
    Serial.printf("portal wifi %s\n", ssid);
    return sendJsonCode(req, "200 OK");
}

esp_err_t hSetupDirect(httpd_req_t* req) {
    if (!netPortalOpen()) return sendErr(req, "403 Forbidden", "closed");
    stateSetWifi(WIFI_DIRECT, "", "");
    snprintf(jsonBuf, sizeof(jsonBuf), "{\"ok\":true,\"host\":\"%s\"}", netHost());
    armReboot();
    Serial.println("direct AP requested");
    return sendJsonCode(req, "200 OK");
}

esp_err_t hUpdate(httpd_req_t* req) {
    if (!authOk(req)) return sendErr(req, "401 Unauthorized", "auth");
    int total = req->content_len;
    if (total < 100000 || total > 1900000) return sendErr(req, "400 Bad Request", "size");
    otaActive = true;
    stateSetIoPaused(true);
    stateFlushNow();
    delay(100);
    Serial.printf("OTA begin %d\n", total);
    if (!Update.begin((size_t)total)) {
        Serial.printf("OTA begin failed: %s\n", Update.errorString());
        otaActive = false;
        stateSetIoPaused(false);
        return sendErr(req, "500 Internal Server Error", "begin");
    }
    int left = total;
    bool ok = true;
    while (left > 0) {
        int n = httpd_req_recv(req, (char*)bodyBuf, left > (int)sizeof(bodyBuf) ? (int)sizeof(bodyBuf) : left);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) {
            ok = false;
            break;
        }
        if (Update.write((uint8_t*)bodyBuf, (size_t)n) != (size_t)n) {
            ok = false;
            break;
        }
        left -= n;
    }
    if (!ok || !Update.end(true) || !Update.isFinished()) {
        Update.abort();
        Serial.printf("OTA failed: %s\n", Update.errorString());
        otaActive = false;
        stateSetIoPaused(false);
        return sendErr(req, "500 Internal Server Error", "write");
    }
    Serial.println("OTA ok, restart");
    snprintf(jsonBuf, sizeof(jsonBuf), "{\"ok\":true}");
    armReboot();
    return sendJsonCode(req, "200 OK");
}

struct WsJob {
    int fd;
    size_t len;
    char data[1500];
};

void wsDropLocked(int fd) {
    for (int i = 0; i < wsCount; i++) {
        if (wsFd[i] == fd) {
            wsFd[i] = wsFd[--wsCount];
            return;
        }
    }
}

void wsAdd(int fd) {
    if (wsMu) xSemaphoreTake(wsMu, portMAX_DELAY);
    bool found = false;
    for (int i = 0; i < wsCount; i++) {
        if (wsFd[i] == fd) found = true;
    }
    if (!found) {
        if (wsCount < 4) wsFd[wsCount++] = fd;
        else wsFd[0] = fd;
    }
    if (wsMu) xSemaphoreGive(wsMu);
}

void wsDrop(int fd) {
    if (wsMu) xSemaphoreTake(wsMu, portMAX_DELAY);
    wsDropLocked(fd);
    if (wsMu) xSemaphoreGive(wsMu);
}

void wsJob(void* arg) {
    WsJob* job = static_cast<WsJob*>(arg);
    httpd_ws_frame_t frame = {};
    frame.type = HTTPD_WS_TYPE_TEXT;
    frame.payload = reinterpret_cast<uint8_t*>(job->data);
    frame.len = job->len;
    esp_err_t err = httpd_ws_send_frame_async(server, job->fd, &frame);
    if (err != ESP_OK && wsMu) {
        xSemaphoreTake(wsMu, portMAX_DELAY);
        wsDropLocked(job->fd);
        xSemaphoreGive(wsMu);
    }
    free(job);
}

esp_err_t hWs(httpd_req_t* req) {
    if (req->method == HTTP_GET) {
        if (!authOk(req)) return sendErr(req, "401 Unauthorized", "auth");
        wsAdd(httpd_req_to_sockfd(req));
        char hello[1500];
        char ip[20];
        fillNet(ip, sizeof(ip));
        stateBuildStateJson(hello, sizeof(hello), ip, netHost());
        httpd_ws_frame_t frame = {};
        frame.type = HTTPD_WS_TYPE_TEXT;
        frame.payload = (uint8_t*)hello;
        frame.len = strlen(hello);
        return httpd_ws_send_frame(req, &frame);
    }
    httpd_ws_frame_t frame = {};
    frame.type = HTTPD_WS_TYPE_TEXT;
    if (httpd_ws_recv_frame(req, &frame, 0) != ESP_OK) return ESP_FAIL;
    if (frame.type == HTTPD_WS_TYPE_CLOSE) {
        wsDrop(httpd_req_to_sockfd(req));
        return ESP_OK;
    }
    if (frame.len == 0 || frame.len > 1800) return ESP_OK;
    uint8_t* payload = (uint8_t*)malloc(frame.len + 1);
    if (!payload) return ESP_ERR_NO_MEM;
    frame.payload = payload;
    esp_err_t err = httpd_ws_recv_frame(req, &frame, frame.len);
    if (err == ESP_OK && frame.type == HTTPD_WS_TYPE_TEXT) {
        payload[frame.len] = 0;
        stateApplyStateJson((char*)payload, (int)frame.len);
    }
    free(payload);
    return ESP_OK;
}

esp_err_t on404(httpd_req_t* req, httpd_err_code_t) {
    if (netPortalOpen() && req->method == HTTP_GET) {
        httpd_resp_set_status(req, "302 Found");
        httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
        httpd_resp_send(req, "", 0);
        return ESP_OK;
    }
    httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    return ESP_FAIL;
}

void reg(const char* uri, httpd_method_t method, esp_err_t (*fn)(httpd_req_t*)) {
    httpd_uri_t u = {};
    u.uri = uri;
    u.method = method;
    u.handler = fn;
    httpd_register_uri_handler(server, &u);
}

}  // namespace

bool webOtaActive() { return otaActive; }

void webInit() {
    wsMu = xSemaphoreCreateMutex();
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.max_uri_handlers = 48;
    config.max_open_sockets = 7;
    config.lru_purge_enable = true;
    config.stack_size = 12288;
    config.recv_wait_timeout = 60;
    config.send_wait_timeout = 15;
    if (httpd_start(&server, &config) != ESP_OK) {
        Serial.println("httpd start failed");
        return;
    }
    reg("/", HTTP_GET, hRoot);
    reg("/login", HTTP_POST, hLogin);
    reg("/logout", HTTP_POST, hLogout);
    reg("/json/info", HTTP_GET, hInfo);
    reg("/json/state", HTTP_GET, hStateGet);
    reg("/json/state", HTTP_POST, hStatePost);
    reg("/json/effects", HTTP_GET, hEffects);
    reg("/json/palettes", HTTP_GET, hPalettes);
    reg("/json/palette", HTTP_POST, hPalettePost);
    reg("/json/presets", HTTP_GET, hPresets);
    reg("/json/preset", HTTP_POST, hPresetPost);
    reg("/json/config", HTTP_GET, hConfigGet);
    reg("/json/config", HTTP_POST, hConfigPost);
    reg("/json/sched", HTTP_GET, hSchedGet);
    reg("/json/sched", HTTP_POST, hSchedPost);
    reg("/json/time", HTTP_POST, hTime);
    reg("/json/wifi", HTTP_POST, hWifi);
    reg("/json/wifi/scan", HTTP_GET, hScan);
    reg("/json/auth", HTTP_POST, hAuth);
    reg("/json/reset", HTTP_POST, hReset);
    reg("/json/map", HTTP_GET, hMap);
    reg("/setup/wifi", HTTP_POST, hSetupWifi);
    reg("/setup/direct", HTTP_POST, hSetupDirect);
    reg("/setup/scan", HTTP_GET, hScan);
    reg("/update", HTTP_POST, hUpdate);
    const char* probes[] = {"/generate_204", "/gen_204", "/hotspot-detect.html", "/connecttest.txt",
                            "/ncsi.txt", "/fwlink", "/redirect", "/success.txt"};
    for (const char* p : probes) reg(p, HTTP_GET, hProbe);
    httpd_uri_t ws = {};
    ws.uri = "/ws";
    ws.method = HTTP_GET;
    ws.handler = hWs;
    ws.is_websocket = true;
    ws.handle_ws_control_frames = true;
    httpd_register_uri_handler(server, &ws);
    httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, on404);
    Serial.println("http:// ready");
}

void webPoll() {
    if (rebootAt && (int32_t)(millis() - rebootAt) >= 0) {
        Serial.println("restart");
        ESP.restart();
    }
    static uint32_t lastPush = 0;
    if (!stateConsumePush() || wsCount == 0 || !server) return;
    if (millis() - lastPush < 100) {
        stateRequestPush();
        return;
    }
    lastPush = millis();
    char ip[20];
    fillNet(ip, sizeof(ip));
    stateBuildStateJson(wsBuf, sizeof(wsBuf), ip, netHost());
    int fds[4];
    int count = 0;
    if (wsMu) xSemaphoreTake(wsMu, portMAX_DELAY);
    count = wsCount;
    for (int i = 0; i < count; i++) fds[i] = wsFd[i];
    if (wsMu) xSemaphoreGive(wsMu);
    size_t len = strlen(wsBuf);
    if (len >= sizeof(WsJob::data)) len = sizeof(WsJob::data) - 1;
    for (int i = 0; i < count; i++) {
        WsJob* job = static_cast<WsJob*>(malloc(sizeof(WsJob)));
        if (!job) continue;
        job->fd = fds[i];
        job->len = len;
        memcpy(job->data, wsBuf, len);
        job->data[len] = 0;
        if (httpd_queue_work(server, wsJob, job) != ESP_OK) free(job);
    }
}
