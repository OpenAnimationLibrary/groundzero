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
// to compile or evaluate, or when its saved document cannot be run. A
// render's frame failure callback carries only text, so the message states the
// channel, the kind of failure and the effect's own id in a tag that parse()
// reads back: "SeExpr <channel> [<kind>] (<fx id>): <native message>", the
// kind one of TSeExpr::errorKindName's names and the id part absent for an
// effect without one. The channel is RGB, alpha or document.
class TSeExprFailure final : public TException {
public:
  struct Tag {
    TSeExpr::ErrorKind kind = TSeExpr::ErrorKind::None;
    std::string channel;
    std::string fxId;
    std::string message;
  };

  TSeExprFailure(TSeExpr::ErrorKind kind, const std::string &channel,
                 const std::string &message, const std::string &fxId = "")
      : TException("SeExpr " + channel + " [" + TSeExpr::errorKindName(kind) +
                   "]" + (fxId.empty() ? "" : " (" + fxId + ")") + ": " +
                   message)
      , m_kind(kind)
      , m_channel(channel)
      , m_fxId(fxId) {}

  TSeExpr::ErrorKind kind() const { return m_kind; }
  const std::string &channel() const { return m_channel; }
  const std::string &fxId() const { return m_fxId; }

  // Reads the tag of a message this class made; false for any other text.
  static bool parse(const std::string &text, Tag &tag) {
    const std::string prefix = "SeExpr ";
    if (text.compare(0, prefix.size(), prefix) != 0) return false;
    const std::size_t space = text.find(' ', prefix.size());
    if (space == std::string::npos || text.compare(space, 2, " [") != 0)
      return false;
    const std::size_t close = text.find(']', space);
    if (close == std::string::npos) return false;
    const TSeExpr::ErrorKind kind = TSeExpr::parseErrorKind(
        text.substr(space + 2, close - space - 2));
    if (kind == TSeExpr::ErrorKind::None) return false;
    std::size_t at = close + 1;
    std::string fxId;
    if (text.compare(at, 2, " (") == 0) {
      const std::size_t end = text.find("): ", at);
      if (end == std::string::npos) return false;
      fxId = text.substr(at + 2, end - at - 2);
      at   = end + 1;
    }
    if (text.compare(at, 2, ": ") != 0) return false;
    tag.kind    = kind;
    tag.channel = text.substr(prefix.size(), space - prefix.size());
    tag.fxId    = fxId;
    tag.message = text.substr(at + 2);
    return true;
  }

private:
  TSeExpr::ErrorKind m_kind;
  std::string m_channel;
  std::string m_fxId;
};
