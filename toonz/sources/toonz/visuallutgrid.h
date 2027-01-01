#pragma once

#include "lut3dcomparison.h"

#include <QComboBox>
#include <QAction>
#include <QMenu>
#include <QToolButton>
#include <QMouseEvent>
#include <QGridLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <array>
#include <functional>

class VisualLutGrid final : public QWidget {
  class Thumbnail final : public QLabel {
  public:
    QImage image;
    QPushButton *action = nullptr;
    bool assigned       = false;

    void mouseDoubleClickEvent(QMouseEvent *event) override {
      if (action && event->button() == Qt::LeftButton) {
        event->accept();
        action->click();
        return;
      }
      QLabel::mouseDoubleClickEvent(event);
    }

    explicit Thumbnail(QWidget *parent) : QLabel(parent) {
      setAlignment(Qt::AlignCenter);
      setTextFormat(Qt::PlainText);
      setWordWrap(true);
      setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
      setMinimumSize(96, 54);
    }

    void paintEvent(QPaintEvent *event) override {
      if (image.isNull()) return QLabel::paintEvent(event);
      QPainter painter(this);
      painter.fillRect(rect(), palette().brush(QPalette::Base));
      painter.setRenderHint(QPainter::SmoothPixmapTransform);
      QRect target(QPoint(), image.size().scaled(size(), Qt::KeepAspectRatio));
      target.moveCenter(rect().center());
      painter.drawImage(target, image);
      if (assigned) {
        painter.setPen(QPen(palette().highlight(), 3));
        painter.drawRect(rect().adjusted(1, 1, -2, -2));
      }
    }
  };

  struct Cell {
    QWidget *box;
    QComboBox *look;
    Thumbnail *preview;
    QPushButton *apply;
  };
  std::array<Cell, LutComparison::MaxCount> m_cells;
  QGridLayout *m_grid;
  QSpinBox *m_count;
  QLabel *m_loaded;
  QAction *m_showOriginal;
  QWidget *m_originalBox;
  Thumbnail *m_original;
  QString m_active;
  QStringList m_files;
  QVector<LutComparison::Result> m_results;

  void rearrange() {
    const int n       = paths().size();
    const bool show   = n && m_showOriginal->isChecked();
    const int total   = n + int(show);
    const int columns = total > 4 ? 3 : total > 1 ? 2 : 1;
    m_grid->removeWidget(m_originalBox);
    m_originalBox->setVisible(show);
    if (show)
      m_grid->addWidget(m_originalBox, n / columns, n % columns, 1,
                        columns - n % columns);
    m_loaded->setText(tr("%1 LUTs loaded").arg(m_files.size()));
    for (int i = 0; i < LutComparison::MaxCount; ++i) {
      auto &cell = m_cells[i];
      m_grid->removeWidget(cell.box);
      cell.box->setVisible(i < n);
      if (i < n)
        m_grid->addWidget(cell.box, i / columns, i % columns, 1,
                          i == total - 1 ? columns - i % columns : 1);
    }
    for (int i = 0; i < 3; ++i) m_grid->setColumnStretch(i, i < columns);
    m_grid->setRowStretch(0, 1);
    m_grid->setRowStretch(1, total > columns);
    m_grid->setRowStretch(2, total > 2 * columns);
    display({});
    if (changed) changed();
  }

public:
  QHBoxLayout *toolbar;
  QAction *matchIntensity;
  std::function<void()> changed;
  std::function<void(const LutComparison::Result &)> applyLook;

  explicit VisualLutGrid(QWidget *parent = nullptr) : QWidget(parent) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    m_count = new QSpinBox(this);
    m_count->setRange(1, LutComparison::MaxCount);
    m_count->setValue(LutComparison::DefaultCount);
    toolbar = new QHBoxLayout;
    toolbar->setSpacing(3);
    layout->setSpacing(3);
    layout->addLayout(toolbar);
    m_count->setToolTip(tr("Maximum Visible Previews"));
    m_count->setAccessibleName(tr("Maximum Visible Previews"));
    m_count->setPrefix(tr("Max "));
    toolbar->addWidget(m_count);
    m_loaded = new QLabel(this);
    toolbar->addWidget(m_loaded);
    toolbar->addStretch();
    auto *options = new QToolButton(this);
    options->setText(tr("View"));
    options->setPopupMode(QToolButton::InstantPopup);
    auto *menu = new QMenu(options);
    options->setMenu(menu);
    toolbar->addWidget(options);
    m_showOriginal = menu->addAction(tr("Show Original"));
    m_showOriginal->setCheckable(true);
    m_showOriginal->setObjectName("showOriginal");
    matchIntensity = menu->addAction(tr("Match FX Intensity"));
    matchIntensity->setCheckable(true);
    connect(matchIntensity, &QAction::toggled, this, [this] {
      if (changed) changed();
    });
    m_originalBox        = new QWidget(this);
    auto *originalLayout = new QVBoxLayout(m_originalBox);
    originalLayout->setContentsMargins(0, 0, 0, 0);
    originalLayout->addWidget(new QLabel(tr("Original"), m_originalBox));
    m_original = new Thumbnail(m_originalBox);
    originalLayout->addWidget(m_original, 1);
    connect(m_showOriginal, &QAction::toggled, this, [this] { rearrange(); });
    m_grid = new QGridLayout;
    m_grid->setSpacing(3);
    layout->addLayout(m_grid, 1);
    for (int i = 0; i < LutComparison::MaxCount; ++i) {
      auto &cell   = m_cells[i];
      cell.box     = new QWidget(this);
      auto *column = new QVBoxLayout(cell.box);
      column->setContentsMargins(0, 0, 0, 0);
      cell.look = new QComboBox(cell.box);
      cell.look->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
      cell.preview = new Thumbnail(cell.box);
      cell.apply   = new QPushButton(tr("Apply to FX"), cell.box);
      cell.apply->setToolTip(tr("Apply to FX"));
      cell.preview->action = cell.apply;
      column->setSpacing(1);
      auto *header = new QHBoxLayout;
      header->setSpacing(2);
      header->addWidget(cell.look, 1);
      header->addWidget(cell.apply);
      column->addLayout(header);
      column->addWidget(cell.preview, 1);

      connect(cell.apply, &QPushButton::clicked, this, [this, i] {
        if (applyLook && i < m_results.size() && !m_results[i].image.isNull())
          applyLook(m_results.at(i));
      });
      connect(cell.look, qOverload<int>(&QComboBox::activated), this,
              [this, i](int index) {
                // Swap an already visible look instead of duplicating a result.
                const int other = m_files.indexOf(
                    m_cells[i].look->itemData(index).toString());
                if (other < 0 || other == i) return;
                m_files.swapItemsAt(i, other);
                syncSelectors();
                rearrange();
              });
    }
    connect(m_count, qOverload<int>(&QSpinBox::valueChanged), this,
            [this] { rearrange(); });
    rearrange();
  }

  void setActive(const QString &path) {
    m_active = path;
    syncSelectors();
  }

  void syncSelectors() {
    for (int i = 0; i < LutComparison::MaxCount && i < m_files.size(); ++i) {
      auto *look = m_cells[i].look;
      look->setCurrentIndex(look->findData(m_files[i]));
      look->setToolTip(m_files[i]);
      look->setEnabled(m_files.size() > 1);
      auto &cell = m_cells[i];
      cell.preview->assigned =
          !m_active.isEmpty() && (m_files[i] == m_active ||
                                  QFileInfo(m_files[i]) == QFileInfo(m_active));
      cell.apply->setText(cell.preview->assigned ? tr("Current") : tr("Apply"));
      cell.preview->update();
      cell.apply->setEnabled(!cell.preview->assigned &&
                             !cell.preview->image.isNull());
    }
  }

  void addFiles(const QStringList &files) { setFiles(m_files + files); }

  void setFiles(QStringList files) {
    files.removeDuplicates();
    m_files = files;
    for (auto &cell : m_cells) {
      auto *look = cell.look;
      look->clear();
      int number = 0;
      for (const auto &path : m_files) {
        look->addItem(
            QString::number(++number) + "  " + QFileInfo(path).fileName(),
            path);
        look->setItemData(number - 1, path, Qt::ToolTipRole);
      }
    }
    syncSelectors();
    rearrange();
  }

  QStringList paths() const { return m_files.mid(0, m_count->value()); }

  void display(const QVector<LutComparison::Result> &results,
               const QImage &source = QImage()) {
    m_original->image = source;
    m_original->update();
    m_results = results;
    for (int i = 0; i < LutComparison::MaxCount; ++i) {
      const auto result   = results.value(i);
      auto &cell          = m_cells[i];
      cell.preview->image = result.image;
      cell.preview->setText(result.error);
      cell.preview->setToolTip(!result.error.isEmpty() ? result.error
                               : cell.preview->assigned
                                   ? tr("Current FX LUT")
                                   : tr("Double-click to apply to FX"));
      cell.preview->update();
      cell.apply->setEnabled(!cell.preview->assigned && !result.image.isNull());
    }
  }
};
