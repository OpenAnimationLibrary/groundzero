#pragma once

#ifndef TFARMWIRE_H
#define TFARMWIRE_H

#include <QByteArray>

//------------------------------------------------------------------------------

//! The frames the farm peers exchange over a connected TCP socket.
/*!
  A frame is "#$#THS02.00", the payload size in decimal, "#$#THE" and the
  payload. The version in the header is 02.00 since the authentication of the
  peers: a peer that sends the previous version (01.00) is refused.
*/
namespace TFarmWire {

enum class ReadStatus {
  Ok,
  Closed,     //!< The peer closed the connection before it sent anything
  Timeout,    //!< The peer did not send in time
  Malformed,  //!< Not a frame, or cut short
  TooLarge,   //!< The frame is larger than the limit given
  Failed      //!< The socket reported an error
};

//! The largest frame a server reads from a peer that is not authenticated yet.
const int cMaxRequestSize = 1 << 20;

//! The largest frame a client reads from a server.
const int cMaxReplySize = 32 << 20;

//! How long a peer may take to answer a step of the handshake.
const int cHandshakeTimeoutMs = 10000;

//! The most connections a server serves at once. A peer that connects and
//! says nothing keeps its connection and a thread for the handshake timeout,
//! so a server closes further connections at once until one is done; the
//! peers of a farm (a controller, its servers and clients) are a few dozen.
const int cMaxConnections = 64;

//! Stops a write to a closed connection from raising SIGPIPE (macOS).
void prepareSocket(int sock);

//! Limits for one receive and for one send on the socket; 0 is no limit.
void setTimeouts(int sock, int receiveMs, int sendMs);

bool sendFrame(int sock, const QByteArray& payload);
ReadStatus readFrame(int sock, int maxSize, QByteArray& payload);

void closeSocket(int sock);

const char* describe(ReadStatus status);

}  // namespace TFarmWire

#endif
