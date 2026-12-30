#pragma once
#include "Arduino.h"
#define WL_CONNECTED 3
#define WL_DISCONNECTED 6
#define WIFI_SCAN_RUNNING (-1)
#define WIFI_AUTH_OPEN 0
struct IPAddressMock { std::string toString() const { return "192.168.1.77"; } };
enum arduino_event_id_t { ARDUINO_EVENT_WIFI_STA_DISCONNECTED = 5 };
struct arduino_event_info_t { struct { uint8_t reason; } wifi_sta_disconnected; };
typedef void (*WiFiEventMock)(arduino_event_id_t, arduino_event_info_t);
// Escenas: `ssid` es la red conectada; begin() conecta salvo que `fail_reason` diga por qué no
struct WiFiMock { WiFiEventMock ev = nullptr; std::string ssid = "MiRed"; int fail_reason = 0; bool scanning = false;
void disconnect() { state = 6; }
int onEvent(WiFiEventMock cb) { ev = cb; return 1; } void setAutoReconnect(bool) {} String SSID() { return String(ssid); } void begin(const char* s, const char*) {
  if (fail_reason < 0) { state = 6; return; }                 // <0: se queda intentándolo
  if (fail_reason) { state = 6; arduino_event_info_t i{}; i.wifi_sta_disconnected.reason = fail_reason; if (ev) ev(ARDUINO_EVENT_WIFI_STA_DISCONNECTED, i); }
  else { ssid = s; state = 3; } }
int scanComplete() { return scanning ? -1 : 5; } void scanDelete() {} int scanNetworks(bool, bool) { return -1; }
  int RSSI(int i) { static int r[] = {-48, -63, -71, -80, -88}; return r[i % 5]; }
  std::string SSID(int i) { static const char* n[] = {"MiRed", "MiRed_invitados", "Vecino_2.4", "HUAWEI-Fibra", "ONO4521"}; return n[i % 5]; }
  int encryptionType(int i) { return i == 3 ? 0 : 3; } IPAddressMock localIP() { return {}; } int state = 3; int rssi = -52; int status() { return state; } int RSSI() { return rssi; } };
extern WiFiMock WiFi;
class WiFiClient { public: void stop() {} };
