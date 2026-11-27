// SPDX-License-Identifier: BSD-3-Clause

// The native expression language and the curves that hold its text: each
// function below pins one defect the editor and tcomposer had (the BUGS row ids
// are named where a function starts), on a sheet or a curve built in memory.

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectid.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txsheet.h"

#include <QCoreApplication>

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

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

}  // namespace

int main(int argc, char **argv) {
  QCoreApplication application(argc, argv);
  try {
    cellReferenceReadsTheCurrentRow();
    std::cout << "nativeexpression: PASS\n";
    return 0;
  } catch (const std::exception &error) {
    std::cerr << "nativeexpression: FAIL: " << error.what() << '\n';
  }
  return 1;
}
