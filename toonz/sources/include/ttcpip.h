#pragma once

#ifndef TTCPIP_H
#define TTCPIP_H

#include <memory>

#include "tcommon.h"

#include <QByteArray>
#include <QString>
#include <QThread>

//---------------------------------------------------------------------

#ifdef TFARMAPI
#undef TFARMAPI
#endif

#ifdef _WIN32
#ifdef TFARM_EXPORTS
#define TFARMAPI __declspec(dllexport)
#else
#define TFARMAPI __declspec(dllimport)
#endif
#else
#define TFARMAPI
#endif

//---------------------------------------------------------------------

//! getExitCode() of a server that did not start for want of a usable secret
const int cNoSecretExitCode = 2001;

class TTcpIpServerImp;

//! A server of the farm protocol (see TFarmAuth): it answers only the peers
//! that prove they know the farm secret.
class TFARMAPI TTcpIpServer : public QThread {
  int m_exitCode = 0;

public:
  TTcpIpServer(int port);
  virtual ~TTcpIpServer();

  int getPort() const;

  //! The secret the peers must know. Without it the server uses the process
  //! secret (TFarmAuth::processSecret()) as it is when run() starts, and does
  //! not start when that is not a usable secret.
  void setSecret(const QByteArray &secret);

  void run();

  //! Called, once per authenticated request, with the request. The
  //! implementation answers with sendReply().
  virtual void onReceive(int socket, const QString &data) = 0;

  //! Called with why a peer was refused: it did not prove it knows the secret,
  //! it did not speak the protocol (from the thread of the connection), or the
  //! server was already serving the most connections it allows (from the
  //! thread that accepts connections).
  virtual void onPeerRefused(const QString &reason) { Q_UNUSED(reason); }

  void sendReply(int socket, const QString &reply);

  int getExitCode() const;

private:
  std::shared_ptr<TTcpIpServerImp> m_imp;
};

//---------------------------------------------------------------------

enum {
  OK,
  STARTUP_FAILED,
  HOST_UNKNOWN,
  SOCKET_CREATION_FAILED,
  CONNECTION_FAILED,
  CONNECTION_REFUSED,
  CONNECTION_TIMEDOUT,
  SEND_FAILED,
  RECEIVE_FAILED,
  SECRET_MISSING,        //!< There is no usable farm secret to prove
  AUTHENTICATION_FAILED  //!< The peer did not accept the secret, or its reply
                         //!< does not prove that it knows it
};

//! A client of the farm protocol (see TFarmAuth). A request is sent with
//! send() on a connected socket and its reply is read only when its proof
//! checks.
class TFARMAPI TTcpIpClient {
public:
  TTcpIpClient();
  ~TTcpIpClient();

  //! The secret to prove. Without it the client uses the process secret.
  void setSecret(const QByteArray &secret);

  int connect(const QString &name, const QString &addr, int port, int &sock);
  int disconnect(int sock);

  //! Sends the request and waits for its reply, which send(sock, data)
  //! discards.
  int send(int sock, const QString &data);
  int send(int sock, const QString &data, QString &reply);

private:
  QByteArray m_secret;
};

#endif
