// ESP32 + OLED 0.96" (SSD1306 128x64, I2C) flip-digit clock.
// Shows HH:MM:SS with a "flap wipe" flip animation per digit + date below.
// Libraries needed (Arduino Library Manager): "Adafruit SSD1306", "Adafruit GFX Library".
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <WiFi.h>
#include <time.h>

// ---- Cau hinh anh sua truoc khi nap ----
const char* WIFI_SSID = "TEN_WIFI";
const char* WIFI_PASS = "MAT_KHAU_WIFI";
const long GMT_OFFSET_SEC = 7 * 3600;  // Vietnam UTC+7
const int DAYLIGHT_OFFSET_SEC = 0;
const uint8_t OLED_ADDR = 0x3C;  // doi thanh 0x3D neu man hinh khong len
// -----------------------------------------

#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);

// Vi tri 8 ky tu cua chuoi "HH:MM:SS" o textSize(2): moi ky tu rong 12px, cao 16px.
const int DIGIT_W = 12, DIGIT_H = 16;
const int START_X = (SCREEN_WIDTH - 8 * DIGIT_W) / 2;  // can giua
const int TIME_Y = 10;
const int DATE_Y = 44;

char prevTime[9] = "--:--:--";  // gia tri truoc do de biet o nao vua doi

// Ve 1 ky tu tinh (khong hoat hoa), dung cho dau ':'
void drawStatic(int x, int y, char c) {
  display.fillRect(x, y, DIGIT_W, DIGIT_H, SSD1306_BLACK);
  display.setTextSize(2);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(x, y);
  display.print(c);
}

// Hieu ung "lat": chu moi truot tu tren xuong che chu cu, giong tam the lat roi xuong.
void flipDigit(int x, int y, char oldCh, char newCh) {
  GFXcanvas1 bufOld(DIGIT_W, DIGIT_H), bufNew(DIGIT_W, DIGIT_H);
  bufOld.setTextSize(2);
  bufOld.setTextColor(SSD1306_WHITE);
  bufOld.setCursor(0, 0);
  bufOld.print(oldCh);
  bufNew.setTextSize(2);
  bufNew.setTextColor(SSD1306_WHITE);
  bufNew.setCursor(0, 0);
  bufNew.print(newCh);

  const int rowBytes = (DIGIT_W + 7) / 8;
  const int step = 4;  // 16/4 = 4 khung hinh, du de thay "lat"
  for (int s = 0; s <= DIGIT_H; s += step) {
    display.fillRect(x, y, DIGIT_W, DIGIT_H, SSD1306_BLACK);
    if (s > 0) display.drawBitmap(x, y, bufNew.getBuffer(), DIGIT_W, s, SSD1306_WHITE);
    if (s < DIGIT_H)
      display.drawBitmap(x, y + s, bufOld.getBuffer() + s * rowBytes, DIGIT_W, DIGIT_H - s, SSD1306_WHITE);
    display.display();
    delay(18);
  }
}

void drawDate(const struct tm& t) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%02d/%02d/%04d", t.tm_mday, t.tm_mon + 1, t.tm_year + 1900);
  display.fillRect(0, DATE_Y, SCREEN_WIDTH, 10, SSD1306_BLACK);
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  int16_t x1, y1; uint16_t w, h;
  display.getTextBounds(buf, 0, 0, &x1, &y1, &w, &h);
  display.setCursor((SCREEN_WIDTH - w) / 2, DATE_Y);
  display.print(buf);
  display.display();
}

void setup() {
  Serial.begin(115200);
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    Serial.println("Khong tim thay man hinh OLED, kiem tra day I2C/dia chi.");
    while (true) delay(1000);  // dung han o day de biet ngay la loi phan cung
  }
  display.clearDisplay();
  // ve 2 dau ':' tinh, khong hoat hoa
  drawStatic(START_X + 2 * DIGIT_W, TIME_Y, ':');
  drawStatic(START_X + 5 * DIGIT_W, TIME_Y, ':');
  display.display();

  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("Dang ket noi WiFi");
  uint32_t startAttempt = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - startAttempt < 15000) {
    delay(300);
    Serial.print(".");
  }
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("\nKhong ket noi duoc WiFi, dong ho se khong co gio dung cho den khi ket noi lai.");
  } else {
    Serial.println("\nDa ket noi WiFi, dang lay gio NTP...");
    configTime(GMT_OFFSET_SEC, DAYLIGHT_OFFSET_SEC, "pool.ntp.org", "time.google.com");
  }
}

void loop() {
  struct tm t;
  if (!getLocalTime(&t, 1000)) {
    delay(500);
    return;  // chua co gio (chua sync NTP xong) thi doi, khong ve bay
  }

  char nowTime[9];
  snprintf(nowTime, sizeof(nowTime), "%02d:%02d:%02d", t.tm_hour, t.tm_min, t.tm_sec);

  // So sanh tung vi tri ky tu, chi o nao doi moi chay hoat anh lat (tiet kiem thoi gian + dong).
  for (int i = 0; i < 8; i++) {
    if (nowTime[i] == ':') continue;  // dau ':' da ve tinh, bo qua
    if (nowTime[i] != prevTime[i]) {
      flipDigit(START_X + i * DIGIT_W, TIME_Y, prevTime[i], nowTime[i]);
    }
  }
  memcpy(prevTime, nowTime, 9);
  drawDate(t);

  delay(200);  // tranh doc lai dong ho qua nhanh trong cung 1 giay
}
