#pragma once

#include "lut3dcomparison.h"

#include <QComboBox>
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
  QStringList m_files;
  QVector<LutComparison::Result> m_results;

  void rearrange() {
    const int n       = paths().size();
    const int columns = n > 4 ? 3 : n > 1 ? 2 : 1;
    for (int i = 0; i < LutComparison::MaxCount; ++i) {
      auto &cell = m_cells[i];
      m_grid->removeWidget(cell.box);
      cell.box->setVisible(i < n);
      if (i < n) m_grid->addWidget(cell.box, i / columns, i % columns);
    }
    for (int i = 0; i < 3; ++i) m_grid->setColumnStretch(i, i < columns);
    m_grid->setRowStretch(0, 1);
    m_grid->setRowStretch(1, n > columns);
    display({});
    if (changed) changed();
  }

public:
  std::function<void()> changed;
  std::function<void(const LutComparison::Result &)> applyLook;

  explicit VisualLutGrid(QWidget *parent = nullptr) : QWidget(parent) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    m_count = new QSpinBox(this);
    m_count->setRange(1, LutComparison::MaxCount);
    m_count->setValue(LutComparison::DefaultCount);
    m_count->setPrefix(tr("Previews  "));
    layout->addWidget(m_count, 0, Qt::AlignLeft);
    m_grid = new QGridLayout;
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
      column->addWidget(cell.look);
      column->addWidget(cell.preview, 1);
      column->addWidget(cell.apply);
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

  void syncSelectors() {
    for (int i = 0; i < LutComparison::MaxCount && i < m_files.size(); ++i) {
      auto *look = m_cells[i].look;
      look->setCurrentIndex(look->findData(m_files[i]));
      look->setToolTip(m_files[i]);
    }
  }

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

  void display(const QVector<LutComparison::Result> &results) {
    m_results = results;
    for (int i = 0; i < LutComparison::MaxCount; ++i) {
      const auto result   = results.value(i);
      auto &cell          = m_cells[i];
      cell.preview->image = result.image;
      cell.preview->setText(result.error);
      cell.preview->setToolTip(result.error);
      cell.preview->update();
      cell.apply->setEnabled(!result.image.isNull());
    }
  }
};
