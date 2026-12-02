#pragma once

#include <Arduino.h>
#include <stdint.h>

// CRC-32 (IEEE / zlib): poly 0xEDB88320, init/final XOR 0xFFFFFFFF.
uint32_t kiwiCrc32(const void* data, size_t len);
void kiwiCrcSelfTest();

// While mirror mute is on, GatedSerial discards log writes.
void serialSetMirrorMute(bool on);
bool serialMirrorMuted();

// Direct USB CDC access for mirror frames (ignores mute).
size_t serialHwWrite(const uint8_t* data, size_t len);
int serialHwAvailableForWrite();
size_t serialHwSetTxBufferSize(size_t n);
void serialHwSetTxTimeoutMs(uint32_t ms);
void serialHwBegin(unsigned long baud);
int serialHwAvailable();
int serialHwRead();

// Drop-in Serial replacement for project sources (-DSerial=GatedSerial).
class GatedSerial_ : public Stream {
 public:
  void begin(unsigned long baud);
  size_t setTxBufferSize(size_t n);
  void setTxTimeoutMs(uint32_t ms);
  int availableForWrite() override;
  size_t write(uint8_t c) override;
  size_t write(const uint8_t* buffer, size_t size) override;
  int available() override;
  int read() override;
  int peek() override;
  void flush() override;
  operator bool() const;
};

extern GatedSerial_ GatedSerial;
