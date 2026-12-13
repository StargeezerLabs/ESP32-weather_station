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
 body{font-family:system-ui,sans-serif;background:#10151c;color:#e8eef5;margin:0;padding:16px}
 h1{font-size:1.3rem;margin:0 0 12px}
 .grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:12px}
 .card{background:#1b2430;border-radius:10px;padding:14px}
 .label{font-size:.75rem;color:#8fa3b8;text-transform:uppercase;letter-spacing:.05em}
 .val{font-size:1.8rem;margin-top:4px}
 .small{font-size:.75rem;color:#8fa3b8;margin-top:12px}
</style></head><body>
<h1>Weather Station</h1>
<div class="grid">
 <div class="card"><div class="label">Outside temp</div><div class="val" id="t">--</div></div>
 <div class="card"><div class="label">Humidity</div><div class="val" id="h">--</div></div>
 <div class="card"><div class="label">Pressure</div><div class="val" id="p">--</div></div>
 <div class="card"><div class="label">Wind</div><div class="val" id="w">--</div></div>
 <div class="card"><div class="label">Gust (10 min)</div><div class="val" id="g">--</div></div>
 <div class="card"><div class="label">AM2302 temp</div><div class="val" id="td">--</div></div>
 <div class="card"><div class="label">Baro-chip temp</div><div class="val" id="tb">--</div></div>
</div>
<div class="small" id="s"></div>
<script>
const F=c=>c==null?'--':(c*9/5+32).toFixed(1)+' °F';
async function tick(){
 try{
  const d=await (await fetch('/data')).json();
  t.textContent=F(d.temp_probe_c);
  td.textContent=F(d.temp_dht_c);
  tb.textContent=F(d.temp_baro_c);
  h.textContent=d.humidity==null?'--':d.humidity.toFixed(0)+' %';
  p.textContent=d.pressure_hpa==null?'--':(d.pressure_hpa*0.02953).toFixed(2)+' inHg';
  w.textContent=(d.wind_ms*2.23694).toFixed(1)+' mph';
  g.textContent=(d.gust_ms*2.23694).toFixed(1)+' mph';
  s.textContent='Updated '+new Date().toLocaleTimeString()+' · WiFi '+d.rssi+' dBm · up '+Math.floor(d.uptime_s/60)+' min';
 }catch(e){s.textContent='Connection lost, retrying...';}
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