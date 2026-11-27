#pragma once

#include <QJsonObject>
#include <QString>

#include <string>
#include <vector>

namespace GroundzeroAutomation {

// The admission profile of an expression text, checked by the worker's own
// tokenizer and grammar before the native parser ever sees the text
// (contract w6-structure §4.1).
constexpr int MaxExpressionBytes      = 4096;
constexpr int MaxExpressionTokens     = 1024;
constexpr int MaxExpressionNesting    = 24;
constexpr int MaxExpressionReferences = 32;

// One reference of an expression text: a stage-object channel, as the native
// XsheetReferencePattern resolves it (object and channel names are
// case-insensitive natively), a column's drawing number (col<n>.cell), or an
// effect's curve (fx.<id>.<parameter>, as FxReferencePattern resolves it).
struct ExpressionReference final {
  enum class Object { Table, Column, Pegbar, Camera, Fx };
  Object object = Object::Table;
  // Zero-based column, pegbar or camera index; -1 for the table and effects.
  int index = -1;
  // rotation, scale, scale_x, scale_y or path_position; cell for a column's
  // drawing number at the frame; fx_parameter for an effect's curve.
  QString channel;
  // Byte offset and length of the object token in the text (for an effect,
  // "fx", the dot and its id).
  int position       = 0;
  int length         = 0;
  bool frameArgument = false;
  // Effects only: the id as written, the parameter, and the leaf of a
  // parameter set such as a color (empty when the parameter is a curve).
  QString fxId;
  QString parameter;
  QString leaf;

  // The canonical native token: table, col<n>, peg<n> or cam<n> (1-based);
  // fx.<id> for an effect.
  QString nativeToken() const;
  // Whether the reference reads a stage-object curve, which can take part in
  // a reference cycle; a drawing number and an effect's curve cannot.
  bool readsStageCurve() const;
};

struct ExpressionScan final {
  // Empty when the text is inside the profile; otherwise the error code of
  // the refusal (parse_error, unsupported_reference, resource_limit,
  // invalid_params) with its reason, message and byte position.
  QString code;
  QString reason;
  QString message;
  int position = -1;
  int tokens   = 0;
  int nesting  = 0;
  // Static node count of the text alone; references count one each here.
  int nodes = 0;
  // The text reads the frame (f, frame, r, rframe, t), calls cycle() or reads
  // a column's drawing number, which depends on where the sheet puts it.
  bool usesFrame = false;
  std::vector<ExpressionReference> references;
  // The literal n of every cycle(n) call, in text order.
  std::vector<double> cycleDivisors;

  bool admitted() const { return code.isEmpty(); }
  // status, code, reason, message, position, tokens, nesting, nodes and the
  // references with their native tokens and channels.
  QJsonObject diagnostic() const;
};

// Scans one expression text against the admission profile: size, printable
// ASCII, tokens, nesting, the native dialect's grammar without trailing
// tokens, the pure math functions (no random*), cycle(n) and pulse lengths
// as literals, and the reference targets (no x, y, z, shear, 3D, camera
// lens, volume or vertex references). A reference to an effect is read by its
// shape only; the sheet decides whether the effect and parameter exist. Never
// calls native code.
ExpressionScan scanExpression(const std::string& text);

// One token of the worker's tokenizer, which follows the native
// TSyntax::Tokenizer rule for rule (P-12 compares the two).
struct ExpressionToken final {
  enum class Kind { Ident, Number, Punct, End };
  Kind kind = Kind::End;
  std::string text;
  int position = 0;
};

// Tokenizes printable ASCII text; a double quote ends the scan with a Punct
// token holding it (string blocks belong to vertex references only).
std::vector<ExpressionToken> tokenizeExpression(const std::string& text);

}  // namespace GroundzeroAutomation
