#include <Arduino.h>
#include <Wire.h>
#include <DHT.h>
#include <Preferences.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// ---------- Піни ----------
const int DHT_PIN = 4;
const int RGB_R = 13;
const int RGB_G = 14;
const int RGB_B = 27;
const int BUTTON_PIN = 19;
const int PIR_PIN = 26;
// OLED: SDA = 21, SCK = 22

// ---------- Налаштування ----------
const float T_COLD = 18.0;				// нижче — холодно
const float T_HOT = 22.0;				// вище — жарко
const float HYST = 0.5;					// гістерезис
const int BRIGHT = 60;					// яскравість RGB, 0…255
const unsigned long READ_MS = 2000; // як часто читаємо DHT11
const int MAX_FAILS = 3;
const unsigned long SCREEN_ON_MS = 60000;	  // скільки екран світить без руху
const unsigned long LONG_MS = 2000;			  // утримання кнопки для скидання
const unsigned long DEBOUNCE_MS = 30;		  // захист від брязкоту
const int GRAPH_POINTS = 120;					  // точок на графіку
const unsigned long GRAPH_STEP_MS = 180000; // 3 хв на точку → 120 × 3 хв = 6 год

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
	SCR_GRAPH
};

DHT dht(DHT_PIN, DHT11);
Adafruit_SSD1306 oled(128, 64, &Wire, -1);
Preferences prefs; // пам'ять, яка не стирається при вимкненні

bool oledOk = false;
Zone zone = NORMAL;
Screen screen = SCR_NOW;
float tempC = NAN;
float hum = NAN;
float tMin = NAN;
float tMax = NAN;
int fails = 0;
unsigned long lastRead = 0;

// Екран
bool screenOn = true;
unsigned long lastActivity = 0; // коли востаннє був рух або кнопка

// Кнопка
int btnStable = HIGH;  // підтверджений стан
int btnLastRaw = HIGH; // останнє сире читання
unsigned long btnChanged = 0;
unsigned long btnDownAt = 0;
bool longDone = false; // довге натискання вже спрацювало

// Графік: кільцевий буфер
float hist[GRAPH_POINTS];
int histCount = 0; // скільки точок уже є
int histHead = 0;	 // куди пишемо наступну
float stepSum = 0; // сума показів за поточні 3 хв
int stepCnt = 0;
unsigned long lastHist = 0;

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
		setRgb(0, 0, 0); // уночі не світимо
	else if (fails >= MAX_FAILS)
		setRgb(BRIGHT, 0, BRIGHT); // фіолетовий = несправність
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
	tMin = tempC; // починаємо з поточної температури
	tMax = tempC;
	saveMinMax();
	Serial.println("Мін/макс скинуто");
}

// ================= Графік =================
void addHistoryPoint(float v)
{
	hist[histHead] = v;
	histHead = (histHead + 1) % GRAPH_POINTS; // по колу: після останньої — знову нульова
	if (histCount < GRAPH_POINTS)
		histCount++;
}

// i = 0 — найстаріша точка, histCount-1 — найновіша
float historyAt(int i)
{
	int start = (histHead - histCount + GRAPH_POINTS) % GRAPH_POINTS;
	return hist[(start + i) % GRAPH_POINTS];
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
	oled.drawCircle(x + 3, 22, 3, SSD1306_WHITE); // знак градуса
	oled.setCursor(x + 10, 20);
	oled.print("C");

	oled.setTextSize(2);
	oled.setCursor(0, 48);
	oled.printf("H %.0f%%", hum);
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

	if (histCount < 2) // для лінії потрібні дві точки
	{
		oled.setCursor(0, 30);
		oled.print("collecting data...");
		oled.setCursor(0, 42);
		oled.print("1 point / 3 min");
		return;
	}

	// Шукаємо межі, щоб графік зайняв усю висоту
	float lo = historyAt(0), hi = lo;
	for (int i = 1; i < histCount; i++)
	{
		float v = historyAt(i);
		if (v < lo)
			lo = v;
		if (v > hi)
			hi = v;
	}
	if (hi - lo < 2.0) // мінімум 2 °C, щоб шум не виглядав як стрибки
	{
		float mid = (hi + lo) / 2;
		lo = mid - 1.0;
		hi = mid + 1.0;
	}

	oled.setCursor(0, 8);
	oled.printf("%.1f..%.1f C", lo, hi);

	const int Y_TOP = 17, Y_BOT = 63;  // синя частина екрана
	int x0 = GRAPH_POINTS - histCount; // нові точки праворуч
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
	oled.drawFastVLine(GRAPH_POINTS + 1, Y_TOP, Y_BOT - Y_TOP + 1, SSD1306_WHITE); // межа «зараз»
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
	screen = (Screen)((screen + 1) % 3); // 0 → 1 → 2 → 0
	drawScreen();
}

void onLongPress()
{
	if (isnan(tempC))
		return;
	resetMinMax();
	screen = SCR_MINMAX; // показуємо результат
	drawScreen();
}

void handleButton(unsigned long now)
{
	int raw = digitalRead(BUTTON_PIN);
	if (raw != btnLastRaw) // сигнал змінився — чекаємо, поки заспокоїться
	{
		btnLastRaw = raw;
		btnChanged = now;
	}
	if (now - btnChanged < DEBOUNCE_MS)
		return;

	if (raw != btnStable) // стан підтверджено
	{
		btnStable = raw;
		if (raw == LOW) // натиснули
		{
			btnDownAt = now;
			longDone = false;
			if (!screenOn)
			{
				wake();
				longDone = true;
			} // перше натискання лише будить екран
			else
				lastActivity = now;
		}
		else if (!longDone)
			onShortPress(); // відпустили швидко
	}

	if (btnStable == LOW && !longDone && now - btnDownAt >= LONG_MS)
	{
		longDone = true; // спрацьовує один раз, ще під час утримання
		onLongPress();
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
		saveMinMax(); // пишемо в пам'ять лише коли щось змінилось

	zone = nextZone(zone, t);
	Serial.printf("T=%.1f C  H=%.0f %%  min=%.1f  max=%.1f  графік: %d т.\n",
					  tempC, hum, tMin, tMax, histCount);
	showZone();
	drawScreen();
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

	prefs.begin("meteo", false);			// розділ пам'яті "meteo"
	tMin = prefs.getFloat("tmin", NAN); // NAN, якщо ще нічого не збережено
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

	lastActivity = millis(); // після ввімкнення екран світить хвилину
	drawScreen();
	Serial.println("PIR прогрівається ~1 хв, перші спрацювання можуть бути хибними");
}

void loop()
{
	unsigned long now = millis();

	handleButton(now);

	// Рух: продовжуємо час роботи екрана
	if (digitalRead(PIR_PIN) == HIGH)
		wake();
	else if (screenOn && now - lastActivity >= SCREEN_ON_MS)
		setScreenOn(false);

	if (now - lastRead >= READ_MS)
	{
		lastRead = now;
		readSensor();
	}

	// Раз на 3 хв: середнє за цей час → нова точка графіка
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