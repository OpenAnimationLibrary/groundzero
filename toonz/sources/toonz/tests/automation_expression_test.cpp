#include "tests/automation_expression_test.h"

#include "automation.h"
#include "automation_dispatch.h"
#include "automation_animation.h"
#include "automation_columns.h"
#include "automation_curve_data.h"
#include "automation_expression.h"
#include "automation_expression_graph.h"
#include "automation_expression_scan.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "texpression.h"
#include "tfx.h"
#include "tgrammar.h"
#include "tparamcontainer.h"
#include "tparser.h"
#include "ttokenizer.h"
#include "toonz/fxdag.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectid.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txsheet.h"
#include "toonz/txsheetexpr.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QTemporaryDir>

#include <atomic>
#include <thread>

#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <random>
#include <regex>
#include <stdexcept>
#include <string>
#include <vector>

namespace GroundzeroAutomation {
namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

Error caught(const std::function<void()>& action) {
  try {
    action();
  } catch (const Error& error) {
    return error;
  }
  throw std::runtime_error("An expression request was not refused");
}

// The refusal the action raises, or null when it succeeds.
std::unique_ptr<Error> caught_or_null(const std::function<void()>& action) {
  try {
    action();
  } catch (const Error& error) {
    return std::make_unique<Error>(error);
  }
  return nullptr;
}

// ---- scan -----------------------------------------------------------------

void scanAdmitsTheProfile() {
  struct Row {
    const char* text;
    int references;
  };
  const Row rows[] = {{"1", 0},
                      {"f * 2 + pi", 0},
                      {"peg1.rot", 1},
                      {"PEG1.Rot(f - 1) + col2.scalex", 2},
                      {"COL1.SC * table.ang / cam1.sy", 3},
                      {"pegbar1.path", 1},
                      {"clamp(sin(f * 3), -0.5, 0.5)", 0},
                      {"pulse(f; 12, 4) + wave(f; 24) + saw(8)", 0},
                      {"cycle(3)", 0},
                      {"f > 10 ? 1 : f < 2 ? -1 : 0", 0},
                      {"not (f == 3) and r != 1 || !t", 0},
                      {"1.5e3 + .5 + 3. + 2E-2", 0},
                      {"col1.cell", 1},
                      {"COL2.Sc + col1.cell(f - 1)", 2},
                      {"fx.blur01.value", 1},
                      {"1 + fx.Glow01.color.r(f - 1) * 2", 1},
                      {"fx . a . b + fx.c.d", 2}};
  for (const Row& row : rows) {
    const ExpressionScan scan = scanExpression(row.text);
    require(scan.admitted(), std::string("Refused an admitted text: ") +
                                 row.text + " " + scan.reason.toStdString());
    require(int(scan.references.size()) == row.references,
            std::string("Wrong reference count: ") + row.text);
  }
  const ExpressionScan cased = scanExpression("PEG1.Rot(f - 1)");
  require(cased.references.size() == 1 &&
              cased.references[0].nativeToken() == "peg1" &&
              cased.references[0].channel == "rotation" &&
              cased.references[0].frameArgument &&
              cased.references[0].position == 0 &&
              cased.references[0].length == 4,
          "A reference was read wrongly");
  require(scanExpression("cycle(4) + cycle(2)").cycleDivisors ==
              std::vector<double>{4, 2},
          "cycle() divisors were not recorded");
  require(scanExpression("f").usesFrame && !scanExpression("2").usesFrame,
          "Frame use was not recorded");
  // A drawing number depends on where the sheet puts the drawing.
  const ExpressionScan cell = scanExpression("col2.cell");
  require(
      cell.usesFrame && cell.references.size() == 1 &&
          cell.references[0].object == ExpressionReference::Object::Column &&
          cell.references[0].index == 1 &&
          cell.references[0].channel == "cell" &&
          !cell.references[0].readsStageCurve(),
      "A drawing number was read wrongly");
  // The reference is the object token "fx.Glow01" (the word, the dot and the
  // id: 9 bytes at 4); the frame argument reads f, so the text uses the frame.
  // The native pattern's first keyword is the lowercase fx, so FX is no
  // reference (a row of scanRefusesWithReasons).
  const ExpressionScan fx = scanExpression("1 + fx.Glow01.Color.r(f - 1)");
  require(fx.admitted() && fx.references.size() == 1,
          "An effect reference was not read as one reference");
  const ExpressionReference& glow = fx.references[0];
  require(glow.object == ExpressionReference::Object::Fx &&
              glow.fxId == "Glow01" && glow.parameter == "Color" &&
              glow.leaf == "r" && glow.frameArgument &&
              glow.channel == "fx_parameter" &&
              glow.nativeToken() == "fx.Glow01" && !glow.readsStageCurve(),
          "An effect reference was read wrongly");
  require(glow.position == 4 && glow.length == 9,
          "An effect reference names the wrong text span");
  require(fx.usesFrame,
          "The frame argument of an effect reference was not "
          "counted as reading the frame");
  require(!scanExpression("1 + fx.Glow01.Color.r").usesFrame,
          "An effect reference without f read the frame");
}

void scanRefusesWithReasons() {
  struct Row {
    std::string text;
    const char* code;
    const char* reason;
  };
  const std::vector<Row> rows{
      {"", "resource_limit", "text_size"},
      {std::string(4097, '1'), "resource_limit", "text_size"},
      {"1\t+ 1", "invalid_params", "character"},
      {"1 2", "parse_error", "trailing_tokens"},
      {"1)", "parse_error", "trailing_tokens"},
      {"1 +", "parse_error", "incomplete"},
      {"SIN(1)", "parse_error", "unknown_identifier"},
      {"sin(1, 2)", "parse_error", "argument_count"},
      {"peg1", "parse_error", "incomplete_reference"},
      {"peg1.bogus", "parse_error", "unknown_channel"},
      {"peg1.x", "unsupported_reference", "preference_dependent_unit"},
      {"peg1.NS", "unsupported_reference", "preference_dependent_unit"},
      {"peg1.zdepth", "unsupported_reference", "no_worker_measure"},
      {"cam1.focus", "unsupported_reference", "outside_profile"},
      {"col1.volume", "unsupported_reference", "outside_profile"},
      {"col1.CELL", "parse_error", "unknown_channel"},
      {"col1.cel", "parse_error", "unknown_channel"},
      {"peg1.cell", "parse_error", "unknown_channel"},
      {"col123456.rot", "unsupported_reference", "index_out_of_range"},
      {"FX.a.b", "parse_error", "unknown_identifier"},
      {"fx", "parse_error", "syntax"},
      {"fx.a", "parse_error", "syntax"},
      {"fx.a.", "parse_error", "incomplete_reference"},
      {"fx.a.b.c.d", "parse_error", "trailing_tokens"},
      {"vertex(1, \"a\").ang", "parse_error", "string_literal"},
      {"vertex(1, 2).ang", "unsupported_reference", "plastic_vertex"},
      {"seexpr1:1", "unsupported_reference", "seexpr"},
      {"random", "invalid_params", "function_not_admitted"},
      {"rnd_ps(1, 2)", "invalid_params", "function_not_admitted"},
      {"cycle(f)", "invalid_params", "cycle_period"},
      {"cycle(0)", "invalid_params", "cycle_period"},
      {"cycle(1.5)", "invalid_params", "cycle_period"},
      {"pulse(5, 0)", "invalid_params", "pulse_length"},
      {"pulse(f; 5, f)", "invalid_params", "pulse_length"},
      {"1e400", "invalid_params", "non_finite"},
      {".", "invalid_params", "non_finite"},
      {std::string(25, '(') + "1" + std::string(25, ')'), "resource_limit",
       "nesting"},
      {std::string(24, '(') + "1" + std::string(24, ')'), "", ""}};
  for (const Row& row : rows) {
    const ExpressionScan scan = scanExpression(row.text);
    require(scan.code == row.code && scan.reason == row.reason,
            "Text '" + row.text.substr(0, 40) + "' gave " +
                scan.code.toStdString() + "/" + scan.reason.toStdString());
  }
  std::string many;
  for (int i = 0; i < 33; ++i) many += i ? "+peg1.rot" : "peg1.rot";
  require(scanExpression(many).reason == "references",
          "33 references were admitted");
  std::string tokens = "1";
  for (int i = 0; i < 520; ++i) tokens += "+1";
  require(scanExpression(tokens).reason == "tokens",
          "More than 1024 tokens were admitted");
}

// ---- agreement with the native tokenizer and parser (P-12, P-21) -----------

struct Sheet final {
  std::unique_ptr<ToonzScene> scene = std::make_unique<ToonzScene>();
  TXsheet* xsh                      = scene->getXsheet();
  Sheet() {
    for (const TStageObjectId& id :
         {TStageObjectId::PegbarId(0), TStageObjectId::PegbarId(1),
          TStageObjectId::ColumnId(0), TStageObjectId::ColumnId(1),
          TStageObjectId::CameraId(0), TStageObjectId::TableId})
      xsh->getStageObject(id);
  }
  const TSyntax::Grammar* grammar() const {
    return xsh->getStageObject(TStageObjectId::PegbarId(0))
        ->getParam(TStageObject::T_Angle)
        ->getGrammar();
  }
};

// A deterministic generator of texts over the admitted grammar.
class Corpus final {
public:
  explicit Corpus(unsigned seed) : m_state(seed) {}

  std::string expression(int depth) {
    if (depth <= 0) return atom();
    switch (next(7)) {
    case 0:
      return expression(depth - 1) + " " + pick(Operators) + " " +
             expression(depth - 1);
    case 1:
      return "(" + expression(depth - 1) + ")";
    case 2:
      return pick(Unary) + expression(depth - 1);
    case 3:
      return expression(depth - 1) + " ? " + expression(depth - 1) + " : " +
             expression(depth - 1);
    case 4:
      return call(depth);
    default:
      return atom();
    }
  }

  unsigned next(unsigned bound) {
    m_state = m_state * 1103515245u + 12345u;
    return (m_state >> 16) % bound;
  }

  template <std::size_t N>
  std::string pick(const char* const (&items)[N]) {
    return items[next(N)];
  }

private:
  unsigned m_state;
  static constexpr const char* Operators[] = {
      "+",  "-",  "*",  "/",  "^",  "%",  ">",   "<",
      ">=", "<=", "==", "!=", "&&", "||", "and", "or"};
  static constexpr const char* Unary[] = {"-", "!", "not "};
  static constexpr const char* Atoms[] = {"1",
                                          "2.5",
                                          ".5",
                                          "1e3",
                                          "3.",
                                          "f",
                                          "frame",
                                          "r",
                                          "rframe",
                                          "t",
                                          "pi",
                                          "peg1.rot",
                                          "PEG2.Angle",
                                          "col1.sc",
                                          "Col2.scalex",
                                          "table.ang",
                                          "tab.sy",
                                          "cam1.sx",
                                          "pegbar1.pos",
                                          "peg1.rot(f-1)",
                                          "col2.hscale(frame + 2)"};

  std::string atom() { return pick(Atoms); }

  std::string call(int depth) {
    const std::string a = expression(depth - 1);
    const std::string b = expression(depth - 2);
    switch (next(8)) {
    case 0:
      return "sin(" + a + ")";
    case 1:
      return "max(" + a + ", " + b + ")";
    case 2:
      return "clamp(" + a + ", " + b + ", 3)";
    case 3:
      return "pulse(" + a + "; " + b + ", 4)";
    case 4:
      return "wave(" + a + ")";
    case 5:
      return "saw(" + a + "; 6, " + b + ")";
    case 6:
      return "cycle(" + std::to_string(1 + next(4)) + ")";
    default:
      return "atan2(" + a + ", " + b + ")";
    }
  }
};

void tokensAgree(const std::string& text) {
  TSyntax::Tokenizer native(text);
  const std::vector<ExpressionToken> ours = tokenizeExpression(text);
  require(int(ours.size()) == native.getTokenCount(),
          "Token counts differ for " + text);
  for (int index = 0; index + 1 < native.getTokenCount(); ++index)
    require(native.getToken(index).getText() == ours[index].text &&
                native.getToken(index).getPos() == ours[index].position,
            "Token " + std::to_string(index) + " differs for " + text);
}

void nativeAccepts(const Sheet& sheet, const std::string& text,
                   const ExpressionScan& scan) {
  TSyntax::Parser checker(sheet.grammar());
  std::vector<TSyntax::SyntaxToken> tokens;
  require(checker.checkSyntax(tokens, text) == TSyntax::Parser::Correct,
          "The native checkSyntax refused an admitted text: " + text);
  TExpression expression;
  expression.setGrammar(sheet.grammar());
  expression.setText(text);
  require(expression.isValid(),
          "The native parser refused an admitted text: " + text);
  QSet<int> columns;
  QSet<TDoubleParam*> params;
  referenceParams(expression, columns, params);
  QSet<TDoubleParam*> ours;
  for (const ExpressionReference& reference : scan.references) {
    TStageObjectId id = TStageObjectId::TableId;
    if (reference.object == ExpressionReference::Object::Column)
      id = TStageObjectId::ColumnId(reference.index);
    if (reference.object == ExpressionReference::Object::Pegbar)
      id = TStageObjectId::PegbarId(reference.index);
    if (reference.object == ExpressionReference::Object::Camera)
      id = TStageObjectId::CameraId(reference.index);
    const QString name            = reference.channel;
    TStageObject::Channel channel = name == "rotation"  ? TStageObject::T_Angle
                                    : name == "scale"   ? TStageObject::T_Scale
                                    : name == "scale_x" ? TStageObject::T_ScaleX
                                    : name == "scale_y" ? TStageObject::T_ScaleY
                                                        : TStageObject::T_Path;
    ours.insert(sheet.xsh->getStageObject(id)->getParam(channel));
  }
  require(ours == params,
          "The native parser found other references than the scan: " + text);
}

// P-12: every generated text the scan admits is Correct for the native
// checkSyntax, parses, and names the curves the scan names; the two
// tokenizers agree token for token on every text, admitted or not.
void scanAgreesWithTheNativeParser() {
  const Sheet sheet;
  Corpus corpus(20261120);
  int admitted = 0, mutated = 0, mutatedAdmitted = 0;
  static const char* const Noise[] = {")",    "(", ",",   ";",      "1", "?",
                                      ":",    "+", "fx",  "random", "x", ".",
                                      "col1", "$", "sin", "peg1.x"};
  for (int index = 0; index < 4000; ++index) {
    const std::string text = corpus.expression(1 + int(corpus.next(5)));
    tokensAgree(text);
    const ExpressionScan scan = scanExpression(text);
    if (scan.admitted()) {
      ++admitted;
      nativeAccepts(sheet, text, scan);
    }
    std::string noisy = text;
    noisy.insert(corpus.next(unsigned(noisy.size() + 1)),
                 std::string(" ") + corpus.pick(Noise) + " ");
    tokensAgree(noisy);
    ++mutated;
    const ExpressionScan noisyScan = scanExpression(noisy);
    if (!noisyScan.admitted()) continue;
    ++mutatedAdmitted;
    nativeAccepts(sheet, noisy, noisyScan);
  }
  require(admitted > 2000, "The generated corpus admitted too few texts");
  std::cerr << "automation-worker: expression corpus: " << admitted
            << " of 4000 generated texts admitted, " << mutatedAdmitted
            << " of " << mutated << " mutated texts admitted; all agree\n";
}

// P-21: constructs the scan refuses by name: trailing tokens, which the
// native parser now refuses as well (W6E-3), and a zero pulse length, which it
// accepts. An effect reference is read by its shape only: the sheet's checker
// refuses one that names no effect or no curve (W6E-4), as graphAdmitsCell
// AndFxReferences checks.
void scanRefusesWhatTheNativeParserMishandles() {
  const Sheet sheet;
  const char* const texts[] = {"1 2",           "1)",           "(1))",
                               "sin(1) cos(2)", "peg1.rot 3",   "pulse(f;5,0)",
                               "pulse(5,0)",    "bump(f; 2, 0)"};
  for (const char* text : texts) {
    require(!scanExpression(text).admitted(),
            std::string("The scan admitted ") + text);
    TSyntax::Parser checker(sheet.grammar());
    std::vector<TSyntax::SyntaxToken> tokens;
    const auto status = checker.checkSyntax(tokens, text);
    require(status != TSyntax::Parser::Incomplete,
            std::string("The native checker no longer accepts ") + text);
  }
}

// ---- key records ----------------------------------------------------------

QJsonObject expressionRecord(int frame, const QString& text,
                             const QString& unit = "degree") {
  return {{"frame", frame},
          {"interpolation", "expression"},
          {"expression", QJsonObject{{"text", text}, {"unit", unit}}}};
}

QJsonObject linearRecord(int frame, double value) {
  return {{"frame", frame}, {"value", value}, {"interpolation", "linear"}};
}

ExpressionKeys rotationKeys() {
  return {true, expressionUnits(TStageObject::T_Angle)};
}

void keyRecordsKeepTheirShape() {
  TDoubleParamP curve(new TDoubleParam());
  const auto refused = [&](const QJsonObject& record, const QString& code,
                           const QString& field) {
    const Error error = caught([&]() {
      prepareAnimationKeyEdit(*curve, {record, linearRecord(10, 0)},
                              CyclePolicy::Refuse, rotationKeys());
    });
    require(error.code == code && error.details.value("field") == field,
            "Record refused as " + error.code.toStdString() + "/" +
                error.details.value("field").toString().toStdString());
  };
  QJsonObject linear = linearRecord(0, 1);
  linear.insert("outgoing", QJsonObject{{"frames", 2}});
  refused(linear, "invalid_params", "outgoing");
  QJsonObject speed      = linearRecord(0, 1);
  speed["interpolation"] = "speed_in_out";
  speed.insert("outgoing", QJsonObject{{"frames", 2}});
  refused(speed, "invalid_params", "outgoing");
  refused({{"frame", 0}, {"interpolation", "linear"}}, "invalid_params",
          "value");
  QJsonObject valued = expressionRecord(0, "1");
  valued.insert("value", 3);
  refused(valued, "invalid_params", "value");
  refused({{"frame", 0},
           {"interpolation", "expression"},
           {"expression", QJsonObject{{"text", "1"}}}},
          "invalid_params", "expression.unit");
  refused(expressionRecord(0, "1", "mm"), "invalid_unit", "expression.unit");
  const Error target = caught([&]() {
    prepareAnimationKeyEdit(*curve,
                            {expressionRecord(0, "1"), linearRecord(10, 0)});
  });
  require(target.code == "unsupported_interpolation" &&
              target.details.value("reason") == "expression_target",
          "An expression key was admitted where expressions are not");
}

void keyRecordsWriteAndReport() {
  const TSyntax::Grammar grammar;
  TDoubleParamP curve(new TDoubleParam());
  curve->setGrammar(&grammar);
  curve->setMeasureName("angle");
  const AnimationKeyEdit edit = prepareAnimationKeyEdit(
      *curve, {expressionRecord(0, "f * 2"), linearRecord(10, 0)},
      CyclePolicy::Refuse, rotationKeys());
  applyAnimationKeyEdit(*curve, edit);
  const QJsonArray keys   = inspectAnimationKeys(*curve, rotationKeys());
  const QJsonObject first = keys[0].toObject();
  require(first.value("interpolation") == "expression" &&
              !first.contains("value") &&
              first["expression"]["text"] == "f * 2" &&
              first["expression"]["unit"] == "degree",
          "The expression key was not reported as written");
  // f is the native 1-based frame: frame 4 evaluates f = 5.
  require(curve->getValue(4) == 10, "The written expression did not evaluate");
  require(!prepareAnimationKeyEdit(*curve, {expressionRecord(0, "f * 2")},
                                   CyclePolicy::Refuse, rotationKeys())
               .changed,
          "An identical expression key was not a no-op");
  require(prepareAnimationKeyEdit(*curve, {expressionRecord(0, "f * 3")},
                                  CyclePolicy::Refuse, rotationKeys())
              .changed,
          "A changed expression text was taken for a no-op");
  require(!animationUnsupportedReason(*curve).isEmpty(),
          "A tool that takes no expressions admitted the curve");
  const QJsonObject hidden = inspectAnimationKeys(*curve)[0].toObject();
  require(hidden.value("interpolation") == "unsupported" &&
              !hidden.contains("expression"),
          "A curve that takes no expressions reported an expression text");
  // A similar-shape key replaced in place takes its new text (the native
  // setKeyframe(key) re-parses only expression keys).
  const auto similar = [](const QString& text) {
    return QJsonObject{{"frame", 0},
                       {"value", 0},
                       {"interpolation", "similar_shape"},
                       {"expression", QJsonObject{{"text", text}}},
                       {"offset_frames", 0}};
  };
  TDoubleParamP shaped(new TDoubleParam());
  shaped->setGrammar(&grammar);
  applyAnimationKeyEdit(
      *shaped,
      prepareAnimationKeyEdit(*shaped, {similar("f"), linearRecord(10, 10)},
                              CyclePolicy::Refuse, rotationKeys()));
  const double before = shaped->getValue(5);
  applyAnimationKeyEdit(
      *shaped, prepareAnimationKeyEdit(*shaped, {similar("f * f")},
                                       CyclePolicy::Refuse, rotationKeys()));
  require(shaped->getKeyframe(0).m_expressionText == "f * f" &&
              shaped->getValue(5) != before,
          "A replaced similar-shape key kept evaluating its old text");
}

// ---- graph and admission --------------------------------------------------

TDoubleKeyframe nativeExpression(double frame, const std::string& text) {
  TDoubleKeyframe key(frame, 0);
  key.m_type           = TDoubleKeyframe::Expression;
  key.m_expressionText = text;
  key.m_unitName       = "\xc2\xb0";
  key.m_isKeyframe     = true;
  return key;
}

void drive(TStageObject* object, const std::string& text) {
  TDoubleParam* curve = object->getParam(TStageObject::T_Angle);
  curve->clearKeyframes();
  curve->setKeyframe(nativeExpression(0, text));
  TDoubleKeyframe end(10, 0);
  end.m_type       = TDoubleKeyframe::Linear;
  end.m_isKeyframe = true;
  curve->setKeyframe(end);
}

TStageObject* peg(Document& document, int index) {
  return document.scene->getXsheet()->getStageObject(
      TStageObjectId::PegbarId(index));
}

void graphRefusesCyclesDepthAndCost() {
  Document document(std::make_unique<ToonzScene>());
  for (int index = 0; index < 12; ++index) peg(document, index);
  drive(peg(document, 0), "peg2.rot + 1");
  drive(peg(document, 1), "peg3.rot + 1");
  TDoubleParamP back(
      new TDoubleParam(*peg(document, 2)->getParam(TStageObject::T_Angle)));
  back->clearKeyframes();
  back->setKeyframe(nativeExpression(0, "peg1.rot"));
  TDoubleKeyframe end(10, 0);
  end.m_type       = TDoubleKeyframe::Linear;
  end.m_isKeyframe = true;
  back->setKeyframe(end);
  const Error cycle = caught([&]() {
    requireExpressionWrite(document, peg(document, 2), TStageObject::T_Angle,
                           *back);
  });
  require(cycle.code == "cycle" &&
              cycle.details.value("path").toArray().size() == 4,
          "A three-curve cycle was not refused with its path");
  // The cycle as loaded: refused at reopen without any evaluation.
  drive(peg(document, 2), "peg1.rot");
  const Error reopened =
      caught([&]() { validateAutomationScene(*document.scene); });
  require(reopened.code == "invalid_package" &&
              reopened.details.value("cause") == "cycle",
          "Reopen admitted a reference cycle");
  for (int index = 0; index < 11; ++index)
    drive(peg(document, index), "peg" + std::to_string(index + 2) + ".rot + 1");
  drive(peg(document, 11), "1");
  const Error deep =
      caught([&]() { validateAutomationExpressions(*document.scene); });
  require(deep.details.value("cause") == "resource_limit" &&
              deep.details.value("reason") == "depth",
          "A chain deeper than 8 was admitted");
}

Error refusedWrite(Document& document, TStageObject* object, int channel,
                   const TDoubleParam& curve) {
  return caught(
      [&]() { requireExpressionWrite(document, object, channel, curve); });
}

// SA-7 (W8): a drawing number reads a column that exists, an effect reference
// names an effect and a curve the sheet's own checker resolves, and a
// similar-shape key may call cycle() on a length once it records its unit.
void graphAdmitsCellAndFxReferences() {
  Document document(std::make_unique<ToonzScene>());
  TXsheet& sheet = *document.scene->getXsheet();
  insertAutomationColumn(sheet, 0, "C0");
  // A save drops the empty columns after the last used one, and the scene
  // check refuses an expression that names one: the column the drawing
  // numbers read holds a cell.
  TXshLevel* sub = document.scene->createNewLevel(CHILD_XSHLEVEL, L"Sub");
  sheet.setCell(0, 0, TXshCell(sub, TFrameId(1)));
  TStageObject* follower = peg(document, 0);
  TDoubleParam* rotation = follower->getParam(TStageObject::T_Angle);
  const auto admitted    = [&](const std::string& text) {
    drive(follower, text);
    require(!caught_or_null([&]() {
      requireExpressionWrite(document, follower, TStageObject::T_Angle,
                             *rotation);
    }),
            "A text was refused: " + text);
  };
  admitted("col1.cell + 1");
  admitted("col1.cell(f - 1) * 2");
  validateAutomationExpressions(*document.scene);
  drive(follower, "col9.cell");
  const Error missingColumn =
      refusedWrite(document, follower, TStageObject::T_Angle, *rotation);
  require(missingColumn.code == "unsupported_reference" &&
              missingColumn.details.value("reason") == "missing_object",
          "A drawing number of a missing column was admitted");

  TFxP blur = TFx::create("STD_blurFx");
  require(blur.getPointer() != nullptr, "The blur effect is not registered");
  sheet.getFxDag()->assignUniqueId(blur.getPointer());
  sheet.getFxDag()->getInternalFxs()->addFx(blur.getPointer());
  // A parameter is found by its translated name, which a test does not load;
  // a label names it as it names plugin parameters.
  blur->getParams()->getParamVar("value")->getParam()->setUILabel("value");
  const std::string id = QString::fromStdWString(blur->getFxId()).toStdString();
  admitted("fx." + id + ".value * 2 + fx." + id + ".value(f - 1)");
  validateAutomationExpressions(*document.scene);
  drive(follower, "fx.nosuchfx01.value");
  const Error missingFx =
      refusedWrite(document, follower, TStageObject::T_Angle, *rotation);
  drive(follower, "fx." + id + ".nosuchparameter");
  const Error missingParameter =
      refusedWrite(document, follower, TStageObject::T_Angle, *rotation);
  require(missingFx.code == "unsupported_reference" &&
              missingFx.details.value("reason") == "fx_reference" &&
              missingParameter.code == "unsupported_reference" &&
              missingParameter.details.value("reason") == "fx_reference",
          "An effect reference that names no curve was admitted");
  drive(follower, "fx." + id + ".value + 1");
  const Error dependents = caught(
      [&]() { requireNoExpressionFxReferences(document, blur.getPointer()); });
  require(dependents.code == "has_dependents" &&
              dependents.details.value("dependents").toArray().size() == 1,
          "An effect an expression names was not a dependency");
  drive(follower, "1");
  requireNoExpressionFxReferences(document, blur.getPointer());
}

// A similar-shape key converts cycle() with the unit it records. The native
// setKeyframe records the channel's current unit on every key of a curve that
// has a measure, so a key made through a curve of the peg always has one; a
// key records none only when it comes from a scene saved before units were
// saved, which a curve without a measure stands for here.
void similarShapeCycleNeedsARecordedUnit() {
  Document document(std::make_unique<ToonzScene>());
  TStageObject* follower = peg(document, 0);
  const auto write = [&](const TDoubleParamP& curve, const std::string& unit) {
    curve->clearKeyframes();
    TDoubleKeyframe similar(0, 0);
    similar.m_type           = TDoubleKeyframe::SimilarShape;
    similar.m_expressionText = "cycle(2) + f";
    similar.m_unitName       = unit;
    similar.m_isKeyframe     = true;
    curve->setKeyframe(similar);
    TDoubleKeyframe end(10, 1);
    end.m_type       = TDoubleKeyframe::Linear;
    end.m_isKeyframe = true;
    curve->setKeyframe(end);
    return caught_or_null([&]() {
      requireExpressionWrite(document, follower, TStageObject::T_X, *curve);
    });
  };
  const auto described = [](const std::unique_ptr<Error>& error) {
    return error ? error->code.toStdString() + " " +
                       QJsonDocument(error->details)
                           .toJson(QJsonDocument::Compact)
                           .toStdString()
                 : std::string("admitted");
  };
  const auto measured = [&] {
    return TDoubleParamP(
        new TDoubleParam(*follower->getParam(TStageObject::T_X)));
  };
  for (const std::string unit : {"", "inch", "mm"}) {
    const TDoubleParamP curve             = measured();
    const std::unique_ptr<Error> rejected = write(curve, unit);
    require(!rejected && !curve->getKeyframe(0).m_unitName.empty(),
            "cycle() in a similar-shape key on a measured curve was refused "
            "or recorded no unit: " +
                described(rejected));
  }
  const TDoubleParamP unmeasured(new TDoubleParam());
  const std::unique_ptr<Error> bare = write(unmeasured, "inch");
  require(bare && bare->code == "invalid_params" &&
              bare->details.value("reason") == "unit_not_recorded",
          "cycle() in a similar-shape key that records no unit was not "
          "refused as unit_not_recorded: " +
              described(bare));
}

void writesRefuseNonFiniteValues() {
  Document document(std::make_unique<ToonzScene>());
  TStageObject* object = peg(document, 0);
  TDoubleParamP curve(
      new TDoubleParam(*object->getParam(TStageObject::T_Angle)));
  curve->setKeyframe(nativeExpression(0, "1 / (f - 4)"));
  TDoubleKeyframe end(10, 0);
  end.m_type       = TDoubleKeyframe::Linear;
  end.m_isKeyframe = true;
  curve->setKeyframe(end);
  const Error error = caught([&]() {
    requireExpressionWrite(document, object, TStageObject::T_Angle, *curve);
  });
  require(error.code == "invalid_params" &&
              error.details.value("reason") == "non_finite" &&
              error.details.value("frame").toInt() == 3,
          "A non-finite expression value was not refused at its frame");
}

// ---- writes (E2) ----------------------------------------------------------

QJsonObject call(Dispatcher& dispatcher, Document* document,
                 const QString& method, QJsonObject params) {
  static int sequence = 0;
  if (document) {
    params.insert("document_id", document->id);
    params.insert("expected_revision", document->revisionText());
  }
  params.insert("operation_id",
                "expression-test-" + QString::number(++sequence));
  return dispatcher.dispatch(
      {{"id", "expression"}, {"method", method}, {"params", params}});
}

QJsonObject succeeded(const QJsonObject& response) {
  if (!response.contains("result"))
    throw std::runtime_error("An expression write failed: " +
                             QJsonDocument(response).toJson().toStdString());
  return response.value("result").toObject();
}

QString writePeg(Dispatcher& dispatcher, Document& document,
                 const QString& name) {
  return succeeded(call(dispatcher, &document, "object.create",
                        {{"name", name}, {"kind", "pegbar"}}))
      .value("object_id")
      .toString();
}

void setRotation(Dispatcher& dispatcher, Document& document,
                 const QString& object, const QJsonArray& keys,
                 const QJsonArray& bindings = {}) {
  QJsonObject params{{"object_id", object},
                     {"channel", "rotation"},
                     {"unit", "degree"},
                     {"keys", keys}};
  if (!bindings.isEmpty()) params.insert("bindings", bindings);
  succeeded(call(dispatcher, &document, "animation.set_keys", params));
}

TDoubleParam* rotationOf(Document& document, const QString& object) {
  return document.object(object)->getParam(TStageObject::T_Angle);
}

// expression.rebind rewrites only the object token; expression.bake samples
// the segment at every step and leaves keyframe-only curves alone.
void rebindAndBake(Context& context) {
  Dispatcher dispatcher(context);
  const QJsonObject created =
      succeeded(call(dispatcher, nullptr, "scene.create",
                     {{"name", "Expression writes"},
                      {"width_px", 32},
                      {"height_px", 32},
                      {"frame_rate", 24}}));
  Document& document =
      context.document(created.value("document_id").toString());
  const QString first    = writePeg(dispatcher, document, "First");
  const QString second   = writePeg(dispatcher, document, "Second");
  const QString follower = writePeg(dispatcher, document, "Follower");
  setRotation(
      dispatcher, document, second,
      {QJsonObject{{"frame", 0}, {"value", 7}, {"interpolation", "constant"}}});
  setRotation(
      dispatcher, document, follower,
      {expressionRecord(0, "($a.ROT + 1) * cos(0)"), linearRecord(10, 0)},
      {QJsonObject{{"name", "a"}, {"object_id", first}}});
  const std::string before =
      rotationOf(document, follower)->getKeyframe(0).m_expressionText;
  const QJsonObject rebound =
      succeeded(call(dispatcher, &document, "expression.rebind",
                     {{"from", QJsonObject{{"object_id", first}}},
                      {"to", QJsonObject{{"object_id", second}}},
                      {"scope", QJsonObject{{"kind", "sheet"}}}}));
  const std::string after =
      rotationOf(document, follower)->getKeyframe(0).m_expressionText;
  require(rebound.value("rewritten").toArray().size() == 1 &&
              after.find(".ROT + 1) * cos(0)") != std::string::npos &&
              after != before &&
              rotationOf(document, follower)->getValue(3) == 8,
          "A rebind changed more than the object token: " + after);
  const QJsonObject baked = succeeded(
      call(dispatcher, &document, "expression.bake",
           {{"targets", QJsonArray{QJsonObject{{"object_id", follower},
                                               {"channel", "rotation"}}}},
            {"range", QJsonObject{{"start_frame", 0}, {"end_frame", 10}}},
            {"step", 2},
            {"new_key_interpolation", "constant"}}));
  const TDoubleParam* curve = rotationOf(document, follower);
  require(curve->getKeyframeCount() == 6 &&
              curve->getKeyframe(0).m_type == TDoubleKeyframe::Constant &&
              curve->getKeyframe(0).m_expressionText.empty() &&
              curve->getValue(3) == 8,
          "The bake did not leave constant keys every 2 frames");
  const QJsonObject row = baked["baked"][0].toObject();
  require(row["sampled_frames"].toInt() == 5 &&
              row["bake_report"]["live_link_lost"].toBool(),
          "The bake row miscounted or kept the live link");
}

// ---- structural column writes (E1b, P-18)
// ------------------------------------

std::string angleText(TStageObject* object) {
  return object->getParam(TStageObject::T_Angle)
      ->getKeyframe(0)
      .m_expressionText;
}

// The editor's rewrite (expressionreferencemanager.cpp onChange and
// replaceExpressionTexts): an id table from the column change, applied as a
// replacement of the phrase "col<n>." in one pass.
std::string editorRewrite(const std::string& text,
                          const std::map<int, int>& ids) {
  std::map<std::string, std::string> phrases;
  for (const auto& entry : ids)
    phrases["col" + std::to_string(entry.first + 1) + "."] =
        "col" + std::to_string(entry.second + 1) + ".";
  std::string result;
  const std::regex phrase("col[0-9]+\\.");
  auto last = text.cbegin();
  for (std::sregex_iterator it(text.begin(), text.end(), phrase), end;
       it != end; ++it) {
    const auto found = phrases.find(it->str());
    result.append(last, text.cbegin() + it->position());
    result += found == phrases.end() ? it->str() : found->second;
    last = text.cbegin() + it->position() + it->length();
  }
  result.append(last, text.cend());
  return result;
}

std::map<int, int> editorIds(const ColumnRenumbering& renumber, int count) {
  std::map<int, int> ids;
  for (int column = 0; column < count; ++column)
    if (renumber(column) >= 0 && renumber(column) != column)
      ids[column] = renumber(column);
  return ids;
}

int renumbered(TXsheet& sheet, const ColumnRenumbering& renumber,
               const std::function<void()>& native, TStageObject* removed) {
  const auto rewrites =
      planColumnRenumbering(nullptr, sheet, renumber, removed);
  native();
  return applyExpressionTextRewrites(rewrites);
}

void columnWritesRenumberReferences() {
  Document document(std::make_unique<ToonzScene>());
  TXsheet& sheet = *document.scene->getXsheet();
  for (int index = 0; index < 4; ++index)
    insertAutomationColumn(sheet, index, "C" + std::to_string(index));
  TStageObject* second    = sheet.getStageObject(TStageObjectId::ColumnId(1));
  TStageObject* third     = sheet.getStageObject(TStageObjectId::ColumnId(2));
  TStageObject* follower  = peg(document, 0);
  TStageObject* canonical = peg(document, 1);
  drive(follower, "col2.rot + Col3.ROT(f-1) * 2 + peg1.sx*0");
  drive(canonical, "col2.rot + col3.rot * 2");
  int count       = 0;
  const auto step = [&](const ColumnRenumbering& renumber,
                        const std::function<void()>& native,
                        const std::string& expected) {
    const std::string editor = editorRewrite(
        angleText(canonical), editorIds(renumber, sheet.getColumnCount()));
    count += renumbered(sheet, renumber, native, nullptr);
    require(angleText(follower) == expected,
            "Renumbered text " + angleText(follower) + ", wanted " + expected);
    // P-18: on lowercase "col<n>." phrases, the only ones the editor
    // rewrites, the worker's text equals the editor's.
    require(
        angleText(canonical) == editor,
        "The worker wrote " + angleText(canonical) + ", the editor " + editor);
    const ExpressionScan scan = scanExpression(angleText(follower));
    require(resolveReference(sheet, scan.references[0]) == second &&
                resolveReference(sheet, scan.references[1]) == third,
            "A renumbered reference names another column");
  };
  step(
      columnInsertRenumbering(0),
      [&]() { insertAutomationColumn(sheet, 0, "New"); },
      "col3.rot + col4.ROT(f-1) * 2 + peg1.sx*0");
  step(
      columnOrderRenumbering({{2, 3}, {3, 2}}),
      [&]() { sheet.moveColumn(2, 3); },
      "col4.rot + col3.ROT(f-1) * 2 + peg1.sx*0");
  step(
      columnRemovalRenumbering(0), [&]() { sheet.removeColumn(0); },
      "col3.rot + col2.ROT(f-1) * 2 + peg1.sx*0");
  require(count == 6, "A structural write miscounted its rewrites");
  const Error refused = caught([&]() {
    planColumnRenumbering(nullptr, sheet, columnRemovalRenumbering(2), second);
  });
  require(refused.code == "has_dependents" &&
              refused.details.value("reason") == "expression_references" &&
              refused.details.value("dependents").toArray().size() == 2,
          "Removing a referenced column was not refused with its dependents");
  // A removed column's own curves go with it and never block its removal.
  TStageObject* last = sheet.getStageObject(TStageObjectId::ColumnId(3));
  drive(last, "col4.sx");
  planColumnRenumbering(nullptr, sheet, columnRemovalRenumbering(3), last);
  const auto dependents = expressionDependents(sheet, third);
  require(dependents.size() == 2 && (dependents[0].object == follower ||
                                     dependents[1].object == follower),
          "The dependents of a column miss its expression consumer");
}

// ---- file curves: canonical copy read back by the native reader (P-13) ----

std::string randomDecimal(std::mt19937& random) {
  static const char* edges[] = {"1000000",
                                "-1000000",
                                "0.000000000001",
                                "-0.000000000001",
                                "999999.999999999999",
                                "-999999.999999999999",
                                "-0",
                                "007.50",
                                "0.1",
                                "0.3",
                                "123456.789012345678"};
  const int pick             = int(random() % 64);
  if (pick < 10) return edges[pick];
  std::string text = random() % 2 ? "-" : "";
  text += std::to_string(random() % 1000000);
  const int fraction = int(random() % 13);
  if (fraction > 0) {
    text += '.';
    for (int digit = 0; digit < fraction; ++digit)
      text += char('0' + random() % 10);
  }
  return text;
}

double nativeFileValue(const QString& path, int field, int rows, int frame) {
  TDoubleParam curve;
  TDoubleKeyframe first(0, 0);
  first.m_type                    = TDoubleKeyframe::File;
  first.m_fileParams.m_path       = TFilePath(path.toStdWString());
  first.m_fileParams.m_fieldIndex = field;
  first.m_isKeyframe              = true;
  TDoubleKeyframe last(rows, 0);
  last.m_type       = TDoubleKeyframe::Linear;
  last.m_isKeyframe = true;
  curve.setKeyframe(first);
  curve.setKeyframe(last);
  return curve.getValue(frame);
}

void curveDataRoundTripsThroughTheNativeReader() {
  std::mt19937 random(13);
  const int fields = 64, rows = 400;
  QByteArray source = "time;value\r\n# a comment: caf\xc3\xa9\r\n";
  std::vector<std::vector<std::string>> texts(rows);
  for (int row = 0; row < rows; ++row) {
    for (int field = 0; field < fields; ++field) {
      texts[row].push_back(row == 7 ? "-999999.999999999999"
                                    : randomDecimal(random));
      if (field > 0) source += ';';
      source += texts[row].back().c_str();
    }
    source += row % 3 ? "\r\n" : "\n";
  }
  const CurveTable table = parseCurveData(source, ';', 1);
  require(table.rows == rows && table.fields == fields,
          "The parsed table has the wrong shape");
  QTemporaryDir directory;
  const QString path = directory.filePath("curve.csv");
  QFile file(path);
  const QByteArray canonical = canonicalCurveData(table);
  require(file.open(QIODevice::WriteOnly) &&
              file.write(canonical) == canonical.size(),
          "Cannot write the canonical copy");
  file.close();
  int longest = 0;
  for (const QByteArray& line : canonical.split('\n'))
    longest = std::max(longest, int(line.size()));
  require(longest == 64 * 20 + 63, "The longest canonical line is not 1,343");
  for (int field = 0; field < fields; field += 9)
    for (int row = 0; row < rows; ++row) {
      const double expected = QByteArray(texts[row][field].c_str()).toDouble();
      require(table.value(row, field) == expected,
              "The worker parsed " + texts[row][field] + " differently");
      require(nativeFileValue(path, field, rows, row) == expected,
              "The native reader read " + texts[row][field] + " differently");
    }
  const auto reason = [](const QByteArray& text, int header = 0) {
    return caught([&]() { parseCurveData(text, ',', header); })
        .details.value("reason")
        .toString()
        .toStdString();
  };
  require(reason("1e5\n") == "number" && reason("1,,2\n") == "empty_field" &&
              reason(" 1\n") == "number" && reason("1.\n") == "number" &&
              reason("0.1234567890123\n") == "fraction_digits" &&
              reason("1000000.5\n") == "out_of_range" &&
              reason("1,2\n3\n") == "field_count" &&
              reason("# only\n") == "no_rows" &&
              reason("# \xff\n1\n") == "encoding" &&
              reason("1\r2\n") == "encoding" &&
              reason(QByteArray(65 * 2, ',').replace(",", "1,") + "\n") ==
                  "too_many_fields" &&
              reason(QByteArray(MaxCurveDataBytes + 1, '1')) == "too_large",
          "A malformed source was not refused with its reason");
  const Error located = caught([&]() { parseCurveData("1,2\n3,x\n", ',', 0); });
  require(
      located.details.value("row") == 2 && located.details.value("column") == 3,
      "A parse error does not name its row and column");
  require(canonicalCurveData(parseCurveData("-0,007.50,-0.000\n", ',', 0)) ==
              "0,7.5,0\n",
          "The canonical spelling is not normalised");
}

// ---- file curves (E3) -----------------------------------------------------

QString writeWorkspaceFile(Context& context, const QString& name,
                           const QByteArray& bytes) {
  const QString path = QDir(context.workspace()).filePath(name);
  QFile file(path);
  require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(),
          "Cannot write a curve data source");
  return path;
}

QJsonObject fileRecord(int frame, const QString& id, int field) {
  return {{"frame", frame},
          {"interpolation", "file"},
          {"file",
           QJsonObject{
               {"curve_data_id", id}, {"field", field}, {"unit", "degree"}}}};
}

QJsonObject readCall(Dispatcher& dispatcher, const QString& method,
                     const QJsonObject& params) {
  return succeeded(dispatcher.dispatch(
      {{"id", "expression"}, {"method", method}, {"params", params}}));
}

QString onlyFileKeyPath(Document& document, const QString& object) {
  const TDoubleKeyframe& key = rotationOf(document, object)->getKeyframe(0);
  require(key.m_type == TDoubleKeyframe::File, "The file key was not kept");
  // TFilePath spells the path with the platform's separator
  return QDir::fromNativeSeparators(key.m_fileParams.m_path.getQString());
}

// The editor's own load of a saved package (BUGS W6E-11): the file key
// names $scenefolder/..., which the sheet's grammar decodes as the scene
// decodes level paths. Returns rotation at frames 0-3 of the named object.
std::vector<double> nativeFileValues(const QString& path,
                                     const std::string& name) {
  ToonzScene scene;
  scene.loadTnzFile(TFilePath(path.toStdWString()));
  TStageObjectTree* tree = scene.getXsheet()->getStageObjectTree();
  for (int index = 0; index < tree->getStageObjectCount(); ++index) {
    TStageObject* object = tree->getStageObject(index);
    if (object->getName() != name) continue;
    TDoubleParam* curve = object->getParam(TStageObject::T_Angle);
    return {curve->getValue(0), curve->getValue(1), curve->getValue(2),
            curve->getValue(3)};
  }
  return {};
}

// A package copy of the curve data that is not the bytes its manifest names
// is refused at reopen even when it has the manifest's rows and fields.
void reopenRefusesACurveCopyThatDiffers(const QString& directory) {
  QFile manifestFile(QDir(directory).filePath("manifest.json"));
  require(manifestFile.open(QIODevice::ReadOnly), "Cannot read the manifest");
  const QJsonObject manifest =
      QJsonDocument::fromJson(manifestFile.readAll()).object();
  const QJsonArray curves = manifest.value("curves").toArray();
  require(curves.size() == 1, "The manifest does not list one curve copy");
  QFile copy(QDir(directory).filePath(
      "assets/curves/" + curves.at(0).toObject().value("sha256").toString() +
      ".csv"));
  require(copy.open(QIODevice::ReadOnly), "Cannot read the curve copy");
  const QByteArray bytes = copy.readAll();
  copy.close();
  const auto reopen = [&]() {
    ToonzScene scene;
    scene.loadTnzFile(
        TFilePath(QDir(directory).filePath("scene.tnz").toStdWString()));
    reopenAutomationCurves(scene, manifest, directory);
  };
  reopen();
  QByteArray changed = bytes;
  changed.replace("20.5", "20.6");
  const auto overwrite = QIODevice::WriteOnly | QIODevice::Truncate;
  require(changed != bytes && copy.open(overwrite) &&
              copy.write(changed) == changed.size(),
          "Cannot change the curve copy");
  copy.close();
  const Error error = caught(reopen);
  require(copy.open(overwrite) && copy.write(bytes) == bytes.size(),
          "Cannot restore the curve copy");
  copy.close();
  require(error.code == "invalid_package" &&
              error.message.contains("differs from its manifest"),
          "A curve copy that differs from its manifest was reopened");
}

// Import, file key, values, save into a directory whose path has a space
// and a non-ASCII letter, and copy-in reopen rebasing the key (probe P-14).
void fileCurvesImportKeySaveAndReopen(Context& context) {
  Dispatcher dispatcher(context);
  const QJsonObject created =
      succeeded(call(dispatcher, nullptr, "scene.create",
                     {{"name", "File curves"},
                      {"width_px", 32},
                      {"height_px", 32},
                      {"frame_rate", 24}}));
  Document& document =
      context.document(created.value("document_id").toString());
  const QString peg = writePeg(dispatcher, document, "Driven");
  writeWorkspaceFile(context, "drive.csv",
                     "time;angle\n0;10\n1;20.5\n# note\n2;-30\n3;45\n");
  const QJsonObject imported =
      succeeded(call(dispatcher, &document, "curve_data.import",
                     {{"path", "drive.csv"},
                      {"name", "Drive"},
                      {"format", QJsonObject{{"separator", "semicolon"},
                                             {"header_rows", 1}}}}));
  const QJsonObject data = imported.value("curve_data").toObject();
  const QString id       = data.value("curve_data_id").toString();
  require(data.value("rows").toInt() == 4 &&
              data.value("fields").toInt() == 2 &&
              data.value("copy") == "verified",
          "curve_data.import reported the wrong shape");
  setRotation(dispatcher, document, peg,
              {fileRecord(0, id, 1), linearRecord(10, 0)});
  TDoubleParam* curve = rotationOf(document, peg);
  require(curve->getValue(1) == 20.5 && curve->getValue(2) == -30 &&
              curve->getValue(5) == 0,
          "A file key does not read its field row by row");
  const QJsonObject keys = readCall(dispatcher, "animation.keys",
                                    {{"document_id", document.id},
                                     {"object_id", peg},
                                     {"channel", "rotation"},
                                     {"unit", "degree"}});
  const QJsonObject file =
      keys.value("keys").toArray().at(0).toObject().value("file").toObject();
  require(file.value("curve_data_id") == id && file.value("field") == 1 &&
              file.value("field_number") == 2,
          "animation.keys does not report the file key");
  const QJsonObject removal =
      call(dispatcher, &document, "curve_data.remove", {{"curve_data_id", id}});
  require(removal.value("error").toObject().value("code") == "in_use",
          "curve_data.remove removed used data");
  const QString directory =
      QDir(context.workspace()).filePath("curve package \xc3\xa9");
  succeeded(call(dispatcher, &document, "scene.save_copy",
                 {{"directory", directory}}));
  const QString published = "$scenefolder/assets/curves/" +
                            data.value("canonical_sha256").toString() + ".csv";
  QFile scene(QDir(directory).filePath("scene.tnz"));
  require(scene.open(QIODevice::ReadOnly), "Cannot read the saved scene");
  // The scene file spells paths with the platform's separator, and TOStream
  // writes a backslash in a quoted value as two, so the text is read back as
  // the scene reader takes it: an escaped character stands for itself.
  const QString written = QString::fromUtf8(scene.readAll());
  QString unescaped;
  unescaped.reserve(written.size());
  for (int at = 0; at < written.size(); ++at) {
    if (written.at(at) == '\\' && at + 1 < written.size()) ++at;
    unescaped.append(written.at(at));
  }
  const QString saved = QDir::fromNativeSeparators(unescaped);
  require(saved.contains(published) &&
              !saved.contains(QDir::fromNativeSeparators(context.workspace())),
          "The scene file does not name the package's curve copy alone");
  require(onlyFileKeyPath(document, peg) != published,
          "The draft's file key kept the published path");
  require(nativeFileValues(QDir(directory).filePath("scene.tnz"), "Driven") ==
              std::vector<double>{10, 20.5, -30, 45},
          "The editor's loader does not read the package's file curve");
  const QJsonObject opened =
      succeeded(call(dispatcher, nullptr, "scene.open", {{"path", directory}}));
  Document& reopened = context.document(opened.value("document_id").toString());
  const QJsonObject listed =
      readCall(dispatcher, "curve_data.inspect",
               {{"document_id", reopened.id},
                {"expected_revision", reopened.revisionText()}});
  const QJsonObject again = listed.value("datasets").toArray().at(0).toObject();
  const QString reopenedPeg = again.value("users")
                                  .toArray()
                                  .at(0)
                                  .toObject()
                                  .value("object_id")
                                  .toString();
  TDoubleParam* reread      = rotationOf(reopened, reopenedPeg);
  require(again.value("name") == "Drive" && again.value("copy") == "verified" &&
              reread->getValue(3) == 45 &&
              onlyFileKeyPath(reopened, reopenedPeg) != published &&
              onlyFileKeyPath(reopened, reopenedPeg)
                  .endsWith("/assets/curves/" +
                            data.value("canonical_sha256").toString() + ".csv"),
          "A reopened file key was not rebased onto the private copy");
  context.removeDocument(reopened.id);
  context.removeDocument(document.id);
  reopenRefusesACurveCopyThatDiffers(directory);
}

// Probe P-22: two threads evaluating a fresh file key race on its table;
// after preReadAutomationFileCurves on one thread they only read it.
// GZ_EXPR_PROBE=p22 also runs the race without the pre-read and prints what it
// saw.
void fileCurvePreReadSharesOneTable() {
  QTemporaryDir directory;
  const QString path = directory.filePath("big.csv");
  QByteArray bytes;
  const int rows = 100000;
  for (int row = 0; row < rows; ++row) bytes += QByteArray::number(row) + '\n';
  QFile file(path);
  require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(),
          "Cannot write the probe table");
  file.close();
  TDoubleKeyframe key(0, 0);
  key.m_type                    = TDoubleKeyframe::File;
  key.m_isKeyframe              = true;
  key.m_fileParams.m_path       = TFilePath(path.toStdWString());
  key.m_fileParams.m_fieldIndex = 0;
  TDoubleKeyframe end(rows, 0);
  end.m_type       = TDoubleKeyframe::Linear;
  end.m_isKeyframe = true;
  ToonzScene scene;
  TStageObject* peg =
      scene.getXsheet()->getStageObject(TStageObjectId::PegbarId(0));
  TDoubleParam* curve = peg->getParam(TStageObject::T_Angle);
  curve->setKeyframe(end);
  const auto trials = [&](bool preRead, int count) {
    int wrong = 0;
    for (int trial = 0; trial < count; ++trial) {
      // Replacing the key leaves its table unread, as a reopened scene does.
      curve->setKeyframe(key);
      if (preRead) preReadAutomationFileCurves(scene);
      std::atomic<int> ready{0}, mismatches{0};
      const auto evaluate = [&]() {
        ++ready;
        while (ready < 2) {
        }
        for (const int frame : {rows - 1, rows / 2, 7})
          if (curve->getValue(frame) != frame) ++mismatches;
      };
      std::thread first(evaluate), second(evaluate);
      first.join();
      second.join();
      if (mismatches > 0) ++wrong;
    }
    return wrong;
  };
  if (qEnvironmentVariable("GZ_EXPR_PROBE") == "p22")
    std::cerr << "P-22 without pre-read: " << trials(false, 200)
              << " of 200 trials read a wrong value" << std::endl;
  require(trials(true, 200) == 0,
          "Threads read a wrong file value after the pre-read");
}

}  // namespace

void runAutomationExpressionTests(Context& context) {
  scanAdmitsTheProfile();
  scanRefusesWithReasons();
  scanAgreesWithTheNativeParser();
  scanRefusesWhatTheNativeParserMishandles();
  keyRecordsKeepTheirShape();
  keyRecordsWriteAndReport();
  graphRefusesCyclesDepthAndCost();
  writesRefuseNonFiniteValues();
  graphAdmitsCellAndFxReferences();
  similarShapeCycleNeedsARecordedUnit();
  rebindAndBake(context);
  columnWritesRenumberReferences();
  curveDataRoundTripsThroughTheNativeReader();
  fileCurvesImportKeySaveAndReopen(context);
  fileCurvePreReadSharesOneTable();
}

}  // namespace GroundzeroAutomation
