#include "automation_expression_scan.h"

#include <QJsonArray>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <set>
#include <string>

namespace GroundzeroAutomation {
namespace {

// Thrown inside the scan to stop at the first refusal; never leaves this file.
struct Refusal final {
  QString code;
  QString reason;
  QString message;
  int position;
};

[[noreturn]] void refuse(const QString& code, const QString& reason,
                         const QString& message, int position) {
  throw Refusal{code, reason, message, position};
}

bool isAlpha(char c) {
  return std::isalpha(static_cast<unsigned char>(c)) != 0;
}
bool isDigit(char c) {
  return std::isdigit(static_cast<unsigned char>(c)) != 0;
}

// The native tokenizer's number rule: digits, an optional fraction, and an
// exponent only when its optional sign is followed by a digit.
int numberEnd(const std::string& text, int i) {
  while (i < int(text.size()) && isDigit(text[i])) ++i;
  if (i < int(text.size()) && text[i] == '.') {
    ++i;
    while (i < int(text.size()) && isDigit(text[i])) ++i;
  }
  return i;
}

int exponentEnd(const std::string& text, int start, int i) {
  if (text.compare(start, i - start, ".") == 0 || i >= int(text.size()) ||
      (text[i] != 'e' && text[i] != 'E'))
    return i;
  int exponent = i + 1;
  if (exponent < int(text.size()) &&
      (text[exponent] == '-' || text[exponent] == '+'))
    ++exponent;
  if (exponent >= int(text.size()) || !isDigit(text[exponent])) return i;
  while (exponent < int(text.size()) && isDigit(text[exponent])) ++exponent;
  return exponent;
}

int punctEnd(const std::string& text, int i) {
  static const std::set<std::string> pairs{"==", "!=", ">=", "<=", "||", "&&"};
  if (i + 1 < int(text.size()) && pairs.count(text.substr(i, 2))) return i + 2;
  return i + 1;
}

// ---- grammar -------------------------------------------------------------

const std::set<std::string>& binaryOperators() {
  static const std::set<std::string> operators{
      "+",  "-",  "*",  "/",  "^",  "%",  ">",   "<",
      ">=", "<=", "==", "!=", "&&", "||", "and", "or"};
  return operators;
}

enum class Call { One, Two, Three, Wave, Pulse, Shaped, Cycle };

// The pure math set of the native grammar (tgrammar.cpp), by exact name: the
// native keyword table is case-sensitive.
const std::map<std::string, Call>& functions() {
  static const std::map<std::string, Call> table{
      {"sin", Call::One},         {"cos", Call::One},
      {"tan", Call::One},         {"sinh", Call::One},
      {"cosh", Call::One},        {"tanh", Call::One},
      {"atan", Call::One},        {"log", Call::One},
      {"exp", Call::One},         {"floor", Call::One},
      {"ceil", Call::One},        {"ceiling", Call::One},
      {"round", Call::One},       {"abs", Call::One},
      {"sign", Call::One},        {"sqrt", Call::One},
      {"sqr", Call::One},         {"atan2", Call::Two},
      {"min", Call::Two},         {"max", Call::Two},
      {"step", Call::Two},        {"crop", Call::Three},
      {"clamp", Call::Three},     {"smoothstep", Call::Three},
      {"wave", Call::Wave},       {"pulse", Call::Pulse},
      {"bump", Call::Pulse},      {"saw", Call::Shaped},
      {"sawtooth", Call::Shaped}, {"cycle", Call::Cycle}};
  return table;
}

const std::set<std::string>& randomFunctions() {
  static const std::set<std::string> names{"random",    "rnd",      "random_s",
                                           "rnd_s",     "random_p", "rnd_p",
                                           "random_ps", "rnd_ps"};
  return names;
}

std::string lower(std::string text) {
  for (char& c : text) c = char(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

// The native channel names (matchChannelName) and what the profile does with
// each: an admitted channel, or the reason it is refused.
struct ChannelName final {
  QString channel;
  QString refusal;
};

const std::map<std::string, ChannelName>& channelNames() {
  static const std::map<std::string, ChannelName> names = [] {
    std::map<std::string, ChannelName> result;
    const auto add = [&result](std::initializer_list<const char*> aliases,
                               const QString& channel, const QString& refusal) {
      for (const char* alias : aliases) result[alias] = {channel, refusal};
    };
    add({"rot", "ang", "angle"}, "rotation", {});
    add({"sc", "scale"}, "scale", {});
    add({"sx", "scalex", "xscale", "xs", "sh", "scaleh", "hscale", "hs"},
        "scale_x", {});
    add({"sy", "scaley", "yscale", "ys", "sv", "scalev", "vscale", "vs"},
        "scale_y", {});
    add({"path", "pos"}, "path_position", {});
    add({"x", "ew", "y", "ns"}, {}, "preference_dependent_unit");
    add({"z", "zdepth"}, {}, "no_worker_measure");
    add({"shearx", "shx", "shearh", "shh", "sheary", "shy", "shearv", "shv",
         "rotx", "angx", "rotationx", "anglex", "roty", "angy", "rotationy",
         "angley", "focus", "focusz", "aperture"},
        {}, "outside_profile");
    add({"volume"}, {}, "outside_profile");
    add({"cell"}, "cell", {});
    return result;
  }();
  return names;
}

// Parses an object token as XsheetReferencePattern::matchObjectName does.
bool objectToken(const std::string& text, int position,
                 ExpressionReference& reference) {
  const std::string name = lower(text);
  std::size_t letters    = 0;
  while (letters < name.size() && isAlpha(name[letters])) ++letters;
  if (letters == 0) return false;
  const std::string word   = name.substr(0, letters);
  const std::string digits = name.substr(letters);
  for (char c : digits)
    if (!isDigit(c)) return false;
  if (digits.empty()) {
    if (word != "table" && word != "tab") return false;
    reference.object = ExpressionReference::Object::Table;
    reference.index  = -1;
    return true;
  }
  if (word == "col")
    reference.object = ExpressionReference::Object::Column;
  else if (word == "peg" || word == "pegbar")
    reference.object = ExpressionReference::Object::Pegbar;
  else if (word == "cam" || word == "camera")
    reference.object = ExpressionReference::Object::Camera;
  else
    return false;
  // The native index has no overflow check: bound the digits first.
  if (digits.size() > 5)
    refuse("unsupported_reference", "index_out_of_range",
           "An object index in an expression exceeds 99999.", position);
  const int index = std::stoi(digits);
  if (index < 1) return false;
  reference.index = index - 1;
  return true;
}

class Grammar final {
public:
  Grammar(const std::vector<ExpressionToken>& tokens, ExpressionScan& scan)
      : m_tokens(tokens), m_scan(scan) {}

  void parseAll() {
    parseExpression();
    if (upcoming().kind != ExpressionToken::Kind::End)
      refuse("parse_error", "trailing_tokens",
             "Text follows a complete expression; the native parser would "
             "ignore it.",
             upcoming().position);
  }

private:
  const std::vector<ExpressionToken>& m_tokens;
  ExpressionScan& m_scan;
  std::size_t m_index = 0;
  int m_depth         = 0;

  const ExpressionToken& upcoming() const { return m_tokens[m_index]; }
  const ExpressionToken& advance() {
    const ExpressionToken& token = m_tokens[m_index];
    if (token.kind != ExpressionToken::Kind::End) ++m_index;
    return token;
  }
  bool lookingAt(const char* text) const { return upcoming().text == text; }

  void expect(const char* text) {
    if (!lookingAt(text))
      refuse("parse_error", "syntax",
             QString("Expected '%1' in the expression.").arg(text),
             upcoming().position);
    advance();
  }

  // Recursion is bounded by the nesting the pre-scan measured; this guard
  // keeps it bounded whatever the pre-scan counted.
  void enter() {
    if (++m_depth > 2 * MaxExpressionNesting + 4)
      refuse("resource_limit", "nesting", "The expression nests too deeply.",
             upcoming().position);
  }

  void parseExpression() {
    enter();
    parseTerm();
    for (;;) {
      if (upcoming().kind != ExpressionToken::Kind::End &&
          binaryOperators().count(upcoming().text)) {
        advance();
        ++m_scan.nodes;
        parseTerm();
      } else if (lookingAt("?")) {
        advance();
        ++m_scan.nodes;
        parseExpression();
        expect(":");
        parseTerm();
      } else {
        break;
      }
    }
    --m_depth;
  }

  void parseTerm() {
    while (lookingAt("-") || lookingAt("!") || lookingAt("not")) {
      advance();
      ++m_scan.nodes;
    }
    parsePrimary();
  }

  void parseNumber(const ExpressionToken& token) {
    const double value = QString::fromStdString(token.text).toDouble();
    if (token.text == "." || !std::isfinite(value))
      refuse("invalid_params", "non_finite",
             "A number in the expression is not a finite value.",
             token.position);
    ++m_scan.nodes;
  }

  void parsePrimary() {
    const ExpressionToken& token = advance();
    if (token.kind == ExpressionToken::Kind::Number) return parseNumber(token);
    if (token.text == "(") {
      parseExpression();
      expect(")");
      return;
    }
    if (token.kind != ExpressionToken::Kind::Ident)
      refuse("parse_error",
             token.kind == ExpressionToken::Kind::End ? "incomplete"
                                                      : "unexpected_token",
             token.kind == ExpressionToken::Kind::End
                 ? "The expression ends where an operand is expected."
                 : "An operand is expected here.",
             token.position);
    parseIdentifier(token);
  }

  void parseIdentifier(const ExpressionToken& token) {
    static const std::set<std::string> variables{"t", "f", "frame", "r",
                                                 "rframe"};
    if (token.text == "pi") {
      ++m_scan.nodes;
      return;
    }
    if (variables.count(token.text)) {
      ++m_scan.nodes;
      m_scan.usesFrame = true;
      return;
    }
    const auto function = functions().find(token.text);
    if (function != functions().end())
      return parseCall(token, function->second);
    if (randomFunctions().count(token.text))
      refuse("invalid_params", "function_not_admitted",
             "random functions use an unbounded process-wide table and are "
             "not admitted (D-SS-4).",
             token.position);
    if (token.text == "fx") return parseFxReference(token);
    if (token.text == "vertex")
      refuse("unsupported_reference", "plastic_vertex",
             "Plastic vertex references are outside the profile.",
             token.position);
    ExpressionReference reference;
    if (!objectToken(token.text, token.position, reference))
      refuse("parse_error", "unknown_identifier",
             QString("'%1' is not a function, variable or object of the "
                     "expression grammar.")
                 .arg(QString::fromStdString(token.text)),
             token.position);
    reference.position = token.position;
    reference.length   = int(token.text.size());
    parseReference(reference);
  }

  void parseReference(ExpressionReference& reference) {
    if (!lookingAt("."))
      refuse("parse_error", "incomplete_reference",
             "An object reference needs a channel: <object>.<channel>.",
             upcoming().position);
    advance();
    const ExpressionToken& name = advance();
    const auto channel          = channelNames().find(lower(name.text));
    if (name.kind != ExpressionToken::Kind::Ident ||
        channel == channelNames().end())
      refuse("parse_error", "unknown_channel",
             "The reference names no channel of the native grammar.",
             name.position);
    // Natively a drawing number is the lowercase word cell, on a column only.
    if (channel->second.channel == "cell" &&
        (name.text != "cell" ||
         reference.object != ExpressionReference::Object::Column))
      refuse("parse_error", "unknown_channel",
             "A drawing number is col<n>.cell, in lowercase, on a column.",
             name.position);
    if (!channel->second.refusal.isEmpty())
      refuse("unsupported_reference", channel->second.refusal,
             QString("References to '%1' are outside the expression profile.")
                 .arg(QString::fromStdString(name.text)),
             name.position);
    reference.channel = channel->second.channel;
    if (reference.channel == "cell") m_scan.usesFrame = true;
    finishReference(reference);
  }

  // The optional frame argument, then the reference limit.
  void finishReference(ExpressionReference& reference) {
    ++m_scan.nodes;
    if (lookingAt("(")) {
      advance();
      reference.frameArgument = true;
      parseExpression();
      expect(")");
    }
    if (int(m_scan.references.size()) >= MaxExpressionReferences)
      refuse("resource_limit", "references",
             "An expression may hold at most 32 references.",
             reference.position);
    m_scan.references.push_back(reference);
  }

  // The next token as a name of an fx reference.
  const ExpressionToken& fxName() {
    const ExpressionToken& name = advance();
    if (name.kind != ExpressionToken::Kind::Ident)
      refuse("parse_error", "incomplete_reference",
             "An effect reference is fx.<id>.<parameter>, with a leaf after a "
             "parameter set such as a color.",
             name.position);
    return name;
  }

  // fx.<id>.<parameter>[.<leaf>][(frame)]. Only the shape is read: whether
  // the effect and parameter exist, and name a curve, is the sheet's to say.
  void parseFxReference(const ExpressionToken& token) {
    ExpressionReference reference;
    reference.object   = ExpressionReference::Object::Fx;
    reference.channel  = "fx_parameter";
    reference.position = token.position;
    expect(".");
    const ExpressionToken& id = fxName();
    reference.fxId            = QString::fromStdString(id.text);
    reference.length = id.position + int(id.text.size()) - token.position;
    expect(".");
    reference.parameter = QString::fromStdString(fxName().text);
    if (lookingAt(".")) {
      advance();
      reference.leaf = QString::fromStdString(fxName().text);
    }
    finishReference(reference);
  }

  // One argument; returns whether it was a single number literal, and its
  // value then.
  bool parseArgument(double& literal) {
    const std::size_t start = m_index;
    parseExpression();
    const ExpressionToken& only = m_tokens[start];
    if (m_index != start + 1 || only.kind != ExpressionToken::Kind::Number)
      return false;
    literal = QString::fromStdString(only.text).toDouble();
    return true;
  }

  // Arguments up to the closing parenthesis; `implicit` admits the native
  // "arg;" first argument. Returns the explicit arguments (after any ';').
  std::vector<std::pair<bool, double>> parseArguments(bool implicit) {
    std::vector<std::pair<bool, double>> arguments;
    bool semicolon = false;
    for (;;) {
      double literal       = 0;
      const bool isLiteral = parseArgument(literal);
      arguments.push_back({isLiteral, literal});
      if (lookingAt(",")) {
        advance();
        continue;
      }
      if (lookingAt(";") && implicit && !semicolon && arguments.size() == 1) {
        advance();
        semicolon = true;
        arguments.clear();
        continue;
      }
      break;
    }
    expect(")");
    return arguments;
  }

  void requireCount(const ExpressionToken& token, std::size_t count,
                    std::size_t minimum, std::size_t maximum) {
    if (count < minimum || count > maximum)
      refuse("parse_error", "argument_count",
             QString("%1() takes %2 to %3 arguments.")
                 .arg(QString::fromStdString(token.text))
                 .arg(minimum)
                 .arg(maximum),
             token.position);
  }

  void parseCall(const ExpressionToken& token, Call kind) {
    expect("(");
    ++m_scan.nodes;
    const bool implicit =
        kind == Call::Wave || kind == Call::Pulse || kind == Call::Shaped;
    if (implicit) ++m_scan.nodes;
    const auto arguments = parseArguments(implicit);
    switch (kind) {
    case Call::One:
    case Call::Cycle:
      requireCount(token, arguments.size(), 1, 1);
      break;
    case Call::Two:
      requireCount(token, arguments.size(), 2, 2);
      break;
    case Call::Three:
      requireCount(token, arguments.size(), 3, 3);
      break;
    case Call::Wave:
      requireCount(token, arguments.size(), 1, 1);
      break;
    case Call::Pulse:
    case Call::Shaped:
      requireCount(token, arguments.size(), 1, 2);
      break;
    }
    if (kind == Call::Cycle) requireCycle(token, arguments.front());
    if (kind == Call::Pulse && arguments.size() == 2 &&
        (!arguments[1].first || arguments[1].second == 0))
      refuse("invalid_params", "pulse_length",
             "A pulse length must be a non-zero number literal.",
             token.position);
  }

  void requireCycle(const ExpressionToken& token,
                    const std::pair<bool, double>& argument) {
    if (!argument.first || argument.second < 1 ||
        argument.second != std::floor(argument.second))
      refuse("invalid_params", "cycle_period",
             "cycle() takes an integer literal of at least 1.", token.position);
    m_scan.usesFrame = true;
    m_scan.cycleDivisors.push_back(argument.second);
  }
};

// Size, characters, token count and nesting, before any grammar.
void prescan(const std::string& text,
             const std::vector<ExpressionToken>& tokens, ExpressionScan& scan) {
  if (text.empty() || int(text.size()) > MaxExpressionBytes)
    refuse("resource_limit", "text_size",
           "An expression holds 1 to 4096 bytes.", 0);
  for (int i = 0; i < int(text.size()); ++i)
    if (text[i] < 0x20 || text[i] > 0x7e)
      refuse("invalid_params", "character",
             "An expression holds printable ASCII only.", i);
  if (text.rfind("seexpr1:", 0) == 0)
    refuse("unsupported_reference", "seexpr",
           "SeExpr expressions are read only.", 0);
  scan.tokens = int(tokens.size()) - 1;
  if (scan.tokens > MaxExpressionTokens)
    refuse("resource_limit", "tokens",
           "An expression holds at most 1024 tokens.",
           tokens[MaxExpressionTokens].position);
  int depth = 0;
  for (const ExpressionToken& token : tokens) {
    if (token.text == "\"")
      refuse("parse_error", "string_literal",
             "Quoted text belongs to vertex references, which are outside the "
             "profile.",
             token.position);
    if (token.text == "(" || token.text == "?") ++depth;
    if (token.text == ")" || token.text == ":") --depth;
    scan.nesting = std::max(scan.nesting, depth);
    if (depth > MaxExpressionNesting)
      refuse("resource_limit", "nesting",
             "An expression nests at most 24 levels.", token.position);
  }
}

QString objectWord(ExpressionReference::Object object) {
  switch (object) {
  case ExpressionReference::Object::Table:
    return "table";
  case ExpressionReference::Object::Column:
    return "col";
  case ExpressionReference::Object::Pegbar:
    return "peg";
  case ExpressionReference::Object::Camera:
    return "cam";
  case ExpressionReference::Object::Fx:
    return "fx";
  }
  return {};
}

}  // namespace

QString ExpressionReference::nativeToken() const {
  if (object == Object::Table) return "table";
  if (object == Object::Fx) return "fx." + fxId;
  return objectWord(object) + QString::number(index + 1);
}

bool ExpressionReference::readsStageCurve() const {
  return object != Object::Fx && channel != "cell";
}

std::vector<ExpressionToken> tokenizeExpression(const std::string& text) {
  std::vector<ExpressionToken> tokens;
  int i          = 0;
  const int size = int(text.size());
  while (true) {
    while (i < size && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
    if (i >= size) break;
    const int start = i;
    ExpressionToken token;
    token.position = start;
    if (text[i] == '"') {
      token.kind = ExpressionToken::Kind::Punct;
      token.text = "\"";
      tokens.push_back(token);
      break;
    }
    if (isAlpha(text[i]) || text[i] == '_') {
      while (i < size &&
             (isAlpha(text[i]) || isDigit(text[i]) || text[i] == '_'))
        ++i;
      token.kind = ExpressionToken::Kind::Ident;
    } else if (isDigit(text[i]) || text[i] == '.') {
      i          = exponentEnd(text, start, numberEnd(text, i));
      token.kind = ExpressionToken::Kind::Number;
    } else {
      i          = punctEnd(text, i);
      token.kind = ExpressionToken::Kind::Punct;
    }
    token.text = text.substr(start, i - start);
    tokens.push_back(token);
  }
  ExpressionToken end;
  end.position = size;
  tokens.push_back(end);
  return tokens;
}

ExpressionScan scanExpression(const std::string& text) {
  ExpressionScan scan;
  try {
    const std::vector<ExpressionToken> tokens =
        text.size() <= std::size_t(MaxExpressionBytes)
            ? tokenizeExpression(text)
            : std::vector<ExpressionToken>{ExpressionToken{}};
    prescan(text, tokens, scan);
    Grammar(tokens, scan).parseAll();
  } catch (const Refusal& refusal) {
    scan.code     = refusal.code;
    scan.reason   = refusal.reason;
    scan.message  = refusal.message;
    scan.position = refusal.position;
    scan.references.clear();
    scan.cycleDivisors.clear();
  }
  return scan;
}

QJsonObject ExpressionScan::diagnostic() const {
  QJsonArray found;
  for (const ExpressionReference& reference : references)
    found.append(QJsonObject{{"token", reference.nativeToken()},
                             {"channel", reference.channel},
                             {"position", reference.position},
                             {"frame_argument", reference.frameArgument}});
  QJsonObject result{{"status", admitted() ? "admitted" : "invalid"},
                     {"tokens", tokens},
                     {"nesting", nesting},
                     {"nodes", nodes},
                     {"references", found}};
  if (!admitted()) {
    result.insert("code", code);
    result.insert("reason", reason);
    result.insert("message", message);
    result.insert("position", position);
  }
  return result;
}

}  // namespace GroundzeroAutomation
