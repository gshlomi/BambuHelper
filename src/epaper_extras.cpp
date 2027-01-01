#include "epaper_extras.h"
#if defined(BOARD_IS_XIAO_EPAPER)
#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <time.h>

extern const uint8_t rootca_crt_bundle_start[] asm("_binary_x509_crt_bundle_start");

namespace epaper {
namespace {
ExtrasSettings settings;
Weather cached;
uint32_t receivedAt = 0, lastAttempt = 0, generation = 0;
bool attempted = false, lastSucceeded = false;
constexpr char key[] = "ep_extra_v1"; // same NVS namespace as other settings: factory reset clears it

struct Job { float lat, lon; uint32_t generation; };
struct Result { Weather data; uint32_t generation; };
Job job;
Result result;
bool running = false, ready = false;
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;

bool validSettings(const ExtrasSettings& s) {
  return s.version == 1 && s.clock <= 1 && s.weather <= 1 &&
      (s.cadence == 1 || s.cadence == 5) &&
      (validCoordinates(s.latitude, s.longitude) ||
       (!s.weather && isnan(s.latitude) && isnan(s.longitude)));
}

Weather fetchWeather(const Job& request) {
  Weather data;
  WiFiClientSecure tls;
  tls.setCACertBundle(rootca_crt_bundle_start);
  tls.setHandshakeTimeout(5);
  HTTPClient http;
  http.setConnectTimeout(5000);
  http.setTimeout(5000);
  http.useHTTP10(true); // no chunked transfer when parsing directly from the stream
  String url = "https://api.open-meteo.com/v1/forecast?latitude=";
  url += String(request.lat, 4);
  url += "&longitude=";
  url += String(request.lon, 4);
  url += "&current=temperature_2m,weather_code,is_day&temperature_unit=celsius&timezone=GMT";
  if (!http.begin(tls, url)) return data;
  const int code = http.GET();
  const int length = http.getSize();
  if (code == 200 && length != 0 && length <= 4096) {
    JsonDocument filter;
    filter["current"]["temperature_2m"] = true;
    filter["current"]["weather_code"] = true;
    filter["current"]["is_day"] = true;
    JsonDocument doc;
    if (!deserializeJson(doc, http.getStream(), DeserializationOption::Filter(filter))) {
      JsonObjectConst current = doc["current"].as<JsonObjectConst>();
      if (current["temperature_2m"].is<float>() &&
          current["weather_code"].is<int>() && current["is_day"].is<int>()) {
        const float temp = current["temperature_2m"].as<float>();
        const Sky sky = skyFor(current["weather_code"].as<int>());
        const int day = current["is_day"].as<int>();
        if (isfinite(temp) && temp >= -100 && temp <= 100 &&
            sky != Sky::Unknown && (day == 0 || day == 1)) {
          data.valid = true;
          data.celsius = int16_t(lroundf(temp));
          data.sky = sky;
          data.day = day == 1;
        }
      }
    }
  }
  http.end();
  return data;
}
void worker(void*) {
  portENTER_CRITICAL(&lock);
  const Job request = job;
  portEXIT_CRITICAL(&lock);
  const Weather data = fetchWeather(request);
  portENTER_CRITICAL(&lock);
  result.data = data;
  result.generation = request.generation;
  ready = true;
  running = false;
  portEXIT_CRITICAL(&lock);
  vTaskDelete(nullptr);
}
}

void extrasBegin() {
  Preferences prefs;
  if (!prefs.begin(NVS_NAMESPACE, true)) return;
  ExtrasSettings loaded;
  if (prefs.getBytesLength(key) == sizeof(loaded) &&
      prefs.getBytes(key, &loaded, sizeof(loaded)) == sizeof(loaded) &&
      validSettings(loaded)) settings = loaded;
  prefs.end();
}
const ExtrasSettings& extrasSettings() { return settings; }
bool extrasSave(const ExtrasSettings& next) {
  if (!validSettings(next)) return false;
  Preferences prefs;
  if (!prefs.begin(NVS_NAMESPACE, false)) return false;
  const bool saved = prefs.putBytes(key, &next, sizeof(next)) == sizeof(next);
  prefs.end();
  if (!saved) return false;
  if (next.weather != settings.weather || next.latitude != settings.latitude ||
      next.longitude != settings.longitude) {
    ++generation;
    cached = Weather{};
    attempted = false;
    lastSucceeded = false;
  }
  settings = next;
  return true;
}
void extrasTick(bool online) {
  const uint32_t now = millis();
  // Only the loop owns settings/cache. The background task exchanges POD messages.
  portENTER_CRITICAL(&lock);
  const bool hasResult = ready;
  const Result completed = result;
  const bool busy = running;
  ready = false;
  portEXIT_CRITICAL(&lock);
  if (hasResult && completed.generation == generation) {
    lastSucceeded = completed.data.valid;
    if (lastSucceeded) { cached = completed.data; receivedAt = now; }
  }
  if (cached.valid && now - receivedAt >= weatherExpiryMs) cached = Weather{};
  if (!online || !settings.weather || busy || time(nullptr) < NTP_SYNCED_EPOCH ||
      (attempted && now - lastAttempt < (lastSucceeded ? weatherIntervalMs : weatherRetryMs))) return;

  // Avoid allocating a second TLS session when MQTT already consumes the C3 heap.
  // Defer rather than compromising the printer connection; no insecure fallback.
  attempted = true;
  lastAttempt = now;
  lastSucceeded = false;
  if (ESP.getFreeHeap() < 48000 || heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) < 24000) return;
  portENTER_CRITICAL(&lock);
  job = {settings.latitude, settings.longitude, generation};
  running = true;
  portEXIT_CRITICAL(&lock);
  if (xTaskCreate(worker, "epaper-weather", 8192, nullptr, 1, nullptr) != pdPASS) {
    portENTER_CRITICAL(&lock);
    running = false;
    portEXIT_CRITICAL(&lock);
  }
}
Weather weatherSnapshot() { return cached; }
}
#endif
