#include "tfarmcommand.h"

#include <QDir>
#include <QRegularExpression>
#include <QSet>

#include <iterator>

namespace {

//------------------------------------------------------------------------------
// Grammar: what TFarmTask::getCommandLine() builds for each program
//------------------------------------------------------------------------------

enum class Value { Path, Count, Scale, Address, Threads, TileSize };

struct Option {
  const char* name;
  int valueCount;
  Value values[2];
};

const Option cComposerOptions[] = {{"-tmsg", 1, {Value::Address}},
                                   {"-o", 1, {Value::Path}},
                                   {"-range", 2, {Value::Count, Value::Count}},
                                   {"-step", 1, {Value::Count}},
                                   {"-shrink", 1, {Value::Scale}},
                                   {"-multimedia", 1, {Value::Count}},
                                   {"-nthreads", 1, {Value::Threads}},
                                   {"-maxtilesize", 1, {Value::TileSize}}};

const Option cCleanupOptions[] = {{"-tmsg", 1, {Value::Address}},
                                  {"-overwriteAll", 0, {}},
                                  {"-overwriteNoPaint", 0, {}},
                                  {"-onlyvisible", 0, {}}};

struct Program {
  const char* name;
  bool composer;
  const Option* options;
  size_t optionCount;
};

const Program cPrograms[] = {
    {"tcomposer", true, cComposerOptions, std::size(cComposerOptions)},
    {"tcleanup", false, cCleanupOptions, std::size(cCleanupOptions)}};

#ifdef _WIN32
const char cExecutableSuffix[] = ".exe";
#else
const char cExecutableSuffix[] = "";
#endif

//------------------------------------------------------------------------------

bool isCount(const QString& text) {
  static const QRegularExpression count(
      QRegularExpression::anchoredPattern("[0-9]{1,9}"));
  return count.match(text).hasMatch();
}

bool isAddress(const QString& text) {
  static const QString octet =
      "(?:25[0-5]|2[0-4][0-9]|1[0-9][0-9]|[1-9]?[0-9])";
  static const QRegularExpression address(
      QRegularExpression::anchoredPattern("(?:" + octet + "\\.){3}" + octet));
  return address.match(text).hasMatch();
}

bool isHostName(const QString& text) {
  static const QRegularExpression name(
      QRegularExpression::anchoredPattern("[A-Za-z0-9_][A-Za-z0-9._-]{0,252}"));
  return name.match(text).hasMatch();
}

// A file argument must not be taken for an option by the program
bool isPath(const QString& text) {
  return !text.isEmpty() && !text.startsWith('-');
}

bool isScene(const QString& text) {
  return isPath(text) && text.endsWith(".tnz", Qt::CaseInsensitive);
}

bool isValid(Value kind, const QString& text) {
  switch (kind) {
  case Value::Path:
    return isPath(text);
  case Value::Scale: {
    static const QRegularExpression scale(
        QRegularExpression::anchoredPattern("-?[0-9]{1,9}(?:[.][0-9]{1,3})?"));
    return scale.match(text).hasMatch();
  }
  case Value::Count:
    return isCount(text);
  case Value::Address:
    return isAddress(text);
  case Value::Threads:
    return text == "single" || text == "half" || text == "all";
  case Value::TileSize:
    return text == "none" || isCount(text);
  }
  return false;
}

//------------------------------------------------------------------------------
// Tokens: words separated by spaces, a word between double quotes taken whole
//------------------------------------------------------------------------------

class Tokenizer {
public:
  bool feed(QChar c) {
    if (c.unicode() < 0x20 || c.unicode() == 0x7f)
      return fail("the command line has a control character");
    if (m_inQuotes) return feedQuoted(c);
    if (c == ' ') {
      endWord();
      return true;
    }
    if (m_closed) return fail("text follows a closing quote");
    if (c != '"') {
      m_word += c;
      m_open = true;
      return true;
    }
    if (m_open) return fail("a quote starts inside a word");
    m_inQuotes = m_open = true;
    return true;
  }

  bool finish() {
    if (m_inQuotes) return fail("a quote is not closed");
    endWord();
    return true;
  }

  QStringList tokens;
  QString reason;

private:
  bool feedQuoted(QChar c) {
    if (c != '"') {
      m_word += c;
      return true;
    }
    m_inQuotes = false;
    m_closed   = true;
    return true;
  }

  void endWord() {
    if (m_open) tokens << m_word;
    m_word.clear();
    m_open = m_closed = false;
  }

  bool fail(const QString& why) {
    reason = why;
    return false;
  }

  QString m_word;
  bool m_open     = false;
  bool m_inQuotes = false;
  bool m_closed   = false;
};

//------------------------------------------------------------------------------

QString shown(const QString& token) {
  return "\"" + token.left(64) + (token.size() > 64 ? "..." : "") + "\"";
}

// A result that refuses the command line for a reason and runs nothing
TFarmCommand::Result refuse(const QString& reason) {
  TFarmCommand::Result result;
  result.reason = reason;
  return result;
}

// The program token is tcomposer or tcleanup, bare or as a TFarmTask builds
// it on macOS or Windows. A token naming another directory or program is
// refused.
const Program* findProgram(const QString& token, QString& reason) {
  static const QRegularExpression allowed(QRegularExpression::anchoredPattern(
      "(?:[A-Za-z0-9._-]+\\.app/Contents/MacOS/)?(tcomposer|tcleanup)"
      "(?:\\.exe)?"));
  const QRegularExpressionMatch match = allowed.match(token);
  if (match.hasMatch()) {
    for (const Program& program : cPrograms)
      if (match.captured(1) == program.name) return &program;
  }

  const int separator = qMax(token.lastIndexOf('/'), token.lastIndexOf('\\'));
  const QString base  = token.mid(separator + 1);
  const bool ownName  = base == "tcomposer" || base == "tcomposer.exe" ||
                        base == "tcleanup" || base == "tcleanup.exe";
  reason =
      ownName ? "the program path " + shown(token) +
                    " is outside the install folder"
              : "the program " + shown(token) + " is not tcomposer or tcleanup";
  return nullptr;
}

const Option* findOption(const Program& program, const QString& name) {
  for (size_t i = 0; i < program.optionCount; ++i)
    if (name == program.options[i].name) return &program.options[i];
  return nullptr;
}

// Takes the option at tokens[index] and its values into arguments; returns the
// index after them, or -1 and the reason
int takeOption(const Program& program, const QStringList& tokens, int index,
               QStringList& arguments, QString& reason) {
  const QString& name  = tokens[index];
  const Option* option = findOption(program, name);
  if (!option) {
    reason =
        "the argument " + shown(name) + " is not accepted for " + program.name;
    return -1;
  }
  if (index + option->valueCount >= tokens.size()) {
    reason = "the option " + name + " is missing its value";
    return -1;
  }
  arguments << name;
  for (int v = 0; v < option->valueCount; ++v) {
    const QString& value = tokens[index + 1 + v];
    if (!isValid(option->values[v], value)) {
      reason = "the value " + shown(value) + " of " + name + " is not valid";
      return -1;
    }
    arguments << value;
  }
  return index + 1 + option->valueCount;
}

bool takeOptions(const Program& program, const QStringList& tokens, int first,
                 QStringList& arguments, QString& reason) {
  QSet<QString> seen;
  int index = first;
  while (index < tokens.size()) {
    if (seen.contains(tokens[index])) {
      reason = "the option " + tokens[index] + " is repeated";
      return false;
    }
    seen.insert(tokens[index]);
    index = takeOption(program, tokens, index, arguments, reason);
    if (index < 0) return false;
  }
  return true;
}

}  // namespace

//------------------------------------------------------------------------------

namespace TFarmCommand {

Result check(const QString& commandLine, const QString& installDir) {
  if (installDir.isEmpty())
    return refuse("the folder the server is installed in is not known");

  Tokenizer tokenizer;
  for (const QChar c : commandLine)
    if (!tokenizer.feed(c)) return refuse(tokenizer.reason);
  if (!tokenizer.finish()) return refuse(tokenizer.reason);

  const QStringList& tokens = tokenizer.tokens;
  if (tokens.isEmpty()) return refuse("the command line is empty");

  QString reason;
  const Program* program = findProgram(tokens[0], reason);
  if (!program) return refuse(reason);

  if (tokens.size() < 2 || !isScene(tokens[1]))
    return refuse("the first argument is not a .tnz scene file");

  Result result;
  result.arguments << tokens[1];
  if (!takeOptions(*program, tokens, 2, result.arguments, reason))
    return refuse(reason);

  result.accepted = true;
  result.composer = program->composer;
  result.program =
      QDir(installDir).filePath(QString(program->name) + cExecutableSuffix);
  return result;
}

// What a peer says about itself (its host name, address and port) is checked
// the same way whichever role it names.
static QString checkPeer(const QString& role, const QString& hostName,
                         const QString& address, int port) {
  if (!isHostName(hostName))
    return "the " + role + " name " + shown(hostName) + " is not a host name";
  if (!isAddress(address) && !isHostName(address))
    return "the " + role + " address " + shown(address) +
           " is not an IPv4 address or a host name";
  if (port < 1 || port > 65535)
    return "the " + role + " port " + QString::number(port) +
           " is not between 1 and 65535";
  return QString();
}

QString checkController(const QString& hostName, const QString& address,
                        int port) {
  return checkPeer("controller", hostName, address, port);
}

QString checkServer(const QString& hostName, const QString& address, int port) {
  return checkPeer("server", hostName, address, port);
}

bool sameServer(const QString& address, int port, const QString& otherAddress,
                int otherPort) {
  return port == otherPort &&
         address.compare(otherAddress, Qt::CaseInsensitive) == 0;
}

}  // namespace TFarmCommand
