#include "net.h"

#include "state.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <WiFi.h>

namespace {

enum class Phase { Portal, Direct, Connecting, Fallback, Sta };

Phase phase = Phase::Portal;
DNSServer dns;
bool dnsOn = false;
char apSsid[16] = "Lamp-0000";
char host[16] = "lamp-0000";
uint32_t started = 0;
uint32_t lastRetry = 0;
bool mdnsOn = false;

void stopMdns() {
    if (!mdnsOn) return;
    MDNS.end();
    mdnsOn = false;
}

void stopDns() {
    if (!dnsOn) return;
    dns.stop();
    dnsOn = false;
}

void startDns() {
    dns.start(53, "*", IPAddress(192, 168, 4, 1));
    dnsOn = true;
}

void makeNames() {
    uint8_t mac[6] = {};
    WiFi.macAddress(mac);
    snprintf(apSsid, sizeof(apSsid), "Lamp-%02X%02X", mac[4], mac[5]);
    snprintf(host, sizeof(host), "lamp-%02x%02x", mac[4], mac[5]);
}

void startAp(Phase next) {
    stopMdns();
    WiFi.mode(next == Phase::Fallback ? WIFI_AP_STA : WIFI_AP);
    delay(50);
    WiFi.softAPConfig(IPAddress(192, 168, 4, 1), IPAddress(192, 168, 4, 1), IPAddress(255, 255, 255, 0));
    WiFi.softAP(apSsid);
    startDns();
    phase = next;
    Serial.printf("AP %s (%s)\n", apSsid, netPhaseName());
}

void onSta() {
    stopDns();
    if (WiFi.getMode() != WIFI_STA) WiFi.mode(WIFI_STA);
    phase = Phase::Sta;
    WiFi.setSleep(false);
    IPAddress ip = WiFi.localIP();
    Serial.printf("WiFi connected %u.%u.%u.%u\n", ip[0], ip[1], ip[2], ip[3]);
    configTime((long)stateTzMin() * 60L, 0, "pool.ntp.org", "time.nist.gov");
    if (MDNS.begin(host)) {
        mdnsOn = true;
        Serial.printf("mDNS http://%s.local\n", host);
    } else {
        Serial.println("mDNS failed");
    }
}

void onEvent(arduino_event_id_t event, arduino_event_info_t info) {
    if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
        Serial.printf("WiFi disconnected, reason %u\n", info.wifi_sta_disconnected.reason);
    }
}

}  // namespace

const char* netPhaseName() {
    switch (phase) {
        case Phase::Direct: return "direct";
        case Phase::Connecting: return "connecting";
        case Phase::Fallback: return "fallback";
        case Phase::Sta: return "sta";
        default: return "portal";
    }
}

void netInit() {
    // SDK must not write its own Wi-Fi copy over the credentials we keep in NVS.
    WiFi.persistent(false);
    WiFi.setAutoReconnect(true);
    WiFi.mode(WIFI_STA);
    delay(50);
    makeNames();
    WiFi.setHostname(host);
    WiFi.onEvent(onEvent);
    uint8_t mode = stateWifiMode();
    char ssid[33] = {};
    char pass[65] = {};
    stateWifiCreds(ssid, sizeof(ssid), pass, sizeof(pass));
    if (mode == WIFI_DIRECT) {
        startAp(Phase::Direct);
    } else if (mode == WIFI_STA && ssid[0]) {
        WiFi.mode(WIFI_STA);
        WiFi.setHostname(host);
        WiFi.begin(ssid, pass);
        WiFi.setSleep(false);
        phase = Phase::Connecting;
        started = millis();
        Serial.printf("connecting to %s\n", ssid);
    } else {
        startAp(Phase::Portal);
    }
}

void netPoll() {
    if (dnsOn) dns.processNextRequest();
    if (phase == Phase::Connecting) {
        if (WiFi.status() == WL_CONNECTED) onSta();
        else if (millis() - started > 20000) {
            Serial.println("STA timeout, captive fallback");
            startAp(Phase::Fallback);
            char ssid[33] = {};
            char pass[65] = {};
            stateWifiCreds(ssid, sizeof(ssid), pass, sizeof(pass));
            WiFi.begin(ssid, pass);
            lastRetry = millis();
        }
    } else if (phase == Phase::Fallback) {
        if (WiFi.status() == WL_CONNECTED) onSta();
        else if (millis() - lastRetry > 20000) {
            WiFi.reconnect();
            lastRetry = millis();
        }
    } else if (phase == Phase::Sta && WiFi.status() != WL_CONNECTED) {
        Serial.println("STA lost");
        stopMdns();
        phase = Phase::Connecting;
        started = millis();
        WiFi.reconnect();
    }
}

bool netPortalOpen() { return phase == Phase::Portal || phase == Phase::Fallback; }

const char* netHost() { return host; }

void netIp(char* out, int cap) {
    IPAddress ip = (phase == Phase::Sta) ? WiFi.localIP() : WiFi.softAPIP();
    snprintf(out, cap, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
}

int netScan(char* out, int cap) {
    int found = WiFi.scanNetworks();
    JsonDocument doc;
    JsonArray arr = doc["nets"].to<JsonArray>();
    if (found < 0) {
        doc["err"] = "scan";
    } else {
        int n = found > 16 ? 16 : found;
        for (int i = 0; i < n; i++) {
            JsonObject o = arr.add<JsonObject>();
            o["ssid"] = WiFi.SSID(i);
            o["rssi"] = WiFi.RSSI(i);
            o["open"] = WiFi.encryptionType(i) == WIFI_AUTH_OPEN;
        }
    }
    WiFi.scanDelete();
    size_t bytes = serializeJson(doc, out, cap);
    return bytes > 0 && bytes < (size_t)cap;
}

void netNoteTz() {
    configTime((long)stateTzMin() * 60L, 0, "pool.ntp.org", "time.nist.gov");
}
