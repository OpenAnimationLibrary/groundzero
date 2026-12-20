

#include "toonzqt/tabbar.h"
#include "toonzqt/dvdialog.h"

#include <QPainter>
#include <cstddef>

using namespace DVGui;

//=============================================================================
// TabBar
//-----------------------------------------------------------------------------

TabBar::TabBar(QWidget *parent) : QTabBar(parent) {}

//-----------------------------------------------------------------------------

TabBar::~TabBar() { m_pixmaps.clear(); }

//-----------------------------------------------------------------------------

void TabBar::paintEvent(QPaintEvent *event) {
  QTabBar::paintEvent(event);

  QPainter p(this);

  // Paint tab Icons
  int tabCount      = count();
  int selectedIndex = currentIndex();
  for (int i = 0; i < tabCount; i++) {
    QRect tabRectangle = tabRect(i).adjusted(2, 1, -4, 0);

    std::size_t pixmapIndex = std::size_t(i) * 2;
    if (selectedIndex == i) {
      tabRectangle = tabRectangle.adjusted(0, -2, 0, 0);
      ++pixmapIndex;
    }
    // A tab can exist before its optional pair of icon pixmaps is available.
    if (pixmapIndex >= m_pixmaps.size() || m_pixmaps[pixmapIndex].isNull())
      continue;
    p.drawPixmap(tabRectangle.x(), tabRectangle.y(), m_pixmaps[pixmapIndex]);
  }
}

//-----------------------------------------------------------------------------

void TabBar::addIconTab(const char *iconPrefixName, const QString &tooltip) {
  QString normal = QString(":Resources/") + iconPrefixName + "_off.svg";
  QString over   = QString(":Resources/") + iconPrefixName + "_on.svg";

  m_pixmaps.push_back(QPixmap(normal));
  m_pixmaps.push_back(QPixmap(over));
  int indexTab = addTab("");
  setTabToolTip(indexTab, tooltip);
}

//-----------------------------------------------------------------------------

void TabBar::addSimpleTab(const QString &text) {
  m_pixmaps.push_back(QPixmap(""));
  m_pixmaps.push_back(QPixmap(""));
  addTab(text);
}
//-----------------------------------------------------------------------------

void TabBar::clearTabBar() {
  int i, n = count();
  for (i = 0; i < n; i++) removeTab(0);
  if (!m_pixmaps.empty()) m_pixmaps.clear();
}
