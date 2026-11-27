#pragma once

#ifndef TFARMCOMMAND_H
#define TFARMCOMMAND_H

#include <QString>
#include <QStringList>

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

//------------------------------------------------------------------------------

namespace TFarmCommand {

//! The program and arguments a farm server may run for a task, or the reason it
//! refuses the task's command line.
struct Result {
  bool accepted = false;
  bool composer = false;  //!< tcomposer (a render) rather than tcleanup
  QString program;        //!< Absolute path in the install folder
  QStringList arguments;  //!< One entry per argument, quotes removed
  QString reason;         //!< Why the command line was refused
};

//! Checks a command line a farm controller sent to a server.
/*!
  Only the command lines TFarmTask::getCommandLine() builds are accepted:

    tcomposer <scene.tnz> [-tmsg <ip>] [-o <path>] [-range <n> <n>]
              [-step <n>] [-shrink <n>] [-multimedia <n>]
              [-nthreads single|half|all] [-maxtilesize none|<n>]
    tcleanup  <scene.tnz> [-tmsg <ip>] [-overwriteAll] [-overwriteNoPaint]
              [-onlyvisible]

  The program token may carry the macOS application bundle prefix
  (<name>.app/Contents/MacOS/) or the Windows ".exe" suffix, but no other
  directory. It never names the program that runs: the result's program is
  tcomposer or tcleanup in installDir, the folder the server was installed in.
  Any other program, option, option value or repeated option is refused.
*/
TFARMAPI Result check(const QString& commandLine, const QString& installDir);

//! Checks the controller a farm server is told to report to.
/*!
  The server hands the controller's host name and port to tcomposer as one
  "-farm <port>@<host>" argument, and connects to the controller by address,
  so what a peer sends with attachController is an argument of a program the
  server runs and is checked like one. The host name is 1 to 253 letters,
  digits, '.', '_' and '-', not starting with '.' or '-'; the address is an IPv4
  address or such a name; the port is 1 to 65535. Returns why it refuses them,
  or an empty string when they are accepted.
*/
TFARMAPI QString checkController(const QString& hostName,
                                 const QString& address, int port);

//! Checks the server a farm controller is told about (attachServer and
//! detachServer).
/*!
  The controller connects to a server by its address and port and hands it
  render commands, so what a peer sends is checked as checkController checks a
  controller: the host name is 1 to 253 letters, digits, '.', '_' and '-', not
  starting with '.' or '-'; the address is an IPv4 address or such a name; the
  port is 1 to 65535. Returns why it refuses them, or an empty string when they
  are accepted.
*/
TFARMAPI QString checkServer(const QString& hostName, const QString& address,
                             int port);

//! Whether two servers are the same one: the address (case does not matter) and
//! the port both agree. A server's host name is only a label, and a peer that
//! names another server's host name or address alone is not that server.
TFARMAPI bool sameServer(const QString& address, int port,
                         const QString& otherAddress, int otherPort);

}  // namespace TFarmCommand

#endif
