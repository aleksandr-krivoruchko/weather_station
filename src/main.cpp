#include <Arduino.h>
#include <Wire.h>
#include <DHT.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// ---------- Піни ----------
const int DHT_PIN = 4;
const int RGB_R = 13;
const int RGB_G = 14;
const int RGB_B = 27;
// OLED: SDA = 21, SCK = 22

// ---------- Налаштування ----------
const float T_COLD = 18.0;				// нижче — холодно
const float T_HOT = 22.0;				// вище — жарко
const float HYST = 0.5;					// гістерезис: запас, щоб колір не смикався на межі
const int BRIGHT = 60;					// яскравість RGB, 0…255
const unsigned long READ_MS = 2000; // як часто читаємо датчик
const int MAX_FAILS = 3;				// стільки помилок поспіль = датчик не працює

enum Zone
{
	COLD,
	NORMAL,
	HOT
}; // три можливі стани

DHT dht(DHT_PIN, DHT11);
Adafruit_SSD1306 oled(128, 64, &Wire, -1);

bool oledOk = false;
Zone zone = NORMAL;
float tempC = NAN; // NAN = «ще немає числа»
float hum = NAN;
float tMin = NAN;
float tMax = NAN;
int fails = 0;
unsigned long lastRead = 0;

void setRgb(int r, int g, int b)
{
	analogWrite(RGB_R, r);
	analogWrite(RGB_G, g);
	analogWrite(RGB_B, b);
}

// Рахує нову зону з поточної зони й температури
Zone nextZone(Zone current, float t)
{
	if (t < T_COLD)
		return COLD;
	if (t > T_HOT)
		return HOT;

	// Температура між порогами. Виходимо з COLD/HOT лише із запасом HYST
	if (current == COLD && t < T_COLD + HYST)
		return COLD;
	if (current == HOT && t > T_HOT - HYST)
		return HOT;
	return NORMAL;
}

void showZone()
{
	if (zone == COLD)
		setRgb(0, 0, BRIGHT);
	else if (zone == HOT)
		setRgb(BRIGHT, 0, 0);
	else
		setRgb(0, BRIGHT, 0);
}

void drawScreen()
{
	if (!oledOk)
		return;
	oled.clearDisplay();

	// Жовта смуга (рядки 0–15): стан
	oled.setTextSize(2);
	oled.setCursor(0, 0);
	if (zone == COLD)
		oled.print("COLD");
	else if (zone == HOT)
		oled.print("HOT");
	else
		oled.print("NORMAL");

	// Синя частина: велика температура
	oled.setTextSize(3);
	oled.setCursor(0, 20);
	oled.print(tempC, 1); // 1 знак після коми
	int x = oled.getCursorX();
	oled.drawCircle(x + 3, 22, 3, SSD1306_WHITE); // знак градуса
	oled.setCursor(x + 10, 20);
	oled.print("C");

	// Нижній рядок: вологість, мінімум, максимум
	oled.setTextSize(2);
	oled.setCursor(0, 48);
	oled.printf("H %.0f%%", hum);
	oled.setTextSize(1);
	oled.setCursor(80, 48);
	oled.printf("min %.1f", tMin);
	oled.setCursor(80, 56);
	oled.printf("max %.1f", tMax);

	oled.display(); // лише тепер картинка з'являється
}

void showError()
{
	setRgb(BRIGHT, 0, BRIGHT); // фіолетовий = несправність
	if (!oledOk)
		return;
	oled.clearDisplay();
	oled.setTextSize(2);
	oled.setCursor(0, 0);
	oled.print("ERROR");
	oled.setCursor(0, 24);
	oled.print("No DHT11");
	oled.display();
}

void readSensor()
{
	float t = dht.readTemperature();
	float h = dht.readHumidity();

	if (isnan(t) || isnan(h)) // датчик не відповів
	{
		fails++;
		Serial.printf("DHT11: помилка %d\n", fails);
		if (fails >= MAX_FAILS)
			showError();
		return; // старі числа не псуємо
	}

	fails = 0;
	tempC = t;
	hum = h;
	if (isnan(tMin) || t < tMin)
		tMin = t;
	if (isnan(tMax) || t > tMax)
		tMax = t;
	zone = nextZone(zone, t);

	Serial.printf("T=%.1f C  H=%.0f %%  min=%.1f  max=%.1f\n", tempC, hum, tMin, tMax);
	showZone();
	drawScreen();
}

void setup()
{
	Serial.begin(115200);
	pinMode(RGB_R, OUTPUT);
	pinMode(RGB_G, OUTPUT);
	pinMode(RGB_B, OUTPUT);

	dht.begin();
	Wire.begin(21, 22);

	// Перевіряємо, чи відповідає дисплей
	Wire.beginTransmission(0x3C);
	oledOk = (Wire.endTransmission() == 0);
	if (oledOk)
		oledOk = oled.begin(SSD1306_SWITCHCAPVCC, 0x3C);
	if (oledOk)
	{
		oled.setTextColor(SSD1306_WHITE);
		oled.setTextWrap(false);
		oled.clearDisplay();
		oled.setTextSize(2);
		oled.setCursor(0, 0);
		oled.print("WEATHER");
		oled.display();
	}
	else
		Serial.println("OLED не знайдено, працюю без екрана");
}

void loop()
{
	if (millis() - lastRead >= READ_MS)
	{
		lastRead = millis();
		readSensor();
	}
}