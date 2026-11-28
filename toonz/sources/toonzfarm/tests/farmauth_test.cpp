// SPDX-License-Identifier: BSD-3-Clause

// The farm protocol had no authentication: the controller answered any peer
// that could reach its port, so anyone could register a server with
// attachServer, read or change the task list, or shut it down, and a client
// had no way to tell the controller from an impostor. Every connection now
// opens with a challenge, and a request and its reply each carry a proof made
// with the secret in <farm root>/config/secret.txt (see tfarmauth.h).
//
// This test checks the proofs and the secret file, then runs the real
// TTcpIpServer and TTcpIpClient over the loopback interface: a peer that
// knows the secret is answered, and a peer that does not, one that speaks the
// previous protocol, one that replays an earlier request, one that sends an
// oversize or malformed frame, one that only connects, and a server that
// does not know the secret are all refused without reaching a handler or
// holding up the farm. The last case is a normal farm render path through the
// real controller and server proxies and the server stub: attach, add a
// task, progress, completion, and the same calls refused under another
// secret or none.

#include "tfarmauth.h"
#include "tfarmcontroller.h"
#include "tfarmexecutor.h"
#include "tfarmproxy.h"
#include "tfarmserver.h"
#include "tfarmtask.h"
#include "tfarmwire.h"
#include "ttcpip.h"
#include "tthread.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QMessageAuthenticationCode>
#include <QMutex>
#include <QMutexLocker>
#include <QString>
#include <QStringList>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>

#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

const QByteArray cSecret      = "0123456789abcdef0123456789abcdef-the-farm";
const QByteArray cOtherSecret = "fedcba9876543210fedcba9876543210-another";

const QString cSomeCommand = QString::fromUtf8(
    "addTask,shot 01 \xc3\xa9,\xc3\xbc"
    "x");

//------------------------------------------------------------------------------
// A server that echoes what it is asked and records what it was asked and whom
// it refused

class EchoServer final : public TFarmExecutor {
public:
  explicit EchoServer(int port) : TFarmExecutor(port) {}

  QString execute(const std::vector<QString>& argv) override {
    QStringList parts;
    for (const QString& part : argv) parts << part;
    {
      QMutexLocker locker(&m_mutex);
      ++m_requests;
    }
    if (parts.size() == 1 && parts[0] == "silent") return QString();
    return "echo:" + parts.join(",");
  }

  void onPeerRefused(const QString& reason) override {
    QMutexLocker locker(&m_mutex);
    m_refusals << reason;
  }

  int requests() const {
    QMutexLocker locker(&m_mutex);
    return m_requests;
  }

  QStringList refusals() const {
    QMutexLocker locker(&m_mutex);
    return m_refusals;
  }

private:
  mutable QMutex m_mutex;
  int m_requests = 0;
  QStringList m_refusals;
};

int freePort() {
  QTcpServer probe;
  require(probe.listen(QHostAddress::LocalHost, 0),
          "cannot find a free port: " + probe.errorString().toStdString());
  return probe.serverPort();
}

int sendRequest(int port, const QByteArray& secret, const QString& data,
                QString& reply) {
  TTcpIpClient client;
  client.setSecret(secret);
  int sock = -1;
  require(client.connect("localhost", "", port, sock) == OK,
          "cannot connect to the test server");
  const int result = client.send(sock, data, reply);
  client.disconnect(sock);
  return result;
}

// A server started on a free port, stopped with the authenticated shutdown
template <typename Server>
class Running {
public:
  explicit Running(const QByteArray& secret = QByteArray())
      : m_port(freePort()), m_secret(secret), m_server(m_port) {
    if (!secret.isEmpty()) m_server.setSecret(secret);
    m_server.start();
    waitUntilListening(m_port);
  }

  ~Running() { stop(); }

  Server& server() { return m_server; }
  int port() const { return m_port; }

  void stop() {
    if (!m_server.isRunning()) return;
    QString reply;
    TTcpIpClient client;
    client.setSecret(m_secret);
    int sock = -1;
    if (client.connect("localhost", "", m_port, sock) == OK) {
      client.send(sock, "shutdown", reply);
      client.disconnect(sock);
    }
    if (!m_server.wait(10000)) m_server.terminate();
  }

  static void waitUntilListening(int port) {
    for (int attempt = 0; attempt < 100; ++attempt) {
      TTcpIpClient client;
      int sock = -1;
      if (client.connect("localhost", "", port, sock) == OK) {
        client.disconnect(sock);
        return;
      }
      QThread::msleep(50);
    }
    throw std::runtime_error("the test server did not start listening");
  }

private:
  int m_port;
  QByteArray m_secret;
  Server m_server;
};

//------------------------------------------------------------------------------
// A peer that speaks frames by hand

QByteArray frameOf(const QByteArray& payload, const char* version = "02.00") {
  return QByteArray("#$#THS") + version + QByteArray::number(payload.size()) +
         "#$#THE" + payload;
}

bool parseFrame(const QByteArray& buffer, QByteArray& payload) {
  const QByteArray prefix("#$#THS02.00");
  const QByteArray terminator("#$#THE");
  if (!buffer.startsWith(prefix)) return false;
  const int end = buffer.indexOf(terminator, prefix.size());
  if (end < 0) return false;
  const int size  = buffer.mid(prefix.size(), end - prefix.size()).toInt();
  const int start = end + terminator.size();
  if (buffer.size() < start + size) return false;
  payload = buffer.mid(start, size);
  return true;
}

// False when the connection closes or nothing comes in 5 s before a whole frame
bool readFrameFrom(QTcpSocket& socket, QByteArray& payload) {
  QByteArray buffer;
  for (;;) {
    buffer += socket.readAll();
    if (parseFrame(buffer, payload)) return true;
    if (!socket.waitForReadyRead(5000)) {
      buffer += socket.readAll();
      return parseFrame(buffer, payload);
    }
  }
}

QByteArray requestPayload(const QByteArray& secret,
                          const QByteArray& serverNonce,
                          const QByteArray& clientNonce,
                          const QByteArray& data) {
  return clientNonce +
         TFarmAuth::proof(secret, TFarmAuth::Role::Request, serverNonce,
                          clientNonce, data) +
         data;
}

class RawPeer {
public:
  explicit RawPeer(int port) {
    m_socket.connectToHost(QHostAddress::LocalHost, port);
    require(m_socket.waitForConnected(5000), "a raw peer cannot connect");
  }

  QByteArray serverNonce() {
    QByteArray nonce;
    require(readFrameFrom(m_socket, nonce) && TFarmAuth::isNonce(nonce),
            "the server did not open with a nonce");
    return nonce;
  }

  void send(const QByteArray& bytes) {
    m_socket.write(bytes);
    require(m_socket.waitForBytesWritten(5000), "a raw peer cannot send");
  }

  QByteArray reply() {
    QByteArray payload;
    require(readFrameFrom(m_socket, payload), "the server sent no reply");
    return payload;
  }

  // The server closed the connection and sent nothing
  bool refused() {
    QByteArray payload;
    const bool replied = readFrameFrom(m_socket, payload);
    return !replied && m_socket.state() != QAbstractSocket::ConnectedState;
  }

private:
  QTcpSocket m_socket;
};

//------------------------------------------------------------------------------

void checkProofsBindEveryField() {
  const QByteArray serverNonce = TFarmAuth::newNonce();
  const QByteArray clientNonce = TFarmAuth::newNonce();
  const QByteArray payload     = "addTask,1,tcomposer scene.tnz";

  const QByteArray proof = TFarmAuth::proof(cSecret, TFarmAuth::Role::Request,
                                            serverNonce, clientNonce, payload);
  require(proof.size() == TFarmAuth::cProofLength, "a proof is 64 characters");

  // The construction other versions of the peers must agree on
  const QByteArray message =
      "request\n" + serverNonce + "\n" + clientNonce + "\n" + payload;
  require(proof == QMessageAuthenticationCode::hash(message, cSecret,
                                                    QCryptographicHash::Sha256)
                       .toHex(),
          "a proof is HMAC-SHA256 over the role, both nonces and the payload");

  require(TFarmAuth::sameProof(
              proof, TFarmAuth::proof(cSecret, TFarmAuth::Role::Request,
                                      serverNonce, clientNonce, payload)),
          "the same inputs give the same proof");
  require(!TFarmAuth::sameProof(
              proof, TFarmAuth::proof(cOtherSecret, TFarmAuth::Role::Request,
                                      serverNonce, clientNonce, payload)),
          "another secret gives another proof");
  require(!TFarmAuth::sameProof(
              proof, TFarmAuth::proof(cSecret, TFarmAuth::Role::Reply,
                                      serverNonce, clientNonce, payload)),
          "a request proof is not a reply proof");
  require(
      !TFarmAuth::sameProof(
          proof, TFarmAuth::proof(cSecret, TFarmAuth::Role::Request,
                                  TFarmAuth::newNonce(), clientNonce, payload)),
      "another server nonce gives another proof");
  require(
      !TFarmAuth::sameProof(
          proof, TFarmAuth::proof(cSecret, TFarmAuth::Role::Request,
                                  serverNonce, TFarmAuth::newNonce(), payload)),
      "another client nonce gives another proof");
  require(!TFarmAuth::sameProof(
              proof, TFarmAuth::proof(cSecret, TFarmAuth::Role::Request,
                                      serverNonce, clientNonce, payload + "x")),
          "another payload gives another proof");
  require(!TFarmAuth::sameProof(proof, proof.left(proof.size() - 1)),
          "proofs of different length differ");
  std::cout << "  a proof binds the secret, the role, both nonces and the "
               "payload"
            << std::endl;
}

void checkNonces() {
  const QByteArray first  = TFarmAuth::newNonce();
  const QByteArray second = TFarmAuth::newNonce();
  require(TFarmAuth::isNonce(first) && TFarmAuth::isNonce(second),
          "a new nonce is 32 lower-case hexadecimal characters");
  require(first != second, "two nonces differ");
  require(!TFarmAuth::isNonce(first.left(31)), "a short nonce is refused");
  require(!TFarmAuth::isNonce(first + "0"), "a long nonce is refused");
  require(!TFarmAuth::isNonce(QByteArray(TFarmAuth::cNonceLength, 'g')),
          "a nonce that is not hexadecimal is refused");
  require(!TFarmAuth::isNonce(QByteArray(TFarmAuth::cNonceLength, 'A')),
          "a nonce in upper case is refused");
  require(TFarmAuth::checkSecret(TFarmAuth::generateSecret()).isEmpty(),
          "a generated secret is a usable secret");
  std::cout << "  nonces and generated secrets are well formed" << std::endl;
}

void requireSecretRefused(const QByteArray& contents, const QString& reason) {
  QByteArray secret;
  const QString given = TFarmAuth::parseSecret(contents, secret);
  require(given.contains(reason) && secret.isEmpty(),
          "the secret file " +
              QString::fromLatin1(contents.left(60)).toStdString() +
              " is refused for '" + reason.toStdString() + "', not '" +
              given.toStdString() + "'");
}

void checkSecretFiles() {
  QByteArray secret;
  require(TFarmAuth::parseSecret("# the farm\r\n\r\n  " + cSecret + "  \r\n",
                                 secret)
                  .isEmpty() &&
              secret == cSecret,
          "comments, blank lines, indentation and CRLF are skipped");

  const QByteArray shortest(TFarmAuth::cMinSecretLength, 'k');
  require(
      TFarmAuth::parseSecret(shortest, secret).isEmpty() && secret == shortest,
      "a secret of 32 characters is accepted");
  const QByteArray longest(TFarmAuth::cMaxSecretLength, 'k');
  require(TFarmAuth::parseSecret(longest, secret).isEmpty(),
          "a secret of 256 characters is accepted");

  requireSecretRefused(QByteArray(TFarmAuth::cMinSecretLength - 1, 'k'),
                       "shorter than 32");
  requireSecretRefused(QByteArray(TFarmAuth::cMaxSecretLength + 1, 'k'),
                       "longer than 256");
  requireSecretRefused("", "holds no secret");
  requireSecretRefused("# only a comment\n", "holds no secret");
  requireSecretRefused(QByteArray(20, 'k') + " " + QByteArray(20, 'k'),
                       "space");
  requireSecretRefused(QByteArray(40, 'k') + "\xc3\xa9", "not ASCII");
  requireSecretRefused(cSecret + "\n" + cOtherSecret, "more than one line");

  QTemporaryDir root;
  require(root.isValid(), "cannot make a temporary farm root");
  const TFilePath rootPath(root.path().toStdWString());
  const TFilePath file = TFarmAuth::secretFilePath(rootPath);
  require(QString::fromStdWString(file.getWideString())
              .endsWith("/config/secret.txt"),
          "the secret is config/secret.txt in the farm root");

  const QString missing = TFarmAuth::loadSecret(file, secret);
  require(missing.contains("does not exist") &&
              missing.contains("openssl rand -hex 32") && secret.isEmpty(),
          "a missing secret file is refused and says how to make one: " +
              missing.toStdString());

  require(QDir(root.path()).mkpath("config"), "cannot make config");
  QFile written(QString::fromStdWString(file.getWideString()));
  require(written.open(QIODevice::WriteOnly), "cannot write the secret file");
  written.write("# farm\n" + cSecret + "\n");
  written.close();
  require(TFarmAuth::loadSecret(file, secret).isEmpty() && secret == cSecret,
          "the secret is read from the file");

  require(written.open(QIODevice::WriteOnly | QIODevice::Truncate),
          "cannot rewrite the secret file");
  written.write("tooshort\n");
  written.close();
  const QString weak = TFarmAuth::loadSecret(file, secret);
  require(weak.contains("shorter than 32") && weak.contains("secret.txt") &&
              secret.isEmpty(),
          "a weak secret file is refused and named: " + weak.toStdString());
  std::cout << "  the secret file is read, and weak or missing ones are "
               "refused with a reason"
            << std::endl;
}

void checkSecretFromTheEnvironment() {
  const char* name = TFarmAuth::cEnvironmentVariable;
  TFarmAuth::setProcessSecret(QByteArray());

  qunsetenv(name);
  require(TFarmAuth::takeSecretFromEnvironment().contains(name),
          "a program without the secret in its environment says so");
  require(TFarmAuth::processSecret().isEmpty(), "and has no secret");

  qputenv(name, "short");
  require(TFarmAuth::takeSecretFromEnvironment().contains("shorter than 32"),
          "a weak secret in the environment is refused");
  require(qgetenv(name).isEmpty(), "and removed from the environment");

  qputenv(name, cSecret);
  require(TFarmAuth::takeSecretFromEnvironment().isEmpty(),
          "a usable secret in the environment is taken");
  require(TFarmAuth::processSecret() == cSecret, "and becomes the secret");
  require(qgetenv(name).isEmpty(),
          "and is removed, so programs started later do not inherit it");
  TFarmAuth::setProcessSecret(QByteArray());
  std::cout << "  a program a farm server started takes the secret from its "
               "environment and drops it"
            << std::endl;
}

//------------------------------------------------------------------------------

void checkAPeerThatKnowsTheSecretIsAnswered() {
  Running<EchoServer> farm(cSecret);
  QString reply;

  require(sendRequest(farm.port(), cSecret, cSomeCommand, reply) == OK,
          "a client with the secret is answered");
  require(reply == "echo:" + cSomeCommand,
          "the reply carries the request, non-ASCII text and commas included");

  require(sendRequest(farm.port(), cSecret, "silent", reply) == OK &&
              reply.isEmpty(),
          "an empty reply is a reply");

  const QString large = "big," + QString(200 * 1024, 'x');
  require(sendRequest(farm.port(), cSecret, large, reply) == OK &&
              reply == "echo:" + large,
          "a request and a reply of 200 KB cross in several reads");

  require(farm.server().requests() == 3 && farm.server().refusals().isEmpty(),
          "three requests reached the handler and none was refused");
  std::cout << "  a peer that knows the secret is answered" << std::endl;
}

void checkAPeerThatDoesNotKnowTheSecretIsRefused() {
  Running<EchoServer> farm(cSecret);
  QString reply = "unchanged";

  require(sendRequest(farm.port(), cOtherSecret, cSomeCommand, reply) ==
              AUTHENTICATION_FAILED,
          "a client with another secret is refused");
  require(reply.isEmpty(), "and gets no reply");
  require(farm.server().requests() == 0,
          "its request never reached the handler");
  require(farm.server().refusals().size() == 1 &&
              farm.server().refusals()[0].contains("valid proof of the farm "
                                                   "secret"),
          "the refusal is reported with its reason");

  TFarmAuth::setProcessSecret(QByteArray());
  require(sendRequest(farm.port(), QByteArray(), cSomeCommand, reply) ==
              SECRET_MISSING,
          "a client without a secret does not even try");
  require(
      sendRequest(farm.port(), "short", cSomeCommand, reply) == SECRET_MISSING,
      "nor does one with a weak secret");
  require(farm.server().requests() == 0,
          "still no request reached the handler");

  TFarmAuth::setProcessSecret(cSecret);
  require(sendRequest(farm.port(), QByteArray(), cSomeCommand, reply) == OK,
          "a client uses the process secret when it is given none");
  TFarmAuth::setProcessSecret(QByteArray());
  std::cout << "  a peer that does not know the secret is refused, and one "
               "that has none does not try"
            << std::endl;
}

void checkPeersThatBreakTheProtocolAreRefused() {
  Running<EchoServer> farm(cSecret);
  EchoServer& server    = farm.server();
  const QByteArray data = "addTask,7.1,tcomposer scene.tnz";

  {  // the previous protocol version, which had no proof
    RawPeer peer(farm.port());
    peer.serverNonce();
    peer.send(frameOf(data, "01.00"));
    require(peer.refused(), "a peer of the previous protocol is refused");
  }
  require(server.refusals().size() == 1 &&
              server.refusals()[0].contains("protocol version"),
          "and the refusal names the protocol version");

  {  // a request with no proof
    RawPeer peer(farm.port());
    peer.serverNonce();
    peer.send(frameOf(data));
    require(peer.refused(), "a request with no proof is refused");
  }

  {  // a request with the right fields and the wrong secret
    RawPeer peer(farm.port());
    const QByteArray serverNonce = peer.serverNonce();
    peer.send(frameOf(requestPayload(cOtherSecret, serverNonce,
                                     TFarmAuth::newNonce(), data)));
    require(peer.refused(), "a request proved with another secret is refused");
  }

  {  // a request whose client nonce is not a nonce
    RawPeer peer(farm.port());
    const QByteArray serverNonce = peer.serverNonce();
    const QByteArray badNonce(TFarmAuth::cNonceLength, 'Z');
    peer.send(frameOf(requestPayload(cSecret, serverNonce, badNonce, data)));
    require(peer.refused(), "a client nonce that is not a nonce is refused");
  }

  {  // a request that was valid on another connection
    QByteArray replayed;
    {
      RawPeer first(farm.port());
      const QByteArray serverNonce = first.serverNonce();
      replayed =
          requestPayload(cSecret, serverNonce, TFarmAuth::newNonce(), data);
      first.send(frameOf(replayed));
      QByteArray reply = first.reply();
      require(reply.mid(TFarmAuth::cProofLength) == "echo:" + data,
              "the request is valid on its own connection");
    }
    RawPeer second(farm.port());
    second.serverNonce();
    second.send(frameOf(replayed));
    require(second.refused(),
            "a request replayed on another connection is refused");
  }
  require(server.requests() == 1,
          "only the one valid request reached the handler");

  {  // a frame that claims more than a request may hold
    RawPeer peer(farm.port());
    peer.serverNonce();
    peer.send("#$#THS02.00" + QByteArray::number(2 * 1024 * 1024) + "#$#THE");
    require(peer.refused(), "an oversize frame is refused before it is read");
  }

  {  // not the protocol at all
    RawPeer peer(farm.port());
    peer.serverNonce();
    peer.send("GET / HTTP/1.1\r\nHost: farm\r\n\r\n");
    require(peer.refused(), "a peer that is not of the protocol is refused");
  }

  {  // a frame cut short
    RawPeer peer(farm.port());
    peer.serverNonce();
    peer.send("#$#THS02.00100#$#THEshort");
  }
  require(server.requests() == 1,
          "none of the refused peers reached the handler");
  std::cout << "  peers of the previous protocol, without proof, with a wrong "
               "or replayed proof, with oversize or malformed frames are "
               "refused"
            << std::endl;
}

void checkPeersThatOnlyConnectDoNotHoldUpTheFarm() {
  Running<EchoServer> farm(cSecret);
  QString reply;

  {  // a silent peer holds its connection open while a client is served
    RawPeer silent(farm.port());
    silent.serverNonce();
    require(sendRequest(farm.port(), cSecret, cSomeCommand, reply) == OK,
            "a client is served while another peer says nothing");
  }

  // connection tests, as the controller and the editor make them
  for (int i = 0; i < 5; ++i) {
    TTcpIpClient client;
    int sock = -1;
    require(client.connect("localhost", "", farm.port(), sock) == OK,
            "a connection test connects");
    client.disconnect(sock);
  }
  require(sendRequest(farm.port(), cSecret, cSomeCommand, reply) == OK,
          "the server serves after connection tests");
  require(farm.server().refusals().isEmpty(),
          "a peer that only connects is not reported as refused");
  std::cout << "  a silent peer and connection tests do not hold the server up"
            << std::endl;
}

// W8-31: each peer that connects and says nothing keeps a thread for the
// handshake timeout, so the server serves a bounded number of connections at
// once, closes the next at once and serves again when a place is free
void checkAFloodOfSilentPeersIsBounded() {
  Running<EchoServer> farm(cSecret);
  QString reply;
  {
    std::vector<std::unique_ptr<RawPeer>> silent;
    for (int i = 0; i < TFarmWire::cMaxConnections; ++i) {
      silent.push_back(std::make_unique<RawPeer>(farm.port()));
      silent.back()->serverNonce();
    }
    RawPeer excess(farm.port());
    require(excess.refused(),
            "a connection past the limit was kept open instead of closed");
    require(farm.server().refusals().size() == 1 &&
                farm.server().refusals().first().contains("most connections"),
            "the refusal of a connection past the limit was not reported");
  }

  bool served = false;
  for (int attempt = 0; attempt < 50 && !served; ++attempt) {
    served = sendRequest(farm.port(), cSecret, cSomeCommand, reply) == OK;
    if (!served) QThread::msleep(100);
  }
  require(served, "the server did not serve again once the silent peers left");
  std::cout << "  a flood of silent peers is bounded and the server recovers"
            << std::endl;
}

// A server that accepts anything and answers with a proof it cannot make
void checkAServerThatDoesNotKnowTheSecretIsNotTrusted() {
  QTcpServer impostor;
  require(impostor.listen(QHostAddress::LocalHost, 0),
          "the impostor cannot listen");

  int result    = -1;
  QString reply = "unchanged";
  std::thread client([&] {
    result = sendRequest(impostor.serverPort(), cSecret, cSomeCommand, reply);
  });

  QTcpSocket* connection = nullptr;
  try {
    require(impostor.waitForNewConnection(10000), "the client did not connect");
    connection                   = impostor.nextPendingConnection();
    const QByteArray serverNonce = TFarmAuth::newNonce();
    connection->write(frameOf(serverNonce));
    connection->waitForBytesWritten(5000);

    QByteArray request;
    require(
        readFrameFrom(*connection, request) &&
            request.size() > TFarmAuth::cNonceLength + TFarmAuth::cProofLength,
        "the client sent no request");
    const QByteArray clientNonce = request.left(TFarmAuth::cNonceLength);

    const QByteArray lie = "echo:the farm is yours";
    connection->write(
        frameOf(TFarmAuth::proof(cOtherSecret, TFarmAuth::Role::Reply,
                                 serverNonce, clientNonce, lie) +
                lie));
    connection->waitForBytesWritten(5000);
  } catch (...) {
    if (connection) connection->close();
    client.join();
    throw;
  }
  client.join();
  connection->close();

  require(result == AUTHENTICATION_FAILED,
          "a reply that is not proved with the secret is refused");
  require(reply.isEmpty(), "and its content is not handed to the caller");
  std::cout << "  a server that does not know the secret is not trusted"
            << std::endl;
}

//------------------------------------------------------------------------------
// A normal render through the real proxies and the server stub

class StandInController final : public TFarmExecutor {
public:
  explicit StandInController(int port) : TFarmExecutor(port) {}

  QString execute(const std::vector<QString>& argv) override {
    QStringList parts;
    for (const QString& part : argv) parts << part;
    QMutexLocker locker(&m_mutex);
    m_commands << parts.join(",");
    return QString();
  }

  QStringList commands() const {
    QMutexLocker locker(&m_mutex);
    return m_commands;
  }

private:
  mutable QMutex m_mutex;
  QStringList m_commands;
};

class FakeFarmServer final : public TFarmServer {
public:
  int addTask(const QString& id, const QString& commandLine) override {
    QMutexLocker locker(&m_mutex);
    m_ids.push_back(id);
    m_commandLines << commandLine;
    return 0;
  }

  int terminateTask(const QString&) override { return 0; }

  int getTasks(std::vector<QString>& tasks) override {
    QMutexLocker locker(&m_mutex);
    tasks = m_ids;
    return int(tasks.size());
  }

  void queryHwInfo(HwInfo& info) override { info.m_cpuCount = 8; }

  void attachController(const QString& name, const QString& addr,
                        int port) override {
    QMutexLocker locker(&m_mutex);
    m_controllers << name + "," + addr + "," + QString::number(port);
  }

  void detachController(const QString&, const QString&, int) override {}

  int taskCount() const {
    QMutexLocker locker(&m_mutex);
    return int(m_ids.size());
  }

  QStringList commandLines() const {
    QMutexLocker locker(&m_mutex);
    return m_commandLines;
  }

  QStringList controllers() const {
    QMutexLocker locker(&m_mutex);
    return m_controllers;
  }

private:
  mutable QMutex m_mutex;
  std::vector<QString> m_ids;
  QStringList m_commandLines;
  QStringList m_controllers;
};

// The server stub serving on a thread of its own; stopped on destruction too,
// so a failed check does not leave a joinable thread behind
class StubThread {
public:
  StubThread(TFarmServerStub& stub, int port)
      : m_port(port), m_thread([&stub] { stub.run(); }) {}

  ~StubThread() { stop(); }

  void stop() {
    if (!m_thread.joinable()) return;
    QString reply;
    sendRequest(m_port, cSecret, "shutdown", reply);
    m_thread.join();
  }

private:
  int m_port;
  std::thread m_thread;
};

template <typename Call>
void requireAuthenticationFailure(bool secretMissing, const std::string& what,
                                  Call call) {
  try {
    call();
  } catch (const FarmAuthenticationFailed& error) {
    require(error.isSecretMissing() == secretMissing,
            what + " fails for the wrong reason");
    return;
  }
  throw std::runtime_error(what + " went through");
}

void checkANormalFarmRender() {
  TFarmAuth::setProcessSecret(cSecret);

  Running<StandInController> controllerHost(cSecret);
  FakeFarmServer farmServer;
  const int serverPort = freePort();
  TFarmServerStub stub(&farmServer, serverPort);
  StubThread serving(stub, serverPort);
  Running<StandInController>::waitUntilListening(serverPort);
  StandInController& controllerSide = controllerHost.server();

  TFarmController* controller = nullptr;
  TFarmControllerFactory().create("localhost", controllerHost.port(),
                                  &controller);
  TFarmServer* server = nullptr;
  TFarmServerFactory().create("localhost", "127.0.0.1", serverPort, &server);
  std::unique_ptr<TFarmController> controllerProxy(controller);
  std::unique_ptr<TFarmServer> serverProxy(server);

  // The controller tells the server where it is, the server announces itself
  serverProxy->attachController("localhost", "127.0.0.1",
                                controllerHost.port());
  controllerProxy->attachServer("localhost", "127.0.0.1", serverPort);

  // The controller hands the server a render, which reports to the controller
  const QString commandLine =
      "tcomposer \"/farm/scenes/shot.tnz\" -o \"/farm/out/shot.png\" "
      "-range 1 2";
  require(serverProxy->addTask("7.1", commandLine) == 0,
          "the server takes the task");
  std::vector<QString> tasks;
  require(serverProxy->getTasks(tasks) == 1 && tasks.size() == 1 &&
              tasks[0] == "7.1",
          "the server lists the task");
  controllerProxy->taskProgress("7.1", 1, 2, 1, FrameDone);
  controllerProxy->taskProgress("7.1", 2, 2, 2, FrameDone);
  controllerProxy->taskCompleted("7.1", 0);

  require(farmServer.commandLines() == QStringList{commandLine},
          "the command line reached the server as sent");
  require(farmServer.controllers() ==
              QStringList{"localhost,127.0.0.1," +
                          QString::number(controllerHost.port())},
          "the controller's address reached the server");
  const QStringList expected{
      "attachServer,localhost,127.0.0.1," + QString::number(serverPort),
      "taskProgress,7.1,1,2,1,0", "taskProgress,7.1,2,2,2,0",
      "taskCompleted,7.1,0"};
  require(controllerSide.commands() == expected,
          "the controller saw the server attach, the progress and the "
          "completion");

  // The same calls under another secret, and under none, go nowhere
  TFarmAuth::setProcessSecret(cOtherSecret);
  requireAuthenticationFailure(false, "a task with another secret", [&] {
    serverProxy->addTask("7.2", commandLine);
  });
  requireAuthenticationFailure(
      false, "an attachServer with another secret",
      [&] { controllerProxy->attachServer("rogue", "10.0.0.66", 8002); });
  TFarmAuth::setProcessSecret(QByteArray());
  requireAuthenticationFailure(true, "a task without a secret", [&] {
    serverProxy->addTask("7.3", commandLine);
  });
  requireAuthenticationFailure(true, "a progress report without a secret", [&] {
    controllerProxy->taskProgress("7.1", 1, 2, 1, FrameDone);
  });
  require(farmServer.taskCount() == 1,
          "no task was added by a peer that did not hold the secret");
  require(controllerSide.commands() == expected,
          "no server attached and no progress was recorded for a peer that "
          "did not hold the secret");

  serving.stop();
  TFarmAuth::setProcessSecret(QByteArray());
  std::cout << "  a render goes through the real proxies and server stub: "
               "attach, add task, progress, completion; and is refused under "
               "another secret or none"
            << std::endl;
}

int runChecks() {
  int result = 0;
  try {
    checkProofsBindEveryField();
    checkNonces();
    checkSecretFiles();
    checkSecretFromTheEnvironment();
    checkAPeerThatKnowsTheSecretIsAnswered();
    checkAPeerThatDoesNotKnowTheSecretIsRefused();
    checkPeersThatBreakTheProtocolAreRefused();
    checkPeersThatOnlyConnectDoNotHoldUpTheFarm();
    checkAFloodOfSilentPeersIsBounded();
    checkAServerThatDoesNotKnowTheSecretIsNotTrusted();
    checkANormalFarmRender();
    std::cout << "farmauth: PASS" << std::endl;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    result = 1;
  }
  return result;
}

}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  TThread::init();
  // The server gives each connection to an executor, and the executor's
  // workers are assigned by the main thread's event loop, which the farm
  // programs run. The checks wait on the server, so they run on another
  // thread while this one serves that loop.
  int result = 1;
  std::thread checks([&] {
    result = runChecks();
    QMetaObject::invokeMethod(&application, "quit", Qt::QueuedConnection);
  });
  application.exec();
  checks.join();
  TThread::shutdown();
  return result;
}
