#pragma once

#ifndef TFARMAUTH_H
#define TFARMAUTH_H

#include "tfilepath.h"

#include <QByteArray>
#include <QString>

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

//! Authentication between the peers of a render farm.
/*!
  The farm controller, the farm servers and their clients (the editor,
  tcomposer, tcleanup) share one secret. It is the first line of
  <farm root>/config/secret.txt that is neither empty nor a '#' comment: 32 to
  256 visible characters, for example the output of `openssl rand -hex 32`.

  Every connection is a challenge and a response in both directions:

    server -> client   a fresh nonce
    client -> server   the client's nonce, and a proof (the request, bound to
                       both nonces) followed by the request
    server -> client   a proof (the reply, bound to both nonces) followed by
                       the reply

  A proof is HMAC-SHA256 keyed with the secret, in lower case hexadecimal.
  A peer that cannot make the proof is not answered, and a client that cannot
  verify the proof of a reply discards it, so a peer that does not know the
  secret can neither give the farm a command nor pass itself off as a farm
  member. The secret never travels on the wire.
*/
namespace TFarmAuth {

const int cMinSecretLength = 32;
const int cMaxSecretLength = 256;
const int cNonceLength     = 32;  //!< Characters of a nonce (16 random bytes)
const int cProofLength     = 64;  //!< Characters of a proof (a SHA-256 digest)

//! The environment variable through which a farm server hands its secret to
//! the tcomposer and tcleanup processes it starts.
const char cEnvironmentVariable[] = "TFARM_SECRET";

//! The file in <farm root>/config that holds the secret.
const char cSecretFileName[] = "secret.txt";

enum class Role { Request, Reply };

//! Why a secret is not usable, or an empty string when it is.
TFARMAPI QString checkSecret(const QByteArray& secret);

//! Takes the secret out of the contents of a secret file. Returns why it can
//! not, or an empty string when the secret is set.
TFARMAPI QString parseSecret(const QByteArray& fileContents,
                             QByteArray& secret);

//! Reads the secret file. Returns why it can not, naming the file and how to
//! make one, or an empty string when the secret is set.
TFARMAPI QString loadSecret(const TFilePath& file, QByteArray& secret);

//! <farmRoot>/config/secret.txt
TFARMAPI TFilePath secretFilePath(const TFilePath& farmRoot);

//! A new secret: 32 random bytes in hexadecimal.
TFARMAPI QByteArray generateSecret();

//! The secret the clients and servers of this process use unless they are
//! given one of their own.
TFARMAPI void setProcessSecret(const QByteArray& secret);
TFARMAPI QByteArray processSecret();

//! For a program a farm server started: makes the secret in the environment
//! the process secret and removes it from the environment, so the programs
//! this one starts do not inherit it. Returns why it can not, or an empty
//! string when the secret is set.
TFARMAPI QString takeSecretFromEnvironment();

//! A fresh random nonce of cNonceLength characters.
TFARMAPI QByteArray newNonce();
TFARMAPI bool isNonce(const QByteArray& nonce);

//! The proof of a request or of a reply on the connection whose nonces are
//! given: HMAC-SHA256 over the role, both nonces and the payload.
TFARMAPI QByteArray proof(const QByteArray& secret, Role role,
                          const QByteArray& serverNonce,
                          const QByteArray& clientNonce,
                          const QByteArray& payload);

//! Compares two proofs in time that does not depend on where they differ.
TFARMAPI bool sameProof(const QByteArray& a, const QByteArray& b);

}  // namespace TFarmAuth

#endif
