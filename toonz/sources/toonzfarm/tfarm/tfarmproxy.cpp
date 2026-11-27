

#include "tconvert.h"
#include "tfarmproxy.h"
#include "ttcpip.h"
#include <QStringList>

//------------------------------------------------------------------------------

QString TFarmProxy::sendToStub(const QString &data) {
  TTcpIpClient client;

  int sock;
  int ret = client.connect(m_hostName, m_addr, m_port, sock);
  if (ret != OK) {
    throw CantConnectToStub(m_hostName, m_addr, m_port);
  }

  QString reply;
  ret = client.send(sock, data, reply);
  client.disconnect(sock);

  if (ret == OK) return reply;
  if (ret == SECRET_MISSING || ret == AUTHENTICATION_FAILED)
    throw FarmAuthenticationFailed(m_hostName, m_addr, m_port,
                                   ret == SECRET_MISSING);
  throw CantConnectToStub(m_hostName, m_addr, m_port);
}

//------------------------------------------------------------------------------

int TFarmProxy::extractArgs(const QString &s, std::vector<QString> &argv) {
  argv.clear();
  if (s == "") return 0;

  QStringList sl = s.split(',');
  int i;
  for (i = 0; i < sl.size(); i++) argv.push_back(sl.at(i));

  return argv.size();
}

//==============================================================================

TString CantConnectToStub::getMessage() const {
  std::string msg("Unable to connect to ");
  msg += m_hostName.toStdString();
  msg += " on port ";
  msg += std::to_string(m_port);

  return ::to_wstring(msg);
}

//==============================================================================

TString FarmAuthenticationFailed::getMessage() const {
  std::string msg;
  if (m_secretMissing)
    msg = "No usable farm secret is set, so " + m_hostName.toStdString() +
          " on port " + std::to_string(m_port) +
          " was not contacted. The secret is the first line of "
          "config/secret.txt in the farm root: at least 32 characters.";
  else
    msg = m_hostName.toStdString() + " on port " + std::to_string(m_port) +
          " did not accept the farm secret, or its reply does not prove that "
          "it knows it. Check that config/secret.txt in the farm root holds "
          "the same secret on every farm machine.";

  return ::to_wstring(msg);
}
