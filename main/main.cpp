// Build do aplicativo com ESP-IDF (nao Arduino IDE), para habilitar o
// perfil HID de Bluetooth Classic (CONFIG_BT_HID_ENABLED), ausente do core
// Arduino. Gerado a partir de S3_OS_CYD_ESP32_D0WD_V3.ino.
#include <Arduino.h>

// Prototipos: a Arduino IDE gerava estes automaticamente; aqui nao.
void checkPowerButton();
void fullRedraw();
void runEditor(String filename);
void desktopMenu();
void settingsMenu();
void diagnosticsScreen();
void storageSettingsScreen();
void btDeviceBrowser();
void newDocumentFlow();
void flashFirmwareFromSd();
void backupDocumentsToSd();
void BLETaskCode(void *pvParameters);
String inputPrompt(String title);
String inputPrompt(String title, String initial);
void drawFileLine(int index, bool highlight);
String getNewFileName();

/*
  S3-OS Writer for CYD - ESP32-D0WD-V3 (Bluetooth-only edition)
  Target board: ESP32-2432S028R / classic ESP32-WROOM-32 (ESP32-D0WD-V3)
  Board profile: ESP32 Dev Module, DIO 40 MHz,
  Partition Scheme custom: 2 slots OTA de 1.56 MB + LittleFS interno de 832 KB.

  A distraction-free writing device: file explorer + text editor +
  Bluetooth keyboard, with firmware updates via the SD card.

  Removed relative to the original S3-OS (deliberately, not gated):
  - Lua VM, SD app launcher, "S3 Games" menu and all game scripts.
  - JPEG viewer, MJPEG player and the TJpg_Decoder dependency.
  - Wi-Fi entirely (web file manager, browser OTA, network scanning):
    on the classic ESP32 with Arduino core 3.x, Wi-Fi and Bluetooth do
    not fit together in IRAM in any combination this OS tried (Bluedroid
    dual-mode + Wi-Fi overflowed iram0_0_seg by ~468 bytes, NimBLE +
    Wi-Fi by ~724 bytes), and this build prioritizes Bluetooth (BLE +
    Classic) staying on at all times over having networking at all.
  - USB keyboard: the ESP32-D0WD-V3 has no native USB host controller;
    the board's USB port is only a CP2102/CH340 serial bridge.

  Libraries actually required: Arduino_GFX_Library (display), LittleFS, SD + SPI +
  Update (bundled with the core), plus NimBLE-Arduino ONLY when
  ENABLE_BT_CLASSIC is 0 below. Nothing else - no Wi-Fi/WebServer.

  Firmware updates go through the SD card instead of a network: export
  the compiled .bin (Sketch > Export Compiled Binary), copy it to
  /system/update.bin, and use Config > "Gravar firmware do SD".
*/
#define ENABLE_BT_CLASSIC 1

#include "esp_arduino_version.h"

// NimBLE-Arduino 2.x (new API) pairs with core 3.x; NimBLE-Arduino 1.4.x
// pairs with core 2.x. The guess below assumes the library matches the
// core. If they are crossed - e.g. NimBLE 1.4.x installed on core 3.x,
// which fails with "no matching function for call to
// 'NimBLEScan::getResults(int, bool)'" - the real fix is aligning the
// library with the core (Library Manager > NimBLE-Arduino > pick 2.x for
// core 3.x, 1.4.3 for core 2.x); as a stopgap you can hardcode this
// macro to 1 (force the 1.4 API) or 0 (force the 2.x API).
#define NIMBLE_LEGACY_API (ESP_ARDUINO_VERSION_MAJOR < 3)

#include <Arduino_GFX_Library.h>
#include <SD.h>
#include <LittleFS.h>
#include <SPI.h>
#include <stdarg.h>
#include <functional>
#include "driver/gpio.h"

#include "esp_sleep.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// Update flashes the OTA partition from any stream (SD included) - used
// only for the SD-card firmware swap now that there is no network OTA.
#include <Update.h>

#if ENABLE_BT_CLASSIC
// --- Unified HID host (BLE + Bluetooth Classic) via Bluedroid ---
#include "esp_hidh.h"
#include "esp_hid_common.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_bt_device.h"
#include "esp_gap_bt_api.h"
#include "esp_gap_ble_api.h"
#include "esp_gattc_api.h"
#include "nvs_flash.h"
#else
// --- BLE-only HID via NimBLE-Arduino ---
#include <NimBLEDevice.h>
#endif

// The standard Arduino-ESP32 package enables Classic discovery, but its
// precompiled SDK does not enable the Classic HID host profile. In that build
// esp_hidh_dev_open(..., ESP_HID_TRANSPORT_BT, ...) necessarily returns NULL.
// The included ESP-IDF project enables CONFIG_BT_HID_HOST_ENABLED and therefore
// compiles this same source with working Bluetooth Classic keyboard support.
#if ENABLE_BT_CLASSIC && defined(CONFIG_BT_HID_HOST_ENABLED) && CONFIG_BT_HID_HOST_ENABLED
#define BT_CLASSIC_HID_AVAILABLE 1
#else
#define BT_CLASSIC_HID_AVAILABLE 0
#endif

#if !defined(CONFIG_IDF_TARGET_ESP32)
#error "Este firmware foi adaptado para o ESP32 classico (ESP32-D0WD-V3/WROOM-32). Selecione 'ESP32 Dev Module'."
#endif

// --- CYD (ESP32-2432S028) PINS ---
#define TFT_BL 21
#define TFT_DC 2
#define TFT_RST GFX_NOT_DEFINED
#define TFT_CS 15
#define TFT_MOSI 13
#define TFT_CLK 14
#define TFT_MISO 12

#define SD_CS 5
#define SD_MOSI 23
#define SD_MISO 19
#define SD_SCK 18

#define TOUCH_CS 33
#define TOUCH_IRQ 36
#define TOUCH_MOSI 32
#define TOUCH_MISO 39
#define TOUCH_CLK 25

#define BUZZER_PIN 26

#define TFT_SPI_FREQUENCY 40000000UL
#define SD_SPI_FREQUENCY 10000000UL
#define TOUCH_Z_THRESHOLD 300
#define BLE_TASK_STACK 24000

// Declared at file scope, near the top: the Arduino build system generates
// forward prototypes for every function and inserts them right after the
// includes, before any type defined later in the file exists yet. A custom
// return type declared mid-file ("VKResult does not name a type") breaks
// that auto-generated prototype, so this enum has to live up here instead
// of next to the virtual-keyboard code that actually uses it.
enum VKResult { VK_NONE, VK_KEY, VK_SHIFT };

// Same reason as VKResult above: the Arduino build inserts generated
// prototypes ahead of everything, so any type used in a function
// signature has to be declared here rather than beside its code.
struct BtSeenDevice {
  char name[32];   // advertised name, or the address when there is none
  char addr[18];   // "AA:BB:CC:DD:EE:FF" - used to reconnect by address
  int8_t rssi;
  bool isBle;
  bool isHid;      // advertises the HID service (0x1812) => a keyboard
  bool named;      // had a real name, not just an address
#if ENABLE_BT_CLASSIC
  esp_bd_addr_t bda;
  esp_ble_addr_type_t bleAddrType;
#endif
};

struct BtViewRow {
  char text[42];
  int listIndex;
};


// --- RGB LED PINS (Active Low) ---
#define LED_RED 4
#define LED_GREEN 16
#define LED_BLUE 17

// --- SHARED INPUTS ---
volatile int8_t kbdY = 0;
volatile int8_t kbdX = 0;
volatile bool kbdEnter = false;
volatile bool kbdBack = false;
volatile bool kbdShift = false;
volatile char lastKey = 0;
volatile uint8_t lastRawKey = 0;
volatile uint8_t lastModifiers = 0;
volatile bool keyState[256] = { false };
volatile bool keyboardConnected = false;

// Name the CYD broadcasts, i.e. what you look for from a phone/PC.
#define BT_DEVICE_NAME "S3-OS-Writer"

// CRITICAL: initArduino() (cores/esp32/esp32-hal-misc.c) runs BEFORE setup()
// and does:
//     if (!btInUse()) esp_bt_controller_mem_release(ESP_BT_MODE_BTDM);
// handing every byte of Bluetooth controller RAM to the general heap. After
// that esp_bt_controller_init() can never succeed - it fails with
// "Erro BT: esp_bt_controller_init(&bt_cfg)" no matter what the sketch does
// later. The core ships a WEAK btInUse() returning false, overridden by a
// strong one in esp32-hal-bt.c that is only linked when a sketch calls
// btStart()/BluetoothSerial. This sketch drives the IDF Bluetooth API
// directly, so nothing pulled that object in and the memory was always
// released. Defining the strong symbol here keeps the controller RAM alive.
// (Verified by disassembling the built ELF: btInUse previously compiled to
// "movi.n a2, 0" - a plain return false; now "movi.n a2, 1".)
//
// Only for the Bluedroid path: NimBLE-Arduino already drags in
// esp32-hal-bt.c, whose own strong btInUse() returns true - defining ours
// as well there is both unnecessary and a "multiple definition" link error.
// A suposicao de que isto nao valeria no ESP-IDF estava ERRADA: com
// CONFIG_AUTOSTART_ARDUINO o componente Arduino ainda executa initArduino(),
// que continua chamando esp_bt_controller_mem_release(ESP_BT_MODE_BTDM)
// quando btInUse() e falso - e ai esp_bt_controller_init() falha com
// ESP_ERR_INVALID_STATE. Confirmado desmontando o ELF: btInUse compilava
// para "movi.n a2, 0".
extern "C" bool btInUse() { return true; }

/*
  Software XPT2046 transfer logic is adapted from XPT2046_Touchscreen.
  Copyright (c) 2015 Paul Stoffregen.

  Permission is hereby granted, free of charge, to any person obtaining a copy
  of this software and associated documentation files (the "Software"), to deal
  in the Software without restriction, including without limitation the rights
  to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
  copies of the Software, and to permit persons to whom the Software is
  furnished to do so, subject to the following conditions:

  The above copyright notice and this permission notice shall be included in
  all copies or substantial portions of the Software.

  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
  THE SOFTWARE.
*/

// The classic ESP32 has only two general-purpose hardware SPI controllers.
// TFT uses HSPI, SD uses VSPI, and touch is read with a small software-SPI
// driver so all three peripherals can remain active without bus remapping.
struct TS_Point {
  int16_t x;
  int16_t y;
  int16_t z;
  TS_Point(int16_t xValue = 0, int16_t yValue = 0, int16_t zValue = 0)
      : x(xValue), y(yValue), z(zValue) {}
};

class SoftwareXPT2046Touch {
 public:
  SoftwareXPT2046Touch(uint8_t cs, uint8_t irq, uint8_t clk, uint8_t mosi, uint8_t miso)
      : csPin(cs), irqPin(irq), clkPin(clk), mosiPin(mosi), misoPin(miso) {}

  bool begin() {
    pinMode(csPin, OUTPUT);
    pinMode(clkPin, OUTPUT);
    pinMode(mosiPin, OUTPUT);
    pinMode(misoPin, INPUT);
    pinMode(irqPin, INPUT);
    digitalWrite(csPin, HIGH);
    digitalWrite(clkPin, LOW);
    digitalWrite(mosiPin, LOW);
    // Kick the XPT2046 once with a power-down command (PD1:PD0 = 00) so it
    // enables PENIRQ. Without this the IRQ line never asserts and any
    // IRQ-gated read path stays deaf forever.
    digitalWrite(csPin, LOW);
    transfer8(0xD0);
    transfer16(0x0000);
    digitalWrite(csPin, HIGH);
    return true;
  }

  void setRotation(uint8_t value) { rotation = value & 3; }

  bool touched() {
    update();
    return zRaw >= TOUCH_Z_THRESHOLD;
  }

  TS_Point getPoint() {
    update();
    return TS_Point(xRaw, yRaw, zRaw);
  }

 private:
  uint8_t csPin;
  uint8_t irqPin;
  uint8_t clkPin;
  uint8_t mosiPin;
  uint8_t misoPin;
  uint8_t rotation = 1;
  int16_t xRaw = 0;
  int16_t yRaw = 0;
  int16_t zRaw = 0;
  uint32_t lastReadMs = 0;

  uint8_t transfer8(uint8_t value) {
    uint8_t result = 0;
    for (int bit = 7; bit >= 0; --bit) {
      digitalWrite(clkPin, LOW);
      digitalWrite(mosiPin, (value >> bit) & 0x01);
      delayMicroseconds(1);
      digitalWrite(clkPin, HIGH);
      result = (result << 1) | (digitalRead(misoPin) ? 1 : 0);
      delayMicroseconds(1);
    }
    digitalWrite(clkPin, LOW);
    return result;
  }

  uint16_t transfer16(uint16_t value) {
    uint16_t high = transfer8((uint8_t)(value >> 8));
    uint16_t low = transfer8((uint8_t)value);
    return (high << 8) | low;
  }

  static int16_t bestTwoAverage(int16_t a, int16_t b, int16_t c) {
    int16_t ab = abs(a - b);
    int16_t ac = abs(a - c);
    int16_t bc = abs(b - c);
    if (ab <= ac && ab <= bc) return (a + b) >> 1;
    if (ac <= ab && ac <= bc) return (a + c) >> 1;
    return (b + c) >> 1;
  }

  void update() {
    uint32_t now = millis();
    if (now - lastReadMs < 3) return;
    lastReadMs = now;

    // Deliberately NOT gated on the IRQ pin: pressure (Z) sampling below is
    // authoritative, works even if PENIRQ misbehaves, and the full 6-word
    // bit-banged read costs ~100us every 3ms.

    int16_t data[6] = { 0, 0, 0, 0, 0, 0 };
    digitalWrite(csPin, LOW);

    transfer8(0xB1);  // Z1
    int16_t z1 = transfer16(0xC1) >> 3;  // Z2 command while reading Z1
    int z = z1 + 4095;
    int16_t z2 = transfer16(0x91) >> 3;  // X command while reading Z2
    z -= z2;

    if (z >= TOUCH_Z_THRESHOLD) {
      transfer16(0x91);  // discard first noisy X conversion
      data[0] = transfer16(0xD1) >> 3;
      data[1] = transfer16(0x91) >> 3;
      data[2] = transfer16(0xD1) >> 3;
      data[3] = transfer16(0x91) >> 3;
    }
    data[4] = transfer16(0xD0) >> 3;  // final Y + power down
    data[5] = transfer16(0x0000) >> 3;

    digitalWrite(csPin, HIGH);

    if (z < TOUCH_Z_THRESHOLD) {
      zRaw = 0;
      return;
    }

    int16_t x = bestTwoAverage(data[0], data[2], data[4]);
    int16_t y = bestTwoAverage(data[1], data[3], data[5]);
    zRaw = (int16_t)constrain(z, 0, 4095);

    switch (rotation) {
      case 0:
        xRaw = 4095 - y;
        yRaw = x;
        break;
      case 1:
        xRaw = x;
        yRaw = y;
        break;
      case 2:
        xRaw = y;
        yRaw = 4095 - x;
        break;
      default:
        xRaw = 4095 - x;
        yRaw = 4095 - y;
        break;
    }
  }
};

// --- HARDWARE OBJECTS ---
SPIClass tftSPI(HSPI);
SPIClass sdSPI(VSPI);
SoftwareXPT2046Touch touch(TOUCH_CS, TOUCH_IRQ, TOUCH_CLK, TOUCH_MOSI, TOUCH_MISO);
Arduino_DataBus *bus = new Arduino_HWSPI(
    TFT_DC, TFT_CS, TFT_CLK, TFT_MOSI, TFT_MISO, &tftSPI, true);
Arduino_GFX *gfx = new Arduino_ILI9341(bus, TFT_RST, 1 /* rotation */);

// --- STATE ---
String currentPath = "/";
String editorBuffer = "";
int cursor = 0, fileCount = 0, displayOffset = 0;
bool inEditor = false;

enum class StoragePreference : uint8_t { AUTO = 0, INTERNAL = 1, SD = 2 };
enum class StorageBackend : uint8_t { INTERNAL = 0, SD = 1 };

static bool littleFsReady = false;
static bool littleFsWritable = false;
static bool sdMounted = false;
static bool sdWritable = false;
static uint32_t sdActiveFrequency = 0;
static StoragePreference storagePreference = StoragePreference::AUTO;
static StorageBackend activeStorage = StorageBackend::INTERNAL;
static fs::FS *documentsFS = &LittleFS;
static String lastStorageError = "";
static String lastSdError = "";
static String lastLittleFsError = "";
static uint8_t editorFontSize = 2;

#define APP_LOG_LINES 48
#define APP_LOG_LINE_LEN 96
static char appLogLines[APP_LOG_LINES][APP_LOG_LINE_LEN] = {};
static uint16_t appLogHead = 0;
static uint16_t appLogCount = 0;
static portMUX_TYPE appLogMux = portMUX_INITIALIZER_UNLOCKED;

static void appLog(const char *level, const char *tag, const char *fmt, ...) {
  char body[APP_LOG_LINE_LEN];
  va_list args;
  va_start(args, fmt);
  vsnprintf(body, sizeof(body), fmt, args);
  va_end(args);

  char line[APP_LOG_LINE_LEN];
  const char *safeLevel = level ? level : "?";
  const char *safeTag = tag ? tag : "?";

  // Limites fixos evitam -Wformat-truncation e preservam o buffer circular.
  snprintf(
      line,
      sizeof(line),
      "[%.8s][%.12s] %.68s",
      safeLevel,
      safeTag,
      body);
  Serial.println(line);

  portENTER_CRITICAL(&appLogMux);
  strncpy(appLogLines[appLogHead], line, APP_LOG_LINE_LEN - 1);
  appLogLines[appLogHead][APP_LOG_LINE_LEN - 1] = 0;
  appLogHead = (appLogHead + 1) % APP_LOG_LINES;
  if (appLogCount < APP_LOG_LINES) appLogCount++;
  portEXIT_CRITICAL(&appLogMux);
}

static String appLogAt(uint16_t logicalIndex) {
  char copy[APP_LOG_LINE_LEN] = {};
  portENTER_CRITICAL(&appLogMux);
  if (logicalIndex < appLogCount) {
    uint16_t start = (appLogHead + APP_LOG_LINES - appLogCount) % APP_LOG_LINES;
    uint16_t index = (start + logicalIndex) % APP_LOG_LINES;
    strncpy(copy, appLogLines[index], sizeof(copy) - 1);
  }
  portEXIT_CRITICAL(&appLogMux);
  return String(copy);
}

static uint16_t appLogSize() {
  uint16_t count;
  portENTER_CRITICAL(&appLogMux);
  count = appLogCount;
  portEXIT_CRITICAL(&appLogMux);
  return count;
}

static fs::FS &docFS() { return *documentsFS; }
static const char *activeStorageName() {
  return activeStorage == StorageBackend::SD ? "SD" : "INTERNO";
}

// A keyboard whose advertised name equals this connects with priority; any
// other HID keyboard (BLE service 0x1812 / Classic keyboard Class of
// Device) is also accepted automatically.
// Name of the keyboard to prefer, editable on the device (Config > "Nome do
// teclado") and persisted to /system/keyboard.txt, so it never has to be
// changed in source and reflashed. Empty = accept any HID keyboard.
char targetDeviceName[32] = "";

static void loadTargetName() {
  if (!littleFsReady) return;
  File f = LittleFS.open("/system/keyboard.txt", FILE_READ);
  if (!f) return;
  String n = f.readStringUntil('\n');
  f.close();
  n.trim();
  strncpy(targetDeviceName, n.c_str(), sizeof(targetDeviceName) - 1);
  targetDeviceName[sizeof(targetDeviceName) - 1] = 0;
  appLog("INFO", "CFG", "nome preferido do teclado=%s", targetDeviceName[0] ? targetDeviceName : "qualquer");
}

static void saveTargetName(const String &n) {
  if (!littleFsReady) return;
  if (!LittleFS.exists("/system")) LittleFS.mkdir("/system");
  LittleFS.remove("/system/keyboard.txt");
  File f = LittleFS.open("/system/keyboard.txt", FILE_WRITE);
  if (!f) return;
  f.println(n);
  f.close();
  strncpy(targetDeviceName, n.c_str(), sizeof(targetDeviceName) - 1);
  targetDeviceName[sizeof(targetDeviceName) - 1] = 0;
  appLog("INFO", "CFG", "nome preferido do teclado=%s", targetDeviceName[0] ? targetDeviceName : "qualquer");
}


// ===================== BUZZER (LEDC direto) =====================
// Arduino's tone()/noTone() drive LEDC lazily, so a noTone() (or a tone()
// racing the internal tone task) on a channel that was never configured
// logs "E ledc: ledc_get_duty(): LEDC is not initialized". Owning one LEDC
// channel explicitly keeps the buzzer predictable and the log clean.
#define BUZZER_LEDC_CH 0

static void buzzerBegin() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttachChannel(BUZZER_PIN, 1000, 8, BUZZER_LEDC_CH);
  ledcWrite(BUZZER_PIN, 0);
#else
  ledcSetup(BUZZER_LEDC_CH, 1000, 8);
  ledcAttachPin(BUZZER_PIN, BUZZER_LEDC_CH);
  ledcWrite(BUZZER_LEDC_CH, 0);
#endif
}

static void buzzerOff() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcWriteTone(BUZZER_PIN, 0);
#else
  ledcWriteTone(BUZZER_LEDC_CH, 0);
#endif
}

// Short, non-blocking-ish beep: LEDC keeps playing on its own, so this only
// costs the caller `ms` when it actually wants to wait for the tone.
static void beep(uint32_t freq, uint32_t ms) {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcWriteTone(BUZZER_PIN, freq);
#else
  ledcWriteTone(BUZZER_LEDC_CH, freq);
#endif
  if (ms) {
    delay(ms);
    buzzerOff();
  }
}

// ===================== POWER & LED LOGIC =====================

void checkPowerButton() {
  if (digitalRead(0) == LOW) {
    delay(200);
    gfx->setTextSize(2);
    gfx->fillScreen(0x0000);
    gfx->setTextColor(0x07E0);
    gfx->setCursor(80, 110);
    gfx->println("SHUTTING DOWN...");
    buzzerOff();
    digitalWrite(BUZZER_PIN, LOW);
    digitalWrite(LED_GREEN, HIGH);
    digitalWrite(LED_RED, LOW);
    delay(1000);
    digitalWrite(TFT_BL, LOW);
    gfx->displayOff();
    gpio_hold_en((gpio_num_t)LED_RED);
    gpio_hold_en((gpio_num_t)LED_GREEN);
    gpio_deep_sleep_hold_en();

    // GPIO0 is also the wake source. Enter sleep only after the button is
    // released, otherwise a LOW-level wake would restart the board at once.
    while (digitalRead(0) == LOW) delay(10);
    delay(50);
    esp_sleep_enable_ext0_wakeup(GPIO_NUM_0, 0);
    esp_deep_sleep_start();
  }
}

// ===================== EXPLORER DRAWING =====================
static bool explorerEntryVisible(const String &name) {
  String lower = name;
  lower.toLowerCase();
  if (lower.endsWith(".tmp") || lower.endsWith(".bak")) return false;
  int slash = lower.lastIndexOf('/');
  String base = slash >= 0 ? lower.substring(slash + 1) : lower;
  if (base.startsWith(".__s3os")) return false;
  if (base == "system") return false;
  return true;
}

static int visibleEntryCount(const String &path) {
  int count = 0;
  File root = docFS().open(path);
  if (!root || !root.isDirectory()) {
    if (root) root.close();
    return 0;
  }
  File entry = root.openNextFile();
  while (entry) {
    if (explorerEntryVisible(entry.name())) count++;
    entry.close();
    entry = root.openNextFile();
  }
  root.close();
  return count;
}

static File visibleEntryAt(const String &path, int visibleIndex) {
  File root = docFS().open(path);
  if (!root || !root.isDirectory()) {
    if (root) root.close();
    return File();
  }
  int current = 0;
  File entry = root.openNextFile();
  while (entry) {
    if (explorerEntryVisible(entry.name())) {
      if (current == visibleIndex) {
        root.close();
        return entry;
      }
      current++;
    }
    entry.close();
    entry = root.openNextFile();
  }
  root.close();
  return File();
}

void drawFileLine(int index, bool highlight) {
  int y = 45 + (index * 24);
  File entry = visibleEntryAt(currentPath, displayOffset + index);
  if (!entry) return;
  gfx->fillRect(0, y, 320, 24, highlight ? 0x07E0 : 0x0000);
  gfx->setCursor(10, y + 4);
  gfx->setTextColor(highlight ? 0x0000 : (entry.isDirectory() ? 0x5DFF : 0xFFFF));
  gfx->setTextSize(2);
  String name = entry.name();
  int slash = name.lastIndexOf('/');
  if (slash >= 0) name = name.substring(slash + 1);
  if (name.length() > 21) name = name.substring(0, 18) + "...";
  gfx->printf("%s %s", entry.isDirectory() ? "[DIR]" : "     ", name.c_str());
  entry.close();
}

// Visible, labeled touch buttons for navigation - the explorer previously
// relied entirely on swipe gestures or a physical keyboard, with no
// discoverable on-screen controls at all.
// Five list rows leave room for two fully labelled touch toolbars.  The old
// build displayed keyboard shortcuts in tiny text but provided no touch
// controls for creating, renaming or deleting files.
#define EXPLORER_ROWS 5
#define ACTION_BAR_Y (45 + EXPLORER_ROWS * 24)
#define ACTION_BAR_H 36
#define NAV_BAR_Y (ACTION_BAR_Y + ACTION_BAR_H)

enum ExplorerAction : uint8_t {
  EXPLORER_ACTION_NONE = 0,
  EXPLORER_ACTION_NEW_FILE,
  EXPLORER_ACTION_NEW_FOLDER,
  EXPLORER_ACTION_RENAME,
  EXPLORER_ACTION_DELETE
};
static volatile ExplorerAction pendingExplorerAction = EXPLORER_ACTION_NONE;
static String explorerStatus = "";
static uint16_t explorerStatusColor = 0xFFFF;
static unsigned long explorerStatusUntil = 0;

static void setExplorerStatus(const String &message, uint16_t color = 0xFFFF,
                              uint32_t durationMs = 2500) {
  explorerStatus = message;
  explorerStatusColor = color;
  explorerStatusUntil = millis() + durationMs;
}

static void drawActionBar() {
  const int btnW = 320 / 4;
  const char *labels[4] = { "NOVO", "PASTA", "RENOMEAR", "EXCLUIR" };
  const uint16_t colors[4] = { 0x07FF, 0xFFE0, 0xFD20, 0xF800 };
  for (int i = 0; i < 4; i++) {
    const int x = i * btnW;
    gfx->fillRect(x, ACTION_BAR_Y, btnW - 1, ACTION_BAR_H - 1, 0x2104);
    gfx->drawRect(x, ACTION_BAR_Y, btnW - 1, ACTION_BAR_H - 1, colors[i]);
    gfx->setTextSize(1);
    gfx->setTextColor(colors[i]);
    int textW = (int)strlen(labels[i]) * 6;
    gfx->setCursor(x + max(3, (btnW - textW) / 2), ACTION_BAR_Y + 14);
    gfx->print(labels[i]);
  }
}

static bool handleActionBarTouch(int tx, int ty) {
  if (ty < ACTION_BAR_Y || ty >= NAV_BAR_Y) return false;
  int zone = constrain(tx / (320 / 4), 0, 3);
  pendingExplorerAction = static_cast<ExplorerAction>(zone + 1);
  return true;
}

static void drawNavBar() {
  int barH = 240 - NAV_BAR_Y;
  int btnW = 320 / 4;
  const char *labels[4] = { "CIMA", "BAIXO", "ABRIR", "VOLTAR" };
  uint16_t colors[4] = { 0x39E7, 0x39E7, 0x07E0, 0xF800 };
  for (int i = 0; i < 4; i++) {
    int x = i * btnW;
    gfx->fillRect(x, NAV_BAR_Y, btnW - 1, barH, 0x2104);
    gfx->drawRect(x, NAV_BAR_Y, btnW - 1, barH, colors[i]);
    gfx->setTextSize(1);
    gfx->setTextColor(colors[i]);
    int textW = (int)strlen(labels[i]) * 6;
    gfx->setCursor(x + max(3, (btnW - textW) / 2), NAV_BAR_Y + max(3, barH / 2 - 4));
    gfx->print(labels[i]);
  }
}

// Returns true if the tap landed on the nav bar (and was handled).
static bool handleNavBarTouch(int tx, int ty) {
  if (ty < NAV_BAR_Y) return false;
  int zone = constrain(tx / (320 / 4), 0, 3);
  switch (zone) {
    case 0: kbdY = -1; break;
    case 1: kbdY = 1; break;
    case 2: kbdEnter = true; break;
    default: kbdBack = true; break;
  }
  return true;
}

void fullRedraw() {
  gfx->fillScreen(0x0000);
  gfx->setTextColor(0x07E0);
  gfx->setTextSize(2);
  gfx->setCursor(10, 5);
  gfx->printf("%s: ", activeStorageName());
  gfx->println(currentPath);
  gfx->setCursor(10, 25);
  gfx->setTextSize(1);
  if (millis() < explorerStatusUntil && explorerStatus.length()) {
    gfx->setTextColor(explorerStatusColor);
    String status = explorerStatus;
    if (status.length() > 48) status = status.substring(0, 48);
    gfx->println(status);
  } else {
    gfx->setTextColor(0xFFFF);
    gfx->println("Toque nos comandos abaixo ou use N/M/R/D");
  }
  gfx->drawFastHLine(0, 40, 320, 0x07E0);
  fileCount = visibleEntryCount(currentPath);
  if (fileCount <= 0) {
    cursor = 0;
    displayOffset = 0;
  } else {
    cursor = constrain(cursor, 0, fileCount - 1);
    displayOffset = constrain(displayOffset, 0, max(0, fileCount - EXPLORER_ROWS));
  }
  for (int i = 0; i < EXPLORER_ROWS; i++) {
    if (i + displayOffset < fileCount) drawFileLine(i, (i + displayOffset == cursor));
  }
  drawActionBar();
  drawNavBar();
}

// ===================== ON-SCREEN VIRTUAL KEYBOARD =====================
// Lets the whole OS work by touch alone when no physical/BLE keyboard is
// connected. Every key press is injected into the SAME lastRawKey/lastKey
// globals a real HID keystroke would set, so every existing consumer
// (inputPrompt, runEditor, the file explorer shortcuts) needs no separate
// touch-handling path - it already polls lastRawKey.
struct VKey {
  uint8_t col;      // starting column (0-9)
  uint8_t colspan;  // width in columns
  char ch;          // lowercase char for normal keys, 0 for specials
  uint8_t special;  // 0=char 1=shift 2=backspace 3=space 4=enter 5=esc
};

static const VKey vkRow0[] = {
  { 0, 1, '1', 0 }, { 1, 1, '2', 0 }, { 2, 1, '3', 0 }, { 3, 1, '4', 0 }, { 4, 1, '5', 0 },
  { 5, 1, '6', 0 }, { 6, 1, '7', 0 }, { 7, 1, '8', 0 }, { 8, 1, '9', 0 }, { 9, 1, '0', 0 },
};
static const VKey vkRow1[] = {
  { 0, 1, 'q', 0 }, { 1, 1, 'w', 0 }, { 2, 1, 'e', 0 }, { 3, 1, 'r', 0 }, { 4, 1, 't', 0 },
  { 5, 1, 'y', 0 }, { 6, 1, 'u', 0 }, { 7, 1, 'i', 0 }, { 8, 1, 'o', 0 }, { 9, 1, 'p', 0 },
};
static const VKey vkRow2[] = {
  { 0, 1, 'a', 0 }, { 1, 1, 's', 0 }, { 2, 1, 'd', 0 }, { 3, 1, 'f', 0 }, { 4, 1, 'g', 0 },
  { 5, 1, 'h', 0 }, { 6, 1, 'j', 0 }, { 7, 1, 'k', 0 }, { 8, 1, 'l', 0 }, { 9, 1, 0, 2 },
};
static const VKey vkRow3[] = {
  { 0, 2, 0, 1 }, { 2, 1, 'z', 0 }, { 3, 1, 'x', 0 }, { 4, 1, 'c', 0 }, { 5, 1, 'v', 0 },
  { 6, 1, 'b', 0 }, { 7, 1, 'n', 0 }, { 8, 1, 'm', 0 }, { 9, 1, '.', 0 },
};
static const VKey vkRow4[] = {
  { 0, 5, ' ', 3 }, { 5, 2, 0, 4 }, { 7, 3, 0, 5 },
};
static const VKey *vkRows[5] = { vkRow0, vkRow1, vkRow2, vkRow3, vkRow4 };
static const int vkRowLen[5] = { 10, 10, 10, 9, 3 };

// 5 rows * 28px = 140px, leaving 100px (33..VK_TOP) for text - versus the
// original 40px rows, which left only ~7px of text visible while typing.
#define VK_TOP 100
#define VK_ROWH 28
#define VK_COLW 32

static void drawVirtualKeyboard(bool shift) {
  gfx->fillRect(0, VK_TOP, 320, 240 - VK_TOP, 0x0000);
  for (int r = 0; r < 5; r++) {
    const VKey *row = vkRows[r];
    int y = VK_TOP + r * VK_ROWH;
    for (int i = 0; i < vkRowLen[r]; i++) {
      const VKey &k = row[i];
      int x = k.col * VK_COLW;
      int w = k.colspan * VK_COLW - 2;
      int h = VK_ROWH - 2;
      gfx->fillRect(x, y, w, h, k.special == 4 ? 0x0400 : (k.special == 5 ? 0x4000 : 0x2104));
      gfx->drawRect(x, y, w, h, 0x4208);
      gfx->setTextSize(2);
      gfx->setTextColor(0xFFFF);
      char label[6] = { 0 };
      if (k.special == 1) strcpy(label, shift ? "SHF*" : "SHF");
      else if (k.special == 2) strcpy(label, "DEL");
      else if (k.special == 3) strcpy(label, "SPACE");
      else if (k.special == 4) strcpy(label, "OK");
      else if (k.special == 5) strcpy(label, "ESC");
      else {
        label[0] = shift ? (char)toupper(k.ch) : k.ch;
      }
      int lx = x + (w - (int)strlen(label) * 12) / 2;
      if (lx < x + 2) lx = x + 2;
      gfx->setCursor(lx, y + 8);
      gfx->print(label);
    }
  }
}

// Injects the tapped key into lastRawKey/lastKey (same globals a physical
// HID keystroke would set) and reports whether the caller needs to redraw
// the keyboard (only true on SHIFT, since its own label changes).
static VKResult handleVirtualKeyboardTouch(int tx, int ty, bool &shift) {
  if (ty < VK_TOP || tx < 0 || tx >= 320) return VK_NONE;
  int rowIndex = (ty - VK_TOP) / VK_ROWH;
  if (rowIndex < 0 || rowIndex >= 5) return VK_NONE;
  const VKey *row = vkRows[rowIndex];
  int col = tx / VK_COLW;
  for (int i = 0; i < vkRowLen[rowIndex]; i++) {
    const VKey &k = row[i];
    if (col >= k.col && col < k.col + k.colspan) {
      switch (k.special) {
        case 1:
          shift = !shift;
          return VK_SHIFT;
        case 2:
          lastRawKey = 0x2A;
          lastKey = 0;
          return VK_KEY;
        case 3:
          lastRawKey = 0xFF;
          lastKey = ' ';
          return VK_KEY;
        case 4:
          lastRawKey = 0x28;
          lastKey = '\n';
          return VK_KEY;
        case 5:
          lastRawKey = 0x29;
          lastKey = 0;
          return VK_KEY;
        default:
          lastRawKey = 0xFF;
          lastKey = shift ? (char)toupper(k.ch) : k.ch;
          return VK_KEY;
      }
    }
  }
  return VK_NONE;
}

// ===================== INPUT PROMPT =====================
String inputPrompt(String title) {
  return inputPrompt(title, "");
}

String inputPrompt(String title, String initial) {
  String input = initial;
  bool shift = false;
  gfx->fillRect(0, 0, 320, VK_TOP, 0x18C3);
  gfx->setTextSize(1);
  gfx->setTextColor(0xFFE0);
  gfx->setCursor(4, 2);
  gfx->print(title);
  drawVirtualKeyboard(shift);
  while (true) {
    checkPowerButton();
    gfx->fillRect(0, 16, 320, VK_TOP - 16, 0x18C3);
    gfx->setCursor(4, 18);
    gfx->setTextSize(2);
    gfx->setTextColor(0xFFFF);
    gfx->print(input + "_");

    if (touch.touched()) {
      TS_Point p = touch.getPoint();
      int tx = map(p.x, 200, 3700, 0, 320);
      int ty = map(p.y, 240, 3800, 0, 240);
      if (handleVirtualKeyboardTouch(tx, ty, shift) == VK_SHIFT) drawVirtualKeyboard(shift);
      delay(180);
    }

    if (lastRawKey != 0) {
      uint8_t rk = lastRawKey;
      char c = lastKey;
      lastRawKey = 0;
      lastKey = 0;
      if (rk == 0x28) {
        // Enter is also exposed globally as kbdEnter by the HID parser.  A
        // prompt must consume it completely; otherwise the file explorer
        // receives the same Enter after the prompt closes and opens the
        // currently selected file.  This was the reason "Nova pasta" could
        // unexpectedly launch the editor.
        kbdEnter = false;
        kbdBack = false;
        return input;
      }
      if (rk == 0x29) {
        kbdEnter = false;
        kbdBack = false;
        return "";
      }
      if (rk == 0x2A && input.length() > 0) input.remove(input.length() - 1);
      else if (c >= 32 && c <= 126 && input.length() < 40) input += c;
    }
    delay(10);
  }
}

// ===================== HID KEYCODE TRANSLATION =====================
char hidToAscii(uint8_t key, uint8_t mod) {
  bool shift = (mod & 0x02) || (mod & 0x20);
  if (key >= 0x04 && key <= 0x1D) return (shift ? 'A' : 'a') + (key - 0x04);
  if (key >= 0x1E && key <= 0x27) {
    if (!shift) {
      if (key == 0x27) return '0';
      return '1' + (key - 0x1E);
    } else {
      const char shiftNumbers[] = "!@#$%^&*()";
      return shiftNumbers[key - 0x1E];
    }
  }
  if (key == 0x2C) return ' ';
  if (key == 0x28) return '\n';
  if (key == 0x2D) return (shift ? '_' : '-');
  if (key == 0x2E) return (shift ? '+' : '=');
  if (key == 0x33) return (shift ? ':' : ';');
  if (key == 0x34) return (shift ? '"' : '\'');
  if (key == 0x36) return (shift ? '<' : ',');
  if (key == 0x37) return (shift ? '>' : '.');
  if (key == 0x38) return (shift ? '?' : '/');
  return 0;
}

static void clearKeyboardState() {
  for (int i = 0; i < 256; ++i) keyState[i] = false;
  kbdY = 0;
  kbdX = 0;
  kbdEnter = false;
  kbdBack = false;
  kbdShift = false;
  lastKey = 0;
  lastRawKey = 0;
  lastModifiers = 0;
}

// Shared by both transports: normalizes BLE and Bluetooth Classic keyboard
// input reports into the boot-keyboard byte layout (modifier, reserved, six
// keycodes). Some devices prepend a Report ID byte, producing a 9-byte
// packet instead of 8; shorter reports are mice/consumer-control, ignored.
static void processKeyboardReport(const uint8_t *data, size_t length) {
  if (length < 8) return;
  size_t offset = (length == 9) ? 1 : 0;
  if (length < offset + 8) return;

  uint8_t mod = data[offset];
  lastModifiers = mod;
  kbdShift = (mod & 0x02) || (mod & 0x20);
  for (int i = 0; i < 256; ++i) keyState[i] = false;

  bool hasKey = false;
  uint8_t newestKey = 0;
  for (size_t i = offset + 2; i < offset + 8; ++i) {
    uint8_t code = data[i];
    if (code != 0) {
      keyState[code] = true;
      newestKey = code;
      hasKey = true;
    }
  }

  if (!hasKey) {
    kbdY = 0;
    kbdX = 0;
    kbdEnter = false;
    kbdBack = false;
    lastRawKey = 0;
    lastKey = 0;
    lastModifiers = 0;
    return;
  }

  lastRawKey = newestKey;
  if (keyState[0x1A] || keyState[0x52]) kbdY = -1;  // W / Up
  if (keyState[0x16] || keyState[0x51]) kbdY = 1;   // S / Down
  if (keyState[0x04] || keyState[0x50]) kbdX = -1;  // A / Left
  if (keyState[0x07] || keyState[0x4F]) kbdX = 1;   // D / Right
  if (keyState[0x28]) kbdEnter = true;
  if (keyState[0x2A]) kbdBack = true;
  lastKey = hidToAscii(lastRawKey, mod);
}

// ===================== NEARBY BLUETOOTH DEVICE LIST (Config > Bluetooth) =====================
// Populated continuously by whichever scanning path is compiled in below, so
// Bluetooth stays visible and searchable from the UI instead of only ever
// silently auto-connecting to a keyboard in the background.
// With a crowded radio environment this list fills instantly - a real scan
// picked up 200+ advertisers - so capacity alone is not enough: what matters
// is that a keyboard is never crowded out by anonymous beacons. Entries are
// therefore ranked (HID > named > anonymous) and, once full, only the least
// interesting entry is evicted.
#define BT_MAX_SEEN 40
static BtSeenDevice btSeenList[BT_MAX_SEEN];
static volatile int btSeenCount = 0;
static SemaphoreHandle_t btSeenMutex = nullptr;
// Bumped whenever the list content changes, so the UI can redraw only then
// instead of repainting every cycle (which is what made the screen flicker).
static volatile uint32_t btSeenRevision = 0;

static char btStatus[48] = "Iniciando Bluetooth...";
static volatile bool btRadioFailed = false;
// Counts EVERY advertisement/inquiry result the radio reports, before any
// filtering: 0 means the radio hears nothing, climbing means it works.
static volatile uint32_t btRawSeen = 0;
// How many distinct advertisers actually carried a name. If this stays 0
// while btRawSeen climbs into the hundreds, the radio is working and the
// devices around genuinely broadcast no name - which is normal for beacons
// and for keyboards that are not in pairing mode.
static volatile uint32_t btNamedSeen = 0;
// A tap in the browser cannot open a NimBLE connection directly: NimBLE
// client work must happen on its own task. The UI parks the address here
// and BLETaskCode picks it up on its next pass.
[[maybe_unused]] static char btConnectRequest[18] = {0};
static void btSetStatus(const char *s) {
  strncpy(btStatus, s, sizeof(btStatus) - 1);
  btStatus[sizeof(btStatus) - 1] = 0;
}

static void btSeenReset() {
  if (!btSeenMutex) btSeenMutex = xSemaphoreCreateMutex();
  xSemaphoreTake(btSeenMutex, portMAX_DELAY);
  btSeenCount = 0;
  btSeenRevision = btSeenRevision + 1;
  xSemaphoreGive(btSeenMutex);
}

static int btRank(const BtSeenDevice &d) {
  if (d.isHid) return 2;
  if (d.named) return 1;
  return 0;
}

// Core insert/update shared by both backends. Caller holds no lock.
static void btSeenStore(const char *addrText, const char *name, int rssi,
                        bool isBle, bool isHid) {
  if (!btSeenMutex || !addrText) return;
  bool named = (name && name[0]);
  xSemaphoreTake(btSeenMutex, portMAX_DELAY);

  int idx = -1;
  for (int i = 0; i < btSeenCount; i++) {
    if (strncmp(btSeenList[i].addr, addrText, sizeof(btSeenList[i].addr)) == 0) {
      idx = i;
      break;
    }
  }
  if (idx < 0) {
    if (btSeenCount < BT_MAX_SEEN) {
      idx = btSeenCount;
      btSeenCount = btSeenCount + 1;
    } else {
      // Full: evict the least interesting entry, but never demote a
      // keyboard/named device for an anonymous beacon.
      int incoming = isHid ? 2 : (named ? 1 : 0);
      int worst = -1, worstRank = 99, worstRssi = 127;
      for (int i = 0; i < btSeenCount; i++) {
        int r = btRank(btSeenList[i]);
        if (r < worstRank || (r == worstRank && btSeenList[i].rssi < worstRssi)) {
          worst = i; worstRank = r; worstRssi = btSeenList[i].rssi;
        }
      }
      if (worst >= 0 && worstRank < incoming) idx = worst;
    }
  }

  if (idx >= 0) {
    BtSeenDevice &d = btSeenList[idx];
    bool changed = (strncmp(d.addr, addrText, sizeof(d.addr)) != 0) ||
                   (d.isHid != isHid) || (named && !d.named);
    strncpy(d.addr, addrText, sizeof(d.addr) - 1);
    d.addr[sizeof(d.addr) - 1] = 0;
    if (named || !d.named) {
      strncpy(d.name, named ? name : addrText, sizeof(d.name) - 1);
      d.name[sizeof(d.name) - 1] = 0;
    }
    d.rssi = (int8_t)rssi;
    d.isBle = isBle;
    d.isHid = d.isHid || isHid;
    if (named && !d.named) {
      btNamedSeen = btNamedSeen + 1;
      Serial.printf("[ADV] %s  nome=\"%s\"  rssi=%d  hid=%d\n",
                    addrText, name, rssi, isHid ? 1 : 0);
    }
    d.named = d.named || named;
    if (changed) btSeenRevision = btSeenRevision + 1;
  }
  xSemaphoreGive(btSeenMutex);
}

#if ENABLE_BT_CLASSIC
static void btSeenUpsert(const esp_bd_addr_t bda, const char *name, int rssi,
                         bool isBle, esp_ble_addr_type_t addrType, bool isHid = false) {
  char addrText[18];
  snprintf(addrText, sizeof(addrText), "%02X:%02X:%02X:%02X:%02X:%02X",
           bda[0], bda[1], bda[2], bda[3], bda[4], bda[5]);
  btSeenStore(addrText, name, rssi, isBle, isHid);
  // Keep the binary address alongside, for esp_hidh_dev_open().
  if (!btSeenMutex) return;
  xSemaphoreTake(btSeenMutex, portMAX_DELAY);
  for (int i = 0; i < btSeenCount; i++) {
    if (strncmp(btSeenList[i].addr, addrText, sizeof(btSeenList[i].addr)) == 0) {
      memcpy(btSeenList[i].bda, bda, sizeof(esp_bd_addr_t));
      btSeenList[i].bleAddrType = addrType;
      break;
    }
  }
  xSemaphoreGive(btSeenMutex);
}
#else
static void btSeenUpsert(const char *addrText, const char *name, int rssi,
                         bool isBle, bool isHid = false) {
  btSeenStore(addrText, name, rssi, isBle, isHid);
}
#endif

// Touch buttons for the Bluetooth screen. Without these the screen could
// only be left with a physical BACK key - which is exactly the key you do
// not have when you are still trying to pair a keyboard.
#define BTBAR_Y 212
[[maybe_unused]] static void drawBtButtons() {
  gfx->fillRect(0, BTBAR_Y, 160, 28, 0x2104);
  gfx->drawRect(0, BTBAR_Y, 160, 28, 0x07E0);
  gfx->setTextSize(2);
  gfx->setTextColor(0x07E0);
  gfx->setCursor(22, BTBAR_Y + 7);
  gfx->print("BUSCAR");

  gfx->fillRect(160, BTBAR_Y, 160, 28, 0x2104);
  gfx->drawRect(160, BTBAR_Y, 160, 28, 0xF800);
  gfx->setTextColor(0xF800);
  gfx->setCursor(190, BTBAR_Y + 7);
  gfx->print("VOLTAR");
  gfx->setTextSize(1);
}

#if ENABLE_BT_CLASSIC
// ===================== UNIFIED BLE + BLUETOOTH CLASSIC HID HOST =====================
// Both keyboard transports go through esp_hidh (Bluedroid). Discovery uses
// the raw Bluedroid GAP APIs (esp_ble_gap_* / esp_bt_gap_*) - the
// esp_hid_scan() helper seen in esp-idf examples is example-only glue code,
// not a component API, and does not exist in Arduino builds.
static esp_hidh_dev_t *hidDevice = nullptr;

static volatile bool bleScanActive = false;
static volatile bool btDiscoveryActive = false;
static volatile bool btConnecting = false;

// Manual connection requests are consumed by the Bluetooth task. Previously
// the UI called esp_hidh_dev_open() while BLE/Classic discovery was still
// running, which frequently returned a handle but failed asynchronously.
static portMUX_TYPE btRequestMux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool btManualConnectPending = false;
static esp_bd_addr_t btManualBda = { 0 };
static bool btManualIsBle = true;
static esp_ble_addr_type_t btManualAddrType = BLE_ADDR_TYPE_PUBLIC;

static void btShowPairingCode(uint32_t code) {
  char msg[48];
  snprintf(msg, sizeof(msg), "Digite %06lu no teclado + Enter", (unsigned long)code);
  btSetStatus(msg);
  Serial.printf("[BT] PAREAMENTO: digite %06lu no teclado e pressione Enter\n",
                (unsigned long)code);
}

static bool btQueueManualConnection(const esp_bd_addr_t bda, bool isBle,
                                    esp_ble_addr_type_t addrType) {
  bool accepted = false;
  portENTER_CRITICAL(&btRequestMux);
  // Set btConnecting at queue time, not only when esp_hidh_dev_open() runs.
  // This closes the race in which a scan callback restarted discovery after
  // the user tapped a device but before the Bluetooth task consumed it.
  if (!keyboardConnected && !btConnecting && !btManualConnectPending) {
    memcpy(btManualBda, bda, sizeof(esp_bd_addr_t));
    btManualIsBle = isBle;
    btManualAddrType = addrType;
    btManualConnectPending = true;
    btConnecting = true;
    accepted = true;
  }
  portEXIT_CRITICAL(&btRequestMux);
  if (accepted) btSetStatus("Conexao solicitada...");
  return accepted;
}

static bool btHasManualConnection() {
  bool pending;
  portENTER_CRITICAL(&btRequestMux);
  pending = btManualConnectPending;
  portEXIT_CRITICAL(&btRequestMux);
  return pending;
}

static bool btTakeManualConnection(esp_bd_addr_t bda, bool *isBle,
                                   esp_ble_addr_type_t *addrType) {
  bool pending;
  portENTER_CRITICAL(&btRequestMux);
  pending = btManualConnectPending;
  if (pending) {
    memcpy(bda, btManualBda, sizeof(esp_bd_addr_t));
    *isBle = btManualIsBle;
    *addrType = btManualAddrType;
    btManualConnectPending = false;
  }
  portEXIT_CRITICAL(&btRequestMux);
  return pending;
}

static void hidhCallback(void *handler_args, esp_event_base_t base, int32_t id, void *event_data) {
  (void)handler_args;
  (void)base;
  esp_hidh_event_t event = (esp_hidh_event_t)id;
  esp_hidh_event_data_t *param = (esp_hidh_event_data_t *)event_data;

  switch (event) {
    case ESP_HIDH_OPEN_EVENT: {
      btConnecting = false;
      if (param->open.status == ESP_OK) {
        hidDevice = param->open.dev;
        keyboardConnected = true;
        btSetStatus("Teclado conectado");
        appLog("OK", "BT", "HID conectado: %s", esp_hidh_dev_name_get(param->open.dev));
        // Several inexpensive Classic keyboards advertise a Report-ID map
        // but transmit the standard 8-byte boot report without the ID. In
        // REPORT mode ESP-IDF then logs "data not include report id" and
        // drops keys such as TAB. Force Classic keyboards to BOOT protocol,
        // whose fixed report is exactly what processKeyboardReport expects.
        if (esp_hidh_dev_transport_get(param->open.dev) == ESP_HID_TRANSPORT_BT &&
            (esp_hidh_dev_usage_get(param->open.dev) & ESP_HID_USAGE_KEYBOARD)) {
          esp_err_t protocolErr = esp_hidh_dev_set_protocol(
              param->open.dev, ESP_HID_PROTOCOL_MODE_BOOT);
          appLog(protocolErr == ESP_OK ? "OK" : "ERRO", "BT", "protocolo Classic BOOT: %s (%d)",
                 esp_err_to_name(protocolErr), (int)protocolErr);
        }
      } else {
        keyboardConnected = false;
        hidDevice = nullptr;
        char msg[48];
        snprintf(msg, sizeof(msg), "Falha HID: %d", (int)param->open.status);
        btSetStatus(msg);
        Serial.printf("[BT] OPEN falhou: %d (%s)\n", (int)param->open.status,
                      esp_err_to_name(param->open.status));
      }
      break;
    }
    case ESP_HIDH_INPUT_EVENT: {
      // Ignore mouse/media reports. A few composite devices emit 8-byte
      // non-keyboard packets that the old code interpreted as key presses.
      if ((param->input.usage & ESP_HID_USAGE_KEYBOARD) != 0) {
        processKeyboardReport(param->input.data, param->input.length);
      }
      break;
    }
    case ESP_HIDH_CLOSE_EVENT: {
      keyboardConnected = false;
      btConnecting = false;
      clearKeyboardState();
      hidDevice = nullptr;
      // Required by esp_hidh: the device object is released only after CLOSE.
      if (param->close.dev) esp_hidh_dev_free(param->close.dev);
      btSetStatus("Teclado desconectado");
      appLog("INFO", "BT", "HID desconectado");
      break;
    }
    default:
      break;
  }
}

static void bleGapCallback(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param) {
  switch (event) {
    case ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT:
      if (!btConnecting && !btManualConnectPending) esp_ble_gap_start_scanning(5);
      break;
    case ESP_GAP_BLE_SCAN_START_COMPLETE_EVT:
      if (param->scan_start_cmpl.status != ESP_BT_STATUS_SUCCESS) {
        Serial.printf("[BT] scan BLE NAO iniciou: status %d\n",
                      (int)param->scan_start_cmpl.status);
        btSetStatus("Scan BLE recusado pelo radio");
        bleScanActive = false;
      } else {
        bleScanActive = true;
      }
      break;
    case ESP_GAP_BLE_SCAN_RESULT_EVT: {
      // A finished scan window reports itself through this same event.
      if (param->scan_rst.search_evt == ESP_GAP_SEARCH_INQ_CMPL_EVT) {
        bleScanActive = false;
        break;
      }
      if (param->scan_rst.search_evt == ESP_GAP_SEARCH_INQ_RES_EVT) {
        btRawSeen = btRawSeen + 1;
        uint8_t nameLen = 0;
        uint8_t *nameData = esp_ble_resolve_adv_data(param->scan_rst.ble_adv,
                                                      ESP_BLE_AD_TYPE_NAME_CMPL, &nameLen);
        if (!nameData) {
          nameData = esp_ble_resolve_adv_data(param->scan_rst.ble_adv,
                                               ESP_BLE_AD_TYPE_NAME_SHORT, &nameLen);
        }
        // Record every advertiser, named or not - this list is the user's
        // only window into whether the radio is actually hearing anything.
        String seenName;
        if (nameData && nameLen > 0) seenName = String((const char *)nameData, nameLen);

        // Detect the HID service up front so the list can rank keyboards
        // above the sea of anonymous beacons.
        bool advertisesHid = false;
        {
          uint8_t sLen = 0;
          uint8_t *sv = esp_ble_resolve_adv_data(param->scan_rst.ble_adv,
                                                  ESP_BLE_AD_TYPE_16SRV_CMPL, &sLen);
          if (!sv) sv = esp_ble_resolve_adv_data(param->scan_rst.ble_adv,
                                                  ESP_BLE_AD_TYPE_16SRV_PART, &sLen);
          for (int k = 0; sv && k + 1 < sLen; k += 2) {
            if (sv[k] == 0x12 && sv[k + 1] == 0x18) { advertisesHid = true; break; }
          }
          // Some keyboards advertise only the standard HID appearance in
          // their first packet and expose service 0x1812 after connecting.
          uint8_t appearanceLen = 0;
          uint8_t *appearanceData = esp_ble_resolve_adv_data(
              param->scan_rst.ble_adv, ESP_BLE_AD_TYPE_APPEARANCE, &appearanceLen);
          if (appearanceData && appearanceLen >= 2) {
            uint16_t appearance = appearanceData[0] | (appearanceData[1] << 8);
            if ((esp_hid_usage_from_appearance(appearance) & ESP_HID_USAGE_KEYBOARD) != 0) {
              advertisesHid = true;
            }
          }
        }
        btSeenUpsert(param->scan_rst.bda, seenName.c_str(), param->scan_rst.rssi,
                     true, param->scan_rst.ble_addr_type, advertisesHid);

      }
      break;
    }
    case ESP_GAP_BLE_SCAN_STOP_COMPLETE_EVT:
      bleScanActive = false;
      break;
    case ESP_GAP_BLE_SEC_REQ_EVT:
      Serial.println("[BT] BLE solicitou seguranca; aceitando");
      esp_ble_gap_security_rsp(param->ble_security.ble_req.bd_addr, true);
      break;
    case ESP_GAP_BLE_PASSKEY_NOTIF_EVT:
      btShowPairingCode(param->ble_security.key_notif.passkey);
      break;
    case ESP_GAP_BLE_NC_REQ_EVT:
      Serial.printf("[BT] BLE confirmacao numerica: %06lu\n",
                    (unsigned long)param->ble_security.key_notif.passkey);
      esp_ble_confirm_reply(param->ble_security.key_notif.bd_addr, true);
      break;
    case ESP_GAP_BLE_AUTH_CMPL_EVT:
      if (param->ble_security.auth_cmpl.success) {
        Serial.println("[BT] pareamento BLE concluido");
        btSetStatus("Pareamento BLE concluido");
      } else {
        char msg[48];
        snprintf(msg, sizeof(msg), "Pareamento BLE falhou: 0x%02X",
                 param->ble_security.auth_cmpl.fail_reason);
        btSetStatus(msg);
        Serial.printf("[BT] pareamento BLE falhou: 0x%02X\n",
                      param->ble_security.auth_cmpl.fail_reason);
      }
      break;
    default:
      break;
  }
}

static void btGapCallback(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param) {
  switch (event) {
    case ESP_BT_GAP_DISC_RES_EVT: {
      btRawSeen = btRawSeen + 1;
      String name;
      uint32_t cod = 0;
      int rssi = 0;
      for (int i = 0; i < param->disc_res.num_prop; i++) {
        esp_bt_gap_dev_prop_t *p = &param->disc_res.prop[i];
        if (p->type == ESP_BT_GAP_DEV_PROP_BDNAME) {
          name = String((const char *)p->val, p->len);
        } else if (p->type == ESP_BT_GAP_DEV_PROP_COD) {
          cod = *(uint32_t *)p->val;
        } else if (p->type == ESP_BT_GAP_DEV_PROP_RSSI) {
          rssi = *(int8_t *)p->val;
        } else if (p->type == ESP_BT_GAP_DEV_PROP_EIR && name.length() == 0) {
          uint8_t nameLen = 0;
          uint8_t *nameData = esp_bt_gap_resolve_eir_data((uint8_t *)p->val,
                                                           ESP_BT_EIR_TYPE_CMPL_LOCAL_NAME, &nameLen);
          if (!nameData) {
            nameData = esp_bt_gap_resolve_eir_data((uint8_t *)p->val,
                                                    ESP_BT_EIR_TYPE_SHORT_LOCAL_NAME, &nameLen);
          }
          if (nameData && nameLen > 0) name = String((const char *)nameData, nameLen);
        }
      }
      // List unnamed Classic devices too (btSeenUpsert falls back to the
      // address); inquiry results frequently carry no name at all.
      // Class of Device: major class 0x05 = peripheral, bit 0x40 = keyboard.
      esp_hid_usage_t codUsage = esp_hid_usage_from_cod(cod);
      bool isKeyboard = (codUsage & ESP_HID_USAGE_KEYBOARD) != 0;
      if (name.length() > 0) {
        Serial.printf("[BT][Classic] nome=\"%s\" cod=0x%06lX usage=0x%02X candidatoHID=%d\n",
                      name.c_str(), (unsigned long)cod, (unsigned int)codUsage,
                      isKeyboard ? 1 : 0);
      }
      btSeenUpsert(param->disc_res.bda, name.c_str(), rssi, false, BLE_ADDR_TYPE_PUBLIC, isKeyboard);

      break;
    }
    case ESP_BT_GAP_DISC_STATE_CHANGED_EVT:
      btDiscoveryActive = (param->disc_st_chg.state == ESP_BT_GAP_DISCOVERY_STARTED);
      break;
    case ESP_BT_GAP_AUTH_CMPL_EVT:
      if (param->auth_cmpl.stat == ESP_BT_STATUS_SUCCESS) {
        Serial.printf("[BT] pareamento Classic concluido: %s\n",
                      param->auth_cmpl.device_name);
        btSetStatus("Pareamento Classic concluido");
      } else {
        char msg[48];
        snprintf(msg, sizeof(msg), "Pareamento Classic falhou: %d",
                 (int)param->auth_cmpl.stat);
        btSetStatus(msg);
        Serial.printf("[BT] pareamento Classic falhou: %d\n",
                      (int)param->auth_cmpl.stat);
      }
      break;
#if defined(CONFIG_BT_SSP_ENABLED) && CONFIG_BT_SSP_ENABLED
    case ESP_BT_GAP_KEY_NOTIF_EVT:
      btShowPairingCode(param->key_notif.passkey);
      break;
    case ESP_BT_GAP_CFM_REQ_EVT:
      Serial.printf("[BT] Classic confirmacao numerica: %06lu\n",
                    (unsigned long)param->cfm_req.num_val);
      esp_bt_gap_ssp_confirm_reply(param->cfm_req.bda, true);
      break;
#endif
    case ESP_BT_GAP_PIN_REQ_EVT: {
      // Legacy Classic keyboards commonly expect the PIN to be typed on the
      // keyboard followed by Enter. Keep it visible on the CYD.
      esp_bt_pin_code_t pin = { '1', '2', '3', '4' };
      btSetStatus("Digite 1234 no teclado + Enter");
      Serial.println("[BT] PIN Classic: digite 1234 no teclado + Enter");
      esp_bt_gap_pin_reply(param->pin_req.bda, true, 4, pin);
      break;
    }
    default:
      break;
  }
}

// Every step reports its esp_err_t on Serial: a silent failure anywhere
// here used to leave the UI stuck on "Procurando..." forever with no way
// to tell a dead radio from an empty room.
#define BT_STEP(shortName, call)                                       \
  do {                                                                 \
    esp_err_t e = (call);                                              \
    if (e != ESP_OK) {                                                 \
      Serial.printf("[BT] FALHOU %s -> %d (%s)\n", #call, (int)e,      \
                    esp_err_to_name(e));                               \
      snprintf(btStatus, sizeof(btStatus), "Erro %s: %s", shortName,   \
               esp_err_to_name(e));                                    \
      return false;                                                    \
    }                                                                  \
    Serial.printf("[BT] ok %s\n", #call);                              \
  } while (0)

static bool initHidHost() {
  btSeenReset();
  esp_err_t ret = nvs_flash_init();
  if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    nvs_flash_erase();
    ret = nvs_flash_init();
  }
  if (ret != ESP_OK) {
    Serial.printf("[BT] nvs_flash_init falhou: %d\n", (int)ret);
    btSetStatus("Erro: NVS");
    return false;
  }

  esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
  // O modo passado a esp_bt_controller_enable() deve ser idêntico ao modo
  // armazenado em bt_cfg. Definimos explicitamente BTDM para evitar que os
  // defaults do componente Arduino selecionem BLE-only.
  bt_cfg.mode = ESP_BT_MODE_BTDM;
  Serial.printf("[BT] modo do controlador: cfg=%d, solicitado=%d\n",
                (int)bt_cfg.mode, (int)ESP_BT_MODE_BTDM);
  BT_STEP("ctrl_init", esp_bt_controller_init(&bt_cfg));
  BT_STEP("ctrl_enable", esp_bt_controller_enable(ESP_BT_MODE_BTDM));
  BT_STEP("bluedroid_init", esp_bluedroid_init());
  BT_STEP("bluedroid_enable", esp_bluedroid_enable());

  // Este projeto fixa ESP-IDF 5.5.x, portanto usa a API atual para o
  // nome Classic BR/EDR e evita a função esp_bt_dev_set_device_name obsoleta.
  esp_bt_gap_set_device_name(BT_DEVICE_NAME);
  esp_ble_gap_set_device_name(BT_DEVICE_NAME);

  // The board is a HID HOST. Discoverability is not required to find a
  // keyboard, but keeping Classic connectable helps already-bonded devices
  // reconnect to the host.
  BT_STEP("scan_mode", esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_GENERAL_DISCOVERABLE));

#if defined(CONFIG_BT_SSP_ENABLED) && CONFIG_BT_SSP_ENABLED
  // Display-only is the correct host capability for a keyboard: the CYD shows
  // the passkey and the user types it on the keyboard.
  esp_bt_sp_param_t spType = ESP_BT_SP_IOCAP_MODE;
  esp_bt_io_cap_t classicIo = ESP_BT_IO_CAP_OUT;
  BT_STEP("classic_iocap", esp_bt_gap_set_security_param(spType, &classicIo, sizeof(uint8_t)));
#endif
  esp_bt_pin_type_t pinType = ESP_BT_PIN_TYPE_VARIABLE;
  esp_bt_pin_code_t emptyPin = {0};
  BT_STEP("classic_pin", esp_bt_gap_set_pin(pinType, 0, emptyPin));

  BT_STEP("ble_gap_cb", esp_ble_gap_register_callback(bleGapCallback));
  BT_STEP("bt_gap_cb", esp_bt_gap_register_callback(btGapCallback));

  // esp_hidh is a GATT client on BLE. Without registering its GATTC event
  // handler the scan succeeds, but service discovery/input notifications do
  // not complete reliably. This is required by Espressif's official host
  // example and was missing from the application.
  BT_STEP("gattc_cb", esp_ble_gattc_register_callback(esp_hidh_gattc_event_handler));

  esp_ble_auth_req_t bleAuth = ESP_LE_AUTH_BOND;
  esp_ble_io_cap_t bleIo = ESP_IO_CAP_OUT;
  uint8_t keySize = 16;
  uint8_t initKey = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;
  uint8_t rspKey = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;
  BT_STEP("ble_auth", esp_ble_gap_set_security_param(ESP_BLE_SM_AUTHEN_REQ_MODE, &bleAuth, sizeof(uint8_t)));
  BT_STEP("ble_iocap", esp_ble_gap_set_security_param(ESP_BLE_SM_IOCAP_MODE, &bleIo, sizeof(uint8_t)));
  BT_STEP("ble_key_size", esp_ble_gap_set_security_param(ESP_BLE_SM_MAX_KEY_SIZE, &keySize, sizeof(uint8_t)));
  BT_STEP("ble_init_key", esp_ble_gap_set_security_param(ESP_BLE_SM_SET_INIT_KEY, &initKey, sizeof(uint8_t)));
  BT_STEP("ble_rsp_key", esp_ble_gap_set_security_param(ESP_BLE_SM_SET_RSP_KEY, &rspKey, sizeof(uint8_t)));

  esp_hidh_config_t config = {};
  config.callback = hidhCallback;
  config.event_stack_size = 4096;
  config.callback_arg = nullptr;
  BT_STEP("hidh_init", esp_hidh_init(&config));

  Serial.printf("[BT] pronto. Nome visivel: %s\n", BT_DEVICE_NAME);
#if BT_CLASSIC_HID_AVAILABLE
  Serial.println("[BT] transportes habilitados: BLE + HID Classic");
#else
  Serial.println("[BT] transporte HID habilitado: BLE");
  Serial.println("[BT] HID Classic NAO existe nas bibliotecas precompiladas da Arduino IDE.");
  Serial.println("[BT] Para teclado Classic, compile a pasta esp-idf-project inclusa.");
#endif
  return true;
}

static bool btStopDiscoveryAndWait(unsigned long timeoutMs) {
  esp_err_t e;
  if (bleScanActive) {
    e = esp_ble_gap_stop_scanning();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
      Serial.printf("[BT] stop scan BLE falhou: %d (%s)\n", (int)e, esp_err_to_name(e));
    }
  }
#if BT_CLASSIC_HID_AVAILABLE
  if (btDiscoveryActive) {
    e = esp_bt_gap_cancel_discovery();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
      Serial.printf("[BT] cancelar scan Classic falhou: %d (%s)\n", (int)e, esp_err_to_name(e));
    }
  }
#endif

  unsigned long started = millis();
  while ((bleScanActive || btDiscoveryActive) && millis() - started < timeoutMs) {
    vTaskDelay(pdMS_TO_TICKS(20));
  }
  if (bleScanActive || btDiscoveryActive) {
    Serial.printf("[BT] radio ainda ocupado: BLE=%d Classic=%d\n",
                  bleScanActive ? 1 : 0, btDiscoveryActive ? 1 : 0);
    btSetStatus("Radio ocupado; tente novamente");
    return false;
  }
  return true;
}

static bool btStartConnection(const esp_bd_addr_t bda, bool isBle,
                              esp_ble_addr_type_t addrType) {
#if !BT_CLASSIC_HID_AVAILABLE
  if (!isBle) {
    btConnecting = false;
    btSetStatus("Classic exige versao ESP-IDF");
    Serial.println("[BT] Classic recusado: CONFIG_BT_HID_HOST_ENABLED=0");
    return false;
  }
#endif

  // esp_hidh_dev_open() in Arduino-ESP32 3.x expects a mutable address.
  // Pass a local copy and preserve the caller's address.
  esp_bd_addr_t openBda;
  memcpy(openBda, bda, sizeof(openBda));

  // 0x85 (ESP_GATT_ERROR) is commonly returned when GATT open starts while
  // scanning is still active. Do not use a fixed 250 ms delay: wait for the
  // asynchronous GAP stop-complete event before opening the HID transport.
  if (!btStopDiscoveryAndWait(2500)) {
    btConnecting = false;
    return false;
  }
  vTaskDelay(pdMS_TO_TICKS(80));

  btConnecting = true;
  keyboardConnected = false;
  btSetStatus(isBle ? "Conectando teclado BLE..." : "Conectando teclado Classic...");
  Serial.printf("[BT] tentando conectar (%s)...\n", isBle ? "BLE" : "Classic");
  esp_hidh_dev_t *opened = esp_hidh_dev_open(
      openBda, isBle ? ESP_HID_TRANSPORT_BLE : ESP_HID_TRANSPORT_BT,
      isBle ? addrType : 0);
  if (!opened) {
    btConnecting = false;
    btSetStatus(isBle ? "Falha ao abrir BLE" : "Falha ao abrir HID Classic");
    Serial.printf("[BT] esp_hidh_dev_open retornou NULL (%s)\n",
                  isBle ? "BLE" : "Classic");
    return false;
  }
  hidDevice = opened;
  return true;
}

static void btWaitForConnectionResult(unsigned long timeoutMs) {
  unsigned long started = millis();
  while (btConnecting && !keyboardConnected && millis() - started < timeoutMs) {
    vTaskDelay(pdMS_TO_TICKS(100));
  }
  if (btConnecting && !keyboardConnected) {
    btConnecting = false;
    btSetStatus("Tempo de pareamento esgotado");
    Serial.println("[BT] timeout aguardando OPEN/pareamento");
    // Cancel the still-pending HID object before the next scan. Otherwise a
    // late OPEN event can collide with a new connection attempt. CLOSE will
    // release the transport resources through the normal callback path.
    if (hidDevice && esp_hidh_dev_exists(hidDevice)) {
      esp_err_t closeResult = esp_hidh_dev_close(hidDevice);
      Serial.printf("[BT] cancelamento apos timeout: %d (%s)\n",
                    (int)closeResult, esp_err_to_name(closeResult));
      if (closeResult == ESP_OK) {
        for (int i = 0; i < 20 && hidDevice; ++i) {
          vTaskDelay(pdMS_TO_TICKS(50));
        }
      }
    }
  }
}

void BLETaskCode(void *pvParameters) {
  (void)pvParameters;
  if (!initHidHost()) {
    btRadioFailed = true;
    Serial.println("[BT] pilha Bluetooth NAO iniciou - radio inativo");
    vTaskDelete(nullptr);
    return;
  }

  static esp_ble_scan_params_t bleScanParams = {
    .scan_type = BLE_SCAN_TYPE_ACTIVE,
    .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
    .scan_filter_policy = BLE_SCAN_FILTER_ALLOW_ALL,
    .scan_interval = 0x50,
    .scan_window = 0x30,
    .scan_duplicate = BLE_SCAN_DUPLICATE_DISABLE,
  };

  while (true) {
    if (keyboardConnected) {
      btSetStatus("Teclado conectado");
      vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }

    // A selected device always has priority. No automatic connection is made
    // from advertisements: that was causing the firmware to connect to the
    // wrong HID-looking device and to restart scans during pairing.
    esp_bd_addr_t requestedBda;
    bool requestedIsBle = true;
    esp_ble_addr_type_t requestedAddrType = BLE_ADDR_TYPE_PUBLIC;
    if (btTakeManualConnection(requestedBda, &requestedIsBle, &requestedAddrType)) {
      if (btStartConnection(requestedBda, requestedIsBle, requestedAddrType)) {
        btWaitForConnectionResult(35000);
      }
      vTaskDelay(pdMS_TO_TICKS(1500));
      continue;
    }

    btConnecting = false;
    btSetStatus("Escaneando BLE...");
    esp_err_t se = esp_ble_gap_set_scan_params(&bleScanParams);
    if (se != ESP_OK) {
      Serial.printf("[BT] set_scan_params falhou: %d (%s)\n", (int)se, esp_err_to_name(se));
      btSetStatus("Erro ao iniciar scan BLE");
    }
    unsigned long waitStart = millis();
    while (!btHasManualConnection() && millis() - waitStart < 6000) {
      vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (bleScanActive) {
      esp_ble_gap_stop_scanning();
      unsigned long stopStart = millis();
      while (bleScanActive && millis() - stopStart < 2000) vTaskDelay(pdMS_TO_TICKS(20));
    }
    Serial.printf("[BT] fim do scan BLE: %lu sinais, %lu com nome, %d na lista\n",
                  (unsigned long)btRawSeen, (unsigned long)btNamedSeen, btSeenCount);

    if (btHasManualConnection()) continue;

#if BT_CLASSIC_HID_AVAILABLE
    btSetStatus("Escaneando Bluetooth Classic...");
    esp_err_t de = esp_bt_gap_start_discovery(ESP_BT_INQ_MODE_GENERAL_INQUIRY, 8, 0);
    if (de != ESP_OK) {
      Serial.printf("[BT] start_discovery falhou: %d (%s)\n", (int)de, esp_err_to_name(de));
      btSetStatus("Erro no scan Classic");
    } else {
      // Treat discovery as active immediately. The callback confirms the state,
      // but a tap can arrive before that callback and still must cancel inquiry.
      btDiscoveryActive = true;
    }
    waitStart = millis();
    while (!btHasManualConnection() && millis() - waitStart < 9000) {
      vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (btDiscoveryActive) {
      esp_bt_gap_cancel_discovery();
      unsigned long stopStart = millis();
      while (btDiscoveryActive && millis() - stopStart < 2500) vTaskDelay(pdMS_TO_TICKS(20));
    }
    Serial.printf("[BT] fim do scan Classic, %d dispositivo(s) na lista\n", btSeenCount);
#else
    // Do not list Classic devices in the Arduino build: discovery would work,
    // but selecting one can never open HID because that profile is absent.
    Serial.println("[BT] scan Classic ignorado: HID host Classic nao compilado neste core");
#endif

    if (btHasManualConnection()) continue;
    btSetStatus("Toque em um teclado da lista");
    vTaskDelay(pdMS_TO_TICKS(1500));
  }
}
#else  // !ENABLE_BT_CLASSIC
// ===================== BLE-ONLY HID HOST (NimBLE-Arduino) =====================
// A device is accepted if its name matches targetDeviceName OR it advertises
// the HID service (0x1812), so any BLE keyboard works out of the box.
static void notifyCallback(NimBLERemoteCharacteristic *pChar, uint8_t *pData, size_t length, bool isNotify) {
  (void)pChar;
  (void)isNotify;
  processKeyboardReport(pData, length);
}

#if NIMBLE_LEGACY_API
// Recording devices from a scan callback instead of only reading the result
// list at the end of the window: a device's name often arrives in a separate
// scan-response packet, and reading only the final state can miss it.
class ScanCB : public NimBLEAdvertisedDeviceCallbacks {
  void onResult(NimBLEAdvertisedDevice *d) override {
    if (!d) return;
    btRawSeen = btRawSeen + 1;
    bool advHid = d->isAdvertisingService(NimBLEUUID((uint16_t)0x1812));
    btSeenUpsert(d->getAddress().toString().c_str(),
                 d->haveName() ? d->getName().c_str() : "",
                 d->getRSSI(), true, advHid);
  }
};
static ScanCB scanCallbacks;

// --- NimBLE-Arduino 1.4.x (Arduino core 2.x) ---
void BLETaskCode(void *pvParameters) {
  (void)pvParameters;
  btSeenReset();
  NimBLEDevice::init(BT_DEVICE_NAME);
  // Advertise so the CYD itself is discoverable from a phone/PC. Without
  // this NimBLE only ever scans, and the board stays invisible.
  {
    NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
    adv->setName(BT_DEVICE_NAME);
    adv->start();
  }
  NimBLEClient *keyboardClient = nullptr;

  while (true) {
    if (keyboardClient && keyboardClient->isConnected()) {
      keyboardConnected = true;
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    keyboardConnected = false;
    clearKeyboardState();
    if (keyboardClient) {
      NimBLEDevice::deleteClient(keyboardClient);
      keyboardClient = nullptr;
    }

    // A device tapped in the browser is connected straight away by address:
    // waiting for it to reappear in a later scan made the tap look ignored.
    if (btConnectRequest[0]) {
      char want[18];
      strncpy(want, btConnectRequest, sizeof(want));
      want[sizeof(want) - 1] = 0;
      btConnectRequest[0] = 0;
      Serial.printf("[BT] conectando direto a %s\n", want);
      btSetStatus("Conectando ao selecionado...");
      keyboardClient = NimBLEDevice::createClient();
      if (keyboardClient && keyboardClient->connect(NimBLEAddress(std::string(want)))) {
        NimBLERemoteService *pSvc = keyboardClient->getService("1812");
        bool subscribed = false;
        if (pSvc) {
          auto chars = pSvc->getCharacteristics(true);
          for (auto pChr : *chars) {
            if (pChr->getUUID() == NimBLEUUID((uint16_t)0x2A4D) && pChr->canNotify()) {
              subscribed |= pChr->subscribe(true, notifyCallback);
            }
          }
        }
        if (subscribed) {
          keyboardConnected = true;
          btSetStatus("Teclado conectado");
          Serial.println("[BT] conectado por toque");
          continue;
        }
        Serial.println("[BT] conectou mas nao achou servico HID (0x1812)");
        btSetStatus("Sem servico HID - nao e teclado?");
        keyboardClient->disconnect();
      } else {
        Serial.println("[BT] falha ao conectar no endereco pedido");
        btSetStatus("Falha ao conectar");
      }
      if (keyboardClient && !keyboardConnected) {
        NimBLEDevice::deleteClient(keyboardClient);
        keyboardClient = nullptr;
      }
    }

    NimBLEScan *pScan = NimBLEDevice::getScan();
    pScan->setActiveScan(true);
    // NimBLE defaults filter_duplicates to 1: "the controller ignores all but
    // the first advertisement from each device". A device's NAME normally
    // travels in the SCAN RESPONSE - a second packet - so with the filter on
    // every device shows up as a bare address. Turning it off is what makes
    // names appear at all.
    pScan->setDuplicateFilter(false);
    pScan->setInterval(100);
    pScan->setWindow(90);
    pScan->setAdvertisedDeviceCallbacks(&scanCallbacks, true);
    // Re-assert advertising every cycle: a failed connection attempt or a
    // scan can leave it stopped, and then the board silently stops being
    // discoverable.
    {
      NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
      if (!adv->isAdvertising()) {
        adv->setName(BT_DEVICE_NAME);
        adv->start();
      }
    }
    NimBLEScanResults results = pScan->start(5, false);
    Serial.printf("[BT] ciclo: %lu sinais, %lu com nome, %d na lista\n",
                  (unsigned long)btRawSeen, (unsigned long)btNamedSeen, btSeenCount);
    for (int i = 0; i < results.getCount(); i++) {
      NimBLEAdvertisedDevice device = results.getDevice(i);
      btRawSeen = btRawSeen + 1;
      bool advHid = device.isAdvertisingService(NimBLEUUID((uint16_t)0x1812));
      std::string addrStr = device.getAddress().toString();
      btSeenUpsert(addrStr.c_str(),
                   device.haveName() ? device.getName().c_str() : "",
                   device.getRSSI(), true, advHid);
      // A device the user tapped in the browser wins over auto-matching.
      bool requested = (btConnectRequest[0] && addrStr == std::string(btConnectRequest));
      bool match = requested || advHid ||
                   (targetDeviceName[0] && device.haveName() && device.getName() == std::string(targetDeviceName));
      if (!match) continue;
      if (requested) btConnectRequest[0] = 0;
      Serial.printf("Teclado BLE candidato: %s\n", device.getName().c_str());
      keyboardClient = NimBLEDevice::createClient();
      if (keyboardClient && keyboardClient->connect(&device)) {
        NimBLERemoteService *pSvc = keyboardClient->getService("1812");
        bool subscribed = false;
        if (pSvc) {
          auto chars = pSvc->getCharacteristics(true);
          for (auto pChr : *chars) {
            if (pChr->getUUID() == NimBLEUUID((uint16_t)0x2A4D) && pChr->canNotify()) {
              subscribed |= pChr->subscribe(true, notifyCallback);
            }
          }
        }
        if (subscribed) {
          keyboardConnected = true;
          Serial.println("Teclado BLE conectado");
          break;
        }
        keyboardClient->disconnect();
      }
      if (keyboardClient && !keyboardConnected) {
        NimBLEDevice::deleteClient(keyboardClient);
        keyboardClient = nullptr;
      }
    }
    pScan->clearResults();
    vTaskDelay(pdMS_TO_TICKS(keyboardConnected ? 500 : 2000));
  }
}

#else  // NimBLE-Arduino 2.x (Arduino core 3.x)
void BLETaskCode(void *pvParameters) {
  (void)pvParameters;
  btSeenReset();
  NimBLEDevice::init(BT_DEVICE_NAME);
  // Advertise so the CYD itself is discoverable from a phone/PC.
  {
    NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
    adv->setName(BT_DEVICE_NAME);
    adv->start();
  }

  NimBLEScan *scan = NimBLEDevice::getScan();
  scan->setActiveScan(true);
  // See the 1.4 branch: without this the scan response carrying the device
  // name is dropped as a duplicate and everything shows as a raw address.
  scan->setDuplicateFilter(false);
  scan->setInterval(100);
  scan->setWindow(90);
  scan->setMaxResults(60);

  NimBLEClient *keyboardClient = nullptr;

  while (true) {
    if (keyboardClient && keyboardClient->isConnected()) {
      keyboardConnected = true;
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }

    keyboardConnected = false;
    clearKeyboardState();
    if (keyboardClient) {
      NimBLEDevice::deleteClient(keyboardClient);
      keyboardClient = nullptr;
    }

    NimBLEScanResults results = scan->getResults(5000, false);
    const NimBLEAdvertisedDevice *target = nullptr;

    for (int i = 0; i < results.getCount(); ++i) {
      const NimBLEAdvertisedDevice *device = results.getDevice(i);
      if (!device) continue;
      btRawSeen = btRawSeen + 1;
      bool advHid = device->isAdvertisingService(NimBLEUUID((uint16_t)0x1812));
      std::string addrStr = device->getAddress().toString();
      btSeenUpsert(addrStr.c_str(),
                   device->haveName() ? device->getName().c_str() : "",
                   device->getRSSI(), true, advHid);
      bool requested = (btConnectRequest[0] && addrStr == std::string(btConnectRequest));
      bool match = requested || advHid ||
                   (targetDeviceName[0] && device->haveName() && device->getName() == targetDeviceName);
      if (match) {
        if (requested) btConnectRequest[0] = 0;
        target = device;
        break;
      }
    }

    if (target) {
      Serial.printf("Teclado BLE candidato: %s\n", target->getName().c_str());
      keyboardClient = NimBLEDevice::createClient();
      if (keyboardClient && keyboardClient->connect(target)) {
        NimBLERemoteService *hidService = keyboardClient->getService("1812");
        bool subscribed = false;

        if (hidService) {
          const auto &characteristics = hidService->getCharacteristics(true);
          for (auto *characteristic : characteristics) {
            if (characteristic &&
                characteristic->getUUID() == NimBLEUUID((uint16_t)0x2A4D) &&
                characteristic->canNotify()) {
              subscribed |= characteristic->subscribe(true, notifyCallback);
            }
          }
        }

        if (subscribed) {
          keyboardConnected = true;
          Serial.println("Teclado BLE conectado");
        } else {
          keyboardClient->disconnect();
        }
      }
    }

    scan->clearResults();
    vTaskDelay(pdMS_TO_TICKS(keyboardConnected ? 500 : 2000));
  }
}
#endif  // NIMBLE_LEGACY_API
#endif  // ENABLE_BT_CLASSIC


// ===================== TELA DE BLUETOOTH (unica p/ os dois backends) ==========
// Built for a crowded radio: a real scan saw 200+ advertisers, so the screen
// defaults to showing only plausible keyboards, pages through the rest, and
// repaints only when something actually changed (repainting every cycle is
// what made it flicker).
static bool btShowOnlyKeyboards = true;
static int btPage = 0;

#define BTLIST_TOP 42
#define BTLIST_ROWH 20
#define BTLIST_ROWS ((BTBAR_Y - BTLIST_TOP) / BTLIST_ROWH)

// Snapshot of the filtered view, taken under lock so drawing never holds it.

static int btBuildView(BtViewRow *out, int maxRows, int page, int *totalOut) {
  int total = 0, n = 0;
  if (!btSeenMutex) { if (totalOut) *totalOut = 0; return 0; }
  xSemaphoreTake(btSeenMutex, portMAX_DELAY);
  // Pass 1: count matches. Pass 2: fill the requested page.
  for (int i = 0; i < btSeenCount; i++) {
    if (btShowOnlyKeyboards && !btSeenList[i].isHid) continue;
    total++;
  }
  int skip = page * maxRows;
  int seen = 0;
  for (int i = 0; i < btSeenCount && n < maxRows; i++) {
    if (btShowOnlyKeyboards && !btSeenList[i].isHid) continue;
    if (seen++ < skip) continue;
    snprintf(out[n].text, sizeof(out[n].text), "%s%-22.22s %s %d",
             btSeenList[i].isHid ? "*" : " ",
             btSeenList[i].name,
             btSeenList[i].isBle ? "BLE" : "CLS",
             btSeenList[i].rssi);
    out[n].listIndex = i;
    n++;
  }
  xSemaphoreGive(btSeenMutex);
  if (totalOut) *totalOut = total;
  return n;
}

static void btDrawBar() {
  const int y = BTBAR_Y;
  struct { int x, w; const char *label; uint16_t color; } b[4] = {
    { 0,   80, btShowOnlyKeyboards ? "TECL." : "TODOS", 0xFFE0 },
    { 80,  80, "SOBE", 0x07FF },
    { 160, 80, "DESCE", 0x07FF },
    { 240, 80, "VOLTAR", 0xF800 },
  };
  for (int i = 0; i < 4; i++) {
    gfx->fillRect(b[i].x, y, b[i].w - 1, 28, 0x2104);
    gfx->drawRect(b[i].x, y, b[i].w - 1, 28, b[i].color);
    gfx->setTextSize(1);
    gfx->setTextColor(b[i].color);
    int tw = strlen(b[i].label) * 6;
    gfx->setCursor(b[i].x + (b[i].w - tw) / 2, y + 10);
    gfx->print(b[i].label);
  }
}

void btDeviceBrowser() {
  BtViewRow rows[BTLIST_ROWS];
  uint32_t lastRevision = 0xFFFFFFFF;
  int lastPage = -1;
  bool lastFilter = !btShowOnlyKeyboards;
  unsigned long lastHeader = 0;
  btPage = 0;

  gfx->fillScreen(0x0000);
  btDrawBar();

  while (true) {
    checkPowerButton();
    if (kbdBack) { kbdBack = false; return; }

    // Header refreshes on a timer (status/counter change constantly), the
    // list only when its content actually changed.
    if (millis() - lastHeader > 700) {
      lastHeader = millis();
      gfx->fillRect(0, 0, 320, BTLIST_TOP - 2, 0x0000);
      gfx->setTextSize(1);
      gfx->setTextColor(0x07E0);
      gfx->setCursor(4, 2);
#if BT_CLASSIC_HID_AVAILABLE
      gfx->printf("%s | BLE + Classic", BT_DEVICE_NAME);
#else
      gfx->printf("%s | BLE", BT_DEVICE_NAME);
#endif
      gfx->setCursor(4, 14);
      gfx->setTextColor(btRadioFailed ? 0xF800 : 0xFFE0);
      gfx->print(btStatus);
      gfx->setCursor(4, 26);
      gfx->setTextColor(0xFFFF);
      gfx->printf("Sinais: %lu  |  com nome: %lu  | * = teclado",
                  (unsigned long)btRawSeen, (unsigned long)btNamedSeen);
      gfx->drawFastHLine(0, BTLIST_TOP - 2, 320, 0x07E0);
    }

    int total = 0;
    uint32_t rev = btSeenRevision;
    if (rev != lastRevision || btPage != lastPage || btShowOnlyKeyboards != lastFilter) {
      int n = btBuildView(rows, BTLIST_ROWS, btPage, &total);
      // Clamp a page that scrolled past the end after filtering/eviction.
      int maxPage = total > 0 ? (total - 1) / BTLIST_ROWS : 0;
      if (btPage > maxPage) { btPage = maxPage; n = btBuildView(rows, BTLIST_ROWS, btPage, &total); }

      gfx->fillRect(0, BTLIST_TOP, 320, BTBAR_Y - BTLIST_TOP, 0x0000);
      gfx->setTextSize(1);
      for (int i = 0; i < n; i++) {
        gfx->setCursor(4, BTLIST_TOP + 4 + i * BTLIST_ROWH);
        gfx->setTextColor(0xFFFF);
        gfx->print(rows[i].text);
      }
      if (n == 0) {
        gfx->setCursor(6, BTLIST_TOP + 8);
        gfx->setTextColor(0xFFE0);
        if (btShowOnlyKeyboards) {
          gfx->println("Nenhum teclado encontrado.");
          gfx->setCursor(6, BTLIST_TOP + 22);
          gfx->setTextColor(0xFFFF);
          gfx->println("Ponha o teclado em modo pareamento,");
          gfx->setCursor(6, BTLIST_TOP + 34);
          gfx->println("ou toque TODOS para ver tudo.");
        } else {
          gfx->println("Nada captado ainda.");
        }
      }
      // Page indicator
      gfx->setCursor(230, BTLIST_TOP - 14);
      gfx->setTextColor(0x07FF);
      gfx->printf("pag %d/%d", btPage + 1, (total > 0 ? maxPage + 1 : 1));

      lastRevision = rev;
      lastPage = btPage;
      lastFilter = btShowOnlyKeyboards;
      btDrawBar();
    }

    if (touch.touched()) {
      TS_Point p = touch.getPoint();
      int tx = map(p.x, 200, 3700, 0, 320);
      int ty = map(p.y, 240, 3800, 0, 240);

      if (ty >= BTBAR_Y) {
        if (tx < 80) {                     // filtro
          btShowOnlyKeyboards = !btShowOnlyKeyboards;
          btPage = 0;
        } else if (tx < 160) {             // sobe
          if (btPage > 0) btPage--;
        } else if (tx < 240) {             // desce
          btPage++;
        } else {
          return;                          // volta
        }
        delay(220);
      } else if (ty >= BTLIST_TOP) {
        int row = (ty - BTLIST_TOP - 4) / BTLIST_ROWH;
        int total = 0;
        int n = btBuildView(rows, BTLIST_ROWS, btPage, &total);
        if (row >= 0 && row < n) {
          int li = rows[row].listIndex;
          xSemaphoreTake(btSeenMutex, portMAX_DELAY);
          bool valid = (li >= 0 && li < btSeenCount);
          char addrText[18] = {0};
          bool isHid = false;
#if ENABLE_BT_CLASSIC
          esp_bd_addr_t bda;
          bool isBle = true;
          esp_ble_addr_type_t at = BLE_ADDR_TYPE_PUBLIC;
          if (valid) {
            memcpy(bda, btSeenList[li].bda, sizeof(bda));
            isBle = btSeenList[li].isBle;
            at = btSeenList[li].bleAddrType;
            isHid = btSeenList[li].isHid;
          }
#endif
          if (valid) strncpy(addrText, btSeenList[li].addr, sizeof(addrText) - 1);
          xSemaphoreGive(btSeenMutex);

          if (valid) {
#if ENABLE_BT_CLASSIC
            if (btConnecting || btHasManualConnection()) {
              btSetStatus("Aguarde a tentativa atual");
              Serial.println("[BT] toque ignorado: conexao ja em andamento");
#if !BT_CLASSIC_HID_AVAILABLE
            } else if (!isBle) {
              btSetStatus("Classic exige versao ESP-IDF");
              Serial.printf("[BT] toque Classic recusado no build Arduino: %s\n", addrText);
#endif
            } else {
              // `isHid` is only a discovery hint. Classic devices may omit or
              // misuse the keyboard bit in Class of Device, and BLE devices may
              // expose service 0x1812 only after GATT connection. A manual tap
              // must therefore be allowed; esp_hidh_dev_open() performs the
              // authoritative SDP/GATT service check.
              if (!isHid) {
                btSetStatus("Verificando servico HID...");
                Serial.printf("[BT] %s sem indicador HID; tentando validar por conexao: %s\n",
                              isBle ? "BLE" : "Classic", addrText);
              }
              if (btQueueManualConnection(bda, isBle, at)) {
                // Show the accepted request only after the queue lock succeeds.
                gfx->fillRect(0, BTLIST_TOP, 320, BTBAR_Y - BTLIST_TOP, 0x0000);
                gfx->setTextSize(2);
                gfx->setTextColor(0xFFE0);
                gfx->setCursor(10, BTLIST_TOP + 20);
                gfx->println("Conectando...");
                gfx->setTextSize(1);
                gfx->setCursor(10, BTLIST_TOP + 50);
                gfx->setTextColor(0xFFFF);
                gfx->print(addrText);
                lastRevision = 0xFFFFFFFF;
                Serial.printf("[BT] toque -> conexao enfileirada %s %s\n",
                              isBle ? "BLE" : "Classic", addrText);
              }
            }
#else
            strncpy(btConnectRequest, addrText, sizeof(btConnectRequest) - 1);
            btConnectRequest[sizeof(btConnectRequest) - 1] = 0;
            Serial.printf("[BT] toque -> pedido de conexao a %s\n", addrText);
#endif
          }
        }
        delay(250);
      }
    }
    vTaskDelay(pdMS_TO_TICKS(60));
  }
}

static String joinPath(const String &dir, const String &name) {
  if (dir.length() == 0 || dir == "/") return "/" + name;
  return dir + (dir.endsWith("/") ? "" : "/") + name;
}

static String parentPath(const String &path) {
  int slash = path.lastIndexOf('/');
  if (slash <= 0) return "/";
  return path.substring(0, slash);
}

static bool fsWriteTest(fs::FS &fs, const char *tag, String &error) {
  const String path = "/.__s3os_write_test.tmp";
  const String expected = "S3OS-WRITE-TEST-2026";
  error = "";
  fs.remove(path);
  File out = fs.open(path, FILE_WRITE);
  if (!out) {
    error = "nao abriu arquivo de teste";
    appLog("ERRO", tag, "fopen falhou em %s", path.c_str());
    return false;
  }
  size_t written = out.write((const uint8_t *)expected.c_str(), expected.length());
  out.flush();
  out.close();
  if (written != expected.length()) {
    error = "gravacao de teste incompleta";
    appLog("ERRO", tag, "teste escreveu %u/%u", (unsigned)written,
           (unsigned)expected.length());
    fs.remove(path);
    return false;
  }
  File in = fs.open(path, FILE_READ);
  if (!in) {
    error = "nao reabriu arquivo de teste";
    appLog("ERRO", tag, "teste nao reabriu");
    fs.remove(path);
    return false;
  }
  String readBack = in.readString();
  in.close();
  fs.remove(path);
  if (readBack != expected) {
    error = "conteudo de teste divergente";
    appLog("ERRO", tag, "teste leu %u bytes divergentes", (unsigned)readBack.length());
    return false;
  }
  appLog("OK", tag, "teste de escrita concluido");
  return true;
}

static bool ensureDirectoryOn(fs::FS &fs, const String &path, const char *tag) {
  if (path.length() == 0 || path == "/") return true;
  if (fs.exists(path)) {
    File f = fs.open(path, FILE_READ);
    bool ok = f && f.isDirectory();
    if (f) f.close();
    if (!ok) appLog("ERRO", tag, "%s existe mas nao e pasta", path.c_str());
    return ok;
  }
  String current;
  int from = 1;
  while (from <= (int)path.length()) {
    int slash = path.indexOf('/', from);
    String part = slash < 0 ? path.substring(from) : path.substring(from, slash);
    if (part.length()) {
      current += "/" + part;
      if (!fs.exists(current) && !fs.mkdir(current)) {
        lastStorageError = "mkdir falhou: " + current;
        appLog("ERRO", tag, "mkdir falhou: %s", current.c_str());
        return false;
      }
      appLog("INFO", tag, "pasta pronta: %s", current.c_str());
    }
    if (slash < 0) break;
    from = slash + 1;
  }
  return fs.exists(path);
}

static bool ensureDirectory(const String &path) {
  if (activeStorage == StorageBackend::INTERNAL && !littleFsWritable) return false;
  if (activeStorage == StorageBackend::SD && !sdWritable) return false;
  return ensureDirectoryOn(docFS(), path, activeStorageName());
}

static void ensureSystemDir() {
  if (littleFsReady) ensureDirectoryOn(LittleFS, "/system", "LFS");
}

static bool initLittleFs() {
  littleFsReady = LittleFS.begin(true, "/littlefs", 10, "littlefs");
  if (!littleFsReady) {
    lastLittleFsError = "falha ao montar/formatar particao";
    appLog("FATAL", "LFS", "%s", lastLittleFsError.c_str());
    return false;
  }
  String error;
  littleFsWritable = fsWriteTest(LittleFS, "LFS", error);
  lastLittleFsError = littleFsWritable ? "" : error;
  bool writable = littleFsWritable;
  appLog(writable ? "OK" : "ERRO", "LFS", "total=%u KB usado=%u KB livre=%u KB%s%s",
         (unsigned)(LittleFS.totalBytes() / 1024),
         (unsigned)(LittleFS.usedBytes() / 1024),
         (unsigned)((LittleFS.totalBytes() - LittleFS.usedBytes()) / 1024),
         writable ? "" : " erro=", writable ? "" : error.c_str());
  ensureSystemDir();
  ensureDirectoryOn(LittleFS, "/Documents", "LFS");
  return writable;
}

static bool initSdWithDiagnostics() {
  sdMounted = false;
  sdWritable = false;
  sdActiveFrequency = 0;
  lastSdError = "";
  const uint32_t frequencies[] = { 20000000UL, 10000000UL, 4000000UL };
  sdSPI.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);
  for (uint32_t frequency : frequencies) {
    SD.end();
    sdMounted = false;
    sdActiveFrequency = 0;
    delay(80);
    appLog("INFO", "SD", "tentando montar em %lu MHz", (unsigned long)(frequency / 1000000UL));
    if (!SD.begin(SD_CS, sdSPI, frequency)) {
      appLog("ERRO", "SD", "mount falhou em %lu MHz", (unsigned long)(frequency / 1000000UL));
      continue;
    }
    sdMounted = true;
    sdActiveFrequency = frequency;
    appLog("INFO", "SD", "montado tipo=%u tamanho=%llu MB usado=%llu MB",
           (unsigned)SD.cardType(),
           (unsigned long long)(SD.cardSize() / (1024ULL * 1024ULL)),
           (unsigned long long)(SD.usedBytes() / (1024ULL * 1024ULL)));
    String error;
    if (fsWriteTest(SD, "SD", error)) {
      sdWritable = true;
      lastSdError = "";
      appLog("OK", "SD", "gravavel em %lu MHz", (unsigned long)(frequency / 1000000UL));
      ensureDirectoryOn(SD, "/Documents", "SD");
      ensureDirectoryOn(SD, "/system", "SD");
      return true;
    }
    lastSdError = error;
    lastStorageError = "SD: " + error;
    appLog("ERRO", "SD", "montado mas sem escrita em %lu MHz: %s",
           (unsigned long)(frequency / 1000000UL), error.c_str());
  }
  if (!sdMounted) {
    lastSdError = "cartao nao montou em 20/10/4 MHz";
    lastStorageError = "cartao SD nao montou";
  } else if (!sdWritable) {
    if (!lastSdError.length()) lastSdError = "montou, mas teste de escrita falhou";
    lastStorageError = "cartao SD montou, mas nao grava";
  }
  return false;
}

static void loadStoragePreference() {
  if (!littleFsReady) return;
  File f = LittleFS.open("/system/storage_mode.txt", FILE_READ);
  if (!f) return;
  int value = f.parseInt();
  f.close();
  if (value >= 0 && value <= 2) storagePreference = (StoragePreference)value;
}

static void saveStoragePreference() {
  if (!littleFsReady) return;
  ensureSystemDir();
  LittleFS.remove("/system/storage_mode.txt");
  File f = LittleFS.open("/system/storage_mode.txt", FILE_WRITE);
  if (!f) {
    appLog("ERRO", "CFG", "nao salvou storage_mode.txt");
    return;
  }
  f.println((int)storagePreference);
  f.close();
}

static const char *storagePreferenceName() {
  switch (storagePreference) {
    case StoragePreference::INTERNAL: return "INTERNO";
    case StoragePreference::SD: return "SD";
    default: return "AUTO";
  }
}

static void applyStoragePreference(bool resetPath = true) {
  StorageBackend previous = activeStorage;
  if (storagePreference == StoragePreference::SD && sdWritable) {
    activeStorage = StorageBackend::SD;
    documentsFS = &SD;
  } else if (storagePreference == StoragePreference::AUTO && sdWritable) {
    activeStorage = StorageBackend::SD;
    documentsFS = &SD;
  } else if (littleFsWritable) {
    activeStorage = StorageBackend::INTERNAL;
    documentsFS = &LittleFS;
    if (storagePreference == StoragePreference::SD && !sdWritable) {
      lastStorageError = "SD solicitado, usando memoria interna";
    }
  } else if (sdWritable) {
    activeStorage = StorageBackend::SD;
    documentsFS = &SD;
  }
  ensureDirectory("/Documents");
  if (resetPath || previous != activeStorage) {
    currentPath = "/";
    cursor = 0;
    displayOffset = 0;
  }
  appLog("INFO", "STORAGE", "preferencia=%s ativo=%s sdMounted=%d sdWritable=%d",
         storagePreferenceName(), activeStorageName(), sdMounted, sdWritable);
}

static String sanitizeFileName(String name) {
  name.trim();
  String clean;
  const char *forbidden = "\\/:*?\"<>|";
  for (size_t i = 0; i < name.length() && clean.length() < 40; i++) {
    char c = name[i];
    if ((uint8_t)c < 32 || strchr(forbidden, c)) continue;
    clean += c;
  }
  while (clean.startsWith(".")) clean.remove(0, 1);
  while (clean.endsWith(" ") || clean.endsWith(".")) clean.remove(clean.length() - 1);
  return clean;
}

static String normalizeTextFileName(String name) {
  name = sanitizeFileName(name);
  if (name.length() == 0) return "";
  String lower = name;
  lower.toLowerCase();
  if (!lower.endsWith(".txt") && !lower.endsWith(".md")) name += ".txt";
  return name;
}

static bool saveTextAtomic(const String &path, const String &text, String &error) {
  error = "";
  if (activeStorage == StorageBackend::INTERNAL && !littleFsWritable) {
    error = "memoria interna indisponivel";
    appLog("ERRO", "SAVE", "salvar recusado: LittleFS indisponivel");
    return false;
  }
  if (activeStorage == StorageBackend::SD && !sdWritable) {
    error = "cartao SD sem escrita";
    appLog("ERRO", "SAVE", "salvar recusado: SD nao gravavel");
    return false;
  }
  fs::FS &fs = docFS();
  const char *tag = activeStorageName();
  String dir = parentPath(path);
  if (!ensureDirectoryOn(fs, dir, tag)) {
    error = "nao criou diretorio " + dir;
    return false;
  }

  String tmp = path + ".tmp";
  String bak = path + ".bak";
  fs.remove(tmp);
  appLog("INFO", "SAVE", "inicio backend=%s path=%s bytes=%u heap=%u",
         tag, path.c_str(), (unsigned)text.length(), (unsigned)ESP.getFreeHeap());
  File out = fs.open(tmp, FILE_WRITE);
  if (!out) {
    error = "nao abriu temporario";
    lastStorageError = String(tag) + ": " + error;
    appLog("ERRO", "SAVE", "fopen falhou: %s", tmp.c_str());
    return false;
  }
  size_t expected = text.length();
  size_t written = out.write((const uint8_t *)text.c_str(), expected);
  out.flush();
  out.close();
  if (written != expected) {
    fs.remove(tmp);
    error = "gravacao incompleta";
    lastStorageError = String(tag) + ": " + error;
    appLog("ERRO", "SAVE", "%s escreveu %u/%u", tmp.c_str(),
           (unsigned)written, (unsigned)expected);
    return false;
  }

  bool hadOriginal = fs.exists(path);
  if (hadOriginal) {
    fs.remove(bak);
    if (!fs.rename(path, bak)) {
      fs.remove(tmp);
      error = "nao criou backup";
      lastStorageError = String(tag) + ": " + error;
      appLog("ERRO", "SAVE", "rename falhou: %s -> %s", path.c_str(), bak.c_str());
      return false;
    }
  }
  if (!fs.rename(tmp, path)) {
    if (hadOriginal && fs.exists(bak)) fs.rename(bak, path);
    fs.remove(tmp);
    error = "nao concluiu renomeacao";
    lastStorageError = String(tag) + ": " + error;
    appLog("ERRO", "SAVE", "rename falhou: %s -> %s", tmp.c_str(), path.c_str());
    return false;
  }

  File check = fs.open(path, FILE_READ);
  if (!check) {
    error = "arquivo nao reabriu";
    lastStorageError = String(tag) + ": " + error;
    appLog("ERRO", "SAVE", "verificacao falhou: %s", path.c_str());
    return false;
  }
  size_t finalSize = check.size();
  check.close();
  if (finalSize != expected) {
    error = "tamanho final incorreto";
    lastStorageError = String(tag) + ": " + error;
    appLog("ERRO", "SAVE", "%s final=%u esperado=%u", path.c_str(),
           (unsigned)finalSize, (unsigned)expected);
    return false;
  }
  lastStorageError = "";
  appLog("OK", "SAVE", "%s salvo em %s (%u bytes)", path.c_str(), tag,
         (unsigned)expected);
  return true;
}

static void loadEditorPreferences() {
  if (!littleFsReady) return;
  File f = LittleFS.open("/system/editor_font.txt", FILE_READ);
  if (!f) return;
  int size = f.parseInt();
  f.close();
  if (size >= 1 && size <= 3) editorFontSize = (uint8_t)size;
}

static void saveEditorPreferences() {
  if (!littleFsReady) return;
  ensureSystemDir();
  LittleFS.remove("/system/editor_font.txt");
  File f = LittleFS.open("/system/editor_font.txt", FILE_WRITE);
  if (!f) {
    appLog("ERRO", "CFG", "nao salvou editor_font.txt");
    return;
  }
  f.println(editorFontSize);
  f.close();
  appLog("INFO", "CFG", "fonte do editor=%u", (unsigned)editorFontSize);
}

// ===================== EDITOR & SYSTEM =====================
String getNewFileName() {
  int i = 1;
  while (true) {
    String name = "Doc" + String(i) + ".txt";
    if (!docFS().exists(joinPath(currentPath, name))) return name;
    i++;
  }
}

static void countWordsChars(const String &text, int &words, int &chars) {
  chars = text.length();
  words = 0;
  bool inWord = false;
  for (size_t i = 0; i < text.length(); i++) {
    char c = text[i];
    bool isSpace = (c == ' ' || c == '\n' || c == '\t' || c == '\r');
    if (!isSpace && !inWord) {
      words++;
      inWord = true;
    } else if (isSpace) {
      inWord = false;
    }
  }
}

static int editorActionMenu() {
  const char *items[] = { "Salvar", "Salvar como", "Renomear", "Abrir arquivos", "Fechar editor" };
  const int count = 5;
  int selected = 0;
  bool redraw = true;
  while (true) {
    if (redraw) {
      gfx->fillScreen(0x0000);
      gfx->setTextSize(2);
      gfx->setTextColor(0x07E0);
      gfx->setCursor(8, 8);
      gfx->print("MENU DO EDITOR");
      for (int i = 0; i < count; i++) {
        int y = 42 + i * 36;
        gfx->fillRect(8, y, 304, 30, i == selected ? 0x07E0 : 0x2104);
        gfx->drawRect(8, y, 304, 30, 0xFFFF);
        gfx->setTextColor(i == selected ? 0x0000 : 0xFFFF);
        gfx->setCursor(18, y + 8);
        gfx->setTextSize(2);
        gfx->print(items[i]);
      }
      redraw = false;
    }
    if (kbdY) {
      selected = constrain(selected + kbdY, 0, count - 1);
      kbdY = 0;
      redraw = true;
      delay(120);
    }
    if (kbdEnter) {
      kbdEnter = false;
      return selected;
    }
    if (kbdBack || lastRawKey == 0x29) {
      kbdBack = false;
      lastRawKey = 0;
      return -1;
    }
    if (touch.touched()) {
      TS_Point p = touch.getPoint();
      int tx = map(p.x, 200, 3700, 0, 320);
      int ty = map(p.y, 240, 3800, 0, 240);
      if (tx >= 8 && tx <= 312 && ty >= 42 && ty < 42 + count * 36) {
        int hit = (ty - 42) / 36;
        if (hit >= 0 && hit < count) return hit;
      }
      delay(180);
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

void runEditor(String filename) {
  inEditor = true;
  editorBuffer = "";
  int bufferIndex = 0;
  int scrollY = 0;
  bool dirty = false;
  bool showKeyboard = false;
  bool vkShift = false;
  bool openBrowserRequested = false;
  unsigned long lastAutosaveMs = millis();
  unsigned long statusUntil = 0;
  unsigned long lastHeaderRefresh = 0;
  String statusText = "";
  uint16_t statusColor = 0xFFFF;
  filename = normalizeTextFileName(filename);
  String fullPath = joinPath(currentPath, filename);
  appLog("INFO", "EDITOR", "abrindo backend=%s path=%s heap=%u", activeStorageName(),
         fullPath.c_str(), (unsigned)ESP.getFreeHeap());

  File f = docFS().open(fullPath, FILE_READ);
  if (f) {
    while (f.available()) editorBuffer += (char)f.read();
    f.close();
  } else if (docFS().exists(fullPath)) {
    appLog("ERRO", "EDITOR", "leitura falhou em %s: %s", activeStorageName(), fullPath.c_str());
    statusText = "ERRO AO ABRIR";
    statusColor = 0xF800;
    statusUntil = millis() + 4000;
  }
  bufferIndex = editorBuffer.length();
  appLog("INFO", "EDITOR", "carregado %u bytes", (unsigned)editorBuffer.length());

  auto setStatus = [&](const String &text, uint16_t color, uint32_t ms = 1800) {
    statusText = text;
    statusColor = color;
    statusUntil = millis() + ms;
  };

  auto saveToDisk = [&]() -> bool {
    String error;
    bool ok = saveTextAtomic(fullPath, editorBuffer, error);
    if (ok) {
      dirty = false;
      lastAutosaveMs = millis();
      setStatus("SALVO", 0x07E0);
    } else {
      setStatus("ERRO " + String(activeStorageName()) + ": " + error, 0xF800, 5000);
    }
    return ok;
  };

  auto chooseDestination = [&](const String &title, const String &initial) -> String {
    String entered = inputPrompt(title, initial);
    String clean = normalizeTextFileName(entered);
    if (!clean.length()) return "";
    return joinPath(currentPath, clean);
  };

  auto drawTopButtons = [&]() {
    struct Btn { int x, w; const char *label; } btns[] = {
      { 188, 30, "A-" }, { 218, 30, "A+" }, { 248, 36, "MENU" }, { 284, 36, "KB" }
    };
    for (auto &b : btns) {
      gfx->fillRect(b.x, 0, b.w - 1, 17, 0x2104);
      gfx->drawRect(b.x, 0, b.w - 1, 17, 0xFFFF);
      gfx->setTextSize(1);
      gfx->setTextColor(0xFFFF);
      gfx->setCursor(b.x + 3, 5);
      gfx->print(b.label);
    }
    if (showKeyboard) {
      gfx->drawRect(284, 0, 35, 17, 0x07E0);
    }
  };

  auto drawHeader = [&]() {
    gfx->fillRect(0, 0, 320, 43, 0x0000);
    gfx->setTextSize(1);
    gfx->setTextColor(0x07E0);
    gfx->setCursor(2, 4);
    String shortName = filename;
    if (shortName.length() > 29) shortName = shortName.substring(0, 26) + "...";
    gfx->print(shortName);
    drawTopButtons();
    int words, chars;
    countWordsChars(editorBuffer, words, chars);
    gfx->setCursor(2, 21);
    if (millis() < statusUntil && statusText.length()) {
      gfx->setTextColor(statusColor);
      String shortStatus = statusText;
      if (shortStatus.length() > 27) shortStatus = shortStatus.substring(0, 27);
      gfx->print(shortStatus);
    } else {
      gfx->setTextColor(dirty ? 0xFFE0 : 0xFFFF);
      gfx->printf("%s P:%d C:%d F:%ux TAB=salva", dirty ? "*" : "", words, chars,
                  (unsigned)editorFontSize);
    }
    gfx->drawFastHLine(0, 42, 320, 0x07E0);
  };

  auto textTop = [&]() { return 45; };
  auto viewBottom = [&]() { return showKeyboard ? VK_TOP : 240; };
  auto lineHeight = [&]() { return 8 * (int)editorFontSize; };

  auto estimateVisualLines = [&]() {
    int cols = 310 / (6 * (int)editorFontSize);
    if (cols < 1) cols = 1;
    int lines = 1, col = 0;
    for (size_t i = 0; i < editorBuffer.length(); i++) {
      if (editorBuffer[i] == '\n') { lines++; col = 0; }
      else if (++col >= cols) { lines++; col = 0; }
    }
    return lines;
  };

  auto drawScrollbar = [&]() {
    int vb = viewBottom();
    int barX = 312, barY = textTop(), barH = vb - barY;
    if (barH < 8) return;
    gfx->fillRect(barX, barY, 8, barH, 0x18C3);
    int totalHeight = estimateVisualLines() * lineHeight();
    if (totalHeight < barH) totalHeight = barH;
    int maxScroll = max(1, totalHeight - barH);
    int thumbH = constrain(barH * barH / totalHeight, 10, barH);
    int thumbY = barY + (int)((long)(barH - thumbH) * scrollY / maxScroll);
    gfx->fillRect(barX + 1, constrain(thumbY, barY, barY + barH - thumbH), 6, thumbH, 0x07E0);
  };

  auto drawDocument = [&]() {
    int vb = viewBottom();
    gfx->fillRect(0, textTop(), 320, vb - textTop(), 0x0000);
    gfx->setTextWrap(true);
    gfx->setTextSize(editorFontSize);
    gfx->setTextColor(0xFFFF);
    gfx->setCursor(0, textTop() + 2 - scrollY);
    gfx->print(editorBuffer);
    drawScrollbar();
    if (showKeyboard) drawVirtualKeyboard(vkShift);
  };

  auto redrawAll = [&]() {
    gfx->fillScreen(0x0000);
    drawHeader();
    drawDocument();
  };

  auto changeFont = [&](int delta) {
    int next = constrain((int)editorFontSize + delta, 1, 3);
    if (next != editorFontSize) {
      editorFontSize = (uint8_t)next;
      scrollY = 0;
      saveEditorPreferences();
      setStatus("FONTE " + String(editorFontSize) + "x", 0x07FF);
      redrawAll();
    }
  };

  auto renameCurrent = [&]() {
    String entered = inputPrompt("Novo nome:", filename);
    String newName = normalizeTextFileName(entered);
    if (!newName.length() || newName == filename) return;
    String newPath = joinPath(currentPath, newName);
    if (docFS().exists(newPath)) {
      setStatus("NOME JA EXISTE", 0xF800, 3500);
      return;
    }
    if (dirty && !saveToDisk()) return;
    if (docFS().rename(fullPath, newPath)) {
      String oldBak = fullPath + ".bak";
      if (docFS().exists(oldBak)) docFS().rename(oldBak, newPath + ".bak");
      filename = newName;
      fullPath = newPath;
      setStatus("RENOMEADO", 0x07E0);
      appLog("OK", "EDITOR", "renomeado em %s para %s", activeStorageName(), fullPath.c_str());
    } else {
      setStatus("ERRO AO RENOMEAR", 0xF800, 4000);
      appLog("ERRO", "EDITOR", "rename falhou em %s: %s -> %s", activeStorageName(), fullPath.c_str(), newPath.c_str());
    }
  };

  auto saveAs = [&]() {
    String destination = chooseDestination("Salvar como:", filename);
    if (!destination.length()) return;
    if (destination != fullPath && docFS().exists(destination)) {
      setStatus("NOME JA EXISTE", 0xF800, 3500);
      return;
    }
    String error;
    if (saveTextAtomic(destination, editorBuffer, error)) {
      fullPath = destination;
      int slash = fullPath.lastIndexOf('/');
      filename = fullPath.substring(slash + 1);
      dirty = false;
      setStatus("SALVO COMO", 0x07E0);
    } else {
      setStatus("ERRO " + String(activeStorageName()) + ": " + error, 0xF800, 5000);
    }
  };

  redrawAll();

  while (inEditor) {
    checkPowerButton();
    static unsigned long lastFlash = 0;
    static bool cursorOn = true;

    gfx->setTextSize(editorFontSize);
    gfx->setCursor(0, textTop() + 2 - scrollY);
    gfx->print(editorBuffer.substring(0, bufferIndex));
    int16_t curY = gfx->getCursorY();
    int vb = viewBottom();
    int lh = lineHeight();
    if (curY > vb - lh || (curY < textTop() && scrollY > 0)) {
      scrollY += (curY > vb - lh) ? lh * 2 : -lh * 2;
      if (scrollY < 0) scrollY = 0;
      drawDocument();
    }

    if (millis() - lastFlash > 400) {
      lastFlash = millis();
      cursorOn = !cursorOn;
      gfx->setTextSize(editorFontSize);
      gfx->setCursor(0, textTop() + 2 - scrollY);
      gfx->print(editorBuffer.substring(0, bufferIndex));
      gfx->fillRect(gfx->getCursorX(), gfx->getCursorY(), max(2, (int)editorFontSize), lh,
                    cursorOn ? 0x07E0 : 0x0000);
    }

    if (millis() - lastHeaderRefresh > 750) {
      lastHeaderRefresh = millis();
      drawHeader();
    }

    if (dirty && millis() - lastAutosaveMs > 20000) {
      saveToDisk();
      drawHeader();
    }

    if (touch.touched()) {
      TS_Point p = touch.getPoint();
      int tx = map(p.x, 200, 3700, 0, 320);
      int ty = map(p.y, 240, 3800, 0, 240);
      if (ty < 18) {
        if (tx >= 188 && tx < 218) changeFont(-1);
        else if (tx >= 218 && tx < 248) changeFont(1);
        else if (tx >= 248 && tx < 284) {
          int action = editorActionMenu();
          if (action == 0) saveToDisk();
          else if (action == 1) saveAs();
          else if (action == 2) renameCurrent();
          else if (action == 3) { if (!dirty || saveToDisk()) { openBrowserRequested = true; inEditor = false; } }
          else if (action == 4) { if (!dirty || saveToDisk()) inEditor = false; }
          if (inEditor) redrawAll();
        } else if (tx >= 284) {
          showKeyboard = !showKeyboard;
          redrawAll();
        }
      } else if (tx >= 312 && ty >= textTop() && ty < viewBottom()) {
        int totalHeight = estimateVisualLines() * lineHeight();
        int trackH = viewBottom() - textTop();
        int maxScroll = max(0, totalHeight - trackH);
        float frac = (float)(ty - textTop()) / (float)trackH;
        scrollY = (int)(maxScroll * constrain(frac, 0.0f, 1.0f));
        drawDocument();
      } else if (showKeyboard && ty >= VK_TOP) {
        if (handleVirtualKeyboardTouch(tx, ty, vkShift) == VK_SHIFT) drawVirtualKeyboard(vkShift);
      }
      delay(180);
    }

    if (lastRawKey != 0) {
      uint8_t rk = lastRawKey;
      uint8_t mods = lastModifiers;
      char c = lastKey;
      lastRawKey = 0;
      lastKey = 0;

      // TAB remains the requested one-key save shortcut. Ctrl+S is also
      // accepted, which is useful on keyboards whose firmware reserves TAB.
      if (rk == 0x2B || (((mods & 0x11) != 0) && rk == 0x16)) {
        saveToDisk();
        drawHeader();
        continue;
      }
      if (rk == 0x3A) { changeFont(-1); continue; } // F1
      if (rk == 0x3B) { changeFont(1); continue; }  // F2
      if (rk == 0x3C) { renameCurrent(); redrawAll(); continue; } // F3
      if (rk == 0x3D) { saveAs(); redrawAll(); continue; }       // F4

      gfx->setTextSize(editorFontSize);
      gfx->setCursor(0, textTop() + 2 - scrollY);
      gfx->print(editorBuffer.substring(0, bufferIndex));
      int16_t oldX = gfx->getCursorX();
      int16_t oldY = gfx->getCursorY();

      if (rk == 0x2A) {
        if (bufferIndex > 0) {
          editorBuffer = editorBuffer.substring(0, bufferIndex - 1) + editorBuffer.substring(bufferIndex);
          bufferIndex--;
          dirty = true;
          drawDocument();
        }
      } else if (rk == 0x4F && bufferIndex < (int)editorBuffer.length()) {
        bufferIndex++;
      } else if (rk == 0x50 && bufferIndex > 0) {
        bufferIndex--;
      } else if (rk == 0x29) {
        if (!dirty || saveToDisk()) inEditor = false;
      } else if (c != 0 || rk == 0x28) {
        char toAdd = (rk == 0x28) ? '\n' : c;
        editorBuffer = editorBuffer.substring(0, bufferIndex) + toAdd + editorBuffer.substring(bufferIndex);
        bufferIndex++;
        dirty = true;
        if (rk == 0x28 || editorFontSize > 1) drawDocument();
        else {
          gfx->setCursor(oldX, oldY);
          gfx->print(editorBuffer.substring(bufferIndex - 1));
        }
      }
    }
    vTaskDelay(pdMS_TO_TICKS(5));
  }
  appLog("INFO", "EDITOR", "fechado path=%s bytes=%u dirty=%d heap=%u",
         fullPath.c_str(), (unsigned)editorBuffer.length(), dirty,
         (unsigned)ESP.getFreeHeap());
  (void)openBrowserRequested; // returning always reveals the explorer
  fullRedraw();
}

void newDocumentFlow() {
  if (!ensureDirectory("/Documents")) {
    gfx->fillScreen(0x0000);
    gfx->setTextSize(2);
    gfx->setTextColor(0xF800);
    gfx->setCursor(8, 40);
    gfx->println("ERRO AO SALVAR");
    gfx->setTextSize(1);
    gfx->printf("Falha em %s:/Documents\n", activeStorageName());
    delay(2500);
    return;
  }
  String previousPath = currentPath;
  currentPath = "/Documents";
  String suggested = getNewFileName();
  String entered = inputPrompt("Nome do arquivo:", suggested);
  String name = normalizeTextFileName(entered);
  if (!name.length()) {
    currentPath = previousPath;
    return;
  }
  String path = joinPath(currentPath, name);
  if (docFS().exists(path)) {
    gfx->fillScreen(0x0000);
    gfx->setTextSize(2);
    gfx->setTextColor(0xF800);
    gfx->setCursor(8, 50);
    gfx->println("NOME JA EXISTE");
    delay(2000);
    currentPath = previousPath;
    return;
  }
  String error;
  if (!saveTextAtomic(path, "", error)) {
    gfx->fillScreen(0x0000);
    gfx->setTextSize(2);
    gfx->setTextColor(0xF800);
    gfx->setCursor(8, 40);
    gfx->println("ERRO AO CRIAR");
    gfx->setTextSize(1);
    gfx->setCursor(8, 75);
    gfx->println(error);
    delay(2500);
    currentPath = previousPath;
    return;
  }
  runEditor(name);
  currentPath = previousPath;
}

// ===================== SD FIRMWARE SWAP =====================
// Flashes /system/update.bin from the SD card into the OTA slot. This is
// how the Writer and Sync profiles exchange places without Wi-Fi: export
// each profile's .bin, keep them on the card, copy the desired one to
// /system/update.bin and trigger this from the Config app.
#define SD_FIRMWARE_PATH "/system/update.bin"

void flashFirmwareFromSd() {
  gfx->fillScreen(0x0000);
  if (!sdMounted) {
    gfx->setTextSize(2);
    gfx->setTextColor(0xF800);
    gfx->setCursor(10, 20);
    gfx->println("SD NAO MONTADO");
    appLog("ERRO", "UPDATE", "firmware SD recusado: cartao nao montado");
    delay(2500);
    return;
  }
  File f = SD.open(SD_FIRMWARE_PATH, FILE_READ);
  gfx->setTextSize(2);
  gfx->setCursor(10, 20);
  if (!f) {
    gfx->setTextColor(0xF800);
    gfx->println("update.bin nao");
    gfx->println("encontrado em /system");
    appLog("ERRO", "UPDATE", "arquivo ausente: %s", SD_FIRMWARE_PATH);
    delay(2500);
    return;
  }
  size_t size = f.size();
  gfx->setTextColor(0x07E0);
  gfx->printf("Gravando %u bytes...\n", (unsigned)size);
  gfx->setTextSize(1);
  gfx->println("NAO desligue o aparelho.");
  bool ok = Update.begin(size);
  if (ok) {
    size_t written = Update.writeStream(f);
    ok = (written == size) && Update.end(true);
  }
  f.close();
  if (ok) {
    appLog("OK", "UPDATE", "firmware SD gravado: %u bytes", (unsigned)size);
    gfx->setTextSize(2);
    gfx->setTextColor(0x07E0);
    gfx->println("OK! Reiniciando...");
    delay(1200);
    ESP.restart();
  } else {
    appLog("ERRO", "UPDATE", "falhou: %s", Update.errorString());
    gfx->setTextSize(2);
    gfx->setTextColor(0xF800);
    gfx->println("FALHOU:");
    gfx->println(Update.errorString());
    Update.abort();
    delay(3000);
  }
}

// ===================== SD BACKUP =====================
// Copies /Documents into a fresh timestamped-by-count folder under /Backup
// on the same card - there is no network path anymore, so this is the
// safety net against an accidental delete or a bad edit while writing.
static bool copySingleFile(fs::FS &srcFs, const String &src,
                           fs::FS &dstFs, const String &dst) {
  File in = srcFs.open(src, FILE_READ);
  if (!in) {
    appLog("ERRO", "BACKUP", "nao abriu origem: %s", src.c_str());
    return false;
  }
  dstFs.remove(dst);
  File out = dstFs.open(dst, FILE_WRITE);
  if (!out) {
    in.close();
    appLog("ERRO", "BACKUP", "nao abriu destino: %s", dst.c_str());
    return false;
  }
  uint8_t buf[256];
  size_t total = 0;
  while (in.available()) {
    int n = in.read(buf, sizeof(buf));
    if (n <= 0) break;
    size_t w = out.write(buf, n);
    total += w;
    if (w != (size_t)n) break;
  }
  out.flush();
  in.close();
  out.close();
  appLog("INFO", "BACKUP", "%s -> %s (%u bytes)", src.c_str(), dst.c_str(),
         (unsigned)total);
  return true;
}

static bool copyDirRecursive(fs::FS &srcFs, const String &srcDir,
                             fs::FS &dstFs, const String &dstDir) {
  if (!ensureDirectoryOn(dstFs, dstDir, "SD")) return false;
  File dir = srcFs.open(srcDir);
  if (!dir || !dir.isDirectory()) {
    if (dir) dir.close();
    appLog("ERRO", "BACKUP", "origem nao e pasta: %s", srcDir.c_str());
    return false;
  }
  bool allOk = true;
  File entry = dir.openNextFile();
  while (entry) {
    String name = entry.name();
    int slash = name.lastIndexOf('/');
    if (slash >= 0) name = name.substring(slash + 1);
    bool isDir = entry.isDirectory();
    entry.close();
    String s = joinPath(srcDir, name);
    String d = joinPath(dstDir, name);
    bool ok = isDir ? copyDirRecursive(srcFs, s, dstFs, d)
                    : copySingleFile(srcFs, s, dstFs, d);
    if (!ok) allOk = false;
    entry = dir.openNextFile();
  }
  dir.close();
  return allOk;
}

void backupDocumentsToSd() {
  gfx->fillScreen(0x0000);
  gfx->setTextSize(2);
  gfx->setTextColor(0x07E0);
  gfx->setCursor(10, 20);
  gfx->println("Fazendo backup...");

  if (!sdWritable) {
    gfx->setTextColor(0xF800);
    gfx->println("SD nao gravavel.");
    appLog("ERRO", "BACKUP", "cancelado: SD nao gravavel");
    delay(2200);
    return;
  }
  if (!docFS().exists("/Documents")) {
    gfx->setTextColor(0xF800);
    gfx->println("Nada em /Documents.");
    delay(2000);
    return;
  }
  ensureDirectoryOn(SD, "/Backup", "SD");
  int n = 1;
  String dst;
  do {
    dst = "/Backup/backup_" + String(n);
    n++;
  } while (SD.exists(dst));

  bool ok = copyDirRecursive(docFS(), "/Documents", SD, dst);
  gfx->setTextColor(ok ? 0x07E0 : 0xF800);
  gfx->setCursor(10, 60);
  gfx->println(ok ? "Feito!" : "Backup incompleto");
  gfx->setTextSize(1);
  gfx->setCursor(10, 90);
  gfx->printf("Origem: %s\n", activeStorageName());
  gfx->setCursor(10, 105);
  gfx->printf("Destino: %s\n", dst.c_str());
  appLog(ok ? "OK" : "ERRO", "BACKUP", "origem=%s destino=%s",
         activeStorageName(), dst.c_str());
  unsigned long start = millis();
  while (millis() - start < 8000 && !touch.touched()) {
    checkPowerButton();
    delay(50);
  }
}

static const char *resetReasonName(esp_reset_reason_t reason) {
  switch (reason) {
    case ESP_RST_POWERON: return "POWERON";
    case ESP_RST_EXT: return "EXTERNO";
    case ESP_RST_SW: return "SOFTWARE";
    case ESP_RST_PANIC: return "PANIC";
    case ESP_RST_INT_WDT: return "INT_WDT";
    case ESP_RST_TASK_WDT: return "TASK_WDT";
    case ESP_RST_WDT: return "WDT";
    case ESP_RST_DEEPSLEEP: return "DEEPSLEEP";
    case ESP_RST_BROWNOUT: return "BROWNOUT";
    default: return "OUTRO";
  }
}

static void writeDiagnosticText(Print &out) {
  out.println("S3OS Writer v11.1 - diagnostico");
  out.printf("idf=%s arduino=%u.%u.%u\n", esp_get_idf_version(),
             ESP_ARDUINO_VERSION_MAJOR, ESP_ARDUINO_VERSION_MINOR,
             ESP_ARDUINO_VERSION_PATCH);
  out.printf("uptime_ms=%lu cpu_mhz=%u task_stack_watermark=%u\n",
             (unsigned long)millis(), (unsigned)getCpuFrequencyMhz(),
             (unsigned)uxTaskGetStackHighWaterMark(nullptr));
  out.printf("reset=%s (%d)\n", resetReasonName(esp_reset_reason()),
             (int)esp_reset_reason());
  out.printf("chip=%s rev=%u cores=%u flash=%luMB\n", ESP.getChipModel(),
             ESP.getChipRevision(), ESP.getChipCores(),
             (unsigned long)(ESP.getFlashChipSize() / (1024UL * 1024UL)));
  out.printf("heap_free=%u heap_min=%u largest_8bit=%u\n",
             (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMinFreeHeap(),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
  out.printf("sketch=%u free_sketch=%u\n", (unsigned)ESP.getSketchSize(),
             (unsigned)ESP.getFreeSketchSpace());
  out.printf("littlefs_ready=%d littlefs_writable=%d total=%u used=%u\n", littleFsReady, littleFsWritable,
             littleFsReady ? (unsigned)LittleFS.totalBytes() : 0,
             littleFsReady ? (unsigned)LittleFS.usedBytes() : 0);
  out.printf("sd_mounted=%d sd_writable=%d sd_freq=%lu card_type=%u size=%llu used=%llu\n",
             sdMounted, sdWritable, (unsigned long)sdActiveFrequency,
             sdMounted ? (unsigned)SD.cardType() : 0,
             sdMounted ? (unsigned long long)SD.cardSize() : 0ULL,
             sdMounted ? (unsigned long long)SD.usedBytes() : 0ULL);
  out.printf("storage_pref=%s storage_active=%s path=%s\n",
             storagePreferenceName(), activeStorageName(), currentPath.c_str());
  out.printf("bluetooth_keyboard=%d target=%s\n", keyboardConnected,
             targetDeviceName[0] ? targetDeviceName : "qualquer");
  out.printf("editor_font=%u editor_open=%d buffer_bytes=%u\n",
             (unsigned)editorFontSize, inEditor, (unsigned)editorBuffer.length());
  out.printf("last_storage_error=%s\n", lastStorageError.c_str());
  out.printf("last_littlefs_error=%s\n", lastLittleFsError.c_str());
  out.printf("last_sd_error=%s\n", lastSdError.c_str());
  out.printf("heap_integrity=%d\n", heap_caps_check_integrity_all(false));
  out.println("--- LOG RECENTE ---");
  uint16_t count = appLogSize();
  for (uint16_t i = 0; i < count; i++) out.println(appLogAt(i));
}

static bool writeDiagnosticReportTo(fs::FS &fs, const String &path,
                                    const char *tag) {
  fs.remove(path);
  File f = fs.open(path, FILE_WRITE);
  if (!f) {
    appLog("ERRO", "DIAG", "nao abriu %s em %s", path.c_str(), tag);
    return false;
  }
  writeDiagnosticText(f);
  f.flush();
  f.close();
  appLog("OK", "DIAG", "relatorio salvo em %s:%s", tag, path.c_str());
  return true;
}

static bool saveDiagnosticReports() {
  bool ok = false;
  if (littleFsReady) {
    ensureDirectoryOn(LittleFS, "/system", "LFS");
    ok = writeDiagnosticReportTo(LittleFS, "/system/diagnostico.txt", "LFS") || ok;
  }
  if (sdWritable) {
    ensureDirectoryOn(SD, "/system", "SD");
    ok = writeDiagnosticReportTo(SD, "/system/diagnostico.txt", "SD") || ok;
  }
  return ok;
}

static bool runGeneralSelfTest() {
  appLog("INFO", "SELFTEST", "inicio heap=%u stack=%u",
         (unsigned)ESP.getFreeHeap(),
         (unsigned)uxTaskGetStackHighWaterMark(nullptr));
  bool heapOk = heap_caps_check_integrity_all(true);
  appLog(heapOk ? "OK" : "ERRO", "SELFTEST", "integridade heap=%d", heapOk);

  String lfsError;
  bool lfsOk = littleFsReady && fsWriteTest(LittleFS, "LFS-TEST", lfsError);
  littleFsWritable = lfsOk;
  lastLittleFsError = lfsOk ? "" : (littleFsReady ? lfsError : "nao montado");
  appLog(lfsOk ? "OK" : "ERRO", "SELFTEST", "LittleFS=%d erro=%s",
         lfsOk, lastLittleFsError.c_str());

  bool sdOk = initSdWithDiagnostics();
  applyStoragePreference(false);
  appLog(sdOk ? "OK" : "WARN", "SELFTEST",
         "SD=%d mounted=%d freq=%luMHz erro=%s", sdOk, sdMounted,
         (unsigned long)(sdActiveFrequency / 1000000UL), lastSdError.c_str());
  appLog("INFO", "SELFTEST", "BT=%d backend=%s heap_final=%u",
         keyboardConnected, activeStorageName(), (unsigned)ESP.getFreeHeap());
  return heapOk && lfsOk;
}

void diagnosticsScreen() {
  clearKeyboardState();
  int offset = max(0, (int)appLogSize() - 7);
  String flashMessage = "";
  unsigned long flashUntil = 0;
  bool running = true;
  bool redraw = true;

  auto draw = [&]() {
    gfx->fillScreen(0x0000);
    gfx->setTextSize(2);
    gfx->setTextColor(0x07E0);
    gfx->setCursor(6, 4);
    gfx->print("DIAGNOSTICO");
    gfx->setTextSize(1);
    gfx->setTextColor(0xFFFF);
    gfx->setCursor(6, 24);
    gfx->printf("Heap %u / min %u  BT:%s\n", (unsigned)ESP.getFreeHeap(),
                (unsigned)ESP.getMinFreeHeap(), keyboardConnected ? "ON" : "OFF");
    gfx->setCursor(6, 36);
    gfx->printf("LFS:%s %u/%uKB SD:%s %luMHz\n",
                littleFsWritable ? "RW" : (littleFsReady ? "ERRO" : "OFF"),
                littleFsReady ? (unsigned)(LittleFS.usedBytes() / 1024) : 0,
                littleFsReady ? (unsigned)(LittleFS.totalBytes() / 1024) : 0,
                sdWritable ? "RW" : (sdMounted ? "RO/ERRO" : "OFF"),
                (unsigned long)(sdActiveFrequency / 1000000UL));
    gfx->setCursor(6, 48);
    gfx->printf("Arquivos: %s  modo:%s\n", activeStorageName(), storagePreferenceName());
    gfx->setCursor(6, 60);
    String err = lastStorageError.length() ? lastStorageError : "sem erro de armazenamento";
    if (err.length() > 50) err = err.substring(0, 50);
    gfx->setTextColor(lastStorageError.length() ? 0xF800 : 0x07E0);
    gfx->print(err);
    gfx->drawFastHLine(0, 73, 320, 0x4208);

    uint16_t count = appLogSize();
    int maxOffset = max(0, (int)count - 7);
    offset = constrain(offset, 0, maxOffset);
    gfx->setTextColor(0xFFFF);
    for (int row = 0; row < 7; row++) {
      int idx = offset + row;
      if (idx >= count) break;
      String line = appLogAt(idx);
      if (line.length() > 51) line = line.substring(0, 51);
      gfx->setCursor(3, 78 + row * 15);
      gfx->print(line);
    }
    if (millis() < flashUntil) {
      gfx->setTextColor(0xFFE0);
      gfx->setCursor(3, 186);
      gfx->print(flashMessage);
    }
    const char *labels[] = { "CIMA", "BAIXO", "TESTAR", "SALVAR", "VOLTAR" };
    for (int i = 0; i < 5; i++) {
      int x = i * 64;
      gfx->fillRect(x, 207, 63, 32, 0x2104);
      uint16_t accent = (i == 2) ? 0xFFE0 : ((i == 3) ? 0x07E0 : 0xFFFF);
      gfx->drawRect(x, 207, 63, 32, accent);
      gfx->setTextColor(accent);
      gfx->setCursor(x + 7, 219);
      gfx->print(labels[i]);
    }
    redraw = false;
  };

  while (running) {
    checkPowerButton();
    if (redraw) draw();
    if (kbdY) {
      offset += kbdY > 0 ? 1 : -1;
      kbdY = 0;
      redraw = true;
    }
    if (kbdBack || lastRawKey == 0x29) {
      kbdBack = false;
      lastRawKey = 0;
      running = false;
    }
    if (touch.touched()) {
      TS_Point p = touch.getPoint();
      int tx = map(p.x, 200, 3700, 0, 320);
      int ty = map(p.y, 240, 3800, 0, 240);
      if (ty >= 207) {
        int zone = constrain(tx / 64, 0, 4);
        if (zone == 0) offset--;
        else if (zone == 1) offset++;
        else if (zone == 2) {
          bool ok = runGeneralSelfTest();
          flashMessage = ok ? "Autoteste concluido" : "Autoteste encontrou falha";
          flashUntil = millis() + 3000;
          offset = max(0, (int)appLogSize() - 7);
        } else if (zone == 3) {
          bool ok = saveDiagnosticReports();
          flashMessage = ok ? "Relatorio salvo em /system" : "Falha ao salvar relatorio";
          flashUntil = millis() + 2500;
        } else running = false;
        redraw = true;
      }
      delay(180);
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
  clearKeyboardState();
}

void storageSettingsScreen() {
  clearKeyboardState();
  int selected = 0;
  bool running = true;
  bool redraw = true;
  String status = "";

  auto choose = [&](int index) {
    if (index == 0) storagePreference = StoragePreference::AUTO;
    else if (index == 1) storagePreference = StoragePreference::INTERNAL;
    else if (index == 2) storagePreference = StoragePreference::SD;
    else if (index == 3) {
      status = "Testando SD...";
      redraw = true;
      initSdWithDiagnostics();
    } else {
      running = false;
      return;
    }
    if (index <= 3) {
      saveStoragePreference();
      applyStoragePreference(true);
      status = "Ativo: " + String(activeStorageName());
      redraw = true;
    }
  };

  auto draw = [&]() {
    gfx->fillScreen(0x0000);
    gfx->setTextSize(2);
    gfx->setTextColor(0x07E0);
    gfx->setCursor(8, 5);
    gfx->print("ARMAZENAMENTO");
    gfx->setTextSize(1);
    gfx->setTextColor(0xFFFF);
    gfx->setCursor(8, 28);
    gfx->printf("Preferencia: %s | ativo: %s\n", storagePreferenceName(), activeStorageName());
    gfx->setCursor(8, 40);
    gfx->printf("SD: %s | LFS livre: %uKB\n",
                sdWritable ? "gravavel" : (sdMounted ? "erro escrita" : "ausente"),
                littleFsReady ? (unsigned)((LittleFS.totalBytes() - LittleFS.usedBytes()) / 1024) : 0);
    const char *labels[] = { "AUTO", "MEMORIA INTERNA", "CARTAO SD", "TESTAR SD", "VOLTAR" };
    for (int i = 0; i < 5; i++) {
      int y = 58 + i * 34;
      gfx->fillRect(8, y, 304, 29, i == selected ? 0x07E0 : 0x2104);
      gfx->drawRect(8, y, 304, 29, 0xFFFF);
      gfx->setTextSize(2);
      gfx->setTextColor(i == selected ? 0x0000 : 0xFFFF);
      gfx->setCursor(18, y + 7);
      gfx->print(labels[i]);
    }
    if (status.length()) {
      gfx->setTextSize(1);
      gfx->setTextColor(0xFFE0);
      gfx->setCursor(8, 230);
      gfx->print(status);
    }
    redraw = false;
  };

  while (running) {
    checkPowerButton();
    if (redraw) draw();
    if (kbdY) {
      selected = constrain(selected + (kbdY > 0 ? 1 : -1), 0, 4);
      kbdY = 0;
      redraw = true;
    }
    if (kbdEnter) {
      kbdEnter = false;
      choose(selected);
    }
    if (kbdBack || lastRawKey == 0x29) {
      kbdBack = false;
      lastRawKey = 0;
      running = false;
    }
    if (touch.touched()) {
      TS_Point p = touch.getPoint();
      int tx = map(p.x, 200, 3700, 0, 320);
      int ty = map(p.y, 240, 3800, 0, 240);
      if (tx >= 8 && tx <= 312 && ty >= 58 && ty < 58 + 5 * 34) {
        int hit = (ty - 58) / 34;
        if (hit >= 0 && hit < 5) {
          selected = hit;
          choose(hit);
        }
      }
      delay(180);
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
  clearKeyboardState();
}

// ===================== SETTINGS EM BOTOES =====================
void settingsMenu() {
  clearKeyboardState();
  bool running = true;
  int selected = 0;
  bool redraw = true;
  const int count = 8;
  const char *labels[count] = {
    "BLUETOOTH", "TECLADO", "ARMAZEN.", "DIAGNOSTICO",
    "BACKUP SD", "FIRMWARE SD", "TESTAR SD", "VOLTAR"
  };

  auto activate = [&](int index) {
    appLog("INFO", "CFG", "botao=%s", labels[index]);
    if (index == 0) btDeviceBrowser();
    else if (index == 1) {
      String n = inputPrompt("Nome do teclado (vazio=qualquer):", targetDeviceName);
      saveTargetName(n);
    } else if (index == 2) storageSettingsScreen();
    else if (index == 3) diagnosticsScreen();
    else if (index == 4) backupDocumentsToSd();
    else if (index == 5) flashFirmwareFromSd();
    else if (index == 6) {
      initSdWithDiagnostics();
      applyStoragePreference(false);
    } else running = false;
    redraw = true;
  };

  auto draw = [&]() {
    gfx->fillScreen(0x0000);
    gfx->setTextSize(2);
    gfx->setTextColor(0x07E0);
    gfx->setCursor(8, 4);
    gfx->print("CONFIG");
    gfx->setTextSize(1);
    gfx->setTextColor(0xFFFF);
    gfx->setCursor(100, 8);
    gfx->printf("BT:%s  ARQ:%s  SD:%s", keyboardConnected ? "ON" : "...",
                activeStorageName(), sdWritable ? "RW" : (sdMounted ? "ERRO" : "OFF"));

    for (int i = 0; i < count; i++) {
      int col = i % 2;
      int row = i / 2;
      int x = 6 + col * 157;
      int y = 34 + row * 49;
      int w = 151;
      int h = 42;
      uint16_t border = (i == 3) ? 0xFFE0 : ((i == 7) ? 0xF800 : 0x07E0);
      gfx->fillRect(x, y, w, h, i == selected ? border : 0x2104);
      gfx->drawRect(x, y, w, h, border);
      gfx->setTextSize(1);
      gfx->setTextColor(i == selected ? 0x0000 : 0xFFFF);
      int textW = strlen(labels[i]) * 6;
      gfx->setCursor(x + max(4, (w - textW) / 2), y + 17);
      gfx->print(labels[i]);
    }
    gfx->setTextSize(1);
    gfx->setTextColor(lastStorageError.length() ? 0xF800 : 0x4208);
    gfx->setCursor(6, 232);
    String footer = lastStorageError.length() ? lastStorageError : "Setas/Enter ou toque nos botoes";
    if (footer.length() > 51) footer = footer.substring(0, 51);
    gfx->print(footer);
    redraw = false;
  };

  while (running) {
    checkPowerButton();
    if (redraw) draw();
    if (kbdX || kbdY) {
      int col = selected % 2;
      int row = selected / 2;
      if (kbdX) col = constrain(col + (kbdX > 0 ? 1 : -1), 0, 1);
      if (kbdY) row = constrain(row + (kbdY > 0 ? 1 : -1), 0, 3);
      selected = row * 2 + col;
      kbdX = 0;
      kbdY = 0;
      redraw = true;
    }
    if (kbdEnter) {
      kbdEnter = false;
      activate(selected);
    }
    if (kbdBack || lastRawKey == 0x29) {
      kbdBack = false;
      lastRawKey = 0;
      running = false;
    }
    if (touch.touched()) {
      TS_Point p = touch.getPoint();
      int tx = map(p.x, 200, 3700, 0, 320);
      int ty = map(p.y, 240, 3800, 0, 240);
      if (ty >= 34 && ty < 34 + 4 * 49) {
        int col = tx >= 160 ? 1 : 0;
        int row = (ty - 34) / 49;
        int hit = row * 2 + col;
        if (hit >= 0 && hit < count) {
          selected = hit;
          activate(hit);
        }
      }
      delay(180);
    }
    vTaskDelay(pdMS_TO_TICKS(30));
  }
  clearKeyboardState();
}

// ===================== DESKTOP =====================
static int tileX(int index) { return 20 + (index % 4) * 75; }
static int tileY(int index) { return 50 + (index / 4) * 90; }

// Fixed tiles: 0 Files, 1 Editor, 2 Config.
static const int kTileCount = 3;

void desktopMenu() {
  int selectedApp = 0;
  bool redraw = true;
  const char *tileNames[kTileCount] = { "Files", "Editor", "Config" };
  const char *tileGlyphs[kTileCount] = { "DIR", "DOC", "CFG" };

  auto drawIcons = [&]() {
    gfx->fillScreen(0x0000);
    gfx->setTextColor(0xFFFF);
    gfx->setTextSize(3);
    gfx->setCursor(10, 10);
    gfx->print("S3 OS");
    // Bluetooth stays on and visible at all times - this is the only radio
    // in this build, so its state is always worth showing at a glance.
    gfx->setTextSize(1);
    gfx->setTextColor(keyboardConnected ? 0x07E0 : 0xFFE0);
    gfx->setCursor(270, 5);
    gfx->print(keyboardConnected ? "BT:ON" : "BT:...");

    for (int i = 0; i < kTileCount; i++) {
      int x = tileX(i), y = tileY(i);
      if (selectedApp == i) gfx->drawRect(x - 2, y - 2, 64, 64, 0xFFFF);
      gfx->drawRect(x, y, 60, 60, 0x07E0);
      gfx->setCursor(x + 8, y + 20);
      gfx->setTextSize(2);
      gfx->setTextColor(0x07E0);
      gfx->print(tileGlyphs[i]);
      gfx->setCursor(x, y + 65);
      gfx->setTextSize(1);
      gfx->setTextColor(0xFFFF);
      gfx->print(tileNames[i]);
    }
  };

  auto activateTile = [&](int index) {
    beep(1000, 50);
    if (index == 1) {
      newDocumentFlow();
      redraw = true;
    } else if (index == 2) {
      settingsMenu();
      redraw = true;
    }
    // index 0 (Files) is handled by the caller: it returns to the explorer.
  };

  while (true) {
    checkPowerButton();
    if (redraw) {
      drawIcons();
      redraw = false;
    }

    if (kbdX != 0 || kbdY != 0) {
      int oldSel = selectedApp;
      if (kbdX != 0) {
        selectedApp = constrain(selectedApp + kbdX, 0, kTileCount - 1);
        kbdX = 0;
      }
      if (kbdY != 0) {
        kbdY = 0;  // single row of tiles; vertical nav does nothing
      }
      if (oldSel != selectedApp) {
        beep(800, 5);
        redraw = true;
      }
      delay(150);
    }

    if (kbdEnter) {
      kbdEnter = false;
      if (selectedApp == 0) return;  // Open Files
      activateTile(selectedApp);
    }

    if (touch.touched()) {
      TS_Point p = touch.getPoint();
      int tx = map(p.x, 200, 3700, 0, 320);
      int ty = map(p.y, 240, 3800, 0, 240);

      for (int i = 0; i < kTileCount; i++) {
        int x = tileX(i), y = tileY(i);
        if (tx >= x && tx <= x + 60 && ty >= y && ty <= y + 60) {
          selectedApp = i;
          if (i == 0) {
            delay(200);
            return;
          }
          activateTile(i);
          break;
        }
      }
      delay(200);
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

// ===================== CORE SETUP =====================
void setup() {
  Serial.begin(115200);
  delay(50);
  appLog("INFO", "BUILD", "S3OS Writer v11.1 - LittleFS fallback + diagnosticos");
  appLog("INFO", "BUILD", "ESP-IDF=%s Arduino=%u.%u.%u",
         esp_get_idf_version(), ESP_ARDUINO_VERSION_MAJOR,
         ESP_ARDUINO_VERSION_MINOR, ESP_ARDUINO_VERSION_PATCH);
  appLog("INFO", "BOOT", "reset=%s chip=%s rev=%u cores=%u flash=%luMB",
         resetReasonName(esp_reset_reason()), ESP.getChipModel(),
         ESP.getChipRevision(), ESP.getChipCores(),
         (unsigned long)(ESP.getFlashChipSize() / (1024UL * 1024UL)));

  gpio_hold_dis((gpio_num_t)LED_RED);
  gpio_hold_dis((gpio_num_t)LED_GREEN);
  gpio_deep_sleep_hold_dis();

  pinMode(LED_RED, OUTPUT);
  pinMode(LED_GREEN, OUTPUT);
  pinMode(LED_BLUE, OUTPUT);
  digitalWrite(LED_RED, HIGH);
  digitalWrite(LED_BLUE, HIGH);
  digitalWrite(LED_GREEN, LOW);

  pinMode(0, INPUT_PULLUP);
  gfx->begin(TFT_SPI_FREQUENCY);
  gfx->setRotation(1);
  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, HIGH);
  buzzerBegin();

  touch.begin();
  touch.setRotation(1);
  gfx->invertDisplay(true);
  delay(100);

  gfx->fillScreen(0x0000);
  gfx->setTextColor(0x07E0);
  gfx->setTextSize(2);
  gfx->setCursor(8, 12);
  gfx->println("S3OS Writer v11.1");
  gfx->setTextSize(1);
  gfx->setTextColor(0xFFFF);
  gfx->setCursor(8, 42);
  gfx->println("Inicializando memoria interna...");

  bool internalWritable = initLittleFs();
  if (internalWritable) {
    loadEditorPreferences();
    loadTargetName();
    loadStoragePreference();
  }

  gfx->setCursor(8, 58);
  gfx->println("Diagnosticando cartao SD...");
  initSdWithDiagnostics();
  applyStoragePreference(false);

  appLog("INFO", "MEM", "heap=%u min=%u largest=%u sketch=%u",
         (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMinFreeHeap(),
         (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
         (unsigned)ESP.getSketchSize());

  if (!littleFsWritable && !sdWritable) {
    gfx->fillScreen(0x0000);
    gfx->setTextColor(0xF800);
    gfx->setTextSize(2);
    gfx->setCursor(8, 25);
    gfx->println("SEM ARMAZENAMENTO");
    gfx->setTextSize(1);
    gfx->setCursor(8, 60);
    gfx->println("LittleFS e SD indisponiveis.");
    gfx->println("Abra Config > Diagnostico.");
    appLog("FATAL", "STORAGE", "nenhum backend gravavel");
    delay(2500);
  } else {
    gfx->setCursor(8, 78);
    gfx->setTextColor(0x07E0);
    gfx->printf("Arquivos: %s\n", activeStorageName());
    gfx->setCursor(8, 92);
    gfx->setTextColor(sdWritable ? 0x07E0 : 0xFFE0);
    gfx->printf("SD: %s\n", sdWritable ? "gravavel" : (sdMounted ? "montado sem escrita" : "ausente"));
    delay(900);
  }

  BaseType_t bleTaskResult = xTaskCreatePinnedToCore(
      BLETaskCode, "BLETask", BLE_TASK_STACK, nullptr, 1, nullptr, 0);
  if (bleTaskResult != pdPASS) {
    appLog("FATAL", "BT", "falha ao criar tarefa BLE/HID");
  } else {
    appLog("OK", "BT", "tarefa BLE/HID criada, stack=%u", (unsigned)BLE_TASK_STACK);
  }

  desktopMenu();
  fullRedraw();
}

// ===================== FILE EXPLORER LOOP =====================
void loop() {
  checkPowerButton();

  static int lastTouchY = -1;
  static int lastTouchX = -1;
  static unsigned long touchStartTime = 0;
  static bool isSwiping = false;

  if (touch.touched()) {
    TS_Point p = touch.getPoint();
    int ty = map(p.y, 240, 3800, 0, 240);
    int tx = map(p.x, 200, 3700, 0, 320);
    lastTouchX = tx;
    if (lastTouchY == -1) {
      lastTouchY = ty;
      touchStartTime = millis();
      isSwiping = false;
    } else {
      int dy = ty - lastTouchY;
      if (dy > 20) {
        kbdY = -1;
        lastTouchY = ty;
        isSwiping = true;
      } else if (dy < -20) {
        kbdY = 1;
        lastTouchY = ty;
        isSwiping = true;
      }
    }
  } else {
    if (lastTouchY != -1) {
      if (!isSwiping && (millis() - touchStartTime) < 300) {
        if (lastTouchY >= NAV_BAR_Y) {
          handleNavBarTouch(lastTouchX, lastTouchY);
        } else if (lastTouchY >= ACTION_BAR_Y) {
          handleActionBarTouch(lastTouchX, lastTouchY);
        } else if (lastTouchY > 45) {
          int idx = (lastTouchY - 45) / 24;
          if (idx >= 0 && idx < EXPLORER_ROWS && (idx + displayOffset) < fileCount) {
            if (cursor == idx + displayOffset) kbdEnter = true;
            else {
              cursor = idx + displayOffset;
              fullRedraw();
            }
          }
        }
      }
      lastTouchY = -1;
    }
  }

  if (kbdY != 0) {
    int oldCursor = cursor;
    if (fileCount <= 0) cursor = 0;
    else cursor = constrain(cursor + kbdY, 0, fileCount - 1);
    if (cursor < displayOffset) {
      displayOffset = cursor;
      fullRedraw();
    } else if (cursor >= displayOffset + EXPLORER_ROWS) {
      displayOffset = cursor - (EXPLORER_ROWS - 1);
      fullRedraw();
    } else if (oldCursor != cursor) {
      drawFileLine(oldCursor - displayOffset, false);
      drawFileLine(cursor - displayOffset, true);
    }
    kbdY = 0;
    delay(150);
  }

  // Touch actions and keyboard shortcuts share the same code path.  This
  // avoids the old behaviour where a touch-only user could navigate but had
  // no visible file-management commands.
  ExplorerAction action = pendingExplorerAction;
  pendingExplorerAction = EXPLORER_ACTION_NONE;
  if (lastRawKey == 0x11) { action = EXPLORER_ACTION_NEW_FILE; lastRawKey = 0; } // N
  else if (lastRawKey == 0x10) { action = EXPLORER_ACTION_NEW_FOLDER; lastRawKey = 0; } // M
  else if (lastRawKey == 0x15) { action = EXPLORER_ACTION_RENAME; lastRawKey = 0; } // R
  else if (lastRawKey == 0x07) { action = EXPLORER_ACTION_DELETE; lastRawKey = 0; } // D

  auto selectedEntryInfo = [&](String &name, bool &isDir) -> bool {
    name = "";
    isDir = false;
    if (fileCount <= 0 || cursor < 0 || cursor >= fileCount) return false;
    File entry = visibleEntryAt(currentPath, cursor);
    if (!entry) return false;
    name = entry.name();
    int slash = name.lastIndexOf('/');
    if (slash >= 0) name = name.substring(slash + 1);
    isDir = entry.isDirectory();
    entry.close();
    return name.length() > 0;
  };

  if (action == EXPLORER_ACTION_NEW_FILE) {
    clearKeyboardState();
    String suggested = getNewFileName();
    String name = normalizeTextFileName(inputPrompt("Nome do arquivo:", suggested));
    clearKeyboardState();
    if (name.length()) {
      String path = joinPath(currentPath, name);
      if (docFS().exists(path)) {
        setExplorerStatus("Ja existe: " + name, 0xF800, 3500);
      } else {
        String error;
        if (saveTextAtomic(path, "", error)) {
          setExplorerStatus("Criado: " + name, 0x07E0);
          runEditor(name);
        } else {
          setExplorerStatus("Erro ao criar: " + error, 0xF800, 4500);
          appLog("ERRO", "FILES", "novo arquivo falhou em %s: %s", activeStorageName(), error.c_str());
        }
      }
      cursor = 0;
      displayOffset = 0;
      fullRedraw();
    } else {
      setExplorerStatus("Criacao cancelada", 0xFFE0);
      fullRedraw();
    }
  } else if (action == EXPLORER_ACTION_NEW_FOLDER) {
    clearKeyboardState();
    String folderName = sanitizeFileName(inputPrompt("Nome da pasta:"));
    clearKeyboardState();
    if (folderName.length()) {
      String folderPath = joinPath(currentPath, folderName);
      if (docFS().exists(folderPath)) {
        setExplorerStatus("Ja existe: " + folderName, 0xF800, 3500);
      } else if (ensureDirectory(folderPath)) {
        setExplorerStatus("Pasta criada: " + folderName, 0x07E0, 3000);
        appLog("OK", "FILES", "pasta criada em %s: %s", activeStorageName(), folderPath.c_str());
      } else {
        setExplorerStatus("Erro ao criar pasta", 0xF800, 4500);
        appLog("ERRO", "FILES", "mkdir falhou em %s: %s", activeStorageName(), folderPath.c_str());
      }
    } else {
      setExplorerStatus("Criacao cancelada", 0xFFE0);
    }
    cursor = 0;
    displayOffset = 0;
    fullRedraw();
  } else if (action == EXPLORER_ACTION_RENAME) {
    String oldName;
    bool isDir = false;
    if (!selectedEntryInfo(oldName, isDir)) {
      setExplorerStatus("Nenhum item selecionado", 0xFFE0);
      fullRedraw();
    } else {
      clearKeyboardState();
      String newName = sanitizeFileName(inputPrompt("Renomear para:", oldName));
      clearKeyboardState();
      if (newName.length() && newName != oldName) {
        // Preserve a text extension when the user renames a regular document
        // but enters only a base name.
        if (!isDir && oldName.endsWith(".txt") && newName.indexOf('.') < 0) newName += ".txt";
        String oldPath = joinPath(currentPath, oldName);
        String newPath = joinPath(currentPath, newName);
        if (docFS().exists(newPath)) {
          setExplorerStatus("Destino ja existe", 0xF800, 3500);
        } else if (docFS().rename(oldPath, newPath)) {
          setExplorerStatus("Renomeado para " + newName, 0x07E0, 3000);
          appLog("OK", "FILES", "renomeado em %s: %s -> %s", activeStorageName(), oldPath.c_str(), newPath.c_str());
        } else {
          setExplorerStatus("Erro ao renomear", 0xF800, 4000);
          appLog("ERRO", "FILES", "rename falhou em %s: %s -> %s", activeStorageName(), oldPath.c_str(), newPath.c_str());
        }
      } else if (!newName.length()) {
        setExplorerStatus("Renomeacao cancelada", 0xFFE0);
      }
      fullRedraw();
    }
  } else if (action == EXPLORER_ACTION_DELETE) {
    String name;
    bool isDir = false;
    if (!selectedEntryInfo(name, isDir)) {
      setExplorerStatus("Nenhum item selecionado", 0xFFE0);
    } else {
      // Deliberately require typing SIM.  Accidental deletion is much more
      // costly on a writing device than one additional confirmation step.
      clearKeyboardState();
      String confirmation = inputPrompt("Excluir " + name + "? Digite SIM:");
      confirmation.toUpperCase();
      clearKeyboardState();
      if (confirmation == "SIM") {
        String full = joinPath(currentPath, name);
        bool ok = isDir ? docFS().rmdir(full) : docFS().remove(full);
        if (ok) {
          setExplorerStatus("Excluido: " + name, 0x07E0, 3000);
          appLog("OK", "FILES", "excluido em %s: %s", activeStorageName(), full.c_str());
        } else {
          setExplorerStatus(isDir ? "Pasta nao esta vazia" : "Erro ao excluir", 0xF800, 4500);
          appLog("ERRO", "FILES", "exclusao falhou em %s: %s", activeStorageName(), full.c_str());
        }
      } else {
        setExplorerStatus("Exclusao cancelada", 0xFFE0);
      }
    }
    cursor = 0;
    displayOffset = 0;
    fullRedraw();
  }

  if (kbdBack) {
    if (currentPath != "/") {
      int lastSlash = currentPath.lastIndexOf('/', currentPath.length() - 2);
      currentPath = currentPath.substring(0, lastSlash + 1);
      cursor = 0;
      displayOffset = 0;
      kbdBack = false;
      fullRedraw();
      delay(300);
    } else {
      kbdBack = false;
      desktopMenu();
      fullRedraw();
    }
  }

  if (kbdEnter) {
    kbdEnter = false;
    if (fileCount <= 0) {
      setExplorerStatus("Pasta vazia", 0xFFE0);
      fullRedraw();
      vTaskDelay(pdMS_TO_TICKS(10));
      return;
    }
    File entry = visibleEntryAt(currentPath, cursor);
    if (entry) {
      String name = entry.name();
      int slash = name.lastIndexOf('/');
      if (slash >= 0) name = name.substring(slash + 1);
      if (entry.isDirectory()) {
        currentPath = joinPath(currentPath, name);
        cursor = 0;
        displayOffset = 0;
        appLog("INFO", "FILES", "entrou em %s:%s", activeStorageName(), currentPath.c_str());
        fullRedraw();
      } else {
        appLog("INFO", "FILES", "abrindo em %s: %s", activeStorageName(), name.c_str());
        runEditor(name);
        fullRedraw();
      }
      entry.close();
    }
    delay(300);
  }
  vTaskDelay(pdMS_TO_TICKS(10));
}
