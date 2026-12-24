// ESP32-S3, Arduino-ESP32 3.3.7. USB-OTG / TinyUSB, CDC On Boot disabled.
// The sketch creates its own CDC port before starting the composite device.
#include <Arduino.h>
#include <USB.h>
#include <USBHID.h>
#include <esp_timer.h>
#include "player.h"

#if !defined(CONFIG_IDF_TARGET_ESP32S3) || ARDUINO_USB_MODE || ARDUINO_USB_CDC_ON_BOOT
#error "Use ESP32S3 Dev Module, TinyUSB, USB CDC On Boot disabled"
#endif

static USBCDC linkPort(0);
static USBHID hid;
static const uint8_t reports[] = {
  TUD_HID_REPORT_DESC_KEYBOARD(HID_REPORT_ID(1)),
  TUD_HID_REPORT_DESC_ABSMOUSE(HID_REPORT_ID(2)),
  TUD_HID_REPORT_DESC_MOUSE(HID_REPORT_ID(3)),
  TUD_HID_REPORT_DESC_CONSUMER(HID_REPORT_ID(4))
};

class DesktopHID : public USBHIDDevice {
 public:
  uint16_t _onGetDescriptor(uint8_t *dst) override {
    memcpy(dst, reports, sizeof(reports));
    return sizeof(reports);
  }
};
static DesktopHID desktop;
static hid_keyboard_report_t keys = {};
static hid_abs_mouse_report_t pointerState = {};
static hid_mouse_report_t relative = {};
static bool keyDirty, absoluteDirty, relativeDirty, mediaDirty;

static bool submitKey(uint8_t value, bool down) {
  if (value >= 0xe0) {
    const uint8_t bit = 1 << (value-0xe0);
    if (down) keys.modifier |= bit;
    else keys.modifier &= ~bit;
  } else {
    uint8_t *slot = nullptr;
    for (auto &k: keys.keycode) {
      if (k==value) {
        if (down) return true;  // OS key-repeat is generated while the key is held.
        slot=&k;
        break;
      }
      if (!k && down) slot=&k;
    }
    if (!slot) return !down;
    *slot = down ? value : 0;
  }
  keyDirty=true;
  return hid.SendReport(1,&keys,sizeof(keys),30);
}

static bool outputEvent(const Event &e) {
  switch (e.op) {
    case KeyDown: case KeyUp: return submitKey(e.value, e.op==KeyDown);
    case Pointer:
      pointerState.x=e.x;
      pointerState.y=e.y;
      absoluteDirty=true;
      if (pointerState.buttons!=e.value) {
        // Move with the old button state first, including the last pixel of a drag.
        if (!hid.SendReport(2,&pointerState,sizeof(pointerState),30)) return false;
        pointerState.buttons=e.value;
      }
      if (!hid.SendReport(2,&pointerState,sizeof(pointerState),30)) return false;
      absoluteDirty=(e.value!=0);
      return true;
    case Wheel: {
      // No absolute coordinates in v2 scroll records. Keep the current location.
      hid_mouse_report_t w=relative;
      w.pan=e.x;
      w.wheel=e.y;
      return hid.SendReport(3,&w,sizeof(w),30);
    }
    case Media: {
      uint16_t usage=e.value;
      mediaDirty=true;
      if (!hid.SendReport(4,&usage,sizeof(usage),30)) return false;
      mediaDirty=(usage!=0);
      return true;
    }
    case Buttons:
      // A separate relative report avoids warping to an old absolute position.
      relative.buttons=e.value;
      relativeDirty=true;
      if (!hid.SendReport(3,&relative,sizeof(relative),30)) return false;
      relativeDirty=(e.value!=0);
      return true;
    default: return false;
  }
}

static bool releaseInputs() {
  keys={};
  relative={};
  pointerState.buttons=0;
  if (keyDirty) keyDirty=!hid.SendReport(1,&keys,sizeof(keys),30);
  if (absoluteDirty) absoluteDirty=!hid.SendReport(2,&pointerState,sizeof(pointerState),30);
  if (relativeDirty) relativeDirty=!hid.SendReport(3,&relative,sizeof(relative),30);
  const uint16_t noMedia=0;
  if (mediaDirty) mediaDirty=!hid.SendReport(4,&noMedia,sizeof(noMedia),30);
  return !(keyDirty || absoluteDirty || relativeDirty || mediaDirty);
}

static Player player(outputEvent, releaseInputs);
static char input[2*Player::blockSize*sizeof(Event)+64];
static size_t used;
static bool discard;
static uint32_t lastByte;

void setup() {
  USB.PID(0x4005); // Espressif development board, TinyUSB CDC + HID
  USB.manufacturerName("Fuchen");
  USB.productName("Fuchen HID 3");
  linkPort.enableReboot(false);
  linkPort.setRxBufferSize(4096);
  linkPort.setTxTimeoutMs(50);
  linkPort.begin(921600);
  hid.addDevice(&desktop,sizeof(reports));
  hid.begin();
  USB.begin();
}

void loop() {
  const uint32_t now=millis();
  if ((used || discard) && now-lastByte>350) {
    used=0;
    discard=false;
    char invalid[]="INVALID";
    player.command(invalid,esp_timer_get_time());
  }
  const bool connected = bool(linkPort);
  if (!connected) {
    used=0;
    discard=false;
    while (linkPort.available()) linkPort.read();
  }
  for (unsigned i=0; connected && i<sizeof(input) && linkPort.available(); ++i) {
    int c=linkPort.read();
    if (c<0) break;
    lastByte=now;
    if (c=='\n') {
      if (used && input[used-1]=='\r') --used;
      input[discard ? 0 : used]=0;
      const char *reply=player.command(input,esp_timer_get_time());
      linkPort.println(reply);
      used=0;
      discard=false;
      break;
    }
    if ((c<32 && c!='\r') || c>126 || (used && input[used-1]=='\r') ||
        used>=sizeof(input)-1) discard=true;
    if (!discard) input[used++]=(char)c;
  }
  if (!player.tick(esp_timer_get_time(),connected) && !linkPort.available()) delay(1);
}
