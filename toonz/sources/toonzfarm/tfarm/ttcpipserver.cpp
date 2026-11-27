#include "ttcpip.h"
#include "tconvert.h"
#include "tfarmauth.h"
#include "tfarmwire.h"

#include <csignal>  // for sig_atomic_t

#ifdef _WIN32
#include <winsock2.h>
#else
#include <errno.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <netdb.h>
#endif

#include "tthreadmessage.h"
#include "tthread.h"

#include <QHash>
#include <QHostAddress>
#include <QMutex>
#include <QMutexLocker>

#include <atomic>

int establish(unsigned short portnum, int &sock);
int get_connection(int s);
void fireman(int);

// Set by SIGUSR1
static volatile sig_atomic_t signalShutdownRequested = 0;

//---------------------------------------------------------------------

namespace {

// What a connection's reply is bound to: the nonces of its handshake
struct Session {
  QByteArray serverNonce;
  QByteArray clientNonce;
};

int lastSocketError() {
#ifdef _WIN32
  return WSAGetLastError();
#else
  return errno;
#endif
}

}  // namespace

//---------------------------------------------------------------------

class TTcpIpServerImp {
public:
  TTcpIpServerImp(int port) : m_s(-1), m_port(port), m_server(0) {}

  // Handles one connection to the end and closes it
  void serve(int sock);
  void onReceive(int sock, const QString &data);
  void sendReply(int sock, const QString &reply);

  bool shutdownRequested() const {
    return m_shutdownRequested || signalShutdownRequested;
  }
  void requestShutdown();

  // Takes one of the TFarmWire::cMaxConnections places, false when none is
  // free; every taken place is given back with leave()
  bool admit();
  void leave() { --m_connections; }

  int m_s;  // socket id
  int m_port;
  TTcpIpServer *m_server;  // back pointer

  QByteArray m_configuredSecret;  // from setSecret()
  QByteArray m_secret;            // the one in use, fixed when run() starts

  TThread::Mutex m_mutex;

  // Tells the server's onPeerRefused who was refused and why
  void refuse(int sock, const QString &reason);

private:
  bool acceptRequest(int sock, Session &session, QString &data);
  void wakeAcceptLoop();

  std::atomic<bool> m_shutdownRequested{false};
  std::atomic<int> m_connections{0};

  QMutex m_sessionMutex;
  QHash<int, Session> m_sessions;
};

//---------------------------------------------------------------------

void TTcpIpServerImp::onReceive(int sock, const QString &data) {
  QMutexLocker sl(&m_mutex);
  m_server->onReceive(sock, data);
}

//---------------------------------------------------------------------

void TTcpIpServerImp::sendReply(int sock, const QString &reply) {
  Session session;
  {
    QMutexLocker locker(&m_sessionMutex);
    const auto it = m_sessions.constFind(sock);
    if (it == m_sessions.constEnd()) return;
    session = it.value();
  }

  const QByteArray body = reply.toUtf8();
  QByteArray payload    = TFarmAuth::proof(
      m_secret, TFarmAuth::Role::Reply, session.serverNonce,
      session.clientNonce, body);
  payload += body;
  TFarmWire::sendFrame(sock, payload);
}

//---------------------------------------------------------------------

void TTcpIpServerImp::refuse(int sock, const QString &reason) {
  QString peer = "a peer";
  sockaddr_in address;
#ifdef _WIN32
  int length = sizeof(address);
#else
  socklen_t length = sizeof(address);
#endif
  if (getpeername(sock, reinterpret_cast<sockaddr *>(&address), &length) == 0)
    peer = QHostAddress(quint32(ntohl(address.sin_addr.s_addr))).toString();
  m_server->onPeerRefused("Refused " + peer + ": " + reason);
}

//---------------------------------------------------------------------

// The server speaks first with a nonce; the peer answers with its own nonce,
// the proof of its request and the request. A peer that goes away without a
// request only tested the connection.
bool TTcpIpServerImp::acceptRequest(int sock, Session &session,
                                    QString &data) {
  session.serverNonce = TFarmAuth::newNonce();
  if (!TFarmWire::sendFrame(sock, session.serverNonce)) return false;

  QByteArray request;
  const TFarmWire::ReadStatus status =
      TFarmWire::readFrame(sock, TFarmWire::cMaxRequestSize, request);
  if (status == TFarmWire::ReadStatus::Closed ||
      status == TFarmWire::ReadStatus::Failed)
    return false;
  if (status != TFarmWire::ReadStatus::Ok) {
    refuse(sock, TFarmWire::describe(status));
    return false;
  }

  const int headLength = TFarmAuth::cNonceLength + TFarmAuth::cProofLength;
  if (request.size() < headLength) {
    refuse(sock, "the request is too short to carry a proof");
    return false;
  }

  session.clientNonce        = request.left(TFarmAuth::cNonceLength);
  const QByteArray given     = request.mid(TFarmAuth::cNonceLength,
                                           TFarmAuth::cProofLength);
  const QByteArray body      = request.mid(headLength);
  const QByteArray expected  = TFarmAuth::proof(
      m_secret, TFarmAuth::Role::Request, session.serverNonce,
      session.clientNonce, body);
  if (!TFarmAuth::isNonce(session.clientNonce) ||
      !TFarmAuth::sameProof(given, expected)) {
    refuse(sock, "the request does not carry a valid proof of the farm secret");
    return false;
  }

  data = QString::fromUtf8(body);
  return true;
}

//---------------------------------------------------------------------

void TTcpIpServerImp::serve(int sock) {
  TFarmWire::prepareSocket(sock);
  TFarmWire::setTimeouts(sock, TFarmWire::cHandshakeTimeoutMs,
                         TFarmWire::cHandshakeTimeoutMs);

  Session session;
  QString data;
  if (acceptRequest(sock, session, data)) {
    {
      QMutexLocker locker(&m_sessionMutex);
      m_sessions.insert(sock, session);
    }

    try {
      if (data == QString("shutdown")) {
        sendReply(sock, QString());
        requestShutdown();
      } else
        onReceive(sock, data);
    } catch (...) {
      // the connection is closed without a reply
    }

    QMutexLocker locker(&m_sessionMutex);
    m_sessions.remove(sock);
  }

  TFarmWire::closeSocket(sock);
}

//---------------------------------------------------------------------

bool TTcpIpServerImp::admit() {
  int served = m_connections.load();
  while (served < TFarmWire::cMaxConnections)
    if (m_connections.compare_exchange_weak(served, served + 1)) return true;
  return false;
}

//---------------------------------------------------------------------

void TTcpIpServerImp::requestShutdown() {
  m_shutdownRequested = true;
  wakeAcceptLoop();
}

//---------------------------------------------------------------------

// The accept loop only looks at the shutdown flag when a connection arrives
void TTcpIpServerImp::wakeAcceptLoop() {
  const int sock = socket(AF_INET, SOCK_STREAM, 0);
  if (sock < 0) return;

  sockaddr_in address;
  memset(&address, 0, sizeof(address));
  address.sin_family      = AF_INET;
  address.sin_port        = htons(static_cast<unsigned short>(m_port));
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  ::connect(sock, reinterpret_cast<sockaddr *>(&address), sizeof(address));
  TFarmWire::closeSocket(sock);
}

//---------------------------------------------------------------------

TTcpIpServer::TTcpIpServer(int port) : m_imp(new TTcpIpServerImp(port)) {
  m_imp->m_server = this;

#ifdef _WIN32
  // Windows Socket startup
  WSADATA wsaData;
  WORD wVersionRequested = MAKEWORD(1, 1);
  int irc                = WSAStartup(wVersionRequested, &wsaData);
  if (irc != 0) throw("Windows Socket Startup failed");
#endif
}

//---------------------------------------------------------------------

TTcpIpServer::~TTcpIpServer() {
  if (m_imp->m_s != -1) TFarmWire::closeSocket(m_imp->m_s);
#ifdef _WIN32
  WSACleanup();
#endif
}

//---------------------------------------------------------------------

int TTcpIpServer::getPort() const { return m_imp->m_port; }

//---------------------------------------------------------------------

void TTcpIpServer::setSecret(const QByteArray &secret) {
  m_imp->m_configuredSecret = secret;
}

//---------------------------------------------------------------------

#ifndef _WIN32
static void shutdown_cb(int) { signalShutdownRequested = 1; }
#endif

//---------------------------------------------------------------------

// Serves the connection that holds one place of the server's connections,
// taken by the accept loop, and gives it back when the connection is done
class DataReader final : public TThread::Runnable {
public:
  DataReader(int clientSocket, std::shared_ptr<TTcpIpServerImp> serverImp)
      : m_clientSocket(clientSocket), m_serverImp(std::move(serverImp)) {}

  void run() override {
    struct Place {
      TTcpIpServerImp &server;
      ~Place() { server.leave(); }
    } place{*m_serverImp};
    m_serverImp->serve(m_clientSocket);
  }

  int m_clientSocket;
  std::shared_ptr<TTcpIpServerImp> m_serverImp;
};

//---------------------------------------------------------------------

void TTcpIpServer::run() {
  m_imp->m_secret = m_imp->m_configuredSecret.isEmpty()
                        ? TFarmAuth::processSecret()
                        : m_imp->m_configuredSecret;
  if (!TFarmAuth::checkSecret(m_imp->m_secret).isEmpty()) {
    m_exitCode = cNoSecretExitCode;
    return;
  }

  try {
    int err = establish(m_imp->m_port, m_imp->m_s);
    if (err || m_imp->m_s == -1) {
      m_exitCode = err;
      return;
    }

#ifndef _WIN32
    //      signal(SIGCHLD, fireman);           /* this eliminates zombies */

    struct sigaction sact;
    sact.sa_handler = shutdown_cb;
    sigemptyset(&sact.sa_mask);
    sact.sa_flags = 0;
    sigaction(SIGUSR1, &sact, 0);
#endif

    while (!m_imp->shutdownRequested()) /* loop for connections */
    {
      const int t = get_connection(m_imp->m_s); /* get a connection */
      if (t < 0) {
#ifdef _WIN32
        m_exitCode = lastSocketError();
        return;
#else
        if (errno == EINTR) /* EINTR might happen on accept(), */
          continue;         /* try again */
        perror("accept");   /* bad */
        m_exitCode = errno;
        return;
#endif
      }

      if (m_imp->shutdownRequested()) {
        TFarmWire::closeSocket(t);
        break;
      }

      if (!m_imp->admit()) {
        m_imp->refuse(t,
                      "the server is serving the most connections it allows");
        TFarmWire::closeSocket(t);
        continue;
      }

      TThread::Executor executor;
      executor.addTask(new DataReader(t, m_imp));
    }
  } catch (...) {
    m_exitCode = 2000;
    return;
  }
  m_exitCode = 0;
}

//---------------------------------------------------------------------

int TTcpIpServer::getExitCode() const { return m_exitCode; }

//---------------------------------------------------------------------

void TTcpIpServer::sendReply(int socket, const QString &reply) {
  m_imp->sendReply(socket, reply);
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------

int establish(unsigned short portnum, int &sock) {
  struct sockaddr_in sa;
  memset(&sa, 0, sizeof(struct sockaddr_in)); /* clear our address */
  sa.sin_family      = AF_INET;
  sa.sin_port        = htons(portnum); /* this is our port number */
  sa.sin_addr.s_addr = htonl(INADDR_ANY);

  if ((sock = socket(AF_INET, SOCK_STREAM, 0)) < 0) /* create socket */
    return lastSocketError();

#ifndef _WIN32
  // A restarted server may bind while its old connections are closing
  int on = 1;
  setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
#endif

  if (::bind(sock, (struct sockaddr *)&sa, sizeof(struct sockaddr_in)) < 0 ||
      listen(sock, 16) < 0) { /* max # of queued connects */
    const int err = lastSocketError();
    TFarmWire::closeSocket(sock);
    sock = -1;
    return err;
  }

  return 0;
}

//-----------------------------------------------------------------------
/* wait for a connection to occur on a socket created with establish() */

int get_connection(int s) {
  int t; /* socket of connection */

  if ((t = accept(s, NULL, NULL)) < 0) /* accept connection if there is one */
    return (-1);
  return (t);
}

#ifndef _WIN32
//-----------------------------------------------------------------------
/* as children die we should get catch their returns or else we get
 * zombies, A Bad Thing.  fireman() catches falling children.
 */
void fireman(int) {
  while (waitpid(-1, NULL, WNOHANG) > 0)
    ;
}
#endif
