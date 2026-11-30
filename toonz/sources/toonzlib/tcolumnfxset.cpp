

#include "toonz/tcolumnfxset.h"
#include "tmutationgeneration.h"

// TnzLib includes
#include "toonz/tcolumnfx.h"

// TnzBase includes
#include "tfx.h"

// TnzCore includes
#include "tstream.h"
#include "texception.h"

#include <algorithm>
#include <tuple>
#include <utility>
#include <vector>

TFxSet::TFxSet()
//: m_xsheetFx(0)
{}

TFxSet::~TFxSet() {
  // delete m_xsheetFx;
  clear();
}

std::uint64_t TFxSet::membershipGeneration() const noexcept {
  return m_membershipGeneration;
}

void TFxSet::addFx(TFx *fx) {
  std::set<TFx *>::iterator it = m_fxs.find(fx);
  if (it == m_fxs.end()) {
    TMutation::advanceGeneration(m_membershipGeneration);
    fx->addRef();
    m_fxs.insert(fx);
    fx->setNewIdentifier();
  }
}

void TFxSet::getFxs(std::set<TFx *> &fxs) {
  fxs.insert(m_fxs.begin(), m_fxs.end());
}

namespace {

// The order the effects of a set are written in, and sortFxsInSceneOrder
// gives: column effects first, by column index, then the others by effect id.
// The set itself is ordered by address, which differs from one process to the
// next.
struct SaveOrder {
  bool m_notColumn;
  int m_columnIndex;
  std::wstring m_fxId;

  explicit SaveOrder(TFx *fx) : m_notColumn(true), m_columnIndex(0) {
    if (TColumnFx *columnFx = dynamic_cast<TColumnFx *>(fx)) {
      m_notColumn   = false;
      m_columnIndex = columnFx->getColumnIndex();
    }
    m_fxId = fx->getFxId();
  }

  bool operator<(const SaveOrder &other) const {
    return std::tie(m_notColumn, m_columnIndex, m_fxId) <
           std::tie(other.m_notColumn, other.m_columnIndex, other.m_fxId);
  }
};

}  // namespace

void sortFxsInSceneOrder(std::vector<TFx*>& fxs) {
  std::vector<std::pair<SaveOrder, TFx*>> keyed;
  keyed.reserve(fxs.size());
  for (TFx* fx : fxs) keyed.emplace_back(SaveOrder(fx), fx);
  std::stable_sort(
      keyed.begin(), keyed.end(),
      [](const std::pair<SaveOrder, TFx*>& a,
         const std::pair<SaveOrder, TFx*>& b) { return a.first < b.first; });
  for (size_t i = 0; i < keyed.size(); ++i) fxs[i] = keyed[i].second;
}

std::vector<TFx*> TFxSet::orderedFxs() const {
  std::vector<TFx*> fxs(m_fxs.begin(), m_fxs.end());
  sortFxsInSceneOrder(fxs);
  return fxs;
}

void TFxSet::saveData(TOStream &os, int occupiedColumnCount) {
  std::vector<std::pair<SaveOrder, TFx *>> ordered;
  for (TFx *fx : m_fxs) {
    TRasterFx *rasterFx = dynamic_cast<TRasterFx *>(fx);
    if (rasterFx) {
      TColumnFx *columnFx = dynamic_cast<TColumnFx *>(rasterFx);
      if (columnFx && (columnFx->getColumnIndex() == -1 ||
                       columnFx->getColumnIndex() >= occupiedColumnCount))
        continue;
    }
    ordered.emplace_back(SaveOrder(fx), fx);
  }
  std::stable_sort(ordered.begin(), ordered.end(),
                   [](const std::pair<SaveOrder, TFx *> &a,
                      const std::pair<SaveOrder, TFx *> &b) {
                     return a.first < b.first;
                   });
  for (const std::pair<SaveOrder, TFx *> &entry : ordered) {
    os.openChild("fxnode");
    os << entry.second;
    os.closeChild();
  }
}

int TFxSet::getFxCount() const { return m_fxs.size(); }

bool TFxSet::removeFx(TFx *fx) {
  std::set<TFx *>::iterator it = m_fxs.find(fx);
  if (it != m_fxs.end()) {
    TMutation::advanceGeneration(m_membershipGeneration);
    TFx *fx = *it;
    fx->release();
    m_fxs.erase(fx);
    m_loadedOrder.erase(
        std::remove(m_loadedOrder.begin(), m_loadedOrder.end(), fx),
        m_loadedOrder.end());
    return true;
  } else
    return false;
}

TFx *TFxSet::getFx(int index) const {
  assert(0 <= index && index < getFxCount());
  std::set<TFx *>::const_iterator it = m_fxs.begin();
  std::advance(it, index);
  return *it;
}

void TFxSet::clear() {
  if (!m_fxs.empty()) TMutation::advanceGeneration(m_membershipGeneration);
  std::set<TFx *>::iterator it;
  for (it = m_fxs.begin(); it != m_fxs.end(); ++it) {
    TFx *fx = *it;
    fx->release();
  }

  m_fxs.clear();
  m_loadedOrder.clear();
}

void TFxSet::loadData(TIStream &is) {
  clear();

  std::string tagName;
  while (is.openChild(tagName)) {
    if (tagName == "fxnode") {
      TPersist *p = 0;
      is >> p;

      // NOTE: In current implementation p is sharedly owned by is - it's
      // automatically
      //       released upon stream destruction if the below assignment fails

      if (TFx *fx = dynamic_cast<TFx *>(p)) {
        if (!containsFx(fx)) m_loadedOrder.push_back(fx);
        addFx(fx);
      }
    } else {
      throw TException("TFxSet, unknown tag: " + tagName);
    }
    is.closeChild();
  }
}

static TFx *getActualFx(TFx *fx) {
  // Zerary fxs and zerary COLUMN fxs are separate, and fx port connections
  // are stored in the actual zerary fx.
  // It's sad - couldn't we do something about it?

  TZeraryColumnFx *zeraryColumnFx = dynamic_cast<TZeraryColumnFx *>(fx);
  return zeraryColumnFx ? zeraryColumnFx->getZeraryFx() : fx;
}

TFx *searchFx(const std::map<TFx *, TFx *> &table, TFx *fx) {
  std::map<TFx *, TFx *>::const_iterator it = table.find(fx);
  return it == table.end() ? 0 : it->second;
}

void updateFxLinks(const std::map<TFx *, TFx *> &table) {
  // The input table is made of (original, cloned) couples.
  // The purpose of this function is that of replicating the hierarchycal
  // structure from the first fxs to the seconds.

  std::map<TFx *, TFx *>::const_iterator it;
  for (it = table.begin(); it != table.end(); ++it) {
    TFx *fx = getActualFx(it->first), *fx2 = getActualFx(it->second);
    if (!fx || !fx2) continue;

    for (int i = 0; i < fx->getInputPortCount(); ++i) {
      TFx *inputFx  = fx->getInputPort(i)->getFx();
      TFx *inputFx2 = 0;

      if (inputFx) {
        inputFx2 = searchFx(table, inputFx);
        inputFx  = getActualFx(inputFx);

        // Normally, the above should be enough. However, it seems that
        // the possibility of the input table being 'incomplete' must be dealt
        // with
        // (why is it not asserted >_< !)

        while (inputFx && !inputFx2 && (inputFx->getInputPortCount() > 0)) {
          // So, well... this block tries to delve deeper in the hierarchy
          // until a suitable mapped children is found... Yeah, sure...

          TFxPort *port = inputFx->getInputPort(0);
          inputFx       = port->getFx();

          inputFx2 = searchFx(table, inputFx);
          inputFx  = getActualFx(inputFx);
        }
      }

      if (inputFx2) fx2->getInputPort(i)->setFx(inputFx2);
    }
  }
}
