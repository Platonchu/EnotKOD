/*
 ENOTkod - TFT firmware
 Target: ESP32 DevKit V1 / ESP-WROOM-32, ILI9341 240x320 portrait, passive buzzer GPIO13.
 Buttons: UP14 DOWN27 LEFT26 RIGHT25 A32 B33 START5 SELECT15.
 SD: CS16, Touch XPT2046: CS17 on shared SPI (SCK18, MISO19, MOSI23).
 Folders on microSD: /ENOTkod, /ENOTkod/Emulators, /ENOTkod/Emulators/nes, /ENOTkod/Emulators/gameboy, etc.
 Config on microSD: /config.json
 Required Arduino libraries: Adafruit GFX, Adafruit ILI9341.
 SD, LittleFS, EEPROM, WiFi, WebServer, HTTPClient, HTTPUpdate, Update are included with ESP32 core.
*/
#include <Wire.h>
#include <SPI.h>
#include <SD.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include <EEPROM.h>
#include <WiFi.h>
#include <WebServer.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <HTTPUpdate.h>
#include <Update.h>
#include <LittleFS.h>
#include <esp_partition.h>
#include <esp_ota_ops.h>
#include <esp_heap_caps.h>
#include <time.h>
#include <stdlib.h>
#include <math.h>
#include <vector>
#include <algorithm>
#include "cyrillic_font.h"
#ifndef ENOTKOD_OFFLINE_SIM
#include <BluetoothSerial.h>
#endif

#define PEANUT_GB_12_COLOUR 0
#define PEANUT_GB_HIGH_LCD_ACCURACY 0
#include "peanut_gb.h"

#define EEPROM_SIZE 256
const char* FW_VERSION = "v2.9.1-TFT";
const char* OTA_URL = "https://github.com/Platonchu/EnotKOD/releases/latest/download/firmware.bin";
const char* APP_STORE_URL = "https://raw.githubusercontent.com/Platonchu/EnotKOD/main/apps/index.json";
const char* APP_SCRIPT_BASE_URL = "https://raw.githubusercontent.com/Platonchu/EnotKOD/main/apps/";
const char* NOTES_FILE = "/notes.json";
const char* SONGS_FILE = "/songs.json";
const char* SD_CONFIG_FILE = "/ENOTkod/Config/setup.json";
const char* LEGACY_SD_CONFIG_FILE = "/config.json";

static constexpr long GMT_OFFSET_SEC = 3 * 3600; // UTC+3
static constexpr int DAYLIGHT_OFFSET_SEC = 0;

static constexpr int ADDR_FLAG = 0;
static constexpr int ADDR_COINS = 1;
static constexpr int ADDR_SPINS = 5;
static constexpr int ADDR_MAX_WIN = 9;
static constexpr int ADDR_FLAPPY_REC = 13;
static constexpr int ADDR_TETRIS_REC = 17;
static constexpr int ADDR_SNAKE_REC = 21;
static constexpr int ADDR_BOTTLE_REC = 25;
static constexpr int ADDR_ACHIEVEMENTS = 29;
static constexpr int ADDR_PONG_REC = 30;
static constexpr int ADDR_DINO_REC = 34;
static constexpr int ADDR_DOODLE_REC = 38;
static constexpr int ADDR_CLICKER_COUNT = 42;
static constexpr int ADDR_CLICKER_PWR = 46;
static constexpr int ADDR_CLICKER_AUTO = 50;
static constexpr int ADDR_SSID = 54;   // 32 байта (54..85)
static constexpr int ADDR_PASS = 86;   // 32 байта (86..117)

const size_t MAX_NOTES = 30;
const size_t MAX_NOTE_TOPIC_W = 40;
const size_t MAX_NOTE_BODY_W = 2500;
const size_t MAX_SONGS = 20;
const size_t MAX_SONG_TITLE_W = 32;
const size_t MAX_SONG_STEPS = 240;

const float WEATHER_LAT = 53.75f;
const float WEATHER_LON = 27.65f;

const uint16_t WEB_PORT = 80;
WebServer server(WEB_PORT);
bool webServerStarted = false;

// ENOTkod hardware: ESP32 DevKit V1 / ESP-WROOM-32
static constexpr int PIN_TFT_SCK = 18, PIN_TFT_MISO = 19, PIN_TFT_MOSI = 23;
static constexpr int PIN_TFT_CS = 21, PIN_TFT_DC = 4, PIN_TFT_RST = 22;
static constexpr int PIN_SD_CS = 16;     // microSD на общей SPI-шине
static constexpr int PIN_TOUCH_CS = 17;  // XPT2046 touch controller CS
static constexpr int PIN_BUZZER_NEW = 13;
static constexpr int PIN_STATUS_LED = 2;

Adafruit_ILI9341 enotTft(PIN_TFT_CS, PIN_TFT_DC, PIN_TFT_RST);

struct NoteItem {
  String topic;
  String body;
};

struct DrawingItem {
  String title;
  std::vector<uint8_t> pixels;
};


const uint8_t DRAWING_W = 128;
const uint8_t DRAWING_H = 64;
const size_t DRAWING_BYTES = (DRAWING_W * DRAWING_H) / 8;
const size_t MAX_DRAWINGS = 8;
std::vector<DrawingItem> drawingsList;
int activeDrawingIdx = -1;

struct SongStep {
  int freq;
  int dur;
};

struct SongItem {
  String title;
  std::vector<SongStep> steps;
};

struct ToneStep {
  int freq;
  int dur;
  int gap;
};

struct Achievement {
  const char* title;
  const char* desc;
  bool unlocked;
};

struct Point {
  int8_t x, y;
};

struct DoodlePlatform {
  float x;
  float y;
  uint8_t w;
};

struct ClickParticle {
  float x;
  float y;
  float vy;
  int val;
  uint8_t life;
};

enum GameState : uint8_t {
  ST_SPLASH,
  ST_MAIN_MENU,
  ST_GAME_SELECT,
  ST_SLOT_GAME,
  ST_SPINNING,
  ST_WIN_ANIM,
  ST_LOSE_ANIM,
  ST_NO_MONEY,
  ST_SNAKE_GAME,
  ST_SNAKE_OVER,
  ST_TETRIS_GAME,
  ST_TETRIS_OVER,
  ST_BOTTLE_GAME,
  ST_FLAPPY_GAME,
  ST_FLAPPY_OVER,
  ST_PONG_GAME,
  ST_PONG_OVER,
  ST_DINO_GAME,
  ST_DINO_OVER,
  ST_DOODLE_GAME,
  ST_DOODLE_OVER,
  ST_CLICKER_GAME,
  ST_WEB_MESSAGE,
  ST_COIN_KEYBOARD,
  ST_ACHIEVEMENTS_MENU,
  ST_RECORDS_SCREEN,
  ST_INFO_SCREEN,
  ST_CREDITS_MENU,
  ST_SETTINGS_MENU,
  ST_RESET_STEP_1,
  ST_RESET_STEP_2,
  ST_RESET_STEP_3,
  ST_WIFI_MANAGEMENT,
  ST_WIFI_CONNECTED_INFO,
  ST_WIFI_SCAN,
  ST_WIFI_LIST,
  ST_WIFI_KEYBOARD,
  ST_WIFI_CONNECTING,
  ST_WIFI_ERROR,
  ST_TEST_CONFIRM,
  ST_TEST_MELODY,
  ST_TEST_MODE,
  ST_CLOCK_MENU,
  ST_NET_CLOCK,
  ST_STOPWATCH,
  ST_TIMER_SET,
  ST_TIMER_RUNNING,
  ST_TIMER_DONE,
  ST_MUSIC_MENU,
  ST_METRONOME,
  ST_CALCULATOR,
  ST_PIANO_MODE,
  ST_PIANO_COMPOSER,
  ST_RECOVERY_MENU,
  ST_OTA_WAIT,
  ST_OTA_UPDATING,
  ST_OTA_DONE,
  ST_NOTES_LIST,
  ST_NOTE_VIEW,
  ST_DRAWINGS_MENU,
  ST_ART_VIEW,
  ST_SD_BROWSER,
  ST_IMAGE_VIEW,
  ST_EMU_NES_SELECT,
  ST_EMU_GB_SELECT,
  ST_EMU_GB_RUN,
  ST_TOOLS_MENU,
  ST_APP_STORE,
  ST_BT_PLAYER,
  ST_SCRIPT_APP
};

static const char* const MAIN_MENU_ITEMS[] = {
  "Игры",
  "Файлы",
  "Функции",
  "Web",
  "Настройки",
  "О проекте"
};
static const char* const GAME_MENU_ITEMS[] = {
  "Слоты",
  "Змейка",
  "Тетрис",
  "Баттл Флип",
  "Flappy Bird",
  "Понг",
  "Динозаврик",
  "Doodle Jump",
  "Счётчик",
  "Музыка",
  "Эмулятор NES",
  "Эмулятор GB"
};
static const size_t MAIN_MENU_ITEM_COUNT = sizeof(MAIN_MENU_ITEMS) / sizeof(MAIN_MENU_ITEMS[0]);
static const size_t GAME_MENU_ITEM_COUNT = sizeof(GAME_MENU_ITEMS) / sizeof(GAME_MENU_ITEMS[0]);

const uint8_t BTN_UP_PIN = 14;
const uint8_t BTN_DOWN_PIN = 27;
const uint8_t BTN_LEFT_PIN = 26;
const uint8_t BTN_RIGHT_PIN = 25;
const uint8_t BTN_A_PIN = 32;
const uint8_t BTN_B_PIN = 33;
const uint8_t BTN_START_PIN = 5;
const uint8_t BTN_SELECT_PIN = 15;
const uint8_t BUZZER_PIN = 13;

struct DebouncedButton {
  uint8_t pin;
  bool rawPressed;
  bool pressed;
  bool actionHandled;
  uint32_t changedAtMs;
};

static DebouncedButton debouncedButtons[] = {
  { BTN_UP_PIN, false, false, false, 0 },
  { BTN_DOWN_PIN, false, false, false, 0 },
  { BTN_LEFT_PIN, false, false, false, 0 },
  { BTN_RIGHT_PIN, false, false, false, 0 },
  { BTN_A_PIN, false, false, false, 0 },
  { BTN_B_PIN, false, false, false, 0 },
  { BTN_START_PIN, false, false, false, 0 },
  { BTN_SELECT_PIN, false, false, false, 0 }
};

static void pollDebouncedButtons() {
  const uint32_t now = millis();
  for (DebouncedButton& button : debouncedButtons) {
    const bool sample = digitalRead(button.pin) == LOW;
    if (sample != button.rawPressed) {
      button.rawPressed = sample;
      button.changedAtMs = now;
    } else if (button.pressed != sample &&
               (uint32_t)(now - button.changedAtMs) >= 28) {
      button.pressed = sample;
      if (!sample) button.actionHandled = false;
    }
  }
}

static DebouncedButton* findDebouncedButton(uint8_t pin) {
  for (DebouncedButton& button : debouncedButtons) {
    if (button.pin == pin) return &button;
  }
  return nullptr;
}

static bool debouncedButtonDown(uint8_t pin) {
  DebouncedButton* button = findDebouncedButton(pin);
  return button ? button->pressed : digitalRead(pin) == LOW;
}

static bool debouncedButtonAvailable(uint8_t pin) {
  DebouncedButton* button = findDebouncedButton(pin);
  return button && button->pressed && !button->actionHandled;
}

static void consumeDebouncedButtonPresses() {
  for (DebouncedButton& button : debouncedButtons) {
    if (button.pressed) button.actionHandled = true;
  }
}

const uint8_t ICON_COUNT = 6;
const long MAX_COINS = 500000;
const long GOD_COINS_VAL = 999999999L;
const long FIXED_SPIN_COST = 10;

bool godMode = false;
bool disabledMode = false;
volatile uint32_t stateRev = 1;
bool needsRedraw = true;

void markDirty() {
  stateRev++;
  needsRedraw = true;
}

// Appearance, profile, extra console settings & touch
static constexpr uint8_t ENOT_SETUP_MAGIC = 0xA8;
static constexpr int ENOT_THEME_ADDR = 124, ENOT_ACCENT_ADDR = 125, ENOT_SETUP_ADDR = 126;
static constexpr int ENOT_SLEEP_MODE_ADDR = 127, ENOT_AUTO_WIFI_ADDR = 128;
static constexpr int ENOT_BIRTH_DAY_ADDR = 129, ENOT_BIRTH_MONTH_ADDR = 130;
static constexpr int ENOT_NAME_ADDR = 131; // 24 байта (131..154)

enum EnotTheme : uint8_t { ENOT_DARK = 0, ENOT_LIGHT = 1 };
enum EnotAccent : uint8_t { ACC_GREEN = 0, ACC_BLUE, ACC_PURPLE, ACC_ORANGE, ACC_RED, ACC_YELLOW, ACC_CYAN };

static uint8_t enotTheme = ENOT_DARK, enotAccent = ACC_BLUE;
static uint8_t sleepTimeoutIdx = 0; // 0:30s, 1:60s, 2:300s, 3:OFF
static bool autoWifiEnabled = true;
static bool enotSetupDone = false, enotSetupScreen = false;
static uint8_t setupPage = 0;

static char enotUserName[25] = "";
static uint8_t enotBirthDay = 6;
static uint8_t enotBirthMonth = 5; // 1..12

static int8_t setupKbRow = 0, setupKbCol = 0;
static bool setupKbLatin = false;
static uint8_t setupBdayField = 0; // 0: день, 1: месяц
static bool setupNeedsRedraw = true;
static unsigned long lastSetupBtnMs = 0;

static int16_t touchX = -1, touchY = -1;
static bool touchPressed = false, touchTap = false;
static unsigned long lastTouchMs = 0;
static unsigned long lastTouchPollMs = 0;

// DMG emulator state
static std::vector<String> emuRomList;
static int emuCursor = 0;
static String emuActiveRom = "";
static String emuStatusMsg = "";
static struct gb_s gbEmulator;
static uint8_t* gbRomData = nullptr;
static size_t gbRomDataSize = 0;
static uint8_t* gbCartRamData = nullptr;
static size_t gbCartRamSize = 0;
static bool gbEmulatorReady = false;
static bool gbEmulatorError = false;
static String gbSavePath = "";
static unsigned long lastEmuTickMs = 0;
static uint16_t gbLinePixels[160];
static uint16_t gbFrameCount = 0;
extern bool upPressed, downPressed, leftPressed, rightPressed, selectPressed;

GameState gameState = ST_SPLASH;
GameState prevObservedState = ST_SPLASH;
int8_t menuCursor = 0;

static bool enotSdReady = false;
static bool statusLedOn = false;
static bool animationsEnabled = true;
static uint32_t lastAnimMs = 0;
static uint8_t animPhase = 0;
static int lastCursor = -1;
static uint32_t lastSplashFrameMs = 0;
static uint16_t splashProgressPixels = 0;
static bool splashEyesClosed = false;
static bool splashReadyLabel = false;
static uint32_t lastHeapCheckMs = 0;
extern unsigned long stateTimer;
static void saveConfigToSD();
static bool loadConfigFromSD();
static bool checkHeapSafe();
static void stopWebServer();
static void mainMenuAnimTick();
void beep(int freq, int duration);

static uint16_t enotAccentColor() {
  static const uint16_t colors[] = { 0x07E0, 0x3C7F, 0x801F, 0xFC00, 0xF800, 0xFFE0, 0x07FF };
  uint8_t idx = enotAccent % 7;
  return colors[idx];
}

static uint16_t enotBgColor() { return enotTheme == ENOT_LIGHT ? 0xF7BE : 0x0841; }

static uint16_t enotPanelColor() { return enotTheme == ENOT_LIGHT ? 0xEF7D : 0x18E5; }
static uint16_t enotPanel2Color() { return enotTheme == ENOT_LIGHT ? 0xDEDB : 0x2127; }

static uint16_t enotTextColor() { return enotTheme == ENOT_LIGHT ? 0x0841 : 0xF79E; }
static uint16_t enotMutedColor() { return enotTheme == ENOT_LIGHT ? 0x7BEF : 0x8410; }

static unsigned long getSleepTimeoutMs() {
  switch (sleepTimeoutIdx) {
    case 0: return 30000UL;
    case 1: return 60000UL;
    case 2: return 300000UL;
    default: return 0UL;
  }
}

static const char* sleepTimeoutLabel() {
  switch (sleepTimeoutIdx) {
    case 0: return "Сон: 30с";
    case 1: return "Сон: 1м";
    case 2: return "Сон: 5м";
    default: return "Сон: ВЫКЛ";
  }
}

static const char* accentNameLabel() {
  static const char* names[] = { "Зелёный", "Синий", "Фиолет", "Оранж", "Красный", "Жёлтый", "Бирюза" };
  return names[enotAccent % 7];
}

static String themeFullName() {
  static const char* adj[] = { "зелёная", "синяя", "фиолетовая", "оранжевая", "красная", "жёлтая", "бирюзовая" };
  return String(enotTheme == ENOT_LIGHT ? "Светло-" : "Тёмно-") + adj[enotAccent % 7];
}

static uint8_t daysInMonth(uint8_t m) {
  if (m == 2) return 29;
  if (m == 4 || m == 6 || m == 9 || m == 11) return 30;
  return 31;
}

static String birthdayLabel() {
  static const char* monthsGen[] = {
    "", "января", "февраля", "марта", "апреля", "мая", "июня",
    "июля", "августа", "сентября", "октября", "ноября", "декабря"
  };
  uint8_t m = constrain(enotBirthMonth, (uint8_t)1, (uint8_t)12);
  uint8_t d = constrain(enotBirthDay, (uint8_t)1, daysInMonth(m));
  return String(d) + " " + monthsGen[m];
}

static void saveConsolePrefs() {
  EEPROM.write(ENOT_THEME_ADDR, enotTheme);
  EEPROM.write(ENOT_ACCENT_ADDR, enotAccent);
  EEPROM.write(ENOT_SLEEP_MODE_ADDR, sleepTimeoutIdx);
  EEPROM.write(ENOT_AUTO_WIFI_ADDR, autoWifiEnabled ? 1 : 0);
  EEPROM.write(ENOT_BIRTH_DAY_ADDR, enotBirthDay);
  EEPROM.write(ENOT_BIRTH_MONTH_ADDR, enotBirthMonth);
  for (int i = 0; i < 24; i++) EEPROM.write(ENOT_NAME_ADDR + i, (uint8_t)enotUserName[i]);
  EEPROM.write(ENOT_SETUP_ADDR, ENOT_SETUP_MAGIC);
  EEPROM.commit();
  saveConfigToSD();
  markDirty();
}

static void loadEnotAppearance() {
  if (EEPROM.read(ENOT_SETUP_ADDR) == ENOT_SETUP_MAGIC) {
    uint8_t t = EEPROM.read(ENOT_THEME_ADDR);
    uint8_t a = EEPROM.read(ENOT_ACCENT_ADDR);
    uint8_t sl = EEPROM.read(ENOT_SLEEP_MODE_ADDR);
    uint8_t aw = EEPROM.read(ENOT_AUTO_WIFI_ADDR);
    uint8_t bd = EEPROM.read(ENOT_BIRTH_DAY_ADDR);
    uint8_t bm = EEPROM.read(ENOT_BIRTH_MONTH_ADDR);
    enotTheme = (t <= 1) ? t : ENOT_DARK;
    enotAccent = (a <= 6) ? a : ACC_BLUE;
    sleepTimeoutIdx = (sl <= 3) ? sl : 0;
    autoWifiEnabled = (aw == 0) ? false : true;
    enotBirthMonth = (bm >= 1 && bm <= 12) ? bm : 5;
    enotBirthDay = (bd >= 1 && bd <= daysInMonth(enotBirthMonth)) ? bd : 6;
    for (int i = 0; i < 24; i++) enotUserName[i] = (char)EEPROM.read(ENOT_NAME_ADDR + i);
    enotUserName[24] = '\0';
    enotSetupDone = true;
  } else {
    enotSetupDone = false;
    enotSetupScreen = true;
    setupPage = 0;
    setupNeedsRedraw = true;
  }
}

static void saveEnotAppearance() {
  enotSetupDone = true;
  enotSetupScreen = false;
  saveConsolePrefs();
  needsRedraw = true;
}

namespace CyrillicGFX {
static uint32_t nextCodepoint(const char*& p) {
  uint8_t a = (uint8_t)*p++;
  if (a < 0x80) return a;
  if ((a & 0xE0) == 0xC0 && p[0]) {
    uint8_t b = (uint8_t)*p++;
    return ((uint32_t)(a & 0x1F) << 6) | (b & 0x3F);
  }
  if ((a & 0xF0) == 0xE0 && p[0] && p[1]) {
    uint8_t b = (uint8_t)*p++, c = (uint8_t)*p++;
    return ((uint32_t)(a & 0x0F) << 12) | ((uint32_t)(b & 0x3F) << 6) | (c & 0x3F);
  }
  return '?';
}

static void printUTF8(int x, int y, const char* text, uint16_t color, uint8_t scale = 1) {
  if (!text || scale == 0) return;
  enotTft.setTextColor(color);
  enotTft.setTextSize(scale);
  enotTft.setTextWrap(false);
  for (const char* p = text; *p;) {
    uint32_t cp = nextCodepoint(p);
    if (cp == '\n') {
      x = 0;
      y += (EnotCyrillicFont::HEIGHT + 1) * scale;
      continue;
    }
    const EnotCyrillicFont::Glyph* glyph = nullptr;
    if (cp >= 0x20 && cp <= 0x7E) {
      glyph = &EnotCyrillicFont::ASCII[cp - 0x20];
    } else if (cp == 0x401) {
      glyph = &EnotCyrillicFont::CYRILLIC[0];
    } else if (cp >= 0x410 && cp <= 0x42F) {
      glyph = &EnotCyrillicFont::CYRILLIC[1 + (cp - 0x410)];
    } else if (cp >= 0x430 && cp <= 0x44F) {
      glyph = &EnotCyrillicFont::CYRILLIC[33 + (cp - 0x430)];
    } else if (cp == 0x451) {
      glyph = &EnotCyrillicFont::CYRILLIC[65];
    }
    if (glyph) {
      for (uint8_t row = 0; row < EnotCyrillicFont::HEIGHT; row++) {
        for (uint8_t col = 0; col < glyph->width; col++) {
          if (glyph->rows[row] & (1U << (glyph->width - 1 - col)))
            enotTft.fillRect(x + col * scale, y + row * scale, scale, scale, color);
        }
      }
      x += glyph->advance * scale;
      continue;
    }
    glyph = &EnotCyrillicFont::ASCII['?' - 0x20];
    for (uint8_t row = 0; row < EnotCyrillicFont::HEIGHT; row++) {
      for (uint8_t col = 0; col < glyph->width; col++) {
        if (glyph->rows[row] & (1U << (glyph->width - 1 - col)))
          enotTft.fillRect(x + col * scale, y + row * scale, scale, scale, color);
      }
    }
    x += glyph->advance * scale;
  }
}
}

class LegacyTftDisplay {
  uint16_t fg = 0xFFFF, bg = 0x1082;
  bool smallFont = false;
  int sx(int x) const { return (x * 15 + 4) / 8; }
  int sy(int y) const { return y * 5 + 8; }
  int sw(int w) const { return max(1, (w * 15 + 4) / 8); }
  int sh(int h) const { return max(1, h * 5); }

  static uint32_t nextCodepoint(const char*& text) {
    uint8_t first = (uint8_t)*text++;
    if (first < 0x80) return first;
    if ((first & 0xE0) == 0xC0 && text[0]) {
      uint8_t second = (uint8_t)*text++;
      return ((uint32_t)(first & 0x1F) << 6) | (second & 0x3F);
    }
    if ((first & 0xF0) == 0xE0 && text[0] && text[1]) {
      uint8_t second = (uint8_t)*text++;
      uint8_t third = (uint8_t)*text++;
      return ((uint32_t)(first & 0x0F) << 12) |
             ((uint32_t)(second & 0x3F) << 6) | (third & 0x3F);
    }
    if ((first & 0xF8) == 0xF0 && text[0] && text[1] && text[2]) {
      uint8_t second = (uint8_t)*text++;
      uint8_t third = (uint8_t)*text++;
      uint8_t fourth = (uint8_t)*text++;
      return ((uint32_t)(first & 0x07) << 18) |
             ((uint32_t)(second & 0x3F) << 12) |
             ((uint32_t)(third & 0x3F) << 6) | (fourth & 0x3F);
    }
    return '?';
  }

public:
  void begin() {
    SPI.begin(PIN_TFT_SCK, PIN_TFT_MISO, PIN_TFT_MOSI);
    pinMode(PIN_TOUCH_CS, OUTPUT);
    digitalWrite(PIN_TOUCH_CS, HIGH);
    pinMode(PIN_SD_CS, OUTPUT);
    digitalWrite(PIN_SD_CS, HIGH);
    enotTft.begin();
    enotTft.setRotation(0);
    bg = enotBgColor();
    fg = enotTextColor();
    enotTft.fillScreen(bg);
  }
  void enableUTF8Print() {}
  void setBusClock(uint32_t hz) { enotTft.setSPISpeed(hz); }
  void clearBuffer() {}
  void sendBuffer() {}
  void setDrawColor(uint8_t c) {
    fg = c ? enotTextColor() : enotPanelColor();
    bg = enotBgColor();
  }
  void setColor(uint16_t color) { fg = color; }
  void setFont(const uint8_t* f);
  int getUTF8Width(const char* s) {
    int chars = 0;
    while (*s) {
      nextCodepoint(s);
      chars++;
    }
    return (chars * (smallFont ? 12 : 24) + 4) / 5;
  }
  void drawUTF8(int x, int y, const char* s) {
    uint8_t textSize = smallFont ? 1 : 2;
    CyrillicGFX::printUTF8(sx(x), max(0, sy(y) - 8 * textSize), s, fg, textSize);
  }
  void drawUTF8(int x, int y, const char* s, uint16_t color, uint16_t background) {
    (void)background;
    uint16_t previous = fg;
    fg = color;
    drawUTF8(x, y, s);
    fg = previous;
  }
  void drawStr(int x, int y, const char* s) { drawUTF8(x, y, s); }
  void drawPixel(int x, int y) { enotTft.drawPixel(sx(x), sy(y), fg); }
  void drawLine(int x1, int y1, int x2, int y2) { enotTft.drawLine(sx(x1), sy(y1), sx(x2), sy(y2), fg); }
  void drawHLine(int x, int y, int w) { enotTft.drawFastHLine(sx(x), sy(y), sw(w), fg); }
  void drawVLine(int x, int y, int h) { enotTft.drawFastVLine(sx(x), sy(y), sh(h), fg); }
  void drawBox(int x, int y, int w, int h) { enotTft.fillRect(sx(x), sy(y), sw(w), sh(h), fg); }
  void drawFrame(int x, int y, int w, int h) { enotTft.drawRect(sx(x), sy(y), sw(w), sh(h), fg); }
  void drawRBox(int x, int y, int w, int h, int r) { enotTft.fillRoundRect(sx(x), sy(y), sw(w), sh(h), max(1, sx(r)), fg); }
  void drawRFrame(int x, int y, int w, int h, int r) { enotTft.drawRoundRect(sx(x), sy(y), sw(w), sh(h), max(1, sx(r)), fg); }
  void drawCircle(int x, int y, int r) { enotTft.drawCircle(sx(x), sy(y), max(1, sx(r)), fg); }
  void drawDisc(int x, int y, int r) { enotTft.fillCircle(sx(x), sy(y), max(1, sx(r)), fg); }
  void drawTriangle(int x0, int y0, int x1, int y1, int x2, int y2) {
    enotTft.fillTriangle(sx(x0), sy(y0), sx(x1), sy(y1), sx(x2), sy(y2), fg);
  }
};

LegacyTftDisplay u8g2;
static const uint8_t ENOT_FONT_LARGE[] = { 0 };
static const uint8_t ENOT_FONT_SMALL[] = { 1 };
void LegacyTftDisplay::setFont(const uint8_t* f) { smallFont = f == ENOT_FONT_SMALL; }

static bool readXpt2046(uint16_t &rx, uint16_t &ry) {
  digitalWrite(PIN_TFT_CS, HIGH);
  digitalWrite(PIN_SD_CS, HIGH);
  SPI.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
  digitalWrite(PIN_TOUCH_CS, LOW);
  auto rd = [](uint8_t cmd) -> uint16_t {
    SPI.transfer(cmd);
    uint16_t v = SPI.transfer16(0);
    return (v >> 3) & 0x0FFF;
  };
  uint16_t z1 = rd(0xB0);
  uint16_t z2 = rd(0xC0);
  uint32_t pressure = (uint32_t)z1 + 4095U - (uint32_t)z2;
  uint16_t xs[5], ys[5];
  for (int i = 0; i < 5; i++) {
    ys[i] = rd(0x90);
    xs[i] = rd(0xD0);
  }
  digitalWrite(PIN_TOUCH_CS, HIGH);
  SPI.endTransaction();
  if (z1 < 15 || z2 >= 4080 || z2 <= z1 || pressure < 60) return false;
  for (int i = 0; i < 5; i++) {
    for (int j = i + 1; j < 5; j++) {
      if (xs[j] < xs[i]) { uint16_t t = xs[i]; xs[i] = xs[j]; xs[j] = t; }
      if (ys[j] < ys[i]) { uint16_t t = ys[i]; ys[i] = ys[j]; ys[j] = t; }
    }
  }
  rx = xs[2];
  ry = ys[2];
  return rx > 80 && rx < 4015 && ry > 80 && ry < 4015;
}

static void pollEnotTouch() {
  unsigned long now = millis();
  if ((unsigned long)(now - lastTouchPollMs) < 16) return;
  lastTouchPollMs = now;
  uint16_t rx, ry;
  bool down = readXpt2046(rx, ry);
  if (!down) {
    touchPressed = false;
    return;
  }
  int x = map((int)rx, 250, 3850, 0, 239);
  int y = map((int)ry, 250, 3850, 0, 319);
  x = constrain(x, 0, 239);
  y = constrain(y, 0, 319);
  touchX = 239 - x;
  touchY = y;
  if (!touchPressed && (unsigned long)(now - lastTouchMs) > 160) {
    touchTap = true;
    lastTouchMs = now;
  }
  touchPressed = true;
}

static void setupUtf8(int x, int y, const char* text, uint16_t color, uint16_t back) {
  (void)back;
  CyrillicGFX::printUTF8(x, y, text, color, 1);
}

static const char* SETUP_KB_CYR[3][10] = {
  { "А", "Б", "В", "Г", "Д", "Е", "Ж", "З", "И", "Й" },
  { "К", "Л", "М", "Н", "О", "П", "Р", "С", "Т", "У" },
  { "Ф", "Х", "Ц", "Ч", "Ш", "Щ", "Ы", "Э", "Ю", "Я" }
};
static const char* SETUP_KB_LAT[3][10] = {
  { "A", "B", "C", "D", "E", "F", "G", "H", "I", "J" },
  { "K", "L", "M", "N", "O", "P", "Q", "R", "S", "T" },
  { "U", "V", "W", "X", "Y", "Z", "-", "_", ".", "!" }
};

static void setupAppendUtf8(const char* ch) {
  size_t curLen = strlen(enotUserName);
  size_t addLen = strlen(ch);
  if (curLen + addLen >= sizeof(enotUserName)) return;
  strcat(enotUserName, ch);
}

static void setupBackspaceUtf8() {
  size_t len = strlen(enotUserName);
  if (len == 0) return;
  size_t i = len - 1;
  while (i > 0 && ((uint8_t)enotUserName[i] & 0xC0) == 0x80) i--;
  enotUserName[i] = '\0';
}

static void drawSetupScreen() {
  uint16_t bg = enotBgColor(), panel = enotPanelColor(), txt = enotTextColor(), muted = enotMutedColor(), accent = enotAccentColor();
  uint16_t btnTxt = (enotTheme == ENOT_LIGHT && enotAccent == ACC_YELLOW) ? 0x18E3 : 0xFFFF;
  enotTft.fillScreen(bg);
  enotTft.fillRoundRect(8, 8, 224, 304, 16, panel);
  enotTft.fillRoundRect(18, 18, 204, 4, 2, accent);

  if (setupPage == 0) {
    CyrillicGFX::printUTF8(18, 52, "Привет!", txt, 2);
    setupUtf8(18, 82, "Я Енот-Код", txt, panel);
    setupUtf8(18, 112, "Настроим приставку", muted, panel);
    setupUtf8(18, 130, "под тебя.", muted, panel);
    enotTft.fillRoundRect(30, 190, 180, 44, 12, accent);
    setupUtf8(112, 208, "OK", btnTxt, accent);
    setupUtf8(18, 260, "A / касание: далее", muted, panel);
    setupUtf8(18, 278, "B / SELECT: назад", muted, panel);
  } else if (setupPage == 1) {
    setupUtf8(14, 36, "Какое твоё имя?", txt, panel);
    enotTft.fillRoundRect(14, 48, 212, 28, 7, bg);
    enotTft.drawRoundRect(14, 48, 212, 28, 7, accent);
    String nameShow = String(enotUserName) + "_";
    setupUtf8(20, 58, nameShow.c_str(), txt, bg);

    for (int r = 0; r < 3; r++) {
      for (int c = 0; c < 10; c++) {
        int kx = 10 + c * 22, ky = 88 + r * 29;
        bool sel = (setupKbRow == r && setupKbCol == c);
        uint16_t kc = sel ? accent : bg;
        enotTft.fillRoundRect(kx, ky, 20, 24, 5, kc);
        const char* ch = setupKbLatin ? SETUP_KB_LAT[r][c] : SETUP_KB_CYR[r][c];
        setupUtf8(kx + 7, ky + 9, ch, sel ? btnTxt : txt, kc);
      }
    }

    const char* ctrl[] = { "ПРОБЕЛ", "УДАЛ", setupKbLatin ? "РУС" : "ENG", "OK" };
    const int cx[] = { 10, 64, 118, 172 }, cw[] = { 50, 50, 50, 58 };
    for (int i = 0; i < 4; i++) {
      bool sel = (setupKbRow == 3 && setupKbCol == i);
      uint16_t kc = (i == 3 || sel) ? accent : bg;
      enotTft.fillRoundRect(cx[i], 176, cw[i], 30, 7, kc);
      setupUtf8(cx[i] + (i == 0 ? 7 : 8), 188, ctrl[i], (i == 3 || sel) ? btnTxt : txt, kc);
    }
    setupUtf8(12, 224, "Касание / крестовина", muted, panel);
    setupUtf8(12, 242, "A: выбрать  B: назад", muted, panel);
  } else if (setupPage == 2) {
    setupUtf8(14, 38, "День рождения?", txt, panel);
    setupUtf8(14, 58, "День и месяц", muted, panel);

    String bPreview = birthdayLabel();
    setupUtf8(14, 80, ("Выбрано: " + bPreview).c_str(), accent, panel);

    enotTft.fillRoundRect(14, 98, 102, 74, 10, bg);
    enotTft.drawRoundRect(14, 98, 102, 74, 10, setupBdayField == 0 ? accent : muted);
    setupUtf8(48, 112, "ДЕНЬ", muted, bg);
    enotTft.fillRoundRect(22, 128, 24, 32, 6, panel);
    setupUtf8(30, 140, "-", txt, panel);
    setupUtf8(58, 140, String(enotBirthDay).c_str(), txt, bg);
    enotTft.fillRoundRect(84, 128, 24, 32, 6, panel);
    setupUtf8(92, 140, "+", txt, panel);

    static const char* mShort[] = { "", "Янв", "Фев", "Мар", "Апр", "Май", "Июн", "Июл", "Авг", "Сен", "Окт", "Ноя", "Дек" };
    enotTft.fillRoundRect(124, 98, 102, 74, 10, bg);
    enotTft.drawRoundRect(124, 98, 102, 74, 10, setupBdayField == 1 ? accent : muted);
    setupUtf8(150, 112, "МЕСЯЦ", muted, bg);
    enotTft.fillRoundRect(132, 128, 24, 32, 6, panel);
    setupUtf8(140, 140, "-", txt, panel);
    setupUtf8(164, 140, mShort[constrain(enotBirthMonth, (uint8_t)1, (uint8_t)12)], txt, bg);
    enotTft.fillRoundRect(194, 128, 24, 32, 6, panel);
    setupUtf8(202, 140, "+", txt, panel);

    enotTft.fillRoundRect(40, 190, 160, 36, 10, accent);
    setupUtf8(112, 202, "OK", btnTxt, accent);
    setupUtf8(14, 252, "A: далее  B: назад", muted, panel);
  } else if (setupPage == 3) {
    setupUtf8(14, 38, "Тема оформления", txt, panel);
    enotTft.fillRoundRect(14, 86, 100, 86, 12, enotTheme == ENOT_DARK ? accent : bg);
    enotTft.fillRoundRect(126, 86, 100, 86, 12, enotTheme == ENOT_LIGHT ? accent : bg);
    setupUtf8(28, 130, "ТЁМНАЯ", enotTheme == ENOT_DARK ? btnTxt : txt, enotTheme == ENOT_DARK ? accent : bg);
    setupUtf8(140, 130, "СВЕТЛАЯ", enotTheme == ENOT_LIGHT ? btnTxt : txt, enotTheme == ENOT_LIGHT ? accent : bg);
    setupUtf8(14, 214, "L/R: выбор  A: далее", muted, panel);
    setupUtf8(14, 232, "B: назад", muted, panel);
  } else if (setupPage == 4) {
    setupUtf8(14, 38, "Любимый цвет?", txt, panel);
    const char* labels[] = { "ЗЕЛЁНЫЙ", "СИНИЙ", "ФИОЛЕТ", "ОРАНЖ", "КРАСНЫЙ", "ЖЁЛТЫЙ", "БИРЮЗА" };
    for (int i = 0; i < 7; i++) {
      int col = i % 3, row = i / 3;
      int x = 14 + col * 70, y = 70 + row * 48;
      int w = (i == 6) ? 210 : 66;
      uint8_t old = enotAccent;
      enotAccent = i;
      uint16_t c = enotAccentColor();
      enotAccent = old;
      uint16_t lt = (enotTheme == ENOT_LIGHT && i == ACC_YELLOW) ? 0x18E3 : 0xFFFF;
      enotTft.fillRoundRect(x, y, w, 34, 8, c);
      setupUtf8(x + 5, y + 12, labels[i], lt, c);
      if (enotAccent == i) enotTft.drawRoundRect(x - 2, y - 2, w + 4, 38, 9, txt);
    }
    setupUtf8(14, 230, "L/R: выбор  A: далее", muted, panel);
    setupUtf8(14, 248, "B: назад", muted, panel);
  } else {
    setupUtf8(14, 38, "Всё готово!", txt, panel);
    String uName = strlen(enotUserName) ? String(enotUserName) : String("Друг");
    setupUtf8(14, 82, ("Имя: " + uName).c_str(), txt, panel);
    setupUtf8(14, 108, ("Дата: " + birthdayLabel()).c_str(), txt, panel);
    setupUtf8(14, 134, ("Тема: " + themeFullName()).c_str(), accent, panel);
    enotTft.fillRoundRect(30, 190, 180, 42, 10, accent);
    setupUtf8(94, 208, "НАЧАТЬ", btnTxt, accent);
    setupUtf8(14, 252, "B: назад", muted, panel);
  }
  setupNeedsRedraw = false;
}

static void applySetupKbKey(int r, int c) {
  if (r < 3) {
    setupAppendUtf8(setupKbLatin ? SETUP_KB_LAT[r][c] : SETUP_KB_CYR[r][c]);
    beep(920, 20);
  } else {
    if (c == 0) setupAppendUtf8(" ");
    else if (c == 1) setupBackspaceUtf8();
    else if (c == 2) setupKbLatin = !setupKbLatin;
    else {
      if (strlen(enotUserName) == 0) strncpy(enotUserName, "Игрок", sizeof(enotUserName) - 1);
      setupPage = 2;
      beep(1100, 40);
    }
  }
  setupNeedsRedraw = true;
}

static void handleSetupInput() {
  unsigned long now = millis();
  bool btnU = debouncedButtonAvailable(BTN_UP_PIN);
  bool btnD = debouncedButtonAvailable(BTN_DOWN_PIN);
  bool btnL = debouncedButtonAvailable(BTN_LEFT_PIN);
  bool btnR = debouncedButtonAvailable(BTN_RIGHT_PIN);
  bool btnOK = debouncedButtonAvailable(BTN_A_PIN) || debouncedButtonAvailable(BTN_START_PIN);
  bool btnBack = debouncedButtonAvailable(BTN_B_PIN) || debouncedButtonAvailable(BTN_SELECT_PIN);
  const bool anySetupButton = btnU || btnD || btnL || btnR || btnOK || btnBack;
  static bool setupButtonLatched = false;
  if (!anySetupButton) setupButtonLatched = false;

  if (anySetupButton && !setupButtonLatched &&
      (unsigned long)(now - lastSetupBtnMs) > 150) {
    setupButtonLatched = true;
    lastSetupBtnMs = now;
    if (btnBack) {
      if (setupPage > 0) {
        setupPage--;
        beep(600, 35);
        setupNeedsRedraw = true;
      }
      return;
    }
    if (setupPage == 0 && btnOK) {
      setupPage = 1;
      beep(1000, 35);
      setupNeedsRedraw = true;
    } else if (setupPage == 1) {
      if (btnU) setupKbRow = (setupKbRow + 3) % 4;
      else if (btnD) setupKbRow = (setupKbRow + 1) % 4;
      else if (btnL) setupKbCol = (setupKbRow == 3) ? (setupKbCol + 3) % 4 : (setupKbCol + 9) % 10;
      else if (btnR) setupKbCol = (setupKbRow == 3) ? (setupKbCol + 1) % 4 : (setupKbCol + 1) % 10;
      else if (btnOK) applySetupKbKey(setupKbRow, setupKbCol);
      if (setupKbRow == 3 && setupKbCol > 3) setupKbCol = 3;
      setupNeedsRedraw = true;
    } else if (setupPage == 2) {
      if (btnL || btnR) setupBdayField = 1 - setupBdayField;
      else if (btnU || btnD) {
        int delta = btnU ? 1 : -1;
        if (setupBdayField == 0) {
          uint8_t mx = daysInMonth(enotBirthMonth);
          enotBirthDay = (uint8_t)(((int)enotBirthDay - 1 + delta + mx) % mx + 1);
        } else {
          enotBirthMonth = (uint8_t)(((int)enotBirthMonth - 1 + delta + 12) % 12 + 1);
          enotBirthDay = min(enotBirthDay, daysInMonth(enotBirthMonth));
        }
      } else if (btnOK) {
        setupPage = 3;
        beep(1050, 35);
      }
      setupNeedsRedraw = true;
    } else if (setupPage == 3) {
      if (btnL || btnR) enotTheme = (enotTheme == ENOT_DARK) ? ENOT_LIGHT : ENOT_DARK;
      else if (btnOK) {
        setupPage = 4;
        beep(1050, 35);
      }
      setupNeedsRedraw = true;
    } else if (setupPage == 4) {
      if (btnL || btnU) enotAccent = (uint8_t)((enotAccent + 6) % 7);
      else if (btnR || btnD) enotAccent = (uint8_t)((enotAccent + 1) % 7);
      else if (btnOK) {
        setupPage = 5;
        beep(1150, 40);
      }
      setupNeedsRedraw = true;
    } else if (setupPage == 5 && btnOK) {
      saveEnotAppearance();
      gameState = ST_SPLASH;
      stateTimer = millis();
      menuCursor = 0;
      beep(1300, 60);
      markDirty();
      return;
    }
  }

  if (!touchTap) return;
  touchTap = false;
  int x = touchX, y = touchY;

  if (setupPage == 0 && y >= 186 && y <= 238) {
    setupPage = 1;
    beep(1000, 35);
    setupNeedsRedraw = true;
  } else if (setupPage == 1) {
    if (y >= 86 && y <= 174) {
      int r = constrain((y - 88) / 29, 0, 2);
      int c = constrain((x - 10) / 22, 0, 9);
      setupKbRow = r;
      setupKbCol = c;
      applySetupKbKey(r, c);
    } else if (y >= 174 && y <= 208) {
      int c = (x < 64) ? 0 : (x < 118) ? 1 : (x < 172) ? 2 : 3;
      setupKbRow = 3;
      setupKbCol = c;
      applySetupKbKey(3, c);
    }
  } else if (setupPage == 2) {
    if (y >= 124 && y <= 164) {
      if (x >= 18 && x <= 48) {
        uint8_t mx = daysInMonth(enotBirthMonth);
        enotBirthDay = (enotBirthDay <= 1) ? mx : enotBirthDay - 1;
      } else if (x >= 82 && x <= 112) {
        uint8_t mx = daysInMonth(enotBirthMonth);
        enotBirthDay = (enotBirthDay >= mx) ? 1 : enotBirthDay + 1;
      } else if (x >= 128 && x <= 158) {
        enotBirthMonth = (enotBirthMonth <= 1) ? 12 : enotBirthMonth - 1;
        enotBirthDay = min(enotBirthDay, daysInMonth(enotBirthMonth));
      } else if (x >= 190 && x <= 220) {
        enotBirthMonth = (enotBirthMonth >= 12) ? 1 : enotBirthMonth + 1;
        enotBirthDay = min(enotBirthDay, daysInMonth(enotBirthMonth));
      }
      beep(850, 20);
      setupNeedsRedraw = true;
    } else if (y >= 186 && y <= 228) {
      setupPage = 3;
      beep(1050, 35);
      setupNeedsRedraw = true;
    }
  } else if (setupPage == 3 && y >= 82 && y <= 174) {
    enotTheme = x < 120 ? ENOT_DARK : ENOT_LIGHT;
    setupPage = 4;
    beep(1050, 35);
    setupNeedsRedraw = true;
  } else if (setupPage == 4 && y >= 66 && y <= 202) {
    int row = (y - 70) / 48;
    if (row >= 2) enotAccent = ACC_CYAN;
    else {
      int col = constrain((x - 14) / 70, 0, 2);
      enotAccent = (uint8_t)(row * 3 + col);
    }
    setupPage = 5;
    beep(1150, 40);
    setupNeedsRedraw = true;
  } else if (setupPage == 5 && y >= 186 && y <= 238) {
    saveEnotAppearance();
    gameState = ST_SPLASH;
    menuCursor = 0;
    beep(1300, 60);
    markDirty();
  }
}

static void initEnotSD() {
#ifdef ENOTKOD_OFFLINE_SIM
  enotSdReady = false;
  Serial.println("SIM_SD:optional");
  return;
#endif
  if (enotSdReady) return;
  bool mounted = false;
  const uint32_t sdFreqs[] = { 20000000, 10000000, 4000000, 1000000, 400000 };
  pinMode(PIN_TFT_CS, OUTPUT);
  digitalWrite(PIN_TFT_CS, HIGH);
  pinMode(PIN_TOUCH_CS, OUTPUT);
  digitalWrite(PIN_TOUCH_CS, HIGH);
  pinMode(PIN_SD_CS, OUTPUT);
  digitalWrite(PIN_SD_CS, HIGH);

  for (uint8_t fi = 0; fi < sizeof(sdFreqs) / sizeof(sdFreqs[0]); fi++) {
    digitalWrite(PIN_TFT_CS, HIGH);
    digitalWrite(PIN_TOUCH_CS, HIGH);
    digitalWrite(PIN_SD_CS, HIGH);
    mounted = SD.begin(PIN_SD_CS, SPI, sdFreqs[fi]);
    if (mounted && SD.cardType() != CARD_NONE) {
      Serial.printf("microSD: mounted at %lu kHz\n",
                    (unsigned long)(sdFreqs[fi] / 1000));
      break;
    }
    Serial.printf("microSD: CS=%d %lu kHz failed (begin=%s, type=%u)\n",
                  PIN_SD_CS, (unsigned long)(sdFreqs[fi] / 1000),
                  mounted ? "true" : "false",
                  mounted ? (unsigned)SD.cardType() : (unsigned)CARD_NONE);
    SD.end();
    mounted = false;
    delay(30);
  }

  if (mounted) {
    enotSdReady = true;
    const char* dirs[] = {
      "/ENOTkod",
      "/ENOTkod/Config",
      "/ENOTkod/Logs",
      "/ENOTkod/Cache",
      "/ENOTkod/Games",
      "/ENOTkod/Emulators",
      "/ENOTkod/Emulators/nes",
      "/ENOTkod/Emulators/gameboy",
      "/ENOTkod/Apps",
      "/ENOTkod/Drawings",
      "/ENOTkod/Screenshots",
      "/ENOTkod/Photos",
      "/ENOTkod/Music",
      "/ENOTkod/Updates",
      "/ENOTkod/Saves",
      "/EnotKOD",
      "/EnotKOD/Games",
      "/EnotKOD/ROMS"
    };
    for (auto d : dirs) {
      if (!SD.exists(d)) SD.mkdir(d);
    }
    Serial.printf("microSD: mounted, type=%u, size=%llu MB\n",
                  (unsigned)SD.cardType(),
                  (unsigned long long)(SD.cardSize() / (1024ULL * 1024ULL)));
  } else {
    SD.end();
    enotSdReady = false;
    Serial.printf("microSD: mount failed; expected FAT16/FAT32, SPI SCK=%d MISO=%d MOSI=%d CS=%d\n",
                  PIN_TFT_SCK, PIN_TFT_MISO, PIN_TFT_MOSI, PIN_SD_CS);
  }
  digitalWrite(PIN_TFT_CS, HIGH);
  digitalWrite(PIN_TOUCH_CS, HIGH);
  digitalWrite(PIN_SD_CS, HIGH);
}

// SD file browser & 24-bit BMP viewer
static std::vector<String> sdEntries;
static String sdCurrentPath = "/ENOTkod";
static int sdCursor = 0;
static String sdSelectedImage = "";

static bool sdIsImageName(const String &n) {
  String x = n;
  x.toLowerCase();
  return x.endsWith(".bmp") || x.endsWith(".jpg") || x.endsWith(".jpeg") || x.endsWith(".png") || x.endsWith(".webp");
}

static void sdRefreshList() {
  sdEntries.clear();
  if (!enotSdReady) return;
  digitalWrite(PIN_TOUCH_CS, HIGH);
  File dir = SD.open(sdCurrentPath);
  if (!dir || !dir.isDirectory()) {
    if (dir) dir.close();
    return;
  }
  File f = dir.openNextFile();
  while (f && sdEntries.size() < 100) {
    String n = String(f.name());
    int slash = n.lastIndexOf('/');
    if (slash >= 0) n = n.substring(slash + 1);
    if (n.length() && n[0] != '.') sdEntries.push_back((f.isDirectory() ? "[DIR] " : "") + n);
    f.close();
    f = dir.openNextFile();
  }
  dir.close();
  std::sort(sdEntries.begin(), sdEntries.end(), [](const String& a, const String& b) { return a < b; });
  if (sdCurrentPath != "/") sdEntries.insert(sdEntries.begin(), "[..]");
  sdCursor = constrain(sdCursor, 0, max(0, (int)sdEntries.size() - 1));
}

static String sdJoinPath(const String &base, const String &name) {
  if (base == "/") return base + name;
  return base + "/" + name;
}

static uint16_t sdRead16(File &f) {
  uint16_t v = (uint8_t)f.read();
  v |= (uint16_t)(uint8_t)f.read() << 8;
  return v;
}

static uint32_t sdRead32(File &f) {
  uint32_t v = (uint8_t)f.read();
  v |= (uint32_t)(uint8_t)f.read() << 8;
  v |= (uint32_t)(uint8_t)f.read() << 16;
  v |= (uint32_t)(uint8_t)f.read() << 24;
  return v;
}

static bool sdDrawBmp24(const String &path) {
  if (!enotSdReady) return false;
  digitalWrite(PIN_TOUCH_CS, HIGH);
  File f = SD.open(path, "r");
  if (!f) return false;
  if (f.read() != 'B' || f.read() != 'M') {
    f.close();
    return false;
  }
  uint32_t fileSize = sdRead32(f);
  (void)fileSize;
  sdRead32(f);
  uint32_t dataOffset = sdRead32(f);
  uint32_t dibSize = sdRead32(f);
  if (dibSize < 40) {
    f.close();
    return false;
  }
  int32_t w = (int32_t)sdRead32(f), h = (int32_t)sdRead32(f);
  uint16_t planes = sdRead16(f), depth = sdRead16(f);
  uint32_t compression = sdRead32(f);
  if (w <= 0 || h == 0 || w > 2000 || h > 2000 || planes != 1 || depth != 24 || compression != 0) {
    f.close();
    return false;
  }
  bool topDown = h < 0;
  if (h < 0) h = -h;
  uint32_t rowSize = ((w * 3 + 3) / 4) * 4;
  const int viewW = 220, viewH = 280;
  float scale = min((float)viewW / (float)w, (float)viewH / (float)h);
  int outW = max(1, (int)(w * scale));
  int outH = max(1, (int)(h * scale));
  int x0 = (240 - outW) / 2, y0 = 8 + (viewH - outH) / 2;
  enotTft.fillScreen(0x0000);
  for (int oy = 0; oy < outH; oy++) {
    int sy = (int)((float)oy / scale);
    if (sy >= h) sy = h - 1;
    uint32_t row = (uint32_t)(topDown ? sy : (h - 1 - sy)) * rowSize;
    for (int ox = 0; ox < outW; ox++) {
      int sx = (int)((float)ox / scale);
      if (sx >= w) sx = w - 1;
      f.seek(dataOffset + row + (uint32_t)sx * 3);
      uint8_t b = f.read(), g = f.read(), r = f.read();
      enotTft.drawPixel(x0 + ox, y0 + oy, enotTft.color565(r, g, b));
    }
  }
  f.close();
  enotTft.drawFastHLine(0, 294, 240, enotAccentColor());
  enotTft.setTextColor(0xFFFF, 0x0000);
  enotTft.setTextSize(1);
  enotTft.setCursor(5, 302);
  enotTft.print("BMP VIEW  |  BACK: return");
  return true;
}

static uint8_t enotGbRomRead(struct gb_s*, const uint_fast32_t address) {
  return address < gbRomDataSize ? gbRomData[address] : 0xFF;
}

static uint8_t enotGbCartRamRead(struct gb_s*, const uint_fast32_t address) {
  return gbCartRamData && address < gbCartRamSize ? gbCartRamData[address] : 0xFF;
}

static void enotGbCartRamWrite(struct gb_s*, const uint_fast32_t address, const uint8_t value) {
  if (gbCartRamData && address < gbCartRamSize) gbCartRamData[address] = value;
}

static void enotGbError(struct gb_s*, const enum gb_error_e error, const uint16_t address) {
  gbEmulatorError = true;
  Serial.printf("Game Boy core error %u at 0x%04X\n", (unsigned)error, address);
}

static void enotGbDrawLine(struct gb_s*, const uint8_t* shades, const uint_fast8_t line) {
  static const uint16_t palette[4] = { 0x0841, 0x4328, 0x9E73, 0xFFFF };
  if (line >= 144) return;
  for (uint_fast16_t x = 0; x < 160; x++) gbLinePixels[x] = palette[shades[x] & LCD_COLOUR];
  enotTft.startWrite();
  enotTft.setAddrWindow(40, 88 + line, 160, 1);
  enotTft.writePixels(gbLinePixels, 160, true);
  enotTft.endWrite();
}

static String gbSavePathFor(const String& filename) {
  String base = filename;
  int dot = base.lastIndexOf('.');
  if (dot > 0) base.remove(dot);
  for (size_t i = 0; i < base.length(); i++) {
    char c = base[i];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') || c == '_' || c == '-')) base.setCharAt(i, '_');
  }
  return String("/ENOTkod/Saves/") + base + ".sav";
}

static void saveGbRam() {
  if (!gbCartRamData || gbCartRamSize == 0 || !enotSdReady || gbSavePath.length() == 0) return;
  digitalWrite(PIN_TOUCH_CS, HIGH);
  File f = SD.open(gbSavePath, "w");
  if (!f) {
    emuStatusMsg = "Не удалось записать сохранение";
    return;
  }
  size_t written = f.write(gbCartRamData, gbCartRamSize);
  f.flush();
  f.close();
  if (written != gbCartRamSize) emuStatusMsg = "Сохранение записано не полностью";
  else emuStatusMsg = "Сохранение записано";
}

static void freeGbEmulator(bool saveRam) {
  if (saveRam) saveGbRam();
  if (gbCartRamData) free(gbCartRamData);
  if (gbRomData) free(gbRomData);
  gbCartRamData = nullptr;
  gbRomData = nullptr;
  gbCartRamSize = 0;
  gbRomDataSize = 0;
  gbEmulatorReady = false;
  gbSavePath = "";
  noTone(BUZZER_PIN);
}

static void scanEmulatorRoms(bool isGb) {
  emuRomList.clear();
  emuCursor = 0;
  if (!isGb) {
    emuStatusMsg = "NES: эмулятор пока не поддерживается";
    return;
  }
  if (!enotSdReady) {
    emuStatusMsg = "microSD не подключена";
    return;
  }
  digitalWrite(PIN_TOUCH_CS, HIGH);
  const char* folder = "/ENOTkod/Emulators/gameboy";
  if (!SD.exists(folder)) SD.mkdir(folder);
  File dir = SD.open(folder);
  if (!dir || !dir.isDirectory()) {
    if (dir) dir.close();
    emuStatusMsg = "Папка Game Boy не найдена";
    return;
  }
  File f = dir.openNextFile();
  while (f && emuRomList.size() < 80) {
    if (!f.isDirectory()) {
      String name = String(f.name());
      int slash = name.lastIndexOf('/');
      if (slash >= 0) name = name.substring(slash + 1);
      String lower = name;
      lower.toLowerCase();
      if (name.length() > 0 && name[0] != '.' && lower.endsWith(".gb")) emuRomList.push_back(name);
    }
    f.close();
    f = dir.openNextFile();
  }
  dir.close();
  std::sort(emuRomList.begin(), emuRomList.end(), [](const String& a, const String& b) { return a < b; });
  emuStatusMsg = emuRomList.empty() ? "Скопируй ROM .gb в /ENOTkod/Emulators/gameboy"
                                   : "Найдено ROM: " + String(emuRomList.size());
}

static bool launchEmulatorRom(bool isGb, const String& filename) {
  freeGbEmulator(false);
  if (!isGb) {
    emuStatusMsg = "NES: эмулятор пока не поддерживается";
    return false;
  }
  if (!enotSdReady) {
    emuStatusMsg = "Нет microSD";
    return false;
  }
  digitalWrite(PIN_TOUCH_CS, HIGH);
  const String fullPath = String("/ENOTkod/Emulators/gameboy/") + filename;
  File f = SD.open(fullPath, FILE_READ);
  if (!f) {
    emuStatusMsg = "Ошибка открытия ROM";
    return false;
  }
  const size_t romSize = f.size();
  const size_t freeHeap = ESP.getFreeHeap();
  const size_t largestBlock = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  if (romSize < 0x150 || romSize > freeHeap || romSize > largestBlock ||
      freeHeap - romSize < 70000 || largestBlock < romSize + 4096) {
    f.close();
    emuStatusMsg = "ROM слишком велика для свободной RAM";
    return false;
  }

  gbRomData = (uint8_t*)malloc(romSize);
  if (!gbRomData) {
    f.close();
    emuStatusMsg = "Не удалось выделить RAM для ROM";
    return false;
  }
  gbRomDataSize = romSize;
  size_t bytesRead = f.read(gbRomData, romSize);
  f.close();
  if (bytesRead != romSize) {
    emuStatusMsg = "Ошибка чтения ROM";
    freeGbEmulator(false);
    return false;
  }

  gbEmulatorError = false;
  const enum gb_init_error_e initResult =
    gb_init(&gbEmulator, enotGbRomRead, enotGbCartRamRead, enotGbCartRamWrite, enotGbError, nullptr);
  if (initResult != GB_INIT_NO_ERROR) {
    emuStatusMsg = initResult == GB_INIT_CARTRIDGE_UNSUPPORTED
      ? "Тип картриджа не поддерживается"
      : "Проверка заголовка ROM не пройдена";
    freeGbEmulator(false);
    return false;
  }

  gbCartRamSize = (size_t)gb_get_save_size(&gbEmulator);
  if (gbCartRamSize > 0) {
    if (gbCartRamSize > ESP.getFreeHeap() || ESP.getFreeHeap() - gbCartRamSize < 60000) {
      emuStatusMsg = "Недостаточно RAM для памяти картриджа";
      freeGbEmulator(false);
      return false;
    }
    gbCartRamData = (uint8_t*)malloc(gbCartRamSize);
    if (!gbCartRamData) {
      emuStatusMsg = "Не удалось выделить RAM сохранения";
      freeGbEmulator(false);
      return false;
    }
    memset(gbCartRamData, 0xFF, gbCartRamSize);
    gbSavePath = gbSavePathFor(filename);
    if (enotSdReady && SD.exists(gbSavePath)) {
      File save = SD.open(gbSavePath, FILE_READ);
      if (save) {
        size_t loaded = save.read(gbCartRamData, gbCartRamSize);
        save.close();
        if (loaded != gbCartRamSize) emuStatusMsg = "Файл сохранения имеет другой размер";
      }
    }
  }

  gb_init_lcd(&gbEmulator, enotGbDrawLine);
  gbEmulator.direct.frame_skip = true;
  gbEmulatorReady = true;
  lastEmuTickMs = millis();
  char title[17] = {0};
  gb_get_rom_name(&gbEmulator, title);
  emuActiveRom = title[0] ? String(title) : filename;
  emuStatusMsg = "DMG: 30 FPS, звук игры отключён";
  return true;
}

static void updateGbInput() {
  uint8_t keys = 0xFF;
#ifdef ENOTKOD_OFFLINE_SIM
  if (leftPressed) keys &= (uint8_t)~JOYPAD_LEFT;
  if (rightPressed) keys &= (uint8_t)~JOYPAD_RIGHT;
  if (upPressed) keys &= (uint8_t)~JOYPAD_UP;
  if (downPressed) keys &= (uint8_t)~JOYPAD_DOWN;
  if (selectPressed) keys &= (uint8_t)~JOYPAD_A;
#else
  if (debouncedButtonDown(BTN_LEFT_PIN)) keys &= (uint8_t)~JOYPAD_LEFT;
  if (debouncedButtonDown(BTN_RIGHT_PIN)) keys &= (uint8_t)~JOYPAD_RIGHT;
  if (debouncedButtonDown(BTN_UP_PIN)) keys &= (uint8_t)~JOYPAD_UP;
  if (debouncedButtonDown(BTN_DOWN_PIN)) keys &= (uint8_t)~JOYPAD_DOWN;
  if (debouncedButtonDown(BTN_A_PIN)) keys &= (uint8_t)~JOYPAD_A;
  if (debouncedButtonDown(BTN_B_PIN)) keys &= (uint8_t)~JOYPAD_B;
  if (debouncedButtonDown(BTN_SELECT_PIN)) keys &= (uint8_t)~JOYPAD_SELECT;
  if (debouncedButtonDown(BTN_START_PIN)) keys &= (uint8_t)~JOYPAD_START;
#endif
  gbEmulator.direct.joypad = keys;
}

static void stepEmulatorTick(bool isGb) {
  if (!isGb || !gbEmulatorReady) return;
  const unsigned long now = millis();
  if ((unsigned long)(now - lastEmuTickMs) < 16) return;
  lastEmuTickMs = now;
  updateGbInput();
  gb_run_frame(&gbEmulator);
  gbFrameCount++;
  if (gbEmulatorError) {
    freeGbEmulator(true);
    gameState = ST_EMU_GB_SELECT;
    emuStatusMsg = "Игра остановлена из-за ошибки ядра";
    markDirty();
  }
}

static void renderEmulatorScreens() {
  const uint16_t bg = enotBgColor(), panel = enotPanelColor(), txt = enotTextColor(), accent = enotAccentColor();
  if (gameState == ST_EMU_NES_SELECT) {
    enotTft.fillScreen(bg);
    enotTft.fillRect(0, 0, 240, 28, panel);
    CyrillicGFX::printUTF8(8, 8, "Эмулятор NES", txt, 1);
    CyrillicGFX::printUTF8(12, 72, "NES пока не поддерживается", txt, 1);
    CyrillicGFX::printUTF8(12, 96, "Заглушку предпросмотра удалил.", txt, 1);
    CyrillicGFX::printUTF8(12, 292, "B/SELECT: назад", txt, 1);
    return;
  }
  if (gameState == ST_EMU_GB_SELECT) {
    enotTft.fillScreen(bg);
    enotTft.fillRect(0, 0, 240, 28, panel);
    enotTft.drawFastHLine(0, 27, 240, accent);
    CyrillicGFX::printUTF8(8, 8, "GAME BOY ROM", txt, 1);
    if (emuRomList.empty()) {
      CyrillicGFX::printUTF8(8, 50, emuStatusMsg.c_str(), txt, 1);
      CyrillicGFX::printUTF8(8, 80, "A: обновить список", txt, 1);
    } else {
      const int total = (int)emuRomList.size();
      const int startIdx = constrain(emuCursor - 3, 0, max(0, total - 8));
      for (int i = 0; i < 8 && startIdx + i < total; i++) {
        const int idx = startIdx + i, y = 34 + i * 32;
        const bool selected = idx == emuCursor;
        enotTft.fillRoundRect(6, y, 228, 27, 5, selected ? accent : panel);
        CyrillicGFX::printUTF8(12, y + 7, emuRomList[idx].c_str(), selected ? 0xFFFF : txt, 1);
      }
    }
    CyrillicGFX::printUTF8(8, 302, "A: запуск  B: назад", txt, 1);
    return;
  }
  if (gameState == ST_EMU_GB_RUN) {
    enotTft.fillScreen(0x0000);
    enotTft.drawRect(39, 87, 162, 146, accent);
    enotTft.fillRect(0, 244, 240, 76, bg);
    CyrillicGFX::printUTF8(8, 250, emuActiveRom.c_str(), txt, 1);
    CyrillicGFX::printUTF8(8, 270, emuStatusMsg.c_str(), enotMutedColor(), 1);
    CyrillicGFX::printUTF8(8, 300, "Удерживай SELECT: выход", txt, 1);
  }
}

// Forward declarations
void loadSettings();
void saveGameData();
void resetSaveData();
void unlockAchievement(uint8_t id);
void applyGodMode(bool enable);
void applyDisabledMode(bool enable);
void startSpin();
void handleSpinning();
void checkWin();
void handleButtons();
void renderDisplay();
void drawHeaderBar(const char* title, const char* badge = nullptr);
void drawFooterHint(const char* leftHint, const char* rightHint = nullptr);
void drawMenuIcon(int menuType, int idx, int x, int y, bool inverted);
void drawMenuRow(int idx, int curIdx, int yPos, const char* label, int menuType = -1);
void drawScrollIndicator(int curIdx, int totalItems);
void drawBottleGraphic(int cx, int cy, float angle);
void drawArchLogo(int x, int y);
void startArchScreensaver();
void updateArchScreensaver();
void wakeScreen();
void performClickerTap(bool withSound);
void resetClickerCounter(bool withSound);
void updateClicker(unsigned long now);
int midiToFreq(int midiNote);
String midiToLabel(int midiNote);
void playMidiNote(int midiNote, int durMs = 200);
void triggerPauseStep(int durMs = 240);
void startSongPlayback(int songIdx);
void stopSongPlayback();
void updateSongPlayback(unsigned long now);
void stopMetronome(bool goToMenu = false);
void setMetronomeBpm(int nextBpm);
void updateMetronome(unsigned long now);
static void loadAppStoreCatalog();
static void drawAppStore();
void startToneSeq(const ToneStep* seq, uint8_t len, bool returnToTest = false);
void updateToneSeq(unsigned long now);
void playWinSound();
void playLoseSound();
void playJackpotSound();
void playJingleBells();
void startSnake();
void updateSnake();
void spawnFood();
void startTetris();
void updateTetris();
void spawnTetrisPiece();
void startFlappy();
void updateFlappy();
void startPong();
void updatePong();
void startDino();
void updateDino();
void spawnCactus();
void startDoodle();
void updateDoodle();
void syncNtpTime(bool force = false);
void fetchWeatherIfNeeded(bool force = false);
String wmoCodeToCondition(int code);
void runUrlOtaUpdate();
void scanWifiNetworksSafe(bool allowRetry = true);
void pollWifiScanAsync(unsigned long now);
void evaluateCalcExpression(const char* expr);
void appendCalcChar(char ch);
void backspaceCalcExpr();
void getRotatedShape(int shape, int rot, byte outMat[4][4]);
bool checkTetrisCollision(int px, int py, int rot);
void mergeTetrisPiece();
void clearTetrisLines();
void adjustTimerField(int delta);
unsigned long getCurrentStopwatchMs();
unsigned long getCurrentTimerRemainingMs();
void ensureWebServerStarted();
void activateWebServerOnDemand();
void serviceWebServer(unsigned long now);
void setupWebServerRoutes();
int getMaxMenuItem(GameState st);
String escapeJsonStr(const String& s);
void initStorage();
void loadNotesFromFs();
void saveNotesToFs();
void addOrUpdateNote(const String& topic, const String& body);
void deleteNoteByIndex(int idx);
void buildNoteLines(const String& text, std::vector<String>& linesOut, size_t maxCharsPerLine = 20);
void loadSongsFromFs();
void loadDrawingsFromFs();
bool saveDrawingToFs(const DrawingItem& item, int index);
String buildDrawingsJson();
bool saveSongsToFs(String* errOut = nullptr);
int addOrUpdateSong(const String& title, const std::vector<SongStep>& steps, String* errOut = nullptr);
void deleteSongByIndex(int idx);
int importSongsFromJson(const String& rawJson, String* errOut = nullptr);
bool isAnyActiveGameState(GameState st);
void exitCurrentGameToSelect();

static void sdOpenSelected() {
  if (sdCursor < 0 || sdCursor >= (int)sdEntries.size()) return;
  String item = sdEntries[sdCursor];
  if (item == "[..]") {
    int k = sdCurrentPath.lastIndexOf('/');
    sdCurrentPath = (k <= 0) ? "/" : sdCurrentPath.substring(0, k);
    sdRefreshList();
    markDirty();
    return;
  }
  bool isDir = item.startsWith("[DIR] ");
  if (isDir) item = item.substring(6);
  String full = sdJoinPath(sdCurrentPath, item);
  if (isDir) {
    sdCurrentPath = full;
    sdCursor = 0;
    sdRefreshList();
    markDirty();
    return;
  }
  if (sdIsImageName(item)) {
    sdSelectedImage = full;
    gameState = ST_IMAGE_VIEW;
    markDirty();
  }
}

std::vector<NoteItem> notesList;
std::vector<SongItem> songsList;

bool fsReady = false;
String fsInitMsg = "Не инициализировано";
int noteCursor = 0;
int activeNoteIdx = -1;
int noteScrollLine = 0;

int wifiNetCount = 0;
bool wifiScanActive = false;
unsigned long wifiScanStartMs = 0;
uint8_t wifiScanRetries = 0;
uint8_t wifiConnectAttempts = 0;

int kbRow = 0;
int kbCol = 0;
uint8_t kbPage = 0;
char inputPassword[33] = "";
char inputCoinStr[10] = "";
char targetSsid[32] = "";
char currentSsid[32] = "";
char currentPass[32] = "";
String ipAddressStr = "ОФФЛАЙН";
String lastWebStatus = "Готово к работе";
String webBannerText = "";
unsigned long webBannerUntilMs = 0;
bool ntpConfigured = false;

char cachedTimeBuf[16] = "--:--:--";
char cachedDateBuf[24] = "--.--.----";
bool cachedTimeValid = false;
unsigned long lastClockPollMs = 0;

bool weatherValid = false;
float weatherTempC = 0.0f;
String weatherCondition = "Нет данных";
unsigned long lastWeatherMs = 0;
const unsigned long WEATHER_REFRESH_MS = 15UL * 60UL * 1000UL;

bool otaArmed = false;
bool otaStartFailed = false;
bool otaWriteFailed = false;
size_t otaUploadedBytes = 0;
int otaProgressPct = 0;
unsigned long lastOtaUiMs = 0;
unsigned long restartAtMs = 0;

const ToneStep WIN_SEQ[] = {
  { 659, 90, 20 }, { 784, 90, 20 }, { 988, 90, 20 }, { 1318, 90, 20 }, { 1046, 90, 20 }, { 1318, 90, 0 }
};
const ToneStep LOSE_SEQ[] = {
  { 392, 130, 30 }, { 349, 130, 30 }, { 330, 130, 30 }, { 262, 260, 0 }
};
const ToneStep JACKPOT_SEQ[] = {
  { 523, 80, 25 }, { 659, 80, 25 }, { 784, 80, 25 }, { 1046, 120, 25 }, { 784, 80, 25 }, { 1046, 80, 25 }, { 1318, 240, 0 }
};
const ToneStep JINGLE_SEQ[] = {
  { 659, 140, 35 }, { 659, 140, 35 }, { 659, 280, 35 }, { 659, 140, 35 }, { 659, 140, 35 }, { 659, 280, 35 }, { 659, 140, 35 }, { 784, 140, 35 }, { 523, 140, 35 }, { 587, 140, 35 }, { 659, 320, 0 }
};
const ToneStep PING_SEQ[] = {
  { 1046, 90, 30 }, { 1318, 90, 30 }, { 1568, 160, 40 }, { 2093, 240, 0 }
};

const ToneStep* activeSeq = nullptr;
uint8_t activeSeqLen = 0;
uint8_t activeSeqIdx = 0;
unsigned long nextToneAtMs = 0;
bool returnToTestModeAfterSeq = false;
bool testMelodyStarted = false;

bool songPlaying = false;
int activeSongIdx = -1;
size_t activeSongStepIdx = 0;
unsigned long nextSongStepMs = 0;
String activeSongStepLabel = "";

const int MIN_BPM = 20;
const int MAX_BPM = 300;
int metroBpm = 120;
bool metroRunning = false;
bool metroWebOwned = false;
int metroBeat = 0;
unsigned long nextMetroMs = 0;

const int ARCH_LOGO_W = 46;
const int ARCH_LOGO_H = 38;
float archX = 22.0f;
float archY = 12.0f;
float archVX = 0.85f;
float archVY = 0.65f;
unsigned long archTimer = 0;

const char CALC_CHARS[] = "0123456789+-*/.";
const int CALC_CHAR_COUNT = sizeof(CALC_CHARS) - 1;
const size_t MAX_CALC_EXPR = 40;
char calcExpr[42] = "12+8*3";
int calcCharIdx = 0;
bool calcHasResult = false;
bool calcError = false;
double calcResult = 0.0;
String calcErrMsg = "";

int pianoSongCursor = 0;
int lastPlayedFreq = 0;
String lastPlayedNoteName = "Ля4";
static std::vector<SongStep> pianoDraftSteps;
static int pianoDraftMidi = 60;
static uint8_t pianoDraftDuration = 1;
static const uint16_t PIANO_DURATIONS[] = { 125, 250, 500, 1000 };
static bool buttonAPressed = false, buttonBPressed = false;
static bool buttonStartPressed = false, buttonSelectOnlyPressed = false;
#ifndef ENOTKOD_OFFLINE_SIM
BluetoothSerial SerialBT;
static bool btPlayerEnabled = false;
static String btPlayerName = "ENOTKOD";
#endif
struct StoreApp {
  String id;
  String title;
  String scriptUrl;
  bool installed;
};
struct UserAppLabel {
  char name[25];
  uint16_t line;
};
static std::vector<StoreApp> appStoreItems;
static bool appStoreOnline = false;
static String appStoreStatus;
static std::vector<String> userAppScript;
static std::vector<UserAppLabel> userAppLabels;
static String userAppId, userAppTitle, userAppError;
static int userAppPc = 0, userAppCounter = 0, userAppRandomValue = 0;
static unsigned long userAppWakeMs = 0, userAppLastRunMs = 0;
static unsigned long userAppTimerStartMs = 0, userAppSelectHeldMs = 0;
static uint16_t userAppPendingButtons = 0;
static bool userAppRunning = false, userAppTimerStarted = false;
static bool userAppFaulted = false, userAppIgnoreButtonsOnce = false;

unsigned long stopwatchStart = 0;
unsigned long stopwatchElapsed = 0;
bool stopwatchRunning = false;

int timerHoursSet = 0;
int timerMinutesSet = 5;
int timerSecondsSet = 0;
uint8_t timerFieldCursor = 0;
unsigned long timerTargetMs = 0;
unsigned long timerRemainingMs = 0;
bool timerRunning = false;
uint8_t timerAlarmStep = 0;
unsigned long timerAlarmTime = 0;

const char KB_PAGES[3][5][10] = {
  { { 'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j' },
    { 'k', 'l', 'm', 'n', 'o', 'p', 'q', 'r', 's', 't' },
    { 'u', 'v', 'w', 'x', 'y', 'z', '0', '1', '2', '3' },
    { '4', '5', '6', '7', '8', '9', '-', '_', '.', ' ' },
    { '<', ' ', 'O', '^', ' ', 'X', ' ', ' ', ' ', ' ' } },
  { { 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J' },
    { 'K', 'L', 'M', 'N', 'O', 'P', 'Q', 'R', 'S', 'T' },
    { 'U', 'V', 'W', 'X', 'Y', 'Z', '0', '1', '2', '3' },
    { '4', '5', '6', '7', '8', '9', '-', '_', '.', ' ' },
    { '<', ' ', 'O', '^', ' ', 'X', ' ', ' ', ' ', ' ' } },
  { { '!', '?', ',', '.', ':', ';', '+', '-', '*', '/' },
    { '(', ')', '=', '@', '#', '$', '%', '&', '_', '~' },
    { '0', '1', '2', '3', '4', '5', '6', '7', '8', '9' },
    { '\'', '"', '[', ']', '{', '}', '<', '>', '\\', ' ' },
    { '<', ' ', 'O', '^', ' ', 'X', ' ', ' ', ' ', ' ' } }
};

const char NUM_KB_LAYOUT[5][3] = {
  { '1', '2', '3' },
  { '4', '5', '6' },
  { '7', '8', '9' },
  { '0', '<', 'X' },
  { 'O', ' ', ' ' }
};

const uint8_t ACH_COUNT = 7;
Achievement achievements[ACH_COUNT] = {
  { "Новичок", "Первый спин", false },
  { "Лудоман", "50 спинов", false },
  { "Джекпот!", "Три главных", false },
  { "Магнат", "1000+ монет", false },
  { "Змеелов", "50 очков в Змейке", false },
  { "Архитектор", "500 очков Тетрис", false },
  { "Тапатель", "500 нажатий счётчика", false }
};

int activeAchPopup = -1;
unsigned long achPopupTimer = 0;

int8_t slot1 = 1, slot2 = 0, slot3 = 2;
int8_t prevSlot1 = 0, prevSlot2 = 1, prevSlot3 = 3;
int8_t targetSlot1 = 1, targetSlot2 = 1, targetSlot3 = 1;
long coins = 150;
long displayCoins = 150;
long currentWin = 0;
long maxWin = 0;
long totalSpins = 0;

long clickerCount = 0;
int clickerPower = 1;
int clickerAuto = 0;
int clickerCombo = 1;
unsigned long lastClickMs = 0;
unsigned long lastAutoClickMs = 0;
uint8_t clickBtnAnim = 0;
ClickParticle clickParticles[6];

Point snake[30];
int snakeLen = 3;
int8_t dx = 1, dy = 0;
Point food;
unsigned long snakeTimer = 0;
int snakeScore = 0, snakeRecord = 0;

#define TETRIS_W 10
#define TETRIS_H 20
uint8_t tetrisBoard[TETRIS_H][TETRIS_W];
int tetrisX = 3, tetrisY = 0;
int tetrisCurrShape = 0, tetrisNextShape = 0, tetrisCurrRot = 0;
int tetrisScore = 0, tetrisLines = 0, tetrisLevel = 1, tetrisRecord = 0;
unsigned long tetrisTimer = 0;

const byte TETRIS_SHAPES[7][4][4] = {
  { { 0, 0, 0, 0 }, { 1, 1, 1, 1 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 } },
  { { 0, 0, 0, 0 }, { 0, 1, 1, 0 }, { 0, 1, 1, 0 }, { 0, 0, 0, 0 } },
  { { 0, 0, 0, 0 }, { 0, 1, 0, 0 }, { 1, 1, 1, 0 }, { 0, 0, 0, 0 } },
  { { 0, 0, 0, 0 }, { 0, 1, 1, 0 }, { 1, 1, 0, 0 }, { 0, 0, 0, 0 } },
  { { 0, 0, 0, 0 }, { 1, 1, 0, 0 }, { 0, 1, 1, 0 }, { 0, 0, 0, 0 } },
  { { 0, 0, 0, 0 }, { 1, 0, 0, 0 }, { 1, 1, 1, 0 }, { 0, 0, 0, 0 } },
  { { 0, 0, 0, 0 }, { 0, 0, 1, 0 }, { 1, 1, 1, 0 }, { 0, 0, 0, 0 } }
};

uint8_t bottleState = 0;
bool bottleLanded = false;
unsigned long bottleAnimTime = 0;
int bottleScore = 0, bottleRecord = 0;

float flappyY = 32.0f, flappyVelocity = 0.0f;
const float FLAPPY_GRAVITY = 0.34f;
const float FLAPPY_JUMP = -3.1f;
float pipeX = 128.0f;
int pipeGapY = 28;
const int PIPE_W = 14;
const int PIPE_GAP_H = 27;
int flappyScore = 0, flappyRecord = 0;
unsigned long flappyTimer = 0;

float paddleX = 50.0f;
const int PADDLE_W = 28;
const int PADDLE_H = 4;
float ballX = 64.0f, ballY = 18.0f;
float ballVX = 1.8f, ballVY = 1.6f;
int pongScore = 0, pongRecord = 0;
unsigned long pongTimer = 0;

const int DINO_GROUND_Y = 54;
const int DINO_X = 16;
float dinoY = DINO_GROUND_Y - 12;
float dinoVY = 0.0f;
bool dinoJumping = false;
bool dinoDucking = false;
const float DINO_GRAV = 0.65f;
const float DINO_JUMP_V = -6.4f;
float cactusX = 128.0f;
int cactusW = 6;
int cactusH = 12;
float dinoSpeed = 2.6f;
int dinoScore = 0;
int dinoRecord = 0;
unsigned long dinoTimer = 0;

#define DOODLE_PLAT_COUNT 7
DoodlePlatform doodlePlats[DOODLE_PLAT_COUNT];
float doodleX = 60.0f;
float doodleY = 44.0f;
float doodleVX = 0.0f;
float doodleVY = -4.2f;
const float DOODLE_GRAV = 0.28f;
const float DOODLE_JUMP_V = -4.3f;
int doodleScore = 0;
int doodleRecord = 0;
unsigned long doodleTimer = 0;

bool autoSpin = false;
bool soundEnabled = true;
bool screenSleeping = false;
bool spinResolved = false;
bool ignoreNextIpDismiss = false;

unsigned long stateTimer = 0;
unsigned long spinStartTime = 0;
unsigned long spinLastTickMs = 0;
unsigned long idleTimer = 0;
unsigned long lastFrameTime = 0;
unsigned long lastBtnActionMs = 0;
const unsigned long BTN_COOLDOWN_MS = 100;
unsigned long testExitLockUntil = 0;

unsigned long selectPressStartMs = 0;
bool selectLongPressHandled = false;
const unsigned long LONG_PRESS_MS = 550;

float reelOffset1 = 0, reelOffset2 = 0, reelOffset3 = 0;
bool reel1Stopped = false, reel2Stopped = false, reel3Stopped = false;
float bounce1 = 0, bounce2 = 0, bounce3 = 0;

bool upPressed = false, downPressed = false, leftPressed = false, rightPressed = false, selectPressed = false;
#ifdef ENOTKOD_OFFLINE_SIM
static bool simUp = false, simDown = false, simLeft = false, simRight = false, simSelect = false;
static unsigned long simKeysUntil = 0;
static char simActionKey = 0;
#endif

const char WEB_PAGE_HTML[] PROGMEM = R"=====(<!DOCTYPE html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>
<title>ESP32 Console Hub</title><style>
*{box-sizing:border-box;}
:root{color-scheme:dark;--bg:#080c15;--card:#111827;--line:rgba(148,163,184,.18);--accent:#3b82f6;--teal:#14b8a6;--gold:#f59e0b;}
html{scroll-behavior:smooth;}
body{
  font-family:system-ui,-apple-system,Segoe UI,Roboto,sans-serif;
  margin:0;min-height:100vh;padding:clamp(12px,3vw,24px);
  background:
    radial-gradient(ellipse at 12% 0%,rgba(59,130,246,.24),transparent 44%),
    radial-gradient(ellipse at 92% 15%,rgba(20,184,166,.16),transparent 40%),
    radial-gradient(ellipse at 50% 100%,rgba(245,158,11,.10),transparent 45%),
    var(--bg);
  color:#e8eef9;overflow-x:hidden;
}
.wrap{max-width:860px;margin:auto;position:relative;}
.card{
  position:relative;overflow:hidden;
  background:linear-gradient(145deg,rgba(23,33,51,.96),rgba(12,18,30,.98));
  padding:clamp(14px,2.6vw,20px);border-radius:18px;margin-bottom:14px;
  border:1px solid var(--line);
  box-shadow:0 14px 36px rgba(0,0,0,.32),inset 0 1px 0 rgba(255,255,255,.04);
}
.heroCard{
  background:linear-gradient(125deg,rgba(24,43,75,.98),rgba(14,24,41,.98));
  border-color:rgba(96,165,250,.32);
}
.brandHead{display:flex;align-items:center;gap:12px;margin-bottom:13px;}
.brandMark{
  width:46px;height:46px;flex:0 0 46px;display:grid;place-items:center;border-radius:15px;
  color:#dbeafe;font-size:24px;background:linear-gradient(145deg,#2563eb,#0d9488);
  border:1px solid rgba(191,219,254,.35);
}
.brandCopy{min-width:0;flex:1;}
h1{margin:0;font-size:clamp(20px,4vw,25px);display:flex;align-items:center;gap:8px;flex-wrap:wrap;}
.badge{font-size:11px;background:rgba(15,23,42,.8);color:#7dd3fc;border:1px solid rgba(56,189,248,.35);padding:3px 9px;border-radius:999px;}
.timerBadge{font-size:11px;background:rgba(20,184,166,.16);color:#5eead4;border:1px solid rgba(45,212,191,.4);padding:3px 9px;border-radius:999px;}
.brandSub{margin-top:3px;font-size:9px;letter-spacing:2.1px;color:#8ba3c4;font-weight:800;}
.liveMark{display:flex;align-items:center;gap:7px;color:#6ee7b7;font-size:10px;font-weight:800;letter-spacing:1.2px;white-space:nowrap;}
.liveMark span{width:8px;height:8px;border-radius:50%;background:#34d399;}
h3{margin:0 0 11px;font-size:15px;color:#e2e8f0;}
.meta{display:flex;flex-wrap:wrap;gap:7px;margin-top:10px;}
.pill{background:rgba(8,15,27,.65);border:1px solid rgba(100,116,139,.26);padding:7px 11px;border-radius:999px;font-size:13px;color:#b8c7dc;}
.pill b{color:#93c5fd;}
.status{margin-top:10px;padding:9px 12px;border:1px solid rgba(100,116,139,.2);border-radius:11px;background:rgba(5,10,18,.38);font-size:13px;color:#94a3b8;}
.tabs{
  position:sticky;top:8px;z-index:8;display:grid;grid-template-columns:repeat(6,minmax(0,1fr));gap:6px;
  margin-bottom:14px;padding:6px;border:1px solid rgba(100,116,139,.22);border-radius:15px;
  background:rgba(10,15,25,.94);
}
.tabBtn{min-width:0;padding:10px 8px;border-radius:10px;border:1px solid transparent;background:transparent;color:#cbd5e1;font-weight:600;cursor:pointer;}
.tabBtn.active{background:linear-gradient(135deg,#2563eb,#1d4ed8);border-color:rgba(147,197,253,.35);color:#fff;}
.tabBtn.hiddenTab{display:none;}
.pane{display:none;}
.pane.active{display:block;}
.grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(130px,1fr));gap:9px;}
.recGrid{display:grid;grid-template-columns:repeat(auto-fill,minmax(160px,1fr));gap:10px;}
.recBox label{display:block;font-size:12px;color:#94a3b8;margin-bottom:4px;}
button,a.btn{
  display:inline-flex;align-items:center;justify-content:center;text-decoration:none;width:100%;min-height:43px;
  padding:10px 12px;font-size:13px;font-weight:600;border-radius:11px;border:1px solid transparent;
  background:#2563eb;color:#fff;cursor:pointer;user-select:none;-webkit-tap-highlight-color:transparent;
  transition:transform .08s ease,filter .15s ease;
}
button:hover,a.btn:hover{filter:brightness(1.07);}
button:active,button.pressed,a.btn:active{transform:scale(.97);}
button:disabled{opacity:.55;cursor:not-allowed;}
button.sec,a.btn.sec{background:linear-gradient(180deg,#202b3e,#182131);border-color:#34435c;color:#e2e8f0;}
button.gold{background:linear-gradient(135deg,#f59e0b,#fbbf24);border-color:#fcd34d;color:#1e1304;}
button.teal{background:linear-gradient(135deg,#0f766e,#0d9488);border-color:#2dd4bf;color:#f0fdfa;}
button.plus{width:auto;min-height:36px;padding:6px 12px;font-size:15px;border-radius:9px;}
button.del{width:auto;min-height:34px;padding:6px 10px;font-size:12px;background:#2a1920;border-color:#5c2836;color:#fda4af;}
button.playBtn{width:auto;min-height:34px;padding:6px 11px;font-size:12px;background:#166534;border-color:#22c55e;color:#dcfce7;}
button.editBtn{width:auto;min-height:34px;padding:6px 10px;font-size:12px;background:#1e293b;border-color:#38bdf8;color:#bae6fd;}
.clickerCard{background:linear-gradient(145deg,#16263a,#0d1522);border-color:rgba(45,212,191,.28);}
.cStat{background:rgba(7,12,22,.68);border:1px solid rgba(100,116,139,.25);border-radius:12px;padding:12px;text-align:center;margin-bottom:12px;}
.cStat span{display:block;font-size:12px;color:#94a3b8;margin-bottom:4px;}
.cStat b{font-size:24px;color:#5eead4;}
.tapBtn{
  min-height:62px;font-size:18px;font-weight:800;border-radius:16px;
  background:linear-gradient(135deg,#0d9488,#2563eb);border:1px solid rgba(153,246,228,.45);
}
.slotCard{background:linear-gradient(145deg,#18243a,#0e1522);border-color:rgba(96,165,250,.3);}
.slotHeading{display:flex;align-items:center;justify-content:space-between;gap:12px;}
.slotHeading h3{margin:2px 0 0;font-size:16px;}
.eyebrow{font-size:9px;font-weight:800;letter-spacing:2px;color:#7dd3fc;}
.reels{display:flex;justify-content:center;gap:14px;margin:16px 0;padding:14px 8px;border-radius:16px;border:1px solid rgba(96,165,250,.2);background:rgba(4,9,19,.72);}
.reel{width:72px;height:72px;display:flex;align-items:center;justify-content:center;font-size:36px;background:#111a2c;border:1px solid rgba(125,211,252,.35);border-radius:16px;}
.row{display:flex;gap:8px;align-items:center;flex-wrap:wrap;}
.octRow{display:flex;gap:6px;margin-bottom:10px;flex-wrap:wrap;}
.octBtn{flex:1;min-width:68px;min-height:36px;padding:7px 6px;border-radius:10px;border:1px solid #2e3950;background:#151a25;color:#cbd5e1;font-weight:600;font-size:12px;}
.octBtn.active{background:#0284c7;border-color:#38bdf8;color:#fff;}
.pianoScroll{overflow-x:auto;background:#090c11;border:1px solid #263147;border-radius:14px;padding:12px;}
.pianoStage{position:relative;height:142px;min-width:560px;user-select:none;}
.whiteRow{display:flex;height:138px;gap:2px;}
.wKey{position:relative;flex:1;height:100%;min-height:100%;padding:0 2px 8px;border-radius:0 0 8px 8px;background:linear-gradient(180deg,#f8fafc,#e2e8f0);border:1px solid #94a3b8;color:#0f172a;font-size:11px;font-weight:700;display:flex;flex-direction:column;justify-content:flex-end;align-items:center;}
.wKey:active,.wKey.pressed{transform:translateY(2px);background:#bae6fd;}
.bKey{position:absolute;top:0;width:28px;height:84px;min-height:84px;margin-left:-14px;z-index:2;padding:0 1px 6px;border-radius:0 0 6px 6px;background:linear-gradient(180deg,#1e293b,#090d16);border:1px solid #475569;color:#e2e8f0;font-size:10px;font-weight:700;display:flex;flex-direction:column;justify-content:flex-end;align-items:center;}
.bKey:active,.bKey.pressed{transform:translateY(2px);background:#0284c7;color:#fff;}
.pauseBar{margin-top:10px;height:44px;background:#1e293b;border:1px solid #64748b;color:#f8fafc;font-size:13px;font-weight:700;border-radius:10px;}
.pianoInfo{margin-top:10px;font-size:13px;color:#93c5fd;text-align:center;}
.seqBox,.backupBox,.noteItem{background:rgba(7,12,21,.74);border:1px solid #2d3b53;border-radius:13px;padding:10px 12px;margin-top:8px;}
.seqBox{min-height:60px;font-size:13px;line-height:1.5;}
.chip{display:inline-flex;align-items:center;gap:4px;background:#182030;border:1px solid #2e3b55;padding:3px 8px;border-radius:8px;margin:2px;font-size:12px;cursor:pointer;}
.chip.sel{border-color:#f59e0b;background:#2a2212;color:#fde68a;}
.backupBox{display:none;}.backupBox.open{display:block;}
.headRow{display:flex;justify-content:space-between;align-items:center;margin-bottom:10px;}.headRow h3{margin:0;}
input,textarea,select{width:100%;padding:10px 12px;font-size:14px;font-family:inherit;border-radius:11px;border:1px solid #35445e;background:#0a111e;color:#fff;margin-bottom:8px;}
textarea{min-height:105px;resize:vertical;}
.quick{display:flex;gap:6px;margin-top:8px;}
.quick button{padding:7px 10px;min-height:36px;font-size:12px;background:#1a2130;border-color:#2c374d;}
.noteTop{display:flex;justify-content:space-between;align-items:center;gap:8px;flex-wrap:wrap;}
.noteTopic{font-weight:700;font-size:14px;color:#93c5fd;}
.noteBody{margin-top:6px;font-size:13px;color:#cbd5e1;white-space:pre-wrap;line-height:1.35;}
.emptyScroll{height:1600px;}
.secretZone{display:flex;flex-direction:column;gap:10px;}
button.secretGod{background:#5c1d24;border-color:#9f1239;color:#ffe4e6;}
button.secretOff{background:#3b2b10;border-color:#a16207;color:#fef08a;}
@media(max-width:520px){
  .tabs{grid-template-columns:repeat(2,minmax(0,1fr));}
  .grid{grid-template-columns:repeat(2,minmax(0,1fr));}
  .emptyScroll{height:850px;}
}
</style></head><body>
<div class='wrap'>
<div class='card heroCard'>
  <div class='brandHead'>
    <div class='brandMark'>✦</div>
    <div class='brandCopy'>
      <h1>ESP32 Console <span class='badge' id='wVer'></span> <span class='timerBadge' id='wTimerBadge' style='display:none;'>⏱ 00:00</span></h1>
      <div class='brandSub'>PERSONAL MINI CONSOLE HUB</div>
    </div>
    <div class='liveMark'><span></span> ONLINE</div>
  </div>
  <div class='meta'>
    <div class='pill'>Режим: <b id='wState'></b></div>
    <div class='pill'>IP: <b id='wIp'></b></div>
    <div class='pill'>Монет: <b id='wCoins'></b></div>
    <div class='pill'>Счётчик: <b id='wClicksTop'>0</b></div>
    <div class='pill'>Спинов: <b id='wSpins'></b></div>
  </div>
  <div class='status' id='wStatus'></div>
</div>

<div class='tabs'>
  <button type='button' class='tabBtn active' id='tabGamesBtn' onclick="switchTab('games')">Игры и пульт</button>
  <button type='button' class='tabBtn' id='tabPianoBtn' onclick="switchTab('piano')">Музыка</button>
  <button type='button' class='tabBtn' id='tabNotesBtn' onclick="switchTab('notes')">Шпаргалки</button>
  <button type='button' class='tabBtn' id='tabDrawBtn' onclick="switchTab('draw')">Рисовалка</button>
  <button type='button' class='tabBtn hiddenTab' id='tabRecordsBtn' onclick="switchTab('records')">Рекорды</button>
</div>

<div class='pane active' id='paneGames'>
  <div class='card'>
    <h3>Светодиод на плате, GPIO2</h3>
    <p style='color:#94a3b8;font-size:13px;'>GPIO2 — загрузочный контакт ESP32. Не удерживай его внешним сигналом во время сброса.</p>
    <button type='button' class='teal' id='ledWebButton' onclick='toggleLedWeb()'>Переключить LED</button>
  </div>
  <div class='card clickerCard'>
    <div class='slotHeading'>
      <div><div class='eyebrow'>SIMPLE COUNTER / +1</div><h3>Счётчик (кликер)</h3></div>
      <button type='button' class='sec' style='width:auto;min-height:36px;padding:6px 12px;' onclick="sendMode('clicker')">Открыть на экране</button>
    </div>
    <div class='cStat' style='margin-top:10px;'>
      <span>Текущее значение</span>
      <b id='cTotal'>0</b>
    </div>
    <div class='row' style='gap:8px;'>
      <button type='button' class='tapBtn' id='tapBtn' onclick='doWebClick()' style='flex:2;'>+1</button>
      <button type='button' class='sec' onclick='resetWebClick()' style='flex:1;min-height:62px;'>Сбросить</button>
    </div>
  </div>

  <div class='card'>
    <h3>Фоновый таймер (работает при выходе из меню)</h3>
    <div class='quick' style='margin-top:0;margin-bottom:8px;'>
      <button type='button' onclick='startWebTimer(60)'>1 мин</button>
      <button type='button' onclick='startWebTimer(300)'>5 мин</button>
      <button type='button' onclick='startWebTimer(600)'>10 мин</button>
      <button type='button' class='sec' onclick='stopWebTimer()'>Стоп</button>
    </div>
    <div class='row'>
      <input type='number' id='timerSecInput' min='1' max='86400' value='30' placeholder='Секунд...' style='margin:0;flex:1;min-width:130px;'>
      <button type='button' class='teal' onclick='startCustomTimer()' style='width:auto;padding:10px 16px;'>Запустить</button>
    </div>
  </div>

  <div class='card'>
    <h3>Управление экраном приставки</h3>
    <div class='grid'>
      <button class='sec' onclick="sendMode('menu')">Главное меню</button>
      <button onclick="sendMode('slots')">Слоты</button>
      <button onclick="sendMode('snake')">Змейка</button>
      <button onclick="sendMode('tetris')">Тетрис</button>
      <button onclick="sendMode('bottle')">Баттл Флип</button>
      <button onclick="sendMode('flappy')">Flappy Bird</button>
      <button onclick="sendMode('pong')">Понг</button>
      <button onclick="sendMode('dino')">Динозаврик</button>
      <button onclick="sendMode('doodle')">Doodle Jump</button>
      <button class='teal' onclick="sendMode('clicker')">Счётчик</button>
      <button class='sec' onclick="sendMode('records')">Рекорды</button>
      <button class='sec' onclick="sendMode('clock')">Часы и погода</button>
      <button class='sec' onclick="sendMode('music')">Музыка</button>
      <button class='sec' onclick="sendMode('metro')">Метроном</button>
      <button class='sec' onclick="sendMode('calc')">Калькулятор</button>
      <button class='sec' onclick="sendMode('piano')">Плеер песен</button>
      <button class='sec' onclick="sendMode('store')">Загрузить приложения</button>
      <button class='sec' onclick="sendMode('btplayer')">Bluetooth-плеер</button>
      <button class='sec' onclick="sendMode('notes')">Шпаргалки</button>
      <a class='btn sec' href='/update'>Загрузить .bin</a>
    </div>
  </div>

  <div class='card'>
    <h3>Утилиты и приколюхи</h3>
    <div class='row' style='margin-bottom:8px;'>
      <input type='text' id='bannerInput' maxlength='48' placeholder='Текст на экран приставки...' style='margin:0;flex:1;min-width:160px;'>
      <button type='button' onclick='sendBanner()' style='width:auto;padding:10px 16px;'>На экран</button>
    </div>
    <div class='row'>
      <button type='button' class='teal' onclick='pingBoard()' style='flex:1;'>🔊 Найти консоль</button>
      <button type='button' class='sec' onclick='sendPrankJoke()' style='flex:1;'>🎲 Прикол на экран</button>
    </div>
  </div>

  <div class='card slotCard'>
    <div class='slotHeading'>
      <div><div class='eyebrow'>ARCADE / SLOTS</div><h3>Слоты по Wi-Fi</h3></div>
    </div>
    <div class='reels'>
      <div class='reel' id='r1'>🚀</div>
      <div class='reel' id='r2'>🍏</div>
      <div class='reel' id='r3'>🌙</div>
    </div>
    <button class='gold' id='spinBtn' onclick='doSpin()'>Крутить спин (10 монет)</button>
    <p style='color:#9aa8bb;font-size:13px;line-height:1.5;margin:12px 0 0;'>Пара: +15 монет · три одинаковых: +50–250 · ставка: 10 игровых монет. Реальных денежных ставок нет.</p>
  </div>

  <div class='card'>
    <h3>Начислить монеты</h3>
    <div class='row'>
      <input type='number' id='coinInput' min='1' max='100000' value='100' style='margin:0;flex:1;min-width:130px;'>
      <button onclick='addCoins()' style='width:auto;padding:10px 18px;'>Начислить</button>
    </div>
    <div class='quick'>
      <button type='button' onclick='quickCoins(50)'>+50</button>
      <button type='button' onclick='quickCoins(500)'>+500</button>
      <button type='button' onclick='quickCoins(5000)'>+5000</button>
    </div>
  </div>

  <div class='emptyScroll'></div>

  <div class='card secretZone'>
    <button type='button' class='secretGod' onclick='toggleGod()'>Режим бога</button>
    <button type='button' class='secretOff' onclick='toggleDisable()'>Отключить</button>
  </div>
</div>

<div class='pane' id='panePiano'>
  <div class='card'>
    <h3>Метроном (20–300 BPM)</h3>
    <div class='row'>
      <input type='number' id='metroBpmInput' min='20' max='300' value='120' style='margin:0;flex:1;min-width:120px;'>
      <button type='button' class='teal' onclick='setMetroWeb(true)' style='width:auto;'>Старт</button>
      <button type='button' class='sec' onclick='setMetroWeb(false)' style='width:auto;'>Стоп</button>
    </div>
    <div class='pianoInfo' id='metroWebState'>Метроном остановлен</div>
  </div>
  <div class='card'>
    <h3>Музыка: пианино и редактор песен (2 октавы)</h3>
    <label for='songTitle' style='display:block;font-size:12px;color:#94a3b8;margin-bottom:4px;'>Название песни</label>
    <input type='text' id='songTitle' maxlength='32' placeholder='Например: Ноктюрн в До миноре'>
    <div class='octRow'>
      <button type='button' class='octBtn' id='octSpan2' onclick='setOctSpan(2)'>Окт 2-3</button>
      <button type='button' class='octBtn active' id='octSpan3' onclick='setOctSpan(3)'>Окт 3-4</button>
      <button type='button' class='octBtn' id='octSpan4' onclick='setOctSpan(4)'>Окт 4-5</button>
      <button type='button' class='octBtn' id='octSpan5' onclick='setOctSpan(5)'>Окт 5-6</button>
    </div>
    <div class='row' style='margin-bottom:10px;'>
      <select id='durSelect' style='margin:0;flex:1;min-width:150px;'>
        <option value='130'>1/8 Короткая (130 мс)</option>
        <option value='260' selected>1/4 Обычная (260 мс)</option>
        <option value='520'>1/2 Длинная (520 мс)</option>
      </select>
      <button type='button' class='sec' onclick='repeatLastStep()' style='width:auto;padding:10px 12px;'>Повторить</button>
      <button type='button' class='sec' onclick='exportSongsJson()' style='width:auto;padding:10px 12px;'>Бэкап JSON</button>
      <button type='button' class='sec' onclick='toggleBackupBox()' style='width:auto;padding:10px 12px;'>Загрузить бэкап</button>
    </div>
    <div class='backupBox' id='backupBox'>
      <input type='file' id='backupFileInput' accept='.json,application/json' onchange='onBackupFilePicked(this)'>
      <textarea id='backupJsonText' placeholder='[{"title":"Мелодия","steps":[{"freq":440,"dur":260}]}]'></textarea>
      <div class='row'>
        <button type='button' class='teal' onclick='importBackupToBoard()' style='flex:1;'>Залить бэкап на консоль</button>
        <button type='button' class='sec' onclick='toggleBackupBox()' style='width:auto;padding:10px 14px;'>Закрыть</button>
      </div>
    </div>
    <div class='pianoScroll'><div class='pianoStage' id='pianoStage'></div></div>
    <button type='button' class='pauseBar' onpointerdown='pressPauseKey(this)'>ПАУЗА (тишина / ритм)</button>
    <div class='seqBox' id='seqPreview'>Нажимай белые и чёрные клавиши или ПАУЗУ — шаги запишутся сюда.</div>
    <div class='row' style='margin-bottom:8px;'>
      <button type='button' class='sec' onclick='moveDraftStep(-1)' style='flex:1;'>&#8592; Влево</button>
      <button type='button' class='sec' onclick='moveDraftStep(1)' style='flex:1;'>Вправо &#8594;</button>
      <button type='button' class='sec' onclick='deleteSelectedDraftStep()' style='flex:1;'>Удалить шаг</button>
      <button type='button' class='sec' onclick='clearSongDraft()' style='flex:1;'>Очистить</button>
    </div>
    <div class='row'>
      <button type='button' class='gold' id='saveSongBtn' onclick='uploadSongToBoard(false)' style='flex:1;'>Сохранить на консоль</button>
      <button type='button' class='teal' id='savePlaySongBtn' onclick='uploadSongToBoard(true)' style='flex:1;'>Сохранить и слушать</button>
    </div>
    <div class='pianoInfo' id='pianoInfo'>Последний шаг: Ля4</div>
  </div>
  <div class='card'>
    <h3>Песни на консоли (/songs.json)</h3>
    <div id='songsListBox'>Загрузка...</div>
  </div>
</div>

<div class='pane' id='paneNotes'>
  <div class='card'>
    <div class='headRow'>
      <h3>Новая шпаргалка</h3>
      <button type='button' class='plus' onclick='focusNewNote()'>+</button>
    </div>
    <input type='text' id='noteTopic' maxlength='40' placeholder='Тема (например: Бел лит)'>
    <textarea id='noteBody' maxlength='2500' placeholder='Вставь текст шпаргалки сюда...'></textarea>
    <button type='button' onclick='uploadNote()'>Загрузить</button>
  </div>
  <div class='card'>
    <h3>Сохранённые темы на консоли</h3>
    <div id='notesListBox'>Загрузка...</div>
  </div>
</div>

<div class='pane' id='paneDraw'>
  <div class='card'>
    <h3>Пиксельная рисовалка 128×64</h3>
    <p style='color:#94a3b8;font-size:12px;margin:0 0 10px;'>Рисунок сохранится во флеш-память ESP32. Его можно будет открыть на приставке.</p>
    <input type='text' id='drawingTitle' maxlength='24' placeholder='Название рисунка' value='Мой рисунок'>
    <canvas id='drawCanvas' width='128' height='64' style='display:block;width:100%;max-width:640px;height:auto;aspect-ratio:2/1;image-rendering:pixelated;background:#05080e;border:2px solid #475569;border-radius:10px;touch-action:none;cursor:crosshair;'></canvas>
    <div class='row' style='margin-top:10px;'>
      <button class='sec' onclick='setBrush(1)'>1 px</button><button class='sec' onclick='setBrush(2)'>2 px</button><button class='sec' onclick='setBrush(4)'>4 px</button>
      <button class='sec' onclick='setDrawColor(1)'>Рисовать</button><button class='sec' onclick='setDrawColor(0)'>Ластик</button>
    </div>
    <div class='grid' style='margin-top:8px;'>
      <button class='sec' onclick="drawTemplate('tree')">🌳 Дерево</button>
      <button class='sec' onclick="drawTemplate('house')">🏠 Домик</button>
      <button class='sec' onclick="drawTemplate('sun')">☀️ Солнце</button>
      <button class='sec' onclick="drawTemplate('flower')">🌼 Цветок</button>
      <button class='sec' onclick="drawTemplate('sea')">🌊 Море</button>
      <button class='sec' onclick='clearDrawing()'>Очистить</button>
    </div>
    <button class='gold' style='margin-top:10px;' onclick='saveDrawing()'>Сохранить на приставку</button>
  </div>
  <div class='card'>
    <h3>Мои рисунки на ESP32</h3>
    <div id='drawingsList'>Загрузка...</div>
  </div>
</div>

<div class='pane' id='paneRecords'>
  <div class='card'>
    <h3>Редактор рекордов (Режим бога)</h3>
    <div class='recGrid'>
      <div class='recBox'><label>Змейка</label><input type='number' id='recSnakeInp' min='0' max='99999' value='0'></div>
      <div class='recBox'><label>Тетрис</label><input type='number' id='recTetrisInp' min='0' max='99999' value='0'></div>
      <div class='recBox'><label>Flappy Bird</label><input type='number' id='recFlappyInp' min='0' max='99999' value='0'></div>
      <div class='recBox'><label>Понг</label><input type='number' id='recPongInp' min='0' max='99999' value='0'></div>
      <div class='recBox'><label>Динозаврик</label><input type='number' id='recDinoInp' min='0' max='99999' value='0'></div>
      <div class='recBox'><label>Баттл Флип</label><input type='number' id='recBottleInp' min='0' max='99999' value='0'></div>
      <div class='recBox'><label>Doodle Jump</label><input type='number' id='recDoodleInp' min='0' max='99999' value='0'></div>
    </div>
    <button type='button' class='gold' onclick='saveRecordsWeb()'>Сохранить рекорды</button>
  </div>
</div>
</div>

<script>
const syms = ['🍎','7️⃣','🌙','🍇','⭐','🚀'];
const semitoneNames = ['До','До#','Ре','Ре#','Ми','Фа','Фа#','Соль','Соль#','Ля','Ля#','Си'];
const isBlackSemi = [false,true,false,true,false,false,true,false,true,false,true,false];
const jokes = ['НЕ ТРОГАЙ МЕНЯ!', 'ТАПАЙ БОЛЬШЕ!', 'АХ ТЫ Ж ХИТРЕЦ', 'ПРОВЕРКА СВЯЗИ OK', 'РЕЖИМ ЧИЛЛА'];
let animTimer = null, baseOctave = 3, draftSteps = [], selDraftIdx = -1, latestSongs = [], activeTab = 'games', lastRev = -1, godActive = false;

function syncGodUi(isGod) {
  godActive = Boolean(isGod);
  const recBtn = document.getElementById('tabRecordsBtn');
  if (recBtn) recBtn.classList.toggle('hiddenTab', !godActive);
  if (!godActive && activeTab === 'records') switchTab('games');
}

function setStatusMsg(msg, isErr) {
  const el = document.getElementById('wStatus');
  if (!el) return;
  el.textContent = msg;
  el.style.color = isErr ? '#fca5a5' : '#94a3b8';
}

function switchTab(t) {
  if (t === 'records' && !godActive) t = 'games';
  activeTab = t;
  ['Games','Piano','Notes','Draw','Records'].forEach(name => {
    const k = name.toLowerCase();
    const b = document.getElementById('tab' + name + 'Btn');
    const p = document.getElementById('pane' + name);
    if (b) b.classList.toggle('active', k === t);
    if (p) p.classList.toggle('active', k === t);
  });
  if (t === 'piano') { buildPianoKeyboard(); loadSongsList(); }
  if (t === 'notes') { loadNotesList(); }
  if (t === 'draw') { loadDrawings(); }
}

function midiToFreqJs(m) { return Math.max(65, Math.min(2400, Math.round(440 * Math.pow(2, (m - 69) / 12)))); }
function midiToLabelJs(m) { return semitoneNames[((m % 12) + 12) % 12] + (Math.floor(m / 12) - 1); }

function setOctSpan(o) {
  baseOctave = o;
  [2,3,4,5].forEach(x => document.getElementById('octSpan' + x).classList.toggle('active', x === o));
  buildPianoKeyboard();
}

function buildPianoKeyboard() {
  const stage = document.getElementById('pianoStage');
  if (!stage) return;
  const startMidi = (baseOctave + 1) * 12, endMidi = startMidi + 24, whites = [];
  for (let m = startMidi; m <= endMidi; m++) if (!isBlackSemi[((m % 12) + 12) % 12]) whites.push({midi: m, label: midiToLabelJs(m)});
  const totalW = whites.length;
  let htmlKeys = `<div class='whiteRow'>` + whites.map(w => `<button type='button' class='wKey' onpointerdown='pressMidiKey(${w.midi}, this)'><span>${w.label}</span></button>`).join('') + `</div>`;
  for (let m = startMidi; m < endMidi; m++) {
    if (isBlackSemi[((m % 12) + 12) % 12]) {
      let leftWhites = 0;
      for (let k = startMidi; k < m; k++) if (!isBlackSemi[((k % 12) + 12) % 12]) leftWhites++;
      htmlKeys += `<button type='button' class='bKey' style='left:${((leftWhites / totalW) * 100).toFixed(3)}%' onpointerdown='event.stopPropagation();pressMidiKey(${m}, this)'><span>${midiToLabelJs(m)}</span></button>`;
    }
  }
  stage.innerHTML = htmlKeys;
}

function flashKey(el) { if (!el) return; el.classList.add('pressed'); setTimeout(() => el.classList.remove('pressed'), 120); }
function escHtml(s) { return String(s || '').replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;').replace(/"/g,'&quot;'); }

function renderDraftSteps() {
  const box = document.getElementById('seqPreview');
  if (!box) return;
  if (draftSteps.length === 0) { selDraftIdx = -1; box.textContent = 'Нажимай клавиши или ПАУЗУ — шаги запишутся сюда.'; return; }
  if (selDraftIdx < 0 || selDraftIdx >= draftSteps.length) selDraftIdx = draftSteps.length - 1;
  box.innerHTML = `<div style='font-size:11px;color:#94a3b8;margin-bottom:4px;'>Шагов: ${draftSteps.length}</div>` +
    draftSteps.map((s, idx) => `<span class='chip${idx === selDraftIdx ? ' sel' : ''}' onclick='pickDraftStep(${idx})'>${idx+1}. ${escHtml(s.label)}</span>`).join('');
}

function pickDraftStep(idx) { if (idx >= 0 && idx < draftSteps.length) { selDraftIdx = idx; renderDraftSteps(); } }
function moveDraftStep(dir) {
  if (selDraftIdx < 0 || draftSteps.length < 2) return;
  const ni = selDraftIdx + dir;
  if (ni < 0 || ni >= draftSteps.length) return;
  const tmp = draftSteps[selDraftIdx]; draftSteps[selDraftIdx] = draftSteps[ni]; draftSteps[ni] = tmp; selDraftIdx = ni; renderDraftSteps();
}
function deleteSelectedDraftStep() { if (selDraftIdx >= 0) { draftSteps.splice(selDraftIdx, 1); selDraftIdx = draftSteps.length - 1; renderDraftSteps(); } }
function clearSongDraft() { draftSteps = []; selDraftIdx = -1; renderDraftSteps(); }

async function pressMidiKey(midiNote, el) {
  flashKey(el);
  const dur = parseInt(document.getElementById('durSelect').value, 10) || 260;
  const freq = midiToFreqJs(midiNote), label = midiToLabelJs(midiNote);
  draftSteps.push({freq, dur, label}); selDraftIdx = draftSteps.length - 1; renderDraftSteps();
  try { const res = await fetch('/piano', {method:'POST', body: new URLSearchParams({midi: midiNote, freq, dur})}); if (res.ok) applyData(await res.json(), false); } catch (e) {}
}

async function pressPauseKey(el) {
  flashKey(el);
  const dur = parseInt(document.getElementById('durSelect').value, 10) || 260;
  draftSteps.push({freq: 0, dur, label: 'Пауза'}); selDraftIdx = draftSteps.length - 1; renderDraftSteps();
  try { const res = await fetch('/piano', {method:'POST', body: new URLSearchParams({pause: '1', dur})}); if (res.ok) applyData(await res.json(), false); } catch (e) {}
}

async function repeatLastStep() {
  if (draftSteps.length === 0) return;
  const last = draftSteps[draftSteps.length - 1];
  draftSteps.push({...last}); selDraftIdx = draftSteps.length - 1; renderDraftSteps();
  try {
    const body = (last.freq === 0) ? new URLSearchParams({pause: '1', dur: last.dur || 260}) : new URLSearchParams({freq: last.freq, dur: last.dur || 260});
    const res = await fetch('/piano', {method:'POST', body}); if (res.ok) applyData(await res.json(), false);
  } catch (e) {}
}

function exportSongsJson() {
  const a = document.createElement('a');
  a.href = 'data:application/json;charset=utf-8,' + encodeURIComponent(JSON.stringify(latestSongs, null, 2));
  a.download = 'esp32_songs_backup.json'; document.body.appendChild(a); a.click(); a.remove();
}
function toggleBackupBox() { document.getElementById('backupBox').classList.toggle('open'); }
function onBackupFilePicked(inp) {
  const f = inp.files && inp.files[0]; if (!f) return;
  const r = new FileReader(); r.onload = () => { document.getElementById('backupJsonText').value = String(r.result || ''); }; r.readAsText(f, 'utf-8');
}
async function importBackupToBoard() {
  const raw = document.getElementById('backupJsonText').value.trim(); if (!raw) return;
  try { const res = await fetch('/songs/import', {method:'POST', body: new URLSearchParams({json: raw})}); if (res.ok) { applyData(await res.json(), true); document.getElementById('backupBox').classList.remove('open'); } } catch (e) {}
}
function loadSongIntoEditor(idx) {
  const s = latestSongs[idx]; if (!s || !Array.isArray(s.steps)) return;
  document.getElementById('songTitle').value = s.title || '';
  draftSteps = s.steps.map(x => ({freq: x.freq, dur: x.dur, label: x.label || (x.freq > 0 ? x.freq + 'Гц' : 'Пауза')}));
  selDraftIdx = draftSteps.length > 0 ? 0 : -1; switchTab('piano'); renderDraftSteps();
}
async function uploadSongToBoard(playAfter) {
  const title = document.getElementById('songTitle').value.trim();
  if (!title || draftSteps.length === 0) return;
  try {
    const res = await fetch('/songs/add', {method:'POST', body: new URLSearchParams({title, seq: draftSteps.map(s => s.freq + ':' + s.dur).join(','), play: playAfter ? '1' : '0'})});
    if (res.ok) { const d = await res.json(); applyData(d, true); document.getElementById('songTitle').value = ''; clearSongDraft(); }
  } catch (e) {}
}
async function playSongOnBoard(idx) { try { const res = await fetch('/songs/play', {method:'POST', body: new URLSearchParams({idx})}); if (res.ok) applyData(await res.json(), false); } catch (e) {} }
async function deleteSongOnBoard(idx) { try { const res = await fetch('/songs/delete', {method:'POST', body: new URLSearchParams({idx})}); if (res.ok) applyData(await res.json(), true); } catch (e) {} }
function focusNewNote() { document.getElementById('noteTopic').value = ''; document.getElementById('noteBody').value = ''; document.getElementById('noteTopic').focus(); }

function renderSongs(list) {
  latestSongs = Array.isArray(list) ? list : [];
  const box = document.getElementById('songsListBox');
  if (!box) return;
  if (latestSongs.length === 0) { box.innerHTML = "<div style='color:#94a3b8;font-size:13px;'>Пока песен нет.</div>"; return; }
  box.innerHTML = latestSongs.map((s, i) => `<div class='noteItem'><div class='noteTop'><span class='noteTopic'>${escHtml(s.title)} (${s.count} шагов)</span><div class='row' style='gap:6px;'><button type='button' class='playBtn' onclick='playSongOnBoard(${i})'>Слушать</button><button type='button' class='editBtn' onclick='loadSongIntoEditor(${i})'>В пианино</button><button type='button' class='del' onclick='deleteSongOnBoard(${i})'>Удалить</button></div></div></div>`).join('');
}

function renderNotes(list) {
  const box = document.getElementById('notesListBox');
  if (!box) return;
  if (!Array.isArray(list) || list.length === 0) { box.innerHTML = "<div style='color:#94a3b8;font-size:13px;'>Пока тем нет.</div>"; return; }
  box.innerHTML = list.map((n, i) => `<div class='noteItem'><div class='noteTop'><span class='noteTopic'>${escHtml(n.topic)}</span><button type='button' class='del' onclick='deleteNote(${i})'>Удалить</button></div><div class='noteBody'>${escHtml(n.body)}</div></div>`).join('');
}

async function loadNotesList() { try { const res = await fetch('/notes'); if (res.ok) renderNotes(await res.json()); } catch (e) {} }
async function loadSongsList() { try { const res = await fetch('/songs'); if (res.ok) renderSongs(await res.json()); } catch (e) {} }

function syncRecordsInputs(d) {
  const active = document.activeElement;
  if (active && active.id && active.id.startsWith('rec')) return;
  if (typeof d.recSnake === 'number') document.getElementById('recSnakeInp').value = d.recSnake;
  if (typeof d.recTetris === 'number') document.getElementById('recTetrisInp').value = d.recTetris;
  if (typeof d.recFlappy === 'number') document.getElementById('recFlappyInp').value = d.recFlappy;
  if (typeof d.recPong === 'number') document.getElementById('recPongInp').value = d.recPong;
  if (typeof d.recDino === 'number') document.getElementById('recDinoInp').value = d.recDino;
  if (typeof d.recBottle === 'number') document.getElementById('recBottleInp').value = d.recBottle;
  if (typeof d.recDoodle === 'number') document.getElementById('recDoodleInp').value = d.recDoodle;
}

async function saveRecordsWeb() {
  const body = new URLSearchParams({ snake: document.getElementById('recSnakeInp').value || 0, tetris: document.getElementById('recTetrisInp').value || 0, flappy: document.getElementById('recFlappyInp').value || 0, pong: document.getElementById('recPongInp').value || 0, dino: document.getElementById('recDinoInp').value || 0, bottle: document.getElementById('recBottleInp').value || 0, doodle: document.getElementById('recDoodleInp').value || 0 });
  try { const res = await fetch('/records/set', {method:'POST', body}); if (res.ok) applyData(await res.json(), false); } catch (e) {}
}

const drawCanvas = document.getElementById('drawCanvas');
const drawCtx = drawCanvas.getContext('2d', {willReadFrequently:true});
let drawBrush = 2, drawInk = 1, drawingNow = false;
drawCtx.imageSmoothingEnabled = false; drawCtx.fillStyle = '#05080e'; drawCtx.fillRect(0,0,128,64);
function setBrush(v){drawBrush=v;}
function setDrawColor(v){drawInk=v;}
function drawPoint(ev){const r=drawCanvas.getBoundingClientRect();const x=Math.max(0,Math.min(127,Math.floor((ev.clientX-r.left)*128/r.width)));const y=Math.max(0,Math.min(63,Math.floor((ev.clientY-r.top)*64/r.height)));drawCtx.fillStyle=drawInk?'#f8fafc':'#05080e';drawCtx.fillRect(x-Math.floor(drawBrush/2),y-Math.floor(drawBrush/2),drawBrush,drawBrush);}
drawCanvas.addEventListener('pointerdown',e=>{drawingNow=true;drawCanvas.setPointerCapture(e.pointerId);drawPoint(e);});
drawCanvas.addEventListener('pointermove',e=>{if(drawingNow)drawPoint(e);});
drawCanvas.addEventListener('pointerup',()=>drawingNow=false);drawCanvas.addEventListener('pointercancel',()=>drawingNow=false);
function clearDrawing(){drawCtx.fillStyle='#05080e';drawCtx.fillRect(0,0,128,64);}
function templateLine(x1,y1,x2,y2){drawCtx.beginPath();drawCtx.moveTo(x1,y1);drawCtx.lineTo(x2,y2);drawCtx.stroke();}
function drawTemplate(name){clearDrawing();drawCtx.fillStyle='#f8fafc';drawCtx.strokeStyle='#f8fafc';drawCtx.lineWidth=2;drawCtx.lineCap='round';
 if(name==='tree'){drawCtx.fillRect(59,37,10,23);drawCtx.beginPath();drawCtx.arc(64,25,18,0,Math.PI*2);drawCtx.stroke();drawCtx.beginPath();drawCtx.arc(50,31,10,0,Math.PI*2);drawCtx.stroke();drawCtx.beginPath();drawCtx.arc(78,31,10,0,Math.PI*2);drawCtx.stroke();}
 if(name==='house'){drawCtx.strokeRect(34,28,60,32);templateLine(28,29,64,5);templateLine(64,5,100,29);drawCtx.strokeRect(57,42,14,18);drawCtx.strokeRect(40,35,10,10);drawCtx.strokeRect(79,35,10,10);}
 if(name==='sun'){drawCtx.beginPath();drawCtx.arc(64,30,15,0,Math.PI*2);drawCtx.stroke();for(let a=0;a<8;a++){let t=a*Math.PI/4;templateLine(64+Math.cos(t)*21,30+Math.sin(t)*21,64+Math.cos(t)*29,30+Math.sin(t)*29);}templateLine(0,58,128,58);}
 if(name==='flower'){drawCtx.beginPath();drawCtx.arc(64,19,8,0,Math.PI*2);drawCtx.stroke();for(let a=0;a<6;a++){let t=a*Math.PI/3;drawCtx.beginPath();drawCtx.arc(64+Math.cos(t)*13,19+Math.sin(t)*13,7,0,Math.PI*2);drawCtx.stroke();}templateLine(64,34,64,62);templateLine(64,48,48,41);templateLine(64,53,79,44);}
 if(name==='sea'){templateLine(0,28,128,28);for(let y of [37,47,57]){for(let x=0;x<128;x+=24){templateLine(x,y,x+8,y-4);templateLine(x+8,y-4,x+16,y);}}drawCtx.beginPath();drawCtx.arc(98,14,9,0,Math.PI*2);drawCtx.stroke();}
}
function canvasHex(){const d=drawCtx.getImageData(0,0,128,64).data;let out='';for(let b=0;b<1024;b++){let v=0;for(let k=0;k<8;k++){const i=(b*8+k)*4;if(d[i]>100||d[i+1]>100||d[i+2]>100)v|=(1<<(7-k));}out+=v.toString(16).padStart(2,'0');}return out;}
async function saveDrawing(){const title=document.getElementById('drawingTitle').value.trim();if(!title){setStatusMsg('Укажи название рисунка',true);return;}try{const res=await fetch('/drawings/save',{method:'POST',body:new URLSearchParams({title,data:canvasHex()})});if(res.ok){applyData(await res.json(),false);loadDrawings();}}catch(e){setStatusMsg('Не удалось сохранить рисунок',true);}}
async function loadDrawings(){const box=document.getElementById('drawingsList');if(!box)return;try{const r=await fetch('/drawings');if(!r.ok)throw 0;const a=await r.json();if(!a.length){box.textContent='Пока рисунков нет.';return;}box.innerHTML=a.map((d,i)=>`<div class='noteItem'><div class='noteTop'><span class='noteTopic'>${escHtml(d.title)}</span><div class='row'><button class='editBtn' onclick='loadDrawingIntoCanvas(${i})'>Открыть</button><button class='playBtn' onclick='previewDrawing(${i})'>На экран</button><button class='del' onclick='deleteDrawing(${i})'>Удалить</button></div></div></div>`).join('');}catch(e){box.textContent='Не удалось загрузить список рисунков.';}}
async function loadDrawingIntoCanvas(i){try{const r=await fetch('/drawings/data?idx='+i);if(!r.ok)return;const d=await r.json();document.getElementById('drawingTitle').value=d.title||'';const bytes=Uint8Array.from(d.data.match(/.{2}/g)||[],h=>parseInt(h,16));const img=drawCtx.createImageData(128,64);for(let p=0;p<8192;p++){const on=(bytes[p>>3]&(0x80>>(p&7)))!==0;const q=p*4;img.data[q]=img.data[q+1]=img.data[q+2]=on?248:5;img.data[q+3]=255;}drawCtx.putImageData(img,0,0);setStatusMsg('Рисунок открыт в редакторе',false);}catch(e){}}
async function previewDrawing(i){try{const r=await fetch('/drawings/view',{method:'POST',body:new URLSearchParams({idx:i})});if(r.ok)applyData(await r.json(),false);}catch(e){}}
async function deleteDrawing(i){try{const r=await fetch('/drawings/delete',{method:'POST',body:new URLSearchParams({idx:i})});if(r.ok){applyData(await r.json(),false);loadDrawings();}}catch(e){}}

function formatSecBadge(sec) {
  const s = Math.max(0, Number(sec) || 0);
  const m = Math.floor(s / 60);
  const r = s % 60;
  return '⏱ ' + String(m).padStart(2, '0') + ':' + String(r).padStart(2, '0');
}

function applyData(d, reloadLists) {
  if (typeof d.rev === 'number') lastRev = d.rev;
  if (typeof d.ver === 'string') document.getElementById('wVer').textContent = d.ver;
  if (typeof d.ip === 'string') document.getElementById('wIp').textContent = d.ip;
  if (typeof d.god === 'boolean') syncGodUi(d.god);
  document.getElementById('wState').textContent = d.state;
  document.getElementById('wCoins').textContent = d.god ? '∞ (БОГ)' : d.coins;
  document.getElementById('wSpins').textContent = d.totalSpins;
  if (typeof d.clicks === 'number') {
    document.getElementById('wClicksTop').textContent = d.clicks;
    document.getElementById('cTotal').textContent = d.clicks;
  }
  const tBadge = document.getElementById('wTimerBadge');
  if (tBadge) {
    if (d.timerRunning && typeof d.timerSec === 'number' && d.timerSec > 0) {
      tBadge.style.display = 'inline-block';
      tBadge.textContent = formatSecBadge(d.timerSec);
    } else {
      tBadge.style.display = 'none';
    }
  }
  syncRecordsInputs(d);
  setStatusMsg(d.status || '', Boolean(d.status && d.status.toLowerCase().includes('ошиб')));
  if (d.pianoNote) document.getElementById('pianoInfo').textContent = d.pianoFreq > 0 ? ('Последняя нота: ' + d.pianoNote) : 'Последний шаг: Пауза';
  const ledButton = document.getElementById('ledWebButton');
  if (ledButton) ledButton.textContent = d.ledOn ? 'Выключить LED' : 'Включить LED';
  const bpmInput = document.getElementById('metroBpmInput');
  if (bpmInput && document.activeElement !== bpmInput && Number.isFinite(Number(d.metroBpm))) bpmInput.value = d.metroBpm;
  const metroState = document.getElementById('metroWebState');
  if (metroState) metroState.textContent = d.metroRunning ? ('Метроном: ' + d.metroBpm + ' BPM') : 'Метроном остановлен';
  if (reloadLists) { if (activeTab === 'piano') loadSongsList(); if (activeTab === 'notes') loadNotesList(); }
  const spinActive = Boolean(d.spinning);
  const spinBtn = document.getElementById('spinBtn');
  spinBtn.disabled = spinActive || (!d.god && Number(d.coins) < 10);
  spinBtn.textContent = spinActive ? 'Барабаны крутятся…' : (spinBtn.disabled ? 'Нужно 10 монет' : 'Крутить спин (10 монет)');
  if (!spinActive) {
    if (animTimer) { clearInterval(animTimer); animTimer = null; }
    document.getElementById('r1').textContent = d.s1; document.getElementById('r2').textContent = d.s2; document.getElementById('r3').textContent = d.s3;
  } else {
    if (!animTimer) animTimer = setInterval(() => { ['r1','r2','r3'].forEach(id => document.getElementById(id).textContent = syms[Math.floor(Math.random()*syms.length)]); }, 85);
  }
}

async function refreshStatus(force) {
  if (document.hidden && !force) return;
  try { const res = await fetch('/status'); if (!res.ok) return; const d = await res.json(); if (!force && d.rev === lastRev && !d.timerRunning) return; applyData(d, true); } catch (e) {}
}

async function doWebClick() { try { const res = await fetch('/clicker/tap', {method:'POST'}); if (res.ok) applyData(await res.json(), false); } catch (e) {} }
async function resetWebClick() { try { const res = await fetch('/clicker/reset', {method:'POST'}); if (res.ok) applyData(await res.json(), false); } catch (e) {} }
async function startWebTimer(sec) { try { const res = await fetch('/timer/set', {method:'POST', body: new URLSearchParams({sec})}); if (res.ok) applyData(await res.json(), false); } catch (e) {} }
async function startCustomTimer() { const v = parseInt(document.getElementById('timerSecInput').value, 10) || 10; startWebTimer(v); }
async function stopWebTimer() { try { const res = await fetch('/timer/stop', {method:'POST'}); if (res.ok) applyData(await res.json(), false); } catch (e) {} }
async function pingBoard() { try { const res = await fetch('/ping', {method:'POST'}); if (res.ok) applyData(await res.json(), false); } catch (e) {} }
async function sendBanner() {
  const txt = document.getElementById('bannerInput').value.trim(); if (!txt) return;
  try { const res = await fetch('/banner', {method:'POST', body: new URLSearchParams({text: txt})}); if (res.ok) { document.getElementById('bannerInput').value = ''; applyData(await res.json(), false); } } catch (e) {}
}
async function sendPrankJoke() {
  const txt = jokes[Math.floor(Math.random() * jokes.length)];
  try { const res = await fetch('/banner', {method:'POST', body: new URLSearchParams({text: txt})}); if (res.ok) applyData(await res.json(), false); } catch (e) {}
}
async function toggleGod() { try { const res = await fetch('/god', {method:'POST'}); if (res.ok) applyData(await res.json(), false); } catch (e) {} }
async function toggleDisable() { try { const res = await fetch('/disable', {method:'POST'}); if (res.ok) applyData(await res.json(), false); } catch (e) {} }
async function sendMode(m) { try { const res = await fetch('/mode', {method:'POST', body: new URLSearchParams({m})}); if (res.ok) applyData(await res.json(), false); } catch (e) {} }
async function toggleLedWeb() { try { const res = await fetch('/led', {method:'POST'}); if (res.ok) applyData(await res.json(), false); } catch (e) {} }
async function setMetroWeb(running) {
  const bpm = document.getElementById('metroBpmInput').value;
  try { const res = await fetch('/metronome', {method:'POST', body:new URLSearchParams({bpm, running:running?'1':'0'})}); if (res.ok) applyData(await res.json(), false); } catch (e) {}
}
async function doSpin() { try { const res = await fetch('/spin', {method:'POST'}); const data = await res.json(); if (res.ok || res.status === 409) applyData(data, false); } catch (e) {} }
async function addCoins(customVal) { const val = customVal || document.getElementById('coinInput').value; try { const res = await fetch('/coins', {method:'POST', body: new URLSearchParams({amount: val})}); if (res.ok) applyData(await res.json(), false); } catch (e) {} }
function quickCoins(v) { document.getElementById('coinInput').value = v; addCoins(v); }
async function uploadNote() { const topic = document.getElementById('noteTopic').value.trim(); const bodyText = document.getElementById('noteBody').value.trim(); if (!topic) return; try { const res = await fetch('/notes/add', {method:'POST', body: new URLSearchParams({topic, body: bodyText})}); if (res.ok) { document.getElementById('noteTopic').value = ''; document.getElementById('noteBody').value = ''; applyData(await res.json(), true); } } catch (e) {} }
async function deleteNote(idx) { try { const res = await fetch('/notes/delete', {method:'POST', body: new URLSearchParams({idx})}); if (res.ok) applyData(await res.json(), true); } catch (e) {} }

buildPianoKeyboard(); setInterval(() => refreshStatus(false), 2200); refreshStatus(true);
</script></body></html>)=====";

const char OTA_PAGE_HTML[] PROGMEM = R"=====(<!DOCTYPE html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>
<title>ESP32 OTA Update</title><style>
body{font-family:system-ui,-apple-system,sans-serif;margin:0;padding:18px;background:#0d0f14;color:#f1f5f9;}
.card{max-width:480px;margin:auto;background:#161b24;padding:18px;border-radius:14px;border:1px solid #283042;}
h2{margin:0 0 8px;font-size:19px;} p{color:#94a3b8;font-size:13px;line-height:1.45;}
input[type=file]{width:100%;margin:14px 0;padding:10px;background:#0b0e14;border:1px solid #333d52;border-radius:10px;color:#e2e8f0;}
button,a{display:inline-block;text-align:center;text-decoration:none;width:100%;padding:11px;margin-top:8px;border-radius:10px;border:0;font-weight:600;font-size:14px;cursor:pointer;}
button{background:#2563eb;color:#fff;} a{background:#1f2634;color:#cbd5e1;} #prog{margin-top:12px;font-size:13px;color:#60a5fa;}
</style></head><body><div class='card'>
  <h2>Обновление ПО (OTA)</h2>
  <p>Выбери скомпилированный файл <b>.bin</b> и нажми «Прошить».</p>
  <form id='otaForm' method='POST' action='/update' enctype='multipart/form-data'>
    <input type='file' name='firmware' accept='.bin' required>
    <button type='submit'>Прошить ESP32</button>
  </form>
  <div id='prog'></div>
  <a href='/'>Назад в панель</a>
</div>
<script>
const f = document.getElementById('otaForm'); const p = document.getElementById('prog');
f.addEventListener('submit', e => { e.preventDefault(); const file = f.firmware.files[0]; if (!file) return; const xhr = new XMLHttpRequest(); xhr.open('POST', '/update', true); xhr.upload.onprogress = ev => { if (ev.lengthComputable) p.textContent = 'Загрузка: ' + Math.round((ev.loaded / ev.total) * 100) + '%'; }; xhr.onload = () => { p.textContent = xhr.responseText || 'Готово! Перезагрузка...'; }; xhr.onerror = () => { p.textContent = 'Ошибка передачи файла.'; }; const fd = new FormData(); fd.append('firmware', file, file.name); xhr.send(fd); });
</script></body></html>)=====";

static bool isUtf8Continuation(uint8_t b) { return (b & 0xC0) == 0x80; }

static String utf8Truncate(const String& s, size_t maxChars) {
  String out;
  size_t chars = 0, i = 0, n = s.length();
  while (i < n && chars < maxChars) {
    uint8_t b = (uint8_t)s[i];
    size_t seqLen = 1;
    if ((b & 0xE0) == 0xC0 && i + 1 < n && isUtf8Continuation((uint8_t)s[i + 1])) seqLen = 2;
    else if ((b & 0xF0) == 0xE0 && i + 2 < n && isUtf8Continuation((uint8_t)s[i + 1]) && isUtf8Continuation((uint8_t)s[i + 2])) seqLen = 3;
    else if ((b & 0xF8) == 0xF0 && i + 3 < n && isUtf8Continuation((uint8_t)s[i + 1]) && isUtf8Continuation((uint8_t)s[i + 2]) && isUtf8Continuation((uint8_t)s[i + 3])) seqLen = 4;
    for (size_t k = 0; k < seqLen; k++) out += s[i + k];
    i += seqLen;
    chars++;
  }
  return out;
}

static String sanitizeNoteText(const String& raw) {
  String s = raw;
  s.replace("\r\n", "\n");
  s.replace('\r', '\n');
  s.replace("\xE2\x80\x94", "-");
  s.replace("\xE2\x80\x93", "-");
  s.replace("\xE2\x80\xA6", "...");
  s.replace("\xC2\xA0", " ");
  return s;
}

static String jsonUnescape(const String& raw) {
  String out;
  out.reserve(raw.length());
  for (size_t i = 0; i < raw.length(); i++) {
    char c = raw[i];
    if (c == '\\' && i + 1 < raw.length()) {
      char n = raw[++i];
      if (n == 'n') out += '\n';
      else if (n == 'r') out += '\r';
      else if (n == 't') out += ' ';
      else out += n;
    } else out += c;
  }
  return out;
}

static bool extractJsonStringField(const String& obj, const char* key, String& valOut) {
  String pat = String("\"") + key + "\"";
  int kPos = obj.indexOf(pat);
  if (kPos < 0) return false;
  int colonPos = obj.indexOf(':', kPos + pat.length());
  if (colonPos < 0) return false;
  int qStart = obj.indexOf('"', colonPos + 1);
  if (qStart < 0) return false;
  String raw;
  bool escaped = false;
  for (int i = qStart + 1; i < (int)obj.length(); i++) {
    char c = obj[i];
    if (escaped) {
      raw += c;
      escaped = false;
    } else if (c == '\\') escaped = true;
    else if (c == '"') {
      valOut = jsonUnescape(raw);
      return true;
    } else raw += c;
  }
  return false;
}

static int findMatchingBracket(const String& s, int openPos, char openCh, char closeCh) {
  if (openPos < 0 || openPos >= (int)s.length() || s[openPos] != openCh) return -1;
  int depth = 0;
  bool inStr = false, esc = false;
  for (int i = openPos; i < (int)s.length(); i++) {
    char c = s[i];
    if (esc) {
      esc = false;
      continue;
    }
    if (c == '\\') {
      esc = true;
      continue;
    }
    if (c == '"') {
      inStr = !inStr;
      continue;
    }
    if (!inStr) {
      if (c == openCh) depth++;
      else if (c == closeCh) {
        depth--;
        if (depth == 0) return i;
      }
    }
  }
  return -1;
}

static int extractIntAfterKey(const String& obj, const char* key, bool& okOut) {
  okOut = false;
  String pat = String("\"") + key + "\"";
  int kPos = obj.indexOf(pat);
  if (kPos < 0) return 0;
  int colonPos = obj.indexOf(':', kPos + pat.length());
  if (colonPos < 0) return 0;
  int i = colonPos + 1;
  while (i < (int)obj.length() && (obj[i] == ' ' || obj[i] == '\t' || obj[i] == '\n' || obj[i] == '\r')) i++;
  String num;
  if (i < (int)obj.length() && obj[i] == '-') {
    num += '-';
    i++;
  }
  while (i < (int)obj.length() && obj[i] >= '0' && obj[i] <= '9') num += obj[i++];
  if (num.length() == 0 || num == "-") return 0;
  okOut = true;
  return num.toInt();
}

static long extractLongAfterKey(const String& obj, const char* key, bool& okOut) {
  okOut = false;
  String pat = String("\"") + key + "\"";
  int kPos = obj.indexOf(pat);
  if (kPos < 0) return 0L;
  int colonPos = obj.indexOf(':', kPos + pat.length());
  if (colonPos < 0) return 0L;
  int i = colonPos + 1;
  while (i < (int)obj.length() && (obj[i] == ' ' || obj[i] == '\t' || obj[i] == '\n' || obj[i] == '\r')) i++;
  String num;
  if (i < (int)obj.length() && obj[i] == '-') {
    num += '-';
    i++;
  }
  while (i < (int)obj.length() && obj[i] >= '0' && obj[i] <= '9') num += obj[i++];
  if (num.length() == 0 || num == "-") return 0L;
  okOut = true;
  return atol(num.c_str());
}

static bool extractBoolAfterKey(const String& obj, const char* key, bool& okOut) {
  okOut = false;
  String pat = String("\"") + key + "\"";
  int kPos = obj.indexOf(pat);
  if (kPos < 0) return false;
  int colonPos = obj.indexOf(':', kPos + pat.length());
  if (colonPos < 0) return false;
  int i = colonPos + 1;
  while (i < (int)obj.length() && (obj[i] == ' ' || obj[i] == '\t' || obj[i] == '\n' || obj[i] == '\r')) i++;
  if (obj.substring(i, i + 4) == "true") {
    okOut = true;
    return true;
  }
  if (obj.substring(i, i + 5) == "false") {
    okOut = true;
    return false;
  }
  return false;
}

static void saveConfigToSD() {
  if (!enotSdReady) return;
  digitalWrite(PIN_TOUCH_CS, HIGH);
  File f = SD.open(SD_CONFIG_FILE, "w");
  if (!f) return;
  f.print("{\n");
  f.print("  \"name\": \"" + escapeJsonStr(String(enotUserName)) + "\",\n");
  f.print("  \"birthDay\": " + String(enotBirthDay) + ",\n");
  f.print("  \"birthMonth\": " + String(enotBirthMonth) + ",\n");
  f.print("  \"theme\": " + String(enotTheme) + ",\n");
  f.print("  \"accent\": " + String(enotAccent) + ",\n");
  f.print("  \"sleepIdx\": " + String(sleepTimeoutIdx) + ",\n");
  f.print("  \"autoWifi\": " + String(autoWifiEnabled ? "true" : "false") + ",\n");
  f.print("  \"setupDone\": " + String(enotSetupDone ? "true" : "false") + "\n");
  f.print("}\n");
  f.flush();
  f.close();
}

static bool loadConfigFromSD() {
  if (!enotSdReady) return false;
  digitalWrite(PIN_TOUCH_CS, HIGH);
  const char* configPath = SD.exists(SD_CONFIG_FILE) ? SD_CONFIG_FILE : LEGACY_SD_CONFIG_FILE;
  if (!SD.exists(configPath)) return false;
  File f = SD.open(configPath, "r");
  if (!f) return false;
  String json = f.readString();
  f.close();
  if (json.length() < 2) return false;

  String nameVal;
  if (extractJsonStringField(json, "name", nameVal)) {
    nameVal.trim();
    strncpy(enotUserName, nameVal.c_str(), sizeof(enotUserName) - 1);
    enotUserName[sizeof(enotUserName) - 1] = '\0';
  }
  bool ok = false;
  int bm = extractIntAfterKey(json, "birthMonth", ok);
  if (ok && bm >= 1 && bm <= 12) enotBirthMonth = (uint8_t)bm;
  int bd = extractIntAfterKey(json, "birthDay", ok);
  if (ok && bd >= 1 && bd <= daysInMonth(enotBirthMonth)) enotBirthDay = (uint8_t)bd;
  int th = extractIntAfterKey(json, "theme", ok);
  if (ok && th >= 0 && th <= 1) enotTheme = (uint8_t)th;
  int ac = extractIntAfterKey(json, "accent", ok);
  if (ok && ac >= 0 && ac <= 6) enotAccent = (uint8_t)ac;
  int sl = extractIntAfterKey(json, "sleepIdx", ok);
  if (ok && sl >= 0 && sl <= 3) sleepTimeoutIdx = (uint8_t)sl;
  bool aw = extractBoolAfterKey(json, "autoWifi", ok);
  if (ok) autoWifiEnabled = aw;
  bool sdDone = extractBoolAfterKey(json, "setupDone", ok);
  if (ok) {
    enotSetupDone = sdDone;
    enotSetupScreen = !sdDone;
  }
  return true;
}

static bool wifiConnected() {
#ifdef ENOTKOD_OFFLINE_SIM
  return false;
#else
  return WiFi.status() == WL_CONNECTED;
#endif
}

static void startWifiConnection(const char* ssid, const char* password) {
#ifndef ENOTKOD_OFFLINE_SIM
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setTxPower(WIFI_POWER_11dBm);
  WiFi.begin(ssid, password);
#else
  (void)ssid;
  (void)password;
#endif
}

static void disconnectWifi() {
#ifndef ENOTKOD_OFFLINE_SIM
  WiFi.disconnect();
#endif
}

bool isAnyActiveGameState(GameState st) {
  return (st == ST_SLOT_GAME || st == ST_SNAKE_GAME || st == ST_TETRIS_GAME ||
          st == ST_BOTTLE_GAME || st == ST_FLAPPY_GAME || st == ST_PONG_GAME ||
          st == ST_DINO_GAME || st == ST_DOODLE_GAME || st == ST_CLICKER_GAME ||
          st == ST_EMU_GB_RUN);
}

static bool isBusyRealtimeGame(GameState st) {
  return (st == ST_SPINNING || st == ST_SNAKE_GAME || st == ST_TETRIS_GAME ||
          st == ST_FLAPPY_GAME || st == ST_PONG_GAME || st == ST_DINO_GAME ||
          st == ST_DOODLE_GAME || st == ST_OTA_UPDATING || st == ST_WIFI_SCAN ||
          st == ST_EMU_GB_RUN || st == ST_SCRIPT_APP);
}

void exitCurrentGameToSelect() {
  int targetCursor = 0;
  if (gameState == ST_SLOT_GAME || gameState == ST_NO_MONEY) {
    autoSpin = false;
    targetCursor = 0;
  } else if (gameState == ST_SNAKE_GAME || gameState == ST_SNAKE_OVER) targetCursor = 1;
  else if (gameState == ST_TETRIS_GAME || gameState == ST_TETRIS_OVER) targetCursor = 2;
  else if (gameState == ST_BOTTLE_GAME) {
    bottleState = 0;
    bottleLanded = true;
    targetCursor = 3;
  } else if (gameState == ST_FLAPPY_GAME || gameState == ST_FLAPPY_OVER) targetCursor = 4;
  else if (gameState == ST_PONG_GAME || gameState == ST_PONG_OVER) targetCursor = 5;
  else if (gameState == ST_DINO_GAME || gameState == ST_DINO_OVER) targetCursor = 6;
  else if (gameState == ST_DOODLE_GAME || gameState == ST_DOODLE_OVER) targetCursor = 7;
  else if (gameState == ST_CLICKER_GAME) {
    saveGameData();
    targetCursor = 8;
  } else if (gameState == ST_EMU_GB_RUN) {
    freeGbEmulator(true);
    gameState = ST_EMU_GB_SELECT;
    scanEmulatorRoms(true);
    beep(500, 45);
    markDirty();
    return;
  }

  gameState = ST_GAME_SELECT;
  menuCursor = targetCursor;
  beep(500, 45);
  markDirty();
}

void performClickerTap(bool withSound) {
  clickerCombo = 1;
  clickerPower = 1;
  clickerAuto = 0;
  lastClickMs = millis();

  clickerCount += 1;
  if (clickerCount > 999999999L) clickerCount = 999999999L;
  clickBtnAnim = 3;

  for (int i = 0; i < 6; i++) {
    if (clickParticles[i].life == 0) {
      clickParticles[i].x = (float)random(44, 80);
      clickParticles[i].y = 33.0f;
      clickParticles[i].vy = -1.1f;
      clickParticles[i].val = 1;
      clickParticles[i].life = 12;
      break;
    }
  }

  if (clickerCount >= 500) unlockAchievement(6);
  if (clickerCount % 25 == 0) saveGameData();
  if (withSound) beep(850, 20);
  markDirty();
}

void resetClickerCounter(bool withSound) {
  clickerCount = 0;
  clickBtnAnim = 0;
  for (int i = 0; i < 6; i++) clickParticles[i].life = 0;
  saveGameData();
  if (withSound) beep(450, 50);
  markDirty();
}

void updateClicker(unsigned long now) {
  (void)now;
  clickerCombo = 1;
  clickerPower = 1;
  clickerAuto = 0;
  bool changed = false;
  if (clickBtnAnim > 0) {
    clickBtnAnim--;
    changed = true;
  }
  for (int i = 0; i < 6; i++) {
    if (clickParticles[i].life > 0) {
      clickParticles[i].y += clickParticles[i].vy;
      clickParticles[i].life--;
      changed = true;
    }
  }
  if (changed && gameState == ST_CLICKER_GAME) needsRedraw = true;
}

void applyGodMode(bool enable) {
  godMode = enable;
  if (enable) {
    disabledMode = false;
    coins = GOD_COINS_VAL;
    displayCoins = GOD_COINS_VAL;
    for (uint8_t i = 0; i < ACH_COUNT; i++) achievements[i].unlocked = true;
    if (gameState == ST_SNAKE_OVER) gameState = ST_SNAKE_GAME;
    if (gameState == ST_TETRIS_OVER) gameState = ST_TETRIS_GAME;
    if (gameState == ST_FLAPPY_OVER) startFlappy();
    if (gameState == ST_PONG_OVER) {
      ballY = 54.0f;
      ballVY = -fabsf(ballVY);
      gameState = ST_PONG_GAME;
    }
    if (gameState == ST_DINO_OVER) {
      dinoY = DINO_GROUND_Y - 12;
      dinoVY = 0.0f;
      dinoJumping = false;
      gameState = ST_DINO_GAME;
    }
    if (gameState == ST_DOODLE_OVER) {
      doodleY = 38.0f;
      doodleVY = DOODLE_JUMP_V;
      gameState = ST_DOODLE_GAME;
    }
    lastWebStatus = "Режим бога включён";
    saveGameData();
    beep(1400, 110);
  } else {
    if (coins >= GOD_COINS_VAL) coins = 150;
    displayCoins = coins;
    lastWebStatus = "Режим бога выключен";
    saveGameData();
    beep(600, 80);
  }
  markDirty();
}

void applyDisabledMode(bool enable) {
  disabledMode = enable;
  if (enable) {
    godMode = false;
    autoSpin = false;
    stopSongPlayback();
    stopMetronome(false);
    noTone(BUZZER_PIN);
    lastWebStatus = "Приставка отключена";
    beep(320, 140);
  } else {
    lastWebStatus = "Приставка включена";
    beep(950, 90);
  }
  markDirty();
}

void saveNotesToFs() {
  if (!fsReady) return;
  File f = LittleFS.open(NOTES_FILE, "w");
  if (!f) return;
  f.print("[");
  for (size_t i = 0; i < notesList.size(); i++) {
    if (i > 0) f.print(",");
    f.print("{\"t\":\"" + escapeJsonStr(notesList[i].topic) + "\",\"b\":\"" + escapeJsonStr(notesList[i].body) + "\"}");
  }
  f.print("]");
  f.flush();
  f.close();
}

void loadNotesFromFs() {
  notesList.clear();
  if (!fsReady || !LittleFS.exists(NOTES_FILE)) return;
  File f = LittleFS.open(NOTES_FILE, "r");
  if (!f) return;
  String content = f.readString();
  f.close();
  int pos = 0;
  while (pos < (int)content.length() && notesList.size() < MAX_NOTES) {
    int objStart = content.indexOf('{', pos);
    if (objStart < 0) break;
    int objEnd = findMatchingBracket(content, objStart, '{', '}');
    if (objEnd < 0) break;
    String obj = content.substring(objStart, objEnd + 1);
    String tVal, bVal;
    if (extractJsonStringField(obj, "t", tVal) && extractJsonStringField(obj, "b", bVal)) {
      tVal = utf8Truncate(sanitizeNoteText(tVal), MAX_NOTE_TOPIC_W);
      tVal.trim();
      bVal = utf8Truncate(sanitizeNoteText(bVal), MAX_NOTE_BODY_W);
      bVal.trim();
      if (tVal.length() > 0) notesList.push_back({ tVal, bVal });
    }
    pos = objEnd + 1;
  }
}

bool saveSongsToFs(String* errOut) {
  if (!fsReady) {
    if (errOut) *errOut = "LittleFS не смонтирован";
    return false;
  }
  File f = LittleFS.open(SONGS_FILE, "w");
  if (!f) {
    if (errOut) *errOut = "Ошибка записи /songs.json";
    return false;
  }
  f.print("[");
  for (size_t i = 0; i < songsList.size(); i++) {
    if (i > 0) f.print(",");
    f.print("{\"title\":\"" + escapeJsonStr(songsList[i].title) + "\",\"steps\":[");
    for (size_t j = 0; j < songsList[i].steps.size(); j++) {
      if (j > 0) f.print(",");
      f.print("[" + String(songsList[i].steps[j].freq) + "," + String(songsList[i].steps[j].dur) + "]");
    }
    f.print("]}");
  }
  f.print("]");
  f.flush();
  f.close();
  return true;
}

static bool parseSongObject(const String& obj, SongItem& outSong) {
  String titleVal;
  if (!extractJsonStringField(obj, "title", titleVal)) return false;
  titleVal = utf8Truncate(sanitizeNoteText(titleVal), MAX_SONG_TITLE_W);
  titleVal.trim();
  if (titleVal.length() == 0) return false;
  int keyPos = obj.indexOf("\"steps\"");
  if (keyPos < 0) return false;
  int arrStart = obj.indexOf('[', keyPos);
  if (arrStart < 0) return false;
  int arrEnd = findMatchingBracket(obj, arrStart, '[', ']');
  if (arrEnd <= arrStart) return false;
  String arrStr = obj.substring(arrStart + 1, arrEnd);
  std::vector<SongStep> parsedSteps;
  int p = 0;
  while (p < (int)arrStr.length() && parsedSteps.size() < MAX_SONG_STEPS) {
    int pairStart = arrStr.indexOf('[', p);
    if (pairStart >= 0) {
      int pairEnd = findMatchingBracket(arrStr, pairStart, '[', ']');
      if (pairEnd < 0) break;
      String pairStr = arrStr.substring(pairStart + 1, pairEnd);
      int comma = pairStr.indexOf(',');
      if (comma > 0) {
        int fr = pairStr.substring(0, comma).toInt(), du = pairStr.substring(comma + 1).toInt();
        if (fr >= 0 && fr <= 4200 && du >= 30 && du <= 5000) parsedSteps.push_back({ fr, du });
      }
      p = pairEnd + 1;
      continue;
    }
    int elemStart = arrStr.indexOf('{', p);
    if (elemStart >= 0) {
      int elemEnd = findMatchingBracket(arrStr, elemStart, '{', '}');
      if (elemEnd < 0) break;
      String elemStr = arrStr.substring(elemStart, elemEnd + 1);
      bool okF = false, okD = false;
      int fr = extractIntAfterKey(elemStr, "freq", okF), du = extractIntAfterKey(elemStr, "dur", okD);
      if (okF && okD && fr >= 0 && fr <= 4200 && du >= 30 && du <= 5000) parsedSteps.push_back({ fr, du });
      p = elemEnd + 1;
      continue;
    }
    break;
  }
  if (parsedSteps.empty()) return false;
  outSong.title = titleVal;
  outSong.steps = parsedSteps;
  return true;
}

void loadSongsFromFs() {
  songsList.clear();
  if (!fsReady || !LittleFS.exists(SONGS_FILE)) return;
  File f = LittleFS.open(SONGS_FILE, "r");
  if (!f) return;
  String content = f.readString();
  f.close();
  int pos = 0;
  while (pos < (int)content.length() && songsList.size() < MAX_SONGS) {
    int objStart = content.indexOf('{', pos);
    if (objStart < 0) break;
    int objEnd = findMatchingBracket(content, objStart, '{', '}');
    if (objEnd < 0) break;
    SongItem item;
    if (parseSongObject(content.substring(objStart, objEnd + 1), item)) songsList.push_back(item);
    pos = objEnd + 1;
  }
}

void initStorage() {
  const esp_partition_t* fsPartition = esp_partition_find_first(
    ESP_PARTITION_TYPE_DATA,
    ESP_PARTITION_SUBTYPE_DATA_SPIFFS,
    nullptr
  );
  if (!fsPartition) {
    fsReady = false;
    fsInitMsg = "Раздел LittleFS не найден";
    Serial.println("LittleFS: раздел SPIFFS не найден в таблице разделов");
    return;
  }
  Serial.printf("LittleFS partition: %s (%u bytes)\n", fsPartition->label, (unsigned)fsPartition->size);
  fsReady = LittleFS.begin(false, "/littlefs", 10, fsPartition->label);
  if (!fsReady) {
    LittleFS.end();
    bool formatted = LittleFS.format();
    Serial.print("LittleFS format: ");
    Serial.println(formatted ? "OK" : "ошибка");
    fsReady = formatted && LittleFS.begin(false, "/littlefs", 10, fsPartition->label);
    fsInitMsg = fsReady ? "LittleFS создан" :
      (formatted ? "Ошибка повторного монтирования" : "Ошибка форматирования");
  } else fsInitMsg = "LittleFS готов";
  Serial.print("LittleFS: ");
  Serial.println(fsInitMsg);
  if (fsReady) {
    loadNotesFromFs();
    loadSongsFromFs();
    loadDrawingsFromFs();
  }
}

void addOrUpdateNote(const String& topic, const String& body) {
  String cleanTopic = sanitizeNoteText(topic);
  cleanTopic.trim();
  if (cleanTopic.length() == 0) cleanTopic = "Без темы";
  cleanTopic = utf8Truncate(cleanTopic, MAX_NOTE_TOPIC_W);
  String cleanBody = sanitizeNoteText(body);
  cleanBody.trim();
  cleanBody = utf8Truncate(cleanBody, MAX_NOTE_BODY_W);
  for (size_t i = 0; i < notesList.size(); i++) {
    if (notesList[i].topic.equalsIgnoreCase(cleanTopic)) {
      notesList[i].topic = cleanTopic;
      notesList[i].body = cleanBody;
      noteCursor = (int)i;
      saveNotesToFs();
      markDirty();
      return;
    }
  }
  if (notesList.size() >= MAX_NOTES) notesList.erase(notesList.begin());
  notesList.push_back({ cleanTopic, cleanBody });
  noteCursor = (int)notesList.size() - 1;
  saveNotesToFs();
  markDirty();
}

void deleteNoteByIndex(int idx) {
  if (idx < 0 || idx >= (int)notesList.size()) return;
  if (activeNoteIdx == idx) {
    activeNoteIdx = -1;
    if (gameState == ST_NOTE_VIEW) gameState = ST_NOTES_LIST;
  } else if (activeNoteIdx > idx) activeNoteIdx--;
  notesList.erase(notesList.begin() + idx);
  if (noteCursor >= (int)notesList.size()) noteCursor = max(0, (int)notesList.size() - 1);
  saveNotesToFs();
  markDirty();
}

int addOrUpdateSong(const String& title, const std::vector<SongStep>& steps, String* errOut) {
  String cleanTitle = sanitizeNoteText(title);
  cleanTitle.trim();
  if (cleanTitle.length() == 0) cleanTitle = "Без названия";
  cleanTitle = utf8Truncate(cleanTitle, MAX_SONG_TITLE_W);
  std::vector<SongStep> validSteps;
  for (size_t i = 0; i < steps.size() && validSteps.size() < MAX_SONG_STEPS; i++) {
    validSteps.push_back({ constrain(steps[i].freq, 0, 4200), constrain(steps[i].dur, 30, 5000) });
  }
  if (validSteps.empty()) {
    if (errOut) *errOut = "Список шагов пуст";
    return -1;
  }
  int targetIdx = -1;
  for (size_t i = 0; i < songsList.size(); i++) {
    if (songsList[i].title.equalsIgnoreCase(cleanTitle)) {
      songsList[i].title = cleanTitle;
      songsList[i].steps = validSteps;
      targetIdx = (int)i;
      break;
    }
  }
  if (targetIdx < 0) {
    if (songsList.size() >= MAX_SONGS) songsList.erase(songsList.begin());
    songsList.push_back({ cleanTitle, validSteps });
    targetIdx = (int)songsList.size() - 1;
  }
  String fsErr;
  if (!saveSongsToFs(&fsErr)) {
    if (errOut) *errOut = fsErr;
    return -1;
  }
  pianoSongCursor = targetIdx;
  markDirty();
  return targetIdx;
}

void deleteSongByIndex(int idx) {
  if (idx < 0 || idx >= (int)songsList.size()) return;
  if (songPlaying && activeSongIdx == idx) stopSongPlayback();
  else if (songPlaying && activeSongIdx > idx) activeSongIdx--;
  songsList.erase(songsList.begin() + idx);
  if (pianoSongCursor >= (int)songsList.size()) pianoSongCursor = max(0, (int)songsList.size() - 1);
  saveSongsToFs();
  markDirty();
}

int importSongsFromJson(const String& rawJson, String* errOut) {
  String s = sanitizeNoteText(rawJson);
  s.trim();
  if (s.length() == 0) {
    if (errOut) *errOut = "Файл бэкапа пуст";
    return 0;
  }
  std::vector<SongItem> imported;
  int pos = 0;
  while (pos < (int)s.length() && imported.size() < MAX_SONGS) {
    int objStart = s.indexOf('{', pos);
    if (objStart < 0) break;
    int objEnd = findMatchingBracket(s, objStart, '{', '}');
    if (objEnd < 0) break;
    SongItem item;
    if (parseSongObject(s.substring(objStart, objEnd + 1), item)) imported.push_back(item);
    pos = objEnd + 1;
  }
  if (imported.empty()) {
    if (errOut) *errOut = "Не найдено ни одной валидной песни";
    return 0;
  }
  for (size_t k = 0; k < imported.size(); k++) {
    bool merged = false;
    for (size_t i = 0; i < songsList.size(); i++) {
      if (songsList[i].title.equalsIgnoreCase(imported[k].title)) {
        songsList[i] = imported[k];
        merged = true;
        break;
      }
    }
    if (!merged) {
      if (songsList.size() >= MAX_SONGS) songsList.erase(songsList.begin());
      songsList.push_back(imported[k]);
    }
  }
  String fsErr;
  if (!saveSongsToFs(&fsErr)) {
    if (errOut) *errOut = fsErr;
    return 0;
  }
  markDirty();
  return (int)imported.size();
}

void buildNoteLines(const String& text, std::vector<String>& linesOut, size_t maxCharsPerLine) {
  linesOut.clear();
  if (maxCharsPerLine < 6) maxCharsPerLine = 6;
  String normalized = sanitizeNoteText(text);
  int start = 0;
  while (start <= (int)normalized.length()) {
    int nl = normalized.indexOf('\n', start);
    String para = (nl >= 0) ? normalized.substring(start, nl) : normalized.substring(start);
    if (para.length() == 0) linesOut.push_back("");
    else {
      std::vector<String> glyphs;
      size_t i = 0;
      while (i < para.length()) {
        uint8_t b = (uint8_t)para[i];
        size_t seqLen = 1;
        if ((b & 0xE0) == 0xC0 && i + 1 < para.length() && isUtf8Continuation((uint8_t)para[i + 1])) seqLen = 2;
        else if ((b & 0xF0) == 0xE0 && i + 2 < para.length() && isUtf8Continuation((uint8_t)para[i + 1]) && isUtf8Continuation((uint8_t)para[i + 2])) seqLen = 3;
        else if ((b & 0xF8) == 0xF0 && i + 3 < para.length() && isUtf8Continuation((uint8_t)para[i + 1]) && isUtf8Continuation((uint8_t)para[i + 2]) && isUtf8Continuation((uint8_t)para[i + 3])) seqLen = 4;
        glyphs.push_back(para.substring(i, i + seqLen));
        i += seqLen;
      }
      size_t pos = 0;
      while (pos < glyphs.size()) {
        size_t take = min(maxCharsPerLine, glyphs.size() - pos), cut = take;
        if (pos + take < glyphs.size()) {
          for (size_t back = take; back > 4; back--)
            if (glyphs[pos + back - 1] == " ") {
              cut = back - 1;
              break;
            }
        }
        String line;
        for (size_t k = 0; k < cut; k++) line += glyphs[pos + k];
        line.trim();
        linesOut.push_back(line);
        pos += cut;
        while (pos < glyphs.size() && glyphs[pos] == " ") pos++;
      }
    }
    if (nl < 0) break;
    start = nl + 1;
  }
  if (linesOut.empty()) linesOut.push_back("(пусто)");
}

int getMaxMenuItem(GameState st) {
  switch (st) {
    case ST_MAIN_MENU: return (int)MAIN_MENU_ITEM_COUNT - 1;
    case ST_TOOLS_MENU: return 2;
    case ST_APP_STORE: return appStoreItems.empty() ? 0 : (int)appStoreItems.size() - 1;
    case ST_BT_PLAYER: return songsList.empty() ? 0 : (int)songsList.size() - 1;
    case ST_DRAWINGS_MENU: return drawingsList.empty() ? 0 : ((int)drawingsList.size() - 1);
    case ST_GAME_SELECT: return (int)GAME_MENU_ITEM_COUNT - 1;
    case ST_EMU_NES_SELECT:
    case ST_EMU_GB_SELECT: return emuRomList.empty() ? 0 : ((int)emuRomList.size() - 1);
    case ST_SETTINGS_MENU: return 9;
    case ST_WIFI_MANAGEMENT: return 4;
    case ST_ACHIEVEMENTS_MENU: return ACH_COUNT - 1;
    case ST_CLOCK_MENU: return 3;
    case ST_MUSIC_MENU: return 3;
    case ST_RECOVERY_MENU: return 3;
    case ST_NOTES_LIST: return (notesList.empty()) ? 0 : ((int)notesList.size() - 1);
    default: return 0;
  }
}

static void enterMainMenuItem() {
  if (menuCursor != 3) stopWebServer();
  switch (menuCursor) {
    case 0:
      if (!checkHeapSafe()) {
        gameState = ST_MAIN_MENU;
        lastWebStatus = "Недостаточно свободной памяти";
        markDirty();
        return;
      }
      gameState = ST_GAME_SELECT;
      menuCursor = 0;
      break;
    case 1:
      if (!enotSdReady) initEnotSD();
      sdCurrentPath = "/ENOTkod";
      sdCursor = 0;
      sdRefreshList();
      gameState = ST_SD_BROWSER;
      menuCursor = 0;
      break;
    case 2:
      gameState = ST_TOOLS_MENU;
      menuCursor = 0;
      break;
    case 3:
      gameState = ST_WIFI_MANAGEMENT;
      menuCursor = 0;
      break;
    case 4:
      gameState = ST_SETTINGS_MENU;
      menuCursor = 0;
      break;
    case 5:
      gameState = ST_INFO_SCREEN;
      break;
  }
  markDirty();
}

static uint16_t lerpColor(uint16_t a, uint16_t b, uint8_t t) {
  int ar = (a >> 11) & 0x1F, ag = (a >> 5) & 0x3F, ab = a & 0x1F;
  int br = (b >> 11) & 0x1F, bg = (b >> 5) & 0x3F, bb = b & 0x1F;
  uint8_t r = (uint8_t)(ar + ((br - ar) * (int)t) / 255);
  uint8_t g = (uint8_t)(ag + ((bg - ag) * (int)t) / 255);
  uint8_t bl = (uint8_t)(ab + ((bb - ab) * (int)t) / 255);
  return ((uint16_t)r << 11) | ((uint16_t)g << 5) | bl;
}

static bool checkHeapSafe() {
  const size_t freeHeap = ESP.getFreeHeap();
  const size_t largestBlock = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  animationsEnabled = largestBlock >= 30000;
  if (freeHeap < 30000 || largestBlock < 30000) {
    Serial.printf("Heap warning: free=%u largest=%u\n", (unsigned)freeHeap, (unsigned)largestBlock);
  }
  if (freeHeap < 15000 || largestBlock < 15000) {
    if (gameState == ST_EMU_GB_RUN) {
      freeGbEmulator(true);
      gameState = ST_GAME_SELECT;
      menuCursor = 11;
      lastWebStatus = "Эмулятор остановлен: мало памяти";
      markDirty();
    }
    return false;
  }
  return true;
}

static void mainMenuTouchTick() {
  if (gameState != ST_MAIN_MENU) return;
  pollEnotTouch();
  if (!touchTap) return;
  touchTap = false;
  for (int i = 0; i < (int)MAIN_MENU_ITEM_COUNT; i++) {
    const int x = (i % 2 == 0) ? 8 : 126;
    const int y = 56 + (i / 2) * 82;
    if (touchX < x || touchX >= x + 106 || touchY < y || touchY >= y + 72) continue;
    if (menuCursor == i) enterMainMenuItem();
    else {
      menuCursor = i;
      markDirty();
    }
    return;
  }
}

String escapeJsonStr(const String& s) {
  String out;
  out.reserve(s.length() + 12);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '\\') out += "\\\\";
    else if (c == '"') out += "\\\"";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else out += c;
  }
  return out;
}

void wakeScreen() {
  screenSleeping = false;
  idleTimer = millis();
  markDirty();
}

void startArchScreensaver() {
  if (getSleepTimeoutMs() == 0) return;
  screenSleeping = true;
  archX = (float)random(4, 128 - ARCH_LOGO_W - 4);
  archY = (float)random(4, 64 - ARCH_LOGO_H - 4);
  archVX = (random(0, 2) == 0) ? 0.85f : -0.85f;
  archVY = (random(0, 2) == 0) ? 0.65f : -0.65f;
  archTimer = millis();
  markDirty();
}

void updateArchScreensaver() {
  if (!screenSleeping) return;
  unsigned long now = millis();
  if ((unsigned long)(now - archTimer) < 30) return;
  archTimer = now;
  archX += archVX;
  archY += archVY;
  if (archX <= 2.0f) {
    archX = 2.0f;
    archVX = -archVX;
  } else if (archX >= (float)(126 - ARCH_LOGO_W)) {
    archX = (float)(126 - ARCH_LOGO_W);
    archVX = -archVX;
  }
  if (archY <= 2.0f) {
    archY = 2.0f;
    archVY = -archVY;
  } else if (archY >= (float)(62 - ARCH_LOGO_H)) {
    archY = (float)(62 - ARCH_LOGO_H);
    archVY = -archVY;
  }
  needsRedraw = true;
}

void drawArchLogo(int x, int y) {
  const int cx = x + 22, topY = y + 2, botY = y + 26;
  int prevLx = cx, prevLy = topY;
  for (int i = 1; i <= 15; i++) {
    float t = (float)i / 15.0f;
    int lx = cx - (int)roundf(powf(t, 1.5f) * 16.0f), ly = topY + (int)roundf(t * (botY - topY));
    u8g2.drawLine(prevLx, prevLy, lx, ly);
    if (i >= 4) u8g2.drawLine(prevLx + 1, prevLy, lx + 1, ly);
    prevLx = lx;
    prevLy = ly;
  }
  int prevRx = cx + 1, prevRy = topY + 6;
  for (int i = 1; i <= 11; i++) {
    float t = (float)i / 11.0f;
    int rx = (cx + 1) + (int)roundf(powf(t, 1.4f) * 15.0f), ry = (topY + 6) + (int)roundf(t * (botY - (topY + 6)));
    u8g2.drawLine(prevRx, prevRy, rx, ry);
    if (i >= 3) u8g2.drawLine(prevRx + 1, prevRy, rx + 1, ry);
    prevRx = rx;
    prevRy = ry;
  }
  u8g2.drawLine(cx - 2, y + 19, cx + 13, y + 24);
  u8g2.setFont(ENOT_FONT_SMALL);
  u8g2.drawStr(x + 1, y + 36, "ESP32 CONSOLE");
}

struct CalcParser {
  const char* s;
  size_t pos;
  bool err;
  const char* errText;
  void skipSpaces() {
    while (s[pos] == ' ' || s[pos] == '\t') pos++;
  }
  double parseExpr() {
    double val = parseTerm();
    while (!err) {
      skipSpaces();
      char op = s[pos];
      if (op == '+' || op == '-') {
        pos++;
        double rhs = parseTerm();
        if (err) return 0.0;
        val = (op == '+') ? val + rhs : val - rhs;
      } else break;
    }
    return val;
  }
  double parseTerm() {
    double val = parseFactor();
    while (!err) {
      skipSpaces();
      char op = s[pos];
      if (op == '*' || op == '/') {
        pos++;
        double rhs = parseFactor();
        if (err) return 0.0;
        if (op == '*') val *= rhs;
        else {
          if (fabs(rhs) < 1e-12) {
            err = true;
            errText = "Деление на 0";
            return 0.0;
          }
          val /= rhs;
        }
      } else break;
    }
    return val;
  }
  double parseFactor() {
    skipSpaces();
    char c = s[pos];
    if (c == '+') {
      pos++;
      return parseFactor();
    }
    if (c == '-') {
      pos++;
      return -parseFactor();
    }
    if (c == '(') {
      pos++;
      double v = parseExpr();
      skipSpaces();
      if (s[pos] != ')') {
        err = true;
        errText = "Нет скобки";
        return 0.0;
      }
      pos++;
      return v;
    }
    if ((c >= '0' && c <= '9') || c == '.') {
      char numBuf[32];
      size_t nIdx = 0;
      bool hasDot = false, hasDigit = false;
      while ((s[pos] >= '0' && s[pos] <= '9') || s[pos] == '.') {
        if (s[pos] == '.') {
          if (hasDot) {
            err = true;
            errText = "Лишняя точка";
            return 0.0;
          }
          hasDot = true;
        } else hasDigit = true;
        if (nIdx >= sizeof(numBuf) - 1) {
          err = true;
          errText = "Длинное число";
          return 0.0;
        }
        numBuf[nIdx++] = s[pos++];
      }
      if (!hasDigit) {
        err = true;
        errText = "Не число";
        return 0.0;
      }
      numBuf[nIdx] = '\0';
      return ::strtod(numBuf, nullptr);
    }
    if (c == '\0') {
      err = true;
      errText = "Незакончено";
      return 0.0;
    }
    err = true;
    errText = "Синтаксис";
    return 0.0;
  }
};

static bool isCalcOp(char c) { return (c == '+' || c == '-' || c == '*' || c == '/'); }

void evaluateCalcExpression(const char* expr) {
  calcError = false;
  calcHasResult = false;
  calcErrMsg = "";
  calcResult = 0.0;
  if (!expr || expr[0] == '\0') return;
  CalcParser p{ expr, 0, false, "" };
  double res = p.parseExpr();
  p.skipSpaces();
  if (!p.err && p.s[p.pos] != '\0') {
    p.err = true;
    p.errText = "Лишний знак";
  }
  if (p.err || isnan(res) || isinf(res)) {
    calcError = true;
    calcErrMsg = (p.err && p.errText) ? String(p.errText) : String("Ошибка");
  } else {
    calcResult = res;
    calcHasResult = true;
  }
}

void appendCalcChar(char ch) {
  size_t len = strlen(calcExpr);
  if (len >= MAX_CALC_EXPR) return;
  if (isCalcOp(ch) && len > 0 && isCalcOp(calcExpr[len - 1])) {
    if (ch == '-' && calcExpr[len - 1] != '-') {
      calcExpr[len] = ch;
      calcExpr[len + 1] = '\0';
    } else calcExpr[len - 1] = ch;
    evaluateCalcExpression(calcExpr);
    return;
  }
  calcExpr[len] = ch;
  calcExpr[len + 1] = '\0';
  evaluateCalcExpression(calcExpr);
}

void backspaceCalcExpr() {
  size_t len = strlen(calcExpr);
  if (len > 0) {
    calcExpr[len - 1] = '\0';
    evaluateCalcExpression(calcExpr);
  }
}

int midiToFreq(int midiNote) {
  midiNote = constrain(midiNote, 36, 96);
  return constrain((int)roundf(440.0f * powf(2.0f, ((float)midiNote - 69.0f) / 12.0f)), 65, 2400);
}

String midiToLabel(int midiNote) {
  const char* names[12] = { "До", "До#", "Ре", "Ре#", "Ми", "Фа", "Фа#", "Соль", "Соль#", "Ля", "Ля#", "Си" };
  return String(names[((midiNote % 12) + 12) % 12]) + String((midiNote / 12) - 1);
}

String freqToLabel(int freq) {
  if (freq <= 0) return "Пауза";
  return midiToLabel((int)roundf(69.0f + 12.0f * log2f((float)freq / 440.0f)));
}

void playMidiNote(int midiNote, int durMs) {
  stopSongPlayback();
  metroRunning = false;
  metroWebOwned = false;
  midiNote = constrain(midiNote, 36, 96);
  durMs = constrain(durMs, 40, 2000);
  int freq = midiToFreq(midiNote);
  lastPlayedFreq = freq;
  lastPlayedNoteName = midiToLabel(midiNote);
  if (soundEnabled) tone(BUZZER_PIN, freq, durMs);
  markDirty();
}

void triggerPauseStep(int durMs) {
  stopSongPlayback();
  metroRunning = false;
  metroWebOwned = false;
  lastPlayedFreq = 0;
  lastPlayedNoteName = "Пауза";
  noTone(BUZZER_PIN);
  (void)durMs;
  markDirty();
}

void stopSongPlayback() {
  if (songPlaying) {
    songPlaying = false;
    activeSongStepLabel = "";
    noTone(BUZZER_PIN);
    markDirty();
  } else noTone(BUZZER_PIN);
}

static void applySongStepAt(size_t idx, unsigned long baseMs) {
  const SongStep& st = songsList[activeSongIdx].steps[idx];
  unsigned long safeDur = (unsigned long)max(60, st.dur);
  noTone(BUZZER_PIN);
  if (st.freq > 0) {
    activeSongStepLabel = String(st.freq) + " Гц";
    lastPlayedFreq = st.freq;
    if (soundEnabled) tone(BUZZER_PIN, st.freq, (unsigned int)safeDur);
  } else {
    activeSongStepLabel = "Пауза";
    lastPlayedFreq = 0;
  }
  nextSongStepMs = baseMs + safeDur + 35UL;
  markDirty();
}

void startSongPlayback(int songIdx) {
  if (songIdx < 0 || songIdx >= (int)songsList.size() || songsList[songIdx].steps.empty()) return;
  metroRunning = false;
  metroWebOwned = false;
  noTone(BUZZER_PIN);
  activeSeq = nullptr;
  activeSeqLen = 0;
  activeSeqIdx = 0;
  pianoSongCursor = songIdx;
  activeSongIdx = songIdx;
  activeSongStepIdx = 0;
  songPlaying = true;
  applySongStepAt(0, millis());
}

void updateSongPlayback(unsigned long now) {
  if (!songPlaying) return;
  if (activeSongIdx < 0 || activeSongIdx >= (int)songsList.size()) {
    stopSongPlayback();
    return;
  }
  if ((long)(now - nextSongStepMs) < 0) return;
  activeSongStepIdx++;
  if (activeSongStepIdx >= songsList[activeSongIdx].steps.size()) {
    stopSongPlayback();
    return;
  }
  applySongStepAt(activeSongStepIdx, now);
}

void stopMetronome(bool goToMenu) {
  metroRunning = false;
  metroWebOwned = false;
  metroBeat = 0;
  noTone(BUZZER_PIN);
  if (goToMenu) {
    gameState = ST_MUSIC_MENU;
    menuCursor = 1;
  }
  markDirty();
}

void setMetronomeBpm(int nextBpm) {
  metroBpm = constrain(nextBpm, MIN_BPM, MAX_BPM);
  nextMetroMs = millis() + max(1UL, 60000UL / (unsigned long)metroBpm);
  markDirty();
}

void updateMetronome(unsigned long now) {
  if (!metroRunning) return;
  if (gameState != ST_METRONOME && (!metroWebOwned || !webServerStarted)) {
    stopMetronome(false);
    return;
  }
  if ((long)(now - nextMetroMs) < 0) return;
  const unsigned long beatInterval = max(1UL, 60000UL / (unsigned long)constrain(metroBpm, MIN_BPM, MAX_BPM));
  nextMetroMs = now + beatInterval;
  metroBeat = (metroBeat + 1) % 4;
  noTone(BUZZER_PIN);
  if (soundEnabled) tone(BUZZER_PIN, (metroBeat == 0) ? 1480 : 980, (unsigned int)max(1UL, min(45UL, beatInterval / 2)));
  markDirty();
}

void scanWifiNetworksSafe(bool allowRetry) {
#ifdef ENOTKOD_OFFLINE_SIM
  (void)allowRetry;
  wifiScanActive = false;
  wifiNetCount = 0;
  menuCursor = 0;
  gameState = ST_WIFI_LIST;
  markDirty();
#else
  wifiScanActive = true;
  wifiScanStartMs = millis();
  if (allowRetry) wifiScanRetries = 0;
  gameState = ST_WIFI_SCAN;
  markDirty();
  WiFi.scanDelete();
  if (WiFi.getMode() == WIFI_OFF) WiFi.mode(WIFI_STA);
  else if (!(WiFi.getMode() & WIFI_STA)) WiFi.mode(WIFI_AP_STA);
  WiFi.setSleep(false);
  WiFi.setTxPower(WIFI_POWER_11dBm);
  WiFi.scanNetworks(true, true);
#endif
}

void pollWifiScanAsync(unsigned long now) {
#ifdef ENOTKOD_OFFLINE_SIM
  (void)now;
#else
  if (!wifiScanActive) return;
  int res = WiFi.scanComplete();
  if (res == WIFI_SCAN_RUNNING) {
    if ((unsigned long)(now - wifiScanStartMs) > 10000UL) {
      WiFi.scanDelete();
      if (wifiScanRetries < 2) {
        wifiScanRetries++;
        wifiScanStartMs = now;
        WiFi.scanNetworks(true, true);
        return;
      }
      wifiScanActive = false;
      wifiNetCount = 0;
      menuCursor = 0;
      if (gameState == ST_WIFI_SCAN) gameState = ST_WIFI_LIST;
      markDirty();
    }
    return;
  }
  if (res <= 0 && wifiScanRetries < 2) {
    WiFi.scanDelete();
    wifiScanRetries++;
    wifiScanStartMs = now;
    WiFi.scanNetworks(true, true);
    return;
  }
  wifiScanActive = false;
  wifiNetCount = max(0, res);
  menuCursor = 0;
  if (gameState == ST_WIFI_SCAN) gameState = ST_WIFI_LIST;
  markDirty();
#endif
}

void syncNtpTime(bool force) {
  if (wifiConnected() && (!ntpConfigured || force)) {
    configTime(GMT_OFFSET_SEC, DAYLIGHT_OFFSET_SEC, "pool.ntp.org", "time.nist.gov");
    ntpConfigured = true;
    lastClockPollMs = 0;
  }
}

void updateClockCache(unsigned long now) {
  if (gameState != ST_NET_CLOCK) return;
  if ((unsigned long)(now - lastClockPollMs) < 500UL) return;
  lastClockPollMs = now;
  struct tm timeinfo;
  if (wifiConnected() && getLocalTime(&timeinfo, 5)) {
    char prevTime[16];
    strncpy(prevTime, cachedTimeBuf, sizeof(prevTime));
    snprintf(cachedTimeBuf, sizeof(cachedTimeBuf), "%02d:%02d:%02d", timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);
    snprintf(cachedDateBuf, sizeof(cachedDateBuf), "%02d.%02d.%04d", timeinfo.tm_mday, timeinfo.tm_mon + 1, timeinfo.tm_year + 1900);
    cachedTimeValid = true;
    if (strcmp(prevTime, cachedTimeBuf) != 0) needsRedraw = true;
  } else {
    cachedTimeValid = false;
  }
}

String wmoCodeToCondition(int code) {
  if (code == 0) return "Ясно";
  if (code == 1 || code == 2) return "Малооблачно";
  if (code == 3) return "Облачно";
  if (code == 45 || code == 48) return "Туман";
  if ((code >= 51 && code <= 67) || (code >= 80 && code <= 82)) return "Дождь";
  if ((code >= 71 && code <= 77) || code == 85 || code == 86) return "Снег";
  if (code >= 95) return "Гроза";
  return "Переменно";
}

void fetchWeatherIfNeeded(bool force) {
  if (!wifiConnected()) return;
  unsigned long now = millis();
  if (!force && lastWeatherMs > 0 && ((unsigned long)(now - lastWeatherMs) < WEATHER_REFRESH_MS)) return;
  lastWeatherMs = now;
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  String url = "https://api.open-meteo.com/v1/forecast?latitude=" + String(WEATHER_LAT, 2) + "&longitude=" + String(WEATHER_LON, 2) + "&current=temperature_2m,weather_code";
  if (!http.begin(client, url)) return;
  http.setTimeout(2500);
  if (http.GET() == HTTP_CODE_OK) {
    String payload = http.getString();
    int curPos = payload.indexOf("\"current\"");
    String slice = (curPos >= 0) ? payload.substring(curPos) : payload;
    int tPos = slice.indexOf("\"temperature_2m\""), cPos = slice.indexOf("\"weather_code\"");
    if (tPos >= 0 && cPos >= 0) {
      int tColon = slice.indexOf(':', tPos), cColon = slice.indexOf(':', cPos);
      if (tColon >= 0 && cColon >= 0) {
        String tStr = slice.substring(tColon + 1, tColon + 10), cStr = slice.substring(cColon + 1, cColon + 8);
        tStr.trim();
        cStr.trim();
        weatherTempC = tStr.toFloat();
        weatherCondition = wmoCodeToCondition(cStr.toInt());
        weatherValid = true;
      }
    }
  }
  http.end();
  client.stop();
}

void runUrlOtaUpdate() {
  const esp_partition_t* runningPartition = esp_ota_get_running_partition();
  const esp_partition_t* updatePartition = esp_ota_get_next_update_partition(nullptr);
  if (!updatePartition ||
      (runningPartition && updatePartition->address == runningPartition->address)) {
    lastWebStatus = "Нет OTA-слота. Обновите через USB";
    markDirty();
    return;
  }
  if (!wifiConnected()) {
    lastWebStatus = "Нет Wi-Fi для OTA";
    markDirty();
    if (gameState != ST_RECOVERY_MENU) gameState = ST_SETTINGS_MENU;
    return;
  }
  stopSongPlayback();
  stopMetronome(false);
  GameState prevState = gameState;
  gameState = ST_OTA_UPDATING;
  otaProgressPct = 5;
  lastOtaUiMs = 0;
  lastWebStatus = "Скачивание обновления...";
  markDirty();
  renderDisplay();

  WiFiClientSecure client;
  client.setInsecure();
  httpUpdate.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  httpUpdate.onProgress([](int cur, int total) {
    if (total > 0) {
      int nextPct = constrain((int)(((long long)cur * 100LL) / (long long)total), 0, 100);
      unsigned long m = millis();
      if (nextPct != otaProgressPct && ((unsigned long)(m - lastOtaUiMs) >= 150 || nextPct == 100)) {
        otaProgressPct = nextPct;
        lastOtaUiMs = m;
        needsRedraw = true;
        renderDisplay();
      }
    }
  });

  t_httpUpdate_return ret = httpUpdate.update(client, OTA_URL);
  if (ret == HTTP_UPDATE_OK) {
    otaProgressPct = 100;
    lastWebStatus = "OTA готово! Ребут...";
    gameState = ST_OTA_DONE;
    restartAtMs = millis() + 450;
    markDirty();
    renderDisplay();
  } else {
    lastWebStatus = (ret == HTTP_UPDATE_NO_UPDATES) ? "Обновлений нет" : ("OTA ошибка: " + httpUpdate.getLastErrorString());
    gameState = (prevState == ST_RECOVERY_MENU) ? ST_RECOVERY_MENU : ST_SETTINGS_MENU;
    markDirty();
  }
}

const char* stateToName(GameState st) {
  if (disabledMode) return "ОТКЛЮЧЕНО";
  if (godMode) return "РЕЖИМ БОГА";
  switch (st) {
    case ST_MAIN_MENU: return "Главное меню";
    case ST_CREDITS_MENU: return "Авторы";
    case ST_SETTINGS_MENU: return "Настройки";
    case ST_INFO_SCREEN: return "Информация";
    case ST_ACHIEVEMENTS_MENU: return "Ачивки";
    case ST_COIN_KEYBOARD: return "Ввод монет";
    case ST_RESET_STEP_1:
    case ST_RESET_STEP_2:
    case ST_RESET_STEP_3: return "Подтверждение сброса";
    case ST_TEST_CONFIRM:
    case ST_TEST_MELODY:
    case ST_TEST_MODE: return "Тест устройства";
    case ST_WIFI_MANAGEMENT: return "Wi-Fi: управление";
    case ST_WIFI_CONNECTED_INFO: return "Wi-Fi: подключено";
    case ST_WIFI_SCAN: return "Wi-Fi: поиск сетей";
    case ST_WIFI_LIST: return "Wi-Fi: сети";
    case ST_WIFI_KEYBOARD: return "Wi-Fi: пароль";
    case ST_WIFI_CONNECTING: return "Wi-Fi: подключение";
    case ST_WIFI_ERROR: return "Wi-Fi: ошибка";
    case ST_GAME_SELECT: return "Выбор игры";
    case ST_EMU_NES_SELECT: return "Эмулятор NES";
    case ST_EMU_GB_SELECT:
    case ST_EMU_GB_RUN: return "Эмулятор Game Boy";
    case ST_SLOT_GAME:
    case ST_SPINNING:
    case ST_WIN_ANIM:
    case ST_LOSE_ANIM:
    case ST_NO_MONEY: return "Слоты";
    case ST_SNAKE_GAME:
    case ST_SNAKE_OVER: return "Змейка";
    case ST_TETRIS_GAME:
    case ST_TETRIS_OVER: return "Тетрис";
    case ST_BOTTLE_GAME: return "Баттл Флип";
    case ST_FLAPPY_GAME:
    case ST_FLAPPY_OVER: return "Flappy Bird";
    case ST_PONG_GAME:
    case ST_PONG_OVER: return "Понг";
    case ST_DINO_GAME:
    case ST_DINO_OVER: return "Динозаврик";
    case ST_DOODLE_GAME:
    case ST_DOODLE_OVER: return "Doodle Jump";
    case ST_CLICKER_GAME: return "Счётчик";
    case ST_WEB_MESSAGE: return "Сообщение";
    case ST_RECORDS_SCREEN: return "Рекорды";
    case ST_CALCULATOR: return "Калькулятор";
    case ST_MUSIC_MENU:
    case ST_PIANO_MODE:
    case ST_PIANO_COMPOSER: return "Музыка / Песни";
    case ST_METRONOME: return "Музыка / Метроном";
    case ST_NOTES_LIST:
    case ST_NOTE_VIEW: return "Шпаргалки";
    case ST_DRAWINGS_MENU: return "Рисовалка";
    case ST_ART_VIEW: return "Рисунок";
    case ST_SD_BROWSER: return "Файловый браузер";
    case ST_IMAGE_VIEW: return "Просмотр изображения";
    case ST_APP_STORE: return "Приложения";
    case ST_BT_PLAYER: return "Bluetooth-плеер";
    case ST_SCRIPT_APP: return userAppTitle.length() ? userAppTitle.c_str() : "Приложение";
    case ST_RECOVERY_MENU:
    case ST_OTA_WAIT:
    case ST_OTA_UPDATING:
    case ST_OTA_DONE: return "Recovery / OTA";
    case ST_CLOCK_MENU:
    case ST_NET_CLOCK:
    case ST_STOPWATCH:
    case ST_TIMER_SET:
    case ST_TIMER_RUNNING:
    case ST_TIMER_DONE: return "Часы";
    default: return "Меню / Система";
  }
}

const char* symbolToChar(int s) {
  switch (s) {
    case 0: return "🍎";
    case 1: return "7️⃣";
    case 2: return "🌙";
    case 3: return "🍇";
    case 4: return "⭐";
    default: return "🚀";
  }
}

bool isSlotRoundActive() {
  return gameState == ST_SPINNING || gameState == ST_WIN_ANIM || gameState == ST_LOSE_ANIM;
}

String buildStatusJson() {
  unsigned long remSec = (getCurrentTimerRemainingMs() + 999UL) / 1000UL;
  String json = "{";
  json += "\"rev\":" + String(stateRev) + ",";
  json += "\"ver\":\"" + escapeJsonStr(String(FW_VERSION)) + "\",";
  json += "\"ip\":\"" + escapeJsonStr(ipAddressStr) + "\",";
  json += "\"state\":\"" + escapeJsonStr(String(stateToName(gameState))) + "\",";
  json += "\"god\":" + String(godMode ? "true" : "false") + ",";
  json += "\"spinning\":" + String(isSlotRoundActive() ? "true" : "false") + ",";
  json += "\"timerRunning\":" + String(timerRunning ? "true" : "false") + ",";
  json += "\"timerSec\":" + String(remSec) + ",";
  json += "\"coins\":" + String(coins) + ",";
  json += "\"totalSpins\":" + String(totalSpins) + ",";
  json += "\"clicks\":" + String(clickerCount) + ",";
  json += "\"clickPower\":1,";
  json += "\"clickAuto\":0,";
  json += "\"s1\":\"" + String(symbolToChar(slot1)) + "\",";
  json += "\"s2\":\"" + String(symbolToChar(slot2)) + "\",";
  json += "\"s3\":\"" + String(symbolToChar(slot3)) + "\",";
  json += "\"pianoNote\":\"" + escapeJsonStr(lastPlayedNoteName) + "\",";
  json += "\"pianoFreq\":" + String(lastPlayedFreq) + ",";
  json += "\"metroBpm\":" + String(metroBpm) + ",";
  json += "\"metroRunning\":" + String(metroRunning ? "true" : "false") + ",";
  json += "\"ledOn\":" + String(statusLedOn ? "true" : "false") + ",";
  json += "\"recSnake\":" + String(snakeRecord) + ",";
  json += "\"recTetris\":" + String(tetrisRecord) + ",";
  json += "\"recFlappy\":" + String(flappyRecord) + ",";
  json += "\"recPong\":" + String(pongRecord) + ",";
  json += "\"recDino\":" + String(dinoRecord) + ",";
  json += "\"recBottle\":" + String(bottleRecord) + ",";
  json += "\"recDoodle\":" + String(doodleRecord) + ",";
  json += "\"status\":\"" + escapeJsonStr(lastWebStatus) + "\"";
  return json + "}";
}

String drawingPath(int idx) { return "/draw" + String(idx) + ".bin"; }

bool saveDrawingToFs(const DrawingItem& item, int index) {
  if (!fsReady || index < 0 || index >= (int)MAX_DRAWINGS || item.pixels.size() != DRAWING_BYTES) return false;
  File f = LittleFS.open(drawingPath(index), "w");
  if (!f) return false;
  uint8_t titleLen = (uint8_t)min((int)item.title.length(), 96);
  f.write(&titleLen, 1);
  f.write((const uint8_t*)item.title.c_str(), titleLen);
  size_t written = f.write(item.pixels.data(), item.pixels.size());
  f.flush();
  f.close();
  return written == item.pixels.size();
}

void loadDrawingsFromFs() {
  drawingsList.clear();
  if (!fsReady) return;
  for (int i = 0; i < (int)MAX_DRAWINGS; i++) {
    String path = drawingPath(i);
    if (!LittleFS.exists(path)) continue;
    File f = LittleFS.open(path, "r");
    if (!f) continue;
    uint8_t titleLen = 0;
    if (f.read(&titleLen, 1) != 1 || titleLen > 96) {
      f.close();
      continue;
    }
    String title;
    for (uint8_t n = 0; n < titleLen && f.available(); n++) title += (char)f.read();
    DrawingItem item;
    item.title = title;
    item.pixels.resize(DRAWING_BYTES);
    size_t got = f.read(item.pixels.data(), DRAWING_BYTES);
    f.close();
    if (got == DRAWING_BYTES) drawingsList.push_back(item);
  }
}

String buildDrawingsJson() {
  String out = "[";
  for (size_t i = 0; i < drawingsList.size(); i++) {
    if (i) out += ",";
    out += "{\"id\":" + String(i) + ",\"title\":\"" + escapeJsonStr(drawingsList[i].title) + "\"}";
  }
  return out + "]";
}

void handleDrawingSaveWeb() {
  String title = sanitizeNoteText(server.hasArg("title") ? server.arg("title") : "Рисунок");
  title = utf8Truncate(title, 24);
  title.trim();
  String hex = server.hasArg("data") ? server.arg("data") : "";
  if (!fsReady || title.length() == 0 || hex.length() != DRAWING_BYTES * 2) {
    lastWebStatus = "Ошибка: проверь название и размер рисунка";
    server.send(400, "application/json", buildStatusJson());
    return;
  }
  DrawingItem item;
  item.title = title;
  item.pixels.resize(DRAWING_BYTES);
  for (size_t i = 0; i < DRAWING_BYTES; i++) {
    char b[3] = { hex[i * 2], hex[i * 2 + 1], 0 };
    char* end = nullptr;
    long v = strtol(b, &end, 16);
    if (!end || *end != '\0' || v < 0 || v > 255) {
      lastWebStatus = "Ошибка данных рисунка";
      server.send(400, "application/json", buildStatusJson());
      return;
    }
    item.pixels[i] = (uint8_t)v;
  }
  int idx = -1;
  for (size_t i = 0; i < drawingsList.size(); i++)
    if (drawingsList[i].title.equalsIgnoreCase(title)) {
      idx = (int)i;
      break;
    }
  if (idx < 0) {
    if (drawingsList.size() >= MAX_DRAWINGS) {
      lastWebStatus = "Память рисунков заполнена (8/8)";
      server.send(507, "application/json", buildStatusJson());
      return;
    }
    drawingsList.push_back(item);
    idx = (int)drawingsList.size() - 1;
  } else drawingsList[idx] = item;
  if (!saveDrawingToFs(item, idx)) {
    lastWebStatus = "Ошибка записи рисунка";
    server.send(500, "application/json", buildStatusJson());
    return;
  }
  lastWebStatus = "Рисунок сохранён: " + title;
  beep(1200, 45);
  markDirty();
  server.send(200, "application/json", buildStatusJson());
}

void handleDrawingDataWeb() {
  int idx = server.hasArg("idx") ? server.arg("idx").toInt() : -1;
  if (idx < 0 || idx >= (int)drawingsList.size()) {
    server.send(404, "application/json", "{}");
    return;
  }
  String out = "{\"title\":\"" + escapeJsonStr(drawingsList[idx].title) + "\",\"data\":\"";
  static const char HEX_DIGITS[] = "0123456789abcdef";
  for (size_t i = 0; i < drawingsList[idx].pixels.size(); i++) {
    uint8_t b = drawingsList[idx].pixels[i];
    out += HEX_DIGITS[b >> 4];
    out += HEX_DIGITS[b & 15];
  }
  out += "\"}";
  server.send(200, "application/json", out);
}

void handleDrawingViewWeb() {
  int idx = server.hasArg("idx") ? server.arg("idx").toInt() : -1;
  if (idx >= 0 && idx < (int)drawingsList.size()) {
    activeDrawingIdx = idx;
    gameState = ST_ART_VIEW;
    wakeScreen();
    lastWebStatus = "Открыт рисунок: " + drawingsList[idx].title;
    markDirty();
    server.send(200, "application/json", buildStatusJson());
    return;
  }
  server.send(404, "application/json", buildStatusJson());
}

void handleDrawingDeleteWeb() {
  int idx = server.hasArg("idx") ? server.arg("idx").toInt() : -1;
  if (idx >= 0 && idx < (int)drawingsList.size()) {
    LittleFS.remove(drawingPath(idx));
    drawingsList.erase(drawingsList.begin() + idx);
    for (int i = 0; i < (int)MAX_DRAWINGS; i++) LittleFS.remove(drawingPath(i));
    for (size_t i = 0; i < drawingsList.size(); i++) saveDrawingToFs(drawingsList[i], (int)i);
    if (activeDrawingIdx == idx) activeDrawingIdx = -1;
    else if (activeDrawingIdx > idx) activeDrawingIdx--;
    lastWebStatus = "Рисунок удалён";
    markDirty();
  }
  server.send(200, "application/json", buildStatusJson());
}

String buildNotesJsonArray() {
  String out = "[";
  for (size_t i = 0; i < notesList.size(); i++) {
    if (i > 0) out += ",";
    out += "{\"id\":" + String(i) + ",\"topic\":\"" + escapeJsonStr(notesList[i].topic) + "\",\"body\":\"" + escapeJsonStr(notesList[i].body) + "\"}";
  }
  return out + "]";
}

String buildSongsJsonArray() {
  String out = "[";
  for (size_t i = 0; i < songsList.size(); i++) {
    if (i > 0) out += ",";
    out += "{\"id\":" + String(i) + ",\"title\":\"" + escapeJsonStr(songsList[i].title) + "\",\"count\":" + String(songsList[i].steps.size()) + ",\"steps\":[";
    for (size_t j = 0; j < songsList[i].steps.size(); j++) {
      if (j > 0) out += ",";
      out += "{\"freq\":" + String(songsList[i].steps[j].freq) + ",\"dur\":" + String(songsList[i].steps[j].dur) + ",\"label\":\"" + escapeJsonStr(freqToLabel(songsList[i].steps[j].freq)) + "\"}";
    }
    out += "]}";
  }
  return out + "]";
}

void handleRootWeb() { server.send_P(200, "text/html", WEB_PAGE_HTML); }
void handleStatusWeb() { server.send(200, "application/json", buildStatusJson()); }
void handleGodWeb() { wakeScreen(); applyGodMode(!godMode); server.send(200, "application/json", buildStatusJson()); }
void handleDisableWeb() { wakeScreen(); applyDisabledMode(!disabledMode); server.send(200, "application/json", buildStatusJson()); }
void handleClickerTapWeb() {
  if (disabledMode) {
    lastWebStatus = "Приставка отключена";
    server.send(200, "application/json", buildStatusJson());
    return;
  }
  wakeScreen();
  performClickerTap(true);
  lastWebStatus = "+1 (" + String(clickerCount) + ")";
  server.send(200, "application/json", buildStatusJson());
}

void handleClickerResetWeb() {
  wakeScreen();
  resetClickerCounter(true);
  lastWebStatus = "Счётчик сброшен (0)";
  server.send(200, "application/json", buildStatusJson());
}

void handleTimerSetWeb() {
  if (disabledMode) {
    lastWebStatus = "Приставка отключена";
    server.send(200, "application/json", buildStatusJson());
    return;
  }
  long sec = server.hasArg("sec") ? server.arg("sec").toInt() : 60;
  sec = constrain(sec, 1L, 86400L);
  unsigned long ms = (unsigned long)sec * 1000UL;
  timerRemainingMs = ms;
  timerTargetMs = millis() + ms;
  timerRunning = true;
  timerAlarmStep = 0;
  beep(1100, 60);
  lastWebStatus = "Таймер запущен: " + String(sec) + " сек";
  markDirty();
  server.send(200, "application/json", buildStatusJson());
}

void handleTimerStopWeb() {
  timerRunning = false;
  timerRemainingMs = 0;
  timerAlarmStep = 0;
  beep(450, 45);
  lastWebStatus = "Таймер остановлен";
  markDirty();
  server.send(200, "application/json", buildStatusJson());
}

void handlePingWeb() {
  wakeScreen();
  startToneSeq(PING_SEQ, sizeof(PING_SEQ) / sizeof(PING_SEQ[0]), false);
  webBannerText = "Я ТУТ! СИГНАЛ С ТЕЛЕФОНА";
  webBannerUntilMs = millis() + 3000UL;
  gameState = ST_WEB_MESSAGE;
  lastWebStatus = "Сигнал поиска отправлен на консоль!";
  markDirty();
  server.send(200, "application/json", buildStatusJson());
}

void handleBannerWeb() {
  if (server.hasArg("text")) {
    String t = sanitizeNoteText(server.arg("text"));
    t.trim();
    if (t.length() > 0) {
      wakeScreen();
      webBannerText = utf8Truncate(t, 44);
      webBannerUntilMs = millis() + 6000UL;
      gameState = ST_WEB_MESSAGE;
      beep(1150, 70);
      lastWebStatus = "Сообщение выведено на экран";
      markDirty();
    }
  }
  server.send(200, "application/json", buildStatusJson());
}

void handleRecordsSetWeb() {
  if (!godMode) {
    lastWebStatus = "Ошибка: доступен только в режиме бога";
    markDirty();
    server.send(200, "application/json", buildStatusJson());
    return;
  }
  if (server.hasArg("snake")) snakeRecord = constrain(server.arg("snake").toInt(), 0, 99999);
  if (server.hasArg("tetris")) tetrisRecord = constrain(server.arg("tetris").toInt(), 0, 99999);
  if (server.hasArg("flappy")) flappyRecord = constrain(server.arg("flappy").toInt(), 0, 99999);
  if (server.hasArg("pong")) pongRecord = constrain(server.arg("pong").toInt(), 0, 99999);
  if (server.hasArg("dino")) dinoRecord = constrain(server.arg("dino").toInt(), 0, 99999);
  if (server.hasArg("bottle")) bottleRecord = constrain(server.arg("bottle").toInt(), 0, 99999);
  if (server.hasArg("doodle")) doodleRecord = constrain(server.arg("doodle").toInt(), 0, 99999);
  saveGameData();
  beep(1250, 50);
  lastWebStatus = "Рекорды сохранены";
  markDirty();
  server.send(200, "application/json", buildStatusJson());
}

void handlePianoWeb() {
  if (disabledMode) {
    lastWebStatus = "Приставка отключена";
    server.send(200, "application/json", buildStatusJson());
    return;
  }
  int dur = server.hasArg("dur") ? constrain(server.arg("dur").toInt(), 40, 2500) : 260;
  if (server.hasArg("pause") && server.arg("pause") == "1") {
    triggerPauseStep(dur);
    lastWebStatus = "Пианино: Пауза";
  } else if (server.hasArg("midi")) {
    playMidiNote(constrain(server.arg("midi").toInt(), 36, 96), dur);
    lastWebStatus = "Пианино: " + lastPlayedNoteName;
  } else if (server.hasArg("freq")) {
    stopSongPlayback();
    stopMetronome(false);
    int freq = constrain(server.arg("freq").toInt(), 65, 2400);
    lastPlayedFreq = freq;
    lastPlayedNoteName = freqToLabel(freq);
    if (soundEnabled) tone(BUZZER_PIN, freq, dur);
    lastWebStatus = "Пианино: " + lastPlayedNoteName;
  }
  markDirty();
  server.send(200, "application/json", buildStatusJson());
}

void handleSongsAddWeb() {
  String title = sanitizeNoteText(server.hasArg("title") ? server.arg("title") : "");
  title.trim();
  String seq = server.hasArg("seq") ? server.arg("seq") : "";
  bool playAfter = server.hasArg("play") && server.arg("play") == "1";
  if (title.length() == 0) {
    lastWebStatus = "Ошибка: укажи название";
    markDirty();
    server.send(200, "application/json", buildStatusJson());
    return;
  }
  std::vector<SongStep> steps;
  int pos = 0;
  while (pos <= (int)seq.length() && steps.size() < MAX_SONG_STEPS) {
    int comma = seq.indexOf(',', pos);
    String token = (comma >= 0) ? seq.substring(pos, comma) : seq.substring(pos);
    token.trim();
    int colon = token.indexOf(':');
    if (colon > 0) {
      int fr = token.substring(0, colon).toInt(), du = token.substring(colon + 1).toInt();
      if (fr >= 0 && fr <= 4200 && du >= 30 && du <= 5000) steps.push_back({ fr, du });
    }
    if (comma < 0) break;
    pos = comma + 1;
  }
  if (!steps.empty()) {
    String errMsg;
    int savedIdx = addOrUpdateSong(title, steps, &errMsg);
    if (savedIdx >= 0 && playAfter) {
      disabledMode = false;
      wakeScreen();
      gameState = ST_PIANO_MODE;
      startSongPlayback(savedIdx);
      lastWebStatus = "Играет: " + title;
    } else if (savedIdx >= 0) {
      beep(1200, 50);
      lastWebStatus = "Сохранено: " + title;
    } else lastWebStatus = "Ошибка: " + errMsg;
  }
  markDirty();
  server.send(200, "application/json", buildStatusJson());
}

void handleSongsImportWeb() {
  String rawJson = server.hasArg("json") ? server.arg("json") : (server.hasArg("plain") ? server.arg("plain") : "");
  String errMsg;
  int count = importSongsFromJson(rawJson, &errMsg);
  lastWebStatus = (count > 0) ? ("Импортировано песен: " + String(count)) : ("Ошибка импорта: " + errMsg);
  if (count > 0) beep(1250, 60);
  markDirty();
  server.send(200, "application/json", buildStatusJson());
}

void handleSongsPlayWeb() {
  if (!disabledMode && server.hasArg("idx")) {
    int idx = server.arg("idx").toInt();
    if (idx >= 0 && idx < (int)songsList.size()) {
      wakeScreen();
      gameState = ST_PIANO_MODE;
      startSongPlayback(idx);
      lastWebStatus = "Играет: " + songsList[idx].title;
      markDirty();
    }
  }
  server.send(200, "application/json", buildStatusJson());
}

void handleSongsDeleteWeb() {
  if (server.hasArg("idx")) {
    deleteSongByIndex(server.arg("idx").toInt());
    beep(650, 35);
    lastWebStatus = "Песня удалена";
    markDirty();
  }
  server.send(200, "application/json", buildStatusJson());
}

void handleModeWeb() {
  if (disabledMode) {
    lastWebStatus = "Приставка отключена";
    server.send(200, "application/json", buildStatusJson());
    return;
  }
  if (server.hasArg("m")) {
    String m = server.arg("m");
    wakeScreen();
    if (m != "piano") stopSongPlayback();
    if (m != "metro") stopMetronome(false);
    if (m == "menu") {
      gameState = ST_MAIN_MENU;
      menuCursor = 0;
      lastWebStatus = "Открыто Главное меню";
    } else if (m == "slots") {
      gameState = ST_SLOT_GAME;
      lastWebStatus = "Включены Слоты";
    } else if (m == "snake") {
      startSnake();
      lastWebStatus = "Включена Змейка";
    } else if (m == "tetris") {
      startTetris();
      lastWebStatus = "Включен Тетрис";
    } else if (m == "bottle") {
      gameState = ST_BOTTLE_GAME;
      bottleState = 0;
      bottleLanded = true;
      bottleScore = 0;
      bottleAnimTime = millis();
      lastWebStatus = "Включен Баттл Флип";
    } else if (m == "flappy") {
      startFlappy();
      lastWebStatus = "Включен Flappy Bird";
    } else if (m == "pong") {
      startPong();
      lastWebStatus = "Включен Понг";
    } else if (m == "dino") {
      startDino();
      lastWebStatus = "Включен Динозаврик";
    } else if (m == "doodle") {
      startDoodle();
      lastWebStatus = "Включен Doodle Jump";
    } else if (m == "clicker") {
      gameState = ST_CLICKER_GAME;
      lastWebStatus = "Открыт счётчик";
    } else if (m == "records") {
      gameState = ST_RECORDS_SCREEN;
      lastWebStatus = "Открыты Рекорды";
    } else if (m == "clock") {
      syncNtpTime(false);
      fetchWeatherIfNeeded(false);
      gameState = ST_NET_CLOCK;
      lastWebStatus = "Открыты Часы";
    } else if (m == "music") {
      gameState = ST_MUSIC_MENU;
      menuCursor = 0;
      lastWebStatus = "Открыто меню Музыка";
    } else if (m == "metro") {
      metroRunning = true;
      metroBeat = 0;
      setMetronomeBpm(metroBpm);
      gameState = ST_METRONOME;
      lastWebStatus = "Включен Метроном";
    } else if (m == "calc") {
      evaluateCalcExpression(calcExpr);
      gameState = ST_CALCULATOR;
      lastWebStatus = "Открыт Калькулятор";
    } else if (m == "piano") {
      gameState = ST_PIANO_MODE;
      lastWebStatus = "Открыт плеер песен";
    } else if (m == "store") {
      gameState = ST_APP_STORE;
      loadAppStoreCatalog();
      menuCursor = 0;
      lastWebStatus = "Открыта загрузка приложений";
    } else if (m == "btplayer") {
      gameState = ST_BT_PLAYER;
      lastWebStatus = "Открыт Bluetooth-плеер";
    } else if (m == "notes") {
      gameState = ST_NOTES_LIST;
      noteCursor = 0;
      lastWebStatus = "Открыты Шпаргалки";
    }
    markDirty();
  }
  server.send(200, "application/json", buildStatusJson());
}

void handleNotesAddWeb() {
  String t = sanitizeNoteText(server.hasArg("topic") ? server.arg("topic") : "");
  t.trim();
  String b = server.hasArg("body") ? server.arg("body") : "";
  if (t.length() > 0) {
    addOrUpdateNote(t, b);
    beep(1150, 45);
    lastWebStatus = "Загружена шпаргалка: " + t;
  }
  markDirty();
  server.send(200, "application/json", buildStatusJson());
}

void handleNotesDeleteWeb() {
  if (server.hasArg("idx")) {
    deleteNoteByIndex(server.arg("idx").toInt());
    beep(650, 35);
    lastWebStatus = "Шпаргалка удалена";
    markDirty();
  }
  server.send(200, "application/json", buildStatusJson());
}

void handleCoinsWeb() {
  if (godMode) {
    coins = GOD_COINS_VAL;
    displayCoins = GOD_COINS_VAL;
    lastWebStatus = "Режим бога включён";
    markDirty();
    server.send(200, "application/json", buildStatusJson());
    return;
  }
  if (server.hasArg("amount")) {
    long addVal = server.arg("amount").toInt();
    if (addVal > 0) {
      coins += addVal;
      if (coins > MAX_COINS) coins = MAX_COINS;
      saveGameData();
      beep(1250, 60);
      lastWebStatus = "Добавлено +" + String(addVal) + " монет";
      markDirty();
    }
  }
  server.send(200, "application/json", buildStatusJson());
}

void handleSpinWeb() {
  if (disabledMode) {
    lastWebStatus = "Приставка отключена";
    server.send(200, "application/json", buildStatusJson());
    return;
  }
  if (isSlotRoundActive()) {
    lastWebStatus = "Дождитесь завершения спина";
    server.send(409, "application/json", buildStatusJson());
    return;
  }
  wakeScreen();
  stopSongPlayback();
  stopMetronome(false);
  gameState = ST_SLOT_GAME;
  if (!godMode && coins < FIXED_SPIN_COST) {
    autoSpin = false;
    gameState = ST_NO_MONEY;
    stateTimer = millis();
    lastWebStatus = "Не хватает монет";
  } else {
    startSpin();
    lastWebStatus = "Крутится спин...";
  }
  markDirty();
  server.send(200, "application/json", buildStatusJson());
}

void handleOtaUpload() {
  HTTPUpload& upload = server.upload();
  if (upload.status == UPLOAD_FILE_START) {
    disabledMode = false;
    wakeScreen();
    stopSongPlayback();
    stopMetronome(false);
    otaArmed = true;
    otaStartFailed = false;
    otaWriteFailed = false;
    otaUploadedBytes = 0;
    otaProgressPct = 0;
    lastOtaUiMs = 0;
    gameState = ST_OTA_UPDATING;
    lastWebStatus = "Прошивка OTA...";
    markDirty();
    renderDisplay();
    if (!Update.begin((upload.totalSize > 0) ? upload.totalSize : UPDATE_SIZE_UNKNOWN)) {
      otaStartFailed = true;
      lastWebStatus = "Ошибка старта OTA";
    }
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (otaStartFailed || otaWriteFailed) return;
    size_t written = Update.write(upload.buf, upload.currentSize);
    if (written != upload.currentSize) {
      otaWriteFailed = true;
      lastWebStatus = "Ошибка записи блока";
    } else {
      otaUploadedBytes += written;
      if (upload.totalSize > 0) otaProgressPct = constrain((int)(((unsigned long long)otaUploadedBytes * 100ULL) / upload.totalSize), 0, 99);
    }
    unsigned long m = millis();
    if ((unsigned long)(m - lastOtaUiMs) >= 160) {
      lastOtaUiMs = m;
      needsRedraw = true;
      renderDisplay();
    }
  } else if (upload.status == UPLOAD_FILE_END) {
    if (!otaStartFailed && !otaWriteFailed && Update.end(true)) {
      otaProgressPct = 100;
      gameState = ST_OTA_DONE;
      stateTimer = millis();
      restartAtMs = millis() + 550;
      lastWebStatus = "OTA готово! Ребут...";
    } else {
      Update.abort();
      lastWebStatus = "Ошибка завершения OTA";
      gameState = ST_RECOVERY_MENU;
    }
    markDirty();
    renderDisplay();
  }
}

void handleOtaFinish() {
  bool ok = !otaStartFailed && !otaWriteFailed && !Update.hasError();
  server.send(200, "text/plain", ok ? "Успешно! Приставка перезагружается..." : "Ошибка прошивки.");
  if (ok) restartAtMs = millis() + 450;
}

void setupWebServerRoutes() {
  static bool routesConfigured = false;
  if (routesConfigured) return;
  routesConfigured = true;
  server.on("/", HTTP_GET, handleRootWeb);
  server.on("/status", HTTP_GET, handleStatusWeb);
  server.on("/notes", HTTP_GET, []() { server.send(200, "application/json", buildNotesJsonArray()); });
  server.on("/songs", HTTP_GET, []() { server.send(200, "application/json", buildSongsJsonArray()); });
  server.on("/drawings", HTTP_GET, []() { server.send(200, "application/json", buildDrawingsJson()); });
  server.on("/drawings/save", HTTP_POST, handleDrawingSaveWeb);
  server.on("/drawings/data", HTTP_GET, handleDrawingDataWeb);
  server.on("/drawings/view", HTTP_POST, handleDrawingViewWeb);
  server.on("/drawings/delete", HTTP_POST, handleDrawingDeleteWeb);
  server.on("/clicker/tap", HTTP_POST, handleClickerTapWeb);
  server.on("/clicker/reset", HTTP_POST, handleClickerResetWeb);
  server.on("/timer/set", HTTP_POST, handleTimerSetWeb);
  server.on("/timer/stop", HTTP_POST, handleTimerStopWeb);
  server.on("/ping", HTTP_POST, handlePingWeb);
  server.on("/banner", HTTP_POST, handleBannerWeb);
  server.on("/god", HTTP_POST, handleGodWeb);
  server.on("/disable", HTTP_POST, handleDisableWeb);
  server.on("/records/set", HTTP_POST, handleRecordsSetWeb);
  server.on("/mode", HTTP_POST, handleModeWeb);
  server.on("/led", HTTP_POST, []() {
    statusLedOn = !statusLedOn;
    digitalWrite(PIN_STATUS_LED, statusLedOn ? HIGH : LOW);
    lastWebStatus = String("Светодиод GPIO2: ") + (statusLedOn ? "включён" : "выключен");
    markDirty();
    server.send(200, "application/json", buildStatusJson());
  });
  server.on("/metronome", HTTP_POST, []() {
    if (server.hasArg("bpm")) setMetronomeBpm(constrain(server.arg("bpm").toInt(), MIN_BPM, MAX_BPM));
    if (server.hasArg("running") && server.arg("running") == "1") {
      metroRunning = true;
      metroWebOwned = true;
      metroBeat = 3;
      nextMetroMs = millis();
      lastWebStatus = "Метроном запущен: " + String(metroBpm) + " BPM";
    } else {
      stopMetronome(false);
      lastWebStatus = "Метроном остановлен";
    }
    markDirty();
    server.send(200, "application/json", buildStatusJson());
  });
  server.on("/piano", HTTP_POST, handlePianoWeb);
  server.on("/songs/add", HTTP_POST, handleSongsAddWeb);
  server.on("/songs/import", HTTP_POST, handleSongsImportWeb);
  server.on("/songs/play", HTTP_POST, handleSongsPlayWeb);
  server.on("/songs/delete", HTTP_POST, handleSongsDeleteWeb);
  server.on("/notes/add", HTTP_POST, handleNotesAddWeb);
  server.on("/notes/delete", HTTP_POST, handleNotesDeleteWeb);
  server.on("/coins", HTTP_POST, handleCoinsWeb);
  server.on("/spin", HTTP_POST, handleSpinWeb);
  server.on("/update", HTTP_GET, []() { server.send_P(200, "text/html", OTA_PAGE_HTML); });
  server.on("/update", HTTP_POST, handleOtaFinish, handleOtaUpload);
}

void activateWebServerOnDemand() {
#ifdef ENOTKOD_OFFLINE_SIM
  lastWebStatus = "Веб-панель недоступна в офлайн-симуляции";
  markDirty();
  return;
#endif
  if (!wifiConnected()) {
    lastWebStatus = "Сначала подключитесь к Wi-Fi";
    markDirty();
    return;
  }
  ensureWebServerStarted();
}

void ensureWebServerStarted() {
#ifdef ENOTKOD_OFFLINE_SIM
  return;
#else
  if (wifiConnected()) {
    if (!webServerStarted) {
      setupWebServerRoutes();
      server.begin(WEB_PORT);
      webServerStarted = true;
      lastWebStatus = "Веб-панель доступна в локальной сети";
      markDirty();
    }
  } else if (webServerStarted) {
    server.stop();
    webServerStarted = false;
  }
#endif
}

static void stopWebServer() {
#ifndef ENOTKOD_OFFLINE_SIM
  if (webServerStarted) {
    server.stop();
    webServerStarted = false;
  }
  WiFi.disconnect(true, true);
  WiFi.mode(WIFI_OFF);
#endif
  metroRunning = false;
  metroWebOwned = false;
  noTone(BUZZER_PIN);
}

void serviceWebServer(unsigned long now) {
#ifdef ENOTKOD_OFFLINE_SIM
  (void)now;
  return;
#else
  (void)now;
  if (webServerStarted) server.handleClient();
#endif
}

unsigned long getCurrentStopwatchMs() {
  return stopwatchRunning ? (stopwatchElapsed + (millis() - stopwatchStart)) : stopwatchElapsed;
}

unsigned long getCurrentTimerRemainingMs() {
  if (!timerRunning) return timerRemainingMs;
  unsigned long now = millis();
  return ((long)(now - timerTargetMs) >= 0) ? 0 : (timerTargetMs - now);
}

void adjustTimerField(int delta) {
  if (timerFieldCursor == 0) timerHoursSet = (timerHoursSet + delta + 24) % 24;
  else if (timerFieldCursor == 1) timerMinutesSet = (timerMinutesSet + delta + 60) % 60;
  else timerSecondsSet = (timerSecondsSet + delta + 60) % 60;
}

void resetSaveData() {
  godMode = false;
  disabledMode = false;
  coins = 150;
  displayCoins = 150;
  totalSpins = 0;
  maxWin = 0;
  clickerCount = 0;
  clickerPower = 1;
  clickerAuto = 0;
  clickerCombo = 1;
  flappyRecord = 0;
  tetrisRecord = 0;
  snakeRecord = 0;
  bottleRecord = 0;
  pongRecord = 0;
  dinoRecord = 0;
  doodleRecord = 0;
  for (int i = 0; i < ACH_COUNT; i++) achievements[i].unlocked = false;
  saveGameData();
  markDirty();
}

void loadSettings() {
  if (EEPROM.read(ADDR_FLAG) == 0x55) {
    EEPROM.get(ADDR_COINS, coins);
    EEPROM.get(ADDR_SPINS, totalSpins);
    EEPROM.get(ADDR_MAX_WIN, maxWin);
    EEPROM.get(ADDR_FLAPPY_REC, flappyRecord);
    EEPROM.get(ADDR_TETRIS_REC, tetrisRecord);
    EEPROM.get(ADDR_SNAKE_REC, snakeRecord);
    EEPROM.get(ADDR_BOTTLE_REC, bottleRecord);
    uint8_t achMask = EEPROM.read(ADDR_ACHIEVEMENTS);
    for (int i = 0; i < ACH_COUNT; i++) achievements[i].unlocked = (achMask & (1 << i)) != 0;
    EEPROM.get(ADDR_PONG_REC, pongRecord);
    EEPROM.get(ADDR_DINO_REC, dinoRecord);
    EEPROM.get(ADDR_DOODLE_REC, doodleRecord);
    EEPROM.get(ADDR_CLICKER_COUNT, clickerCount);

    for (int i = 0; i < 32; i++) currentSsid[i] = EEPROM.read(ADDR_SSID + i);
    for (int i = 0; i < 32; i++) currentPass[i] = EEPROM.read(ADDR_PASS + i);
    currentSsid[31] = '\0';
    currentPass[31] = '\0';

    if (coins < 0 || (coins > MAX_COINS && coins != GOD_COINS_VAL)) coins = 150;
    if (coins == GOD_COINS_VAL) godMode = true;
    if (clickerCount < 0 || clickerCount > 999999999L) clickerCount = 0;
    clickerPower = 1;
    clickerAuto = 0;
    if (flappyRecord < 0 || flappyRecord > 99999) flappyRecord = 0;
    if (tetrisRecord < 0 || tetrisRecord > 99999) tetrisRecord = 0;
    if (snakeRecord < 0 || snakeRecord > 99999) snakeRecord = 0;
    if (bottleRecord < 0 || bottleRecord > 99999) bottleRecord = 0;
    if (pongRecord < 0 || pongRecord > 99999) pongRecord = 0;
    if (dinoRecord < 0 || dinoRecord > 99999) dinoRecord = 0;
    if (doodleRecord < 0 || doodleRecord > 99999) doodleRecord = 0;
  } else {
    resetSaveData();
  }
  displayCoins = coins;
}

void saveGameData() {
  clickerPower = 1;
  clickerAuto = 0;
  EEPROM.put(ADDR_COINS, coins);
  EEPROM.put(ADDR_SPINS, totalSpins);
  EEPROM.put(ADDR_MAX_WIN, maxWin);
  EEPROM.put(ADDR_FLAPPY_REC, flappyRecord);
  EEPROM.put(ADDR_TETRIS_REC, tetrisRecord);
  EEPROM.put(ADDR_SNAKE_REC, snakeRecord);
  EEPROM.put(ADDR_BOTTLE_REC, bottleRecord);

  uint8_t achMask = 0;
  for (int i = 0; i < ACH_COUNT; i++)
    if (achievements[i].unlocked) achMask |= (1 << i);
  EEPROM.write(ADDR_ACHIEVEMENTS, achMask);
  EEPROM.write(ADDR_FLAG, 0x55);
  EEPROM.put(ADDR_PONG_REC, pongRecord);
  EEPROM.put(ADDR_DINO_REC, dinoRecord);
  EEPROM.put(ADDR_DOODLE_REC, doodleRecord);
  EEPROM.put(ADDR_CLICKER_COUNT, clickerCount);
  EEPROM.put(ADDR_CLICKER_PWR, clickerPower);
  EEPROM.put(ADDR_CLICKER_AUTO, clickerAuto);

  for (int i = 0; i < 32; i++) EEPROM.write(ADDR_SSID + i, currentSsid[i]);
  for (int i = 0; i < 32; i++) EEPROM.write(ADDR_PASS + i, currentPass[i]);
  EEPROM.commit();
}

void unlockAchievement(uint8_t id) {
  if (id >= ACH_COUNT || achievements[id].unlocked) return;
  achievements[id].unlocked = true;
  activeAchPopup = id;
  achPopupTimer = millis();
  if (soundEnabled) tone(BUZZER_PIN, 1450, 90);
  saveGameData();
  markDirty();
}

void setup() {
  setCpuFrequencyMhz(240);
  Serial.begin(115200);
  Serial.println("EnotKOD by Platonchu");
  Serial.println("OK!");
  pinMode(BTN_UP_PIN, INPUT_PULLUP);
  pinMode(BTN_DOWN_PIN, INPUT_PULLUP);
  pinMode(BTN_LEFT_PIN, INPUT_PULLUP);
  pinMode(BTN_RIGHT_PIN, INPUT_PULLUP);
  pinMode(BTN_A_PIN, INPUT_PULLUP);
  pinMode(BTN_B_PIN, INPUT_PULLUP);
  pinMode(BTN_START_PIN, INPUT_PULLUP);
  pinMode(BTN_SELECT_PIN, INPUT_PULLUP);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(PIN_STATUS_LED, OUTPUT);
  digitalWrite(PIN_STATUS_LED, LOW);

  EEPROM.begin(EEPROM_SIZE);
  loadSettings();
  loadEnotAppearance();
  initStorage();
  evaluateCalcExpression(calcExpr);
#ifndef ENOTKOD_OFFLINE_SIM
  btPlayerEnabled = SerialBT.begin(btPlayerName.c_str());
  if (!btPlayerEnabled) Serial.println("Bluetooth SPP: start failed");
  else Serial.println("Bluetooth SPP: ENOTKOD ready");
#endif

  u8g2.begin();
  initEnotSD();
  if (loadConfigFromSD()) {
    enotTft.fillScreen(enotBgColor());
  }
  u8g2.enableUTF8Print();
  u8g2.setBusClock(40000000);

#ifdef ENOTKOD_OFFLINE_SIM
  randomSeed(esp_random() ^ micros());
#else
  randomSeed(esp_random() ^ (micros() + analogRead(34)));
#endif

#ifdef ENOTKOD_OFFLINE_SIM
  bool recoveryBoot = false;
#else
  bool recoveryBoot = (digitalRead(BTN_SELECT_PIN) == LOW);
#endif
  gameState = recoveryBoot ? ST_RECOVERY_MENU : ST_SPLASH;
#ifdef ENOTKOD_OFFLINE_SIM
  enotSetupDone = true;
  enotSetupScreen = false;
#endif
  if (!recoveryBoot && !enotSetupDone) {
    enotSetupScreen = true;
    setupNeedsRedraw = true;
  }
  menuCursor = 0;
  prevObservedState = gameState;
  stateTimer = millis();
  idleTimer = millis();
  lastFrameTime = millis();
  lastAutoClickMs = millis();
  markDirty();
}


#ifndef ENOTKOD_OFFLINE_SIM
static void updateBluetoothPlayer() {
  if (!btPlayerEnabled || !SerialBT.available()) return;
  String cmd = SerialBT.readStringUntil('\n');
  cmd.trim();
  cmd.toUpperCase();
  if (cmd == "PLAY" || cmd == "PAUSE") {
    if (cmd == "PLAY" && !songsList.empty()) {
      if (songPlaying) stopSongPlayback();
      startSongPlayback(pianoSongCursor);
    } else stopSongPlayback();
  } else if (cmd == "NEXT" && !songsList.empty()) {
    pianoSongCursor = (pianoSongCursor + 1) % (int)songsList.size();
    startSongPlayback(pianoSongCursor);
  } else if (cmd == "PREV" && !songsList.empty()) {
    pianoSongCursor = (pianoSongCursor - 1 + (int)songsList.size()) % (int)songsList.size();
    startSongPlayback(pianoSongCursor);
  } else if (cmd == "STATUS" && SerialBT.hasClient()) {
    SerialBT.print(songPlaying ? "PLAYING|" : "PAUSED|");
    SerialBT.println(!songsList.empty() ? songsList[pianoSongCursor].title : "No songs");
  }
  markDirty();
}
#endif

static bool isSafeStoreAppId(const String& id) {
  if (id.length() == 0 || id.length() > 24) return false;
  for (size_t i = 0; i < id.length(); i++) {
    char ch = id[i];
    if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_'))
      return false;
  }
  return true;
}

static bool readJsonStringField(const String& object, const char* key, String& value) {
  String field = String("\"") + key + "\"";
  int pos = object.indexOf(field);
  if (pos < 0) return false;
  pos = object.indexOf(':', pos + field.length());
  if (pos < 0) return false;
  pos++;
  while (pos < (int)object.length() && isspace((unsigned char)object[pos])) pos++;
  if (pos >= (int)object.length() || object[pos++] != '"') return false;
  value = "";
  while (pos < (int)object.length()) {
    char ch = object[pos++];
    if (ch == '"') return true;
    if (ch == '\\') {
      if (pos >= (int)object.length()) return false;
      char escaped = object[pos++];
      if (escaped == '"' || escaped == '\\' || escaped == '/') ch = escaped;
      else if (escaped == 'n') ch = ' ';
      else return false;
    }
    value += ch;
    if (value.length() > 64) return false;
  }
  return false;
}

static String storeAppPath(const String& name, bool onSd) {
  return String(onSd ? "/ENOTkod/Apps/" : "/Apps/") + name;
}

static bool storeFileExists(const String& name) {
  return (enotSdReady && SD.exists(storeAppPath(name, true))) ||
         (fsReady && LittleFS.exists(storeAppPath(name, false)));
}

static bool writeStoreFileOnSd(const String& name, const String& contents) {
  if (!enotSdReady) return false;
  SD.mkdir("/ENOTkod");
  SD.mkdir("/ENOTkod/Apps");
  String path = storeAppPath(name, true);
  String temp = path + ".tmp";
  String backup = path + ".bak";
  if (SD.exists(backup)) {
    if (!SD.exists(path)) {
      if (!SD.rename(backup, path)) return false;
    } else {
      SD.remove(backup);
    }
  }
  if (SD.exists(temp)) SD.remove(temp);
  File file = SD.open(temp, "w");
  if (!file) return false;
  size_t written = file.write((const uint8_t*)contents.c_str(), contents.length());
  file.flush();
  file.close();
  if (written != contents.length()) {
    SD.remove(temp);
    return false;
  }
  bool hadPrevious = SD.exists(path);
  if (hadPrevious && !SD.rename(path, backup)) {
    SD.remove(temp);
    return false;
  }
  if (!SD.rename(temp, path)) {
    if (hadPrevious) SD.rename(backup, path);
    SD.remove(temp);
    return false;
  }
  if (hadPrevious) SD.remove(backup);
  return true;
}

static bool writeStoreFileOnLittleFs(const String& name, const String& contents) {
  if (!fsReady) return false;
  LittleFS.mkdir("/Apps");
  String path = storeAppPath(name, false);
  String temp = path + ".tmp";
  String backup = path + ".bak";
  if (LittleFS.exists(backup)) {
    if (!LittleFS.exists(path)) {
      if (!LittleFS.rename(backup, path)) return false;
    } else {
      LittleFS.remove(backup);
    }
  }
  if (LittleFS.exists(temp)) LittleFS.remove(temp);
  File file = LittleFS.open(temp, "w");
  if (!file) return false;
  size_t written = file.write((const uint8_t*)contents.c_str(), contents.length());
  file.flush();
  file.close();
  if (written != contents.length()) {
    LittleFS.remove(temp);
    return false;
  }
  bool hadPrevious = LittleFS.exists(path);
  if (hadPrevious && !LittleFS.rename(path, backup)) {
    LittleFS.remove(temp);
    return false;
  }
  if (!LittleFS.rename(temp, path)) {
    if (hadPrevious) LittleFS.rename(backup, path);
    LittleFS.remove(temp);
    return false;
  }
  if (hadPrevious) LittleFS.remove(backup);
  return true;
}

static bool writeStoreFile(const String& name, const String& contents) {
  return writeStoreFileOnSd(name, contents) || writeStoreFileOnLittleFs(name, contents);
}

static bool readStoreFile(const String& name, String& contents, size_t maxBytes) {
  File file;
  if (enotSdReady) file = SD.open(storeAppPath(name, true), FILE_READ);
  if (!file && fsReady) file = LittleFS.open(storeAppPath(name, false), FILE_READ);
  if (!file) return false;
  if (file.size() > maxBytes) {
    file.close();
    return false;
  }
  contents = file.readString();
  file.close();
  return contents.length() <= maxBytes;
}

static bool parseAppStoreCatalog(const String& json) {
  int arrayStart = json.indexOf("\"apps\"");
  if (arrayStart < 0) return false;
  arrayStart = json.indexOf('[', arrayStart);
  if (arrayStart < 0) return false;

  std::vector<StoreApp> parsed;
  int pos = arrayStart + 1;
  bool arrayClosed = false;
  while (pos < (int)json.length()) {
    while (pos < (int)json.length() &&
           (isspace((unsigned char)json[pos]) || json[pos] == ',')) pos++;
    if (pos < (int)json.length() && json[pos] == ']') {
      arrayClosed = true;
      break;
    }
    if (pos >= (int)json.length() || json[pos] != '{') return false;
    int objectStart = pos++;
    bool inString = false, escaped = false;
    while (pos < (int)json.length()) {
      char ch = json[pos++];
      if (inString && escaped) escaped = false;
      else if (inString && ch == '\\') escaped = true;
      else if (ch == '"') inString = !inString;
      else if (!inString && ch == '}') break;
    }
    if (pos > (int)json.length() || json[pos - 1] != '}') return false;
    String object = json.substring(objectStart, pos);
    StoreApp app;
    String script;
    if (!readJsonStringField(object, "id", app.id) ||
        !readJsonStringField(object, "title", app.title) ||
        !readJsonStringField(object, "script", script) ||
        !isSafeStoreAppId(app.id) || app.title.length() == 0 ||
        script != app.id + ".enot") return false;
    for (const StoreApp& existing : parsed) if (existing.id == app.id) return false;
    app.scriptUrl = String(APP_SCRIPT_BASE_URL) + script;
    app.installed = storeFileExists(app.id + ".enot");
    parsed.push_back(app);
    if (parsed.size() > 12) return false;
  }
  if (!arrayClosed || parsed.empty()) return false;
  appStoreItems = parsed;
  return true;
}

static void setStarterStoreCatalog() {
  appStoreItems.clear();
  appStoreItems.push_back({ "reaction", "Тест реакции",
    String(APP_SCRIPT_BASE_URL) + "reaction.enot", storeFileExists("reaction.enot") });
  appStoreItems.push_back({ "dice", "Кубик",
    String(APP_SCRIPT_BASE_URL) + "dice.enot", storeFileExists("dice.enot") });
  appStoreItems.push_back({ "counter", "Счётчик",
    String(APP_SCRIPT_BASE_URL) + "counter.enot", storeFileExists("counter.enot") });
}

static void updateInstalledStoreApps() {
  for (StoreApp& app : appStoreItems) {
    if (app.id != "refresh" && app.id != "back")
      app.installed = storeFileExists(app.id + ".enot");
  }
}

static void loadAppStoreCatalog() {
  appStoreOnline = false;
  String cachedCatalog;
  if (readStoreFile("index.json", cachedCatalog, 4096) && parseAppStoreCatalog(cachedCatalog)) {
    appStoreStatus = "Каталог из кэша";
  } else {
    setStarterStoreCatalog();
    appStoreStatus = "A: скачать или запустить";
  }
  updateInstalledStoreApps();
  appStoreItems.push_back({ "refresh", "Обновить каталог", "", false });
  appStoreItems.push_back({ "back", "Назад", "", false });
  menuCursor = constrain(menuCursor, 0, (int)appStoreItems.size() - 1);
}

static bool refreshAppStoreCatalog() {
  if (!wifiConnected()) {
    appStoreStatus = "Нет Wi-Fi; показан сохранённый каталог";
    return false;
  }
  appStoreStatus = "Обновляю каталог...";
  drawAppStore();
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setConnectTimeout(1800);
  http.setTimeout(2200);
  if (!http.begin(client, APP_STORE_URL)) {
    appStoreStatus = "Не удалось подключиться";
    return false;
  }
  int status = http.GET();
  String payload;
  bool valid = status == HTTP_CODE_OK && http.getSize() <= 4096;
  if (valid) {
    payload = http.getString();
    valid = payload.length() <= 4096 && parseAppStoreCatalog(payload);
  }
  http.end();
  client.stop();
  if (!valid) {
    String errorStatus = (status == HTTP_CODE_OK) ? "Каталог повреждён" : "Сервер каталога недоступен";
    loadAppStoreCatalog();
    appStoreStatus = errorStatus;
    return false;
  }
  if (!writeStoreFile("index.json", payload)) {
    appStoreStatus = "Каталог обновлён, кэш недоступен";
  } else {
    appStoreStatus = "Каталог обновлён";
  }
  appStoreOnline = true;
  updateInstalledStoreApps();
  appStoreItems.push_back({ "refresh", "Обновить каталог", "", false });
  appStoreItems.push_back({ "back", "Назад", "", false });
  menuCursor = (int8_t)min((int)menuCursor, (int)appStoreItems.size() - 1);
  return true;
}

struct UserAppTokens {
  char values[6][161];
  uint8_t count;
};

static bool tokenizeUserAppLine(const String& line, UserAppTokens& tokens) {
  tokens.count = 0;
  int pos = 0;
  while (pos < (int)line.length()) {
    while (pos < (int)line.length() && isspace((unsigned char)line[pos])) pos++;
    if (pos >= (int)line.length()) break;
    if (tokens.count >= 6) return false;
    char* out = tokens.values[tokens.count];
    size_t written = 0;
    bool quoted = line[pos] == '"';
    if (quoted) pos++;
    while (pos < (int)line.length()) {
      char ch = line[pos++];
      if (quoted && ch == '"') break;
      if (!quoted && isspace((unsigned char)ch)) break;
      if (ch == '\\' && quoted && pos < (int)line.length()) {
        char next = line[pos++];
        if (next != '"' && next != '\\') return false;
        ch = next;
      }
      if (written >= 160) return false;
      out[written++] = ch;
    }
    if (quoted && (pos == 0 || line[pos - 1] != '"')) return false;
    out[written] = '\0';
    tokens.count++;
  }
  return true;
}

static bool isUserAppButton(const char* name) {
  static const char* const buttons[] = {
    "btnUp", "btnDown", "btnLeft", "btnRight",
    "btnA", "btnB", "btnStart", "btnSelect"
  };
  for (const char* button : buttons) if (strcmp(name, button) == 0) return true;
  return false;
}

static bool findUserAppLabel(const char* label, int& lineIndex) {
  for (const UserAppLabel& item : userAppLabels) {
    if (strcmp(item.name, label) == 0) {
      lineIndex = item.line;
      return true;
    }
  }
  return false;
}

static bool parseUserAppScript(const String& source, String& error) {
  userAppScript.clear();
  userAppLabels.clear();
  if (source.length() == 0 || source.length() > 8192) {
    error = "Размер сценария должен быть 1–8192 байт";
    return false;
  }
  int pos = 0;
  while (pos < (int)source.length()) {
    int end = source.indexOf('\n', pos);
    if (end < 0) end = source.length();
    if (end - pos > 160) {
      error = "Строка длиннее 160 байт";
      return false;
    }
    String line = source.substring(pos, end);
    line.trim();
    if (line.length() && line[0] != '#') {
      if (userAppScript.size() >= 256) {
        error = "Сценарий превышает 256 строк";
        return false;
      }
      userAppScript.push_back(line);
    }
    pos = end + 1;
  }
  if (userAppScript.empty()) {
    error = "Сценарий пустой";
    return false;
  }

  for (size_t i = 0; i < userAppScript.size(); i++) {
    const String& line = userAppScript[i];
    if (line[0] == ':') {
      size_t labelLength = line.length() - 1;
      if (labelLength == 0 || labelLength > 24) {
        error = "Неверная метка перехода";
        return false;
      }
      UserAppLabel label = {};
      memcpy(label.name, line.c_str() + 1, labelLength);
      label.name[labelLength] = '\0';
      for (size_t j = 0; j < labelLength; j++) {
        char ch = label.name[j];
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
              (ch >= '0' && ch <= '9') || ch == '_' || ch == '-')) {
          error = "Неверная метка перехода";
          return false;
        }
      }
      for (const UserAppLabel& existing : userAppLabels) {
        if (strcmp(existing.name, label.name) == 0) {
          error = "Повторяется метка перехода";
          return false;
        }
      }
      label.line = (uint16_t)i;
      userAppLabels.push_back(label);
      continue;
    }
    UserAppTokens tokens;
    if (!tokenizeUserAppLine(line, tokens) || tokens.count == 0) {
      error = "Неверный формат команды";
      return false;
    }
    const char* op = tokens.values[0];
    bool known =
      strcmp(op, "clearScreen") == 0 || strcmp(op, "drawRect") == 0 ||
      strcmp(op, "drawText") == 0 || strcmp(op, "tone") == 0 ||
      strcmp(op, "delay") == 0 || strcmp(op, "randomDelay") == 0 ||
      strcmp(op, "timerStart") == 0 || strcmp(op, "counterReset") == 0 ||
      strcmp(op, "counterAdd") == 0 || strcmp(op, "random") == 0 ||
      strcmp(op, "goto") == 0 || strcmp(op, "if") == 0 ||
      strcmp(op, "exit") == 0;
    if (!known) {
      error = "Неизвестная команда: " + String(op);
      return false;
    }
    uint8_t expected =
      (strcmp(op, "clearScreen") == 0 || strcmp(op, "delay") == 0 ||
       strcmp(op, "timerStart") == 0 || strcmp(op, "counterReset") == 0 ||
       strcmp(op, "exit") == 0 || strcmp(op, "goto") == 0) ? 2 : 0;
    if (strcmp(op, "drawText") == 0) expected = 5;
    else if (strcmp(op, "drawRect") == 0) expected = 6;
    else if (strcmp(op, "tone") == 0 || strcmp(op, "random") == 0 ||
             strcmp(op, "randomDelay") == 0 || strcmp(op, "if") == 0) expected = 3;
    else if (strcmp(op, "counterAdd") == 0) expected = 2;
    if (strcmp(op, "timerStart") == 0 || strcmp(op, "counterReset") == 0 ||
        strcmp(op, "exit") == 0) expected = 1;
    if (tokens.count != expected) {
      error = "Неверное число аргументов у команды " + String(op);
      return false;
    }
    if (strcmp(op, "if") == 0 && !isUserAppButton(tokens.values[1])) {
      error = "Неверная кнопка в команде if";
      return false;
    }
  }

  for (const String& line : userAppScript) {
    if (line[0] == ':') continue;
    UserAppTokens tokens;
    tokenizeUserAppLine(line, tokens);
    if (strcmp(tokens.values[0], "goto") == 0 ||
        strcmp(tokens.values[0], "if") == 0) {
      const char* label = tokens.values[strcmp(tokens.values[0], "if") == 0 ? 2 : 1];
      int target = -1;
      if (!findUserAppLabel(label, target)) {
        error = "Не найдена метка: " + String(label);
        return false;
      }
    }
  }
  error = "";
  return true;
}

static bool readUserAppNumber(const char* text, long minValue, long maxValue, long& value) {
  char* end = nullptr;
  long parsed = strtol(text, &end, 0);
  if (!end || end == text || *end != '\0' || parsed < minValue || parsed > maxValue) return false;
  value = parsed;
  return true;
}

static uint16_t userAppColor(const char* text) {
  long value = 0;
  if (!readUserAppNumber(text, 0, 0xFFFFFF, value)) return enotTextColor();
  if (value <= 0xFFFF) return (uint16_t)value;
  uint8_t r = (uint8_t)((value >> 16) & 0xFF);
  uint8_t g = (uint8_t)((value >> 8) & 0xFF);
  uint8_t b = (uint8_t)(value & 0xFF);
  return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static uint16_t userAppButtonMask() {
  uint16_t mask = 0;
  if (upPressed) mask |= 1U << 0;
  if (downPressed) mask |= 1U << 1;
  if (leftPressed) mask |= 1U << 2;
  if (rightPressed) mask |= 1U << 3;
  if (buttonAPressed) mask |= 1U << 4;
  if (buttonBPressed) mask |= 1U << 5;
  if (buttonStartPressed) mask |= 1U << 6;
  if (buttonSelectOnlyPressed) mask |= 1U << 7;
  return mask;
}

static uint16_t userAppButtonBit(const char* name) {
  static const char* const names[] = {
    "btnUp", "btnDown", "btnLeft", "btnRight",
    "btnA", "btnB", "btnStart", "btnSelect"
  };
  for (uint8_t i = 0; i < 8; i++) if (strcmp(name, names[i]) == 0) return 1U << i;
  return 0;
}

static bool loadUserAppScript(const String& id, String& error) {
  String source;
  if (!readStoreFile(id + ".enot", source, 8192)) {
    error = "Файл приложения не найден";
    return false;
  }
  return parseUserAppScript(source, error);
}

static bool installStoreApp(StoreApp& app) {
  if (!wifiConnected()) {
    appStoreStatus = "Для скачивания нужен Wi-Fi";
    return false;
  }
  appStoreStatus = "Скачиваю " + app.title + "...";
  drawAppStore();
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setConnectTimeout(2200);
  http.setTimeout(3000);
  if (!http.begin(client, app.scriptUrl)) {
    appStoreStatus = "Не удалось подключиться";
    return false;
  }
  int status = http.GET();
  String source;
  bool downloaded = status == HTTP_CODE_OK && http.getSize() <= 8192;
  if (downloaded) {
    source = http.getString();
    downloaded = source.length() <= 8192;
  }
  http.end();
  client.stop();
  if (!downloaded) {
    appStoreStatus = status == HTTP_CODE_OK ? "Файл слишком большой" : "Не удалось скачать";
    return false;
  }
  String error;
  if (!parseUserAppScript(source, error)) {
    appStoreStatus = "Сценарий отклонён: " + error;
    return false;
  }
  if (!writeStoreFile(app.id + ".enot", source)) {
    appStoreStatus = "Нет места: нужна SD или LittleFS";
    return false;
  }
  app.installed = true;
  appStoreStatus = "Установлено; запускаю...";
  return true;
}

static void drawUserAppHeader() {
  enotTft.fillScreen(enotBgColor());
  CyrillicGFX::printUTF8(10, 10, userAppTitle.c_str(), enotTextColor(), 1);
  enotTft.drawFastHLine(0, 34, 240, enotAccentColor());
  CyrillicGFX::printUTF8(8, 303, "SELECT удерживать: выход", enotMutedColor(), 1);
}

static void startUserApp(const StoreApp& app) {
  String error;
  if (!loadUserAppScript(app.id, error)) {
    appStoreStatus = error;
    lastWebStatus = "Ошибка приложения: " + error;
    markDirty();
    return;
  }
  stopSongPlayback();
  stopMetronome(false);
  noTone(BUZZER_PIN);
  userAppId = app.id;
  userAppTitle = app.title;
  userAppError = "";
  userAppPc = 0;
  userAppCounter = 0;
  userAppRandomValue = 0;
  userAppTimerStarted = false;
  userAppTimerStartMs = 0;
  userAppWakeMs = 0;
  userAppLastRunMs = 0;
  userAppSelectHeldMs = 0;
  userAppPendingButtons = 0;
  userAppRunning = true;
  userAppFaulted = false;
  userAppIgnoreButtonsOnce = true;
  gameState = ST_SCRIPT_APP;
  drawUserAppHeader();
  markDirty();
}

static void leaveUserApp() {
  userAppRunning = false;
  userAppFaulted = false;
  userAppPendingButtons = 0;
  consumeDebouncedButtonPresses();
#ifdef ENOTKOD_OFFLINE_SIM
  simKeysUntil = millis();
#endif
  noTone(BUZZER_PIN);
  gameState = ST_APP_STORE;
  appStoreStatus = "Приложение закрыто";
  markDirty();
}

static void appendScriptText(char* output, size_t capacity, size_t& used, const char* value) {
  while (*value && used + 1 < capacity) output[used++] = *value++;
}

static void renderUserAppText(const char* source, char* output, size_t capacity,
                              unsigned long now) {
  size_t used = 0;
  while (*source && used + 1 < capacity) {
    unsigned long number = 0;
    if (strncmp(source, "{millis}", 8) == 0) {
      number = now;
      source += 8;
    } else if (strncmp(source, "{timer}", 7) == 0) {
      number = userAppTimerStarted ? now - userAppTimerStartMs : 0;
      source += 7;
    } else if (strncmp(source, "{counter}", 9) == 0) {
      char value[16];
      snprintf(value, sizeof(value), "%d", userAppCounter);
      appendScriptText(output, capacity, used, value);
      source += 9;
      continue;
    } else if (strncmp(source, "{random}", 8) == 0) {
      char value[16];
      snprintf(value, sizeof(value), "%d", userAppRandomValue);
      appendScriptText(output, capacity, used, value);
      source += 8;
      continue;
    } else {
      output[used++] = *source++;
      continue;
    }
    char value[16];
    snprintf(value, sizeof(value), "%lu", number);
    appendScriptText(output, capacity, used, value);
  }
  output[used] = '\0';
}

static void failUserApp(const String& error) {
  userAppFaulted = true;
  userAppRunning = false;
  userAppError = error;
  noTone(BUZZER_PIN);
  enotTft.fillRect(0, 38, 240, 260, enotBgColor());
  CyrillicGFX::printUTF8(10, 72, "ОШИБКА СЦЕНАРИЯ", enotAccentColor(), 1);
  CyrillicGFX::printUTF8(10, 100, error.c_str(), enotTextColor(), 1);
  CyrillicGFX::printUTF8(10, 142, "Удерживай SELECT", enotMutedColor(), 1);
}

static void consumeUserAppInput(unsigned long now) {
  lastBtnActionMs = now;
#ifdef ENOTKOD_OFFLINE_SIM
  simKeysUntil = now;
#endif
  consumeDebouncedButtonPresses();
}

static void updateUserApp(unsigned long now) {
  if (gameState != ST_SCRIPT_APP) return;
  if (userAppIgnoreButtonsOnce) {
    userAppIgnoreButtonsOnce = false;
    userAppPendingButtons = 0;
    if (userAppButtonMask()) consumeUserAppInput(now);
    return;
  }
  userAppPendingButtons |= userAppButtonMask();
#ifndef ENOTKOD_OFFLINE_SIM
  if (debouncedButtonDown(BTN_SELECT_PIN)) {
    if (userAppSelectHeldMs == 0) userAppSelectHeldMs = now;
    else if ((unsigned long)(now - userAppSelectHeldMs) >= 800) {
      leaveUserApp();
      return;
    }
  } else userAppSelectHeldMs = 0;
#endif
  if (userAppFaulted) {
    if (buttonBPressed || buttonSelectOnlyPressed) leaveUserApp();
    if (userAppButtonMask()) consumeUserAppInput(now);
    return;
  }
  if (!userAppRunning || (long)(now - userAppLastRunMs) < 20) return;
  userAppLastRunMs = now;
  if ((long)(now - userAppWakeMs) < 0) {
    if (userAppButtonMask()) consumeUserAppInput(now);
    return;
  }

  uint16_t activeButtons = userAppPendingButtons;
  userAppPendingButtons = 0;
  for (uint8_t budget = 0; budget < 24 && userAppRunning; budget++) {
    if (userAppPc >= (int)userAppScript.size()) {
      leaveUserApp();
      return;
    }
    const String& line = userAppScript[userAppPc];
    if (line[0] == ':') {
      userAppPc++;
      continue;
    }
    UserAppTokens tokens;
    if (!tokenizeUserAppLine(line, tokens) || tokens.count == 0) {
      failUserApp("Неверная строка команды");
      return;
    }
    const char* op = tokens.values[0];
    long a = 0, b = 0, c = 0, d = 0;
    if (strcmp(op, "clearScreen") == 0) {
      enotTft.fillScreen(userAppColor(tokens.values[1]));
      userAppPc++;
    } else if (strcmp(op, "drawRect") == 0) {
      if (!readUserAppNumber(tokens.values[1], 0, 239, a) ||
          !readUserAppNumber(tokens.values[2], 36, 319, b) ||
          !readUserAppNumber(tokens.values[3], 1, 240, c) ||
          !readUserAppNumber(tokens.values[4], 1, 284, d)) {
        failUserApp("Неверные координаты drawRect");
        return;
      }
      enotTft.drawRect((int)a, (int)b, min((int)c, 240 - (int)a),
                       min((int)d, 320 - (int)b), userAppColor(tokens.values[5]));
      userAppPc++;
    } else if (strcmp(op, "drawText") == 0) {
      if (!readUserAppNumber(tokens.values[1], 0, 239, a) ||
          !readUserAppNumber(tokens.values[2], 36, 300, b)) {
        failUserApp("Неверные координаты drawText");
        return;
      }
      char text[192];
      renderUserAppText(tokens.values[4], text, sizeof(text), now);
      CyrillicGFX::printUTF8((int)a, (int)b, text, userAppColor(tokens.values[3]), 1);
      userAppPc++;
    } else if (strcmp(op, "tone") == 0) {
      if (!readUserAppNumber(tokens.values[1], 0, 4000, a) ||
          !readUserAppNumber(tokens.values[2], 1, 2000, b)) {
        failUserApp("Неверные аргументы tone");
        return;
      }
      noTone(BUZZER_PIN);
      if (soundEnabled && a > 0) tone(BUZZER_PIN, (unsigned int)a, (unsigned int)b);
      userAppPc++;
    } else if (strcmp(op, "delay") == 0 || strcmp(op, "randomDelay") == 0) {
      if (!readUserAppNumber(tokens.values[1], 0, 10000, a) ||
          (strcmp(op, "randomDelay") == 0 &&
           !readUserAppNumber(tokens.values[2], a, 10000, b))) {
        failUserApp("Неверное значение delay");
        return;
      }
      if (strcmp(op, "randomDelay") == 0) a = random((long)a, (long)b + 1);
      userAppPc++;
      userAppWakeMs = now + (unsigned long)max(16L, a);
      break;
    } else if (strcmp(op, "timerStart") == 0) {
      userAppTimerStartMs = now;
      userAppTimerStarted = true;
      userAppPc++;
    } else if (strcmp(op, "counterReset") == 0) {
      userAppCounter = 0;
      userAppPc++;
    } else if (strcmp(op, "counterAdd") == 0) {
      if (!readUserAppNumber(tokens.values[1], -100000, 100000, a)) {
        failUserApp("Неверное значение counterAdd");
        return;
      }
      userAppCounter = constrain(userAppCounter + (int)a, -100000, 100000);
      userAppPc++;
    } else if (strcmp(op, "random") == 0) {
      if (!readUserAppNumber(tokens.values[1], -100000, 100000, a) ||
          !readUserAppNumber(tokens.values[2], a, 100000, b)) {
        failUserApp("Неверные границы random");
        return;
      }
      userAppRandomValue = (int)random((long)a, (long)b + 1);
      userAppPc++;
    } else if (strcmp(op, "goto") == 0) {
      int target = -1;
      if (!findUserAppLabel(tokens.values[1], target)) {
        failUserApp("Метка goto не найдена");
        return;
      }
      userAppPc = target;
    } else if (strcmp(op, "if") == 0) {
      if (activeButtons & userAppButtonBit(tokens.values[1])) {
        int target = -1;
        if (!findUserAppLabel(tokens.values[2], target)) {
          failUserApp("Метка if не найдена");
          return;
        }
        userAppPc = target;
      } else userAppPc++;
    } else if (strcmp(op, "exit") == 0) {
      leaveUserApp();
      return;
    } else {
      failUserApp("Команда не поддерживается");
      return;
    }
  }
  if (userAppButtonMask()) consumeUserAppInput(now);
}

static void launchAppStoreItem(int appId) {
  if (appId < 0 || appId >= (int)appStoreItems.size()) return;
  if (appStoreItems[appId].id == "back") {
    gameState = ST_TOOLS_MENU;
    menuCursor = 1;
    markDirty();
    return;
  }
  if (appStoreItems[appId].id == "refresh") {
    refreshAppStoreCatalog();
    markDirty();
    return;
  }
  if (!appStoreItems[appId].installed && !installStoreApp(appStoreItems[appId])) {
    markDirty();
    return;
  }
  StoreApp selected = appStoreItems[appId];
  startUserApp(selected);
}

void loop() {
#ifndef ENOTKOD_OFFLINE_SIM
  pollDebouncedButtons();
#endif
  if (enotSetupScreen) {
    handleSetupInput();
    if (enotSetupScreen && setupNeedsRedraw) {
      drawSetupScreen();
    }
    delay(8);
    return;
  }
  unsigned long now = millis();

  if (restartAtMs > 0 && (long)(now - restartAtMs) >= 0) ESP.restart();

  updateToneSeq(now);
  updateSongPlayback(now);
  updateMetronome(now);
  updateClicker(now);
  updateClockCache(now);
#ifndef ENOTKOD_OFFLINE_SIM
  updateBluetoothPlayer();
#endif
#ifndef ENOTKOD_OFFLINE_SIM
  mainMenuTouchTick();
#endif
  const unsigned long previousButtonActionMs = lastBtnActionMs;
  handleButtons();
  if (lastBtnActionMs != previousButtonActionMs) consumeDebouncedButtonPresses();
  updateUserApp(millis());
  if (gameState == ST_MAIN_MENU) mainMenuAnimTick();

  now = millis();
#ifndef ENOTKOD_OFFLINE_SIM
  if (gameState == ST_WIFI_SCAN) pollWifiScanAsync(now);
  if (webServerStarted) serviceWebServer(now);
#endif
  if (now - lastHeapCheckMs >= 1000) {
    lastHeapCheckMs = now;
    checkHeapSafe();
  }

  if (disabledMode) {
    if (gameState != prevObservedState) {
      prevObservedState = gameState;
      markDirty();
    }
    if (needsRedraw && (unsigned long)(now - lastFrameTime) >= 40) {
      lastFrameTime = now;
      needsRedraw = false;
      renderDisplay();
    }
    yield();
    return;
  }

  if (godMode && coins != GOD_COINS_VAL) {
    coins = GOD_COINS_VAL;
    displayCoins = GOD_COINS_VAL;
    needsRedraw = true;
  }
#ifdef ENOTKOD_OFFLINE_SIM
  ipAddressStr = "ОФЛАЙН-СИМ";
#else
#endif
  if (coins >= 1000) unlockAchievement(3);

  if (timerRunning) {
    if ((long)(now - timerTargetMs) >= 0) {
      timerRunning = false;
      timerRemainingMs = 0;
      gameState = ST_TIMER_DONE;
      stateTimer = now;
      timerAlarmStep = 1;
      timerAlarmTime = now;
      wakeScreen();
      if (soundEnabled) tone(BUZZER_PIN, 1000, 180);
      markDirty();
    } else {
      timerRemainingMs = timerTargetMs - now;
      if (gameState == ST_TIMER_RUNNING) needsRedraw = true;
    }
  }

  if (gameState == ST_TIMER_DONE && soundEnabled && timerAlarmStep > 0 && timerAlarmStep < 3) {
    if ((unsigned long)(now - timerAlarmTime) >= 240) {
      timerAlarmTime = now;
      timerAlarmStep++;
      tone(BUZZER_PIN, (timerAlarmStep == 2) ? 1250 : 1500, 200);
      if (timerAlarmStep >= 3) timerAlarmStep = 0;
    }
  }

  if (gameState == ST_SPLASH && ((unsigned long)(now - stateTimer) > 2500)) {
    gameState = ST_MAIN_MENU;
    menuCursor = 0;
    markDirty();
  }

  if (gameState == ST_WEB_MESSAGE && (long)(now - webBannerUntilMs) >= 0) {
    gameState = ST_MAIN_MENU;
    menuCursor = 0;
    markDirty();
  }

  unsigned long sleepMs = getSleepTimeoutMs();
  if (sleepMs > 0 && !screenSleeping && !isBusyRealtimeGame(gameState) &&
      gameState != ST_SPLASH && gameState != ST_OTA_UPDATING && gameState != ST_OTA_DONE) {
    if ((unsigned long)(now - idleTimer) > sleepMs) {
      startArchScreensaver();
    }
  }

  if (screenSleeping) updateArchScreensaver();
  if (gameState == ST_SPINNING) handleSpinning();
  if (gameState == ST_SNAKE_GAME) updateSnake();
  if (gameState == ST_TETRIS_GAME) updateTetris();
  if (gameState == ST_FLAPPY_GAME) updateFlappy();
  if (gameState == ST_PONG_GAME) updatePong();
  if (gameState == ST_DINO_GAME) updateDino();
  if (gameState == ST_DOODLE_GAME) updateDoodle();
  if (gameState == ST_EMU_GB_RUN) stepEmulatorTick(true);

  if (gameState == ST_WIN_ANIM && ((unsigned long)(now - stateTimer) > 1300)) {
    gameState = ST_SLOT_GAME;
    markDirty();
  }
  if (gameState == ST_LOSE_ANIM && ((unsigned long)(now - stateTimer) > 850)) {
    gameState = ST_SLOT_GAME;
    markDirty();
  }
  if (gameState == ST_NO_MONEY && ((unsigned long)(now - stateTimer) > 1200)) {
    gameState = ST_SLOT_GAME;
    markDirty();
  }
  if (gameState == ST_BOTTLE_GAME && bottleState == 2 && ((unsigned long)(now - bottleAnimTime) > 1500)) {
    bottleState = 0;
    bottleLanded = true;
    markDirty();
  }

  if (gameState == ST_TEST_MELODY) {
    if (!testMelodyStarted) {
      testMelodyStarted = true;
      if (soundEnabled) playJingleBells();
      else {
        activeSeq = nullptr;
        activeSeqLen = 0;
        activeSeqIdx = 0;
        gameState = ST_TEST_MODE;
        testExitLockUntil = millis() + 250;
        markDirty();
      }
    } else if (!activeSeq && !songPlaying) {
      testMelodyStarted = false;
      gameState = ST_TEST_MODE;
      testExitLockUntil = millis() + 250;
      markDirty();
    }
  }

  if (gameState == ST_WIFI_CONNECTING) {
#ifdef ENOTKOD_OFFLINE_SIM
    if ((unsigned long)(now - stateTimer) > 10000) {
      ipAddressStr = "ОФФЛАЙН-СИМ";
      gameState = ST_WIFI_ERROR;
      stateTimer = now;
      markDirty();
    } else needsRedraw = true;
#else
    if (wifiConnected()) {
      IPAddress ip = WiFi.localIP();
      if (ip != IPAddress(0, 0, 0, 0)) {
        ipAddressStr = ip.toString();
        strncpy(currentSsid, targetSsid, sizeof(currentSsid) - 1);
        currentSsid[31] = '\0';
        strncpy(currentPass, inputPassword, sizeof(currentPass) - 1);
        currentPass[31] = '\0';
        saveGameData();
        syncNtpTime(true);
        fetchWeatherIfNeeded(true);
        ensureWebServerStarted();
        gameState = ST_WIFI_CONNECTED_INFO;
        ignoreNextIpDismiss = true;
        beep(1400, 120);
        markDirty();
      }
    } else if ((unsigned long)(now - stateTimer) > 10000) {
      if (wifiConnectAttempts < 2) {
        wifiConnectAttempts++;
        stateTimer = now;
        disconnectWifi();
        startWifiConnection(targetSsid, inputPassword);
        markDirty();
      } else {
        disconnectWifi();
        ipAddressStr = "ОФФЛАЙН";
        gameState = ST_WIFI_ERROR;
        stateTimer = now;
        beep(350, 180);
        markDirty();
      }
    } else needsRedraw = true;
#endif
  }

  if (gameState == ST_WIFI_ERROR && ((unsigned long)(now - stateTimer) > 1800)) {
    gameState = ST_WIFI_KEYBOARD;
    markDirty();
  }

  if (!godMode && displayCoins != coins) {
    if (displayCoins < coins) displayCoins += max(1L, (coins - displayCoins) / 4);
    else displayCoins -= max(1L, (displayCoins - coins) / 4);
    needsRedraw = true;
  }
  if (activeAchPopup != -1 && ((unsigned long)(now - achPopupTimer) > 2200)) {
    activeAchPopup = -1;
    needsRedraw = true;
  }

  if (gameState != prevObservedState) {
    prevObservedState = gameState;
    markDirty();
  }
#ifdef ENOTKOD_OFFLINE_SIM
  static bool simStateReported = false;
  static GameState simLastState = ST_SPLASH;
  static int simLastCursor = -1;
  if (!simStateReported || gameState != simLastState || menuCursor != simLastCursor) {
    Serial.print("SIM_STATE:");
    Serial.print(stateToName(gameState));
    Serial.print("|cursor=");
    Serial.println(menuCursor);
    Serial.print("SIM_MENU:");
    const char* const* items = nullptr;
    size_t count = 0;
    if (gameState == ST_MAIN_MENU) {
      items = MAIN_MENU_ITEMS;
      count = MAIN_MENU_ITEM_COUNT;
    } else if (gameState == ST_GAME_SELECT) {
      items = GAME_MENU_ITEMS;
      count = GAME_MENU_ITEM_COUNT;
    }
    for (size_t i = 0; i < count; i++) {
      if (i) Serial.print("|");
      Serial.print(items[i]);
    }
    Serial.println();
    simStateReported = true;
    simLastState = gameState;
    simLastCursor = menuCursor;
  }
#endif
  if (gameState == ST_SPLASH &&
      (unsigned long)(now - lastSplashFrameMs) >= 40UL) {
    needsRedraw = true;
  }
  unsigned long frameInterval = (gameState == ST_SPLASH) ? 40 : 66;
  if (needsRedraw && ((unsigned long)(now - lastFrameTime) >= frameInterval)) {
    lastFrameTime = now;
    needsRedraw = false;
    renderDisplay();
  }
  yield();
}

void beep(int freq, int duration) {
  if (!soundEnabled || songPlaying || metroRunning) return;
  noTone(BUZZER_PIN);
  tone(BUZZER_PIN, freq, duration);
}

void startToneSeq(const ToneStep* seq, uint8_t len, bool returnToTest) {
  stopSongPlayback();
  metroRunning = false;
  metroWebOwned = false;
  noTone(BUZZER_PIN);
  if (!soundEnabled || !seq || len == 0) {
    activeSeq = nullptr;
    activeSeqLen = 0;
    activeSeqIdx = 0;
    if (returnToTest) {
      gameState = ST_TEST_MODE;
      testExitLockUntil = millis() + 250;
      markDirty();
    }
    return;
  }
  activeSeq = seq;
  activeSeqLen = len;
  activeSeqIdx = 0;
  returnToTestModeAfterSeq = returnToTest;
  tone(BUZZER_PIN, seq[0].freq, seq[0].dur);
  nextToneAtMs = millis() + (unsigned long)seq[0].dur + (unsigned long)seq[0].gap;
}

void updateToneSeq(unsigned long now) {
  if (!activeSeq || songPlaying) return;
  if ((long)(now - nextToneAtMs) < 0) return;
  noTone(BUZZER_PIN);
  activeSeqIdx++;
  if (activeSeqIdx >= activeSeqLen) {
    bool retTest = returnToTestModeAfterSeq;
    activeSeq = nullptr;
    activeSeqLen = 0;
    activeSeqIdx = 0;
    returnToTestModeAfterSeq = false;
    if (retTest) {
      testMelodyStarted = false;
      gameState = ST_TEST_MODE;
      testExitLockUntil = now + 250;
      markDirty();
    }
    return;
  }
  tone(BUZZER_PIN, activeSeq[activeSeqIdx].freq, activeSeq[activeSeqIdx].dur);
  nextToneAtMs = now + (unsigned long)activeSeq[activeSeqIdx].dur + (unsigned long)activeSeq[activeSeqIdx].gap;
}

void playWinSound() { startToneSeq(WIN_SEQ, sizeof(WIN_SEQ) / sizeof(WIN_SEQ[0]), false); }
void playLoseSound() { startToneSeq(LOSE_SEQ, sizeof(LOSE_SEQ) / sizeof(LOSE_SEQ[0]), false); }
void playJackpotSound() { startToneSeq(JACKPOT_SEQ, sizeof(JACKPOT_SEQ) / sizeof(JACKPOT_SEQ[0]), false); }
void playJingleBells() { startToneSeq(JINGLE_SEQ, sizeof(JINGLE_SEQ) / sizeof(JINGLE_SEQ[0]), true); }

void startSpin() {
  if (!godMode && coins < FIXED_SPIN_COST) {
    autoSpin = false;
    gameState = ST_NO_MONEY;
    stateTimer = millis();
    markDirty();
    return;
  }
  if (!godMode) {
    coins -= FIXED_SPIN_COST;
    totalSpins++;
  } else {
    coins = GOD_COINS_VAL;
    displayCoins = GOD_COINS_VAL;
    totalSpins++;
  }
  unlockAchievement(0);
  if (totalSpins >= 50) unlockAchievement(1);

  targetSlot1 = random(0, ICON_COUNT);
  targetSlot2 = random(0, ICON_COUNT);
  targetSlot3 = random(0, ICON_COUNT);
  reel1Stopped = false;
  reel2Stopped = false;
  reel3Stopped = false;
  bounce1 = 0;
  bounce2 = 0;
  bounce3 = 0;
  spinResolved = false;
  gameState = ST_SPINNING;
  spinStartTime = millis();
  spinLastTickMs = spinStartTime;
  saveGameData();
  markDirty();
}

void handleSpinning() {
  unsigned long now = millis();
  unsigned long elapsed = now - spinStartTime;
  if ((unsigned long)(now - spinLastTickMs) >= 42) {
    spinLastTickMs = now;
    if (!reel1Stopped) {
      prevSlot1 = slot1;
      slot1 = (slot1 + 1) % ICON_COUNT;
      reelOffset1 = 10;
      beep(620 + slot1 * 35, 10);
    }
    if (!reel2Stopped && elapsed > 120) {
      prevSlot2 = slot2;
      slot2 = (slot2 + 1) % ICON_COUNT;
      reelOffset2 = 10;
      beep(660 + slot2 * 35, 10);
    }
    if (!reel3Stopped && elapsed > 240) {
      prevSlot3 = slot3;
      slot3 = (slot3 + 1) % ICON_COUNT;
      reelOffset3 = 10;
      beep(700 + slot3 * 35, 10);
    }
    needsRedraw = true;
  }
  if (!reel1Stopped && elapsed >= 650) {
    reel1Stopped = true;
    slot1 = targetSlot1;
    reelOffset1 = 0;
    bounce1 = 4;
    beep(920, 45);
    needsRedraw = true;
  }
  if (!reel2Stopped && elapsed >= 950) {
    reel2Stopped = true;
    slot2 = targetSlot2;
    reelOffset2 = 0;
    bounce2 = 4;
    beep(1020, 45);
    needsRedraw = true;
  }
  if (!reel3Stopped && elapsed >= 1250) {
    reel3Stopped = true;
    slot3 = targetSlot3;
    reelOffset3 = 0;
    bounce3 = 4;
    beep(1120, 55);
    needsRedraw = true;
  }
  if (reel1Stopped && reel2Stopped && reel3Stopped && !spinResolved) {
    spinResolved = true;
    checkWin();
  }
}

void checkWin() {
  currentWin = 0;
  bool isJackpot = false;
  if (slot1 == slot2 && slot2 == slot3) {
    if (slot1 == 1) {
      currentWin = 250;
      isJackpot = true;
    } else if (slot1 == 5) currentWin = 120;
    else if (slot1 == 4) currentWin = 80;
    else currentWin = 50;
  } else if (slot1 == slot2 || slot2 == slot3 || slot1 == slot3) {
    currentWin = 15;
  }

  if (currentWin > 0) {
    if (!godMode) {
      coins += currentWin;
      if (coins > MAX_COINS) coins = MAX_COINS;
    } else {
      coins = GOD_COINS_VAL;
      displayCoins = GOD_COINS_VAL;
    }
    if (currentWin > maxWin) maxWin = currentWin;
    if (isJackpot) {
      unlockAchievement(2);
      playJackpotSound();
    } else playWinSound();
    gameState = ST_WIN_ANIM;
  } else {
    playLoseSound();
    gameState = ST_LOSE_ANIM;
  }
  stateTimer = millis();
  saveGameData();
  markDirty();
}

void startSnake() {
  snakeLen = 3;
  snake[0] = { 8, 4 };
  snake[1] = { 7, 4 };
  snake[2] = { 6, 4 };
  dx = 1;
  dy = 0;
  snakeScore = 0;
  spawnFood();
  gameState = ST_SNAKE_GAME;
  snakeTimer = millis();
  markDirty();
}

void spawnFood() {
  bool onSnake;
  do {
    onSnake = false;
    food.x = random(1, 15);
    food.y = random(2, 7);
    for (int i = 0; i < snakeLen; i++)
      if (snake[i].x == food.x && snake[i].y == food.y) onSnake = true;
  } while (onSnake);
}

void updateSnake() {
  unsigned long now = millis();
  unsigned long stepInterval = (unsigned long)max(95, 220 - snakeScore * 3);
  if ((unsigned long)(now - snakeTimer) < stepInterval) return;
  snakeTimer = now;
  Point nextHead = { (int8_t)(snake[0].x + dx), (int8_t)(snake[0].y + dy) };
  if (nextHead.x < 0 || nextHead.x > 15 || nextHead.y < 1 || nextHead.y > 7) {
    if (godMode) {
      if (nextHead.x < 0) nextHead.x = 15;
      else if (nextHead.x > 15) nextHead.x = 0;
      if (nextHead.y < 1) nextHead.y = 7;
      else if (nextHead.y > 7) nextHead.y = 1;
    } else {
      gameState = ST_SNAKE_OVER;
      beep(260, 220);
      saveGameData();
      markDirty();
      return;
    }
  }
  if (!godMode) {
    for (int i = 0; i < snakeLen; i++) {
      if (snake[i].x == nextHead.x && snake[i].y == nextHead.y) {
        gameState = ST_SNAKE_OVER;
        beep(260, 220);
        saveGameData();
        markDirty();
        return;
      }
    }
  }
  bool ate = (nextHead.x == food.x && nextHead.y == food.y);
  if (ate) {
    if (snakeLen < 30) snakeLen++;
    snakeScore += 10;
    if (snakeScore > snakeRecord) snakeRecord = snakeScore;
    if (snakeScore >= 50) unlockAchievement(4);
    beep(1250, 45);
    spawnFood();
  }
  for (int i = snakeLen - 1; i > 0; i--) snake[i] = snake[i - 1];
  snake[0] = nextHead;
  needsRedraw = true;
}

void getRotatedShape(int shape, int rot, byte outMat[4][4]) {
  if (shape < 0 || shape >= 7) shape = 0;
  for (int r = 0; r < 4; r++)
    for (int c = 0; c < 4; c++) outMat[r][c] = TETRIS_SHAPES[shape][r][c];
  rot = ((rot % 4) + 4) % 4;
  for (int turn = 0; turn < rot; turn++) {
    byte rotated[4][4];
    for (int r = 0; r < 4; r++)
      for (int c = 0; c < 4; c++) rotated[c][3 - r] = outMat[r][c];
    for (int r = 0; r < 4; r++)
      for (int c = 0; c < 4; c++) outMat[r][c] = rotated[r][c];
  }
}

bool checkTetrisCollision(int px, int py, int rot) {
  byte mat[4][4];
  getRotatedShape(tetrisCurrShape, rot, mat);
  for (int r = 0; r < 4; r++) {
    for (int c = 0; c < 4; c++) {
      if (mat[r][c]) {
        int bx = px + c, by = py + r;
        if (bx < 0 || bx >= TETRIS_W || by >= TETRIS_H) return true;
        if (by >= 0 && tetrisBoard[by][bx]) return true;
      }
    }
  }
  return false;
}

void mergeTetrisPiece() {
  byte mat[4][4];
  getRotatedShape(tetrisCurrShape, tetrisCurrRot, mat);
  for (int r = 0; r < 4; r++)
    for (int c = 0; c < 4; c++)
      if (mat[r][c]) {
        int bx = tetrisX + c, by = tetrisY + r;
        if (by >= 0 && by < TETRIS_H && bx >= 0 && bx < TETRIS_W) tetrisBoard[by][bx] = 1;
      }
}

void clearTetrisLines() {
  int linesCleared = 0;
  for (int r = TETRIS_H - 1; r >= 0; r--) {
    bool full = true;
    for (int c = 0; c < TETRIS_W; c++)
      if (!tetrisBoard[r][c]) {
        full = false;
        break;
      }
    if (full) {
      linesCleared++;
      for (int rr = r; rr > 0; rr--)
        for (int c = 0; c < TETRIS_W; c++) tetrisBoard[rr][c] = tetrisBoard[rr - 1][c];
      for (int c = 0; c < TETRIS_W; c++) tetrisBoard[0][c] = 0;
      r++;
    }
  }
  if (linesCleared > 0) {
    tetrisLines += linesCleared;
    int pts = (linesCleared == 1) ? 100 : (linesCleared == 2) ? 300 : (linesCleared == 3) ? 500 : 800;
    tetrisScore += pts * tetrisLevel;
    tetrisLevel = 1 + (tetrisLines / 10);
    if (tetrisScore > tetrisRecord) tetrisRecord = tetrisScore;
    if (tetrisScore >= 500) unlockAchievement(5);
    beep(1350, 70);
  }
}

void spawnTetrisPiece() {
  tetrisCurrShape = tetrisNextShape;
  tetrisNextShape = random(0, 7);
  tetrisCurrRot = 0;
  tetrisX = 3;
  tetrisY = 0;
  if (checkTetrisCollision(tetrisX, tetrisY, tetrisCurrRot)) {
    if (godMode) {
      for (int r = 0; r < 4; r++)
        for (int c = 0; c < TETRIS_W; c++) tetrisBoard[r][c] = 0;
    } else {
      gameState = ST_TETRIS_OVER;
      beep(240, 240);
      saveGameData();
      markDirty();
    }
  }
}

void startTetris() {
  for (int r = 0; r < TETRIS_H; r++)
    for (int c = 0; c < TETRIS_W; c++) tetrisBoard[r][c] = 0;
  tetrisScore = 0;
  tetrisLines = 0;
  tetrisLevel = 1;
  tetrisNextShape = random(0, 7);
  spawnTetrisPiece();
  gameState = ST_TETRIS_GAME;
  tetrisTimer = millis();
  markDirty();
}

void updateTetris() {
  unsigned long now = millis();
  unsigned long fallInterval = (unsigned long)max(140, 620 - (tetrisLevel - 1) * 55);
  if ((unsigned long)(now - tetrisTimer) < fallInterval) return;
  tetrisTimer = now;
  if (!checkTetrisCollision(tetrisX, tetrisY + 1, tetrisCurrRot)) tetrisY++;
  else {
    mergeTetrisPiece();
    clearTetrisLines();
    if (gameState == ST_TETRIS_GAME) spawnTetrisPiece();
  }
  needsRedraw = true;
}

void startFlappy() {
  flappyY = 30.0f;
  flappyVelocity = -1.6f;
  pipeX = 128.0f;
  pipeGapY = random(18, 42);
  flappyScore = 0;
  flappyTimer = millis();
  gameState = ST_FLAPPY_GAME;
  markDirty();
}

void updateFlappy() {
  unsigned long now = millis();
  if ((unsigned long)(now - flappyTimer) < 28) return;
  flappyTimer = now;
  flappyVelocity += FLAPPY_GRAVITY;
  if (flappyVelocity > 4.2f) flappyVelocity = 4.2f;
  flappyY += flappyVelocity;
  pipeX -= 1.8f;
  if (pipeX < -PIPE_W) {
    pipeX = 128.0f;
    pipeGapY = random(18, 42);
    flappyScore++;
    if (flappyScore > flappyRecord) flappyRecord = flappyScore;
    beep(1200, 35);
  }
  if (flappyY < 10.0f) {
    flappyY = 10.0f;
    flappyVelocity = 0.0f;
  }
  if (flappyY > 60.0f) {
    if (godMode) {
      flappyY = 60.0f;
      flappyVelocity = FLAPPY_JUMP;
    } else {
      gameState = ST_FLAPPY_OVER;
      beep(240, 220);
      saveGameData();
      markDirty();
      return;
    }
  }
  int birdX = 24, birdR = 3;
  if (birdX + birdR > (int)pipeX && birdX - birdR < (int)pipeX + PIPE_W) {
    if ((int)flappyY - birdR < pipeGapY - PIPE_GAP_H / 2 || (int)flappyY + birdR > pipeGapY + PIPE_GAP_H / 2) {
      if (godMode) flappyY = (float)pipeGapY;
      else {
        gameState = ST_FLAPPY_OVER;
        beep(240, 220);
        saveGameData();
        markDirty();
        return;
      }
    }
  }
  needsRedraw = true;
}

void startPong() {
  paddleX = 50.0f;
  ballX = 64.0f;
  ballY = 18.0f;
  ballVX = (random(0, 2) == 0) ? 1.7f : -1.7f;
  ballVY = 1.5f;
  pongScore = 0;
  pongTimer = millis();
  gameState = ST_PONG_GAME;
  markDirty();
}

void updatePong() {
  unsigned long now = millis();
  if ((unsigned long)(now - pongTimer) < 25) return;
  pongTimer = now;
  if (leftPressed) paddleX -= 3.4f;
  if (rightPressed) paddleX += 3.4f;
  paddleX = constrain(paddleX, 2.0f, (float)(126 - PADDLE_W));
  ballX += ballVX;
  ballY += ballVY;
  if (ballX <= 3.0f) {
    ballX = 3.0f;
    ballVX = fabsf(ballVX);
    beep(750, 20);
  } else if (ballX >= 125.0f) {
    ballX = 125.0f;
    ballVX = -fabsf(ballVX);
    beep(750, 20);
  }
  if (ballY <= 12.0f) {
    ballY = 12.0f;
    ballVY = fabsf(ballVY);
    beep(850, 20);
  }
  int paddleTop = 62 - PADDLE_H;
  if (ballVY > 0 && ballY + 2.0f >= (float)paddleTop && ballY - 2.0f <= (float)(paddleTop + PADDLE_H)) {
    if (ballX + 2.0f >= paddleX && ballX - 2.0f <= paddleX + PADDLE_W) {
      ballY = (float)paddleTop - 2.0f;
      float hitOffset = ((ballX - (paddleX + PADDLE_W * 0.5f)) / (PADDLE_W * 0.5f));
      ballVX = constrain(hitOffset * 2.4f, -2.8f, 2.8f);
      if (fabsf(ballVX) < 0.7f) ballVX = (ballVX >= 0) ? 0.9f : -0.9f;
      ballVY = -fabsf(ballVY) * 1.03f;
      if (ballVY < -2.9f) ballVY = -2.9f;
      pongScore++;
      if (pongScore > pongRecord) pongRecord = pongScore;
      beep(1250, 35);
    }
  }
  if (ballY > 64.0f) {
    if (godMode) {
      ballY = (float)paddleTop - 3.0f;
      ballVY = -fabsf(ballVY);
    } else {
      gameState = ST_PONG_OVER;
      beep(240, 220);
      saveGameData();
      markDirty();
    }
  }
  needsRedraw = true;
}

void spawnCactus() {
  cactusX = 128.0f + (float)random(8, 35);
  cactusH = random(9, 15);
  cactusW = random(5, 8);
}

void startDino() {
  dinoY = DINO_GROUND_Y - 12;
  dinoVY = 0.0f;
  dinoJumping = false;
  dinoDucking = false;
  dinoSpeed = 2.6f;
  dinoScore = 0;
  spawnCactus();
  cactusX = 124.0f;
  dinoTimer = millis();
  gameState = ST_DINO_GAME;
  markDirty();
}

void updateDino() {
  unsigned long now = millis();
  if ((unsigned long)(now - dinoTimer) < 28) return;
  dinoTimer = now;
  dinoDucking = downPressed && !dinoJumping;
  int dH = dinoDucking ? 7 : 12;
  if (dinoJumping) {
    dinoY += dinoVY;
    dinoVY += DINO_GRAV;
    if (dinoY >= (float)(DINO_GROUND_Y - dH)) {
      dinoY = (float)(DINO_GROUND_Y - dH);
      dinoVY = 0.0f;
      dinoJumping = false;
    }
  } else {
    dinoY = (float)(DINO_GROUND_Y - dH);
  }
  cactusX -= dinoSpeed;
  if (cactusX < -(float)cactusW) {
    dinoScore++;
    if (dinoScore > dinoRecord) dinoRecord = dinoScore;
    if (dinoScore % 5 == 0 && dinoSpeed < 4.8f) dinoSpeed += 0.25f;
    beep(1150, 30);
    spawnCactus();
  }
  int dLeft = DINO_X + 1, dRight = DINO_X + 7, dTop = (int)dinoY + 1, dBot = (int)dinoY + dH - 1;
  int cLeft = (int)cactusX + 1, cRight = (int)cactusX + cactusW - 1, cTop = DINO_GROUND_Y - cactusH + 1, cBot = DINO_GROUND_Y;
  if (dRight > cLeft && dLeft < cRight && dBot > cTop && dTop < cBot) {
    if (godMode) {
      dinoY = (float)(cTop - dH - 2);
      dinoVY = -5.0f;
      dinoJumping = true;
    } else {
      gameState = ST_DINO_OVER;
      beep(240, 220);
      saveGameData();
      markDirty();
      return;
    }
  }
  needsRedraw = true;
}

void startDoodle() {
  doodleScore = 0;
  doodleX = 60.0f;
  doodleY = 44.0f;
  doodleVX = 0.0f;
  doodleVY = DOODLE_JUMP_V;
  doodlePlats[0] = { 48.0f, 56.0f, 28 };
  for (int i = 1; i < DOODLE_PLAT_COUNT; i++) doodlePlats[i] = { (float)random(6, 94), (float)(56 - i * 9), (uint8_t)random(20, 30) };
  doodleTimer = millis();
  gameState = ST_DOODLE_GAME;
  markDirty();
}

void updateDoodle() {
  unsigned long now = millis();
  if ((unsigned long)(now - doodleTimer) < 28) return;
  doodleTimer = now;
  if (leftPressed && !rightPressed) doodleVX = -2.7f;
  else if (rightPressed && !leftPressed) doodleVX = 2.7f;
  else doodleVX *= 0.72f;
  doodleX += doodleVX;
  if (doodleX < -6.0f) doodleX = 126.0f;
  else if (doodleX > 128.0f) doodleX = -4.0f;
  float prevY = doodleY;
  doodleY += doodleVY;
  doodleVY += DOODLE_GRAV;
  if (doodleVY > 0.0f) {
    float footPrev = prevY + 8.0f, footNow = doodleY + 8.0f;
    for (int i = 0; i < DOODLE_PLAT_COUNT; i++) {
      if (footPrev <= doodlePlats[i].y + 2.0f && footNow >= doodlePlats[i].y) {
        if (doodleX + 7.0f >= doodlePlats[i].x && doodleX <= doodlePlats[i].x + doodlePlats[i].w) {
          doodleY = doodlePlats[i].y - 8.0f;
          doodleVY = DOODLE_JUMP_V;
          beep(1050, 25);
          break;
        }
      }
    }
  }
  const float scrollThreshold = 26.0f;
  if (doodleY < scrollThreshold) {
    float dyScroll = scrollThreshold - doodleY;
    doodleY = scrollThreshold;
    doodleScore += max(1, (int)(dyScroll * 0.8f));
    if (doodleScore > doodleRecord) doodleRecord = doodleScore;
    for (int i = 0; i < DOODLE_PLAT_COUNT; i++) {
      doodlePlats[i].y += dyScroll;
      if (doodlePlats[i].y > 64.0f) {
        doodlePlats[i].y -= 63.0f;
        doodlePlats[i].x = (float)random(6, 94);
        doodlePlats[i].w = (uint8_t)random(19, 28);
      }
    }
  }
  if (doodleY > 65.0f) {
    if (godMode) {
      doodleY = 42.0f;
      doodleVY = DOODLE_JUMP_V;
    } else {
      gameState = ST_DOODLE_OVER;
      beep(240, 220);
      saveGameData();
      markDirty();
    }
  }
  needsRedraw = true;
}

void handleButtons() {
  unsigned long now = millis();
#ifdef ENOTKOD_OFFLINE_SIM
  while (Serial.available() > 0) {
    int received = Serial.read();
    if (received < 0) break;
    char key = (char)tolower(received);
    Serial.print("SIM_INPUT:");
    Serial.println(key);
    switch (key) {
      case 'u': simUp = true; simDown = simLeft = simRight = simSelect = false; simActionKey = 0; break;
      case 'd': simDown = true; simUp = simLeft = simRight = simSelect = false; simActionKey = 0; break;
      case 'l':
        simLeft = true; simUp = simDown = simRight = simSelect = false; simActionKey = 0; break;
      case 'b': simLeft = true; simUp = simDown = simRight = simSelect = false; simActionKey = 'b'; break;
      case 'r': simRight = true; simUp = simDown = simLeft = simSelect = false; simActionKey = 0; break;
      case 'a':
      case 's':
      case '\r':
      case 'q':
        simSelect = true; simUp = simDown = simLeft = simRight = false; simActionKey = key; break;
      default: continue;
    }
    simKeysUntil = now + BTN_COOLDOWN_MS - 20;
  }
  bool simKeyActive = (long)(now - simKeysUntil) < 0;
  upPressed = simKeyActive && simUp;
  downPressed = simKeyActive && simDown;
  leftPressed = simKeyActive && simLeft;
  rightPressed = simKeyActive && simRight;
  selectPressed = simKeyActive && simSelect;
  buttonAPressed = simKeyActive && simActionKey == 'a';
  buttonBPressed = simKeyActive && simActionKey == 'b';
  buttonStartPressed = simKeyActive && simActionKey == 's';
  buttonSelectOnlyPressed = simKeyActive && (simActionKey == '\r' || simActionKey == 'q');
#else
  const bool heldHorizontal = gameState == ST_PONG_GAME || gameState == ST_DOODLE_GAME;
  const bool heldDown = gameState == ST_DINO_GAME;
  upPressed = debouncedButtonAvailable(BTN_UP_PIN);
  downPressed = heldDown ? debouncedButtonDown(BTN_DOWN_PIN)
                         : debouncedButtonAvailable(BTN_DOWN_PIN);
  leftPressed = heldHorizontal ? debouncedButtonDown(BTN_LEFT_PIN)
                               : debouncedButtonAvailable(BTN_LEFT_PIN);
  rightPressed = heldHorizontal ? debouncedButtonDown(BTN_RIGHT_PIN)
                                : debouncedButtonAvailable(BTN_RIGHT_PIN);
  buttonAPressed = debouncedButtonAvailable(BTN_A_PIN);
  buttonBPressed = debouncedButtonAvailable(BTN_B_PIN);
  buttonStartPressed = debouncedButtonAvailable(BTN_START_PIN);
  buttonSelectOnlyPressed = debouncedButtonAvailable(BTN_SELECT_PIN);
  selectPressed = (buttonAPressed || buttonStartPressed);
#endif

  bool anyButtonActive = upPressed || downPressed || leftPressed || rightPressed ||
                         selectPressed || buttonBPressed || buttonSelectOnlyPressed;
  if (anyButtonActive) {
    idleTimer = now;
    if (screenSleeping) {
      wakeScreen();
      lastBtnActionMs = now;
      return;
    }
  }
  if (disabledMode) return;
  if (gameState == ST_OTA_UPDATING || gameState == ST_OTA_DONE) return;
  if (gameState == ST_SCRIPT_APP) return;

  if (gameState == ST_SPLASH) {
    if (selectPressed && ((unsigned long)(now - lastBtnActionMs) > BTN_COOLDOWN_MS)) {
      lastBtnActionMs = now;
      gameState = ST_MAIN_MENU;
      menuCursor = 0;
      beep(900, 40);
      markDirty();
    }
    return;
  }

  if (gameState == ST_WEB_MESSAGE) {
    if (selectPressed && ((unsigned long)(now - lastBtnActionMs) > BTN_COOLDOWN_MS)) {
      lastBtnActionMs = now;
      webBannerText = "";
      gameState = ST_MAIN_MENU;
      menuCursor = 0;
      beep(750, 35);
      markDirty();
    }
    return;
  }

  if (gameState == ST_WIFI_CONNECTED_INFO) {
    if ((selectPressed || leftPressed) && (unsigned long)(now - lastBtnActionMs) > 160) {
      lastBtnActionMs = now;
      stopWebServer();
      gameState = ST_MAIN_MENU;
      menuCursor = 3;
      markDirty();
    }
    return;
  }

  if (gameState == ST_WIFI_SCAN) {
    if (leftPressed || buttonBPressed) {
      lastBtnActionMs = now;
      WiFi.scanDelete();
      wifiScanActive = false;
      gameState = ST_WIFI_MANAGEMENT;
      menuCursor = 0;
      markDirty();
    }
    return;
  }

  if (gameState == ST_EMU_NES_SELECT || gameState == ST_EMU_GB_SELECT) {
    bool isGb = (gameState == ST_EMU_GB_SELECT);
    if ((unsigned long)(now - lastBtnActionMs) > 130) {
      if (upPressed && !emuRomList.empty()) {
        lastBtnActionMs = now;
        emuCursor = (emuCursor - 1 + (int)emuRomList.size()) % (int)emuRomList.size();
        beep(700, 20);
        markDirty();
      } else if (downPressed && !emuRomList.empty()) {
        lastBtnActionMs = now;
        emuCursor = (emuCursor + 1) % (int)emuRomList.size();
        beep(700, 20);
        markDirty();
      } else if (selectPressed || rightPressed) {
        lastBtnActionMs = now;
        if (emuRomList.empty()) {
          scanEmulatorRoms(isGb);
          beep(850, 35);
          markDirty();
        } else if (isGb && launchEmulatorRom(true, emuRomList[emuCursor])) {
          gameState = ST_EMU_GB_RUN;
          lastEmuTickMs = now;
          beep(1100, 50);
          markDirty();
        } else {
          beep(350, 90);
          markDirty();
        }
      } else if (leftPressed) {
        lastBtnActionMs = now;
        gameState = ST_GAME_SELECT;
        menuCursor = isGb ? 11 : 10;
        beep(550, 35);
        markDirty();
      }
    }
    return;
  }

  if (gameState == ST_EMU_GB_RUN) {
    static unsigned long selectPressStartedMs = 0;
#ifdef ENOTKOD_OFFLINE_SIM
    const bool selectDown = selectPressed;
#else
    const bool selectDown = debouncedButtonDown(BTN_SELECT_PIN);
#endif
    if (selectDown) {
      if (selectPressStartedMs == 0) selectPressStartedMs = now;
    } else selectPressStartedMs = 0;
    const bool exitPressed = selectDown && (unsigned long)(now - selectPressStartedMs) >= 900UL;
    if (exitPressed) {
      selectPressStartedMs = 0;
      lastBtnActionMs = now;
      freeGbEmulator(true);
      gameState = ST_EMU_GB_SELECT;
      scanEmulatorRoms(true);
      beep(550, 40);
      markDirty();
    }
    return;
  }

  if (gameState == ST_SD_BROWSER) {
    if ((unsigned long)(now - lastBtnActionMs) > 120) {
      if (upPressed && !sdEntries.empty()) {
        lastBtnActionMs = now;
        sdCursor = (sdCursor - 1 + (int)sdEntries.size()) % (int)sdEntries.size();
        markDirty();
      } else if (downPressed && !sdEntries.empty()) {
        lastBtnActionMs = now;
        sdCursor = (sdCursor + 1) % (int)sdEntries.size();
        markDirty();
      } else if (selectPressed || rightPressed) {
        lastBtnActionMs = now;
        if (!enotSdReady) {
          initEnotSD();
          sdRefreshList();
          markDirty();
        } else {
          sdOpenSelected();
        }
      } else if (leftPressed || buttonBPressed || buttonSelectOnlyPressed) {
        lastBtnActionMs = now;
        gameState = ST_MAIN_MENU;
        menuCursor = 1;
        markDirty();
      }
    }
    return;
  }
  if (gameState == ST_IMAGE_VIEW) {
    if ((selectPressed || leftPressed || buttonBPressed || buttonSelectOnlyPressed) &&
        ((unsigned long)(now - lastBtnActionMs) > 150)) {
      lastBtnActionMs = now;
      gameState = ST_SD_BROWSER;
      markDirty();
    }
    return;
  }

  if (gameState == ST_ART_VIEW) {
    if ((selectPressed || leftPressed || rightPressed) && ((unsigned long)(now - lastBtnActionMs) > 160)) {
      lastBtnActionMs = now;
      gameState = ST_DRAWINGS_MENU;
      markDirty();
    }
    return;
  }

  if (gameState == ST_DRAWINGS_MENU) {
    if ((unsigned long)(now - lastBtnActionMs) > 130) {
      if (drawingsList.empty()) {
        if (leftPressed || selectPressed) {
          lastBtnActionMs = now;
          gameState = ST_MAIN_MENU;
          menuCursor = 8;
          markDirty();
        }
        return;
      }
      if (upPressed) {
        lastBtnActionMs = now;
        menuCursor = (menuCursor - 1 + (int)drawingsList.size()) % (int)drawingsList.size();
        markDirty();
      } else if (downPressed) {
        lastBtnActionMs = now;
        menuCursor = (menuCursor + 1) % (int)drawingsList.size();
        markDirty();
      } else if (selectPressed || rightPressed) {
        lastBtnActionMs = now;
        activeDrawingIdx = menuCursor;
        gameState = ST_ART_VIEW;
        markDirty();
      } else if (leftPressed) {
        lastBtnActionMs = now;
        gameState = ST_MAIN_MENU;
        menuCursor = 8;
        markDirty();
      }
    }
    return;
  }

  if (gameState == ST_TEST_MELODY) {
    if (selectPressed && ((unsigned long)(now - lastBtnActionMs) > 180)) {
      lastBtnActionMs = now;
      stopSongPlayback();
      activeSeq = nullptr;
      activeSeqLen = 0;
      activeSeqIdx = 0;
      testMelodyStarted = false;
      noTone(BUZZER_PIN);
      gameState = ST_TEST_MODE;
      testExitLockUntil = now + 250;
      markDirty();
    }
    return;
  }

  if (gameState == ST_TEST_MODE) {
    if ((unsigned long)(now - lastBtnActionMs) > 120) {
      if (upPressed) {
        lastBtnActionMs = now;
        beep(900, 45);
        markDirty();
      } else if (downPressed) {
        lastBtnActionMs = now;
        beep(700, 45);
        markDirty();
      } else if (leftPressed) {
        lastBtnActionMs = now;
        beep(800, 45);
        markDirty();
      } else if (rightPressed) {
        lastBtnActionMs = now;
        beep(1000, 45);
        markDirty();
      } else if (selectPressed && now >= testExitLockUntil) {
        lastBtnActionMs = now;
        noTone(BUZZER_PIN);
        gameState = ST_SETTINGS_MENU;
        menuCursor = 7;
        markDirty();
      }
    }
    return;
  }

  if (gameState == ST_PONG_GAME) {
    if (selectPressed && ((unsigned long)(now - lastBtnActionMs) > 160)) {
      lastBtnActionMs = now;
      exitCurrentGameToSelect();
    }
    return;
  }

  if (gameState == ST_DINO_GAME) {
    if (upPressed && !dinoJumping && ((unsigned long)(now - lastBtnActionMs) > 110)) {
      lastBtnActionMs = now;
      dinoJumping = true;
      dinoVY = DINO_JUMP_V;
      beep(1150, 35);
      needsRedraw = true;
    } else if (selectPressed && ((unsigned long)(now - lastBtnActionMs) > 160)) {
      lastBtnActionMs = now;
      exitCurrentGameToSelect();
    }
    return;
  }

  if (gameState == ST_DOODLE_GAME) {
    if (selectPressed && ((unsigned long)(now - lastBtnActionMs) > 160)) {
      lastBtnActionMs = now;
      exitCurrentGameToSelect();
    }
    return;
  }

  if (gameState == ST_SNAKE_GAME) {
    if ((unsigned long)(now - lastBtnActionMs) > 110) {
      if (upPressed && dy != 1) {
        lastBtnActionMs = now;
        dx = 0;
        dy = -1;
        beep(700, 20);
      } else if (downPressed && dy != -1) {
        lastBtnActionMs = now;
        dx = 0;
        dy = 1;
        beep(700, 20);
      } else if (leftPressed && dx != 1) {
        lastBtnActionMs = now;
        dx = -1;
        dy = 0;
        beep(700, 20);
      } else if (rightPressed && dx != -1) {
        lastBtnActionMs = now;
        dx = 1;
        dy = 0;
        beep(700, 20);
      } else if (selectPressed) {
        lastBtnActionMs = now;
        exitCurrentGameToSelect();
      }
    }
    return;
  }

  if (gameState == ST_TETRIS_GAME) {
    if ((unsigned long)(now - lastBtnActionMs) > 115) {
      if (leftPressed) {
        lastBtnActionMs = now;
        if (!checkTetrisCollision(tetrisX - 1, tetrisY, tetrisCurrRot)) {
          tetrisX--;
          beep(680, 20);
          needsRedraw = true;
        }
      } else if (rightPressed) {
        lastBtnActionMs = now;
        if (!checkTetrisCollision(tetrisX + 1, tetrisY, tetrisCurrRot)) {
          tetrisX++;
          beep(680, 20);
          needsRedraw = true;
        }
      } else if (upPressed) {
        lastBtnActionMs = now;
        int nr = (tetrisCurrRot + 1) & 3;
        if (!checkTetrisCollision(tetrisX, tetrisY, nr)) {
          tetrisCurrRot = nr;
          beep(920, 25);
          needsRedraw = true;
        }
      } else if (downPressed) {
        lastBtnActionMs = now;
        if (!checkTetrisCollision(tetrisX, tetrisY + 1, tetrisCurrRot)) {
          tetrisY++;
          tetrisScore += 1;
          if (tetrisScore > tetrisRecord) tetrisRecord = tetrisScore;
          needsRedraw = true;
        }
      } else if (selectPressed) {
        lastBtnActionMs = now;
        exitCurrentGameToSelect();
      }
    }
    return;
  }

  if (gameState == ST_FLAPPY_GAME) {
    if ((unsigned long)(now - lastBtnActionMs) > 110) {
      if (upPressed || downPressed || rightPressed) {
        lastBtnActionMs = now;
        flappyVelocity = FLAPPY_JUMP;
        beep(1100, 30);
        needsRedraw = true;
      } else if (selectPressed || leftPressed) {
        lastBtnActionMs = now;
        exitCurrentGameToSelect();
      }
    }
    return;
  }

  if (gameState == ST_BOTTLE_GAME) {
    if ((unsigned long)(now - lastBtnActionMs) > 140) {
      if ((upPressed || downPressed || leftPressed || rightPressed) && bottleState == 0) {
        lastBtnActionMs = now;
        bottleState = 1;
        bottleLanded = false;
        bottleAnimTime = now;
        beep(950, 50);
        markDirty();
      } else if (selectPressed) {
        lastBtnActionMs = now;
        exitCurrentGameToSelect();
      }
    }
    if (bottleState == 1 && ((unsigned long)(now - bottleAnimTime) > 550)) {
      bottleState = 2;
      bottleAnimTime = now;
      bottleLanded = (random(0, 100) < 42);
      if (bottleLanded) {
        bottleScore++;
        if (bottleScore > bottleRecord) bottleRecord = bottleScore;
        beep(1400, 120);
      } else {
        bottleScore = 0;
        beep(300, 160);
      }
      saveGameData();
      markDirty();
    }
    return;
  }

  if (gameState == ST_CLICKER_GAME) {
    if ((unsigned long)(now - lastBtnActionMs) > 85) {
      if (upPressed || downPressed || rightPressed) {
        lastBtnActionMs = now;
        performClickerTap(true);
      } else if (leftPressed || selectPressed) {
        lastBtnActionMs = now;
        exitCurrentGameToSelect();
      }
    }
    return;
  }

  if (gameState == ST_METRONOME) {
    if ((unsigned long)(now - lastBtnActionMs) > 110) {
      if (upPressed) {
        lastBtnActionMs = now;
        setMetronomeBpm(metroBpm + 1);
      } else if (downPressed) {
        lastBtnActionMs = now;
        setMetronomeBpm(metroBpm - 1);
      } else if (rightPressed) {
        lastBtnActionMs = now;
        setMetronomeBpm(metroBpm + 5);
      } else if (leftPressed) {
        lastBtnActionMs = now;
        setMetronomeBpm(metroBpm - 5);
      } else if (selectPressed) {
        lastBtnActionMs = now;
        stopMetronome(true);
      } else if (buttonBPressed || buttonSelectOnlyPressed) {
        lastBtnActionMs = now;
        stopMetronome(true);
      }
    }
    return;
  }

  if (gameState == ST_CALCULATOR) {
    if ((unsigned long)(now - lastBtnActionMs) > 125) {
      if (leftPressed) {
        lastBtnActionMs = now;
        calcCharIdx = (calcCharIdx - 1 + CALC_CHAR_COUNT) % CALC_CHAR_COUNT;
        beep(650, 20);
        markDirty();
      } else if (rightPressed) {
        lastBtnActionMs = now;
        calcCharIdx = (calcCharIdx + 1) % CALC_CHAR_COUNT;
        beep(650, 20);
        markDirty();
      } else if (upPressed) {
        lastBtnActionMs = now;
        appendCalcChar(CALC_CHARS[calcCharIdx]);
        beep(880, 25);
        markDirty();
      } else if (downPressed) {
        lastBtnActionMs = now;
        backspaceCalcExpr();
        beep(520, 25);
        markDirty();
      } else if (selectPressed) {
        lastBtnActionMs = now;
        evaluateCalcExpression(calcExpr);
        gameState = ST_MAIN_MENU;
        menuCursor = 4;
        beep(600, 35);
        markDirty();
      }
    }
    return;
  }

  if (gameState == ST_PIANO_MODE) {
    if ((unsigned long)(now - lastBtnActionMs) > 130) {
      if (songsList.empty()) {
        if (selectPressed || leftPressed) {
          lastBtnActionMs = now;
          stopSongPlayback();
          gameState = ST_MUSIC_MENU;
          menuCursor = 0;
          beep(600, 35);
          markDirty();
        }
        return;
      }
      if (upPressed) {
        lastBtnActionMs = now;
        pianoSongCursor = (pianoSongCursor - 1 + (int)songsList.size()) % (int)songsList.size();
        beep(720, 25);
        markDirty();
      } else if (downPressed) {
        lastBtnActionMs = now;
        pianoSongCursor = (pianoSongCursor + 1) % (int)songsList.size();
        beep(720, 25);
        markDirty();
      } else if (rightPressed || selectPressed) {
        lastBtnActionMs = now;
        if (songPlaying && activeSongIdx == pianoSongCursor) stopSongPlayback();
        else startSongPlayback(pianoSongCursor);
        markDirty();
      } else if (leftPressed) {
        lastBtnActionMs = now;
        stopSongPlayback();
        gameState = ST_MUSIC_MENU;
        menuCursor = 0;
        beep(600, 35);
        markDirty();
      }
    }
    return;
  }

  if (gameState == ST_PIANO_COMPOSER) {
    if ((unsigned long)(now - lastBtnActionMs) > 130) {
      if (buttonSelectOnlyPressed) {
        lastBtnActionMs = now;
        if (!pianoDraftSteps.empty()) lastWebStatus = "Черновик мелодии не сохранён";
        pianoDraftSteps.clear();
        gameState = ST_MUSIC_MENU;
        menuCursor = 2;
        beep(600, 35);
        markDirty();
      } else if (buttonStartPressed) {
        lastBtnActionMs = now;
        if (pianoDraftSteps.empty()) {
          lastWebStatus = "Добавь хотя бы одну ноту";
          beep(350, 80);
        } else {
          String title = "Мелодия " + String(millis() / 1000UL);
          String err;
          int savedIndex = addOrUpdateSong(title, pianoDraftSteps, &err);
          if (savedIndex >= 0) {
            pianoDraftSteps.clear();
            pianoSongCursor = savedIndex;
            gameState = ST_PIANO_MODE;
            lastWebStatus = "Мелодия сохранена: " + title;
            beep(1200, 60);
          } else {
            lastWebStatus = "Ошибка сохранения: " + err;
            beep(350, 80);
          }
        }
        markDirty();
      } else if (buttonAPressed) {
        lastBtnActionMs = now;
        if (pianoDraftSteps.size() < MAX_SONG_STEPS) {
          pianoDraftSteps.push_back({ midiToFreq(pianoDraftMidi), PIANO_DURATIONS[pianoDraftDuration] });
          playMidiNote(pianoDraftMidi, 90);
        } else lastWebStatus = "Достигнут лимит шагов песни";
        markDirty();
      } else if (buttonBPressed) {
        lastBtnActionMs = now;
        if (pianoDraftSteps.size() < MAX_SONG_STEPS)
          pianoDraftSteps.push_back({ 0, PIANO_DURATIONS[pianoDraftDuration] });
        else lastWebStatus = "Достигнут лимит шагов песни";
        noTone(BUZZER_PIN);
        markDirty();
      } else if (upPressed || downPressed) {
        lastBtnActionMs = now;
        pianoDraftMidi = constrain(pianoDraftMidi + (upPressed ? 1 : -1), 36, 96);
        beep(midiToFreq(pianoDraftMidi), 35);
        markDirty();
      } else if (rightPressed) {
        lastBtnActionMs = now;
        pianoDraftDuration = (uint8_t)((pianoDraftDuration + 1) %
          (sizeof(PIANO_DURATIONS) / sizeof(PIANO_DURATIONS[0])));
        beep(850, 25);
        markDirty();
      }
    }
    return;
  }

  if (gameState == ST_NOTES_LIST) {
    if ((unsigned long)(now - lastBtnActionMs) > 130) {
      if (notesList.empty()) {
        if (selectPressed || leftPressed) {
          lastBtnActionMs = now;
          gameState = ST_MAIN_MENU;
          menuCursor = 5;
          markDirty();
        }
        return;
      }
      if (upPressed) {
        lastBtnActionMs = now;
        noteCursor = (noteCursor - 1 + (int)notesList.size()) % (int)notesList.size();
        beep(720, 25);
        markDirty();
      } else if (downPressed) {
        lastBtnActionMs = now;
        noteCursor = (noteCursor + 1) % (int)notesList.size();
        beep(720, 25);
        markDirty();
      } else if (rightPressed || selectPressed) {
        lastBtnActionMs = now;
        activeNoteIdx = noteCursor;
        noteScrollLine = 0;
        gameState = ST_NOTE_VIEW;
        beep(900, 30);
        markDirty();
      } else if (leftPressed) {
        lastBtnActionMs = now;
        gameState = ST_MAIN_MENU;
        menuCursor = 5;
        markDirty();
      }
    }
    return;
  }

  if (gameState == ST_NOTE_VIEW) {
    if ((unsigned long)(now - lastBtnActionMs) > 110) {
      std::vector<String> lines;
      String bodyStr = (activeNoteIdx >= 0 && activeNoteIdx < (int)notesList.size()) ? notesList[activeNoteIdx].body : "";
      buildNoteLines(bodyStr, lines, 20);
      int maxStart = max(0, (int)lines.size() - 4);
      if (downPressed) {
        lastBtnActionMs = now;
        if (noteScrollLine < maxStart) {
          noteScrollLine++;
          markDirty();
        }
      } else if (upPressed) {
        lastBtnActionMs = now;
        if (noteScrollLine > 0) {
          noteScrollLine--;
          markDirty();
        }
      } else if (leftPressed || selectPressed) {
        lastBtnActionMs = now;
        gameState = ST_NOTES_LIST;
        beep(650, 30);
        markDirty();
      }
    }
    return;
  }

  if (gameState == ST_WIFI_CONNECTED_INFO) {
    if (ignoreNextIpDismiss) {
      if (!selectPressed && !leftPressed && !rightPressed) ignoreNextIpDismiss = false;
      return;
    }
    if ((selectPressed || leftPressed || rightPressed) && ((unsigned long)(now - lastBtnActionMs) > 180)) {
      lastBtnActionMs = now;
      gameState = ST_WIFI_MANAGEMENT;
      menuCursor = 0;
      beep(800, 35);
      markDirty();
    }
    return;
  }

  if (gameState == ST_COIN_KEYBOARD) {
    if ((unsigned long)(now - lastBtnActionMs) > 120) {
      if (upPressed) {
        lastBtnActionMs = now;
        kbRow = (kbRow - 1 + 5) % 5;
        markDirty();
      } else if (downPressed) {
        lastBtnActionMs = now;
        kbRow = (kbRow + 1) % 5;
        markDirty();
      } else if (leftPressed) {
        lastBtnActionMs = now;
        kbCol = (kbCol - 1 + 3) % 3;
        markDirty();
      } else if (rightPressed) {
        lastBtnActionMs = now;
        kbCol = (kbCol + 1) % 3;
        markDirty();
      } else if (selectPressed) {
        lastBtnActionMs = now;
        char ch = NUM_KB_LAYOUT[kbRow][kbCol];
        if (ch == '<') {
          size_t len = strlen(inputCoinStr);
          if (len > 0) inputCoinStr[len - 1] = '\0';
        } else if (ch == 'X') {
          gameState = ST_SETTINGS_MENU;
          menuCursor = 6;
        } else if (ch == 'O') {
          long val = atol(inputCoinStr);
          if (val > 0) {
            if (!godMode) {
              coins += val;
              if (coins > MAX_COINS) coins = MAX_COINS;
              saveGameData();
            } else {
              coins = GOD_COINS_VAL;
              displayCoins = GOD_COINS_VAL;
            }
            beep(1300, 70);
          }
          gameState = ST_SETTINGS_MENU;
          menuCursor = 6;
        } else if (ch >= '0' && ch <= '9') {
          size_t len = strlen(inputCoinStr);
          if (len < sizeof(inputCoinStr) - 1) {
            inputCoinStr[len] = ch;
            inputCoinStr[len + 1] = '\0';
          }
        }
        markDirty();
      }
    }
    return;
  }

  if (gameState == ST_WIFI_KEYBOARD) {
    if ((unsigned long)(now - lastBtnActionMs) > 120) {
      if (upPressed) {
        lastBtnActionMs = now;
        kbRow = (kbRow - 1 + 5) % 5;
        markDirty();
      } else if (downPressed) {
        lastBtnActionMs = now;
        kbRow = (kbRow + 1) % 5;
        markDirty();
      } else if (leftPressed) {
        lastBtnActionMs = now;
        kbCol = (kbCol - 1 + 10) % 10;
        markDirty();
      } else if (rightPressed) {
        lastBtnActionMs = now;
        kbCol = (kbCol + 1) % 10;
        markDirty();
      } else if (selectPressed) {
        lastBtnActionMs = now;
        char ch = KB_PAGES[kbPage][kbRow][kbCol];
        if (ch == '<') {
          size_t len = strlen(inputPassword);
          if (len > 0) inputPassword[len - 1] = '\0';
        } else if (ch == '^') kbPage = (kbPage + 1) % 3;
        else if (ch == 'X') gameState = ST_WIFI_LIST;
        else if (ch == 'O') {
          wifiConnectAttempts = 0;
          gameState = ST_WIFI_CONNECTING;
          stateTimer = now;
          disconnectWifi();
          startWifiConnection(targetSsid, inputPassword);
        } else if (ch != ' ') {
          size_t len = strlen(inputPassword);
          if (len < sizeof(inputPassword) - 1) {
            inputPassword[len] = ch;
            inputPassword[len + 1] = '\0';
          }
        }
        markDirty();
      }
    }
    return;
  }

  if (gameState == ST_WIFI_LIST) {
    if ((unsigned long)(now - lastBtnActionMs) > 130) {
      if (wifiNetCount <= 0) {
        if (selectPressed || leftPressed) {
          lastBtnActionMs = now;
          gameState = ST_WIFI_MANAGEMENT;
          menuCursor = 0;
          markDirty();
        }
        return;
      }
      if (upPressed) {
        lastBtnActionMs = now;
        menuCursor = (menuCursor - 1 + wifiNetCount) % wifiNetCount;
        markDirty();
      } else if (downPressed) {
        lastBtnActionMs = now;
        menuCursor = (menuCursor + 1) % wifiNetCount;
        markDirty();
      } else if (selectPressed || rightPressed) {
        lastBtnActionMs = now;
        String picked = WiFi.SSID(menuCursor);
        strncpy(targetSsid, picked.c_str(), sizeof(targetSsid) - 1);
        targetSsid[31] = '\0';
        inputPassword[0] = '\0';
        kbRow = 0;
        kbCol = 0;
        kbPage = 0;
        gameState = ST_WIFI_KEYBOARD;
        markDirty();
      } else if (leftPressed) {
        lastBtnActionMs = now;
        gameState = ST_WIFI_MANAGEMENT;
        menuCursor = 0;
        markDirty();
      }
    }
    return;
  }

  if (gameState == ST_TIMER_SET) {
    if ((unsigned long)(now - lastBtnActionMs) > 120) {
      if (leftPressed) {
        lastBtnActionMs = now;
        timerFieldCursor = (timerFieldCursor + 2) % 3;
        markDirty();
      } else if (rightPressed) {
        lastBtnActionMs = now;
        timerFieldCursor = (timerFieldCursor + 1) % 3;
        markDirty();
      } else if (upPressed) {
        lastBtnActionMs = now;
        adjustTimerField(1);
        markDirty();
      } else if (downPressed) {
        lastBtnActionMs = now;
        adjustTimerField(-1);
        markDirty();
      } else if (selectPressed) {
        lastBtnActionMs = now;
        unsigned long totalSec = (unsigned long)timerHoursSet * 3600UL + (unsigned long)timerMinutesSet * 60UL + (unsigned long)timerSecondsSet;
        if (totalSec > 0) {
          timerRemainingMs = totalSec * 1000UL;
          timerTargetMs = now + timerRemainingMs;
          timerRunning = true;
          gameState = ST_TIMER_RUNNING;
          beep(1100, 60);
        } else {
          gameState = ST_CLOCK_MENU;
          menuCursor = 2;
        }
        markDirty();
      }
    }
    return;
  }

  if (gameState == ST_TIMER_RUNNING) {
    if ((unsigned long)(now - lastBtnActionMs) > 140) {
      if (upPressed || downPressed) {
        lastBtnActionMs = now;
        if (timerRunning) {
          timerRemainingMs = getCurrentTimerRemainingMs();
          timerRunning = false;
        } else {
          timerTargetMs = now + timerRemainingMs;
          timerRunning = true;
        }
        markDirty();
      } else if (selectPressed || leftPressed) {
        lastBtnActionMs = now;
        gameState = ST_CLOCK_MENU;
        menuCursor = 2;
        markDirty();
      }
    }
    return;
  }

  if (gameState == ST_TIMER_DONE) {
    if ((selectPressed || leftPressed || rightPressed || upPressed || downPressed) && ((unsigned long)(now - lastBtnActionMs) > 150)) {
      lastBtnActionMs = now;
      timerAlarmStep = 0;
      noTone(BUZZER_PIN);
      gameState = ST_CLOCK_MENU;
      menuCursor = 2;
      markDirty();
    }
    return;
  }

  if (gameState == ST_STOPWATCH) {
    if ((unsigned long)(now - lastBtnActionMs) > 130) {
      if (upPressed || downPressed || rightPressed) {
        lastBtnActionMs = now;
        if (!stopwatchRunning) {
          stopwatchStart = now;
          stopwatchRunning = true;
          beep(1000, 35);
        } else {
          stopwatchElapsed += (now - stopwatchStart);
          stopwatchRunning = false;
          beep(700, 35);
        }
        markDirty();
      } else if (leftPressed) {
        lastBtnActionMs = now;
        stopwatchRunning = false;
        stopwatchElapsed = 0;
        beep(550, 35);
        markDirty();
      } else if (selectPressed) {
        lastBtnActionMs = now;
        gameState = ST_CLOCK_MENU;
        menuCursor = 1;
        markDirty();
      }
    }
    return;
  }

  if (gameState == ST_NET_CLOCK) {
    if ((unsigned long)(now - lastBtnActionMs) > 160) {
      if (rightPressed) {
        lastBtnActionMs = now;
        syncNtpTime(true);
        fetchWeatherIfNeeded(true);
        beep(1150, 40);
        markDirty();
      } else if (selectPressed || leftPressed) {
        lastBtnActionMs = now;
        gameState = ST_CLOCK_MENU;
        menuCursor = 0;
        markDirty();
      }
    }
    return;
  }

  if (gameState == ST_SLOT_GAME) {
    if ((unsigned long)(now - lastBtnActionMs) > 140) {
      if (upPressed || downPressed || rightPressed) {
        lastBtnActionMs = now;
        startSpin();
      } else if (leftPressed) {
        lastBtnActionMs = now;
        autoSpin = false;
        gameState = ST_GAME_SELECT;
        menuCursor = 0;
        markDirty();
      } else if (selectPressed) {
        lastBtnActionMs = now;
        autoSpin = !autoSpin;
        beep(autoSpin ? 1200 : 750, 40);
        if (autoSpin) startSpin();
        else markDirty();
      }
    }
    return;
  }

  if (gameState == ST_SNAKE_OVER || gameState == ST_TETRIS_OVER || gameState == ST_FLAPPY_OVER || gameState == ST_PONG_OVER || gameState == ST_DINO_OVER || gameState == ST_DOODLE_OVER) {
    if ((unsigned long)(now - lastBtnActionMs) > 160) {
      if (upPressed || downPressed || rightPressed) {
        lastBtnActionMs = now;
        if (gameState == ST_SNAKE_OVER) startSnake();
        else if (gameState == ST_TETRIS_OVER) startTetris();
        else if (gameState == ST_FLAPPY_OVER) startFlappy();
        else if (gameState == ST_PONG_OVER) startPong();
        else if (gameState == ST_DINO_OVER) startDino();
        else startDoodle();
      } else if (leftPressed || selectPressed) {
        lastBtnActionMs = now;
        exitCurrentGameToSelect();
      }
    }
    return;
  }

  if (gameState == ST_RECORDS_SCREEN || gameState == ST_INFO_SCREEN || gameState == ST_CREDITS_MENU || gameState == ST_TEST_CONFIRM) {
    if ((unsigned long)(now - lastBtnActionMs) > 150) {
      if (gameState == ST_TEST_CONFIRM && (upPressed || downPressed || rightPressed)) {
        lastBtnActionMs = now;
        testMelodyStarted = false;
        gameState = ST_TEST_MELODY;
        markDirty();
      } else if (selectPressed || leftPressed || rightPressed) {
        lastBtnActionMs = now;
        if (gameState == ST_RECORDS_SCREEN) {
          gameState = ST_MAIN_MENU;
          menuCursor = 1;
        } else if (gameState == ST_INFO_SCREEN) {
          gameState = ST_MAIN_MENU;
          menuCursor = 2;
        } else if (gameState == ST_CREDITS_MENU) {
          gameState = ST_MAIN_MENU;
          menuCursor = 10;
        } else {
          gameState = ST_SETTINGS_MENU;
          menuCursor = 7;
        }
        markDirty();
      }
    }
    return;
  }

  if (gameState == ST_RESET_STEP_1 || gameState == ST_RESET_STEP_2 || gameState == ST_RESET_STEP_3) {
    if ((unsigned long)(now - lastBtnActionMs) > 160) {
      if (upPressed || downPressed || rightPressed) {
        lastBtnActionMs = now;
        if (gameState == ST_RESET_STEP_1) gameState = ST_RESET_STEP_2;
        else if (gameState == ST_RESET_STEP_2) gameState = ST_RESET_STEP_3;
        else {
          resetSaveData();
          gameState = ST_SETTINGS_MENU;
          menuCursor = 9;
          beep(1200, 120);
        }
        markDirty();
      } else if (leftPressed || selectPressed) {
        lastBtnActionMs = now;
        gameState = ST_SETTINGS_MENU;
        menuCursor = 9;
        markDirty();
      }
    }
    return;
  }

  int maxIdx = getMaxMenuItem(gameState);
  if ((unsigned long)(now - lastBtnActionMs) > 130) {
    if (upPressed && maxIdx > 0) {
      lastBtnActionMs = now;
      if (gameState == ST_MAIN_MENU) menuCursor = (menuCursor - 2 + 6) % 6;
      else if (gameState == ST_BT_PLAYER) {
        pianoSongCursor = (pianoSongCursor - 1 + (int)songsList.size()) % (int)songsList.size();
        menuCursor = pianoSongCursor;
      } else menuCursor = (menuCursor - 1 + (maxIdx + 1)) % (maxIdx + 1);
      beep(750, 25);
      markDirty();
    } else if (downPressed && maxIdx > 0) {
      lastBtnActionMs = now;
      if (gameState == ST_MAIN_MENU) menuCursor = (menuCursor + 2) % 6;
      else if (gameState == ST_BT_PLAYER) {
        pianoSongCursor = (pianoSongCursor + 1) % (int)songsList.size();
        menuCursor = pianoSongCursor;
      } else menuCursor = (menuCursor + 1) % (maxIdx + 1);
      beep(750, 25);
      markDirty();
    } else if (gameState == ST_MAIN_MENU && (leftPressed || rightPressed)) {
      lastBtnActionMs = now;
      menuCursor = (menuCursor / 2) * 2 + ((menuCursor + 1) % 2);
      markDirty();
      beep(750, 25);
    } else if (selectPressed || rightPressed) {
      lastBtnActionMs = now;
      beep(950, 35);
      if (gameState == ST_MAIN_MENU) {
        enterMainMenuItem();
      } else if (gameState == ST_TOOLS_MENU) {
        if (menuCursor == 0) {
          statusLedOn = !statusLedOn;
          digitalWrite(PIN_STATUS_LED, statusLedOn ? HIGH : LOW);
          lastWebStatus = String("Светодиод GPIO2: ") + (statusLedOn ? "включён" : "выключен");
          markDirty();
        } else if (menuCursor == 1) {
          gameState = ST_APP_STORE;
          loadAppStoreCatalog();
          menuCursor = 0;
          markDirty();
        } else {
          gameState = ST_MAIN_MENU;
          menuCursor = 2;
        }
      } else if (gameState == ST_APP_STORE) {
        launchAppStoreItem(menuCursor);
      } else if (gameState == ST_BT_PLAYER) {
        if (songsList.empty()) {
          lastWebStatus = "Нет песен для Bluetooth-плеера";
        } else if (songPlaying && activeSongIdx == pianoSongCursor) {
          stopSongPlayback();
          lastWebStatus = "Bluetooth-плеер: пауза";
        } else {
          startSongPlayback(pianoSongCursor);
          lastWebStatus = "Bluetooth-плеер: " + songsList[pianoSongCursor].title;
        }
        markDirty();
      } else if (gameState == ST_GAME_SELECT) {
        switch (menuCursor) {
          case 0: gameState = ST_SLOT_GAME; break;
          case 1: startSnake(); break;
          case 2: startTetris(); break;
          case 3:
            gameState = ST_BOTTLE_GAME;
            bottleState = 0;
            bottleLanded = true;
            bottleScore = 0;
            bottleAnimTime = now;
            break;
          case 4: startFlappy(); break;
          case 5: startPong(); break;
          case 6: startDino(); break;
          case 7: startDoodle(); break;
          case 8: gameState = ST_CLICKER_GAME; break;
          case 9:
            gameState = ST_MUSIC_MENU;
            menuCursor = 0;
            break;
          case 10:
            scanEmulatorRoms(false);
            gameState = ST_EMU_NES_SELECT;
            break;
          case 11:
            scanEmulatorRoms(true);
            gameState = ST_EMU_GB_SELECT;
            break;
        }
      } else if (gameState == ST_MUSIC_MENU) {
        if (menuCursor == 0) {
          pianoSongCursor = 0;
          gameState = ST_PIANO_MODE;
        } else if (menuCursor == 1) {
          metroRunning = true;
          metroWebOwned = false;
          metroBeat = 0;
          setMetronomeBpm(metroBpm);
          gameState = ST_METRONOME;
        } else if (menuCursor == 2) {
          pianoDraftSteps.clear();
          pianoDraftMidi = 60;
          pianoDraftDuration = 1;
          gameState = ST_PIANO_COMPOSER;
        } else {
          gameState = ST_GAME_SELECT;
          menuCursor = 9;
        }
      } else if (gameState == ST_CLOCK_MENU) {
        if (menuCursor == 0) {
          syncNtpTime(false);
          fetchWeatherIfNeeded(false);
          gameState = ST_NET_CLOCK;
        } else if (menuCursor == 1) gameState = ST_STOPWATCH;
        else if (menuCursor == 2) {
          timerFieldCursor = 1;
          gameState = ST_TIMER_SET;
        } else {
          gameState = ST_MAIN_MENU;
          menuCursor = 3;
        }
      } else if (gameState == ST_SETTINGS_MENU) {
        switch (menuCursor) {
          case 0:
            enotTheme = (enotTheme == ENOT_DARK) ? ENOT_LIGHT : ENOT_DARK;
            saveConsolePrefs();
            break;
          case 1:
            enotAccent = (uint8_t)((enotAccent + 1) % 7);
            saveConsolePrefs();
            break;
          case 2:
            sleepTimeoutIdx = (uint8_t)((sleepTimeoutIdx + 1) % 4);
            saveConsolePrefs();
            break;
          case 3:
            autoWifiEnabled = !autoWifiEnabled;
#ifndef ENOTKOD_OFFLINE_SIM
            WiFi.setAutoReconnect(autoWifiEnabled);
#endif
            saveConsolePrefs();
            break;
          case 4:
            soundEnabled = !soundEnabled;
            if (!soundEnabled) {
              stopSongPlayback();
              stopMetronome(false);
              noTone(BUZZER_PIN);
            }
            break;
          case 5:
            gameState = ST_WIFI_MANAGEMENT;
            menuCursor = 0;
            break;
          case 6:
            inputCoinStr[0] = '\0';
            kbRow = 0;
            kbCol = 0;
            gameState = ST_COIN_KEYBOARD;
            break;
          case 7: gameState = ST_TEST_CONFIRM; break;
          case 8: runUrlOtaUpdate(); break;
          case 9: gameState = ST_RESET_STEP_1; break;
        }
      } else if (gameState == ST_RECOVERY_MENU) {
        if (menuCursor == 0) runUrlOtaUpdate();
        else if (menuCursor == 1) {
          gameState = ST_OTA_WAIT;
          activateWebServerOnDemand();
        } else if (menuCursor == 2) ESP.restart();
        else {
          gameState = ST_MAIN_MENU;
          menuCursor = 0;
        }
      } else if (gameState == ST_WIFI_MANAGEMENT) {
        if (menuCursor == 0) {
          if (wifiConnected()) {
            IPAddress ip = WiFi.localIP();
            if (ip != IPAddress(0, 0, 0, 0)) ipAddressStr = ip.toString();
            syncNtpTime(false);
            fetchWeatherIfNeeded(false);
            ensureWebServerStarted();
            gameState = ST_WIFI_CONNECTED_INFO;
            ignoreNextIpDismiss = true;
          } else scanWifiNetworksSafe(true);
        } else if (menuCursor == 1) scanWifiNetworksSafe(true);
        else if (menuCursor == 2) {
          disconnectWifi();
          currentSsid[0] = '\0';
          currentPass[0] = '\0';
          ipAddressStr = "ОФФЛАЙН";
          saveGameData();
        } else if (menuCursor == 3) {
          if (wifiConnected()) {
            IPAddress ip = WiFi.localIP();
            if (ip != IPAddress(0, 0, 0, 0)) ipAddressStr = ip.toString();
            ensureWebServerStarted();
            gameState = ST_WIFI_CONNECTED_INFO;
            ignoreNextIpDismiss = true;
          }
        } else {
          gameState = ST_SETTINGS_MENU;
          menuCursor = 5;
        }
      }
      markDirty();
    } else if (leftPressed || buttonBPressed || buttonSelectOnlyPressed) {
      lastBtnActionMs = now;
      beep(650, 30);
      if (gameState == ST_GAME_SELECT) {
        gameState = ST_MAIN_MENU;
        menuCursor = 0;
      } else if (gameState == ST_TOOLS_MENU) {
        gameState = ST_MAIN_MENU;
        menuCursor = 2;
      } else if (gameState == ST_APP_STORE) {
        gameState = ST_TOOLS_MENU;
        menuCursor = 1;
      } else if (gameState == ST_BT_PLAYER) {
        stopSongPlayback();
        gameState = ST_APP_STORE;
        menuCursor = 4;
      } else if (gameState == ST_MUSIC_MENU) {
        stopSongPlayback();
        stopMetronome(false);
        gameState = ST_GAME_SELECT;
        menuCursor = 9;
      } else if (gameState == ST_CLOCK_MENU) {
        gameState = ST_MAIN_MENU;
        menuCursor = 3;
      } else if (gameState == ST_SETTINGS_MENU) {
        gameState = ST_MAIN_MENU;
        menuCursor = 9;
      } else if (gameState == ST_WIFI_MANAGEMENT) {
        gameState = ST_SETTINGS_MENU;
        menuCursor = 5;
      } else if (gameState == ST_ACHIEVEMENTS_MENU) {
        gameState = ST_MAIN_MENU;
        menuCursor = 11;
      }
      markDirty();
    }
  }
}

static void drawStatusBar() {
  const bool online = wifiConnected();
  enotTft.fillRect(0, 0, 240, 16, enotPanelColor());
  enotTft.drawFastHLine(0, 15, 240, enotAccentColor());
  enotTft.setFont(nullptr);
  enotTft.setTextSize(1);
  enotTft.setTextWrap(false);
  enotTft.setTextColor(enotTextColor());
  enotTft.setCursor(7, 4);
  enotTft.print("ENOTKOD");
  enotTft.setTextColor(enotMutedColor());
  enotTft.setCursor(77, 4);
  enotTft.print(FW_VERSION);
  enotTft.fillCircle(184, 8, 3, online ? 0x07E0 : 0xF800);
  enotTft.setTextColor(online ? 0x07E0 : enotMutedColor());
  enotTft.setCursor(192, 4);
  enotTft.print(online ? "ONLINE" : "OFFLINE");
}

void drawHeaderBar(const char* title, const char* badge) {
  u8g2.setDrawColor(1);
  u8g2.setFont(ENOT_FONT_LARGE);
  u8g2.setColor(enotTextColor());
  u8g2.drawUTF8(2, 15, title);
  if (badge && badge[0] != '\0') {
    int bw = u8g2.getUTF8Width(badge) + 4;
    int bx = 128 - bw - 1;
    if (bx > 2) {
      u8g2.setColor(enotAccentColor());
      u8g2.drawRFrame(bx, 5, bw, 12, 3);
      u8g2.drawUTF8(bx + 2, 15, badge);
    }
  }
  u8g2.setColor(enotAccentColor());
  u8g2.drawHLine(0, 18, 128);
  u8g2.setDrawColor(1);
}

void drawFooterHint(const char* leftHint, const char* rightHint) {
  u8g2.setColor(enotAccentColor());
  u8g2.drawHLine(0, 54, 128);
  u8g2.setFont(ENOT_FONT_SMALL);
  u8g2.setColor(enotMutedColor());
  if (leftHint && leftHint[0] != '\0') u8g2.drawStr(2, 62, leftHint);
  if (rightHint && rightHint[0] != '\0') {
    int rw = u8g2.getUTF8Width(rightHint);
    u8g2.drawStr(max(2, 126 - rw), 62, rightHint);
  }
  u8g2.setDrawColor(1);
}

void drawMenuIcon(int menuType, int idx, int x, int y, bool inverted) {
  u8g2.setColor(inverted ? 0xFFFF : enotAccentColor());
  if (menuType == 0) {
    switch (idx) {
      case 0:
        u8g2.drawRFrame(x + 1, y + 2, 10, 7, 2);
        u8g2.drawDisc(x + 4, y + 5, 1);
        u8g2.drawPixel(x + 8, y + 4);
        u8g2.drawPixel(x + 8, y + 7);
        break;
      case 1:
        u8g2.drawTriangle(x + 6, y + 1, x + 2, y + 5, x + 10, y + 5);
        u8g2.drawFrame(x + 3, y + 5, 6, 4);
        u8g2.drawHLine(x + 2, y + 9, 8);
        break;
      case 2:
        u8g2.drawCircle(x + 6, y + 5, 4);
        u8g2.drawBox(x + 5, y + 4, 2, 3);
        u8g2.drawPixel(x + 5, y + 2);
        break;
      case 3:
        u8g2.drawCircle(x + 6, y + 5, 4);
        u8g2.drawLine(x + 6, y + 5, x + 6, y + 3);
        u8g2.drawLine(x + 6, y + 5, x + 8, y + 5);
        break;
      case 4:
        u8g2.drawFrame(x + 2, y + 1, 8, 9);
        u8g2.drawHLine(x + 3, y + 4, 6);
        u8g2.drawPixel(x + 4, y + 6);
        u8g2.drawPixel(x + 6, y + 6);
        u8g2.drawPixel(x + 8, y + 6);
        u8g2.drawPixel(x + 4, y + 8);
        u8g2.drawPixel(x + 6, y + 8);
        u8g2.drawPixel(x + 8, y + 8);
        break;
      case 5:
        u8g2.drawFrame(x + 2, y + 1, 8, 9);
        u8g2.drawHLine(x + 4, y + 4, 4);
        u8g2.drawHLine(x + 4, y + 6, 4);
        u8g2.drawHLine(x + 4, y + 8, 3);
        break;
      case 6:
        u8g2.drawRFrame(x + 1, y + 2, 10, 7, 2);
        u8g2.drawLine(x + 1, y + 3, x + 6, y + 6);
        u8g2.drawLine(x + 11, y + 3, x + 6, y + 6);
        break;
      case 7:
        u8g2.drawFrame(x + 2, y + 1, 8, 9);
        u8g2.drawTriangle(x + 5, y + 3, x + 5, y + 7, x + 8, y + 5);
        break;
      case 8:
        u8g2.drawFrame(x + 1, y + 2, 10, 7);
        u8g2.drawLine(x + 3, y + 7, x + 5, y + 5);
        u8g2.drawCircle(x + 8, y + 4, 1);
        break;
      case 9:
        u8g2.drawCircle(x + 6, y + 5, 3);
        u8g2.drawFrame(x + 5, y + 1, 2, 2);
        u8g2.drawFrame(x + 5, y + 8, 2, 2);
        u8g2.drawFrame(x + 1, y + 4, 2, 2);
        u8g2.drawFrame(x + 9, y + 4, 2, 2);
        break;
      case 10:
        u8g2.drawTriangle(x + 6, y + 9, x + 1, y + 4, x + 4, y + 2);
        u8g2.drawTriangle(x + 6, y + 9, x + 11, y + 4, x + 8, y + 2);
        u8g2.drawBox(x + 4, y + 2, 4, 3);
        break;
      case 11:
        u8g2.drawTriangle(x + 6, y + 1, x + 8, y + 4, x + 11, y + 4);
        u8g2.drawTriangle(x + 6, y + 1, x + 4, y + 4, x + 1, y + 4);
        u8g2.drawDisc(x + 6, y + 6, 3);
        break;
    }
  } else if (menuType == 1) {
    switch (idx) {
      case 0:
        u8g2.drawFrame(x + 1, y + 2, 10, 7);
        u8g2.drawVLine(x + 4, y + 2, 7);
        u8g2.drawVLine(x + 8, y + 2, 7);
        break;
      case 1:
        u8g2.drawBox(x + 2, y + 5, 5, 2);
        u8g2.drawBox(x + 5, y + 3, 2, 2);
        u8g2.drawDisc(x + 9, y + 4, 1);
        break;
      case 2:
        u8g2.drawBox(x + 4, y + 2, 4, 2);
        u8g2.drawBox(x + 2, y + 4, 6, 2);
        u8g2.drawBox(x + 4, y + 6, 4, 3);
        break;
      case 3:
        u8g2.drawFrame(x + 4, y + 2, 4, 7);
        u8g2.drawHLine(x + 4, y + 2, 4);
        u8g2.drawPixel(x + 6, y + 1);
        break;
      case 4:
        u8g2.drawDisc(x + 6, y + 3, 2);
        u8g2.drawLine(x + 4, y + 7, x + 8, y + 7);
        u8g2.drawLine(x + 10, y + 5, x + 11, y + 5);
        break;
      case 5:
        u8g2.drawBox(x + 2, y + 8, 8, 2);
        u8g2.drawDisc(x + 6, y + 4, 2);
        break;
      case 6:
        u8g2.drawBox(x + 3, y + 4, 5, 3);
        u8g2.drawBox(x + 6, y + 2, 3, 3);
        u8g2.drawVLine(x + 3, y + 7, 2);
        u8g2.drawVLine(x + 7, y + 7, 2);
        break;
      case 7:
        u8g2.drawBox(x + 2, y + 7, 4, 2);
        u8g2.drawBox(x + 7, y + 4, 4, 2);
        u8g2.drawDisc(x + 4, y + 3, 1);
        break;
      case 8:
        u8g2.drawCircle(x + 6, y + 5, 4);
        u8g2.drawLine(x + 6, y + 3, x + 6, y + 7);
        u8g2.drawLine(x + 4, y + 5, x + 8, y + 5);
        break;
      case 9:
        u8g2.drawDisc(x + 4, y + 7, 2);
        u8g2.drawVLine(x + 5, y + 2, 5);
        u8g2.drawLine(x + 5, y + 2, x + 9, y + 3);
        break;
      default:
        u8g2.drawFrame(x + 1, y + 2, 10, 7);
        u8g2.drawBox(x + 3, y + 4, 2, 3);
        u8g2.drawBox(x + 7, y + 4, 2, 3);
        break;
    }
  }
  u8g2.setColor(enotTextColor());
}

void drawMenuRow(int idx, int curIdx, int yPos, const char* label, int menuType) {
  bool sel = (idx == curIdx);
  int textX = (menuType >= 0) ? 18 : 8;
  if (sel) {
    u8g2.setColor(enotAccentColor());
    u8g2.drawRBox(1, yPos - 10, 121, 13, 3);
    if (menuType >= 0) drawMenuIcon(menuType, idx, 3, yPos - 9, true);
    u8g2.setColor(0xFFFF);
    u8g2.setFont(ENOT_FONT_LARGE);
    u8g2.drawUTF8(textX, yPos, label);
    u8g2.setDrawColor(1);
  } else {
    if (menuType >= 0) drawMenuIcon(menuType, idx, 3, yPos - 9, false);
    u8g2.setColor(enotTextColor());
    u8g2.setFont(ENOT_FONT_LARGE);
    u8g2.drawUTF8(textX, yPos, label);
  }
}

void drawScrollIndicator(int curIdx, int totalItems) {
  u8g2.setDrawColor(1);
  u8g2.drawVLine(125, 15, 37);
  if (totalItems <= 1) {
    u8g2.drawBox(124, 15, 3, 37);
    return;
  }
  int barH = max(8, 37 / totalItems);
  int barY = 15 + (curIdx * (37 - barH)) / (totalItems - 1);
  u8g2.drawBox(124, barY, 3, barH);
}

void drawBottleGraphic(int cx, int cy, float angle) {
  float c = cosf(angle), s = sinf(angle);
  auto rotPt = [&](float lx, float ly, int &ox, int &oy) {
    ox = cx + (int)roundf(lx * c - ly * s);
    oy = cy + (int)roundf(lx * s + ly * c);
  };
  int x0, y0, x1, y1, x2, y2, x3, y3, c0x, c0y, c1x, c1y;
  rotPt(-3, -10, x0, y0);
  rotPt(3, -10, x1, y1);
  rotPt(5, 10, x2, y2);
  rotPt(-5, 10, x3, y3);
  u8g2.drawLine(x0, y0, x1, y1);
  u8g2.drawLine(x1, y1, x2, y2);
  u8g2.drawLine(x2, y2, x3, y3);
  u8g2.drawLine(x3, y3, x0, y0);
  rotPt(-2, -12, c0x, c0y);
  rotPt(2, -12, c1x, c1y);
  u8g2.drawLine(c0x, c0y, c1x, c1y);
}

static void drawCardFrame(int x, int y, int w, int h, uint16_t color) {
  enotTft.drawRoundRect(x, y, w, h, 6, color);
  enotTft.drawRoundRect(x + 1, y + 1, w - 2, h - 2, 6, color);
}

static void drawLauncherRaccoon() {
  enotTft.fillTriangle(8, 17, 15, 3, 21, 17, enotPanelColor());
  enotTft.fillTriangle(27, 17, 34, 3, 40, 17, enotPanelColor());
  enotTft.fillRoundRect(7, 9, 35, 32, 9, enotPanelColor());
  enotTft.fillRoundRect(10, 19, 29, 15, 6, enotBgColor());
  enotTft.fillCircle(18, 22, 3, enotTextColor());
  enotTft.fillCircle(31, 22, 3, enotTextColor());
  enotTft.fillCircle(18, 22, 1, 0x0000);
  enotTft.fillCircle(31, 22, 1, 0x0000);
  enotTft.fillCircle(24, 29, 2, enotAccentColor());
  enotTft.drawLine(20, 32, 24, 35, enotTextColor());
  enotTft.drawLine(24, 35, 28, 32, enotTextColor());
}

static void drawSplashEyes(bool closed) {
  const uint16_t bg = enotBgColor();
  enotTft.fillRoundRect(91, 112, 58, 22, 10, bg);
  if (closed) {
    enotTft.drawFastHLine(98, 122, 15, enotMutedColor());
    enotTft.drawFastHLine(127, 122, 15, enotMutedColor());
    return;
  }
  enotTft.fillCircle(105, 122, 7, enotTextColor());
  enotTft.fillCircle(135, 122, 7, enotTextColor());
  enotTft.fillCircle(106, 123, 3, bg);
  enotTft.fillCircle(134, 123, 3, bg);
  enotTft.fillCircle(107, 121, 1, enotTextColor());
  enotTft.fillCircle(135, 121, 1, enotTextColor());
}

static void drawSplashRaccoon() {
  const uint16_t fur = enotPanel2Color();
  const uint16_t light = enotTextColor();
  const uint16_t shade = enotPanelColor();
  enotTft.drawLine(148, 157, 165, 165, enotMutedColor());
  enotTft.drawLine(149, 159, 166, 167, enotMutedColor());
  enotTft.fillCircle(174, 170, 15, enotMutedColor());
  enotTft.fillCircle(174, 170, 10, enotBgColor());
  enotTft.fillCircle(174, 170, 5, enotAccentColor());
  enotTft.fillTriangle(78, 111, 87, 77, 105, 105, fur);
  enotTft.fillTriangle(135, 105, 153, 77, 162, 111, fur);
  enotTft.fillTriangle(84, 101, 88, 85, 98, 103, enotAccentColor());
  enotTft.fillTriangle(142, 103, 152, 85, 156, 101, enotAccentColor());
  enotTft.fillRoundRect(79, 91, 82, 77, 27, fur);
  enotTft.fillRoundRect(85, 101, 70, 38, 17, shade);
  enotTft.fillRoundRect(93, 138, 54, 25, 12, light);
  enotTft.fillCircle(120, 139, 4, enotAccentColor());
  enotTft.drawLine(120, 143, 115, 148, shade);
  enotTft.drawLine(120, 143, 125, 148, shade);
  drawSplashEyes(false);
  enotTft.drawFastHLine(101, 155, 9, shade);
  enotTft.drawFastHLine(130, 155, 9, shade);
}

static void drawSplashBase() {
  splashProgressPixels = 0;
  splashEyesClosed = false;
  splashReadyLabel = false;
  const uint16_t bg = enotBgColor();
  const uint16_t panel = enotPanelColor();
  enotTft.fillScreen(bg);

  static const uint8_t stars[][2] = {
    { 22, 92 }, { 48, 132 }, { 34, 171 }, { 205, 87 }, { 217, 122 },
    { 199, 194 }, { 45, 217 }, { 192, 225 }, { 58, 50 }, { 188, 50 },
    { 30, 250 }, { 209, 250 }
  };
  for (uint8_t i = 0; i < sizeof(stars) / sizeof(stars[0]); i++) {
    enotTft.fillCircle(stars[i][0], stars[i][1], (i % 3 == 0) ? 2 : 1,
                       (i % 2 == 0) ? enotAccentColor() : enotMutedColor());
  }

  enotTft.fillRoundRect(12, 24, 216, 39, 12, panel);
  enotTft.drawRoundRect(12, 24, 216, 39, 12, enotAccentColor());
  CyrillicGFX::printUTF8(78, 36, "EnotKOD", enotTextColor(), 2);
  CyrillicGFX::printUTF8(66, 72, "ТВОЯ КОНСОЛЬ", enotMutedColor(), 1);
  drawSplashRaccoon();

  String greeting = strlen(enotUserName)
      ? String("Привет, ") + enotUserName + "!"
      : String("Привет, друг!");
  CyrillicGFX::printUTF8(20, 202, greeting.c_str(), enotTextColor(), 1);
  CyrillicGFX::printUTF8(20, 220, "Готовим приключения", enotMutedColor(), 1);

  enotTft.fillRoundRect(18, 251, 204, 27, 8, panel);
  CyrillicGFX::printUTF8(26, 256, "ЗАГРУЗКА", enotMutedColor(), 1);
  enotTft.drawRoundRect(20, 281, 200, 12, 6, enotMutedColor());
  enotTft.fillRoundRect(22, 283, 196, 8, 4, bg);
  CyrillicGFX::printUTF8(20, 303, "A: пропустить", enotMutedColor(), 1);
  CyrillicGFX::printUTF8(171, 303, FW_VERSION, enotMutedColor(), 1);
}

static void updateSplashScreen() {
  const uint32_t now = millis();
  const uint32_t elapsed = now - stateTimer;
  const uint16_t progress = (uint16_t)min((uint32_t)196, elapsed * 196UL / 2200UL);
  if (progress > splashProgressPixels) {
    enotTft.fillRect(22 + splashProgressPixels, 283,
                     progress - splashProgressPixels, 8, enotAccentColor());
    splashProgressPixels = progress;
  }

  const bool blink = elapsed >= 900 && elapsed < 1010;
  if (blink != splashEyesClosed) {
    drawSplashEyes(blink);
    splashEyesClosed = blink;
  }

  if (elapsed >= 1900 && !splashReadyLabel) {
    enotTft.fillRect(22, 253, 190, 22, enotPanelColor());
    CyrillicGFX::printUTF8(26, 256, "ГОТОВО К СТАРТУ", enotAccentColor(), 1);
    splashReadyLabel = true;
  }
  lastSplashFrameMs = now;
}

static void drawLauncherIcon(uint8_t idx, int x, int y) {
  const uint16_t color = enotAccentColor();
  switch (idx) {
    case 0:
      enotTft.fillRoundRect(x, y + 5, 28, 18, 6, color);
      enotTft.fillRect(x + 5, y + 12, 9, 3, enotTextColor());
      enotTft.fillRect(x + 8, y + 9, 3, 9, enotTextColor());
      enotTft.fillCircle(x + 20, y + 11, 2, enotTextColor());
      enotTft.fillCircle(x + 24, y + 16, 2, enotTextColor());
      break;
    case 1:
      enotTft.fillRoundRect(x + 2, y + 7, 25, 17, 4, color);
      enotTft.drawRoundRect(x + 5, y + 4, 19, 19, 3, enotTextColor());
      break;
    case 2:
      enotTft.drawCircle(x + 8, y + 18, 5, color);
      enotTft.drawLine(x + 12, y + 14, x + 24, y + 4, color);
      enotTft.drawLine(x + 20, y + 4, x + 25, y + 4, color);
      enotTft.drawLine(x + 24, y + 4, x + 24, y + 9, color);
      enotTft.drawLine(x + 5, y + 15, x + 11, y + 21, color);
      break;
    case 3:
      enotTft.drawCircle(x + 14, y + 14, 11, color);
      enotTft.drawEllipse(x + 14, y + 14, 5, 11, color);
      enotTft.drawFastHLine(x + 4, y + 14, 21, color);
      enotTft.drawFastVLine(x + 14, y + 3, 22, color);
      break;
    case 4:
      enotTft.fillCircle(x + 14, y + 14, 10, color);
      enotTft.fillCircle(x + 14, y + 14, 4, enotPanel2Color());
      break;
    default:
      enotTft.fillCircle(x + 14, y + 14, 11, color);
      enotTft.fillCircle(x + 14, y + 9, 1, enotBgColor());
      enotTft.fillRect(x + 13, y + 12, 3, 8, enotBgColor());
      break;
  }
}

static void drawHeaderClock() {
  char clockText[6];
  if (cachedTimeValid) {
    memcpy(clockText, cachedTimeBuf, 5);
    clockText[5] = '\0';
  } else {
    memcpy(clockText, "--:--", sizeof(clockText));
  }
  enotTft.fillRect(174, 10, 62, 24, enotBgColor());
  CyrillicGFX::printUTF8(178, 14, clockText, enotTextColor(), 2);
}

static void drawMainMenuCard(uint8_t i) {
  const int x = (i % 2 == 0) ? 8 : 126;
  const int y = 56 + (i / 2) * 82;
  const bool selected = i == menuCursor;
  const uint16_t panel = selected ? enotPanel2Color() : enotPanelColor();
  enotTft.fillRoundRect(x, y, 106, 72, 7, panel);
  enotTft.drawRoundRect(x, y, 106, 72, 7, selected ? enotAccentColor() : enotMutedColor());
  if (selected) enotTft.drawRoundRect(x + 1, y + 1, 104, 70, 6, enotAccentColor());
  drawLauncherIcon(i, x + 8, y + 23);
  CyrillicGFX::printUTF8(x + 40, y + 33, MAIN_MENU_ITEMS[i], enotTextColor(), 1);
}

static void drawMainMenu() {
  menuCursor = constrain(menuCursor, 0, (int)MAIN_MENU_ITEM_COUNT - 1);
  enotTft.fillRect(0, 0, 240, 45, enotBgColor());
  drawLauncherRaccoon();
  enotTft.drawFastVLine(48, 0, 44, enotMutedColor());
  CyrillicGFX::printUTF8(61, 13, "EnotKOD", enotTextColor(), 2);
  drawHeaderClock();
  enotTft.drawFastHLine(0, 44, 240, enotAccentColor());
  for (uint8_t i = 0; i < MAIN_MENU_ITEM_COUNT; i++) drawMainMenuCard(i);
}

static void mainMenuAnimTick() {
  menuCursor = constrain(menuCursor, 0, (int)MAIN_MENU_ITEM_COUNT - 1);
  if (!animationsEnabled) return;
  const uint32_t now = millis();
  if (now - lastAnimMs >= 300) {
    lastAnimMs = now;
    animPhase = (uint8_t)(animPhase + 5);
    const uint8_t triangle = animPhase < 128 ? (uint8_t)(animPhase * 2) : (uint8_t)((255 - animPhase) * 2);
    const int x = (menuCursor % 2 == 0) ? 8 : 126;
    const int y = 56 + (menuCursor / 2) * 82;
    drawCardFrame(x, y, 106, 72, lerpColor(enotPanel2Color(), enotAccentColor(), triangle));
  }
  if (menuCursor != lastCursor) {
    lastCursor = menuCursor;
    const int x = (menuCursor % 2 == 0) ? 8 : 126;
    const int y = 56 + (menuCursor / 2) * 82;
    drawCardFrame(x, y, 106, 72, enotTextColor());
  }
}

static void drawToolsMenu() {
  CyrillicGFX::printUTF8(12, 14, "ФУНКЦИИ", enotTextColor(), 2);
  enotTft.drawFastHLine(0, 44, 240, enotAccentColor());
  const char* ledLabel = statusLedOn ? "Светодиод GPIO2: ВКЛ" : "Светодиод GPIO2: ВЫКЛ";
  const char* labels[] = { ledLabel, "Загрузить приложения", "Назад" };
  for (int i = 0; i < 3; i++) {
    int y = 58 + i * 58;
    enotTft.fillRoundRect(10, y, 220, 48, 6, menuCursor == i ? enotPanel2Color() : enotPanelColor());
    enotTft.drawRoundRect(10, y, 220, 48, 6, menuCursor == i ? enotAccentColor() : enotMutedColor());
    CyrillicGFX::printUTF8(20, y + 18, labels[i], enotTextColor(), 1);
  }
  CyrillicGFX::printUTF8(10, 245, "USB HID не поддерживается.", enotMutedColor(), 1);
  CyrillicGFX::printUTF8(10, 260, "B/SELECT: назад", enotMutedColor(), 1);
}

static void drawAppStore() {
  CyrillicGFX::printUTF8(12, 14, "ПРИЛОЖЕНИЯ", enotTextColor(), 2);
  CyrillicGFX::printUTF8(168, 19, appStoreOnline ? "ОНЛАЙН" : "КЭШ", enotMutedColor(), 1);
  enotTft.drawFastHLine(0, 44, 240, enotAccentColor());
  int count = (int)appStoreItems.size();
  int visibleCount = min(6, count);
  int first = max(0, min(menuCursor - 2, count - visibleCount));
  for (int row = 0; row < visibleCount; row++) {
    int item = first + row;
    int y = 51 + row * 34;
    enotTft.fillRoundRect(10, y, 220, 30, 5, menuCursor == item ? enotPanel2Color() : enotPanelColor());
    enotTft.drawRoundRect(10, y, 220, 30, 5, menuCursor == item ? enotAccentColor() : enotMutedColor());
    CyrillicGFX::printUTF8(18, y + 9, appStoreItems[item].title.c_str(), enotTextColor(), 1);
    if (appStoreItems[item].id != "back" && appStoreItems[item].id != "refresh") {
      CyrillicGFX::printUTF8(184, y + 9,
        appStoreItems[item].installed ? "УСТ." : "СКАЧ.",
        appStoreItems[item].installed ? enotAccentColor() : enotMutedColor(), 1);
    }
  }
  enotTft.fillRect(8, 258, 224, 52, enotBgColor());
  CyrillicGFX::printUTF8(12, 264, appStoreStatus.c_str(), enotMutedColor(), 1);
  CyrillicGFX::printUTF8(12, 284, "A: скачать/запустить B: назад", enotMutedColor(), 1);
}

static void drawBluetoothPlayer() {
  CyrillicGFX::printUTF8(12, 14, "BLUETOOTH ПЛЕЕР", enotTextColor(), 1);
  enotTft.drawFastHLine(0, 44, 240, enotAccentColor());
  enotTft.fillRect(8, 54, 224, 90, enotBgColor());
  enotTft.fillRect(8, 146, 224, 92, enotBgColor());
#ifndef ENOTKOD_OFFLINE_SIM
  String btLine = btPlayerEnabled ? "Пульт BT: готов" : "Bluetooth недоступен";
  CyrillicGFX::printUTF8(12, 58, btLine.c_str(), enotMutedColor(), 1);
#else
  CyrillicGFX::printUTF8(12, 58, "Недоступен в офлайн-симуляции", enotMutedColor(), 1);
#endif
  if (songsList.empty()) {
    CyrillicGFX::printUTF8(12, 82, "Песен пока нет", enotTextColor(), 1);
  } else {
    pianoSongCursor = constrain(pianoSongCursor, 0, (int)songsList.size() - 1);
    CyrillicGFX::printUTF8(12, 82, songsList[pianoSongCursor].title.c_str(), enotTextColor(), 1);
    CyrillicGFX::printUTF8(12, 104, songPlaying ? "ИГРАЕТ" : "ПАУЗА", enotAccentColor(), 1);
  }
  CyrillicGFX::printUTF8(12, 150, "U/D: выбор трека", enotMutedColor(), 1);
  CyrillicGFX::printUTF8(12, 168, "A/R: старт / пауза", enotMutedColor(), 1);
  CyrillicGFX::printUTF8(12, 186, "L/B: назад", enotMutedColor(), 1);
  CyrillicGFX::printUTF8(12, 220, "BT-команды: PLAY PAUSE NEXT PREV STATUS", enotMutedColor(), 1);
}

static bool isArcadeDisplayState(GameState state) {
  switch (state) {
    case ST_SLOT_GAME:
    case ST_SPINNING:
    case ST_WIN_ANIM:
    case ST_LOSE_ANIM:
    case ST_NO_MONEY:
    case ST_SNAKE_GAME:
    case ST_SNAKE_OVER:
    case ST_TETRIS_GAME:
    case ST_TETRIS_OVER:
    case ST_BOTTLE_GAME:
    case ST_FLAPPY_GAME:
    case ST_FLAPPY_OVER:
    case ST_PONG_GAME:
    case ST_PONG_OVER:
    case ST_DINO_GAME:
    case ST_DINO_OVER:
    case ST_DOODLE_GAME:
    case ST_DOODLE_OVER:
    case ST_CLICKER_GAME:
      return true;
    default:
      return false;
  }
}

static void drawSlotIcon(uint8_t icon, int cx, int cy) {
  const uint16_t accent = enotAccentColor();
  const uint16_t pale = enotTextColor();
  switch (icon) {
    case 0:
      enotTft.fillCircle(cx - 5, cy + 2, 10, 0xF800);
      enotTft.fillCircle(cx + 5, cy + 2, 10, 0xF800);
      enotTft.fillTriangle(cx - 14, cy + 3, cx + 14, cy + 3, cx, cy + 20, 0xF800);
      enotTft.fillTriangle(cx + 1, cy - 9, cx + 8, cy - 18, cx + 9, cy - 7, 0x07E0);
      break;
    case 1:
      enotTft.setTextColor(0xFFE0, enotPanelColor());
      enotTft.setTextSize(4);
      enotTft.setCursor(cx - 10, cy - 15);
      enotTft.print('7');
      enotTft.setTextSize(1);
      break;
    case 2:
      enotTft.fillCircle(cx, cy, 17, 0xFFE0);
      enotTft.fillCircle(cx + 8, cy - 7, 15, enotPanelColor());
      break;
    case 3:
      enotTft.fillCircle(cx - 8, cy + 3, 8, 0x801F);
      enotTft.fillCircle(cx + 1, cy + 5, 8, 0x801F);
      enotTft.fillCircle(cx + 8, cy - 4, 8, 0x801F);
      enotTft.fillCircle(cx - 4, cy - 7, 8, 0x801F);
      enotTft.drawLine(cx - 1, cy - 11, cx + 6, cy - 17, 0x07E0);
      break;
    case 4:
      enotTft.fillCircle(cx, cy, 16, 0xFFE0);
      enotTft.fillCircle(cx, cy, 7, enotPanelColor());
      for (int i = 0; i < 8; i++) {
        float angle = (float)i * 0.785398163f;
        int x0 = cx + (int)(cosf(angle) * 7.0f);
        int y0 = cy + (int)(sinf(angle) * 7.0f);
        int x1 = cx + (int)(cosf(angle) * 16.0f);
        int y1 = cy + (int)(sinf(angle) * 16.0f);
        enotTft.drawLine(x0, y0, x1, y1, 0xFFE0);
      }
      break;
    default:
      enotTft.fillRoundRect(cx - 17, cy - 12, 34, 24, 8, accent);
      enotTft.fillCircle(cx - 7, cy - 2, 5, pale);
      enotTft.fillCircle(cx + 7, cy - 2, 5, pale);
      enotTft.fillCircle(cx - 7, cy - 2, 2, 0x0000);
      enotTft.fillCircle(cx + 7, cy - 2, 2, 0x0000);
      enotTft.fillCircle(cx, cy + 6, 3, 0x0000);
      break;
  }
}

static void drawArcadeDisplay(bool forceClear = false) {
  static bool hasPreviousState = false;
  static GameState previousState = ST_SPLASH;
  const bool stateChanged = forceClear || !hasPreviousState || previousState != gameState;
  if (stateChanged) enotTft.fillScreen(enotBgColor());
  previousState = gameState;
  hasPreviousState = true;

  if (stateChanged) {
    drawStatusBar();
    const char* badge = isSlotRoundActive() ? "СПИН" : nullptr;
    drawHeaderBar(stateToName(gameState), badge);
  }
  const uint16_t accent = enotAccentColor();
  const uint16_t text = enotTextColor();
  const uint16_t panel = enotPanelColor();
  const uint16_t muted = enotMutedColor();

  if (gameState == ST_SLOT_GAME || gameState == ST_SPINNING ||
      gameState == ST_WIN_ANIM || gameState == ST_LOSE_ANIM ||
      gameState == ST_NO_MONEY) {
    String balance = godMode ? "Монеты: ∞" : "Монеты: " + String(coins);
    enotTft.fillRect(12, 104, 216, 18, enotBgColor());
    CyrillicGFX::printUTF8(16, 108, balance.c_str(), text, 1);
    const int values[] = { slot1, slot2, slot3 };
    for (int i = 0; i < 3; i++) {
      int x = 14 + i * 72;
      enotTft.fillRoundRect(x, 132, 62, 82, 8, panel);
      enotTft.drawRoundRect(x, 132, 62, 82, 8, accent);
      drawSlotIcon((uint8_t)constrain(values[i], 0, (int)ICON_COUNT - 1), x + 31, 172);
    }
    enotTft.fillRect(12, 236, 216, 26, enotBgColor());
    const char* outcome = "Пара +15 | три +50..250";
    if (gameState == ST_SPINNING) outcome = "Барабаны вращаются...";
    else if (gameState == ST_WIN_ANIM) {
      String winText = "Выигрыш: +" + String(currentWin);
      CyrillicGFX::printUTF8(18, 242, winText.c_str(), accent, 1);
      outcome = nullptr;
    } else if (gameState == ST_LOSE_ANIM) outcome = "В этот раз без приза";
    else if (gameState == ST_NO_MONEY) outcome = "Нужно 10 игровых монет";
    if (outcome) CyrillicGFX::printUTF8(16, 242, outcome, text, 1);
    CyrillicGFX::printUTF8(16, 286, "A: спин  B: назад", muted, 1);
  } else if (gameState == ST_SNAKE_GAME || gameState == ST_SNAKE_OVER) {
    CyrillicGFX::printUTF8(14, 108, ("Очки: " + String(snakeScore)).c_str(), text, 1);
    const int x0 = 22, y0 = 126, cw = 12, ch = 22;
    for (int row = 1; row <= 7; row++) {
      for (int col = 0; col < 16; col++) {
        uint16_t color = panel;
        if (food.x == col && food.y == row) color = 0xF800;
        for (int i = 0; i < snakeLen; i++) {
          if (snake[i].x == col && snake[i].y == row) color = (i == 0) ? accent : 0x07E0;
        }
        enotTft.fillRect(x0 + col * cw, y0 + (row - 1) * ch, cw - 1, ch - 1, color);
      }
    }
    enotTft.drawRect(x0 - 2, y0 - 2, 16 * cw + 3, 7 * ch + 3, muted);
    CyrillicGFX::printUTF8(14, 300, gameState == ST_SNAKE_OVER ? "Игра окончена: A заново" : "Крестовина: движение", muted, 1);
  } else if (gameState == ST_TETRIS_GAME || gameState == ST_TETRIS_OVER) {
    enotTft.fillRect(6, 106, 92, 40, enotBgColor());
    CyrillicGFX::printUTF8(8, 112, ("Очки: " + String(tetrisScore)).c_str(), text, 1);
    CyrillicGFX::printUTF8(8, 140, ("Линии: " + String(tetrisLines)).c_str(), muted, 1);
    const int x0 = 78, y0 = 105, cw = 9, ch = 10;
    byte active[4][4];
    getRotatedShape(tetrisCurrShape, tetrisCurrRot, active);
    for (int row = 0; row < TETRIS_H; row++) {
      for (int col = 0; col < TETRIS_W; col++) {
        bool filled = tetrisBoard[row][col] != 0;
        int localX = col - tetrisX, localY = row - tetrisY;
        if (localX >= 0 && localX < 4 && localY >= 0 && localY < 4 && active[localY][localX]) filled = true;
        uint16_t color = filled ? accent : panel;
        enotTft.fillRect(x0 + col * cw, y0 + row * ch, cw - 1, ch - 1, color);
      }
    }
    enotTft.drawRect(x0 - 1, y0 - 1, TETRIS_W * cw + 2, TETRIS_H * ch + 2, muted);
    CyrillicGFX::printUTF8(8, 286, gameState == ST_TETRIS_OVER ? "A: начать заново" : "L/R: сдвиг  A: поворот", muted, 1);
  } else if (gameState == ST_FLAPPY_GAME || gameState == ST_FLAPPY_OVER) {
    const int left = 16, top = 108, sy = 3;
    const float sx = 1.6f;
    int px = left + (int)roundf(pipeX * sx);
    int gapTop = top + (pipeGapY - PIPE_GAP_H / 2) * sy;
    int gapBottom = top + (pipeGapY + PIPE_GAP_H / 2) * sy;
    static int previousPipeX = -1;
    static int previousBirdX = -1, previousBirdY = -1;
    if (stateChanged || previousPipeX < 0 ||
        abs(previousPipeX - px) > 40) {
      enotTft.fillRect(left, top, 212, 192, enotBgColor());
    } else {
      const int clearX = min(px, previousPipeX);
      const int clearRight = max(px, previousPipeX) +
                             (int)roundf(PIPE_W * sx) + 2;
      enotTft.fillRect(clearX, top, clearRight - clearX, 192, enotBgColor());
    }
    if (previousBirdX >= 0 && previousBirdY >= 0) {
      enotTft.fillCircle(previousBirdX, previousBirdY, 10, enotBgColor());
    }
    if (px < 226) {
      int pipeWidth = max(2, (int)roundf(PIPE_W * sx));
      enotTft.fillRoundRect(px, top, pipeWidth, max(0, gapTop - top), 3, 0x07E0);
      enotTft.fillRoundRect(px, gapBottom, pipeWidth, max(0, 300 - gapBottom), 3, 0x07E0);
    }
    enotTft.drawFastHLine(left, 300, 210, muted);
    previousBirdX = left + (int)roundf(24 * sx);
    previousBirdY = top + (int)roundf(flappyY * sy);
    enotTft.fillCircle(previousBirdX, previousBirdY, 9, 0xFFE0);
    previousPipeX = px;
    enotTft.fillRect(12, 104, 216, 20, enotBgColor());
    CyrillicGFX::printUTF8(16, 112, ("Очки: " + String(flappyScore)).c_str(), text, 1);
    enotTft.fillRect(12, 274, 216, 20, enotBgColor());
    if (gameState == ST_FLAPPY_OVER) CyrillicGFX::printUTF8(16, 280, "Игра окончена: A заново", text, 1);
    else CyrillicGFX::printUTF8(16, 280, "A: взмахнуть", muted, 1);
  } else if (gameState == ST_PONG_GAME || gameState == ST_PONG_OVER) {
    const int left = 14, top = 108, sy = 3;
    const float sx = 1.6f;
    static int previousPaddleX = -1, previousBallX = -1, previousBallY = -1;
    if (previousPaddleX >= 0) {
      enotTft.fillRect(previousPaddleX, top + 170,
                       (int)roundf(PADDLE_W * sx), PADDLE_H * sy, enotBgColor());
    }
    if (previousBallX >= 0 && previousBallY >= 0) {
      enotTft.fillCircle(previousBallX, previousBallY, 7, enotBgColor());
    }
    if (stateChanged) enotTft.drawRoundRect(left, top, 212, 196, 8, muted);
    previousPaddleX = left + (int)roundf(paddleX * sx);
    previousBallX = left + (int)roundf(ballX * sx);
    previousBallY = top + (int)roundf(ballY * sy);
    enotTft.fillRect(previousPaddleX, top + 170,
                     (int)roundf(PADDLE_W * sx), PADDLE_H * sy, accent);
    enotTft.fillCircle(previousBallX, previousBallY, 6, text);
    enotTft.fillRect(10, 106, 120, 20, enotBgColor());
    CyrillicGFX::printUTF8(18, 112, ("Очки: " + String(pongScore)).c_str(), text, 1);
    enotTft.fillRect(12, 274, 216, 20, enotBgColor());
    if (gameState == ST_PONG_OVER) CyrillicGFX::printUTF8(16, 280, "Игра окончена: A заново", text, 1);
    else CyrillicGFX::printUTF8(16, 280, "L/R: двигать платформу", muted, 1);
  } else if (gameState == ST_DINO_GAME || gameState == ST_DINO_OVER) {
    const int left = 14, top = 108, sy = 3;
    const float sx = 1.6f;
    int ground = top + DINO_GROUND_Y * sy;
    static int previousCactusX = -1, previousCactusW = 0, previousCactusH = 0;
    static int previousDinoY = -1, previousDinoH = 0;
    if (previousCactusX >= 0) {
      enotTft.fillRect(previousCactusX, ground - previousCactusH * sy,
                       previousCactusW, previousCactusH * sy, enotBgColor());
    }
    int dinoHeight = downPressed && !dinoJumping ? 7 : 12;
    int cactusXDraw = left + (int)roundf(cactusX * sx);
    const int dinoXDraw = left + (int)roundf(DINO_X * sx);
    if (previousDinoY >= 0) {
      enotTft.fillRect(dinoXDraw - 1, previousDinoY - 1, 20,
                       previousDinoH * sy + 2, enotBgColor());
    }
    enotTft.drawFastHLine(left, ground, 212, muted);
    enotTft.fillRoundRect(dinoXDraw, top + (int)roundf(dinoY * sy),
                         18, dinoHeight * sy, 5, accent);
    enotTft.fillRect(cactusXDraw, ground - cactusH * sy, (int)roundf(cactusW * sx), cactusH * sy, 0x07E0);
    previousCactusX = cactusXDraw;
    previousCactusW = (int)roundf(cactusW * sx);
    previousCactusH = cactusH;
    previousDinoY = top + (int)roundf(dinoY * sy);
    previousDinoH = dinoHeight;
    enotTft.fillRect(12, 106, 120, 20, enotBgColor());
    CyrillicGFX::printUTF8(16, 112, ("Очки: " + String(dinoScore)).c_str(), text, 1);
    enotTft.fillRect(12, 274, 216, 20, enotBgColor());
    if (gameState == ST_DINO_OVER) CyrillicGFX::printUTF8(16, 280, "Игра окончена: A заново", text, 1);
    else CyrillicGFX::printUTF8(16, 280, "A: прыжок  вниз: пригнуться", muted, 1);
  } else if (gameState == ST_DOODLE_GAME || gameState == ST_DOODLE_OVER) {
    const int left = 14, top = 108, sy = 3;
    const float sx = 1.6f;
    static bool hasPreviousDoodleFrame = false;
    static int previousPlatformX[DOODLE_PLAT_COUNT];
    static int previousPlatformY[DOODLE_PLAT_COUNT];
    static int previousPlatformW[DOODLE_PLAT_COUNT];
    static int previousDoodleX = -1, previousDoodleY = -1;
    if (stateChanged) hasPreviousDoodleFrame = false;
    if (hasPreviousDoodleFrame) {
      for (int i = 0; i < DOODLE_PLAT_COUNT; i++) {
        enotTft.fillRect(previousPlatformX[i], previousPlatformY[i],
                         previousPlatformW[i], 9, enotBgColor());
      }
      if (previousDoodleX >= 0 && previousDoodleY >= 0) {
        enotTft.fillRect(previousDoodleX - 1, previousDoodleY - 1, 18, 26, enotBgColor());
      }
    }
    for (int i = 0; i < DOODLE_PLAT_COUNT; i++) {
      int px = left + (int)roundf(doodlePlats[i].x * sx);
      int py = top + (int)roundf(doodlePlats[i].y * sy);
      int pw = (int)roundf(doodlePlats[i].w * sx);
      enotTft.fillRoundRect(px, py, pw, 7, 3, 0x07E0);
      previousPlatformX[i] = px;
      previousPlatformY[i] = py;
      previousPlatformW[i] = pw;
    }
    previousDoodleX = left + (int)roundf(doodleX * sx);
    previousDoodleY = top + (int)roundf(doodleY * sy);
    enotTft.fillRoundRect(previousDoodleX, previousDoodleY, 16, 24, 6, accent);
    hasPreviousDoodleFrame = true;
    enotTft.fillRect(12, 106, 120, 20, enotBgColor());
    CyrillicGFX::printUTF8(16, 112, ("Очки: " + String(doodleScore)).c_str(), text, 1);
    enotTft.fillRect(12, 274, 216, 20, enotBgColor());
    if (gameState == ST_DOODLE_OVER) CyrillicGFX::printUTF8(16, 280, "Игра окончена: A заново", text, 1);
    else CyrillicGFX::printUTF8(16, 280, "L/R: двигаться", muted, 1);
  } else if (gameState == ST_BOTTLE_GAME) {
    enotTft.fillRect(12, 104, 216, 20, enotBgColor());
    CyrillicGFX::printUTF8(16, 112, bottleState == 2 ? "Удачно!" : "Нажми крестовину", text, 1);
    enotTft.fillRect(40, 120, 144, 168, enotBgColor());
    drawBottleGraphic(64, 39, bottleState == 1 ? 3.14159265f : 0.0f);
    CyrillicGFX::printUTF8(16, 286, "A: бросок", muted, 1);
  } else {
    enotTft.fillRect(20, 160, 200, 46, enotBgColor());
    enotTft.setTextColor(text, enotBgColor());
    enotTft.setTextSize(3);
    enotTft.setCursor(42, 170);
    enotTft.print(clickerCount);
    enotTft.setTextSize(1);
    CyrillicGFX::printUTF8(24, 112, "Счётчик кликов", text, 1);
    CyrillicGFX::printUTF8(24, 286, "A/OK: +1  B: сброс", muted, 1);
  }
}

void renderDisplay() {
#ifdef ENOTKOD_OFFLINE_SIM
  return;
#endif
  static GameState lastRenderState = ST_SPLASH;
  static bool hasRenderedState = false;
  static bool previousRenderWasArcade = false;
  static int lastRenderedMenuCursor = -1;
  bool stateChanged = !hasRenderedState || lastRenderState != gameState;
  lastRenderState = gameState;
  hasRenderedState = true;

  if (isArcadeDisplayState(gameState)) {
    drawArcadeDisplay(!previousRenderWasArcade);
    previousRenderWasArcade = true;
    return;
  }
  previousRenderWasArcade = false;

  if (gameState == ST_SPLASH) {
    if (stateChanged) drawSplashBase();
    updateSplashScreen();
    return;
  }

  if (gameState == ST_MAIN_MENU) {
    menuCursor = constrain(menuCursor, 0, (int)MAIN_MENU_ITEM_COUNT - 1);
    if (stateChanged) {
      enotTft.fillScreen(enotBgColor());
      drawMainMenu();
    } else if (lastRenderedMenuCursor != menuCursor) {
      if (lastRenderedMenuCursor >= 0 &&
          lastRenderedMenuCursor < (int)MAIN_MENU_ITEM_COUNT) {
        drawMainMenuCard((uint8_t)lastRenderedMenuCursor);
      }
      drawMainMenuCard((uint8_t)menuCursor);
    }
    lastRenderedMenuCursor = menuCursor;
    return;
  }

  if (gameState == ST_TOOLS_MENU) {
    if (stateChanged) enotTft.fillScreen(enotBgColor());
    drawToolsMenu();
    return;
  }

  if (gameState == ST_APP_STORE) {
    static int lastStoreCursor = -1;
    static String lastStoreStatus;
    if (stateChanged) {
      enotTft.fillScreen(enotBgColor());
      lastStoreCursor = -1;
      lastStoreStatus = "";
    }
    if (lastStoreCursor != menuCursor || lastStoreStatus != appStoreStatus) {
      drawAppStore();
      lastStoreCursor = menuCursor;
      lastStoreStatus = appStoreStatus;
    }
    return;
  }

  if (gameState == ST_SCRIPT_APP) return;

  if (gameState == ST_BT_PLAYER) {
    if (stateChanged) enotTft.fillScreen(enotBgColor());
    drawBluetoothPlayer();
    return;
  }

  if (stateChanged) enotTft.fillScreen(enotBgColor());
  u8g2.clearBuffer();
  drawStatusBar();
  u8g2.setDrawColor(1);

  if (disabledMode) {
    u8g2.setFont(ENOT_FONT_LARGE);
    u8g2.drawUTF8(14, 34, "ПРИСТАВКА ОТКЛЮЧЕНА");
    u8g2.setFont(ENOT_FONT_SMALL);
    u8g2.drawStr(20, 48, "Enable via web hub");
    u8g2.sendBuffer();
    return;
  }

  if (screenSleeping) {
    drawArchLogo((int)roundf(archX), (int)roundf(archY));
    u8g2.sendBuffer();
    return;
  }

  if (gameState == ST_EMU_NES_SELECT || gameState == ST_EMU_GB_SELECT ||
      gameState == ST_EMU_GB_RUN) {
    renderEmulatorScreens();
    return;
  }

  if (gameState == ST_SD_BROWSER) {
    if (stateChanged) enotTft.fillScreen(enotBgColor());
    enotTft.fillRect(0, 0, 240, 18, enotBgColor());
    enotTft.fillRect(0, 20, 240, 138, enotBgColor());
    CyrillicGFX::printUTF8(6, 6, "SD:", enotTextColor(), 1);
    CyrillicGFX::printUTF8(30, 6, sdCurrentPath.c_str(), enotTextColor(), 1);
    if (!enotSdReady) {
      CyrillicGFX::printUTF8(6, 28, "Карта не найдена", enotTextColor(), 1);
      CyrillicGFX::printUTF8(6, 48, "Нужен FAT16 или FAT32", enotMutedColor(), 1);
      CyrillicGFX::printUTF8(6, 68, "Не exFAT; один раздел MBR", enotMutedColor(), 1);
      CyrillicGFX::printUTF8(6, 88, "SPI: 18/19/23, CS: 16", enotMutedColor(), 1);
      CyrillicGFX::printUTF8(6, 118, "A: повторить проверку", enotAccentColor(), 1);
      CyrillicGFX::printUTF8(6, 138, "B: назад", enotMutedColor(), 1);
    } else if (sdEntries.empty()) {
      CyrillicGFX::printUTF8(6, 28, "Папка пуста", enotTextColor(), 1);
    } else {
      int total = (int)sdEntries.size();
      int startIdx = constrain(sdCursor - 2, 0, max(0, total - 7));
      for (int i = 0; i < 7 && (startIdx + i) < total; i++) {
        int idx = startIdx + i;
        int y = 22 + i * 22;
        bool sel = (idx == sdCursor);
        enotTft.fillRoundRect(4, y - 2, 232, 18, 4,
                              sel ? enotAccentColor() : enotBgColor());
        CyrillicGFX::printUTF8(10, y + 3, sdEntries[idx].c_str(),
                               sel ? 0xFFFF : enotTextColor(), 1);
      }
    }
    return;
  }

  if (gameState == ST_IMAGE_VIEW) {
    if (!sdDrawBmp24(sdSelectedImage)) {
      if (stateChanged) enotTft.fillScreen(enotBgColor());
      enotTft.fillRect(0, 20, 240, 90, enotBgColor());
      CyrillicGFX::printUTF8(10, 30, "Файл:", enotTextColor(), 1);
      CyrillicGFX::printUTF8(10, 48, sdSelectedImage.c_str(), enotTextColor(), 1);
      CyrillicGFX::printUTF8(10, 66, "Preview только для 24-bit BMP", enotTextColor(), 1);
    }
    return;
  }

  switch (gameState) {
    case ST_SPLASH:
      drawArchLogo(41, 4);
      if (strlen(enotUserName) > 0) {
        u8g2.setFont(ENOT_FONT_LARGE);
        u8g2.drawUTF8(18, 52, (String("Привет, ") + enotUserName + "!").c_str());
      }
      u8g2.setFont(ENOT_FONT_SMALL);
      u8g2.drawStr(34, 62, FW_VERSION);
      break;

    case ST_WEB_MESSAGE:
      drawHeaderBar("СООБЩЕНИЕ");
      {
        std::vector<String> msgLines;
        buildNoteLines(webBannerText, msgLines, 20);
        u8g2.setFont(ENOT_FONT_LARGE);
        for (size_t i = 0; i < msgLines.size() && i < 3; i++) u8g2.drawUTF8(4, 26 + (int)i * 12, msgLines[i].c_str());
      }
      drawFooterHint("OK: menu");
      break;

    case ST_MAIN_MENU:
      {
        drawHeaderBar("МЕНЮ", godMode ? "БОГ" : nullptr);
        int startIdx = constrain(menuCursor - 1, 0, max(0, (int)MAIN_MENU_ITEM_COUNT - 3));
        for (int i = 0; i < 3 && (startIdx + i) < (int)MAIN_MENU_ITEM_COUNT; i++) {
          int idx = startIdx + i;
          drawMenuRow(idx, menuCursor, 25 + i * 13, MAIN_MENU_ITEMS[idx], 0);
        }
        drawScrollIndicator(menuCursor, (int)MAIN_MENU_ITEM_COUNT);
      }
      break;

    case ST_GAME_SELECT:
      {
        drawHeaderBar("ИГРЫ / EMU", godMode ? "БОГ" : nullptr);
        int startIdx = constrain(menuCursor - 1, 0, max(0, (int)GAME_MENU_ITEM_COUNT - 3));
        for (int i = 0; i < 3 && (startIdx + i) < (int)GAME_MENU_ITEM_COUNT; i++) {
          int idx = startIdx + i;
          drawMenuRow(idx, menuCursor, 25 + i * 13, GAME_MENU_ITEMS[idx], 1);
        }
        drawScrollIndicator(menuCursor, (int)GAME_MENU_ITEM_COUNT);
      }
      break;

    case ST_SLOT_GAME:
    case ST_SPINNING:
    case ST_WIN_ANIM:
    case ST_LOSE_ANIM:
    case ST_NO_MONEY:
      {
        drawHeaderBar("СЛОТЫ", isSlotRoundActive() ? "СПИН" : "10 МОНЕТ");
        u8g2.setFont(ENOT_FONT_LARGE);
        String balance = godMode ? "Монеты: ∞" : "Монеты: " + String(coins);
        u8g2.drawUTF8(4, 23, balance.c_str());

        static const char* const slotLabels[ICON_COUNT] = { "ЯБ", "7", "ЛУ", "ВИ", "ЗВ", "ЕН" };
        const int slotValues[3] = { slot1, slot2, slot3 };
        for (int i = 0; i < 3; i++) {
          int x = 5 + i * 40;
          u8g2.drawRFrame(x, 27, 34, 20, 3);
          int symbol = constrain(slotValues[i], 0, ICON_COUNT - 1);
          u8g2.setFont(ENOT_FONT_LARGE);
          u8g2.drawUTF8(x + 10, 41, slotLabels[symbol]);
        }

        String result;
        if (gameState == ST_SPINNING) result = "Барабаны вращаются...";
        else if (gameState == ST_WIN_ANIM) result = "Выигрыш: +" + String(currentWin);
        else if (gameState == ST_LOSE_ANIM) result = "В этот раз без приза";
        else if (gameState == ST_NO_MONEY) result = "Нужно 10 игровых монет";
        else result = "Пара +15 | три +50..250";
        u8g2.setFont(ENOT_FONT_SMALL);
        u8g2.drawUTF8(3, 52, result.c_str());
        u8g2.drawHLine(0, 54, 128);
        u8g2.drawUTF8(2, 62, "L: назад  OK: авто  U/D/R: спин");
      }
      break;

    case ST_SETTINGS_MENU:
      {
        drawHeaderBar("НАСТРОЙКИ");
        String settingsItems[] = {
          String("Тема: ") + (enotTheme == ENOT_DARK ? "Тёмная" : "Светлая"),
          String("Акцент: ") + accentNameLabel(),
          String(sleepTimeoutLabel()),
          String("Авто Wi-Fi: ") + (autoWifiEnabled ? "Вкл" : "Выкл"),
          String("Звук: ") + (soundEnabled ? "Вкл" : "Выкл"),
          "Wi-Fi и веб-панель",
          "Добавить монеты",
          "Тест устройства",
          "Обновление OTA",
          "Сброс данных"
        };
        int startIdx = constrain(menuCursor - 1, 0, max(0, 10 - 3));
        for (int i = 0; i < 3 && startIdx + i < 10; i++) {
          int idx = startIdx + i;
          drawMenuRow(idx, menuCursor, 25 + i * 13, settingsItems[idx].c_str());
        }
        drawScrollIndicator(menuCursor, 10);
      }
      break;

    case ST_WIFI_MANAGEMENT:
      {
        drawHeaderBar("WI-FI / ВЕБ", wifiConnected() ? "ОНЛАЙН" : "ОФЛАЙН");
        const char* wifiItems[] = {
          "Wi-Fi: статус",
          "Сканировать сети",
          "Отключить Wi-Fi",
          "Веб-панель / IP",
          "Назад"
        };
        int startIdx = constrain(menuCursor - 1, 0, 2);
        for (int i = 0; i < 3 && startIdx + i < 5; i++) {
          int idx = startIdx + i;
          drawMenuRow(idx, menuCursor, 25 + i * 13, wifiItems[idx]);
        }
        drawScrollIndicator(menuCursor, 5);
      }
      break;

    case ST_WIFI_SCAN:
      drawHeaderBar("ПОИСК WI-FI", "СКАН");
      u8g2.setFont(ENOT_FONT_SMALL);
      u8g2.drawUTF8(4, 28, "Ищу доступные сети...");
      u8g2.drawUTF8(4, 41, "Это может занять несколько");
      u8g2.drawUTF8(4, 51, "секунд. B: назад");
      break;

    case ST_WIFI_LIST:
      drawHeaderBar("СЕТИ WI-FI");
#ifdef ENOTKOD_OFFLINE_SIM
      u8g2.setFont(ENOT_FONT_SMALL);
      u8g2.drawUTF8(4, 29, "Поиск недоступен");
      u8g2.drawUTF8(4, 41, "в офлайн-эмуляторе");
      drawFooterHint("B: назад");
#else
      if (wifiNetCount <= 0) {
        u8g2.setFont(ENOT_FONT_SMALL);
        u8g2.drawUTF8(4, 29, "Сети не найдены");
        u8g2.drawUTF8(4, 41, "Попробуй сканировать ещё");
        drawFooterHint("B: назад");
      } else {
        int first = constrain(menuCursor - 1, 0, max(0, wifiNetCount - 3));
        for (int row = 0; row < 3 && first + row < wifiNetCount; row++) {
          int idx = first + row;
          String ssid = WiFi.SSID(idx);
          if (ssid.length() > 15) ssid = ssid.substring(0, 12) + "...";
          String label = ssid + " " + String(WiFi.RSSI(idx)) + "dB";
          drawMenuRow(idx, menuCursor, 24 + row * 10, label.c_str(), -1);
        }
        drawScrollIndicator(menuCursor, wifiNetCount);
        drawFooterHint("U/D: выбор A: пароль", "B: назад");
      }
#endif
      break;

    case ST_WIFI_KEYBOARD:
      drawHeaderBar("ПАРОЛЬ WI-FI");
      {
        u8g2.setFont(ENOT_FONT_SMALL);
        String network = String(targetSsid);
        if (network.length() > 18) network = network.substring(0, 15) + "...";
        u8g2.drawUTF8(2, 20, (String("Сеть: ") + network).c_str());
        String maskedPassword;
        size_t passLength = strlen(inputPassword);
        for (size_t i = 0; i < min(passLength, (size_t)12); i++) maskedPassword += '*';
        u8g2.drawUTF8(2, 29, (String("Ключ: ") + maskedPassword).c_str());

        int firstRow = constrain(kbRow - 1, 0, 2);
        for (int visibleRow = 0; visibleRow < 3; visibleRow++) {
          int row = firstRow + visibleRow;
          for (int col = 0; col < 10; col++) {
            int x = 3 + col * 12;
            int y = 36 + visibleRow * 7;
            char key[2] = { KB_PAGES[kbPage][row][col], '\0' };
            if (row == kbRow && col == kbCol) u8g2.drawBox(x - 1, y - 7, 9, 9);
            u8g2.setDrawColor((row == kbRow && col == kbCol) ? 0 : 1);
            u8g2.drawUTF8(x, y, (key[0] == ' ' ? "_" : key));
            u8g2.setDrawColor(1);
          }
        }
        u8g2.drawHLine(0, 55, 128);
        u8g2.drawUTF8(2, 63, "A: выбрать  O: вход  X: отмена");
      }
      break;

    case ST_WIFI_CONNECTING:
      drawHeaderBar("WI-FI", "ПОДКЛ.");
      u8g2.setFont(ENOT_FONT_SMALL);
      u8g2.drawUTF8(4, 29, "Подключаюсь к сети:");
      {
        String network = String(targetSsid);
        if (network.length() > 19) network = network.substring(0, 16) + "...";
        u8g2.drawUTF8(4, 42, network.c_str());
      }
      u8g2.drawUTF8(4, 53, "Ожидай, до 30 секунд");
      break;

    case ST_WIFI_ERROR:
      drawHeaderBar("WI-FI", "ОШИБКА");
      u8g2.setFont(ENOT_FONT_SMALL);
#ifdef ENOTKOD_OFFLINE_SIM
      u8g2.drawUTF8(4, 31, "Wi-Fi недоступен");
      u8g2.drawUTF8(4, 44, "в офлайн-эмуляторе");
#else
      u8g2.drawUTF8(4, 31, "Не удалось подключиться");
      u8g2.drawUTF8(4, 44, "Проверь пароль и повтори");
#endif
      drawFooterHint("Возврат к вводу пароля");
      break;

    case ST_WIFI_CONNECTED_INFO:
      {
        drawHeaderBar("WI-FI ПОДКЛЮЧЕН", "ОНЛАЙН");
        String network = String(currentSsid);
        if (network.length() > 17) network = network.substring(0, 14) + "...";
        u8g2.setFont(ENOT_FONT_SMALL);
        u8g2.drawUTF8(3, 25, (String("Сеть: ") + network).c_str());
        u8g2.drawUTF8(3, 36, (String("IP: ") + ipAddressStr).c_str());
        u8g2.drawUTF8(3, 47, (String("Слоты: http://") + ipAddressStr + "/").c_str());
        u8g2.drawHLine(0, 54, 128);
        u8g2.drawUTF8(3, 62, "Открой адрес на телефоне");
      }
      break;

    case ST_MUSIC_MENU:
      {
        drawHeaderBar("МУЗЫКА");
        const char* musItems[] = { "Плеер песен", "Метроном", "Создать песню", "Назад" };
        for (int i = 0; i < 4; i++) drawMenuRow(i, menuCursor, 24 + i * 10, musItems[i], -1);
        drawScrollIndicator(menuCursor, 4);
      }
      break;

    case ST_PIANO_COMPOSER:
      {
        drawHeaderBar("СОЗДАТЬ ПЕСНЮ");
        u8g2.setFont(ENOT_FONT_LARGE);
        String noteLine = midiToLabel(pianoDraftMidi) + "  " +
          String(PIANO_DURATIONS[pianoDraftDuration]) + " мс";
        u8g2.drawUTF8(4, 27, noteLine.c_str());
        u8g2.setFont(ENOT_FONT_SMALL);
        u8g2.drawUTF8(4, 39, ("Шагов: " + String(pianoDraftSteps.size()) + "/240").c_str());
        u8g2.drawUTF8(4, 49, "U/D: нота R: длина A: нота B: пауза");
        u8g2.drawUTF8(4, 61, "START: сохранить SELECT: назад");
      }
      break;

    case ST_METRONOME:
      {
        drawHeaderBar("МЕТРОНОМ", metroRunning ? "РАБОТА" : "СТОП");
        u8g2.setFont(ENOT_FONT_LARGE);
        String bpmLine = "Темп: " + String(metroBpm) + " BPM";
        u8g2.drawUTF8(4, 27, bpmLine.c_str());
        for (int b = 0; b < 4; b++) {
          int bx = 8 + b * 24;
          if (metroRunning && metroBeat == b) u8g2.drawBox(bx, 33, 16, 12);
          else u8g2.drawFrame(bx, 33, 16, 12);
        }
        drawFooterHint("U/D:+-1 L/R:+-5", "OK:back");
      }
      break;

    case ST_CALCULATOR:
      {
        drawHeaderBar("КАЛЬКУЛЯТОР");
        u8g2.setFont(ENOT_FONT_LARGE);
        String exprDisp = (strlen(calcExpr) > 16) ? String(calcExpr + strlen(calcExpr) - 16) : String(calcExpr);
        u8g2.drawUTF8(2, 25, (exprDisp + " [ " + String(CALC_CHARS[calcCharIdx]) + " ]").c_str());
        String resLine = "= ";
        if (calcError) resLine += calcErrMsg;
        else if (calcHasResult) {
          if (fabs(calcResult - round(calcResult)) < 1e-6 && fabs(calcResult) < 1e12) resLine += String((long long)round(calcResult));
          else resLine += String(calcResult, 4);
        } else resLine += "0";
        u8g2.drawUTF8(2, 41, resLine.c_str());
        drawFooterHint("L/R:sym U:add D:del", "OK:menu");
      }
      break;

    case ST_PIANO_MODE:
      {
        drawHeaderBar("ПЛЕЕР ПЕСЕН", songPlaying ? "ИГРАЕТ" : "ПАУЗА");
        if (songsList.empty()) {
          u8g2.setFont(ENOT_FONT_LARGE);
          u8g2.drawUTF8(8, 30, "Песен пока нет.");
          u8g2.setFont(ENOT_FONT_SMALL);
          u8g2.drawUTF8(8, 43, "Добавь песни в веб-панели.");
        } else {
          int total = (int)songsList.size();
          pianoSongCursor = constrain(pianoSongCursor, 0, total - 1);
          int startIdx = constrain(pianoSongCursor - 1, 0, max(0, total - 3));
          int y = 23;
          for (int i = startIdx; i < startIdx + 3 && i < total; i++) {
            String label = String((songPlaying && activeSongIdx == i) ? "> " : "") + songsList[i].title;
            drawMenuRow(i, pianoSongCursor, y, label.c_str(), -1);
            y += 11;
          }
          drawScrollIndicator(pianoSongCursor, total);
        }
        drawFooterHint("OK: старт/стоп", "<- Назад");
      }
      break;

    default:
      drawHeaderBar(stateToName(gameState));
      u8g2.setFont(ENOT_FONT_LARGE);
      u8g2.drawUTF8(8, 31, stateToName(gameState));
      u8g2.setFont(ENOT_FONT_SMALL);
      u8g2.drawUTF8(8, 45, "Экран режима не реализован");
      drawFooterHint("Виртуальные кнопки");
      break;
  }

  u8g2.sendBuffer();
}
