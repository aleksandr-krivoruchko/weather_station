#include <Arduino.h>
#include <Wire.h>
#include <DHT.h>
#include <Preferences.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <WiFi.h>					// NEW
#include <WebServer.h>			// NEW
#include <ESPmDNS.h>				// NEW
#include <HTTPClient.h>			// NEW
#include <WiFiClientSecure.h> // NEW
#include <ArduinoJson.h>		// NEW
#include "secrets.h"				// NEW: WIFI_SSID, WIFI_PASS

// ---------- Піни ----------
const int DHT_PIN = 4;
const int RGB_R = 13;
const int RGB_G = 14;
const int RGB_B = 27;
const int BUTTON_PIN = 19;
const int PIR_PIN = 26;
// OLED: SDA = 21, SCK = 22

// ---------- Налаштування ----------
const float T_COLD = 18.0;
const float T_HOT = 22.0;
const float HYST = 0.5;
const int BRIGHT = 60;
const unsigned long READ_MS = 2000;
const int MAX_FAILS = 3;
const unsigned long SCREEN_ON_MS = 60000;
const unsigned long LONG_MS = 2000;
const unsigned long DEBOUNCE_MS = 30;
const int GRAPH_POINTS = 120;
const unsigned long GRAPH_STEP_MS = 180000; // 3 хв на точку → 6 год

// NEW: мережа і погода
const float LAT = 48.466339; // ЗАМІНИ на координати свого міста
const float LON = 36.028124;
const unsigned long WEATHER_MS = 900000;	 // погода раз на 15 хв
const unsigned long WEATHER_RETRY = 60000; // якщо не вийшло — повтор за 1 хв
const unsigned long WIFI_RETRY_MS = 30000; // повторне підключення раз на 30 с
// NEW v4: Telegram
const unsigned long TG_POLL_MS = 3000; // як часто питаємо Telegram про нові повідомлення
const float ALERT_HIGH = 24.0;			// сповіщення «жарко»
const float ALERT_LOW = 16.0;				// сповіщення «холодно»
const float ALERT_HYST = 1.0;				// «повернулось у норму» — на 1 °C всередину

enum Zone
{
	COLD,
	NORMAL,
	HOT
};
enum Screen
{
	SCR_NOW,
	SCR_MINMAX,
	SCR_GRAPH,
	SCR_NET,
	SCREEN_COUNT
}; // NEW: SCR_NET

DHT dht(DHT_PIN, DHT11);
Adafruit_SSD1306 oled(128, 64, &Wire, -1);
Preferences prefs;
WebServer server(80); // NEW: вебсервер на стандартному порту 80

bool oledOk = false;
Zone zone = NORMAL;
Screen screen = SCR_NOW;
float tempC = NAN;
float hum = NAN;
float tMin = NAN;
float tMax = NAN;
int fails = 0;
unsigned long lastRead = 0;

bool screenOn = true;
unsigned long lastActivity = 0;

int btnStable = HIGH;
int btnLastRaw = HIGH;
unsigned long btnChanged = 0;
unsigned long btnDownAt = 0;
bool longDone = false;

float hist[GRAPH_POINTS];
int histCount = 0;
int histHead = 0;
float stepSum = 0;
int stepCnt = 0;
unsigned long lastHist = 0;

// NEW: стан мережі й погоди
bool wifiWasUp = false;
unsigned long lastWifiTry = 0;
float outTemp = NAN;
float outHum = NAN;
int outCode = -1; // код погоди WMO, -1 = невідомо
unsigned long lastWeatherTry = 0;
unsigned long lastWeatherOk = 0;
bool weatherEver = false; // чи була хоч одна вдала відповідь

// NEW: сторінка для браузера. R"(...)" — сирий рядок: лапки й переноси всередині не треба екранувати
const char PAGE[] PROGMEM = R"rawliteral(
<!DOCTYPE html><html lang="uk"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Метеостанція</title>
<style>
body{font-family:sans-serif;background:#10161f;color:#e8edf3;margin:0;padding:16px;max-width:520px}
h1{font-size:20px;margin:0 0 12px}
.row{display:flex;gap:10px;margin-bottom:10px}
.card{flex:1;background:#1b2430;border-radius:12px;padding:12px}
.lbl{font-size:13px;color:#8fa0b3}
.big{font-size:34px;font-weight:bold;margin:4px 0}
.sm{font-size:14px;color:#c4cfdb}
svg{width:100%;height:140px;background:#1b2430;border-radius:12px}
#st{font-size:12px;color:#8fa0b3;margin-top:8px}
</style></head><body>
<h1>Метеостанція</h1>
<div class="row">
 <div class="card"><div class="lbl">Кімната</div><div class="big" id="t">--</div><div class="sm" id="h"></div></div>
 <div class="card"><div class="lbl">Надворі</div><div class="big" id="ot">--</div><div class="sm" id="oh"></div></div>
</div>
<div class="row">
 <div class="card"><div class="lbl">Мінімум</div><div class="big" id="mn" style="font-size:24px">--</div></div>
 <div class="card"><div class="lbl">Максимум</div><div class="big" id="mx" style="font-size:24px">--</div></div>
</div>
<div class="lbl">Кімната, останні 6 годин</div>
<svg id="g" viewBox="0 0 120 50" preserveAspectRatio="none"></svg>
<div id="st"></div>
<script>
const f=v=>v==null?'--':v.toFixed(1)+' °C';
async function upd(){
 try{
  const d=await (await fetch('/api')).json();
  t.textContent=f(d.t); h.textContent=d.h==null?'':'Вологість '+d.h.toFixed(0)+' %';
  ot.textContent=f(d.out_t);
  oh.textContent=d.out_t==null?'немає даних':(d.out_desc+', '+d.out_h.toFixed(0)+' %');
  mn.textContent=f(d.min); mx.textContent=f(d.max);
  let p=d.hist, s='';
  if(p.length>1){
   let lo=Math.min(...p), hi=Math.max(...p);
   if(hi-lo<2){let m=(hi+lo)/2; lo=m-1; hi=m+1;}
   let x0=120-p.length;
   s='<polyline fill="none" stroke="#4fd1c5" stroke-width="1" vector-effect="non-scaling-stroke" points="'+
     p.map((v,i)=>(x0+i)+','+(48-(v-lo)/(hi-lo)*46).toFixed(1)).join(' ')+'"/>'+
     '<text x="1" y="6" font-size="5" fill="#8fa0b3">'+hi.toFixed(1)+'</text>'+
     '<text x="1" y="49" font-size="5" fill="#8fa0b3">'+lo.toFixed(1)+'</text>';
  }else s='<text x="4" y="28" font-size="5" fill="#8fa0b3">Збираю дані: 1 точка на 3 хв</text>';
  g.innerHTML=s;
  st.textContent='Оновлено '+new Date().toLocaleTimeString()+' · Wi-Fi '+d.rssi+' dBm';
 }catch(e){st.textContent='Немає зв\'язку зі станцією';}
}
upd(); setInterval(upd,5000);
</script></body></html>
)rawliteral";

// ================= RGB =================
void setRgb(int r, int g, int b)
{
	analogWrite(RGB_R, r);
	analogWrite(RGB_G, g);
	analogWrite(RGB_B, b);
}

void showZone()
{
	if (!screenOn)
		setRgb(0, 0, 0);
	else if (fails >= MAX_FAILS)
		setRgb(BRIGHT, 0, BRIGHT);
	else if (isnan(tempC))
		setRgb(0, 0, 0);
	else if (zone == COLD)
		setRgb(0, 0, BRIGHT);
	else if (zone == HOT)
		setRgb(BRIGHT, 0, 0);
	else
		setRgb(0, BRIGHT, 0);
}

Zone nextZone(Zone current, float t)
{
	if (t < T_COLD)
		return COLD;
	if (t > T_HOT)
		return HOT;
	if (current == COLD && t < T_COLD + HYST)
		return COLD;
	if (current == HOT && t > T_HOT - HYST)
		return HOT;
	return NORMAL;
}

// ================= Пам'ять =================
void saveMinMax()
{
	prefs.putFloat("tmin", tMin);
	prefs.putFloat("tmax", tMax);
}

void resetMinMax()
{
	tMin = tempC;
	tMax = tempC;
	saveMinMax();
	Serial.println("Мін/макс скинуто");
}

// ================= Графік =================
void addHistoryPoint(float v)
{
	hist[histHead] = v;
	histHead = (histHead + 1) % GRAPH_POINTS;
	if (histCount < GRAPH_POINTS)
		histCount++;
}

float historyAt(int i)
{
	int start = (histHead - histCount + GRAPH_POINTS) % GRAPH_POINTS;
	return hist[(start + i) % GRAPH_POINTS];
}

// ================= NEW: опис погоди за кодом WMO =================
// ua = true — українською (для сторінки), false — англійською (на OLED немає кирилиці)
const char *weatherText(int code, bool ua)
{
	if (code < 0)
		return ua ? "немає даних" : "no data";
	if (code == 0)
		return ua ? "ясно" : "clear";
	if (code <= 2)
		return ua ? "мінлива хмарність" : "partly cloudy";
	if (code == 3)
		return ua ? "хмарно" : "overcast";
	if (code <= 48)
		return ua ? "туман" : "fog";
	if (code <= 57)
		return ua ? "мряка" : "drizzle";
	if (code <= 67)
		return ua ? "дощ" : "rain";
	if (code <= 77)
		return ua ? "сніг" : "snow";
	if (code <= 82)
		return ua ? "злива" : "showers";
	if (code <= 86)
		return ua ? "снігопад" : "snow showers";
	return ua ? "гроза" : "thunderstorm";
}

// ================= Екрани =================
void drawNow()
{
	oled.setTextSize(2);
	oled.setCursor(0, 0);
	if (zone == COLD)
		oled.print("COLD");
	else if (zone == HOT)
		oled.print("HOT");
	else
		oled.print("NORMAL");

	oled.setTextSize(3);
	oled.setCursor(0, 20);
	oled.print(tempC, 1);
	int x = oled.getCursorX();
	oled.drawCircle(x + 3, 22, 3, SSD1306_WHITE);
	oled.setCursor(x + 10, 20);
	oled.print("C");

	oled.setTextSize(2);
	oled.setCursor(0, 48);
	oled.printf("H %.0f%%", hum);

	// NEW: вулиця, дрібно справа внизу
	oled.setTextSize(1);
	oled.setCursor(76, 48);
	oled.print("OUT");
	oled.setCursor(76, 56);
	if (isnan(outTemp))
		oled.print("--");
	else
		oled.printf("%.1f C", outTemp);
}

void drawMinMax()
{
	oled.setTextSize(2);
	oled.setCursor(0, 0);
	oled.print("MIN / MAX");

	oled.setCursor(0, 20);
	oled.printf("min %.1f", tMin);
	oled.setCursor(0, 38);
	oled.printf("max %.1f", tMax);

	oled.setTextSize(1);
	oled.setCursor(0, 56);
	oled.print("hold 2s = reset");
}

void drawGraph()
{
	oled.setTextSize(1);
	oled.setCursor(0, 0);
	oled.print("GRAPH 6h");

	if (histCount < 2)
	{
		oled.setCursor(0, 30);
		oled.print("collecting data...");
		oled.setCursor(0, 42);
		oled.print("1 point / 3 min");
		return;
	}

	float lo = historyAt(0), hi = lo;
	for (int i = 1; i < histCount; i++)
	{
		float v = historyAt(i);
		if (v < lo)
			lo = v;
		if (v > hi)
			hi = v;
	}
	if (hi - lo < 2.0)
	{
		float mid = (hi + lo) / 2;
		lo = mid - 1.0;
		hi = mid + 1.0;
	}

	oled.setCursor(0, 8);
	oled.printf("%.1f..%.1f C", lo, hi);

	const int Y_TOP = 17, Y_BOT = 63;
	int x0 = GRAPH_POINTS - histCount;
	int prevX = 0, prevY = 0;
	for (int i = 0; i < histCount; i++)
	{
		float v = historyAt(i);
		int x = x0 + i;
		int y = Y_BOT - (int)((v - lo) * (Y_BOT - Y_TOP) / (hi - lo));
		if (i > 0)
			oled.drawLine(prevX, prevY, x, y, SSD1306_WHITE);
		prevX = x;
		prevY = y;
	}
	oled.drawFastVLine(GRAPH_POINTS + 1, Y_TOP, Y_BOT - Y_TOP + 1, SSD1306_WHITE);
}

// NEW: екран мережі
void drawNet()
{
	oled.setTextSize(1);
	oled.setCursor(0, 0);
	oled.print("NETWORK");

	if (WiFi.status() != WL_CONNECTED)
	{
		oled.setCursor(0, 20);
		oled.print("Wi-Fi: no connection");
		oled.setCursor(0, 32);
		oled.print("retrying...");
		return;
	}

	oled.setCursor(0, 8);
	oled.printf("%d dBm", WiFi.RSSI());
	oled.setCursor(0, 20);
	oled.print(WiFi.localIP().toString()); // цю адресу вводиш у браузері телефона
	oled.setCursor(0, 32);
	if (isnan(outTemp))
		oled.print("OUT: --");
	else
		oled.printf("OUT: %.1f C %.0f%%", outTemp, outHum);
	oled.setCursor(0, 44);
	oled.print(weatherText(outCode, false));
	oled.setCursor(0, 56);
	if (weatherEver)
		oled.printf("upd %lu min ago", (millis() - lastWeatherOk) / 60000);
}

void drawScreen()
{
	if (!oledOk)
		return;
	oled.clearDisplay();

	if (fails >= MAX_FAILS)
	{
		oled.setTextSize(2);
		oled.setCursor(0, 0);
		oled.print("ERROR");
		oled.setCursor(0, 24);
		oled.print("No DHT11");
	}
	else if (screen == SCR_NET)
		drawNet(); // NEW: мережу видно навіть до першого виміру
	else if (isnan(tempC))
	{
		oled.setTextSize(2);
		oled.setCursor(0, 0);
		oled.print("WEATHER");
		oled.setTextSize(1);
		oled.setCursor(0, 30);
		oled.print("reading sensor...");
	}
	else if (screen == SCR_NOW)
		drawNow();
	else if (screen == SCR_MINMAX)
		drawMinMax();
	else
		drawGraph();

	oled.display();
}

// ================= Вмикання екрана =================
void setScreenOn(bool on)
{
	if (on == screenOn)
		return;
	screenOn = on;
	if (oledOk)
		oled.ssd1306_command(on ? SSD1306_DISPLAYON : SSD1306_DISPLAYOFF);
	showZone();
	if (on)
		drawScreen();
	Serial.println(on ? "Екран: увімкнено" : "Екран: вимкнено");
}

void wake()
{
	lastActivity = millis();
	setScreenOn(true);
}

// ================= Кнопка =================
void onShortPress()
{
	screen = (Screen)((screen + 1) % SCREEN_COUNT); // NEW: тепер 4 екрани
	drawScreen();
}

void onLongPress()
{
	if (isnan(tempC))
		return;
	resetMinMax();
	screen = SCR_MINMAX;
	drawScreen();
}

void handleButton(unsigned long now)
{
	int raw = digitalRead(BUTTON_PIN);
	if (raw != btnLastRaw)
	{
		btnLastRaw = raw;
		btnChanged = now;
	}
	if (now - btnChanged < DEBOUNCE_MS)
		return;

	if (raw != btnStable)
	{
		btnStable = raw;
		if (raw == LOW)
		{
			btnDownAt = now;
			longDone = false;
			if (!screenOn)
			{
				wake();
				longDone = true;
			}
			else
				lastActivity = now;
		}
		else if (!longDone)
			onShortPress();
	}

	if (btnStable == LOW && !longDone && now - btnDownAt >= LONG_MS)
	{
		longDone = true;
		onLongPress();
	}
}

// ================= NEW v4: Telegram =================
WiFiClientSecure tgClient; // одне з'єднання на весь час роботи
HTTPClient tgHttp;
unsigned long lastTgPoll = 0;
long long tgOffset = 0; // номер наступного повідомлення, яке хочемо отримати
bool tgSynced = false;	// чи пропустили старі повідомлення після ввімкнення
String tgPending = "";	// повідомлення, які ще треба надіслати
bool bootMsgQueued = false;

enum Alert
{
	AL_NONE,
	AL_HIGH,
	AL_LOW
};
Alert alertState = AL_NONE;

// Будь-який запит до Telegram: method — назва функції API, body — JSON.
// Повертає відповідь сервера або порожній рядок, якщо не вийшло
String tgRequest(const char *method, const String &body)
{
	String url = String("https://api.telegram.org/bot") + TG_TOKEN + "/" + method;
	if (!tgHttp.begin(tgClient, url))
		return "";
	tgHttp.addHeader("Content-Type", "application/json");
	int code = tgHttp.POST(body);
	String resp = "";
	if (code == 200)
		resp = tgHttp.getString();
	else
		Serial.printf("Telegram: помилка HTTP %d\n", code);
	tgHttp.end();
	return resp;
}

bool tgSend(const String &text)
{
	JsonDocument doc;
	doc["chat_id"] = TG_CHAT_ID;
	doc["text"] = text;
	JsonObject kb = doc["reply_markup"].to<JsonObject>(); // кнопка під полем введення
	kb["keyboard"][0][0]["text"] = "🌡 Статус";
	kb["resize_keyboard"] = true;

	String body;
	serializeJson(doc, body);
	return tgRequest("sendMessage", body).length() > 0;
}

// Ставить повідомлення в чергу: надішлеться, щойно буде зв'язок
void tgQueue(const String &text)
{
	if (tgPending.length() > 1000)
		return; // захист від переповнення, якщо інтернету довго немає
	if (tgPending.length() > 0)
		tgPending += "\n";
	tgPending += text;
}

String statusText()
{
	char buf[320];
	int n = 0;
	if (isnan(tempC))
		n += snprintf(buf + n, sizeof(buf) - n, "🏠 Кімната: датчик ще не відповів");
	else
		n += snprintf(buf + n, sizeof(buf) - n, "🏠 Кімната: %.1f °C, %.0f %%", tempC, hum);

	if (isnan(outTemp))
		n += snprintf(buf + n, sizeof(buf) - n, "\n\n🌤 Надворі: немає даних");
	else
		n += snprintf(buf + n, sizeof(buf) - n, "\n\n🌤 Надворі: %.1f °C, %.0f %%, %s",
						  outTemp, outHum, weatherText(outCode, true));

	if (!isnan(tMin))
		snprintf(buf + n, sizeof(buf) - n, "\n\n📉 Мін: %.1f °C   📈 Макс: %.1f °C", tMin, tMax);
	return String(buf);
}

void tgHandleMessage(long long chatId, const String &text)
{
	if (chatId != TG_CHAT_ID) // чужі повідомлення ігноруємо
	{
		Serial.printf("Telegram: повідомлення від чужого chat_id %lld: %s\n", chatId, text.c_str());
		return;
	}
	Serial.printf("Telegram: отримано \"%s\"\n", text.c_str());

	if (text == "/status" || text == "🌡 Статус")
		tgSend(statusText());
	else
		tgSend("Команди:\n/status — показники станції\nАбо натисни кнопку «🌡 Статус» внизу.");
}

void tgPoll()
{
	JsonDocument req;
	req["offset"] = tgSynced ? tgOffset : -1; // -1 = лише останнє, а все старіше Telegram забуде
	req["limit"] = 5;
	req["timeout"] = 0;
	String body;
	serializeJson(req, body);

	String resp = tgRequest("getUpdates", body);
	if (resp.length() == 0)
		return;

	JsonDocument doc;
	if (deserializeJson(doc, resp))
		return;

	for (JsonObject u : doc["result"].as<JsonArray>())
	{
		tgOffset = u["update_id"].as<long long>() + 1; // наступного разу — лише новіші
		if (!tgSynced)
			continue; // старі повідомлення після ввімкнення пропускаємо
		JsonObject msg = u["message"];
		if (msg.isNull())
			continue;
		tgHandleMessage(msg["chat"]["id"].as<long long>(), msg["text"] | "");
	}
	tgSynced = true;
}

void tgCheck(unsigned long now)
{
	if (WiFi.status() != WL_CONNECTED)
		return;
	if (now - lastTgPoll < TG_POLL_MS)
		return;
	lastTgPoll = now;

	if (tgPending.length() > 0 && TG_CHAT_ID != 0)
	{
		if (tgSend(tgPending))
			tgPending = ""; // не вийшло — спробуємо через 3 с
	}
	tgPoll();
}

// Перевіряє межі й ставить сповіщення в чергу. Гістерезис, як у кольорі RGB
void checkAlert(float t)
{
	char buf[80];
	if (alertState != AL_HIGH && t >= ALERT_HIGH)
	{
		alertState = AL_HIGH;
		snprintf(buf, sizeof(buf), "🔥 У кімнаті %.1f °C — жарко!", t);
		tgQueue(buf);
	}
	else if (alertState != AL_LOW && t <= ALERT_LOW)
	{
		alertState = AL_LOW;
		snprintf(buf, sizeof(buf), "❄️ У кімнаті %.1f °C — холодно!", t);
		tgQueue(buf);
	}
	else if ((alertState == AL_HIGH && t <= ALERT_HIGH - ALERT_HYST) ||
				(alertState == AL_LOW && t >= ALERT_LOW + ALERT_HYST))
	{
		alertState = AL_NONE;
		snprintf(buf, sizeof(buf), "✅ Температура в нормі: %.1f °C", t);
		tgQueue(buf);
	}
}

// ================= Датчик =================
void readSensor()
{
	float t = dht.readTemperature();
	float h = dht.readHumidity();

	if (isnan(t) || isnan(h))
	{
		fails++;
		Serial.printf("DHT11: помилка %d\n", fails);
		if (fails == MAX_FAILS)
		{
			showZone();
			drawScreen();
		}
		return;
	}

	fails = 0;
	tempC = t;
	hum = h;
	stepSum += t;
	stepCnt++;

	bool changed = false;
	if (isnan(tMin) || t < tMin)
	{
		tMin = t;
		changed = true;
	}
	if (isnan(tMax) || t > tMax)
	{
		tMax = t;
		changed = true;
	}
	if (changed)
		saveMinMax();

	zone = nextZone(zone, t);
	checkAlert(t); // NEW v4
	Serial.printf("T=%.1f C  H=%.0f %%  min=%.1f  max=%.1f  OUT=%.1f C\n",
					  tempC, hum, tMin, tMax, outTemp);
	showZone();
	drawScreen();
}

// ================= NEW: Wi-Fi =================
void wifiCheck(unsigned long now)
{
	bool up = (WiFi.status() == WL_CONNECTED);

	if (up && !wifiWasUp) // щойно підключились
	{
		Serial.printf("Wi-Fi: підключено, IP %s, сигнал %d dBm\n",
						  WiFi.localIP().toString().c_str(), WiFi.RSSI());
		MDNS.begin("meteo");					  // ім'я meteo.local (працює не на всіх телефонах)
		lastWeatherTry = now - WEATHER_MS; // погоду просимо одразу, без 15 хв очікування
		if (!bootMsgQueued)					  // NEW v4: лише один раз після ввімкнення
		{
			bootMsgQueued = true;
			tgQueue("✅ Станція увімкнена. Сторінка: http://" + WiFi.localIP().toString());
		}
		if (screen == SCR_NET)
			drawScreen();
	}
	if (!up && wifiWasUp)
	{
		Serial.println("Wi-Fi: зв'язок втрачено");
		if (screen == SCR_NET)
			drawScreen();
	}
	if (!up && now - lastWifiTry >= WIFI_RETRY_MS)
	{
		lastWifiTry = now;
		Serial.printf("Wi-Fi: пробую підключитися... (статус %d, мережа \"%s\")\n", WiFi.status(), WIFI_SSID);
		WiFi.disconnect();
		WiFi.begin(WIFI_SSID, WIFI_PASS);
	}
	wifiWasUp = up;
}

// ================= NEW: погода з інтернету =================
bool fetchWeather()
{
	char url[200];
	snprintf(url, sizeof(url),
				"https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
				"&current=temperature_2m,relative_humidity_2m,weather_code",
				LAT, LON);

	WiFiClientSecure client;
	client.setInsecure(); // шифруємо, але не перевіряємо сертифікат
	HTTPClient http;
	http.setTimeout(5000); // не чекаємо відповіді довше 5 с
	if (!http.begin(client, url))
		return false;

	int code = http.GET(); // 200 = «усе добре»
	if (code != 200)
	{
		Serial.printf("Погода: помилка HTTP %d\n", code);
		http.end();
		return false;
	}

	JsonDocument doc;
	DeserializationError err = deserializeJson(doc, http.getString());
	http.end();
	if (err)
	{
		Serial.printf("Погода: не розібрав JSON (%s)\n", err.c_str());
		return false;
	}

	JsonObject cur = doc["current"];
	if (cur.isNull())
		return false;
	outTemp = cur["temperature_2m"] | NAN; // | NAN — значення за замовчуванням, якщо ключа немає
	outHum = cur["relative_humidity_2m"] | NAN;
	outCode = cur["weather_code"] | -1;

	Serial.printf("Погода: %.1f C, %.0f %%, %s\n", outTemp, outHum, weatherText(outCode, true));
	return true;
}

void weatherCheck(unsigned long now)
{
	if (WiFi.status() != WL_CONNECTED)
		return;

	unsigned long wait = weatherEver ? WEATHER_MS : WEATHER_RETRY;
	if (now - lastWeatherTry < wait)
		return;
	lastWeatherTry = now;

	if (fetchWeather())
	{
		weatherEver = true;
		lastWeatherOk = millis();
		if (screen == SCR_NOW || screen == SCR_NET)
			drawScreen();
	}
	else if (weatherEver)
	{
		lastWeatherTry = now - WEATHER_MS + WEATHER_RETRY; // невдача — повтор за 1 хв
	}
}

// ================= NEW: вебсервер =================
void handleRoot()
{
	server.send_P(200, "text/html; charset=utf-8", PAGE);
}

void handleApi()
{
	JsonDocument doc; // NAN бібліотека сама запише як null
	doc["t"] = tempC;
	doc["h"] = hum;
	doc["min"] = tMin;
	doc["max"] = tMax;
	doc["out_t"] = outTemp;
	doc["out_h"] = outHum;
	doc["out_desc"] = weatherText(outCode, true);
	doc["rssi"] = WiFi.RSSI();
	JsonArray arr = doc["hist"].to<JsonArray>();
	for (int i = 0; i < histCount; i++)
		arr.add(historyAt(i));

	String out;
	serializeJson(doc, out);
	server.send(200, "application/json", out);
}

// ================= setup / loop =================
void setup()
{
	Serial.begin(115200);
	pinMode(RGB_R, OUTPUT);
	pinMode(RGB_G, OUTPUT);
	pinMode(RGB_B, OUTPUT);
	pinMode(BUTTON_PIN, INPUT_PULLUP);
	pinMode(PIR_PIN, INPUT);

	prefs.begin("meteo", false);
	tMin = prefs.getFloat("tmin", NAN);
	tMax = prefs.getFloat("tmax", NAN);
	Serial.printf("З пам'яті: min=%.1f max=%.1f\n", tMin, tMax);

	dht.begin();
	Wire.begin(21, 22);

	Wire.beginTransmission(0x3C);
	oledOk = (Wire.endTransmission() == 0);
	if (oledOk)
		oledOk = oled.begin(SSD1306_SWITCHCAPVCC, 0x3C);
	if (oledOk)
	{
		oled.setTextColor(SSD1306_WHITE);
		oled.setTextWrap(false);
	}
	else
		Serial.println("OLED не знайдено, працюю без екрана");

	// NEW: Wi-Fi і вебсервер. begin() не чекає підключення — станція працює й без мережі
	WiFi.mode(WIFI_STA);
	WiFi.setMinSecurity(WIFI_AUTH_WPA_PSK); // дозволяємо й старий WPA
	// Друкує причину, з якої роутер відмовив
	WiFi.onEvent([](WiFiEvent_t e, WiFiEventInfo_t info)
					 { Serial.printf("Wi-Fi: відмова, причина %d\n", info.wifi_sta_disconnected.reason); }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
	WiFi.begin(WIFI_SSID, WIFI_PASS);
	lastWifiTry = millis();
	server.on("/", handleRoot);
	server.on("/api", handleApi);
	server.begin();
	tgClient.setInsecure(); // NEW v4
	tgHttp.setReuse(true);	// тримаємо з'єднання відкритим між запитами
	tgHttp.setTimeout(4000);
	lastActivity = millis();
	drawScreen();
	Serial.println("PIR прогрівається ~1 хв, перші спрацювання можуть бути хибними");
}

void loop()
{
	unsigned long now = millis();

	handleButton(now);
	server.handleClient(); // NEW: відповідаємо браузеру, якщо він щось питав
	wifiCheck(now);		  // NEW
	weatherCheck(now);	  // NEW
	tgCheck(now);			  // NEW v4
	if (digitalRead(PIR_PIN) == HIGH)
		wake();
	else if (screenOn && now - lastActivity >= SCREEN_ON_MS)
		setScreenOn(false);

	if (now - lastRead >= READ_MS)
	{
		lastRead = now;
		readSensor();
	}

	if (now - lastHist >= GRAPH_STEP_MS)
	{
		lastHist = now;
		if (stepCnt > 0)
		{
			addHistoryPoint(stepSum / stepCnt);
			stepSum = 0;
			stepCnt = 0;
			if (screen == SCR_GRAPH)
				drawScreen();
		}
	}
}