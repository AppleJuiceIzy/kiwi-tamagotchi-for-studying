#include "serial_gate.h"

#include <cstring>

static volatile bool mirrorMute = false;

void serialSetMirrorMute(bool on) { mirrorMute = on; }
bool serialMirrorMuted() { return mirrorMute; }

uint32_t kiwiCrc32(const void* data, size_t len) {
  const uint8_t* p = (const uint8_t*)data;
  uint32_t c = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; i++) {
    c ^= p[i];
    for (int b = 0; b < 8; b++) {
      if (c & 1u) c = (c >> 1) ^ 0xEDB88320u;
      else c >>= 1;
    }
  }
  return c ^ 0xFFFFFFFFu;
}

void kiwiCrcSelfTest() {
  static const char k[] = "123456789";
  uint32_t got = kiwiCrc32(k, 9);
  if (got == 0xCBF43926u) Serial.println("[crc] PASS");
  else Serial.printf("[crc] FAIL got=0x%08lx\n", (unsigned long)got);
}

size_t serialHwWrite(const uint8_t* data, size_t len) { return Serial.write(data, len); }
int serialHwAvailableForWrite() { return Serial.availableForWrite(); }
size_t serialHwSetTxBufferSize(size_t n) { return Serial.setTxBufferSize(n); }
void serialHwSetTxTimeoutMs(uint32_t ms) { Serial.setTxTimeoutMs(ms); }
void serialHwBegin(unsigned long baud) { Serial.begin(baud); }
int serialHwAvailable() { return Serial.available(); }
int serialHwRead() { return Serial.read(); }

GatedSerial_ GatedSerial;

void GatedSerial_::begin(unsigned long baud) { serialHwBegin(baud); }
size_t GatedSerial_::setTxBufferSize(size_t n) { return serialHwSetTxBufferSize(n); }
void GatedSerial_::setTxTimeoutMs(uint32_t ms) { serialHwSetTxTimeoutMs(ms); }
int GatedSerial_::availableForWrite() { return serialHwAvailableForWrite(); }

size_t GatedSerial_::write(uint8_t c) {
  if (mirrorMute) return 1;
  return Serial.write(c);
}

size_t GatedSerial_::write(const uint8_t* buffer, size_t size) {
  if (mirrorMute) return size;
  return Serial.write(buffer, size);
}

int GatedSerial_::available() { return Serial.available(); }
int GatedSerial_::read() { return Serial.read(); }
int GatedSerial_::peek() { return Serial.peek(); }
void GatedSerial_::flush() { Serial.flush(); }
GatedSerial_::operator bool() const { return (bool)Serial; }
