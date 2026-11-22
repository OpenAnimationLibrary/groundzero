#pragma once

#include "tseexpr.h"
#include "texception.h"

#include <string>
#include <vector>

class TStringParam;
namespace TSyntax { class Grammar; }

// Native discovery interface; the editor never owns the effect or its state.
class TFxSeExprSource {
public:
  virtual ~TFxSeExprSource() = default;
  virtual TStringParam *seExprDocumentParam() const = 0;
  // Borrowed only while binding an editor's guarded, transient link resolver.
  // Rendering snapshots never retain or consult this native grammar pointer.
  virtual const TSyntax::Grammar *seExprGrammar() const { return nullptr; }
  virtual bool supportsSeExprSurfaceDocument() const { return false; }
  virtual bool validateSeExprDocument(
      const std::wstring &document, double frame, std::string &error,
      std::vector<TSeExpr::Error> *diagnostics = nullptr) const = 0;
  virtual std::vector<TSeExpr::Variable> seExprVariables(double frame) const = 0;
  virtual std::vector<TSeExpr::Function> seExprFunctions(double frame) const = 0;
  virtual bool previewSeExprDocument(const std::wstring &document, double frame,
                                     std::string &value, std::string &error) const = 0;
  virtual bool sampleSeExprDocument(const std::wstring &document, double frame,
                                     TSeExpr::Value &rgb, double &alpha,
                                     std::string &error) const = 0;
};

// The exception a SeExpr effect throws when one of its channel programs fails
// to compile or evaluate. A render's frame failure callback carries only
// text, so the message states the channel and the kind of failure in a tag
// that parse() reads back: "SeExpr <channel> [<kind>]: <native message>",
// the kind one of TSeExpr::errorKindName's names.
class TSeExprFailure final : public TException {
public:
  struct Tag {
    TSeExpr::ErrorKind kind = TSeExpr::ErrorKind::None;
    std::string channel;
    std::string message;
  };

  TSeExprFailure(TSeExpr::ErrorKind kind, const std::string &channel,
                 const std::string &message)
      : TException("SeExpr " + channel + " [" + TSeExpr::errorKindName(kind) +
                   "]: " + message)
      , m_kind(kind)
      , m_channel(channel) {}

  TSeExpr::ErrorKind kind() const { return m_kind; }
  const std::string &channel() const { return m_channel; }

  // Reads the tag of a message this class made; false for any other text.
  static bool parse(const std::string &text, Tag &tag) {
    const std::string prefix = "SeExpr ";
    if (text.compare(0, prefix.size(), prefix) != 0) return false;
    const std::size_t space = text.find(' ', prefix.size());
    if (space == std::string::npos || text.compare(space, 2, " [") != 0)
      return false;
    const std::size_t close = text.find("]: ", space);
    if (close == std::string::npos) return false;
    const TSeExpr::ErrorKind kind = TSeExpr::parseErrorKind(
        text.substr(space + 2, close - space - 2));
    if (kind == TSeExpr::ErrorKind::None) return false;
    tag.kind    = kind;
    tag.channel = text.substr(prefix.size(), space - prefix.size());
    tag.message = text.substr(close + 3);
    return true;
  }

private:
  TSeExpr::ErrorKind m_kind;
  std::string m_channel;
};
