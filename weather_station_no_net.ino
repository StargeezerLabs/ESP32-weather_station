/*
  ESP32 Weather Station (LAN-only web page)
  Sensors: MPL3115A2 (I2C), AM2302/DHT22, DS18B20-style probe (1-Wire),
           hall-effect anemometer (pulse counting)

  Libraries (Library Manager):
    Adafruit MPL3115A2, Adafruit Unified Sensor, DHT sensor library (Adafruit),
    OneWire, DallasTemperature, Adafruit GFX Library, Adafruit ST7735 and ST7789 Library
  Board: "ESP32 Dev Module"
*/
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Wire.h>
#include <Adafruit_MPL3115A2.h>
#include <DHT.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7735.h>

// ---------- USER SETTINGS ----------
const char* WIFI_SSID = "";
const char* WIFI_PASS = "";
const char* HOSTNAME  = "weather";        // reachable at http://weather.local


// Anemometer
const float PULSES_PER_REV = 2.0;         // two magnets = 2 pulses per revolution
const float ARM_RADIUS_M   = 0.08;        // axle center to cup center, in meters (MEASURE YOURS)
const float WIND_CAL       = 1.0;         // calibration fudge factor; tune against a reference

// Barometer: set to your local sea-level pressure (hPa) for altitude, if you care
const float SEA_LEVEL_HPA  = 1013.25;

// ---------- PINS ----------
#define PIN_SDA     21
#define PIN_SCL     22
#define PIN_DHT      4
#define PIN_ONEWIRE 18
#define PIN_HALL    27

// 1.8" ST7735 TFT on the second SPI bus (HSPI), so GPIO18 stays free for the probe
#define TFT_SCK   14   // display SCK
#define TFT_MOSI  13   // display SDA (this is SPI data, not I2C)
#define TFT_CS    26
#define TFT_DC    25   // display A0
#define TFT_RST   33   // display RESET

// ---------- OBJECTS ----------
Adafruit_MPL3115A2 baro;
DHT dht(PIN_DHT, DHT22);
OneWire oneWire(PIN_ONEWIRE);
DallasTemperature probe(&oneWire);
WebServer server(80);
SPIClass tftSPI(HSPI);
Adafruit_ST7735 tft(&tftSPI, TFT_CS, TFT_DC, TFT_RST);

// ---------- STATE ----------
volatile uint32_t pulseCount = 0;
volatile uint32_t lastPulseUs = 0;

float tempDHT = NAN, humidity = NAN, tempProbe = NAN, tempBaro = NAN, pressureHpa = NAN;
float windSpeed = 0;   // m/s
float windGust = 0;    // m/s, max over roughly last 10 minutes
bool baroOK = false;
float altitudeM = NAN;   // meters above sea level, derived from pressure

const int GUST_SAMPLES = 200;            // 200 samples x 3 s = 10 min
float windHist[GUST_SAMPLES];
int windIdx = 0;

uint32_t lastWindMs = 0, lastCount = 0, lastSlowMs = 0;

void IRAM_ATTR onPulse() {
  uint32_t now = micros();
  if (now - lastPulseUs > 2000) {        // 2 ms debounce
    pulseCount++;
    lastPulseUs = now;
  }
}

void updateWind() {
  uint32_t nowMs = millis();
  uint32_t count = pulseCount;
  float dt = (nowMs - lastWindMs) / 1000.0f;
  float rps = ((count - lastCount) / PULSES_PER_REV) / dt;
  windSpeed = 2.0f * PI * ARM_RADIUS_M * rps * WIND_CAL;
  lastCount = count;
  lastWindMs = nowMs;

  windHist[windIdx] = windSpeed;
  windIdx = (windIdx + 1) % GUST_SAMPLES;
  windGust = 0;
  for (int i = 0; i < GUST_SAMPLES; i++) if (windHist[i] > windGust) windGust = windHist[i];
}

void updateSlowSensors() {
  float h = dht.readHumidity();
  float t = dht.readTemperature();
  if (!isnan(h)) humidity = h;
  if (!isnan(t)) tempDHT = t;

  probe.requestTemperatures();
  float p = probe.getTempCByIndex(0);
  tempProbe = (p == DEVICE_DISCONNECTED_C) ? NAN : p;

  if (baroOK) {
    pressureHpa = baro.getPressure();
    tempBaro = baro.getTemperature();
    if (!isnan(pressureHpa) && pressureHpa > 0)
      altitudeM = 44330.77f * (1.0f - powf(pressureHpa / SEA_LEVEL_HPA, 0.190263f));
  }
}

void tftLine(int y, uint8_t size, uint16_t color, const char* text) {
  char buf[27];
  int w = 26 / size;                       // characters that fit across 160 px
  snprintf(buf, sizeof(buf), "%-*.*s", w, w, text);
  tft.setTextSize(size);
  tft.setTextColor(color, ST77XX_BLACK);   // background color overwrites old text
  tft.setCursor(0, y);
  tft.print(buf);
}

void updateDisplay() {
  char b[32];
  float t = !isnan(tempProbe) ? tempProbe : tempDHT;
  String ip = (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString() : String("WiFi: connecting");
  tftLine(2, 1, ST77XX_CYAN, ip.c_str());

  if (isnan(t)) snprintf(b, sizeof(b), "T --");
  else snprintf(b, sizeof(b), "T %.1fF", t * 9.0 / 5.0 + 32.0);
  tftLine(16, 2, ST77XX_YELLOW, b);

  if (isnan(humidity)) snprintf(b, sizeof(b), "H --");
  else snprintf(b, sizeof(b), "H %.0f%%", humidity);
  tftLine(40, 2, ST77XX_GREEN, b);

  if (isnan(pressureHpa)) snprintf(b, sizeof(b), "P --");
  else snprintf(b, sizeof(b), "P %.2fin", pressureHpa * 0.02953);
  tftLine(64, 2, ST77XX_ORANGE, b);

  snprintf(b, sizeof(b), "W %.1fmph", windSpeed * 2.23694);
  tftLine(88, 2, ST77XX_WHITE, b);

  snprintf(b, sizeof(b), "Gust %.1f  RSSI %d", windGust * 2.23694, WiFi.RSSI());
  tftLine(116, 1, ST77XX_CYAN, b);
}

String num(float v, int digits = 2) {
  return isnan(v) ? String("null") : String(v, digits);
}

void handleData() {
  String j = "{";
  j += "\"temp_probe_c\":" + num(tempProbe) + ",";
  j += "\"temp_dht_c\":" + num(tempDHT) + ",";
  j += "\"temp_baro_c\":" + num(tempBaro) + ",";
  j += "\"humidity\":" + num(humidity, 1) + ",";
  j += "\"pressure_hpa\":" + num(pressureHpa, 1) + ",";
  j += "\"altitude_m\":" + num(altitudeM, 1) + ",";
  j += "\"wind_ms\":" + num(windSpeed) + ",";
  j += "\"gust_ms\":" + num(windGust) + ",";
  j += "\"rssi\":" + String(WiFi.RSSI()) + ",";
  j += "\"uptime_s\":" + String(millis() / 1000);
  j += "}";
  server.send(200, "application/json", j);
}

const char PAGE[] PROGMEM = R"rawliteral(
<!DOCTYPE html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Weather Station</title>
<style>
 *{box-sizing:border-box}
 body{margin:0;padding:18px;min-height:100vh;font-family:system-ui,-apple-system,sans-serif;color:#e8eef5;
  background:linear-gradient(160deg,#0d1520 0%,#16243a 100%) fixed}
 header{display:flex;align-items:center;justify-content:space-between;margin-bottom:16px}
 h1{font-size:1.3rem;margin:0;font-weight:600;letter-spacing:.02em}
 #dot{width:10px;height:10px;border-radius:50%;background:#888;display:inline-block;margin-right:6px}
 .status{font-size:.75rem;color:#8fa3b8}
 .grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(165px,1fr));gap:14px}
 .card{--c:#888;background:rgba(255,255,255,.06);border-radius:14px;padding:14px 16px;
  border-top:3px solid var(--c);box-shadow:0 4px 14px rgba(0,0,0,.25)}
 .top{display:flex;align-items:center;gap:10px}
 .ico{width:38px;height:38px;border-radius:50%;display:flex;align-items:center;justify-content:center;
  color:var(--c);background:color-mix(in srgb,var(--c) 20%,transparent)}
 .ico svg{width:22px;height:22px;fill:none;stroke:currentColor;stroke-width:2;stroke-linecap:round;stroke-linejoin:round}
 .label{font-size:.72rem;color:#9db0c4;text-transform:uppercase;letter-spacing:.06em}
 .val{font-size:2.1rem;margin-top:10px;font-weight:600;color:var(--c)}
 .val small{font-size:.9rem;color:#9db0c4;font-weight:400;margin-left:4px}
 .sub .val{font-size:1.5rem}
 .foot{margin-top:16px;font-size:.75rem;color:#8fa3b8;text-align:center}
</style></head><body>
<svg width="0" height="0" style="position:absolute"><defs>
 <symbol id="i-temp" viewBox="0 0 24 24"><path d="M14 14.76V3.5a2.5 2.5 0 0 0-5 0v11.26a4.5 4.5 0 1 0 5 0z"/></symbol>
 <symbol id="i-drop" viewBox="0 0 24 24"><path d="M12 2.69l5.66 5.66a8 8 0 1 1-11.31 0z"/></symbol>
 <symbol id="i-wind" viewBox="0 0 24 24"><path d="M9.59 4.59A2 2 0 1 1 11 8H2m10.59 11.41A2 2 0 1 0 14 16H2m15.73-8.27A2.5 2.5 0 1 1 19.5 12H2"/></symbol>
 <symbol id="i-gauge" viewBox="0 0 24 24"><path d="M3.5 17a9 9 0 1 1 17 0"/><path d="M12 15l4-5"/><circle cx="12" cy="15" r="1"/></symbol>
 <symbol id="i-gust" viewBox="0 0 24 24"><polyline points="23 6 13.5 15.5 8.5 10.5 1 18"/><polyline points="17 6 23 6 23 12"/></symbol>
 <symbol id="i-mtn" viewBox="0 0 24 24"><path d="M3 20l6-11 4 7 3-4 5 8z"/></symbol>
</defs></svg>
<header><h1>Weather Station</h1><div class="status"><span id="dot"></span><span id="s">connecting...</span></div></header>
<div class="grid">
 <div class="card" id="ct" style="--c:#ff7a45"><div class="top"><span class="ico"><svg><use href="#i-temp"/></svg></span><span class="label">Temperature</span></div>
  <div class="val"><span id="t">--</span><small>&deg;F</small></div></div>
 <div class="card" style="--c:#38bdf8"><div class="top"><span class="ico"><svg><use href="#i-drop"/></svg></span><span class="label">Humidity</span></div>
  <div class="val"><span id="h">--</span><small>%</small></div></div>
 <div class="card" style="--c:#a78bfa"><div class="top"><span class="ico"><svg><use href="#i-gauge"/></svg></span><span class="label">Pressure</span></div>
  <div class="val"><span id="p">--</span><small>inHg</small></div></div>
 <div class="card" style="--c:#84cc16"><div class="top"><span class="ico"><svg><use href="#i-mtn"/></svg></span><span class="label">Altitude</span></div>
  <div class="val"><span id="a">--</span><small>ft</small></div></div>
 <div class="card" style="--c:#2dd4bf"><div class="top"><span class="ico"><svg><use href="#i-wind"/></svg></span><span class="label">Wind</span></div>
  <div class="val"><span id="w">--</span><small>mph</small></div></div>
 <div class="card" style="--c:#fbbf24"><div class="top"><span class="ico"><svg><use href="#i-gust"/></svg></span><span class="label">Gust (10 min)</span></div>
  <div class="val"><span id="g">--</span><small>mph</small></div></div>
 <div class="card sub" style="--c:#f472b6"><div class="top"><span class="ico"><svg><use href="#i-temp"/></svg></span><span class="label">AM2302 temp</span></div>
  <div class="val"><span id="td">--</span><small>&deg;F</small></div></div>
 <div class="card sub" style="--c:#94a3b8"><div class="top"><span class="ico"><svg><use href="#i-temp"/></svg></span><span class="label">Baro chip temp</span></div>
  <div class="val"><span id="tb">--</span><small>&deg;F</small></div></div>
</div>
<div class="foot" id="f"></div>
<script>
const $=id=>document.getElementById(id);
const F=c=>c==null?null:c*9/5+32;
const set=(id,v,d)=>{$(id).textContent=(v==null)?'--':v.toFixed(d)};
const tcol=f=>f==null?'#ff7a45':'hsl('+(210-Math.max(0,Math.min(1,(f-20)/80))*210)+',85%,60%)';
async function tick(){
 try{
  const d=await (await fetch('/data')).json();
  const tf=F(d.temp_probe_c);
  set('t',tf,1); set('td',F(d.temp_dht_c),1); set('tb',F(d.temp_baro_c),1);
  set('h',d.humidity,0);
  set('p',d.pressure_hpa==null?null:d.pressure_hpa*0.02953,2);
  set('a',d.altitude_m==null?null:d.altitude_m*3.28084,0);
  set('w',d.wind_ms*2.23694,1); set('g',d.gust_ms*2.23694,1);
  $('ct').style.setProperty('--c',tcol(tf));
  $('dot').style.background='#3ddc97';
  $('s').textContent='Updated '+new Date().toLocaleTimeString();
  $('f').textContent='WiFi '+d.rssi+' dBm \u00b7 up '+Math.floor(d.uptime_s/60)+' min';
 }catch(e){
  $('dot').style.background='#ff5c5c';
  $('s').textContent='Connection lost, retrying...';
 }
}
tick();setInterval(tick,3000);
</script></body></html>
)rawliteral";

void handleRoot() { server.send_P(200, "text/html", PAGE); }

void connectWifi() {
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(HOSTNAME);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("Connecting");
  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("IP: ");
    Serial.println(WiFi.localIP());
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);

  tftSPI.begin(TFT_SCK, -1, TFT_MOSI, TFT_CS);   // no MISO needed
  tft.initR(INITR_BLACKTAB);   // if colors or edges look wrong, try INITR_GREENTAB or INITR_REDTAB
  tft.setRotation(1);          // landscape, 160 x 128
  tft.fillScreen(ST77XX_BLACK);
  tftLine(50, 2, ST77XX_WHITE, "Starting...");

  Wire.begin(PIN_SDA, PIN_SCL);
  baroOK = baro.begin();
  if (baroOK) baro.setSeaPressure(SEA_LEVEL_HPA);
  else Serial.println("MPL3115A2 not found - check wiring");

  dht.begin();
  probe.begin();
  Serial.print("1-Wire probes found: ");
  Serial.println(probe.getDeviceCount());

  pinMode(PIN_HALL, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(PIN_HALL), onPulse, FALLING);

  connectWifi();
  if (MDNS.begin(HOSTNAME)) Serial.println("mDNS: http://weather.local");

  server.on("/", handleRoot);
  server.on("/data", handleData);
  server.begin();

  lastWindMs = millis();
  updateSlowSensors();
}

void loop() {
  server.handleClient();

  if (WiFi.status() != WL_CONNECTED) {
    static uint32_t lastTry = 0;
    if (millis() - lastTry > 15000) { lastTry = millis(); WiFi.reconnect(); }
  }

  if (millis() - lastWindMs >= 3000) updateWind();

  static uint32_t lastDispMs = 0;
  if (millis() - lastDispMs >= 2000) {
    lastDispMs = millis();
    updateDisplay();
  }

  if (millis() - lastSlowMs >= 10000) {
    lastSlowMs = millis();
    updateSlowSensors();
    Serial.printf("probe %.1fC  dht %.1fC %.0f%%  baro %.1fC %.1fhPa  wind %.2f m/s\n",
                  tempProbe, tempDHT, humidity, tempBaro, pressureHpa, windSpeed);
  }
}
