// Experimental XIAO 7.5-inch UC8179 ePaper renderer. Only this board links it.
// Original MQTT, setup, portal, error parser and printer-state logic stay intact.
#include "config.h"
#if defined(BOARD_IS_XIAO_EPAPER)
#include <Arduino.h>
#include <SPI.h>
#include <WiFi.h>
#include <GxEPD2_BW.h>
#include <math.h>
#include <time.h>
#include "display_ui.h"
#include "display_edge_glow.h"
#include "clock_mode.h"
#include "clock_pong.h"
#include "settings.h"
#include "bambu_state.h"
#include "bambu_mqtt.h"
#include "wifi_manager.h"
#include "portal_auth.h"
#include "hms_lookup.h"
#include "tasmota.h"
#include "epaper_refresh.h"
#include "epaper_extras.h"

namespace {
// Seeed ESPHome/Arduino documentation: 800x480, UC8179, active-low BUSY.
// 32 rows = 3,200 bytes (instead of a 48,000 byte full monochrome frame).
constexpr int EPD_SCK = 8, EPD_MOSI = 10, EPD_CS = 3, EPD_DC = 5, EPD_RST = 2, EPD_BUSY = 4;
constexpr int W = 800, H = 480;
GxEPD2_BW<GxEPD2_750_T7, 32> panel(GxEPD2_750_T7(EPD_CS, EPD_DC, EPD_RST, EPD_BUSY));
constexpr uint16_t BLACK = GxEPD_BLACK, WHITE = GxEPD_WHITE;
ScreenState screen = SCREEN_SPLASH;
epaper::Policy refresh;
bool invalidated = true;

enum class Page : uint8_t { Splash, AP, Wifi, NoPrinter, Offline, Dashboard, Pin, PoweredOff };
struct Frame {
  Page page;
  epaper::Mode mode;
  uint8_t slot, rotation, progress;
  uint8_t stateId, errorCount;
  bool job, dual, drying;
  bool clockEnabled, weatherEnabled, weatherValid, weatherDay;
  char clock[6], meridiem[3];
  int16_t outdoor;
  epaper::Sky sky;
  int16_t nozzle, nozzleTarget, bed, bedTarget, chamber;
  int16_t fan;
  uint16_t minutes, layer, layers;
  uint32_t error, hmsAttr, hmsCode;
  char printer[32], jobName[66], status[32], ip[24], ap[40], pin[7];
  char errorText[100], tray[8][18], trayLabel[8][12];
  uint8_t trayCount, trayTotal;
  bool active[8];
};
Frame previous;

void copyText(char* out, size_t cap, const char* src) {
  if (!cap) return;
  size_t n = 0;
  if (src) for (; *src && n + 1 < cap; ++src) {
    unsigned char ch = static_cast<unsigned char>(*src);
    if (ch >= 32 && ch < 127) out[n++] = char(ch);
    else if (ch >= 0xC0) out[n++] = '?'; // one placeholder per UTF-8 lead byte
  }
  out[n] = 0;
}
int16_t temperature(float value) {
  return isfinite(value) && value >= 0 && value < 500 ? int16_t(lroundf(value)) : -1;
}
bool telemetryFresh(const BambuState& s, const PrinterConfig& cfg) {
  if (!s.connected || !s.lastUpdate || !s.lastPrintDataMs) return false;
  const uint32_t timeout = isCloudMode(cfg.mode) ?
      (s.printing ? BAMBU_PRINT_STALE_TIMEOUT : BAMBU_CLOUD_IDLE_PUSHALL_INTERVAL + BAMBU_STALE_TIMEOUT) :
      BAMBU_STALE_TIMEOUT;
  return millis() - s.lastPrintDataMs <= timeout;
}
const char* status(const BambuState& s) {
  if (printerWasCanceled(s)) return "CANCELED";
  switch (s.gcodeStateId) {
    case GCODE_RUNNING: {
      const char* stage = runningStageLabel(s);
      return stage ? stage : "PRINTING";
    }
    case GCODE_PREPARE: return "PREPARING";
    case GCODE_PAUSE: return "PAUSED";
    case GCODE_FINISH: return "COMPLETE";
    case GCODE_FAILED: return "FAILED";
    case GCODE_IDLE: return "READY";
    default: return "WAITING FOR DATA";
  }
}

void snapshotExtras(Frame& f) {
  const auto& settings = epaper::extrasSettings();
  f.clockEnabled = settings.clock;
  f.weatherEnabled = settings.weather;
  if (f.clockEnabled) {
    const time_t now = time(nullptr);
    struct tm local;
    if (now >= NTP_SYNCED_EPOCH && localtime_r(&now, &local)) {
      local.tm_min = epaper::clockMinute(local.tm_min, settings.cadence);
      strftime(f.clock, sizeof(f.clock), netSettings.use24h ? "%H:%M" : "%I:%M", &local);
      if (!netSettings.use24h) strcpy(f.meridiem, local.tm_hour >= 12 ? "PM" : "AM");
    } else strcpy(f.clock, "--:--");
  }
  if (f.weatherEnabled) {
    const auto data = epaper::weatherSnapshot();
    f.weatherValid = data.valid;
    f.weatherDay = data.day;
    f.outdoor = data.celsius;
    f.sky = data.sky;
  }
}

Frame snapshot() {
  Frame f;
  memset(&f, 0, sizeof(f));
  f.rotation = dispSettings.rotation == 2 ? 2 : 0; // landscape only
  f.slot = rotState.displayIndex < MAX_ACTIVE_PRINTERS ? rotState.displayIndex : 0;
  f.mode = epaper::Mode::Setup;
  const char* pin = portalAuthScreenPin();
  if (pin && isWiFiConnected() && !isAPMode()) {
    f.page = Page::Pin; copyText(f.pin, sizeof(f.pin), pin); return f;
  }
  if (screen == SCREEN_SPLASH) { f.page = Page::Splash; return f; }
  if (isAPMode()) {
    f.page = Page::AP;
    copyText(f.ap, sizeof(f.ap), getAPSSID().c_str());
    copyText(f.ip, sizeof(f.ip), WiFi.softAPIP().toString().c_str());
    return f;
  }
  if (!isWiFiConnected()) {
    f.page = Page::Wifi; f.mode = epaper::Mode::Offline; return f;
  }
  copyText(f.ip, sizeof(f.ip), WiFi.localIP().toString().c_str());
  if (!isPrinterConfigured(f.slot)) {
    // A disconnected selected slot must not conceal the other configured slot.
    for (uint8_t i=0; i<MAX_ACTIVE_PRINTERS; ++i)
      if (isPrinterConfigured(i)) { f.slot = i; break; }
  }
  if (!isPrinterConfigured(f.slot)) { f.page = Page::NoPrinter; return f; }
  const PrinterSlot& p = printers[f.slot];
  const BambuState& s = p.state;
  copyText(f.printer, sizeof(f.printer), p.config.name[0] ? p.config.name : "Bambu Lab");
  snapshotExtras(f);
  if (tasmotaPrinterOffForSlot(f.slot)) {
    f.page = Page::PoweredOff; f.mode = epaper::Mode::Offline; return f;
  }
  if (!telemetryFresh(s, p.config)) {
    f.page = Page::Offline; f.mode = epaper::Mode::Offline; return f;
  }
  f.page = Page::Dashboard;
  f.stateId = uint8_t(s.gcodeStateId);
  copyText(f.status, sizeof(f.status), status(s));
  f.job = s.printing || s.gcodeStateId == GCODE_FINISH || s.gcodeStateId == GCODE_FAILED;
  f.mode = (s.gcodeStateId == GCODE_PREPARE || runningStageLabel(s)) ? epaper::Mode::Heating :
      (s.printing || s.ams.anyDrying ? epaper::Mode::Active : epaper::Mode::Idle);
  f.progress = min(uint8_t(100), s.progress);
  if (f.job) copyText(f.jobName, sizeof(f.jobName), s.subtaskName);
  f.minutes = s.remainingMinutes;
  f.layer = s.layerNum; f.layers = s.totalLayers;
  f.dual = s.dualNozzle;
  const uint8_t nozzle = s.activeNozzle == 1 ? 1 : 0;
  f.nozzle = temperature(s.dualNozzle ? s.nozzleTempN[nozzle] : s.nozzleTemp);
  f.nozzleTarget = temperature(s.dualNozzle ? s.nozzleTargetN[nozzle] : s.nozzleTarget);
  f.bed = temperature(s.bedTemp); f.bedTarget = temperature(s.bedTarget);
  // On models without chamber temperature, upstream default zero is unknown.
  f.chamber = s.chamberTemp > 0 ? temperature(s.chamberTemp) : -1;
  f.fan = min(uint8_t(100), s.coolingFanPct);
  f.drying = s.ams.anyDrying;
#if HAS_HMS_UI
  if (dispSettings.hmsEnabled) {
    f.error = s.printError;
    f.errorCount = s.hmsCount;
    if (s.hmsCount) { f.hmsAttr = s.hms[0].attr; f.hmsCode = s.hms[0].code; }
    if (f.error) copyText(f.errorText, sizeof(f.errorText),
                         printErrorLookupText(p.config.serial, f.error));
    else if (s.hmsCount) copyText(f.errorText, sizeof(f.errorText),
                         hmsLookupText(p.config.serial, f.hmsAttr, f.hmsCode));
  }
#endif
  // Up to eight trays, prioritizing the feeding AMS bank if more are present.
  const uint8_t total = min(uint8_t(AMS_MAX_TRAYS), uint8_t(s.ams.trayUnitCount * 4));
  f.trayTotal = total;
  uint8_t start = 0;
  if (s.ams.activeTray >= 8 && s.ams.activeTray < total)
    start = uint8_t((s.ams.activeTray / 8) * 8);
  for (uint8_t i = start; i < total && f.trayCount < 8; ++i) {
    const uint8_t n = f.trayCount++;
    const AmsTray& t = s.ams.trays[i];
    snprintf(f.trayLabel[n], sizeof(f.trayLabel[n]), "AMS %u-%u",
             unsigned(i/4 + 1), unsigned(i%4 + 1));
    copyText(f.tray[n], sizeof(f.tray[n]), t.present ? (t.type[0] ? t.type : "Loaded") : "Empty");
    f.active[n] = s.ams.activeTray == i;
  }
  if (s.ams.activeTray == 254 && f.trayCount < 8) {
    const uint8_t n = f.trayCount++;
    copyText(f.trayLabel[n], sizeof(f.trayLabel[n]), "EXT");
    copyText(f.tray[n], sizeof(f.tray[n]), s.ams.vtType[0] ? s.ams.vtType : "Spool");
    f.active[n] = true;
  }
  return f;
}

// Use the GFX built-in fixed-width font: no VLW/font sprites/heap churn.
// Bounds are enforced even for long printer and job strings.
void txt(int x, int y, int size, const char* s, int maxW, uint16_t ink=BLACK) {
  panel.setFont(nullptr);
  panel.setTextWrap(false);
  panel.setTextSize(size);
  panel.setTextColor(ink);
  panel.setCursor(x, y);
  const int maxChars = maxW / (6 * size);
  if (maxChars <= 0 || !s) return;
  const size_t len = strlen(s);
  for (int i = 0; i < maxChars && i < int(len); ++i)
    panel.write(uint8_t(len > size_t(maxChars) && i >= maxChars-3 && maxChars >= 3 ? '.' : s[i]));
}
// Monochrome primitives keep icons legible without extra bitmaps/fonts.
void sun(int x, int y, bool day) {
  if (!day) {
    panel.fillCircle(x,y,10,BLACK);
    panel.fillCircle(x+5,y-4,9,WHITE);
    return;
  }
  panel.drawCircle(x,y,8,BLACK);
  panel.drawFastHLine(x-18,y,6,BLACK); panel.drawFastHLine(x+13,y,6,BLACK);
  panel.drawFastVLine(x,y-18,6,BLACK); panel.drawFastVLine(x,y+13,6,BLACK);
  panel.drawLine(x-13,y-13,x-9,y-9,BLACK); panel.drawLine(x+9,y+9,x+13,y+13,BLACK);
  panel.drawLine(x+9,y-9,x+13,y-13,BLACK); panel.drawLine(x-13,y+13,x-9,y+9,BLACK);
}
void cloud(int x, int y) {
  panel.fillCircle(x-10,y,9,BLACK);
  panel.fillCircle(x+1,y-6,12,BLACK);
  panel.fillCircle(x+12,y,9,BLACK);
  panel.fillRect(x-10,y,23,10,BLACK);
}
void weatherIcon(int x, int y, const Frame& f) {
  using epaper::Sky;
  if (!f.weatherValid) { txt(x-6,y-12,3,"?",24); return; }
  switch (f.sky) {
    case Sky::Clear: sun(x,y,f.weatherDay); break;
    case Sky::PartlyCloudy: sun(x-9,y-9,f.weatherDay); cloud(x+6,y+6); break;
    case Sky::Cloudy: cloud(x,y); break;
    case Sky::Fog:
      cloud(x,y-8);
      for (int i=0;i<3;++i) panel.fillRect(x-18+(i%2)*4,y+5+i*5,32,2,BLACK);
      break;
    case Sky::Rain:
      cloud(x,y-10);
      for (int i=-12;i<=12;i+=12) panel.drawLine(x+i+3,y+4,x+i,y+13,BLACK);
      break;
    case Sky::Snow:
      cloud(x,y-10);
      for (int i=-12;i<=12;i+=12) {
        panel.drawFastHLine(x+i-3,y+11,7,BLACK);
        panel.drawFastVLine(x+i,y+8,7,BLACK);
        panel.drawLine(x+i-2,y+9,x+i+2,y+13,BLACK);
        panel.drawLine(x+i+2,y+9,x+i-2,y+13,BLACK);
      }
      break;
    case Sky::Thunder:
      cloud(x,y-10);
      panel.fillTriangle(x+2,y-1,x-9,y+11,x+2,y+11,BLACK);
      panel.fillTriangle(x-2,y+9,x+9,y+9,x-4,y+23,BLACK);
      break;
    default: break;
  }
}
// Keep the original layout if opted out of both extras. Otherwise the printer
// name and status are stacked at left, the two independent widgets at right.
void extrasHeader(const Frame& f, const char* name, const char* state) {
  if (!f.clockEnabled && !f.weatherEnabled) {
    txt(24,17,3,name,state ? 480 : 752);
    if (state) { panel.fillRect(536,8,240,42,BLACK); txt(548,20,2,state,218,WHITE); }
    return;
  }
  const int first = f.clockEnabled && f.weatherEnabled ? 430 : (f.weatherEnabled ? 608 : 592);
  txt(24,state ? 4 : 17,3,name,first-42);
  if (state) {
    panel.fillRect(24,31, min(324,first-36),22,BLACK);
    txt(32,34,2,state,min(308,first-52),WHITE);
  }
  if (f.clockEnabled) {
    const int x = f.weatherEnabled ? 444 : 610;
    txt(x,8,5,f.clock,150);
    if (f.meridiem[0]) txt(x+122,43,1,f.meridiem,24);
  }
  if (f.weatherEnabled) {
    if (f.clockEnabled) panel.drawFastVLine(608,7,44,BLACK);
    weatherIcon(644,25,f);
    char temp[12];
    if (f.weatherValid) snprintf(temp,sizeof(temp),"%d C",int(f.outdoor));
    else strcpy(temp,"-- C");
    txt(674,6,strlen(temp)>5 ? 2 : 3,temp,102);
    txt(674,39,1,epaper::skyLabel(f.weatherValid ? f.sky : epaper::Sky::Unknown),102);
  }
}

void tempCard(int x, const char* label, int value, int target, bool pct=false) {
  char buf[32];
  panel.drawRect(x, 224, 181, 86, BLACK);
  txt(x+10, 233, 2, label, 161);
  if (value < 0) strcpy(buf,"--");
  else snprintf(buf, sizeof(buf), "%d%s", value, pct ? "%" : " C");
  txt(x+10, 257, 4, buf, 161);
  if (target >= 0) {
    snprintf(buf, sizeof(buf), "Target %d C", target);
    txt(x+10, 292, 1, buf, 161);
  }
}
void message(const char* title, const char* sub, const char* extra, const Frame& f) {
  if (f.clockEnabled || f.weatherEnabled) extrasHeader(f,"BambuHelper",nullptr);
  else txt(24, 23, 3, "BambuHelper / ePaper", 752);
  panel.drawFastHLine(24, 60, 752, BLACK);
  txt(24, 115, 4, title, 752);
  txt(24, 182, 2, sub, 752);
  txt(24, 218, 2, extra, 752);
  if (f.ip[0]) {
    char uri[64]; snprintf(uri, sizeof(uri), "Open http://%s", f.ip);
    txt(24, 290, 3, uri, 752);
  }
  txt(24, 452, 2, "Seeed XIAO 7.5-inch / Experimental firmware", 752);
  if (f.weatherEnabled) txt(628,452,1,"Open-Meteo.com",148);
}

void draw(const Frame& f, const char* renderedAt) {
  panel.fillScreen(WHITE);
  switch (f.page) {
    case Page::Splash:
      message("Starting", "Connecting to Wi-Fi...", "XIAO ePaper build", f); return;
    case Page::AP: {
      char buf[64]; snprintf(buf, sizeof(buf), "Wi-Fi: %s", f.ap);
      message("Set up BambuHelper", buf, "Password: " WIFI_AP_PASSWORD, f); return;
    }
    case Page::Wifi:
      message("Wi-Fi disconnected", "Trying to connect to your network.",
              "Setup hotspot appears when required.", f); return;
    case Page::NoPrinter:
      message("Add a printer", "Wi-Fi connected. Open the setup portal.",
              "Configure LAN or Bambu Cloud MQTT.", f); return;
    case Page::Offline:
      message("Printer data unavailable", f.printer,
              "Waiting for fresh MQTT data - previous values hidden.", f); return;
    case Page::PoweredOff:
      message("Printer powered off", f.printer, "Waiting for the printer to start.", f); return;
    case Page::Pin:
      message("Portal sign-in", "Enter this temporary PIN in the browser.", "", f);
      txt(24, 285, 8, f.pin, 752); return;
    case Page::Dashboard: break;
  }
  extrasHeader(f,f.printer,f.status);
  panel.drawFastHLine(24, 57, 752, BLACK);
  txt(24, 69, 2, f.jobName[0] ? f.jobName : (f.drying ? "AMS drying" : "Printer status"), 752);
  char buf[96];
  if (f.job) snprintf(buf, sizeof(buf), "%u%%", unsigned(f.progress));
  else strcpy(buf, "--%");
  txt(24, 103, 10, buf, 310);
  txt(350, 103, 2, "TIME REMAINING", 230);
  if (f.job && f.stateId != GCODE_FAILED)
    snprintf(buf, sizeof(buf), "%uh %02um", unsigned(f.minutes/60), unsigned(f.minutes%60));
  else strcpy(buf, "--");
  txt(350, 130, 4, buf, 235);
  txt(610, 103, 2, "LAYER", 166);
  if (f.job && f.layers) snprintf(buf, sizeof(buf), "%u/%u", unsigned(f.layer),unsigned(f.layers));
  else strcpy(buf, "--");
  txt(610, 135, 2, buf, 166);
  panel.drawRect(24, 190, 752, 18, BLACK);
  if (f.job && f.progress) panel.fillRect(26, 192, (748*f.progress)/100, 14, BLACK);
  tempCard(24, f.dual ? "ACTIVE NOZZLE" : "NOZZLE", f.nozzle, f.nozzleTarget);
  tempCard(215, "BED", f.bed, f.bedTarget);
  tempCard(406, "CHAMBER", f.chamber, -1);
  tempCard(597, "PART FAN", f.fan, -1, true);
  if (f.trayTotal > 8) snprintf(buf, sizeof(buf), "AMS FILAMENT  /  SHOWING ACTIVE BANK (8 OF %u)", unsigned(f.trayTotal));
  else snprintf(buf, sizeof(buf), "AMS FILAMENT%s", f.drying ? "  /  DRYING" : "");
  txt(24, 322, 2, buf, 752);
  for (uint8_t i=0; i<f.trayCount; ++i) {
    int x=24+(i%4)*191, y=345+(i/4)*34;
    if (f.active[i]) panel.fillRect(x,y,181,29,BLACK);
    else panel.drawRect(x,y,181,29,BLACK);
    uint16_t ink = f.active[i] ? WHITE : BLACK;
    txt(x+5,y+3,1,f.trayLabel[i],171,ink);
    txt(x+5,y+13,1,f.tray[i],171,ink);
  }
  if (!f.trayCount) txt(24, 351, 2, "No AMS trays reported", 752);
  panel.drawFastHLine(24, 416, 752, BLACK);
  if (f.error || f.errorCount) {
    char code[32];
    if (f.error) printErrorFormatCode(f.error, code, sizeof(code));
    else hmsFormatCodeFull(f.hmsAttr, f.hmsCode, code, sizeof(code));
    snprintf(buf, sizeof(buf), "ERROR / HMS %s", code);
    txt(24, 422, 2, buf, 752);
    txt(24, 443, 1, f.errorText[0] ? f.errorText : "Open portal for error details", 752);
  } else txt(24, 425, 2, "MQTT connected", 400);
  snprintf(buf, sizeof(buf), "Updated %s  /  http://%s", renderedAt, f.ip);
  txt(24, 462, 1, buf, f.weatherEnabled ? 595 : 752);
  if (f.weatherEnabled) txt(628,462,1,"Open-Meteo.com",148);
}
} // namespace

void initDisplay() {
  epaper::extrasBegin();
  SPI.begin(EPD_SCK, -1, EPD_MOSI, EPD_CS);
  panel.init(115200, true, 10, false);
  updateDisplay();
}
void updateDisplay() {
  const uint32_t now=millis();
  static uint32_t lastCheck=0;
  if (refresh.drawn && now-lastCheck < 250) return;
  lastCheck=now;
  epaper::extrasTick(isWiFiConnected() && !isAPMode() && screen != SCREEN_SPLASH);
  const Frame f=snapshot();
  const bool changed=memcmp(&f,&previous,sizeof(f))!=0;
  const bool extrasChanged = f.clockEnabled != previous.clockEnabled ||
      f.weatherEnabled != previous.weatherEnabled || f.weatherValid != previous.weatherValid ||
      f.weatherDay != previous.weatherDay || f.sky != previous.sky || f.outdoor != previous.outdoor ||
      strcmp(f.clock,previous.clock)!=0 || strcmp(f.meridiem,previous.meridiem)!=0;
  const bool urgent=extrasChanged || f.page!=previous.page || f.slot!=previous.slot ||
      f.stateId!=previous.stateId || strcmp(f.status, previous.status)!=0 || f.error!=previous.error || f.hmsAttr!=previous.hmsAttr ||
      f.hmsCode!=previous.hmsCode || f.errorCount!=previous.errorCount ||
      strcmp(f.pin,previous.pin)!=0 || f.rotation!=previous.rotation;
  const bool secure = f.page==Page::Pin || previous.page==Page::Pin;
  if (!refresh.due(now,f.mode,changed,urgent,invalidated)) return;
  // Never refresh an unchanged authentication screen unnecessarily.
  if (secure && !changed && !invalidated && refresh.drawn) return;
  const bool full=refresh.full(now,secure,invalidated || f.rotation!=previous.rotation);
  panel.setRotation(f.rotation);
  if (full) panel.setFullWindow(); else panel.setPartialWindow(0,0,W,H);
  char stamp[20]="(clock not synced)";
  time_t epoch=time(nullptr);
  if (epoch >= NTP_SYNCED_EPOCH) {
    struct tm local;
    localtime_r(&epoch,&local); strftime(stamp,sizeof(stamp),"%H:%M",&local);
  }
  panel.firstPage();
  do { draw(f,stamp); } while (panel.nextPage());
  panel.powerOff();
  previous=f;
  refresh.committed(millis(),full);
  invalidated=false;
}
void flushFrame() {}
void markFrameDirty() { invalidated=true; }
void setScreenState(ScreenState value) { screen=value; }
ScreenState getScreenState() { return screen; }
void setBacklight(uint8_t) {}
void applyDisplaySettings() { invalidated=true; }
void triggerDisplayTransition() { /* Snapshot detects slot and content changes. */ }
void checkNightMode() {}
uint8_t getEffectiveBrightness() { return brightness; }
bool isNightModeActive() { return false; }
bool isNightBlackout() { return false; }
void nightWake() {}
void setClockFullBright(bool) {}
bool displaySupportsSplit() { return false; }
bool cardOnScreen() { return false; }
bool isDisplayForceRedraw() { return invalidated; }
bool screenCaptureBegin(const uint16_t**, int16_t*, int16_t*) { return false; }
void screenCaptureEnd() {}
void resetClock() {}
void drawClock() {}
void resetPongClock() {}
void tickPongClock() {}
bool displayedPrinterOff() {
  return tasmotaPrinterOffForSlot(rotState.displayIndex);
}
uint8_t dryingUnitCount(const AmsState& a) {
  uint8_t n=0; for (uint8_t i=0;i<AMS_MAX_UNITS;++i)
    if (a.units[i].present && a.units[i].dryRemainMin>0) ++n;
  return n;
}
void resetDryingRotation() {}
bool dryingTapNextUnit() { return false; }
int8_t amsUnitOfGauge(uint8_t) { return -1; }
#if HAS_HMS_UI
bool hmsScreenAvailable() {
  const auto& s=displayedPrinter().state;
  return dispSettings.hmsEnabled && isPrinterConfigured(rotState.displayIndex) &&
         (s.printError || s.hmsCount);
}
bool hmsScreenAlerting() {
  return hmsScreenAvailable() && errorBadgeActive(displayedPrinter().state);
}
#endif
// ePaper never runs edge, clock or progress animations; errors are static text.
void glowNotifyEvent(uint8_t,GlowEvent,uint16_t) {}
bool glowIsErrorEpisode() { return false; }
void glowClearSlot(uint8_t) {}
void glowClearError(uint8_t) {}
void glowDismiss() {}
bool glowIsActive() { return false; }
bool glowIsArmed() { return false; }
bool glowTick(lgfx::LovyanGFX&,uint8_t,bool) { return false; }
bool glowConsumeCleanup() { return false; }
void glowStartTest(uint8_t) {}
bool glowTestRunning() { return false; }
#endif
