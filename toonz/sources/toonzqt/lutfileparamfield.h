#pragma once

#include "toonzqt/paramfield.h"

#undef DVAPI
#ifdef TOONZQT_EXPORTS
#define DVAPI DV_EXPORT_API
#else
#define DVAPI DV_IMPORT_API
#endif

class QLabel;

class DVAPI LutFileParamField final : public FilePathParamField {
  QLabel *m_error;
  void showError(const QString &message);

public:
  LutFileParamField(QWidget *parent, QString name,
                    const TFilePathParamP &param);
  QSize getPreferredSize() override;
  void update(int frame) override;

protected:
  void onChange() override;
};
