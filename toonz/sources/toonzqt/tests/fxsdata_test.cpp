// FxsData carries effects through the clipboard and through the drag of an
// effect from the FX Browser to the FX Schematic. The drag has no xsheet in
// hand when it starts; a null xsheet must give the same copy of the effects
// as a real one, without reading the scene of the xsheet. Columns can only be
// copied from an xsheet: columns selected with a null xsheet copy nothing, and
// a column index with no column behind it in the xsheet is skipped.

#include "fxdata.h"

#include "toonz/txsheet.h"
#include "toonz/txshlevelcolumn.h"
#include "tfx.h"
#include "tfxattributes.h"

#include <QCoreApplication>
#include <QList>
#include <QMap>

#include <iostream>
#include <memory>

namespace {
int failures = 0;

void check(bool condition, const char *message) {
  if (condition) return;
  std::cerr << "FAIL: " << message << '\n';
  ++failures;
}

TFxP makeFx(double x, double y) {
  TFxP fx = TFx::create("addFx");
  if (fx) fx->getAttributes()->setDagNodePos(TPointD(x, y));
  return fx;
}

// The effects an FxsData hands back, with the column data it had no use for.
QList<TFxP> fetch(const FxsData &data) {
  QList<TFxP> fxs;
  QMap<TFx *, int> zeraryColumnSizes;
  QList<TXshColumnP> columns;
  data.getFxs(fxs, zeraryColumnSizes, columns);
  check(columns.isEmpty(), "columns appeared from a selection without any");
  return fxs;
}

void checkOneCopy(const FxsData &data, const TFxP &original, const char *what) {
  QList<TFxP> copies = fetch(data);
  if (copies.size() != 1) {
    std::cerr << "FAIL: " << what << ": expected one effect, got "
              << copies.size() << '\n';
    ++failures;
    return;
  }
  check(copies[0].getPointer() != original.getPointer(),
        "the copy is the original effect, not a clone");
  check(copies[0]->getFxType() == original->getFxType(),
        "the copy is another kind of effect");
  const TPointD pos = copies[0]->getAttributes()->getDagNodePos();
  check(pos.x == 12.0 && pos.y == 34.0, "the copy lost the node position");
}

// The FX Browser drag: one effect, no links, no columns, no xsheet.
void nullXsheetOneEffect() {
  TFxP fx = makeFx(12.0, 34.0);
  check(fx.getPointer() != nullptr, "addFx could not be created");
  if (!fx) return;

  FxsData data;
  data.setFxs(QList<TFxP>{fx}, QList<TFxCommand::Link>(), QList<int>(),
              nullptr);
  checkOneCopy(data, fx, "null xsheet");
}

// An xsheet that belongs to no scene gives no scene to resolve paths against.
void xsheetWithoutScene() {
  TXsheetP xsh = new TXsheet;
  check(xsh->getScene() == nullptr, "a new xsheet already has a scene");
  TFxP fx = makeFx(12.0, 34.0);
  if (!fx) return;

  FxsData data;
  data.setFxs(QList<TFxP>{fx}, QList<TFxCommand::Link>(), QList<int>(),
              xsh.getPointer());
  checkOneCopy(data, fx, "xsheet without scene");
}

void nullXsheetNothingSelected() {
  FxsData data;
  data.setFxs(QList<TFxP>(), QList<TFxCommand::Link>(), QList<int>(), nullptr);
  check(fetch(data).isEmpty(), "an empty selection produced effects");
  check(!data.isConnected(), "an empty selection reports a connected graph");
}

// A column index names a column of the xsheet; with no xsheet there is none to
// copy, and the call must not read through the null pointer.
void nullXsheetWithColumnsCopiesNothing() {
  TFxP fx = makeFx(12.0, 34.0);
  if (!fx) return;

  FxsData data;
  data.setFxs(QList<TFxP>{fx}, QList<TFxCommand::Link>(), QList<int>{0, 1},
              nullptr);
  check(fetch(data).isEmpty(),
        "columns selected without an xsheet still copied effects");
  check(!data.isConnected(),
        "columns selected without an xsheet reported a connected graph");
}

// A selection may name an index with no column behind it: an empty slot, or one
// past the last column. It has nothing to copy; the call must not read through
// the null column, and the columns that do exist are still copied.
void emptyColumnIndexIsSkipped() {
  TXsheetP xsh = new TXsheet;
  xsh->insertColumn(0, new TXshLevelColumn);
  check(xsh->getColumn(1) == nullptr, "the test needs an index with no column");
  TFxP fx = makeFx(12.0, 34.0);
  if (!fx) return;

  FxsData data;
  data.setFxs(QList<TFxP>{fx}, QList<TFxCommand::Link>(), QList<int>{1, 0, 7},
              xsh.getPointer());
  QList<TFxP> fxs;
  QMap<TFx *, int> zeraryColumnSizes;
  QList<TXshColumnP> columns;
  data.getFxs(fxs, zeraryColumnSizes, columns);
  check(fxs.size() == 1, "the selected effect was not copied");
  check(columns.size() == 1,
        "the existing column was not copied, or an empty index added one");
}

// Cloning the data, as the schematic does when it takes a drop, keeps the
// effect that the drag started with.
void cloneKeepsTheEffect() {
  TFxP fx = makeFx(12.0, 34.0);
  if (!fx) return;

  FxsData data;
  data.setFxs(QList<TFxP>{fx}, QList<TFxCommand::Link>(), QList<int>(),
              nullptr);
  std::unique_ptr<FxsData> copy(data.clone());
  checkOneCopy(*copy, fx, "clone of null xsheet data");
}
}  // namespace

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);

  nullXsheetOneEffect();
  xsheetWithoutScene();
  nullXsheetNothingSelected();
  nullXsheetWithColumnsCopiesNothing();
  emptyColumnIndexIsSkipped();
  cloneKeepsTheEffect();

  if (failures) {
    std::cerr << failures << " check(s) failed\n";
    return 1;
  }
  return 0;
}
