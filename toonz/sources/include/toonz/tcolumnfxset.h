#pragma once

#ifndef TFXSET_INCLUDED
#define TFXSET_INCLUDED

#include "tcommon.h"

#undef DVAPI
#undef DVVAR
#ifdef TOONZLIB_EXPORTS
#define DVAPI DV_EXPORT_API
#define DVVAR DV_EXPORT_VAR
#else
#define DVAPI DV_IMPORT_API
#define DVVAR DV_IMPORT_VAR
#endif

#include <set>
#include <map>
#include <string>
#include <cstdint>
#include <vector>

class TFx;
class TXsheetFx;
class TOStream;
class TIStream;

class DVAPI TFxSet {
protected:
  std::set<TFx *> m_fxs;
  std::vector<TFx *> m_loadedOrder;
  // TXsheetFx *m_xsheetFx;

public:
  TFxSet();
  virtual ~TFxSet();

  //! Changes only when the owned effect membership changes.
  std::uint64_t membershipGeneration() const noexcept;

  void addFx(TFx *fx);
  bool removeFx(TFx *fx);
  bool containsFx(TFx *fx) { return m_fxs.count(fx) > 0; }

  // n.b. aggiunge m_fxs a fxs senza fare clear di quest'ultimo
  void getFxs(std::set<TFx *> &fxs);

  int getFxCount() const;
  TFx *getFx(int index) const;

  //! The effects in the order sortFxsInSceneOrder gives. Use it where the
  //! order reaches a file or a result: getFx(index) walks the set by address.
  std::vector<TFx*> orderedFxs() const;

  //! The effects the last loadData read and that are still in the set, in the
  //! order of the file. getFx(index) walks the set by address.
  const std::vector<TFx *> &loadedOrder() const { return m_loadedOrder; }

  // TXsheetFx *getXsheetFx() const {
  //  return m_xsheetFx;
  //}

  void clear();

  virtual void saveData(TOStream &os, int occupiedColumnCount);
  virtual void loadData(TIStream &os);

private:
  std::uint64_t m_membershipGeneration = 0;

  // not implemented
  TFxSet(const TFxSet &);
  TFxSet &operator=(const TFxSet &);
};

// helper functions

//! Sorts effects by where they sit in the scene, not in memory: column effects
//! first, by column index, then the others by effect id. Effects with the same
//! key keep their order.
void DVAPI sortFxsInSceneOrder(std::vector<TFx*>& fxs);

DVAPI TFx *searchFx(const std::map<TFx *, TFx *> &table, TFx *fx);
void DVAPI updateFxLinks(const std::map<TFx *, TFx *> &table);

#endif
