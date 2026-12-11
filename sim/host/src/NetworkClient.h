#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

#include "Client.h"
#include "WString.h"

class Stream;

class NetworkClient : public Client {
public:
  NetworkClient() {}
  explicit NetworkClient(int fd);
  virtual ~NetworkClient() {}
  using Client::write;
  virtual int connect(const char *host, uint16_t port) override;
  int connect(IPAddress, uint16_t) override { return 0; }
  int read(uint8_t *buf, size_t size) override;
  int peek() override { return -1; }
  void flush() override {}
  void setConnectionTimeout(uint32_t) {}
  virtual size_t write(const uint8_t *buf, size_t size) override;
  virtual size_t write(const char *str) {
    return write((const uint8_t *)str, strlen(str));
  }
  virtual size_t write(uint8_t c) override { return write(&c, 1); }
  virtual size_t write(Stream &stream);
  template <typename T> size_t write(T &streamLike) {
    uint8_t buffer[4096];
    size_t total = 0;
    while (streamLike.available() > 0) {
      const int count = streamLike.read(buffer, sizeof(buffer));
      if (count <= 0)
        break;
      const size_t written = write(buffer, static_cast<size_t>(count));
      total += written;
      if (written != static_cast<size_t>(count))
        break;
    }
    return total;
  }
  // Bytes waiting on the socket, and one byte at a time (SecureHttpClient reads a reply this way).
  virtual int available() override;
  virtual int read() override;
  virtual void stop() override;
  virtual void clear() {}
  virtual uint8_t connected() override;
  operator bool() override { return connected(); }

private:
  struct Impl;
  std::shared_ptr<Impl> impl_;
};

class NetworkClientSecure : public NetworkClient {
public:
  void setHandshakeTimeout(uint32_t seconds) { (void)seconds; }
  void setInsecure() {}
};
