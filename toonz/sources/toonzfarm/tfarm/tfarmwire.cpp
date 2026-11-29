#include "tfarmwire.h"

#ifdef _WIN32
#include <winsock2.h>
#else
#include <errno.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#endif

namespace {

const char cMagic[]      = "#$#THS02.00";
const char cTerminator[] = "#$#THE";
const int cMaxSizeDigits = 9;

#ifdef MSG_NOSIGNAL
const int cSendFlags = MSG_NOSIGNAL;
#else
const int cSendFlags = 0;
#endif

bool interrupted() {
#ifdef _WIN32
  return WSAGetLastError() == WSAEINTR;
#else
  return errno == EINTR;
#endif
}

bool timedOut() {
#ifdef _WIN32
  const int error = WSAGetLastError();
  return error == WSAETIMEDOUT || error == WSAEWOULDBLOCK;
#else
  return errno == EAGAIN || errno == EWOULDBLOCK;
#endif
}

// Reads count bytes. Returns Ok, or why it could not. `received` is how many
// bytes came before it stopped.
TFarmWire::ReadStatus readExactly(int sock, char* buffer, int count,
                                  int& received) {
  received = 0;
  while (received < count) {
    const int n = int(::recv(sock, buffer + received, count - received, 0));
    if (n > 0) {
      received += n;
      continue;
    }
    if (n == 0) return TFarmWire::ReadStatus::Closed;
    if (interrupted()) continue;
    return timedOut() ? TFarmWire::ReadStatus::Timeout
                      : TFarmWire::ReadStatus::Failed;
  }
  return TFarmWire::ReadStatus::Ok;
}

// A connection that closes in the middle of a frame is malformed; one that
// closes before the first byte only never sent anything.
TFarmWire::ReadStatus afterEarlyEnd(TFarmWire::ReadStatus status,
                                    int receivedBefore) {
  if (status == TFarmWire::ReadStatus::Closed && receivedBefore > 0)
    return TFarmWire::ReadStatus::Malformed;
  return status;
}

// Reads the header. On Ok, `size` is the payload size.
TFarmWire::ReadStatus readHeader(int sock, int maxSize, int& size) {
  using TFarmWire::ReadStatus;

  const int magicLength = int(sizeof(cMagic)) - 1;
  QByteArray magic(magicLength, 0);
  int received      = 0;
  ReadStatus status = readExactly(sock, magic.data(), magicLength, received);
  if (status != ReadStatus::Ok) return afterEarlyEnd(status, received);
  if (magic != QByteArray(cMagic)) return ReadStatus::Malformed;

  QByteArray digits;
  char c = 0;
  while (true) {
    status = readExactly(sock, &c, 1, received);
    if (status != ReadStatus::Ok) return afterEarlyEnd(status, 1);
    if (c < '0' || c > '9') break;
    if (digits.size() >= cMaxSizeDigits) return ReadStatus::TooLarge;
    digits.append(c);
  }
  if (digits.isEmpty()) return ReadStatus::Malformed;

  // c is the first character of the terminator
  const int terminatorLength = int(sizeof(cTerminator)) - 1;
  QByteArray terminator(terminatorLength, 0);
  terminator[0] = c;
  status =
      readExactly(sock, terminator.data() + 1, terminatorLength - 1, received);
  if (status != ReadStatus::Ok) return afterEarlyEnd(status, 1);
  if (terminator != QByteArray(cTerminator)) return ReadStatus::Malformed;

  size = digits.toInt();
  return size > maxSize ? ReadStatus::TooLarge : ReadStatus::Ok;
}

}  // namespace

//------------------------------------------------------------------------------

namespace TFarmWire {

void prepareSocket(int sock) {
#ifdef SO_NOSIGPIPE
  int on = 1;
  setsockopt(sock, SOL_SOCKET, SO_NOSIGPIPE, reinterpret_cast<const char*>(&on),
             sizeof(on));
#else
  (void)sock;
#endif
}

//------------------------------------------------------------------------------

void setTimeouts(int sock, int receiveMs, int sendMs) {
#ifdef _WIN32
  DWORD receiveValue = receiveMs;
  DWORD sendValue    = sendMs;
  setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO,
             reinterpret_cast<const char*>(&receiveValue),
             int(sizeof(receiveValue)));
  setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO,
             reinterpret_cast<const char*>(&sendValue), int(sizeof(sendValue)));
#else
  timeval receiveValue;
  receiveValue.tv_sec  = receiveMs / 1000;
  receiveValue.tv_usec = (receiveMs % 1000) * 1000;
  timeval sendValue;
  sendValue.tv_sec  = sendMs / 1000;
  sendValue.tv_usec = (sendMs % 1000) * 1000;
  setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &receiveValue,
             sizeof(receiveValue));
  setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &sendValue, sizeof(sendValue));
#endif
}

//------------------------------------------------------------------------------

bool sendFrame(int sock, const QByteArray& payload) {
  QByteArray packet(cMagic);
  packet += QByteArray::number(payload.size());
  packet += cTerminator;
  packet += payload;

  int sent = 0;
  while (sent < packet.size()) {
    const int n = int(::send(sock, packet.constData() + sent,
                             packet.size() - sent, cSendFlags));
    if (n > 0) {
      sent += n;
      continue;
    }
    if (n < 0 && interrupted()) continue;
    return false;
  }
  return true;
}

//------------------------------------------------------------------------------

ReadStatus readFrame(int sock, int maxSize, QByteArray& payload) {
  payload.clear();
  int size          = 0;
  ReadStatus status = readHeader(sock, maxSize, size);
  if (status != ReadStatus::Ok) return status;

  QByteArray data(size, 0);
  int received = 0;
  status       = readExactly(sock, data.data(), size, received);
  if (status != ReadStatus::Ok) return afterEarlyEnd(status, 1);

  payload = data;
  return ReadStatus::Ok;
}

//------------------------------------------------------------------------------

void closeSocket(int sock) {
#ifdef _WIN32
  closesocket(sock);
#else
  ::close(sock);
#endif
}

//------------------------------------------------------------------------------

const char* describe(ReadStatus status) {
  switch (status) {
  case ReadStatus::Ok:
    return "no error";
  case ReadStatus::Closed:
    return "the peer closed the connection";
  case ReadStatus::Timeout:
    return "the peer did not send in time";
  case ReadStatus::Malformed:
    return "the peer did not send a frame of this protocol version";
  case ReadStatus::TooLarge:
    return "the peer sent a frame that is too large";
  case ReadStatus::Failed:
    return "the connection failed";
  }
  return "unknown";
}

}  // namespace TFarmWire
