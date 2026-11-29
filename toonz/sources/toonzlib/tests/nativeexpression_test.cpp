// SPDX-License-Identifier: BSD-3-Clause

// The native expression language and the curves that hold its text: each
// function below pins one defect the editor and tcomposer had (the BUGS row ids
// are named where a function starts), on a sheet or a curve built in memory.

#include "tbasefx.h"
#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "texpression.h"
#include "tfx.h"
#include "tfxparam.h"
#include "tparamset.h"
#include "tparser.h"
#include "tstream.h"
#include "tunit.h"
#include "toonz/fxdag.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectid.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txsheet.h"
#include "toonz/tcolumnfxset.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QFile>
#include <QString>
#include <QTemporaryDir>

#include <atomic>
#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

void require(bool condition, const std::string &message) {
  if (!condition) throw std::runtime_error(message);
}

void expectNear(double actual, double expected, const std::string &message) {
  require(std::abs(actual - expected) < 1e-9,
          message + " (got " + std::to_string(actual) + ", wanted " +
              std::to_string(expected) + ")");
}

TDoubleKeyframe key(double frame, double value, TDoubleKeyframe::Type type,
                    const std::string &text = {}) {
  TDoubleKeyframe result(frame, value);
  result.m_prevType       = TDoubleKeyframe::None;
  result.m_type           = type;
  result.m_expressionText = text;
  return result;
}

// An expression from frame 0 on, closed by a linear key so it has a segment
void setExpression(TDoubleParam *curve, const std::string &text) {
  curve->setKeyframe(key(0, 0, TDoubleKeyframe::Expression, text));
  curve->setKeyframe(key(100, 0, TDoubleKeyframe::Linear));
}

// A curve with no unit, so a value is not converted to the user's length unit
TDoubleParam *unitlessX(TXsheet &sheet, int column) {
  TDoubleParam *curve =
      sheet.getStageObject(TStageObjectId::ColumnId(column))
          ->getParam(TStageObject::T_X);
  curve->setMeasureName("");
  return curve;
}

// W6E-1: `col<n>.cell` read the drawing of the row after the current one. A
// sheet with the drawings 1 to 6 on rows 0 to 5 answers each frame with the
// drawing of its own row, as the channel references (`col1.x`) answer each
// frame with their value at that frame.
void cellReferenceReadsTheCurrentRow() {
  TXsheet sheet;
  TXshSimpleLevel *level = new TXshSimpleLevel(L"Drawings");
  level->setType(PLI_XSHLEVEL);
  TXshLevelP keepLevel(level);
  for (int row = 0; row < 6; ++row)
    require(sheet.setCell(row, 0, TXshCell(level, TFrameId(row + 1))),
            "the fixture drawing was not placed");

  TDoubleParam *current = unitlessX(sheet, 1);
  setExpression(current, "col1.cell");
  for (int frame = 0; frame < 5; ++frame)
    expectNear(current->getValue(frame), frame + 1,
               "col1.cell did not read the drawing of its own row at frame " +
                   std::to_string(frame));
  expectNear(current->getValue(2.5), 3.5,
             "col1.cell did not blend the drawings of the rows around a "
             "fractional frame");

  // Frames in an expression count from 1: col1.cell(3) is the third row, and
  // col1.x(3) is a channel at the same third frame
  TDoubleParam *channel = unitlessX(sheet, 0);
  channel->setKeyframe(key(0, 1, TDoubleKeyframe::Linear));
  channel->setKeyframe(key(5, 6, TDoubleKeyframe::Linear));
  TDoubleParam *byCell = unitlessX(sheet, 2);
  setExpression(byCell, "col1.cell(3)");
  TDoubleParam *byChannel = unitlessX(sheet, 3);
  setExpression(byChannel, "col1.x(3)");
  expectNear(byCell->getValue(0), 3, "col1.cell(3) did not read the third row");
  expectNear(byCell->getValue(0), byChannel->getValue(0),
             "col1.cell(3) and col1.x(3) did not name the same frame");
}

// A curve with no unit: the rotation of a pegbar, made on first use
TDoubleParam *pegbarRotation(TXsheet &sheet, int pegbar) {
  TDoubleParam *curve =
      sheet.getStageObject(TStageObjectId::PegbarId(pegbar))
          ->getParam(TStageObject::T_Angle);
  curve->setMeasureName("");
  return curve;
}

// W6E-2: a cycle between expressions (peg1.rot = peg2.rot + 1, peg2.rot =
// peg1.rot + 1) recursed until the stack was gone, in the editor and in
// tcomposer, and the checked evaluation cannot catch a stack overflow. The
// reference that closes the cycle now reads as an expression that failed:
// the checked sample fails with a message and the interactive one answers
// with the curve's default.
void referenceCycleDoesNotOverflowTheStack() {
  TXsheet sheet;
  TDoubleParam *first  = pegbarRotation(sheet, 0);
  TDoubleParam *second = pegbarRotation(sheet, 1);
  double value = 0;
  std::string error;

  setExpression(first, "peg2.rot + 1");
  setExpression(second, "peg1.rot + 1");
  require(!first->getValueChecked(3, value, error),
          "a checked sample of a reference cycle succeeded");
  require(!error.empty(), "a reference cycle failed with no message");
  require(std::isfinite(first->getValue(3)) && std::isfinite(second->getValue(3)),
          "a reference cycle gave no finite value to the viewer");
  first->clearKeyframes();
  second->clearKeyframes();

  // A frame offset makes every pass read another frame, which no repeated
  // frame would show
  setExpression(first, "peg2.rot(frame + 1) + 1");
  setExpression(second, "peg1.rot(frame + 1) + 1");
  require(!first->getValueChecked(3, value, error),
          "a checked sample of a cycle with a frame offset succeeded");
  first->clearKeyframes();
  second->clearKeyframes();

  // A curve that refers to itself
  setExpression(first, "peg1.rot + 1");
  require(!first->getValueChecked(3, value, error),
          "a checked sample of a curve that reads itself succeeded");
  first->clearKeyframes();

  // What is no cycle still evaluates: one curve read twice, a curve read in
  // its own frame argument, and a chain of references
  setExpression(second, "7");
  setExpression(first, "peg2.rot + peg2.rot");
  require(first->getValueChecked(3, value, error) && error.empty(),
          "a curve read twice was taken for a cycle: " + error);
  expectNear(value, 14, "a curve read twice evaluated wrongly");
  first->clearKeyframes();
  setExpression(first, "peg2.rot(peg2.rot) + 1");
  require(first->getValueChecked(3, value, error) && error.empty(),
          "a curve read in its own frame argument was taken for a cycle: " + error);
  expectNear(value, 8, "a curve read in its own frame argument evaluated wrongly");
  TDoubleParam *third = pegbarRotation(sheet, 2);
  setExpression(third, "peg1.rot * 2");
  require(third->getValueChecked(3, value, error) && error.empty(),
          "a chain of references was taken for a cycle: " + error);
  expectNear(value, 16, "a chain of references evaluated wrongly");
  first->clearKeyframes();
  second->clearKeyframes();
  third->clearKeyframes();
}

// W6E-3: Parser::parse took the first expression of a text and ignored the
// tokens after it, so "1 2" evaluated to 1 where checkSyntax reported the
// extra tokens. The parse now fails at the first token that belongs to no
// expression, as the syntax check does.
void trailingTokensAreRefused() {
  TXsheet sheet;
  pegbarRotation(sheet, 0);
  TExpression expression;
  expression.setGrammar(sheet.getStageObjectTree()->getGrammar());
  for (const char *text :
       {"1 2", "1)", "(1))", "sin(1) cos(2)", "peg1.rot 3"}) {
    expression.setText(text);
    require(!expression.isValid(),
            std::string("an expression with trailing tokens was valid: ") + text);
    require(!expression.getError().empty(),
            std::string("trailing tokens gave no error: ") + text);
  }
  expression.setText("1 2");
  require(!expression.isValid() && expression.getErrorPos().first == 2,
          "the error did not point at the first extra token");
  for (const char *text :
       {"1", "(1)", "sin(1)", "peg1.rot + 3", "peg1.rot(frame - 1) * 2"}) {
    expression.setText(text);
    require(expression.isValid(),
            std::string("a well-formed expression was refused: ") + text +
                ": " + expression.getError());
  }

  // A curve with such a text answers with its default, as for any text that
  // does not parse
  TDoubleParam *curve = unitlessX(sheet, 0);
  setExpression(curve, "1 2");
  expectNear(curve->getValue(2), 0,
             "an expression with trailing tokens still evaluated");
  curve->clearKeyframes();
}

// W6E-5: setKeyframe(key) replacing a key at its frame parsed the new text of
// an expression key but not of a similar-shape key, so the replaced key kept
// evaluating its old text. The first curve follows `frame` linearly; after the
// replacement it follows `frame * frame`: at frame 5 (6 in the expression) the
// shape is 10 * (36 - 1) / (121 - 1).
void replacedSimilarShapeKeyEvaluatesItsNewText() {
  TXsheet sheet;
  TDoubleParam *curve = unitlessX(sheet, 0);
  curve->setKeyframe(key(0, 0, TDoubleKeyframe::SimilarShape, "frame"));
  curve->setKeyframe(key(10, 10, TDoubleKeyframe::Linear));
  expectNear(curve->getValue(5), 5, "the similar-shape key did not follow its text");

  curve->setKeyframe(key(0, 0, TDoubleKeyframe::SimilarShape, "frame * frame"));
  require(curve->getKeyframe(0).m_expressionText == "frame * frame",
          "the replaced key did not keep its new text");
  expectNear(curve->getValue(5), 10.0 * 35 / 120,
             "the replaced similar-shape key evaluated its old text");
  curve->clearKeyframes();
}

// A curve written to a scene stream and read back
// `removed`, when given, is cut out of the written text before it is read.
TDoubleParamP savedAndLoaded(TDoubleParam &curve, const QString &measure,
                             const TSyntax::Grammar *grammar,
                             const QString &file, QByteArray *bytes,
                             const QByteArray &removed = {}) {
  QTemporaryDir directory;
  require(directory.isValid(), "no temporary directory");
  const QString name = directory.filePath(file);
  const TFilePath path(name.toStdWString());
  {
    TOStream stream(path);
    require(stream.checkStatus(), "the curve could not be written");
    stream.openChild("curve");
    curve.saveData(stream);
    stream.closeChild();
  }
  QFile written(name);
  require(written.open(QIODevice::ReadOnly), "the written curve cannot be read");
  QByteArray text = written.readAll();
  written.close();
  if (bytes) *bytes = text;
  if (!removed.isEmpty()) {
    require(text.contains(removed), "the text to remove was not written");
    text.replace(removed, QByteArray());
    require(written.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
                written.write(text) == text.size(),
            "the edited curve could not be written");
    written.close();
  }
  TDoubleParamP loaded(new TDoubleParam);
  loaded->setMeasureName(measure.toStdString());
  loaded->setGrammar(grammar);
  TIStream stream(path);
  std::string tag;
  require(stream.matchTag(tag) && tag == "curve", "the curve root is missing");
  loaded->loadData(stream);
  require(stream.matchEndTag(), "the curve root was not closed");
  return loaded;
}

// W6E-6, W6X-3: the stream writes the degree sign of an expression key's unit
// as the six characters \u00b0, which keeps the file ASCII, and read them back
// verbatim, so after a reload the unit name matched no unit and the first
// evaluation rewrote it. loadData now turns the characters back into the sign;
// the file still holds what older editors read.
void degreeUnitSurvivesSaveAndLoad() {
  const std::string degree = "\xc2\xb0";
  TXsheet sheet;
  const TSyntax::Grammar *grammar = sheet.getStageObjectTree()->getGrammar();
  TDoubleParamP curve(new TDoubleParam);
  curve->setGrammar(grammar);
  curve->setMeasureName("angle");
  curve->setKeyframe(key(0, 0, TDoubleKeyframe::Expression, "frame"));
  curve->setKeyframe(key(10, 0, TDoubleKeyframe::Linear));
  require(curve->getKeyframe(0).m_unitName == degree,
          "an angle expression did not take the degree unit");

  QByteArray bytes;
  TDoubleParamP loaded =
      savedAndLoaded(*curve, "angle", grammar, "degree.tnz", &bytes);
  require(bytes.contains("u00b0"),
          "the scene no longer writes the degree sign as \\u00b0");
  require(!bytes.contains(QByteArray::fromStdString(degree)),
          "the scene wrote a raw degree sign");
  require(loaded->getKeyframe(0).m_unitName == degree,
          "a reloaded degree unit kept the escaped name");
  expectNear(loaded->getValue(4), curve->getValue(4),
             "a reloaded degree expression evaluated differently");

  // A key with no unit still reloads with none
  TDoubleParamP plain(new TDoubleParam);
  plain->setGrammar(grammar);
  plain->setKeyframe(key(0, 0, TDoubleKeyframe::Expression, "frame"));
  plain->setKeyframe(key(10, 0, TDoubleKeyframe::Linear));
  TDoubleParamP reloaded =
      savedAndLoaded(*plain, "", grammar, "plain.tnz", nullptr);
  require(reloaded->getKeyframe(0).m_unitName == plain->getKeyframe(0).m_unitName,
          "a key with no unit changed its unit name on reload");
}

// A measure's current unit, put back when the scope ends
class CurrentUnit {
  TMeasure *m_measure;
  std::wstring m_previous;

public:
  CurrentUnit(const std::string &measure, const std::wstring &unit)
      : m_measure(TMeasureManager::instance()->get(measure)) {
    require(m_measure != nullptr, "unknown measure " + measure);
    m_previous = m_measure->getCurrentUnit()->getDefaultExtension();
    set(unit);
  }
  ~CurrentUnit() { set(m_previous); }
  void set(const std::wstring &unit) {
    TUnit *found = m_measure->getUnit(unit);
    require(found != nullptr, "unknown unit");
    m_measure->setCurrentUnit(found);
  }
  CurrentUnit(const CurrentUnit &)            = delete;
  CurrentUnit &operator=(const CurrentUnit &) = delete;
};

// W6E-7: a similar-shape key saved no unit name, so after a reload it took
// the user's current unit, which converts a length in its text (cycle())
// differently from the unit it was made in. The key now saves its unit as an
// attribute of its tag, which earlier editors skip; a file without it loads
// as before.
void similarShapeKeyKeepsItsUnit() {
  TXsheet sheet;
  const TSyntax::Grammar *grammar = sheet.getStageObjectTree()->getGrammar();
  CurrentUnit unit("length", L"mm");
  TDoubleParamP curve(new TDoubleParam);
  curve->setGrammar(grammar);
  curve->setMeasureName("length");
  curve->setKeyframe(key(0, 0, TDoubleKeyframe::SimilarShape, "frame"));
  curve->setKeyframe(key(10, 10, TDoubleKeyframe::Linear));
  require(curve->getKeyframe(0).m_unitName == "mm",
          "a similar-shape key did not take the current unit");

  QByteArray bytes;
  TDoubleParamP loaded =
      savedAndLoaded(*curve, "length", grammar, "similar.tnz", &bytes);
  unit.set(L"inch");
  require(loaded->getKeyframe(0).m_unitName == "mm",
          "a reloaded similar-shape key lost its unit");
  expectNear(loaded->getValue(5), curve->getValue(5),
             "a reloaded similar-shape key evaluated differently");
  require(loaded->getKeyframe(0).m_unitName == "mm",
          "evaluating a reloaded similar-shape key changed its unit");

  // An older file has no unit: the key takes the current one, as before
  unit.set(L"mm");
  TDoubleParamP older = savedAndLoaded(*curve, "length", grammar, "older.tnz",
                                       nullptr, " unit=\"mm\"");
  require(older->getKeyframe(0).m_unitName.empty(),
          "a similar-shape key without a unit invented one");
  unit.set(L"inch");
  older->getValue(5);
  require(older->getKeyframe(0).m_unitName == "\"",
          "a similar-shape key without a unit did not take the current unit");

  // The degree sign goes through the stream as it does for an expression key
  TDoubleParamP angle(new TDoubleParam);
  angle->setGrammar(grammar);
  angle->setMeasureName("angle");
  angle->setKeyframe(key(0, 0, TDoubleKeyframe::SimilarShape, "frame"));
  angle->setKeyframe(key(10, 10, TDoubleKeyframe::Linear));
  TDoubleParamP reloadedAngle =
      savedAndLoaded(*angle, "angle", grammar, "angle.tnz", &bytes);
  require(bytes.contains("u00b0") &&
              reloadedAngle->getKeyframe(0).m_unitName == "\xc2\xb0",
          "a similar-shape degree unit did not survive a save and a load");
}

// SA-7: a similar-shape key is scaled by its text's values at the two ends of
// its segment. cycle() in the text reads the curve's own earlier frames, and
// at the far end that is a frame of the same segment, whose value needs the end
// value again: the evaluation never ended, and the worker died of a stack
// overflow on the first such key. An end value that reads its own key meets
// the curve's default, so the key evaluates, to the same values every time,
// with or without a unit.
void similarShapeCycleDoesNotOverflowTheStack() {
  TXsheet sheet;
  const TSyntax::Grammar *grammar = sheet.getStageObjectTree()->getGrammar();
  CurrentUnit unit("length", L"inch");
  for (const char *measure : {"", "length"}) {
    TDoubleParamP curve(new TDoubleParam);
    curve->setGrammar(grammar);
    curve->setMeasureName(measure);
    curve->setKeyframe(
        key(0, 0, TDoubleKeyframe::SimilarShape, "cycle(2) + f"));
    curve->setKeyframe(key(10, 4, TDoubleKeyframe::Linear));
    std::vector<double> first;
    for (int frame = -2; frame <= 12; ++frame) {
      double value = 0;
      std::string error;
      require(curve->getValueChecked(frame, value, error) && error.empty(),
              "a similar-shape key with cycle() did not evaluate: " + error);
      require(std::isfinite(value),
              "a similar-shape key with cycle() is not finite");
      first.push_back(value);
    }
    expectNear(curve->getValue(0), 0,
               "a similar-shape key with cycle() lost its own value");
    expectNear(curve->getValue(10), 4,
               "a similar-shape key with cycle() missed the next key's value");
    for (int frame = -2; frame <= 12; ++frame)
      expectNear(curve->getValue(frame), first[frame + 2],
                 "a similar-shape key with cycle() changed between samples");
  }
}

// W6E-12: two threads that evaluated a file key whose table was not read yet
// both ran TDoubleParamFileData::read, which cleared its dirty flag before it
// filled the table: a second thread sampled the table while the first was
// still pushing into it (a wrong value, or heap corruption in the push_back
// that reallocates). The table is now read once; the other threads wait for
// it. Replacing the key leaves its table unread, as a reopened scene does.
void racingThreadsReadAFileKeyOnce() {
  QTemporaryDir directory;
  require(directory.isValid(), "no temporary directory");
  const int rows = 100000;
  QByteArray table;
  for (int row = 0; row < rows; ++row) table += QByteArray::number(row) + '\n';
  QFile file(directory.filePath("table.csv"));
  require(file.open(QIODevice::WriteOnly) && file.write(table) == table.size(),
          "the table could not be written");
  file.close();

  TDoubleKeyframe fileKey(0, 0);
  fileKey.m_type                    = TDoubleKeyframe::File;
  fileKey.m_isKeyframe              = true;
  fileKey.m_fileParams.m_path       = TFilePath(file.fileName().toStdWString());
  fileKey.m_fileParams.m_fieldIndex = 0;
  TDoubleParamP curve(new TDoubleParam);
  curve->setKeyframe(key(rows, 0, TDoubleKeyframe::Linear));

  const int threadCount = 4;
  int wrongTrials       = 0;
  for (int trial = 0; trial < 40; ++trial) {
    curve->setKeyframe(fileKey);
    std::atomic<int> ready{0}, mismatches{0};
    const auto sample = [&](int thread) {
      ++ready;
      while (ready < threadCount) std::this_thread::yield();
      for (const int frame : {rows - 1, rows / 2, 7}) {
        // Both the interactive and the checked evaluation read the table
        double value = -1;
        bool ok      = true;
        if (thread % 2 == 1) {
          std::string error;
          ok = curve->getValueChecked(frame, value, error);
        } else {
          value = curve->getValue(frame);
        }
        if (!ok || value != frame) ++mismatches;
      }
    };
    std::vector<std::thread> threads;
    for (int thread = 0; thread < threadCount; ++thread)
      threads.emplace_back(sample, thread);
    for (std::thread &thread : threads) thread.join();
    if (mismatches > 0) ++wrongTrials;
  }
  require(wrongTrials == 0,
          std::to_string(wrongTrials) +
              " of 40 trials read a wrong value from a table other threads were reading");

  // A copy of the curve samples the same table
  std::unique_ptr<TDoubleParam> copy(dynamic_cast<TDoubleParam *>(curve->clone()));
  require(copy != nullptr, "the curve could not be copied");
  expectNear(copy->getValue(rows - 1), rows - 1, "a copied file key read another table");
  curve->clearKeyframes();
}

// cycle() reads the owner's own earlier frames, which is no reference cycle
void cycleFunctionStillReadsEarlierFrames() {
  TXsheet sheet;
  TDoubleParam *curve = pegbarRotation(sheet, 0);
  curve->setKeyframe(key(0, 2, TDoubleKeyframe::Linear));
  curve->setKeyframe(key(1, 0, TDoubleKeyframe::Expression, "cycle(2)+1"));
  curve->setKeyframe(key(10, 0, TDoubleKeyframe::Linear));
  double value = 0;
  std::string error;
  require(curve->getValueChecked(4, value, error) && error.empty(),
          "cycle() was taken for a reference cycle: " + error);
  expectNear(value, 4, "cycle() did not accumulate over its earlier frames");
  curve->clearKeyframes();
}

// An effect with a curve (gain) and a color (tint, a set of four curves)
class ReferenceProbeFx final : public TBaseRasterFx {
  FX_DECLARATION(ReferenceProbeFx)
  TRasterFxPort m_source;
  TDoubleParamP m_gain;
  TPixelParamP m_tint;

public:
  ReferenceProbeFx() : m_gain(2.0), m_tint(TPixel::White) {
    addInputPort("Source", m_source);
    bindParam(this, "gain", m_gain);
    bindParam(this, "tint", m_tint);
    // Expressions find a parameter by its translated name, which a test does
    // not load; the label names it as it names plugin parameters
    m_gain->setUILabel("gain");
    m_tint->setUILabel("tint");
  }

  bool canHandle(const TRenderSettings &, double) override { return true; }
  bool doGetBBox(double, TRectD &box, const TRenderSettings &) override {
    box = TConsts::infiniteRectD;
    return true;
  }
  void doCompute(TTile &, double, const TRenderSettings &) override {}
};

FX_IDENTIFIER(ReferenceProbeFx, "referenceProbeFx")

// The value of a curve as an expression reads it: in the current unit
double shown(TDoubleParam *curve, double frame) {
  double value = curve->getValue(frame);
  if (TMeasure *measure = curve->getMeasure())
    if (const TUnit *unit = measure->getCurrentUnit())
      value = unit->convertTo(value);
  return value;
}

bool isCorrect(TSyntax::Parser &parser, const std::string &text) {
  std::vector<TSyntax::SyntaxToken> tokens;
  return parser.checkSyntax(tokens, text) == TSyntax::Parser::Correct;
}

// W6E-4: fx.<id>.<parameter> named a parameter that is no curve, such as a
// color, and checkSyntax called it Correct, but the pattern pushed no node,
// so `fx.<id>.tint + 1` took its left operand from an empty stack. A
// reference now completes only where it names a curve: a double parameter,
// or a leaf curve of a color, and it is a syntax error everywhere else.
void fxReferenceNeedsACurve() {
  TXsheet sheet;
  TFxP fx = TFx::create("referenceProbeFx");
  require(fx.getPointer() != nullptr, "the probe effect is not registered");
  sheet.getFxDag()->assignUniqueId(fx.getPointer());
  sheet.getFxDag()->getInternalFxs()->addFx(fx.getPointer());
  const std::string id = "fx." + QString::fromStdWString(fx->getFxId()).toStdString();
  auto *tint = dynamic_cast<TPixelParam *>(fx->getParams()->getParam("tint"));
  require(tint != nullptr, "the probe effect has no tint");

  const TSyntax::Grammar *grammar = sheet.getStageObjectTree()->getGrammar();
  TSyntax::Parser parser(grammar);
  TExpression expression;
  expression.setGrammar(grammar);
  TDoubleParam *curve = unitlessX(sheet, 0);

  struct Valid {
    std::string text;
    double value;
  };
  TDoubleParam *red = tint->getRed().getPointer();
  for (const Valid &valid :
       {Valid{id + ".gain + 1", 3}, Valid{id + ".gain(3) * 2", 4},
        Valid{id + ".tint.red + 1", shown(red, 0) + 1},
        Valid{id + ".tint.Red(2) - 1", shown(red, 1) - 1}}) {
    expression.setText(valid.text);
    require(expression.isValid() && isCorrect(parser, valid.text),
            "a reference to a curve was refused: " + valid.text + ": " +
                expression.getError());
    setExpression(curve, valid.text);
    expectNear(curve->getValue(0), valid.value,
               "a reference to a curve evaluated wrongly: " + valid.text);
    curve->clearKeyframes();
  }

  for (const std::string &text :
       {id + ".tint + 1", id + ".tint", id + ".tint(2) + 1", id, id + "(2)",
        id + ".gain.red", "1 + " + id + ".tint", id + ".tint.alphabet"}) {
    expression.setText(text);
    require(!expression.isValid() && !isCorrect(parser, text),
            "a reference that names no curve was accepted: " + text);
  }
  curve->clearKeyframes();
}

}  // namespace

int main(int argc, char **argv) {
  QCoreApplication application(argc, argv);
  try {
    cellReferenceReadsTheCurrentRow();
    referenceCycleDoesNotOverflowTheStack();
    cycleFunctionStillReadsEarlierFrames();
    trailingTokensAreRefused();
    fxReferenceNeedsACurve();
    replacedSimilarShapeKeyEvaluatesItsNewText();
    degreeUnitSurvivesSaveAndLoad();
    similarShapeKeyKeepsItsUnit();
    similarShapeCycleDoesNotOverflowTheStack();
    racingThreadsReadAFileKeyOnce();
    std::cout << "nativeexpression: PASS\n";
    return 0;
  } catch (const std::exception &error) {
    std::cerr << "nativeexpression: FAIL: " << error.what() << '\n';
  }
  return 1;
}
