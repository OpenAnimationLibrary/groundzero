
#include "ttcpip.h"
#include "tconvert.h"
#include "tfarmauth.h"
#include "tfarmwire.h"

#ifdef _WIN32
#include <winsock2.h>
#else
#include <errno.h> /* obligatory includes */
#include <signal.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <netdb.h>
#endif

#ifndef _WIN32
#define SOCKET_ERROR -1
#endif

//------------------------------------------------------------------------------

TTcpIpClient::TTcpIpClient() {
#ifdef _WIN32
  WSADATA wsaData;
  WORD wVersionRequested = MAKEWORD(1, 1);
  int irc                = WSAStartup(wVersionRequested, &wsaData);
#endif
}

//------------------------------------------------------------------------------

TTcpIpClient::~TTcpIpClient() {
#ifdef _WIN32
  WSACleanup();
#endif
}

//------------------------------------------------------------------------------

void TTcpIpClient::setSecret(const QByteArray &secret) { m_secret = secret; }

//------------------------------------------------------------------------------

int TTcpIpClient::connect(const QString &hostName, const QString &addrStr,
                          int port, int &sock) {
  struct hostent *he = gethostbyname(hostName.toUtf8());
  if (!he) {
    return HOST_UNKNOWN;
  }

  int socket_id = socket(AF_INET, SOCK_STREAM, 0);

  struct sockaddr_in addr;
  memset((char *)&addr, 0, sizeof addr);
  addr.sin_family = he->h_addrtype;
  addr.sin_port   = htons(port);
  memcpy((char *)&(addr.sin_addr), he->h_addr, he->h_length);

  int rcConnect = ::connect(socket_id, (struct sockaddr *)&(addr), sizeof addr);
  if (rcConnect == SOCKET_ERROR) {
    sock = -1;

#ifdef _WIN32
    int err = WSAGetLastError();
    switch (err) {
    case WSAECONNREFUSED:
      err = CONNECTION_REFUSED;
      break;
    case WSAETIMEDOUT:
      err = CONNECTION_TIMEDOUT;
      break;
    default:
      err = CONNECTION_FAILED;
      break;
    }

    closesocket(socket_id);
    return err;
#else
    close(socket_id);
    return CONNECTION_FAILED;
#endif
  }

  TFarmWire::prepareSocket(socket_id);
  sock = socket_id;
  return OK;
}

//------------------------------------------------------------------------------

int TTcpIpClient::disconnect(int sock) {
  TFarmWire::closeSocket(sock);
  return OK;
}

//------------------------------------------------------------------------------

int TTcpIpClient::send(int sock, const QString &data) {
  QString reply;
  return send(sock, data, reply);
}

//------------------------------------------------------------------------------

// The server speaks first: its nonce. The request answers it with a nonce of
// the client's own, and a proof that binds the request to both. The reply is
// read only when its proof, made over the same nonces, checks.
int TTcpIpClient::send(int sock, const QString &data, QString &reply) {
  reply.clear();
  if (data.isEmpty()) return OK;

  const QByteArray secret =
      m_secret.isEmpty() ? TFarmAuth::processSecret() : m_secret;
  if (!TFarmAuth::checkSecret(secret).isEmpty()) return SECRET_MISSING;

  TFarmWire::setTimeouts(sock, TFarmWire::cHandshakeTimeoutMs,
                         TFarmWire::cHandshakeTimeoutMs);

  QByteArray serverNonce;
  if (TFarmWire::readFrame(sock, TFarmAuth::cNonceLength, serverNonce) !=
      TFarmWire::ReadStatus::Ok)
    return RECEIVE_FAILED;
  if (!TFarmAuth::isNonce(serverNonce)) return AUTHENTICATION_FAILED;

  const QByteArray clientNonce = TFarmAuth::newNonce();
  const QByteArray request     = data.toUtf8();
  QByteArray payload           = clientNonce;
  payload += TFarmAuth::proof(secret, TFarmAuth::Role::Request, serverNonce,
                              clientNonce, request);
  payload += request;
  if (!TFarmWire::sendFrame(sock, payload)) return SEND_FAILED;

  // The server may take as long as the request needs to answer
  TFarmWire::setTimeouts(sock, 0, TFarmWire::cHandshakeTimeoutMs);

  QByteArray frame;
  if (TFarmWire::readFrame(sock, TFarmWire::cMaxReplySize, frame) !=
          TFarmWire::ReadStatus::Ok ||
      frame.size() < TFarmAuth::cProofLength)
    return AUTHENTICATION_FAILED;

  const QByteArray body     = frame.mid(TFarmAuth::cProofLength);
  const QByteArray expected = TFarmAuth::proof(
      secret, TFarmAuth::Role::Reply, serverNonce, clientNonce, body);
  if (!TFarmAuth::sameProof(frame.left(TFarmAuth::cProofLength), expected))
    return AUTHENTICATION_FAILED;

  reply = QString::fromUtf8(body);
  return OK;
}
