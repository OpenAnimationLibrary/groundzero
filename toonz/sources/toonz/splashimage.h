// SPDX-License-Identifier: BSD-3-Clause
#pragma once

#include <QSplashScreen>

class QHBoxLayout;
class QLabel;
class ToonzScene;

namespace SplashImage {

QPixmap current();
QImage renderFrame(ToonzScene *scene, int frame);
QHBoxLayout *controls(QLabel *preview);
bool storeFrame(const QImage &frame);

class Screen final : public QSplashScreen {
public:
  using QSplashScreen::QSplashScreen;

protected:
  void drawContents(QPainter *painter) override;
};

}  // namespace SplashImage
