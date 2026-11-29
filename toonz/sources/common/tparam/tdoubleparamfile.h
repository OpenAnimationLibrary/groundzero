#pragma once

#ifndef TDOUBLEPARAMFILE_INCLUDED
#define TDOUBLEPARAMFILE_INCLUDED

#include "tdoublekeyframe.h"

#include <atomic>
#include <mutex>

#undef DVAPI
#undef DVVAR
#ifdef TPARAM_EXPORTS
#define DVAPI DV_EXPORT_API
#define DVVAR DV_EXPORT_VAR
#else
#define DVAPI DV_IMPORT_API
#define DVVAR DV_IMPORT_VAR
#endif

namespace TSyntax {
class Grammar;
}

class DVAPI TDoubleParamFileData {
  TDoubleKeyframe::FileParams m_params;
  std::vector<double> m_values;
  // Set until the table is read; cleared, after the table is filled, by the
  // thread that read it. Every thread that samples a table that is not read
  // yet waits on m_readMutex for that one read.
  std::atomic<bool> m_dirtyFlag;
  std::string m_readError;
  mutable std::mutex m_readMutex;

  void read(const TSyntax::Grammar* grammar);
  void readOnce(const TSyntax::Grammar* grammar);
  TFilePath readPath(const TSyntax::Grammar* grammar) const;

public:
  TDoubleParamFileData();
  TDoubleParamFileData(const TDoubleParamFileData& src);
  TDoubleParamFileData& operator=(const TDoubleParamFileData& src);
  ~TDoubleParamFileData();

  void setParams(const TDoubleKeyframe::FileParams &params);
  const TDoubleKeyframe::FileParams &getParams() { return m_params; }

  void invalidate();

  // `grammar`, when given, decodes the path ($scenefolder and the other
  // folder aliases) as the owning scene decodes level paths.
  double getValue(double frame, double defaultValue = 0,
                  const TSyntax::Grammar* grammar = nullptr);
  bool getValueChecked(double frame, double defaultValue, double& value,
                       std::string& error,
                       const TSyntax::Grammar* grammar = nullptr);
};

#endif
