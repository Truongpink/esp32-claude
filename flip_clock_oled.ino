// ESP32 + SSD1306 128x64 flip clock (non-blocking).
// Libraries: Adafruit GFX Library, Adafruit SSD1306 (Arduino Library Manager).
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <WiFi.h>
#include <time.h>

// ================= USER CONFIG =================
const char* WIFI_SSID = "TEN_WIFI";
const char* WIFI_PASSWORD = "MAT_KHAU_WIFI";
const char* NTP_SERVER_1 = "pool.ntp.org";
const char* NTP_SERVER_2 = "time.google.com";
const long GMT_OFFSET_SEC = 7L * 3600L;  // Vietnam UTC+7
const int DAYLIGHT_OFFSET_SEC = 0;
const uint8_t OLED_ADDRESS = 0x3C;       // Change to 0x3D if needed
const uint8_t OLED_CONTRAST = 180;       // 0..255
const uint32_t WIFI_RETRY_MS = 10000;
const uint16_t FLIP_DURATION_MS = 260;
// =================================================

#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
#define OLED_RESET -1

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);

constexpr int DIGIT_W = 12;
constexpr int DIGIT_H = 16;
constexpr int TIME_X = 16;  // 8 cells x 12 px = 96 px, centered
constexpr int TIME_Y = 10;
constexpr int DATE_Y = 43;
constexpr uint32_t VALID_EPOCH = 1700000000UL;

struct DigitAnimation {
  char from = ' ';
  char to = ' ';
  uint32_t startedAt = 0;
  bool active = false;
};
DigitAnimation animations[8];
char shownTime[9] = "        ";
char shownDate[11] = "";
bool oledReady = false;
bool ntpConfigured = false;
bool timeWasValid = false;
uint32_t lastWifiAttempt = 0;
uint32_t lastFrameAt = 0;
uint32_t lastSecond = 0;

void drawTextCell(int x, int y, char value) {
  display.fillRect(x, y, DIGIT_W, DIGIT_H, SSD1306_BLACK);
  display.setTextSize(2);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(x, y);
  display.write(value);
}

void makeGlyph(char value, GFXcanvas1& canvas) {
  canvas.fillScreen(0);
  canvas.setTextSize(2);
  canvas.setTextColor(1);
  canvas.setCursor(0, 0);
  canvas.write(value);
}

// Draw a glyph half, optionally compressed vertically around its outer edge.
void drawGlyphHalf(const GFXcanvas1& glyph, int x, int y,
                   int sourceY, int sourceHeight, int destY, int destHeight) {
  if (destHeight <= 0 || sourceHeight <= 0) return;
  for (int dy = 0; dy < destHeight; ++dy) {
    int sy = sourceY + (dy * sourceHeight) / destHeight;
    for (int px = 0; px < DIGIT_W; ++px) {
      if (glyph.getPixel(px, sy)) display.drawPixel(x + px, y + destY + dy, SSD1306_WHITE);
    }
  }
}

void renderFlipCell(int index, uint32_t now) {
  const int x = TIME_X + index * DIGIT_W;
  const int y = TIME_Y;
  DigitAnimation& a = animations[index];

  if (!a.active) {
    drawTextCell(x, y, shownTime[index]);
    return;
  }

  GFXcanvas1 oldGlyph(DIGIT_W, DIGIT_H);
  GFXcanvas1 newGlyph(DIGIT_W, DIGIT_H);
  makeGlyph(a.from, oldGlyph);
  makeGlyph(a.to, newGlyph);

  float progress = (float)(now - a.startedAt) / (float)FLIP_DURATION_MS;
  if (progress >= 1.0f) {
    a.active = false;
    shownTime[index] = a.to;
    drawTextCell(x, y, a.to);
    return;
  }

  display.fillRect(x, y, DIGIT_W, DIGIT_H, SSD1306_BLACK);
  if (progress < 0.5f) {
    // Old lower flap remains; old upper flap folds toward the center.
    drawGlyphHalf(oldGlyph, x, y, 8, 8, 8, 8);
    int h = (int)(8.0f * (1.0f - progress * 2.0f));
    drawGlyphHalf(oldGlyph, x, y, 0, 8, 8 - h, h);
  } else {
    // New upper flap is visible; new lower flap unfolds from the center.
    drawGlyphHalf(newGlyph, x, y, 0, 8, 0, 8);
    int h = (int)(8.0f * ((progress - 0.5f) * 2.0f));
    drawGlyphHalf(newGlyph, x, y, 8, 8, 8, h);
  }
}

void beginDigitFlip(int index, char nextValue, uint32_t now) {
  if (index == 2 || index == 5 || shownTime[index] == nextValue) return;
  DigitAnimation& a = animations[index];
  a.from = a.active ? a.to : shownTime[index];
  a.to = nextValue;
  a.startedAt = now;
  a.active = true;
}

void drawDate(const struct tm& t) {
  char date[11];
  snprintf(date, sizeof(date), "%02d/%02d/%04d",
           t.tm_mday, t.tm_mon + 1, t.tm_year + 1900);
  if (strncmp(date, shownDate, sizeof(shownDate)) == 0) return;

  strcpy(shownDate, date);
  display.fillRect(0, DATE_Y, SCREEN_WIDTH, 12, SSD1306_BLACK);
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  int16_t x1, y1;
  uint16_t w, h;
  display.getTextBounds(date, 0, 0, &x1, &y1, &w, &h);
  display.setCursor((SCREEN_WIDTH - w) / 2, DATE_Y);
  display.print(date);
}

void drawStatus(const char* message) {
  display.fillRect(0, DATE_Y, SCREEN_WIDTH, 12, SSD1306_BLACK);
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  int16_t x1, y1;
  uint16_t w, h;
  display.getTextBounds(message, 0, 0, &x1, &y1, &w, &h);
  display.setCursor((SCREEN_WIDTH - w) / 2, DATE_Y);
  display.print(message);
}

void startNtpIfConnected() {
  if (WiFi.status() != WL_CONNECTED || ntpConfigured) return;
  configTime(GMT_OFFSET_SEC, DAYLIGHT_OFFSET_SEC, NTP_SERVER_1, NTP_SERVER_2);
  ntpConfigured = true;
  Serial.println("WiFi connected; NTP synchronization requested.");
}

void maintainWiFi(uint32_t now) {
  if (WiFi.status() == WL_CONNECTED) {
    startNtpIfConnected();
    return;
  }

  ntpConfigured = false;
  if (now - lastWifiAttempt < WIFI_RETRY_MS) return;
  lastWifiAttempt = now;

  if (WIFI_SSID[0] == '\0' || strcmp(WIFI_SSID, "TEN_WIFI") == 0) {
    return;  // Keep the sketch running until credentials are configured.
  }
  Serial.println("WiFi disconnected; retrying...");
  WiFi.disconnect();
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
}

void setup() {
  Serial.begin(115200);
  Wire.begin();

  oledReady = display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDRESS);
  if (!oledReady) {
    Serial.println("OLED initialization failed. Check I2C wiring/address.");
  } else {
    display.clearDisplay();
    display.setContrast(OLED_CONTRAST);
    drawStatus("Connecting WiFi...");
    display.display();
  }

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  lastWifiAttempt = millis();
}

void loop() {
  const uint32_t now = millis();
  maintainWiFi(now);

  const time_t epoch = time(nullptr);
  const bool valid = epoch >= (time_t)VALID_EPOCH;

  if (!valid) {
    if (oledReady && !timeWasValid) {
      static uint32_t lastStatusAt = 0;
      if (now - lastStatusAt >= 1000) {
        lastStatusAt = now;
        drawStatus(WiFi.status() == WL_CONNECTED ? "Syncing NTP..." : "Waiting for WiFi...");
        display.display();
      }
    }
    timeWasValid = false;
    delay(2);
    return;
  }

  struct tm localTime;
  localtime_r(&epoch, &localTime);
  char current[9];
  snprintf(current, sizeof(current), "%02d:%02d:%02d",
           localTime.tm_hour, localTime.tm_min, localTime.tm_sec);

  if (!timeWasValid) {
    memcpy(shownTime, current, sizeof(shownTime));
    for (int i = 0; i < 8; ++i) {
      if (i == 2 || i == 5) continue;
      animations[i].active = false;
    }
    if (oledReady) {
      display.clearDisplay();
      for (int i = 0; i < 8; ++i) {
        int x = TIME_X + i * DIGIT_W;
        if (i == 2 || i == 5) drawTextCell(x, TIME_Y, ':');
        else drawTextCell(x, TIME_Y, shownTime[i]);
      }
      drawDate(localTime);
      display.display();
    }
    timeWasValid = true;
    lastSecond = (uint32_t)localTime.tm_sec;
  } else if ((uint32_t)localTime.tm_sec != lastSecond) {
    lastSecond = (uint32_t)localTime.tm_sec;
    for (int i = 0; i < 8; ++i) beginDigitFlip(i, current[i], now);
    if (oledReady) drawDate(localTime);
  }

  if (oledReady && now - lastFrameAt >= 20) {
    lastFrameAt = now;
    bool anyActive = false;
    for (int i = 0; i < 8; ++i) {
      if (i == 2 || i == 5) continue;
      if (animations[i].active) anyActive = true;
      renderFlipCell(i, now);
    }
    if (anyActive || lastSecond == (uint32_t)localTime.tm_sec) display.display();
  }

  delay(1);  // Yield to WiFi; animation timing remains millis()-based.
}
